#include "SmeshMeshGenerator.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <SmeshShapeIndexMap.h>
#include <PartitionFaceOrder.h>
#include "core/MeshDomainClassifier.h"
#include "core/SmeshGridMerger.h"
#include "core/SmeshOccPartitioner.h"
#include "core/SmeshAutoDecomposer.h"
#include "core/SmeshAutoPlanner.h"
#include "core/MeshSizeField.h"

#include <BOPAlgo_Builder.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <TopLoc_Location.hxx>
#include <BRep_Tool.hxx>
#include <QJsonObject>
#include <SurfaceDomainData.h>
#include <BRepGProp.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepTools_History.hxx>
#include <BRep_Builder.hxx>
#include <BRepTools.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Precision.hxx>
#include <STEPControl_Reader.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopAbs_State.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Pnt2d.hxx>
#include <TopoDS_Shape.hxx>

#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkDoubleArray.h>
#include <vtkFieldData.h>
#include <vtkGenericCell.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkIntArray.h>
#include <vtkMeshQuality.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>
#include <vtkUnsignedCharArray.h>
#include <vtkUnstructuredGrid.h>
#include <vtkUnstructuredGridWriter.h>
#include <vtkUnstructuredGridReader.h>
#include "tools/SMESHBridgeApi.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QLibrary>
#include <QTemporaryDir>
#include <QProcessEnvironment>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryFile>
#include <QTextStream>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <utility>


namespace
{
constexpr int kDefaultCalculationMatype = 3;
constexpr int kMaxSolverMatype = 300;
constexpr int kDefaultConstructionLayer = 1;
constexpr int kElemTypeHex8FromTet = 4;

void setError(QString* errMsg, const QString& msg)
{
    if (errMsg)
        *errMsg = msg;
}

struct ConformalGeometryInfo
{
    QString geometryPath;
    // Keep the pre-fragment OCC shape for matching the UI entity IDs. Local
    // size restrictions are spatial, so sampling the original entity remains
    // valid after the material regions are made conformal.
    TopoDS_Shape controlShape;
    TopoDS_Shape meshShape;
    QHash<int, QVector<int>> controlImages[4];
    TopoDS_Shape partitionShape;
    QHash<int, QVector<int>> partitionImages[4];
    QHash<int,int> partitionOwners;
    QVector<int> solidDomains;
    int sourceRegionCount = 0;
    int outputRegionCount = 0;
    int sharedInterfaceCount = 0;
    bool processed = false;
    bool topologyCacheHit = false;
    bool simplifiedTopologyPreview = false;
    // For free CAD shells (terrain), several geometric faces belong to one
    // calculation surface domain. Indexed by OCC face index minus one.
    QVector<int> faceDomains;
    SurfaceDomainData::Definition domainData;
    double smallestFaceArea = std::numeric_limits<double>::infinity();
    double smallestEdgeLength = std::numeric_limits<double>::infinity();
    int verySmallFaces = 0;
    int veryShortEdges = 0;
};

bool readCachedBrepShape(const QString& path, TopoDS_Shape& shape)
{
    const QFileInfo info(path);
    if (!info.exists())
        return false;
    QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty())
        canonical = info.absoluteFilePath();
    const qint64 mtime = info.lastModified().toMSecsSinceEpoch();
    const qint64 bytes = info.size();

    struct BrepCache {
        std::mutex mutex;
        QString key;
        qint64 mtime = 0;
        qint64 bytes = -1;
        TopoDS_Shape shape;
    };
    static BrepCache cache;
    {
        const std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.bytes == bytes && cache.mtime == mtime && cache.key == canonical && !cache.shape.IsNull())
        {
            shape = cache.shape;
            return true;
        }
    }

    TopoDS_Shape loaded;
    BRep_Builder builder;
    if (!BRepTools::Read(loaded, QFile::encodeName(info.absoluteFilePath()).constData(), builder) ||
        loaded.IsNull())
        return false;

    const std::lock_guard<std::mutex> lock(cache.mutex);
    cache.key = canonical;
    cache.mtime = mtime;
    cache.bytes = bytes;
    cache.shape = loaded;
    shape = loaded;
    return true;
}

bool loadStepShape(const QString& path, TopoDS_Shape& shape, QString* errMsg)
{
    STEPControl_Reader reader;
    const QByteArray encodedPath = QFile::encodeName(QFileInfo(path).absoluteFilePath());
    const IFSelect_ReturnStatus status = reader.ReadFile(encodedPath.constData());
    if (status != IFSelect_RetDone)
    {
        setError(errMsg, QStringLiteral("OCC 无法读取 STEP 几何：%1").arg(path));
        return false;
    }

    const Standard_Integer transferred = reader.TransferRoots();
    if (transferred <= 0)
    {
        setError(errMsg, QStringLiteral("STEP 中没有可转换的几何根节点：%1").arg(path));
        return false;
    }

    shape = reader.OneShape();
    if (shape.IsNull())
    {
        setError(errMsg, QStringLiteral("STEP 转换后得到空几何：%1").arg(path));
        return false;
    }
    return true;
}

class QtCancelProgressIndicator final : public Message_ProgressIndicator
{
public:
    explicit QtCancelProgressIndicator(std::shared_ptr<std::atomic_bool> cancelled)
        : m_cancelled(std::move(cancelled))
    {
    }

    Standard_Boolean UserBreak() override
    {
        return (m_cancelled && m_cancelled->load(std::memory_order_acquire))
            ? Standard_True : Standard_False;
    }

protected:
    void Show(const Message_ProgressScope&, const Standard_Boolean) override {}

private:
    std::shared_ptr<std::atomic_bool> m_cancelled;
};

struct ConformalPartitionCache
{
    std::mutex mutex;
    QString key;
    qint64 mtime = 0;
    qint64 bytes = -1;
    double fuzzyTol = -1.0;
    int sourceRegionCount = 0;
    TopoDS_Shape compound;
    QHash<int, QVector<int>> controlImages[4];
    int outputRegionCount = 0;
    int sharedInterfaceCount = 0;
};

ConformalPartitionCache& conformalPartitionCache()
{
    static ConformalPartitionCache cache;
    return cache;
}

bool prepareConformalGeometry(const SmeshMeshingRequest& request,
                              QTemporaryFile& temporaryBrep,
                              ConformalGeometryInfo& info,
                              QString* errMsg)
{
    info.geometryPath = request.inputGeometryPath;

    const QFileInfo inputInfo(request.inputGeometryPath);
    const QString suffix = inputInfo.suffix().toLower();
    const bool isStep = suffix == QStringLiteral("step") || suffix == QStringLiteral("stp");
    const bool isBrep = suffix == QStringLiteral("brep");
    if (!isStep && !isBrep)
        return true;

    TopoDS_Shape importedShape;
    if (isStep)
    {
        if (!loadStepShape(request.inputGeometryPath, importedShape, errMsg))
            return false;
    }
    else
    {
        if (!readCachedBrepShape(inputInfo.absoluteFilePath(), importedShape))
        {
            setError(errMsg, QStringLiteral("无法读取用于二维网格的 OCC BREP：%1")
                                 .arg(request.inputGeometryPath));
            return false;
        }
    }
    info.controlShape = importedShape;
    info.meshShape = importedShape;

    const TopAbs_ShapeEnum regionType = request.dimension == 3 ? TopAbs_SOLID : TopAbs_FACE;
    TopTools_IndexedMapOfShape sourceRegions;
    TopExp::MapShapes(importedShape, regionType, sourceRegions);
    info.sourceRegionCount = sourceRegions.Extent();
    info.outputRegionCount = sourceRegions.Extent();

    QHash<int, QString> origSolidNames;
    if (request.dimension == 3 &&
        QFileInfo::exists(request.inputGeometryPath + QStringLiteral(".shape-index.json")))
    {
        const auto indexMap = SmeshShapeIndexMap::load(request.inputGeometryPath);
        if (indexMap.valid())
        {
            origSolidNames = indexMap.solidNames();
            for (auto it = origSolidNames.cbegin(); it != origSolidNames.cend(); ++it)
                info.domainData.names.insert(it.key(), it.value());
        }
    }
    auto remapSolidNames = [&]() {
        if (origSolidNames.isEmpty())
            return;
        QMap<int, QString> mapped;
        for (auto it = origSolidNames.cbegin(); it != origSolidNames.cend(); ++it)
        {
            const auto imgs = info.controlImages[3].value(it.key());
            if (imgs.isEmpty())
            {
                mapped.insert(it.key(), it.value());
            }
            else
            {
                for (int outId : imgs)
                {
                    if (outId > 0)
                        mapped.insert(outId, it.value());
                }
            }
        }
        if (!mapped.isEmpty())
            info.domainData.names = mapped;
    };
    if (request.dimension == 2)
    {
        QVector<int> domains(sourceRegions.Extent(), 0);
        int nextDomain = 0;
        bool hasSurfaceShell = false;
        // Do not merge unrelated loose faces or the faces of solid material
        // regions. A free shell is an explicit surface object container.
        for (TopExp_Explorer shell(importedShape, TopAbs_SHELL, TopAbs_SOLID);
             shell.More(); shell.Next())
        {
            hasSurfaceShell = true;
            const int domain = ++nextDomain;
            TopTools_IndexedMapOfShape shellFaces;
            TopExp::MapShapes(shell.Current(), TopAbs_FACE, shellFaces);
            for (int i = 1; i <= shellFaces.Extent(); ++i)
            {
                const int face = sourceRegions.FindIndex(shellFaces(i));
                if (face > 0) domains[face - 1] = domain;
            }
        }
        if (hasSurfaceShell)
        {
            for (int& domain : domains) if (!domain) domain = ++nextDomain;
            info.faceDomains = domains;
            info.sourceRegionCount = info.outputRegionCount = nextDomain;
        }
        QString domainError;
        if(!SurfaceDomainData::read(request.inputGeometryPath,sourceRegions.Extent(),info.domainData,domainError))
        {setError(errMsg,domainError);return false;}
        if(!info.domainData.faceDomains.isEmpty())
        {
            info.faceDomains=info.domainData.faceDomains;
            info.sourceRegionCount=info.outputRegionCount=info.domainData.materialGroups.size();
        }
        // Diagnostics only: legitimate narrow soil layers must never be silently
        // deleted just because their size is below the global mesh minimum.
        for (Standard_Integer i = 1; i <= sourceRegions.Extent(); ++i)
        {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(sourceRegions(i), props);
            const double area = std::abs(props.Mass());
            if (area > 0.0 && std::isfinite(area))
            {
                info.smallestFaceArea = std::min(info.smallestFaceArea, area);
                if (area < request.lenMin * request.lenMin * 0.01)
                    ++info.verySmallFaces;
            }
        }
        TopTools_IndexedMapOfShape allEdges;
        TopExp::MapShapes(importedShape, TopAbs_EDGE, allEdges);
        for (Standard_Integer i = 1; i <= allEdges.Extent(); ++i)
        {
            GProp_GProps props;
            BRepGProp::LinearProperties(allEdges(i), props);
            const double length = std::abs(props.Mass());
            if (length > 0.0 && std::isfinite(length))
            {
                info.smallestEdgeLength = std::min(info.smallestEdgeLength, length);
                if (length < request.lenMin * 0.1)
                    ++info.veryShortEdges;
            }
        }
    }

    if (!request.conformalizeRegions)
        return true;

    // 单一区域没有材料界面，不需要做布尔碎片化。
    if (info.sourceRegionCount <= 1)
        return true;

    (void)temporaryBrep;
    const double fuzzyTol = std::max(request.tolerance, Precision::Confusion());
    const bool cacheable = (request.dimension == 3 && info.faceDomains.isEmpty());
    const QString absInputPath = inputInfo.absoluteFilePath();
    QString cacheKey = inputInfo.canonicalFilePath();
    if (cacheKey.isEmpty())
        cacheKey = absInputPath;
    const qint64 cacheMtime = inputInfo.lastModified().toMSecsSinceEpoch();
    const qint64 cacheBytes = inputInfo.size();
    if (cacheable)
    {
        QFile file(absInputPath);
        QCryptographicHash sha(QCryptographicHash::Sha256);
        if (file.open(QIODevice::ReadOnly) && sha.addData(&file))
        {
            cacheKey = QStringLiteral("sha256:%1:%2")
                .arg(QString::fromLatin1(sha.result().toHex()))
                .arg(cacheBytes);
        }
    }

    if (cacheable)
    {
        auto& cache = conformalPartitionCache();
        const std::lock_guard<std::mutex> lock(cache.mutex);
        const bool sameStamp = cacheKey.startsWith(QStringLiteral("sha256:")) || (cache.mtime == cacheMtime);
        if (cache.bytes == cacheBytes &&
            sameStamp &&
            cache.sourceRegionCount == info.sourceRegionCount &&
            std::abs(cache.fuzzyTol - fuzzyTol) <= 1.0e-15 &&
            cache.key == cacheKey &&
            !cache.compound.IsNull())
        {
            info.meshShape = cache.compound;
            for (int dim = 1; dim <= 3; ++dim)
                info.controlImages[dim] = cache.controlImages[dim];
            info.outputRegionCount = cache.outputRegionCount;
            info.sharedInterfaceCount = cache.sharedInterfaceCount;
            info.processed = true;
            info.topologyCacheHit = true;
            remapSolidNames();
            return true;
        }
    }

    if (request.previewAutomaticPlan && info.sourceRegionCount > 24)
    {
        info.simplifiedTopologyPreview = true;
        return true;
    }

    QElapsedTimer tPartition, tStage;
    tPartition.start();
    tStage.start();

    TopTools_ListOfShape arguments;
    for (Standard_Integer i = 1; i <= sourceRegions.Extent(); ++i)
        arguments.Append(sourceRegions(i));

    BOPAlgo_Builder builder;
    builder.SetArguments(arguments);
    builder.SetRunParallel(Standard_True);
    builder.SetNonDestructive(Standard_True);
    builder.SetFuzzyValue(fuzzyTol);
    if (request.progress)
        request.progress(QStringLiteral("正在整理 %1 个区域的共享界面…").arg(sourceRegions.Extent()));
    Handle(QtCancelProgressIndicator) occCancel = new QtCancelProgressIndicator(request.cancelled);
    builder.Perform(occCancel->Start());
    if (request.cancelled && request.cancelled->load(std::memory_order_acquire))
    {
        setError(errMsg, QStringLiteral("网格生成已取消。"));
        return false;
    }
    const qint64 bopMs = tStage.restart();

    if (builder.HasErrors() || builder.Shape().IsNull())
    {
        setError(errMsg, QStringLiteral(
            "相邻几何区域无法建立共享拓扑。请检查材料分区之间是否存在间隙、重叠或自交。"));
        return false;
    }

    TopTools_IndexedMapOfShape conformalRegions;
    TopExp::MapShapes(builder.Shape(), regionType, conformalRegions);
    if (conformalRegions.Extent() <= 0)
    {
        setError(errMsg, QStringLiteral("共形处理后没有得到有效的几何区域。"));
        return false;
    }

    TopoDS_Compound compound;
    BRep_Builder compoundBuilder;
    compoundBuilder.MakeCompound(compound);
    for (Standard_Integer i = 1; i <= conformalRegions.Extent(); ++i)
        compoundBuilder.Add(compound, conformalRegions(i));

    if (!info.faceDomains.isEmpty())
    {
        QVector<int> resultDomains(conformalRegions.Extent(), 0);
        bool conflict = false;
        auto assignDomain = [&](const TopoDS_Shape& descendant, int domain)
        {
            TopTools_IndexedMapOfShape faces;
            TopExp::MapShapes(descendant, TopAbs_FACE, faces);
            for (int i = 1; i <= faces.Extent(); ++i)
            {
                const int index = conformalRegions.FindIndex(faces(i));
                if (!index) continue;
                int& assigned = resultDomains[index - 1];
                if (assigned && assigned != domain) conflict = true;
                assigned = domain;
            }
        };
        for (int i = 1; i <= sourceRegions.Extent(); ++i)
        {
            assignDomain(sourceRegions(i), info.faceDomains[i - 1]);
            const TopTools_ListOfShape& modified = builder.Modified(sourceRegions(i));
            for (TopTools_ListIteratorOfListOfShape item(modified); item.More(); item.Next())
                assignDomain(item.Value(), info.faceDomains[i - 1]);
        }
        if (conflict || std::any_of(resultDomains.cbegin(), resultDomains.cend(),
                                    [](int domain) {return domain <= 0;}))
        {
            setError(errMsg, QStringLiteral("地形面与其他面域存在重叠，或共形后面域归属无法确认。请检查面域范围。"));
            return false;
        }
        info.faceDomains = resultDomains;
    }

    const TopAbs_ShapeEnum interfaceType =
        request.dimension == 3 ? TopAbs_FACE : TopAbs_EDGE;
    TopTools_IndexedDataMapOfShapeListOfShape interfaceOwners;
    TopExp::MapShapesAndAncestors(compound, interfaceType, regionType, interfaceOwners);
    for (Standard_Integer i = 1; i <= interfaceOwners.Extent(); ++i)
    {
        const auto& owners=interfaceOwners.FindFromIndex(i);
        if(owners.Extent()<2)continue;
        if(info.faceDomains.isEmpty()){++info.sharedInterfaceCount;continue;}
        QSet<int> domains;
        for(TopTools_ListIteratorOfListOfShape owner(owners);owner.More();owner.Next())
        {const int face=conformalRegions.FindIndex(owner.Value());if(face>0)domains.insert(info.faceDomains[face-1]);}
        if(domains.size()>1)++info.sharedInterfaceCount;
    }

    BRepCheck_Analyzer analyzer(compound, Standard_True);
    if (!analyzer.IsValid())
    {
        setError(errMsg, QStringLiteral(
            "共形处理后的几何拓扑无效。请先修复几何中的微小缝隙或重叠区域。"));
        return false;
    }
    const qint64 checkMs = tStage.restart();

    info.meshShape = compound;
    Handle(BRepTools_History) history = builder.History();
    for (int dim = 1; dim <= request.dimension; ++dim) {
        const auto type = dim == 1 ? TopAbs_EDGE : dim == 2 ? TopAbs_FACE : TopAbs_SOLID;
        TopTools_IndexedMapOfShape original, output;
        TopExp::MapShapes(importedShape, type, original);
        TopExp::MapShapes(compound, type, output);
        for (int i = 1; i <= original.Extent(); ++i) {
            auto& images = info.controlImages[dim][i];
            auto add = [&](const TopoDS_Shape& shape) {
                TopTools_IndexedMapOfShape descendants; TopExp::MapShapes(shape, type, descendants);
                for (int j = 1; j <= descendants.Extent(); ++j) {
                    int id = output.FindIndex(descendants(j));
                    if (id > 0 && !images.contains(id)) images.push_back(id);
                }
            };
            if (!history.IsNull()) {
                if (history->IsRemoved(original(i))) continue;
                const TopTools_ListOfShape& modList = history->Modified(original(i));
                const TopTools_ListOfShape& genList = history->Generated(original(i));
                if (modList.IsEmpty() && genList.IsEmpty()) {
                    add(original(i));
                } else {
                    for (TopTools_ListIteratorOfListOfShape it(modList); it.More(); it.Next()) add(it.Value());
                    for (TopTools_ListIteratorOfListOfShape it(genList); it.More(); it.Next()) add(it.Value());
                }
            } else {
                add(original(i));
                for (TopTools_ListIteratorOfListOfShape it(builder.Modified(original(i))); it.More(); it.Next()) add(it.Value());
            }
        }
    }
    remapSolidNames();

    int tinyEdgeCount = 0;
    int sliverFaceCount = 0;
    {
        const double lenRef = (std::isfinite(request.lenMax) && request.lenMax > 0.0) ? request.lenMax : 1.0;
        const double tinyEdgeThresh = std::max(fuzzyTol * 10.0, lenRef * 1.0e-4);
        const double sliverFaceThresh = std::max(fuzzyTol * fuzzyTol * 100.0, lenRef * lenRef * 1.0e-6);
        TopTools_IndexedMapOfShape checkEdges, checkFaces;
        TopExp::MapShapes(compound, TopAbs_EDGE, checkEdges);
        TopExp::MapShapes(compound, TopAbs_FACE, checkFaces);
        for (int ei = 1; ei <= checkEdges.Extent(); ++ei) {
            if (BRep_Tool::Degenerated(TopoDS::Edge(checkEdges(ei)))) continue;
            GProp_GProps ep; BRepGProp::LinearProperties(checkEdges(ei), ep);
            if (std::abs(ep.Mass()) < tinyEdgeThresh) ++tinyEdgeCount;
        }
        for (int fi = 1; fi <= checkFaces.Extent(); ++fi) {
            GProp_GProps fp; BRepGProp::SurfaceProperties(checkFaces(fi), fp);
            if (std::abs(fp.Mass()) < sliverFaceThresh) ++sliverFaceCount;
        }
    }

    if (info.faceDomains.isEmpty()) info.outputRegionCount = conformalRegions.Extent();
    else
    {
        QSet<int> domains;
        for (int domain : info.faceDomains) domains.insert(domain);
        info.outputRegionCount = domains.size();
    }
    info.processed = true;
    const qint64 mapMs = tStage.elapsed();

    if (cacheable)
    {
        auto& cache = conformalPartitionCache();
        const std::lock_guard<std::mutex> lock(cache.mutex);
        cache.key = cacheKey;
        cache.mtime = cacheMtime;
        cache.bytes = cacheBytes;
        cache.fuzzyTol = fuzzyTol;
        cache.sourceRegionCount = info.sourceRegionCount;
        cache.compound = compound;
        for (int dim = 1; dim <= 3; ++dim)
            cache.controlImages[dim] = info.controlImages[dim];
        cache.outputRegionCount = info.outputRegionCount;
        cache.sharedInterfaceCount = info.sharedInterfaceCount;
    }

    if (request.progress) {
        request.progress(QStringLiteral("共享界面整理完成：共 %1 个区域，%2 个共享界面。")
            .arg(info.outputRegionCount)
            .arg(info.sharedInterfaceCount));
    }
    return true;
}

int regionCount(const QVector<int>& regions)
{
    QSet<int> unique;
    for (int region : regions)
    {
        if (region > 0)
            unique.insert(region);
    }
    return unique.size();
}

void addDefaultArrays(vtkUnstructuredGrid* grid, const QVector<int>& elementRegions,
                      const SurfaceDomainData::Definition& domainData)
{
    if (!grid)
        return;

    const vtkIdType nPts = grid->GetNumberOfPoints();
    const vtkIdType nCells = grid->GetNumberOfCells();

    auto nodeId = vtkSmartPointer<vtkIntArray>::New();
    nodeId->SetName("node_id");
    nodeId->SetNumberOfTuples(nPts);

    auto originalPointIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalPointIds->SetName("vtkOriginalPointIds");
    originalPointIds->SetNumberOfTuples(nPts);

    for (vtkIdType i = 0; i < nPts; ++i)
    {
        const int id = static_cast<int>(i) + 1;
        nodeId->SetValue(i, id);
        originalPointIds->SetValue(i, i);
    }

    grid->GetPointData()->AddArray(nodeId);
    grid->GetPointData()->AddArray(originalPointIds);

    auto matype = vtkSmartPointer<vtkIntArray>::New();
    matype->SetName("MATYPE");
    auto layer = vtkSmartPointer<vtkIntArray>::New();
    layer->SetName("LAYER");
    auto ketype = vtkSmartPointer<vtkIntArray>::New();
    ketype->SetName("KETYPE");
    auto elemId = vtkSmartPointer<vtkIntArray>::New();
    elemId->SetName("elem_id");
    auto srcPart = vtkSmartPointer<vtkIntArray>::New();
    srcPart->SetName("src_part");
    auto tail1 = vtkSmartPointer<vtkIntArray>::New();
    tail1->SetName("TAIL1");
    auto tail2 = vtkSmartPointer<vtkIntArray>::New();
    tail2->SetName("TAIL2");
    auto originalCellIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalCellIds->SetName("vtkOriginalCellIds");
    auto groupName = vtkSmartPointer<vtkStringArray>::New();
    groupName->SetName("GroupName");

    matype->SetNumberOfTuples(nCells);
    layer->SetNumberOfTuples(nCells);
    ketype->SetNumberOfTuples(nCells);
    elemId->SetNumberOfTuples(nCells);
    srcPart->SetNumberOfTuples(nCells);
    tail1->SetNumberOfTuples(nCells);
    tail2->SetNumberOfTuples(nCells);
    originalCellIds->SetNumberOfTuples(nCells);
    groupName->SetNumberOfValues(nCells);

    QSet<int> uniqueRegions;
    if (elementRegions.size() == nCells)
    {
        for (int region : elementRegions)
        {
            if (region > 0)
                uniqueRegions.insert(region);
        }
    }
    QList<int> sortedRegions = uniqueRegions.values();
    std::sort(sortedRegions.begin(), sortedRegions.end());
    QMap<int, int> regionToMatype;
    int nextMatype = kDefaultCalculationMatype;
    QMap<int,int> materialToMatype;
    const int matypeSpan = kMaxSolverMatype - kDefaultCalculationMatype + 1;
    for (int region : sortedRegions)
    {
        const int material=domainData.materialGroups.value(region,region);
        if(!materialToMatype.contains(material))
        {
            const int mapped = kDefaultCalculationMatype + ((nextMatype - kDefaultCalculationMatype) % matypeSpan);
            ++nextMatype;
            materialToMatype[material] = mapped;
        }
        regionToMatype.insert(region,materialToMatype.value(material));
    }

    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        const int cellType = cell ? cell->GetCellType() : -1;
        int k = 0;
        switch (cellType)
        {
        case VTK_LINE:
            k = 1;
            break;
        case VTK_QUADRATIC_EDGE:
            k = 2;
            break;
        case VTK_TRIANGLE:
            k = 31;
            break;
        case VTK_QUADRATIC_TRIANGLE:
            k = 32;
            break;
        case VTK_QUAD:
            k = 3;
            break;
        case VTK_QUADRATIC_LINEAR_QUAD:
            k = 4;
            break;
        case VTK_QUADRATIC_QUAD:
            k = 5;
            break;
        case VTK_TETRA:
        case VTK_QUADRATIC_TETRA:
            k = 35;
            break;
        case VTK_HEXAHEDRON:
            k = 6;
            break;
        case VTK_WEDGE:
            k = 38;
            break;
        case VTK_PYRAMID:
            k = 39;
            break;
        default:
            k = 0;
            break;
        }

        const int sourceRegion = elementRegions.size() == nCells
            ? elementRegions.at(static_cast<int>(cid))
            : 0;
        matype->SetValue(cid, regionToMatype.value(sourceRegion, kDefaultCalculationMatype));
        layer->SetValue(cid, kDefaultConstructionLayer);
        ketype->SetValue(cid, k);
        elemId->SetValue(cid, static_cast<int>(cid) + 1);
        srcPart->SetValue(cid, sourceRegion);
        tail1->SetValue(cid, 0);
        tail2->SetValue(cid, 0);
        originalCellIds->SetValue(cid, cid);
        groupName->SetValue(cid, sourceRegion > 0
                                     ? domainData.names.value(sourceRegion,QStringLiteral("几何区域 %1").arg(sourceRegion)).toStdString()
                                     : std::string{});
    }

    grid->GetCellData()->AddArray(matype);
    grid->GetCellData()->AddArray(layer);
    grid->GetCellData()->AddArray(ketype);
    grid->GetCellData()->AddArray(elemId);
    grid->GetCellData()->AddArray(srcPart);
    grid->GetCellData()->AddArray(tail1);
    grid->GetCellData()->AddArray(tail2);
    grid->GetCellData()->AddArray(originalCellIds);
    grid->GetCellData()->AddArray(groupName);
}

double orient3d(vtkPoints* points, vtkIdType a, vtkIdType b, vtkIdType c, vtkIdType d)
{
    double pa[3] = {};
    double pb[3] = {};
    double pc[3] = {};
    double pd[3] = {};
    points->GetPoint(a, pa);
    points->GetPoint(b, pb);
    points->GetPoint(c, pc);
    points->GetPoint(d, pd);

    const double ax = pb[0] - pa[0];
    const double ay = pb[1] - pa[1];
    const double az = pb[2] - pa[2];
    const double bx = pc[0] - pa[0];
    const double by = pc[1] - pa[1];
    const double bz = pc[2] - pa[2];
    const double cx = pd[0] - pa[0];
    const double cy = pd[1] - pa[1];
    const double cz = pd[2] - pa[2];

    return ax * (by * cz - bz * cy) - ay * (bx * cz - bz * cx) +
           az * (bx * cy - by * cx);
}

template <std::size_t N>
struct IdArrayHash
{
    std::size_t operator()(const std::array<vtkIdType, N>& key) const noexcept
    {
        std::size_t seed = 0;
        for (vtkIdType value : key)
        {
            const std::size_t h = std::hash<vtkIdType>{}(value);
            seed ^= h + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL) + (seed << 6U) +
                    (seed >> 2U);
        }
        return seed;
    }
};

int cellIntValue(vtkUnstructuredGrid* grid, const char* name, vtkIdType cellId,
                 int defaultValue)
{
    if (!grid || !grid->GetCellData() || !name)
        return defaultValue;

    vtkDataArray* array = grid->GetCellData()->GetArray(name);
    if (!array || cellId < 0 || cellId >= array->GetNumberOfTuples() ||
        array->GetNumberOfComponents() <= 0)
        return defaultValue;

    return static_cast<int>(std::llround(array->GetComponent(cellId, 0)));
}

void addPointIdentityArrays(vtkUnstructuredGrid* grid)
{
    if (!grid)
        return;

    const vtkIdType nPts = grid->GetNumberOfPoints();

    auto nodeId = vtkSmartPointer<vtkIntArray>::New();
    nodeId->SetName("node_id");
    nodeId->SetNumberOfTuples(nPts);

    auto originalPointIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalPointIds->SetName("vtkOriginalPointIds");
    originalPointIds->SetNumberOfTuples(nPts);

    for (vtkIdType i = 0; i < nPts; ++i)
    {
        nodeId->SetValue(i, static_cast<int>(i) + 1);
        originalPointIds->SetValue(i, i);
    }

    grid->GetPointData()->RemoveArray("node_id");
    grid->GetPointData()->RemoveArray("vtkOriginalPointIds");
    grid->GetPointData()->AddArray(nodeId);
    grid->GetPointData()->AddArray(originalPointIds);
}

double minScaledJacobian(vtkPoints* points, const vtkIdType hex[8])
{
    if (!points || !hex)
        return -1.0;

    // VTK_HEXAHEDRON corner neighbours ordered so a valid unit cube has a
    // positive determinant at every corner.
    static constexpr int kNeighbour[8][3] = {
        {1, 3, 4}, {2, 0, 5}, {3, 1, 6}, {0, 2, 7},
        {7, 5, 0}, {4, 6, 1}, {5, 7, 2}, {6, 4, 3},
    };

    double minimum = std::numeric_limits<double>::infinity();
    for (int corner = 0; corner < 8; ++corner)
    {
        double p0[3] = {};
        double p1[3] = {};
        double p2[3] = {};
        double p3[3] = {};
        points->GetPoint(hex[corner], p0);
        points->GetPoint(hex[kNeighbour[corner][0]], p1);
        points->GetPoint(hex[kNeighbour[corner][1]], p2);
        points->GetPoint(hex[kNeighbour[corner][2]], p3);

        const double e0[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
        const double e1[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
        const double e2[3] = {p3[0] - p0[0], p3[1] - p0[1], p3[2] - p0[2]};

        const double cross01[3] = {
            e0[1] * e1[2] - e0[2] * e1[1],
            e0[2] * e1[0] - e0[0] * e1[2],
            e0[0] * e1[1] - e0[1] * e1[0],
        };
        const double det = cross01[0] * e2[0] + cross01[1] * e2[1] + cross01[2] * e2[2];
        const double n0 = std::sqrt(e0[0] * e0[0] + e0[1] * e0[1] + e0[2] * e0[2]);
        const double n1 = std::sqrt(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]);
        const double n2 = std::sqrt(e2[0] * e2[0] + e2[1] * e2[1] + e2[2] * e2[2]);
        const double denominator = n0 * n1 * n2;
        if (!(denominator > std::numeric_limits<double>::min()))
            return -1.0;

        minimum = std::min(minimum, det / denominator);
    }

    return std::isfinite(minimum) ? minimum : -1.0;
}


struct HexConversionStats
{
    vtkIdType hexCount = 0;
    vtkIdType invalidHexCount = 0;
    double minimumScaledJacobian = 1.0;
};

vtkSmartPointer<vtkUnstructuredGrid> convertTet4ToHex8(vtkUnstructuredGrid* tetGrid,
                                                       HexConversionStats* stats,
                                                       QString* errMsg)
{
    if (stats)
        *stats = HexConversionStats{};

    if (!tetGrid || !tetGrid->GetPoints() || tetGrid->GetNumberOfCells() <= 0)
    {
        setError(errMsg, QStringLiteral("No tetra mesh to convert to Hex8"));
        return nullptr;
    }

    auto hexGrid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    auto points = vtkSmartPointer<vtkPoints>::New();
    points->SetDataTypeToDouble();

    double p[3] = {};
    for (vtkIdType i = 0; i < tetGrid->GetNumberOfPoints(); ++i)
    {
        tetGrid->GetPoint(i, p);
        points->InsertNextPoint(p);
    }
    hexGrid->SetPoints(points);

    using EdgeKey = std::array<vtkIdType, 2>;
    using FaceKey = std::array<vtkIdType, 3>;

    std::unordered_map<EdgeKey, vtkIdType, IdArrayHash<2>> edgeMidpoints;
    std::unordered_map<FaceKey, vtkIdType, IdArrayHash<3>> faceCenters;
    edgeMidpoints.reserve(static_cast<std::size_t>(tetGrid->GetNumberOfCells()) * 3U);
    faceCenters.reserve(static_cast<std::size_t>(tetGrid->GetNumberOfCells()) * 2U);

    auto pointAverage = [&](const std::array<vtkIdType, 4>& ids, int count) -> vtkIdType
    {
        double q[3] = {};
        double sum[3] = {};
        for (int i = 0; i < count; ++i)
        {
            tetGrid->GetPoint(ids[i], q);
            sum[0] += q[0];
            sum[1] += q[1];
            sum[2] += q[2];
        }
        const double inv = 1.0 / static_cast<double>(count);
        return points->InsertNextPoint(sum[0] * inv, sum[1] * inv, sum[2] * inv);
    };

    auto edgeMidpoint = [&](vtkIdType a, vtkIdType b) -> vtkIdType
    {
        EdgeKey key = {std::min(a, b), std::max(a, b)};
        const auto it = edgeMidpoints.find(key);
        if (it != edgeMidpoints.end())
            return it->second;

        const vtkIdType id = pointAverage({key[0], key[1], 0, 0}, 2);
        edgeMidpoints.emplace(key, id);
        return id;
    };

    auto faceCenter = [&](vtkIdType a, vtkIdType b, vtkIdType c) -> vtkIdType
    {
        FaceKey key = {a, b, c};
        std::sort(key.begin(), key.end());
        const auto it = faceCenters.find(key);
        if (it != faceCenters.end())
            return it->second;

        const vtkIdType id = pointAverage({key[0], key[1], key[2], 0}, 3);
        faceCenters.emplace(key, id);
        return id;
    };

    auto matype = vtkSmartPointer<vtkIntArray>::New();
    matype->SetName("MATYPE");
    auto layer = vtkSmartPointer<vtkIntArray>::New();
    layer->SetName("LAYER");
    auto ketype = vtkSmartPointer<vtkIntArray>::New();
    ketype->SetName("KETYPE");
    auto elemId = vtkSmartPointer<vtkIntArray>::New();
    elemId->SetName("elem_id");
    auto srcPart = vtkSmartPointer<vtkIntArray>::New();
    srcPart->SetName("src_part");
    auto tail1 = vtkSmartPointer<vtkIntArray>::New();
    tail1->SetName("TAIL1");
    auto tail2 = vtkSmartPointer<vtkIntArray>::New();
    tail2->SetName("TAIL2");
    auto originalCellIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalCellIds->SetName("vtkOriginalCellIds");
    auto parentTetIds = vtkSmartPointer<vtkIdTypeArray>::New();
    parentTetIds->SetName("parent_tet_id");
    auto tetChildIndex = vtkSmartPointer<vtkIntArray>::New();
    tetChildIndex->SetName("tet_child_index");
    auto scaledJacobian = vtkSmartPointer<vtkDoubleArray>::New();
    scaledJacobian->SetName("MIN_SCALED_JACOBIAN");

    vtkIdType skipped = 0;
    vtkIdType invalid = 0;
    double globalMinScaledJacobian = 1.0;
    constexpr double kValidJacobianTolerance = 1e-12;

    for (vtkIdType cid = 0; cid < tetGrid->GetNumberOfCells(); ++cid)
    {
        vtkCell* cell = tetGrid->GetCell(cid);
        if (!cell || cell->GetCellType() != VTK_TETRA || cell->GetNumberOfPoints() != 4)
        {
            ++skipped;
            continue;
        }

        std::array<vtkIdType, 4> tet = {
            cell->GetPointId(0),
            cell->GetPointId(1),
            cell->GetPointId(2),
            cell->GetPointId(3),
        };

        if (std::abs(orient3d(points, tet[0], tet[1], tet[2], tet[3])) <=
            std::numeric_limits<double>::min())
        {
            ++invalid;
            continue;
        }

        const vtkIdType center = pointAverage(tet, 4);
        const int parentMatype =
            cellIntValue(tetGrid, "MATYPE", cid, kDefaultCalculationMatype);
        const int parentLayer =
            cellIntValue(tetGrid, "LAYER", cid, kDefaultConstructionLayer);
        const int parentSrcPart = cellIntValue(tetGrid, "src_part", cid, 0);
        const int parentTail1 = cellIntValue(tetGrid, "TAIL1", cid, 0);
        const int parentTail2 = cellIntValue(tetGrid, "TAIL2", cid, 0);

        for (int corner = 0; corner < 4; ++corner)
        {
            const vtkIdType v = tet[corner];
            std::array<vtkIdType, 3> other = {};
            int oi = 0;
            for (int i = 0; i < 4; ++i)
            {
                if (i != corner)
                    other[oi++] = tet[i];
            }

            if (orient3d(points, v, other[0], other[1], other[2]) < 0.0)
                std::swap(other[0], other[1]);

            vtkIdType hex[8] = {
                v,
                edgeMidpoint(v, other[0]),
                faceCenter(v, other[0], other[1]),
                edgeMidpoint(v, other[1]),
                edgeMidpoint(v, other[2]),
                faceCenter(v, other[0], other[2]),
                center,
                faceCenter(v, other[1], other[2]),
            };

            const double quality = minScaledJacobian(points, hex);
            if (!(quality > kValidJacobianTolerance))
            {
                ++invalid;
                continue;
            }

            const vtkIdType outputCellId =
                hexGrid->InsertNextCell(VTK_HEXAHEDRON, 8, hex);
            matype->InsertNextValue(parentMatype);
            layer->InsertNextValue(parentLayer);
            ketype->InsertNextValue(6);
            elemId->InsertNextValue(static_cast<int>(outputCellId) + 1);
            srcPart->InsertNextValue(parentSrcPart);
            tail1->InsertNextValue(parentTail1);
            tail2->InsertNextValue(parentTail2);
            originalCellIds->InsertNextValue(outputCellId);
            parentTetIds->InsertNextValue(cid);
            tetChildIndex->InsertNextValue(corner);
            scaledJacobian->InsertNextValue(quality);
            globalMinScaledJacobian = std::min(globalMinScaledJacobian, quality);
        }
    }

    if (hexGrid->GetNumberOfCells() <= 0)
    {
        setError(errMsg, QStringLiteral("Tet to Hex8 conversion found no valid Tet4 cells"));
        return nullptr;
    }

    if (skipped > 0)
    {
        setError(errMsg,
                 QStringLiteral("Tet to Hex8 requires a pure first-order Tet4 mesh; unsupported cells: %1")
                     .arg(skipped));
        return nullptr;
    }

    if (invalid > 0)
    {
        setError(errMsg,
                 QStringLiteral("Tet to Hex8 produced invalid or degenerate elements: %1. "
                                "The generated mesh was rejected.")
                     .arg(invalid));
        return nullptr;
    }

    // Preserve SMESH's native region metadata. Tet4 -> Hex8 splits native
    // boundary edges and triangles, so add the generated midpoint/face-centre
    // ids to their point sets for the child-edge/child-face mapping below.
    if (tetGrid->GetFieldData())
        hexGrid->GetFieldData()->DeepCopy(tetGrid->GetFieldData());
    if (auto* facets = vtkIntArray::SafeDownCast(
            hexGrid->GetFieldData()->GetArray("SmeshBoundaryFacets")))
    {
        for (vtkIdType tuple = 0; tuple < facets->GetNumberOfTuples(); ++tuple)
        {
            const int boundaryDimension = static_cast<int>(facets->GetComponent(tuple, 0));
            const int pointCount = static_cast<int>(facets->GetComponent(tuple, 2));
            if (boundaryDimension == 1 && pointCount == 2 &&
                facets->GetNumberOfComponents() >= 6)
            {
                const vtkIdType a = static_cast<vtkIdType>(facets->GetComponent(tuple, 3));
                const vtkIdType b = static_cast<vtkIdType>(facets->GetComponent(tuple, 4));
                const EdgeKey edge = {std::min(a, b), std::max(a, b)};
                const auto midpointIt = edgeMidpoints.find(edge);
                if (midpointIt != edgeMidpoints.end())
                {
                    facets->SetComponent(tuple, 2, 3);
                    facets->SetComponent(tuple, 5, midpointIt->second);
                }
                continue;
            }

            if (boundaryDimension != 2 || pointCount != 3 ||
                facets->GetNumberOfComponents() < 10)
                continue;

            const vtkIdType a = static_cast<vtkIdType>(facets->GetComponent(tuple, 3));
            const vtkIdType b = static_cast<vtkIdType>(facets->GetComponent(tuple, 4));
            const vtkIdType c = static_cast<vtkIdType>(facets->GetComponent(tuple, 5));
            const EdgeKey ab = {std::min(a, b), std::max(a, b)};
            const EdgeKey bc = {std::min(b, c), std::max(b, c)};
            const EdgeKey ca = {std::min(c, a), std::max(c, a)};
            FaceKey abc = {a, b, c};
            std::sort(abc.begin(), abc.end());

            const auto abIt = edgeMidpoints.find(ab);
            const auto bcIt = edgeMidpoints.find(bc);
            const auto caIt = edgeMidpoints.find(ca);
            const auto faceIt = faceCenters.find(abc);
            if (abIt == edgeMidpoints.end() || bcIt == edgeMidpoints.end() ||
                caIt == edgeMidpoints.end() || faceIt == faceCenters.end())
            {
                continue;
            }

            facets->SetComponent(tuple, 2, 7);
            facets->SetComponent(tuple, 6, abIt->second);
            facets->SetComponent(tuple, 7, bcIt->second);
            facets->SetComponent(tuple, 8, caIt->second);
            facets->SetComponent(tuple, 9, faceIt->second);
        }
    }

    addPointIdentityArrays(hexGrid);
    hexGrid->GetCellData()->AddArray(matype);
    hexGrid->GetCellData()->AddArray(layer);
    hexGrid->GetCellData()->AddArray(ketype);
    hexGrid->GetCellData()->AddArray(elemId);
    hexGrid->GetCellData()->AddArray(srcPart);
    hexGrid->GetCellData()->AddArray(tail1);
    hexGrid->GetCellData()->AddArray(tail2);
    hexGrid->GetCellData()->AddArray(originalCellIds);
    hexGrid->GetCellData()->AddArray(parentTetIds);
    hexGrid->GetCellData()->AddArray(tetChildIndex);
    hexGrid->GetCellData()->AddArray(scaledJacobian);

    if (stats)
    {
        stats->hexCount = hexGrid->GetNumberOfCells();
        stats->invalidHexCount = invalid;
        stats->minimumScaledJacobian = globalMinScaledJacobian;
    }

    return hexGrid;
}

QString nasCardName(int vtkType)
{
    switch (vtkType)
    {
    case VTK_TRIANGLE:
        return QStringLiteral("CTRIA3");
    case VTK_QUADRATIC_TRIANGLE:
        return QStringLiteral("CTRIA6");
    case VTK_QUAD:
    case VTK_QUADRATIC_LINEAR_QUAD:
        return QStringLiteral("CQUAD4");
    case VTK_QUADRATIC_QUAD:
        return QStringLiteral("CQUAD8");
    case VTK_TETRA:
    case VTK_QUADRATIC_TETRA:
        return QStringLiteral("CTETRA");
    case VTK_HEXAHEDRON:
        return QStringLiteral("CHEXA");
    case VTK_WEDGE:
        return QStringLiteral("CPENTA");
    case VTK_PYRAMID:
        return QStringLiteral("CPYRAM");
    default:
        return QString();
    }
}

int nasNodeCount(int vtkType, int available)
{
    switch (vtkType)
    {
    case VTK_TRIANGLE:
        return 3;
    case VTK_QUADRATIC_TRIANGLE:
        return std::min(available, 6);
    case VTK_QUAD:
        return 4;
    case VTK_QUADRATIC_QUAD:
        return std::min(available, 8);
    case VTK_QUADRATIC_LINEAR_QUAD:
        return 4;
    case VTK_TETRA:
        return 4;
    case VTK_QUADRATIC_TETRA:
        return std::min(available, 10);
    case VTK_HEXAHEDRON:
        return 8;
    case VTK_WEDGE:
        return 6;
    case VTK_PYRAMID:
        return 5;
    default:
        return 0;
    }
}

TopAbs_ShapeEnum shapeTypeForDimension(int dimension)
{
    return dimension == 1 ? TopAbs_EDGE : dimension == 2 ? TopAbs_FACE : TopAbs_SOLID;
}

bool prepareGeometryScope(SmeshMeshingRequest& request, const QDir& work,
                          QVector<int>& originalRegionIds, QMap<int,QMap<int,int>>& scopedIndices, QString* error)
{
    if (request.allGeometry) return true;
    if (request.geometryScope.isEmpty()) {
        setError(error, QStringLiteral("请至少选择一个网格几何对象。")); return false;
    }
    TopoDS_Shape original;
    if (QFileInfo(request.inputGeometryPath).suffix().compare("brep", Qt::CaseInsensitive) == 0) {
        if (!readCachedBrepShape(request.inputGeometryPath, original)) {
            setError(error, QStringLiteral("无法读取网格主几何。")); return false;
        }
    } else if (!loadStepShape(request.inputGeometryPath, original, error)) return false;
    TopTools_IndexedMapOfShape originalRegions;
    TopExp::MapShapes(original, shapeTypeForDimension(request.dimension), originalRegions);
    TopoDS_Compound scoped;
    BRep_Builder builder; builder.MakeCompound(scoped);
    QSet<int> used;
    for (const auto& entity : request.geometryScope) {
        const int id = entity.entityId;
        if (entity.dimension != request.dimension || id <= 0 || id > originalRegions.Extent()
            || used.contains(id)) {
            setError(error, QStringLiteral("所选网格几何编号无效或重复，请重新选择。")); return false;
        }
        used.insert(id);
        builder.Add(scoped, originalRegions(id));
        originalRegionIds.append(id);
    }
    for (int dim = 1; dim <= request.dimension; ++dim) {
        TopTools_IndexedMapOfShape full, selected;
        TopExp::MapShapes(original, shapeTypeForDimension(dim), full);
        TopExp::MapShapes(scoped, shapeTypeForDimension(dim), selected);
        for (int id = 1; id <= full.Extent(); ++id) {
            const int local = selected.FindIndex(full(id));
            if (local > 0) scopedIndices[dim][id] = local;
        }
    }
    const QString path = work.filePath("selected_geometry.brep");
    if (!BRepTools::Write(scoped, QFile::encodeName(path).constData())) {
        setError(error, QStringLiteral("无法准备所选网格几何。")); return false;
    }
    if (request.dimension == 2) {
        SurfaceDomainData::Definition sourceDomains, selected;
        QString message;
        if (!SurfaceDomainData::read(request.inputGeometryPath, originalRegions.Extent(), sourceDomains, message)) {
            setError(error, message); return false;
        }
        for (int index : originalRegionIds) {
            const int domain = sourceDomains.faceDomains.isEmpty() ? index : sourceDomains.faceDomains[index-1];
            selected.faceDomains.append(domain);
            selected.materialGroups[domain] = sourceDomains.materialGroups.value(domain, domain);
            selected.names[domain] = sourceDomains.names.value(domain);
        }
        if (!SurfaceDomainData::write(path, selected, message)) { setError(error, message); return false; }
    }
    request.inputGeometryPath = path;
    if (request.progress)
        request.progress(QStringLiteral("本次剖分几何：选中 %1 / %2 个区域。").arg(used.size()).arg(originalRegions.Extent()));
    return true;
}

} // namespace

bool SmeshMeshGenerator::writeVtk(vtkUnstructuredGrid* grid, const QString& fileName,
                                  QString* errMsg)
{
    if (!grid || grid->GetNumberOfCells() <= 0)
    {
        setError(errMsg, QStringLiteral("No generated mesh to write"));
        return false;
    }

    auto writer = vtkSmartPointer<vtkUnstructuredGridWriter>::New();
    writer->SetFileName(QFile::encodeName(fileName).constData());
    writer->SetInputData(grid);
    writer->SetFileTypeToBinary();
    if (!writer->Write())
    {
        setError(errMsg, QStringLiteral("Failed to write VTK mesh: %1").arg(fileName));
        return false;
    }
    return true;
}

bool SmeshMeshGenerator::writeNastran(vtkUnstructuredGrid* grid, const QString& fileName,
                                       QString* errMsg,
                                       const std::shared_ptr<std::atomic_bool>& cancelled)
{
    if (!grid || !grid->GetPoints() || grid->GetNumberOfCells() <= 0)
    {
        setError(errMsg, QStringLiteral("No generated mesh to write"));
        return false;
    }

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        setError(errMsg, QStringLiteral("Failed to open Nastran output: %1").arg(fileName));
        return false;
    }

    QTextStream out(&file);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(17);
    out << "$ Generated by SMESH\n";
    out << "BEGIN BULK\n";

    double p[3] = {};
    for (vtkIdType i = 0; i < grid->GetNumberOfPoints(); ++i)
    {
        if (cancelled && (i & 8191) == 0 && cancelled->load())
        {
            setError(errMsg, QStringLiteral("网格生成已取消。"));
            return false;
        }
        grid->GetPoint(i, p);
        out << "GRID," << (i + 1) << ",," << p[0] << "," << p[1] << "," << p[2] << "\n";
    }

    for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
    {
        if (cancelled && (cid & 8191) == 0 && cancelled->load())
        {
            setError(errMsg, QStringLiteral("网格生成已取消。"));
            return false;
        }
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;

        const QString card = nasCardName(cell->GetCellType());
        const int n = nasNodeCount(cell->GetCellType(), static_cast<int>(cell->GetNumberOfPoints()));
        if (card.isEmpty() || n <= 0)
            continue;

        out << card << "," << (cid + 1) << ",1";
        for (int i = 0; i < n; ++i) {
            if (i >= 6 && (i - 6) % 8 == 0) out << "\n+";
            out << "," << (cell->GetPointId(i) + 1);
        }
        out << "\n";
    }

    out << "ENDDATA\n";
    return true;
}

namespace
{
std::mutex nativeCancellationMutex;
std::shared_ptr<std::atomic_bool> nativeCancellationOwner;
using NativeCancel = void (*)();
NativeCancel nativeCancelRequest = nullptr;

class NativeCancellationBinding
{
public:
    NativeCancellationBinding(QLibrary& library, const std::shared_ptr<std::atomic_bool>& owner)
    {
        const std::lock_guard<std::mutex> lock(nativeCancellationMutex);
        nativeCancellationOwner = owner;
        nativeCancelRequest = reinterpret_cast<NativeCancel>(library.resolve("cae_smesh_request_cancel"));
        if (owner && owner->load()) {
            if (nativeCancelRequest)
                nativeCancelRequest();
        } else if (auto reset = reinterpret_cast<NativeCancel>(library.resolve("cae_smesh_reset_cancel"))) {
            reset();
        }
    }

    ~NativeCancellationBinding()
    {
        const std::lock_guard<std::mutex> lock(nativeCancellationMutex);
        nativeCancellationOwner.reset();
        nativeCancelRequest = nullptr;
    }
};
}

void SmeshMeshGenerator::requestCancellation(const std::shared_ptr<std::atomic_bool>& cancelled)
{
    if (!cancelled || cancelled->exchange(true))
        return;
    const std::lock_guard<std::mutex> lock(nativeCancellationMutex);
    if (cancelled == nativeCancellationOwner && nativeCancelRequest)
        nativeCancelRequest();
}

bool SmeshMeshGenerator::generate(const SmeshMeshingRequest& originalRequest, SmeshMeshingResult* result,
                                 QString* errMsg)
{
    if (!originalRequest.conformalizeRegions &&
        originalRequest.dimension == 3 &&
        !originalRequest.previewAutomaticPlan &&
        originalRequest.workflow.computeSubmeshUuid.isEmpty() &&
        originalRequest.workflow.partitions.isEmpty() &&
        originalRequest.workflow.sweeps.isEmpty() &&
        elementTypeForDimension(originalRequest.dimension, originalRequest.elemType) != kElemTypeHex8FromTet)
    {
        int dim3SubmeshCount = 0;
        for (const auto& sub : originalRequest.workflow.submeshes) {
            if (sub.dimension == 3 && !sub.entities.isEmpty())
                ++dim3SubmeshCount;
        }
        if (dim3SubmeshCount >= 1) {
            bool handled = false;
            const bool ok = generateStagedByDomains(originalRequest, result, errMsg, &handled);
            if (handled)
                return ok;
        }
    }
    return generateSinglePass(originalRequest, result, errMsg);
}

bool SmeshMeshGenerator::generateStagedByDomains(const SmeshMeshingRequest& originalRequest,
                                                  SmeshMeshingResult* result,
                                                  QString* errMsg,
                                                  bool* handled)
{
    if (handled) *handled = false;
    if (errMsg) errMsg->clear();
    if (result) *result = {};

    const auto isCancelled = [&] {
        return originalRequest.cancelled && originalRequest.cancelled->load();
    };
    if (isCancelled()) {
        setError(errMsg, QStringLiteral("网格生成已取消。"));
        if (handled) *handled = true;
        return false;
    }

    QVector<int> activeSolidIds;
    QSet<int> activeSolidSet;
    const bool hasIndexMap = QFileInfo::exists(originalRequest.inputGeometryPath + QStringLiteral(".shape-index.json"));
    SmeshShapeIndexMap shapeIndexMap;
    if (hasIndexMap)
        shapeIndexMap = SmeshShapeIndexMap::load(originalRequest.inputGeometryPath);

    TopoDS_Shape sourceShape;
    auto ensureSourceShapeLoaded = [&]() -> bool {
        if (!sourceShape.IsNull())
            return true;
        QString loadErr;
        if (QFileInfo(originalRequest.inputGeometryPath).suffix().compare(QStringLiteral("brep"), Qt::CaseInsensitive) == 0) {
            if (!readCachedBrepShape(originalRequest.inputGeometryPath, sourceShape))
                return false;
        } else if (!loadStepShape(originalRequest.inputGeometryPath, sourceShape, &loadErr)) {
            return false;
        }
        return !sourceShape.IsNull();
    };

    if (!originalRequest.allGeometry && !originalRequest.geometryScope.isEmpty()) {
        for (const auto& ref : originalRequest.geometryScope) {
            if (ref.dimension == 3 && ref.entityId > 0 && !activeSolidSet.contains(ref.entityId)) {
                activeSolidSet.insert(ref.entityId);
                activeSolidIds.push_back(ref.entityId);
            }
        }
    } else if (hasIndexMap && shapeIndexMap.valid() && shapeIndexMap.uiCount(3) > 0) {
        const int count = shapeIndexMap.uiCount(3);
        activeSolidIds.reserve(count);
        for (int id = 1; id <= count; ++id) {
            activeSolidSet.insert(id);
            activeSolidIds.push_back(id);
        }
    } else if (ensureSourceShapeLoaded()) {
        TopTools_IndexedMapOfShape solids;
        TopExp::MapShapes(sourceShape, TopAbs_SOLID, solids);
        activeSolidIds.reserve(solids.Extent());
        for (int id = 1; id <= solids.Extent(); ++id) {
            activeSolidSet.insert(id);
            activeSolidIds.push_back(id);
        }
    }
    if (activeSolidIds.isEmpty())
        return false;

    struct DomainBatch {
        QString name;
        QString submeshUuid;
        QVector<int> solidIds;
    };
    QVector<DomainBatch> batches;
    QSet<int> assignedSolids;
    for (const auto& sub : originalRequest.workflow.submeshes) {
        if (sub.dimension != 3 || sub.entities.isEmpty())
            continue;
        DomainBatch batch;
        batch.name = sub.name.trimmed().isEmpty() ? QStringLiteral("体网格域") : sub.name;
        batch.submeshUuid = sub.uuid;
        for (const auto& ent : sub.entities) {
            if (ent.dimension != 3) {
                return false; // Let single-pass validate malformed submesh dimension.
            }
            if (!activeSolidSet.contains(ent.entityId))
                continue;
            if (assignedSolids.contains(ent.entityId)) {
                return false; // Duplicate ownership across domains: let single-pass report exact conflict.
            }
            assignedSolids.insert(ent.entityId);
            batch.solidIds.push_back(ent.entityId);
        }
        if (!batch.solidIds.isEmpty())
            batches.push_back(std::move(batch));
    }

    QVector<int> remainder;
    for (int id : activeSolidIds) {
        if (!assignedSolids.contains(id))
            remainder.push_back(id);
    }
    if (!remainder.isEmpty()) {
        batches.push_back({QStringLiteral("其余未分组区域"), QString(), std::move(remainder)});
    }
    if (batches.size() < 2)
        return false;

    const bool hasLowerDimensionalSettings =
        std::any_of(originalRequest.localSizeControls.cbegin(), originalRequest.localSizeControls.cend(),
                    [](const auto& control) { return control.dimension < 3; }) ||
        std::any_of(originalRequest.workflow.submeshes.cbegin(), originalRequest.workflow.submeshes.cend(),
                    [](const auto& sub) { return sub.dimension < 3; });
    const auto shapeIndex = [&](int dimension, int uiId) {
        return hasIndexMap && shapeIndexMap.valid() ? shapeIndexMap.requireIndex(dimension, uiId) : uiId;
    };
    TopTools_IndexedMapOfShape fullSolids, fullFaces, fullEdges;
    if (hasLowerDimensionalSettings) {
        if (!ensureSourceShapeLoaded())
            return false;
        TopExp::MapShapes(sourceShape, TopAbs_SOLID, fullSolids);
        TopExp::MapShapes(sourceShape, TopAbs_FACE, fullFaces);
        TopExp::MapShapes(sourceShape, TopAbs_EDGE, fullEdges);
        for (const auto& sub : originalRequest.workflow.submeshes) {
            if (sub.dimension >= 3)
                continue;
            if (sub.dimension < 1 || sub.entities.isEmpty())
                return false;
            const int count = sub.dimension == 2 ? fullFaces.Extent() : fullEdges.Extent();
            for (const auto& entity : sub.entities) {
                const int index = shapeIndex(sub.dimension, entity.entityId);
                if (entity.dimension != sub.dimension || index < 1 || index > count)
                    return false;
            }
        }
    }
    if (handled) *handled = true;

    if (originalRequest.progress) {
        originalRequest.progress(
            QStringLiteral("共 %1 组区域，将分批划分并自动合并（总计 %2 个体）。")
                .arg(batches.size()).arg(activeSolidIds.size()));
    }

    vtkSmartPointer<vtkUnstructuredGrid> mergedGrid;
    SmeshAutoPlan combinedPlan;
    double minJacobian = 1.0;
    int appliedLocalControls = 0;
    int nativeSubmeshCount = 0;
    QStringList retryReasons;

    for (int bi = 0; bi < batches.size(); ++bi) {
        if (isCancelled()) {
            setError(errMsg, QStringLiteral("网格生成已取消。"));
            return false;
        }
        const auto& batch = batches[bi];
        if (originalRequest.progress) {
            originalRequest.progress(
                QStringLiteral("正在划分第 %1/%2 组区域「%3」（含 %4 个体）…")
                    .arg(bi + 1).arg(batches.size()).arg(batch.name).arg(batch.solidIds.size()));
        }

        QElapsedTimer batchTimer;
        batchTimer.start();

        SmeshMeshingRequest batchReq = originalRequest;
        batchReq.allGeometry = false;
        batchReq.exportVtk = false;
        batchReq.exportNas = false;
        batchReq.vtkPath.clear();
        batchReq.nasPath.clear();
        batchReq.geometryScope.clear();
        QSet<int> batchSolidSet;
        for (int sid : batch.solidIds) {
            batchSolidSet.insert(sid);
            batchReq.geometryScope.push_back({3, sid, 0});
        }

        QSet<int> ownedEdges, ownedFaces;
        for (int uiId : batch.solidIds) {
            const int index = shapeIndex(3, uiId);
            if (index < 1 || index > fullSolids.Extent())
                continue;
            TopTools_IndexedMapOfShape subFaces, subEdges;
            TopExp::MapShapes(fullSolids(index), TopAbs_FACE, subFaces);
            TopExp::MapShapes(fullSolids(index), TopAbs_EDGE, subEdges);
            for (int f = 1; f <= subFaces.Extent(); ++f)
                ownedFaces.insert(fullFaces.FindIndex(subFaces(f)));
            for (int e = 1; e <= subEdges.Extent(); ++e)
                ownedEdges.insert(fullEdges.FindIndex(subEdges(e)));
        }
        const auto belongsToBatch = [&](int dimension, int uiId) {
            if (dimension == 3)
                return batchSolidSet.contains(uiId);
            const int index = shapeIndex(dimension, uiId);
            return (dimension == 2 && ownedFaces.contains(index)) ||
                   (dimension == 1 && ownedEdges.contains(index));
        };

        // Keep standalone face/edge settings as well as children of the batch's volume node.
        batchReq.workflow.submeshes.clear();
        QSet<QString> keptUuids{batchReq.workflow.meshUuid};
        QHash<QString, QSet<int>> keptFaceEdges;
        for (auto sub : originalRequest.workflow.submeshes) {
            const auto parent = sub.parentUuid.isEmpty() ? batchReq.workflow.meshUuid : sub.parentUuid;
            if ((sub.dimension == 3 && sub.uuid != batch.submeshUuid) || !keptUuids.contains(parent))
                continue;
            const auto parentEdges = keptFaceEdges.constFind(parent);
            sub.entities.removeIf([&](const auto& entity) {
                return !belongsToBatch(entity.dimension, entity.entityId) ||
                    (entity.dimension == 1 && parentEdges != keptFaceEdges.cend() &&
                     !parentEdges->contains(shapeIndex(1, entity.entityId)));
            });
            if (sub.entities.isEmpty())
                continue;
            sub.entityIds.clear();
            for (const auto& entity : sub.entities)
                sub.entityIds.push_back(entity.entityId);
            if (sub.dimension == 2) {
                auto& edges = keptFaceEdges[sub.uuid];
                for (const auto& entity : sub.entities) {
                    TopTools_IndexedMapOfShape faceEdges;
                    TopExp::MapShapes(fullFaces(shapeIndex(2, entity.entityId)), TopAbs_EDGE, faceEdges);
                    for (int e = 1; e <= faceEdges.Extent(); ++e)
                        edges.insert(fullEdges.FindIndex(faceEdges(e)));
                }
            }
            keptUuids.insert(sub.uuid);
            batchReq.workflow.submeshes.push_back(std::move(sub));
        }

        // Filter regional methods & exclusions to batch solids.
        batchReq.workflow.regionalMethods.clear();
        for (const auto& rm : originalRequest.workflow.regionalMethods) {
            if (batchSolidSet.contains(rm.volume.entityId))
                batchReq.workflow.regionalMethods.push_back(rm);
        }
        batchReq.autoDecomposeExcluded.clear();
        for (const auto& excl : originalRequest.autoDecomposeExcluded) {
            if (excl.dimension != 3 || batchSolidSet.contains(excl.entityId))
                batchReq.autoDecomposeExcluded.push_back(excl);
        }

        batchReq.localSizeControls.clear();
        for (const auto& ctrl : originalRequest.localSizeControls) {
            if (belongsToBatch(ctrl.dimension, ctrl.entityId))
                batchReq.localSizeControls.push_back(ctrl);
        }

        SmeshMeshingResult batchRes;
        QString batchErr;
        if (!generateSinglePass(batchReq, &batchRes, &batchErr)) {
            setError(errMsg, isCancelled()
                ? QStringLiteral("网格生成已取消。")
                : QStringLiteral("分域「%1」划分失败：%2").arg(batch.name, batchErr));
            return false;
        }
        if (isCancelled()) {
            setError(errMsg, QStringLiteral("网格生成已取消。"));
            return false;
        }

        QString mergeErr;
        mergedGrid = SmeshGridMerger::mergeBySrcPart(mergedGrid, batchRes.grid, batchSolidSet, &mergeErr,
                                                   SmeshGridMerger::MaterialMode::AssignByRegion);
        if (!mergedGrid) {
            setError(errMsg, QStringLiteral("合并分域「%1」网格失败：%2").arg(batch.name, mergeErr));
            return false;
        }

        minJacobian = std::min(minJacobian, batchRes.minScaledJacobian);
        appliedLocalControls += batchRes.appliedLocalControlCount;
        nativeSubmeshCount += batchRes.nativeSubmeshCount;
        combinedPlan.reusedAnalyses += batchRes.automaticPlan.reusedAnalyses;
        combinedPlan.elapsedMs += batchRes.automaticPlan.elapsedMs;
        for (const auto& reg : batchRes.automaticPlan.regions)
            combinedPlan.regions.push_back(reg);
        if (!batchRes.automaticPlan.retryReason.isEmpty())
            retryReasons.push_back(batchRes.automaticPlan.retryReason);

        if (originalRequest.progress) {
            originalRequest.progress(
                QStringLiteral("第 %1/%2 组区域「%3」完成：新增 %4 个体单元。")
                    .arg(bi + 1).arg(batches.size()).arg(batch.name)
                    .arg(batchRes.volumeElementCount));
        }
    }

    if (!mergedGrid || mergedGrid->GetNumberOfCells() <= 0) {
        setError(errMsg, QStringLiteral("分域调度未生成任何有效网格单元。"));
        return false;
    }

    if (originalRequest.exportVtk && !originalRequest.vtkPath.isEmpty() &&
        !writeVtk(mergedGrid, originalRequest.vtkPath, errMsg))
        return false;
    if (isCancelled()) {
        setError(errMsg, QStringLiteral("网格生成已取消。"));
        return false;
    }
    if (originalRequest.exportNas && !originalRequest.nasPath.isEmpty() &&
        !writeNastran(mergedGrid, originalRequest.nasPath, errMsg, originalRequest.cancelled))
        return false;

    if (result) {
        SmeshMeshingResult out;
        out.grid = mergedGrid;
        out.pointCount = static_cast<int>(mergedGrid->GetNumberOfPoints());
        out.volumeElementCount = static_cast<int>(mergedGrid->GetNumberOfCells());
        SmeshGridMerger::countCellTypes(mergedGrid, out.hexahedra, out.tetrahedra, out.prisms, out.pyramids);
        if (auto* facets = mergedGrid->GetFieldData()->GetArray("SmeshBoundaryFacets")) {
            for (vtkIdType i = 0; i < facets->GetNumberOfTuples(); ++i)
                if (static_cast<int>(facets->GetComponent(i, 0)) == 2)
                    ++out.surfaceElementCount;
        }
        QSet<int> uniqueRegions;
        if (auto* srcPart = mergedGrid->GetCellData()->GetArray("src_part")) {
            for (vtkIdType i = 0; i < srcPart->GetNumberOfTuples(); ++i) {
                const int sp = static_cast<int>(srcPart->GetTuple1(i));
                if (sp > 0) uniqueRegions.insert(sp);
            }
        }
        out.regionCount = uniqueRegions.size();
        out.sourceRegionCount = activeSolidIds.size();
        out.conformalRegionCount = activeSolidIds.size();
        out.conformalized = false;
        out.appliedLocalControlCount = appliedLocalControls;
        out.nativeSubmeshCount = nativeSubmeshCount;
        out.minScaledJacobian = minJacobian;
        if (!retryReasons.isEmpty())
            combinedPlan.retryReason = retryReasons.join(QLatin1Char('\n'));
        out.automaticPlan = std::move(combinedPlan);
        *result = std::move(out);
    }
    return true;
}

bool SmeshMeshGenerator::generateSinglePass(const SmeshMeshingRequest& originalRequest, SmeshMeshingResult* result,
                                            QString* errMsg)
{
    SmeshMeshingResult local;
    QString localError;
    auto* output = result ? result : &local;
    auto* error = errMsg ? errMsg : &localError;
    QSet<int> excludedMappedSolids;
    QSet<int> triangleSweepSolids;
    QSet<int> excludedSweepSolids;
    QStringList retryReasons;
    constexpr int kMaxFallbackRounds = 6;
    bool firstAttempt = true;
    bool directTetFallback = false;
    SmeshAutoPlan baselinePlan;

    for (int round = 0; round < kMaxFallbackRounds; ++round) {
        bool retryWithTet = false;
        bool roundDirectTet = false;
        QSet<int> failedSolids;
        const bool ok = generateOnce(originalRequest, output, error, &retryWithTet,
                                     excludedMappedSolids, excludedSweepSolids, &failedSolids,
                                     true, triangleSweepSolids, &roundDirectTet);
        if (firstAttempt) {
            baselinePlan = output->automaticPlan;
            firstAttempt = false;
        }
        if (ok) {
            if (!retryReasons.isEmpty())
                output->automaticPlan.retryReason = retryReasons.join(QLatin1Char('\n'));
            return true;
        }
        if (roundDirectTet) {
            directTetFallback = true;
            break;
        }
        if (!retryWithTet || (originalRequest.cancelled && originalRequest.cancelled->load()))
            return false;

        retryReasons.push_back(*error);
        const bool skipTriangleSweepRetry =
            error->contains(QStringLiteral("Native sweep cap topology mismatch"), Qt::CaseInsensitive) ||
            error->contains(QStringLiteral("Prism_3D native geometry applicability check rejected"), Qt::CaseInsensitive);
        int newlyTriangleRetried = 0;
        int newlyDowngradedToTet = 0;
        const auto& currentRegions = output->automaticPlan.regions;
        for (const int failedId : failedSolids) {
            for (const auto& reg : currentRegions) {
                if (reg.solidIndex != failedId) continue;
                if (reg.requiredMethod) {
                    *error += QStringLiteral("\n几何体 %1 已显式指定算法，未执行四面体回退。").arg(reg.regionId);
                    return false;
                }
                if (reg.method == SmeshAutoMethod::MappedHex &&
                    !excludedMappedSolids.contains(failedId)) {
                    excludedMappedSolids.insert(failedId);
                    ++newlyDowngradedToTet;
                } else if (reg.method == SmeshAutoMethod::Sweep &&
                           !skipTriangleSweepRetry &&
                           !triangleSweepSolids.contains(failedId)) {
                    triangleSweepSolids.insert(failedId);
                    ++newlyTriangleRetried;
                } else if ((reg.method == SmeshAutoMethod::Sweep || reg.method == SmeshAutoMethod::RadialPrism) &&
                           !excludedSweepSolids.contains(failedId)) {
                    excludedSweepSolids.insert(failedId);
                    ++newlyDowngradedToTet;
                }
            }
        }
        if (newlyTriangleRetried == 0 && newlyDowngradedToTet == 0)
            break;
        if (originalRequest.progress) {
            if (newlyDowngradedToTet > 0) {
                originalRequest.progress(
                    QStringLiteral("有 %1 个区域第 %2 次尝试未完成结构化/扫掠，已将其回退为四面体并保留其余区域。")
                        .arg(newlyDowngradedToTet).arg(round + 1));
            } else {
                originalRequest.progress(
                    QStringLiteral("有 %1 个扫掠区域第 %2 次尝试四边形起始面未通过，正在切换三角形起始面重试…")
                        .arg(newlyTriangleRetried).arg(round + 1));
            }
        }
    }

    // A whole-model Tet retry would silently violate an explicitly required regional algorithm.
    if (!directTetFallback &&
        (!originalRequest.workflow.regionalMethods.isEmpty() ||
         std::any_of(originalRequest.workflow.submeshes.cbegin(), originalRequest.workflow.submeshes.cend(),
                     [](const auto& sub) { return sub.dimension == 3 && sub.algorithmMode >= SmeshMeshOptions::MappedHex; }))) {
        *error += QStringLiteral("\n存在指定结构化/扫掠算法的区域，未执行整体四面体回退。请查看自动规划或调整区域算法。");
        return false;
    }
    const QString sweepError = *error;
    SmeshAutoPlan plan = output->automaticPlan.regions.isEmpty() ? baselinePlan : output->automaticPlan;
    if (originalRequest.progress && directTetFallback)
        originalRequest.progress(QStringLiteral("检测到扫掠-四面体大面积共面高风险，正切换纯四面体生成…"));
    else if (originalRequest.progress && !sweepError.isEmpty())
        originalRequest.progress(QStringLiteral("部分区域扫掠未通过，正在切回四面体重新划分…"));
    if (!generateOnce(originalRequest, output, error, nullptr, {}, {}, nullptr, false)) {
        output->automaticPlan = std::move(plan);
        *error = directTetFallback
            ? QStringLiteral("纯四面体生成失败：%1").arg(*error)
            : QStringLiteral("自动扫掠失败：%1\n四面体回退失败：%2").arg(sweepError, *error);
        return false;
    }
    if (!sweepError.isEmpty())
        retryReasons.push_back(sweepError);
    if (!retryReasons.isEmpty())
        plan.retryReason = retryReasons.join(QLatin1Char('\n'));
    for (auto& region : plan.regions) {
        if (region.method != SmeshAutoMethod::Sweep && region.method != SmeshAutoMethod::MappedHex &&
            region.method != SmeshAutoMethod::RadialPrism)
            continue;
        region.method = SmeshAutoMethod::Tetrahedron;
        region.reason = directTetFallback
            ? QStringLiteral("扫掠-四面体共面高风险，已改用纯四面体。")
            : QStringLiteral("已回退到四面体。");
    }
    output->automaticPlan = std::move(plan);
    return true;
}

bool SmeshMeshGenerator::generateOnce(const SmeshMeshingRequest& originalRequest, SmeshMeshingResult* result,
                                     QString* errMsg, bool* retryWithTet,
                                     const QSet<int>& excludedMappedSolids,
                                     const QSet<int>& excludedSweepSolids,
                                     QSet<int>* failedSolidsOut,
                                     bool enableAutoDecompose,
                                     const QSet<int>& triangleSweepSolids,
                                     bool* directTetFallbackOut)
{
    SmeshMeshingRequest request = originalRequest;
    request.elemType = elementTypeForDimension(request.dimension, request.elemType);
    static std::mutex generationMutex;
    const std::lock_guard<std::mutex> guard(generationMutex);
    QElapsedTimer preparation;
    preparation.start();
    if (errMsg) errMsg->clear();
    if (result) *result = {};
    const auto cancelled = [&] {
        if (!request.cancelled || !request.cancelled->load())
            return false;
        setError(errMsg, QStringLiteral("网格生成已取消。"));
        return true;
    };
    if (cancelled()) return false;
    try {
        if ((request.previewAutomaticPlan && !request.automaticSweep) ||
            (request.automaticSweep && (request.dimension != 3 || request.elemType != 3 ||
                request.elementOrder != 1 || !request.workflow.computeSubmeshUuid.isEmpty()))) {
            setError(errMsg, QStringLiteral("自动扫掠适用于完整的三维一阶网格任务。"));
            return false;
        }
        for (const auto& sub : request.workflow.submeshes) {
            if (sub.algorithmMode < SmeshMeshOptions::Inherit ||
                sub.algorithmMode > (sub.dimension == 3 ? SmeshMeshOptions::RadialSweep : SmeshMeshOptions::ForceTet)) {
                setError(errMsg, QStringLiteral("区域网格算法设置无效。")); return false;
            }
            if (sub.dimension == 3 && sub.algorithmMode >= SmeshMeshOptions::MappedHex && !request.automaticSweep) {
                setError(errMsg, QStringLiteral("“%1”指定了结构化/扫掠算法，请将整体剖分算法设为自动（六面体优先）。").arg(sub.name));
                return false;
            }
            if (sub.dimension == 3 && sub.algorithmMode >= SmeshMeshOptions::MappedHex && !sub.surfaceSizing) {
                setError(errMsg, QStringLiteral("“%1”的指定算法需要作用范围为表面及内部。").arg(sub.name));
                return false;
            }
        }
        for (const auto& rm : request.workflow.regionalMethods) {
            if (rm.algorithmMode < SmeshMeshOptions::MappedHex || rm.algorithmMode > SmeshMeshOptions::RadialSweep) {
                setError(errMsg, QStringLiteral("区域算法设置无效。")); return false;
            }
            if (!request.automaticSweep) {
                setError(errMsg, QStringLiteral("区域“%1”指定了结构化/扫掠算法，请将整体剖分算法设为自动（六面体优先）。")
                    .arg(rm.name.isEmpty() ? QStringLiteral("几何体 %1").arg(rm.volumeUiId) : rm.name));
                return false;
            }
            if (rm.maxSize > 0.0 && !std::isfinite(rm.maxSize)) {
                setError(errMsg, QStringLiteral("区域算法的局部尺寸参数无效。")); return false;
            }
        }
        if (!QFileInfo::exists(request.inputGeometryPath)) {
            setError(errMsg, QStringLiteral("几何文件不存在：%1").arg(request.inputGeometryPath)); return false;
        }
        if ((request.dimension != 2 && request.dimension != 3) ||
            !std::isfinite(request.lenMin) || !std::isfinite(request.lenMax) ||
            request.lenMin < 0 || request.lenMax <= 0 || request.lenMin > request.lenMax ||
            !std::isfinite(request.fineness) || request.fineness < 0 || request.fineness > 1 ||
            request.nativeFineness < -1 || request.nativeFineness > 5 ||
            !std::isfinite(request.growthRate) || request.growthRate <= 0 || request.growthRate > 1 ||
            !std::isfinite(request.segmentsPerEdge) || request.segmentsPerEdge <= 0 ||
            !std::isfinite(request.segmentsPerRadius) || request.segmentsPerRadius <= 0 ||
            !std::isfinite(request.tolerance) || request.tolerance <= 0 ||
            (request.elementOrder != 1 && request.elementOrder != 2) ||
            (request.dimension == 2 && request.elemType != 1 && request.elemType != 2) ||
            (request.dimension == 3 && request.elemType != 3 && request.elemType != kElemTypeHex8FromTet) ||
            (request.elemType == kElemTypeHex8FromTet && request.elementOrder != 1)) {
            setError(errMsg, QStringLiteral("网格维度、单元类型或尺寸参数无效。")); return false;
        }
        QHash<int, int> uiSolidIds;
        if (QFileInfo::exists(request.inputGeometryPath + QStringLiteral(".shape-index.json"))) {
            const auto map = SmeshShapeIndexMap::load(request.inputGeometryPath);
            if (!map.valid()) { setError(errMsg,map.error());return false; }
            if (request.automaticSweep) {
                for (int uiId = 1; uiId <= map.uiCount(3); ++uiId) {
                    const int index = map.requireIndex(3, uiId);
                    if (index > 0 && !uiSolidIds.contains(index)) uiSolidIds.insert(index, uiId);
                }
            }
            auto translate = [&](int dim,int& id) {
                id = map.requireIndex(dim,id);
                return id > 0;
            };
            for (auto& scope : request.geometryScope)
                if (!translate(scope.dimension,scope.entityId)) { setError(errMsg,QStringLiteral("所选几何不在导出的拓扑索引中。"));return false; }
            for (auto& control : request.localSizeControls)
                if (!translate(control.dimension,control.entityId)) { setError(errMsg,QStringLiteral("局部尺寸的几何编号已失效。"));return false; }
            for (auto& sub : request.workflow.submeshes)
                for (auto& entity : sub.entities)
                    if (!translate(entity.dimension,entity.entityId)) { setError(errMsg,QStringLiteral("子网格的几何编号已失效。"));return false; }
            for (auto& sweep : request.workflow.sweeps) {
                if (sweep.partitionRegion) continue;
                if (!translate(3,sweep.volume.entityId) || !translate(2,sweep.source.entityId)
                    || !translate(2,sweep.target.entityId)) { setError(errMsg,QStringLiteral("扫掠几何编号已失效。"));return false; }
            }
            for (auto& rule : request.workflow.partitions)
                if (rule.targetVolumeUiId > 0 && !translate(3,rule.target.entityId)) { setError(errMsg,QStringLiteral("分块目标几何编号已失效。"));return false; }
        }
        QTemporaryDir work;
        if (!work.isValid()) { setError(errMsg, QStringLiteral("无法创建网格临时目录。")); return false; }
        QVector<int> scopedOriginalRegions;
        QMap<int,QMap<int,int>> scopedIndices;
        if (!prepareGeometryScope(request, QDir(work.path()), scopedOriginalRegions, scopedIndices, errMsg)) return false;
        QTemporaryFile conformalBrep;
        ConformalGeometryInfo info;
        SmeshMeshingRequest prepared=request;
        SmeshOccPartitioner::Result partition;
        const bool partitioned=std::any_of(request.workflow.partitions.cbegin(),request.workflow.partitions.cend(),
            [](const SmeshPartitionSettings& rule){return rule.enabled;});
        if(partitioned) {
            if(request.dimension!=3){setError(errMsg,QStringLiteral("扫掠分块只支持三维体网格。"));return false;}
            SmeshOccPartitioner::Settings cutting;cutting.inputStepPath=request.inputGeometryPath;
            cutting.outputBrepPath=work.filePath("partition.brep");cutting.tolerance=request.tolerance;
            cutting.rules=request.workflow.partitions;
            // Resolve UI IDs against the exported model before binding cutters.
            TopoDS_Shape original;
            if(QFileInfo(request.inputGeometryPath).suffix().compare("brep",Qt::CaseInsensitive)==0) {
                if(!readCachedBrepShape(request.inputGeometryPath, original)) {
                    setError(errMsg,QStringLiteral("无法读取扫掠分块的原始几何。"));return false;
                }
            } else if(!loadStepShape(request.inputGeometryPath,original,errMsg))return false;
            TopTools_IndexedMapOfShape originals;TopExp::MapShapes(original,TopAbs_SOLID,originals);
            for(auto& rule:cutting.rules)if(rule.enabled&&rule.targetVolumeUiId>0) {
                const int id = request.allGeometry ? rule.target.entityId
                    : scopedIndices.value(3).value(rule.target.entityId);
                if(id <= 0 || id > originals.Extent()) {
                    setError(errMsg,QStringLiteral("分块目标实体编号已失效，请重新选择。"));return false;
                }
                rule.targetVolumeUiId=id;
            }
            partition=SmeshOccPartitioner::partition(cutting,request.progress);
            prepared.inputGeometryPath=partition.brepPath;
            prepared.conformalizeRegions=request.conformalizeRegions;
        }
        if (!prepareConformalGeometry(prepared, conformalBrep, info, errMsg)) return false;
        if(partitioned) {
            info.partitionShape=info.controlShape;
            const bool wasProcessed=info.processed;
            for(int dim=1;dim<=3;++dim) {
                TopTools_IndexedMapOfShape shapes;TopExp::MapShapes(info.partitionShape,shapeTypeForDimension(dim),shapes);
                for(int i=1;i<=shapes.Extent();++i)
                    info.partitionImages[dim][i]=wasProcessed?info.controlImages[dim].value(i):QVector<int>{i};
                info.controlImages[dim].clear();
                for(auto it=partition.controlImages[dim].cbegin();it!=partition.controlImages[dim].cend();++it) {
                    auto& images=info.controlImages[dim][it.key()];
                    for(int child:it.value())for(int finalId:info.partitionImages[dim].value(child))
                        if(!images.contains(finalId))images.push_back(finalId);
                }
            }
            TopTools_IndexedMapOfShape solids;TopExp::MapShapes(info.meshShape,TopAbs_SOLID,solids);
            info.solidDomains.fill(0,solids.Extent());
            for(const auto& region:partition.regions) {
                info.partitionOwners[region.index]=region.originalSolidId;
                for(int finalId:info.partitionImages[3].value(region.index)) {
                    int& owner=info.solidDomains[finalId-1];
                    if(owner&&owner!=region.originalSolidId){setError(errMsg,QStringLiteral("分块后原始实体发生重叠，无法保留材料分区。"));return false;}
                    owner=region.originalSolidId;
                }
            }
            info.controlShape=partition.originalShape;info.sourceRegionCount=partition.originalSolidCount;
            info.processed=true;
        }
        if (info.meshShape.IsNull()) { setError(errMsg, QStringLiteral("没有可用于网格划分的几何面或实体。")); return false; }
        if (!request.allGeometry && request.dimension == 3) {
            if (!info.solidDomains.isEmpty()) {
                for (int& domain : info.solidDomains) domain = scopedOriginalRegions.value(domain - 1, 0);
            } else {
                TopTools_IndexedMapOfShape solids; TopExp::MapShapes(info.meshShape, TopAbs_SOLID, solids);
                info.solidDomains.fill(0, solids.Extent());
                for (int i = 0; i < scopedOriginalRegions.size(); ++i) {
                    const QVector<int> images = info.processed ? info.controlImages[3].value(i + 1) : QVector<int>{i + 1};
                    for (int image : images) {
                        int& owner = info.solidDomains[image - 1];
                        if (owner && owner != scopedOriginalRegions[i]) {
                            setError(errMsg, QStringLiteral("所选实体存在体积重叠，无法确定网格区域归属。")); return false;
                        }
                        owner = scopedOriginalRegions[i];
                    }
                }
            }
        }
        if (request.automaticSweep && info.processed && info.solidDomains.isEmpty()) {
            info.solidDomains.fill(0, info.outputRegionCount);
            for (auto it = info.controlImages[3].cbegin(); it != info.controlImages[3].cend(); ++it) {
                for (int image : it.value()) {
                    int& owner = info.solidDomains[image - 1];
                    if (owner && owner != it.key()) {
                        setError(errMsg, QStringLiteral("共形后的实体归属冲突，请检查重叠的几何区域。"));
                        return false;
                    }
                    owner = it.key();
                }
            }
        }
        if (request.automaticSweep && info.solidDomains.contains(0)) {
            setError(errMsg, QStringLiteral("共形后存在无法追溯到原始实体的区域。"));
            return false;
        }
        QHash<int, QString> autoDecomposedTags;
        bool autoDecomposedModified = false;
        if (request.automaticSweep && retryWithTet && enableAutoDecompose && request.autoDecomposeStrategies &&
            request.dimension == 3 && request.workflow.computeSubmeshUuid.isEmpty()) {
            QSet<int> skipAutoSolids;
            TopTools_IndexedMapOfShape preSolids, preFaces;
            TopExp::MapShapes(info.meshShape, TopAbs_SOLID, preSolids);
            TopExp::MapShapes(info.meshShape, TopAbs_FACE, preFaces);
            TopTools_IndexedDataMapOfShapeListOfShape preFaceOwners;
            TopExp::MapShapesAndAncestors(info.meshShape, TopAbs_FACE, TopAbs_SOLID, preFaceOwners);
            auto resolvePre = [&](const SmeshEntityReference& ent, bool onPart) -> QVector<int> {
                const auto& ctrl = onPart ? info.partitionShape : info.controlShape;
                TopTools_IndexedMapOfShape orig;
                TopExp::MapShapes(ctrl, shapeTypeForDimension(ent.dimension), orig);
                int oid = onPart ? ent.entityId
                    : (request.allGeometry ? ent.entityId : scopedIndices.value(ent.dimension).value(ent.entityId));
                if (oid <= 0 || oid > orig.Extent()) return {};
                return onPart ? info.partitionImages[ent.dimension].value(oid)
                    : (info.processed ? info.controlImages[ent.dimension].value(oid) : QVector<int>{oid});
            };
            for (const auto& task : request.workflow.sweeps) {
                for (int sid : resolvePre(task.volume, task.partitionRegion))
                    skipAutoSolids.insert(sid);
            }
            for (const auto& ent : request.autoDecomposeExcluded) {
                for (int sid : resolvePre(ent, false))
                    skipAutoSolids.insert(sid);
            }
            for (const auto& rm : request.workflow.regionalMethods) {
                if (!rm.allowAutoDecompose) {
                    for (int sid : resolvePre(rm.volume, false))
                        skipAutoSolids.insert(sid);
                }
            }
            for (const auto& sub : request.workflow.submeshes) {
                if (sub.algorithmMode == SmeshMeshOptions::ForceTet ||
                    (sub.dimension == 3 && (!sub.surfaceSizing || !sub.allowAutoDecompose))) {
                    for (const auto& ent : sub.entities) {
                        for (int id : resolvePre(ent, false)) {
                            if (sub.dimension == 3) {
                                skipAutoSolids.insert(id);
                            } else if (sub.dimension == 2 && id >= 1 && id <= preFaces.Extent()) {
                                const auto& adj = preFaceOwners.FindFromKey(preFaces(id));
                                for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                                    const int sid = preSolids.FindIndex(it.Value());
                                    if (sid > 0) skipAutoSolids.insert(sid);
                                }
                            }
                        }
                    }
                }
            }
            const auto decomposed = SmeshAutoDecomposer::decompose(
                info.meshShape, skipAutoSolids, request.tolerance,
                [&] { return cancelled(); }, request.progress, request.autoDecomposeStrategies);
            if (decomposed.modified) {
                if (!info.processed) {
                    info.controlShape = info.meshShape;
                    info.sourceRegionCount = preSolids.Extent();
                    info.processed = true;
                    for (int dim = 1; dim <= 3; ++dim) {
                        info.controlImages[dim].clear();
                        const auto& srcMap = decomposed.controlImages.value(dim);
                        for (auto it = srcMap.cbegin(); it != srcMap.cend(); ++it)
                            info.controlImages[dim].insert(it.key(), it.value());
                    }
                } else {
                    for (int dim = 1; dim <= 3; ++dim) {
                        const auto& decompMap = decomposed.controlImages.value(dim);
                        auto composeMap = [&](QHash<int, QVector<int>>& targetMap) {
                            for (auto it = targetMap.begin(); it != targetMap.end(); ++it) {
                                QVector<int> nextImgs;
                                for (int midId : it.value()) {
                                    for (int finId : decompMap.value(midId))
                                        if (!nextImgs.contains(finId)) nextImgs.push_back(finId);
                                }
                                it.value() = std::move(nextImgs);
                            }
                        };
                        composeMap(info.controlImages[dim]);
                        if (partitioned)
                            composeMap(info.partitionImages[dim]);
                    }
                }
                QVector<int> newSolidDomains(decomposed.solidOwners.size(), 0);
                for (int i = 0; i < decomposed.solidOwners.size(); ++i) {
                    const int preSid = decomposed.solidOwners[i];
                    newSolidDomains[i] = info.solidDomains.isEmpty()
                        ? preSid : info.solidDomains.value(preSid - 1, preSid);
                }
                info.solidDomains = std::move(newSolidDomains);
                info.outputRegionCount = decomposed.solidOwners.size();
                info.meshShape = decomposed.shape;
                autoDecomposedTags = decomposed.solidTags;
                autoDecomposedModified = true;
            }
        }
        const bool alreadyConformal = info.processed && request.conformalizeRegions && !autoDecomposedModified;
        const QString brepPath = work.filePath(
            alreadyConformal ? QStringLiteral("input_conformal.brep") : QStringLiteral("input.brep"));
        if (!BRepTools::Write(info.meshShape, QFile::encodeName(brepPath).constData(),
                              Standard_False, Standard_False, TopTools_FormatVersion_CURRENT)) {
            setError(errMsg, QStringLiteral("网格几何准备失败。")); return false;
        }
        const QString rawPath = work.filePath(QStringLiteral("native.vtk"));
        CaeSMESHWorkflowRequest workflowNative{};
        workflowNative.preferHex=request.workflow.preferHex?1:0;
        auto& native=workflowNative.mesh;
        QByteArray brep = brepPath.toUtf8(), vtk = rawPath.toUtf8();
        auto& params = native.parameters;
        const QFileInfo sourceFile(originalRequest.inputGeometryPath);
        QStringList generationParts{sourceFile.absoluteFilePath(), QString::number(sourceFile.size()),
            QString::number(sourceFile.lastModified().toMSecsSinceEpoch()),
            QString::number(request.dimension), QString::number(request.conformalizeRegions)};
        for (const auto& scope : originalRequest.geometryScope)
            generationParts << QStringLiteral("scope:%1:%2").arg(scope.dimension).arg(scope.entityId);
        for (const auto& rule : request.workflow.partitions) {
            generationParts << QStringLiteral("cut:%1:%2:%3:%4").arg(rule.enabled).arg(rule.axis)
                .arg(rule.coordinate,0,'g',17).arg(rule.targetVolumeUiId);
            generationParts << QString::number(rule.origin.x(),'g',17) << QString::number(rule.origin.y(),'g',17)
                << QString::number(rule.origin.z(),'g',17) << QString::number(rule.normal.x(),'g',17)
                << QString::number(rule.normal.y(),'g',17) << QString::number(rule.normal.z(),'g',17);
        }
        generationParts << QStringLiteral("auto:%1:%2:%3")
            .arg(request.automaticSweep).arg(request.autoDecomposeStrategies).arg(autoDecomposedTags.size());
        if (!autoDecomposedTags.isEmpty()) {
            QList<int> tagKeys = autoDecomposedTags.keys();
            std::sort(tagKeys.begin(), tagKeys.end());
            for (int k : tagKeys)
                generationParts << QStringLiteral("tag:%1:%2").arg(k).arg(autoDecomposedTags.value(k));
        }
        for (const auto& sub : request.workflow.submeshes) {
            generationParts << QStringLiteral("sub:%1:%2:%3:%4")
                .arg(sub.uuid).arg(sub.dimension).arg(sub.algorithmMode).arg(sub.allowAutoDecompose);
        }
        for (const auto& ent : request.autoDecomposeExcluded) {
            generationParts << QStringLiteral("excl:%1:%2").arg(ent.dimension).arg(ent.entityId);
        }
        for (const auto& rm : request.workflow.regionalMethods) {
            generationParts << QStringLiteral("rm:%1:%2:%3:%4")
                .arg(rm.volumeUiId).arg(rm.algorithmMode).arg(rm.allowAutoDecompose).arg(rm.maxSize, 0, 'g', 17);
        }
        const QByteArray geometryGeneration = generationParts.join(QLatin1Char('|')).toUtf8();
        params.geometryGenerationUtf8 = geometryGeneration.constData();
        params.brepPathUtf8 = brep.constData(); params.vtkPathUtf8 = vtk.constData();
        params.maxSize = request.lenMax; params.minSize = request.lenMin;
        params.optimize = request.optimize; params.surfaceCurvature = request.surfaceCurvature;
        params.tolerance = request.tolerance;
        params.fineness = request.nativeFineness>=0?request.nativeFineness:std::clamp(int(std::lround(request.fineness * 4)),0,4);
        params.growthRate = request.growthRate; params.nbSegPerEdge = request.segmentsPerEdge; params.nbSegPerRadius = request.segmentsPerRadius;
        native.dimension = request.dimension; native.quadrangle = request.elemType == 2;
        native.elementOrder = request.elementOrder;
        std::vector<CaeSMESHLocalSizeControl> sizes;
        std::vector<CaeSMESHEdgeSegmentsControl> segments;
        QMap<QPair<int,int>, double> targets;
        for (const auto& control : request.localSizeControls) {
            if (control.dimension < 1 || control.dimension > request.dimension ||
                !std::isfinite(control.targetSize) || control.targetSize <= 0) {
                setError(errMsg, QStringLiteral("局部尺寸参数无效。")); return false;
            }
            TopTools_IndexedMapOfShape originals;
            TopExp::MapShapes(info.controlShape, shapeTypeForDimension(control.dimension), originals);
            const int originalId = request.allGeometry ? control.entityId
                : scopedIndices.value(control.dimension).value(control.entityId);
            if (originalId <= 0 || originalId > originals.Extent()) {
                setError(errMsg, QStringLiteral("局部控制实体 %1 不在当前几何范围内，请重新选择。").arg(control.entityId)); return false;
            }
            QVector<int> images = info.controlImages[control.dimension].value(originalId);
            if (!info.processed) images = {originalId};
            if (images.isEmpty()) { setError(errMsg, QStringLiteral("局部控制实体在共形分割后丢失。")); return false; }
            for (int id : images) {
                const auto key = qMakePair(control.dimension, id);
                const double size = std::max(request.lenMin, control.targetSize);
                targets[key] = targets.contains(key) ? std::min(targets[key], size) : size;
            }
        }
        std::vector<CaeSMESHScopedNetgenControl> scopes;
        std::vector<CaeSMESHFaceMinimumControl> faceMinimums;
        std::vector<CaeSMESHFaceCurvatureControl> faceCurvatures;
        std::vector<CaeSMESHApplicationFaceSettings> faceSettings;
        std::vector<CaeSMESHSweepRequest> sweeps;
        std::vector<std::int32_t> selectedSolids,surfaceSolids;
        QMap<int,QPair<int,double>> fixedEdges;
        QMap<int,bool> surfaceModes;
        for(auto it=targets.cbegin();it!=targets.cend();++it)if(it.key().first==3)surfaceModes[it.key().second]=true;
        auto resolveIn=[&](const SmeshEntityReference& entity,int& originalId,QVector<int>& images,bool onPartition)->bool {
            const auto& controlShape=onPartition?info.partitionShape:info.controlShape;
            if(entity.dimension<1||entity.dimension>request.dimension||entity.entityId<=0) {
                setError(errMsg,QStringLiteral("局部网格设置的几何编号无效。"));return false;
            }
            TopTools_IndexedMapOfShape originals;
            TopExp::MapShapes(controlShape,shapeTypeForDimension(entity.dimension),originals);
            originalId = onPartition || request.allGeometry ? entity.entityId
                : scopedIndices.value(entity.dimension).value(entity.entityId);
            if (onPartition && entity.dimension == 2 && entity.parentRegion > 0) {
                TopTools_IndexedMapOfShape solids;
                TopExp::MapShapes(controlShape,TopAbs_SOLID,solids);
                if (entity.parentRegion > solids.Extent()) {
                    setError(errMsg,QStringLiteral("分块区域编号已失效。"));return false;
                }
                const auto faces = GeometryPartitionTopology::orderedFaces(solids(entity.parentRegion));
                if (entity.entityId > faces.size()) {
                    setError(errMsg,QStringLiteral("分块端面编号已失效。"));return false;
                }
                originalId = originals.FindIndex(faces[entity.entityId - 1].shape);
            }
            if(originalId<=0||originalId>originals.Extent()) {
                setError(errMsg,QStringLiteral("实体 %1 不在当前几何范围内，请重新选择。").arg(entity.entityId));return false;
            }
            images=onPartition?info.partitionImages[entity.dimension].value(originalId):
                info.processed?info.controlImages[entity.dimension].value(originalId):QVector<int>{originalId};
            if(images.isEmpty()){setError(errMsg,QStringLiteral("实体 %1 在共形分割后丢失。").arg(entity.entityId));return false;}return true;
        };
        auto resolve=[&](const SmeshEntityReference& entity,int& id,QVector<int>& images){return resolveIn(entity,id,images,false);};
        struct Effective { double maximum,minimum;int fineness,optimize,curvature; };
        QMap<QString,Effective> effective;
        QMap<QString,Effective> surfaceEffective;
        QMap<QString,QVector<int>> originalScopes;
        QMap<QString,int> scopeDimensions;
        const Effective base{request.lenMax,request.lenMin,params.fineness,params.optimize,params.surfaceCurvature};
        effective[request.workflow.meshUuid]=base;
        surfaceEffective[request.workflow.meshUuid]=base;
        QMap<QPair<int,int>,QString> owners;
        QMap<QString,QVector<int>> nativeScopes;
        QSet<int> forcedTetSolids;
        QHash<int, int> requiredMethods;
        QSet<int> forcedTetFaces;
        for(const auto& sub:request.workflow.submeshes) {
            if(sub.uuid.isEmpty()||effective.contains(sub.uuid)||sub.entities.isEmpty()) {
                setError(errMsg,QStringLiteral("局部网格设置重复或未选择几何实体。"));return false;
            }
            const QString parent=sub.parentUuid.isEmpty()?request.workflow.meshUuid:sub.parentUuid;
            if(!effective.contains(parent)){setError(errMsg,QStringLiteral("局部网格设置的父级无效或顺序错误。"));return false;}
            const auto inherited=sub.dimension<3?surfaceEffective[parent]:effective[parent];
            Effective value{sub.maxSize>0?sub.maxSize:inherited.maximum,sub.minSize>=0?sub.minSize:inherited.minimum,
                sub.fineness>=0?sub.fineness:inherited.fineness,sub.optimize>=0?sub.optimize:inherited.optimize,
                sub.surfaceCurvature>=0?sub.surfaceCurvature:inherited.curvature};
            if(!std::isfinite(value.maximum)||!std::isfinite(value.minimum)||value.maximum<=0||value.minimum<0||(sub.dimension>=2&&value.minimum>value.maximum)||
                value.fineness<0||value.fineness>5||sub.curvatureSegments<0||(sub.curvatureSegments>0&&sub.curvatureSegments<3)||sub.curvatureSegments>1000||sub.edgeSegments<0||sub.edgeBias<=0||!std::isfinite(sub.edgeBias)) {
                setError(errMsg,QStringLiteral("“%1”的尺寸或继承参数无效；最小尺寸不能超过最大尺寸。").arg(sub.name));return false;
            }
            effective[sub.uuid]=value;scopeDimensions[sub.uuid]=sub.dimension;
            surfaceEffective[sub.uuid]=sub.dimension==3&&!sub.surfaceSizing?surfaceEffective[parent]:value;
            if(scopeDimensions.contains(parent)&&scopeDimensions[parent]<=sub.dimension){setError(errMsg,QStringLiteral("子级网格设置的几何维度必须低于父级。"));return false;}
            for(const auto& entity:sub.entities) {
                if(entity.dimension!=sub.dimension){setError(errMsg,QStringLiteral("局部网格设置与几何实体维度不一致。"));return false;}
                int originalId=0;QVector<int> images;if(!resolve(entity,originalId,images))return false;
                const auto key=qMakePair(sub.dimension,originalId);
                if(owners.contains(key)){setError(errMsg,QStringLiteral("几何实体 %1 被多个局部网格设置重复选中。").arg(entity.entityId));return false;}
                owners[key]=sub.uuid;originalScopes[sub.uuid].push_back(originalId);
                if(scopeDimensions.contains(parent)) {
                    TopTools_IndexedMapOfShape parents,children;TopExp::MapShapes(info.controlShape,shapeTypeForDimension(scopeDimensions[parent]),parents);TopExp::MapShapes(info.controlShape,shapeTypeForDimension(sub.dimension),children);
                    bool belongs=false;for(int id:originalScopes[parent]){TopTools_IndexedMapOfShape contained;TopExp::MapShapes(parents(id),shapeTypeForDimension(sub.dimension),contained);belongs|=contained.Contains(children(originalId));}
                    if(!belongs){setError(errMsg,QStringLiteral("“%1”中的实体 %2 不属于父级几何范围。").arg(sub.name).arg(entity.entityId));return false;}
                }
                for(int id:images) {
                    nativeScopes[sub.uuid].push_back(id);
                    const auto targetKey = qMakePair(sub.dimension, id);
                    targets[targetKey] = std::min(targets.value(targetKey, value.maximum), value.maximum);
                    if(sub.dimension==3) {
                        CaeSMESHScopedNetgenControl nativeScope{};nativeScope.solidShapeIndex=id;
                        nativeScope.fineness=value.fineness;nativeScope.optimize=value.optimize;nativeScope.surfaceCurvature=value.curvature;
                        nativeScope.automaticMinSize=value.minimum==0?1:0;nativeScope.manualMinSize=value.minimum;
                        nativeScope.growthRate=-1.;nativeScope.nbSegPerEdge=-1.;nativeScope.nbSegPerRadius=-1.;scopes.push_back(nativeScope);surfaceModes[id]=sub.surfaceSizing;
                        if(sub.algorithmMode==SmeshMeshOptions::ForceTet)forcedTetSolids.insert(id);
                        else if (sub.algorithmMode >= SmeshMeshOptions::MappedHex) requiredMethods.insert(id, sub.algorithmMode);
                    } else if(sub.dimension==2) {
                        faceMinimums.push_back({id,value.minimum==0?0:1,value.minimum});
                        if(sub.curvatureSegments>0)faceCurvatures.push_back({id,sub.curvatureSegments});
                        faceSettings.push_back({id,value.minimum,value.fineness,value.optimize,value.curvature,sub.curvatureSegments});
                        if(sub.algorithmMode==1)forcedTetFaces.insert(id);
                    } else if(sub.edgeSegments>0)fixedEdges[id]=qMakePair(sub.edgeSegments,sub.edgeBias);
                }
            }
        }
        QSet<int> regionalMethodVolumes;
        for (const auto& rm : request.workflow.regionalMethods) {
            if (rm.volume.dimension != 3) {
                setError(errMsg, QStringLiteral("区域算法设置仅适用于三维几何体。")); return false;
            }
            int originalId = 0; QVector<int> images;
            if (!resolve(rm.volume, originalId, images)) return false;
            for (int id : images) {
                if (forcedTetSolids.contains(id)) {
                    setError(errMsg, QStringLiteral("几何体 %1 同时被指定为强制四面体与扫掠/六面体算法，请保留其中一项。")
                        .arg(rm.volumeUiId > 0 ? rm.volumeUiId : rm.volume.entityId));
                    return false;
                }
                if (regionalMethodVolumes.contains(id)) {
                    setError(errMsg, QStringLiteral("几何体 %1 被多个区域算法重复选中。")
                        .arg(rm.volumeUiId > 0 ? rm.volumeUiId : rm.volume.entityId));
                    return false;
                }
                regionalMethodVolumes.insert(id);
                requiredMethods.insert(id, rm.algorithmMode);
                if (rm.maxSize > 0.0) {
                    const double clamped = std::max(request.lenMin, rm.maxSize);
                    const auto key = qMakePair(3, id);
                    targets[key] = targets.contains(key) ? std::min(targets.value(key), clamped) : clamped;
                    surfaceModes[id] = true;
                }
            }
        }
        QSet<int> sweepVolumes;
        for(const auto& task:request.workflow.sweeps) {
            if(request.dimension!=3||request.elementOrder!=1||request.elemType!=3) {
                setError(errMsg,QStringLiteral("扫掠网格需要整体剖分采用三维、一阶四面体网格。"));return false;
            }
            int originalVolume=0,source=0,target=0;QVector<int> volumeImages,sourceImages,targetImages;
            if(task.partitionRegion&&!partitioned){setError(errMsg,QStringLiteral("分块扫掠缺少切面，请重新预览分块。"));return false;}
            if(!resolveIn(task.volume,originalVolume,volumeImages,task.partitionRegion)||
               !resolveIn(task.source,source,sourceImages,task.partitionRegion)||
               !resolveIn(task.target,target,targetImages,task.partitionRegion))return false;
            if(volumeImages.size()!=1||sourceImages.size()!=1||targetImages.size()!=1||source==target||task.layers<1||task.sourceSize<=0) {
                setError(errMsg,QStringLiteral("“%1”的扫掠体或端面已分裂、重合，或参数无效；请先分块并重新选择。").arg(task.name));return false;
            }
            const int solidId=volumeImages[0];
            if(sweepVolumes.contains(solidId)) {
                setError(errMsg,QStringLiteral("体 %1 被多个扫掠网格任务重复选中，请保留一份扫掠设置。").arg(task.volumeId));return false;
            }
            if (regionalMethodVolumes.contains(solidId)) {
                setError(errMsg, QStringLiteral("几何体 %1 同时加入了手动定向扫掠与自动区域算法，请保留其中一项。").arg(task.volumeId));
                return false;
            }
            sweepVolumes.insert(solidId);
            TopTools_IndexedMapOfShape solids,faces;TopExp::MapShapes(info.meshShape,TopAbs_SOLID,solids);TopExp::MapShapes(info.meshShape,TopAbs_FACE,faces);
            TopTools_IndexedMapOfShape contained;TopExp::MapShapes(solids(solidId),TopAbs_FACE,contained);
            if(!contained.Contains(faces(sourceImages[0]))||!contained.Contains(faces(targetImages[0]))) {
                setError(errMsg,QStringLiteral("扫掠端面必须属于同一个几何体。"));return false;
            }
            for(const auto& setting:faceSettings)if(contained.Contains(faces(setting.shapeIndex))&&forcedTetFaces.contains(setting.shapeIndex)) {
                setError(errMsg,QStringLiteral("扫掠体已有强制四面体的面网格设置，请移除重叠设置或取消扫掠。"));return false;
            }
            CaeSMESHSweepRequest sweep{};sweep.brepPathUtf8=brep.constData();sweep.vtkPathUtf8=vtk.constData();
            sweep.volumeShapeIndex=solidId;sweep.sourceShapeIndex=sourceImages[0];sweep.targetShapeIndex=targetImages[0];
            sweep.layers=task.layers;sweep.sourceSize=task.sourceSize;sweep.quadrangleSource=task.quadrangleSource;sweep.tolerance=request.tolerance;sweeps.push_back(sweep);
        }
        const auto manualSweepCount = sweeps.size();
        SmeshAutoPlan automaticPlan;
        QMap<int, QPair<int, double>> plannedEdgeSegments;
        if (request.automaticSweep && retryWithTet) {
            SmeshAutoPlanner::Input planner;
            planner.shape = info.meshShape;
            planner.snapshotPath = brepPath;
            planner.excludedMappedSolids = excludedMappedSolids;
            planner.excludedSweepSolids = excludedSweepSolids;
            planner.autoDecomposedTags = autoDecomposedTags;
            planner.requiredMethods = requiredMethods;
            for (int i = 0; i < info.solidDomains.size(); ++i) {
                const int region = info.solidDomains[i];
                planner.regionIds.insert(i + 1, uiSolidIds.value(region, region));
            }
            for (auto it = uiSolidIds.cbegin(); it != uiSolidIds.cend(); ++it)
                if (!planner.regionIds.contains(it.key())) planner.regionIds.insert(it.key(), it.value());
            for (const auto& scope : scopes) {
                if (forcedTetSolids.contains(scope.solidShapeIndex))
                    planner.manualVolumes.insert(scope.solidShapeIndex);
                if (!sweepVolumes.contains(scope.solidShapeIndex) && !surfaceModes.value(scope.solidShapeIndex, true))
                    planner.interiorOnlyTet = true;
            }
            planner.edgeSegments = fixedEdges;
            TopTools_IndexedMapOfShape edges;
            TopExp::MapShapes(info.meshShape, TopAbs_EDGE, edges);
            for (auto it = targets.cbegin(); it != targets.cend(); ++it) {
                const auto [dimension, id] = it.key();
                if (dimension == 3 && !forcedTetSolids.contains(id))
                    planner.volumeSizeTargets.insert(id, it.value());
                if (dimension == 2) {
                    if (forcedTetFaces.contains(id)) planner.controlledFaces.insert(id);
                    else planner.faceSizeTargets.insert(id, it.value());
                }
                if (dimension == 1 && !planner.edgeSegments.contains(id)) {
                    GProp_GProps properties;
                    BRepGProp::LinearProperties(edges(id), properties);
                    const double count = std::ceil(std::abs(properties.Mass()) / it.value());
                    if (!std::isfinite(count) || count > std::numeric_limits<int>::max()) {
                        setError(errMsg, QStringLiteral("边 %1 的局部尺寸过小，分段数超出支持范围。").arg(id));
                        return false;
                    }
                    planner.edgeSegments.insert(id, {std::max(1, int(count)), 1.0});
                }
            }
            std::map<int, double> fieldVolumeTargets, fieldFaceTargets, fieldEdgeTargets;
            for (auto it = planner.volumeSizeTargets.cbegin(); it != planner.volumeSizeTargets.cend(); ++it)
                fieldVolumeTargets[it.key()] = it.value();
            for (auto it = planner.faceSizeTargets.cbegin(); it != planner.faceSizeTargets.cend(); ++it)
                fieldFaceTargets[it.key()] = it.value();
            for (auto it = targets.cbegin(); it != targets.cend(); ++it) {
                if (it.key().first == 1)
                    fieldEdgeTargets[it.key().second] = it.value();
            }
            MeshSizeField sizeField;
            if (sizeField.build(info.meshShape,
                                MeshSizeFieldConfig{request.lenMax, request.lenMin, params.fineness, request.growthRate},
                                fieldVolumeTargets, fieldFaceTargets, fieldEdgeTargets))
                planner.sizeField = &sizeField;
            QElapsedTimer tPlan;
            tPlan.start();
            automaticPlan = SmeshAutoPlanner::plan(planner, request, sweeps, &plannedEdgeSegments);
            automaticPlan.elapsedMs = preparation.elapsed();
            automaticPlan.simplifiedTopologyPreview = info.simplifiedTopologyPreview;
            for (std::size_t i = manualSweepCount; i < sweeps.size(); ++i) {
                if (sweeps[i].quadrangleSource == 1 && triangleSweepSolids.contains(sweeps[i].volumeShapeIndex))
                    sweeps[i].quadrangleSource = 0;
            }
            if (!sweeps.empty() && automaticPlan.executable) {
                TopTools_IndexedMapOfShape planSolids;
                TopExp::MapShapes(info.meshShape, TopAbs_SOLID, planSolids);
                TopTools_IndexedDataMapOfShapeListOfShape planFaceOwners;
                TopExp::MapShapesAndAncestors(info.meshShape, TopAbs_FACE, TopAbs_SOLID, planFaceOwners);
                TopTools_IndexedMapOfShape allPlanFaces, allPlanEdges;
                TopExp::MapShapes(info.meshShape, TopAbs_FACE, allPlanFaces);
                TopExp::MapShapes(info.meshShape, TopAbs_EDGE, allPlanEdges);

                QHash<int, const CaeSMESHSweepRequest*> sweepBySolidId;
                QHash<int, double> solidExtentCache;
                for (const auto& sw : sweeps)
                    sweepBySolidId.insert(sw.volumeShapeIndex, &sw);

                auto shapeExtent = [&](int solidIdx) -> double {
                    auto it = solidExtentCache.constFind(solidIdx);
                    if (it != solidExtentCache.cend())
                        return it.value();
                    double ext = 0.0;
                    if (solidIdx >= 1 && solidIdx <= planSolids.Extent()) {
                        Bnd_Box b;
                        BRepBndLib::Add(planSolids(solidIdx), b, false);
                        if (!b.IsVoid()) {
                            Standard_Real x0 = 0.0, y0 = 0.0, z0 = 0.0, x1 = 0.0, y1 = 0.0, z1 = 0.0;
                            b.Get(x0, y0, z0, x1, y1, z1);
                            ext = std::max({std::abs(double(x1 - x0)),
                                            std::abs(double(y1 - y0)),
                                            std::abs(double(z1 - z0))});
                        }
                    }
                    solidExtentCache.insert(solidIdx, ext);
                    return ext;
                };

                QList<int> highRiskRegions;
                QList<int> warnRiskRegions;
                double maxRiskAreaPct = 0.0;
                qint64 maxRiskPyramids = 0;

                for (auto& reg : automaticPlan.regions) {
                    if (reg.method != SmeshAutoMethod::Tetrahedron &&
                        reg.method != SmeshAutoMethod::ManualTetrahedron)
                        continue;
                    if (reg.solidIndex < 1 || reg.solidIndex > planSolids.Extent())
                        continue;

                    const TopoDS_Shape& tetSolid = planSolids(reg.solidIndex);
                    GProp_GProps vProps, sProps;
                    BRepGProp::VolumeProperties(tetSolid, vProps);
                    BRepGProp::SurfaceProperties(tetSolid, sProps);
                    const double volT = std::abs(vProps.Mass());
                    const double areaT = std::abs(sProps.Mass());
                    const double charThick = (std::isfinite(volT) && volT > 0.0 &&
                                              std::isfinite(areaT) && areaT > 1.0e-12)
                        ? (2.0 * volT) / areaT : 0.0;
                    const double extT = shapeExtent(reg.solidIndex);
                    const double slenderness = (charThick > 0.0) ? (extT / charThick) : 0.0;

                    TopTools_IndexedMapOfShape tFaces;
                    TopExp::MapShapes(tetSolid, TopAbs_FACE, tFaces);
                    int sharedQuadFaces = 0;
                    int sharedCurvedQuadFaces = 0;
                    double sharedQuadArea = 0.0;
                    double estPyramids = 0.0;

                    for (int fi = 1; fi <= tFaces.Extent(); ++fi) {
                        const TopoDS_Shape& faceShape = tFaces(fi);
                        const int fOwnerIdx = planFaceOwners.FindIndex(faceShape);
                        if (fOwnerIdx <= 0)
                            continue;
                        const int fId = allPlanFaces.FindIndex(faceShape);
                        const auto& adj = planFaceOwners.FindFromIndex(fOwnerIdx);
                        const CaeSMESHSweepRequest* matchedQuadSweep = nullptr;
                        int matchedNbId = 0;
                        bool matchedIsCap = false;
                        for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                            const int nb = planSolids.FindIndex(it.Value());
                            if (nb <= 0 || nb == reg.solidIndex)
                                continue;
                            const CaeSMESHSweepRequest* sw = sweepBySolidId.value(nb, nullptr);
                            if (!sw)
                                continue;
                            const bool isCap = (fId > 0 &&
                                (fId == sw->sourceShapeIndex || fId == sw->targetShapeIndex));
                            const bool producesQuad =
                                (sw->quadrangleSource >= 2) ||
                                (sw->quadrangleSource == 1) ||
                                (sw->quadrangleSource == 0 && !isCap);
                            if (producesQuad) {
                                matchedQuadSweep = sw;
                                matchedNbId = nb;
                                matchedIsCap = isCap;
                                break;
                            }
                        }
                        if (!matchedQuadSweep)
                            continue;

                        ++sharedQuadFaces;
                        try {
                            if (BRepAdaptor_Surface(TopoDS::Face(faceShape), false).GetType() != GeomAbs_Plane)
                                ++sharedCurvedQuadFaces;
                        } catch (const Standard_Failure&) {
                        }
                        GProp_GProps fProps;
                        BRepGProp::SurfaceProperties(faceShape, fProps);
                        const double fArea = std::abs(fProps.Mass());
                        if (std::isfinite(fArea) && fArea > 0.0) {
                            sharedQuadArea += fArea;
                            const double h1 = std::max(1.0e-3,
                                matchedQuadSweep->sourceSize > 0.0 ? matchedQuadSweep->sourceSize : request.lenMax);
                            double faceQuads = 0.0;
                            TopTools_IndexedMapOfShape fEdges;
                            TopExp::MapShapes(faceShape, TopAbs_EDGE, fEdges);
                            if (fEdges.Extent() == 4) {
                                std::array<int, 4> segs{1, 1, 1, 1};
                                for (int ei = 1; ei <= 4; ++ei) {
                                    const int eId = allPlanEdges.FindIndex(fEdges(ei));
                                    if (eId > 0 && plannedEdgeSegments.contains(eId)) {
                                        segs[std::size_t(ei - 1)] = std::max(1, plannedEdgeSegments.value(eId).first);
                                    } else {
                                        GProp_GProps eProps;
                                        BRepGProp::LinearProperties(fEdges(ei), eProps);
                                        const double eLen = std::abs(eProps.Mass());
                                        segs[std::size_t(ei - 1)] = std::max(1, int(std::ceil(eLen / h1)));
                                    }
                                }
                                std::sort(segs.begin(), segs.end());
                                faceQuads = double(std::max(1, segs[1])) * double(std::max(1, segs[3]));
                            }
                            if (faceQuads <= 0.0) {
                                double h2 = h1;
                                if (!matchedIsCap && matchedQuadSweep->layers > 0 &&
                                    matchedQuadSweep->quadrangleSource != 2) {
                                    const double nbExt = shapeExtent(matchedNbId);
                                    if (nbExt > 0.0)
                                        h2 = std::max(1.0e-3, nbExt / double(matchedQuadSweep->layers));
                                }
                                faceQuads = std::max(1.0, fArea / std::max(1.0e-6, h1 * h2));
                            }
                            estPyramids += faceQuads;
                        }
                    }

                    const double areaRatio = (areaT > 1.0e-12) ? (sharedQuadArea / areaT) : 0.0;
                    const qint64 estPyrInt = static_cast<qint64>(std::llround(estPyramids));

                    SmeshPyramidRiskLevel level = SmeshPyramidRiskLevel::None;
                    if (sharedQuadFaces > 0 && slenderness >= 15.0 && sharedCurvedQuadFaces > 0 &&
                        (areaRatio >= 0.50 || (areaRatio >= 0.25 && estPyrInt >= 15000))) {
                        level = SmeshPyramidRiskLevel::High;
                    } else if (sharedQuadFaces >= 12 &&
                               (areaRatio >= 0.15 || (slenderness >= 15.0 && estPyrInt >= 2000))) {
                        level = SmeshPyramidRiskLevel::Warning;
                    }

                    reg.pyramidRisk = level;
                    reg.sharedQuadFaceCount = sharedQuadFaces;
                    reg.sharedQuadAreaRatio = areaRatio;
                    reg.estimatedPyramidCount = estPyrInt;

                    if (level == SmeshPyramidRiskLevel::High) {
                        ++automaticPlan.pyramidHighRiskCount;
                        highRiskRegions.push_back(reg.regionId);
                        maxRiskAreaPct = std::max(maxRiskAreaPct, areaRatio * 100.0);
                        maxRiskPyramids = std::max(maxRiskPyramids, estPyrInt);
                    } else if (level == SmeshPyramidRiskLevel::Warning) {
                        ++automaticPlan.pyramidWarningRiskCount;
                        warnRiskRegions.push_back(reg.regionId);
                        maxRiskAreaPct = std::max(maxRiskAreaPct, areaRatio * 100.0);
                        maxRiskPyramids = std::max(maxRiskPyramids, estPyrInt);
                    }
                }

                auto joinIds = [](const QList<int>& ids) -> QString {
                    QStringList parts;
                    const int lim = std::min<int>(ids.size(), 6);
                    for (int k = 0; k < lim; ++k)
                        parts << QString::number(ids[k]);
                    if (ids.size() > lim)
                        parts << QStringLiteral("…等%1个").arg(ids.size());
                    return parts.join(QStringLiteral("、"));
                };
                if (!highRiskRegions.isEmpty()) {
                    automaticPlan.pyramidRiskSummary = QStringLiteral(
                        "存在大量扫掠-非扫掠共面过渡高风险（区域 %1：共享四边形面积占比约 %2%，预估金字塔约 %3 个），"
                        "混合划分易在薄壁内部发生金字塔自碰/卡死。建议对该非扫掠域手动分块，或改用纯四面体生成。")
                        .arg(joinIds(highRiskRegions))
                        .arg(QString::number(maxRiskAreaPct, 'f', 1))
                        .arg(maxRiskPyramids);
                } else if (!warnRiskRegions.isEmpty()) {
                    automaticPlan.pyramidRiskSummary = QStringLiteral(
                        "存在扫掠-非扫掠共面过渡提示（区域 %1：共享四边形面积占比约 %2%，预估金字塔约 %3 个），"
                        "若希望消除金字塔过渡，可对对应区域手动分块或切回四面体。")
                        .arg(joinIds(warnRiskRegions))
                        .arg(QString::number(maxRiskAreaPct, 'f', 1))
                        .arg(maxRiskPyramids);
                }
            }
            if (!request.previewAutomaticPlan && request.progress) {
                int hexSweepCount = 0;
                int tetCount = 0;
                int needsInputCount = 0;
                for (const auto& r : automaticPlan.regions) {
                    if (r.method == SmeshAutoMethod::MappedHex ||
                        r.method == SmeshAutoMethod::Sweep ||
                        r.method == SmeshAutoMethod::RadialPrism) {
                        ++hexSweepCount;
                    } else if (r.method == SmeshAutoMethod::NeedsInput) {
                        ++needsInputCount;
                    } else {
                        ++tetCount;
                    }
                }
                QString planMsg = QStringLiteral("网格方案识别完成：共 %1 个区域（六面体/扫掠 %2 个，四面体 %3 个")
                    .arg(automaticPlan.regions.size())
                    .arg(hexSweepCount)
                    .arg(tetCount);
                if (needsInputCount > 0)
                    planMsg += QStringLiteral("，待指定 %1 个").arg(needsInputCount);
                planMsg += QStringLiteral("）。");
                request.progress(planMsg);
                if (!automaticPlan.pyramidRiskSummary.isEmpty())
                    request.progress(automaticPlan.pyramidRiskSummary);
            }
            if (request.previewAutomaticPlan) {
                TopTools_IndexedMapOfShape planSolids;
                TopExp::MapShapes(info.meshShape, TopAbs_SOLID, planSolids);
                qint64 estTotal = 0;
                int riskCount = 0;
                for (auto& reg : automaticPlan.regions) {
                    if (cancelled()) return false;
                    if (reg.solidIndex < 1 || reg.solidIndex > planSolids.Extent())
                        continue;
                    const auto stats = MeshDomainClassifier::analyzeSolid(planSolids(reg.solidIndex), reg.regionId);
                    const double effMax = targets.value(qMakePair(3, reg.solidIndex), request.lenMax);
                    bool effCurv = request.surfaceCurvature;
                    for (const auto& sc : scopes) {
                        if (sc.solidShapeIndex == reg.solidIndex && sc.surfaceCurvature >= 0) {
                            effCurv = (sc.surfaceCurvature != 0);
                            break;
                        }
                    }
                    reg.estimatedCells = MeshDomainClassifier::estimateSolidCells(stats, effMax, effCurv);
                    reg.highDensityRisk = (reg.estimatedCells >= 50000) ||
                                          (stats.cylindricalFaceCount >= 24 && effCurv);
                    estTotal += reg.estimatedCells;
                    if (reg.highDensityRisk)
                        ++riskCount;
                }
                automaticPlan.totalEstimatedCells = estTotal;
                automaticPlan.highDensityRiskCount = riskCount;
            }
            if (cancelled()) return false;
            if (result) result->automaticPlan = automaticPlan;
            if (request.previewAutomaticPlan) {
                if (result && (!autoDecomposedTags.isEmpty() || partitioned)) {
                    // Preview only the shared faces introduced between children of the same
                    // original solid. Tessellate real trimmed OCC faces for display only.
                    TopTools_IndexedMapOfShape previewSolids, previewEdges;
                    constexpr int maxPreviewFaces = 1024;
                    constexpr int maxPreviewTriangles = 100000;
                    int previewTriangles = 0;
                    TopExp::MapShapes(info.meshShape, TopAbs_SOLID, previewSolids);
                    TopTools_IndexedDataMapOfShapeListOfShape faceOwners;
                    TopExp::MapShapesAndAncestors(info.meshShape, TopAbs_FACE, TopAbs_SOLID, faceOwners);
                    for (int f = 1; f <= faceOwners.Extent() && !cancelled(); ++f) {
                        const auto& adj = faceOwners.FindFromIndex(f);
                        if (adj.Extent() != 2) continue;
                        const int a = previewSolids.FindIndex(adj.First());
                        const int b = previewSolids.FindIndex(adj.Last());
                        if (a <= 0 || b <= 0 || a == b ||
                            info.solidDomains.value(a - 1, a) != info.solidDomains.value(b - 1, b)) continue;
                        TopExp::MapShapes(faceOwners.FindKey(f), TopAbs_EDGE, previewEdges);
                        if (result->previewBlockFaces.size() >= maxPreviewFaces) continue;
                        try {
                            const auto face = TopoDS::Face(faceOwners.FindKey(f));
                            Bnd_Box bounds;
                            BRepBndLib::Add(face, bounds);
                            const double span = bounds.IsVoid() ? 1.0 : std::sqrt(bounds.SquareExtent());
                            const double deflection = std::max({1.0e-6, request.tolerance * 10.0, span * 0.001});
                            BRepMesh_IncrementalMesh displayMesh(face, deflection, false, 0.35, false);
                            if (cancelled()) return false;
                            TopLoc_Location location;
                            const auto mesh = BRep_Tool::Triangulation(face, location);
                            if (mesh.IsNull() || mesh->NbTriangles() <= 0 ||
                                mesh->NbTriangles() > maxPreviewTriangles - previewTriangles) continue;
                            QJsonArray points, triangles;
                            bool valid = true;
                            for (int p = 1; p <= mesh->NbNodes(); ++p) {
                                const auto point = mesh->Node(p).Transformed(location.Transformation());
                                if (!std::isfinite(point.X()) || !std::isfinite(point.Y()) || !std::isfinite(point.Z())) {
                                    valid = false;
                                    break;
                                }
                                points.append(QJsonArray{point.X(), point.Y(), point.Z()});
                            }
                            if (!valid) continue;
                            for (int t = 1; t <= mesh->NbTriangles(); ++t) {
                                int i, j, k;
                                mesh->Triangle(t).Get(i, j, k);
                                if (face.Orientation() == TopAbs_REVERSED) std::swap(j, k);
                                triangles.append(QJsonArray{i - 1, j - 1, k - 1});
                            }
                            result->previewBlockFaces.append(QJsonObject{{"points", points}, {"triangles", triangles}});
                            previewTriangles += mesh->NbTriangles();
                        } catch (const Standard_Failure&) { /* retain boundary preview if display tessellation fails */ }
                    }
                    constexpr int maxPreviewEdges = 5000;
                    for (int e = 1; e <= previewEdges.Extent() && e <= maxPreviewEdges && !cancelled(); ++e) {
                        try {
                            const auto edge = TopoDS::Edge(previewEdges(e));
                            if (BRep_Tool::Degenerated(edge)) continue;
                            BRepAdaptor_Curve curve(edge);
                            const double first = curve.FirstParameter(), last = curve.LastParameter();
                            if (!std::isfinite(first) || !std::isfinite(last) || last <= first) continue;
                            const int steps = curve.GetType() == GeomAbs_Line ? 1 : 32;
                            QJsonArray line;
                            for (int k = 0; k <= steps; ++k) {
                                const gp_Pnt p = curve.Value(first + (last - first) * k / steps);
                                if (!std::isfinite(p.X()) || !std::isfinite(p.Y()) || !std::isfinite(p.Z())) { line = QJsonArray(); break; }
                                line.append(QJsonArray{p.X(), p.Y(), p.Z()});
                            }
                            if (line.size() >= 2) result->previewBlockEdges.append(line);
                        } catch (const Standard_Failure&) { /* optional preview edge */ }
                    }
                    if (previewEdges.Extent() > maxPreviewEdges && request.progress)
                        request.progress(QStringLiteral("辅助分块线较多，仅预览前 %1 条。" ).arg(maxPreviewEdges));
                    if ((result->previewBlockFaces.size() >= maxPreviewFaces || previewTriangles >= maxPreviewTriangles) && request.progress)
                        request.progress(QStringLiteral("切分面较多，已限制预览规模；实际分块不受影响。"));
                }
                return !cancelled();
            }
            if (!automaticPlan.executable) {
                const auto blocked = std::find_if(automaticPlan.regions.cbegin(), automaticPlan.regions.cend(),
                    [](const auto& region) { return region.method == SmeshAutoMethod::NeedsInput; });
                if (blocked != automaticPlan.regions.cend()) {
                    const bool required = requiredMethods.contains(blocked->solidIndex);
                    setError(errMsg, QStringLiteral("几何体 %1 需处理：%2 %3")
                        .arg(blocked->regionId).arg(blocked->reason,
                            required ? QStringLiteral("请检查区域算法、分块及尺寸设置。")
                                     : QStringLiteral("请设置区域方法或允许四面体回退。")));
                } else {
                    setError(errMsg, QStringLiteral("自动网格规划未完成，请检查区域算法、分块及尺寸设置。"));
                }
                return false;
            }
            if (automaticPlan.pyramidHighRiskCount > 0) {
                if (request.pyramidRiskPolicy == SmeshPyramidRiskPolicy::FallbackToTet) {
                    if (directTetFallbackOut && request.allowTetFallback && requiredMethods.isEmpty()) {
                        *directTetFallbackOut = true;
                        if (retryWithTet) *retryWithTet = true;
                        return false;
                    }
                } else if (request.pyramidRiskPolicy == SmeshPyramidRiskPolicy::StopForInput) {
                    automaticPlan.executable = false;
                    if (result) result->automaticPlan = automaticPlan;
                    setError(errMsg, automaticPlan.pyramidRiskSummary);
                    if (retryWithTet) *retryWithTet = false;
                    return false;
                } else if (request.pyramidRiskPolicy == SmeshPyramidRiskPolicy::AskUser &&
                           request.confirmPyramidRisk) {
                    const SmeshPyramidRiskDecision decision = request.confirmPyramidRisk(automaticPlan);
                    if (decision == SmeshPyramidRiskDecision::FallbackToTet) {
                        if (directTetFallbackOut) {
                            *directTetFallbackOut = true;
                            if (retryWithTet) *retryWithTet = true;
                            return false;
                        }
                    } else if (decision == SmeshPyramidRiskDecision::CancelForManualBlock) {
                        if (request.cancelled)
                            request.cancelled->store(true);
                        if (retryWithTet) *retryWithTet = false;
                        return false;
                    }
                }
            }
            for (std::size_t i = manualSweepCount; i < sweeps.size(); ++i)
                sweepVolumes.insert(sweeps[i].volumeShapeIndex);
        }
        const bool allowRetry = retryWithTet && request.allowTetFallback && sweeps.size() > manualSweepCount;
        if (sweeps.size() > manualSweepCount)
            workflowNative.preferHex =
                (allowRetry && manualSweepCount == 0 && requiredMethods.isEmpty()) ? 2 : 1;
        // A Solid sizing node can cover the entire model. Sweep owns its chosen
        // solids; the sizing hypotheses belong to the remaining Tet regions.
        // Resolve this on final OCC images so split CAD solids work as well.
        int overriddenSolidSettings=0;
        QSet<int> sweepOwnedFaces;
        {
            TopTools_IndexedMapOfShape allSolids, allFaces;
            TopExp::MapShapes(info.meshShape, TopAbs_SOLID, allSolids);
            TopExp::MapShapes(info.meshShape, TopAbs_FACE, allFaces);
            for (int solid : sweepVolumes) {
                if (solid >= 1 && solid <= allSolids.Extent()) {
                    TopTools_IndexedMapOfShape owned;
                    TopExp::MapShapes(allSolids(solid), TopAbs_FACE, owned);
                    for (int f = 1; f <= owned.Extent(); ++f) {
                        const int fid = allFaces.FindIndex(owned(f));
                        if (fid > 0 && !forcedTetFaces.contains(fid))
                            sweepOwnedFaces.insert(fid);
                    }
                }
            }
        }
        for(int solid:sweepVolumes) {
            for(const auto& scope:scopes)if(scope.solidShapeIndex==solid)++overriddenSolidSettings;
            targets.remove(qMakePair(3,solid));surfaceModes.remove(solid);
        }
        for (int faceId : sweepOwnedFaces)
            targets.remove(qMakePair(2, faceId));
        faceSettings.erase(std::remove_if(faceSettings.begin(), faceSettings.end(), [&](const auto& fs) {
            return sweepOwnedFaces.contains(fs.shapeIndex);
        }), faceSettings.end());
        faceMinimums.erase(std::remove_if(faceMinimums.begin(), faceMinimums.end(), [&](const auto& fm) {
            return sweepOwnedFaces.contains(fm.shapeIndex);
        }), faceMinimums.end());
        faceCurvatures.erase(std::remove_if(faceCurvatures.begin(), faceCurvatures.end(), [&](const auto& fc) {
            return sweepOwnedFaces.contains(fc.shapeIndex);
        }), faceCurvatures.end());
        for (auto it = plannedEdgeSegments.cbegin(); it != plannedEdgeSegments.cend(); ++it) {
            const int edgeId = it.key();
            if (!fixedEdges.contains(edgeId) && !targets.contains(qMakePair(1, edgeId))) {
                fixedEdges.insert(edgeId, it.value());
                targets.insert(qMakePair(1, edgeId), 1.0);
            }
        }
        if (!workflowNative.preferHex) {
            scopes.erase(std::remove_if(scopes.begin(),scopes.end(),[&](const CaeSMESHScopedNetgenControl& scope){
                return sweepVolumes.contains(scope.solidShapeIndex);
            }),scopes.end());
        }
        if(!request.workflow.computeSubmeshUuid.isEmpty()) {
            if(!sweeps.empty()||request.dimension!=3||request.elementOrder!=1||request.elemType!=3||scopeDimensions.value(request.workflow.computeSubmeshUuid)!=3) {
                setError(errMsg,QStringLiteral("单体划分仅支持一阶四面体；包含扫掠网格时请生成全部网格。"));return false;
            }
            for(int id:nativeScopes.value(request.workflow.computeSubmeshUuid))selectedSolids.push_back(id);
            if(selectedSolids.empty()){setError(errMsg,QStringLiteral("未找到待划分的体网格设置。"));return false;}
        }
        if(!sweeps.empty())for(auto it=surfaceModes.cbegin();it!=surfaceModes.cend();++it)if(!it.value()) {
            setError(errMsg,QStringLiteral("扫掠混合网格的体网格设置必须同时控制表面及内部尺寸。"));return false;
        }
        for(auto it=surfaceModes.cbegin();it!=surfaceModes.cend();++it)if(it.value())surfaceSolids.push_back(it.key());
        QByteArray session=request.workflow.meshUuid.toUtf8();
        workflowNative.scopes=scopes.data();workflowNative.scopeCount=int(scopes.size());
        workflowNative.faceMinimums=faceMinimums.data();workflowNative.faceMinimumCount=int(faceMinimums.size());
        workflowNative.faceCurvatures=faceCurvatures.data();workflowNative.faceCurvatureCount=int(faceCurvatures.size());
        workflowNative.faces=faceSettings.data();workflowNative.faceCount=int(faceSettings.size());
        workflowNative.surfaceSolids=surfaceSolids.data();workflowNative.surfaceSolidCount=int(surfaceSolids.size());workflowNative.explicitSurfaceScope=1;
        workflowNative.sweeps=sweeps.data();workflowNative.sweepCount=int(sweeps.size());
        workflowNative.selectedSolids=selectedSolids.data();workflowNative.selectedSolidCount=int(selectedSolids.size());
        workflowNative.sessionUtf8=session.constData();workflowNative.resetSession=selectedSolids.empty()?1:0;
        for (auto it = targets.cbegin(); it != targets.cend(); ++it) {
            const int dimension = it.key().first, id = it.key().second;
            if (dimension == 1) {
                CaeSMESHEdgeSegmentsControl control{}; control.shapeIndex = id;
                if (fixedEdges.contains(id)) {
                    control.divisions = fixedEdges[id].first;
                    control.bias = fixedEdges[id].second;
                } else {
                    TopTools_IndexedMapOfShape edges; TopExp::MapShapes(info.meshShape, TopAbs_EDGE, edges);
                    GProp_GProps props; BRepGProp::LinearProperties(edges(id), props);
                    const double divisions = std::ceil(std::abs(props.Mass()) / it.value());
                    if (!std::isfinite(divisions) || divisions > std::numeric_limits<int>::max()) {
                        setError(errMsg, QStringLiteral("边局部尺寸过小，分段数超出支持范围。")); return false;
                    }
                    control.divisions = std::max(1, int(divisions));
                    control.bias = 1.;
                }
                segments.push_back(control);
            } else {
                CaeSMESHLocalSizeControl control{}; control.dimension = dimension;
                TopTools_IndexedMapOfShape shapes;
                TopExp::MapShapes(info.meshShape, shapeTypeForDimension(dimension), shapes);
                control.shapeIndex = id; control.targetSize = it.value(); sizes.push_back(control);
            }
        }
        params.localSizes = sizes.data(); params.localSizeCount = int(sizes.size());
        params.edgeSegments = segments.data(); params.edgeSegmentCount = int(segments.size());
        QString dll = QProcessEnvironment::systemEnvironment().value(QStringLiteral("CAE_SMESH_BRIDGE_DLL"));
        if (dll.isEmpty()) dll = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins/CAE_SMESHBridge.dll"));
        QLibrary library(dll); library.setLoadHints(QLibrary::PreventUnloadHint);
        if (!library.load()) { setError(errMsg, QStringLiteral("网格计算组件加载失败：%1").arg(library.errorString())); return false; }
        using Abi = std::uint32_t (*)();
        using Generate = decltype(&cae_smesh_generate_workflow);
        const auto abi = reinterpret_cast<Abi>(library.resolve("cae_smesh_abi_version"));
        const auto generate = reinterpret_cast<Generate>(library.resolve("cae_smesh_generate_workflow"));
        if (!abi || abi() != 17 || !generate) { setError(errMsg, QStringLiteral("网格计算组件版本不匹配，请重新编译。")); return false; }
        char error[8192]{}; CaeSMESHNetgenResult nativeResult{};
        struct InMemoryMeshReceiver {
            const SmeshMeshingRequest* req = nullptr;
            vtkSmartPointer<vtkUnstructuredGrid> grid;
            QSet<int> inPlaceDowngradedSolids;
            QStringList inPlaceReasons;
            QSet<int> failedSweepSolids;
            QSet<int> failedTetSolids;
        } memReceiver{&request};
        const auto progress = [](void* context, const char* message) {
            auto* recv = static_cast<InMemoryMeshReceiver*>(context);
            if (!recv || !message)
                return;
            QString msg = QString::fromUtf8(message).trimmed();
            if (msg.isEmpty())
                return;
            if (msg.startsWith(QStringLiteral("[SMESH FailedDomain]"))) {
                static const QRegularExpression reFailedDom(
                    QStringLiteral(R"(Solid=(\d+)\s+Kind=(\w+))"));
                const auto m = reFailedDom.match(msg);
                if (m.hasMatch()) {
                    const int sid = m.captured(1).toInt();
                    const QString kind = m.captured(2);
                    if (sid > 0) {
                        if (kind == QStringLiteral("Sweep"))
                            recv->failedSweepSolids.insert(sid);
                        else
                            recv->failedTetSolids.insert(sid);
                    }
                }
                return;
            }
            if (msg.startsWith(QStringLiteral("[SMESH InPlaceRecovery]")) ||
                msg.startsWith(QStringLiteral("[SMESH InPlaceAudit]"))) {
                static const QRegularExpression reSolid(QStringLiteral(R"(Solid=(\d+))"));
                const auto m = reSolid.match(msg);
                if (m.hasMatch())
                    recv->inPlaceDowngradedSolids.insert(m.captured(1).toInt());
                if (msg.startsWith(QStringLiteral("[SMESH InPlaceRecovery]")))
                    recv->inPlaceReasons.push_back(msg);
            }
            const auto* req = recv->req;
            if (!req || !req->progress)
                return;
            // Filter internal technical trace diagnostics; keep concise region progress & cell counts.
            if (msg.startsWith(QStringLiteral("[网格耗时]")))
                return;
            if (msg.startsWith(QStringLiteral("[SMESH进度]"))) {
                msg.remove(QStringLiteral("[SMESH进度]"));
                req->progress(msg.trimmed());
                return;
            }
            if (msg.startsWith(QStringLiteral("[SMESH] 正在划分几何体 "))) {
                msg.replace(QStringLiteral("[SMESH] 正在划分几何体 "), QStringLiteral("正在划分区域 "));
                msg += QStringLiteral("…");
                req->progress(msg);
                return;
            }
            if (msg.startsWith(QStringLiteral("[SMESH] 已完成几何体 "))) {
                static const QRegularExpression reDone(QStringLiteral(
                    R"(^\[SMESH\] 已完成几何体\s+(\d+/\d+)；本体新增\s+(\d+)；累计体单元\s+(\d+))"));
                const auto m = reDone.match(msg);
                if (m.hasMatch()) {
                    req->progress(QStringLiteral("区域 %1 完成：新增 %2 个体单元（累计 %3 个）。")
                                      .arg(m.captured(1), m.captured(2), m.captured(3)));
                } else {
                    msg.remove(QStringLiteral("[SMESH] "));
                    req->progress(msg);
                }
                return;
            }
            if (msg.startsWith(QStringLiteral("[SMESH网格量提醒]"))) {
                msg.remove(QStringLiteral("[SMESH网格量提醒]"));
                req->progress(QStringLiteral("提示：") + msg.trimmed());
                return;
            }
            if (msg.startsWith(QStringLiteral("[SMESH 自动放宽]"))) {
                msg.remove(QStringLiteral("[SMESH 自动放宽]"));
                req->progress(msg.trimmed());
                return;
            }
            if (msg.startsWith(QStringLiteral("[SMESH")))
                return;
            static const char* const kInternalTracePrefixes[] = {
                "SMESH mixed mesh:",
                "SMESH:",
                "NETGEN",
                "SALOME GUI hierarchy:",
                "Sweep ",
                "MappedHex ",
                "CAD Partition",
                "OCC Partition",
                "Prism_3D ",
                "Native parent Compute",
                "Native failed domain:",
                "Failed face ",
                "FAILED:",
                "WARNING:",
                "SUCCESS:",
                "Cell type check",
                "One parent ",
                "Interface check:",
                "CAD volume audit:",
                "Policy:",
                "SALOME Extrusion ",
                "Shared source cap:",
                "Shared cap:",
                "Mixed local controls:",
                "All local SubMeshes",
                "SMESH geometry =",
                "SMESH Partition",
                "Compute parent Mesh once;",
                "RadialPrism ",
                "ViscousLayers",
                "BoundaryLayer on Sweep",
                "Pre-computing Tet+ViscousLayers"
            };
            for (const char* prefix : kInternalTracePrefixes) {
                if (msg.startsWith(QLatin1String(prefix)))
                    return;
            }
            bool hasChinese = false;
            for (const QChar ch : msg) {
                if (ch.unicode() >= 0x4E00 && ch.unicode() <= 0x9FFF) {
                    hasChinese = true;
                    break;
                }
            }
            if (!hasChinese)
                return;
            msg.replace(QStringLiteral("SMESH"), QStringLiteral("网格"), Qt::CaseInsensitive);
            req->progress(msg);
        };
        auto meshCallbackFn = [](void* ctx, const CaeSMESHMemoryMesh* m) {
            auto* receiver = static_cast<InMemoryMeshReceiver*>(ctx);
            if (!receiver || !m || !m->points || m->nodeCount <= 0 ||
                !m->cellTypes || !m->cellOffsets || !m->cellConn || m->cellCount <= 0)
                return;
            auto memGrid = vtkSmartPointer<vtkUnstructuredGrid>::New();
            auto ptsData = vtkSmartPointer<vtkDoubleArray>::New();
            ptsData->SetNumberOfComponents(3);
            ptsData->SetNumberOfTuples(static_cast<vtkIdType>(m->nodeCount));
            std::memcpy(ptsData->GetVoidPointer(0), m->points,
                        static_cast<std::size_t>(m->nodeCount) * 3U * sizeof(double));
            auto pts = vtkSmartPointer<vtkPoints>::New();
            pts->SetData(ptsData);
            memGrid->SetPoints(pts);

            auto offsets = vtkSmartPointer<vtkIdTypeArray>::New();
            offsets->SetNumberOfValues(static_cast<vtkIdType>(m->cellCount + 1));
            for (std::int64_t i = 0; i <= m->cellCount; ++i)
                offsets->SetValue(static_cast<vtkIdType>(i), static_cast<vtkIdType>(m->cellOffsets[i]));

            const std::int64_t connCount = m->cellOffsets[m->cellCount];
            auto conn = vtkSmartPointer<vtkIdTypeArray>::New();
            conn->SetNumberOfValues(static_cast<vtkIdType>(connCount));
            for (std::int64_t i = 0; i < connCount; ++i)
                conn->SetValue(static_cast<vtkIdType>(i), static_cast<vtkIdType>(m->cellConn[i]));

            auto cells = vtkSmartPointer<vtkCellArray>::New();
            cells->SetData(offsets, conn);

            auto types = vtkSmartPointer<vtkUnsignedCharArray>::New();
            types->SetNumberOfValues(static_cast<vtkIdType>(m->cellCount));
            for (std::int64_t i = 0; i < m->cellCount; ++i)
                types->SetValue(static_cast<vtkIdType>(i), static_cast<unsigned char>(m->cellTypes[i]));

            memGrid->SetCells(types, cells);

            if (m->cellRegions) {
                auto regionsArr = vtkSmartPointer<vtkIntArray>::New();
                regionsArr->SetName("matype");
                regionsArr->SetNumberOfValues(static_cast<vtkIdType>(m->cellCount));
                std::memcpy(regionsArr->GetVoidPointer(0), m->cellRegions,
                            static_cast<std::size_t>(m->cellCount) * sizeof(std::int32_t));
                memGrid->GetCellData()->AddArray(regionsArr);
            }

            if (m->boundaryFacets && m->boundaryFacetCount > 0) {
                auto facetsArr = vtkSmartPointer<vtkIntArray>::New();
                facetsArr->SetName("SmeshBoundaryFacets");
                facetsArr->SetNumberOfComponents(23);
                facetsArr->SetNumberOfTuples(static_cast<vtkIdType>(m->boundaryFacetCount));
                std::memcpy(facetsArr->GetVoidPointer(0), m->boundaryFacets,
                            static_cast<std::size_t>(m->boundaryFacetCount) * 23U * sizeof(std::int32_t));
                memGrid->GetFieldData()->AddArray(facetsArr);
            }
            receiver->grid = memGrid;
        };
        workflowNative.meshCallback = meshCallbackFn;
        workflowNative.meshCallbackContext = &memReceiver;
        params.vtkPathUtf8 = "";
        int nativeStatus = 0;
        {
            NativeCancellationBinding cancellation(library, request.cancelled);
            if (cancelled()) return false;
            nativeStatus = generate(&workflowNative, &nativeResult, error, sizeof(error), progress,
                                    &memReceiver);
        }
        Q_UNUSED(nativeStatus);
        if (cancelled()) return false;
        if (nativeStatus != 0) {
            if (allowRetry) *retryWithTet = true;
            const QString detail = QString::fromUtf8(error);
            if (failedSolidsOut) {
                if (!memReceiver.failedSweepSolids.isEmpty()) {
                    for (const int sid : memReceiver.failedSweepSolids) {
                        if (sid > 0) failedSolidsOut->insert(sid);
                    }
                } else if (memReceiver.failedTetSolids.isEmpty()) {
                    const QRegularExpression reOrig(QStringLiteral("original solid[= ](\\d+)"));
                    auto itOrig = reOrig.globalMatch(detail);
                    while (itOrig.hasNext()) {
                        const int sid = itOrig.next().captured(1).toInt();
                        if (sid > 0) failedSolidsOut->insert(sid);
                    }
                    if (failedSolidsOut->isEmpty()) {
                        const QRegularExpression reVol(QStringLiteral("\\bV(\\d+)\\b"));
                        auto itVol = reVol.globalMatch(detail);
                        while (itVol.hasNext()) {
                            const int vid = itVol.next().captured(1).toInt();
                            if (vid > 0) failedSolidsOut->insert(vid);
                        }
                    }
                }
            }
            if (detail.contains(QStringLiteral("incompatible directions across their shared face"),
                                Qt::CaseInsensitive))
            {
                const QRegularExpression ids(QStringLiteral("V(\\d+) and V(\\d+)"));
                const QRegularExpressionMatch match = ids.match(detail);
                setError(errMsg, match.hasMatch()
                    ? QStringLiteral("相邻扫掠区域 %1 与 %2 的方向不兼容，请统一相邻区域的扫掠方向。")
                        .arg(match.captured(1), match.captured(2))
                    : QStringLiteral("相邻扫掠区域的方向不兼容，请统一相邻区域的扫掠方向。"));
            }
            else if (detail.contains(QStringLiteral("More than 2 faces with not quadrangle elements"),
                                     Qt::CaseInsensitive))
            {
                setError(errMsg, QStringLiteral("扫掠区域的侧面网格不满足要求。请检查起始面与相邻区域方向，或改用普通体网格。"));
            }
            else
            {
                setError(errMsg, QStringLiteral("网格划分失败：%1").arg(detail));
            }
            return false;
        }
        if (!memReceiver.inPlaceDowngradedSolids.isEmpty()) {
            for (auto& reg : automaticPlan.regions) {
                if (memReceiver.inPlaceDowngradedSolids.contains(reg.solidIndex)) {
                    reg.method = SmeshAutoMethod::Tetrahedron;
                    reg.reason = QStringLiteral("原生网格质检/扫掠适应性未通过，已原地降级为四面体。");
                }
            }
            if (!memReceiver.inPlaceReasons.isEmpty()) {
                const QString joined = memReceiver.inPlaceReasons.join(QLatin1Char('\n'));
                automaticPlan.retryReason = automaticPlan.retryReason.isEmpty()
                    ? joined
                    : (automaticPlan.retryReason + QLatin1Char('\n') + joined);
            } else if (automaticPlan.retryReason.isEmpty()) {
                automaticPlan.retryReason = QStringLiteral("部分扫掠区域已在原生网格会话中原地降级为共形四面体。");
            }
        }
        vtkSmartPointer<vtkUnstructuredGrid> grid = memReceiver.grid;
        if (!grid && !rawPath.isEmpty() && QFileInfo::exists(rawPath)) {
            auto reader = vtkSmartPointer<vtkUnstructuredGridReader>::New();
            reader->SetFileName(QFile::encodeName(rawPath).constData()); reader->ReadAllScalarsOn(); reader->Update();
            grid = vtkSmartPointer<vtkUnstructuredGrid>::New(); grid->DeepCopy(reader->GetOutput());
        }
        if (!grid || !grid->GetNumberOfPoints() || !grid->GetNumberOfCells()) {
            setError(errMsg, QStringLiteral("没有生成有效网格单元。")); return false;
        }
        if (request.automaticSweep) {
            auto* facets = grid->GetFieldData()->GetArray("SmeshBoundaryFacets");
            if (!facets || !facets->GetNumberOfTuples()) {
                setError(errMsg, QStringLiteral("自动网格缺少可追溯的几何边界。"));
                return false;
            }
        }
        auto* source = grid->GetCellData()->GetArray("matype");
        if (!source || source->GetNumberOfTuples() != grid->GetNumberOfCells()) {
            setError(errMsg, QStringLiteral("生成的网格缺少几何区域编号。")); return false;
        }
        const bool needSweepQualityAudit = request.automaticSweep && !sweeps.empty();
        QVector<int> regions; QSet<int> materials;
        double minimumJacobian = 1.0;
        QHash<int, double> automaticVolumes;
        QSet<int> badQualitySolids;
        QString firstBadCellError;
        auto auditCell = needSweepQualityAudit ? vtkSmartPointer<vtkGenericCell>::New() : nullptr;
        for (vtkIdType cell = 0; cell < grid->GetNumberOfCells(); ++cell) {
            int region = int(source->GetTuple1(cell));
            if (needSweepQualityAudit) {
                if ((cell % 4096 == 0) && cancelled()) return false;
                grid->GetCell(cell, auditCell);
                auto* element = auditCell.Get();
                using Quality = vtkMeshQuality;
                double jacobian = 0.0, volume = 0.0;
                switch (element->GetCellType()) {
                case VTK_TETRA:
                    jacobian = Quality::TetScaledJacobian(element);
                    volume = Quality::TetVolume(element);
                    break;
                case VTK_HEXAHEDRON:
                    jacobian = Quality::HexScaledJacobian(element);
                    volume = Quality::HexVolume(element);
                    break;
                case VTK_WEDGE:
                    jacobian = Quality::WedgeScaledJacobian(element);
                    volume = Quality::WedgeVolume(element);
                    break;
                case VTK_PYRAMID:
                    jacobian = Quality::PyramidScaledJacobian(element);
                    volume = Quality::PyramidVolume(element);
                    break;
                }
                if (!std::isfinite(jacobian) || jacobian <= 0.0 || !std::isfinite(volume) || volume <= 0.0) {
                    if (region > 0) badQualitySolids.insert(region);
                    if (firstBadCellError.isEmpty()) {
                        firstBadCellError = QStringLiteral("单元 %1（VTK 类型 %2）未通过自动网格质量检查。缩放雅可比 %3，体积 %4。")
                            .arg(cell + 1).arg(element->GetCellType()).arg(jacobian, 0, 'g', 6).arg(volume, 0, 'g', 6);
                    }
                    continue;
                }
                minimumJacobian = std::min(minimumJacobian, jacobian);
                automaticVolumes[region] += volume;
            }
            if(request.dimension==3&&!info.solidDomains.isEmpty())region=info.solidDomains.value(region-1,0);
            if (request.dimension == 2 && !info.faceDomains.isEmpty()) region = info.faceDomains.value(region-1, 0);
            if (region <= 0) { setError(errMsg, QStringLiteral("生成的单元缺少有效的几何区域。")); return false; }
            regions.push_back(region); materials.insert(info.domainData.materialGroups.value(region, region));
        }
        if (!firstBadCellError.isEmpty()) {
            if (allowRetry) *retryWithTet = true;
            if (failedSolidsOut) *failedSolidsOut = badQualitySolids;
            setError(errMsg, firstBadCellError);
            return false;
        }
        if (needSweepQualityAudit) {
            TopTools_IndexedMapOfShape solids;
            TopExp::MapShapes(info.meshShape, TopAbs_SOLID, solids);
            QSet<int> badVolumeSolids;
            QString firstBadVolumeError;
            for (int id = 1; id <= solids.Extent(); ++id) {
                GProp_GProps properties;
                BRepGProp::VolumeProperties(solids(id), properties);
                const double volume = std::abs(properties.Mass());
                const double meshVolume = automaticVolumes.value(id);
                // Reject only missing-cell or catastrophically collapsed solids (>50% error);
                // coarse curved chordal volume differences (10%-50%) are retained and warned by SMESHBridge.
                if (!(volume > 0.0) || !(meshVolume > 0.0) || std::abs(meshVolume - volume) > 0.50 * volume) {
                    badVolumeSolids.insert(id);
                    if (firstBadVolumeError.isEmpty()) {
                        const int region = info.solidDomains.value(id - 1, id);
                        firstBadVolumeError = QStringLiteral("几何体 %1 的网格体积与几何体积偏差过大或缺少单元。")
                            .arg(uiSolidIds.value(region, region));
                    }
                }
            }
            if (!firstBadVolumeError.isEmpty()) {
                if (allowRetry) *retryWithTet = true;
                if (failedSolidsOut) *failedSolidsOut = badVolumeSolids;
                setError(errMsg, firstBadVolumeError);
                return false;
            }
        }
        if (materials.size() > kMaxSolverMatype-kDefaultCalculationMatype+1) {
            if (request.progress) {
                request.progress(QStringLiteral("独立区域数量（%1）超过材料编号上限 %2，已自动复用部分材料编号。")
                    .arg(materials.size()).arg(kMaxSolverMatype - kDefaultCalculationMatype + 1));
            }
        }
        grid->GetCellData()->RemoveArray("matype"); addDefaultArrays(grid, regions, info.domainData);
        SmeshMeshingResult output;
        output.automaticPlan = std::move(automaticPlan);
        output.minScaledJacobian = minimumJacobian;
        output.grid = grid; output.pointCount = int(grid->GetNumberOfPoints());
        output.hexahedra = nativeResult.hexahedra;
        output.tetrahedra = nativeResult.tetrahedra;
        output.prisms = nativeResult.prisms;
        output.pyramids = nativeResult.pyramids;
        output.surfaceElementCount = request.dimension == 2 ? int(grid->GetNumberOfCells()) : 0;
        if (request.dimension == 3) {
            output.volumeElementCount = int(grid->GetNumberOfCells());
            auto* facets = grid->GetFieldData()->GetArray("SmeshBoundaryFacets");
            if (facets) for (vtkIdType i=0; i<facets->GetNumberOfTuples(); ++i)
                if (int(facets->GetComponent(i,0)) == 2) ++output.surfaceElementCount;
        }
        output.sourceRegionCount = info.sourceRegionCount; output.conformalRegionCount = info.outputRegionCount;
        output.sharedInterfaceCount = info.sharedInterfaceCount; output.conformalized = info.processed;
        output.conformalTopologyCacheHit = info.topologyCacheHit;
        output.regionCount = regionCount(regions); output.appliedLocalControlCount = request.localSizeControls.size()+request.workflow.submeshes.size();
        output.nativeSubmeshCount = targets.size();
        if (request.elemType == kElemTypeHex8FromTet) {
            HexConversionStats stats; output.grid = convertTet4ToHex8(grid, &stats, errMsg);
            if (!output.grid) return false;
            output.pointCount = int(output.grid->GetNumberOfPoints()); output.volumeElementCount = int(stats.hexCount);
            output.surfaceElementCount *= 3; output.invalidElementCount = int(stats.invalidHexCount);
            output.minScaledJacobian = stats.minimumScaledJacobian;
        }
        if (cancelled()) return false;
        if (request.exportVtk && !request.vtkPath.isEmpty() && !writeVtk(output.grid, request.vtkPath, errMsg)) return false;
        if (cancelled()) return false;
        if (request.exportNas && !request.nasPath.isEmpty() && !writeNastran(output.grid, request.nasPath, errMsg, request.cancelled)) return false;
        if (cancelled()) return false;
        if (result) *result = output;
        return true;
    } catch (const Standard_Failure& ex) {
        setError(errMsg, QStringLiteral("网格几何处理失败：%1").arg(QString::fromUtf8(ex.GetMessageString())));
    } catch (const std::exception& ex) { setError(errMsg, QString::fromUtf8(ex.what())); }
    return false;
}


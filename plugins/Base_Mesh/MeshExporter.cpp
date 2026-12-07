#include "MeshExporter.h"

#include "MeshGridIO.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QMap>
#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QStringConverter>
#include <QTemporaryFile>
#include <QTextStream>
#include <QVector>

#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkFieldData.h>
#include <vtkIntArray.h>
#include <vtkPolyData.h>
#include <vtkSTLWriter.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>
#include <vtkTriangleFilter.h>
#include <vtkUnstructuredGrid.h>
#include <vtkUnstructuredGridWriter.h>
#include <vtkXMLUnstructuredGridWriter.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace
{
void setExportError(QString* errMsg, const QString& msg)
{
    if (errMsg)
        *errMsg = msg;
}

QString sanitizeQuotedLabel(QString name, const QString& fallback)
{
    name.replace(QLatin1Char('\r'), QLatin1Char(' '));
    name.replace(QLatin1Char('\n'), QLatin1Char(' '));
    name.replace(QLatin1Char('"'), QLatin1Char('\''));
    name = name.trimmed();
    return name.isEmpty() ? fallback : name;
}

QString sanitizeIdentifier(const QString& name, const QString& fallback)
{
    QString cleaned;
    cleaned.reserve(name.size());
    for (QChar ch : name.trimmed())
    {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_'))
            cleaned.append(ch);
        else if (ch.isSpace() || ch == QLatin1Char('-') || ch == QLatin1Char('.'))
            cleaned.append(QLatin1Char('_'));
    }
    while (cleaned.contains(QStringLiteral("__")))
        cleaned.replace(QStringLiteral("__"), QStringLiteral("_"));
    if (cleaned.startsWith(QLatin1Char('_')))
        cleaned.remove(0, 1);
    if (cleaned.endsWith(QLatin1Char('_')))
        cleaned.chop(1);
    if (cleaned.isEmpty() || !cleaned.at(0).isLetter())
    {
        if (!cleaned.isEmpty() && cleaned.at(0).isDigit())
            cleaned.prepend(QLatin1Char('G'));
        else
            return fallback;
    }
    return cleaned;
}

template <typename WriterFn>
bool writeViaStagingIfNeeded(const QString& targetPath, WriterFn&& writerFn, QString* errMsg)
{
    const QFileInfo fi(targetPath);
    QDir parentDir = fi.dir();
    if (!parentDir.exists() && !parentDir.mkpath(QStringLiteral(".")))
    {
        setExportError(errMsg, QObject::tr("无法创建导出目录：%1").arg(parentDir.absolutePath()));
        return false;
    }

    QTemporaryFile tempFile(parentDir.filePath(QStringLiteral("cae_mesh_export_XXXXXX.tmp")));
    tempFile.setAutoRemove(false);
    if (!tempFile.open())
    {
        setExportError(errMsg, QObject::tr("无法创建临时导出文件：%1").arg(targetPath));
        return false;
    }
    const QString tempPath = tempFile.fileName();
    tempFile.close();

    if (!writerFn(tempPath))
    {
        QFile::remove(tempPath);
        return false;
    }

    const QFileInfo tempInfo(tempPath);
    if (!tempInfo.exists() || tempInfo.size() <= 0)
    {
        QFile::remove(tempPath);
        setExportError(errMsg, QObject::tr("导出的临时网格文件为空：%1").arg(targetPath));
        return false;
    }

    QFile::remove(targetPath);
    if (!QFile::rename(tempPath, targetPath))
    {
        if (!QFile::copy(tempPath, targetPath))
        {
            QFile::remove(tempPath);
            setExportError(errMsg, QObject::tr("无法保存网格文件到：%1").arg(targetPath));
            return false;
        }
        QFile::remove(tempPath);
    }
    return true;
}

struct DomainGroupInfo
{
    QVector<int> cellGroupIds;
    QHash<int, QString> groupNames;
    QString activeCategory;
};

int countDistinctPositive(vtkDataArray* arr, vtkIdType count)
{
    if (!arr || arr->GetNumberOfTuples() < count)
        return 0;
    QSet<int> values;
    for (vtkIdType i = 0; i < count; ++i)
    {
        const int v = static_cast<int>(std::llround(arr->GetTuple1(i)));
        if (v > 0)
            values.insert(v);
    }
    return values.size();
}

DomainGroupInfo resolveCellGroups(vtkUnstructuredGrid* grid,
                                  const MshPickMap* pickMap,
                                  bool gmshStyleFallbackName)
{
    DomainGroupInfo info;
    const vtkIdType nCells = grid ? grid->GetNumberOfCells() : 0;
    info.cellGroupIds.fill(1, static_cast<int>(nCells));
    if (!grid || nCells <= 0)
        return info;

    vtkCellData* cd = grid->GetCellData();
    vtkDataArray* srcPartArr = cd ? cd->GetArray("src_part") : nullptr;
    vtkDataArray* matypeArr = cd ? cd->GetArray("MATYPE") : nullptr;
    vtkStringArray* groupNameArr =
        cd ? vtkStringArray::SafeDownCast(cd->GetAbstractArray("GroupName")) : nullptr;

    const int distinctSrc = countDistinctPositive(srcPartArr, nCells);
    const int distinctMat = countDistinctPositive(matypeArr, nCells);

    bool useMatype = false;
    if (pickMap && pickMap->materialGroupCategory.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0)
    {
        useMatype = (distinctMat > 0);
        info.activeCategory = QStringLiteral("MATYPE");
    }
    else if (distinctSrc > 0 && !(distinctMat > 1 && distinctSrc <= 1))
    {
        useMatype = false;
        info.activeCategory = (pickMap && !pickMap->materialGroupCategory.isEmpty())
                                  ? pickMap->materialGroupCategory
                                  : QStringLiteral("REGION");
    }
    else if (distinctMat > 0)
    {
        useMatype = true;
        info.activeCategory = QStringLiteral("MATYPE");
    }
    else
    {
        info.activeCategory = QStringLiteral("REGION");
    }

    vtkDataArray* primaryArr = useMatype ? matypeArr : srcPartArr;
    vtkDataArray* secondaryArr = useMatype ? srcPartArr : matypeArr;

    QHash<int, int> cellMaxDimByGroup;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        int gid = 0;
        if (primaryArr && cid < primaryArr->GetNumberOfTuples())
            gid = static_cast<int>(std::llround(primaryArr->GetTuple1(cid)));
        if (gid <= 0 && secondaryArr && cid < secondaryArr->GetNumberOfTuples())
            gid = static_cast<int>(std::llround(secondaryArr->GetTuple1(cid)));
        if (gid <= 0)
            gid = 1;

        info.cellGroupIds[static_cast<int>(cid)] = gid;
        const int cellDim = cell->GetCellDimension();
        cellMaxDimByGroup[gid] = std::max(cellMaxDimByGroup.value(gid, 0), cellDim);

        if (!info.groupNames.contains(gid) && groupNameArr && cid < groupNameArr->GetNumberOfValues())
        {
            const QString candidate = QString::fromStdString(groupNameArr->GetValue(cid)).trimmed();
            if (!candidate.isEmpty())
                info.groupNames.insert(gid, candidate);
        }
    }

    QList<int> allGroups = cellMaxDimByGroup.keys();
    for (int gid : allGroups)
    {
        const int dim = cellMaxDimByGroup.value(gid, 3);
        if (pickMap)
        {
            const QString displayKey =
                QStringLiteral("%1/%2/%3").arg(info.activeCategory).arg(dim).arg(gid);
            const QString displayName = pickMap->groupDisplayNames.value(displayKey).trimmed();
            if (!displayName.isEmpty())
            {
                info.groupNames.insert(gid, displayName);
                continue;
            }
            if (!info.groupNames.contains(gid))
            {
                const MeshTagKey key{info.activeCategory, dim, gid};
                if (pickMap->tagSets.contains(key))
                {
                    const QString tagName = pickMap->tagSets.value(key).name.trimmed();
                    if (!tagName.isEmpty())
                    {
                        info.groupNames.insert(gid, tagName);
                        continue;
                    }
                }
            }
        }
        if (!info.groupNames.contains(gid))
        {
            info.groupNames.insert(
                gid,
                gmshStyleFallbackName
                    ? QStringLiteral("dim%1_tag%2").arg(dim).arg(gid)
                    : QStringLiteral("Group_%1").arg(gid));
        }
    }
    return info;
}

// ---------- Gmsh MSH 4.1 / MSH 2.2 ----------

struct GmshCellSpec
{
    int gmshType = 0;
    int dim = 0;
    std::vector<int> vtkToGmshOrder;
};

bool gmshCellSpecFromVtkType(int vtkType, int availablePts, GmshCellSpec& spec)
{
    switch (vtkType)
    {
    case VTK_VERTEX:
        if (availablePts < 1) return false;
        spec = {15, 0, {0}};
        return true;
    case VTK_LINE:
        if (availablePts < 2) return false;
        spec = {1, 1, {0, 1}};
        return true;
    case VTK_QUADRATIC_EDGE:
        if (availablePts < 3) return false;
        spec = {8, 1, {0, 1, 2}};
        return true;
    case VTK_TRIANGLE:
        if (availablePts < 3) return false;
        spec = {2, 2, {0, 1, 2}};
        return true;
    case VTK_QUADRATIC_TRIANGLE:
        if (availablePts < 6) return false;
        spec = {9, 2, {0, 1, 2, 3, 4, 5}};
        return true;
    case VTK_QUAD:
        if (availablePts < 4) return false;
        spec = {3, 2, {0, 1, 2, 3}};
        return true;
    case VTK_QUADRATIC_QUAD:
        if (availablePts < 8) return false;
        spec = {16, 2, {0, 1, 2, 3, 4, 5, 6, 7}};
        return true;
    case VTK_BIQUADRATIC_QUAD:
        if (availablePts < 9) return false;
        spec = {10, 2, {0, 1, 2, 3, 4, 5, 6, 7, 8}};
        return true;
    case VTK_TETRA:
        if (availablePts < 4) return false;
        spec = {4, 3, {0, 1, 2, 3}};
        return true;
    case VTK_QUADRATIC_TETRA:
        if (availablePts < 10) return false;
        // VTK puts (3,1) at index 8 and (3,2) at index 9; Gmsh puts (3,2) at index 8 and (3,1) at index 9.
        spec = {11, 3, {0, 1, 2, 3, 4, 5, 6, 7, 9, 8}};
        return true;
    case VTK_HEXAHEDRON:
        if (availablePts < 8) return false;
        spec = {5, 3, {0, 1, 2, 3, 4, 5, 6, 7}};
        return true;
    case VTK_QUADRATIC_HEXAHEDRON:
        if (availablePts < 20) return false;
        spec = {17, 3, {0, 1, 2, 3, 4, 5, 6, 7, 8, 11, 16, 9, 17, 10, 18, 19, 12, 15, 13, 14}};
        return true;
    case VTK_WEDGE:
        if (availablePts < 6) return false;
        spec = {6, 3, {0, 1, 2, 3, 4, 5}};
        return true;
    case VTK_QUADRATIC_WEDGE:
        if (availablePts < 15) return false;
        spec = {18, 3, {0, 1, 2, 3, 4, 5, 6, 8, 12, 7, 13, 14, 9, 11, 10}};
        return true;
    case VTK_PYRAMID:
        if (availablePts < 5) return false;
        spec = {7, 3, {0, 1, 2, 3, 4}};
        return true;
    case VTK_QUADRATIC_PYRAMID:
        if (availablePts < 13) return false;
        spec = {19, 3, {0, 1, 2, 3, 4, 5, 8, 9, 6, 10, 7, 11, 12}};
        return true;
    default:
        return false;
    }
}

int gmshTypeForBoundaryFacet(int dim, int nNodes)
{
    if (dim == 0 && nNodes == 1) return 15;
    if (dim == 1 && nNodes == 2) return 1;
    if (dim == 1 && nNodes == 3) return 8;
    if (dim == 2 && nNodes == 3) return 2;
    if (dim == 2 && nNodes == 4) return 3;
    if (dim == 2 && nNodes == 6) return 9;
    if (dim == 2 && nNodes == 8) return 16;
    if (dim == 2 && nNodes == 9) return 10;
    return 0;
}

struct GmshEntityRecord
{
    int dim = 0;
    int entityTag = 1;
    int physicalTag = 1;
    QString physicalName;
    double minBound[3] = {
        (std::numeric_limits<double>::max)(),
        (std::numeric_limits<double>::max)(),
        (std::numeric_limits<double>::max)()};
    double maxBound[3] = {
        std::numeric_limits<double>::lowest(),
        std::numeric_limits<double>::lowest(),
        std::numeric_limits<double>::lowest()};
    bool hasBounds = false;

    void expandPoint(const double p[3])
    {
        if (!hasBounds)
        {
            for (int k = 0; k < 3; ++k)
                minBound[k] = maxBound[k] = p[k];
            hasBounds = true;
            return;
        }
        for (int k = 0; k < 3; ++k)
        {
            minBound[k] = std::min(minBound[k], p[k]);
            maxBound[k] = std::max(maxBound[k], p[k]);
        }
    }
};

struct GmshElementRecord
{
    qint64 elemTag = 0;
    int entityDim = 0;
    int entityTag = 0;
    int physicalTag = 0;
    int gmshType = 0;
    QVector<qint64> nodeTags; // 1-based point indices
};

struct GmshExportModel
{
    qint64 numPoints = 0;
    QVector<std::array<double, 3>> points;
    std::array<QMap<int, GmshEntityRecord>, 4> entitiesByDim;
    QVector<GmshElementRecord> elements;
    QVector<QPair<int, qint64>> pointOwnerEntity; // (dim, entityTag) per 0-based point index
};

bool buildGmshExportModel(vtkUnstructuredGrid* grid,
                          const MshPickMap* pickMap,
                          GmshExportModel& model,
                          QString* errMsg)
{
    if (!grid || !grid->GetPoints() || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法导出 MSH 文件。"));
        return false;
    }

    const vtkIdType numPts = grid->GetNumberOfPoints();
    const vtkIdType numCells = grid->GetNumberOfCells();
    model.numPoints = static_cast<qint64>(numPts);
    model.points.resize(static_cast<int>(numPts));
    for (vtkIdType pid = 0; pid < numPts; ++pid)
    {
        double p[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(pid, p);
        model.points[static_cast<int>(pid)] = {p[0], p[1], p[2]};
    }

    const DomainGroupInfo groupInfo = resolveCellGroups(grid, pickMap, true);

    std::array<int, 4> nextEntityTag{{1, 1, 1, 1}};
    int nextPhysicalTag = 1;
    // Key: (dim, sourceKind [0=cellGroup, 1=boundaryRegion], sourceId) -> entityTag
    QHash<QString, int> sourceToEntityTag;
    auto makeSourceKey = [](int dim, int kind, int sourceId)
    {
        return QStringLiteral("%1:%2:%3").arg(dim).arg(kind).arg(sourceId);
    };

    auto ensureEntity = [&](int dim, int kind, int sourceId, const QString& desiredName) -> GmshEntityRecord&
    {
        const QString skey = makeSourceKey(dim, kind, sourceId);
        int entityTag = sourceToEntityTag.value(skey, 0);
        if (entityTag <= 0)
        {
            entityTag = nextEntityTag[static_cast<std::size_t>(dim)]++;
            sourceToEntityTag.insert(skey, entityTag);

            GmshEntityRecord rec;
            rec.dim = dim;
            rec.entityTag = entityTag;
            rec.physicalTag = nextPhysicalTag++;
            const QString fallback = QStringLiteral("dim%1_tag%2").arg(dim).arg(entityTag);
            rec.physicalName = sanitizeQuotedLabel(desiredName, fallback);
            model.entitiesByDim[static_cast<std::size_t>(dim)].insert(entityTag, rec);
        }
        return model.entitiesByDim[static_cast<std::size_t>(dim)][entityTag];
    };

    int maxCellDim = 0;
    for (vtkIdType cid = 0; cid < numCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (cell)
            maxCellDim = std::max(maxCellDim, cell->GetCellDimension());
    }

    // Read SmeshBoundaryNames if present
    QHash<QString, QString> boundaryNames;
    if (vtkFieldData* fd = grid->GetFieldData())
    {
        if (auto* bndNames = vtkStringArray::SafeDownCast(fd->GetAbstractArray("SmeshBoundaryNames")))
        {
            const vtkIdType nVals = bndNames->GetNumberOfValues();
            for (vtkIdType i = 0; i + 2 < nVals; i += 3)
            {
                bool dimOk = false;
                bool idOk = false;
                const int d = QString::fromStdString(bndNames->GetValue(i)).toInt(&dimOk);
                const int id = QString::fromStdString(bndNames->GetValue(i + 1)).toInt(&idOk);
                if (dimOk && idOk && d >= 0 && d <= 2 && id > 0)
                {
                    boundaryNames.insert(QStringLiteral("%1:%2").arg(d).arg(id),
                                         QString::fromStdString(bndNames->GetValue(i + 2)).trimmed());
                }
            }
        }
    }

    // Track point owner: lowest dimension entity, tie-break smallest entityTag
    model.pointOwnerEntity.fill(qMakePair(99, qint64(0)), static_cast<int>(numPts));
    auto updatePointOwner = [&](vtkIdType ptIdx, int dim, int entityTag)
    {
        if (ptIdx < 0 || ptIdx >= numPts)
            return;
        auto& owner = model.pointOwnerEntity[static_cast<int>(ptIdx)];
        if (dim < owner.first || (dim == owner.first && entityTag < owner.second))
        {
            owner.first = dim;
            owner.second = entityTag;
        }
    };

    qint64 nextElemTag = 1;

    // 1) Boundary facets from SmeshBoundaryFacets (lower-dimensional entities first, matching Gmsh order)
    if (vtkFieldData* fd = grid->GetFieldData())
    {
        if (auto* facets = vtkIntArray::SafeDownCast(fd->GetArray("SmeshBoundaryFacets")))
        {
            const int nComps = facets->GetNumberOfComponents();
            if (nComps >= 4)
            {
                for (vtkIdType row = 0; row < facets->GetNumberOfTuples(); ++row)
                {
                    const int dim = static_cast<int>(facets->GetComponent(row, 0));
                    const int regionId = static_cast<int>(facets->GetComponent(row, 1));
                    const int nNodes = static_cast<int>(facets->GetComponent(row, 2));
                    if (dim < 0 || dim >= maxCellDim || dim > 2 || regionId <= 0 || nNodes <= 0 ||
                        3 + nNodes > nComps)
                    {
                        continue;
                    }
                    const int gmshType = gmshTypeForBoundaryFacet(dim, nNodes);
                    if (gmshType <= 0)
                        continue;

                    QVector<qint64> nodeTags;
                    nodeTags.reserve(nNodes);
                    bool validPts = true;
                    for (int k = 0; k < nNodes; ++k)
                    {
                        const int pt = static_cast<int>(facets->GetComponent(row, 3 + k));
                        if (pt < 0 || pt >= numPts)
                        {
                            validPts = false;
                            break;
                        }
                        nodeTags.push_back(static_cast<qint64>(pt) + 1);
                    }
                    if (!validPts)
                        continue;

                    const QString bKey = QStringLiteral("%1:%2").arg(dim).arg(regionId);
                    const QString bName = boundaryNames.value(bKey);
                    GmshEntityRecord& ent = ensureEntity(dim, 1, regionId, bName);
                    for (qint64 nt : nodeTags)
                    {
                        const vtkIdType ptIdx = static_cast<vtkIdType>(nt - 1);
                        ent.expandPoint(model.points[static_cast<int>(ptIdx)].data());
                        updatePointOwner(ptIdx, dim, ent.entityTag);
                    }

                    GmshElementRecord el;
                    el.elemTag = nextElemTag++;
                    el.entityDim = dim;
                    el.entityTag = ent.entityTag;
                    el.physicalTag = ent.physicalTag;
                    el.gmshType = gmshType;
                    el.nodeTags = std::move(nodeTags);
                    model.elements.push_back(std::move(el));
                }
            }
        }
    }

    // 2) Primary grid cells
    int exportedPrimaryCount = 0;
    for (vtkIdType cid = 0; cid < numCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        GmshCellSpec spec;
        const int nPts = static_cast<int>(cell->GetNumberOfPoints());
        if (!gmshCellSpecFromVtkType(cell->GetCellType(), nPts, spec))
            continue;

        const int gid = groupInfo.cellGroupIds.value(static_cast<int>(cid), 1);
        const QString gName = groupInfo.groupNames.value(gid);
        GmshEntityRecord& ent = ensureEntity(spec.dim, 0, gid, gName);

        QVector<qint64> nodeTags;
        nodeTags.reserve(static_cast<int>(spec.vtkToGmshOrder.size()));
        bool validPts = true;
        for (int vtkLocal : spec.vtkToGmshOrder)
        {
            const vtkIdType ptIdx = cell->GetPointId(vtkLocal);
            if (ptIdx < 0 || ptIdx >= numPts)
            {
                validPts = false;
                break;
            }
            ent.expandPoint(model.points[static_cast<int>(ptIdx)].data());
            updatePointOwner(ptIdx, spec.dim, ent.entityTag);
            nodeTags.push_back(static_cast<qint64>(ptIdx) + 1);
        }
        if (!validPts)
            continue;

        GmshElementRecord el;
        el.elemTag = nextElemTag++;
        el.entityDim = spec.dim;
        el.entityTag = ent.entityTag;
        el.physicalTag = ent.physicalTag;
        el.gmshType = spec.gmshType;
        el.nodeTags = std::move(nodeTags);
        model.elements.push_back(std::move(el));
        ++exportedPrimaryCount;
    }

    if (exportedPrimaryCount == 0 || model.elements.isEmpty())
    {
        setExportError(errMsg, QObject::tr("当前网格没有可导出为 MSH 格式的标准单元类型。"));
        return false;
    }

    // Fallback owner for any orphan point not referenced by any element
    int fallbackDim = -1;
    int fallbackTag = 1;
    for (int d = 3; d >= 0; --d)
    {
        if (!model.entitiesByDim[static_cast<std::size_t>(d)].isEmpty())
        {
            fallbackDim = d;
            fallbackTag = model.entitiesByDim[static_cast<std::size_t>(d)].firstKey();
            break;
        }
    }
    for (vtkIdType pid = 0; pid < numPts; ++pid)
    {
        if (model.pointOwnerEntity[static_cast<int>(pid)].first > 3 && fallbackDim >= 0)
        {
            model.pointOwnerEntity[static_cast<int>(pid)] = qMakePair(fallbackDim, qint64(fallbackTag));
        }
    }

    return true;
}

bool exportGmshMsh41(const QString& fileName,
                     vtkUnstructuredGrid* grid,
                     const MshPickMap* pickMap,
                     QString* errMsg)
{
    GmshExportModel model;
    if (!buildGmshExportModel(grid, pickMap, model, errMsg))
        return false;

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
    {
        setExportError(errMsg, QObject::tr("无法创建 MSH 4.1 文件：%1").arg(fileName));
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);

    out << "$MeshFormat\n4.1 0 8\n$EndMeshFormat\n";

    // $PhysicalNames
    QVector<GmshEntityRecord> physicalEntities;
    for (int d = 0; d <= 3; ++d)
    {
        for (const auto& rec : model.entitiesByDim[static_cast<std::size_t>(d)])
            physicalEntities.push_back(rec);
    }
    std::sort(physicalEntities.begin(), physicalEntities.end(),
              [](const GmshEntityRecord& a, const GmshEntityRecord& b)
              {
                  if (a.dim != b.dim)
                      return a.dim < b.dim;
                  return a.physicalTag < b.physicalTag;
              });

    out << "$PhysicalNames\n" << physicalEntities.size() << "\n";
    for (const auto& rec : physicalEntities)
        out << rec.dim << " " << rec.physicalTag << " \"" << rec.physicalName << "\"\n";
    out << "$EndPhysicalNames\n";

    // $Entities
    out << "$Entities\n"
        << model.entitiesByDim[0].size() << " "
        << model.entitiesByDim[1].size() << " "
        << model.entitiesByDim[2].size() << " "
        << model.entitiesByDim[3].size() << "\n";

    for (const auto& rec : model.entitiesByDim[0])
    {
        out << rec.entityTag << " "
            << rec.minBound[0] << " " << rec.minBound[1] << " " << rec.minBound[2] << " "
            << "1 " << rec.physicalTag << "\n";
    }
    for (int d = 1; d <= 3; ++d)
    {
        for (const auto& rec : model.entitiesByDim[static_cast<std::size_t>(d)])
        {
            out << rec.entityTag << " "
                << rec.minBound[0] << " " << rec.minBound[1] << " " << rec.minBound[2] << " "
                << rec.maxBound[0] << " " << rec.maxBound[1] << " " << rec.maxBound[2] << " "
                << "1 " << rec.physicalTag << " 0\n";
        }
    }
    out << "$EndEntities\n";

    // $Nodes
    std::map<std::pair<int, qint64>, QVector<vtkIdType>> nodeBlocks;
    for (vtkIdType pid = 0; pid < model.numPoints; ++pid)
    {
        const auto& owner = model.pointOwnerEntity[static_cast<int>(pid)];
        nodeBlocks[{owner.first, owner.second}].push_back(pid);
    }

    out << "$Nodes\n"
        << nodeBlocks.size() << " " << model.numPoints << " 1 " << model.numPoints << "\n";
    for (const auto& kv : nodeBlocks)
    {
        const int dim = kv.first.first;
        const qint64 entityTag = kv.first.second;
        const QVector<vtkIdType>& ptIds = kv.second;
        out << dim << " " << entityTag << " 0 " << ptIds.size() << "\n";
        for (vtkIdType pid : ptIds)
            out << (static_cast<qint64>(pid) + 1) << "\n";
        for (vtkIdType pid : ptIds)
        {
            const auto& xyz = model.points[static_cast<int>(pid)];
            out << xyz[0] << " " << xyz[1] << " " << xyz[2] << "\n";
        }
    }
    out << "$EndNodes\n";

    // $Elements
    struct ElemBlockKey
    {
        int dim = 0;
        int entityTag = 0;
        int gmshType = 0;
        bool operator<(const ElemBlockKey& o) const noexcept
        {
            if (dim != o.dim) return dim < o.dim;
            if (entityTag != o.entityTag) return entityTag < o.entityTag;
            return gmshType < o.gmshType;
        }
    };
    std::map<ElemBlockKey, QVector<const GmshElementRecord*>> elemBlocks;
    for (const auto& el : model.elements)
        elemBlocks[{el.entityDim, el.entityTag, el.gmshType}].push_back(&el);

    out << "$Elements\n"
        << elemBlocks.size() << " " << model.elements.size() << " 1 " << model.elements.size() << "\n";
    for (const auto& kv : elemBlocks)
    {
        out << kv.first.dim << " " << kv.first.entityTag << " "
            << kv.first.gmshType << " " << kv.second.size() << "\n";
        for (const GmshElementRecord* el : kv.second)
        {
            out << el->elemTag;
            for (qint64 nt : el->nodeTags)
                out << " " << nt;
            out << "\n";
        }
    }
    out << "$EndElements\n";
    out.flush();
    return out.status() == QTextStream::Ok;
}

bool exportGmshMsh22(const QString& fileName,
                     vtkUnstructuredGrid* grid,
                     const MshPickMap* pickMap,
                     QString* errMsg)
{
    GmshExportModel model;
    if (!buildGmshExportModel(grid, pickMap, model, errMsg))
        return false;

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
    {
        setExportError(errMsg, QObject::tr("无法创建 MSH 2.2 文件：%1").arg(fileName));
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);

    out << "$MeshFormat\n2.2 0 8\n$EndMeshFormat\n";

    QVector<GmshEntityRecord> physicalEntities;
    for (int d = 0; d <= 3; ++d)
    {
        for (const auto& rec : model.entitiesByDim[static_cast<std::size_t>(d)])
            physicalEntities.push_back(rec);
    }
    std::sort(physicalEntities.begin(), physicalEntities.end(),
              [](const GmshEntityRecord& a, const GmshEntityRecord& b)
              {
                  if (a.dim != b.dim)
                      return a.dim < b.dim;
                  return a.physicalTag < b.physicalTag;
              });

    out << "$PhysicalNames\n" << physicalEntities.size() << "\n";
    for (const auto& rec : physicalEntities)
        out << rec.dim << " " << rec.physicalTag << " \"" << rec.physicalName << "\"\n";
    out << "$EndPhysicalNames\n";

    out << "$Nodes\n" << model.numPoints << "\n";
    for (qint64 pid = 0; pid < model.numPoints; ++pid)
    {
        const auto& xyz = model.points[static_cast<int>(pid)];
        out << (pid + 1) << " " << xyz[0] << " " << xyz[1] << " " << xyz[2] << "\n";
    }
    out << "$EndNodes\n";

    out << "$Elements\n" << model.elements.size() << "\n";
    for (const auto& el : model.elements)
    {
        out << el.elemTag << " " << el.gmshType << " 2 "
            << el.physicalTag << " " << el.entityTag;
        for (qint64 nt : el.nodeTags)
            out << " " << nt;
        out << "\n";
    }
    out << "$EndElements\n";
    out.flush();
    return out.status() == QTextStream::Ok;
}

// ---------- VTK Legacy / VTK XML (.vtu) ----------

bool exportVtkLegacy(const QString& fileName, vtkUnstructuredGrid* grid, QString* errMsg)
{
    if (!grid || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法导出 VTK 文件。"));
        return false;
    }

    return writeViaStagingIfNeeded(
        fileName,
        [&](const QString& stagingPath)
        {
            auto writer = vtkSmartPointer<vtkUnstructuredGridWriter>::New();
            writer->SetFileName(QFile::encodeName(stagingPath).constData());
            writer->SetInputData(grid);
            writer->SetFileTypeToBinary();
            if (writer->Write() != 1)
            {
                setExportError(errMsg, QObject::tr("写入 VTK 文件失败：%1").arg(fileName));
                return false;
            }
            return true;
        },
        errMsg);
}

bool exportVtuXml(const QString& fileName, vtkUnstructuredGrid* grid, QString* errMsg)
{
    if (!grid || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法导出 VTU 文件。"));
        return false;
    }

    return writeViaStagingIfNeeded(
        fileName,
        [&](const QString& stagingPath)
        {
            auto writer = vtkSmartPointer<vtkXMLUnstructuredGridWriter>::New();
            writer->SetFileName(QFile::encodeName(stagingPath).constData());
            writer->SetInputData(grid);
            writer->SetDataModeToBinary();
            if (writer->Write() != 1)
            {
                setExportError(errMsg, QObject::tr("写入 VTU 文件失败：%1").arg(fileName));
                return false;
            }
            return true;
        },
        errMsg);
}

// ---------- Nastran (.nas) ----------

struct NastranCellSpec
{
    QString card;
    int propDim = 3;
    std::vector<int> vtkToNasOrder;
};

bool nastranCellSpecFromVtkType(int vtkType, int availablePts, NastranCellSpec& spec)
{
    switch (vtkType)
    {
    case VTK_LINE:
    case VTK_QUADRATIC_EDGE:
        if (availablePts < 2) return false;
        spec = {QStringLiteral("CROD"), 1, {0, 1}};
        return true;
    case VTK_TRIANGLE:
        if (availablePts < 3) return false;
        spec = {QStringLiteral("CTRIA3"), 2, {0, 1, 2}};
        return true;
    case VTK_QUADRATIC_TRIANGLE:
        if (availablePts < 6) return false;
        spec = {QStringLiteral("CTRIA6"), 2, {0, 1, 2, 3, 4, 5}};
        return true;
    case VTK_QUAD:
    case VTK_QUADRATIC_LINEAR_QUAD:
        if (availablePts < 4) return false;
        spec = {QStringLiteral("CQUAD4"), 2, {0, 1, 2, 3}};
        return true;
    case VTK_QUADRATIC_QUAD:
    case VTK_BIQUADRATIC_QUAD:
        if (availablePts < 8) return false;
        spec = {QStringLiteral("CQUAD8"), 2, {0, 1, 2, 3, 4, 5, 6, 7}};
        return true;
    case VTK_TETRA:
        if (availablePts < 4) return false;
        spec = {QStringLiteral("CTETRA"), 3, {0, 1, 2, 3}};
        return true;
    case VTK_QUADRATIC_TETRA:
        if (availablePts < 10) return false;
        spec = {QStringLiteral("CTETRA"), 3, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}};
        return true;
    case VTK_HEXAHEDRON:
        if (availablePts < 8) return false;
        spec = {QStringLiteral("CHEXA"), 3, {0, 1, 2, 3, 4, 5, 6, 7}};
        return true;
    case VTK_QUADRATIC_HEXAHEDRON:
        if (availablePts < 20) return false;
        // Nastran CHEXA places midside edges between faces (12..15 in VTK) before top ring (16..19).
        spec = {QStringLiteral("CHEXA"),
                3,
                {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19, 12, 13, 14, 15}};
        return true;
    case VTK_WEDGE:
        if (availablePts < 6) return false;
        spec = {QStringLiteral("CPENTA"), 3, {0, 1, 2, 3, 4, 5}};
        return true;
    case VTK_QUADRATIC_WEDGE:
        if (availablePts < 15) return false;
        spec = {QStringLiteral("CPENTA"), 3, {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 9, 10, 11}};
        return true;
    case VTK_PYRAMID:
        if (availablePts < 5) return false;
        spec = {QStringLiteral("CPYRAM"), 3, {0, 1, 2, 3, 4}};
        return true;
    case VTK_QUADRATIC_PYRAMID:
        if (availablePts < 13) return false;
        spec = {QStringLiteral("CPYRAM"), 3, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}};
        return true;
    default:
        return false;
    }
}

bool exportNastranBulk(const QString& fileName,
                       vtkUnstructuredGrid* grid,
                       const MshPickMap* pickMap,
                       QString* errMsg)
{
    if (!grid || !grid->GetPoints() || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法导出 Nastran 文件。"));
        return false;
    }

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
    {
        setExportError(errMsg, QObject::tr("无法创建 Nastran 文件：%1").arg(fileName));
        return false;
    }

    const DomainGroupInfo groupInfo = resolveCellGroups(grid, pickMap, false);

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);

    out << "$ Generated by Base_CAE\n";
    out << "BEGIN BULK\n";

    double p[3] = {0.0, 0.0, 0.0};
    for (vtkIdType i = 0; i < grid->GetNumberOfPoints(); ++i)
    {
        grid->GetPoint(i, p);
        out << "GRID," << (i + 1) << ",," << p[0] << "," << p[1] << "," << p[2] << "\n";
    }

    QMap<int, int> propDimByPid;
    qint64 exportedCells = 0;
    for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        NastranCellSpec spec;
        const int available = static_cast<int>(cell->GetNumberOfPoints());
        if (!nastranCellSpecFromVtkType(cell->GetCellType(), available, spec))
            continue;

        const int pid = std::max(1, groupInfo.cellGroupIds.value(static_cast<int>(cid), 1));
        propDimByPid[pid] = std::max(propDimByPid.value(pid, 0), spec.propDim);

        out << spec.card << "," << (cid + 1) << "," << pid;
        for (int k = 0; k < static_cast<int>(spec.vtkToNasOrder.size()); ++k)
        {
            if (k >= 6 && (k - 6) % 8 == 0)
                out << "\n+";
            out << "," << (cell->GetPointId(spec.vtkToNasOrder[static_cast<std::size_t>(k)]) + 1);
        }
        out << "\n";
        ++exportedCells;
    }

    if (exportedCells == 0)
    {
        setExportError(errMsg, QObject::tr("当前网格没有可导出为 Nastran 格式的单元。"));
        return false;
    }

    for (auto it = propDimByPid.constBegin(); it != propDimByPid.constEnd(); ++it)
    {
        const int pid = it.key();
        const int dim = it.value();
        const QString gName = sanitizeQuotedLabel(groupInfo.groupNames.value(pid),
                                                  QStringLiteral("Group_%1").arg(pid));
        out << "$ Property " << pid << ": " << gName << "\n";
        if (dim == 3)
            out << "PSOLID," << pid << ",1\n";
        else if (dim == 2)
            out << "PSHELL," << pid << ",1,1.0\n";
        else
            out << "PROD," << pid << ",1,1.0\n";
    }
    out << "MAT1,1,1.0e9,,0.25,2500.0\n";
    out << "ENDDATA\n";
    out.flush();
    return out.status() == QTextStream::Ok;
}

// ---------- Abaqus (.inp) ----------

struct AbaqusCellSpec
{
    QString typeName;
    std::vector<int> vtkToInpOrder;
};

bool abaqusCellSpecFromVtkType(int vtkType, int availablePts, AbaqusCellSpec& spec)
{
    switch (vtkType)
    {
    case VTK_TETRA:
        if (availablePts < 4) return false;
        spec = {QStringLiteral("C3D4"), {0, 1, 2, 3}};
        return true;
    case VTK_QUADRATIC_TETRA:
        if (availablePts < 10) return false;
        spec = {QStringLiteral("C3D10"), {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}};
        return true;
    case VTK_HEXAHEDRON:
        if (availablePts < 8) return false;
        spec = {QStringLiteral("C3D8"), {0, 1, 2, 3, 4, 5, 6, 7}};
        return true;
    case VTK_QUADRATIC_HEXAHEDRON:
        if (availablePts < 20) return false;
        spec = {QStringLiteral("C3D20"),
                {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19}};
        return true;
    case VTK_WEDGE:
        if (availablePts < 6) return false;
        spec = {QStringLiteral("C3D6"), {0, 1, 2, 3, 4, 5}};
        return true;
    case VTK_QUADRATIC_WEDGE:
        if (availablePts < 15) return false;
        spec = {QStringLiteral("C3D15"), {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14}};
        return true;
    case VTK_PYRAMID:
    case VTK_QUADRATIC_PYRAMID:
        if (availablePts < 5) return false;
        spec = {QStringLiteral("C3D5"), {0, 1, 2, 3, 4}};
        return true;
    case VTK_TRIANGLE:
        if (availablePts < 3) return false;
        spec = {QStringLiteral("S3"), {0, 1, 2}};
        return true;
    case VTK_QUADRATIC_TRIANGLE:
        if (availablePts < 6) return false;
        spec = {QStringLiteral("STRI65"), {0, 1, 2, 3, 4, 5}};
        return true;
    case VTK_QUAD:
    case VTK_QUADRATIC_LINEAR_QUAD:
        if (availablePts < 4) return false;
        spec = {QStringLiteral("S4"), {0, 1, 2, 3}};
        return true;
    case VTK_QUADRATIC_QUAD:
    case VTK_BIQUADRATIC_QUAD:
        if (availablePts < 8) return false;
        spec = {QStringLiteral("S8R"), {0, 1, 2, 3, 4, 5, 6, 7}};
        return true;
    case VTK_LINE:
        if (availablePts < 2) return false;
        spec = {QStringLiteral("T3D2"), {0, 1}};
        return true;
    case VTK_QUADRATIC_EDGE:
        if (availablePts < 3) return false;
        spec = {QStringLiteral("T3D3"), {0, 1, 2}};
        return true;
    default:
        return false;
    }
}

void writeAbaqusIdList(QTextStream& out, const QVector<qint64>& ids)
{
    for (int i = 0; i < ids.size(); ++i)
    {
        if (i > 0)
        {
            if (i % 16 == 0)
                out << ",\n";
            else
                out << ", ";
        }
        out << ids[i];
    }
    out << "\n";
}

bool exportAbaqusInp(const QString& fileName,
                     vtkUnstructuredGrid* grid,
                     const MshPickMap* pickMap,
                     QString* errMsg)
{
    if (!grid || !grid->GetPoints() || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法导出 Abaqus (.inp) 文件。"));
        return false;
    }

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
    {
        setExportError(errMsg, QObject::tr("无法创建 Abaqus (.inp) 文件：%1").arg(fileName));
        return false;
    }

    const DomainGroupInfo groupInfo = resolveCellGroups(grid, pickMap, false);

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);

    out << "*HEADING\n";
    out << "Base_CAE Mesh Export\n";
    out << "*NODE\n";
    double p[3] = {0.0, 0.0, 0.0};
    for (vtkIdType i = 0; i < grid->GetNumberOfPoints(); ++i)
    {
        grid->GetPoint(i, p);
        out << (i + 1) << ", " << p[0] << ", " << p[1] << ", " << p[2] << "\n";
    }

    struct InpElem
    {
        qint64 id = 0;
        QVector<qint64> nodeIds;
    };
    QMap<QString, QVector<InpElem>> elemsByType;
    QMap<int, QVector<qint64>> elsetsByGroup;

    qint64 nextElemId = 1;
    for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        AbaqusCellSpec spec;
        if (!abaqusCellSpecFromVtkType(cell->GetCellType(), static_cast<int>(cell->GetNumberOfPoints()), spec))
            continue;

        InpElem elem;
        elem.id = nextElemId++;
        elem.nodeIds.reserve(static_cast<int>(spec.vtkToInpOrder.size()));
        for (int idx : spec.vtkToInpOrder)
            elem.nodeIds.push_back(static_cast<qint64>(cell->GetPointId(idx)) + 1);

        const int gid = groupInfo.cellGroupIds.value(static_cast<int>(cid), 1);
        elsetsByGroup[gid].push_back(elem.id);
        elemsByType[spec.typeName].push_back(std::move(elem));
    }

    if (elemsByType.isEmpty())
    {
        setExportError(errMsg, QObject::tr("当前网格没有可导出为 Abaqus (.inp) 的单元类型。"));
        return false;
    }

    for (auto it = elemsByType.constBegin(); it != elemsByType.constEnd(); ++it)
    {
        out << "*ELEMENT, TYPE=" << it.key() << "\n";
        for (const InpElem& e : it.value())
        {
            // Abaqus limits each record line to 16 entries (id + 15 node IDs, then continuation).
            out << e.id;
            int col = 1;
            for (int k = 0; k < e.nodeIds.size(); ++k)
            {
                if (col >= 16)
                {
                    out << ",\n";
                    col = 0;
                }
                else
                {
                    out << ", ";
                }
                out << e.nodeIds[k];
                ++col;
            }
            out << "\n";
        }
    }

    QSet<QString> usedSetNames;
    auto uniqueSetName = [&](const QString& raw, const QString& fallback)
    {
        QString base = sanitizeIdentifier(raw, fallback);
        QString candidate = base;
        int suffix = 2;
        while (usedSetNames.contains(candidate.toUpper()))
            candidate = QStringLiteral("%1_%2").arg(base).arg(suffix++);
        usedSetNames.insert(candidate.toUpper());
        return candidate;
    };

    for (auto it = elsetsByGroup.constBegin(); it != elsetsByGroup.constEnd(); ++it)
    {
        const int gid = it.key();
        const QString elsetName =
            uniqueSetName(groupInfo.groupNames.value(gid), QStringLiteral("Group_%1").arg(gid));
        out << "*ELSET, ELSET=" << elsetName << "\n";
        writeAbaqusIdList(out, it.value());
    }

    if (pickMap)
    {
        const vtkIdType numPts = grid->GetNumberOfPoints();
        for (auto it = pickMap->tagSets.constBegin(); it != pickMap->tagSets.constEnd(); ++it)
        {
            const MeshTagSet& set = it.value();
            if (set.key.dim >= 3 || set.pointIds.isEmpty())
                continue;
            QVector<qint64> nodeIds;
            nodeIds.reserve(set.pointIds.size());
            for (MeshIdType pid : set.pointIds)
            {
                if (pid >= 0 && pid < numPts)
                    nodeIds.push_back(static_cast<qint64>(pid) + 1);
            }
            if (nodeIds.isEmpty())
                continue;
            std::sort(nodeIds.begin(), nodeIds.end());
            nodeIds.erase(std::unique(nodeIds.begin(), nodeIds.end()), nodeIds.end());

            const QString nsetName =
                uniqueSetName(set.name, QStringLiteral("Boundary_%1_%2").arg(set.key.dim).arg(set.key.id));
            out << "*NSET, NSET=" << nsetName << "\n";
            writeAbaqusIdList(out, nodeIds);
        }
    }

    out.flush();
    return out.status() == QTextStream::Ok;
}

// ---------- FLAC3D (.f3grid) ----------

struct FlacZoneSpec
{
    QString typeCode;
    std::vector<int> vtkToFlacOrder;
};

bool flacZoneSpecFromVtkType(int vtkType, int availablePts, FlacZoneSpec& spec)
{
    switch (vtkType)
    {
    case VTK_HEXAHEDRON:
    case VTK_QUADRATIC_HEXAHEDRON:
        if (availablePts < 8) return false;
        // Exact inverse of MeshGridIO.cpp B8 mapping (flacToVtk = {5, 7, 6, 3, 2, 4, 1, 0})
        spec = {QStringLiteral("B8"), {7, 6, 4, 3, 5, 0, 2, 1}};
        return true;
    case VTK_WEDGE:
    case VTK_QUADRATIC_WEDGE:
        if (availablePts < 6) return false;
        // Exact inverse of MeshGridIO.cpp W6 mapping (flacToVtk = {0, 3, 1, 2, 5, 4})
        spec = {QStringLiteral("W6"), {0, 2, 3, 1, 5, 4}};
        return true;
    case VTK_PYRAMID:
    case VTK_QUADRATIC_PYRAMID:
        if (availablePts < 5) return false;
        spec = {QStringLiteral("P5"), {0, 1, 3, 4, 2}};
        return true;
    case VTK_TETRA:
    case VTK_QUADRATIC_TETRA:
        if (availablePts < 4) return false;
        spec = {QStringLiteral("T4"), {0, 1, 2, 3}};
        return true;
    default:
        return false;
    }
}

bool exportFlac3DGrid(const QString& fileName,
                      vtkUnstructuredGrid* grid,
                      const MshPickMap* pickMap,
                      QString* errMsg)
{
    if (!grid || !grid->GetPoints() || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法导出 FLAC3D (.f3grid) 文件。"));
        return false;
    }

    const DomainGroupInfo groupInfo = resolveCellGroups(grid, pickMap, false);

    struct FlacZone
    {
        int id = 0;
        QString typeCode;
        QVector<int> gpIds;
    };
    QVector<FlacZone> zones;
    QMap<int, QVector<int>> groupZoneIds;
    QVector<int> pointRemap(static_cast<int>(grid->GetNumberOfPoints()), 0);
    QVector<vtkIdType> usedPoints;

    auto mapGpId = [&](vtkIdType ptIdx) -> int
    {
        int& gp = pointRemap[static_cast<int>(ptIdx)];
        if (gp == 0)
        {
            usedPoints.push_back(ptIdx);
            gp = usedPoints.size();
        }
        return gp;
    };

    int nextZoneId = 1;
    for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        FlacZoneSpec spec;
        if (!flacZoneSpecFromVtkType(cell->GetCellType(), static_cast<int>(cell->GetNumberOfPoints()), spec))
            continue;

        FlacZone z;
        z.id = nextZoneId++;
        z.typeCode = spec.typeCode;
        z.gpIds.reserve(static_cast<int>(spec.vtkToFlacOrder.size()));
        for (int localIdx : spec.vtkToFlacOrder)
            z.gpIds.push_back(mapGpId(cell->GetPointId(localIdx)));

        const int gid = groupInfo.cellGroupIds.value(static_cast<int>(cid), 1);
        groupZoneIds[gid].push_back(z.id);
        zones.push_back(std::move(z));
    }

    if (zones.isEmpty())
    {
        setExportError(errMsg, QObject::tr("FLAC3D (.f3grid) 仅支持三维体网格单元，当前网格不含三维体单元。"));
        return false;
    }

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
    {
        setExportError(errMsg, QObject::tr("无法创建 FLAC3D 文件：%1").arg(fileName));
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);

    out << "* FLAC3D grid generated by Base_CAE\n";
    out << "*GRIDPOINTS\n";
    double p[3] = {0.0, 0.0, 0.0};
    for (int idx = 0; idx < usedPoints.size(); ++idx)
    {
        grid->GetPoint(usedPoints[idx], p);
        out << "G " << (idx + 1) << " " << p[0] << " " << p[1] << " " << p[2] << "\n";
    }

    out << "*ZONES\n";
    for (const FlacZone& z : zones)
    {
        out << "Z " << z.typeCode << " " << z.id;
        for (int gp : z.gpIds)
            out << " " << gp;
        out << "\n";
    }

    out << "*GROUPS\n";
    for (auto it = groupZoneIds.constBegin(); it != groupZoneIds.constEnd(); ++it)
    {
        const int gid = it.key();
        const QString groupName =
            sanitizeQuotedLabel(groupInfo.groupNames.value(gid), QStringLiteral("Group_%1").arg(gid));
        out << "ZGROUP \"" << groupName << "\" SLOT \"Default\"\n";
        const QVector<int>& zids = it.value();
        for (int i = 0; i < zids.size(); ++i)
        {
            if (i > 0 && (i % 10) == 0)
                out << "\n";
            else if (i > 0)
                out << " ";
            out << zids[i];
        }
        out << "\n";
    }

    out.flush();
    return out.status() == QTextStream::Ok;
}

// ---------- Surface extraction for STL (.stl) & OBJ (.obj) ----------

vtkSmartPointer<vtkPolyData> extractSurfacePolyData(vtkUnstructuredGrid* grid, QString* errMsg)
{
    if (!grid || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("网格为空，无法提取表面网格。"));
        return nullptr;
    }

    auto surfaceFilter = vtkSmartPointer<vtkDataSetSurfaceFilter>::New();
    surfaceFilter->SetInputData(grid);
    surfaceFilter->PassThroughCellIdsOn();
    surfaceFilter->PassThroughPointIdsOn();
    surfaceFilter->Update();

    vtkPolyData* rawPoly = surfaceFilter->GetOutput();
    if (!rawPoly || rawPoly->GetNumberOfPoints() <= 0 || rawPoly->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("当前网格不含可导出的表面多边形单元。"));
        return nullptr;
    }

    auto copy = vtkSmartPointer<vtkPolyData>::New();
    copy->ShallowCopy(rawPoly);
    return copy;
}

bool exportStlSurface(const QString& fileName, vtkUnstructuredGrid* grid, QString* errMsg)
{
    auto surface = extractSurfacePolyData(grid, errMsg);
    if (!surface)
        return false;

    auto triFilter = vtkSmartPointer<vtkTriangleFilter>::New();
    triFilter->SetInputData(surface);
    triFilter->PassLinesOff();
    triFilter->PassVertsOff();
    triFilter->Update();

    vtkPolyData* triPoly = triFilter->GetOutput();
    if (!triPoly || triPoly->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("当前网格无法三角化为有效 STL 表面。"));
        return false;
    }

    return writeViaStagingIfNeeded(
        fileName,
        [&](const QString& stagingPath)
        {
            auto writer = vtkSmartPointer<vtkSTLWriter>::New();
            writer->SetFileName(QFile::encodeName(stagingPath).constData());
            writer->SetInputData(triPoly);
            writer->SetFileTypeToBinary();
            if (writer->Write() != 1)
            {
                setExportError(errMsg, QObject::tr("写入 STL 文件失败：%1").arg(fileName));
                return false;
            }
            return true;
        },
        errMsg);
}

bool exportObjSurface(const QString& fileName,
                      vtkUnstructuredGrid* grid,
                      const MshPickMap* pickMap,
                      QString* errMsg)
{
    auto surface = extractSurfacePolyData(grid, errMsg);
    if (!surface)
        return false;

    const DomainGroupInfo groupInfo = resolveCellGroups(grid, pickMap, false);
    vtkIdTypeArray* origCellIds = vtkIdTypeArray::SafeDownCast(
        surface->GetCellData() ? surface->GetCellData()->GetArray("vtkOriginalCellIds") : nullptr);

    QMap<int, QVector<QVector<qint64>>> facesByGroup;
    const vtkIdType nSurfaceCells = surface->GetNumberOfCells();
    for (vtkIdType scid = 0; scid < nSurfaceCells; ++scid)
    {
        vtkCell* cell = surface->GetCell(scid);
        if (!cell || cell->GetCellDimension() != 2 || cell->GetNumberOfPoints() < 3)
            continue;

        QVector<qint64> facePts;
        facePts.reserve(static_cast<int>(cell->GetNumberOfPoints()));
        for (int k = 0; k < cell->GetNumberOfPoints(); ++k)
            facePts.push_back(static_cast<qint64>(cell->GetPointId(k)) + 1);

        int gid = 1;
        if (origCellIds && scid < origCellIds->GetNumberOfTuples())
        {
            const vtkIdType srcCid = origCellIds->GetValue(scid);
            if (srcCid >= 0 && srcCid < groupInfo.cellGroupIds.size())
                gid = groupInfo.cellGroupIds[static_cast<int>(srcCid)];
        }
        facesByGroup[gid].push_back(std::move(facePts));
    }

    if (facesByGroup.isEmpty())
    {
        setExportError(errMsg, QObject::tr("当前网格不含可导出为 OBJ 的面片单元。"));
        return false;
    }

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
    {
        setExportError(errMsg, QObject::tr("无法创建 OBJ 文件：%1").arg(fileName));
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);

    out << "# Generated by Base_CAE\n";
    double p[3] = {0.0, 0.0, 0.0};
    for (vtkIdType pid = 0; pid < surface->GetNumberOfPoints(); ++pid)
    {
        surface->GetPoint(pid, p);
        out << "v " << p[0] << " " << p[1] << " " << p[2] << "\n";
    }

    for (auto it = facesByGroup.constBegin(); it != facesByGroup.constEnd(); ++it)
    {
        const int gid = it.key();
        const QString gName =
            sanitizeIdentifier(groupInfo.groupNames.value(gid), QStringLiteral("Group_%1").arg(gid));
        out << "g " << gName << "\n";
        for (const auto& face : it.value())
        {
            out << "f";
            for (qint64 idx : face)
                out << " " << idx;
            out << "\n";
        }
    }

    out.flush();
    return out.status() == QTextStream::Ok;
}

MeshExportFormat inferFormatFromExtension(const QString& fileName)
{
    const QString ext = QFileInfo(fileName).suffix().toLower();
    if (ext == QLatin1String("msh")) return MeshExportFormat::GmshMsh41;
    if (ext == QLatin1String("dat")) return MeshExportFormat::IiinDat;
    if (ext == QLatin1String("vtk")) return MeshExportFormat::VtkLegacy;
    if (ext == QLatin1String("vtu")) return MeshExportFormat::VtuXml;
    if (ext == QLatin1String("nas") || ext == QLatin1String("bdf") || ext == QLatin1String("nss"))
        return MeshExportFormat::Nastran;
    if (ext == QLatin1String("inp")) return MeshExportFormat::AbaqusInp;
    if (ext == QLatin1String("f3grid") || ext == QLatin1String("flac3d"))
        return MeshExportFormat::Flac3D;
    if (ext == QLatin1String("stl")) return MeshExportFormat::StlSurface;
    if (ext == QLatin1String("obj")) return MeshExportFormat::ObjSurface;
    return MeshExportFormat::Auto;
}

} // namespace

QString MeshExporter::fileDialogFilters()
{
    return QStringLiteral(
        "Gmsh 网格文件 MSH 4.1 (*.msh);;"
        "Gmsh 网格文件 MSH 2.2 (*.msh);;"
        "计算网格文件 IIIN (*.dat);;"
        "VTK 传统网格文件 (*.vtk);;"
        "VTK XML 网格文件 (*.vtu);;"
        "Nastran 网格文件 (*.nas);;"
        "Abaqus 网格文件 (*.inp);;"
        "FLAC3D 网格文件 (*.f3grid);;"
        "STL 表面网格文件 (*.stl);;"
        "OBJ 表面网格文件 (*.obj)");
}

QString MeshExporter::formatDisplayName(MeshExportFormat format)
{
    switch (format)
    {
    case MeshExportFormat::GmshMsh41: return QStringLiteral("Gmsh MSH 4.1 (*.msh)");
    case MeshExportFormat::GmshMsh22: return QStringLiteral("Gmsh MSH 2.2 (*.msh)");
    case MeshExportFormat::IiinDat: return QStringLiteral("IIIN (*.dat)");
    case MeshExportFormat::VtkLegacy: return QStringLiteral("VTK (*.vtk)");
    case MeshExportFormat::VtuXml: return QStringLiteral("VTK XML (*.vtu)");
    case MeshExportFormat::Nastran: return QStringLiteral("Nastran (*.nas)");
    case MeshExportFormat::AbaqusInp: return QStringLiteral("Abaqus (*.inp)");
    case MeshExportFormat::Flac3D: return QStringLiteral("FLAC3D (*.f3grid)");
    case MeshExportFormat::StlSurface: return QStringLiteral("STL (*.stl)");
    case MeshExportFormat::ObjSurface: return QStringLiteral("OBJ (*.obj)");
    default: return QStringLiteral("Auto");
    }
}

QString MeshExporter::defaultSuffix(MeshExportFormat format)
{
    switch (format)
    {
    case MeshExportFormat::GmshMsh41:
    case MeshExportFormat::GmshMsh22:
        return QStringLiteral("msh");
    case MeshExportFormat::IiinDat:
        return QStringLiteral("dat");
    case MeshExportFormat::VtkLegacy:
        return QStringLiteral("vtk");
    case MeshExportFormat::VtuXml:
        return QStringLiteral("vtu");
    case MeshExportFormat::Nastran:
        return QStringLiteral("nas");
    case MeshExportFormat::AbaqusInp:
        return QStringLiteral("inp");
    case MeshExportFormat::Flac3D:
        return QStringLiteral("f3grid");
    case MeshExportFormat::StlSurface:
        return QStringLiteral("stl");
    case MeshExportFormat::ObjSurface:
        return QStringLiteral("obj");
    default:
        return QStringLiteral("msh");
    }
}

MeshExportFormat MeshExporter::formatFromFilter(const QString& selectedFilter)
{
    if (selectedFilter.contains(QStringLiteral("MSH 2.2"), Qt::CaseInsensitive))
        return MeshExportFormat::GmshMsh22;
    if (selectedFilter.contains(QStringLiteral("MSH 4.1"), Qt::CaseInsensitive) ||
        selectedFilter.contains(QStringLiteral("*.msh"), Qt::CaseInsensitive))
        return MeshExportFormat::GmshMsh41;
    if (selectedFilter.contains(QStringLiteral("*.dat"), Qt::CaseInsensitive))
        return MeshExportFormat::IiinDat;
    if (selectedFilter.contains(QStringLiteral("*.vtu"), Qt::CaseInsensitive))
        return MeshExportFormat::VtuXml;
    if (selectedFilter.contains(QStringLiteral("*.vtk"), Qt::CaseInsensitive))
        return MeshExportFormat::VtkLegacy;
    if (selectedFilter.contains(QStringLiteral("*.nas"), Qt::CaseInsensitive))
        return MeshExportFormat::Nastran;
    if (selectedFilter.contains(QStringLiteral("*.inp"), Qt::CaseInsensitive))
        return MeshExportFormat::AbaqusInp;
    if (selectedFilter.contains(QStringLiteral("*.f3grid"), Qt::CaseInsensitive))
        return MeshExportFormat::Flac3D;
    if (selectedFilter.contains(QStringLiteral("*.stl"), Qt::CaseInsensitive))
        return MeshExportFormat::StlSurface;
    if (selectedFilter.contains(QStringLiteral("*.obj"), Qt::CaseInsensitive))
        return MeshExportFormat::ObjSurface;
    return MeshExportFormat::Auto;
}

bool MeshExporter::resolveSavePathAndFormat(const QString& rawPath,
                                            const QString& selectedFilter,
                                            QString& resolvedPath,
                                            MeshExportFormat& resolvedFormat,
                                            QString* errMsg)
{
    resolvedPath = rawPath.trimmed();
    if (resolvedPath.isEmpty())
    {
        setExportError(errMsg, QObject::tr("未指定导出文件路径。"));
        return false;
    }

    const QFileInfo fi(resolvedPath);
    const QString suffix = fi.suffix().toLower();
    if (suffix.isEmpty())
    {
        MeshExportFormat fromFilter = formatFromFilter(selectedFilter);
        if (fromFilter == MeshExportFormat::Auto)
            fromFilter = MeshExportFormat::GmshMsh41;
        resolvedFormat = fromFilter;
        resolvedPath += QLatin1Char('.') + defaultSuffix(resolvedFormat);
        return true;
    }

    if (suffix == QLatin1String("msh"))
    {
        resolvedFormat = (formatFromFilter(selectedFilter) == MeshExportFormat::GmshMsh22)
                             ? MeshExportFormat::GmshMsh22
                             : MeshExportFormat::GmshMsh41;
        return true;
    }

    resolvedFormat = inferFormatFromExtension(resolvedPath);
    if (resolvedFormat == MeshExportFormat::Auto)
    {
        setExportError(
            errMsg,
            QObject::tr("不支持的网格导出扩展名 .%1，请选择：.msh / .dat / .vtk / .vtu / .nas / .inp / .f3grid / .stl / .obj")
                .arg(suffix));
        return false;
    }
    return true;
}

bool MeshExporter::exportMesh(const QString& fileName,
                              MeshExportFormat format,
                              vtkUnstructuredGrid* grid,
                              const MshPickMap* pickMap,
                              int verticalAxis,
                              QString* errMsg)
{
    if (fileName.trimmed().isEmpty())
    {
        setExportError(errMsg, QObject::tr("未指定导出文件路径。"));
        return false;
    }
    if (!grid || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
    {
        setExportError(errMsg, QObject::tr("当前网格为空，无法导出。"));
        return false;
    }

    MeshExportFormat effectiveFormat = format;
    if (effectiveFormat == MeshExportFormat::Auto)
        effectiveFormat = inferFormatFromExtension(fileName);

    const QDir parentDir = QFileInfo(fileName).dir();
    if (!parentDir.exists() && !parentDir.mkpath(QStringLiteral(".")))
    {
        setExportError(errMsg, QObject::tr("无法创建导出目录：%1").arg(parentDir.absolutePath()));
        return false;
    }

    switch (effectiveFormat)
    {
    case MeshExportFormat::GmshMsh41:
        return exportGmshMsh41(fileName, grid, pickMap, errMsg);
    case MeshExportFormat::GmshMsh22:
        return exportGmshMsh22(fileName, grid, pickMap, errMsg);
    case MeshExportFormat::IiinDat:
        return MeshGridIO::instance().exportIiinFile(fileName, grid, errMsg, verticalAxis);
    case MeshExportFormat::VtkLegacy:
        return exportVtkLegacy(fileName, grid, errMsg);
    case MeshExportFormat::VtuXml:
        return exportVtuXml(fileName, grid, errMsg);
    case MeshExportFormat::Nastran:
        return exportNastranBulk(fileName, grid, pickMap, errMsg);
    case MeshExportFormat::AbaqusInp:
        return exportAbaqusInp(fileName, grid, pickMap, errMsg);
    case MeshExportFormat::Flac3D:
        return exportFlac3DGrid(fileName, grid, pickMap, errMsg);
    case MeshExportFormat::StlSurface:
        return exportStlSurface(fileName, grid, errMsg);
    case MeshExportFormat::ObjSurface:
        return exportObjSurface(fileName, grid, pickMap, errMsg);
    default:
        setExportError(errMsg, QObject::tr("无法识别目标网格导出格式：%1").arg(fileName));
        return false;
    }
}

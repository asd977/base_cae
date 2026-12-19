#include "core/MeshSnapshotState.h"
#include <MeshWorkingPaths.h>
#include "MeshModuleController.h"

#include <EventManager.h>
#include <ContextMenuHub.h>
#include <BarElementPlacementWidget.h>
#include <GridEditingWidget.h>
#include <MeshGlobalMeshingWidget.h>
#include <MeshGroupingWidget.h>
#include <MeshImportSettingsWidget.h>
#include <MeshQualityCheckWidget.h>
#include "MeshTopologyAudit.h"
#include <MeshSingleMeshingWidget.h>
#include "MeshSmeshSubmeshWidget.h"
#include "core/MeshFaceSizePolicy.h"
#include "core/MeshEntityIdParser.h"
#include "MeshSmeshTetWidget.h"
#include "MeshVolumeControlWidget.h"
#include "MeshFaceControlWidget.h"
#include "MeshEdgeControlWidget.h"
#include "MeshSmeshSweepWidget.h"
#include "MeshSmeshPartitionWidget.h"
#include "SmeshMeshGenerator.h"
#include "MeshExporter.h"
#include "core/MeshDomainClassifier.h"
#include "core/SmeshGridMerger.h"
#include <PickManager.h>
#include <HighlightOverlay.h>
#include <ProjectNode.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>
#include <ServiceRegistry.h>
#include <QScopedValueRollback>
#include <qfiledialog.h>
#include <services/OutputService.h>
#include <services/PreProcessingService.h>
#include <services/MaterialManagerService.h>
#include <services/ProjectManagerService.h>
#include <services/UiFrameService.h>
#include <services/VisualWidgetService.h>
#include <vtkActor.h>
#include <vtkAbstractArray.h>
#include <vtkAppendFilter.h>
#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkCharArray.h>
#include <vtkDataSetMapper.h>
#include <vtkDataArray.h>
#include <vtkDataSet.h>
#include <vtkDataSetAttributes.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkExtractCells.h>
#include <vtkFieldData.h>
#include <vtkHexahedron.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkIntArray.h>
#include <vtkLookupTable.h>
#include <vtkMapper.h>
#include <vtkPointLocator.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkProperty.h>
#include <vtkPyramid.h>
#include <vtkTetra.h>
#include <vtkUnstructuredGrid.h>
#include <vtkUnstructuredGridReader.h>
#include <vtkWedge.h>
#include <vtkXMLPolyDataReader.h>
#include <vtkXMLPolyDataWriter.h>
#include <vtkXMLUnstructuredGridReader.h>
#include <vtkXMLUnstructuredGridWriter.h>
#include <vtkStringArray.h>
#include <vtkVariant.h>

#include <QByteArray>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QSet>
#include <QStringList>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>


#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace
{

constexpr int MIN_EDGE_POINTS   = 2;
constexpr int MIN_FACE_POINTS   = 3;
constexpr int MAX_MESH_DIM      = 3;
constexpr int FIRST_COMPUTABLE_MATYPE = 2;
constexpr int FIRST_AUTO_MATYPE = 3;
constexpr int MAX_SOLVER_MATYPE = 300;
constexpr double CENTER_FACTOR  = 0.5;
constexpr double DEFAULT_ALPHA  = 1.0;

struct GridQualityRuntime
{
    MeshQualityCheckOptions options;
    QByteArray outputBytes;
    QSet<QString> answeredPrompts;
    bool finalAnswerSent = false;
    bool iiidirRestored = false;
    bool reportedError = false;
    int highestStep = -1;
    int unsupportedElementType = -1;
};

static const QStringList& gridQualityCaseNames()
{
    static const QStringList names = {
        QStringLiteral("全面检查"),
        QStringLiteral("研究对象合理性检查"),
        QStringLiteral("垂直轴合理性检查"),
        QStringLiteral("单元材料检查"),
        QStringLiteral("单元类型合理性检查"),
        QStringLiteral("单元施工层检查"),
        QStringLiteral("单元重复性检查"),
        QStringLiteral("单元其他属性合理性检查"),
        QStringLiteral("杆单元端点位置检查"),
        QStringLiteral("线对线及点对点单元检查"),
        QStringLiteral("共线不合理节点检查"),
        QStringLiteral("同坐标不同节点编号检查"),
        QStringLiteral("计算范围检查"),
        QStringLiteral("土坝计算层检查"),
        QStringLiteral("单元节点排序检查"),
        QStringLiteral("雅可比求逆检查"),
        QStringLiteral("夹层单元厚度检查"),
        QStringLiteral("单元长细比检查"),
        QStringLiteral("土坝悬空填筑单元检查"),
        QStringLiteral("材料参数合理性检查")};
    return names;
}

static QString gridQualityCaseDisplayName(int checkCase)
{
    const auto& names = gridQualityCaseNames();
    if (checkCase < 0 || checkCase >= names.size())
        return QString::number(checkCase);
    return QStringLiteral("%1：%2").arg(checkCase).arg(names.at(checkCase));
}

static QString gridQualityObjectDisplayName(int objectType)
{
    switch (objectType)
    {
    case 6: return QStringLiteral("洞室");
    case 8: return QStringLiteral("均质坝");
    case 7: return QStringLiteral("边坡");
    default: return QStringLiteral("洞室");
    }
}

static bool meshDomainKeyIsValid(const DomainKey& key)
{
    return !key.category.trimmed().isEmpty() && key.dim >= 0 && key.id != 0;
}

static const char* kMeshMapFileName = PublicConstants::kMeshMapFileName;
static constexpr char kMeshBinaryCacheFileName[] = u8"工程数据/mesh_snapshot.cache.vtu";
static constexpr char kMeshSurfaceCacheFileName[] = u8"工程数据/mesh_surface_mapped_v2.cache.vtp";
static constexpr char kMeshLegacyOuterSurfaceCacheFileName[] = u8"工程数据/mesh_surface.cache.vtp";
static constexpr int kMeshDisplayCacheVersion = 4;
static constexpr char kMeshLineCacheFileName[] = u8"工程数据/mesh_line.cache.vtu";
// 与 MeshGridIO 的 IIIN 退化拓扑恢复规则同步。旧二进制缓存没有此版本标记，
// 或版本较低时，必须从 IIIN 权威快照重新解析，避免旧 TOPOLOGY_TYPE 锁死。
static constexpr char kIiinTopologySchemaVersionArrayName[] = "IIIN_TOPOLOGY_SCHEMA_VERSION";
static constexpr int kIiinTopologySchemaVersion = 2;

// 大网格保存优化：
// 1) IIIN/DAT 网格快照只有在网格对象真正变更后才重写；
// 2) MATYPE/LAYER 来自 vtkCellData，保存工程时不再把每个单元 id 全量写入 mesh_map.json；
// 3) cell_id_to_domain_tags 是运行期反查缓存，可由 tagSets + 网格 CellData 重建，不再落盘。
static QHash<QString, MeshSnapshotState> s_savedSnapshots;

static QString normalizedProjectPathKey(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

static bool shouldRewriteGridSnapshot(const QString& snapshotPath, vtkUnstructuredGrid* grid)
{
    if (!grid || grid->GetNumberOfCells() <= 0)
        return false;

    if (!QFileInfo::exists(snapshotPath))
        return true;

    const QString key = normalizedProjectPathKey(snapshotPath);
    return !s_savedSnapshots.value(key).matches(grid,snapshotPath);
}

static void markGridSnapshotSaved(const QString& snapshotPath, vtkUnstructuredGrid* grid)
{
    if (!grid)
        return;

    s_savedSnapshots[normalizedProjectPathKey(snapshotPath)].remember(grid,snapshotPath);
}

static bool meshCacheIsFresh(const QString& cachePath, const QString& sourcePath)
{
    const QFileInfo cacheInfo(cachePath);
    const QFileInfo sourceInfo(sourcePath);
    if (!cacheInfo.exists() || !cacheInfo.isFile() || cacheInfo.size() <= 0)
        return false;
    if (!sourceInfo.exists() || !sourceInfo.isFile())
        return false;
    return cacheInfo.lastModified() >= sourceInfo.lastModified();
}

static bool meshPathIsAscii(const QString& path)
{
    for (const QChar ch : path)
        if (ch.unicode() > 0x7f)
            return false;
    return true;
}

static QString meshShortPathName(const QString& path)
{
#ifdef Q_OS_WIN
    if (meshPathIsAscii(path))
        return path;
    const DWORD length = GetShortPathNameW(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr, 0);
    if (length == 0)
        return QString();
    std::wstring buffer(static_cast<size_t>(length), L'\0');
    const DWORD written = GetShortPathNameW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                            buffer.data(), length);
    if (written == 0 || written >= length)
        return QString();
    buffer.resize(written);
    return QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(buffer.size()));
#else
    return path;
#endif
}

static QString meshVtkReadablePath(const QString& path)
{
    if (meshPathIsAscii(path))
        return path;
    const QString shortPath = meshShortPathName(path);
    return shortPath.isEmpty() ? path : shortPath;
}

static QString meshVtkWritablePath(const QString& path)
{
    if (meshPathIsAscii(path))
        return path;

    const QFileInfo info(path);
    const QString shortDir = meshShortPathName(info.absolutePath());
    if (!shortDir.isEmpty())
        return QDir(shortDir).filePath(info.fileName());
    return path;
}

static QString generatedMeshGeometryStamp(vtkUnstructuredGrid* grid)
{
    if (!grid || !grid->GetCellData()->GetArray("src_part"))
        return {};
    auto* stamp = vtkStringArray::SafeDownCast(grid->GetFieldData()->GetAbstractArray("SmeshGeometryStamp"));
    if (!stamp || stamp->GetNumberOfValues() != 1)
        return {};
    const auto value = QString::fromStdString(stamp->GetValue(0));
    return value.startsWith(QStringLiteral("brep-v1:")) ? value : QString{};
}

static bool meshGridHasCurrentIiinTopologySchema(vtkUnstructuredGrid* grid)
{
    if (!grid || !grid->GetFieldData() || !grid->GetCellData())
        return false;

    auto* version = vtkIntArray::SafeDownCast(
        grid->GetFieldData()->GetArray(kIiinTopologySchemaVersionArrayName));
    if (!version || version->GetNumberOfTuples() < 1 ||
        version->GetValue(0) != kIiinTopologySchemaVersion)
    {
        return false;
    }

    vtkDataArray* topology = grid->GetCellData()->GetArray("TOPOLOGY_TYPE");
    vtkDataArray* pattern = grid->GetCellData()->GetArray("IIIN_CONNECTIVITY_PATTERN");
    const vtkIdType cellCount = grid->GetNumberOfCells();
    return topology && pattern &&
           topology->GetNumberOfTuples() == cellCount &&
           pattern->GetNumberOfTuples() == cellCount;
}

static bool ensureMeshCacheParentDirectory(const QString& path)
{
    const QString parentPath = QFileInfo(path).absolutePath();
    if (parentPath.isEmpty())
        return false;

    QDir parent(parentPath);
    if (parent.exists())
        return true;

    return QDir().mkpath(parentPath) && QDir(parentPath).exists();
}

// Some VTK builds on Windows still open XML files through a narrow-char path.
// When the project contains Chinese directory names and no usable 8.3 short path
// exists, let VTK work on an ASCII staging file and let Qt move/copy it to the
// real Unicode path afterwards.
static QString meshAsciiStagingPath(const QString& targetPath)
{
    QDir dir(QFileInfo(targetPath).absolutePath());
    while (true)
    {
        const QString candidate = dir.absolutePath();
        if (meshPathIsAscii(candidate) && QFileInfo(candidate).isDir())
        {
            const QString fileName =
                QStringLiteral(".geocae_vtk_%1_%2_%3")
                    .arg(QCoreApplication::applicationPid())
                    .arg(QString::number(qHash(QFileInfo(targetPath).absoluteFilePath()), 16))
                    .arg(QFileInfo(targetPath).fileName());
            return dir.filePath(fileName);
        }

        if (!dir.cdUp())
            break;
    }
    return QString();
}

static QString prepareMeshVtkReadablePath(const QString& path, bool& staged)
{
    staged = false;
    const QString vtkPath = meshVtkReadablePath(path);
    if (meshPathIsAscii(vtkPath))
        return vtkPath;

    const QString stagingPath = meshAsciiStagingPath(path);
    if (stagingPath.isEmpty())
        return vtkPath;

    QFile::remove(stagingPath);
    if (!QFile::copy(path, stagingPath))
        return vtkPath;

    staged = true;
    return stagingPath;
}

static QString prepareMeshVtkWritablePath(const QString& path, bool& staged)
{
    staged = false;
    if (!ensureMeshCacheParentDirectory(path))
        return QString();

    const QString vtkPath = meshVtkWritablePath(path);
    if (meshPathIsAscii(vtkPath))
        return vtkPath;

    const QString stagingPath = meshAsciiStagingPath(path);
    if (stagingPath.isEmpty())
        return vtkPath;

    QFile::remove(stagingPath);
    staged = true;
    return stagingPath;
}

static bool commitMeshVtkStagingFile(const QString& stagingPath, const QString& targetPath)
{
    QFile::remove(targetPath);

    // Same-volume rename is normally enough. Keep copy as a safe fallback.
    if (QFile::rename(stagingPath, targetPath))
        return true;

    if (QFile::copy(stagingPath, targetPath))
    {
        QFile::remove(stagingPath);
        return true;
    }

    QFile::remove(stagingPath);
    return false;
}

static vtkSmartPointer<vtkUnstructuredGrid> readMeshGridCache(const QString& path)
{
    if (!QFileInfo::exists(path))
        return nullptr;

    bool staged = false;
    const QString readablePath = prepareMeshVtkReadablePath(path, staged);
    auto reader = vtkSmartPointer<vtkXMLUnstructuredGridReader>::New();
    const QByteArray encoded = QFile::encodeName(readablePath);
    reader->SetFileName(encoded.constData());
    reader->Update();
    if (staged)
        QFile::remove(readablePath);

    vtkUnstructuredGrid* output = reader->GetOutput();
    if (!output || output->GetNumberOfCells() <= 0 || output->GetNumberOfPoints() <= 0)
        return nullptr;
    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    grid->ShallowCopy(output);
    return grid;
}

static vtkSmartPointer<vtkPolyData> readMeshSurfaceCache(const QString& path)
{
    if (!QFileInfo::exists(path))
        return nullptr;

    bool staged = false;
    const QString readablePath = prepareMeshVtkReadablePath(path, staged);
    auto reader = vtkSmartPointer<vtkXMLPolyDataReader>::New();
    const QByteArray encoded = QFile::encodeName(readablePath);
    reader->SetFileName(encoded.constData());
    reader->Update();
    if (staged)
        QFile::remove(readablePath);

    vtkPolyData* output = reader->GetOutput();
    if (!output || output->GetNumberOfCells() <= 0 || output->GetNumberOfPoints() <= 0)
        return nullptr;
    auto surface = vtkSmartPointer<vtkPolyData>::New();
    surface->ShallowCopy(output);
    return surface;
}

static bool writeMeshGridCache(const QString& path, vtkUnstructuredGrid* grid)
{
    if (!grid || grid->GetNumberOfCells() <= 0)
        return false;

    bool staged = false;
    const QString writablePath = prepareMeshVtkWritablePath(path, staged);
    if (writablePath.isEmpty())
        return false;

    auto writer = vtkSmartPointer<vtkXMLUnstructuredGridWriter>::New();
    const QByteArray encoded = QFile::encodeName(writablePath);
    writer->SetFileName(encoded.constData());
    writer->SetInputData(grid);
    writer->SetDataModeToBinary();
    const bool ok = writer->Write() == 1;

    if (!staged)
        return ok;
    if (!ok)
    {
        QFile::remove(writablePath);
        return false;
    }
    return commitMeshVtkStagingFile(writablePath, path);
}

static bool writeMeshSurfaceCache(const QString& path, vtkPolyData* surface)
{
    if (!surface || surface->GetNumberOfCells() <= 0)
        return false;

    bool staged = false;
    const QString writablePath = prepareMeshVtkWritablePath(path, staged);
    if (writablePath.isEmpty())
        return false;

    auto writer = vtkSmartPointer<vtkXMLPolyDataWriter>::New();
    const QByteArray encoded = QFile::encodeName(writablePath);
    writer->SetFileName(encoded.constData());
    writer->SetInputData(surface);
    writer->SetDataModeToBinary();
    const bool ok = writer->Write() == 1;

    if (!staged)
        return ok;
    if (!ok)
    {
        QFile::remove(writablePath);
        return false;
    }
    return commitMeshVtkStagingFile(writablePath, path);
}

static double defaultNumericArrayValue(const QString& name, vtkIdType tuple)
{
    if (name.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0)
        return 2.0;
    if (name.compare(QStringLiteral("LAYER"), Qt::CaseInsensitive) == 0)
        return 1.0;
    if (name.compare(QStringLiteral("node_id"), Qt::CaseInsensitive) == 0 ||
        name.compare(QStringLiteral("elem_id"), Qt::CaseInsensitive) == 0)
    {
        return static_cast<double>(tuple + 1);
    }
    if (name.startsWith(QStringLiteral("vtkOriginal"), Qt::CaseInsensitive))
        return static_cast<double>(tuple);
    return 0.0;
}

static bool normalizeAttributeTupleCounts(vtkDataSetAttributes* attributes,
                                          vtkIdType expectedTuples,
                                          const QString& association,
                                          bool reportRepairs)
{
    if (!attributes || expectedTuples < 0)
        return false;

    bool changed = false;
    for (int arrayIndex = 0; arrayIndex < attributes->GetNumberOfArrays(); ++arrayIndex)
    {
        vtkAbstractArray* abstractArray = attributes->GetAbstractArray(arrayIndex);
        if (!abstractArray)
            continue;
        const vtkIdType oldTuples = abstractArray->GetNumberOfTuples();
        if (oldTuples == expectedTuples)
            continue;

        const QString name = QString::fromUtf8(
            abstractArray->GetName() ? abstractArray->GetName() : "未命名");
        const int components = qMax(1, abstractArray->GetNumberOfComponents());
        // SetNumberOfTuples() may reallocate without copying the old buffer.
        // Resize() explicitly preserves existing values; Insert* then advances
        // the valid range while initializing only newly added tuples.
        if (!abstractArray->Resize(expectedTuples))
        {
            if (reportRepairs)
            {
                qWarning().noquote()
                    << QStringLiteral("__RAW__[网格数据修复] %1数组“%2”无法调整为 %3 个元组。")
                           .arg(association, name)
                           .arg(expectedTuples);
            }
            continue;
        }

        if (expectedTuples > oldTuples)
        {
            if (vtkDataArray* dataArray = vtkDataArray::SafeDownCast(abstractArray))
            {
                for (vtkIdType tuple = oldTuples; tuple < expectedTuples; ++tuple)
                {
                    const double defaultValue = defaultNumericArrayValue(name, tuple);
                    for (int component = 0; component < components; ++component)
                        dataArray->InsertComponent(tuple, component, defaultValue);
                }
            }
            else if (auto* stringArray = vtkStringArray::SafeDownCast(abstractArray))
            {
                for (vtkIdType value = oldTuples * components;
                     value < expectedTuples * components; ++value)
                {
                    stringArray->InsertValue(value, std::string());
                }
            }
            else
            {
                for (vtkIdType value = oldTuples * components;
                     value < expectedTuples * components; ++value)
                {
                    abstractArray->InsertVariantValue(value, vtkVariant());
                }
            }
        }

        if (reportRepairs)
        {
            qWarning().noquote()
                << QStringLiteral("__RAW__[网格数据修复] %1数组“%2”的元组数由 %3 调整为 %4。")
                       .arg(association, name)
                       .arg(oldTuples)
                       .arg(expectedTuples);
        }
        changed = true;
    }
    return changed;
}

static bool normalizeGridAttributeTupleCounts(vtkUnstructuredGrid* grid,
                                              bool reportRepairs = true,
                                              bool recoverBarGroups = true)
{
    if (!grid)
        return false;
    vtkDataArray* barGroups = grid->GetCellData()->GetArray("BAR_GROUP");
    auto* barGroupNames = vtkStringArray::SafeDownCast(
        grid->GetCellData()->GetAbstractArray("BAR_GROUP_NAME"));
    const vtkIdType oldBarGroupTuples =
        barGroups ? barGroups->GetNumberOfTuples() : grid->GetNumberOfCells();
    const bool pointChanged = normalizeAttributeTupleCounts(
        grid->GetPointData(), grid->GetNumberOfPoints(), QStringLiteral("节点"), reportRepairs);
    const bool cellChanged = normalizeAttributeTupleCounts(
        grid->GetCellData(), grid->GetNumberOfCells(), QStringLiteral("单元"), reportRepairs);
    int recoveredBarCells = 0;
    if (recoverBarGroups && barGroups && oldBarGroupTuples > 0 &&
        oldBarGroupTuples < grid->GetNumberOfCells())
    {
        for (vtkIdType cid = oldBarGroupTuples; cid < grid->GetNumberOfCells(); ++cid)
        {
            vtkCell* cell = grid->GetCell(cid);
            if (!cell || cell->GetCellDimension() != 1 || cid <= 0)
                continue;
            vtkCell* previousCell = grid->GetCell(cid - 1);
            const int previousGroup = static_cast<int>(barGroups->GetTuple1(cid - 1));
            if (!previousCell || previousCell->GetCellDimension() != 1 || previousGroup <= 0)
                continue;
            barGroups->SetTuple1(cid, previousGroup);
            if (barGroupNames && cid < barGroupNames->GetNumberOfValues() &&
                cid - 1 < barGroupNames->GetNumberOfValues())
            {
                barGroupNames->SetValue(cid, barGroupNames->GetValue(cid - 1));
            }
            ++recoveredBarCells;
        }
    }
    if (reportRepairs && recoveredBarCells > 0)
    {
        qWarning().noquote()
            << QStringLiteral("__RAW__[网格数据修复] 已从相邻杆单元恢复 %1 个生成记录标记。")
                   .arg(recoveredBarCells);
    }
    if (pointChanged || cellChanged)
        grid->Modified();
    return pointChanged || cellChanged;
}

static bool isGridCellDataDomainTag(const MeshTagKey& key)
{
    return key.category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0
           || key.category == QLatin1String(kOriginalMatypeCategory)
           || key.category.compare(QStringLiteral("LAYER"), Qt::CaseInsensitive) == 0
           || key.category.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0;
}

static bool copyFileOverwrite(const QString& sourcePath, const QString& targetPath)
{
    if (sourcePath.trimmed().isEmpty() || targetPath.trimmed().isEmpty())
        return false;
    if (!QFileInfo::exists(sourcePath))
        return false;

    if (QFileInfo::exists(targetPath) && !QFile::remove(targetPath))
        return false;

    return QFile::copy(sourcePath, targetPath);
}

static vtkSmartPointer<vtkUnstructuredGrid> readVtkUnstructuredGrid(const QString& fileName,
                                                                    QString* errMsg)
{
    if (errMsg)
        errMsg->clear();

    QFile file(fileName);
    auto reader = vtkSmartPointer<vtkUnstructuredGridReader>::New();
#ifdef Q_OS_WIN
    // VTK's legacy reader opens narrow paths. QFile opens Unicode paths and
    // the mapped buffer avoids making another copy of a large mesh file.
    if (std::any_of(fileName.cbegin(), fileName.cend(), [](QChar ch) { return ch.unicode() > 127; }))
    {
        if (!file.open(QIODevice::ReadOnly) || file.size() <= 0)
        {
            if (errMsg)
                *errMsg = QStringLiteral("无法打开 VTK 网格：%1").arg(fileName);
            return nullptr;
        }
        auto* bytes = file.map(0, file.size(), QFileDevice::MapPrivateOption);
        if (!bytes)
        {
            if (errMsg)
                *errMsg = QStringLiteral("无法读取 VTK 网格：%1").arg(file.errorString());
            return nullptr;
        }
        vtkNew<vtkCharArray> data;
        data->SetArray(reinterpret_cast<char*>(bytes), static_cast<vtkIdType>(file.size()), 1);
        reader->SetInputArray(data);
        reader->ReadFromInputStringOn();
    }
    else
#endif
        reader->SetFileName(QFile::encodeName(fileName).constData());
    reader->Update();

    auto* output = reader->GetOutput();
    if (!output || output->GetNumberOfCells() <= 0)
    {
        if (errMsg)
            *errMsg = QStringLiteral("VTK mesh is empty or invalid: %1").arg(fileName);
        return nullptr;
    }

    vtkSmartPointer<vtkUnstructuredGrid> grid = output;
    MeshGridIO::setVerticalAxis(grid, 2);
    return grid;
}

static QString physicalUiNameByDim(int dim, int id)
{
    QString prefix;
    switch (dim)
    {
    case 0: prefix = QStringLiteral("点边界"); break;
    case 1: prefix = QStringLiteral("线边界"); break;
    case 2: prefix = QStringLiteral("面边界"); break;
    case 3: prefix = QStringLiteral("体域"); break;
    default: prefix = QStringLiteral("分组"); break;
    }
    return QStringLiteral("%1%2").arg(prefix).arg(id);
}

static QString normalizePhysicalUiName(int dim, int id, const QString& rawName)
{
    const QString name = rawName.trimmed();
    if (name.isEmpty())
        return physicalUiNameByDim(dim, id);

    static const QRegularExpression generatedNameRe(
        QStringLiteral("^(dim\\d+(_|-)?.*|phys_\\d+|point_\\d+|edge_\\d+|face_\\d+|volume_\\d+|MeshPoint_\\d+|MeshEdge_\\d+|MeshFace_\\d+|MeshVolume_\\d+)$"),
        QRegularExpression::CaseInsensitiveOption);
    if (generatedNameRe.match(name).hasMatch())
        return physicalUiNameByDim(dim, id);

    return name;
}

static QVector<MeshIdType> meshIdsFromIntVector(const QVector<int>& values)
{
    QVector<MeshIdType> out;
    out.reserve(values.size());
    for (int v : values)
        out.push_back(static_cast<MeshIdType>(v));

    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

static QVector<MeshIdType> meshIdsFromInt64Vector(const QVector<qint64>& values)
{
    QVector<MeshIdType> out;
    out.reserve(values.size());
    for (qint64 v : values)
        out.push_back(static_cast<MeshIdType>(v));

    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

static void normalizeMeshTagSet(MeshTagSet& set)
{
    set.name = normalizePhysicalUiName(set.key.dim, set.key.id, set.name);

    std::sort(set.pointIds.begin(), set.pointIds.end());
    set.pointIds.erase(std::unique(set.pointIds.begin(), set.pointIds.end()), set.pointIds.end());

    std::sort(set.cellIds.begin(), set.cellIds.end());
    set.cellIds.erase(std::unique(set.cellIds.begin(), set.cellIds.end()), set.cellIds.end());

    std::sort(set.edgeKeys.begin(), set.edgeKeys.end());
    set.edgeKeys.erase(std::unique(set.edgeKeys.begin(), set.edgeKeys.end()), set.edgeKeys.end());

    std::sort(set.faceKeys.begin(), set.faceKeys.end());
    set.faceKeys.erase(std::unique(set.faceKeys.begin(), set.faceKeys.end()), set.faceKeys.end());
}

static void upsertPhysicalBoundarySet(QHash<MeshTagKey, MeshTagSet>& sets,
                                      const MshPickMap& map,
                                      int physId,
                                      int dim,
                                      const QVector<int>& pointIds,
                                      const QVector<qint64>& edgeKeys,
                                      const QVector<qint64>& faceKeys)
{
    if (physId <= 0 || dim < 0 || dim >= map.meshDim)
        return;
    if (pointIds.isEmpty() && edgeKeys.isEmpty() && faceKeys.isEmpty())
        return;

    MeshTagKey key;
    key.category = QStringLiteral("Physical");
    key.dim = dim;
    key.id = physId;

    MeshTagSet set = sets.value(key);
    set.key = key;
    if (set.source.trimmed().isEmpty())
        set.source = QStringLiteral("BoundaryIndex");

    if (set.name.trimmed().isEmpty())
        set.name = map.physIdToName.value(physId);

    set.pointIds += meshIdsFromIntVector(pointIds);
    set.edgeKeys += meshIdsFromInt64Vector(edgeKeys);
    set.faceKeys += meshIdsFromInt64Vector(faceKeys);

    normalizeMeshTagSet(set);
    sets.insert(key, set);
}

static QVector<MeshTagSet> sortedMeshTagSets(QHash<MeshTagKey, MeshTagSet> sets)
{
    QVector<MeshTagSet> out = sets.values().toVector();

    std::sort(out.begin(), out.end(), [](const MeshTagSet& a, const MeshTagSet& b)
              {
                  if (a.key.dim != b.key.dim)
                      return a.key.dim < b.key.dim;
                  if (a.key.category != b.key.category)
                      return a.key.category < b.key.category;
                  return a.key.id < b.key.id;
              });

    return out;
}


static QJsonArray meshIdVectorToJson(const QVector<MeshIdType>& ids)
{
    QJsonArray arr;
    for (MeshIdType id : ids)
        arr.append(QString::number(static_cast<qint64>(id)));
    return arr;
}

static QVector<MeshIdType> jsonToMeshIdVector(const QJsonArray& arr)
{
    QVector<MeshIdType> ids;
    ids.reserve(arr.size());
    for (const auto& v : arr)
    {
        if (v.isDouble())
            ids.push_back(static_cast<MeshIdType>(v.toDouble()));
        else
            ids.push_back(static_cast<MeshIdType>(v.toString().toLongLong()));
    }
    return ids;
}

static QJsonArray intVectorToJson(const QVector<int>& ids)
{
    QJsonArray arr;
    for (int id : ids)
        arr.append(id);
    return arr;
}

static QVector<int> jsonToIntVector(const QJsonArray& arr)
{
    QVector<int> ids;
    ids.reserve(arr.size());
    for (const auto& v : arr)
        ids.push_back(v.toInt());
    return ids;
}

static QJsonArray int64VectorToJson(const QVector<qint64>& ids)
{
    QJsonArray arr;
    for (qint64 id : ids)
        arr.append(QString::number(id));
    return arr;
}

static QVector<qint64> jsonToInt64Vector(const QJsonArray& arr)
{
    QVector<qint64> ids;
    ids.reserve(arr.size());
    for (const auto& v : arr)
        ids.push_back(v.toString().toLongLong());
    return ids;
}

static QJsonArray nestedIntVectorToJson(const QVector<QVector<int>>& values)
{
    QJsonArray arr;

    for (const QVector<int>& one : values)
    {
        QJsonArray item;
        for (int v : one)
            item.append(v);
        arr.append(item);
    }

    return arr;
}

static QVector<QVector<int>> jsonToNestedIntVector(const QJsonArray& arr)
{
    QVector<QVector<int>> values;
    values.reserve(arr.size());

    for (const auto& v : arr)
    {
        QVector<int> one;
        const QJsonArray item = v.toArray();
        one.reserve(item.size());

        for (const auto& x : item)
            one.push_back(x.toInt());

        values.push_back(one);
    }

    return values;
}

static QJsonObject intStringHashToJson(const QHash<int, QString>& map)
{
    QJsonObject obj;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        obj[QString::number(it.key())] = it.value();
    return obj;
}

static QHash<int, QString> jsonToIntStringHash(const QJsonObject& obj)
{
    QHash<int, QString> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        map.insert(it.key().toInt(), it.value().toString());
    return map;
}

static QJsonObject intIntHashToJson(const QHash<int, int>& map)
{
    QJsonObject obj;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        obj[QString::number(it.key())] = it.value();
    return obj;
}

static QHash<int, int> jsonToIntIntHash(const QJsonObject& obj)
{
    QHash<int, int> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        map.insert(it.key().toInt(), it.value().toInt());
    return map;
}

static QJsonObject intVectorHashToJson(const QHash<int, QVector<int>>& map)
{
    QJsonObject obj;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        obj[QString::number(it.key())] = intVectorToJson(it.value());
    return obj;
}

static QHash<int, QVector<int>> jsonToIntVectorHash(const QJsonObject& obj)
{
    QHash<int, QVector<int>> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        map.insert(it.key().toInt(), jsonToIntVector(it.value().toArray()));
    return map;
}

static QJsonObject intInt64VectorHashToJson(const QHash<int, QVector<qint64>>& map)
{
    QJsonObject obj;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        obj[QString::number(it.key())] = int64VectorToJson(it.value());
    return obj;
}

static QHash<int, QVector<qint64>> jsonToIntInt64VectorHash(const QJsonObject& obj)
{
    QHash<int, QVector<qint64>> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        map.insert(it.key().toInt(), jsonToInt64Vector(it.value().toArray()));
    return map;
}

static QJsonObject nestedIntVectorHashToJson(const QHash<int, QVector<QVector<int>>>& map)
{
    QJsonObject obj;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        obj[QString::number(it.key())] = nestedIntVectorToJson(it.value());
    return obj;
}

static QHash<int, QVector<QVector<int>>> jsonToNestedIntVectorHash(const QJsonObject& obj)
{
    QHash<int, QVector<QVector<int>>> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        map.insert(it.key().toInt(), jsonToNestedIntVector(it.value().toArray()));
    return map;
}

static QJsonObject meshTagKeyToJson(const MeshTagKey& key)
{
    QJsonObject obj;
    obj["category"] = key.category;
    obj["dim"] = key.dim;
    obj["id"] = key.id;
    return obj;
}

static MeshTagKey jsonToMeshTagKey(const QJsonObject& obj)
{
    MeshTagKey key;
    key.category = obj.value("category").toString();
    key.dim = obj.value("dim").toInt();
    key.id = obj.value("id").toInt();
    return key;
}

static QJsonArray meshTagKeyVectorToJson(const QVector<MeshTagKey>& keys)
{
    QJsonArray arr;
    for (const MeshTagKey& key : keys)
        arr.append(meshTagKeyToJson(key));
    return arr;
}

static QVector<MeshTagKey> jsonToMeshTagKeyVector(const QJsonArray& arr)
{
    QVector<MeshTagKey> keys;
    keys.reserve(arr.size());

    for (const auto& v : arr)
        keys.push_back(jsonToMeshTagKey(v.toObject()));

    return keys;
}

static QJsonObject meshIdTagKeyVectorHashToJson(const QHash<MeshIdType, QVector<MeshTagKey>>& map)
{
    QJsonObject obj;

    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
    {
        obj[QString::number(static_cast<qint64>(it.key()))] =
            meshTagKeyVectorToJson(it.value());
    }

    return obj;
}

static QHash<MeshIdType, QVector<MeshTagKey>> jsonToMeshIdTagKeyVectorHash(
    const QJsonObject& obj)
{
    QHash<MeshIdType, QVector<MeshTagKey>> map;

    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
    {
        const MeshIdType id = static_cast<MeshIdType>(it.key().toLongLong());
        map.insert(id, jsonToMeshTagKeyVector(it.value().toArray()));
    }

    return map;
}

static QJsonObject meshTagSetToJson(const MeshTagSet& set)
{
    QJsonObject obj;

    obj["key"] = meshTagKeyToJson(set.key);
    obj["name"] = set.name;
    obj["source"] = set.source;
    obj["point_ids"] = meshIdVectorToJson(set.pointIds);
    obj["cell_ids"] = meshIdVectorToJson(set.cellIds);
    obj["edge_keys"] = meshIdVectorToJson(set.edgeKeys);
    obj["face_keys"] = meshIdVectorToJson(set.faceKeys);
    if (!set.colorHex.trimmed().isEmpty())
        obj["color_hex"] = set.colorHex.trimmed();
    if (set.stale)
        obj["stale"] = true;
    if (set.hasRefBounds)
    {
        QJsonArray boundsArr;
        for (double v : set.refBounds)
            boundsArr.append(v);
        obj["ref_bounds"] = boundsArr;
    }

    return obj;
}

static MeshTagSet jsonToMeshTagSet(const QJsonObject& obj)
{
    MeshTagSet set;

    set.key = jsonToMeshTagKey(obj.value("key").toObject());
    set.name = obj.value("name").toString();
    set.source = obj.value("source").toString();
    set.pointIds = jsonToMeshIdVector(obj.value("point_ids").toArray());
    set.cellIds = jsonToMeshIdVector(obj.value("cell_ids").toArray());
    set.edgeKeys = jsonToMeshIdVector(obj.value("edge_keys").toArray());
    set.faceKeys = jsonToMeshIdVector(obj.value("face_keys").toArray());
    set.colorHex = obj.value("color_hex").toString().trimmed();
    set.stale = obj.value("stale").toBool(false);
    const QJsonArray boundsArr = obj.value("ref_bounds").toArray();
    if (boundsArr.size() == 6)
    {
        for (int i = 0; i < 6; ++i)
            set.refBounds[i] = boundsArr.at(i).toDouble();
        set.hasRefBounds = true;
    }

    return set;
}

static QHash<int, int> buildPointIdToNodeId(vtkUnstructuredGrid* grid)
{
    QHash<int, int> pointToNode;

    auto* nodeIdArr = grid && grid->GetPointData()
                          ? vtkIntArray::SafeDownCast(grid->GetPointData()->GetArray("node_id"))
                          : nullptr;

    if (!grid || !nodeIdArr)
        return pointToNode;

    const vtkIdType nPts = grid->GetNumberOfPoints();
    for (vtkIdType pid = 0; pid < nPts; ++pid)
        pointToNode.insert(static_cast<int>(pid), nodeIdArr->GetValue(pid));

    return pointToNode;
}

static QHash<int, int> buildNodeIdToPointId(vtkUnstructuredGrid* grid)
{
    QHash<int, int> nodeToPoint;

    auto* nodeIdArr = grid && grid->GetPointData()
                          ? vtkIntArray::SafeDownCast(grid->GetPointData()->GetArray("node_id"))
                          : nullptr;

    if (!grid || !nodeIdArr)
        return nodeToPoint;

    const vtkIdType nPts = grid->GetNumberOfPoints();
    for (vtkIdType pid = 0; pid < nPts; ++pid)
        nodeToPoint.insert(nodeIdArr->GetValue(pid), static_cast<int>(pid));

    return nodeToPoint;
}

static QVector<int> pointIdsToNodeIds(const QVector<int>& pointIds,
                                      const QHash<int, int>& pointToNode)
{
    QVector<int> nodeIds;
    nodeIds.reserve(pointIds.size());

    for (int pid : pointIds)
    {
        if (pointToNode.contains(pid))
            nodeIds.push_back(pointToNode.value(pid));
    }

    std::sort(nodeIds.begin(), nodeIds.end());
    nodeIds.erase(std::unique(nodeIds.begin(), nodeIds.end()), nodeIds.end());

    return nodeIds;
}

static QHash<int, QVector<int>> pointPhysToNodePhys(
    const QHash<int, QVector<int>>& physToPointIds,
    const QHash<int, int>& pointToNode)
{
    QHash<int, QVector<int>> out;

    for (auto it = physToPointIds.constBegin(); it != physToPointIds.constEnd(); ++it)
        out.insert(it.key(), pointIdsToNodeIds(it.value(), pointToNode));

    return out;
}

static QVector<int> nodeIdsToPointIds(const QVector<int>& nodeIds,
                                      const QHash<int, int>& nodeToPoint)
{
    QVector<int> pointIds;
    pointIds.reserve(nodeIds.size());

    for (int nodeId : nodeIds)
    {
        if (nodeToPoint.contains(nodeId))
            pointIds.push_back(nodeToPoint.value(nodeId));
    }

    std::sort(pointIds.begin(), pointIds.end());
    pointIds.erase(std::unique(pointIds.begin(), pointIds.end()), pointIds.end());

    return pointIds;
}

static QHash<int, QVector<int>> nodePhysToPointPhys(
    const QHash<int, QVector<int>>& physToNodeIds,
    const QHash<int, int>& nodeToPoint)
{
    QHash<int, QVector<int>> out;

    for (auto it = physToNodeIds.constBegin(); it != physToNodeIds.constEnd(); ++it)
        out.insert(it.key(), nodeIdsToPointIds(it.value(), nodeToPoint));

    return out;
}


static MeshTagSet& ensurePhysicalTagSet(MshPickMap& pick,
                                        int physId,
                                        int dim,
                                        const QString& source)
{
    static MeshTagSet invalid;
    if (physId <= 0 || dim < 0 || dim > 3)
        return invalid;

    MeshTagKey key{QStringLiteral("Physical"), dim, physId};
    if (!pick.tagSets.contains(key))
    {
        MeshTagSet set;
        set.key = key;
        set.name = pick.physIdToName.value(physId, QStringLiteral("Physical=%1").arg(physId));
        set.source = source;
        pick.tagSets.insert(key, set);
    }

    MeshTagSet& set = pick.tagSets[key];
    if (set.name.trimmed().isEmpty())
        set.name = pick.physIdToName.value(physId, QStringLiteral("Physical=%1").arg(physId));
    if (set.source.trimmed().isEmpty())
        set.source = source;
    pick.physIdToName.insert(physId, set.name);
    pick.physIdToDim.insert(physId, dim);
    return set;
}

static void setPhysicalBoundaryPointIds(MshPickMap& pick,
                                        int physId,
                                        int dim,
                                        const QVector<int>& pointIds,
                                        const QString& source)
{
    MeshTagSet& set = ensurePhysicalTagSet(pick, physId, dim, source);
    if (!set.key.isValid())
        return;
    set.pointIds.clear();
    set.pointIds.reserve(pointIds.size());
    for (int pid : pointIds)
    {
        if (pid >= 0)
            set.pointIds.push_back(static_cast<MeshIdType>(pid));
    }
}

static void appendPhysicalBoundaryEdgeKey(MshPickMap& pick, int physId, qint64 edgeKey, const QString& source)
{
    MeshTagSet& set = ensurePhysicalTagSet(pick, physId, 1, source);
    if (set.key.isValid())
        set.edgeKeys.push_back(static_cast<MeshIdType>(edgeKey));
}

static void appendPhysicalBoundaryFaceKey(MshPickMap& pick, int physId, qint64 faceKey, const QString& source)
{
    MeshTagSet& set = ensurePhysicalTagSet(pick, physId, 2, source);
    if (set.key.isValid())
        set.faceKeys.push_back(static_cast<MeshIdType>(faceKey));
}

static void normalizeMeshTagSets(MshPickMap& pick)
{
    pick.pointIdToBoundaryTags.clear();

    auto dedupMeshIds = [](QVector<MeshIdType>& values)
    {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };

    for (auto it = pick.tagSets.begin(); it != pick.tagSets.end(); ++it)
    {
        MeshTagSet& set = it.value();
        dedupMeshIds(set.pointIds);
        dedupMeshIds(set.cellIds);
        dedupMeshIds(set.edgeKeys);
        dedupMeshIds(set.faceKeys);

        if (set.key.category == QStringLiteral("Physical"))
        {
            if (set.name.trimmed().isEmpty())
                set.name = pick.physIdToName.value(set.key.id, QStringLiteral("Physical=%1").arg(set.key.id));
            pick.physIdToName.insert(set.key.id, set.name);
            pick.physIdToDim.insert(set.key.id, set.key.dim);

            if (set.key.dim >= 0 && set.key.dim < pick.meshDim)
            {
                for (MeshIdType pid : set.pointIds)
                    pick.pointIdToBoundaryTags[pid].push_back(set.key);
            }
        }
    }

    for (auto it = pick.pointIdToBoundaryTags.begin(); it != pick.pointIdToBoundaryTags.end(); ++it)
    {
        auto& keys = it.value();
        std::sort(keys.begin(), keys.end(), [](const MeshTagKey& a, const MeshTagKey& b)
                  {
                      if (a.category != b.category)
                          return a.category < b.category;
                      if (a.dim != b.dim)
                          return a.dim < b.dim;
                      return a.id < b.id;
                  });
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    }
}

static QHash<int, QVector<QVector<int>>> edgeNodeElemsFromKeys(
    vtkUnstructuredGrid* grid,
    const MshPickMap& pick,
    const QHash<int, int>& pointToNode)
{
    QHash<int, QVector<QVector<int>>> out;

    if (!grid)
        return out;

    for (const MeshTagSet& set : pick.physicalTagSets(1))
    {
        const int physId = set.key.id;

        for (qint64 edgeKey : set.edgeKeys)
        {
            const vtkIdType cid = static_cast<vtkIdType>(edgeKey >> 4);
            const int localEdgeId = static_cast<int>(edgeKey & 0xF);

            vtkCell* cell = grid->GetCell(cid);
            vtkCell* edge = cell ? cell->GetEdge(localEdgeId) : nullptr;

            if (!edge || edge->GetNumberOfPoints() < MIN_EDGE_POINTS)
                continue;

            const int p0 = static_cast<int>(edge->GetPointId(0));
            const int p1 = static_cast<int>(edge->GetPointId(1));

            if (!pointToNode.contains(p0) || !pointToNode.contains(p1))
                continue;

            QVector<int> nodePair;
            nodePair.push_back(pointToNode.value(p0));
            nodePair.push_back(pointToNode.value(p1));
            out[physId].push_back(nodePair);
        }
    }

    return out;
}

static QHash<int, QVector<QVector<int>>> faceNodeElemsFromKeys(
    vtkUnstructuredGrid* grid,
    const MshPickMap& pick,
    const QHash<int, int>& pointToNode)
{
    QHash<int, QVector<QVector<int>>> out;

    if (!grid)
        return out;

    for (const MeshTagSet& set : pick.physicalTagSets(2))
    {
        const int physId = set.key.id;

        for (qint64 faceKey : set.faceKeys)
        {
            const vtkIdType cid = static_cast<vtkIdType>(faceKey >> 4);
            const int localFaceId = static_cast<int>(faceKey & 0xF);

            vtkCell* cell = grid->GetCell(cid);
            vtkCell* face = cell ? cell->GetFace(localFaceId) : nullptr;

            if (!face || face->GetNumberOfPoints() < MIN_FACE_POINTS)
                continue;

            QVector<int> nodeIds;
            nodeIds.reserve(face->GetNumberOfPoints());

            for (vtkIdType i = 0; i < face->GetNumberOfPoints(); ++i)
            {
                const int pid = static_cast<int>(face->GetPointId(i));
                if (pointToNode.contains(pid))
                    nodeIds.push_back(pointToNode.value(pid));
            }

            if (nodeIds.size() >= 3)
                out[physId].push_back(nodeIds);
        }
    }

    return out;
}

static quint64 packEdgePointIds(int a, int b)
{
    const quint32 x = static_cast<quint32>(qMin(a, b));
    const quint32 y = static_cast<quint32>(qMax(a, b));
    return (quint64(x) << 32) | quint64(y);
}

static QByteArray packFacePointIds(QVector<int> ids)
{
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

    QByteArray key;
    key.reserve(ids.size() * int(sizeof(qint32)));

    for (int id : ids)
    {
        const qint32 v = qint32(id);
        key.append(reinterpret_cast<const char*>(&v), int(sizeof(qint32)));
    }

    return key;
}

static void rebuildCurrentNodeMaps(MshPickMap& pick, vtkUnstructuredGrid* grid)
{
    pick.nodeIdToPointId.clear();
    pick.pointIdToNodeId.clear();

    auto* nodeIdArr = grid && grid->GetPointData()
                          ? vtkIntArray::SafeDownCast(grid->GetPointData()->GetArray("node_id"))
                          : nullptr;

    if (!grid || !nodeIdArr)
        return;

    const vtkIdType nPts = grid->GetNumberOfPoints();
    for (vtkIdType pid = 0; pid < nPts; ++pid)
    {
        const int nodeId = nodeIdArr->GetValue(pid);
        const int pointId = static_cast<int>(pid);
        pick.nodeIdToPointId.insert(nodeId, pointId);
        pick.pointIdToNodeId.insert(pointId, nodeId);
    }
}

static void rebuildBoundaryRuntimeIndexFromNodeData(
    MshPickMap& pick,
    vtkUnstructuredGrid* grid,
    const QHash<int, QVector<int>>& pointPhysToNodeIds,
    const QHash<int, QVector<int>>& edgePhysToNodeIds,
    const QHash<int, QVector<int>>& facePhysToNodeIds,
    const QHash<int, QVector<QVector<int>>>& edgeNodeElems,
    const QHash<int, QVector<QVector<int>>>& faceNodeElems)
{
    if (!grid)
        return;

    const QHash<int, int> nodeToPoint = buildNodeIdToPointId(grid);

    for (auto it = pointPhysToNodeIds.constBegin(); it != pointPhysToNodeIds.constEnd(); ++it)
        setPhysicalBoundaryPointIds(pick, it.key(), 0, nodeIdsToPointIds(it.value(), nodeToPoint), QStringLiteral("ProjectRestoreLegacy"));

    for (auto it = edgePhysToNodeIds.constBegin(); it != edgePhysToNodeIds.constEnd(); ++it)
        setPhysicalBoundaryPointIds(pick, it.key(), 1, nodeIdsToPointIds(it.value(), nodeToPoint), QStringLiteral("ProjectRestoreLegacy"));

    for (auto it = facePhysToNodeIds.constBegin(); it != facePhysToNodeIds.constEnd(); ++it)
        setPhysicalBoundaryPointIds(pick, it.key(), 2, nodeIdsToPointIds(it.value(), nodeToPoint), QStringLiteral("ProjectRestoreLegacy"));

    if (edgeNodeElems.isEmpty() && faceNodeElems.isEmpty())
        return;

    QHash<quint64, qint64> edgeIndex;
    QHash<QByteArray, qint64> faceIndex;

    const vtkIdType nCells = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;

        const int nEdges = cell->GetNumberOfEdges();
        for (int ei = 0; ei < nEdges; ++ei)
        {
            vtkCell* edge = cell->GetEdge(ei);
            if (!edge || edge->GetNumberOfPoints() < MIN_EDGE_POINTS)
                continue;
            const int p0 = static_cast<int>(edge->GetPointId(0));
            const int p1 = static_cast<int>(edge->GetPointId(1));
            const quint64 key = packEdgePointIds(p0, p1);
            const qint64 edgeKey = (qint64(cid) << 4) | (qint64(ei) & 0xF);
            if (!edgeIndex.contains(key))
                edgeIndex.insert(key, edgeKey);
        }

        const int nFaces = cell->GetNumberOfFaces();
        for (int fi = 0; fi < nFaces; ++fi)
        {
            vtkCell* face = cell->GetFace(fi);
            if (!face || face->GetNumberOfPoints() < MIN_FACE_POINTS)
                continue;
            QVector<int> pids;
            pids.reserve(face->GetNumberOfPoints());
            for (vtkIdType i = 0; i < face->GetNumberOfPoints(); ++i)
                pids.push_back(static_cast<int>(face->GetPointId(i)));
            const QByteArray key = packFacePointIds(pids);
            const qint64 faceKey = (qint64(cid) << 4) | (qint64(fi) & 0xF);
            if (!faceIndex.contains(key))
                faceIndex.insert(key, faceKey);
        }
    }

    for (auto it = edgeNodeElems.constBegin(); it != edgeNodeElems.constEnd(); ++it)
    {
        const int physId = it.key();
        for (const QVector<int>& nodePair : it.value())
        {
            if (nodePair.size() < 2)
                continue;
            const int p0 = nodeToPoint.value(nodePair[0], -1);
            const int p1 = nodeToPoint.value(nodePair[1], -1);
            if (p0 < 0 || p1 < 0)
                continue;
            const quint64 key = packEdgePointIds(p0, p1);
            if (edgeIndex.contains(key))
                appendPhysicalBoundaryEdgeKey(pick, physId, edgeIndex.value(key), QStringLiteral("ProjectRestoreLegacy"));
        }
    }

    for (auto it = faceNodeElems.constBegin(); it != faceNodeElems.constEnd(); ++it)
    {
        const int physId = it.key();
        for (const QVector<int>& faceNodes : it.value())
        {
            QVector<int> pids;
            pids.reserve(faceNodes.size());
            for (int nodeId : faceNodes)
            {
                const int pid = nodeToPoint.value(nodeId, -1);
                if (pid >= 0)
                    pids.push_back(pid);
            }
            if (pids.size() < 3)
                continue;
            const QByteArray key = packFacePointIds(pids);
            if (faceIndex.contains(key))
                appendPhysicalBoundaryFaceKey(pick, physId, faceIndex.value(key), QStringLiteral("ProjectRestoreLegacy"));
        }
    }

    normalizeMeshTagSets(pick);
}

static int meshDisplayCellDimensionFast(vtkUnstructuredGrid* grid, vtkIdType cellId);

static bool saveMeshMapJson(const QString& filePath,
                            const MshPickMap& pick,
                            vtkUnstructuredGrid* grid,
                            QString* errMsg)
{
    QJsonObject root;
    const auto* cellData = grid ? grid->GetCellData() : nullptr;
    const vtkIdType nCells = grid ? grid->GetNumberOfCells() : 0;
    int exportCellDim = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        exportCellDim = qMax(exportCellDim, meshDisplayCellDimensionFast(grid, cid));
        if (exportCellDim >= 3)
            break;
    }
    if (exportCellDim <= 0)
        exportCellDim = pick.meshDim;

    QVector<qint64> fullToSnapshotCell;
    qint64 snapshotCellCount = 0;
    if (grid && nCells > 0)
    {
        fullToSnapshotCell.fill(-1, static_cast<int>(nCells));
        for (vtkIdType cid = 0; cid < nCells; ++cid)
        {
            const int dim = meshDisplayCellDimensionFast(grid, cid);
            if (dim == exportCellDim || dim == 1)
                fullToSnapshotCell[static_cast<int>(cid)] = snapshotCellCount++;
        }
        root["full_cell_count"] = static_cast<qint64>(nCells);
        root["snapshot_cell_count"] = snapshotCellCount;
    }

    if (cellData && nCells > 0)
    {
        auto* original = grid->GetCellData()->GetArray(kOriginalMatypeCategory);
        auto* current = grid->GetCellData()->GetArray("MATYPE");
        if (original && current && original->GetNumberOfTuples() == nCells &&
            current->GetNumberOfTuples() == nCells)
        {
            // IIIN omits auxiliary arrays and lower-dimensional faces. Use
            // the order of its element rows and store only overridden values.
            QJsonArray runs;
            qint64 start = 0;
            qint64 length = 0;
            int material = 0;
            auto flush = [&]() {
                if (length > 0)
                    runs.append(QJsonArray{start, length, material});
                length = 0;
            };
            for (vtkIdType cid = 0; cid < nCells; ++cid)
            {
                const qint64 snapshotCell = fullToSnapshotCell.at(static_cast<int>(cid));
                if (snapshotCell < 0)
                    continue;
                const int dim = meshDisplayCellDimensionFast(grid, cid);
                const int baseline = static_cast<int>(original->GetTuple1(cid));
                if (dim == exportCellDim && baseline != static_cast<int>(current->GetTuple1(cid)))
                {
                    if (length > 0 && material != baseline)
                        flush();
                    if (length == 0)
                    {
                        start = snapshotCell;
                        material = baseline;
                    }
                    ++length;
                }
                else
                    flush();
            }
            flush();
            root["original_material_cell_count"] = snapshotCellCount;
            root["original_material_runs"] = runs;
        }

        // Persist REGION (src_part + GroupName) in compact RLE aligned to IIIN
        // snapshot row order so deleting/rebuilding mesh_grid.vtu from IIIN.DAT
        // never loses multi-region SMESH/VTK domain partitions or group names.
        auto* regionArr = vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("src_part"));
        auto* groupNameArr = vtkStringArray::SafeDownCast(
            grid->GetCellData()->GetAbstractArray("GroupName"));
        QVector<int> fallbackRegionIds;
        QHash<int, QString> regionNamesMap;
        bool hasUsableRegions = false;
        if (regionArr && regionArr->GetNumberOfTuples() == nCells)
        {
            for (vtkIdType cid = 0; cid < nCells; ++cid)
            {
                if (regionArr->GetValue(cid) > 0)
                {
                    hasUsableRegions = true;
                    break;
                }
            }
        }
        if (!hasUsableRegions)
        {
            for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
            {
                const MeshTagSet& set = it.value();
                if (set.key.category.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) != 0 ||
                    set.key.id <= 0 || set.cellIds.isEmpty())
                    continue;
                if (fallbackRegionIds.isEmpty())
                    fallbackRegionIds.fill(0, static_cast<int>(nCells));
                for (MeshIdType cid : set.cellIds)
                {
                    if (cid >= 0 && cid < nCells)
                    {
                        fallbackRegionIds[static_cast<int>(cid)] = set.key.id;
                        hasUsableRegions = true;
                    }
                }
                if (!set.name.trimmed().isEmpty())
                    regionNamesMap.insert(set.key.id, set.name.trimmed());
            }
        }
        if (hasUsableRegions)
        {
            for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
            {
                const MeshTagSet& set = it.value();
                if (set.key.category.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0 &&
                    set.key.id > 0 && !set.name.trimmed().isEmpty())
                {
                    regionNamesMap.insert(set.key.id, set.name.trimmed());
                }
            }
            QJsonArray regionRuns;
            qint64 rStart = 0;
            qint64 rLength = 0;
            int rValue = 0;
            auto flushRegion = [&]() {
                if (rLength > 0)
                    regionRuns.append(QJsonArray{rStart, rLength, rValue});
                rLength = 0;
            };
            for (vtkIdType cid = 0; cid < nCells; ++cid)
            {
                const qint64 snapshotCell = fullToSnapshotCell.at(static_cast<int>(cid));
                if (snapshotCell < 0)
                    continue;
                const int rid = !fallbackRegionIds.isEmpty()
                    ? fallbackRegionIds.at(static_cast<int>(cid))
                    : regionArr->GetValue(cid);
                if (rid > 0)
                {
                    if (!regionNamesMap.contains(rid) && groupNameArr &&
                        cid < groupNameArr->GetNumberOfValues())
                    {
                        const QString gn = QString::fromStdString(groupNameArr->GetValue(cid)).trimmed();
                        if (!gn.isEmpty())
                            regionNamesMap.insert(rid, gn);
                    }
                    if (rLength > 0 && rValue != rid)
                        flushRegion();
                    if (rLength == 0)
                    {
                        rStart = snapshotCell;
                        rValue = rid;
                    }
                    ++rLength;
                }
                else
                {
                    flushRegion();
                }
            }
            flushRegion();
            if (!regionRuns.isEmpty())
            {
                root["region_cell_count"] = snapshotCellCount;
                root["region_runs"] = regionRuns;
                QJsonObject regionNamesObj;
                for (auto it = regionNamesMap.constBegin(); it != regionNamesMap.constEnd(); ++it)
                    regionNamesObj.insert(QString::number(it.key()), it.value());
                if (!regionNamesObj.isEmpty())
                    root["region_names"] = regionNamesObj;
            }
        }
    }

    root["mesh_dim"] = pick.meshDim;
    root["material_group_category"] = pick.materialGroupCategory;
    root["excavation_group_category"] = pick.excavationGroupCategory;
    root["phys_id_to_name"] = intStringHashToJson(pick.physIdToName);
    root["phys_id_to_dim"] = intIntHashToJson(pick.physIdToDim);

    QJsonArray tagSets;
    for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
    {
        const MeshTagSet& set = it.value();

        // MATYPE/LAYER/REGION 是由网格 CellData 派生出来的运行期分组，
        // 大网格时 cellIds 会非常大，保存它们只会造成工程文件膨胀。
        // 加载工程后会通过 region_runs + syncPickMapGroupingFromGrid() 从网格重新构建。
        if (isGridCellDataDomainTag(set.key))
            continue;

        QJsonObject obj = meshTagSetToJson(set);
        if (grid && snapshotCellCount > 0 && snapshotCellCount != nCells && !set.cellIds.isEmpty())
        {
            QVector<MeshIdType> snapshotIds;
            snapshotIds.reserve(set.cellIds.size());
            for (MeshIdType rawCid : set.cellIds)
            {
                if (rawCid >= 0 && rawCid < nCells)
                {
                    const qint64 snapCid = fullToSnapshotCell.at(static_cast<int>(rawCid));
                    if (snapCid >= 0)
                        snapshotIds.push_back(static_cast<MeshIdType>(snapCid));
                }
            }
            obj["snapshot_cell_ids"] = meshIdVectorToJson(snapshotIds);
        }
        tagSets.append(obj);
    }

    root["tag_sets"] = tagSets;
    QJsonObject displayNames;
    for (auto it = pick.groupDisplayNames.constBegin(); it != pick.groupDisplayNames.constEnd(); ++it)
        displayNames.insert(it.key(), it.value());
    root["group_display_names"] = displayNames;

    QFile file(filePath);

    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        if (errMsg)
            *errMsg = QString("无法写入网格映射文件：%1").arg(filePath);
        return false;
    }

    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.close();

    return true;
}

static bool loadMeshMapJson(const QString& filePath,
                            vtkUnstructuredGrid* grid,
                            QString* errMsg)
{
    QFile file(filePath);

    if (!file.open(QIODevice::ReadOnly))
    {
        if (errMsg)
            *errMsg = QString("无法读取网格映射文件：%1").arg(filePath);
        return false;
    }

    const QByteArray bytes = file.readAll();
    file.close();

    const QJsonObject root = QJsonDocument::fromJson(bytes).object();

    auto* cellData = grid ? grid->GetCellData() : nullptr;
    const vtkIdType gridCells = grid ? grid->GetNumberOfCells() : 0;
    if (cellData && !cellData->GetArray(kOriginalMatypeCategory) &&
        root.value("original_material_cell_count").toInteger(-1) == gridCells)
    {
        auto* current = vtkIntArray::SafeDownCast(cellData->GetArray("MATYPE"));
        if (current && current->GetNumberOfTuples() == gridCells)
        {
            vtkNew<vtkIntArray> original;
            original->DeepCopy(current);
            original->SetName(kOriginalMatypeCategory);
            qint64 previousEnd = 0;
            bool valid = true;
            for (const QJsonValue& value : root.value("original_material_runs").toArray())
            {
                const QJsonArray run = value.toArray();
                if (run.size() != 3)
                {
                    valid = false;
                    break;
                }
                const qint64 start = run.at(0).toInteger(-1);
                const qint64 count = run.at(1).toInteger(-1);
                const int material = run.at(2).toInt(-1);
                if (start < previousEnd || start >= gridCells || count <= 0 ||
                    count > gridCells - start || material < 0)
                {
                    valid = false;
                    break;
                }
                previousEnd = start + count;
                for (qint64 cid = start; cid < previousEnd; ++cid)
                    original->SetValue(cid, material);
            }
            if (valid)
                cellData->AddArray(original);
        }
    }

    // Restore REGION (src_part + GroupName) from compact RLE when rebuilding
    // from an IIIN.DAT snapshot that does not carry src_part.
    if (cellData && gridCells > 0 &&
        root.value("region_cell_count").toInteger(-1) == gridCells &&
        root.value("region_runs").isArray())
    {
        auto* existingRegion = vtkIntArray::SafeDownCast(cellData->GetArray("src_part"));
        bool hasUsableSrcPart = false;
        if (existingRegion && existingRegion->GetNumberOfTuples() == gridCells)
        {
            for (vtkIdType cid = 0; cid < gridCells; ++cid)
            {
                if (existingRegion->GetValue(cid) > 0)
                {
                    hasUsableSrcPart = true;
                    break;
                }
            }
        }
        if (!hasUsableSrcPart)
        {
            vtkNew<vtkIntArray> restoredRegions;
            restoredRegions->SetName("src_part");
            restoredRegions->SetNumberOfTuples(gridCells);
            restoredRegions->FillValue(0);

            const QJsonObject regionNamesObj = root.value("region_names").toObject();
            QHash<int, std::string> regionNames;
            for (auto it = regionNamesObj.constBegin(); it != regionNamesObj.constEnd(); ++it)
                regionNames.insert(it.key().toInt(), it.value().toString().toStdString());

            vtkNew<vtkStringArray> restoredNames;
            restoredNames->SetName("GroupName");
            restoredNames->SetNumberOfValues(gridCells);

            qint64 previousEnd = 0;
            bool valid = true;
            bool anyWritten = false;
            for (const QJsonValue& value : root.value("region_runs").toArray())
            {
                const QJsonArray run = value.toArray();
                if (run.size() != 3)
                {
                    valid = false;
                    break;
                }
                const qint64 start = run.at(0).toInteger(-1);
                const qint64 count = run.at(1).toInteger(-1);
                const int rid = run.at(2).toInt(-1);
                if (start < previousEnd || start >= gridCells || count <= 0 ||
                    count > gridCells - start || rid <= 0)
                {
                    valid = false;
                    break;
                }
                previousEnd = start + count;
                const std::string nameStr = regionNames.value(rid);
                for (qint64 cid = start; cid < previousEnd; ++cid)
                {
                    restoredRegions->SetValue(cid, rid);
                    if (!nameStr.empty())
                        restoredNames->SetValue(cid, nameStr);
                }
                anyWritten = true;
            }
            if (valid && anyWritten)
            {
                cellData->RemoveArray("src_part");
                cellData->AddArray(restoredRegions);
                if (!regionNames.isEmpty())
                {
                    cellData->RemoveArray("GroupName");
                    cellData->AddArray(restoredNames);
                }
            }
        }
    }

    MshPickMap pick;

    pick.meshDim = root.value("mesh_dim").toInt();
    const QJsonObject displayNames = root.value("group_display_names").toObject();
    for (auto it = displayNames.begin(); it != displayNames.end(); ++it)
        pick.groupDisplayNames.insert(it.key(), it.value().toString());
    pick.materialGroupCategory =
        root.value("material_group_category").toString().trimmed();
    pick.excavationGroupCategory =
        root.value("excavation_group_category").toString().trimmed();
    pick.physIdToName =
        jsonToIntStringHash(root.value("phys_id_to_name").toObject());
    pick.physIdToDim =
        jsonToIntIntHash(root.value("phys_id_to_dim").toObject());

    const qint64 fullCellCount = root.value("full_cell_count").toInteger(-1);
    const qint64 snapshotCellCount = root.value("snapshot_cell_count").toInteger(-1);
    const bool useSnapshotCellIds = grid && snapshotCellCount > 0 && fullCellCount > 0 &&
                                    snapshotCellCount != fullCellCount &&
                                    gridCells == snapshotCellCount;

    const QJsonArray tagSets = root.value("tag_sets").toArray();

    for (const auto& v : tagSets)
    {
        const QJsonObject obj = v.toObject();
        const MeshTagKey key = jsonToMeshTagKey(obj.value("key").toObject());
        const bool isMatype = key.category.compare("MATYPE", Qt::CaseInsensitive) == 0 ||
                              key.category == QLatin1String(kOriginalMatypeCategory);
        const bool isLayer = key.category.compare("LAYER", Qt::CaseInsensitive) == 0;
        const bool isRegion = key.category.compare("REGION", Qt::CaseInsensitive) == 0;
        if (isMatype || isLayer || (isRegion && grid && grid->GetCellData() && grid->GetCellData()->GetArray("src_part")))
            continue;

        MeshTagSet set = jsonToMeshTagSet(obj);
        if (useSnapshotCellIds && obj.contains("snapshot_cell_ids"))
            set.cellIds = jsonToMeshIdVector(obj.value("snapshot_cell_ids").toArray());
        pick.tagSets.insert(set.key, set);
    }

    // cellIdToDomainTags 不再落盘。它是运行期反查缓存，
    // MeshModuleController::loadProject() 成功加载 mesh_map.json 后会调用
    // syncPickMapGroupingFromGrid() 根据 tagSets + 网格 CellData 统一重建。
    pick.cellIdToDomainTags.clear();

    rebuildCurrentNodeMaps(pick, grid);

    const QHash<int, QVector<int>> pointPhysToNodeIds =
        jsonToIntVectorHash(root.value("bnd_point_phys_to_node_ids").toObject());

    const QHash<int, QVector<int>> edgePhysToNodeIds =
        jsonToIntVectorHash(root.value("bnd_edge_phys_to_node_ids").toObject());

    const QHash<int, QVector<int>> facePhysToNodeIds =
        jsonToIntVectorHash(root.value("bnd_face_phys_to_node_ids").toObject());

    const QHash<int, QVector<QVector<int>>> edgeNodeElems =
        jsonToNestedIntVectorHash(root.value("bnd_edge_phys_to_node_elems").toObject());

    const QHash<int, QVector<QVector<int>>> faceNodeElems =
        jsonToNestedIntVectorHash(root.value("bnd_face_phys_to_node_elems").toObject());

    rebuildBoundaryRuntimeIndexFromNodeData(pick,
                                            grid,
                                            pointPhysToNodeIds,
                                            edgePhysToNodeIds,
                                            facePhysToNodeIds,
                                            edgeNodeElems,
                                            faceNodeElems);

    normalizeMeshTagSets(pick);
    MeshGridIO::instance().setMeshMap(pick);

    return true;
}

ProjectNode* findDirectChildByKind(ProjectNode* parent, const QString& kind)
{
    if (!parent)
        return nullptr;
    for (int i = 0; i < parent->childCount(); ++i)
    {
        auto* child = dynamic_cast<ProjectNode*>(parent->child(i));
        if (!child)
            continue;
        if (child->data(0, ProjectNode::RoleKind).toString() == kind)
            return child;
    }
    return nullptr;
}

void rebuildOriginalIdArrays(vtkUnstructuredGrid* sourceGrid, vtkPolyData* poly)
{
    if (!poly)
        return;

    auto pointIds = vtkSmartPointer<vtkIdTypeArray>::New();
    pointIds->SetName("vtkOriginalPointIds");
    pointIds->SetNumberOfComponents(1);
    pointIds->SetNumberOfTuples(poly->GetNumberOfPoints());

    auto cellIds = vtkSmartPointer<vtkIdTypeArray>::New();
    cellIds->SetName("vtkOriginalCellIds");
    cellIds->SetNumberOfComponents(1);
    cellIds->SetNumberOfTuples(poly->GetNumberOfCells());

    for (vtkIdType pid = 0; pid < poly->GetNumberOfPoints(); ++pid)
        pointIds->SetValue(pid, -1);
    for (vtkIdType cid = 0; cid < poly->GetNumberOfCells(); ++cid)
        cellIds->SetValue(cid, -1);

    if (sourceGrid)
    {
        auto pointLocator = vtkSmartPointer<vtkPointLocator>::New();
        pointLocator->SetDataSet(sourceGrid);
        pointLocator->BuildLocator();

        const vtkIdType nSourceCells = sourceGrid->GetNumberOfCells();
        vtkDataArray* sourceOrigCellIds =
            sourceGrid->GetCellData() ? sourceGrid->GetCellData()->GetArray("vtkOriginalCellIds") : nullptr;
        QVector<QSet<vtkIdType>> sourceCellPointSets((int)nSourceCells);
        QVector<char> sourceCellPointSetBuilt((int)nSourceCells, 0);
        auto containsAllMappedPoints = [&](vtkIdType sourceCellId,
                                           const QVector<vtkIdType>& mappedPointIds) -> bool
        {
            if (sourceCellId < 0 || sourceCellId >= nSourceCells || mappedPointIds.isEmpty())
                return false;

            if (!sourceCellPointSetBuilt[(int)sourceCellId])
            {
                vtkCell* sourceCell = sourceGrid->GetCell(sourceCellId);
                if (!sourceCell)
                    return false;
                vtkIdList* sourceIds = sourceCell->GetPointIds();
                if (!sourceIds || sourceIds->GetNumberOfIds() <= 0)
                    return false;
                auto& pointSet = sourceCellPointSets[(int)sourceCellId];
                for (vtkIdType i = 0; i < sourceIds->GetNumberOfIds(); ++i)
                    pointSet.insert(sourceIds->GetId(i));
                sourceCellPointSetBuilt[(int)sourceCellId] = 1;
            }

            const auto& pointSet = sourceCellPointSets[(int)sourceCellId];
            for (vtkIdType pid : mappedPointIds)
            {
                if (!pointSet.contains(pid))
                    return false;
            }
            return true;
        };

               // 通过几何位置回映射到 sourceGrid 点 id。
        for (vtkIdType pid = 0; pid < poly->GetNumberOfPoints(); ++pid)
        {
            double p[3] = {0.0, 0.0, 0.0};
            poly->GetPoint(pid, p);
            const vtkIdType sid = pointLocator->FindClosestPoint(p);
            if (sid >= 0)
                pointIds->SetValue(pid, sid);
        }

        auto candidateCells = vtkSmartPointer<vtkIdList>::New();
        for (vtkIdType cid = 0; cid < poly->GetNumberOfCells(); ++cid)
        {
            vtkCell* surfCell = poly->GetCell(cid);
            if (!surfCell)
                continue;

            vtkIdList* surfPids = surfCell->GetPointIds();
            if (!surfPids || surfPids->GetNumberOfIds() <= 0)
                continue;

            QVector<vtkIdType> mappedPointIds;
            mappedPointIds.reserve((int)surfPids->GetNumberOfIds());
            QSet<vtkIdType> mappedPointSet;
            bool hasInvalidPid = false;
            for (vtkIdType i = 0; i < surfPids->GetNumberOfIds(); ++i)
            {
                const vtkIdType spid = surfPids->GetId(i);
                if (spid < 0 || spid >= pointIds->GetNumberOfValues())
                {
                    hasInvalidPid = true;
                    break;
                }
                const vtkIdType mappedPid = pointIds->GetValue(spid);
                if (mappedPid < 0)
                {
                    hasInvalidPid = true;
                    break;
                }
                if (!mappedPointSet.contains(mappedPid))
                {
                    mappedPointSet.insert(mappedPid);
                    mappedPointIds.push_back(mappedPid);
                }
            }
            if (hasInvalidPid || mappedPointIds.isEmpty())
                continue;

            sourceGrid->GetPointCells(mappedPointIds.front(), candidateCells);
            vtkIdType bestSourceCellId = -1;
            int bestDim = -1;

            for (vtkIdType i = 0; i < candidateCells->GetNumberOfIds(); ++i)
            {
                const vtkIdType sourceCellId = candidateCells->GetId(i);
                vtkCell* sourceCell = sourceGrid->GetCell(sourceCellId);
                if (!sourceCell)
                    continue;
                if (!containsAllMappedPoints(sourceCellId, mappedPointIds))
                    continue;

                const int dim = sourceCell->GetCellDimension();
                // 优先匹配体单元，其次面单元。
                if (dim > bestDim)
                {
                    bestDim = dim;
                    bestSourceCellId = sourceCellId;
                }
            }

            if (bestSourceCellId >= 0)
            {
                vtkIdType finalCellId = bestSourceCellId;
                if (sourceOrigCellIds && bestSourceCellId < sourceOrigCellIds->GetNumberOfTuples())
                    finalCellId = static_cast<vtkIdType>(sourceOrigCellIds->GetTuple1(bestSourceCellId));
                cellIds->SetValue(cid, finalCellId);
            }
        }
    }

    if (auto* pd = poly->GetPointData())
    {
        pd->RemoveArray("vtkOriginalPointIds");
        pd->AddArray(pointIds);
    }
    if (auto* cd = poly->GetCellData())
    {
        cd->RemoveArray("vtkOriginalCellIds");
        cd->AddArray(cellIds);
    }
}



static const QString kMeshDisplayFilterCustomKey = QStringLiteral("mesh.display.filter.custom");
static const QString kMeshDisplayFilterKetypeKey = QStringLiteral("mesh.display.filter.ketype.checked");
static const QString kMeshDisplayFilterMatypeKey = QStringLiteral("mesh.display.filter.matype.checked");
static const QString kMeshDisplayFilterLayerKey = QStringLiteral("mesh.display.filter.layer.checked");
static const QString kMeshDisplayFilterRegionKey = QStringLiteral("mesh.display.filter.region.checked");
static const QString kMeshDisplayFilterSelectionKey = QStringLiteral("mesh.display.filter.selection.checked");
static const QString kMeshDisplayColorModeKey = QStringLiteral("mesh.display.color.mode");

static void meshDisplayPreferSourceColors(vtkUnstructuredGrid* grid)
{
    auto* cellData = grid ? grid->GetCellData() : nullptr;
    auto* matype = cellData ? cellData->GetArray("MATYPE") : nullptr;
    int colorMode = (matype && matype->GetNumberOfTuples() > 0) ? 2 : 0;
    auto* regions = cellData ? cellData->GetArray("src_part") : nullptr;
    QSet<int> regionIds;
    for (vtkIdType cid = 0; regions && cid < regions->GetNumberOfTuples(); ++cid)
    {
        const int id = static_cast<int>(regions->GetTuple1(cid));
        if (id > 0)
            regionIds.insert(id);
        if (regionIds.size() > 1)
        {
            colorMode = static_cast<int>(GridEditingWidget::ColorMode::Region);
            break;
        }
    }
    PublicVariables::instance().set(kMeshDisplayColorModeKey, colorMode,
                                    QStringLiteral("project_dir"));
    PublicVariables::instance().set(kMeshDisplayFilterCustomKey, false,
                                    QStringLiteral("project_dir"));
}

static QSet<int> meshDisplayIntSetFromString(const QString& text)
{
    QSet<int> values;
    const QStringList parts = text.split(',', Qt::SkipEmptyParts);
    for (const QString& part : parts)
    {
        bool ok = false;
        const int value = part.trimmed().toInt(&ok);
        if (ok)
            values.insert(value);
    }
    return values;
}

static int meshDisplayTuple1i(vtkDataArray* array, vtkIdType tupleId, int defaultValue = 0)
{
    if (!array || tupleId < 0 || tupleId >= array->GetNumberOfTuples())
        return defaultValue;
    return static_cast<int>(array->GetTuple1(tupleId));
}

static int meshDisplayDimFromKetype(int ketype)
{
    switch (ketype)
    {
    case 1:
    case 2:
    case 10:
    case 21:
        return 1;
    case 3:
    case 4:
    case 5:
    case 11:
    case 12:
    case 29:
    case 31:
    case 32:
    case 33:
    case 34:
        return 2;
    case 6:
    case 9:
    case 13:
    case 17:
    case 35:
    case 36:
    case 37:
    case 38:
    case 39:
        return 3;
    default:
        return 0;
    }
}

static int meshDisplayCellDimensionFast(vtkUnstructuredGrid* grid, vtkIdType cellId)
{
    if (!grid || cellId < 0 || cellId >= grid->GetNumberOfCells())
        return 0;

    auto* cd = grid->GetCellData();
    if (cd)
    {
        if (auto* dimArr = cd->GetArray("CELL_DIM"))
        {
            const int dim = meshDisplayTuple1i(dimArr, cellId, 0);
            if (dim > 0)
                return dim;
        }

        if (auto* ketypeArr = cd->GetArray("KETYPE"))
        {
            const int dim = meshDisplayDimFromKetype(meshDisplayTuple1i(ketypeArr, cellId, 0));
            if (dim > 0)
                return dim;
        }
    }

    const int cellType = grid->GetCellType(cellId);
    switch (cellType)
    {
    case VTK_TETRA:
    case VTK_VOXEL:
    case VTK_HEXAHEDRON:
    case VTK_WEDGE:
    case VTK_PYRAMID:
    case VTK_PENTAGONAL_PRISM:
    case VTK_HEXAGONAL_PRISM:
    case VTK_QUADRATIC_TETRA:
    case VTK_QUADRATIC_HEXAHEDRON:
    case VTK_QUADRATIC_WEDGE:
    case VTK_QUADRATIC_PYRAMID:
    case VTK_BIQUADRATIC_QUADRATIC_WEDGE:
    case VTK_BIQUADRATIC_QUADRATIC_HEXAHEDRON:
    case VTK_CONVEX_POINT_SET:
    case VTK_POLYHEDRON:
        return 3;
    case VTK_TRIANGLE:
    case VTK_QUAD:
    case VTK_PIXEL:
    case VTK_POLYGON:
    case VTK_QUADRATIC_TRIANGLE:
    case VTK_QUADRATIC_QUAD:
    case VTK_BIQUADRATIC_QUAD:
        return 2;
    case VTK_LINE:
    case VTK_POLY_LINE:
    case VTK_QUADRATIC_EDGE:
        return 1;
    case VTK_VERTEX:
    case VTK_POLY_VERTEX:
        return 0;
    default:
        break;
    }

    vtkCell* cell = grid->GetCell(cellId);
    return cell ? cell->GetCellDimension() : 0;
}

static QColor meshDisplayCategoricalColor(int value)
{
    if (value == 0)
        return QColor::fromRgbF(0.78, 0.78, 0.78);

    const int hue = ((value * 47) % 360 + 360) % 360;
    return QColor::fromHsv(hue, 170, 220);
}

static vtkSmartPointer<vtkUnstructuredGrid> meshDisplayCopyWithFullCellIds(vtkUnstructuredGrid* grid)
{
    auto out = vtkSmartPointer<vtkUnstructuredGrid>::New();
    if (!grid)
        return out;

    out->ShallowCopy(grid);

    auto fullIds = vtkSmartPointer<vtkIdTypeArray>::New();
    fullIds->SetName("vtkOriginalCellIds");
    fullIds->SetNumberOfComponents(1);
    fullIds->SetNumberOfTuples(grid->GetNumberOfCells());

    auto* oldCellIds = grid->GetCellData() ? grid->GetCellData()->GetArray("vtkOriginalCellIds") : nullptr;
    for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
    {
        vtkIdType oid = cid;
        if (oldCellIds && cid < oldCellIds->GetNumberOfTuples())
            oid = static_cast<vtkIdType>(oldCellIds->GetTuple1(cid));
        fullIds->SetValue(cid, oid);
    }

    if (auto* cd = out->GetCellData())
    {
        cd->RemoveArray("vtkOriginalCellIds");
        cd->AddArray(fullIds);
    }

    auto fullPointIds = vtkSmartPointer<vtkIdTypeArray>::New();
    fullPointIds->SetName("vtkOriginalPointIds");
    fullPointIds->SetNumberOfComponents(1);
    fullPointIds->SetNumberOfTuples(grid->GetNumberOfPoints());

    auto* oldPointIds = grid->GetPointData() ? grid->GetPointData()->GetArray("vtkOriginalPointIds") : nullptr;
    for (vtkIdType pid = 0; pid < grid->GetNumberOfPoints(); ++pid)
    {
        vtkIdType oid = pid;
        if (oldPointIds && pid < oldPointIds->GetNumberOfTuples())
            oid = static_cast<vtkIdType>(oldPointIds->GetTuple1(pid));
        fullPointIds->SetValue(pid, oid);
    }

    if (auto* pd = out->GetPointData())
    {
        pd->RemoveArray("vtkOriginalPointIds");
        pd->AddArray(fullPointIds);
    }

    return out;
}

static vtkSmartPointer<vtkUnstructuredGrid> meshDisplayExtractCells(
    vtkUnstructuredGrid* fullGrid, const vtkSmartPointer<vtkIdList>& ids)
{
    auto out = vtkSmartPointer<vtkUnstructuredGrid>::New();
    if (!fullGrid || !ids || ids->GetNumberOfIds() <= 0)
        return out;

    auto source = meshDisplayCopyWithFullCellIds(fullGrid);

    auto ex = vtkSmartPointer<vtkExtractCells>::New();
    ex->SetInputData(source);
    ex->SetCellList(ids);
    ex->Update();

    out->ShallowCopy(ex->GetOutput());
    return out;
}


static QByteArray meshDisplayFaceKey(vtkIdList* pointIds)
{
    QVector<vtkIdType> ids;
    if (pointIds)
    {
        ids.reserve(static_cast<int>(pointIds->GetNumberOfIds()));
        for (vtkIdType i = 0; i < pointIds->GetNumberOfIds(); ++i)
            ids.push_back(pointIds->GetId(i));
    }

    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

    QByteArray key;
    key.reserve(ids.size() * int(sizeof(vtkIdType)));
    for (vtkIdType id : ids)
        key.append(reinterpret_cast<const char*>(&id), int(sizeof(vtkIdType)));
    return key;
}

static vtkIdType meshDisplayOriginalCellId(vtkDataSet* grid, vtkIdType cellId)
{
    if (!grid || cellId < 0 || cellId >= grid->GetNumberOfCells())
        return cellId;

    auto* arr = grid->GetCellData() ? grid->GetCellData()->GetArray("vtkOriginalCellIds") : nullptr;
    if (arr && cellId < arr->GetNumberOfTuples())
        return static_cast<vtkIdType>(arr->GetTuple1(cellId));
    return cellId;
}

static int meshDisplayDomainValue(vtkDataSet* grid, vtkIdType cellId, const char* arrayName)
{
    auto* arr = (grid && grid->GetCellData()) ? grid->GetCellData()->GetArray(arrayName) : nullptr;
    if (!arr || cellId < 0 || cellId >= arr->GetNumberOfTuples())
        return 0;
    return static_cast<int>(arr->GetTuple1(cellId));
}

struct MeshDisplayFaceRef
{
    vtkIdType cellId = -1;          // cell id in current display source grid
    vtkIdType originalCellId = -1;  // cell id in m_importedGrid
    int originalFaceId = 15;        // 15 表示 2D 单元整体面
    int matype = 0;
    int layer = 0;
    int vtkCellType = VTK_EMPTY_CELL;
    QVector<vtkIdType> pointIds;    // 保留当前面的完整点序，包括高阶中间节点
};

// 高阶单元显示代理：vtkPolyData 的 polygon 只能按边界点顺序连线，
// 不能把高阶面上的中间节点也当作多边形顶点，否则会出现斜线/蜘蛛网。
// 这里仅取角点用于显示；真实网格、KETYPE、node_id、拾取映射仍保留在原 grid 中。
static QVector<vtkIdType> meshDisplayFaceCornerPointIds(vtkCell* face)
{
    QVector<vtkIdType> ids;
    if (!face)
        return ids;

    vtkIdList* pids = face->GetPointIds();
    if (!pids)
        return ids;

    const int pointCount = static_cast<int>(pids->GetNumberOfIds());
    if (pointCount < 3)
        return ids;

    int cornerCount = pointCount;

    switch (face->GetCellType())
    {
    case VTK_TRIANGLE:
    case VTK_QUADRATIC_TRIANGLE:
    case VTK_BIQUADRATIC_TRIANGLE:
        cornerCount = 3;
        break;

    case VTK_QUAD:
    case VTK_PIXEL:
    case VTK_QUADRATIC_QUAD:
    case VTK_QUADRATIC_LINEAR_QUAD:
    case VTK_BIQUADRATIC_QUAD:
        cornerCount = 4;
        break;

    default:
        // 常见兜底：
        // 6 节点面多为二次三角形；8/9 节点面多为二次四边形。
        if (pointCount == 6)
            cornerCount = 3;
        else if (pointCount == 8 || pointCount == 9)
            cornerCount = 4;
        else
        {
            const int edgeCount = face->GetNumberOfEdges();
            if (edgeCount == 3 || edgeCount == 4)
                cornerCount = edgeCount;
        }
        break;
    }

    cornerCount = std::min(cornerCount, pointCount);
    ids.reserve(cornerCount);

    for (int i = 0; i < cornerCount; ++i)
        ids.push_back(pids->GetId(i));

    return ids;
}


static QVector<QVector<vtkIdType>> meshDisplayFaceDisplayPolys(const MeshDisplayFaceRef& face)
{
    QVector<QVector<vtkIdType>> polys;
    const QVector<vtkIdType>& p = face.pointIds;
    const int n = p.size();

    if (n < 3)
        return polys;

    auto addTri = [&](int a, int b, int c)
    {
        if (a < n && b < n && c < n)
            polys.push_back(QVector<vtkIdType>{p[a], p[b], p[c]});
    };

    auto addQuad = [&](int a, int b, int c, int d)
    {
        if (a < n && b < n && c < n && d < n)
            polys.push_back(QVector<vtkIdType>{p[a], p[b], p[c], p[d]});
    };

    // 二次三角形：VTK_QUADRATIC_TRIANGLE = 0,1,2 为角点，3/4/5 为边中点。
    // 拆成 4 个一阶三角形，这样边中点之间的线也能显示出来。
    if (face.vtkCellType == VTK_QUADRATIC_TRIANGLE ||
        face.vtkCellType == VTK_BIQUADRATIC_TRIANGLE ||
        n == 6)
    {
        addTri(0, 3, 5);
        addTri(3, 1, 4);
        addTri(5, 4, 2);
        addTri(3, 4, 5);
        return polys;
    }

    // 二次四边形：VTK_QUADRATIC_QUAD = 0~3 角点，4~7 边中点。
    // 8 节点没有中心点，用 4 个角三角形 + 1 个中间四边形显示内部网格线。
    if (face.vtkCellType == VTK_QUADRATIC_QUAD || n == 8)
    {
        addTri(0, 4, 7);
        addTri(4, 1, 5);
        addTri(5, 2, 6);
        addTri(7, 6, 3);
        addQuad(4, 5, 6, 7);
        return polys;
    }

    // 九节点四边形：8 是中心点，拆成 4 个小四边形，显示效果最干净。
    if (face.vtkCellType == VTK_BIQUADRATIC_QUAD || n == 9)
    {
        addQuad(0, 4, 8, 7);
        addQuad(4, 1, 5, 8);
        addQuad(8, 5, 2, 6);
        addQuad(7, 8, 6, 3);
        return polys;
    }

    // 六节点二次线性四边形：不同求解器顺序不完全一致，保守显示为角点面，避免乱连。
    if (face.vtkCellType == VTK_QUADRATIC_LINEAR_QUAD && n >= 4)
    {
        addQuad(0, 1, 2, 3);
        return polys;
    }

    // 一阶三角/四边形，或者未知面：只用角点显示。
    if (n == 3)
        polys.push_back(p);
    else if (n >= 4)
        addQuad(0, 1, 2, 3);

    return polys;
}

static bool meshDisplayDifferentDomain(const MeshDisplayFaceRef& a,
                                       const MeshDisplayFaceRef& b,
                                       bool hasMatype,
                                       bool hasLayer)
{
    if (hasLayer && a.layer != b.layer)
        return true;
    if (hasMatype && a.matype != b.matype)
        return true;
    return false;
}

static void meshDisplayAddSurfaceFace(vtkPolyData* out,
                                      vtkCellArray* polys,
                                      vtkIdTypeArray* originalCellIds,
                                      vtkIdTypeArray* originalFaceIds,
                                      vtkIdTypeArray* originalFaceKeys,
                                      vtkCellData* sourceCellData,
                                      const MeshDisplayFaceRef& face)
{
    if (!out || !polys || !originalCellIds || !originalFaceIds || !originalFaceKeys || face.pointIds.size() < 3)
        return;

    const QVector<QVector<vtkIdType>> displayPolys = meshDisplayFaceDisplayPolys(face);
    if (displayPolys.isEmpty())
        return;

    for (const QVector<vtkIdType>& polyPts : displayPolys)
    {
        if (polyPts.size() < 3)
            continue;

        const vtkIdType newCellId = polys->GetNumberOfCells();

        // 不创建临时 vtkIdList，避免导入大网格时每个面一次堆分配。
        polys->InsertNextCell(static_cast<vtkIdType>(polyPts.size()));
        for (vtkIdType pid : polyPts)
            polys->InsertCellPoint(pid);

        if (sourceCellData && out->GetCellData())
            out->GetCellData()->CopyData(sourceCellData, face.cellId, newCellId);

        // 一个高阶面可能拆成多个显示小面，但它们都回指到同一个原始单元/原始面。
        originalCellIds->InsertNextValue(face.originalCellId);
        originalFaceIds->InsertNextValue(face.originalFaceId);
        originalFaceKeys->InsertNextValue((static_cast<vtkIdType>(face.originalCellId) << 4) |
                                          (static_cast<vtkIdType>(face.originalFaceId) & 0xF));
    }
}

static QHash<vtkIdType, QVector<int>> meshDisplayBuildCellSelectionMap()
{
    QHash<vtkIdType, QVector<int>> out;
    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();
    for (auto it = map.tagSets.constBegin(); it != map.tagSets.constEnd(); ++it)
    {
        const MeshTagSet& set = it.value();
        if (set.key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) != 0 ||
            set.stale || set.cellIds.isEmpty())
            continue;
        for (MeshIdType cid : set.cellIds)
            out[static_cast<vtkIdType>(cid)].push_back(set.key.id);
    }
    return out;
}

static bool meshDisplayCellPassesDisplayFilter(vtkUnstructuredGrid* grid,
                                               vtkIdType cellId,
                                               bool customFilter,
                                               const QSet<int>& ketypes,
                                               const QSet<int>& matypes,
                                               const QSet<int>& layers,
                                               const QSet<int>* regions = nullptr,
                                               const QSet<int>* selections = nullptr,
                                               const QHash<vtkIdType, QVector<int>>* cellSelections = nullptr)
{
    if (!customFilter)
        return true;
    if (!grid || cellId < 0 || cellId >= grid->GetNumberOfCells())
        return false;

    auto allowed = [](int value, const QSet<int>& values) -> bool
    {
        return values.isEmpty() || values.contains(value);
    };

    // An empty stored region selection means hide all regions. A missing key
    // is a legacy filter, which must continue to include every source region.
    auto* regionArray = grid->GetCellData() ? grid->GetCellData()->GetArray("src_part") : nullptr;
    if (regionArray && regions)
    {
        if (!regions->contains(meshDisplayDomainValue(grid, cellId, "src_part")))
            return false;
    }

    if (selections && cellSelections && !cellSelections->isEmpty())
    {
        const QVector<int> cellGroups = cellSelections->value(cellId);
        bool matched = false;
        if (cellGroups.isEmpty())
        {
            matched = selections->contains(0);
        }
        else
        {
            for (int gid : cellGroups)
            {
                if (selections->contains(gid))
                {
                    matched = true;
                    break;
                }
            }
        }
        if (!matched)
            return false;
    }

    return allowed(meshDisplayDomainValue(grid, cellId, "KETYPE"), ketypes) &&
           allowed(meshDisplayDomainValue(grid, cellId, "MATYPE"), matypes) &&
           allowed(meshDisplayDomainValue(grid, cellId, "LAYER"), layers);
}

static vtkSmartPointer<vtkPolyData> meshDisplayBuildMappedSurface(vtkUnstructuredGrid* grid,
                                                                  bool customFilter = false,
                                                                  const QSet<int>& ketypes = QSet<int>(),
                                                                  const QSet<int>& matypes = QSet<int>(),
                                                                  const QSet<int>& layers = QSet<int>())
{
    auto out = vtkSmartPointer<vtkPolyData>::New();
    if (!grid || grid->GetNumberOfCells() <= 0 || !grid->GetPoints())
        return out;

    const QSet<int> regions = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterRegionKey).toString());
    const QSet<int>* regionFilter = PublicVariables::instance().contains(kMeshDisplayFilterRegionKey)
        ? &regions : nullptr;
    const QSet<int> selections = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterSelectionKey).toString());
    const QSet<int>* selectionFilter = PublicVariables::instance().contains(kMeshDisplayFilterSelectionKey)
        ? &selections : nullptr;
    const QHash<vtkIdType, QVector<int>> cellSelections =
        (customFilter && selectionFilter) ? meshDisplayBuildCellSelectionMap()
                                          : QHash<vtkIdType, QVector<int>>();

           // 无论默认显示还是自定义筛选，都保留原有完整 mapped-surface 语义：
           // 外表面 + MATYPE/LAYER 内部分界面都生成。性能通过缓存解决，不能通过删显示面解决。
           // 关键：直接复用显示源网格的点表。这样 PickManager 看到的 surface pid 与原网格 pid 一致，
           // 不再通过 vtkDataSetSurfaceFilter + 最近点回猜，避免点选/框选“乱窜”。
    out->SetPoints(grid->GetPoints());

    auto polys = vtkSmartPointer<vtkCellArray>::New();
    out->SetPolys(polys);

    vtkCellData* srcCellData = grid->GetCellData();
    if (srcCellData)
        out->GetCellData()->CopyAllocate(srcCellData, grid->GetNumberOfCells() * 6);

    auto originalPointIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalPointIds->SetName("vtkOriginalPointIds");
    originalPointIds->SetNumberOfComponents(1);
    originalPointIds->SetNumberOfTuples(grid->GetNumberOfPoints());

    auto* sourceOriginalPointIds = grid->GetPointData()
                                       ? grid->GetPointData()->GetArray("vtkOriginalPointIds")
                                       : nullptr;
    for (vtkIdType pid = 0; pid < grid->GetNumberOfPoints(); ++pid)
    {
        vtkIdType oid = pid;
        if (sourceOriginalPointIds && pid < sourceOriginalPointIds->GetNumberOfTuples())
            oid = static_cast<vtkIdType>(sourceOriginalPointIds->GetTuple1(pid));
        originalPointIds->SetValue(pid, oid);
    }

    auto originalCellIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalCellIds->SetName("vtkOriginalCellIds");
    originalCellIds->SetNumberOfComponents(1);

    auto originalFaceIds = vtkSmartPointer<vtkIdTypeArray>::New();
    originalFaceIds->SetName("vtkOriginalFaceIds");
    originalFaceIds->SetNumberOfComponents(1);

    auto originalFaceKeys = vtkSmartPointer<vtkIdTypeArray>::New();
    originalFaceKeys->SetName("vtkOriginalFaceKeys");
    originalFaceKeys->SetNumberOfComponents(1);

    const bool hasMatype = srcCellData && srcCellData->GetArray("MATYPE");
    const bool hasLayer = srcCellData && srcCellData->GetArray("LAYER");
    vtkDataArray* origCellArr = srcCellData ? srcCellData->GetArray("vtkOriginalCellIds") : nullptr;
    vtkDataArray* matypeArr = srcCellData ? srcCellData->GetArray("MATYPE") : nullptr;
    vtkDataArray* layerArr = srcCellData ? srcCellData->GetArray("LAYER") : nullptr;

    struct LinearFaceKey
    {
        vtkIdType v[4] = {-1, -1, -1, -1};
        bool operator==(const LinearFaceKey& o) const noexcept
        {
            return v[0] == o.v[0] && v[1] == o.v[1] && v[2] == o.v[2] && v[3] == o.v[3];
        }
    };
    struct LinearFaceKeyHash
    {
        std::size_t operator()(const LinearFaceKey& k) const noexcept
        {
            std::size_t h = static_cast<std::size_t>(k.v[0]);
            h ^= static_cast<std::size_t>(k.v[1]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= static_cast<std::size_t>(k.v[2]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= static_cast<std::size_t>(k.v[3]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    struct LinearFaceRef
    {
        vtkIdType cellId = -1;
        vtkIdType originalCellId = -1;
        vtkIdType pts[4] = {-1, -1, -1, -1};
        int matype = 0;
        int layer = 0;
        uint8_t originalFaceId = 0;
        uint8_t npts = 0;
    };
    struct LinearFaceSlot
    {
        LinearFaceRef first;
        LinearFaceRef second;
        uint8_t count = 0;
    };

    const vtkIdType nCells = grid->GetNumberOfCells();
    std::unordered_map<LinearFaceKey, LinearFaceSlot, LinearFaceKeyHash> linearFaceMap;
    std::unordered_map<LinearFaceKey, std::vector<LinearFaceRef>, LinearFaceKeyHash> linearOverflow;
    linearFaceMap.reserve(static_cast<std::size_t>(nCells) * 2 + 16);

    QHash<QByteArray, QVector<MeshDisplayFaceRef>> faceMap;

    auto sortFaceKey = [](const vtkIdType* pts, int npts) noexcept -> LinearFaceKey
    {
        LinearFaceKey key;
        if (npts == 3)
        {
            vtkIdType a = pts[0], b = pts[1], c = pts[2];
            if (a > b) std::swap(a, b);
            if (b > c) std::swap(b, c);
            if (a > b) std::swap(a, b);
            key.v[0] = a; key.v[1] = b; key.v[2] = c; key.v[3] = -1;
        }
        else
        {
            vtkIdType a = pts[0], b = pts[1], c = pts[2], d = pts[3];
            if (a > b) std::swap(a, b);
            if (c > d) std::swap(c, d);
            if (a > c) std::swap(a, c);
            if (b > d) std::swap(b, d);
            if (b > c) std::swap(b, c);
            key.v[0] = a; key.v[1] = b; key.v[2] = c; key.v[3] = d;
        }
        return key;
    };

    auto emitLinearFace = [&](const LinearFaceRef& ref)
    {
        const vtkIdType newCellId = polys->GetNumberOfCells();
        polys->InsertNextCell(static_cast<vtkIdType>(ref.npts));
        for (uint8_t k = 0; k < ref.npts; ++k)
            polys->InsertCellPoint(ref.pts[k]);
        if (srcCellData && out->GetCellData())
            out->GetCellData()->CopyData(srcCellData, ref.cellId, newCellId);
        originalCellIds->InsertNextValue(ref.originalCellId);
        originalFaceIds->InsertNextValue(ref.originalFaceId);
        originalFaceKeys->InsertNextValue((static_cast<vtkIdType>(ref.originalCellId) << 4) |
                                          (static_cast<vtkIdType>(ref.originalFaceId) & 0xF));
    };

    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if (customFilter &&
            !meshDisplayCellPassesDisplayFilter(grid, cid, customFilter, ketypes, matypes, layers,
                                                regionFilter, selectionFilter, &cellSelections))
            continue;

        const int cellType = grid->GetCellType(cid);
        if (cellType == VTK_TETRA || cellType == VTK_HEXAHEDRON ||
            cellType == VTK_WEDGE || cellType == VTK_PYRAMID)
        {
            vtkIdType nCellPts = 0;
            const vtkIdType* cellPts = nullptr;
            grid->GetCellPoints(cid, nCellPts, cellPts);
            if (!cellPts)
                continue;

            const vtkIdType origCid = (origCellArr && cid < origCellArr->GetNumberOfTuples())
                ? static_cast<vtkIdType>(origCellArr->GetTuple1(cid)) : cid;
            const int matypeVal = (matypeArr && cid < matypeArr->GetNumberOfTuples())
                ? static_cast<int>(matypeArr->GetTuple1(cid)) : 0;
            const int layerVal = (layerArr && cid < layerArr->GetNumberOfTuples())
                ? static_cast<int>(layerArr->GetTuple1(cid)) : 0;

            const int nFaces = (cellType == VTK_TETRA) ? 4
                             : (cellType == VTK_HEXAHEDRON) ? 6 : 5;
            for (int fi = 0; fi < nFaces; ++fi)
            {
                const vtkIdType* localIds = nullptr;
                int fPts = 0;
                switch (cellType)
                {
                case VTK_TETRA:
                    localIds = vtkTetra::GetFaceArray(fi);
                    fPts = 3;
                    break;
                case VTK_HEXAHEDRON:
                    localIds = vtkHexahedron::GetFaceArray(fi);
                    fPts = 4;
                    break;
                case VTK_WEDGE:
                    localIds = vtkWedge::GetFaceArray(fi);
                    fPts = (fi < 2) ? 3 : 4;
                    break;
                case VTK_PYRAMID:
                    localIds = vtkPyramid::GetFaceArray(fi);
                    fPts = (fi == 0) ? 4 : 3;
                    break;
                default:
                    break;
                }
                if (!localIds || fPts < 3)
                    continue;

                LinearFaceRef fref;
                fref.cellId = cid;
                fref.originalCellId = origCid;
                fref.matype = matypeVal;
                fref.layer = layerVal;
                fref.originalFaceId = static_cast<uint8_t>(fi);
                bool validIdx = true;
                uint8_t uniqueCount = 0;
                for (int k = 0; k < fPts; ++k)
                {
                    if (localIds[k] < 0 || localIds[k] >= nCellPts) { validIdx = false; break; }
                    const vtkIdType pid = cellPts[localIds[k]];
                    bool dup = false;
                    for (uint8_t j = 0; j < uniqueCount; ++j)
                    {
                        if (fref.pts[j] == pid)
                        {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup)
                        fref.pts[uniqueCount++] = pid;
                }
                // 跳过非法索引与退化零面积面（唯一顶点少于 3 个）；
                // 退化六面体的三角面 [a,b,c,c] 去重后可与四面体/金字塔 [a,b,c] 正常配对消去。
                if (!validIdx || uniqueCount < 3)
                    continue;
                fref.npts = uniqueCount;

                const LinearFaceKey key = sortFaceKey(fref.pts, uniqueCount);
                auto [it, inserted] = linearFaceMap.try_emplace(key);
                auto& slot = it->second;
                if (inserted || slot.count == 0)
                {
                    slot.first = fref;
                    slot.count = 1;
                }
                else if (slot.count == 1)
                {
                    if (slot.first.cellId == cid)
                        continue;
                    slot.second = fref;
                    slot.count = 2;
                }
                else
                {
                    auto& vec = linearOverflow[key];
                    if (vec.empty())
                    {
                        vec.push_back(slot.first);
                        vec.push_back(slot.second);
                    }
                    bool alreadyOwned = false;
                    for (const LinearFaceRef& existing : vec)
                    {
                        if (existing.cellId == cid)
                        {
                            alreadyOwned = true;
                            break;
                        }
                    }
                    if (alreadyOwned)
                        continue;
                    vec.push_back(fref);
                    slot.count = 3;
                }
            }
            continue;
        }

        const int dim = meshDisplayCellDimensionFast(grid, cid);
        if (dim != 2 && dim != 3)
            continue;
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;

        MeshDisplayFaceRef ref;
        ref.cellId = cid;
        ref.originalCellId = meshDisplayOriginalCellId(grid, cid);
        ref.matype = meshDisplayDomainValue(grid, cid, "MATYPE");
        ref.layer = meshDisplayDomainValue(grid, cid, "LAYER");

        if (dim == 2)
        {
            ref.originalFaceId = 15;
            ref.vtkCellType = cell->GetCellType();

            vtkIdList* pids = cell->GetPointIds();
            if (!pids || pids->GetNumberOfIds() < 3)
                continue;

            ref.pointIds.reserve(static_cast<int>(pids->GetNumberOfIds()));
            for (vtkIdType i = 0; i < pids->GetNumberOfIds(); ++i)
                ref.pointIds.push_back(pids->GetId(i));

            meshDisplayAddSurfaceFace(out, polys, originalCellIds, originalFaceIds, originalFaceKeys, srcCellData, ref);
            continue;
        }

        const int nFaces = cell->GetNumberOfFaces();
        for (int fi = 0; fi < nFaces; ++fi)
        {
            vtkCell* face = cell->GetFace(fi);
            if (!face)
                continue;

            vtkIdList* pids = face->GetPointIds();
            if (!pids || pids->GetNumberOfIds() < 3)
                continue;

            MeshDisplayFaceRef one = ref;
            one.originalFaceId = fi;
            one.vtkCellType = face->GetCellType();
            one.pointIds.reserve(static_cast<int>(pids->GetNumberOfIds()));
            for (vtkIdType i = 0; i < pids->GetNumberOfIds(); ++i)
                one.pointIds.push_back(pids->GetId(i));

            if (one.pointIds.size() < 3)
                continue;

            // faceMap 使用完整高阶面点集作为 key，用于正确识别相邻单元共享面；
            // 写入 vtkPolyData 时再拆成若干一阶显示小面，避免高阶点乱连。
            faceMap[meshDisplayFaceKey(pids)].push_back(one);
        }
    }

    auto diffLinearDomain = [&](const LinearFaceRef& a, const LinearFaceRef& b) noexcept -> bool
    {
        return (hasLayer && a.layer != b.layer) || (hasMatype && a.matype != b.matype);
    };

    // 当两侧单元同时可见且分属不同材料/施工层时，同一内部交界面只发射单侧代表面，
    // 消除半透明视图下双面完全重合引起的 Z-fighting 斑驳，同时将内部透明剥离层数减半。
    // 当筛选隐藏其中一侧后，另一侧自然变为 slot.count == 1 仍完整显示与可拾取。
    auto pickPreferredLinearOwner = [](const LinearFaceRef& a,
                                       const LinearFaceRef& b) noexcept -> const LinearFaceRef&
    {
        const bool aNegLayer = (a.layer < 0);
        const bool bNegLayer = (b.layer < 0);
        if (aNegLayer != bNegLayer)
            return aNegLayer ? a : b;
        if (a.layer != b.layer)
            return (a.layer < b.layer) ? a : b;
        if (a.matype != b.matype)
            return (a.matype < b.matype) ? a : b;
        return (a.originalCellId <= b.originalCellId) ? a : b;
    };

    for (const auto& entry : linearFaceMap)
    {
        const LinearFaceSlot& slot = entry.second;
        if (slot.count == 1)
        {
            emitLinearFace(slot.first);
        }
        else if (slot.count == 2)
        {
            if (diffLinearDomain(slot.first, slot.second))
                emitLinearFace(pickPreferredLinearOwner(slot.first, slot.second));
        }
        else if (slot.count >= 3)
        {
            const auto ovIt = linearOverflow.find(entry.first);
            if (ovIt == linearOverflow.end()) continue;
            const auto& owners = ovIt->second;
            bool hasDomainDiff = false;
            for (std::size_t i = 0; i < owners.size() && !hasDomainDiff; ++i)
            {
                for (std::size_t j = i + 1; j < owners.size(); ++j)
                {
                    if (diffLinearDomain(owners[i], owners[j]))
                    {
                        hasDomainDiff = true;
                        break;
                    }
                }
            }
            if (hasDomainDiff && !owners.empty())
            {
                const LinearFaceRef* best = &owners[0];
                for (std::size_t i = 1; i < owners.size(); ++i)
                    best = &pickPreferredLinearOwner(*best, owners[i]);
                emitLinearFace(*best);
            }
        }
    }

    auto pickPreferredGeneralOwner = [](const MeshDisplayFaceRef& a,
                                        const MeshDisplayFaceRef& b) noexcept -> const MeshDisplayFaceRef&
    {
        const bool aNegLayer = (a.layer < 0);
        const bool bNegLayer = (b.layer < 0);
        if (aNegLayer != bNegLayer)
            return aNegLayer ? a : b;
        if (a.layer != b.layer)
            return (a.layer < b.layer) ? a : b;
        if (a.matype != b.matype)
            return (a.matype < b.matype) ? a : b;
        return (a.originalCellId <= b.originalCellId) ? a : b;
    };

    // 外表面：只有一个 owner；内部材料/分层交界面：两侧均可见时仅发射单侧代表面，避免重合双面 Z-fighting。
    for (auto it = faceMap.constBegin(); it != faceMap.constEnd(); ++it)
    {
        const QVector<MeshDisplayFaceRef>& owners = it.value();
        if (owners.isEmpty())
            continue;

        if (owners.size() == 1)
        {
            meshDisplayAddSurfaceFace(out, polys, originalCellIds, originalFaceIds, originalFaceKeys, srcCellData, owners[0]);
            continue;
        }

        bool hasDomainDiff = false;
        for (int i = 0; i < owners.size() && !hasDomainDiff; ++i)
        {
            for (int j = i + 1; j < owners.size(); ++j)
            {
                if (meshDisplayDifferentDomain(owners[i], owners[j], hasMatype, hasLayer))
                {
                    hasDomainDiff = true;
                    break;
                }
            }
        }

        if (hasDomainDiff)
        {
            const MeshDisplayFaceRef* best = &owners[0];
            for (int i = 1; i < owners.size(); ++i)
                best = &pickPreferredGeneralOwner(*best, owners[i]);
            meshDisplayAddSurfaceFace(out, polys, originalCellIds, originalFaceIds, originalFaceKeys, srcCellData, *best);
        }
    }

    if (out->GetPointData())
    {
        out->GetPointData()->RemoveArray("vtkOriginalPointIds");
        out->GetPointData()->AddArray(originalPointIds);
    }

    if (out->GetCellData())
    {
        out->GetCellData()->RemoveArray("vtkOriginalCellIds");
        out->GetCellData()->RemoveArray("vtkOriginalFaceIds");
        out->GetCellData()->RemoveArray("vtkOriginalFaceKeys");
        out->GetCellData()->AddArray(originalCellIds);
        out->GetCellData()->AddArray(originalFaceIds);
        out->GetCellData()->AddArray(originalFaceKeys);
    }

    out->Modified();
    return out;
}

static void meshDisplaySetMapperInput(vtkMapper* mapper, vtkDataSet* dataSet)
{
    if (!mapper || !dataSet)
        return;

    if (auto* polyMapper = vtkPolyDataMapper::SafeDownCast(mapper))
    {
        if (auto* poly = vtkPolyData::SafeDownCast(dataSet))
            polyMapper->SetInputData(poly);
        return;
    }

    if (auto* dataSetMapper = vtkDataSetMapper::SafeDownCast(mapper))
        dataSetMapper->SetInputData(dataSet);
}

static bool meshDisplayCellMatchesFilter(vtkUnstructuredGrid* grid,
                                         vtkIdType cellId,
                                         bool customFilter,
                                         const QSet<int>& ketypes,
                                         const QSet<int>& matypes,
                                         const QSet<int>& layers)
{
    return meshDisplayCellPassesDisplayFilter(grid, cellId, customFilter, ketypes, matypes, layers);
}

static QSet<int> meshDisplayCollectCellInts(vtkDataSet* dataSet, const char* arrayName)
{
    QSet<int> values;
    auto* array = dataSet && dataSet->GetCellData() ? dataSet->GetCellData()->GetArray(arrayName) : nullptr;
    if (!array)
        return values;

    for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i)
        values.insert(static_cast<int>(array->GetTuple1(i)));
    return values;
}

static vtkSmartPointer<vtkLookupTable> meshDisplayBuildLookupTable(const QSet<int>& values)
{
    if (values.isEmpty())
        return nullptr;

    int minValue = std::numeric_limits<int>::max();
    int maxValue = std::numeric_limits<int>::min();
    for (int value : values)
    {
        minValue = qMin(minValue, value);
        maxValue = qMax(maxValue, value);
    }
    if (minValue > maxValue)
        return nullptr;

    const int tableSize = maxValue - minValue + 1;
    auto lut = vtkSmartPointer<vtkLookupTable>::New();
    lut->SetNumberOfTableValues(tableSize);
    lut->SetTableRange(static_cast<double>(minValue), static_cast<double>(maxValue));
    lut->Build();

    for (int i = 0; i < tableSize; ++i)
    {
        const int value = minValue + i;
        const QColor color = values.contains(value) ? meshDisplayCategoricalColor(value)
                                                    : QColor::fromRgbF(0.78, 0.78, 0.78);
        lut->SetTableValue(i, color.redF(), color.greenF(), color.blueF(), 1.0);
    }

    return lut;
}

static void meshDisplayApplyScalarColor(vtkMapper* mapper,
                                        vtkDataSet* dataSet,
                                        const char* arrayName,
                                        vtkLookupTable* lut)
{
    if (!mapper || !dataSet || !arrayName || !lut)
        return;

    auto* cd = dataSet->GetCellData();
    if (!cd || !cd->GetArray(arrayName))
    {
        mapper->ScalarVisibilityOff();
        return;
    }

    mapper->SetScalarModeToUseCellFieldData();
    mapper->SelectColorArray(arrayName);
    mapper->SetLookupTable(lut);
    mapper->UseLookupTableScalarRangeOn();
    mapper->ScalarVisibilityOn();
}

static vtkSmartPointer<vtkUnstructuredGrid> meshDisplayBuildLineGrid(vtkUnstructuredGrid* fullGrid,
                                                                     bool customFilter,
                                                                     const QSet<int>& ketypes,
                                                                     const QSet<int>& matypes,
                                                                     const QSet<int>& layers)
{
    auto lineIds = vtkSmartPointer<vtkIdList>::New();
    if (!fullGrid)
        return vtkSmartPointer<vtkUnstructuredGrid>::New();

    const QSet<int> regions = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterRegionKey).toString());
    const QSet<int>* regionFilter = PublicVariables::instance().contains(kMeshDisplayFilterRegionKey)
        ? &regions : nullptr;
    const QSet<int> selections = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterSelectionKey).toString());
    const QSet<int>* selectionFilter = PublicVariables::instance().contains(kMeshDisplayFilterSelectionKey)
        ? &selections : nullptr;
    const QHash<vtkIdType, QVector<int>> cellSelections =
        (customFilter && selectionFilter) ? meshDisplayBuildCellSelectionMap()
                                          : QHash<vtkIdType, QVector<int>>();

    const vtkIdType nCells = fullGrid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if (!meshDisplayCellPassesDisplayFilter(fullGrid, cid, customFilter, ketypes, matypes, layers,
                                                regionFilter, selectionFilter, &cellSelections))
            continue;
        if (meshDisplayCellDimensionFast(fullGrid, cid) == 1)
            lineIds->InsertNextId(cid);
    }

    if (lineIds->GetNumberOfIds() <= 0)
        return vtkSmartPointer<vtkUnstructuredGrid>::New();

    return meshDisplayExtractCells(fullGrid, lineIds);
}

static void meshDisplayApplyGlobalState(vtkUnstructuredGrid* fullGrid,
                                        vtkActor* surfaceActor,
                                        vtkMapper* surfaceMapper,
                                        vtkActor* lineActor,
                                        vtkMapper* lineMapper,
                                        vtkPolyData* cachedSurface = nullptr,
                                        vtkUnstructuredGrid* cachedLineGrid = nullptr)
{
    if (!fullGrid || (!surfaceMapper && !lineMapper))
        return;

    const bool customFilter = PublicVariables::instance().get(kMeshDisplayFilterCustomKey).toBool();

    const QSet<int> ketypes = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterKetypeKey).toString());
    const QSet<int> matypes = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterMatypeKey).toString());
    const QSet<int> layers = meshDisplayIntSetFromString(
        PublicVariables::instance().get(kMeshDisplayFilterLayerKey).toString());

    vtkSmartPointer<vtkPolyData> viewSurface;
    vtkSmartPointer<vtkUnstructuredGrid> viewLineGrid;

    // 工程恢复且未启用自定义筛选时，优先直接使用上次保存的完整 mapped-surface 缓存，
    // 跳过最昂贵的“遍历全部三维单元 + 构造共享面哈希”过程；显示语义不做任何降级。
    if (!customFilter && cachedSurface && cachedSurface->GetNumberOfCells() > 0)
    {
        viewSurface = vtkSmartPointer<vtkPolyData>::New();
        viewSurface->ShallowCopy(cachedSurface);
    }
    else
    {
        viewSurface = meshDisplayBuildMappedSurface(
            fullGrid, customFilter, ketypes, matypes, layers);
    }

    if (!customFilter && cachedLineGrid && cachedLineGrid->GetNumberOfCells() > 0)
    {
        viewLineGrid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        viewLineGrid->ShallowCopy(cachedLineGrid);
    }
    else
    {
        viewLineGrid = meshDisplayBuildLineGrid(
            fullGrid, customFilter, ketypes, matypes, layers);
    }

    if (surfaceMapper)
        meshDisplaySetMapperInput(surfaceMapper, viewSurface);
    if (lineMapper)
        meshDisplaySetMapperInput(lineMapper, viewLineGrid);

    if (surfaceActor)
        surfaceActor->SetVisibility(viewSurface->GetNumberOfCells() > 0 ? 1 : 0);
    if (lineActor)
        lineActor->SetVisibility(viewLineGrid->GetNumberOfCells() > 0 ? 1 : 0);

    if (surfaceMapper)
        surfaceMapper->ScalarVisibilityOff();
    if (lineMapper)
        lineMapper->ScalarVisibilityOff();

    const int colorMode = PublicVariables::instance().get(kMeshDisplayColorModeKey).toInt();
    const char* arrayName = nullptr;
    switch (colorMode)
    {
    case 1:
        arrayName = "KETYPE";
        break;
    case 2:
        arrayName = "MATYPE";
        break;
    case 3:
        arrayName = "LAYER";
        break;
    case 4:
        arrayName = "TOPOLOGY_TYPE";
        break;
    case 5:
        arrayName = "src_part";
        break;
    case 6:
        arrayName = "SELECTION_GROUP";
        break;
    default:
        break;
    }

    if (arrayName)
    {
        QSet<int> values = meshDisplayCollectCellInts(viewSurface, arrayName);
        values.unite(meshDisplayCollectCellInts(viewLineGrid, arrayName));
        vtkSmartPointer<vtkLookupTable> lut = meshDisplayBuildLookupTable(values);
        if (lut)
        {
            meshDisplayApplyScalarColor(surfaceMapper, viewSurface, arrayName, lut);
            meshDisplayApplyScalarColor(lineMapper, viewLineGrid, arrayName, lut);
        }
    }

}

} // namespace
#include <QCoreApplication>

// === 这些头文件你后面真正实现时再加 ===
// #include "MeshImportGridWidget.h"
// #include "MeshExportGridWidget.h"
// #include "MeshGlobalMeshingWidget.h"
// #include "MeshSingleMeshingWidget.h"
// #include "MeshMappedMeshingWidget.h"
// #include "MeshSweepMeshingWidget.h"
// #include "MeshQualityStandardWidget.h"

static void syncPickMapGroupingFromGrid(vtkUnstructuredGrid* grid);

static bool normalizeRodElementLayers(vtkUnstructuredGrid* grid)
{
    if (!grid || !grid->GetCellData())
        return false;

    vtkDataArray* ketypes = grid->GetCellData()->GetArray("KETYPE");
    vtkDataArray* layers = grid->GetCellData()->GetArray("LAYER");
    if (!ketypes || !layers)
        return false;

    bool changed = false;
    const vtkIdType tupleCount = qMin(grid->GetNumberOfCells(),
                                      qMin(ketypes->GetNumberOfTuples(),
                                           layers->GetNumberOfTuples()));
    for (vtkIdType cellId = 0; cellId < tupleCount; ++cellId)
    {
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell || cell->GetCellDimension() != 1 ||
            static_cast<int>(ketypes->GetTuple1(cellId)) != 1)
        {
            continue;
        }

        const int current = static_cast<int>(layers->GetTuple1(cellId));
        const int normalized = -qMax(1, qAbs(current));
        if (current != normalized)
        {
            layers->SetTuple1(cellId, normalized);
            changed = true;
        }
    }

    if (changed)
    {
        layers->Modified();
        grid->Modified();
    }
    return changed;
}

MeshModuleController::MeshModuleController(QObject* parent) : QObject(parent)
{
    ServiceRegistry::instance().registerService<MeshModuleControllerService>(this);
    m_visualWidgetService = ServiceRegistry::instance().getService<VisualWidgetService>();
    initAction();
    initTreeMenu();
    ensureGridDisplayControlPanel();
}

void MeshModuleController::initTreeMenu()
{
    ContextMenuHub::instance().registerProvider(
        QStringLiteral("project_tree.node"), this,
        [this](QMenu* menu, const QVariantMap& ctx)
        {
            if (ctx.value("module").toString()=="Mesh") {
                const QString kind=ctx.value("kind").toString();
                const QString uuid=ctx.value("uuid").toString();
                if(kind=="MeshRoot") {
                    if(!findDirectChildByKind(m_gridNode,"GlobalMeshing"))
                        ContextMenuHub::addAction(menu,this,tr("添加整体剖分"),[this]{onMeshGlobal();});
                } else {
                    int dimension=kind=="GlobalMeshing"?3:
                        kind=="SmeshVolumeSubmesh"?3:
                        kind=="SmeshFaceSubmesh"?2:
                        kind=="SmeshEdgeSubmesh"?1:0;
                    if(kind=="GlobalMeshing") {
                        auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* node=pm?pm->findNodeByUuid(uuid):nullptr;
                        if(auto* page=node?dynamic_cast<MeshGlobalMeshingWidget*>(node->getPage()):nullptr)
                            dimension=page->meshingDimension();
                        if(dimension==3) {
                            ContextMenuHub::addAction(menu,this,tr("添加体网格设置"),[this,uuid]{addSmeshSubmesh(3,uuid);});
                            ContextMenuHub::addAction(menu,this,tr("重新按特征分域…"),[this]{autoCreateDomainSubmeshes();});
                            ContextMenuHub::addAction(menu,this,tr("添加四面体域网格"),[this]{addSmeshTet();});
                            ContextMenuHub::addAction(menu,this,tr("添加扫掠/六面体设置"),[this]{addSmeshSweep();});
                            if (!node || !findDirectChildByKind(node, QStringLiteral("SmeshPartition")))
                                ContextMenuHub::addAction(menu,this,tr("辅助分块"),[this]{addSmeshPartition();});
                            ContextMenuHub::addAction(menu,this,tr("体细化控制"),[this]{addMeshVolumeControl();});
                        }
                        if(dimension>=2) {
                            ContextMenuHub::addAction(menu,this,tr("添加面网格设置"),[this,uuid]{addSmeshSubmesh(2,uuid);});
                            ContextMenuHub::addAction(menu,this,tr("面细化控制"),[this]{addMeshFaceControl();});
                            ContextMenuHub::addAction(menu,this,tr("边细化控制"),[this]{addMeshEdgeControl();});
                        }
                    } else if(dimension==3) {
                        if(kind=="SmeshVolumeSubmesh")
                            ContextMenuHub::addAction(menu,this,tr("仅生成此域（增量）"),[this,uuid]{generateSingleDomainSubmesh(uuid);});
                        ContextMenuHub::addAction(menu,this,tr("添加面网格设置"),[this,uuid]{addSmeshSubmesh(2,uuid);});
                    }
                    if(dimension>=2)
                        ContextMenuHub::addAction(menu,this,tr("添加边网格设置"),[this,uuid]{addSmeshSubmesh(1,uuid);});
                    if(kind=="SmeshVolumeSubmesh"||kind=="SmeshFaceSubmesh"||
                       kind=="SmeshEdgeSubmesh"||kind=="SmeshSweep"||kind=="SmeshPartition"||
                       kind=="SmeshTet"||kind=="VolumeControl"||kind=="FaceControl"||kind=="EdgeControl") {
                        if(!menu->isEmpty())ContextMenuHub::addSeparator(menu);
                        ContextMenuHub::addAction(menu,this,tr("删除"),[this,uuid]{removeSmeshNode(uuid);},QStringLiteral("delete"));
                    }
                }
            }
            if (ctx.value(QStringLiteral("module")).toString() != QStringLiteral("Mesh") ||
                ctx.value(QStringLiteral("kind")).toString() != QStringLiteral("BarElementPlacement"))
            {
                return;
            }

            const QString uuid = ctx.value(QStringLiteral("uuid")).toString();
            if (uuid.isEmpty())
                return;

            if (!menu->isEmpty())
                ContextMenuHub::addSeparator(menu);
            ContextMenuHub::addAction(menu, this, QStringLiteral("删除"),
                                      [this, uuid]() { removeBarPlacementNode(uuid); },
                                      QStringLiteral("delete"));
        },
        0,
        [](const QVariantMap& ctx) -> bool
        {
            return ctx.value(QStringLiteral("module")).toString() == QStringLiteral("Mesh");
        });
}

void MeshModuleController::removeBarPlacementNode(const QString& uuid)
{
    if (uuid.trimmed().isEmpty() || !m_gridNode)
        return;

    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
    if (!node || node == m_gridNode ||
        node->data(0, ProjectNode::RoleModule).toString() != QStringLiteral("Mesh") ||
        node->data(0, ProjectNode::RoleKind).toString() != QStringLiteral("BarElementPlacement"))
    {
        return;
    }

    QVector<int> recordIds;
    const auto records = barElementRecords();
    for (const BarElementRecordInfo& record : records)
    {
        if (record.placementUuid == uuid)
            recordIds.push_back(record.id);
    }

    const QString question = recordIds.isEmpty()
                                 ? QStringLiteral("确定删除“%1”吗？").arg(node->text(0))
                                 : QStringLiteral("“%1”中已生成锚杆。删除该节点将同时删除这些锚杆，是否继续？")
                                       .arg(node->text(0));
    if (QMessageBox::question(nullptr, QStringLiteral("删除锚杆布置"), question,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
    {
        return;
    }

    // 先删除该布置节点实际生成的杆单元，确认网格修改成功后再删工程树节点。
    for (int recordId : recordIds)
    {
        QString error;
        if (!removeBarElementRecord(recordId, &error))
        {
            QMessageBox::warning(nullptr, QStringLiteral("删除锚杆布置"),
                                 error.isEmpty() ? QStringLiteral("删除已生成锚杆失败，节点未删除。")
                                                 : error);
            return;
        }
    }

    PickManager::instance().clearSelection(QStringLiteral("BarElementPlacement"), uuid, PickMode::Node);
    PickManager::instance().clearSelection(QStringLiteral("BarElementPlacement"), uuid, PickMode::Face);

    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
    if (!parent)
        return;

    // 切回父节点后再销毁页面，避免设置区继续持有已删除页面。
    if (pm)
        pm->setCurrentItem(parent);
    parent->removeChild(node);

    if (BasePage* page = node->getPage())
    {
        page->beforeUnload();
        if (page == m_barElementWidget)
            m_barElementWidget = nullptr;
        node->setPage(nullptr);
        delete page;
    }
    delete node;
}

void MeshModuleController::newProject()
{
    if (m_gridNode || m_hasGrid || m_importedGrid)
        closeProject();
    auto* projectManagerService = ServiceRegistry::instance().getService<ProjectManagerService>();
    m_verticalAxis = 2;
    delete m_importSettingsWidget;
    m_importSettingsWidget = new MeshImportSettingsWidget();
    m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
    m_importSettingsWidget->setSourceFileName(m_sourceFileName);
    connect(m_importSettingsWidget, &MeshImportSettingsWidget::importRequested, this,
            &MeshModuleController::onImportGridFileDialog);
    connect(m_importSettingsWidget, &MeshImportSettingsWidget::verticalAxisChanged, this,
            [this](int axis)
            {
                if (axis != 2 && axis != 3)
                    return;
                if (m_verticalAxis != axis)
                    markGridModifiedFromDatSource();
                m_verticalAxis = axis;
                MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
            });
    m_gridNode = new ProjectNode("网格", QUuid::createUuid().toString(), m_importSettingsWidget);
    m_gridNode->setData(0, ProjectNode::RoleModule, "Mesh");
    m_gridNode->setData(0, ProjectNode::RoleKind, "MeshRoot");
    projectManagerService->addTreeItem(m_gridNode);
    m_edgeRules.clear();
    m_faceRules.clear();
    m_volumeRules.clear();
}


bool MeshModuleController::saveProject()
{
    QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();

    if (projectDir.isEmpty())
        return false;

    QJsonObject root;
    root["module"] = "Mesh";
    root["root_title"] = "网格";

    const QString snapshotPath =
        QDir(projectDir).filePath(PublicConstants::kMeshSnapshotFileName);

    const QString meshMapPath =
        QDir(projectDir).filePath(kMeshMapFileName);
    const QString binaryCachePath =
        QDir(projectDir).filePath(QString::fromUtf8(kMeshBinaryCacheFileName));
    const QString surfaceCachePath =
        QDir(projectDir).filePath(QString::fromUtf8(kMeshSurfaceCacheFileName));
    const QString lineCachePath =
        QDir(projectDir).filePath(QString::fromUtf8(kMeshLineCacheFileName));
    const QString legacyOuterSurfaceCachePath =
        QDir(projectDir).filePath(QString::fromUtf8(kMeshLegacyOuterSurfaceCacheFileName));

    // 清理早期性能补丁产生的“仅外表面”缓存，避免它继续留在工程压缩包里造成误解。
    if (QFileInfo::exists(legacyOuterSurfaceCachePath))
        QFile::remove(legacyOuterSurfaceCachePath);

    const bool hasGrid =
        (m_importedGrid && m_importedGrid->GetNumberOfCells() > 0);
    if (hasGrid)
        normalizeGridAttributeTupleCounts(m_importedGrid);

    root["has_grid"] = hasGrid;
    root["snapshot_file"] = PublicConstants::kMeshSnapshotFileName;
    root["mesh_map_file"] = kMeshMapFileName;
    root["binary_cache_file"] = QString::fromUtf8(kMeshBinaryCacheFileName);
    root["surface_cache_file"] = QString::fromUtf8(kMeshSurfaceCacheFileName);
    root["line_cache_file"] = QString::fromUtf8(kMeshLineCacheFileName);
    root["display_cache_version"] = kMeshDisplayCacheVersion;
    // IIIN/DAT 仍是求解与兼容性的权威快照；VTU/VTP 只是可删除、可重建的加载缓存。
    // surface cache 保存的是完整 mapped surface，包含外表面以及 MATYPE/LAYER 分界面。
    // Restore projects from the IIIN/DAT snapshot plus mesh_map.json.
    root["mesh_restore_mode"] = QStringLiteral("dat");
    root["vertical_axis"] = m_verticalAxis;

    if (hasGrid)
    {
        QString err;

        if (shouldRewriteGridSnapshot(snapshotPath, m_importedGrid))
        {
            if (!MeshGridIO::instance().exportIiinFile(snapshotPath, m_importedGrid, &err, m_verticalAxis))
            {
                return false;
            }
            markGridSnapshotSaved(snapshotPath, m_importedGrid);
        }

        if (!saveMeshMapJson(meshMapPath, MeshGridIO::instance().getMeshMapRef(), m_importedGrid, &err))
        {
            return false;
        }

        // 二进制完整网格缓存：下次打开工程优先读取，避免再次解析几十 MB 的文本 IIIN。
        if (!meshCacheIsFresh(binaryCachePath, snapshotPath))
            writeMeshGridCache(binaryCachePath, m_importedGrid);

        // 当前没有自定义筛选时，Mapper 中就是完整 mapped surface + 杆单元网格。
        // 直接把已经构造好的完整显示数据落盘，不在保存时重复遍历全部单元。
        const bool customFilter =
            PublicVariables::instance().get(kMeshDisplayFilterCustomKey).toBool();
        if (!customFilter)
        {
            if (!meshCacheIsFresh(surfaceCachePath, snapshotPath))
            {
                if (auto* mapper = vtkPolyDataMapper::SafeDownCast(m_previewSurfaceMapper))
                {
                    if (auto* surface = mapper->GetInput())
                        writeMeshSurfaceCache(surfaceCachePath, surface);
                }
            }
            if (!meshCacheIsFresh(lineCachePath, snapshotPath))
            {
                if (auto* mapper = vtkDataSetMapper::SafeDownCast(m_previewLineMapper))
                {
                    if (auto* lineGrid = vtkUnstructuredGrid::SafeDownCast(mapper->GetInput()))
                        writeMeshGridCache(lineCachePath, lineGrid);
                }
            }
        }
    }

    auto edgeRulesToJson = [this]()
    {
        QJsonArray arr;

        for (const auto& rule : m_edgeRules)
        {
            QJsonObject obj;
            obj["plan_uuid"] = rule.planUuid;
            obj["method_uuid"] = rule.methodUuid;
            obj["owner_task_kind"] = rule.ownerTaskKind;
            obj["owner_task_uuid"] = rule.ownerTaskUuid;
            obj["edge_ids"] = rule.edgeIds;
            obj["partition_edge_refs"] = rule.partitionEdgeRefs;
            obj["divisions"] = rule.divisions;
            obj["bias"] = rule.bias;
            obj["max_size"] = rule.maxSize;
            arr.append(obj);
        }

        return arr;
    };

    auto faceRulesToJson = [this]()
    {
        QJsonArray arr;

        for (const auto& rule : m_faceRules)
        {
            QJsonObject obj;
            obj["plan_uuid"] = rule.planUuid;
            obj["method_uuid"] = rule.methodUuid;
            obj["owner_task_kind"] = rule.ownerTaskKind;
            obj["owner_task_uuid"] = rule.ownerTaskUuid;
            obj["face_ids"] = rule.faceIds;
            obj["partition_face_refs"] = rule.partitionFaceRefs;
            obj["local_size_factor"] = rule.localSizeFactor;
            obj["curvature_refine"] = rule.curvatureRefine;
            obj["curvature_elements_per_2pi"] = rule.curvatureElementsPer2Pi;
            obj["minimum_size_mode"] = rule.minimumSizeMode;
            obj["manual_minimum_size"] = rule.manualMinimumSize;
            obj["max_size"] = rule.maxSize;
            arr.append(obj);
        }

        return arr;
    };

    auto volumeRulesToJson = [this]()
    {
        QJsonArray arr;

        for (const auto& rule : m_volumeRules)
        {
            QJsonObject obj;
            obj["plan_uuid"] = rule.planUuid;
            obj["method_uuid"] = rule.methodUuid;
            obj["owner_task_kind"] = rule.ownerTaskKind;
            obj["owner_task_uuid"] = rule.ownerTaskUuid;
            obj["volume_ids"] = rule.volumeIds;
            obj["local_size_factor"] = rule.localSizeFactor;
            obj["max_size"] = rule.maxSize;
            arr.append(obj);
        }

        return arr;
    };

    root["edge_rules"] = edgeRulesToJson();
    root["face_rules"] = faceRulesToJson();
    root["volume_rules"] = volumeRulesToJson();

    QJsonArray savedBarGroups;
    if (hasGrid)
    {
        vtkDataArray* groupIds = m_importedGrid->GetCellData()->GetArray("BAR_GROUP");
        vtkDataArray* elementIds = m_importedGrid->GetCellData()->GetArray("elem_id");
        auto* groupNames = vtkStringArray::SafeDownCast(
            m_importedGrid->GetCellData()->GetAbstractArray("BAR_GROUP_NAME"));
        auto* placementUuids = vtkStringArray::SafeDownCast(
            m_importedGrid->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
        const vtkIdType nBarScan = m_importedGrid->GetNumberOfCells();
        int barExportDim = 0;
        for (vtkIdType cid = 0; groupIds && cid < nBarScan; ++cid)
        {
            barExportDim = qMax(barExportDim, meshDisplayCellDimensionFast(m_importedGrid, cid));
            if (barExportDim >= 3)
                break;
        }
        QMap<int, QJsonObject> groups;
        QMap<int, QJsonArray> groupElements;
        QMap<int, QJsonArray> groupSnapshotElements;
        int snapshotRow = 0;
        for (vtkIdType cid = 0; groupIds && cid < nBarScan; ++cid)
        {
            const int dim = meshDisplayCellDimensionFast(m_importedGrid, cid);
            const bool exportedToSnapshot = (dim == barExportDim || dim == 1);
            if (exportedToSnapshot)
                ++snapshotRow;
            const int groupId = static_cast<int>(groupIds->GetTuple1(cid));
            if (groupId <= 0 || dim != 1)
                continue;
            QJsonObject group = groups.value(groupId);
            group[QStringLiteral("id")] = groupId;
            if (groupNames && cid < groupNames->GetNumberOfValues())
                group[QStringLiteral("name")] =
                    QString::fromStdString(groupNames->GetValue(cid));
            if (placementUuids && cid < placementUuids->GetNumberOfValues())
                group[QStringLiteral("placement_uuid")] =
                    QString::fromStdString(placementUuids->GetValue(cid));
            groups.insert(groupId, group);
            groupElements[groupId].append(
                elementIds ? static_cast<int>(elementIds->GetTuple1(cid))
                           : static_cast<int>(cid + 1));
            if (exportedToSnapshot)
                groupSnapshotElements[groupId].append(snapshotRow);
        }
        for (auto it = groups.constBegin(); it != groups.constEnd(); ++it)
        {
            QJsonObject group = it.value();
            group[QStringLiteral("element_ids")] = groupElements.value(it.key());
            group[QStringLiteral("snapshot_element_ids")] = groupSnapshotElements.value(it.key());
            savedBarGroups.append(group);
        }
    }
    root[QStringLiteral("bar_element_groups")] = savedBarGroups;

    QJsonArray nodeItems;

    std::function<QJsonObject(ProjectNode*)> saveNode = [&](ProjectNode* node) -> QJsonObject
    {
        QJsonObject obj;

        if (!node)
            return obj;

        obj["uuid"] = node->data(0, ProjectNode::RoleUuid).toString();
        obj["title"] = node->text(0);
        obj["module"] = node->data(0, ProjectNode::RoleModule).toString();
        obj["kind"] = node->data(0, ProjectNode::RoleKind).toString();
        if (BasePage* page = node->getPage())
        {
            const QJsonObject pageData = page->saveJson();
            if (!pageData.isEmpty())
                obj["page_data"] = pageData;
        }

        QJsonArray children;

        for (int i = 0; i < node->childCount(); ++i)
        {
            auto* child = dynamic_cast<ProjectNode*>(node->child(i));

            if (!child)
                continue;

            children.append(saveNode(child));
        }

        obj["children"] = children;
        return obj;
    };

    if (m_gridNode)
    {
        for (int i = 0; i < m_gridNode->childCount(); ++i)
        {
            auto* child = dynamic_cast<ProjectNode*>(m_gridNode->child(i));

            if (!child)
                continue;

            nodeItems.append(saveNode(child));
        }
    }

    root["nodes"] = nodeItems;

    QFile file(QDir(projectDir).filePath(PublicConstants::kMeshProjectFileName));

    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;

    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.close();

    return true;
}

bool MeshModuleController::loadProject()
{
    if (m_gridNode || m_hasGrid || m_importedGrid)
        closeProject();
    auto* projectManagerService = ServiceRegistry::instance().getService<ProjectManagerService>();

    delete m_importSettingsWidget;
    m_importSettingsWidget = new MeshImportSettingsWidget();
    connect(m_importSettingsWidget, &MeshImportSettingsWidget::importRequested, this,
            &MeshModuleController::onImportGridFileDialog);
    connect(m_importSettingsWidget, &MeshImportSettingsWidget::verticalAxisChanged, this,
            [this](int axis)
            {
                if (axis != 2 && axis != 3)
                    return;
                if (m_verticalAxis != axis)
                    markGridModifiedFromDatSource();
                m_verticalAxis = axis;
                MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
            });
    m_gridNode = new ProjectNode("网格", QUuid::createUuid().toString(), m_importSettingsWidget);
    m_gridNode->setData(0, ProjectNode::RoleModule, "Mesh");
    m_gridNode->setData(0, ProjectNode::RoleKind, "MeshRoot");
    projectManagerService->addTreeItem(m_gridNode);

    QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();

    if (projectDir.isEmpty())
        return false;

    QFile file(QDir(projectDir).filePath(PublicConstants::kMeshProjectFileName));

    if (!file.open(QIODevice::ReadOnly))
        return true;

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();

    const bool hasSavedVerticalAxis = root.contains("vertical_axis");
    m_verticalAxis = root.value("vertical_axis").toInt(2);
    if (m_verticalAxis != 2 && m_verticalAxis != 3)
        m_verticalAxis = 2;
    if (m_importSettingsWidget)
        m_importSettingsWidget->setVerticalAxis(m_verticalAxis);

    const bool hasGrid = root.value("has_grid").toBool(false);

    if (hasGrid)
    {
        const QString snapshotName =
            root.value("snapshot_file").toString(PublicConstants::kMeshSnapshotFileName);

        const QString meshMapName =
            root.value("mesh_map_file").toString(kMeshMapFileName);
        const QString binaryCacheName =
            root.value("binary_cache_file").toString(QString::fromUtf8(kMeshBinaryCacheFileName));
        const QString surfaceCacheName =
            root.value("surface_cache_file").toString(QString::fromUtf8(kMeshSurfaceCacheFileName));
        const QString lineCacheName =
            root.value("line_cache_file").toString(QString::fromUtf8(kMeshLineCacheFileName));
        const int displayCacheVersion = root.value("display_cache_version").toInt(0);

        QString snapshotPath = QDir(projectDir).filePath(snapshotName);
        QString meshMapPath = QDir(projectDir).filePath(meshMapName);
        const QString binaryCachePath = QDir(projectDir).filePath(binaryCacheName);
        const QString surfaceCachePath = QDir(projectDir).filePath(surfaceCacheName);
        const QString lineCachePath = QDir(projectDir).filePath(lineCacheName);
        if (!QFileInfo::exists(snapshotPath))
        {
            const QFileInfo currentSnapshot(
                QDir(projectDir).filePath(QString::fromUtf8(PublicConstants::kMeshSnapshotFileName)));
            const auto relocatedSnapshot = currentSnapshot.dir().filePath(QFileInfo(snapshotName).fileName());
            snapshotPath = QFileInfo::exists(relocatedSnapshot) ? relocatedSnapshot : currentSnapshot.filePath();
        }
        if (!QFileInfo::exists(meshMapPath))
        {
            meshMapPath = QDir(projectDir).filePath(
                QString::fromUtf8(PublicConstants::kMeshMapFileName));
        }

        QString err;
        const bool legacyVtk = QFileInfo(snapshotPath).suffix().compare(QStringLiteral("vtk"), Qt::CaseInsensitive) == 0;
        // 优先读取二进制 VTU，但它只是缓存，不能覆盖 IIIN 的权威拓扑。
        // 旧版本曾把部分可正常恢复的退化单元缓存为“异常/Polyhedron”；
        // 即使 MeshGridIO 的识别规则已经修好，只要继续命中旧 VTU，1099 号这类
        // A B C C D E F F 三棱柱仍会沿用错误分类。因此拓扑版本不匹配时
        // 强制从 IIIN 重建一次，并立即刷新二进制缓存。
        vtkSmartPointer<vtkUnstructuredGrid> grid;
        bool rebuiltTopologyCache = false;
        if (meshCacheIsFresh(binaryCachePath, snapshotPath))
        {
            auto cachedGrid = readMeshGridCache(binaryCachePath);
            if (cachedGrid && cachedGrid->GetNumberOfCells() > 0 &&
                (legacyVtk || meshGridHasCurrentIiinTopologySchema(cachedGrid) ||
                 !generatedMeshGeometryStamp(cachedGrid).isEmpty()))
            {
                grid = cachedGrid;
            }
            else if (cachedGrid && cachedGrid->GetNumberOfCells() > 0)
            {
                qInfo() << "[Mesh] topology cache schema is stale; rebuild from IIIN:"
                        << binaryCachePath;
                rebuiltTopologyCache = true;
            }
        }
        if (!grid || grid->GetNumberOfCells() <= 0)
        {
            grid = legacyVtk ? readVtkUnstructuredGrid(snapshotPath, &err)
                             : MeshGridIO::instance().loadIiinFile(snapshotPath, &err);
            if (grid && grid->GetNumberOfCells() > 0)
            {
                rebuiltTopologyCache = true;
            }
        }
        if (!grid || grid->GetNumberOfCells() <= 0)
        {
            QMessageBox::warning(nullptr,
                                 QStringLiteral("工程网格读取失败"),
                                 err.isEmpty()
                                     ? QStringLiteral("工程网格快照读取失败。")
                                     : err);
            return false;
        }

        m_importedGrid = grid;
        m_meshGeometryStamp = generatedMeshGeometryStamp(grid);
        const bool rodLayersNormalized = normalizeRodElementLayers(m_importedGrid);
        if (!hasSavedVerticalAxis)
            m_verticalAxis = MeshGridIO::verticalAxisOfGrid(m_importedGrid, m_verticalAxis);
        MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
        m_hasGrid = true;
        m_sourceFileName.clear();
        m_datSourceClean = false;
        if (m_importSettingsWidget)
        {
            m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
            m_importSettingsWidget->setSourceFileName(m_sourceFileName);
        }

        const QJsonArray savedBarGroups = root.value(QStringLiteral("bar_element_groups")).toArray();
        if (!savedBarGroups.isEmpty())
        {
            const vtkIdType cellCount = m_importedGrid->GetNumberOfCells();
            auto groupIds = vtkSmartPointer<vtkIntArray>::New();
            groupIds->SetName("BAR_GROUP");
            groupIds->SetNumberOfComponents(1);
            groupIds->SetNumberOfTuples(cellCount);
            groupIds->FillComponent(0, 0);
            auto groupNames = vtkSmartPointer<vtkStringArray>::New();
            groupNames->SetName("BAR_GROUP_NAME");
            groupNames->SetNumberOfValues(cellCount);
            auto* cachedPlacementUuids = vtkStringArray::SafeDownCast(
                m_importedGrid->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
            auto placementUuids = vtkSmartPointer<vtkStringArray>::New();
            placementUuids->SetName("BAR_PLACEMENT_UUID");
            placementUuids->SetNumberOfValues(cellCount);
            for (vtkIdType cid = 0; cid < cellCount; ++cid)
            {
                groupNames->SetValue(cid, std::string());
                placementUuids->SetValue(cid,
                    cachedPlacementUuids && cid < cachedPlacementUuids->GetNumberOfValues()
                        ? cachedPlacementUuids->GetValue(cid) : std::string());
            }

            QHash<int, QPair<int, QString>> groupByElementId;
            QHash<int, QString> placementByGroupId;
            for (const QJsonValue& value : savedBarGroups)
            {
                const QJsonObject group = value.toObject();
                const int groupId = group.value(QStringLiteral("id")).toInt();
                const QString name = group.value(QStringLiteral("name")).toString();
                placementByGroupId.insert(groupId,
                    group.value(QStringLiteral("placement_uuid")).toString());
                const QJsonArray elemArray =
                    (rebuiltTopologyCache && group.contains(QStringLiteral("snapshot_element_ids")))
                        ? group.value(QStringLiteral("snapshot_element_ids")).toArray()
                        : group.value(QStringLiteral("element_ids")).toArray();
                for (const QJsonValue& element : elemArray)
                    groupByElementId.insert(element.toInt(), qMakePair(groupId, name));
            }
            vtkDataArray* elementIds = m_importedGrid->GetCellData()->GetArray("elem_id");
            for (vtkIdType cid = 0; cid < cellCount; ++cid)
            {
                const int elementId = elementIds
                                          ? static_cast<int>(elementIds->GetTuple1(cid))
                                          : static_cast<int>(cid + 1);
                const auto it = groupByElementId.constFind(elementId);
                if (it == groupByElementId.constEnd())
                    continue;
                groupIds->SetValue(cid, it.value().first);
                groupNames->SetValue(cid, it.value().second.toStdString());
                const QString placementUuid = placementByGroupId.value(it.value().first);
                if (!placementUuid.isEmpty())
                    placementUuids->SetValue(cid, placementUuid.toStdString());
            }
            m_importedGrid->GetCellData()->AddArray(groupIds);
            m_importedGrid->GetCellData()->AddArray(groupNames);
            m_importedGrid->GetCellData()->AddArray(placementUuids);
        }

        normalizeGridAttributeTupleCounts(m_importedGrid);

        m_splitCacheSource = nullptr;
        m_splitCacheLine = nullptr;
        m_splitCacheNonLine = nullptr;

        /*
         * 新工程：
         * 有 mesh_map.json，则恢复 Physical 边界、node_id 边界映射等。
         *          * 旧工程：
         * 没有 mesh_map.json，不能失败。
         * 直接从 DAT 网格里的 MATYPE/LAYER 重建域分组即可。
         */
        if (QFileInfo::exists(meshMapPath))
        {
            if (!loadMeshMapJson(meshMapPath, m_importedGrid, &err))
            {
                syncPickMapGroupingFromGrid(m_importedGrid);
            }
            else
            {
                // 新版 mesh_map.json 不再保存 MATYPE/LAYER 的大 cellIds，
                // 这里统一从网格 CellData 重建材料/层级分组和 cellId 反查缓存。
                syncPickMapGroupingFromGrid(m_importedGrid);
            }
        }
        else
        {
            syncPickMapGroupingFromGrid(m_importedGrid);
        }

        // Write refreshed VTU cache AFTER restoring BAR_*, ORIG_MATYPE, src_part/GroupName
        // and SELECTION_GROUP so subsequent loads retain complete domain metadata.
        if (rebuiltTopologyCache || rodLayersNormalized)
            writeMeshGridCache(binaryCachePath, m_importedGrid);

        markGridSnapshotSaved(snapshotPath, m_importedGrid);

        // 显示缓存只在与当前 DAT 快照一致时使用。完整 surface 缓存命中后，
        // 首次显示可直接跳过 meshDisplayBuildMappedSurface() 的百万级共享面哈希构造，
        // 但显示内容与原逻辑保持一致（外表面 + MATYPE/LAYER 分界面）。
        m_loadedSurfaceDisplayCache = nullptr;
        m_loadedLineDisplayCache = nullptr;

        // 完整网格拓扑发生迁移时，旧 surface/line 显示缓存也是由旧拓扑生成的，
        // 不能继续命中，否则完整网格已经把 1099 识别成三棱柱，画面却仍可能来自
        // 上一版的异常 Polyhedron。直接删掉，让本次显示按新拓扑重建。
        if (rebuiltTopologyCache)
        {
            QFile::remove(surfaceCachePath);
            QFile::remove(lineCachePath);
        }

        // v1 性能补丁曾生成过“仅外表面”的 surface cache，不能继续复用。
        // 只有明确标记为当前完整 mapped-surface 版本的缓存才允许命中。
        if (!rebuiltTopologyCache && displayCacheVersion == kMeshDisplayCacheVersion &&
            meshCacheIsFresh(surfaceCachePath, snapshotPath))
        {
            m_loadedSurfaceDisplayCache = readMeshSurfaceCache(surfaceCachePath);
        }
        if (!rebuiltTopologyCache && displayCacheVersion == kMeshDisplayCacheVersion &&
            meshCacheIsFresh(lineCachePath, snapshotPath))
            m_loadedLineDisplayCache = readMeshGridCache(lineCachePath);
        // 工程网格恢复完成后自动适应一次视图。
        displayCurrentGrid(true);

        PickManager::instance().clearDomainSelection(QStringLiteral("MaterialManager"));
    }

    m_edgeRules.clear();

    for (const auto& v : root.value("edge_rules").toArray())
    {
        const QJsonObject obj = v.toObject();

        EdgeControlRule rule;
        rule.planUuid = obj.value("plan_uuid").toString();
        rule.methodUuid = obj.value("method_uuid").toString();
        rule.ownerTaskKind = obj.value("owner_task_kind").toString();
        rule.ownerTaskUuid = obj.value("owner_task_uuid").toString();
        rule.edgeIds = obj.value("edge_ids").toString();
        rule.partitionEdgeRefs = obj.value("partition_edge_refs").toString();
        rule.divisions = obj.value("divisions").toInt(10);
        rule.bias = obj.value("bias").toDouble(1.0);
        rule.maxSize = obj.value("max_size").toDouble(0.0);

        m_edgeRules.push_back(rule);
    }

    m_faceRules.clear();

    for (const auto& v : root.value("face_rules").toArray())
    {
        const QJsonObject obj = v.toObject();

        FaceControlRule rule;
        rule.planUuid = obj.value("plan_uuid").toString();
        rule.methodUuid = obj.value("method_uuid").toString();
        rule.ownerTaskKind = obj.value("owner_task_kind").toString();
        rule.ownerTaskUuid = obj.value("owner_task_uuid").toString();
        rule.faceIds = obj.value("face_ids").toString();
        rule.partitionFaceRefs = obj.value("partition_face_refs").toString();
        rule.localSizeFactor = obj.value("local_size_factor").toDouble(1.0);
        rule.curvatureRefine = obj.value("curvature_refine").toBool(true);
        rule.curvatureElementsPer2Pi = obj.value("curvature_elements_per_2pi").toInt(20);
        rule.minimumSizeMode = obj.value("minimum_size_mode").toInt(-1);
        rule.manualMinimumSize = obj.value("manual_minimum_size").toDouble(0.0);
        rule.maxSize = obj.value("max_size").toDouble(0.0);

        m_faceRules.push_back(rule);
    }

    m_volumeRules.clear();

    for (const auto& v : root.value("volume_rules").toArray())
    {
        const QJsonObject obj = v.toObject();

        VolumeControlRule rule;
        rule.planUuid = obj.value("plan_uuid").toString();
        rule.methodUuid = obj.value("method_uuid").toString();
        rule.ownerTaskKind = obj.value("owner_task_kind").toString();
        rule.ownerTaskUuid = obj.value("owner_task_uuid").toString();
        rule.volumeIds = obj.value("volume_ids").toString();
        rule.localSizeFactor = obj.value("local_size_factor").toDouble(1.0);
        rule.maxSize = obj.value("max_size").toDouble(0.0);

        m_volumeRules.push_back(rule);
    }

    auto createPageByKind = [this](const QString& kind) -> BasePage*
    {
        if (kind == "GlobalMeshing") {
            auto* page = new MeshGlobalMeshingWidget(); bindSmeshPage(page); return page;
        }

        if (kind == "SingleMeshing")
            return new MeshSingleMeshingWidget();
        if (kind == "SmeshVolumeSubmesh" || kind == "SmeshFaceSubmesh" || kind == "SmeshEdgeSubmesh") {
            auto* page=new MeshSmeshSubmeshWidget(kind=="SmeshVolumeSubmesh"?3:kind=="SmeshFaceSubmesh"?2:1);
            bindSmeshPage(page); return page;
        }
        if (kind == "SmeshSweep") {
            auto* page=new MeshSmeshSweepWidget();bindSmeshPage(page);return page;
        }
        if (kind == "SmeshPartition") {
            auto* page=new MeshSmeshPartitionWidget();bindSmeshPage(page);return page;
        }
        if (kind == "SmeshTet") {
            return new MeshSmeshTetWidget();
        }
        if (kind == "VolumeControl") {
            return new MeshVolumeControlWidget();
        }
        if (kind == "FaceControl") {
            return new MeshFaceControlWidget();
        }
        if (kind == "EdgeControl") {
            return new MeshEdgeControlWidget();
        }

        if (kind == "MeshGrouping")
            return new MeshGroupingWidget();

        if (kind == "BarElementPlacement")
            return createBarPlacementPage();

        if (kind == "MeshQualityCheck")
            return nullptr;

        if (kind == "MeshImportSettings")
            return nullptr;

        if (kind == "MeshEdit")
            return nullptr;

        return nullptr;
    };

    std::function<void(ProjectNode*, const QJsonObject&)> loadNode =
        [&](ProjectNode* parent, const QJsonObject& obj)
    {
        if (!parent)
            return;

        const QString kind = obj.value("kind").toString();

        // 兼容旧工程：工具面板不再作为模型树子节点挂载，仅恢复其筛选状态
        if (kind == QLatin1String("MeshEdit"))
        {
            ensureGridDisplayControlPanel();
            if (m_gridEditingWidget)
            {
                if (m_importedGrid && m_importedGrid->GetNumberOfCells() > 0)
                    m_gridEditingWidget->setEditableGrid(m_importedGrid, m_sourceFileName);
                m_gridEditingWidget->loadJson(obj.value("page_data").toObject());
            }
            return;
        }
        if (kind == QLatin1String("MeshQualityCheck"))
        {
            return;
        }

        BasePage* page = createPageByKind(kind);

        if (!page)
            return;

        const QString title = kind == "MeshEdit" ? QStringLiteral("显示控制")
                                                   : obj.value("title").toString(kind);
        const QString uuid = obj.value("uuid").toString(QUuid::createUuid().toString());

        auto* node = new ProjectNode(title, uuid, page);
        node->setData(0, ProjectNode::RoleModule, "Mesh");
        node->setData(0, ProjectNode::RoleKind, kind);
        node->setData(0, ProjectNode::RoleUuid, uuid);

        page->loadJson(obj.value("page_data").toObject());
        if(auto* sweep=dynamic_cast<MeshSmeshSweepWidget*>(page)) {
            sweep->setMeshPlanIdentity(uuid,title);
            sweep->setPartitionPlanIdentity(parent->getUuid());
        }
        if(auto* partition=dynamic_cast<MeshSmeshPartitionWidget*>(page))
            partition->setMeshPlanIdentity(parent->getUuid(),parent->text(0));
        if(auto* local=dynamic_cast<MeshSmeshSubmeshWidget*>(page)) {
            const QString oldDefault=local->settings().dimension==3?tr("体 SubMesh"):
                local->settings().dimension==2?tr("面 SubMesh"):tr("边 SubMesh");
            const QString oldTitle=obj.value("title").toString();
            if(oldTitle==oldDefault || oldTitle==kind || oldTitle.isEmpty()) {
                const QString prefix=local->settings().name;
                QSet<QString> names;
                for(auto* child:parent->getChildren())names.insert(child->text(0));
                int number=1;
                while(names.contains(prefix+QStringLiteral("-%1").arg(number)))++number;
                local->setDisplayName(prefix+QStringLiteral("-%1").arg(number));
                node->setText(0,local->settings().name);
            }
        } else if(auto* sweep=dynamic_cast<MeshSmeshSweepWidget*>(page)) {
            if(title==tr("扫掠剖分") || title==kind) {
                const QString prefix=sweep->settings().name;
                QSet<QString> names;
                for(auto* child:parent->getChildren())names.insert(child->text(0));
                int number=1;
                while(names.contains(prefix+QStringLiteral("-%1").arg(number)))++number;
                sweep->setDisplayName(prefix+QStringLiteral("-%1").arg(number));
                node->setText(0,sweep->settings().name);
            }
        } else if(kind=="GlobalMeshing" && title==tr("网格划分")) {
            node->setText(0,tr("整体剖分"));
        }

        parent->addChild(node);

        const QJsonArray children = obj.value("children").toArray();

        for (const auto& childVal : children)
        {
            loadNode(node, childVal.toObject());
        }
    };

    const QJsonArray nodes = root.value("nodes").toArray();

    for (const auto& n : nodes)
    {
        loadNode(m_gridNode, n.toObject());
    }

    // Retire the old size-control pages without losing their saved CAD sizes.
    // Valid legacy rules become editable SMESH settings and are removed from
    // the legacy lists, so the mesher never applies both representations.
    auto migrateSizeRule = [this](int dimension, const QString& text, double size)
    {
        if (!std::isfinite(size) || size <= 0.0)
            return false;
        QSet<int> selected;
        for (const QString& part : text.split(',', Qt::SkipEmptyParts))
        {
            const auto bounds = part.trimmed().split('-');
            bool firstOk = false, lastOk = true;
            const int first = bounds.value(0).trimmed().toInt(&firstOk);
            const int last = bounds.size() == 1 ? first : bounds.value(1).trimmed().toInt(&lastOk);
            if (bounds.size() > 2 || !firstOk || !lastOk || first <= 0 || last < first || last > 1000000)
                return false;
            for (int id = first; id <= last; ++id)
                selected.insert(id);
        }
        if (selected.isEmpty())
            return false;

        auto* parent = findDirectChildByKind(m_gridNode, "GlobalMeshing");
        if (!parent)
        {
            auto* gw = new MeshGlobalMeshingWidget();
            bindSmeshPage(gw);
            parent = new ProjectNode(tr("整体剖分"), QUuid::createUuid().toString(), gw);
            parent->setData(0, ProjectNode::RoleModule, "Mesh");
            parent->setData(0, ProjectNode::RoleKind, "GlobalMeshing");
            parent->setData(0, ProjectNode::RoleUuid, parent->getUuid());
            m_gridNode->addChild(parent);
        }
        QSet<QString> names;
        for (auto* child : parent->getChildren())
        {
            names.insert(child->text(0));
            if (auto* existing = dynamic_cast<MeshSmeshSubmeshWidget*>(child->getPage()))
            {
                const auto settings = existing->settings();
                const QSet<int> ids(settings.entityIds.cbegin(), settings.entityIds.cend());
                if (settings.dimension == dimension && ids == selected && settings.maxSize == size)
                    return true;
                // A second sibling with overlapping CAD ids is invalid in SMESH.
                // Keep that legacy restriction in its supported data format
                // rather than changing an existing task's parameters on load.
                if (settings.dimension == dimension && ids.intersects(selected))
                    return false;
            }
        }
        const QString prefix = dimension == 3 ? tr("体网格设置") : dimension == 2 ? tr("面网格设置") : tr("边网格设置");
        int number = 1;
        while (names.contains(prefix + QStringLiteral("-%1").arg(number))) ++number;
        QList<int> ordered = selected.values();
        std::sort(ordered.begin(), ordered.end());
        QJsonArray ids;
        for (int id : ordered) ids.append(id);
        auto* page = new MeshSmeshSubmeshWidget(dimension);
        const QString name = prefix + QStringLiteral("-%1").arg(number);
        page->loadJson({{"name", name}, {"entity_ids", ids}, {"max_size", size}});
        bindSmeshPage(page);
        auto* node = new ProjectNode(name, QUuid::createUuid().toString(), page);
        node->setData(0, ProjectNode::RoleModule, "Mesh");
        node->setData(0, ProjectNode::RoleKind,
                      dimension == 3 ? "SmeshVolumeSubmesh" : dimension == 2 ? "SmeshFaceSubmesh" : "SmeshEdgeSubmesh");
        node->setData(0, ProjectNode::RoleUuid, node->getUuid());
        parent->addChild(node);
        return true;
    };
    m_edgeRules.removeIf([&](const EdgeControlRule& rule) { return migrateSizeRule(1, rule.edgeIds, rule.maxSize); });
    m_faceRules.removeIf([&](const FaceControlRule& rule) { return migrateSizeRule(2, rule.faceIds, rule.maxSize); });
    m_volumeRules.removeIf([&](const VolumeControlRule& rule) { return migrateSizeRule(3, rule.volumeIds, rule.maxSize); });

    updateQualityCheckContext(false);

    // The dock survives project changes even when this project has no saved
    // MeshEdit tree node. closeProject() cleared it, so refresh its source here.
    if (m_gridEditingWidget)
    {
        if (m_hasGrid && m_importedGrid)
            m_gridEditingWidget->setEditableGrid(m_importedGrid, m_sourceFileName);
        else
            m_gridEditingWidget->clearGrid();
    }

    return true;
}

void MeshModuleController::closeProject()
{
    MeshSmeshWorkflowState::reset();
    m_lastNonConformingReport = {};
    if (m_qualityCheckWidget)
        m_qualityCheckWidget->clearNonConformingBreakdown();
    clearQualityHighlight();
    if (auto* qualityProcess = findChild<QProcess*>(QStringLiteral("gridQualityProcess"));
        qualityProcess && qualityProcess->state() != QProcess::NotRunning)
    {
        qualityProcess->setProperty("qualityStopRequested", true);
        qualityProcess->kill();
        qualityProcess->waitForFinished(3000);
    }

    ProjectNode* root = m_gridNode;
    m_gridNode = nullptr;
    if (root)
    {
        if (auto* parent = dynamic_cast<ProjectNode*>(root->parent()))
            parent->removeChild(root);
        else if (QTreeWidget* tree = root->treeWidget())
        {
            const int index = tree->indexOfTopLevelItem(root);
            if (index >= 0)
                tree->takeTopLevelItem(index);
        }

        std::function<void(ProjectNode*)> destroyNode = [&](ProjectNode* node)
        {
            if (!node)
                return;
            const auto children = node->getChildren();
            for (ProjectNode* child : children)
            {
                node->removeChild(child);
                destroyNode(child);
            }
            if (BasePage* page = node->getPage())
            {
                if (page == m_gridEditingWidget || page == m_qualityCheckWidget)
                {
                    node->setPage(nullptr);
                }
                else
                {
                    page->beforeUnload();
                    delete page;
                }
                node->setPage(nullptr);
            }
            delete node;
        };
        destroyNode(root);
    }

    m_importSettingsWidget = nullptr;
    if (m_gridEditingWidget)
    {
        m_gridEditingWidget->clearGrid();
    }
    m_barElementWidget = nullptr;
    if (m_qualityCheckWidget && !m_qualityCheckWidget->property("uiFrameDockWidget").isValid())
        m_qualityCheckWidget = nullptr;

    if (m_visualWidgetService)
    {
        const QStringList propIds = {
            QStringLiteral("mesh.imported.surface"),
            QStringLiteral("mesh.imported.line"),
            QStringLiteral("mesh.global.surf"),
            QStringLiteral("mesh.global.wire"),
            QStringLiteral("mesh.face.control.highlight"),
            QStringLiteral("mesh.edge.control.highlight"),
            QStringLiteral("mesh.volume.control.highlight"),
            QStringLiteral("mesh.grouping.range.preview")};
        for (const QString& propId : propIds)
            m_visualWidgetService->removeProp(propId, false);
    }

    s_savedSnapshots.clear();
    m_importedGrid = nullptr;
    m_hasGrid = false;
    m_sourceFileName.clear();
    m_datSourceClean = false;
    m_meshGeometryStamp.clear();
    m_verticalAxis = 2;
    m_previewSurfaceMapper = nullptr;
    m_previewSurfaceActor = nullptr;
    m_previewSurfaceGrid = nullptr;
    m_previewLineMapper = nullptr;
    m_previewLineActor = nullptr;
    m_previewLineGrid = nullptr;
    m_previewMapper = nullptr;
    m_previewActor = nullptr;
    m_previewGrid = nullptr;
    m_splitCacheSource = nullptr;
    m_splitCacheLine = nullptr;
    m_splitCacheNonLine = nullptr;
    m_loadedSurfaceDisplayCache = nullptr;
    m_loadedLineDisplayCache = nullptr;
    m_edgeRules.clear();
    m_faceRules.clear();
    m_volumeRules.clear();

    MeshGridIO::instance().setMeshMap(MshPickMap{});
    PickManager::instance().resetProjectState();
    MeshWorkingPaths::cleanup();

    auto& variables = PublicVariables::instance();
    const QStringList meshKeys = variables.keysForOwner(QStringLiteral("mesh"));
    for (const QString& key : meshKeys)
        variables.remove(key, QStringLiteral("mesh"));

    if (m_visualWidgetService)
        m_visualWidgetService->render();
}

QVector<MeshTagSet> MeshModuleController::domainTagSets() const
{
    QVector<MeshTagSet> out;
    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();
    for (auto it = map.tagSets.constBegin(); it != map.tagSets.constEnd(); ++it)
    {
        const MeshTagSet& set = it.value();
        if (set.key.dim == map.meshDim && !set.cellIds.isEmpty())
            out.push_back(set);
    }

    std::sort(out.begin(), out.end(), [](const MeshTagSet& a, const MeshTagSet& b)
              {
                  if (a.key.category != b.key.category)
                      return a.key.category < b.key.category;
                  return a.key.id < b.key.id;
              });
    return out;
}

QString MeshModuleController::materialGroupCategory() const
{
    return MeshGridIO::instance().getMeshMapRef().materialGroupCategory.trimmed();
}

QString MeshModuleController::excavationGroupCategory() const
{
    return MeshGridIO::instance().getMeshMapRef().excavationGroupCategory.trimmed();
}

QVector<MeshTagSet> MeshModuleController::boundaryTagSets(int dimFilter) const
{
    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();

    QHash<MeshTagKey, MeshTagSet> sets;

           // 主入口：tagSets。这里是 UI 和业务层唯一应该依赖的边界模型。
    for (auto it = map.tagSets.constBegin(); it != map.tagSets.constEnd(); ++it)
    {
        MeshTagSet set = it.value();
        const bool isPhysical =
            set.key.category.compare(QStringLiteral("Physical"), Qt::CaseInsensitive) == 0;
        const bool isSmeshBoundary =
            set.key.category.compare(QStringLiteral("SmeshBoundary"),
                                     Qt::CaseInsensitive) == 0;
        if (!isPhysical && !isSmeshBoundary)
            continue;
        if (set.key.dim < 0 || set.key.dim >= map.meshDim)
            continue;
        if (dimFilter >= 0 && set.key.dim != dimFilter)
            continue;

        if (set.pointIds.isEmpty() && set.edgeKeys.isEmpty() && set.faceKeys.isEmpty())
            continue;

        normalizeMeshTagSet(set);
        sets.insert(set.key, set);
    }

           // 不再从任何旧映射兜底；Controller 对外只返回 tagSets。
    return sortedMeshTagSets(sets);
}

QVector<MeshIdType> MeshModuleController::cellIdsOfTag(const MeshTagKey& key) const
{
    if (!key.isValid())
        return {};

    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();
    if (key.category == QLatin1String(kOriginalMatypeCategory) &&
        m_importedGrid && !m_importedGrid->GetCellData()->GetArray(kOriginalMatypeCategory))
        return cellIdsOfTag({QStringLiteral("MATYPE"), key.dim, key.id});
    auto it = map.tagSets.constFind(key);
    if (it != map.tagSets.constEnd())
    {
        QVector<MeshIdType> ids = it.value().cellIds;
        if (!std::is_sorted(ids.begin(), ids.end()))
        {
            std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        }
        else if (std::adjacent_find(ids.begin(), ids.end()) != ids.end())
        {
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        }
        return ids;
    }
    return {};
}

QVector<MeshIdType> MeshModuleController::pointIdsOfTag(const MeshTagKey& key) const
{
    if (!key.isValid())
        return {};

    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();
    auto it = map.tagSets.constFind(key);
    if (it != map.tagSets.constEnd())
    {
        QVector<MeshIdType> ids = it.value().pointIds;
        if (!std::is_sorted(ids.begin(), ids.end()))
        {
            std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        }
        else if (std::adjacent_find(ids.begin(), ids.end()) != ids.end())
        {
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        }
        return ids;
    }

    return {};
}

QString MeshModuleController::displayTextOfTag(const MeshTagKey& key) const
{
    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();

    if (map.tagSets.contains(key))
    {
        if (key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0)
        {
            const QString rawName = map.tagSets.value(key).name.trimmed();
            return rawName.isEmpty() ? QStringLiteral("网格组 %1").arg(key.id) : rawName;
        }
        const QString category = key.category == QLatin1String(kOriginalMatypeCategory)
            ? QStringLiteral("MATYPE") : key.category;
        const QString displayName = map.groupDisplayNames.value(
            QStringLiteral("%1/%2/%3").arg(category).arg(key.dim).arg(key.id));
        if (!displayName.isEmpty())
            return displayName;
        const QString name = normalizePhysicalUiName(key.dim, key.id, map.tagSets.value(key).name);
        if (key.category == QStringLiteral("Physical") ||
            key.category.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0 ||
            key.category.compare(QStringLiteral("SmeshBoundary"),
                                 Qt::CaseInsensitive) == 0)
            return name;
        return QStringLiteral("%1：%2").arg(key.category, name);
    }

    if (key.category == QStringLiteral("Physical"))
        return normalizePhysicalUiName(key.dim, key.id, map.physIdToName.value(key.id));

    return QStringLiteral("%1=%2").arg(key.category).arg(key.id);
}


QSet<int> MeshModuleController::getAvailableMatypes() const
{
    QSet<int> ret;
    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();

    for (auto it = map.tagSets.constBegin(); it != map.tagSets.constEnd(); ++it)
    {
        const MeshTagSet& set = it.value();

               // 材料编号来自 MATYPE，既可能在实体/面单元，也可能在杆单元。
               // 这里不能只返回 map.meshDim 的最高维域，否则 lineGrid 独有的 MATYPE 无法出现在材料下拉框中。
        if (set.cellIds.isEmpty())
            continue;

        if (set.key.category.compare("MATYPE", Qt::CaseInsensitive) != 0)
            continue;

        if (set.key.id < FIRST_COMPUTABLE_MATYPE)
            continue;

        ret.insert(set.key.id);
    }

           // 兼容拆分后的 lineGrid：如果 tagSets 旧数据还没同步，也从 lineGrid 的 CellData/MATYPE 里补充。
    auto appendMatypesFromGrid = [&ret](vtkUnstructuredGrid* grid)
    {
        auto* arr = grid && grid->GetCellData()
        ? vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("MATYPE"))
        : nullptr;
        if (!grid || !arr)
            return;

        const vtkIdType n = std::min(grid->GetNumberOfCells(), arr->GetNumberOfTuples());
        for (vtkIdType cid = 0; cid < n; ++cid)
        {
            const int id = arr->GetValue(cid);
            if (id >= FIRST_COMPUTABLE_MATYPE)
                ret.insert(id);
        }
    };

    appendMatypesFromGrid(m_previewSurfaceGrid);
    appendMatypesFromGrid(m_previewLineGrid);

    return ret;
}

QVector<DomainKey> MeshModuleController::availableDomains(const QString& category) const
{
    QVector<DomainKey> out;
    const auto sets = domainTagSets();
    for (const MeshTagSet& set : sets)
    {
        if (!category.trimmed().isEmpty() &&
            set.key.category.compare(category, Qt::CaseInsensitive) != 0)
            continue;
        out.push_back(DomainKey{set.key.category, set.key.dim, set.key.id});
    }
    return out;
}

QSet<MeshIdType> MeshModuleController::domainCells(const DomainKey& key) const
{
    QSet<MeshIdType> out;
    if (!meshDomainKeyIsValid(key))
        return out;

    const MeshTagKey tagKey{key.category, key.dim, key.id};
    for (MeshIdType cid : cellIdsOfTag(tagKey))
        out.insert(cid);
    return out;
}

QString MeshModuleController::domainDisplayText(const DomainKey& key) const
{
    if (!meshDomainKeyIsValid(key))
        return QString();
    return displayTextOfTag(MeshTagKey{key.category, key.dim, key.id});
}

void MeshModuleController::highlightDomainMatypes(const QSet<int>& matypes, int selectedMatype,
                                                  int previewMatype, int preDeleteMatype)
{
    Q_UNUSED(selectedMatype);

    if (!m_visualWidgetService)
        return;

    QList<vtkMapper*> targetMappers;
    if (m_previewSurfaceMapper)
        targetMappers.push_back(m_previewSurfaceMapper);
    if (m_previewLineMapper)
        targetMappers.push_back(m_previewLineMapper);
    if (targetMappers.isEmpty() && m_previewMapper)
        targetMappers.push_back(m_previewMapper);
    if (targetMappers.isEmpty())
        return;

    const bool hasSelection =
        !matypes.isEmpty() || previewMatype >= 0 || preDeleteMatype >= 0;

    if (!hasSelection)
    {
        // 清除材料临时高亮后，恢复全局显示控制的颜色状态。
        meshDisplayApplyGlobalState(m_importedGrid,
                                    m_previewSurfaceActor,
                                    m_previewSurfaceMapper,
                                    m_previewLineActor,
                                    m_previewLineMapper);
        PickManager::instance().updateStructure();
        m_visualWidgetService->render();
        return;
    }

    QSet<int> allMatypes = getAvailableMatypes();
    if (previewMatype >= 0)
        allMatypes.insert(previewMatype);
    if (preDeleteMatype >= 0)
        allMatypes.insert(preDeleteMatype);
    allMatypes.unite(matypes);

    int maxMatype = -1;
    for (int v : allMatypes)
        maxMatype = qMax(maxMatype, v);
    if (maxMatype < 0)
        return;

    auto lut = vtkSmartPointer<vtkLookupTable>::New();
    lut->SetNumberOfTableValues(maxMatype + 1);
    lut->SetTableRange(0.0, maxMatype);
    lut->Build();

    for (int i = 0; i <= maxMatype; ++i)
        lut->SetTableValue(i, 0.75, 0.75, 0.75, 1.0);

    for (int matype : matypes)
    {
        if (matype >= 0 && matype <= maxMatype)
            lut->SetTableValue(matype, 0.25, 0.75, 0.25, 1.0);
    }
    if (previewMatype >= 0 && previewMatype <= maxMatype)
        lut->SetTableValue(previewMatype, 0.2, 0.4, 0.9, 1.0);
    if (preDeleteMatype >= 0 && preDeleteMatype <= maxMatype)
        lut->SetTableValue(preDeleteMatype, 0.9, 0.55, 0.2, 1.0);

    for (auto* mapper : targetMappers)
    {
        if (!mapper)
            continue;
        mapper->SetScalarModeToUseCellFieldData();
        mapper->SelectColorArray("MATYPE");
        mapper->SetLookupTable(lut);
        mapper->UseLookupTableScalarRangeOn();
        mapper->ScalarVisibilityOn();
    }

    m_visualWidgetService->render();
}

void MeshModuleController::initAction()
{
    auto& em = EventManager::instance();

    auto reg = [&](const char* actionId, std::function<void()> fn)
    {
        em.registerHandler(actionId,
                           [this, fn](const QVariantMap&)
                           {
                               fn();
                           });
    };

           // --- IO ---
    reg(PublicConstants::kActionPreprocessImportGrid,
        [this]
        {
            onImportGrid();
        });
    reg(PublicConstants::kActionPreprocessExportGrid,
        [this]
        {
            onExportGrid();
        });

           // --- Meshing ---
    reg(PublicConstants::kActionPreprocessMeshGlobal,
        [this]
        {
            onMeshGlobal();
        });
    reg(PublicConstants::kActionPreprocessMeshSingle,
        [this]
        {
            onMeshSingle();
        });
    reg(PublicConstants::kActionPreprocessMeshLocalFace,
        [this] { onMeshLocalFace(); });
    reg(PublicConstants::kActionPreprocessMeshLocalEdge,
        [this] { onMeshLocalEdge(); });
    reg(PublicConstants::kActionPreprocessMeshMapped,
        [this]
        {
            onMeshMapped();
        });
    reg(PublicConstants::kActionPreprocessMeshSweep,
        [this]
        {
            onMeshSweep();
        });
    reg(PublicConstants::kActionPreprocessMeshPartition,[this]() { addSmeshPartition(); });
    reg(PublicConstants::kActionPreprocessMeshRegion,[this]() { addSmeshTet(); });
    reg(PublicConstants::kActionPreprocessMeshGenerate,[this]() { generateCurrentMeshConfiguration(); });
    reg(PublicConstants::kActionPreprocessCtrlVolume,[this]() { addMeshVolumeControl(); });
    reg(PublicConstants::kActionPreprocessCtrlSurface,[this]() { addMeshFaceControl(); });
    reg(PublicConstants::kActionPreprocessCtrlEdge,[this]() { addMeshEdgeControl(); });

    reg(PublicConstants::kActionPreprocessMeshEdit,
        [this]
        {
            onMeshEdit();
        });
    reg(PublicConstants::kActionPreprocessMeshDisplayPanel,
        [this]
        {
            // 后处理等场景只需要打开筛选面板，不切换模型树当前节点，
            // 避免把网格 Actor 重新显示到当前结果上。
            showGridDisplayControlPanel();
        });
    reg(PublicConstants::kActionPreprocessBarElements,
        [this]
        {
            onBarElements();
        });
    reg(PublicConstants::kActionPreprocessOpenBarElements,
        [this]
        {
            openBarElements();
        });
    reg(PublicConstants::kActionPreprocessMeshGrouping,
        [this]
        {
            onMeshGrouping();
        });

    reg(PublicConstants::kActionPreprocessQualityStd,
        [this]
        {
            onQualityStd();
        });
}

// -------------------- handlers --------------------
void MeshModuleController::onImportGrid()
{
    openImportSettingsPage(true);
    QTimer::singleShot(0, this, &MeshModuleController::onImportGridFileDialog);
}

void MeshModuleController::onImportGridFileDialog()
{
    QString fileName;
    QFileDialog dialog(nullptr, QString("选择网格文件"));
    dialog.setNameFilter(
        QString("网格文件 (*.nas *.nss *.inp *.flac3d *.f3grid *.DAT *.vtk)"));
    dialog.setFilter(QDir::Files);
    if (dialog.exec() == QDialog::Accepted)
    {
        fileName = dialog.selectedFiles().first();
    }
    if (fileName.isEmpty())
        return;

    importGridFile(fileName);
}

void MeshModuleController::importGridFile(const QString& fileName)
{
    if (fileName.isEmpty())
        return;

    QFileInfo fi(fileName);
    const QString ext = fi.suffix().toLower();

    // Snapshot custom Selection groups before importing a replacement mesh so
    // their metadata & reference bounds survive and are safely marked stale
    // (consistent with importGeneratedSmeshGrid()).
    QVector<MeshTagSet> preservedSelections;
    if (m_hasGrid && m_importedGrid)
    {
        const MshPickMap& prevMap = MeshGridIO::instance().getMeshMapRef();
        for (auto it = prevMap.tagSets.constBegin(); it != prevMap.tagSets.constEnd(); ++it)
        {
            const MeshTagSet& prevSet = it.value();
            if (prevSet.key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) != 0)
                continue;
            MeshTagSet staleSet = prevSet;
            staleSet.cellIds.clear();
            staleSet.pointIds.clear();
            staleSet.edgeKeys.clear();
            staleSet.faceKeys.clear();
            staleSet.stale = true;
            preservedSelections.push_back(staleSet);
        }
    }

    QString err;
    vtkSmartPointer<vtkUnstructuredGrid> grid;

    if (ext == "nas" || ext == "nss")
    {
        grid = MeshGridIO::instance().importNastran(fileName, &err);
    }
    else if (ext == "flac3d" || ext == "f3grid")
    {
        grid = MeshGridIO::instance().importFlac3D(fileName, &err);
    }
    else if (ext == "inp")
    {
        grid = MeshGridIO::instance().importInp(fileName, &err);
    }
    else if (ext == "dat")
    {
        grid = MeshGridIO::instance().loadIiinFile(fileName, &err);
    }
    else if (ext == "vtk")
    {
        grid = readVtkUnstructuredGrid(fileName, &err);
    }
    else
    {
        QMessageBox::warning(nullptr, QString("不支持的格式"),
                             QString("当前只支持 .nas / .nss / .inp / .flac3d / .f3grid / .dat / .vtk"));
        return;
    }

    if (!grid || grid->GetNumberOfCells() == 0)
    {
        QMessageBox::warning(nullptr, QString("导入失败"),
                             err.isEmpty() ? QString("网格导入失败") : err);
        return;
    }

    m_importedGrid = grid;
    normalizeRodElementLayers(m_importedGrid);
    m_hasGrid = true;
    m_sourceFileName = fileName;
    m_datSourceClean = (ext == "dat");
    m_meshGeometryStamp.clear();
    m_importedGrid->GetFieldData()->RemoveArray("SmeshGeometryStamp");

    if (ext == "vtk")
    {
        // VTK has no independent IIIN construction-group semantics. Its
        // src_part (when present) is the source domain; without it, create a
        // single REGION from top-dimensional cells during synchronization.
        // MATYPE/LAYER remain solver attributes, not a second UI grouping.
        MshPickMap vtkPickMap;
        vtkPickMap.materialGroupCategory = QStringLiteral("REGION");
        vtkPickMap.excavationGroupCategory = QStringLiteral("REGION");
        MeshGridIO::instance().setMeshMap(vtkPickMap);
    }

    if (ext == "dat")
    {
        m_verticalAxis = MeshGridIO::verticalAxisOfGrid(m_importedGrid, m_verticalAxis);
    }
    else
    {
        const int defaultFallback =
            (ext == "flac3d" || ext == "f3grid" || ext == "inp" || ext == "nas" || ext == "nss")
                ? 3
                : 2;
        QString detectReason;
        m_verticalAxis =
            MeshGridIO::detectVerticalAxis(m_importedGrid, defaultFallback, &detectReason);
        MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
        if (auto* out = ServiceRegistry::instance().getService<OutputService>())
        {
            out->outputLog(QStringLiteral("[网格] 已自动识别全局竖向轴：%1（%2）；如需修改可在“网格导入”中调整。")
                               .arg(m_verticalAxis == 3 ? QStringLiteral("Z 轴")
                                                        : QStringLiteral("Y 轴"),
                                    detectReason));
        }
    }

    if (m_importSettingsWidget)
    {
        m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
        m_importSettingsWidget->setSourceFileName(m_sourceFileName);
    }

    {
        vtkSmartPointer<vtkUnstructuredGrid> tmpLine;
        vtkSmartPointer<vtkUnstructuredGrid> tmpNonLine;
        splitGridByDim(m_importedGrid, tmpLine, tmpNonLine);
    }

    if (ext == "dat")
    {
        const QString projectDir =
            PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
        if (!projectDir.trimmed().isEmpty())
        {
            QDir inputDir(SolverFilePaths::projectInputDirectory(projectDir));
            if (!QDir().mkpath(inputDir.absolutePath()))
            {
                QMessageBox::warning(nullptr, QString("DAT 备份失败"),
                                     QString("无法创建计算输入目录，未能保存网格计算数据。"));
            }
            else
            {
                const QString targetIiin = inputDir.filePath(QStringLiteral("IIIN.DAT"));
                if (QFile::exists(targetIiin) && !QFile::remove(targetIiin))
                {
                    QMessageBox::warning(nullptr, QString("DAT 备份失败"),
                                         QString("无法覆盖已有网格计算数据。"));
                }
                else if (!QFile::copy(fileName, targetIiin))
                {
                    QMessageBox::warning(nullptr, QString("DAT 备份失败"),
                                         QString("导入后保存网格计算数据失败。"));
                }
            }
        }
    }

    syncPickMapGroupingFromGrid(m_importedGrid);
    if (!preservedSelections.isEmpty())
    {
        MshPickMap& updatedMap = MeshGridIO::instance().getMeshMapMutable();
        const int targetDim = qMax(2, updatedMap.meshDim);
        for (MeshTagSet staleSet : preservedSelections)
        {
            staleSet.key.dim = targetDim;
            updatedMap.tagSets.insert(staleSet.key, staleSet);
        }
        MeshGridIO::instance().finalizeMeshMapChange(false);
    }

    m_splitCacheSource = nullptr;
    m_splitCacheLine = nullptr;
    m_splitCacheNonLine = nullptr;

    // Multiple source regions should be visible even when they share MATYPE.
    meshDisplayPreferSourceColors(m_importedGrid);
    displayCurrentGrid(true);
    openGridDisplayControlPage();
    updateQualityCheckContext(true);

    PickManager::instance().resetProjectState();
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
}

bool MeshModuleController::importGeneratedSmeshMesh(const QString& vtkPath, QString* errMsg)
{
    auto grid = readVtkUnstructuredGrid(vtkPath, errMsg);
    return grid && importGeneratedSmeshGrid(std::move(grid), vtkPath, errMsg);
}

bool MeshModuleController::importGeneratedSmeshGrid(vtkSmartPointer<vtkUnstructuredGrid> grid,
                                                     const QString& vtkPath, QString* errMsg,
                                                     const QString& geometryStamp)
{
    if (!grid || grid->GetNumberOfCells() == 0)
    {
        if (errMsg)
            *errMsg = QStringLiteral("生成的网格数据为空。");
        return false;
    }

    QString detectReason;
    m_verticalAxis = MeshGridIO::detectVerticalAxis(grid, 2, &detectReason);
    MeshGridIO::setVerticalAxis(grid, m_verticalAxis);
    if (m_importSettingsWidget)
        m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
    m_importedGrid = std::move(grid);
    m_hasGrid = true;
    m_sourceFileName = vtkPath;
    m_datSourceClean = false;
    m_meshGeometryStamp = geometryStamp;
    m_importedGrid->GetFieldData()->RemoveArray("SmeshGeometryStamp");
    if (!geometryStamp.isEmpty()) {
        auto stamp = vtkSmartPointer<vtkStringArray>::New();
        stamp->SetName("SmeshGeometryStamp");
        stamp->InsertNextValue(geometryStamp.toStdString());
        m_importedGrid->GetFieldData()->AddArray(stamp);
    }

    // Snapshot custom Selection groups before resetting the map so remeshing
    // preserves their identity, metadata, and spatial reference bounds while
    // safely marking them stale until the user re-selects members.
    QVector<MeshTagSet> preservedSelections;
    {
        const MshPickMap& prevMap = MeshGridIO::instance().getMeshMapRef();
        for (auto it = prevMap.tagSets.constBegin(); it != prevMap.tagSets.constEnd(); ++it)
        {
            const MeshTagSet& prevSet = it.value();
            if (prevSet.key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) != 0)
                continue;
            MeshTagSet staleSet = prevSet;
            staleSet.cellIds.clear();
            staleSet.pointIds.clear();
            staleSet.edgeKeys.clear();
            staleSet.faceKeys.clear();
            staleSet.stale = true;
            preservedSelections.push_back(staleSet);
        }
    }

    // A generated SMESH VTK is a new mesh, not a reload of the previous
    // previous imported mesh. Keeping the old map here left stale Physical ids,
    // boundary points and cell ids behind, so UI combo boxes targeted data
    // from the preceding mesh.
    MshPickMap smeshPickMap;
    smeshPickMap.materialGroupCategory = QStringLiteral("REGION");
    smeshPickMap.excavationGroupCategory = QStringLiteral("REGION");
    MeshGridIO::instance().setMeshMap(smeshPickMap);
    {
        vtkSmartPointer<vtkUnstructuredGrid> tmpLine;
        vtkSmartPointer<vtkUnstructuredGrid> tmpNonLine;
        splitGridByDim(m_importedGrid, tmpLine, tmpNonLine);
    }

    syncPickMapGroupingFromGrid(m_importedGrid);
    if (!preservedSelections.isEmpty())
    {
        MshPickMap& updatedMap = MeshGridIO::instance().getMeshMapMutable();
        const int targetDim = qMax(2, updatedMap.meshDim);
        for (MeshTagSet staleSet : preservedSelections)
        {
            staleSet.key.dim = targetDim;
            updatedMap.tagSets.insert(staleSet.key, staleSet);
        }
        MeshGridIO::instance().finalizeMeshMapChange(false);
    }
    meshDisplayPreferSourceColors(m_importedGrid);
    displayCurrentGrid(true);
    openGridDisplayControlPage();
    updateQualityCheckContext(true);
    PickManager::instance().resetProjectState();
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    return true;
}

bool MeshModuleController::hasMeshGrid() const
{
    return m_hasGrid && m_importedGrid && m_importedGrid->GetNumberOfCells() > 0;
}

bool MeshModuleController::mergeGeneratedSmeshGrid(vtkSmartPointer<vtkUnstructuredGrid> subGrid,
                                                   const QString& vtkPath,
                                                   const QSet<int>& replacedSolidIds,
                                                   const QString& geometryStamp,
                                                   QString* errMsg)
{
    if (!subGrid || subGrid->GetNumberOfCells() == 0) {
        if (errMsg) *errMsg = QStringLiteral("生成的域网格数据为空。");
        return false;
    }
    auto* incomingRegions = subGrid->GetCellData()->GetArray("src_part");
    QSet<int> actualSolidIds;
    if (incomingRegions && incomingRegions->GetNumberOfTuples() == subGrid->GetNumberOfCells()) {
        for (vtkIdType i = 0; i < incomingRegions->GetNumberOfTuples(); ++i)
            actualSolidIds.insert(static_cast<int>(incomingRegions->GetTuple1(i)));
    }
    if (actualSolidIds != replacedSolidIds || actualSolidIds.isEmpty()) {
        if (errMsg) *errMsg = tr("生成的网格与目标域不一致，原网格已保留。");
        return false;
    }
    if (!m_hasGrid || !m_importedGrid || m_importedGrid->GetNumberOfCells() == 0)
        return importGeneratedSmeshGrid(std::move(subGrid), vtkPath, errMsg, geometryStamp);

    if (geometryStamp.isEmpty() || m_meshGeometryStamp != geometryStamp ||
        !m_importedGrid->GetCellData()->GetArray("src_part")) {
        if (errMsg) *errMsg = tr("无法确认现有网格与当前几何的域对应关系，原网格已保留。请先重新生成整体网格。");
        return false;
    }
    auto merged = SmeshGridMerger::mergeBySrcPart(m_importedGrid, subGrid, replacedSolidIds, errMsg);
    if (!merged || (!vtkPath.isEmpty() && !SmeshMeshGenerator::writeVtk(merged, vtkPath, errMsg)))
        return false;
    return importGeneratedSmeshGrid(std::move(merged), vtkPath, errMsg, geometryStamp);
}
MshPickMap MeshModuleController::mshPickMapSolid()
{
    // 仅保留兼容旧页面的出口；不再在这里生成/修正边界规则。
    // 规则统一在 MeshGridIO::normalizePhysicalTagSets() 中完成。
    return MeshGridIO::instance().getMeshMap();
}

const MshPickMap* MeshModuleController::mshPickMapSolidPtr() const
{
    return &MeshGridIO::instance().getMeshMapRef();
}

QString MeshModuleController::matypePhysicalName(int matype, int dim) const
{
    if (matype <= 0)
    {
        return QString();
    }
    return MeshGridIO::instance().getMeshMapRef().physicalName(matype, dim);
}

void MeshModuleController::setMshPickMapSolid(const MshPickMap& pickMap)
{
    // 统一入口交给 MeshGridIO::setMeshMap() 规整，Controller 不再维护第二套边界规则。
    MeshGridIO::instance().setMeshMap(pickMap);
}

void MeshModuleController::onExportGrid()
{
    if (!m_hasGrid || !m_importedGrid || m_importedGrid->GetNumberOfCells() == 0)
    {
        QMessageBox::warning(nullptr, QString("无可导出的网格"), QString("请先生成或导入网格后再导出。"));
        return;
    }

    QString defaultBasePath = QStringLiteral("mesh");
    if (!m_sourceFileName.isEmpty())
    {
        const QFileInfo sourceInfo(m_sourceFileName);
        const QString normalizedPath = sourceInfo.absoluteFilePath();
        const bool isTemporarySource =
            normalizedPath.contains(QStringLiteral("/tempGrid/"), Qt::CaseInsensitive) ||
            normalizedPath.contains(QStringLiteral("\\tempGrid\\"), Qt::CaseInsensitive) ||
            normalizedPath.contains(QStringLiteral("job-"), Qt::CaseInsensitive);
        if (!isTemporarySource && !sourceInfo.completeBaseName().isEmpty())
            defaultBasePath = sourceInfo.dir().filePath(sourceInfo.completeBaseName());
    }

    QString selectedFilter;
    const QString fileName = QFileDialog::getSaveFileName(
        nullptr,
        QStringLiteral("导出网格"),
        defaultBasePath,
        MeshExporter::fileDialogFilters(),
        &selectedFilter);
    if (fileName.isEmpty())
        return;

    QString resolvedPath;
    MeshExportFormat resolvedFormat = MeshExportFormat::Auto;
    QString err;
    if (!MeshExporter::resolveSavePathAndFormat(
            fileName, selectedFilter, resolvedPath, resolvedFormat, &err))
    {
        QMessageBox::warning(nullptr, QStringLiteral("导出失败"),
                             err.isEmpty() ? QStringLiteral("无法确定网格导出格式。") : err);
        return;
    }

    if (!MeshExporter::exportMesh(
            resolvedPath,
            resolvedFormat,
            m_importedGrid,
            &MeshGridIO::instance().getMeshMapRef(),
            m_verticalAxis,
            &err))
    {
        QMessageBox::warning(nullptr, QStringLiteral("导出失败"),
                             err.isEmpty() ? QStringLiteral("网格导出失败。") : err);
        return;
    }

    if (auto* out = ServiceRegistry::instance().getService<OutputService>())
    {
        out->outputLog(
            QStringLiteral("网格已导出至：%1（%2）")
                .arg(resolvedPath, MeshExporter::formatDisplayName(resolvedFormat)));
    }
}

void MeshModuleController::onMeshGlobal()
{
    if(!m_gridNode)return;
    if (auto* existed = findDirectChildByKind(m_gridNode, "GlobalMeshing"))
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(existed);
        return;
    }
    MeshGlobalMeshingWidget* w = new MeshGlobalMeshingWidget();
    bindSmeshPage(w);
    auto* node = new ProjectNode("整体剖分", QUuid::createUuid().toString(), (BasePage*)w);
    node->setData(0, ProjectNode::RoleModule, "Mesh");
    node->setData(0, ProjectNode::RoleKind, "GlobalMeshing");
    node->setData(0, ProjectNode::RoleUuid, node->getUuid());
    m_gridNode->addChild(node);
    m_gridNode->setExpanded(true);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void MeshModuleController::onMeshSingle() { openLocalMeshSettings(3); }
void MeshModuleController::onMeshLocalFace() { openLocalMeshSettings(2); }
void MeshModuleController::onMeshLocalEdge() { openLocalMeshSettings(1); }

void MeshModuleController::openLocalMeshSettings(int dimension)
{
    if(!m_gridNode)return;
    auto* global=findDirectChildByKind(m_gridNode,"GlobalMeshing");
    if(!global){onMeshGlobal();global=findDirectChildByKind(m_gridNode,"GlobalMeshing");}
    auto* page=global?dynamic_cast<MeshGlobalMeshingWidget*>(global->getPage()):nullptr;
    if(!page)return;
    if(dimension==3 && page->meshingDimension()!=3) {
        QMessageBox::warning(nullptr,tr("体网格设置"),tr("当前为二维表面网格，请在整体剖分中选择三维体网格。"));
        return;
    }
    addSmeshSubmesh(dimension,global->getUuid());
}

void MeshModuleController::onMeshMapped()
{
    // auto* w = new MeshMappedMeshingWidget();
    auto w = std::make_unique<QWidget>();
}

void MeshModuleController::onMeshSweep() { addSmeshSweep(); }

void MeshModuleController::ensureQualityCheckPanel()
{
    if (!m_qualityCheckWidget)
    {
        m_qualityCheckWidget = new MeshQualityCheckWidget();
        m_qualityCheckWidget->setProperty("projectTreeDockPanel", true);
        m_qualityCheckWidget->setProperty("visualControlPanel", true);
        m_qualityCheckWidget->setProperty("preserveSceneOnActivation", true);
        connect(m_qualityCheckWidget, &MeshQualityCheckWidget::checkRequested,
                this, &MeshModuleController::runQualityCheck);
        connect(m_qualityCheckWidget, &MeshQualityCheckWidget::stopRequested,
                this, &MeshModuleController::stopQualityCheck);
        connect(m_qualityCheckWidget, &MeshQualityCheckWidget::clearHighlightRequested,
                this, &MeshModuleController::clearQualityHighlight);
        connect(m_qualityCheckWidget, &MeshQualityCheckWidget::nonConformingCategorySelected,
                this, &MeshModuleController::applyNonConformingCategoryHighlight);
        connect(m_qualityCheckWidget, &MeshQualityCheckWidget::locateNonConformingCategoryRequested,
                this, &MeshModuleController::locateNonConformingCategory);
    }

    if (m_qualityCheckWidget->property("uiFrameDockWidget").isValid())
        return;

    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
    {
        uiFrame->addWidget(m_qualityCheckWidget, QStringLiteral("质量检查"));
        uiFrame->setWidgetVisible(m_qualityCheckWidget, false);
    }
}

void MeshModuleController::onQualityStd()
{
    if (!m_gridNode)
    {
        QMessageBox::warning(nullptr, "网格质量检查", "请先新建或打开工程。");
        return;
    }

    ensureQualityCheckPanel();
    updateQualityCheckContext(true);
    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
    {
        uiFrame->setWidgetVisible(m_qualityCheckWidget, true);
    }
    else if (m_qualityCheckWidget)
    {
        m_qualityCheckWidget->show();
        m_qualityCheckWidget->raise();
    }
}

int MeshModuleController::suggestedQualityObjectType() const
{
    const int gridObject = MeshGridIO::objectTypeOfGrid(m_importedGrid, 0);
    bool hasCave = false;
    bool hasDam = false;
    bool hasSlope = false;
    if (m_gridNode && m_gridNode->treeWidget())
    {
        QTreeWidgetItemIterator iterator(m_gridNode->treeWidget());
        while (*iterator)
        {
            auto* node = dynamic_cast<ProjectNode*>(*iterator);
            if (node && node->data(0, ProjectNode::RoleModule).toString()
                            == QStringLiteral("Solver"))
            {
                const QString kind = node->data(0, ProjectNode::RoleKind).toString();
                hasCave = hasCave || kind == QStringLiteral("CaveExcavationAnalysis");
                hasDam = hasDam || kind == QStringLiteral("DamAnalysis");
                hasSlope = hasSlope || kind == QStringLiteral("SlopeStabilityAnalysis");
            }
            ++iterator;
        }
    }

    const int detectedCount = static_cast<int>(hasCave) + static_cast<int>(hasDam)
                              + static_cast<int>(hasSlope);
    if (detectedCount == 1)
        return hasCave ? 6 : hasDam ? 8 : 7;
    if (gridObject == 6 || gridObject == 7 || gridObject == 8)
        return gridObject;
    return 6;
}

void MeshModuleController::updateQualityCheckContext(bool useSuggestedObject)
{
    if (!m_qualityCheckWidget || !m_importedGrid
        || m_importedGrid->GetNumberOfCells() <= 0)
        return;

    double rawBounds[6] = {};
    m_importedGrid->GetBounds(rawBounds);
    std::array<double, 6> bounds = {};
    std::copy(std::begin(rawBounds), std::end(rawBounds), bounds.begin());

    int dimension = 2;
    const vtkIdType cellCount = m_importedGrid->GetNumberOfCells();
    const vtkIdType sampleCount = qMin<vtkIdType>(cellCount, 512);
    for (vtkIdType i = 0; i < sampleCount; ++i)
    {
        if (auto* cell = m_importedGrid->GetCell(i))
            dimension = qMax(dimension, cell->GetCellDimension());
        if (dimension >= 3)
            break;
    }
    dimension = qBound(2, dimension, 3);

    QVector<double> positiveSpans;
    for (int axis = 0; axis < 3; ++axis)
    {
        const double span = rawBounds[axis * 2 + 1] - rawBounds[axis * 2];
        if (span > 0.0)
            positiveSpans.push_back(span);
    }
    std::sort(positiveSpans.begin(), positiveSpans.end(), std::greater<double>());
    double measure = 1.0;
    const int usedDimensions = qMin(dimension, positiveSpans.size());
    for (int i = 0; i < usedDimensions; ++i)
        measure *= positiveSpans.at(i);
    const double characteristicLength =
        usedDimensions > 0
            ? std::pow(measure / qMax<vtkIdType>(1, cellCount), 1.0 / usedDimensions)
            : 1.0;

    m_qualityCheckWidget->setMeshContext(suggestedQualityObjectType(), m_verticalAxis,
                                         cellCount, dimension, bounds,
                                         characteristicLength, useSuggestedObject);
}

void MeshModuleController::stopQualityCheck()
{
    auto* process = findChild<QProcess*>(QStringLiteral("gridQualityProcess"));
    if (!process || process->state() == QProcess::NotRunning)
        return;

    process->setProperty("qualityStopRequested", true);
    if (m_qualityCheckWidget)
        m_qualityCheckWidget->setStatus(QStringLiteral("正在停止检查。"));
    if (auto* output = ServiceRegistry::instance().getService<OutputService>())
        output->outputLog(QStringLiteral("正在停止网格质量检查"));
    process->kill();
}

namespace
{

QColor nonConformingSwatchColor(const QString& key)
{
    if (key == QStringLiteral("bad_volume"))
        return QColor(168, 31, 235);
    if (key == QStringLiteral("multi_owner"))
        return QColor(224, 16, 26);
    if (key == QStringLiteral("interior_gap"))
        return QColor(235, 41, 122);
    if (key == QStringLiteral("quad_tri_warped"))
        return QColor(255, 92, 20);
    if (key == QStringLiteral("quad_tri_partial"))
        return QColor(255, 140, 31);
    if (key == QStringLiteral("quad_tri_planar"))
        return QColor(245, 199, 46);
    return QColor();
}

HighlightStyle nonConformingHighlightStyle(const QString& key)
{
    HighlightStyle style;
    const QColor c = nonConformingSwatchColor(key);
    style.r = c.isValid() ? c.redF() : 1.0;
    style.g = c.isValid() ? c.greenF() : 0.24;
    style.b = c.isValid() ? c.blueF() : 0.10;
    style.opacity = (key == QStringLiteral("quad_tri_planar")) ? 0.78 : 0.92;
    style.edgeVisible = true;
    if (key == QStringLiteral("quad_tri_planar"))
    {
        style.edgeR = 0.55;
        style.edgeG = 0.36;
        style.edgeB = 0.02;
        style.lineWidth = 1.8;
    }
    else
    {
        style.edgeR = 1.0;
        style.edgeG = 0.95;
        style.edgeB = 0.20;
        style.lineWidth = 2.4;
    }
    style.polygonOffsetFactor = -3.0;
    style.polygonOffsetUnits = -6.0;
    return style;
}

QString severityTextForDefect(MeshTopologyAudit::DefectSeverity sev)
{
    switch (sev)
    {
    case MeshTopologyAudit::DefectSeverity::Severe:
        return QStringLiteral("严重");
    case MeshTopologyAudit::DefectSeverity::Moderate:
        return QStringLiteral("中");
    case MeshTopologyAudit::DefectSeverity::Mild:
        return QStringLiteral("轻");
    case MeshTopologyAudit::DefectSeverity::None:
    default:
        return QStringLiteral("正常");
    }
}

} // namespace

void MeshModuleController::clearQualityHighlight()
{
    HighlightOverlay::instance().clearChannel(QStringLiteral("mesh.quality.bad"), true);
    if (m_qualityCheckWidget)
        m_qualityCheckWidget->setHasHighlight(false);
}

void MeshModuleController::applyNonConformingCategoryHighlight(const QString& categoryKey)
{
    HighlightOverlay::instance().clearChannel(QStringLiteral("mesh.quality.bad"), false);

    bool anyShown = false;
    for (const auto& cat : m_lastNonConformingReport.categories)
    {
        if (!cat.highlightPolyData || cat.faceCount <= 0)
            continue;
        if (!categoryKey.isEmpty() && cat.key != categoryKey)
            continue;

        HighlightOverlay::instance().setPolyData(
            QStringLiteral("mesh.quality.bad"),
            QStringLiteral("nc.") + cat.key,
            QStringLiteral("网格"),
            cat.label,
            cat.highlightPolyData,
            nonConformingHighlightStyle(cat.key),
            false);
        anyShown = true;
    }

    if (m_visualWidgetService)
        m_visualWidgetService->render();
    if (m_qualityCheckWidget)
        m_qualityCheckWidget->setHasHighlight(anyShown);
}

void MeshModuleController::locateNonConformingCategory(const QString& categoryKey)
{
    applyNonConformingCategoryHighlight(categoryKey);

    double bounds[6] = {
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()
    };
    bool hasBounds = false;
    for (const auto& cat : m_lastNonConformingReport.categories)
    {
        if (!cat.hasBounds || cat.faceCount <= 0)
            continue;
        if (!categoryKey.isEmpty() && cat.key != categoryKey)
            continue;
        bounds[0] = std::min(bounds[0], cat.bounds[0]);
        bounds[1] = std::max(bounds[1], cat.bounds[1]);
        bounds[2] = std::min(bounds[2], cat.bounds[2]);
        bounds[3] = std::max(bounds[3], cat.bounds[3]);
        bounds[4] = std::min(bounds[4], cat.bounds[4]);
        bounds[5] = std::max(bounds[5], cat.bounds[5]);
        hasBounds = true;
    }

    if (hasBounds && m_visualWidgetService)
        m_visualWidgetService->focusBounds(bounds, 1.8, true);
}

void MeshModuleController::runQualityCheck()
{
    if (!m_hasGrid || !m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0)
    {
        QMessageBox::warning(nullptr, "网格质量检查", "当前没有可检查的网格，请先导入或生成网格。");
        return;
    }

    if (auto* runningProcess = findChild<QProcess*>(QStringLiteral("gridQualityProcess"));
        runningProcess && runningProcess->state() != QProcess::NotRunning)
    {
        QMessageBox::information(nullptr, "网格质量检查", "网格质量检查正在进行，请等待本次检查完成。");
        return;
    }

    if (!m_qualityCheckWidget)
        return;
    updateQualityCheckContext(false);
    const MeshQualityCheckOptions options = m_qualityCheckWidget->options();

    if (options.checkCase == MeshQualityCheckWidget::kNonConformingCheckCase)
    {
        const auto outputLog = [](const QString& message) {
            const QString text = message.trimmed();
            if (text.isEmpty())
                return;
            if (auto* output = ServiceRegistry::instance().getService<OutputService>())
                output->outputLog(text);
        };

        QElapsedTimer timer;
        timer.start();
        const MeshTopologyAudit::NonConformingReport report =
            MeshTopologyAudit::analyzeNonConformingFaces(m_importedGrid);
        const qint64 elapsedMs = timer.elapsed();
        m_lastNonConformingReport = report;

        if (report.totalSolidCells <= 0)
        {
            clearQualityHighlight();
            m_qualityCheckWidget->clearNonConformingBreakdown();
            const QString msg = QStringLiteral("当前网格不包含三维实体单元，无需执行三维内部不共形面检查。");
            m_qualityCheckWidget->setStatus(msg);
            outputLog(QStringLiteral("[网格质量] ") + msg);
            return;
        }

        // Build overview text + detailed table rows (even when clean, show all 6 checks as 正常).
        QStringList overviewParts;
        overviewParts << QStringLiteral("已检查 %1 个实体单元（%2 ms）")
                             .arg(report.totalSolidCells)
                             .arg(elapsedMs);
        if (report.degenerateHex7Count > 0)
            overviewParts << QStringLiteral("7 节点退化六面体 %1 个").arg(report.degenerateHex7Count);
        if (report.excavationInterfaceFaceCount > 0)
            overviewParts << QStringLiteral("跨开挖交界面 %1 面").arg(report.excavationInterfaceFaceCount);
        else if (report.excavationInvolvedFaceCount > 0)
            overviewParts << QStringLiteral("涉及开挖区 %1 面").arg(report.excavationInvolvedFaceCount);
        const QString overviewText = overviewParts.join(QStringLiteral(" ｜ "));

        QVector<MeshNonConformingDisplayItem> displayItems;
        if (report.hasAnyIssue())
        {
            const int badVolTotal = report.negativeVolumeCellCount +
                                    report.zeroVolumeCellCount +
                                    report.sliverCellCount;
            const int severeTypes =
                (badVolTotal > 0 ? 1 : 0) + (report.multiOwnerFaceCount > 0 ? 1 : 0);

            MeshNonConformingDisplayItem allItem;
            allItem.key = QString();
            allItem.label = QStringLiteral("全部异常（按等级分色）");
            allItem.severityLevel = (severeTypes > 0)
                                        ? 3
                                        : ((report.interiorGapFaceCount > 0 ||
                                            report.quadTriWarpedFaceCount > 0 ||
                                            report.partialQuadTriFaceCount > 0)
                                               ? 2
                                               : 1);
            allItem.severityText = QStringLiteral("汇总");
            allItem.countSummary =
                QStringLiteral("%1 面 / %2 单元")
                    .arg(report.totalNonConformingFaces + report.multiOwnerFaceCount)
                    .arg(report.affectedCellIds.size());
            allItem.detailText =
                QStringLiteral("点击下方任意类别可单独高亮该类缺陷；双击行或点击“定位选中”可直接飞至对应区域。建议优先排查标为“严重”的项。");
            allItem.hasItems = true;
            displayItems.push_back(allItem);
        }

        for (const auto& cat : report.categories)
        {
            MeshNonConformingDisplayItem item;
            item.key = cat.key;
            item.label = cat.label;
            item.severityLevel = static_cast<int>(cat.severity);
            item.severityText = severityTextForDefect(cat.severity);
            item.countSummary = cat.countSummary;
            item.detailText = cat.detailText;
            item.swatchColor = nonConformingSwatchColor(cat.key);
            item.hasItems = (cat.faceCount > 0);
            displayItems.push_back(item);
        }

        m_qualityCheckWidget->setNonConformingBreakdown(overviewText, displayItems);

        if (!report.hasAnyIssue())
        {
            clearQualityHighlight();
            const QString summary =
                QStringLiteral("未发现内部不共形面、重叠共面或负/零体积单元（已检查 %1 个实体单元，耗时 %2 ms）。")
                    .arg(report.totalSolidCells)
                    .arg(elapsedMs);
            m_qualityCheckWidget->setStatus(summary);
            outputLog(QStringLiteral("[网格质量] 内部不共形面检查通过：%1").arg(summary));
            return;
        }

        applyNonConformingCategoryHighlight(QString());

        QVector<QPair<int, int>> matCounts;
        matCounts.reserve(report.faceCountByMatype.size());
        for (auto it = report.faceCountByMatype.constBegin();
             it != report.faceCountByMatype.constEnd(); ++it)
            matCounts.push_back(qMakePair(it.value(), it.key()));
        std::sort(matCounts.begin(), matCounts.end(),
                  [](const QPair<int, int>& a, const QPair<int, int>& b) {
                      return a.first != b.first ? a.first > b.first : a.second < b.second;
                  });
        QStringList matParts;
        const int maxListed = qMin(matCounts.size(), 6);
        for (int i = 0; i < maxListed; ++i)
        {
            matParts.push_back(
                QStringLiteral("MATYPE=%1(%2面)").arg(matCounts[i].second).arg(matCounts[i].first));
        }

        const int badVolTotal = report.negativeVolumeCellCount +
                                report.zeroVolumeCellCount +
                                report.sliverCellCount;
        QString statusText =
            QStringLiteral("发现 %1 个不共形面")
                .arg(report.totalNonConformingFaces);
        if (report.multiOwnerFaceCount > 0)
            statusText += QStringLiteral("、%1 个重叠共面").arg(report.multiOwnerFaceCount);
        if (badVolTotal > 0)
            statusText += QStringLiteral("、%1 个畸形/负体积单元").arg(badVolTotal);
        statusText += QStringLiteral("（共涉及 %1 个单元），已按严重度分色高亮。")
                          .arg(report.affectedCellIds.size());
        m_qualityCheckWidget->setStatus(statusText, true);

        QStringList logLines;
        logLines << QStringLiteral("[网格质量] 内部不共形面与拓扑检查完成（已检查 %1 个实体单元，耗时 %2 ms）：")
                        .arg(report.totalSolidCells)
                        .arg(elapsedMs);
        logLines << QStringLiteral("  · [严重] 负/零体积及极扁单元：%1 个（负体积 %2、零体积 %3、极扁 %4）")
                        .arg(badVolTotal)
                        .arg(report.negativeVolumeCellCount)
                        .arg(report.zeroVolumeCellCount)
                        .arg(report.sliverCellCount);
        logLines << QStringLiteral("  · [严重] 3 单元以上空间重叠共面：%1 面%2")
                        .arg(report.multiOwnerFaceCount)
                        .arg(report.multiOwnerExcavOverlapCount > 0
                                 ? QStringLiteral("（其中 %1 面同时叠压开挖体与围岩）")
                                       .arg(report.multiOwnerExcavOverlapCount)
                                 : QString());
        logLines << QStringLiteral("  · [中] 内部错位缝 / 空腔面：%1 处（%2 面）")
                        .arg(report.interiorGapComponentCount)
                        .arg(report.interiorGapFaceCount);
        logLines << QStringLiteral("  · [中] 1 四边形对 2 三角形（严重翘曲/折叠）：%1 组（%2 面，含 %3 组折叠；全部 1四对2三 二面角中位 %4° / 最大 %5°）")
                        .arg(report.quadTriWarpedPairCount)
                        .arg(report.quadTriWarpedFaceCount)
                        .arg(report.quadTriFoldedPairCount)
                        .arg(report.quadTriMedianDihedralDeg, 0, 'f', 1)
                        .arg(report.quadTriMaxDihedralDeg, 0, 'f', 1);
        logLines << QStringLiteral("  · [中] 1 四边形对 1 三角形（半匹配错位）：%1 组（%2 面）")
                        .arg(report.partialQuadTriPairCount)
                        .arg(report.partialQuadTriFaceCount);
        logLines << QStringLiteral("  · [轻] 1 四边形对 2 三角形（平整/弱不协调，二面角 ≤ 30°）：%1 组（%2 面）")
                        .arg(report.quadTriPlanarPairCount)
                        .arg(report.quadTriPlanarFaceCount);
        if (report.degenerateHex7Count > 0)
        {
            logLines << QStringLiteral("  · 附加拓扑：7 节点退化六面体 %1 个")
                            .arg(report.degenerateHex7Count);
        }
        if (report.excavationInvolvedFaceCount > 0 || report.excavationInterfaceFaceCount > 0)
        {
            logLines << QStringLiteral("  · 开挖区影响：涉及开挖单元 %1 面，其中跨开挖交界面 %2 面")
                            .arg(report.excavationInvolvedFaceCount)
                            .arg(report.excavationInterfaceFaceCount);
        }
        if (report.degenerateFacesDropped > 0)
        {
            logLines << QStringLiteral("  · 已跳过零面积退化面：%1 个")
                            .arg(report.degenerateFacesDropped);
        }
        if (!matParts.isEmpty())
            logLines << QStringLiteral("  · 主要分布域：%1").arg(matParts.join(QStringLiteral("、")));
        outputLog(logLines.join(QLatin1Char('\n')));
        return;
    }

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();

    if (projectDir.isEmpty())
    {
        QMessageBox::warning(nullptr, "网格质量检查", "当前未找到工程目录，无法执行网格质量检查。");
        return;
    }

    QStringList unsupportedJacobianTypes;
    if (options.checkCase == 0 || options.checkCase == 15)
    {
        static const QSet<int> supportedTypes = {
            1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 21,
            29, 31, 32, 33, 34, 35, 38};
        QSet<int> unsupported;
        if (auto* array = m_importedGrid->GetCellData()->GetArray("KETYPE"))
        {
            for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i)
            {
                const int type = static_cast<int>(std::llround(array->GetComponent(i, 0)));
                if (!supportedTypes.contains(type))
                    unsupported.insert(type);
            }
        }
        QList<int> ordered = unsupported.values();
        std::sort(ordered.begin(), ordered.end());
        for (int type : ordered)
            unsupportedJacobianTypes.push_back(QString::number(type));
    }

    const QString iiidirPath = QStringLiteral("D:/IIIDIR.DAT");

    const QString projectDirNative =
        QDir::toNativeSeparators(QDir(projectDir).absolutePath());

    const QString inputDir = QDir::toNativeSeparators(
        QDir(projectDir).absoluteFilePath(QStringLiteral("工程数据/网格质量检查")));

    if (!QDir().mkpath(inputDir))
    {
        QMessageBox::warning(nullptr, "网格质量检查",
                             QString("无法创建网格质量检查数据目录：\n%1").arg(inputDir));
        return;
    }

    const QString iiinPath = QDir(inputDir).filePath(QStringLiteral("IIIN.DAT"));
    QString exportError;
    MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
    if (!MeshGridIO::instance().exportIiinFile(
            iiinPath, m_importedGrid, &exportError, m_verticalAxis))
    {
        QMessageBox::warning(
            nullptr, "网格质量检查",
            exportError.isEmpty() ? QStringLiteral("无法准备当前网格的质量检查数据。")
                                  : exportError);
        return;
    }

    const QStringList staleOutputFiles = {
        QStringLiteral("III110.DAT"), QStringLiteral("KEARRAY.DAT"),
        QStringLiteral("MABAR.DAT"), QStringLiteral("MAROCK.DAT")};
    for (const QString& fileName : staleOutputFiles)
        QFile::remove(QDir(inputDir).filePath(fileName));

    const QString calculationInputDir = SolverFilePaths::projectInputDirectory(projectDir);
    const QString sourceMaterialFile =
        QDir(calculationInputDir).filePath(QStringLiteral("IMAT.DAT"));
    const QString qualityMaterialFile =
        QDir(inputDir).filePath(QStringLiteral("IMAT.DAT"));
    if (QFileInfo::exists(sourceMaterialFile))
        copyFileOverwrite(sourceMaterialFile, qualityMaterialFile);
    else
        QFile::remove(qualityMaterialFile);

    const QString gridQualityDir =
            QDir(QCoreApplication::applicationDirPath()).filePath("grid_quality");

    if (!QDir(gridQualityDir).exists())
    {
        QMessageBox::warning(nullptr, "网格质量检查",
                             QString("未找到网格质量检查程序目录:\n%1").arg(gridQualityDir));
        return;
    }

    const QString exePath =
        QDir::toNativeSeparators(
            QDir(gridQualityDir).filePath("A02_CKJACOBI.exe"));

    if (!QFileInfo::exists(exePath))
    {
        QMessageBox::warning(nullptr, "网格质量检查",
                             QString("未找到可执行文件:\n%1").arg(exePath));
        return;
    }

    const auto ensureTrailingSlash = [](QString path) -> QString
    {
        path = QDir::toNativeSeparators(path);
        if (!path.endsWith("\\") && !path.endsWith("/"))
        {
            path += "\\";
        }
        return path;
    };

    const auto writeIiidir = [iiidirPath, inputDir, ensureTrailingSlash](const QString& rootDir,
                                                                         int objectType) -> bool
    {
        const QString rootDirWithSlash = ensureTrailingSlash(rootDir);
        const QString inputDirWithSlash = ensureTrailingSlash(inputDir);

        const QString content =
            QString("'%1'\n"
                    "'1'\n"
                    "'9.81 0.0 1'\n"
                    "'D:\\NASGEWIN64\\'\n"
                    "        0  IDEVICE\n"
                    "           0  ILOG_GZKZR\n"
                    "       0  ILOG_SOLVE\n"
                    "'%2'\n"
                    "%3   \n")
                .arg(rootDirWithSlash, inputDirWithSlash)
                .arg(qBound(0, objectType, 8), 12);

        QFile file(iiidirPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        {
            return false;
        }

        file.write(content.toLocal8Bit());
        file.close();
        return true;
    };

    const auto writeMesgItask = [](const QString& dirPath) -> bool
    {
        const QString mesgItaskPath =
            QDir(dirPath).filePath(QStringLiteral("MESG_ITASK.DAT"));

        QFile file(mesgItaskPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        {
            return false;
        }

        file.write("2\n");
        file.close();

        return true;
    };
    QByteArray originalIiidir;
    bool hadOriginalIiidir = false;
    {
        QFile originalFile(iiidirPath);
        if (originalFile.open(QIODevice::ReadOnly))
        {
            originalIiidir = originalFile.readAll();
            hadOriginalIiidir = true;
        }
    }

    // 检查程序通过 D:/IIIDIR.DAT 找到当前工程的独立检查数据。
    if (!writeIiidir(inputDir, options.expectedObject))
    {
        QMessageBox::warning(nullptr, "网格质量检查",
                             QString("无法写入 %1").arg(iiidirPath));
        return;
    }

    // A02_CKJACOBI 从 IIIDIR.DAT 指定的数据目录读取任务号，而不是从程序目录读取。
    if (!writeMesgItask(inputDir))
    {
        if (hadOriginalIiidir)
        {
            QFile restoreFile(iiidirPath);
            if (restoreFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
                restoreFile.write(originalIiidir);
        }
        else
        {
            writeIiidir(projectDirNative, options.expectedObject);
        }

        QMessageBox::warning(nullptr, "网格质量检查",
                             QString("无法准备网格质量检查任务配置：\n%1")
                                 .arg(QDir(inputDir).filePath("MESG_ITASK.DAT")));
        return;
    }

    auto* process = new QProcess(this);
    process->setObjectName(QStringLiteral("gridQualityProcess"));
    process->setProgram(exePath);
    process->setWorkingDirectory(gridQualityDir);
    process->setProcessChannelMode(QProcess::MergedChannels);

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("FORT_BUFFERED"), QStringLiteral("FALSE"));
    process->setProcessEnvironment(environment);

#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments* args)
        {
            args->flags |= CREATE_NO_WINDOW;
        });
#endif

    auto runtime = std::make_shared<GridQualityRuntime>();
    runtime->options = options;
    auto badElementIds = std::make_shared<QSet<qint64>>();

    const auto outputLog = [](const QString& message) {
        const QString text = message.trimmed();
        if (text.isEmpty())
            return;
        if (auto* output = ServiceRegistry::instance().getService<OutputService>())
            output->outputLog(text);
    };

    const auto restoreIiidir = [runtime, iiidirPath, originalIiidir, hadOriginalIiidir,
                                writeIiidir, projectDirNative, options]() {
        if (runtime->iiidirRestored)
            return;
        runtime->iiidirRestored = true;

        if (hadOriginalIiidir)
        {
            QFile restoreFile(iiidirPath);
            if (restoreFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
                restoreFile.write(originalIiidir);
            return;
        }
        writeIiidir(projectDirNative, options.expectedObject);
    };

    const auto sendAnswer = [process, outputLog](const QString& answer, const QString& description) {
        if (process->state() == QProcess::NotRunning)
            return;
        if (!description.trimmed().isEmpty())
            outputLog(QStringLiteral("检查参数：%1").arg(description));
        process->write((answer + QLatin1Char('\n')).toLocal8Bit());
    };

    const auto processPrompts = [runtime, sendAnswer, process](const QString& line) {
        static const QRegularExpression stepPattern(
            QStringLiteral("ISTEP\\s*==\\s*(\\d+)"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression internalErrorPattern(
            QStringLiteral("ERROR\\s+\\d+\\s+IN|ERROR\\s+IN|UN-EXPECTED|FORRTL|SEVERE"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression elementTypePattern(
            QStringLiteral("KETYPE\\s*=\\s*(\\d+)"),
            QRegularExpression::CaseInsensitiveOption);

        const auto stepMatch = stepPattern.match(line);
        if (stepMatch.hasMatch())
            runtime->highestStep = qMax(runtime->highestStep,
                                        stepMatch.captured(1).toInt());
        if (internalErrorPattern.match(line).hasMatch())
            runtime->reportedError = true;
        const auto elementTypeMatch = elementTypePattern.match(line);
        if (elementTypeMatch.hasMatch())
            runtime->unsupportedElementType = elementTypeMatch.captured(1).toInt();

        const auto sendOnce = [runtime, &line, &sendAnswer](const QString& key,
                                                            const QString& prompt,
                                                            const QString& answer,
                                                            const QString& description) {
            if (runtime->answeredPrompts.contains(key) || !line.contains(prompt))
                return;
            runtime->answeredPrompts.insert(key);
            sendAnswer(answer, description);
        };

        sendOnce(QStringLiteral("object"), QStringLiteral("需要改变网格文件中的研究对象类型吗"),
                 runtime->options.repairObject ? QStringLiteral("1") : QStringLiteral("0"),
                 runtime->options.repairObject ? QStringLiteral("修正研究对象")
                                                : QStringLiteral("不修改研究对象"));
        sendOnce(QStringLiteral("vertical"), QStringLiteral("需要改变网格文件中的垂直向轴号吗"),
                 QString::number(runtime->options.repairVerticalAxis),
                 runtime->options.repairVerticalAxis == 3 ? QStringLiteral("垂直轴修正为 Z 轴")
                                                          : runtime->options.repairVerticalAxis == 2
                                                                ? QStringLiteral("垂直轴修正为 Y 轴")
                                                                : QStringLiteral("不修改垂直轴"));
        sendOnce(QStringLiteral("attributes"), QStringLiteral("需要修正属性吗"),
                 runtime->options.repairAttributes ? QStringLiteral("1") : QStringLiteral("0"),
                 runtime->options.repairAttributes ? QStringLiteral("清零异常单元属性")
                                                   : QStringLiteral("不修改单元属性"));
        sendOnce(QStringLiteral("minimumDistance"), QStringLiteral("节点间最小距离是多少"),
                 QString::number(runtime->options.minimumNodeDistance, 'g', 12),
                 QStringLiteral("节点最小距离 = %1")
                     .arg(runtime->options.minimumNodeDistance, 0, 'g', 12));
        sendOnce(QStringLiteral("replaceNodes"), QStringLiteral("需要节点替换吗"),
                 runtime->options.replaceNearbyNodes ? QStringLiteral("1") : QStringLiteral("0"),
                 runtime->options.replaceNearbyNodes ? QStringLiteral("合并距离过近的节点")
                                                     : QStringLiteral("不合并距离过近的节点"));
        sendOnce(QStringLiteral("boundaryTolerance"), QStringLiteral("边界节点坐标值差值容限"),
                 QString::number(runtime->options.boundaryTolerance, 'g', 12),
                 QStringLiteral("边界坐标容限 = %1")
                     .arg(runtime->options.boundaryTolerance, 0, 'g', 12));
        sendOnce(QStringLiteral("jacobianTolerance"), QStringLiteral("雅可比行列式容限值"),
                 QString::number(runtime->options.jacobianTolerance, 'g', 12),
                 QStringLiteral("雅可比行列式容限 = %1")
                     .arg(runtime->options.jacobianTolerance, 0, 'g', 12));
        sendOnce(QStringLiteral("jacobianStart"), QStringLiteral("雅可比检查的起始单元"),
                 QString::number(runtime->options.jacobianStartElement),
                 QStringLiteral("雅可比检查起始单元 = %1")
                     .arg(runtime->options.jacobianStartElement));
        sendOnce(QStringLiteral("aspectRatio"), QStringLiteral("最大长细比容限值"),
                 QString::number(runtime->options.maximumAspectRatio, 'g', 12),
                 QStringLiteral("最大长细比 = %1")
                     .arg(runtime->options.maximumAspectRatio, 0, 'g', 12));

        if (line.contains(QStringLiteral("这个值有问题吗")))
        {
            sendAnswer(runtime->options.useSpecifiedBounds ? QStringLiteral("1")
                                                            : QStringLiteral("0"),
                       runtime->options.useSpecifiedBounds
                           ? QStringLiteral("使用指定模型边界")
                           : QStringLiteral("按当前模型边界归整临近节点"));
        }

        const QStringList boundPromptKeys = {
            QStringLiteral("X方向最小值"), QStringLiteral("X方向最大值"),
            QStringLiteral("Y方向最小值"), QStringLiteral("Y方向最大值"),
            QStringLiteral("Z方向最小值"), QStringLiteral("Z方向最大值")};
        for (int i = 0; i < boundPromptKeys.size(); ++i)
        {
            const QString& boundKey = boundPromptKeys.at(i);
            if (line.contains(boundKey + QStringLiteral("期望值")))
            {
                sendOnce(QStringLiteral("bound%1").arg(i),
                         boundKey + QStringLiteral("期望值"),
                         QString::number(runtime->options.bounds[i], 'g', 15),
                         QStringLiteral("%1 = %2")
                             .arg(boundKey, QString::number(runtime->options.bounds[i], 'g', 15)));
            }
        }

        const QString upperLine = line.toUpper();
        if (!runtime->finalAnswerSent
            && (line.contains(QStringLiteral("输入任意键，结束进程"))
                || upperLine.contains(QStringLiteral("INPUT ANY CHAR"))
                || upperLine.contains(QStringLiteral("PRESS ANY"))))
        {
            runtime->finalAnswerSent = true;
            sendAnswer(QStringLiteral("0"), QString());
            process->closeWriteChannel();
        }
    };

    const auto consumeOutput = [runtime, processPrompts, outputLog, badElementIds](const QByteArray& bytes,
                                                                    bool flushRemainder) {
        runtime->outputBytes.append(bytes);
        QStringList decodedLines;
        for (;;)
        {
            const qsizetype newline = runtime->outputBytes.indexOf('\n');
            if (newline < 0)
                break;
            QByteArray lineBytes = runtime->outputBytes.left(newline);
            runtime->outputBytes.remove(0, newline + 1);
            if (lineBytes.endsWith('\r'))
                lineBytes.chop(1);
            const QString line = QString::fromLocal8Bit(lineBytes);
            decodedLines.push_back(line);
        }

        if (flushRemainder && !runtime->outputBytes.isEmpty())
        {
            const QString line = QString::fromLocal8Bit(runtime->outputBytes);
            runtime->outputBytes.clear();
            decodedLines.push_back(line);
        }

        if (!decodedLines.isEmpty())
        {
            outputLog(decodedLines.join(QLatin1Char('\n')));
            static const QRegularExpression badElemRe(
                QStringLiteral("(?:IELEM|ELEMENT|ELEM|单元)\\s*[=:#]?\\s*(\\d+)"),
                QRegularExpression::CaseInsensitiveOption);
            for (const QString& line : decodedLines)
            {
                if (line.contains(QStringLiteral("JACOBI"), Qt::CaseInsensitive) ||
                    line.contains(QStringLiteral("雅可比")) ||
                    line.contains(QStringLiteral("畸变")) ||
                    line.contains(QStringLiteral("负体积")) ||
                    line.contains(QStringLiteral("ERROR"), Qt::CaseInsensitive) ||
                    line.contains(QStringLiteral("WARN"), Qt::CaseInsensitive))
                {
                    auto it = badElemRe.globalMatch(line);
                    while (it.hasNext())
                    {
                        bool ok = false;
                        const qint64 eid = it.next().captured(1).toLongLong(&ok);
                        if (ok && eid > 0) badElementIds->insert(eid - 1); // 1-based Fortran -> 0-based VTK
                    }
                }
                processPrompts(line);
            }
        }
    };

    connect(process, &QProcess::readyReadStandardOutput, this, [process, consumeOutput]() {
        consumeOutput(process->readAllStandardOutput(), false);
    });

    connect(process,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this,
            [this, process, runtime, restoreIiidir, consumeOutput, outputLog, iiinPath, inputDir, badElementIds]
            (int exitCode, QProcess::ExitStatus exitStatus)
            {
                consumeOutput(process->readAllStandardOutput(), true);
                restoreIiidir();

                if (process->property("qualityStopRequested").toBool())
                {
                    outputLog(QStringLiteral("网格质量检查已停止"));
                    if (m_qualityCheckWidget)
                    {
                        m_qualityCheckWidget->setRunning(false);
                        m_qualityCheckWidget->setStatus(QStringLiteral("检查已停止。"));
                    }
                    process->deleteLater();
                    return;
                }

                const bool processSucceeded =
                    exitStatus == QProcess::NormalExit && exitCode == 0;
                const bool fullCheckCompleted =
                    runtime->options.checkCase != 0 || runtime->highestStep >= 19;
                const bool checkCompleted = processSucceeded && !runtime->reportedError
                                            && fullCheckCompleted;

                // 若检测到坏单元，通过统一 HighlightOverlay 在三维视口以亮洋红色高亮定位
                if (!badElementIds->isEmpty() && m_importedGrid && m_importedGrid->GetNumberOfCells() > 0)
                {
                    QVector<qint64> badList;
                    badList.reserve(badElementIds->size());
                    for (qint64 cid : *badElementIds)
                        if (cid >= 0 && cid < m_importedGrid->GetNumberOfCells())
                            badList.push_back(cid);
                    if (!badList.isEmpty())
                    {
                        HighlightStyle badStyle;
                        badStyle.r = 0.92; badStyle.g = 0.12; badStyle.b = 0.65;
                        badStyle.opacity = 0.88;
                        badStyle.edgeVisible = true;
                        badStyle.edgeR = 1.0; badStyle.edgeG = 0.9; badStyle.edgeB = 0.1;
                        badStyle.lineWidth = 2.4;
                        HighlightOverlay::instance().setMeshCells(
                            QStringLiteral("mesh.quality.bad"), QStringLiteral("elements"),
                            QStringLiteral("网格"), QStringLiteral("质量异常单元"),
                            m_importedGrid, badList, badStyle, true);
                        if (m_qualityCheckWidget)
                            m_qualityCheckWidget->setHasHighlight(true);
                        outputLog(QStringLiteral("[网格质量] 已在三维视口以高亮洋红色定位 %1 个异常单元。").arg(badList.size()));
                    }
                }
                else
                {
                    clearQualityHighlight();
                }

                if (processSucceeded && !runtime->reportedError
                    && runtime->options.applyCorrections)
                {
                    const MshPickMap prevPick = MeshGridIO::instance().getMeshMap();
                    vtkSmartPointer<vtkUnstructuredGrid> prevGrid = m_importedGrid;
                    QString reloadError;
                    auto checkedGrid = MeshGridIO::instance().loadIiinFile(iiinPath, &reloadError);
                    if (checkedGrid && checkedGrid->GetNumberOfCells() > 0)
                    {
                        const vtkIdType prevCount = prevGrid ? prevGrid->GetNumberOfCells() : 0;
                        const vtkIdType checkedCount = checkedGrid->GetNumberOfCells();
                        const bool exactCellCount = prevGrid && prevCount == checkedCount;
                        QVector<vtkIdType> prevToChecked;
                        bool snapshotAligned = exactCellCount;
                        if (prevGrid && !exactCellCount && prevCount > 0)
                        {
                            int prevExportDim = 0;
                            for (vtkIdType cid = 0; cid < prevCount; ++cid)
                            {
                                prevExportDim = qMax(prevExportDim, meshDisplayCellDimensionFast(prevGrid, cid));
                                if (prevExportDim >= 3)
                                    break;
                            }
                            prevToChecked.fill(-1, static_cast<int>(prevCount));
                            vtkIdType snapIdx = 0;
                            for (vtkIdType cid = 0; cid < prevCount; ++cid)
                            {
                                const int dim = meshDisplayCellDimensionFast(prevGrid, cid);
                                if (dim == prevExportDim || dim == 1)
                                    prevToChecked[static_cast<int>(cid)] = snapIdx++;
                            }
                            snapshotAligned = (snapIdx == checkedCount);
                        }

                        if (snapshotAligned && prevGrid && prevGrid->GetCellData() && checkedGrid->GetCellData())
                        {
                            const char* kPreserveCellArrays[] = {
                                "src_part", "GroupName", kOriginalMatypeCategory,
                                "BAR_GROUP", "BAR_GROUP_NAME", "BAR_PLACEMENT_UUID"
                            };
                            for (const char* arrName : kPreserveCellArrays)
                            {
                                if (checkedGrid->GetCellData()->GetAbstractArray(arrName))
                                    continue;
                                vtkAbstractArray* srcArr = prevGrid->GetCellData()->GetAbstractArray(arrName);
                                if (!srcArr || srcArr->GetNumberOfTuples() != prevCount)
                                    continue;
                                if (exactCellCount)
                                {
                                    vtkSmartPointer<vtkAbstractArray> copy;
                                    copy.TakeReference(srcArr->NewInstance());
                                    copy->DeepCopy(srcArr);
                                    checkedGrid->GetCellData()->AddArray(copy);
                                }
                                else if (auto* intSrc = vtkIntArray::SafeDownCast(srcArr))
                                {
                                    vtkNew<vtkIntArray> remapped;
                                    remapped->SetName(arrName);
                                    remapped->SetNumberOfTuples(checkedCount);
                                    remapped->FillValue(0);
                                    for (vtkIdType oldCid = 0; oldCid < prevCount; ++oldCid)
                                    {
                                        const vtkIdType newCid = prevToChecked.at(static_cast<int>(oldCid));
                                        if (newCid >= 0 && newCid < checkedCount)
                                            remapped->SetValue(newCid, intSrc->GetValue(oldCid));
                                    }
                                    checkedGrid->GetCellData()->AddArray(remapped);
                                }
                                else if (auto* strSrc = vtkStringArray::SafeDownCast(srcArr))
                                {
                                    vtkNew<vtkStringArray> remapped;
                                    remapped->SetName(arrName);
                                    remapped->SetNumberOfValues(checkedCount);
                                    for (vtkIdType oldCid = 0; oldCid < prevCount; ++oldCid)
                                    {
                                        const vtkIdType newCid = prevToChecked.at(static_cast<int>(oldCid));
                                        if (newCid >= 0 && newCid < checkedCount &&
                                            oldCid < strSrc->GetNumberOfValues())
                                            remapped->SetValue(newCid, strSrc->GetValue(oldCid));
                                    }
                                    checkedGrid->GetCellData()->AddArray(remapped);
                                }
                            }
                        }

                        // Restore non-derived domain/selection/boundary metadata wiped by loadIiinFile()
                        MshPickMap& restoredPick = MeshGridIO::instance().getMeshMapMutable();
                        restoredPick.materialGroupCategory = prevPick.materialGroupCategory;
                        restoredPick.excavationGroupCategory = prevPick.excavationGroupCategory;
                        restoredPick.groupDisplayNames = prevPick.groupDisplayNames;
                        if (snapshotAligned)
                        {
                            restoredPick.physIdToName = prevPick.physIdToName;
                            restoredPick.physIdToDim = prevPick.physIdToDim;
                            for (auto it = prevPick.tagSets.constBegin(); it != prevPick.tagSets.constEnd(); ++it)
                            {
                                if (isGridCellDataDomainTag(it.key()))
                                    continue;
                                MeshTagSet set = it.value();
                                if (!exactCellCount && !set.cellIds.isEmpty())
                                {
                                    QVector<MeshIdType> remappedIds;
                                    remappedIds.reserve(set.cellIds.size());
                                    for (MeshIdType oldCid : set.cellIds)
                                    {
                                        if (oldCid >= 0 && oldCid < prevCount)
                                        {
                                            const vtkIdType newCid = prevToChecked.at(static_cast<int>(oldCid));
                                            if (newCid >= 0)
                                                remappedIds.push_back(static_cast<MeshIdType>(newCid));
                                        }
                                    }
                                    set.cellIds = std::move(remappedIds);
                                }
                                restoredPick.tagSets.insert(set.key, set);
                            }
                        }
                        else
                        {
                            for (auto it = prevPick.tagSets.constBegin(); it != prevPick.tagSets.constEnd(); ++it)
                            {
                                if (it.key().category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) != 0)
                                    continue;
                                MeshTagSet staleSet = it.value();
                                staleSet.cellIds.clear();
                                staleSet.pointIds.clear();
                                staleSet.edgeKeys.clear();
                                staleSet.faceKeys.clear();
                                staleSet.stale = true;
                                restoredPick.tagSets.insert(staleSet.key, staleSet);
                            }
                        }
                        MeshGridIO::instance().finalizeMeshMapChange(snapshotAligned);

                        m_importedGrid = checkedGrid;
                        m_hasGrid = true;
                        markGridModifiedFromDatSource();
                        m_verticalAxis = MeshGridIO::verticalAxisOfGrid(m_importedGrid, m_verticalAxis);
                        if (m_importSettingsWidget)
                            m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
                        if (m_gridEditingWidget)
                            m_gridEditingWidget->setEditableGrid(m_importedGrid, m_sourceFileName);
                        syncPickMapGroupingFromGrid(m_importedGrid);
                        m_splitCacheSource = nullptr;
                        m_splitCacheLine = nullptr;
                        m_splitCacheNonLine = nullptr;
                        meshDisplayPreferSourceColors(m_importedGrid);
                        displayCurrentGrid();
                        PickManager::instance().clearDomainSelection(
                            QStringLiteral("MaterialManager"));
                        PickManager::instance().updateStructure();
                        EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
                        updateQualityCheckContext(false);
                        outputLog(QStringLiteral("检查修正已应用到当前网格"));
                    }
                    else if (!reloadError.trimmed().isEmpty())
                    {
                        outputLog(QStringLiteral("检查数据重新载入失败：%1").arg(reloadError));
                    }

                }

                QString statusText;
                if (checkCompleted)
                {
                    statusText = runtime->options.checkCase == 0
                                     ? QStringLiteral("全面检查已完成。")
                                     : QStringLiteral("所选检查已完成。");
                    outputLog(QStringLiteral("网格质量检查完成"));
                }
                else if (runtime->reportedError && runtime->unsupportedElementType > 0)
                {
                    statusText = QStringLiteral(
                        "检查工具不支持单元类型 %1 的当前检查，本次结果不完整。")
                                     .arg(runtime->unsupportedElementType);
                    outputLog(QStringLiteral(
                        "网格质量检查未完成：检查工具在第 %1 项处理单元类型 %2 时停止，"
                        "不能判定为检查通过。")
                                  .arg(runtime->highestStep)
                                  .arg(runtime->unsupportedElementType));
                }
                else if (processSucceeded && !fullCheckCompleted && !runtime->reportedError)
                {
                    statusText = QStringLiteral(
                        "全面检查在第 %1 项结束，请根据日志处理问题后重新检查。")
                                     .arg(runtime->highestStep);
                    outputLog(QStringLiteral(
                        "网格质量检查未完整执行：最高执行到第 %1 项，不能判定为全面通过。")
                                  .arg(runtime->highestStep));
                }
                else if (runtime->reportedError)
                {
                    statusText = QStringLiteral("检查工具在第 %1 项发生内部错误，本次结果不完整。")
                                     .arg(runtime->highestStep);
                    outputLog(QStringLiteral(
                        "网格质量检查未完成：检查工具在第 %1 项发生内部错误。")
                                  .arg(runtime->highestStep));
                }
                else
                {
                    statusText = QStringLiteral("检查程序异常结束，退出码：%1。")
                                     .arg(exitCode);
                    outputLog(QStringLiteral("网格质量检查异常结束，退出码：%1")
                                  .arg(exitCode));
                }

                const QString reportPath =
                    QDir(inputDir).filePath(QStringLiteral("III110.DAT"));
                if (QFileInfo::exists(reportPath))
                    outputLog(QStringLiteral("检查报告：%1")
                                  .arg(QDir::toNativeSeparators(reportPath)));
                if (m_qualityCheckWidget)
                {
                    m_qualityCheckWidget->setRunning(false);
                    m_qualityCheckWidget->setStatus(statusText, !checkCompleted);
                }

                process->deleteLater();
            });

    connect(process,
            &QProcess::errorOccurred,
            this,
            [outputLog](QProcess::ProcessError error)
            {
                outputLog(QStringLiteral("网格质量检查进程错误，错误码：%1")
                              .arg(static_cast<int>(error)));
            });

    outputLog(QStringLiteral("网格质量检查开始"));
    outputLog(QStringLiteral("研究对象：%1")
                  .arg(gridQualityObjectDisplayName(options.expectedObject)));
    outputLog(options.applyCorrections
                  ? QStringLiteral("检查方式：检查完成后将有效修正应用到当前网格")
                  : QStringLiteral("检查方式：仅检查独立副本，不修改当前网格"));
    if (!unsupportedJacobianTypes.isEmpty())
    {
        outputLog(QStringLiteral(
            "检查提示：当前网格包含单元类型 %1，现有质量检查工具未实现这些类型的"
            "雅可比检查，第 15 项可能提前停止。")
                      .arg(unsupportedJacobianTypes.join(QStringLiteral("、"))));
    }
    m_qualityCheckWidget->setRunning(true);
    process->start();

    if (!process->waitForStarted(3000))
    {
        restoreIiidir();

        const QString errorText = process->errorString().trimmed();
        outputLog(QStringLiteral("网格质量检查启动失败：%1").arg(errorText));
        m_qualityCheckWidget->setRunning(false);
        m_qualityCheckWidget->setStatus(QStringLiteral("检查程序启动失败。"), true);
        QMessageBox::warning(nullptr, "网格质量检查", "网格质量检查程序启动失败。");

        process->deleteLater();
        return;
    }

    sendAnswer(QString::number(options.checkCase),
               QStringLiteral("检查项目 = %1").arg(gridQualityCaseDisplayName(options.checkCase)));
}

void MeshModuleController::onMeshGrouping()
{
    if (auto* existed = findDirectChildByKind(m_gridNode, "MeshGrouping"))
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(existed);
        return;
    }

    auto* w = new MeshGroupingWidget();
    auto* node = new ProjectNode("网格分组", QUuid::createUuid().toString(), w);
    node->setData(0, ProjectNode::RoleModule, "Mesh");
    node->setData(0, ProjectNode::RoleKind, "MeshGrouping");
    m_gridNode->addChild(node);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void MeshModuleController::openImportSettingsPage(bool setCurrent)
{
    if (!m_gridNode)
        return;

    if (!m_importSettingsWidget)
    {
        m_importSettingsWidget = new MeshImportSettingsWidget();
        m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
        m_importSettingsWidget->setSourceFileName(m_sourceFileName);
        connect(m_importSettingsWidget, &MeshImportSettingsWidget::importRequested, this,
                &MeshModuleController::onImportGridFileDialog);
        connect(m_importSettingsWidget, &MeshImportSettingsWidget::verticalAxisChanged, this,
                [this](int axis)
                {
                    if (axis != 2 && axis != 3)
                        return;
                    if (m_verticalAxis != axis)
                        markGridModifiedFromDatSource();
                    m_verticalAxis = axis;
                    MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
                });
        m_gridNode->setPage(m_importSettingsWidget);
    }
    else
    {
        m_importSettingsWidget->setVerticalAxis(m_verticalAxis);
        m_importSettingsWidget->setSourceFileName(m_sourceFileName);
        if (!m_gridNode->getPage())
            m_gridNode->setPage(m_importSettingsWidget);
    }

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(m_gridNode);
    }
}


void MeshModuleController::onMeshEdit()
{
    openGridDisplayControlPage();
}

void MeshModuleController::ensureGridDisplayControlPanel()
{
    if (!m_gridEditingWidget)
    {
        m_gridEditingWidget = new GridEditingWidget();
        m_gridEditingWidget->setProperty("projectTreeDockPanel", true);
        m_gridEditingWidget->setProperty("visualControlPanel", true);
        // 这是辅助控制面板，不应因为树节点属于 Mesh 就强制切换当前场景。
        m_gridEditingWidget->setProperty("preserveSceneOnActivation", true);
    }

    if (m_gridEditingWidget->property("uiFrameDockWidget").isValid())
        return;

    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
    {
        uiFrame->addWidget(m_gridEditingWidget, QStringLiteral("显示控制"));
        uiFrame->setWidgetVisible(m_gridEditingWidget, false);
    }
}

void MeshModuleController::showGridDisplayControlPanel()
{
    ensureGridDisplayControlPanel();
    if (!m_gridEditingWidget)
        return;

    if (m_importedGrid && m_importedGrid->GetNumberOfCells() > 0)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, m_sourceFileName);
    else
        m_gridEditingWidget->clearGrid();

    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
        uiFrame->setWidgetVisible(m_gridEditingWidget, true);
}

BarElementPlacementWidget* MeshModuleController::createBarPlacementPage()
{
    auto* page = new BarElementPlacementWidget();
    connect(page, &BarElementPlacementWidget::placementOpened, this, [this, page] {
        m_barElementWidget = page;
    });
    return page;
}

void MeshModuleController::openBarElements()
{
    if (!m_gridNode)
        return;
    ProjectNode* placement = nullptr;
    for (int i = m_gridNode->childCount() - 1; i >= 0; --i)
    {
        auto* node = dynamic_cast<ProjectNode*>(m_gridNode->child(i));
        if (!node || node->data(0, ProjectNode::RoleKind).toString() != QStringLiteral("BarElementPlacement"))
            continue;
        if (!placement || node->getPage() == m_barElementWidget)
            placement = node;
        if (node->getPage() == m_barElementWidget)
            break;
    }
    if (!placement)
    {
        onBarElements();
        return;
    }
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(placement);
}

void MeshModuleController::onBarElements()
{
    if (!m_gridNode)
        return;

    // 一组锚杆布置对应一个独立工程节点。每个节点可以有自己的材料编号、
    // 几何参数和多次“添加锚杆”记录，避免所有锚杆挤在同一个页面里。
    QSet<QString> existingTitles;
    for (int i = 0; i < m_gridNode->childCount(); ++i)
    {
        auto* child = dynamic_cast<ProjectNode*>(m_gridNode->child(i));
        if (!child)
            continue;
        if (child->data(0, ProjectNode::RoleKind).toString() ==
            QStringLiteral("BarElementPlacement"))
        {
            existingTitles.insert(child->text(0));
        }
    }
    int placementIndex = 1;
    while (existingTitles.contains(QStringLiteral("锚杆布置 %1").arg(placementIndex)))
        ++placementIndex;

    auto* page = createBarPlacementPage();
    m_barElementWidget = page;
    const QString uuid = QUuid::createUuid().toString();
    auto* node = new ProjectNode(QStringLiteral("锚杆布置 %1").arg(placementIndex),
                                 uuid, page);
    node->setData(0, ProjectNode::RoleUuid, uuid);
    node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
    node->setData(0, ProjectNode::RoleKind, QStringLiteral("BarElementPlacement"));
    m_gridNode->addChild(node);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void MeshModuleController::openGridDisplayControlPage()
{
    if (!m_gridNode)
        return;

    // “显示控制”为独立工具 Dock 面板，不再作为假节点挂入模型树。
    showGridDisplayControlPanel();
}

void MeshModuleController::displayCurrentGrid(bool fitView)
{
    const qint64 rev = PublicVariables::instance().get("pick_structure_revision").toLongLong();
    PublicVariables::instance().set("pick_structure_revision", rev + 1, "project_dir");

    if (m_importedGrid)
        normalizeGridAttributeTupleCounts(m_importedGrid);

    if (!m_visualWidgetService || !m_hasGrid || !m_importedGrid)
        return;

    static const QString kMeshSurfId = QString("mesh.imported.surface");
    static const QString kMeshLineId = QString("mesh.imported.line");
    m_visualWidgetService->removeProp(kMeshSurfId, false);
    m_visualWidgetService->removeProp(kMeshLineId, false);

           // 这里不再先 splitGridByDim / vtkExtractCells 再抽 surface。
           // surface/line 的真实输入由 meshDisplayApplyGlobalState 一次性从 m_importedGrid 构造，
           // 避免导入阶段重复拷贝网格和重复构造外表面。
    auto emptySurface = vtkSmartPointer<vtkPolyData>::New();
    auto surfaceMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    surfaceMapper->SetInputData(emptySurface);
    surfaceMapper->ScalarVisibilityOff();

    auto surfActor = vtkSmartPointer<vtkActor>::New();
    surfActor->SetMapper(surfaceMapper);
    auto* surfProp = surfActor->GetProperty();
    surfProp->SetRepresentationToSurface();
    surfProp->SetColor(0.78, 0.78, 0.78);
    const QVariant savedEdges =
        PublicVariables::instance().get(QStringLiteral("mesh.display.edges.visible"));
    surfProp->SetEdgeVisibility((!savedEdges.isValid() || savedEdges.toBool()) ? 1 : 0);
    surfProp->SetEdgeColor(0.0, 0.0, 0.0);
    surfProp->SetLineWidth(1.0);
    // 当前 Mapper 还是空输入，不能在 addProp 阶段提前重置相机。
    m_visualWidgetService->addProp(kMeshSurfId, surfActor, QString("网格"),
                                   QString("导入网格-面/体"), false, false);

    auto emptyLine = vtkSmartPointer<vtkUnstructuredGrid>::New();
    auto lineMapper = vtkSmartPointer<vtkDataSetMapper>::New();
    lineMapper->SetInputData(emptyLine);
    lineMapper->ScalarVisibilityOff();

    auto lineActor = vtkSmartPointer<vtkActor>::New();
    lineActor->SetMapper(lineMapper);
    auto* lineProp = lineActor->GetProperty();
    lineProp->SetColor(0.78, 0.78, 0.78);
    lineProp->SetLineWidth(2.0);
    lineProp->SetSpecular(0.0);
    lineProp->RenderLinesAsTubesOn();
    m_visualWidgetService->addProp(kMeshLineId, lineActor, QString("网格"),
                                   QString("导入网格-线"), false, false);

    m_previewSurfaceGrid = m_importedGrid;
    m_previewSurfaceActor = surfActor;
    m_previewSurfaceMapper = surfaceMapper;
    m_previewLineGrid = emptyLine;
    m_previewLineActor = lineActor;
    m_previewLineMapper = lineMapper;

    m_previewGrid = m_previewSurfaceGrid;
    m_previewActor = m_previewSurfaceActor;
    m_previewMapper = m_previewSurfaceMapper;

           // 网格导入/预览后默认只显示网格。
    m_visualWidgetService->setGroupVisible("Geometry", false, false);
    m_visualWidgetService->setGroupVisible(QStringLiteral("网格"),true,false);
    m_visualWidgetService->setGroupVisible(QStringLiteral("Mesh"),true,false);

           // 全局显示控制在这里统一应用。该函数会从 m_importedGrid 一次性构造：
           // 1) 只包含外表面/必要内部分界面的 surface；
           // 2) 带 vtkOriginalCellIds / vtkOriginalFaceIds / vtkOriginalFaceKeys 的拾取映射；
           // 3) 线单元显示网格。
    meshDisplayApplyGlobalState(m_importedGrid,
                                m_previewSurfaceActor,
                                m_previewSurfaceMapper,
                                m_previewLineActor,
                                m_previewLineMapper,
                                m_loadedSurfaceDisplayCache.GetPointer(),
                                m_loadedLineDisplayCache.GetPointer());

    // 缓存只服务于工程恢复的第一次显示。后续网格编辑/筛选必须基于实时网格重建。
    m_loadedSurfaceDisplayCache = nullptr;
    m_loadedLineDisplayCache = nullptr;

    if (auto* dsMapper = vtkDataSetMapper::SafeDownCast(m_previewLineMapper))
        m_previewLineGrid = vtkUnstructuredGrid::SafeDownCast(dsMapper->GetInput());

           // 必须在网格 prop 完成更新后再同步 PickManager 结构，否则会抓到旧 actor/mapper。
    PickManager::instance().updateStructure();
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});

    // 仅在导入、生成或工程恢复时自动适应；普通显示刷新保留当前视角。
    if (fitView)
        m_visualWidgetService->resetCamera(true);
    else
        m_visualWidgetService->render();
}

vtkSmartPointer<vtkUnstructuredGrid> MeshModuleController::getVtkUnstructuredGrid()
{
    return m_importedGrid;
}

QString MeshModuleController::sourceMeshFilePath() const
{
    return m_datSourceClean ? m_sourceFileName : QString();
}

void MeshModuleController::markGridModifiedFromDatSource()
{
    m_datSourceClean = false;
    m_lastNonConformingReport = {};
    if (m_qualityCheckWidget)
        m_qualityCheckWidget->clearNonConformingBreakdown();
    clearQualityHighlight();
}

int MeshModuleController::verticalAxis() const
{
    return m_verticalAxis;
}

bool MeshModuleController::exportIiinDatFile(const QString& filePath, QString* errMsg)
{
    if (!m_hasGrid || !m_importedGrid)
    {
        if (errMsg)
            *errMsg = QStringLiteral("当前无可导出的网格数据");
        return false;
    }
    MeshGridIO::setVerticalAxis(m_importedGrid, m_verticalAxis);
    return MeshGridIO::instance().exportIiinFile(filePath, m_importedGrid, errMsg, m_verticalAxis);
}

void MeshModuleController::splitGridByDim(vtkUnstructuredGrid* src,
                                          vtkSmartPointer<vtkUnstructuredGrid>& outLine,
                                          vtkSmartPointer<vtkUnstructuredGrid>& outNonLine)
{
    outLine = nullptr;
    outNonLine = nullptr;
    if (!src)
        return;

    if (m_splitCacheSource == src && m_splitCacheNonLine)
    {
        outLine = m_splitCacheLine;
        outNonLine = m_splitCacheNonLine;
        return;
    }

    auto lineIds = vtkSmartPointer<vtkIdList>::New();
    auto nonLineIds = vtkSmartPointer<vtkIdList>::New();

    const vtkIdType nCells = src->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if (src->GetCellType(cid) == VTK_EMPTY_CELL)
            continue;

        const int dim = meshDisplayCellDimensionFast(src, cid);
        if (dim == 1)
        {
            lineIds->InsertNextId(cid);
        }
        else
        {
            nonLineIds->InsertNextId(cid);
        }
    }

    auto sourceWithIds = meshDisplayCopyWithFullCellIds(src);

    if (lineIds->GetNumberOfIds() == 0 && nonLineIds->GetNumberOfIds() == nCells)
    {
        outNonLine = sourceWithIds;
    }
    else
    {
        if (lineIds->GetNumberOfIds() > 0)
        {
            auto ex = vtkSmartPointer<vtkExtractCells>::New();
            ex->SetInputData(sourceWithIds);
            ex->SetCellList(lineIds);
            ex->Update();
            outLine = vtkUnstructuredGrid::SafeDownCast(ex->GetOutput());
        }

        if (nonLineIds->GetNumberOfIds() > 0)
        {
            auto ex = vtkSmartPointer<vtkExtractCells>::New();
            ex->SetInputData(sourceWithIds);
            ex->SetCellList(nonLineIds);
            ex->Update();
            outNonLine = vtkUnstructuredGrid::SafeDownCast(ex->GetOutput());
        }
    }

           // splitGridByDim 只做维度拆分，不再追加 MATYPE/LAYER/Physical 分组表面。
           // 分组表面属于业务选择/高亮数据，不能混入显示网格；否则打开工程后会显示重复壳。

    m_splitCacheSource = src;
    m_splitCacheLine = outLine;
    m_splitCacheNonLine = outNonLine;
}

vtkSmartPointer<vtkActor> MeshModuleController::createSurfaceActor(vtkDataSet* grid) const
{
    if (!grid)
        return nullptr;

    auto mapper = vtkSmartPointer<vtkDataSetMapper>::New();
    mapper->SetInputData(grid);
    mapper->ScalarVisibilityOff();

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);

    auto* p = actor->GetProperty();
    p->SetColor(0.78, 0.78, 0.78);  // 与导入网格默认色一致
    p->SetSpecular(0.0);            // 避免高光导致“发亮”
    p->EdgeVisibilityOn();          // 显示边
    p->SetEdgeColor(0.0, 0.0, 0.0); // 黑色边
    p->SetLineWidth(1.0);

    return actor;
}

vtkSmartPointer<vtkActor> MeshModuleController::createLineActor(vtkUnstructuredGrid* grid) const
{
    if (!grid)
        return nullptr;

    auto mapper = vtkSmartPointer<vtkDataSetMapper>::New();
    mapper->SetInputData(grid);
    mapper->ScalarVisibilityOff();

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);

    auto* p = actor->GetProperty();
    p->SetColor(0.78, 0.78, 0.78); // 与面/体网格默认颜色保持一致
    p->SetLineWidth(2.0);
    p->SetSpecular(0.0);
    p->RenderLinesAsTubesOn();

    return actor;
}

static void rebuildSmeshBoundaryTagSets(MshPickMap& pick,
                                         vtkUnstructuredGrid* grid,
                                         int meshDim)
{
    if (!grid || !grid->GetFieldData() || meshDim < 2 || meshDim > 3)
        return;

    auto* nativeFacets = vtkIntArray::SafeDownCast(
        grid->GetFieldData()->GetArray("SmeshBoundaryFacets"));
    if (!nativeFacets || nativeFacets->GetNumberOfComponents() < 4)
        return;

    // The VTK field data is authoritative for a newly generated SMESH mesh.
    // Remove only old SMESH sets; imported Physical groups remain a separate model.
    QVector<MeshTagKey> removeKeys;
    for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
    {
        if (it.key().category.compare(QStringLiteral("SmeshBoundary"),
                                      Qt::CaseInsensitive) == 0)
            removeKeys.push_back(it.key());
    }
    for (const MeshTagKey& key : removeKeys)
        pick.tagSets.remove(key);
    for (auto it = pick.pointIdToBoundaryTags.begin();
         it != pick.pointIdToBoundaryTags.end(); ++it)
    {
        QVector<MeshTagKey>& tags = it.value();
        tags.erase(std::remove_if(tags.begin(), tags.end(), [](const MeshTagKey& key)
        {
            return key.category.compare(QStringLiteral("SmeshBoundary"),
                                        Qt::CaseInsensitive) == 0;
        }), tags.end());
    }

    const auto regionKey = [](int dimension, int id)
    {
        return QStringLiteral("%1:%2").arg(dimension).arg(id);
    };

    QHash<QString, QString> names;
    if (auto* nameArray = vtkStringArray::SafeDownCast(
            grid->GetFieldData()->GetAbstractArray("SmeshBoundaryNames")))
    {
        const vtkIdType valueCount = nameArray->GetNumberOfValues();
        for (vtkIdType value = 0; value + 2 < valueCount; value += 3)
        {
            bool dimensionOk = false;
            bool idOk = false;
            const int dimension = QString::fromStdString(
                nameArray->GetValue(value)).toInt(&dimensionOk);
            const int id = QString::fromStdString(
                nameArray->GetValue(value + 1)).toInt(&idOk);
            if (dimensionOk && dimension >= 0 && dimension < meshDim && idOk && id > 0)
            {
                names.insert(regionKey(dimension, id), QString::fromStdString(
                    nameArray->GetValue(value + 2)).trimmed());
            }
        }
    }

    struct FacetRef
    {
        vtkIdType cellId = -1;
        int localId = -1;
        std::vector<vtkIdType> pointIds;
    };

    struct BoundaryEntityKey
    {
        vtkIdType v[4] = {-1, -1, -1, -1};
        bool operator==(const BoundaryEntityKey& o) const noexcept
        {
            return v[0] == o.v[0] && v[1] == o.v[1] && v[2] == o.v[2] && v[3] == o.v[3];
        }
    };
    struct BoundaryEntityKeyHash
    {
        std::size_t operator()(const BoundaryEntityKey& k) const noexcept
        {
            std::size_t h = static_cast<std::size_t>(k.v[0]);
            h ^= static_cast<std::size_t>(k.v[1]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= static_cast<std::size_t>(k.v[2]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= static_cast<std::size_t>(k.v[3]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };

    auto makeBoundaryEntityKey = [](const vtkIdType* sortedIds, int count) noexcept -> BoundaryEntityKey
    {
        BoundaryEntityKey key;
        for (int i = 0; i < count && i < 4; ++i)
            key.v[i] = sortedIds[i];
        return key;
    };

    const vtkIdType nGridPoints = grid->GetNumberOfPoints();
    bool needDim[3] = {false, false, false};
    std::vector<uint8_t> pointDimMask(static_cast<std::size_t>(nGridPoints), 0);
    const int componentCount = nativeFacets->GetNumberOfComponents();
    const vtkIdType nNativeTuples = nativeFacets->GetNumberOfTuples();
    for (vtkIdType tuple = 0; tuple < nNativeTuples; ++tuple)
    {
        const int bDim = static_cast<int>(std::llround(nativeFacets->GetComponent(tuple, 0)));
        const int bId = static_cast<int>(std::llround(nativeFacets->GetComponent(tuple, 1)));
        const int pCount = static_cast<int>(std::llround(nativeFacets->GetComponent(tuple, 2)));
        if (bDim <= 0 || bDim >= meshDim || bId <= 0 || pCount <= 0 || pCount > componentCount - 3)
            continue;
        bool valid = true;
        for (int i = 0; i < pCount; ++i)
        {
            const vtkIdType pid = static_cast<vtkIdType>(std::llround(nativeFacets->GetComponent(tuple, 3 + i)));
            if (pid < 0 || pid >= nGridPoints)
            {
                valid = false;
                break;
            }
        }
        if (!valid) continue;
        needDim[bDim] = true;
        const uint8_t bit = static_cast<uint8_t>(1u << bDim);
        for (int i = 0; i < pCount; ++i)
        {
            const vtkIdType pid = static_cast<vtkIdType>(std::llround(nativeFacets->GetComponent(tuple, 3 + i)));
            pointDimMask[static_cast<std::size_t>(pid)] |= bit;
        }
    }

    QVector<FacetRef> gridEntities[3];
    std::unordered_map<BoundaryEntityKey, QVector<int>, BoundaryEntityKeyHash> exactLinearIndices[3];
    std::map<std::vector<vtkIdType>, QVector<int>> exactPolyIndices[3];
    QHash<vtkIdType, QVector<int>> entityIndicesByPoint[3];
    bool pointIndexBuilt[3] = {false, false, false};

    auto registerBoundaryCandidate = [&](int entityDimension,
                                         vtkIdType cellId,
                                         int localId,
                                         const vtkIdType* rawPts,
                                         int nPts)
    {
        FacetRef ref;
        ref.cellId = cellId;
        ref.localId = localId;
        ref.pointIds.assign(rawPts, rawPts + nPts);
        std::sort(ref.pointIds.begin(), ref.pointIds.end());

        const int index = gridEntities[entityDimension].size();
        gridEntities[entityDimension].push_back(ref);
        if (nPts <= 4)
        {
            exactLinearIndices[entityDimension][makeBoundaryEntityKey(ref.pointIds.data(), nPts)]
                .push_back(index);
        }
        else
        {
            exactPolyIndices[entityDimension][ref.pointIds].push_back(index);
        }
    };

    auto appendEntity = [&](int entityDimension,
                            vtkIdType cellId,
                            int localId,
                            vtkCell* entity)
    {
        if (entityDimension <= 0 || entityDimension >= meshDim || !needDim[entityDimension] || !entity)
            return;
        const vtkIdType nPts = entity->GetNumberOfPoints();
        if (nPts <= 0)
            return;
        const uint8_t bit = static_cast<uint8_t>(1u << entityDimension);
        std::vector<vtkIdType> tmpPts;
        tmpPts.reserve(static_cast<std::size_t>(nPts));
        for (vtkIdType i = 0; i < nPts; ++i)
        {
            const vtkIdType pid = entity->GetPointId(i);
            if (pid < 0 || pid >= nGridPoints || (pointDimMask[static_cast<std::size_t>(pid)] & bit) == 0)
                return;
            tmpPts.push_back(pid);
        }
        registerBoundaryCandidate(entityDimension, cellId, localId, tmpPts.data(), static_cast<int>(tmpPts.size()));
    };

    if (needDim[1] || needDim[2])
    {
        const vtkIdType nCells = grid->GetNumberOfCells();
        for (vtkIdType cellId = 0; cellId < nCells; ++cellId)
        {
            const int cellType = grid->GetCellType(cellId);
            if (meshDim == 3 && (cellType == VTK_TETRA || cellType == VTK_HEXAHEDRON ||
                                 cellType == VTK_WEDGE || cellType == VTK_PYRAMID))
            {
                vtkIdType nCellPts = 0;
                const vtkIdType* cellPts = nullptr;
                grid->GetCellPoints(cellId, nCellPts, cellPts);
                if (!cellPts)
                    continue;

                if (needDim[1])
                {
                    const int nEdges = (cellType == VTK_TETRA) ? 6
                                     : (cellType == VTK_HEXAHEDRON) ? 12
                                     : (cellType == VTK_WEDGE) ? 9 : 8;
                    for (int le = 0; le < nEdges; ++le)
                    {
                        const vtkIdType* eIds =
                            (cellType == VTK_TETRA) ? vtkTetra::GetEdgeArray(le)
                          : (cellType == VTK_HEXAHEDRON) ? vtkHexahedron::GetEdgeArray(le)
                          : (cellType == VTK_WEDGE) ? vtkWedge::GetEdgeArray(le)
                                                    : vtkPyramid::GetEdgeArray(le);
                        if (!eIds || eIds[0] < 0 || eIds[0] >= nCellPts || eIds[1] < 0 || eIds[1] >= nCellPts)
                            continue;
                        const vtkIdType p0 = cellPts[eIds[0]];
                        const vtkIdType p1 = cellPts[eIds[1]];
                        if (p0 < 0 || p0 >= nGridPoints || (pointDimMask[static_cast<std::size_t>(p0)] & 2u) == 0 ||
                            p1 < 0 || p1 >= nGridPoints || (pointDimMask[static_cast<std::size_t>(p1)] & 2u) == 0)
                            continue;
                        const vtkIdType ePts[2] = {p0, p1};
                        registerBoundaryCandidate(1, cellId, le, ePts, 2);
                    }
                }
                if (needDim[2])
                {
                    const int nFaces = (cellType == VTK_TETRA) ? 4
                                     : (cellType == VTK_HEXAHEDRON) ? 6 : 5;
                    for (int lf = 0; lf < nFaces; ++lf)
                    {
                        const vtkIdType* fIds = nullptr;
                        int fPtsCount = 0;
                        switch (cellType)
                        {
                        case VTK_TETRA:
                            fIds = vtkTetra::GetFaceArray(lf);
                            fPtsCount = 3;
                            break;
                        case VTK_HEXAHEDRON:
                            fIds = vtkHexahedron::GetFaceArray(lf);
                            fPtsCount = 4;
                            break;
                        case VTK_WEDGE:
                            fIds = vtkWedge::GetFaceArray(lf);
                            fPtsCount = (lf < 2) ? 3 : 4;
                            break;
                        case VTK_PYRAMID:
                            fIds = vtkPyramid::GetFaceArray(lf);
                            fPtsCount = (lf == 0) ? 4 : 3;
                            break;
                        default:
                            break;
                        }
                        if (!fIds || fPtsCount < 3) continue;
                        vtkIdType fPts[4];
                        bool allInBoundary = true;
                        for (int k = 0; k < fPtsCount; ++k)
                        {
                            if (fIds[k] < 0 || fIds[k] >= nCellPts) { allInBoundary = false; break; }
                            const vtkIdType pid = cellPts[fIds[k]];
                            if (pid < 0 || pid >= nGridPoints || (pointDimMask[static_cast<std::size_t>(pid)] & 4u) == 0)
                            {
                                allInBoundary = false;
                                break;
                            }
                            fPts[k] = pid;
                        }
                        if (allInBoundary)
                            registerBoundaryCandidate(2, cellId, lf, fPts, fPtsCount);
                    }
                }
                continue;
            }

            if (meshDisplayCellDimensionFast(grid, cellId) != meshDim)
                continue;
            vtkCell* cell = grid->GetCell(cellId);
            if (!cell || cell->GetCellDimension() != meshDim)
                continue;

            if (needDim[1])
            {
                for (int localEdge = 0; localEdge < cell->GetNumberOfEdges(); ++localEdge)
                    appendEntity(1, cellId, localEdge, cell->GetEdge(localEdge));
            }
            if (meshDim == 3 && needDim[2])
            {
                for (int localFace = 0; localFace < cell->GetNumberOfFaces(); ++localFace)
                    appendEntity(2, cellId, localFace, cell->GetFace(localFace));
            }
        }
    }

    auto ensureSet = [&](int boundaryDimension, int boundaryId) -> MeshTagSet&
    {
        const MeshTagKey key{
            QStringLiteral("SmeshBoundary"), boundaryDimension, boundaryId};
        if (!pick.tagSets.contains(key))
        {
            MeshTagSet set;
            set.key = key;
            QString name = names.value(regionKey(boundaryDimension, boundaryId)).trimmed();
            if (name.isEmpty() || name.compare(QStringLiteral("default"),
                                                Qt::CaseInsensitive) == 0)
                name = physicalUiNameByDim(boundaryDimension, boundaryId);
            set.name = name;
            set.source = QStringLiteral("SMESH");
            pick.tagSets.insert(key, set);
        }
        return pick.tagSets[key];
    };

    for (vtkIdType tuple = 0; tuple < nNativeTuples; ++tuple)
    {
        const int boundaryDimension = static_cast<int>(
            std::llround(nativeFacets->GetComponent(tuple, 0)));
        const int boundaryId = static_cast<int>(
            std::llround(nativeFacets->GetComponent(tuple, 1)));
        const int pointCount = static_cast<int>(
            std::llround(nativeFacets->GetComponent(tuple, 2)));
        if (boundaryDimension < 0 || boundaryDimension >= meshDim ||
            boundaryId <= 0 || pointCount <= 0 || pointCount > componentCount - 3)
            continue;

        std::vector<vtkIdType> nativePointIds;
        nativePointIds.reserve(static_cast<std::size_t>(pointCount));
        bool valid = true;
        for (int i = 0; i < pointCount; ++i)
        {
            const vtkIdType pointId = static_cast<vtkIdType>(
                std::llround(nativeFacets->GetComponent(tuple, 3 + i)));
            if (pointId < 0 || pointId >= nGridPoints)
            {
                valid = false;
                break;
            }
            nativePointIds.push_back(pointId);
        }
        if (!valid)
            continue;
        std::sort(nativePointIds.begin(), nativePointIds.end());
        nativePointIds.erase(std::unique(nativePointIds.begin(), nativePointIds.end()),
                             nativePointIds.end());

        MeshTagSet& set = ensureSet(boundaryDimension, boundaryId);
        for (vtkIdType pointId : nativePointIds)
            set.pointIds.push_back(static_cast<MeshIdType>(pointId));

        if (boundaryDimension == 0)
            continue;

        QVector<int> matchingEntities;
        if (nativePointIds.size() <= 4)
        {
            const auto foundIt = exactLinearIndices[boundaryDimension].find(
                makeBoundaryEntityKey(nativePointIds.data(), static_cast<int>(nativePointIds.size())));
            if (foundIt != exactLinearIndices[boundaryDimension].end())
                matchingEntities = foundIt->second;
        }
        else
        {
            matchingEntities = exactPolyIndices[boundaryDimension][nativePointIds];
        }
        if (matchingEntities.isEmpty() && !nativePointIds.empty())
        {
            if (!pointIndexBuilt[boundaryDimension])
            {
                pointIndexBuilt[boundaryDimension] = true;
                for (int idx = 0; idx < gridEntities[boundaryDimension].size(); ++idx)
                {
                    for (vtkIdType pid : gridEntities[boundaryDimension].at(idx).pointIds)
                        entityIndicesByPoint[boundaryDimension][pid].push_back(idx);
                }
            }
            // Tet4 -> Hex8 splits a native edge or triangle into smaller mesh
            // entities. The generator extends the native point set with the
            // generated midpoints/centre, so every child remains a subset.
            vtkIdType seedPoint = nativePointIds.front();
            int smallestCandidateCount =
                entityIndicesByPoint[boundaryDimension].value(seedPoint).size();
            for (vtkIdType pointId : nativePointIds)
            {
                const int candidateCount =
                    entityIndicesByPoint[boundaryDimension].value(pointId).size();
                if (candidateCount < smallestCandidateCount)
                {
                    seedPoint = pointId;
                    smallestCandidateCount = candidateCount;
                }
            }

            QSet<vtkIdType> nativePointSet;
            for (vtkIdType pointId : nativePointIds)
                nativePointSet.insert(pointId);
            for (int entityIndex :
                 entityIndicesByPoint[boundaryDimension].value(seedPoint))
            {
                if (entityIndex < 0 ||
                    entityIndex >= gridEntities[boundaryDimension].size())
                    continue;
                const FacetRef& candidate =
                    gridEntities[boundaryDimension].at(entityIndex);
                bool isSubset = true;
                for (vtkIdType pointId : candidate.pointIds)
                    isSubset = isSubset && nativePointSet.contains(pointId);
                if (isSubset)
                    matchingEntities.push_back(entityIndex);
            }
        }

        for (int entityIndex : matchingEntities)
        {
            if (entityIndex < 0 ||
                entityIndex >= gridEntities[boundaryDimension].size())
                continue;
            const FacetRef& ref = gridEntities[boundaryDimension].at(entityIndex);
            const MeshIdType entityKey =
                (static_cast<MeshIdType>(ref.cellId) << 4) |
                (static_cast<MeshIdType>(ref.localId) & 0xF);
            if (boundaryDimension == 2)
                set.faceKeys.push_back(entityKey);
            else
                set.edgeKeys.push_back(entityKey);
        }
    }

    QVector<MeshTagKey> emptyKeys;
    for (auto it = pick.tagSets.begin(); it != pick.tagSets.end(); ++it)
    {
        MeshTagSet& set = it.value();
        if (set.key.category.compare(QStringLiteral("SmeshBoundary"),
                                     Qt::CaseInsensitive) != 0)
            continue;
        normalizeMeshTagSet(set);
        if (set.pointIds.isEmpty())
        {
            emptyKeys.push_back(set.key);
            continue;
        }
        for (MeshIdType pointId : set.pointIds)
        {
            QVector<MeshTagKey>& tags = pick.pointIdToBoundaryTags[pointId];
            if (!tags.contains(set.key))
                tags.push_back(set.key);
        }
    }
    for (const MeshTagKey& key : emptyKeys)
        pick.tagSets.remove(key);
}

static void syncPickMapGroupingFromGrid(vtkUnstructuredGrid* grid)
{
    if (!grid)
        return;

    MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
    auto* regionCellData = grid->GetCellData()
        ? vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("src_part"))
        : nullptr;
    bool hasUsableRegionCellData = false;
    for (vtkIdType cid = 0; regionCellData && cid < regionCellData->GetNumberOfTuples(); ++cid)
    {
        if (regionCellData->GetValue(cid) > 0)
        {
            hasUsableRegionCellData = true;
            break;
        }
    }

    // IIIN snapshots omit src_part/GroupName. Recover the authoritative source
    // regions from mesh_map.json before rebuilding tags or the display panel.
    if (!hasUsableRegionCellData && grid->GetCellData())
    {
        auto restoredRegions = vtkSmartPointer<vtkIntArray>::New();
        restoredRegions->SetName("src_part");
        restoredRegions->SetNumberOfTuples(grid->GetNumberOfCells());
        restoredRegions->FillValue(0);
        auto restoredNames = vtkSmartPointer<vtkStringArray>::New();
        restoredNames->SetName("GroupName");
        restoredNames->SetNumberOfValues(grid->GetNumberOfCells());
        for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
        {
            const MeshTagSet& set = it.value();
            if (set.key.category.compare("REGION", Qt::CaseInsensitive) != 0 || set.key.id <= 0)
                continue;
            for (MeshIdType cid : set.cellIds)
            {
                if (cid < 0 || cid >= grid->GetNumberOfCells() ||
                    meshDisplayCellDimensionFast(grid, cid) != set.key.dim)
                    continue;
                restoredRegions->SetValue(cid, set.key.id);
                restoredNames->SetValue(cid, set.name.toStdString());
                hasUsableRegionCellData = true;
            }
        }
        if (hasUsableRegionCellData)
        {
            grid->GetCellData()->AddArray(restoredRegions);
            grid->GetCellData()->AddArray(restoredNames);
            regionCellData = restoredRegions;
        }
    }

    // Unlabeled VTK/SMESH grids still have one original domain. Do NOT
    // infer a second source group from default MATYPE/LAYER properties.
    if (!hasUsableRegionCellData &&
        pick.materialGroupCategory.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0 &&
        pick.excavationGroupCategory.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0)
    {
        int highestDim = -1;
        for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
        {
            highestDim = qMax(highestDim, meshDisplayCellDimensionFast(grid, cid));
            if (highestDim >= 3)
                break;
        }
        if (highestDim >= 2 && grid->GetCellData())
        {
            vtkNew<vtkIntArray> defaultRegion;
            defaultRegion->SetName("src_part");
            defaultRegion->SetNumberOfTuples(grid->GetNumberOfCells());
            defaultRegion->FillValue(0);
            for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
                if (meshDisplayCellDimensionFast(grid, cid) == highestDim)
                    defaultRegion->SetValue(cid, 1);
            grid->GetCellData()->RemoveArray("src_part");
            grid->GetCellData()->AddArray(defaultRegion);
            regionCellData = defaultRegion;
            hasUsableRegionCellData = true;
        }
    }

    int meshDim = -1;
    const vtkIdType nCells = grid->GetNumberOfCells();
    if (nCells <= 0)
        return;

    auto* dimArray = grid->GetCellData() ? grid->GetCellData()->GetArray("CELL_DIM") : nullptr;
    if (dimArray && dimArray->GetNumberOfTuples() == nCells)
    {
        double range[2];
        dimArray->GetRange(range);
        meshDim = static_cast<int>(range[1]);
    }
    else
    {
        for (vtkIdType cid = 0; cid < nCells; ++cid)
        {
            meshDim = qMax(meshDim, meshDisplayCellDimensionFast(grid, cid));
            if (meshDim >= 3)
                break;
        }
    }

    if (meshDim < 0)
        return;

           // meshDim 表示模型最高维度；MATYPE/LAYER 的 DomainKey.dim 不能全部使用 meshDim。
           // 混合网格中杆单元必须生成 dim=1，否则 MaterialManager/PickManager 无法把 lineGrid
           // 当作独立域进行高亮。
    pick.meshDim = meshDim;

    // The point table belongs to the current grid. Rebuild both directions
    // every time instead of retaining ids from a previously imported mesh.
    // SMESH writes node_id directly into the generated VTK, so no auxiliary
    // mesh-map file is needed for node picking and solver export.
    pick.nodeIdToPointId.clear();
    pick.pointIdToNodeId.clear();
    const vtkIdType nPoints = grid->GetNumberOfPoints();
    pick.nodeIdToPointId.reserve(nPoints);
    pick.pointIdToNodeId.reserve(nPoints);
    auto* nodeIdArr = grid->GetPointData()
        ? grid->GetPointData()->GetArray("node_id")
        : nullptr;
    for (vtkIdType pid = 0; pid < nPoints; ++pid)
    {
        const int nodeId = nodeIdArr && pid < nodeIdArr->GetNumberOfTuples()
            ? static_cast<int>(nodeIdArr->GetTuple1(pid))
            : static_cast<int>(pid + 1);
        if (nodeId <= 0)
            continue;
        pick.nodeIdToPointId.insert(nodeId, static_cast<int>(pid));
        pick.pointIdToNodeId.insert(static_cast<int>(pid), nodeId);
    }

    // 所有网格入口（INP、FLAC3D、VTK、工程恢复及重新分组）都在这里
    // 统一同步实际网格维度，避免求解模块读取到未初始化或过期的全局值。
    // A line-only model still has 2D/3D spatial coordinates. Publishing 1 here
    // makes load exporters fall into their 3D branch while IIIN remains 2D.
    int spatialDim=meshDim;
    if(meshDim==1)
    {
        double bounds[6];grid->GetBounds(bounds);
        spatialDim=std::abs(bounds[5]-bounds[4])>1.e-12?3:2;
    }
    PublicVariables::instance().set(PublicConstants::kMeshDimension, spatialDim, "mesh");

    QVector<MeshTagKey> removeKeys;

    for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
    {
        const MeshTagKey& key = it.key();

        const bool isMatype =
            key.category.compare("MATYPE", Qt::CaseInsensitive) == 0 ||
            key.category == QLatin1String(kOriginalMatypeCategory);

        const bool isLayer =
            key.category.compare("LAYER", Qt::CaseInsensitive) == 0;

        const bool isRegion =
            key.category.compare("REGION", Qt::CaseInsensitive) == 0;

        // Generated SMESH VTK files carry src_part and are authoritative.
        // IIIN project snapshots do not carry that extra array; in that case
        // retain REGION sets restored from mesh_map.json instead of deleting
        // the excavation grouping during project load.
        if (isMatype || isLayer || (isRegion && hasUsableRegionCellData))
            removeKeys.push_back(key);
    }

    for (const MeshTagKey& key : removeKeys)
        pick.tagSets.remove(key);

    pick.cellIdToDomainTags.clear();
    pick.cellIdToDomainTags.reserve(nCells);

    auto* matArr =
        vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("MATYPE"));
    auto* originalMatArr = grid->GetCellData()->GetArray(kOriginalMatypeCategory);

    auto* layArr =
        vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("LAYER"));
    auto* regionArr = regionCellData;
    auto* groupNameArr =
        vtkStringArray::SafeDownCast(grid->GetCellData()->GetAbstractArray("GroupName"));

    struct CellBucket
    {
        MeshTagKey key;
        QVector<MeshIdType> cellIds;
    };
    QHash<quint64, CellBucket> matBuckets;
    QHash<quint64, CellBucket> origMatBuckets;
    QHash<quint64, CellBucket> layBuckets;
    QHash<quint64, CellBucket> regBuckets;

    auto ensureTagKey = [&](const QString& category, int dim, int id, vtkIdType cid) -> MeshTagKey
    {
        MeshTagKey key;
        key.category = category;
        key.dim = dim;
        key.id = id;
        if (!pick.tagSets.contains(key))
        {
            MeshTagSet set;
            set.key = key;
            const bool isRegion = category.compare("REGION", Qt::CaseInsensitive) == 0;
            const QString groupName = isRegion && groupNameArr &&
                    cid < groupNameArr->GetNumberOfValues()
                ? QString::fromStdString(groupNameArr->GetValue(cid)).trimmed()
                : QString();
            const QString labelCategory = category == QLatin1String(kOriginalMatypeCategory)
                ? QStringLiteral("MATYPE") : category;
            const QString labelKey = QStringLiteral("%1/%2/%3").arg(labelCategory).arg(dim).arg(id);
            const QString savedLabel = pick.groupDisplayNames.value(labelKey).trimmed();
            set.name = !savedLabel.isEmpty() ? savedLabel
                : (groupName.isEmpty() ? QString("%1=%2").arg(category).arg(id) : groupName);
            set.source = "GridCellData";
            pick.tagSets.insert(key, set);
        }
        return key;
    };

    auto appendToBucket = [&](QHash<quint64, CellBucket>& buckets,
                              const QString& category,
                              int dim,
                              int id,
                              vtkIdType cid,
                              QVector<MeshTagKey>& cellTags)
    {
        const quint64 ckey = (static_cast<quint64>(dim) << 32) | static_cast<quint64>(static_cast<quint32>(id));
        auto it = buckets.find(ckey);
        if (it == buckets.end())
        {
            CellBucket b;
            b.key = ensureTagKey(category, dim, id, cid);
            it = buckets.insert(ckey, std::move(b));
        }
        it.value().cellIds.push_back(static_cast<MeshIdType>(cid));
        cellTags.push_back(it.value().key);
    };

    auto* dimArr = grid->GetCellData() ? grid->GetCellData()->GetArray("CELL_DIM") : nullptr;
    auto* ketypeArr = grid->GetCellData() ? grid->GetCellData()->GetArray("KETYPE") : nullptr;

    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        int cellDim = 0;
        if (dimArr)
            cellDim = meshDisplayTuple1i(dimArr, cid, 0);
        else if (ketypeArr)
            cellDim = meshDisplayDimFromKetype(meshDisplayTuple1i(ketypeArr, cid, 0));
        else
            cellDim = meshDisplayCellDimensionFast(grid, cid);

        if (cellDim <= 0)
            continue;

        const int mat = matArr ? matArr->GetValue(cid) : 0;
        const int lay = layArr ? layArr->GetValue(cid) : 0;
        const int region = regionArr ? regionArr->GetValue(cid) : 0;

        auto& tags = pick.cellIdToDomainTags[static_cast<MeshIdType>(cid)];
        tags.reserve(3);

        if (mat > 0)
            appendToBucket(matBuckets, QStringLiteral("MATYPE"), cellDim, mat, cid, tags);
        if (originalMatArr && cellDim == meshDim && cid < originalMatArr->GetNumberOfTuples())
        {
            const int original = static_cast<int>(originalMatArr->GetTuple1(cid));
            if (original > 0)
                appendToBucket(origMatBuckets, QLatin1String(kOriginalMatypeCategory), cellDim, original, cid, tags);
        }
        if (lay != 0)
            appendToBucket(layBuckets, QStringLiteral("LAYER"), cellDim, lay, cid, tags);
        if (region > 0)
            appendToBucket(regBuckets, QStringLiteral("REGION"), cellDim, region, cid, tags);
    }

    auto flushBuckets = [&](QHash<quint64, CellBucket>& buckets)
    {
        for (auto it = buckets.begin(); it != buckets.end(); ++it)
        {
            auto& targetIds = pick.tagSets[it.value().key].cellIds;
            const auto& srcIds = it.value().cellIds;
            targetIds.reserve(targetIds.size() + srcIds.size());
            for (MeshIdType cid : srcIds)
                targetIds.push_back(cid);
        }
    };
    flushBuckets(matBuckets);
    flushBuckets(origMatBuckets);
    flushBuckets(layBuckets);
    flushBuckets(regBuckets);

    // 保留并重建已有 Physical / Selection 域标签的 cellId -> tags 反查，
    // 同时刷新 transient SELECTION_GROUP 单元标量数组供“按自定义网格组”着色使用。
    vtkNew<vtkIntArray> selectionScalarArr;
    selectionScalarArr->SetName("SELECTION_GROUP");
    selectionScalarArr->SetNumberOfTuples(nCells);
    selectionScalarArr->FillValue(0);

    for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
    {
        const MeshTagSet& set = it.value();

        if (set.stale || set.cellIds.isEmpty())
            continue;

        const bool isMatype =
            set.key.category.compare("MATYPE", Qt::CaseInsensitive) == 0 ||
            set.key.category == QLatin1String(kOriginalMatypeCategory);
        const bool isLayer =
            set.key.category.compare("LAYER", Qt::CaseInsensitive) == 0;
        const bool isRegion =
            set.key.category.compare("REGION", Qt::CaseInsensitive) == 0;

        if (isMatype || isLayer || isRegion)
            continue;

        if (set.key.dim != pick.meshDim)
            continue;

        const bool isSelection =
            set.key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0;
        const MeshTagKey key = set.key;
        for (MeshIdType cid : set.cellIds)
        {
            if (cid < 0 || cid >= nCells)
                continue;
            auto& tags = pick.cellIdToDomainTags[cid];
            if (!tags.contains(key))
                tags.push_back(key);
            if (isSelection && set.key.id > selectionScalarArr->GetValue(cid))
                selectionScalarArr->SetValue(cid, set.key.id);
        }
    }

    if (grid->GetCellData())
    {
        grid->GetCellData()->RemoveArray("SELECTION_GROUP");
        grid->GetCellData()->AddArray(selectionScalarArr);
    }

    // Restore SMESH's native point/edge/face boundary regions carried by VTK.
    // They intentionally remain distinct from imported Physical groups internally.
    rebuildSmeshBoundaryTagSets(pick, grid, meshDim);

    MeshGridIO::instance().finalizeMeshMapChange(false);
}

vtkSmartPointer<vtkUnstructuredGrid> MeshModuleController::getVtkUnstructuredGridSolid()
{
    return m_previewSurfaceGrid;
}

vtkSmartPointer<vtkUnstructuredGrid> MeshModuleController::getVtkUnstructuredGridLine()
{
    return m_previewLineGrid;
}

bool MeshModuleController::autoGroupingBySpatialBins(int binCount, const QString& targetArrayName,
                                                     int startValue, const QString& groupPrefix,
                                                     QString* errMsg)
{
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0)
    {
        if (errMsg)
            *errMsg = QString("当前没有可分组的网格");
        return false;
    }
    if (binCount < 2)
    {
        if (errMsg)
            *errMsg = QString("自动分组数至少为 2");
        return false;
    }
    const bool targetIsMatype = targetArrayName.compare("MATYPE", Qt::CaseInsensitive) == 0;
    if ((targetIsMatype && startValue < FIRST_AUTO_MATYPE) ||
        (!targetIsMatype && startValue <= 0))
    {
        if (errMsg && targetIsMatype)
            *errMsg = QStringLiteral(
                "自动材料分组必须从编号 3 或更大编号开始；编号 1 不参加计算，编号 2 固定按线弹性处理");
        else if (errMsg)
            *errMsg = QString("起始编号必须大于 0");
        return false;
    }
    if (targetIsMatype && startValue + binCount - 1 > MAX_SOLVER_MATYPE)
    {
        if (errMsg)
        {
            *errMsg = QStringLiteral("自动分组后的材料编号不能超过 300，请减小起始编号或分组数量");
        }
        return false;
    }
    if (targetArrayName.trimmed().isEmpty())
    {
        if (errMsg)
            *errMsg = QString("目标分组字段不能为空");
        return false;
    }

    const vtkIdType nCells = m_importedGrid->GetNumberOfCells();
    struct CellCenter
    {
        vtkIdType cid;
        double x;
        double y;
        double z;
    };
    QVector<CellCenter> centers;
    centers.reserve((int)nCells);

    double minV[3] = {std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
                      std::numeric_limits<double>::max()};
    double maxV[3] = {-std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                      -std::numeric_limits<double>::max()};

    int highestDimension = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        highestDimension = qMax(highestDimension, meshDisplayCellDimensionFast(m_importedGrid, cid));
        if (highestDimension >= 3)
            break;
    }
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if (highestDimension < 2 || meshDisplayCellDimensionFast(m_importedGrid, cid) != highestDimension)
            continue;
        double b[6] = {0, 0, 0, 0, 0, 0};
        m_importedGrid->GetCellBounds(cid, b);
        const double cx = CENTER_FACTOR * (b[0] + b[1]);
        const double cy = CENTER_FACTOR * (b[2] + b[3]);
        const double cz = CENTER_FACTOR * (b[4] + b[5]);
        minV[0] = std::min(minV[0], cx);
        minV[1] = std::min(minV[1], cy);
        minV[2] = std::min(minV[2], cz);
        maxV[0] = std::max(maxV[0], cx);
        maxV[1] = std::max(maxV[1], cy);
        maxV[2] = std::max(maxV[2], cz);
        centers.push_back({cid, cx, cy, cz});
    }

    if (centers.isEmpty())
    {
        if (errMsg)
            *errMsg = QString("无法读取单元中心，自动分组失败");
        return false;
    }

    const double span[3] = {maxV[0] - minV[0], maxV[1] - minV[1], maxV[2] - minV[2]};
    int axis = 0;
    if (span[1] > span[axis])
        axis = 1;
    if (span[2] > span[axis])
        axis = 2;

           // 业务上「填筑层」更关注高程分层：优先按 Z 方向划分。
           // 若 Z 跨度近乎为 0（例如二维工况），再回退到最大跨度方向。
    if (targetArrayName.compare("LAYER", Qt::CaseInsensitive) == 0)
    {
        constexpr double kEps = 1e-12;
        if (span[2] > kEps)
            axis = 2;
    }

    const bool physicalTarget = targetArrayName.compare(QStringLiteral("Physical"), Qt::CaseInsensitive) == 0;
    const QString arrayName = targetArrayName.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0
        ? QStringLiteral("src_part") : targetArrayName;
    auto* targetArr = physicalTarget ? nullptr : vtkIntArray::SafeDownCast(
        m_importedGrid->GetCellData()->GetArray(arrayName.toUtf8().constData()));
    if (!targetArr && !physicalTarget)
    {
        auto newArr = vtkSmartPointer<vtkIntArray>::New();
        newArr->SetName(arrayName.toUtf8().constData());
        newArr->SetNumberOfComponents(1);
        newArr->SetNumberOfTuples(nCells);
        newArr->FillComponent(0, 0);
        m_importedGrid->GetCellData()->AddArray(newArr);
        targetArr = newArr;
    }

           // 使用“按主轴排序后的等数量分箱”（quantile
           // binning），避免仅按跨度均分导致某些组过密/过疏。
    std::sort(centers.begin(), centers.end(),
              [axis](const CellCenter& a, const CellCenter& b)
              {
                  const double av = (axis == 0 ? a.x : (axis == 1 ? a.y : a.z));
                  const double bv = (axis == 0 ? b.x : (axis == 1 ? b.y : b.z));
                  if (av == bv)
                      return a.cid < b.cid;
                  return av < bv;
              });

    const int n = centers.size();
    auto* original = targetArrayName.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0
        ? m_importedGrid->GetCellData()->GetArray(kOriginalMatypeCategory) : nullptr;
    for (int i = 0; i < n; ++i)
    {
        int bin = (i * binCount) / n;
        if (bin >= binCount)
            bin = binCount - 1;
        if (bin < 0)
            bin = 0;

        const int targetValue = startValue + bin;
        const vtkIdType cid = centers[i].cid;
        if (targetArr) targetArr->SetValue(cid, targetValue);
        if (original && cid < original->GetNumberOfTuples())
            original->SetTuple1(cid, targetValue);
    }

    if (targetArr)
    {
        targetArr->Modified();
        m_importedGrid->GetCellData()->Modified();
        m_importedGrid->Modified();
        if (targetArrayName.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0 ||
            targetArrayName.compare(QStringLiteral("LAYER"), Qt::CaseInsensitive) == 0)
        {
            markGridModifiedFromDatSource();
        }
    }
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        const int dim = highestDimension;
        if (physicalTarget)
        {
            QVector<MeshTagKey> keysToRemove;
            for (auto it = pick.tagSets.constBegin(); it != pick.tagSets.constEnd(); ++it)
                if (it.key().dim == dim &&
                    it.key().category.compare(QStringLiteral("Physical"), Qt::CaseInsensitive) == 0)
                    keysToRemove.push_back(it.key());
            for (const MeshTagKey& key : keysToRemove) pick.tagSets.remove(key);
            for (int i = 0; i < n; ++i)
            {
                const int value = startValue + (i * binCount) / n;
                const MeshTagKey key{QStringLiteral("Physical"), dim, value};
                MeshTagSet& set = pick.tagSets[key];
                set.key = key;
                set.source = QStringLiteral("SpatialBinGrouping");
                set.name = QStringLiteral("%1_%2").arg(groupPrefix).arg(value);
                set.cellIds.push_back(centers.at(i).cid);
            }
        }
        for (int i = 0; i < binCount; ++i)
        {
            const int value = startValue + i;
            pick.groupDisplayNames[QStringLiteral("%1/%2/%3")
                .arg(targetArrayName.toUpper()).arg(dim).arg(value)] =
                QStringLiteral("%1_%2").arg(groupPrefix).arg(value);
        }
        MeshGridIO::instance().finalizeMeshMapChange(physicalTarget);
        if (physicalTarget) m_importedGrid->Modified();
    }
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid();
    return true;
}

bool MeshModuleController::groupByCoordinateRange(double xmin, double xmax, double ymin,
                                                  double ymax, double zmin, double zmax,
                                                  const QString& targetArrayName, int value,
                                                  const QString& groupName, QString* errMsg)
{
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0)
    {
        if (errMsg)
            *errMsg = QString("当前没有可分组的网格");
        return false;
    }
    const bool targetIsLayer = targetArrayName.compare("LAYER", Qt::CaseInsensitive) == 0;
    const bool targetIsMatype = targetArrayName.compare("MATYPE", Qt::CaseInsensitive) == 0;
    if ((targetIsLayer && value == 0) ||
        (targetIsMatype && value < FIRST_AUTO_MATYPE) ||
        (!targetIsLayer && !targetIsMatype && value <= 0))
    {
        if (errMsg && targetIsMatype)
            *errMsg = QStringLiteral(
                "新建材料分组编号必须大于等于 3；编号 1 不参加计算，编号 2 仅兼容旧数据");
        else if (errMsg)
            *errMsg = targetIsLayer ? QString("LAYER 分组编号不能为 0")
                                    : QString("分组编号必须大于 0");
        return false;
    }
    if (targetIsMatype && value > MAX_SOLVER_MATYPE)
    {
        if (errMsg)
            *errMsg = QStringLiteral("材料分组编号不能超过 300");
        return false;
    }
    if (targetArrayName.trimmed().isEmpty())
    {
        if (errMsg)
            *errMsg = QString("目标分组字段不能为空");
        return false;
    }

    if (xmin > xmax)
        std::swap(xmin, xmax);
    if (ymin > ymax)
        std::swap(ymin, ymax);
    if (zmin > zmax)
        std::swap(zmin, zmax);

    const vtkIdType nCells = m_importedGrid->GetNumberOfCells();
    const bool physicalTarget = targetArrayName.compare(QStringLiteral("Physical"), Qt::CaseInsensitive) == 0;
    const QString arrayName = targetArrayName.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0
        ? QStringLiteral("src_part") : targetArrayName;
    auto* targetArr = physicalTarget ? nullptr : vtkIntArray::SafeDownCast(
        m_importedGrid->GetCellData()->GetArray(arrayName.toUtf8().constData()));
    if (!targetArr && !physicalTarget)
    {
        auto newArr = vtkSmartPointer<vtkIntArray>::New();
        newArr->SetName(arrayName.toUtf8().constData());
        newArr->SetNumberOfComponents(1);
        newArr->SetNumberOfTuples(nCells);
        newArr->FillComponent(0, 0);
        m_importedGrid->GetCellData()->AddArray(newArr);
        targetArr = newArr;
    }

    int highestDimension = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        highestDimension = qMax(highestDimension, meshDisplayCellDimensionFast(m_importedGrid, cid));
        if (highestDimension >= 3)
            break;
    }
    int changed = 0;
    QVector<MeshIdType> matchedIds;
    auto* original = targetIsMatype ? m_importedGrid->GetCellData()->GetArray(kOriginalMatypeCategory) : nullptr;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if (highestDimension < 2 || meshDisplayCellDimensionFast(m_importedGrid, cid) != highestDimension)
            continue;
        double b[6] = {0, 0, 0, 0, 0, 0};
        m_importedGrid->GetCellBounds(cid, b);
        const double cx = CENTER_FACTOR * (b[0] + b[1]);
        const double cy = CENTER_FACTOR * (b[2] + b[3]);
        const double cz = CENTER_FACTOR * (b[4] + b[5]);
        if (cx >= xmin && cx <= xmax && cy >= ymin && cy <= ymax && cz >= zmin && cz <= zmax)
        {
            if (targetArr) targetArr->SetValue(cid, value);
            if (original && cid < original->GetNumberOfTuples())
                original->SetTuple1(cid, value);
            matchedIds.push_back(cid);
            ++changed;
        }
    }

    if (changed == 0)
    {
        if (errMsg)
            *errMsg = QString("范围内没有命中任何单元");
        return false;
    }

    if (physicalTarget)
        return assignSelectedCellsToGroup(matchedIds, QStringLiteral("Physical"), value, groupName, errMsg);
    if (targetIsMatype || targetIsLayer)
        markGridModifiedFromDatSource();
    targetArr->Modified();
    m_importedGrid->GetCellData()->Modified();
    m_importedGrid->Modified();
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        pick.groupDisplayNames[QStringLiteral("%1/%2/%3")
            .arg(targetArrayName.toUpper()).arg(highestDimension).arg(value)] = groupName.trimmed();
        MeshGridIO::instance().finalizeMeshMapChange(false);
    }
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid();
    return true;
}

bool MeshModuleController::assignSelectedCellsToGroup(
    const QVector<MeshIdType>& cellIds, const QString& attribute, int groupId,
    const QString& displayName, QString* errMsg)
{
    const auto fail = [&](const QString& message) {
        if (errMsg) *errMsg = message;
        return false;
    };
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() == 0)
        return fail(QStringLiteral("请先导入或生成网格。"));
    const QString field = attribute.trimmed().toUpper();
    const bool sourceRegion = field == QStringLiteral("REGION");
    const bool sourcePhysical = field == QStringLiteral("PHYSICAL");
    if (field != QStringLiteral("MATYPE") && field != QStringLiteral("LAYER")
        && !sourceRegion && !sourcePhysical)
        return fail(QStringLiteral("不支持的网格分组类别。"));
    if ((sourceRegion || sourcePhysical) && (groupId <= 0 || groupId > 1000000))
        return fail(QStringLiteral("原始区域编号必须在 1 至 1000000 之间。"));
    if (field == QStringLiteral("MATYPE") && (groupId < 3 || groupId > MAX_SOLVER_MATYPE))
        return fail(QStringLiteral("新材料编号只能使用 3 至 300；1/2 为求解器保留编号。"));
    if (field == QStringLiteral("LAYER") && (groupId < 1 || groupId > 1000000))
        return fail(QStringLiteral("施工层号必须是 1 至 1000000；杆单元的负安装级次不可在此修改。"));
    if (cellIds.isEmpty())
        return fail(QStringLiteral("请先点选网格单元，或选择已有分组。"));

    const vtkIdType nCells = m_importedGrid->GetNumberOfCells();
    QSet<vtkIdType> uniqueIds;
    int meshDim = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        meshDim = qMax(meshDim, meshDisplayCellDimensionFast(m_importedGrid, cid));
        if (meshDim >= 3)
            break;
    }
    // Preflight the ENTIRE edit: no partial writes, and never edit rod cells.
    for (MeshIdType raw : cellIds)
    {
        if (raw < 0 || raw >= nCells)
            return fail(QStringLiteral("选区包含过期单元编号，请重新选择。"));
        const int cellDim = meshDisplayCellDimensionFast(m_importedGrid, static_cast<vtkIdType>(raw));
        if (cellDim != meshDim || meshDim < 2)
            return fail(QStringLiteral("选区包含杆单元或非最高维单元，请改选土体面/体单元。"));
        uniqueIds.insert(static_cast<vtkIdType>(raw));
    }
    // Physical source domains are stored as tag sets rather than as an
    // arbitrary solver CellData attribute. Change ONLY top-dimensional
    // Physical memberships; boundary Physical tags are independent.
    if (sourcePhysical)
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        QVector<MeshTagKey> emptyKeys;
        for (auto it = pick.tagSets.begin(); it != pick.tagSets.end(); ++it)
        {
            if (it.key().category.compare(QStringLiteral("Physical"), Qt::CaseInsensitive) != 0
                || it.key().dim != meshDim) continue;
            QVector<MeshIdType>& members = it.value().cellIds;
            members.erase(std::remove_if(members.begin(), members.end(),
                [&uniqueIds](MeshIdType id) { return uniqueIds.contains(static_cast<vtkIdType>(id)); }),
                members.end());
            if (members.isEmpty()) emptyKeys.push_back(it.key());
        }
        for (const MeshTagKey& key : emptyKeys) pick.tagSets.remove(key);
        const MeshTagKey key{QStringLiteral("Physical"), meshDim, groupId};
        MeshTagSet& targetSet = pick.tagSets[key];
        targetSet.key = key;
        targetSet.source = QStringLiteral("ManualDomainGrouping");
        if (!displayName.trimmed().isEmpty()) targetSet.name = displayName.trimmed();
        if (targetSet.name.isEmpty()) targetSet.name = QStringLiteral("区域 %1").arg(groupId);
        for (vtkIdType cid : uniqueIds) targetSet.cellIds.push_back(cid);
        // Business pages cache the mesh mtime when rebuilding their region UI.
        m_importedGrid->Modified();
        MeshGridIO::instance().finalizeMeshMapChange(true);
        syncPickMapGroupingFromGrid(m_importedGrid);
        // Ensure newly assigned/split group IDs stay visible under custom filter and show group colors.
        if (PublicVariables::instance().get(QStringLiteral("mesh.display.filter.custom")).toBool())
        {
            const QString filterKey = QStringLiteral("mesh.display.filter.region.checked");
            QString cur = PublicVariables::instance().get(filterKey).toString();
            QStringList parts = cur.split(',', Qt::SkipEmptyParts);
            if (!parts.contains(QString::number(groupId)))
            {
                parts << QString::number(groupId);
                PublicVariables::instance().set(filterKey, parts.join(','), QStringLiteral("project_dir"));
            }
        }
        if (PublicVariables::instance().get(QStringLiteral("mesh.display.color.mode")).toInt() == 0)
            PublicVariables::instance().set(QStringLiteral("mesh.display.color.mode"), 5, QStringLiteral("project_dir"));
        displayCurrentGrid();
        return true;
    }

    auto* cd = m_importedGrid->GetCellData();
    const QString arrayName = sourceRegion ? QStringLiteral("src_part") : field;
    vtkDataArray* existing = cd ? cd->GetArray(arrayName.toUtf8().constData()) : nullptr;
    if (sourceRegion && !existing && cd)
    {
        // Legacy source-region tags can exist only in mesh_map.json. Restore
        // all existing memberships before editing a subset, otherwise the
        // untouched cells would accidentally become REGION=0.
        vtkNew<vtkIntArray> recovered;
        recovered->SetName("src_part");
        recovered->SetNumberOfTuples(nCells);
        recovered->FillValue(0);
        const MshPickMap& current = MeshGridIO::instance().getMeshMapRef();
        for (auto it = current.tagSets.constBegin(); it != current.tagSets.constEnd(); ++it)
        {
            if (it.key().category.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) != 0)
                continue;
            for (MeshIdType id : it.value().cellIds)
                if (id >= 0 && id < nCells)
                    recovered->SetValue(id, it.key().id);
        }
        cd->AddArray(recovered);
        existing = cd->GetArray("src_part");
    }
    if (!cd)
        return fail(QStringLiteral("网格缺少单元属性表。"));
    auto* target = vtkIntArray::SafeDownCast(existing);
    if (!target || target->GetNumberOfTuples() != nCells)
    {
        vtkNew<vtkIntArray> converted;
        converted->SetName(arrayName.toUtf8().constData());
        converted->SetNumberOfTuples(nCells);
        for (vtkIdType cid = 0; cid < nCells; ++cid)
            converted->SetValue(cid, existing && cid < existing->GetNumberOfTuples()
                                         ? static_cast<int>(existing->GetTuple1(cid)) : 0);
        cd->RemoveArray(arrayName.toUtf8().constData());
        cd->AddArray(converted);
        target = vtkIntArray::SafeDownCast(cd->GetArray(arrayName.toUtf8().constData()));
    }
    if (!target)
        return fail(QStringLiteral("无法创建目标单元属性。"));
    auto* original = field == QStringLiteral("MATYPE") ? cd->GetArray(kOriginalMatypeCategory) : nullptr;
    for (vtkIdType cid : uniqueIds)
    {
        target->SetValue(cid, groupId);
        if (original && cid < original->GetNumberOfTuples())
            original->SetTuple1(cid, groupId);
    }
    target->Modified();
    cd->Modified();
    m_importedGrid->Modified();
    if (field == QStringLiteral("MATYPE") || field == QStringLiteral("LAYER"))
        markGridModifiedFromDatSource();
    // Only this attribute changes: GroupName is not a solver grouping field.
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        const QString key = QStringLiteral("%1/%2/%3")
            .arg(sourceRegion ? QStringLiteral("REGION") : field).arg(meshDim).arg(groupId);
        if (!displayName.trimmed().isEmpty())
            pick.groupDisplayNames.insert(key, displayName.trimmed());
        MeshGridIO::instance().finalizeMeshMapChange(false);
    }
    syncPickMapGroupingFromGrid(m_importedGrid);
    if (PublicVariables::instance().get(QStringLiteral("mesh.display.filter.custom")).toBool())
    {
        const QString filterKey = sourceRegion
            ? QStringLiteral("mesh.display.filter.region.checked")
            : (field == QStringLiteral("LAYER")
                   ? QStringLiteral("mesh.display.filter.layer.checked")
                   : QStringLiteral("mesh.display.filter.matype.checked"));
        QString cur = PublicVariables::instance().get(filterKey).toString();
        QStringList parts = cur.split(',', Qt::SkipEmptyParts);
        if (!parts.contains(QString::number(groupId)))
        {
            parts << QString::number(groupId);
            PublicVariables::instance().set(filterKey, parts.join(','), QStringLiteral("project_dir"));
        }
    }
    if (PublicVariables::instance().get(QStringLiteral("mesh.display.color.mode")).toInt() == 0)
    {
        const int mode = sourceRegion ? 5 : (field == QStringLiteral("LAYER") ? 4 : 3);
        PublicVariables::instance().set(QStringLiteral("mesh.display.color.mode"), mode, QStringLiteral("project_dir"));
    }
    displayCurrentGrid();
    return true;
}

QVector<MeshTagSet> MeshModuleController::selectionTagSets(bool includeStale) const
{
    QVector<MeshTagSet> out;
    const MshPickMap& map = MeshGridIO::instance().getMeshMapRef();
    for (auto it = map.tagSets.constBegin(); it != map.tagSets.constEnd(); ++it)
    {
        const MeshTagSet& set = it.value();
        if (set.key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) != 0)
            continue;
        if (!includeStale && (set.stale || set.cellIds.isEmpty()))
            continue;
        out.push_back(set);
    }
    std::sort(out.begin(), out.end(), [](const MeshTagSet& a, const MeshTagSet& b)
    {
        if (a.key.id != b.key.id)
            return a.key.id < b.key.id;
        return a.key.dim < b.key.dim;
    });
    return out;
}

struct CarvedSelectionProvenance
{
    bool valid = false;
    QString category;
    int dim = 0;
    int carvedId = 0;
    int prevId = 0;
};

static CarvedSelectionProvenance parseCarvedSelectionSource(const QString& source)
{
    CarvedSelectionProvenance out;
    if (!source.startsWith(QStringLiteral("ManualCarved:")))
        return out;
    const QStringList parts = source.split(QLatin1Char(':'));
    if (parts.size() != 5)
        return out;
    bool okDim = false, okCarved = false, okPrev = false;
    const QString cat = parts.at(1).trimmed();
    const int dim = parts.at(2).toInt(&okDim);
    const int carvedId = parts.at(3).toInt(&okCarved);
    const int prevId = parts.at(4).toInt(&okPrev);
    if (cat.isEmpty() || !okDim || !okCarved || !okPrev || dim < 2 || carvedId <= 0)
        return out;
    out.valid = true;
    out.category = cat;
    out.dim = dim;
    out.carvedId = carvedId;
    out.prevId = prevId;
    return out;
}

static int findMajoritySourceGroupId(vtkUnstructuredGrid* grid,
                                     const MshPickMap& pick,
                                     const QString& category,
                                     int dim,
                                     const QVector<MeshIdType>& cellIds)
{
    if (!grid || cellIds.isEmpty())
        return 0;
    QHash<int, int> counts;
    const vtkIdType nCells = grid->GetNumberOfCells();
    if (category.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0)
    {
        auto* arr = grid->GetCellData()
            ? vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("src_part"))
            : nullptr;
        if (arr && arr->GetNumberOfTuples() == nCells)
        {
            for (MeshIdType cid : cellIds)
            {
                if (cid >= 0 && cid < nCells)
                {
                    const int v = arr->GetValue(static_cast<vtkIdType>(cid));
                    if (v > 0)
                        counts[v] += 1;
                }
            }
        }
    }
    else if (category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0)
    {
        auto* arr = grid->GetCellData()
            ? vtkIntArray::SafeDownCast(grid->GetCellData()->GetArray("MATYPE"))
            : nullptr;
        if (arr && arr->GetNumberOfTuples() == nCells)
        {
            for (MeshIdType cid : cellIds)
            {
                if (cid >= 0 && cid < nCells)
                {
                    const int v = arr->GetValue(static_cast<vtkIdType>(cid));
                    if (v > 0)
                        counts[v] += 1;
                }
            }
        }
    }
    if (counts.isEmpty())
    {
        // Fallback to cellIdToDomainTags (covers Physical and legacy REGION tags)
        for (MeshIdType cid : cellIds)
        {
            const auto it = pick.cellIdToDomainTags.constFind(cid);
            if (it == pick.cellIdToDomainTags.constEnd())
                continue;
            for (const MeshTagKey& k : it.value())
            {
                if (k.category.compare(category, Qt::CaseInsensitive) == 0 && k.dim == dim && k.id > 0)
                {
                    counts[k.id] += 1;
                    break;
                }
            }
        }
    }
    int bestId = 0;
    int bestCount = 0;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
    {
        if (it.value() > bestCount || (it.value() == bestCount && it.key() < bestId))
        {
            bestCount = it.value();
            bestId = it.key();
        }
    }
    return bestId;
}

bool MeshModuleController::saveSelectionGroup(int id, const QString& name,
                                              const QVector<MeshIdType>& cellIds,
                                              const QString& colorHex,
                                              bool carveFromSourceRegion,
                                              int* outId,
                                              QString* errMsg)
{
    const auto fail = [&](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0)
        return fail(QStringLiteral("请先导入或生成网格。"));
    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty())
        return fail(QStringLiteral("请输入网格组名称。"));
    if (cellIds.isEmpty())
        return fail(QStringLiteral("请先在视图中选择网格单元。"));

    const vtkIdType nCells = m_importedGrid->GetNumberOfCells();
    int meshDim = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        meshDim = qMax(meshDim, meshDisplayCellDimensionFast(m_importedGrid, cid));
        if (meshDim >= 3)
            break;
    }
    if (meshDim < 2)
        return fail(QStringLiteral("当前网格不包含可分组的二维/三维单元。"));

    QVector<MeshIdType> cleanIds;
    cleanIds.reserve(cellIds.size());
    QSet<vtkIdType> uniqueIds;
    double bounds[6] = {
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()
    };
    bool hasBounds = false;
    for (MeshIdType raw : cellIds)
    {
        if (raw < 0 || raw >= nCells)
            return fail(QStringLiteral("选区包含过期单元编号，请重新选择。"));
        const vtkIdType cid = static_cast<vtkIdType>(raw);
        if (meshDisplayCellDimensionFast(m_importedGrid, cid) != meshDim)
            return fail(QStringLiteral("选区包含杆单元或非最高维单元，请改选实体/面单元。"));
        if (uniqueIds.contains(cid))
            continue;
        uniqueIds.insert(cid);
        cleanIds.push_back(raw);
        double cb[6] = {0, 0, 0, 0, 0, 0};
        m_importedGrid->GetCellBounds(cid, cb);
        bounds[0] = std::min(bounds[0], cb[0]);
        bounds[1] = std::max(bounds[1], cb[1]);
        bounds[2] = std::min(bounds[2], cb[2]);
        bounds[3] = std::max(bounds[3], cb[3]);
        bounds[4] = std::min(bounds[4], cb[4]);
        bounds[5] = std::max(bounds[5], cb[5]);
        hasBounds = true;
    }
    if (cleanIds.isEmpty())
        return fail(QStringLiteral("请先在视图中选择网格单元。"));
    std::sort(cleanIds.begin(), cleanIds.end());

    const int dim = qMax(2, meshDim);
    CarvedSelectionProvenance existingCarved;
    QVector<MeshIdType> prevSelectionCells;
    if (id > 0)
    {
        const MshPickMap& currentMap = MeshGridIO::instance().getMeshMapRef();
        for (int d = 2; d <= 3; ++d)
        {
            const auto it = currentMap.tagSets.constFind(MeshTagKey{QStringLiteral("Selection"), d, id});
            if (it != currentMap.tagSets.constEnd())
            {
                existingCarved = parseCarvedSelectionSource(it.value().source);
                prevSelectionCells = it.value().cellIds;
                break;
            }
        }
    }

    QString selectionSource = QStringLiteral("Manual");
    if (carveFromSourceRegion || existingCarved.valid)
    {
        QString sourceCat = existingCarved.valid
            ? existingCarved.category
            : domainCategoryForUse(MeshDomainUse::MaterialRegion);
        if (sourceCat == QLatin1String(kOriginalMatypeCategory))
            sourceCat = QStringLiteral("MATYPE");
        const bool supportedCat =
            sourceCat.compare(QStringLiteral("REGION"), Qt::CaseInsensitive) == 0 ||
            sourceCat.compare(QStringLiteral("Physical"), Qt::CaseInsensitive) == 0 ||
            sourceCat.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0;
        if (supportedCat)
        {
            const MshPickMap& currentMap = MeshGridIO::instance().getMeshMapRef();
            int targetSourceId = 0;
            int prevSourceId = 0;
            if (existingCarved.valid)
            {
                targetSourceId = existingCarved.carvedId;
                prevSourceId = existingCarved.prevId;
                // Restore cells that were removed from this carved group back to prevSourceId
                if (prevSourceId > 0)
                {
                    QVector<MeshIdType> removedIds;
                    const MeshTagKey carvedKey{sourceCat, dim, targetSourceId};
                    const QVector<MeshIdType> currentCarvedCells =
                        currentMap.tagSets.value(carvedKey).cellIds;
                    for (MeshIdType oldCid : currentCarvedCells)
                    {
                        if (!uniqueIds.contains(static_cast<vtkIdType>(oldCid)))
                            removedIds.push_back(oldCid);
                    }
                    if (!removedIds.isEmpty())
                    {
                        if (sourceCat.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0 &&
                            prevSourceId < FIRST_AUTO_MATYPE)
                        {
                            auto* matArr = vtkIntArray::SafeDownCast(
                                m_importedGrid->GetCellData()->GetArray("MATYPE"));
                            auto* origArr = m_importedGrid->GetCellData()->GetArray(kOriginalMatypeCategory);
                            if (matArr)
                            {
                                for (MeshIdType cid : removedIds)
                                {
                                    if (cid >= 0 && cid < nCells)
                                    {
                                        matArr->SetValue(static_cast<vtkIdType>(cid), prevSourceId);
                                        if (origArr && cid < origArr->GetNumberOfTuples())
                                            origArr->SetTuple1(static_cast<vtkIdType>(cid), prevSourceId);
                                    }
                                }
                                matArr->Modified();
                                m_importedGrid->GetCellData()->Modified();
                                m_importedGrid->Modified();
                                markGridModifiedFromDatSource();
                            }
                        }
                        else
                        {
                            assignSelectedCellsToGroup(removedIds, sourceCat, prevSourceId, QString(), nullptr);
                        }
                    }
                }
            }
            else
            {
                prevSourceId = findMajoritySourceGroupId(m_importedGrid, currentMap, sourceCat, dim, cleanIds);
                QSet<int> usedSourceIds;
                for (auto it = currentMap.tagSets.constBegin(); it != currentMap.tagSets.constEnd(); ++it)
                {
                    if (it.key().category.compare(sourceCat, Qt::CaseInsensitive) == 0 &&
                        it.key().dim == dim && !it.value().cellIds.isEmpty())
                    {
                        usedSourceIds.insert(it.key().id);
                    }
                }
                const bool isMatype = sourceCat.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0;
                targetSourceId = isMatype ? FIRST_AUTO_MATYPE : 1;
                while (usedSourceIds.contains(targetSourceId))
                    ++targetSourceId;
                if (isMatype && targetSourceId > MAX_SOLVER_MATYPE)
                    return fail(QStringLiteral("可用材料分组编号已达上限 (300)，无法继续剥离。"));
            }

            if (!assignSelectedCellsToGroup(cleanIds, sourceCat, targetSourceId, trimmedName, errMsg))
                return false;
            selectionSource = QStringLiteral("ManualCarved:%1:%2:%3:%4")
                                  .arg(sourceCat)
                                  .arg(dim)
                                  .arg(targetSourceId)
                                  .arg(prevSourceId);
        }
    }

    int finalId = id;
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        if (finalId <= 0)
        {
            finalId = 1;
            while (pick.tagSets.contains(MeshTagKey{QStringLiteral("Selection"), dim, finalId}))
                ++finalId;
        }
        else
        {
            // Remove any stale or old-dimension entry with the same Selection ID.
            for (int d = 2; d <= 3; ++d)
            {
                if (d != dim)
                    pick.tagSets.remove(MeshTagKey{QStringLiteral("Selection"), d, finalId});
            }
        }

        static const QStringList kPalette = {
            QStringLiteral("#E07A2B"), QStringLiteral("#2D87C8"), QStringLiteral("#3B9E62"),
            QStringLiteral("#9B59B6"), QStringLiteral("#D94F4F"), QStringLiteral("#16A085"),
            QStringLiteral("#C08221"), QStringLiteral("#5C6BC0")
        };
        const QString resolvedColor = !colorHex.trimmed().isEmpty()
            ? colorHex.trimmed()
            : kPalette.at((finalId - 1) % kPalette.size());

        const MeshTagKey key{QStringLiteral("Selection"), dim, finalId};
        MeshTagSet set;
        set.key = key;
        set.name = trimmedName;
        set.source = selectionSource;
        set.cellIds = cleanIds;
        set.colorHex = resolvedColor;
        set.stale = false;
        set.hasRefBounds = hasBounds;
        if (hasBounds)
        {
            for (int i = 0; i < 6; ++i)
                set.refBounds[i] = bounds[i];
        }

        pick.tagSets.insert(key, set);
        MeshGridIO::instance().finalizeMeshMapChange(false);
    }
    syncPickMapGroupingFromGrid(m_importedGrid);

    if (PublicVariables::instance().get(kMeshDisplayFilterCustomKey).toBool() &&
        PublicVariables::instance().contains(kMeshDisplayFilterSelectionKey))
    {
        QString cur = PublicVariables::instance().get(kMeshDisplayFilterSelectionKey).toString();
        QStringList parts = cur.split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (!parts.contains(QString::number(finalId)))
        {
            parts << QString::number(finalId);
            PublicVariables::instance().set(kMeshDisplayFilterSelectionKey, parts.join(QLatin1Char(',')),
                                            QStringLiteral("project_dir"));
        }
    }

    if (outId)
        *outId = finalId;

    displayCurrentGrid(false);
    return true;
}

bool MeshModuleController::renameSelectionGroup(int id, const QString& newName, QString* errMsg)
{
    const QString trimmed = newName.trimmed();
    if (id <= 0 || trimmed.isEmpty())
    {
        if (errMsg)
            *errMsg = QStringLiteral("网格组名称不能为空。");
        return false;
    }
    bool found = false;
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        for (int d = 2; d <= 3; ++d)
        {
            const MeshTagKey key{QStringLiteral("Selection"), d, id};
            auto it = pick.tagSets.find(key);
            if (it != pick.tagSets.end())
            {
                it.value().name = trimmed;
                const CarvedSelectionProvenance carved = parseCarvedSelectionSource(it.value().source);
                if (carved.valid)
                {
                    pick.groupDisplayNames.insert(
                        QStringLiteral("%1/%2/%3").arg(carved.category).arg(carved.dim).arg(carved.carvedId),
                        trimmed);
                    const MeshTagKey carvedKey{carved.category, carved.dim, carved.carvedId};
                    if (pick.tagSets.contains(carvedKey))
                        pick.tagSets[carvedKey].name = trimmed;
                }
                found = true;
            }
        }
        if (found)
            MeshGridIO::instance().finalizeMeshMapChange(false);
    }
    if (!found)
    {
        if (errMsg)
            *errMsg = QStringLiteral("未找到目标网格组。");
        return false;
    }
    if (m_importedGrid)
        syncPickMapGroupingFromGrid(m_importedGrid);
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    return true;
}

bool MeshModuleController::renameSourceMeshGroup(const DomainKey& key, const QString& newName,
                                                QString* errMsg)
{
    const QString name = newName.trimmed();
    MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
    auto tag = pick.tagSets.find({key.category, key.dim, key.id});
    if (name.isEmpty() || key.dim != pick.meshDim || key.category == QStringLiteral("Selection") ||
        tag == pick.tagSets.end() || tag->stale || tag->cellIds.isEmpty())
    {
        if (errMsg)
            *errMsg = QStringLiteral("请为有效的原始网格组填写名称。");
        return false;
    }
    const QString category = key.category == QLatin1String(kOriginalMatypeCategory)
        ? QStringLiteral("MATYPE") : key.category;
    tag->name = name;
    pick.groupDisplayNames.insert(QStringLiteral("%1/%2/%3").arg(category).arg(key.dim).arg(key.id), name);
    MeshGridIO::instance().finalizeMeshMapChange(false);
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    return true;
}

bool MeshModuleController::deleteSelectionGroup(int id, QString* errMsg)
{
    if (id <= 0)
    {
        if (errMsg)
            *errMsg = QStringLiteral("无效的网格组编号。");
        return false;
    }
    bool removed = false;
    CarvedSelectionProvenance carved;
    QVector<MeshIdType> cellsToRestore;
    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        for (int d = 2; d <= 3; ++d)
        {
            const MeshTagKey selKey{QStringLiteral("Selection"), d, id};
            auto it = pick.tagSets.find(selKey);
            if (it != pick.tagSets.end())
            {
                if (!carved.valid)
                    carved = parseCarvedSelectionSource(it.value().source);
                pick.tagSets.erase(it);
                removed = true;
            }
        }
        if (removed && carved.valid && carved.prevId > 0)
        {
            const MeshTagKey carvedKey{carved.category, carved.dim, carved.carvedId};
            cellsToRestore = pick.tagSets.value(carvedKey).cellIds;
            pick.groupDisplayNames.remove(
                QStringLiteral("%1/%2/%3").arg(carved.category).arg(carved.dim).arg(carved.carvedId));
        }
        if (removed)
            MeshGridIO::instance().finalizeMeshMapChange(false);
    }
    if (!removed)
    {
        if (errMsg)
            *errMsg = QStringLiteral("未找到要删除的网格组。");
        return false;
    }

    if (m_importedGrid && carved.valid && carved.prevId > 0 && !cellsToRestore.isEmpty())
    {
        if (carved.category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0 &&
            carved.prevId < FIRST_AUTO_MATYPE)
        {
            const vtkIdType nCells = m_importedGrid->GetNumberOfCells();
            auto* matArr = vtkIntArray::SafeDownCast(
                m_importedGrid->GetCellData()->GetArray("MATYPE"));
            auto* origArr = m_importedGrid->GetCellData()->GetArray(kOriginalMatypeCategory);
            if (matArr)
            {
                for (MeshIdType cid : cellsToRestore)
                {
                    if (cid >= 0 && cid < nCells)
                    {
                        matArr->SetValue(static_cast<vtkIdType>(cid), carved.prevId);
                        if (origArr && cid < origArr->GetNumberOfTuples())
                            origArr->SetTuple1(static_cast<vtkIdType>(cid), carved.prevId);
                    }
                }
                matArr->Modified();
                m_importedGrid->GetCellData()->Modified();
                m_importedGrid->Modified();
                markGridModifiedFromDatSource();
            }
            syncPickMapGroupingFromGrid(m_importedGrid);
            displayCurrentGrid(false);
            if (!m_visualWidgetService)
                EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
            return true;
        }
        if (assignSelectedCellsToGroup(cellsToRestore, carved.category, carved.prevId, QString(), nullptr))
        {
            if (!m_visualWidgetService)
                EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
            return true;
        }
    }

    if (m_importedGrid)
    {
        syncPickMapGroupingFromGrid(m_importedGrid);
        displayCurrentGrid(false);
        if (!m_visualWidgetService)
            EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    }
    else
    {
        EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    }
    return true;
}

bool MeshModuleController::applyCompiledMatypesToSolidCells(const QHash<MeshIdType, int>& cellMatypes,
                                                            QString* errMsg)
{
    const auto fail = [&](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0)
        return fail(QStringLiteral("当前无有效网格。"));
    const vtkIdType nCells = m_importedGrid->GetNumberOfCells();
    auto* cd = m_importedGrid->GetCellData();
    if (!cd)
        return fail(QStringLiteral("网格缺少单元属性表。"));
    auto* original = cd->GetArray(kOriginalMatypeCategory);
    if (cellMatypes.isEmpty() && !original)
        return true;
    int meshDim = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        meshDim = qMax(meshDim, meshDisplayCellDimensionFast(m_importedGrid, cid));
        if (meshDim >= 3)
            break;
    }
    if (meshDim < 2)
        return fail(QStringLiteral("当前网格不包含可赋材料的面/体单元。"));

    for (auto it = cellMatypes.constBegin(); it != cellMatypes.constEnd(); ++it)
    {
        const vtkIdType cid = static_cast<vtkIdType>(it.key());
        const int matype = it.value();
        if (cid < 0 || cid >= nCells)
            return fail(QStringLiteral("材料映射包含无效单元编号。"));
        if (meshDisplayCellDimensionFast(m_importedGrid, cid) != meshDim)
            continue;
        if (matype < 3 || matype > MAX_SOLVER_MATYPE)
            return fail(QStringLiteral("编译材料编号 %1 超出允许范围 (3..300)。").arg(matype));
    }

    vtkDataArray* existing = cd->GetArray("MATYPE");
    auto* target = vtkIntArray::SafeDownCast(existing);
    if (!target || target->GetNumberOfTuples() != nCells)
    {
        vtkNew<vtkIntArray> converted;
        converted->SetName("MATYPE");
        converted->SetNumberOfTuples(nCells);
        for (vtkIdType cid = 0; cid < nCells; ++cid)
        {
            converted->SetValue(cid, existing && cid < existing->GetNumberOfTuples()
                                         ? static_cast<int>(existing->GetTuple1(cid))
                                         : 0);
        }
        cd->RemoveArray("MATYPE");
        cd->AddArray(converted);
        target = vtkIntArray::SafeDownCast(cd->GetArray("MATYPE"));
    }
    if (!target)
        return fail(QStringLiteral("无法更新网格 MATYPE 属性。"));

    const bool createdOriginal = !original || original->GetNumberOfTuples() != nCells;
    if (createdOriginal)
    {
        vtkNew<vtkIntArray> snapshot;
        snapshot->DeepCopy(target);
        snapshot->SetName(kOriginalMatypeCategory);
        cd->AddArray(snapshot);
        original = snapshot;
    }
    bool changed = false;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if (meshDisplayCellDimensionFast(m_importedGrid, cid) != meshDim)
            continue;
        const int matype = cellMatypes.value(cid, static_cast<int>(original->GetTuple1(cid)));
        if (target->GetValue(cid) != matype)
        {
            target->SetValue(cid, matype);
            changed = true;
        }
    }
    if (!changed && !createdOriginal)
        return true;

    if (changed)
        markGridModifiedFromDatSource();
    target->Modified();
    cd->Modified();
    m_importedGrid->Modified();
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid(false);
    return true;
}

bool MeshModuleController::openMeshGroupingForNewGroup()
{
    if (!m_gridNode)
        return false;
    ProjectNode* node = findDirectChildByKind(m_gridNode, QStringLiteral("MeshGrouping"));
    if (!node)
    {
        auto* w = new MeshGroupingWidget();
        node = new ProjectNode(QStringLiteral("网格分组"), QUuid::createUuid().toString(), w);
        node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
        node->setData(0, ProjectNode::RoleKind, QStringLiteral("MeshGrouping"));
        m_gridNode->addChild(node);
    }
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
    if (auto* w = qobject_cast<MeshGroupingWidget*>(node->getPage()))
        QMetaObject::invokeMethod(w, "startNewGroupSelection", Qt::QueuedConnection);
    return true;
}

bool MeshModuleController::assignDamConstructionLayers(
    const QSet<MeshIdType>& foundationCellIds,
    const QSet<MeshIdType>& damCellIds,
    int fillLayerCount,
    QString* errMsg)
{
    const auto fail = [errMsg](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };

    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0)
        return fail(QStringLiteral("当前没有可设置施工分层的网格。"));
    if (foundationCellIds.isEmpty())
        return fail(QStringLiteral("请至少指定一个坝基区域。"));
    if (damCellIds.isEmpty())
        return fail(QStringLiteral("请至少指定一个坝体区域。"));
    if (fillLayerCount <= 0)
        return fail(QStringLiteral("填筑层数必须为正整数。"));

    for (MeshIdType cid : foundationCellIds)
    {
        if (damCellIds.contains(cid))
            return fail(QStringLiteral("坝基区域与坝体区域存在重叠，请重新选择。"));
    }

    int targetDim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    if (targetDim < 2 || targetDim > 3)
    {
        targetDim = 0;
        for (vtkIdType cid = 0; cid < m_importedGrid->GetNumberOfCells(); ++cid)
        {
            targetDim = qMax(targetDim, meshDisplayCellDimensionFast(m_importedGrid, cid));
            if (targetDim >= 3)
                break;
        }
    }

    const vtkIdType cellCount = m_importedGrid->GetNumberOfCells();
    vtkDataArray* materialArray = m_importedGrid->GetCellData()->GetArray("MATYPE");
    QSet<vtkIdType> foundation;
    QSet<vtkIdType> dam;
    auto collectValidCells = [&](const QSet<MeshIdType>& source, QSet<vtkIdType>* target) -> bool
    {
        for (MeshIdType rawId : source)
        {
            const vtkIdType cid = static_cast<vtkIdType>(rawId);
            if (cid < 0 || cid >= cellCount)
                return false;
            if (meshDisplayCellDimensionFast(m_importedGrid, cid) == targetDim)
                target->insert(cid);
        }
        return true;
    };
    if (!collectValidCells(foundationCellIds, &foundation) ||
        !collectValidCells(damCellIds, &dam))
    {
        return fail(QStringLiteral("所选区域包含无效网格单元，请刷新网格后重试。"));
    }
    if (foundation.isEmpty() || dam.isEmpty())
        return fail(QStringLiteral("所选区域中没有当前维度的实体单元。"));

    int unassignedCount = 0;
    for (vtkIdType cid = 0; cid < cellCount; ++cid)
    {
        if (meshDisplayCellDimensionFast(m_importedGrid, cid) != targetDim)
            continue;
        const int material = materialArray ? int(materialArray->GetTuple1(cid)) : 2;
        if (material == 1)
            continue;
        if (!foundation.contains(cid) && !dam.contains(cid))
            ++unassignedCount;
    }
    if (unassignedCount > 0)
    {
        return fail(QStringLiteral("还有 %1 个实体单元未归入坝基或坝体区域。")
                        .arg(unassignedCount));
    }

    QSet<int> foundationMaterials;
    QSet<int> damMaterials;
    if (materialArray)
    {
        for (vtkIdType cid : std::as_const(foundation))
        {
            const int material = int(materialArray->GetTuple1(cid));
            if (material != 1)
                foundationMaterials.insert(material);
        }
        for (vtkIdType cid : std::as_const(dam))
        {
            const int material = int(materialArray->GetTuple1(cid));
            if (material != 1)
                damMaterials.insert(material);
        }
        QStringList conflicts;
        for (int material : std::as_const(foundationMaterials))
        {
            if (damMaterials.contains(material))
                conflicts << QString::number(material);
        }
        if (!conflicts.isEmpty())
        {
            return fail(QStringLiteral("坝基与坝体不能共用材料号 %1，请先分别设置材料。")
                            .arg(conflicts.join(QStringLiteral("、"))));
        }
    }

    const int axis = qBound(1, m_verticalAxis, 3) - 1;
    struct DamCellCenter
    {
        vtkIdType cellId = -1;
        double elevation = 0.0;
    };
    QVector<DamCellCenter> damCenters;
    damCenters.reserve(dam.size());
    double minimumElevation = std::numeric_limits<double>::max();
    double maximumElevation = -std::numeric_limits<double>::max();
    for (vtkIdType cid : std::as_const(dam))
    {
        double bounds[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        m_importedGrid->GetCellBounds(cid, bounds);
        const double elevation = CENTER_FACTOR * (bounds[axis * 2] + bounds[axis * 2 + 1]);
        damCenters.push_back({cid, elevation});
        minimumElevation = qMin(minimumElevation, elevation);
        maximumElevation = qMax(maximumElevation, elevation);
    }
    if (fillLayerCount > 1 && maximumElevation <= minimumElevation)
        return fail(QStringLiteral("坝体单元在竖向上没有足够跨度，无法划分多个填筑层。"));

    QHash<vtkIdType, int> plannedLayers;
    QVector<int> layerCellCounts(fillLayerCount, 0);
    const double span = maximumElevation - minimumElevation;
    for (const DamCellCenter& item : std::as_const(damCenters))
    {
        int bin = 0;
        if (fillLayerCount > 1 && span > 0.0)
        {
            const double normalized = (item.elevation - minimumElevation) / span;
            bin = qMin(fillLayerCount - 1, int(std::floor(normalized * fillLayerCount)));
        }
        plannedLayers.insert(item.cellId, 2 + bin);
        ++layerCellCounts[bin];
    }
    for (int i = 0; i < layerCellCounts.size(); ++i)
    {
        if (layerCellCounts.at(i) == 0)
        {
            return fail(QStringLiteral("填筑层数过多，第 %1 个填筑层没有网格单元。")
                            .arg(i + 1));
        }
    }

    auto* layerArray = vtkIntArray::SafeDownCast(
        m_importedGrid->GetCellData()->GetArray("LAYER"));
    if (!layerArray)
    {
        auto newLayerArray = vtkSmartPointer<vtkIntArray>::New();
        newLayerArray->SetName("LAYER");
        newLayerArray->SetNumberOfComponents(1);
        newLayerArray->SetNumberOfTuples(cellCount);
        newLayerArray->FillComponent(0, 1);
        m_importedGrid->GetCellData()->AddArray(newLayerArray);
        layerArray = newLayerArray;
    }

    bool changed = false;
    for (vtkIdType cid : std::as_const(foundation))
    {
        if (layerArray->GetValue(cid) != 1)
        {
            layerArray->SetValue(cid, 1);
            changed = true;
        }
    }
    for (auto it = plannedLayers.constBegin(); it != plannedLayers.constEnd(); ++it)
    {
        if (layerArray->GetValue(it.key()) != it.value())
        {
            layerArray->SetValue(it.key(), it.value());
            changed = true;
        }
    }
    if (!changed)
        return true;

    markGridModifiedFromDatSource();
    layerArray->Modified();
    m_importedGrid->GetCellData()->Modified();
    m_importedGrid->Modified();
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid();
    return true;
}

bool MeshModuleController::appendBarElements(const BarElementPlacement& placement,
                                             QString* errMsg)
{
    if (errMsg)
        errMsg->clear();

    const auto fail = [errMsg](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0 ||
        !m_importedGrid->GetPoints())
        return fail(QStringLiteral("请先导入或生成实体网格。"));
    normalizeGridAttributeTupleCounts(m_importedGrid);
    if (placement.segmentCount <= 0 || placement.arrayCount <= 0)
        return fail(QStringLiteral("分段数和阵列数量必须为正整数。"));
    if (placement.arrayCount > 1)
    {
        const double offsetLength = std::sqrt(
            placement.arrayOffset[0] * placement.arrayOffset[0]
            + placement.arrayOffset[1] * placement.arrayOffset[1]
            + placement.arrayOffset[2] * placement.arrayOffset[2]);
        if (offsetLength <= 1.0e-12)
            return fail(QStringLiteral("阵列数量大于 1 时，阵列偏移不能为零。"));
    }

    const double dx = placement.end[0] - placement.start[0];
    const double dy = placement.end[1] - placement.start[1];
    const double dz = placement.end[2] - placement.start[2];
    const double rodLength = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (rodLength <= 1.0e-12)
        return fail(QStringLiteral("杆单元起点和终点不能重合。"));

    const vtkIdType oldPointCount = m_importedGrid->GetNumberOfPoints();
    const vtkIdType oldCellCount = m_importedGrid->GetNumberOfCells();
    const vtkIdType addedCellCount =
        static_cast<vtkIdType>(placement.arrayCount) * placement.segmentCount;

    // 一个“锚杆布置”工程节点统一使用一个 MATYPE。界面已指定时直接使用；
    // 旧工程或未指定时仍保留自动分配，以兼容历史数据。
    int rodMatype = placement.matype;
    if (rodMatype != 0 &&
        (rodMatype < FIRST_AUTO_MATYPE || rodMatype > MAX_SOLVER_MATYPE))
    {
        return fail(QStringLiteral("锚杆材料编号必须在 3 至 300 之间。"));
    }

    if (rodMatype == 0)
    {
        QSet<int> usedMatypes;
        if (vtkDataArray* existingMatypes =
                m_importedGrid->GetCellData()->GetArray("MATYPE"))
        {
            for (vtkIdType cid = 0;
                 cid < oldCellCount && cid < existingMatypes->GetNumberOfTuples(); ++cid)
            {
                const int value = static_cast<int>(existingMatypes->GetTuple1(cid));
                if (value >= FIRST_AUTO_MATYPE && value <= MAX_SOLVER_MATYPE)
                    usedMatypes.insert(value);
            }
        }
        if (auto* materialService =
                ServiceRegistry::instance().getService<MaterialManagerService>())
        {
            const QMap<int, QString> configured = materialService->calculationMaterialLabels();
            for (auto it = configured.constBegin(); it != configured.constEnd(); ++it)
            {
                if (it.key() >= FIRST_AUTO_MATYPE && it.key() <= MAX_SOLVER_MATYPE)
                    usedMatypes.insert(it.key());
            }
        }
        for (int candidate = FIRST_AUTO_MATYPE; candidate <= MAX_SOLVER_MATYPE; ++candidate)
        {
            if (!usedMatypes.contains(candidate))
            {
                rodMatype = candidate;
                break;
            }
        }
        if (rodMatype < FIRST_AUTO_MATYPE)
            return fail(QStringLiteral("材料编号 3 至 300 已全部使用，无法为新增锚杆分配材料编号。"));
    }

    int recordId = 1;
    if (vtkDataArray* records = m_importedGrid->GetCellData()->GetArray("BAR_GROUP"))
    {
        for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
        {
            vtkCell* cell = m_importedGrid->GetCell(cid);
            if (cell && cell->GetCellDimension() == 1)
                recordId = qMax(recordId, static_cast<int>(records->GetTuple1(cid)) + 1);
        }
    }

    // Keep the original topology and all existing attributes intact. Only new
    // points and line cells are appended to this independent deep copy.
    auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
    result->DeepCopy(m_importedGrid);
    if (!result->GetPoints() || result->GetNumberOfPoints() != oldPointCount ||
        result->GetNumberOfCells() != oldCellCount)
    {
        return fail(QStringLiteral("复制原网格失败，无法生成杆单元。"));
    }
    vtkPoints* points = result->GetPoints();

    double bounds[6]{};
    m_importedGrid->GetBounds(bounds);
    const double diagonal = std::sqrt(
        (bounds[1] - bounds[0]) * (bounds[1] - bounds[0])
        + (bounds[3] - bounds[2]) * (bounds[3] - bounds[2])
        + (bounds[5] - bounds[4]) * (bounds[5] - bounds[4]));
    // IIIN.DAT currently writes five decimal places. A smaller merge tolerance can
    // produce different node ids that are exported to exactly the same coordinate.
    const double reuseTolerance = qMax(5.0e-6, qMin(1.0e-3, diagonal * 1.0e-10));
    const double reuseToleranceSquared = reuseTolerance * reuseTolerance;

    // Locator for every point already present in the grid, including previous bars.
    // It is used only to reuse coordinates that are already identical within the IIIN
    // output precision. It must not move an anchor point to a nearby mesh node.
    auto pointLocator = vtkSmartPointer<vtkPointLocator>::New();
    pointLocator->SetDataSet(m_importedGrid);
    pointLocator->BuildLocator();

    // 建模层保留用户给出的锚杆坐标，不在这里强制裁剪、吸附或拒绝实体外节点。
    // 节点与实体的耦合关系由后续求解输入生成阶段处理。
    int hostDimension = 0;
    for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
    {
        vtkCell* cell = m_importedGrid->GetCell(cid);
        if (cell)
            hostDimension = qMax(hostDimension, cell->GetCellDimension());
    }
    if (hostDimension < 2)
        return fail(QStringLiteral("当前网格中没有可与锚杆耦合的实体单元。"));

    // 锚杆可以和其他“锚杆布置”节点共用同一个 MATYPE，但不能复用实体域
    // 已在使用的 MATYPE。否则同一材料编号会同时指向围岩和杆材料，导出 IMAT 时
    // 含义不再唯一。
    if (vtkDataArray* existingMatypes = m_importedGrid->GetCellData()->GetArray("MATYPE"))
    {
        for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
        {
            vtkCell* cell = m_importedGrid->GetCell(cid);
            if (!cell || cell->GetCellDimension() != hostDimension ||
                cid >= existingMatypes->GetNumberOfTuples())
                continue;
            if (static_cast<int>(existingMatypes->GetTuple1(cid)) == rodMatype)
            {
                return fail(QStringLiteral(
                    "材料编号 %1 已被实体网格使用。锚杆材料编号可以在不同锚杆布置节点间复用，"
                    "但不要与实体材料编号共用。")
                                .arg(rodMatype));
            }
        }
    }

    const auto distanceSquared = [](const double a[3], const double b[3])
    {
        return (a[0] - b[0]) * (a[0] - b[0])
               + (a[1] - b[1]) * (a[1] - b[1])
               + (a[2] - b[2]) * (a[2] - b[2]);
    };
    const auto bucketCoordinate = [reuseTolerance](double value) -> qint64
    {
        return static_cast<qint64>(std::floor(value / reuseTolerance));
    };
    const auto bucketKey = [](qint64 x, qint64 y, qint64 z)
    {
        return QStringLiteral("%1:%2:%3").arg(x).arg(y).arg(z);
    };
    const auto pointKey = [reuseTolerance](const double xyz[3])
    {
        const qint64 x = qRound64(xyz[0] / reuseTolerance);
        const qint64 y = qRound64(xyz[1] / reuseTolerance);
        const qint64 z = qRound64(xyz[2] / reuseTolerance);
        return QStringLiteral("%1:%2:%3").arg(x).arg(y).arg(z);
    };
    const auto edgeKey = [&pointKey](const double first[3], const double second[3])
    {
        QString firstKey = pointKey(first);
        QString secondKey = pointKey(second);
        if (secondKey < firstKey)
            std::swap(firstKey, secondKey);
        return firstKey + QLatin1Char('|') + secondKey;
    };

    QSet<QString> occupiedEdges;
    for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
    {
        vtkCell* cell = m_importedGrid->GetCell(cid);
        if (!cell || cell->GetCellType() != VTK_LINE || cell->GetNumberOfPoints() != 2)
            continue;
        double first[3]{};
        double second[3]{};
        m_importedGrid->GetPoint(cell->GetPointId(0), first);
        m_importedGrid->GetPoint(cell->GetPointId(1), second);
        occupiedEdges.insert(edgeKey(first, second));
    }

    // vtkPointLocator only knows the old grid. Keep a small spatial index for
    // points created during this operation so later bars can reuse them too.
    QHash<QString, QVector<vtkIdType>> newPointBuckets;
    const auto findCreatedPoint = [&](const double xyz[3]) -> vtkIdType
    {
        const qint64 bx = bucketCoordinate(xyz[0]);
        const qint64 by = bucketCoordinate(xyz[1]);
        const qint64 bz = bucketCoordinate(xyz[2]);
        for (qint64 ix = bx - 1; ix <= bx + 1; ++ix)
        {
            for (qint64 iy = by - 1; iy <= by + 1; ++iy)
            {
                for (qint64 iz = bz - 1; iz <= bz + 1; ++iz)
                {
                    const auto it = newPointBuckets.constFind(bucketKey(ix, iy, iz));
                    if (it == newPointBuckets.constEnd())
                        continue;
                    for (vtkIdType pid : it.value())
                    {
                        double existing[3]{};
                        points->GetPoint(pid, existing);
                        if (distanceSquared(existing, xyz) <= reuseToleranceSquared)
                            return pid;
                    }
                }
            }
        }
        return -1;
    };
    const auto registerCreatedPoint = [&](vtkIdType pid, const double xyz[3])
    {
        newPointBuckets[bucketKey(bucketCoordinate(xyz[0]), bucketCoordinate(xyz[1]),
                                  bucketCoordinate(xyz[2]))]
            .push_back(pid);
    };
    const auto findOldPoint = [&](const double xyz[3]) -> vtkIdType
    {
        const vtkIdType pid = pointLocator->FindClosestPoint(xyz);
        if (pid < 0)
            return -1;
        double existing[3]{};
        m_importedGrid->GetPoint(pid, existing);
        return distanceSquared(existing, xyz) <= reuseToleranceSquared ? pid : -1;
    };
    for (int copy = 0; copy < placement.arrayCount; ++copy)
    {
        QVector<vtkIdType> rodPointIds;
        rodPointIds.reserve(placement.segmentCount + 1);

        for (int segment = 0; segment <= placement.segmentCount; ++segment)
        {
            const double ratio = static_cast<double>(segment) / placement.segmentCount;
            double xyz[3]{};
            for (int axis = 0; axis < 3; ++axis)
            {
                xyz[axis] = placement.start[axis]
                            + ratio * (placement.end[axis] - placement.start[axis])
                            + copy * placement.arrayOffset[axis];
            }

            vtkIdType pointId = findOldPoint(xyz);
            if (pointId < 0)
                pointId = findCreatedPoint(xyz);

            if (pointId < 0)
            {
                pointId = points->InsertNextPoint(xyz);
                registerCreatedPoint(pointId, xyz);
            }
            rodPointIds.push_back(pointId);
        }

        for (int segment = 0; segment < placement.segmentCount; ++segment)
        {
            const vtkIdType firstId = rodPointIds.at(segment);
            const vtkIdType secondId = rodPointIds.at(segment + 1);
            if (firstId == secondId)
            {
                return fail(QStringLiteral("第 %1 根杆的第 %2 段长度过小，合并节点后退化为零长度单元。")
                                .arg(copy + 1)
                                .arg(segment + 1));
            }
            double first[3]{};
            double second[3]{};
            points->GetPoint(firstId, first);
            points->GetPoint(secondId, second);
            const QString currentEdgeKey = edgeKey(first, second);
            if (occupiedEdges.contains(currentEdgeKey))
            {
                return fail(QStringLiteral("第 %1 根杆的第 %2 段与已有杆单元重合，已取消本次生成。")
                                .arg(copy + 1)
                                .arg(segment + 1));
            }
            occupiedEdges.insert(currentEdgeKey);
            vtkIdType endpoints[2] = {firstId, secondId};
            result->InsertNextCell(VTK_LINE, 2, endpoints);
        }
    }

    const vtkIdType finalPointCount = points->GetNumberOfPoints();
    if (finalPointCount < oldPointCount ||
        result->GetNumberOfCells() != oldCellCount + addedCellCount)
    {
        return fail(QStringLiteral("追加杆单元后的网格数量校验失败，原网格未被修改。"));
    }

    normalizeGridAttributeTupleCounts(result, false, false);

    const auto ensureIntArray = [](vtkDataSetAttributes* attributes, const char* name,
                                   vtkIdType tupleCount, int defaultValue) -> vtkDataArray*
    {
        if (vtkDataArray* existing = attributes->GetArray(name))
            return existing;
        auto created = vtkSmartPointer<vtkIntArray>::New();
        created->SetName(name);
        created->SetNumberOfComponents(1);
        created->SetNumberOfTuples(tupleCount);
        created->FillComponent(0, defaultValue);
        attributes->AddArray(created);
        return created;
    };

    vtkDataArray* nodeIds = ensureIntArray(result->GetPointData(), "node_id",
                                           finalPointCount, 0);
    int maxNodeId = 0;
    for (vtkIdType pid = 0; pid < oldPointCount; ++pid)
    {
        int nodeId = static_cast<int>(nodeIds->GetTuple1(pid));
        if (nodeId <= 0)
        {
            nodeId = static_cast<int>(pid + 1);
            nodeIds->SetTuple1(pid, nodeId);
        }
        maxNodeId = qMax(maxNodeId, nodeId);
    }
    for (vtkIdType pid = oldPointCount; pid < finalPointCount; ++pid)
        nodeIds->SetTuple1(pid, ++maxNodeId);

    vtkDataArray* matypes = ensureIntArray(result->GetCellData(), "MATYPE",
                                           oldCellCount + addedCellCount, 2);
    vtkDataArray* layers = ensureIntArray(result->GetCellData(), "LAYER",
                                          oldCellCount + addedCellCount, 1);
    vtkDataArray* ketypes = ensureIntArray(result->GetCellData(), "KETYPE",
                                           oldCellCount + addedCellCount, 0);
    vtkDataArray* elementIds = ensureIntArray(result->GetCellData(), "elem_id",
                                              oldCellCount + addedCellCount, 0);
    ensureIntArray(result->GetCellData(), "src_part", oldCellCount + addedCellCount, 0);
    ensureIntArray(result->GetCellData(), "TAIL1", oldCellCount + addedCellCount, 0);
    ensureIntArray(result->GetCellData(), "TAIL2", oldCellCount + addedCellCount, 0);
    vtkDataArray* recordIds = ensureIntArray(result->GetCellData(), "BAR_GROUP",
                                             oldCellCount + addedCellCount, 0);

    auto* recordNames = vtkStringArray::SafeDownCast(
        result->GetCellData()->GetAbstractArray("BAR_GROUP_NAME"));
    if (!recordNames)
    {
        auto created = vtkSmartPointer<vtkStringArray>::New();
        created->SetName("BAR_GROUP_NAME");
        created->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = 0; cid < oldCellCount + addedCellCount; ++cid)
            created->SetValue(cid, std::string());
        result->GetCellData()->AddArray(created);
        recordNames = created;
    }
    else if (recordNames->GetNumberOfValues() < oldCellCount + addedCellCount)
    {
        const vtkIdType oldValues = recordNames->GetNumberOfValues();
        recordNames->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = oldValues; cid < oldCellCount + addedCellCount; ++cid)
            recordNames->SetValue(cid, std::string());
    }

    auto* placementUuids = vtkStringArray::SafeDownCast(
        result->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
    if (!placementUuids)
    {
        auto created = vtkSmartPointer<vtkStringArray>::New();
        created->SetName("BAR_PLACEMENT_UUID");
        created->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = 0; cid < oldCellCount + addedCellCount; ++cid)
            created->SetValue(cid, std::string());
        result->GetCellData()->AddArray(created);
        placementUuids = created;
    }
    else if (placementUuids->GetNumberOfValues() < oldCellCount + addedCellCount)
    {
        const vtkIdType oldValues = placementUuids->GetNumberOfValues();
        placementUuids->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = oldValues; cid < oldCellCount + addedCellCount; ++cid)
            placementUuids->SetValue(cid, std::string());
    }
    int maxElementId = 0;
    for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
    {
        int elementId = static_cast<int>(elementIds->GetTuple1(cid));
        if (elementId <= 0)
        {
            elementId = static_cast<int>(cid + 1);
            elementIds->SetTuple1(cid, elementId);
        }
        maxElementId = qMax(maxElementId, elementId);
    }
    const int installationLayer = -qMax(1, qAbs(placement.installationLayer));
    const QString recordName = QStringLiteral("杆单元生成记录 %1").arg(recordId);
    for (vtkIdType cid = oldCellCount; cid < oldCellCount + addedCellCount; ++cid)
    {
        matypes->SetTuple1(cid, rodMatype);
        layers->SetTuple1(cid, installationLayer);
        ketypes->SetTuple1(cid, 1);
        elementIds->SetTuple1(cid, ++maxElementId);
        recordIds->SetTuple1(cid, recordId);
        recordNames->SetValue(cid, recordName.toStdString());
        placementUuids->SetValue(cid, placement.placementUuid.toStdString());
    }

    result->Modified();
    m_importedGrid = result;
    m_hasGrid = true;
    m_sourceFileName.clear();
    markGridModifiedFromDatSource();
    if (m_importSettingsWidget)
        m_importSettingsWidget->setSourceFileName(QString());
    m_splitCacheSource = nullptr;
    m_splitCacheLine = nullptr;
    m_splitCacheNonLine = nullptr;
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid();
    PickManager::instance().updateStructure();
    if (m_gridEditingWidget)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, QString());
    return true;
}


bool MeshModuleController::appendBarElementsBatch(
    const QVector<BarElementPlacement>& placements, QString* errMsg)
{
    if (errMsg)
        errMsg->clear();

    const auto fail = [errMsg](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };
    if (placements.isEmpty())
        return fail(QStringLiteral("没有可生成的锚杆。"));
    if (!m_importedGrid || m_importedGrid->GetNumberOfCells() <= 0 ||
        !m_importedGrid->GetPoints())
        return fail(QStringLiteral("请先导入或生成实体网格。"));

    normalizeGridAttributeTupleCounts(m_importedGrid);

    const BarElementPlacement& firstPlacement = placements.first();
    for (int i = 0; i < placements.size(); ++i)
    {
        const BarElementPlacement& placement = placements.at(i);
        if (placement.segmentCount <= 0 || placement.arrayCount != 1)
            return fail(QStringLiteral("区域布置要求每根锚杆至少 1 段，且单条记录不再额外做阵列复制。"));
        if (placement.matype != firstPlacement.matype ||
            placement.installationLayer != firstPlacement.installationLayer ||
            placement.placementUuid != firstPlacement.placementUuid)
        {
            return fail(QStringLiteral("同一次区域布置中的锚杆必须属于同一布置节点和材料编号。"));
        }
        const double dx = placement.end[0] - placement.start[0];
        const double dy = placement.end[1] - placement.start[1];
        const double dz = placement.end[2] - placement.start[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) <= 1.0e-12)
            return fail(QStringLiteral("第 %1 根锚杆的锚头与锚固端重合。").arg(i + 1));
    }

    const vtkIdType oldPointCount = m_importedGrid->GetNumberOfPoints();
    const vtkIdType oldCellCount = m_importedGrid->GetNumberOfCells();
    vtkIdType addedCellCount = 0;
    for (const BarElementPlacement& placement : placements)
        addedCellCount += placement.segmentCount;

    int rodMatype = firstPlacement.matype;
    if (rodMatype != 0 &&
        (rodMatype < FIRST_AUTO_MATYPE || rodMatype > MAX_SOLVER_MATYPE))
    {
        return fail(QStringLiteral("锚杆材料编号必须在 3 至 300 之间。"));
    }
    if (rodMatype == 0)
    {
        QSet<int> usedMatypes;
        if (vtkDataArray* existingMatypes = m_importedGrid->GetCellData()->GetArray("MATYPE"))
        {
            for (vtkIdType cid = 0;
                 cid < oldCellCount && cid < existingMatypes->GetNumberOfTuples(); ++cid)
            {
                const int value = static_cast<int>(existingMatypes->GetTuple1(cid));
                if (value >= FIRST_AUTO_MATYPE && value <= MAX_SOLVER_MATYPE)
                    usedMatypes.insert(value);
            }
        }
        if (auto* materialService =
                ServiceRegistry::instance().getService<MaterialManagerService>())
        {
            const QMap<int, QString> configured = materialService->calculationMaterialLabels();
            for (auto it = configured.constBegin(); it != configured.constEnd(); ++it)
            {
                if (it.key() >= FIRST_AUTO_MATYPE && it.key() <= MAX_SOLVER_MATYPE)
                    usedMatypes.insert(it.key());
            }
        }
        for (int candidate = FIRST_AUTO_MATYPE; candidate <= MAX_SOLVER_MATYPE; ++candidate)
        {
            if (!usedMatypes.contains(candidate))
            {
                rodMatype = candidate;
                break;
            }
        }
        if (rodMatype < FIRST_AUTO_MATYPE)
            return fail(QStringLiteral("材料编号 3 至 300 已全部使用，无法为新增锚杆分配材料编号。"));
    }

    int recordId = 1;
    if (vtkDataArray* records = m_importedGrid->GetCellData()->GetArray("BAR_GROUP"))
    {
        for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
        {
            vtkCell* cell = m_importedGrid->GetCell(cid);
            if (cell && cell->GetCellDimension() == 1)
                recordId = qMax(recordId, static_cast<int>(records->GetTuple1(cid)) + 1);
        }
    }

    auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
    result->DeepCopy(m_importedGrid);
    if (!result->GetPoints() || result->GetNumberOfPoints() != oldPointCount ||
        result->GetNumberOfCells() != oldCellCount)
    {
        return fail(QStringLiteral("复制原网格失败，无法生成锚杆。"));
    }
    vtkPoints* points = result->GetPoints();

    double bounds[6]{};
    m_importedGrid->GetBounds(bounds);
    const double diagonal = std::sqrt(
        (bounds[1] - bounds[0]) * (bounds[1] - bounds[0])
        + (bounds[3] - bounds[2]) * (bounds[3] - bounds[2])
        + (bounds[5] - bounds[4]) * (bounds[5] - bounds[4]));
    const double reuseTolerance = qMax(5.0e-6, qMin(1.0e-3, diagonal * 1.0e-10));
    const double reuseToleranceSquared = reuseTolerance * reuseTolerance;

    auto pointLocator = vtkSmartPointer<vtkPointLocator>::New();
    pointLocator->SetDataSet(m_importedGrid);
    pointLocator->BuildLocator();

    int hostDimension = 0;
    for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
    {
        if (vtkCell* cell = m_importedGrid->GetCell(cid))
            hostDimension = qMax(hostDimension, cell->GetCellDimension());
    }
    if (hostDimension < 2)
        return fail(QStringLiteral("当前网格中没有可与锚杆耦合的实体单元。"));

    if (vtkDataArray* existingMatypes = m_importedGrid->GetCellData()->GetArray("MATYPE"))
    {
        for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
        {
            vtkCell* cell = m_importedGrid->GetCell(cid);
            if (!cell || cell->GetCellDimension() != hostDimension ||
                cid >= existingMatypes->GetNumberOfTuples())
                continue;
            if (static_cast<int>(existingMatypes->GetTuple1(cid)) == rodMatype)
            {
                return fail(QStringLiteral(
                    "材料编号 %1 已被实体网格使用，请为锚杆使用独立材料编号。")
                                .arg(rodMatype));
            }
        }
    }

    const auto distanceSquared = [](const double a[3], const double b[3])
    {
        return (a[0] - b[0]) * (a[0] - b[0])
               + (a[1] - b[1]) * (a[1] - b[1])
               + (a[2] - b[2]) * (a[2] - b[2]);
    };
    const auto bucketCoordinate = [reuseTolerance](double value) -> qint64
    {
        return static_cast<qint64>(std::floor(value / reuseTolerance));
    };
    const auto bucketKey = [](qint64 x, qint64 y, qint64 z)
    {
        return QStringLiteral("%1:%2:%3").arg(x).arg(y).arg(z);
    };
    const auto pointKey = [reuseTolerance](const double xyz[3])
    {
        const qint64 x = qRound64(xyz[0] / reuseTolerance);
        const qint64 y = qRound64(xyz[1] / reuseTolerance);
        const qint64 z = qRound64(xyz[2] / reuseTolerance);
        return QStringLiteral("%1:%2:%3").arg(x).arg(y).arg(z);
    };
    const auto edgeKey = [&pointKey](const double first[3], const double second[3])
    {
        QString firstKey = pointKey(first);
        QString secondKey = pointKey(second);
        if (secondKey < firstKey)
            std::swap(firstKey, secondKey);
        return firstKey + QLatin1Char('|') + secondKey;
    };

    QSet<QString> occupiedEdges;
    for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
    {
        vtkCell* cell = m_importedGrid->GetCell(cid);
        if (!cell || cell->GetCellType() != VTK_LINE || cell->GetNumberOfPoints() != 2)
            continue;
        double first[3]{};
        double second[3]{};
        m_importedGrid->GetPoint(cell->GetPointId(0), first);
        m_importedGrid->GetPoint(cell->GetPointId(1), second);
        occupiedEdges.insert(edgeKey(first, second));
    }

    QHash<QString, QVector<vtkIdType>> newPointBuckets;
    const auto findCreatedPoint = [&](const double xyz[3]) -> vtkIdType
    {
        const qint64 bx = bucketCoordinate(xyz[0]);
        const qint64 by = bucketCoordinate(xyz[1]);
        const qint64 bz = bucketCoordinate(xyz[2]);
        for (qint64 ix = bx - 1; ix <= bx + 1; ++ix)
        {
            for (qint64 iy = by - 1; iy <= by + 1; ++iy)
            {
                for (qint64 iz = bz - 1; iz <= bz + 1; ++iz)
                {
                    const auto it = newPointBuckets.constFind(bucketKey(ix, iy, iz));
                    if (it == newPointBuckets.constEnd())
                        continue;
                    for (vtkIdType pid : it.value())
                    {
                        double existing[3]{};
                        points->GetPoint(pid, existing);
                        if (distanceSquared(existing, xyz) <= reuseToleranceSquared)
                            return pid;
                    }
                }
            }
        }
        return -1;
    };
    const auto registerCreatedPoint = [&](vtkIdType pid, const double xyz[3])
    {
        newPointBuckets[bucketKey(bucketCoordinate(xyz[0]), bucketCoordinate(xyz[1]),
                                  bucketCoordinate(xyz[2]))]
            .push_back(pid);
    };
    const auto findOldPoint = [&](const double xyz[3]) -> vtkIdType
    {
        const vtkIdType pid = pointLocator->FindClosestPoint(xyz);
        if (pid < 0)
            return -1;
        double existing[3]{};
        m_importedGrid->GetPoint(pid, existing);
        return distanceSquared(existing, xyz) <= reuseToleranceSquared ? pid : -1;
    };
    for (int barIndex = 0; barIndex < placements.size(); ++barIndex)
    {
        const BarElementPlacement& placement = placements.at(barIndex);
        QVector<vtkIdType> rodPointIds;
        rodPointIds.reserve(placement.segmentCount + 1);

        for (int nodeIndex = 0; nodeIndex <= placement.segmentCount; ++nodeIndex)
        {
            const double ratio = static_cast<double>(nodeIndex) / placement.segmentCount;
            const double xyz[3] = {
                placement.start[0] + (placement.end[0] - placement.start[0]) * ratio,
                placement.start[1] + (placement.end[1] - placement.start[1]) * ratio,
                placement.start[2] + (placement.end[2] - placement.start[2]) * ratio};

            vtkIdType pointId = findOldPoint(xyz);
            if (pointId < 0)
                pointId = findCreatedPoint(xyz);

            if (pointId < 0)
            {
                pointId = points->InsertNextPoint(xyz);
                registerCreatedPoint(pointId, xyz);
            }
            rodPointIds.push_back(pointId);
        }

        for (int segment = 0; segment < placement.segmentCount; ++segment)
        {
            const vtkIdType firstId = rodPointIds.at(segment);
            const vtkIdType secondId = rodPointIds.at(segment + 1);
            if (firstId == secondId)
            {
                return fail(QStringLiteral("第 %1 根锚杆的第 %2 段退化为零长度单元。")
                                .arg(barIndex + 1).arg(segment + 1));
            }

            double first[3]{};
            double second[3]{};
            points->GetPoint(firstId, first);
            points->GetPoint(secondId, second);
            const QString currentEdgeKey = edgeKey(first, second);
            if (occupiedEdges.contains(currentEdgeKey))
            {
                return fail(QStringLiteral("第 %1 根锚杆的第 %2 段与已有杆单元重合，已取消本次生成。")
                                .arg(barIndex + 1).arg(segment + 1));
            }
            occupiedEdges.insert(currentEdgeKey);
            vtkIdType endpoints[2] = {firstId, secondId};
            result->InsertNextCell(VTK_LINE, 2, endpoints);
        }
    }

    const vtkIdType finalPointCount = points->GetNumberOfPoints();
    if (finalPointCount < oldPointCount ||
        result->GetNumberOfCells() != oldCellCount + addedCellCount)
    {
        return fail(QStringLiteral("追加区域锚杆后的网格数量校验失败，原网格未被修改。"));
    }

    normalizeGridAttributeTupleCounts(result, false, false);

    const auto ensureIntArray = [](vtkDataSetAttributes* attributes, const char* name,
                                   vtkIdType tupleCount, int defaultValue) -> vtkDataArray*
    {
        if (vtkDataArray* existing = attributes->GetArray(name))
            return existing;
        auto created = vtkSmartPointer<vtkIntArray>::New();
        created->SetName(name);
        created->SetNumberOfComponents(1);
        created->SetNumberOfTuples(tupleCount);
        created->FillComponent(0, defaultValue);
        attributes->AddArray(created);
        return created;
    };

    vtkDataArray* nodeIds = ensureIntArray(result->GetPointData(), "node_id",
                                           finalPointCount, 0);
    int maxNodeId = 0;
    for (vtkIdType pid = 0; pid < oldPointCount; ++pid)
    {
        int nodeId = static_cast<int>(nodeIds->GetTuple1(pid));
        if (nodeId <= 0)
        {
            nodeId = static_cast<int>(pid + 1);
            nodeIds->SetTuple1(pid, nodeId);
        }
        maxNodeId = qMax(maxNodeId, nodeId);
    }
    for (vtkIdType pid = oldPointCount; pid < finalPointCount; ++pid)
        nodeIds->SetTuple1(pid, ++maxNodeId);

    vtkDataArray* matypes = ensureIntArray(result->GetCellData(), "MATYPE",
                                           oldCellCount + addedCellCount, 2);
    vtkDataArray* layers = ensureIntArray(result->GetCellData(), "LAYER",
                                          oldCellCount + addedCellCount, 1);
    vtkDataArray* ketypes = ensureIntArray(result->GetCellData(), "KETYPE",
                                           oldCellCount + addedCellCount, 0);
    vtkDataArray* elementIds = ensureIntArray(result->GetCellData(), "elem_id",
                                              oldCellCount + addedCellCount, 0);
    ensureIntArray(result->GetCellData(), "src_part", oldCellCount + addedCellCount, 0);
    ensureIntArray(result->GetCellData(), "TAIL1", oldCellCount + addedCellCount, 0);
    ensureIntArray(result->GetCellData(), "TAIL2", oldCellCount + addedCellCount, 0);
    vtkDataArray* recordIds = ensureIntArray(result->GetCellData(), "BAR_GROUP",
                                             oldCellCount + addedCellCount, 0);

    auto* recordNames = vtkStringArray::SafeDownCast(
        result->GetCellData()->GetAbstractArray("BAR_GROUP_NAME"));
    if (!recordNames)
    {
        auto created = vtkSmartPointer<vtkStringArray>::New();
        created->SetName("BAR_GROUP_NAME");
        created->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = 0; cid < oldCellCount + addedCellCount; ++cid)
            created->SetValue(cid, std::string());
        result->GetCellData()->AddArray(created);
        recordNames = created;
    }
    else if (recordNames->GetNumberOfValues() < oldCellCount + addedCellCount)
    {
        const vtkIdType oldValues = recordNames->GetNumberOfValues();
        recordNames->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = oldValues; cid < oldCellCount + addedCellCount; ++cid)
            recordNames->SetValue(cid, std::string());
    }

    auto* placementUuids = vtkStringArray::SafeDownCast(
        result->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
    if (!placementUuids)
    {
        auto created = vtkSmartPointer<vtkStringArray>::New();
        created->SetName("BAR_PLACEMENT_UUID");
        created->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = 0; cid < oldCellCount + addedCellCount; ++cid)
            created->SetValue(cid, std::string());
        result->GetCellData()->AddArray(created);
        placementUuids = created;
    }
    else if (placementUuids->GetNumberOfValues() < oldCellCount + addedCellCount)
    {
        const vtkIdType oldValues = placementUuids->GetNumberOfValues();
        placementUuids->SetNumberOfValues(oldCellCount + addedCellCount);
        for (vtkIdType cid = oldValues; cid < oldCellCount + addedCellCount; ++cid)
            placementUuids->SetValue(cid, std::string());
    }

    int maxElementId = 0;
    for (vtkIdType cid = 0; cid < oldCellCount; ++cid)
    {
        int elementId = static_cast<int>(elementIds->GetTuple1(cid));
        if (elementId <= 0)
        {
            elementId = static_cast<int>(cid + 1);
            elementIds->SetTuple1(cid, elementId);
        }
        maxElementId = qMax(maxElementId, elementId);
    }

    const int installationLayer = -qMax(1, qAbs(firstPlacement.installationLayer));
    const QString recordName = QStringLiteral("杆单元生成记录 %1").arg(recordId);
    for (vtkIdType cid = oldCellCount; cid < oldCellCount + addedCellCount; ++cid)
    {
        matypes->SetTuple1(cid, rodMatype);
        layers->SetTuple1(cid, installationLayer);
        ketypes->SetTuple1(cid, 1);
        elementIds->SetTuple1(cid, ++maxElementId);
        recordIds->SetTuple1(cid, recordId);
        recordNames->SetValue(cid, recordName.toStdString());
        placementUuids->SetValue(cid, firstPlacement.placementUuid.toStdString());
    }

    result->Modified();
    m_importedGrid = result;
    m_hasGrid = true;
    m_sourceFileName.clear();
    markGridModifiedFromDatSource();
    if (m_importSettingsWidget)
        m_importSettingsWidget->setSourceFileName(QString());
    m_splitCacheSource = nullptr;
    m_splitCacheLine = nullptr;
    m_splitCacheNonLine = nullptr;
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid();
    PickManager::instance().updateStructure();
    if (m_gridEditingWidget)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, QString());
    return true;
}

bool MeshModuleController::removeBarElementRecord(int recordId, QString* errMsg)
{
    const auto fail = [errMsg](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };
    if (!m_importedGrid || recordId <= 0)
        return fail(QStringLiteral("杆单元生成记录无效。"));
    normalizeGridAttributeTupleCounts(m_importedGrid);
    vtkDataArray* recordIds = m_importedGrid->GetCellData()->GetArray("BAR_GROUP");
    if (!recordIds)
        return fail(QStringLiteral("当前网格中没有可删除的杆单元生成记录。"));

    const vtkIdType oldPointCount = m_importedGrid->GetNumberOfPoints();
    const vtkIdType cellCount = m_importedGrid->GetNumberOfCells();
    QVector<vtkIdType> retainedCells;
    retainedCells.reserve(static_cast<int>(cellCount));
    QSet<vtkIdType> retainedPointSet;
    bool removed = false;
    for (vtkIdType cid = 0; cid < cellCount; ++cid)
    {
        vtkCell* cell = m_importedGrid->GetCell(cid);
        if (!cell || !cell->GetPointIds())
            continue;
        const bool belongsToRecord =
            cell->GetCellDimension() == 1 &&
            static_cast<int>(recordIds->GetTuple1(cid)) == recordId;
        if (belongsToRecord)
        {
            removed = true;
            continue;
        }
        retainedCells.push_back(cid);
        for (vtkIdType local = 0; local < cell->GetPointIds()->GetNumberOfIds(); ++local)
            retainedPointSet.insert(cell->GetPointIds()->GetId(local));
    }
    if (!removed)
        return fail(QStringLiteral("未找到指定的杆单元生成记录。"));

    QVector<vtkIdType> oldToNew(static_cast<int>(oldPointCount), -1);
    QVector<vtkIdType> retainedPoints;
    retainedPoints.reserve(retainedPointSet.size());
    auto points = vtkSmartPointer<vtkPoints>::New();
    points->SetDataType(m_importedGrid->GetPoints()->GetDataType());
    for (vtkIdType oldPid = 0; oldPid < oldPointCount; ++oldPid)
    {
        if (!retainedPointSet.contains(oldPid))
            continue;
        double xyz[3]{};
        m_importedGrid->GetPoint(oldPid, xyz);
        const vtkIdType newPid = points->InsertNextPoint(xyz);
        oldToNew[static_cast<int>(oldPid)] = newPid;
        retainedPoints.push_back(oldPid);
    }

    auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
    result->SetPoints(points);
    result->Allocate(retainedCells.size());
    for (vtkIdType oldCid : retainedCells)
    {
        vtkCell* cell = m_importedGrid->GetCell(oldCid);
        auto remappedIds = vtkSmartPointer<vtkIdList>::New();
        remappedIds->SetNumberOfIds(cell->GetPointIds()->GetNumberOfIds());
        for (vtkIdType local = 0; local < cell->GetPointIds()->GetNumberOfIds(); ++local)
        {
            const vtkIdType oldPid = cell->GetPointIds()->GetId(local);
            if (oldPid < 0 || oldPid >= oldToNew.size() ||
                oldToNew.at(static_cast<int>(oldPid)) < 0)
            {
                return fail(QStringLiteral("删除杆单元时节点映射失败，原网格数据可能已损坏。"));
            }
            remappedIds->SetId(local, oldToNew.at(static_cast<int>(oldPid)));
        }
        result->InsertNextCell(cell->GetCellType(), remappedIds);
    }

    result->GetFieldData()->DeepCopy(m_importedGrid->GetFieldData());
    result->GetPointData()->CopyAllocate(m_importedGrid->GetPointData(), retainedPoints.size());
    for (vtkIdType newPid = 0; newPid < retainedPoints.size(); ++newPid)
    {
        result->GetPointData()->CopyData(m_importedGrid->GetPointData(),
                                         retainedPoints.at(newPid), newPid);
    }
    result->GetCellData()->CopyAllocate(m_importedGrid->GetCellData(), retainedCells.size());
    for (vtkIdType newCid = 0; newCid < retainedCells.size(); ++newCid)
    {
        result->GetCellData()->CopyData(m_importedGrid->GetCellData(),
                                        retainedCells.at(newCid), newCid);
    }
    normalizeGridAttributeTupleCounts(result, false, false);
    result->Modified();

    QVector<vtkIdType> oldCellToNew(static_cast<int>(cellCount), -1);
    for (vtkIdType newCid = 0; newCid < retainedCells.size(); ++newCid)
        oldCellToNew[static_cast<int>(retainedCells.at(newCid))] = newCid;

    {
        MshPickMap& pick = MeshGridIO::instance().getMeshMapMutable();
        for (auto it = pick.tagSets.begin(); it != pick.tagSets.end(); ++it)
        {
            if (isGridCellDataDomainTag(it.key()) ||
                it.key().category.compare(QStringLiteral("SmeshBoundary"), Qt::CaseInsensitive) == 0)
            {
                continue;
            }
            MeshTagSet& set = it.value();
            const bool hadCells = !set.cellIds.isEmpty();
            if (hadCells)
            {
                QVector<MeshIdType> mapped;
                mapped.reserve(set.cellIds.size());
                for (MeshIdType oldCid : set.cellIds)
                {
                    if (oldCid >= 0 && oldCid < oldCellToNew.size())
                    {
                        const vtkIdType newCid = oldCellToNew.at(static_cast<int>(oldCid));
                        if (newCid >= 0)
                            mapped.push_back(static_cast<MeshIdType>(newCid));
                    }
                }
                set.cellIds = std::move(mapped);
                if (set.cellIds.isEmpty() &&
                    it.key().category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0)
                {
                    set.stale = true;
                }
            }
            if (!set.pointIds.isEmpty())
            {
                QVector<MeshIdType> mappedPts;
                mappedPts.reserve(set.pointIds.size());
                for (MeshIdType oldPid : set.pointIds)
                {
                    if (oldPid >= 0 && oldPid < oldToNew.size())
                    {
                        const vtkIdType newPid = oldToNew.at(static_cast<int>(oldPid));
                        if (newPid >= 0)
                            mappedPts.push_back(static_cast<MeshIdType>(newPid));
                    }
                }
                set.pointIds = std::move(mappedPts);
            }
            if (!set.edgeKeys.isEmpty())
            {
                QVector<MeshIdType> mappedEdges;
                mappedEdges.reserve(set.edgeKeys.size());
                for (MeshIdType edgeKey : set.edgeKeys)
                {
                    const vtkIdType oldCid = static_cast<vtkIdType>(edgeKey >> 4);
                    const qint64 localEdge = static_cast<qint64>(edgeKey & 0xF);
                    if (oldCid >= 0 && oldCid < oldCellToNew.size())
                    {
                        const vtkIdType newCid = oldCellToNew.at(static_cast<int>(oldCid));
                        if (newCid >= 0)
                            mappedEdges.push_back(static_cast<MeshIdType>((static_cast<qint64>(newCid) << 4) | localEdge));
                    }
                }
                set.edgeKeys = std::move(mappedEdges);
            }
            if (!set.faceKeys.isEmpty())
            {
                QVector<MeshIdType> mappedFaces;
                mappedFaces.reserve(set.faceKeys.size());
                for (MeshIdType faceKey : set.faceKeys)
                {
                    const vtkIdType oldCid = static_cast<vtkIdType>(faceKey >> 4);
                    const qint64 localFace = static_cast<qint64>(faceKey & 0xF);
                    if (oldCid >= 0 && oldCid < oldCellToNew.size())
                    {
                        const vtkIdType newCid = oldCellToNew.at(static_cast<int>(oldCid));
                        if (newCid >= 0)
                            mappedFaces.push_back(static_cast<MeshIdType>((static_cast<qint64>(newCid) << 4) | localFace));
                    }
                }
                set.faceKeys = std::move(mappedFaces);
            }
        }
        MeshGridIO::instance().finalizeMeshMapChange(true);
    }

    m_importedGrid = result;
    m_hasGrid = m_importedGrid->GetNumberOfCells() > 0;
    m_sourceFileName.clear();
    markGridModifiedFromDatSource();
    if (m_importSettingsWidget)
        m_importSettingsWidget->setSourceFileName(QString());
    m_splitCacheSource = nullptr;
    m_splitCacheLine = nullptr;
    m_splitCacheNonLine = nullptr;
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid();
    PickManager::instance().updateStructure();
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    if (m_gridEditingWidget)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, QString());
    return true;
}

bool MeshModuleController::moveIsolatedBarEndpoints(
    vtkUnstructuredGrid* expected, const QHash<qint64, std::array<double, 3>>& positions)
{
    if (!expected || expected != m_importedGrid.GetPointer() || positions.isEmpty())
        return false;
    vtkPoints* points = expected->GetPoints();
    auto* types = expected->GetCellData()->GetArray("KETYPE");
    QSet<qint64> seen;
    for (vtkIdType i = 0; i < expected->GetNumberOfCells(); ++i)
    {
        vtkIdType count = 0;
        const vtkIdType* ids = nullptr;
        expected->GetCellPoints(i, count, ids);
        for (vtkIdType j = 0; j < count; ++j)
        {
            const qint64 pid = ids[j];
            auto it = positions.constFind(pid);
            if (it == positions.cend())
                continue;
            if (seen.contains(pid) || count != 2 || expected->GetCellType(i) != VTK_LINE ||
                (types && int(types->GetTuple1(i)) != 1))
                return false;
            double other[3];
            points->GetPoint(ids[1-j], other);
            double length2 = 0;
            for (int k = 0; k < 3; ++k)
            {
                const double delta = it.value()[k] - other[k];
                length2 += delta * delta;
            }
            if (!std::isfinite(length2) || length2 < 1.e-10)
                return false;
            seen.insert(pid);
        }
    }
    if (seen.size() != positions.size())
        return false;
    // Validate the entire selection before editing any point.
    for (auto it = positions.cbegin(); it != positions.cend(); ++it)
        points->SetPoint(it.key(), it.value().data());
    points->Modified();
    expected->Modified();
    markGridModifiedFromDatSource();
    m_splitCacheSource = nullptr;
    m_splitCacheLine = nullptr;
    m_splitCacheNonLine = nullptr;
    m_loadedLineDisplayCache = nullptr;
    displayCurrentGrid(false);
    PickManager::instance().updateStructure();
    if (m_gridEditingWidget)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, QString());
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    return true;
}

bool MeshModuleController::updateBarElementRecord(int recordId, int installationLayer, int matype,
                                                  QString* errMsg)
{
    const auto fail = [errMsg](const QString& message)
    {
        if (errMsg)
            *errMsg = message;
        return false;
    };
    if (errMsg)
        errMsg->clear();
    if (!m_importedGrid || recordId <= 0)
        return fail(QStringLiteral("锚杆生成记录无效。"));
    if (matype != 0 && (matype < FIRST_AUTO_MATYPE || matype > MAX_SOLVER_MATYPE))
        return fail(QStringLiteral("锚杆材料编号必须在 3 至 300 之间。"));

    normalizeGridAttributeTupleCounts(m_importedGrid);
    vtkDataArray* recordIds = m_importedGrid->GetCellData()->GetArray("BAR_GROUP");
    vtkDataArray* matypes = m_importedGrid->GetCellData()->GetArray("MATYPE");
    vtkDataArray* layers = m_importedGrid->GetCellData()->GetArray("LAYER");
    if (!recordIds || !matypes || !layers)
        return fail(QStringLiteral("当前网格缺少锚杆记录属性，无法修改。"));

    const vtkIdType totalCells = m_importedGrid->GetNumberOfCells();
    if (matype >= FIRST_AUTO_MATYPE)
    {
        int hostDimension = 0;
        for (vtkIdType cid = 0; cid < totalCells; ++cid)
        {
            hostDimension = qMax(hostDimension, meshDisplayCellDimensionFast(m_importedGrid, cid));
            if (hostDimension >= 3)
                break;
        }
        if (hostDimension >= 2)
        {
            for (vtkIdType cid = 0; cid < totalCells && cid < matypes->GetNumberOfTuples(); ++cid)
            {
                if (meshDisplayCellDimensionFast(m_importedGrid, cid) == hostDimension &&
                    static_cast<int>(matypes->GetTuple1(cid)) == matype)
                {
                    return fail(QStringLiteral("材料编号 %1 已被实体网格使用，请改用独立锚杆材料编号。")
                                    .arg(matype));
                }
            }
        }
    }

    const int normalizedLayer = -qMax(1, qAbs(installationLayer));
    bool found = false;
    bool changed = false;
    for (vtkIdType cid = 0; cid < totalCells; ++cid)
    {
        if (meshDisplayCellDimensionFast(m_importedGrid, cid) != 1 ||
            cid >= recordIds->GetNumberOfTuples() ||
            static_cast<int>(recordIds->GetTuple1(cid)) != recordId)
        {
            continue;
        }
        found = true;
        if (static_cast<int>(layers->GetTuple1(cid)) != normalizedLayer)
        {
            layers->SetTuple1(cid, normalizedLayer);
            changed = true;
        }
        if (matype >= FIRST_AUTO_MATYPE &&
            static_cast<int>(matypes->GetTuple1(cid)) != matype)
        {
            matypes->SetTuple1(cid, matype);
            changed = true;
        }
    }
    if (!found)
        return fail(QStringLiteral("未找到指定的锚杆生成记录。"));
    if (!changed)
        return true;

    markGridModifiedFromDatSource();
    layers->Modified();
    matypes->Modified();
    m_importedGrid->GetCellData()->Modified();
    m_importedGrid->Modified();
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid(false);
    PickManager::instance().updateStructure();
    EventManager::instance().sendEvent(QStringLiteral("mesh.groups.changed"), {});
    if (m_gridEditingWidget)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, QString());
    return true;
}

QVector<BarElementRecordInfo> MeshModuleController::barElementRecords() const
{
    QVector<BarElementRecordInfo> result;
    if (!m_importedGrid)
        return result;
    normalizeGridAttributeTupleCounts(m_importedGrid);
    vtkDataArray* recordIds = m_importedGrid->GetCellData()->GetArray("BAR_GROUP");
    if (!recordIds)
        return result;
    vtkDataArray* matypes = m_importedGrid->GetCellData()->GetArray("MATYPE");
    vtkDataArray* layers = m_importedGrid->GetCellData()->GetArray("LAYER");
    auto* placementUuids = vtkStringArray::SafeDownCast(
        m_importedGrid->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
    QMap<int, BarElementRecordInfo> byId;
    for (vtkIdType cid = 0; cid < m_importedGrid->GetNumberOfCells(); ++cid)
    {
        const int id = static_cast<int>(recordIds->GetTuple1(cid));
        vtkCell* cell = m_importedGrid->GetCell(cid);
        if (id <= 0 || !cell || cell->GetCellDimension() != 1)
            continue;
        BarElementRecordInfo& info = byId[id];
        info.id = id;
        ++info.cellCount;
        if (matypes)
            info.matype = static_cast<int>(matypes->GetTuple1(cid));
        if (layers)
            info.installationLayer = -qMax(1, qAbs(static_cast<int>(layers->GetTuple1(cid))));
        if (placementUuids && cid < placementUuids->GetNumberOfValues())
            info.placementUuid = QString::fromStdString(placementUuids->GetValue(cid));
    }
    for (auto it = byId.constBegin(); it != byId.constEnd(); ++it)
        result.push_back(it.value());
    return result;
}

bool MeshModuleController::setBarPlacementMatype(const QString& placementUuid,
                                                   int matype,
                                                   QString* errMsg)
{
    if (errMsg)
        errMsg->clear();
    if (placementUuid.trimmed().isEmpty())
    {
        if (errMsg)
            *errMsg = QStringLiteral("锚杆布置节点无效。");
        return false;
    }
    if (matype < FIRST_AUTO_MATYPE || matype > MAX_SOLVER_MATYPE)
    {
        if (errMsg)
            *errMsg = QStringLiteral("锚杆材料编号必须在 3 至 300 之间。");
        return false;
    }
    if (!m_importedGrid)
        return true;

    normalizeGridAttributeTupleCounts(m_importedGrid);
    vtkDataArray* matypes = m_importedGrid->GetCellData()->GetArray("MATYPE");
    int hostDimension = 0;
    const vtkIdType totalCells = m_importedGrid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < totalCells; ++cid)
    {
        hostDimension = qMax(hostDimension, meshDisplayCellDimensionFast(m_importedGrid, cid));
        if (hostDimension >= 3)
            break;
    }
    if (matypes && hostDimension >= 2)
    {
        for (vtkIdType cid = 0; cid < totalCells &&
                                cid < matypes->GetNumberOfTuples(); ++cid)
        {
            if (meshDisplayCellDimensionFast(m_importedGrid, cid) == hostDimension &&
                static_cast<int>(matypes->GetTuple1(cid)) == matype)
            {
                if (errMsg)
                    *errMsg = QStringLiteral(
                        "材料编号 %1 已被实体网格使用。锚杆请使用独立材料编号；不同锚杆布置节点可以共用同一锚杆材料编号。")
                                  .arg(matype);
                return false;
            }
        }
    }
    auto* placementUuids = vtkStringArray::SafeDownCast(
        m_importedGrid->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
    if (!matypes || !placementUuids)
        return true; // 当前节点还没有实际生成锚杆。

    bool changed = false;
    const vtkIdType cellCount = totalCells;
    for (vtkIdType cid = 0; cid < cellCount; ++cid)
    {
        if (meshDisplayCellDimensionFast(m_importedGrid, cid) != 1 ||
            cid >= placementUuids->GetNumberOfValues())
            continue;
        const QString uuid = QString::fromStdString(placementUuids->GetValue(cid));
        if (uuid != placementUuid)
            continue;
        if (static_cast<int>(matypes->GetTuple1(cid)) != matype)
        {
            matypes->SetTuple1(cid, matype);
            changed = true;
        }
    }

    if (!changed)
        return true;

    markGridModifiedFromDatSource();
    matypes->Modified();
    m_importedGrid->GetCellData()->Modified();
    m_importedGrid->Modified();
    syncPickMapGroupingFromGrid(m_importedGrid);
    displayCurrentGrid(false);
    PickManager::instance().updateStructure();
    if (m_gridEditingWidget)
        m_gridEditingWidget->setEditableGrid(m_importedGrid, QString());
    return true;
}

void MeshModuleController::setBarPlacementDisplayMode(bool active)
{
    if (!m_visualWidgetService || !m_importedGrid)
        return;

    if (!active)
    {
        // 重新走统一网格显示逻辑，完整恢复用户原来的颜色/筛选/不透明度设置。
        displayCurrentGrid(false);
        return;
    }

    if (!m_previewSurfaceActor || !m_previewLineActor || !m_previewLineMapper)
        displayCurrentGrid(false);

    if (m_previewSurfaceActor)
    {
        auto* prop = m_previewSurfaceActor->GetProperty();
        prop->SetOpacity(1.0);
        prop->SetColor(0.78, 0.80, 0.82);
        prop->EdgeVisibilityOn();
        prop->SetEdgeColor(0.58, 0.61, 0.64);
        prop->SetLineWidth(0.7);
        if (m_previewSurfaceMapper)
            m_previewSurfaceMapper->ScalarVisibilityOff();
    }

    if (m_previewLineActor)
    {
        auto* prop = m_previewLineActor->GetProperty();
        prop->SetOpacity(1.0);
        prop->SetLineWidth(1.8);
        prop->SetSpecular(0.0);
        prop->RenderLinesAsTubesOff();
        // 锚杆统一一种显示颜色；材料编号只作为计算属性，不再按 MATYPE 变色。
        prop->SetColor(232.0 / 255.0, 126.0 / 255.0, 48.0 / 255.0);
    }

    if (m_previewLineMapper)
        m_previewLineMapper->ScalarVisibilityOff();

    m_visualWidgetService->render();
}

void MeshModuleController::setEdgeControlRules(const QVector<EdgeControlRule>& rules)
{
    m_edgeRules = rules;
}

void MeshModuleController::setFaceControlRules(const QVector<FaceControlRule>& rules)
{
    m_faceRules = rules;
}

void MeshModuleController::setVolumeControlRules(const QVector<VolumeControlRule>& rules)
{
    m_volumeRules = rules;
}

QVector<EdgeControlRule> MeshModuleController::edgeControlRules() const
{
    return m_edgeRules;
}

QVector<FaceControlRule> MeshModuleController::faceControlRules() const
{
    return m_faceRules;
}

QVector<VolumeControlRule> MeshModuleController::volumeControlRules() const
{
    return m_volumeRules;
}
void MeshModuleController::bindSmeshPage(BasePage* page)
{
    if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(page)) {
        connect(global,&MeshGlobalMeshingWidget::logMessage,this,[](const QString& text){
            if(auto* out=ServiceRegistry::instance().getService<OutputService>())out->outputLog(text);
        });
        connect(global,&MeshGlobalMeshingWidget::configureDecomposeRequested,this,[this]{
            addSmeshPartition();
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            auto* pNode=root?findDirectChildByKind(root,QStringLiteral("SmeshPartition")):nullptr;
            if(auto* partition=pNode?dynamic_cast<MeshSmeshPartitionWidget*>(pNode->getPage()):nullptr)
                partition->openAutoTab();
        });
        connect(global,&MeshGlobalMeshingWidget::configurePartitionForVolumeRequested,this,[this](int volumeId){
            addSmeshPartition();
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            auto* pNode=root?findDirectChildByKind(root,QStringLiteral("SmeshPartition")):nullptr;
            if(auto* partition=pNode?dynamic_cast<MeshSmeshPartitionWidget*>(pNode->getPage()):nullptr)
                partition->openManualTab(volumeId);
        });
        connect(global,&MeshGlobalMeshingWidget::assignRegionalMethodRequested,this,[this](int volumeId){
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(!root) return;
            ProjectNode* sNode=findDirectChildByKind(root,QStringLiteral("SmeshSweep"));
            if(!sNode) {
                addSmeshSweep();
                sNode=findDirectChildByKind(root,QStringLiteral("SmeshSweep"));
            }
            if(auto* sweep=sNode?dynamic_cast<MeshSmeshSweepWidget*>(sNode->getPage()):nullptr) {
                sweep->addOrSelectRegionalMethod(volumeId);
                if(auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>())
                    pm->setCurrentItem(sNode);
            }
        });
        connect(global,&MeshGlobalMeshingWidget::markVolumeForceTetRequested,this,[this,global](int volumeId){
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(!root) return;
            ProjectNode* tetSubNode=nullptr;
            for(auto* child:root->getChildren()) {
                if(auto* sub=dynamic_cast<MeshSmeshSubmeshWidget*>(child->getPage())) {
                    if(sub->settings().dimension==3 && sub->settings().algorithmMode==SmeshMeshOptions::ForceTet) {
                        tetSubNode=child;
                        break;
                    }
                }
            }
            if(!tetSubNode) {
                addSmeshSubmesh(3, root->getUuid());
                const auto children=root->getChildren();
                if(!children.isEmpty()) tetSubNode=children.last();
                if(auto* sub=tetSubNode?dynamic_cast<MeshSmeshSubmeshWidget*>(tetSubNode->getPage()):nullptr)
                    sub->setDisplayName(tr("四面体区域"));
            }
            if(auto* sub=tetSubNode?dynamic_cast<MeshSmeshSubmeshWidget*>(tetSubNode->getPage()):nullptr) {
                sub->addForceTetVolume(volumeId);
                global->invalidateAutomaticPreviewCache();
                if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>()) {
                    if (auto* pNode = findDirectChildByKind(root, QStringLiteral("SmeshPartition")))
                        pm->setCurrentItem(pNode);
                }
            }
        });
    }
    if(auto* sub=dynamic_cast<MeshSmeshSubmeshWidget*>(page)) {
        sub->setAvailableEntities([this,sub](int dim){return availableSubmeshEntities(sub->getUuid(),dim);});
        sub->setReservedVolumeIds([this]{return sweptCadVolumeIds();});
        connect(sub,&MeshSmeshSubmeshWidget::computeRequested,this,&MeshModuleController::generateSmeshSubmesh);
        connect(sub,&MeshSmeshSubmeshWidget::computeSingleDomainRequested,this,&MeshModuleController::generateSingleDomainSubmesh);
        connect(sub,&MeshSmeshSubmeshWidget::restoreAutoRequested,this,[this,sub]{
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr) {
                global->syncAutoDomainNodes(true, false, sub->getUuid());
                global->updateSchemeActionUi();
            }
        });
        connect(sub,&MeshSmeshSubmeshWidget::configurationChanged,this,[this,sub]{
            auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
            if(auto* node=pm?pm->findNodeByUuid(sub->getUuid()):nullptr)node->setText(0,sub->settings().name);
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr) {
                global->invalidateAutomaticPreviewCache();
                global->updateSchemeActionUi();
            }
        });
    }
    if(auto* sweep=dynamic_cast<MeshSmeshSweepWidget*>(page)) {
        connect(sweep,&MeshSmeshSweepWidget::partitionRequested,this,[this]{
            addSmeshPartition();
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            auto* pNode=root?findDirectChildByKind(root,QStringLiteral("SmeshPartition")):nullptr;
            if(auto* partition=pNode?dynamic_cast<MeshSmeshPartitionWidget*>(pNode->getPage()):nullptr)
                partition->openAutoTab();
        });
        connect(sweep,&MeshSmeshSweepWidget::previewRequested,this,[sweep](MeshControlSelectionPresentation* presentation){
            auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
            auto* node=pm?pm->findNodeByUuid(sweep->getUuid()):nullptr;
            if(auto* parent=node?dynamic_cast<ProjectNode*>(node->parent()):nullptr)
                if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage()))
                    global->previewAutomaticPlan(sweep, presentation);
        });
        connect(sweep,&MeshSmeshSweepWidget::autoPreviewRestoreRequested,this,[sweep](MeshControlSelectionPresentation* presentation){
            auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
            auto* node=pm?pm->findNodeByUuid(sweep->getUuid()):nullptr;
            if(auto* parent=node?dynamic_cast<ProjectNode*>(node->parent()):nullptr)
                if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage()))
                    global->restoreAutomaticPreview(sweep, presentation);
        });
        connect(sweep,&MeshSmeshSweepWidget::computeRequested,this,[this,sweep]{
            auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
            auto* node=pm?pm->findNodeByUuid(sweep->getUuid()):nullptr;
            if(auto* parent=node?dynamic_cast<ProjectNode*>(node->parent()):nullptr)
                if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage()))global->generateSubmesh();
        });
        connect(sweep,&MeshSmeshSweepWidget::configurationChanged,this,[this,sweep]{
            auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
            if(auto* node=pm?pm->findNodeByUuid(sweep->getUuid()):nullptr)node->setText(0,sweep->settings().name);
            refreshVolumeScopeOwnership();
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr)
                global->invalidateAutomaticPreviewCache();
        });
    }
    if(auto* partition=dynamic_cast<MeshSmeshPartitionWidget*>(page)) {
        connect(partition,&MeshSmeshPartitionWidget::logMessage,this,[](const QString& text){
            if(auto* out=ServiceRegistry::instance().getService<OutputService>())out->outputLog(text);
        });
        connect(partition,&MeshSmeshPartitionWidget::partitionChanged,this,[this]{
            if(!m_gridNode)return;
            auto* globalNode=findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing"));
            if(auto* global=globalNode?dynamic_cast<MeshGlobalMeshingWidget*>(globalNode->getPage()):nullptr) {
                global->refreshDecomposeSummary();
                global->invalidateAutomaticPreviewCache();
                global->updateSchemeActionUi();
            }
            for(auto* root:m_gridNode->getChildren())for(auto* child:root->getChildren())
                if(auto* sweep=dynamic_cast<MeshSmeshSweepWidget*>(child->getPage()))
                    sweep->invalidatePartitionTasks();
        });
        connect(partition,&MeshSmeshPartitionWidget::autoDecomposeChanged,this,[this]{
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr) {
                global->refreshDecomposeSummary();
                global->invalidateAutomaticPreviewCache();
                global->updateSchemeActionUi();
            }
        });
        connect(partition,&MeshSmeshPartitionWidget::autoPreviewRequested,this,[this,partition](MeshControlSelectionPresentation* presentation){
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr)
                global->previewAutomaticPlan(partition, presentation);
        });
        connect(partition,&MeshSmeshPartitionWidget::autoPreviewRestoreRequested,this,[this,partition](MeshControlSelectionPresentation* presentation){
            auto* root=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
            if(auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr)
                global->restoreAutomaticPreview(partition, presentation);
        });
    }
}

QSet<int> MeshModuleController::sweptCadVolumeIds() const
{
    QSet<int> ids;
    auto* global=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
    if (!global) return ids;
    for (auto* child:global->getChildren()) {
        if (auto* sweep=dynamic_cast<MeshSmeshSweepWidget*>(child->getPage()))
            ids.unite(sweep->assignedCadVolumeIds());
    }
    return ids;
}

void MeshModuleController::refreshVolumeScopeOwnership()
{
    auto* global=m_gridNode?findDirectChildByKind(m_gridNode,QStringLiteral("GlobalMeshing")):nullptr;
    if (!global) return;
    for (auto* child:global->getChildren()) {
        if (auto* sub=dynamic_cast<MeshSmeshSubmeshWidget*>(child->getPage()))
            if (sub->settings().dimension==3) sub->refreshEntities();
    }
}

QStringList MeshModuleController::availableSubmeshEntities(const QString& uuid,int dimension) const
{
    auto* pre=ServiceRegistry::instance().getService<PreProcessingService>();
    auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* node=pm?pm->findNodeByUuid(uuid):nullptr;
    if(!pre||!node)return {};
    auto* parent=dynamic_cast<ProjectNode*>(node->parent());
    if(auto* scope=parent?dynamic_cast<MeshSmeshSubmeshWidget*>(parent->getPage()):nullptr) {
        const auto settings=scope->settings();QStringList ids;
        for(int id:settings.entityIds)for(const auto& child:pre->entitySubshapeIds(settings.dimension,id,dimension))
            if(!ids.contains(child))ids.push_back(child);
        return ids;
    }
    if(auto* global=parent?dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage()):nullptr;
       global && !global->usesAllGeometry()) {
        QStringList ids;
        for(int id:global->selectedGeometryIds()) {
            if(dimension==global->meshingDimension()) ids.append(QString::number(id));
            else for(const auto& child:pre->entitySubshapeIds(global->meshingDimension(),id,dimension))
                if(!ids.contains(child))ids.append(child);
        }
        return ids;
    }
    return pre->listEntityIds(dimension);
}

void MeshModuleController::addSmeshSubmesh(int dimension,const QString& parentUuid)
{
    if(!m_gridNode||dimension<1||dimension>3)return;
    auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* parent=pm?pm->findNodeByUuid(parentUuid):nullptr;
    if(!parent)return;
    int parentDimension=0;
    if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage()))parentDimension=global->meshingDimension()+1;
    if(auto* sub=dynamic_cast<MeshSmeshSubmeshWidget*>(parent->getPage()))parentDimension=sub->settings().dimension;
    if(parentDimension<=dimension)return;
    auto* page=new MeshSmeshSubmeshWidget(dimension);
    const QString kind=dimension==3?"SmeshVolumeSubmesh":dimension==2?"SmeshFaceSubmesh":"SmeshEdgeSubmesh";
    const QString prefix=dimension==3?tr("体网格设置"):dimension==2?tr("面网格设置"):tr("边网格设置");
    QSet<QString> names;
    for(auto* child:parent->getChildren())names.insert(child->text(0));
    int number=1;
    while(names.contains(prefix+QStringLiteral("-%1").arg(number)))++number;
    page->setDisplayName(prefix+QStringLiteral("-%1").arg(number));
    bindSmeshPage(page);
    auto* node=new ProjectNode(page->settings().name,QUuid::createUuid().toString(),page);
    node->setData(0,ProjectNode::RoleUuid,node->getUuid());node->setData(0,ProjectNode::RoleKind,kind);node->setData(0,ProjectNode::RoleModule,"Mesh");parent->addChild(node);
    if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage())) global->updateSchemeActionUi();
    parent->setExpanded(true);if(pm)pm->setCurrentItem(node);
}

void MeshModuleController::addSmeshSweep()
{
    if(!m_gridNode)return;
    auto* global=findDirectChildByKind(m_gridNode,"GlobalMeshing");
    if(!global){onMeshGlobal();global=findDirectChildByKind(m_gridNode,"GlobalMeshing");}
    auto* globalPage=global?dynamic_cast<MeshGlobalMeshingWidget*>(global->getPage()):nullptr;
    if(!globalPage)return;
    if(globalPage->meshingDimension()!=3){QMessageBox::warning(nullptr,tr("扫掠网格"),tr("请先在整体剖分中选择三维体网格。"));return;}
    auto* page=new MeshSmeshSweepWidget();
    const QString prefix=tr("扫掠/六面体设置");
    QSet<QString> names;
    for(auto* child:global->getChildren())names.insert(child->text(0));
    int number=1;
    while(names.contains(prefix+QStringLiteral("-%1").arg(number)))++number;
    page->setDisplayName(prefix+QStringLiteral("-%1").arg(number));
    bindSmeshPage(page);
    auto* node=new ProjectNode(page->settings().name,QUuid::createUuid().toString(),page);
    node->setData(0,ProjectNode::RoleUuid,node->getUuid());node->setData(0,ProjectNode::RoleKind,"SmeshSweep");node->setData(0,ProjectNode::RoleModule,"Mesh");global->addChild(node);global->setExpanded(true);
    page->setMeshPlanIdentity(node->getUuid(),node->text(0));
    page->setPartitionPlanIdentity(global->getUuid());
    globalPage->updateSchemeActionUi();
    if(auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>())pm->setCurrentItem(node);
}

void MeshModuleController::addSmeshPartition()
{
    if(!m_gridNode)return;
    auto* root=findDirectChildByKind(m_gridNode,"GlobalMeshing");
    if(!root){onMeshGlobal();root=findDirectChildByKind(m_gridNode,"GlobalMeshing");}
    auto* global=root?dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()):nullptr;
    if(!global||global->meshingDimension()!=3)return;
    auto* node=findDirectChildByKind(root,"SmeshPartition");
    if(!node) {
        if (MeshSmeshWorkflowState::autoDecomposeConfigForPlan(root->getUuid()).strategies == 0) {
            MeshSmeshWorkflowState::setAutoDecomposeConfigForPlan(root->getUuid(), {});
            global->refreshDecomposeSummary();
        }
        auto* page=new MeshSmeshPartitionWidget();bindSmeshPage(page);
        node=new ProjectNode(tr("辅助分块"),QUuid::createUuid().toString(),page);
        node->setData(0,ProjectNode::RoleUuid,node->getUuid());node->setData(0,ProjectNode::RoleKind,"SmeshPartition");
        node->setData(0,ProjectNode::RoleModule,"Mesh");root->addChild(node);root->setExpanded(true);
        page->setMeshPlanIdentity(root->getUuid(),root->text(0));
        global->updateSchemeActionUi();
    }
    if(auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>())pm->setCurrentItem(node);
}

void MeshModuleController::generateSmeshSubmesh(const QString& uuid)
{
    auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* node=uuid.isEmpty() && m_gridNode
        ? findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"))
        : pm?pm->findNodeByUuid(uuid):nullptr;
    const bool singleVolume=node && node->data(0,ProjectNode::RoleKind).toString()=="SmeshVolumeSubmesh";
    for(auto* current=node;current;current=dynamic_cast<ProjectNode*>(current->parent()))
        if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(current->getPage())){
            global->generateSubmesh(singleVolume?uuid:QString());
            return;
        }
}

void MeshModuleController::generateSingleDomainSubmesh(const QString& uuid)
{
    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
    if (!node || node->data(0, ProjectNode::RoleKind).toString() != QStringLiteral("SmeshVolumeSubmesh"))
        return;
    for (auto* current = node; current; current = dynamic_cast<ProjectNode*>(current->parent())) {
        if (auto* global = dynamic_cast<MeshGlobalMeshingWidget*>(current->getPage())) {
            global->generateDomainSubmesh(uuid, node->getPage());
            return;
        }
    }
}

void MeshModuleController::autoCreateDomainSubmeshes()
{
    if (!m_gridNode)
        return;
    auto* root = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    if (!root) {
        onMeshGlobal();
        root = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    }
    auto* global = root ? dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()) : nullptr;
    if (!global || global->meshingDimension() != 3) {
        QMessageBox::information(nullptr, tr("按特征自动分域"), tr("请先在「整体剖分」中选择三维体网格。"));
        return;
    }
    auto* pre = ServiceRegistry::instance().getService<PreProcessingService>();
    auto snap = pre ? pre->nativeCadSnapshot() : std::shared_ptr<const NativeCadSnapshot>{};
    if (!snap || snap->shape.IsNull() || snap->entities[3].Extent() <= 0) {
        QMessageBox::warning(nullptr, tr("按特征自动分域"), tr("请先导入或创建三维实体几何模型。"));
        return;
    }

    QVector<int> scopeIds;
    if (!global->usesAllGeometry()) {
        for (int id : global->selectedGeometryIds())
            if (id > 0) scopeIds.push_back(id);
    }
    const QSet<int> reservedSweeps = sweptCadVolumeIds();
    const int initialTargetFineness =
        std::clamp(global->saveJson().value(QStringLiteral("smesh_fineness")).toInt(2), 0, 4);
    MeshDomainClassificationResult classified =
        MeshDomainClassifier::classify(*snap, scopeIds, reservedSweeps, initialTargetFineness);
    if (classified.groups.isEmpty()) {
        QMessageBox::information(nullptr, tr("按特征自动分域"), tr("当前可选范围内没有可分域的三维实体（可能已全部由扫掠任务占用）。"));
        return;
    }

    QList<ProjectNode*> existingDomainNodes;
    for (auto* child : root->getChildren()) {
        if (child && child->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("SmeshVolumeSubmesh"))
            existingDomainNodes.push_back(child);
    }

    QDialog dialog(global->isVisible() ? global : nullptr);
    dialog.setWindowTitle(tr("按特征自动分域预览"));
    dialog.resize(840, 460);
    auto* layout = new QVBoxLayout(&dialog);

    auto* densityRow = new QHBoxLayout();
    densityRow->addWidget(new QLabel(tr("目标网格粗细："), &dialog));
    auto* finenessCombo = new QComboBox(&dialog);
    finenessCombo->addItem(tr("极粗（推荐大装配）"), 0);
    finenessCombo->addItem(tr("粗"), 1);
    finenessCombo->addItem(tr("标准"), 2);
    finenessCombo->addItem(tr("细"), 3);
    finenessCombo->addItem(tr("极细"), 4);
    const int comboIdx = finenessCombo->findData(initialTargetFineness);
    if (comboIdx >= 0)
        finenessCombo->setCurrentIndex(comboIdx);
    densityRow->addWidget(finenessCombo);
    densityRow->addStretch();
    layout->addLayout(densityRow);

    auto* intro = new QLabel(&dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* table = new QTableWidget(&dialog);
    table->setColumnCount(8);
    table->setHorizontalHeaderLabels({
        tr("节点名称"), tr("几何体数"), tr("特征类型"), tr("尺度范围"),
        tr("建议最大 / 最小尺寸"), tr("细化程度"), tr("曲率细化"), tr("预估单元")
    });
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);

    const QStringList finenessNames{tr("极粗"), tr("粗"), tr("标准"), tr("细"), tr("极细")};
    auto* stagedModeCheck = new QCheckBox(
        tr("使用非共形分批快速模式（取消勾选「统一共享拓扑」，相邻域不共节点，仅用于快速预览）"),
        &dialog);
    auto populatePreview = [&](int tf) {
        classified = MeshDomainClassifier::classify(*snap, scopeIds, reservedSweeps, tf);
        stagedModeCheck->setChecked(false);
        intro->setText(
            tr("已根据拓扑特征（规则六面体 / 简单扫掠 / 多孔板 / 复杂曲面）与几何尺度识别出以下 %1 个独立网格域（总预估单元约 %2）。\n"
               "确认后将在「整体剖分」下创建对应的「体网格设置」树节点，所有参数均可独立修改，并支持单域快速增量生成。")
                .arg(classified.groups.size()).arg(classified.totalEstimatedCells));
        table->setRowCount(classified.groups.size());
        for (int i = 0; i < classified.groups.size(); ++i) {
            const auto& g = classified.groups[i];
            auto* nameItem = new QTableWidgetItem(g.name);
            nameItem->setToolTip(g.summary);
            table->setItem(i, 0, nameItem);
            table->setItem(i, 1, new QTableWidgetItem(QString::number(g.solidUiIds.size())));
            table->setItem(i, 2, new QTableWidgetItem(MeshDomainClassifier::domainClassName(g.domainClass)));
            table->setItem(i, 3, new QTableWidgetItem(QStringLiteral("%1 ~ %2").arg(g.minExtent, 0, 'g', 4).arg(g.maxExtent, 0, 'g', 4)));
            const QString minText = (g.recommendedMinMode == 1)
                ? QString::number(g.recommendedMinSize, 'g', 4)
                : tr("自动");
            table->setItem(i, 4, new QTableWidgetItem(QStringLiteral("%1 / %2")
                                                        .arg(g.recommendedMaxSize, 0, 'g', 4)
                                                        .arg(minText)));
            table->setItem(i, 5, new QTableWidgetItem(finenessNames.value(std::clamp(g.recommendedFineness, 0, 4))));
            const QString curvLabel = g.recommendedSurfaceCurvature == 0
                ? tr("关闭")
                : (g.recommendedFineness == 0 ? tr("启用（极粗防孔爆）") : tr("启用"));
            table->setItem(i, 6, new QTableWidgetItem(curvLabel));
            table->setItem(i, 7, new QTableWidgetItem(QString::number(g.estimatedCells)));
        }
    };
    populatePreview(initialTargetFineness);
    connect(finenessCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [&](int idx) {
                populatePreview(finenessCombo->itemData(idx).toInt());
            });
    layout->addWidget(table, 1);

    auto* replaceCheck = new QCheckBox(
        tr("替换现有的 %1 个「体网格设置」节点").arg(existingDomainNodes.size()), &dialog);
    replaceCheck->setChecked(!existingDomainNodes.isEmpty());
    replaceCheck->setVisible(!existingDomainNodes.isEmpty());
    layout->addWidget(replaceCheck);
    layout->addWidget(stagedModeCheck);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("创建分域节点"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;

    if (replaceCheck->isChecked()) {
        for (ProjectNode* oldNode : existingDomainNodes) {
            if (oldNode) removeSmeshNode(oldNode->getUuid());
        }
    }

    QSet<QString> usedNames;
    for (auto* child : root->getChildren())
        usedNames.insert(child->text(0));

    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    ProjectNode* firstCreated = nullptr;
    bool hasComplexCurved = false;
    for (const auto& g : classified.groups) {
        if (g.domainClass == MeshDomainClass::ComplexCurved)
            hasComplexCurved = true;
        QString nodeName = g.name;
        int suffix = 2;
        while (usedNames.contains(nodeName))
            nodeName = QStringLiteral("%1-%2").arg(g.name).arg(suffix++);
        usedNames.insert(nodeName);

        auto* page = new MeshSmeshSubmeshWidget(3);
        bindSmeshPage(page);
        auto* node = new ProjectNode(nodeName, QUuid::createUuid().toString(), page);
        node->setData(0, ProjectNode::RoleUuid, node->getUuid());
        node->setData(0, ProjectNode::RoleKind, QStringLiteral("SmeshVolumeSubmesh"));
        node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
        root->addChild(node);
        page->applyAutoDomainPreset(nodeName, g.solidUiIds, g.recommendedMaxSize,
                                    g.recommendedMinMode, g.recommendedMinSize,
                                    g.recommendedFineness, g.recommendedSurfaceCurvature,
                                    g.recommendedAlgorithmMode, g.recommendedOptimize,
                                    static_cast<int>(g.domainClass));
        node->setText(0, page->settings().name);
        if (!firstCreated)
            firstCreated = node;
    }

    const int chosenFineness = finenessCombo->currentData().toInt();
    if (auto* globalFinenessCombo = global->findChild<QComboBox*>(QStringLiteral("smeshFineness"))) {
        const int targetTier = MeshAutoSizingFormula::densityTierFromNativeFineness(chosenFineness);
        const int targetIdx = globalFinenessCombo->findData(targetTier);
        if (targetIdx >= 0 && globalFinenessCombo->currentIndex() != targetIdx)
            globalFinenessCombo->setCurrentIndex(targetIdx);
    }

    root->setExpanded(true);
    bool enabledFallbackForCurved = false;
    if (hasComplexCurved && !global->allowTetFallback()) {
        global->setAllowTetFallback(true);
        enabledFallbackForCurved = true;
    }
    bool disabledPartitionForStaged = false;
    if (stagedModeCheck->isChecked() && global->autoPartition()) {
        global->setAutoPartition(false);
        disabledPartitionForStaged = true;
    }
    global->invalidateAutomaticPreviewCache();
    if (pm && firstCreated)
        pm->setCurrentItem(firstCreated);
    if (auto* out = ServiceRegistry::instance().getService<OutputService>()) {
        if (enabledFallbackForCurved)
            out->outputLog(tr("检测到复杂曲面域，已自动勾选「允许复杂域回退四面体」以支持混合网格划分。"));
        if (disabledPartitionForStaged)
            out->outputLog(tr("已切换为按域独立分批划分；若需相邻域严格共节点，可在「整体剖分」中重新启用共享拓扑。"));
        out->outputLog(tr("已自动创建 %1 个体网格分域节点（总计 %2 个几何体，预估总单元 %3）：可在左侧树中微调或单域增量生成。")
                           .arg(classified.groups.size()).arg(classified.solids.size()).arg(classified.totalEstimatedCells));
    }
}

void MeshModuleController::ensureAutoMeshNodes(int targetFineness, bool refreshUntouchedAutoNodes,
                                               double globalSizeScale, double manualGlobalMinSize,
                                               bool createNodes, const QString& onlyNodeUuid)
{
    if (m_ensuringAutoNodes || !m_gridNode)
        return;
    QScopedValueRollback<bool> guard(m_ensuringAutoNodes, true);

    auto* root = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    auto* global = root ? dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()) : nullptr;
    if (!root || !global || global->meshingDimension() != 3)
        return;

    auto* pre = ServiceRegistry::instance().getService<PreProcessingService>();
    const auto snap = pre ? pre->nativeCadSnapshot() : std::shared_ptr<const NativeCadSnapshot>{};
    if (!snap || snap->shape.IsNull() || snap->entities[3].Extent() < 1)
        return;

    bool createdPartition = false;
    if (createNodes && onlyNodeUuid.isEmpty() && !findDirectChildByKind(root, QStringLiteral("SmeshPartition"))) {
        if (MeshSmeshWorkflowState::autoDecomposeConfigForPlan(root->getUuid()).strategies == 0) {
            MeshSmeshWorkflowState::setAutoDecomposeConfigForPlan(root->getUuid(), {});
            global->refreshDecomposeSummary();
        }
        auto* page = new MeshSmeshPartitionWidget();
        bindSmeshPage(page);
        auto* pNode = new ProjectNode(tr("辅助分块"), QUuid::createUuid().toString(), page);
        pNode->setData(0, ProjectNode::RoleUuid, pNode->getUuid());
        pNode->setData(0, ProjectNode::RoleKind, QStringLiteral("SmeshPartition"));
        pNode->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
        root->addChild(pNode);
        root->setExpanded(true);
        page->setMeshPlanIdentity(root->getUuid(), root->text(0));
        createdPartition = true;
    }

    if (snap->entities[3].Extent() < 2)
        return;

    QList<ProjectNode*> autoNodes;
    QSet<int> manualVolumeIds;
    QSet<QString> fixedUsedNames;
    for (auto* child : root->getChildren()) {
        if (!child) continue;
        const QString kind = child->data(0, ProjectNode::RoleKind).toString();
        if (kind == QStringLiteral("SmeshVolumeSubmesh")) {
            if (auto* subPage = dynamic_cast<MeshSmeshSubmeshWidget*>(child->getPage())) {
                if (subPage->isAutoGenerated()) {
                    autoNodes.push_back(child);
                    continue;
                }
                for (int id : subPage->settings().entityIds)
                    if (id > 0) manualVolumeIds.insert(id);
            }
        }
        fixedUsedNames.insert(child->text(0));
    }

    const QSet<int> reservedSolids = sweptCadVolumeIds() | manualVolumeIds;
    if (!createNodes && (autoNodes.isEmpty() || !refreshUntouchedAutoNodes))
        return;
    if (!autoNodes.isEmpty() && !refreshUntouchedAutoNodes)
        return;

    const int tf = (targetFineness >= 0)
        ? std::clamp(targetFineness, 0, 4)
        : std::clamp(global->saveJson().value(QStringLiteral("smesh_fineness")).toInt(2), 0, 4);

    QVector<int> scopeIds;
    if (!global->usesAllGeometry()) {
        for (int id : global->selectedGeometryIds())
            if (id > 0) scopeIds.push_back(id);
    }
    const MeshDomainClassificationResult classified =
        MeshDomainClassifier::classify(*snap, scopeIds, reservedSolids, tf);

    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    auto removeNode = [&](ProjectNode* oldNode) {
        if (!oldNode) return;
        if (pm && oldNode->getPage() && oldNode->getPage()->isVisible())
            pm->setCurrentItem(root);
        root->removeChild(oldNode);
        std::function<void(ProjectNode*)> destroy = [&](ProjectNode* item) {
            const auto children = item->getChildren();
            for (auto* ch : children) { item->removeChild(ch); destroy(ch); }
            if (auto* page = item->getPage()) { page->beforeUnload(); item->setPage(nullptr); delete page; }
            delete item;
        };
        destroy(oldNode);
    };

    if (classified.groups.isEmpty() || (reservedSolids.isEmpty() && classified.groups.size() < 2)) {
        if (refreshUntouchedAutoNodes && !autoNodes.isEmpty()) {
            for (ProjectNode* oldNode : autoNodes)
                removeNode(oldNode);
            global->invalidateAutomaticPreviewCache();
        }
        return;
    }

    const bool hadAutoNodes = !autoNodes.isEmpty();
    const double clampedScale = std::clamp(globalSizeScale, 0.05, 20.0);

    QVector<bool> usedOldNode(autoNodes.size(), false);
    QVector<int> matchedOldIndex(classified.groups.size(), -1);
    auto overlapCount = [](const QVector<int>& a, const QVector<int>& b) {
        const QSet<int> setB(b.cbegin(), b.cend());
        int count = 0;
        for (int id : a)
            if (setB.contains(id)) ++count;
        return count;
    };

    // Pass 1: match groups to existing untouched auto nodes with the same domainClass and highest entity overlap.
    for (int gi = 0; gi < classified.groups.size(); ++gi) {
        const auto& g = classified.groups[gi];
        int bestIdx = -1;
        int bestScore = -1;
        for (int ni = 0; ni < autoNodes.size(); ++ni) {
            if (usedOldNode[ni]) continue;
            auto* page = dynamic_cast<MeshSmeshSubmeshWidget*>(autoNodes[ni]->getPage());
            if (!page || page->autoDomainClass() != static_cast<int>(g.domainClass)) continue;
            const int score = overlapCount(g.solidUiIds, page->settings().entityIds) * 100
                + (autoNodes[ni]->text(0).startsWith(g.name) ? 1 : 0);
            if (score > bestScore) {
                bestScore = score;
                bestIdx = ni;
            }
        }
        if (bestIdx >= 0) {
            usedOldNode[bestIdx] = true;
            matchedOldIndex[gi] = bestIdx;
        }
    }

    // Pass 2: reuse any remaining untouched auto node for remaining groups before creating new UUIDs.
    for (int gi = 0; gi < classified.groups.size(); ++gi) {
        if (matchedOldIndex[gi] >= 0) continue;
        const auto& g = classified.groups[gi];
        int bestIdx = -1;
        int bestOverlap = -1;
        for (int ni = 0; ni < autoNodes.size(); ++ni) {
            if (usedOldNode[ni]) continue;
            auto* page = dynamic_cast<MeshSmeshSubmeshWidget*>(autoNodes[ni]->getPage());
            const int overlap = page ? overlapCount(g.solidUiIds, page->settings().entityIds) : 0;
            if (overlap > bestOverlap) {
                bestOverlap = overlap;
                bestIdx = ni;
            }
        }
        if (bestIdx >= 0) {
            usedOldNode[bestIdx] = true;
            matchedOldIndex[gi] = bestIdx;
        }
    }

    // Remove obsolete excess auto nodes only when explicitly syncing/creating full node set.
    if (createNodes && onlyNodeUuid.isEmpty()) {
        for (int ni = 0; ni < autoNodes.size(); ++ni) {
            if (!usedOldNode[ni])
                removeNode(autoNodes[ni]);
        }
    }

    QSet<QString> assignedNames = fixedUsedNames;
    for (int gi = 0; gi < classified.groups.size(); ++gi) {
        const auto& g = classified.groups[gi];
        QString nodeName = g.name;
        int suffix = 2;
        while (assignedNames.contains(nodeName))
            nodeName = QStringLiteral("%1-%2").arg(g.name).arg(suffix++);
        assignedNames.insert(nodeName);

        const double scaledMax = std::max(1.0e-6, g.recommendedMaxSize * clampedScale);
        int minMode = g.recommendedMinMode;
        double scaledMin = g.recommendedMinSize;
        if (manualGlobalMinSize > 0.0) {
            minMode = 1;
            scaledMin = std::min(manualGlobalMinSize, scaledMax);
        } else if (minMode == 1 && scaledMin > 0.0) {
            scaledMin = std::clamp(scaledMin * std::min(1.0, clampedScale), 1.0e-6, scaledMax * 0.5);
        }

        ProjectNode* node = (matchedOldIndex[gi] >= 0) ? autoNodes[matchedOldIndex[gi]] : nullptr;
        MeshSmeshSubmeshWidget* page = node
            ? dynamic_cast<MeshSmeshSubmeshWidget*>(node->getPage())
            : nullptr;
        if (!page) {
            if (!createNodes || !onlyNodeUuid.isEmpty())
                continue;
            page = new MeshSmeshSubmeshWidget(3);
            bindSmeshPage(page);
            node = new ProjectNode(nodeName, QUuid::createUuid().toString(), page);
            node->setData(0, ProjectNode::RoleUuid, node->getUuid());
            node->setData(0, ProjectNode::RoleKind, QStringLiteral("SmeshVolumeSubmesh"));
            node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
            root->addChild(node);
        }
        if (!onlyNodeUuid.isEmpty() && node->getUuid() != onlyNodeUuid)
            continue;
        page->applyAutoDomainPreset(nodeName, g.solidUiIds, scaledMax,
                                    minMode, scaledMin,
                                    g.recommendedFineness, g.recommendedSurfaceCurvature,
                                    g.recommendedAlgorithmMode, g.recommendedOptimize,
                                    static_cast<int>(g.domainClass));
        node->setText(0, page->settings().name);
    }
    root->setExpanded(true);
    global->invalidateAutomaticPreviewCache();
    global->updateSchemeActionUi();
    if (!hadAutoNodes && onlyNodeUuid.isEmpty()) {
        if (auto* out = ServiceRegistry::instance().getService<OutputService>()) {
            out->outputLog(tr("已生成 %1 个分域节点%2（共 %3 个几何体）。")
                               .arg(classified.groups.size())
                               .arg(createdPartition ? tr("及「辅助分块」节点") : QString())
                               .arg(classified.solids.size()));
        }
    }
}

void MeshModuleController::clearMeshSchemeNodes(const QString& meshUuid)
{
    if (!m_gridNode)
        return;
    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    ProjectNode* root = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    if (pm && (!root || (!meshUuid.isEmpty() && root->getUuid() != meshUuid))) {
        if (auto* found = pm->findNodeByUuid(meshUuid))
            root = found;
    }
    if (!root)
        return;

    QStringList removeUuids;
    for (auto* child : root->getChildren()) {
        if (!child)
            continue;
        const QString kind = child->data(0, ProjectNode::RoleKind).toString();
        if (kind == QStringLiteral("SmeshPartition") ||
            kind == QStringLiteral("SmeshVolumeSubmesh") ||
            kind == QStringLiteral("SmeshSweep") ||
            kind == QStringLiteral("SmeshTet")) {
            removeUuids.push_back(child->getUuid());
        }
    }
    for (const QString& uuid : removeUuids)
        removeSmeshNode(uuid);
    if (auto* global = dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage()))
        global->updateSchemeActionUi();
}

void MeshModuleController::removeSmeshNode(const QString& uuid)
{
    auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();auto* node=pm?pm->findNodeByUuid(uuid):nullptr;
    if(!node)return;
    const QString kind=node->data(0,ProjectNode::RoleKind).toString();
    if(!kind.startsWith("Smesh"))return;
    auto* parent=dynamic_cast<ProjectNode*>(node->parent());if(!parent)return;
    if(kind=="SmeshSweep") {
        // Each sweep node is an independent plan. Release its assignments
        // when removed so other sweep nodes can claim the same regions.
        MeshSmeshWorkflowState::replaceSweepTasksForPlan(node->getUuid(), {});
    }
    if(kind=="SmeshPartition") {
        MeshSmeshWorkflowState::replacePartitionRulesForPlan(parent->getUuid(),{});
        MeshSmeshWorkflowState::setAutoDecomposeConfigForPlan(parent->getUuid(),{0,{}});
        if(auto* global=dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage())) {
            global->refreshDecomposeSummary();
            global->invalidateAutomaticPreviewCache();
        }
        for(auto* sibling:parent->getChildren())if(auto* sweep=dynamic_cast<MeshSmeshSweepWidget*>(sibling->getPage()))
            sweep->invalidatePartitionTasks();
    }
    const bool removedSweep=kind==QStringLiteral("SmeshSweep");
    if(pm)pm->setCurrentItem(parent);parent->removeChild(node);
    std::function<void(ProjectNode*)> destroy=[&](ProjectNode* item){const auto children=item->getChildren();for(auto* child:children){item->removeChild(child);destroy(child);}if(auto* page=item->getPage()){page->beforeUnload();item->setPage(nullptr);delete page;}delete item;};destroy(node);
    if (removedSweep) refreshVolumeScopeOwnership();
    if (auto* global = dynamic_cast<MeshGlobalMeshingWidget*>(parent->getPage()))
        global->updateSchemeActionUi();
}

bool MeshModuleController::collectSmeshWorkflow(const QString& meshUuid,SmeshWorkflowSettings& settings,QString& error) const
{
    settings={};settings.meshUuid=meshUuid;error.clear();
    // The Mesh module owns the GlobalMeshing node.  During project restore the
    // ProjectManager lookup tree can temporarily differ from the module's node
    // tree.  Resolve from our own tree first instead of rejecting a valid mesh.
    auto* pre=ServiceRegistry::instance().getService<PreProcessingService>();
    if(!pre){error=tr("几何模块不可用，请重新打开工程。");return false;}
    ProjectNode* root=nullptr;
    if(m_gridNode) {
        auto* candidate=findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
        // Only one GlobalMeshing page is allowed under the Mesh root.  The
        // active module's node is more reliable than a cross-service UUID lookup.
        if(candidate && dynamic_cast<MeshGlobalMeshingWidget*>(candidate->getPage()))
            root=candidate;
    }
    if(!root) {
        auto* pm=ServiceRegistry::instance().getService<ProjectManagerService>();
        root=pm?pm->findNodeByUuid(meshUuid):nullptr;
    }
    if(!root || !dynamic_cast<MeshGlobalMeshingWidget*>(root->getPage())) {
        error=tr("整体剖分设置已失效，请重新进入该节点。");
        return false;
    }
    auto capture=[&](int dim,int id,SmeshEntityReference& ref){
        ref.dimension=dim;ref.entityId=id;
        if(id<=0||!pre->listEntityIds(dim).contains(QString::number(id))) {
            error=tr("几何实体 %1（维度 %2）已失效，请重新选择。").arg(id).arg(dim);return false;
        }return true;
    };
    const auto partitionRules=MeshSmeshWorkflowState::partitionRulesForPlan(root->getUuid());
    for(const auto& rule:partitionRules)if(rule.enabled) {
        SmeshPartitionSettings setting;setting.axis=rule.axis;setting.coordinate=rule.coordinate;
        setting.origin=rule.origin;setting.normal=rule.normal;
        setting.targetVolumeUiId=rule.targetVolumeUiId;setting.sourceFaceUiId=rule.sourceFaceUiId;
        if(rule.targetVolumeUiId>0&&!capture(3,rule.targetVolumeUiId,setting.target))return false;
        settings.partitions.push_back(setting);
    }
    QObject* geometryBridge=dynamic_cast<QObject*>(pre);
    const auto planes=MeshSmeshWorkflowState::planePayload(partitionRules);
    // Detect duplicate ownership before filtering out tasks with no valid
    // direction. An unconfigured row must also belong to only one node.
    QSet<int> manualVolumeIds;
    bool hasAnyAutoVolume = false;
    for (auto* child : root->getChildren()) {
        if (auto* subPage = dynamic_cast<MeshSmeshSubmeshWidget*>(child->getPage())) {
            const auto s = subPage->settings();
            if (s.dimension == 3) {
                if (subPage->isAutoGenerated()) hasAnyAutoVolume = true;
                else for (int id : s.entityIds) manualVolumeIds.insert(id);
            }
        }
    }
    const bool filterAutoDuplicates = hasAnyAutoVolume && !manualVolumeIds.isEmpty();

    QSet<QString> sweepAssignments;
    QSet<int> regionalMethodAssigned;
    std::function<bool(ProjectNode*,QString)> walk=[&](ProjectNode* node,QString parentUuid){
        for(auto* child:node->getChildren()) {
            if(auto* page=dynamic_cast<MeshSmeshSubmeshWidget*>(child->getPage())) {
                auto sub=page->settings();sub.parentUuid=parentUuid;
                if (filterAutoDuplicates && page->isAutoGenerated() && sub.dimension == 3) {
                    sub.entityIds.removeIf([&](int id) { return manualVolumeIds.contains(id); });
                    if (sub.entityIds.isEmpty()) continue;
                }
                if(sub.entityIds.isEmpty()){
                    // An unused volume sizing node must not block a complete
                    // sweep mesh. It has no effect until an eligible solid is selected.
                    if(sub.dimension==3 && child->getChildren().isEmpty()) continue;
                    error=tr("“%1”尚未选择几何实体。").arg(sub.name);return false;
                }
                for(int id:sub.entityIds){SmeshEntityReference ref;if(!capture(sub.dimension,id,ref))return false;sub.entities.push_back(ref);}
                settings.submeshes.push_back(sub);if(!walk(child,sub.uuid))return false;
            } else if(auto* page=dynamic_cast<MeshSmeshSweepWidget*>(child->getPage())) {
                for (const auto& rm : page->regionalMethods()) {
                    if (rm.volumeUiId <= 0) continue;
                    if (regionalMethodAssigned.contains(rm.volumeUiId)) {
                        error = tr("几何体 %1 被多个扫掠/六面体设置重复指定了目标算法。").arg(rm.volumeUiId);
                        return false;
                    }
                    regionalMethodAssigned.insert(rm.volumeUiId);
                    SmeshRegionalMethodSettings item;
                    item.name = page->settings().name;
                    item.volumeUiId = rm.volumeUiId;
                    if (!capture(3, rm.volumeUiId, item.volume)) return false;
                    item.algorithmMode = rm.algorithmMode;
                    item.allowAutoDecompose = rm.allowAutoDecompose;
                    item.maxSize = rm.maxSize > 0.0 ? rm.maxSize : -1.0;
                    settings.regionalMethods.push_back(item);
                }
                // All sweep nodes belong to the same conforming parent mesh.
                // A newly created, still empty node does not invalidate
                // other configured nodes. Per-node layer/size parameters are
                // carried by each sweep task, not by a global setting.
                settings.preferHex = true;
                const auto stored = MeshSmeshWorkflowState::sweepTasksFromJson(
                    page->saveJson().value(QStringLiteral("tasks")).toArray());
                for (const auto& assignment : stored) {
                    const QString regionName = assignment.partitionRegion
                        ? tr("分块 %1").arg(assignment.objectId)
                        : tr("几何体 %1").arg(assignment.objectId);
                    const QString nodeName = page->settings().name;
                    if (assignment.objectId <= 0) {
                        error=tr("“%1”包含无效区域，请重新添加扫掠区域。").arg(nodeName);
                        return false;
                    }
                    const QString key = QStringLiteral("%1:%2")
                        .arg(assignment.partitionRegion ? 1 : 0).arg(assignment.objectId);
                    if (sweepAssignments.contains(key)) {
                        error=tr("%1 被重复加入扫掠网格，请从其中一个节点移除。")
                            .arg(regionName);
                        return false;
                    }
                    sweepAssignments.insert(key);
                    // Check ALL task rows, not only page->tasks(), which
                    // deliberately filters incomplete sweep assignments.
                    // Incomplete rows must never silently become Tet regions.
                    if (assignment.sourceFaceId <= 0 || assignment.targetFaceId <= 0 ||
                        assignment.sourceFaceId == assignment.targetFaceId) {
                        error=tr("“%1”的%2没有可用的扫掠方向，请调整区域或移除任务。")
                            .arg(nodeName, regionName);
                        return false;
                    }
                    if (assignment.partitionRegion != !planes.isEmpty()) {
                        error=tr("“%1”的%2与当前分块状态不一致，请重新添加。")
                            .arg(nodeName, regionName);
                        return false;
                    }
                    if (assignment.layers <= 0 || !(assignment.sourceSize > 0.0)) {
                        error=tr("“%1”的%2网格参数无效。").arg(nodeName, regionName);
                        return false;
                    }
                    // Geometry can change without changing a numeric face ID.
                    // Recheck the exact CAD/Partition source-target pair at
                    // compute time, independent of any UI candidate cache.
                    if (!geometryBridge) {
                        error=tr("几何模块不可用，无法验证扫掠方向。");
                        return false;
                    }
                    QVariantMap analysis;
                    bool invoked = false;
                    if (assignment.partitionRegion) {
                        invoked = QMetaObject::invokeMethod(
                            geometryBridge, "externalAnalyzePartitionSweepRegion", Qt::DirectConnection,
                            Q_RETURN_ARG(QVariantMap, analysis), Q_ARG(QVariantList, planes),
                            Q_ARG(int, assignment.objectId));
                    } else {
                        invoked = QMetaObject::invokeMethod(
                            geometryBridge, "externalAnalyzeSweepVolume", Qt::DirectConnection,
                            Q_RETURN_ARG(QVariantMap, analysis), Q_ARG(int, assignment.objectId));
                    }
                    if (!invoked || !analysis.value(QStringLiteral("valid")).toBool()) {
                        error=tr("“%1”的%2无法识别扫掠方向，请检查几何。")
                            .arg(nodeName, regionName);
                        return false;
                    }
                    bool matched = false;
                    for (const QVariant& value : analysis.value(QStringLiteral("candidates")).toList()) {
                        const QVariantMap option = value.toMap();
                        if (option.value(QStringLiteral("source")).toInt() == assignment.sourceFaceId &&
                            option.value(QStringLiteral("target")).toInt() == assignment.targetFaceId) {
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) {
                        error=tr("“%1”的%2扫掠方向已失效，请重新识别。")
                            .arg(nodeName, regionName);
                        return false;
                    }
                }
                const auto tasks=page->tasks();
                for(auto sweep:tasks) {
                if(sweep.partitionRegion) {
                    if(planes.isEmpty()||!geometryBridge){error=tr("扫掠分块已失效，请重新预览并选择区域。");return false;}
                    sweep.volume={3,sweep.volumeId};
                    sweep.source={2,sweep.sourceFaceId,sweep.volumeId};
                    sweep.target={2,sweep.targetFaceId,sweep.volumeId};
                    if(sweep.sourceFaceId==sweep.targetFaceId){error=tr("扫掠起始面和目标面不能相同。");return false;}
                    settings.sweeps.push_back(sweep);continue;
                }
                if(!capture(3,sweep.volumeId,sweep.volume)||!capture(2,sweep.sourceFaceId,sweep.source)||!capture(2,sweep.targetFaceId,sweep.target))return false;
                if(sweep.sourceFaceId==sweep.targetFaceId){error=tr("“%1”的起始面和目标面不能相同。").arg(sweep.name);return false;}
                const auto faces=pre->entitySubshapeIds(3,sweep.volumeId,2);
                if(!faces.contains(QString::number(sweep.sourceFaceId))||!faces.contains(QString::number(sweep.targetFaceId))){error=tr("“%1”的起始面和目标面必须属于所选体。").arg(sweep.name);return false;}
                settings.sweeps.push_back(sweep);
                }
            }
        }return true;
    };
    settings.meshUuid=root->getUuid();
    if (!walk(root,root->getUuid())) return false;
    // Catch saved configurations from older versions as well as selections
    // made before the sweep node was created. Native meshing must never
    // silently discard a conflicting volume sizing scope.
    QSet<int> sweepCadIds;
    for(const auto& sweep:settings.sweeps)
        if(!sweep.partitionRegion) sweepCadIds.insert(sweep.volumeId);
    for(const auto& sub:settings.submeshes) {
        if(sub.dimension!=3) continue;
        for(int id:sub.entityIds) {
            if(sweepCadIds.contains(id)) {
                error=tr("几何体 %1 已用于扫掠网格，不能同时加入“%2”。请打开体网格设置刷新选择。")
                    .arg(id).arg(sub.name);
                return false;
            }
        }
    }
    // A CAD face genuinely shared between two sweep volumes must have a
    // compatible extrusion role. This is a conservative, topology-backed
    // precheck only; OCC Partition may introduce additional shared faces,
    // which the native backend validates again after Partition.
    QHash<QString, QVector<const SmeshSweepSettings*>> ownersByFace;
    for (const auto& sweep : settings.sweeps) {
        if (sweep.partitionRegion) continue;
        // Faces on the original unpartitioned geometry can be checked here;
        // generated Partition faces are checked again by the native mesher.
        QSet<QString> uniqueFaces;
        for (const QString& face : pre->entitySubshapeIds(3, sweep.volumeId, 2))
            uniqueFaces.insert(face);
        for (const QString& face : uniqueFaces)
            ownersByFace[face].push_back(&sweep);
    }
    for (auto it=ownersByFace.cbegin(); it!=ownersByFace.cend(); ++it) {
        const auto& owners=it.value();
        if (owners.size()<2) continue;
        const int faceId=it.key().toInt();
        for (int i=0; i<owners.size(); ++i) {
            const auto& first=*owners[i];
            QVector3D firstSource, firstTarget;
            pre->entityCenter(2,first.sourceFaceId,firstSource);
            pre->entityCenter(2,first.targetFaceId,firstTarget);
            const QVector3D dirA=firstTarget-firstSource;
            for (int j=i+1; j<owners.size(); ++j) {
                const auto& second=*owners[j];
                QVector3D secondSource, secondTarget;
                pre->entityCenter(2,second.sourceFaceId,secondSource);
                pre->entityCenter(2,second.targetFaceId,secondTarget);
                const QVector3D dirB=secondTarget-secondSource;
                const bool capA=faceId==first.sourceFaceId||faceId==first.targetFaceId;
                const bool capB=faceId==second.sourceFaceId||faceId==second.targetFaceId;
                if (dirA.lengthSquared()>1.e-12f && dirB.lengthSquared()>1.e-12f) {
                    const double alignment=std::abs(double(QVector3D::dotProduct(dirA.normalized(),dirB.normalized())));
                    if (alignment<0.98 || capA!=capB) {
                        error=tr("扫掠区域 %1 与 %2 的共享面 %3 不兼容，请调整方向或分组。")
                            .arg(first.volumeId).arg(second.volumeId).arg(faceId);
                        return false;
                    }
                }
                // On a shared side face, the along-sweep edge subdivision
                // must agree. Stacked bodies sharing a cap can have different
                // layer counts and therefore remain independent nodes.
                if (!capA && !capB && first.layers!=second.layers) {
                    error=tr("扫掠区域 %1 与 %2 共用侧面，请将扫掠层数设为一致。")
                        .arg(first.volumeId).arg(second.volumeId);
                    return false;
                }
            }
        }
    }
    // Bridge TMSR TetTasks and enriched Edge/Face/Volume local controls into SmeshWorkflowSettings::submeshes.
    for (const auto& tet : MeshSmeshWorkflowState::tetTasksForPlan(root->getUuid()))
    {
        if (tet.allVolumes || tet.volumeUiIds.isEmpty())
            continue;
        SmeshSubmeshSettings sub;
        sub.uuid = tet.taskUuid;
        sub.parentUuid = root->getUuid();
        sub.name = tet.title;
        sub.dimension = 3;
        sub.maxSize = tet.targetSize > 0.0 ? tet.targetSize : -1.0;
        sub.minSize = (tet.automaticMinSize == 0 && tet.manualMinSize > 0.0) ? tet.manualMinSize : -1.0;
        sub.fineness = tet.fineness;
        sub.optimize = tet.optimize;
        sub.surfaceCurvature = tet.surfaceCurvature;
        sub.surfaceSizing = (tet.sizingScope != 0);
        for (int volId : tet.volumeUiIds)
        {
            SmeshEntityReference ref;
            if (!capture(3, volId, ref))
                return false;
            sub.entityIds.push_back(volId);
            sub.entities.push_back(ref);
        }
        if (!sub.entities.isEmpty())
            settings.submeshes.push_back(sub);
    }
    for (const EdgeControlRule& rule : m_edgeRules)
    {
        if (rule.divisions <= 0 || rule.edgeIds.trimmed().isEmpty())
            continue;
        QSet<int> ids;
        QString parseErr;
        if (!MeshEntityIdParser::parseEntityIds(rule.edgeIds, ids, parseErr) || ids.isEmpty())
            continue;
        SmeshSubmeshSettings sub;
        sub.uuid = QStringLiteral("edge-control-%1").arg(settings.submeshes.size());
        sub.name = tr("边网格控制");
        sub.parentUuid = root->getUuid();
        sub.dimension = 1;
        sub.edgeSegments = rule.divisions;
        sub.edgeBias = rule.bias > 0.0 ? rule.bias : 1.0;
        for (int eid : ids)
        {
            SmeshEntityReference ref;
            if (!capture(1, eid, ref))
                continue;
            sub.entityIds.push_back(eid);
            sub.entities.push_back(ref);
        }
        if (!sub.entities.isEmpty())
            settings.submeshes.push_back(sub);
    }
    for (const FaceControlRule& rule : m_faceRules)
    {
        if (rule.faceIds.trimmed().isEmpty())
            continue;
        QSet<int> ids;
        QString parseErr;
        if (!MeshEntityIdParser::parseEntityIds(rule.faceIds, ids, parseErr) || ids.isEmpty())
            continue;
        const bool hasSpecial = (rule.minimumSizeMode >= 0) || (rule.curvatureRefine && rule.curvatureElementsPer2Pi > 0);
        if (!hasSpecial)
            continue;
        SmeshSubmeshSettings sub;
        sub.uuid = QStringLiteral("face-control-%1").arg(settings.submeshes.size());
        sub.name = tr("面网格控制");
        sub.parentUuid = root->getUuid();
        sub.dimension = 2;
        if (rule.minimumSizeMode == 1 && rule.manualMinimumSize > 0.0)
            sub.minSize = rule.manualMinimumSize;
        sub.surfaceCurvature = rule.curvatureRefine ? 1 : 0;
        if (rule.curvatureRefine && rule.curvatureElementsPer2Pi > 0)
            sub.curvatureSegments = rule.curvatureElementsPer2Pi;
        for (int fid : ids)
        {
            SmeshEntityReference ref;
            if (!capture(2, fid, ref))
                continue;
            sub.entityIds.push_back(fid);
            sub.entities.push_back(ref);
        }
        if (!sub.entities.isEmpty())
            settings.submeshes.push_back(sub);
    }

    return true;
}


void MeshModuleController::addSmeshTet()
{
    if (!m_gridNode)
        return;
    auto* global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    if (!global)
    {
        onMeshGlobal();
        global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    }
    if (!global)
        return;
    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* page = new MeshSmeshTetWidget();
    const QString uuid = QUuid::createUuid().toString();
    page->setOperation(global->getUuid(), uuid);
    auto* node = new ProjectNode(tr("四面体域网格"), uuid, page);
    node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
    node->setData(0, ProjectNode::RoleKind, QStringLiteral("SmeshTet"));
    global->addChild(node);
    global->setExpanded(true);
    if (auto* globalPage = dynamic_cast<MeshGlobalMeshingWidget*>(global->getPage()))
        globalPage->updateSchemeActionUi();
    if (pm)
        pm->setCurrentItem(node);
}

void MeshModuleController::addMeshVolumeControl()
{
    if (!m_gridNode)
        return;
    auto* global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    if (!global)
    {
        onMeshGlobal();
        global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    }
    if (!global)
        return;
    if (auto* existing = findDirectChildByKind(global, QStringLiteral("VolumeControl")))
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(existing);
        return;
    }
    auto* page = new MeshVolumeControlWidget();
    page->setOwnerTask(QStringLiteral("GlobalMeshing"), global->getUuid(), global->text(0));
    auto* node = new ProjectNode(tr("体细化控制"), QUuid::createUuid().toString(), page);
    node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
    node->setData(0, ProjectNode::RoleKind, QStringLiteral("VolumeControl"));
    global->addChild(node);
    global->setExpanded(true);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void MeshModuleController::addMeshFaceControl()
{
    if (!m_gridNode)
        return;
    auto* global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    if (!global)
    {
        onMeshGlobal();
        global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    }
    if (!global)
        return;
    if (auto* existing = findDirectChildByKind(global, QStringLiteral("FaceControl")))
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(existing);
        return;
    }
    auto* page = new MeshFaceControlWidget();
    page->setOwnerTask(QStringLiteral("GlobalMeshing"), global->getUuid(), global->text(0));
    auto* node = new ProjectNode(tr("面细化控制"), QUuid::createUuid().toString(), page);
    node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
    node->setData(0, ProjectNode::RoleKind, QStringLiteral("FaceControl"));
    global->addChild(node);
    global->setExpanded(true);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void MeshModuleController::addMeshEdgeControl()
{
    if (!m_gridNode)
        return;
    auto* global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    if (!global)
    {
        onMeshGlobal();
        global = findDirectChildByKind(m_gridNode, QStringLiteral("GlobalMeshing"));
    }
    if (!global)
        return;
    if (auto* existing = findDirectChildByKind(global, QStringLiteral("EdgeControl")))
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(existing);
        return;
    }
    auto* page = new MeshEdgeControlWidget();
    page->setOwnerTask(QStringLiteral("GlobalMeshing"), global->getUuid(), global->text(0));
    auto* node = new ProjectNode(tr("边细化控制"), QUuid::createUuid().toString(), page);
    node->setData(0, ProjectNode::RoleModule, QStringLiteral("Mesh"));
    node->setData(0, ProjectNode::RoleKind, QStringLiteral("EdgeControl"));
    global->addChild(node);
    global->setExpanded(true);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void MeshModuleController::markMeshControlsChangedForPlan(const QString& planUuid)
{
    Q_UNUSED(planUuid);
}

void MeshModuleController::refreshMeshUiState()
{
}

QVariantMap MeshModuleController::subMeshOccupancyForPlan(const QString& planUuid,
                                                          const QString& excludeTaskUuid) const
{
    QVariantMap occupied;
    for (int volId : sweptCadVolumeIds())
        occupied.insert(QString::number(volId), tr("扫掠网格"));
    for (const auto& task : MeshSmeshWorkflowState::tetTasksForPlan(planUuid))
    {
        if (task.taskUuid == excludeTaskUuid || task.allVolumes)
            continue;
        for (int volId : task.volumeUiIds)
            occupied.insert(QString::number(volId),
                            task.title.isEmpty() ? tr("四面体域网格") : task.title);
    }
    return occupied;
}

void MeshModuleController::generateCurrentMeshConfiguration()
{
    generateSmeshSubmesh(QString());
}

void MeshModuleController::generateSmeshTetPreview(const QString& taskUuid, bool surfaceOnly)
{
    Q_UNUSED(surfaceOnly);
    generateSmeshSubmesh(taskUuid);
}

void MeshModuleController::restoreOfficialMeshDisplay()
{
    displayCurrentGrid(false);
}

void MeshModuleController::requestStopCurrentMesh()
{
}

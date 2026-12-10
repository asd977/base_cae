#pragma once
#include <atomic>
#include <memory>

#include <vtkSmartPointer.h>

#include <QSet>
#include <QJsonArray>
#include <QString>
#include <QVector>
#include <QVector3D>
#include <functional>
#include <SmeshWorkflowData.h>

class vtkUnstructuredGrid;

struct SmeshLocalSizeControl
{
    int dimension = 3;
    int entityId = 0;
    double targetSize = 0.0;
};

struct SmeshAutoPlan;

enum class SmeshPyramidRiskLevel
{
    None = 0,
    Warning = 1,
    High = 2
};

enum class SmeshPyramidRiskDecision
{
    ProceedHybrid = 0,
    FallbackToTet = 1,
    CancelForManualBlock = 2
};

enum class SmeshPyramidRiskPolicy
{
    WarnOnly = 0,
    FallbackToTet = 1,
    StopForInput = 2,
    AskUser = 3
};

struct SmeshMeshingRequest
{
    QString inputGeometryPath;
    QString vtkPath;
    QString nasPath;

    int dimension = 3;
    int elemType = 3;
    double lenMin = 0.5;
    double lenMax = 5.0;
    double fineness = 0.5;
    int nativeFineness = -1; // -1 reads legacy 0..1 fineness; 0..4 presets, 5 custom.
    double growthRate = 0.3;
    double segmentsPerEdge = 1.0;
    double segmentsPerRadius = 2.0;
    int elementOrder = 1;
    bool optimize = true;
    QVector<SmeshLocalSizeControl> localSizeControls;

    bool surfaceCurvature = true;
    double tolerance = 1e-6;

    bool exportVtk = true;
    bool exportNas = true;

    // 在交给 SMESH 前对相邻面/体执行 OCC 通用分割，使材料分区共享同一套拓扑边界。
    bool conformalizeRegions = true;
    bool allGeometry = true;
    QVector<SmeshEntityReference> geometryScope;
    bool automaticSweep = false;
    int autoDecomposeStrategies = SmeshMeshOptions::All;
    QVector<SmeshEntityReference> autoDecomposeExcluded;
    bool allowTetFallback = false;
    bool previewAutomaticPlan = false;
    SmeshPyramidRiskPolicy pyramidRiskPolicy = SmeshPyramidRiskPolicy::WarnOnly;
    std::function<SmeshPyramidRiskDecision(const SmeshAutoPlan&)> confirmPyramidRisk;
    std::function<void(const QString&)> progress;
    std::shared_ptr<std::atomic_bool> cancelled;
    SmeshWorkflowSettings workflow;
};

enum class SmeshAutoMethod { MappedHex, Sweep, RadialPrism, Tetrahedron, ManualSweep, ManualTetrahedron, NeedsInput };

struct SmeshAutoRegion
{
    int regionId = 0;
    int solidIndex = 0; // 1-based solid index inside prepared meshShape
    SmeshAutoMethod method = SmeshAutoMethod::NeedsInput;
    bool requiredMethod = false;
    qint64 estimatedCells = 0;
    bool highDensityRisk = false;
    SmeshPyramidRiskLevel pyramidRisk = SmeshPyramidRiskLevel::None;
    int sharedQuadFaceCount = 0;
    double sharedQuadAreaRatio = 0.0;
    qint64 estimatedPyramidCount = 0;
    QString reason;
};

struct SmeshAutoPlan
{
    QVector<SmeshAutoRegion> regions;
    int reusedAnalyses = 0;
    qint64 elapsedMs = 0;
    qint64 totalEstimatedCells = 0;
    int highDensityRiskCount = 0;
    int pyramidWarningRiskCount = 0;
    int pyramidHighRiskCount = 0;
    QString pyramidRiskSummary;
    bool executable = true;
    bool simplifiedTopologyPreview = false;
    QString retryReason;

    int sweepMipComponentsSolved = 0;
    int sweepMipHighsComponents = 0;
    int sweepMipOptimalComponents = 0;
    int sweepMipTimeLimitComponents = 0;
    int sweepMipGreedyFallbackComponents = 0;
    int sweepMipCycleCutsAdded = 0;
    bool sweepMipUsedHighs = false;
    bool intervalSolverUsedHighs = false;
    bool intervalSolverOptimal = false;
    int intervalCoordinationRounds = 0;
    int intervalHardConflictsResolved = 0;
};

struct SmeshMeshingResult
{
    vtkSmartPointer<vtkUnstructuredGrid> grid;
    int pointCount = 0;
    int surfaceElementCount = 0;
    int volumeElementCount = 0;
    int regionCount = 0;
    int appliedLocalControlCount = 0;
    int nativeSubmeshCount = 0;
    int sourceRegionCount = 0;
    int conformalRegionCount = 0;
    int sharedInterfaceCount = 0;
    bool conformalized = false;
    bool conformalTopologyCacheHit = false;
    qint64 hexahedra = 0;
    qint64 tetrahedra = 0;
    qint64 prisms = 0;
    qint64 pyramids = 0;
    SmeshAutoPlan automaticPlan;
    QJsonArray previewBlockEdges; // sampled internal auxiliary edges, only for preview
    QJsonArray previewBlockFaces; // display tessellation of actual shared cutting faces

    // Quality summary for Tet-to-Hex conversion and automatic volume meshes.
    int invalidElementCount = 0;
    double minScaledJacobian = 1.0;
};

class SmeshMeshGenerator
{
  public:
    // Preserve the element family when changing between surface and volume
    // meshing, including older projects that retained the other dimension's ID.
    static int elementTypeForDimension(int dimension, int elementType)
    {
        if (dimension == 2) {
            if (elementType == 4) return 2;
            if (elementType == 3) return 1;
        } else if (dimension == 3) {
            if (elementType == 2) return 4;
            if (elementType == 1) return 3;
        }
        return elementType;
    }

    static bool generate(const SmeshMeshingRequest& request, SmeshMeshingResult* result,
                         QString* errMsg = nullptr);
    static void requestCancellation(const std::shared_ptr<std::atomic_bool>& cancelled);

    static bool writeVtk(vtkUnstructuredGrid* grid, const QString& fileName,
                         QString* errMsg = nullptr);
    static bool writeNastran(vtkUnstructuredGrid* grid, const QString& fileName,
                             QString* errMsg = nullptr,
                             const std::shared_ptr<std::atomic_bool>& cancelled = {});

  private:
    static bool generateSinglePass(const SmeshMeshingRequest& request, SmeshMeshingResult* result,
                                   QString* errMsg);
    static bool generateStagedByDomains(const SmeshMeshingRequest& request, SmeshMeshingResult* result,
                                        QString* errMsg, bool* handled);
    static bool generateOnce(const SmeshMeshingRequest& request, SmeshMeshingResult* result,
                             QString* errMsg, bool* retryWithTet,
                             const QSet<int>& excludedMappedSolids = {},
                             const QSet<int>& excludedSweepSolids = {},
                             QSet<int>* failedSolidsOut = nullptr,
                             bool enableAutoDecompose = true,
                             const QSet<int>& triangleSweepSolids = {},
                             bool* directTetFallbackOut = nullptr);
};

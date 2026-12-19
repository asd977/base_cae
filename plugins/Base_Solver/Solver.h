#ifndef SOLVER_H
#define SOLVER_H

#include <ProjectNode.h>
#include <services/SolverService.h>
#include "GeoStressRegressionWidget.h"
#include <QProcess>
#include <QJsonObject>
#include <QPointer>
#include <QPair>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>
#include <vtkType.h>

class CaveSupportComputationPage;
class CaveExcavationBodyPage;
class CaveCraneBeamAreaPage;
class CaveReinforcementFieldPage;
class CaveBlockPlanePage;
class CaveExcavationWidget;
class DamAnalysisWidget;
class DamDynamicAnalysisPage;
class FillStorageCyclePage;
class GeneralStaticWidget;
class SlopeStabilityWidget;
class StressBoundaryPage;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

class Solver : public QObject, public SolverService
{
    Q_OBJECT

  public:
    Solver();
    ~Solver() override;

    void newProject() override;
    bool saveProject() override;
    bool loadProject() override;
    void closeProject() override;
    bool isComputing() const override;
    void stopActiveComputation() override;

  private slots:
    void onGeneralStaticAction();
    void onSeepageAction();
    void onStressStrainAction();
    void onCaveExcavationAction();
    void onSlopeStabilityAction();
    void onSpecificationCheckAction();
    void onCaveBlockStabilityAction();
    void onComputeGeneralStatic(ProjectNode* analysisNode);
    void onComputeSeepage(ProjectNode* analysisNode);
    void onComputeStressStrain(ProjectNode* analysisNode);
    void onComputeCaveExcavation(ProjectNode* analysisNode);
    void onComputeSlopeStability(ProjectNode* analysisNode);
    void onComputeGeoStressRegression(ProjectNode* analysisNode);
    void onComputeCaveBlockStability(ProjectNode* analysisNode);
    void onBatchComputeRequested(const QStringList& analysisUuids);
    void onBatchStopRequested();
    void stopSolverExecutable();

  private:
    void initAction();
    void initTreeMenu();
    void setupNodeRole(ProjectNode* node, const QString& kind) const;
    void connectCaveOverview(CaveExcavationWidget* page, ProjectNode* analysisNode) const;
    void refreshCaveOverview(CaveExcavationWidget* page, ProjectNode* analysisNode,
                             bool inspectBolts = false) const;
    void highlightCaveStageIn3D(ProjectNode* analysisNode, int stageIndex) const;
    void focusCaveStageIn3D(ProjectNode* analysisNode, int stageIndex) const;
    void setCaveOverviewHideSurroundingRock(ProjectNode* analysisNode, bool hide) const;
    void clearCaveStageHighlight(bool renderNow = true) const;
    void ensureTreeSelectionObserver() const;
    void onTreeCurrentItemChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous);
    ProjectNode* findChildByPageType(ProjectNode* parent, const QString& pageType) const;
    bool canDeleteNode(ProjectNode* node) const;
    void moveNodeByUuid(const QString& uuid, int direction);
    void normalizeChildNodeOrder(ProjectNode* parent) const;
    void refreshRootOverview() const;
    QVector<ProjectNode*> batchComputableNodes() const;
    QString batchNodeDisplayName(ProjectNode* node) const;
    bool dispatchBatchCompute(ProjectNode* node);
    void startNextBatchCompute();
    void completeBatchItem(bool succeeded, const QString& detail = {});
    void finishBatchCompute(bool cancelled);
    void connectBoundaryStatus(ProjectNode* node) const;
    void syncSeepageConditionalNodes(ProjectNode* analysisNode) const;
    void syncDamConditionalNodes(ProjectNode* analysisNode) const;
    void syncQuietBoundaryNode(ProjectNode* owner) const;
    void connectSlopeExcavationSignals(SlopeStabilityWidget* page, ProjectNode* analysisNode);
    void syncSlopeExcavationNodes(ProjectNode* analysisNode, bool expandOnEnable = false);
    void navigateToSlopeExcavationStage(ProjectNode* analysisNode, int stageIndex);
    void navigateToSlopeReinforcement(ProjectNode* analysisNode);
    QVector<QPair<QString, QString>> seepageAnalysisSources() const;
    ProjectNode* findAnalysisNodeByUuid(const QString& uuid) const;
    bool prepareDamSeepageFiles(FillStorageCyclePage* cyclePage, int cycleIndex,
                                const QString& projectDir, QString* errorMessage) const;
    void syncCaveSupportConditionalNodes(ProjectNode* supportNode) const;
    void bindCaveLiningAutoDetect(ProjectNode* supportNode, StressBoundaryPage* page,
                                  bool innerBoundary) const;
    bool detectCaveLiningBoundaryKeys(ProjectNode* supportNode, bool innerBoundary,
                                      QVector<vtkIdType>& outKeys, QString* message) const;
    void autoDetectEmptyLiningBoundaries(ProjectNode* supportNode) const;
    void updateBoundaryNodeStatus(ProjectNode* node, int selectionCount, bool enabled = true,
                                  const QString& disabledReason = {}) const;
    int countFillStorageCycles(ProjectNode* analysisNode) const;
    int countGeoStressChildren(ProjectNode* geostressNode, const QString& pageType) const;
    int minimumGeoStressSideFaceCount() const;
    void syncGeoStressConditionalNodes(ProjectNode* geostressNode) const;
    void syncAnalysisNodeNames() const;
    void syncChildNodeNames(ProjectNode* parent) const;
    void syncCavernExcavationCoverageHints(ProjectNode* supportNode) const;
    void renameNodeByUuid(const QString& uuid);
    void syncDamAnalysisMCase(ProjectNode* analysisNode) const;
    void connectDamLayerUpdates(DamAnalysisWidget* page, ProjectNode* analysisNode) const;
    void addFillStorageCycleNode(ProjectNode* analysisNode, bool setCurrent) const;
    void addDamDynamicAnalysisNode(ProjectNode* analysisNode, bool setCurrent,
                                   const QJsonObject& initialState = {}) const;
    void addSeepageNaturalBoundaryNode(ProjectNode* analysisNode, bool setCurrent) const;
    void addSlopeLimitSectionNode(ProjectNode* analysisNode, bool setCurrent) const;
    void duplicateSlopeLimitAnalysisNode(ProjectNode* analysisNode);
    void addGeoStressRegressionNode(ProjectNode* analysisNode, bool setCurrent,
                                    bool notifyExisting = true);
    void addCaveSupportComputationNode(ProjectNode* analysisNode, bool setCurrent);
    void addCaveLiningBoundaryNode(ProjectNode* supportNode, bool innerBoundary,
                                   bool setCurrent) const;
    void addCaveCraneBeamAreaNode(ProjectNode* supportNode, bool setCurrent) const;
    void addCaveExcavationBodyNode(ProjectNode* supportNode, bool setCurrent) const;
    void autoCreateCaveExcavationStagesFromLayers(ProjectNode* supportNode) const;
    void addCaveBlockPlaneNode(ProjectNode* blockNode, bool setCurrent) const;
    void addGeoStressSideFaceNode(ProjectNode* geostressNode, bool setCurrent) const;
    void addGeoStressMeasurePointNode(ProjectNode* geostressNode, bool setCurrent) const;
    void addGeoStressOuterForceNode(ProjectNode* geostressNode, bool setCurrent) const;
    GeoStressRegressionWidget::ExportPayload buildGeoStressPayload(ProjectNode* geostressNode) const;
    bool beginCommonCompute(ProjectNode* analysisNode, const QString& analysisType,
                            const QMap<int, int>& damDynamicSourceMappings = {},
                            bool deferInouseExport = false);
    ProjectNode* topLevelAnalysisNode(ProjectNode* node) const;
    QString analysisWorkspace(ProjectNode* node) const;
    bool prepareAnalysisWorkspace(ProjectNode* node, bool caveBlock, QString* workspaceDir,
                                  QString* runDir) const;
    bool writeAnalysisManifest(const QString& workspaceDir, const QString& analysisUuid,
                               const QString& analysisName, const QString& analysisKind,
                               const QString& analysisType, const QString& state) const;
    void updateAnalysisManifestName(ProjectNode* node) const;
    bool launchSolverExecutable(ProjectNode* analysisNode, const QString& analysisType);
    bool launchCaveBlockSolverExecutable(ProjectNode* analysisNode);
    void finishSolverProcess(bool terminateProcess);
    void consumeSolverOutput();
    void handleSolverProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void clearSolverRunDirectory() const;
    void notifySolverFinished();
    void setComputeWidgetRunning(QWidget* widget, bool computing) const;
    void connectStopRequest(QObject* page) const;
    int solverModeFromAnalysisType(const QString& analysisType) const;
    bool updateIiiDirDat(const QString& projectDir, int solverMode, int deviceCode, QString* error = nullptr) const;
    bool updateCaveBlockIiiDirDat(const QString& sliderDir) const;
    bool updatePrepDatFiles(const QString& projectDir, int solverMode, int verticalAxis) const;
    bool normalizeGeoStressSolidLayers(QString* errorMessage) const;
    bool forceIiinLayersToOne(const QString& analysisDir) const;
    void removeNodeByUuid(const QString& uuid);
    void deleteNodeRecursively(ProjectNode* node) const;
    void navigateToChildByPageType(ProjectNode* owner, const QString& pageType) const;
    void setConditionalNodeVisibility(ProjectNode* node, bool enabled) const;
    ProjectNode* resolveOrCreateAnalysisNode(const QString& kind,
                                             const std::function<void()>& createAction);
    void addStaticLoadNode(ProjectNode* analysisNode, const QString& kind, bool setCurrent);
    void syncGeneralStaticLoadSummary(ProjectNode* analysisNode) const;

  private:
    ProjectNode* m_root = nullptr;
    QProcess* m_solverProcess = nullptr;
    QPointer<QWidget> m_pendingComputeWidget;
    QPointer<QWidget> m_activeComputeWidget;
    bool m_solverFinishedNotified{false};
    QString m_solverFailureDetail;
    QString m_solverStdoutBuffer;
    bool m_solverErrorOutputSeen=false;
    qint64 m_solverStartedAtMs{0};
    QString m_seepageContinuationUuid;
    QString m_activeProjectDir;
    QString m_activeAnalysisWorkspace;
    QString m_activeAnalysisUuid;
    QString m_activeAnalysisName;
    QString m_activeAnalysisKind;
    QString m_activeAnalysisType;
    QStringList m_batchQueue;
    QString m_batchCurrentUuid;
    int m_batchTotal{0};
    int m_batchFinished{0};
    int m_batchFailed{0};
    bool m_batchActive{false};
    bool m_batchDispatching{false};
    mutable QPointer<CaveExcavationWidget> m_activeCaveOverviewPage;
    mutable QString m_activeCaveOverviewUuid;
    struct BoltCheckCache
    {
        QPointer<CaveExcavationWidget> page;
        vtkMTimeType gridTime = 0;
        int endStage = 0;
        QVector<QVector<int>> excavation;
        QSet<int> inactiveMaterials;
        QMap<int, int> conflicts;
    };
    mutable BoltCheckCache m_boltCheck;
    mutable QPointer<QTreeWidget> m_observedTree;
    struct CaveOverviewContextBackup
    {
        bool active = false;
        bool savedWhilePickDomainActive = false;
        bool hasSurf = false;
        double surfOpacity = 1.0;
        double surfColor[3] = {0.78, 0.78, 0.78};
        int surfEdgeVis = 1;
        int surfScalarVis = 0;
        int surfVisibility = 1;
        bool hasLine = false;
        double lineOpacity = 1.0;
        int lineVisibility = 1;
    };
    mutable CaveOverviewContextBackup m_caveOverviewContext;
    mutable bool m_caveHideSurroundingRock = false;
    mutable int m_caveHighlightedStage = 0;
    mutable double m_caveHighlightBounds[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    mutable bool m_hasCaveHighlightBounds = false;
    bool exportInouseDatFile(const QSet<qint64>& excludedExcavatedCells = {});
    bool exportMaMaskDatFile();
    bool exportKetraceDatFile();
    bool exportJdtraceDatFile();
};

#endif // SOLVER_H

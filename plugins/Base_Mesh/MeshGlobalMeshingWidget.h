#pragma once

#include <BasePage.h>

#include "SmeshMeshGenerator.h"
#include "core/MeshControlSelectionPresentation.h"

#include <QDateTime>
#include <QString>
#include <QSet>
#include <QPointer>
#include <QJsonArray>
#include <QWidget>
#include <vtkWeakPointer.h>

class QThread;
class vtkActor;
class MeshAutomaticPlanWidget;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QListWidget;
class QLabel;
class QProgressBar;
class QPushButton;
class QTemporaryDir;
class QTimer;
class QToolButton;

namespace Ui
{
class MeshGlobalMeshingWidget;
}

struct Params
{
    QString inputGeometryPath;
    int dimension = 3;
    int elemType = 3;
    double lenMin = 0.5;
    double lenMax = 5.0;
    double fineness = 0.5;
    int nativeFineness = 2;
    double growthRate = 0.3;
    double segmentsPerEdge = 1.0;
    double segmentsPerRadius = 2.0;
    int elementOrder = 1;
    bool optimize = true;
    bool surfaceCurvature = true;
    double tolerance = 1e-6;
    bool exportVtk = true;
    bool exportNas = false;

    QVector<SmeshLocalSizeControl> localSizeControls;
    int skippedLocalControlCount = 0;
    int clampedLocalControlCount = 0;
    SmeshWorkflowSettings workflow;
    bool allGeometry = true;
    bool autoPartition = true;
    bool automaticSweep = false;
    int autoDecomposeStrategies = SmeshMeshOptions::All;
    QVector<SmeshEntityReference> autoDecomposeExcluded;
    bool allowTetFallback = false;
    bool previewAutomaticPlan = false;
    QVector<SmeshEntityReference> geometryScope;
};

class MeshGlobalWorker : public QObject
{
    Q_OBJECT
  public:
    explicit MeshGlobalWorker(Params p, QObject* parent = nullptr);

  signals:
    void log(const QString& s);
    void finishedOK(const QString& vtk, const QString& nas, vtkSmartPointer<vtkUnstructuredGrid> grid);
    void finishedFail(const QString& err);
    void planReady(const QString& text, const QJsonArray& rows, const QJsonArray& blockEdges,
                   const QJsonArray& blockFaces, bool executable, bool simplifiedTopologyPreview);

  public slots:
    void run();

  public:
    QString m_tempVtkPath;
    QString m_tempNasPath;
    QPointer<QWidget> hostWidget;
    std::shared_ptr<std::atomic_bool> cancelled;
    std::shared_ptr<QTemporaryDir> output;

  private:
    Params m_p;
};

class MeshGlobalMeshingWidget : public BasePage
{
    Q_OBJECT
  public:
    explicit MeshGlobalMeshingWidget(QWidget* parent = nullptr);
    ~MeshGlobalMeshingWidget();

    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject&) override;
    int meshingDimension() const;
    bool usesAllGeometry() const;
    QList<int> selectedGeometryIds() const;
    void generateSubmesh(const QString& uuid = {});
    void generateDomainSubmesh(const QString& submeshUuid, QWidget* feedbackOrigin);
    void setAllowTetFallback(bool enabled);
    bool allowTetFallback() const;
    void setAutoPartition(bool enabled);
    bool autoPartition() const;
    void refreshDecomposeSummary();
    void previewAutomaticPlan(QWidget* origin = nullptr, MeshControlSelectionPresentation* presentation = nullptr);
    void restoreAutomaticPreview(QWidget* origin = nullptr, MeshControlSelectionPresentation* presentation = nullptr);
    void invalidateAutomaticPreviewCache();
    void syncAutoDomainNodes(bool refreshUntouched, bool createNodes = false,
                             const QString& onlyNodeUuid = {});
    void updateSchemeActionUi();

  signals:
    void meshGenerated(const QString& vtkPath, const QString& nasPath);
    void logMessage(const QString& msg);
    void configureDecomposeRequested();
    void assignRegionalMethodRequested(int volumeUiId);
    void configurePartitionForVolumeRequested(int volumeUiId);
    void markVolumeForceTetRequested(int volumeUiId);

  private slots:
    void onGenerate();
    void onExportAs();
    void onOpenTempDir();
    void onDimChanged(int idx);
    void onElemTypeChanged(int idx);
    void on_generateButton_clicked();

  private:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void setupGeometryScope();
    void refreshGeometryScope();
    void updateGeometryScope();
    QString geometryScopeError() const;
    void stopGeometryPick();
    void initCombos();
    void refreshAlgoCombo(int dim);
    void refreshElemCombo(int dim);
    void updateAlgorithmControls();
    void updateSizeModeIndicators();
    void runMeshing(QWidget* previewOrigin = nullptr, MeshControlSelectionPresentation* presentation = nullptr,
                    QWidget* feedbackOrigin = nullptr);
    MeshAutomaticPlanWidget* ensurePlanPanel(QWidget* origin);
    void showPlanMessage(QWidget* origin, const QString& message, bool error = true);
    void showAutomaticPlan(const QString& text, const QJsonArray& rows, const QJsonArray& blockEdges,
                           const QJsonArray& blockFaces, bool executable,
                           bool showEdges = true, bool showFaces = true,
                           bool simplifiedTopologyPreview = false);
    void setCuttingFacesVisible(bool visible);
    void clearAutomaticPreview(bool restoreSelection = true, bool invalidateCache = false,
                               bool disconnectViewWatch = true);
    void setGlobalTaskStatus(const QString& text, bool busy = false, bool error = false);
    QString autoPreviewFingerprint() const;
    double currentGlobalSizeScale() const;
    Params collectParams() const;
    void updateFinenessControls();
    void updateAutomaticSize();

    QString tempDirPath() const;
    QString tempVtkPath() const;
    QString tempNasPath() const;

    void appendLog(const QString& s);
    void showMeshVtk(const QString& vtkPath);

  private:
    Ui::MeshGlobalMeshingWidget* ui = nullptr;
    QThread* m_thread = nullptr;
    QPushButton* m_createSchemeButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    std::shared_ptr<QTemporaryDir> m_completedOutput;
    QString m_computeSubmeshUuid;
    QString m_incrementalDomainUuid;
    QCheckBox* m_automaticMin = nullptr;
    QCheckBox* m_automaticMax = nullptr;
    QComboBox* m_fineness = nullptr;
    QLabel* m_maxAutoState = nullptr;
    QLabel* m_minAutoState = nullptr;
    QPushButton* m_resetAutoSize = nullptr;
    QWidget* m_scopeDetailWidget = nullptr;
    QProgressBar* m_taskProgressBar = nullptr;
    QLabel* m_taskStatusLabel = nullptr;
    QLabel* m_schemeHintLabel = nullptr;
    QToolButton* m_advancedToggle = nullptr;
    QWidget* m_advancedContainer = nullptr;
    bool m_updatingSizes = false;
    bool m_loadingJson = false;
    bool m_userSelectedDimension = false;
    bool m_autoDetectingDimension = false;
    bool m_threadIsPreview = false;
    bool m_pendingGenerate = false;
    QString m_pendingIncrementalUuid;
    QPointer<QWidget> m_pendingFeedbackOrigin;
    QDoubleSpinBox* m_growthRate = nullptr;
    QDoubleSpinBox* m_segmentsPerEdge = nullptr;
    QDoubleSpinBox* m_segmentsPerRadius = nullptr;
    QComboBox* m_scopeMode = nullptr;
    QListWidget* m_geometryList = nullptr;
    QLabel* m_geometryStatus = nullptr;
    QPushButton* m_pickGeometry = nullptr;
    QCheckBox* m_autoPartition = nullptr;
    QCheckBox* m_allowTetFallback = nullptr;
    int m_decomposeStrategies = SmeshMeshOptions::All;
    QVector<int> m_decomposeExcluded;
    QPointer<QWidget> m_previewOrigin;
    MeshControlSelectionPresentation* m_previewPresentation = nullptr;
    QMetaObject::Connection m_previewViewChanged;
    QPointer<MeshAutomaticPlanWidget> m_planPanel;
    struct PreviewCadStyle {
        QString id;
        vtkWeakPointer<vtkActor> actor;
        double opacity = 1.0;
        double previewOpacity = 1.0;
    };
    QList<PreviewCadStyle> m_previewCadStyles;
    bool m_cuttingFacesVisible = false;
    struct CachedAutoPlanPreview {
        bool valid = false;
        QString fingerprint;
        QString sourceGeometryPath;
        QDateTime sourceModified;
        qint64 sourceBytes = 0;
        QString text;
        QJsonArray rows;
        QJsonArray blockEdges;
        QJsonArray blockFaces;
        bool executable = false;
        bool simplifiedTopologyPreview = false;
        bool showEdges = true;
        bool showFaces = true;
    };
    CachedAutoPlanPreview m_cachedPreview;
    QList<int> m_geometryIds[4];
    QSet<int> m_availableGeometryIds;
    bool m_hasSurfaceMeshingFallback = false;
    bool m_refreshingGeometry = false;
    bool m_pickingGeometry = false;
    const void* m_cachedScaleSnap = nullptr;
    QVector<int> m_cachedScaleSolids;
    bool m_cachedScaleValid = false;
    double m_cachedScaleExtent = 0.0;
    double m_cachedScaleFeature = 0.0;
    MeshControlSelectionPresentation m_selectionPresentation;
};

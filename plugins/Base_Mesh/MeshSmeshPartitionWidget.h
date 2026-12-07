#pragma once

#include <BasePage.h>
#include <SmeshWorkflowData.h>
#include <QEvent>
#include <QList>
#include <QVector>

#include "core/MeshSmeshWorkflowState.h"
#include "core/MeshControlSelectionPresentation.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSlider;
class QTabWidget;
class QTimer;

class MeshSmeshPartitionWidget : public BasePage
{
    Q_OBJECT
public:
    explicit MeshSmeshPartitionWidget(QWidget* parent = nullptr);
    ~MeshSmeshPartitionWidget() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject&) override;
    void beforeLoad() override;
    void beforeUnload() override;
    void setMeshPlanIdentity(const QString& uuid, const QString& displayName);
    void openAutoTab(int focusVolumeId = 0);
    void openManualTab(int focusVolumeId = 0);

signals:
    void logMessage(const QString& msg);
    void partitionChanged();
    void autoDecomposeChanged();
    void autoPreviewRequested(MeshControlSelectionPresentation* presentation);
    void autoPreviewRestoreRequested(MeshControlSelectionPresentation* presentation);

protected:
    bool event(QEvent* ev) override;

private:
    enum PickMode { PickNone = 0, PickTargetVolume, PickCadPlane, PickEdgePair, PickRegion, PickExcludedVolume };

    QObject* geometryBridge() const;
    void loadState();
    void saveState();
    void loadAutoDecomposeConfig();
    void saveAutoDecomposeConfig();
    void refreshExcludedVolumeList(int focusVolumeId = 0);
    void beginExcludedVolumePick();
    void refreshRuleList();
    void refreshRegionList();
    void invalidateRegionPreview();
    void rebuildTargetVolumes();
    void beginTargetVolumePick();
    void updateAxisBounds(bool snapToCenter);
    void syncSliderFromCoordinate();
    void onSliderValueChanged(int sliderPos);
    void snapCoordinateToTargetCenter();
    void addAxisRule();
    void updateSelectedAxisRule();
    void loadSelectedRuleToEditors();
    void beginCadPlanePick();
    void beginEdgePairPick();
    bool buildPlaneFromEdgePair(int edge1, int edge2, MeshSmeshWorkflowState::PartitionRule& rule, QString& error) const;
    void beginRegionPick();
    void removeSelectedRule();
    void clearRules();
    void previewPartition();
    void showSavedCutters();
    void scheduleCuttingPlanePreview();
    void showCuttingPlanePreview();
    void showSelectedRegion();
    void restoreCad();
    void stopPick();
    void scheduleAutoPreview();
    void showInlineNotice(const QString& message);
    QVariantList planes() const;

private:
    QComboBox* m_targetVolume = nullptr;
    QComboBox* m_axis = nullptr;
    QDoubleSpinBox* m_coordinate = nullptr;
    QSlider* m_slider = nullptr;
    QTimer* m_previewThrottleTimer = nullptr;
    QTimer* m_autoPreviewDebounce = nullptr;
    QLabel* m_rangeLabel = nullptr;
    QPushButton* m_updateAxis = nullptr;
    QListWidget* m_rules = nullptr;
    QListWidget* m_regions = nullptr;
    QLabel* m_ownerLabel = nullptr;
    QLabel* m_summary = nullptr;
    QLabel* m_autoStatus = nullptr;
    QPushButton* m_preview = nullptr;
    QTabWidget* m_tabs = nullptr;
    QList<QCheckBox*> m_strategyChecks;
    QListWidget* m_excludedVolumes = nullptr;
    QPushButton* m_pickExcludedBtn = nullptr;
    int m_autoStrategies = SmeshMeshOptions::All;
    QVector<int> m_excludedVolumeIds;
    bool m_loadingAutoConfig = false;
    QVector<MeshSmeshWorkflowState::PartitionRule> m_ruleData;
    PickMode m_pickMode = PickNone;
    bool m_loadingRules = false;
    int m_firstEdgeId = -1;
    double m_axisMin = 0.0;
    double m_axisMax = 1.0;
    bool m_hasAxisBounds = false;
    QString m_planUuid;
    QString m_planName;
    MeshControlSelectionPresentation m_selectionPresentation;
};

#pragma once

#include <BasePage.h>
#include <QPointer>

#include <QString>
#include <QVariantMap>
#include <QVector>

class QCheckBox;
class QuietBoundarySelector;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QLineEdit;
class QSpinBox;
class QTableWidget;
class QWidget;
class CaveReinforcementFieldPage;
namespace Ui
{
class CaveSupportComputationPage;
}

class CaveSupportComputationPage : public BasePage
{
    Q_OBJECT

  public:
    explicit CaveSupportComputationPage(QWidget* parent = nullptr);
    ~CaveSupportComputationPage() override;

    void beforeLoad() override;
    void beforeUnload() override;

    Q_INVOKABLE QString sectionText();
    bool exportICaveDatFile(const QString& supportCaseSection) const;

    // 由实际“开挖体”节点数量统一控制开挖级数，避免 ICAVE 与开挖文件数量不一致。
    void setExcavationLevelCount(int count);
    int excavationLevelCount() const;
    int excavationEndStage() const;

    // Solver 计算前校验和内部输入转换使用。界面只显示业务概念。
    int calculationTypeCode() const;
    int excavationLoadMethodCode() const;
    bool modalAnalysisEnabled() const;
    int modalCount() const;
    bool timeHistoryEnabled() const;
    bool reinforcedTaskEnabled() const;
    bool stagedReinforcedTaskEnabled() const;
    bool onceReinforcedTaskEnabled() const;
    int boltDelayStep() const;
    int boltPreInstallReleasePercent() const;
    int groundwaterModeCode() const;
    int outerWaterModeCode() const;
    double outerWaterHead() const;
    double outerWaterFactor() const;
    bool innerWaterEnabled() const;
    double innerWaterHead() const;
    bool liningEnabled() const;
    bool liningOuterBoundaryRequired() const;
    bool liningInnerBoundaryRequired() const;
    bool craneBeamEnabled() const;
    int craneBeamInstallStage() const;
    double craneBeamReleaseFactor() const;
    void setLiningSelectionCounts(int innerCount, int outerCount);
    void setCraneBeamSelectionCount(int count);
    void setCraneBeamMaterials(const QVector<int>& materials);
    CaveReinforcementFieldPage* reinforcementFieldPage() const;

    // 自动读取当前工程最近完成且网格一致的渗流结果，并转换成洞室求解输入。
    // 求解器内部文件名不会暴露到界面。
    bool prepareAuxiliaryInputFiles(const QString& inputDirectory,
                                    QString* errorMessage = nullptr) const;

    void loadLegacyReinforcementFieldJson(const QJsonObject& obj);
    bool validateInputs(QString* errorMessage) const;
    void loadLegacyCaveJson(const QJsonObject& obj);
    QJsonObject legacyCraneBeamAreaState() const;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

  signals:
    void computeRequested();
    void stopRequested();
    void liningEnabledChanged(bool enabled);
    void craneBeamEnabledChanged(bool enabled);
    void navigateToChildRequested(const QString& pageType);
    void autoCreateStagesFromLayerRequested();

  private slots:
    void onExcavationLevelCountChanged(int count);
    void onComputeClicked();
    void setComputing(bool computing);
    void updateAnalysisModeUi();
    void updateDynamicDetailsUi();
    void updateStaticDependenciesUi();
    void onReinforcedTaskSelectionChanged();

  private:
    struct CaseData
    {
        int icase = 1;
        QString iexcaSta = "-1";
        QString iexcaEnd = "-3";
        QString ifEall = "0";
        QString ifJall = "0";
        QString ifE1toa = "1";
        QString ifJ1toa = "0";
        QString jaMethod = "1";
        QString ifChen = "0";
        QString idayCase = "0";
    };

    void setupBusinessUi();
    void hideInternalControls();
    bool isStagedExcavationMode() const;
    void applyExcavationTaskControlsToCombos();
    void syncTaskCheckboxesFromCombos();
    bool creepScheduleEnabled() const;
    void saveCurrentCase();
    void loadCaseToUi();
    QString controlFieldValue(int fieldNo) const;
    void setControlFieldValue(int fieldNo, const QString& value);

    QVector<QVariantMap> availableSeepageResults() const;
    void refreshSeepageSources();
    void updateExcavationEndOptions();
    void updateCraneBeamInstallStages();
    void refreshBoltSupportUi();
    void refreshCraneBeamUi();
    bool stageHasActiveBolts(int stageIndex) const;
    QString selectedSeepageResult(QString* analysisName = nullptr) const;
    bool validateSeepageResult(const QString& path, QString* errorMessage = nullptr) const;
    void refreshLiningStatus();
    void refreshGroundwaterStatus();
    bool modelVerticalBounds(double& zMin, double& zMax) const;
    void refreshWaterElevationHints(bool initOuterIfUnedited = false,
                                    bool initInnerIfUnedited = false);

  private:
    Ui::CaveSupportComputationPage* ui = nullptr;

    QSpinBox* m_iexcaMaxSpin = nullptr;
    QTableWidget* m_excavationDaysTable = nullptr;
    QLineEdit* m_iexcaStaEdit = nullptr;
    QLineEdit* m_iexcaEndEdit = nullptr;
    QComboBox* m_ifSeepCombo = nullptr;
    QComboBox* m_dampingModeCombo = nullptr;
    QComboBox* m_calculationTypeCombo = nullptr;
    QComboBox* m_excavationLoadMethodCombo = nullptr;
    QComboBox* m_iterationMethodCombo = nullptr;
    QSpinBox* m_iterationCountSpin = nullptr;
    QComboBox* m_ifEallCombo = nullptr;
    QComboBox* m_ifJallCombo = nullptr;
    QComboBox* m_ifE1toaCombo = nullptr;
    QComboBox* m_ifJ1toaCombo = nullptr;
    QComboBox* m_jaMethodCombo = nullptr;
    QComboBox* m_ifChenCombo = nullptr;
    QLineEdit* m_idayCaseEdit = nullptr;
    QSpinBox* m_modalCountSpin = nullptr;
    QComboBox* m_ifWaveCombo = nullptr;
    QDoubleSpinBox* m_dtSpin = nullptr;
    QDoubleSpinBox* m_tstaSpin = nullptr;
    QDoubleSpinBox* m_tendSpin = nullptr;
    QLineEdit* m_accXEdit = nullptr;
    QLineEdit* m_accYEdit = nullptr;
    QLineEdit* m_accZEdit = nullptr;

    QGroupBox* m_boltSupportGroup = nullptr;
    QComboBox* m_boltReleaseCombo = nullptr;
    QComboBox* m_excavationEndCombo = nullptr;
    int m_excavationEndStage = 0; // 0 表示全部开挖，1..N-1 表示计算至指定终止级

    QGroupBox* m_craneBeamGroup = nullptr;
    QGroupBox* m_optionalFeaturesGroup = nullptr;
    QPointer<QCheckBox> m_quietBoundaryCheck = nullptr;
    QPointer<QuietBoundarySelector> m_quietBoundarySelection = nullptr;
    QPointer<QLabel> m_quietBoundaryStatus = nullptr;
    QPushButton* m_btnAutoStageFromLayer = nullptr;
    QPushButton* m_btnQuietBoundary = nullptr;
    QPushButton* m_btnLiningInner = nullptr;
    QPushButton* m_btnLiningOuter = nullptr;
    QPushButton* m_btnCraneBeamArea = nullptr;
    int m_liningInnerCount = 0;
    int m_liningOuterCount = 0;
    int m_craneBeamCount = 0;
    QVector<int> m_craneBeamMaterials;
    QCheckBox* m_liningEnabledCheck = nullptr;
    QLabel* m_liningStatusLabel = nullptr;
    QComboBox* m_outerWaterModeCombo = nullptr;
    QComboBox* m_seepageSourceCombo = nullptr;
    QDoubleSpinBox* m_outerWaterHeadSpin = nullptr;
    QDoubleSpinBox* m_outerWaterFactorSpin = nullptr;
    QLabel* m_groundwaterStatusLabel = nullptr;
    QLabel* m_waterElevationRangeLabel = nullptr;
    QCheckBox* m_innerWaterCheck = nullptr;
    QDoubleSpinBox* m_innerWaterHeadSpin = nullptr;
    QString m_selectedSeepageUuid;
    bool m_userEditedOuterHead = false;
    bool m_userEditedInnerHead = false;
    bool m_autoUpdatingWaterHead = false;

    QCheckBox* m_craneBeamEnabledCheck = nullptr;
    QComboBox* m_craneBeamInstallStageCombo = nullptr;
    QDoubleSpinBox* m_craneBeamReleaseSpin = nullptr;
    QLabel* m_craneBeamBoltTimingLabel = nullptr;
    QLabel* m_craneBeamStatusLabel = nullptr;

    CaveReinforcementFieldPage* m_reinforcementFieldPage = nullptr;
    CaseData m_caseData;
    bool m_isUpdatingUi = false;
    QJsonObject m_legacyCraneBeamAreaState;
};

#pragma once

#include <BasePage.h>
#include <QPointer>

#include <QJsonObject>
#include <QMap>
#include <QPair>
#include <QSet>
#include <QString>
#include <QVector>

#include <struct/MeshMap.h>

class QCheckBox;
class QuietBoundarySelector;
class QPushButton;
class QLineEdit;
class QWidget;
class QComboBox;
class QGroupBox;
class QLabel;
class QSpinBox;
class QTableWidget;

namespace Ui
{
class DamAnalysisWidget;
}

class DamAnalysisWidget : public BasePage
{
    Q_OBJECT
  public:
    explicit DamAnalysisWidget(QWidget* parent = nullptr);
    ~DamAnalysisWidget() override;

    void beforeLoad() override;
    void beforeUnload() override;

    bool exportIfillDatFile(int mcase, const QString& cycleSectionText) const;
    bool validateInputs(QString* errorMessage) const;
    bool prepareConstructionLayers(QString* errorMessage);
    void setMCaseCount(int mcase);
    bool freezeThawEnabled() const;
    int damType() const;
    double creepTimeStep(bool* ok = nullptr) const;
    bool dynamicAnalysisEnabled() const;
    bool dynamicOnlyEnabled() const;
    void setModalAnalysisRequired(bool required);
    int modalExtractionOrder() const;
    void setModalExtractionOrder(int order);
    void setUpliftReductionRequired(bool required);
    void setIceRegionSelectionCount(int count);
    void syncUpstreamAxisWithModel(int suggestedHorizontalAxis = 0);
    QPair<int, int> constructionLayerRange() const;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

  signals:
    void computeRequested();
    void stopRequested();
    void requirementsChanged();
    void navigateToNodeRequested(const QString& pageType);
    void constructionLayersChanged(int firstLayer, int lastLayer);


  private slots:
    void onComputeClicked();
    void setComputing(bool computing);


  private:
    void initValueEditors();
    QString quoteValue(const QString& value) const;
    QString defaultValueByLine(int lineNo) const;
    QString descriptionByLine(int lineNo) const;
    QString normalizeEnumValue(const QString& rawValue) const;
    QString lineValue(int lineNo) const;
    void setLineValue(int lineNo, const QString& value);
    bool isFixedFileLine(int lineNo) const;
    void updateAnalysisModeVisibility();
    void updateDynamicOptionVisibility();
    void updateFreezeThawOptionState();
    void updateUpliftOptionState();
    void setupConstructionLayerUi();
    void rebuildConstructionLayerPanel();
    bool applyConstructionLayerChanges(QString* errorMessage = nullptr);
    void markConstructionLayerDirty();
    void updateConstructionLayerHighlights();
    void clearConstructionLayerHighlights(bool renderNow = true);
    void captureConstructionRegionRoles();
    bool faceDamMaterialSets(QSet<int>& plate, QSet<int>& auxiliary, QString* error) const;
    bool coreDamMaterialSets(QSet<int>& core, QString* error) const;
    QString constructionRegionDisplayText(const MeshTagKey& key) const;

    Ui::DamAnalysisWidget* ui;
    QMap<int, QWidget*> m_lineEditors;
    QComboBox* m_comboMethodIter = nullptr;
    QComboBox* m_damTypeCombo = nullptr;
    QLineEdit* m_editIter = nullptr;
    QLineEdit* m_editX1 = nullptr;
    QLineEdit* m_editX2 = nullptr;
    QLineEdit* m_editX3 = nullptr;
    QLineEdit* m_editAlfa1 = nullptr;
    QLineEdit* m_editAlfa2 = nullptr;
    QLineEdit* m_editAlfa3 = nullptr;
    QComboBox* m_comboUpstreamAxis = nullptr;
    QComboBox* m_comboPgen = nullptr;
    QComboBox* m_comboIfRock = nullptr;
    QComboBox* m_comboIfIso = nullptr;
    QPointer<QCheckBox> m_quietBoundaryCheck = nullptr;
    QPointer<QuietBoundarySelector> m_quietBoundarySelection = nullptr;
    QPointer<QLabel> m_quietBoundaryStatus = nullptr;
    QPushButton* m_btnQuietBoundary = nullptr;
    QPushButton* m_btnDynamicAnalysis = nullptr;
    QGroupBox* m_groupFreezeThaw = nullptr;
    QLineEdit* m_editIceExpansion = nullptr;
    QLabel* m_iceSummaryLabel = nullptr;
    QPushButton* m_btnIceRegion = nullptr;
    QWidget* m_iceNavRow = nullptr;
    QGroupBox* m_groupConstructionLayers = nullptr;
    QLabel* m_labelConstructionLayerStatus = nullptr;
    QTableWidget* m_constructionRegionTable = nullptr;
    QComboBox* m_constructionRegionSource = nullptr;
    QSpinBox* m_fillLayerCount = nullptr;
    QVector<MeshTagKey> m_constructionRegionKeys;
    QVector<QVector<MeshIdType>> m_constructionRegionCells;
    QMap<QString, int> m_constructionRegionRoles;
    int m_constructionSourceMode = -1;
    int m_requestedFillLayerCount = 0;
    bool m_loadingSettings = false;
    bool m_constructionLayerUiActive = false;
    bool m_constructionLayerUiUpdating = false;
    bool m_constructionLayerUiDirty = false;
    bool m_existingConstructionLayersValid = false;
    qulonglong m_constructionPanelGridMTime = 0;
    QString m_constructionBaseHighlightSignature;
    bool m_upliftReductionRequired = false;
    bool m_userEditedUpstreamAxis = false;
};

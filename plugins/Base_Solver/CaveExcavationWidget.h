#ifndef CAVEEXCAVATIONWIDGET_H
#define CAVEEXCAVATIONWIDGET_H

#include <BasePage.h>

#include <QPointer>
#include <QString>
#include <QVector>

class QCheckBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QWidget;

namespace Ui
{
class CaveExcavationWidget;
}

class CaveExcavationWidget : public BasePage
{
    Q_OBJECT

public:
    enum class GeoStressState
    {
        Missing,
        Ready,
        StaleMaterials
    };

    struct StageRow
    {
        int stageIndex = 1; // 1-based
        QString excavationText;
        QString excavationTooltip;
        QString boltText;
        QString craneBeamText;
        bool hasCraneBeam = false;
        QString statusText;
        QString statusTooltip;
        bool hasWarning = false;
    };

    struct OverviewData
    {
        GeoStressState geoStressState = GeoStressState::Missing;
        QString geoStressText;
        QString geoStressTooltip;
        QString stageSummaryText;
        bool stageSummaryWarning = false;
        QVector<StageRow> stages;
        QString footerText;
        bool footerWarning = false;
    };

    explicit CaveExcavationWidget(QWidget* parent = nullptr);
    ~CaveExcavationWidget() override;

    void setOverviewData(const OverviewData& data);
    void openOverviewTab();
    void hideOverviewTab();
    void clearStageSelection();
    bool hideSurroundingRock() const;
    void resetHideSurroundingRock();
    bool isOverviewTabVisible() const;
    QTableWidget* overviewTable() const;

    void beforeLoad() override;
    void beforeUnload() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

signals:
    void openGeoStressRequested();
    void openCaveSupportRequested();
    void boltCheckRequested();
    void refreshRequested();
    void stageNavigationRequested(int stageIndex, bool focusCraneBeam);
    void stageHighlightRequested(int stageIndex);
    void stageFocusRequested(int stageIndex);
    void hideRockToggled(bool hideRock);
    void clearStageHighlightRequested();
    void overviewActivated();
    void overviewDeactivated();

private:
    void ensureOverviewPanel();
    void applyGeoStressStyle(QLabel* label, GeoStressState state) const;
    void syncOverviewPanelFromData();
    void updateActionButtonsEnabled();

    Ui::CaveExcavationWidget* ui = nullptr;
    OverviewData m_lastData;
    QPointer<QWidget> m_overviewPanel;
    QPointer<QLabel> m_panelGeoStressLabel;
    QPointer<QLabel> m_panelFooterLabel;
    QPointer<QTableWidget> m_overviewTable;
    QPointer<QCheckBox> m_chkHideRock;
    QPointer<QPushButton> m_btnFocusStage;
    QPointer<QPushButton> m_btnClearHighlight;
    QPointer<QPushButton> m_btnRefreshOverview;
    bool m_updatingTable = false;
};

#endif // CAVEEXCAVATIONWIDGET_H

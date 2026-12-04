#pragma once

#include "CaveStageComparison.h"

#include <BasePage.h>

class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class VisualWidgetService;

class CaveStageComparisonPage : public BasePage
{
  public:
    explicit CaveStageComparisonPage(VisualWidgetService* visual);

    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& state) override;

  private:
    void refreshCases();
    void setPicking(bool enabled);
    void updateControls();
    void showComparison();

    VisualWidgetService* m_visual;
    QComboBox* m_baseline;
    QComboBox* m_comparison;
    QComboBox* m_component;
    QSpinBox* m_node;
    QPushButton* m_pick;
    QPushButton* m_show;
    QLabel* m_status;
    QVector<CaveStageComparison::Case> m_cases;
    CaveStageComparison::Monitor m_monitor;
    QString m_baselineKey;
    QString m_comparisonKey;
    bool m_active = false;
    bool m_picking = false;
    bool m_loading = false;
};

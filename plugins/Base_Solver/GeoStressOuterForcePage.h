#pragma once

#include <BasePage.h>
#include <PickManager.h>

class QLabel;
class QPushButton;

namespace Ui
{
class GeoStressOuterForcePage;
}

class GeoStressOuterForcePage : public BasePage
{
    Q_OBJECT
  public:
    explicit GeoStressOuterForcePage(QWidget* parent = nullptr);
    ~GeoStressOuterForcePage() override;

    void beforeLoad() override;
    void beforeUnload() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

    QString forceFile() const;
    int forceEnabled() const;
    int selectionCount() const;
    void setCalculationMode(int calcMode);
    bool exportRoofFile() const;
    bool exportForceFile() const;

  signals:
    void selectionCountChanged(int count);

  private slots:
    void onClearClicked();
    void onBatchAddClicked();
    void onAutoDetectClicked();
    void onGroupHovered(int row);

  private:
    QString pickDomain() const;
    PickMode currentPickMode() const;
    void refreshGroupCombo();
    void refreshSelectionSummary();

  private:
    Ui::GeoStressOuterForcePage* ui = nullptr;
    QLabel* m_selectionSummaryLabel = nullptr;
    QPushButton* m_autoDetectButton = nullptr;
    QLabel* m_autoDetectStatusLabel = nullptr;
};

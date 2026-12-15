#pragma once

#include "BasePage.h"
#include "LoadPageState.h"

class QComboBox;
class QLabel;

namespace PhysicalFieldUi
{
class BoundarySelectionBar;
}

namespace Ui
{
class BeamLoadPage;
}

class BeamLoadPage : public BasePage
{
    Q_OBJECT
  public:
    explicit BeamLoadPage(QWidget* parent = nullptr);
    ~BeamLoadPage() override;

    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& data) override;

    // ===== Part8 需要的参数 =====
    int ldTypeValue() const; // LDTYPE
    double aValue() const;   // LOCATION / A
    double pValue() const;   // LOAD / P
    int idirValue() const;   // ACTION_PLANE / IDIR

  private slots:
    void onDimChanged(int index);
    void onGroupChanged(int index);

  private:
    void setupBatchGroupCombo();
    void refreshGroupCombo();
    void refreshSelectionSummary();
    void syncCombosFromSpinBoxes();
    void updateLoadTypeUi();

  private:
    Ui::BeamLoadPage* ui = nullptr;
    PhysicalFieldUi::BoundarySelectionBar* m_selectionBar = nullptr;
    QComboBox* m_ldTypeCombo = nullptr;
    QComboBox* m_idirCombo = nullptr;
    QLabel* m_ldTypeNote = nullptr;
};

#pragma once

#include "BasePage.h"
#include "LoadPageState.h"

class QCheckBox;
class QDoubleSpinBox;
class QSpinBox;
class QPushButton;
class QComboBox;
class QTimer;

namespace PhysicalFieldUi
{
class BoundarySelectionBar;
}

namespace Ui
{
class PointForcePage;
}

class PointForcePage : public BasePage
{
    Q_OBJECT
  public:
    CAE_LOAD_PAGE_STATE("spinFx","spinFy","spinFz","spinMx","spinMy","spinMz")
    explicit PointForcePage(QWidget* parent = nullptr);
    ~PointForcePage() override;

    void beforeLoad() override;
    void beforeUnload() override;

    double fxValue() const;
    double fyValue() const;
    double fzValue() const;
    double mxValue() const;
    double myValue() const;
    double mzValue() const;

  private slots:
    void onGroupChanged(int index);
    void onDimChanged(int index);

  private:
    QString previewPropId() const;
    void setupBatchGroupCombo();
    void refreshGroupCombo();
    void refreshSelectionSummary();
    void scheduleArrowPreview();
    void updateArrowPreview();

  private:
    Ui::PointForcePage* ui = nullptr;
    QComboBox* m_groupCombo = nullptr;
    PhysicalFieldUi::BoundarySelectionBar* m_selectionBar = nullptr;
    QCheckBox* m_showPreviewCheckBox = nullptr;
    QTimer* m_previewTimer = nullptr;
    bool m_pageActive = false;
};

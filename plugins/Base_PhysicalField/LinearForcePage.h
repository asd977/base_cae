#ifndef LINEARFORCEPAGE_H
#define LINEARFORCEPAGE_H

#include <BasePage.h>
#include "LoadPageState.h"

#include <QWidget>
class QCheckBox;
class QComboBox;
class QTimer;

namespace PhysicalFieldUi
{
class BoundarySelectionBar;
}

namespace Ui
{
class LinearForcePage;
}

class LinearForcePage : public BasePage
{
    Q_OBJECT

  public:
    CAE_LOAD_PAGE_STATE("lineEditX","lineEditY","lineEditZ")
    explicit LinearForcePage(QWidget* parent = nullptr);
    ~LinearForcePage();

    void beforeLoad() override;
    void beforeUnload() override;

    double fxValue() const;
    double fyValue() const;
    double fzValue() const;
    bool hasValidInputs(QString* errorField = nullptr) const;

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
    Ui::LinearForcePage* ui;
    QComboBox* m_groupCombo = nullptr;
    PhysicalFieldUi::BoundarySelectionBar* m_selectionBar = nullptr;
    QCheckBox* m_showPreviewCheckBox = nullptr;
    QTimer* m_previewTimer = nullptr;
    bool m_pageActive = false;
};

#endif // LINEARFORCEPAGE_H

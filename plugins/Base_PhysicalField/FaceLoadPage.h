#pragma once

#include "BasePage.h"
#include "LoadPageState.h"
#include "PickManager.h"

class QCheckBox;
class QDoubleSpinBox;
class QSpinBox;
class QComboBox;
class QPushButton;
class QTimer;

namespace PhysicalFieldUi
{
class BoundarySelectionBar;
}

namespace Ui
{
class FaceLoadPage;
}

class FaceLoadPage : public BasePage
{
    Q_OBJECT
  public:
    CAE_LOAD_PAGE_STATE("lineEditX","lineEditY","lineEditZ")
    explicit FaceLoadPage(QWidget* parent = nullptr);
    ~FaceLoadPage() override;

    void beforeLoad() override;
    void beforeUnload() override;
    double fxValue() const;
    double fyValue() const;
    double fzValue() const;
    bool hasValidInputs(QString* errorField = nullptr) const;

  private slots:
    void onGroupChanged(int index);
    void onDimChanged(int index);
    void onFacePicked(const QString& domain, const QString& activeUuid, GridKind kind,
                      vtkIdType faceKey, bool selected);

  private:
    PickMode currentPickMode() const;
    QString previewPropId() const;
    void setupBatchGroupCombo();
    void refreshGroupCombo();
    void refreshSelectionSummary();
    void scheduleArrowPreview();
    void updateArrowPreview();

  private:
    Ui::FaceLoadPage* ui = nullptr;
    QComboBox* m_groupCombo = nullptr;
    PhysicalFieldUi::BoundarySelectionBar* m_selectionBar = nullptr;
    QCheckBox* m_wholeFaceCheckBox = nullptr;
    QCheckBox* m_showPreviewCheckBox = nullptr;
    QTimer* m_previewTimer = nullptr;
    bool m_pageActive = false;
};

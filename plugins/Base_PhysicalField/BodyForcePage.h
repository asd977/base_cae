#pragma once

#include <QVector>

#include "BasePage.h"
#include "LoadPageState.h"

class QCheckBox;
class QDoubleSpinBox;
class QSpinBox;
class QTimer;

namespace PhysicalFieldUi
{
class BoundarySelectionBar;
}

namespace Ui
{
class BodyForcePage;
}

class BodyForcePage : public BasePage
{
    Q_OBJECT
  public:
    CAE_LOAD_PAGE_STATE("spinFbx","spinFby","spinFbz","spinII")
    explicit BodyForcePage(QWidget* parent = nullptr);
    ~BodyForcePage() override;

    void beforeLoad() override;
    void beforeUnload() override;

    struct Part3Row
    {
        int jd = 0; // node_id；均布体力：jd=0
        double fbx = 0.0;
        double fby = 0.0;
        double fbz = 0.0;
    };

    // 生成 Part3 的数据行（按规范：JD, FBX, FBY, FBZ）
    QVector<Part3Row> buildPart3Rows() const;

    // Part3 header 的 II（没有控件则默认 1）
    int ii() const;
    double fbxValue() const;
    double fbyValue() const;
    double fbzValue() const;

  private:
    QString previewPropId() const;
    void setupBatchGroupCombo();
    void refreshGroupCombo();
    void refreshSelectionSummary();
    void scheduleArrowPreview();
    void updateArrowPreview();
    void onDimChanged(int index);
    void onGroupChanged(int index);

  private:
    Ui::BodyForcePage* ui = nullptr;
    QDoubleSpinBox* m_fbx = nullptr;
    QDoubleSpinBox* m_fby = nullptr;
    QDoubleSpinBox* m_fbz = nullptr;
    QSpinBox* m_ii = nullptr;
    PhysicalFieldUi::BoundarySelectionBar* m_selectionBar = nullptr;
    QCheckBox* m_showPreviewCheckBox = nullptr;
    QTimer* m_previewTimer = nullptr;
    bool m_pageActive = false;
};

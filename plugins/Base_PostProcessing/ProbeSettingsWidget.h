#pragma once
#include <BasePage.h>
#include <vtkSmartPointer.h>

#include <QHash>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class VisualWidgetService;

class vtkRenderWindowInteractor;
class vtkRenderer;
class vtkCellPicker;
class vtkCommand;
class vtkActor;
class vtkTextActor;
class vtkMapper;
class vtkDataSet;
class vtkDataArray;
class vtkPointLocator;
class vtkStaticCellLocator;

namespace Ui
{
class ProbeSettingsWidget;
}

class ProbeSettingsWidget : public BasePage
{
    Q_OBJECT
  public:
    explicit ProbeSettingsWidget(VisualWidgetService* postProcessingWidget,
                                 QWidget* parent = nullptr);
    ~ProbeSettingsWidget() override;

    // 生命周期：首次才挂钩；切页卸载时只解绑观察者，不清数据
    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& object) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

    void setProbeEnabled(bool enabled);
    bool isProbeEnabled() const;
    bool hasProbeData() const;
    bool exportCsv(QWidget* parent = nullptr);

  private slots:
    void on_enableProbeCheckBox_toggled(bool checked);
    void on_clearPushButton_clicked();
    void onDeleteSelectedClicked();
    void onTableSelectionChanged();

  private:
    struct ProbeRecord
    {
        int id{0};
        double pos[3]{0.0, 0.0, 0.0};
        QString arrayName;
        QString assocStr;
        double value{0.0};
        QString pinPropId;
        QString labelPropId;
        vtkSmartPointer<vtkActor> pinActor;
        vtkSmartPointer<vtkTextActor> labelActor;
    };

    // 绑定/解绑交互回调
    bool ensureVisualService();
    bool canProbeCurrentScene() const;
    void syncProbeLifecycle();
    void hookInteractor();
    void unhookInteractor();
    void hookHoverInteractor();
    void unhookHoverInteractor();
    void ensureHoverTooltip();
    void applyHoverTooltipTheme();
    void hideHoverTooltip();
    void performHoverPick();

    // 实际拾取与入表
    struct CellLocatorEntry
    {
        vtkSmartPointer<vtkStaticCellLocator> locator;
        vtkMTimeType mtime{0};
    };
    bool preparePickerLocators(vtkCellPicker* picker, vtkRenderer* ren, bool hoverOnly);
    void clearCellLocators();
    bool samplePickedAt(vtkCellPicker* picker, int displayX, int displayY, double outPos[3],
                        QString& outShownName, QString& outAssocStr, double& outValue,
                        bool hoverOnly = false);
    void handlePick(int displayX, int displayY);

    // 3D 编号探针点管理
    void createRecordVisuals(ProbeRecord& record);
    void removeRecordVisuals(ProbeRecord& record, bool renderNow);
    void removeAllRecordVisuals(bool renderNow);
    void setRecordVisualsVisible(bool visible, bool renderNow);
    void updateMarkerHighlight(int selectedRecordId);

    // 工具：从 actor/mapper 推断数据、数组名与关联
    vtkDataSet* datasetFromActor(vtkActor* actor, bool allowUpdate = true) const;
    QString activeArrayNameFromMapper(vtkMapper* mapper) const;
    int arrayAssociationFromMapper(vtkMapper* mapper) const; // 0=points, 1=cells, -1=unknown
    QString fallbackArrayNameFromScalarBar() const;

    // 工具：标量返回原值，多分量数组返回模长。
    bool fetchScalarValue(vtkDataSet* ds, const QString& arrayName, int assoc, long long pointId,
                          long long cellId, double& outValue, int& outComponents) const;

    // UI
    void appendRow(const double pos[3], const QString& arrayName, const QString& assocStr,
                   double value);
    void setupTableIfNeeded();
    void updateToolbarButtons();

  private:
    Ui::ProbeSettingsWidget* ui{};
    VisualWidgetService* m_visualService{};
    QCheckBox* m_hoverReadoutCheckBox{};
    QCheckBox* m_showLabelsCheckBox{};
    QLabel* m_hintLabel{};
    QPushButton* m_deleteButton{};
    QPushButton* m_exportButton{};

    // 悬停实时读数浮层（Qt 叠加层，不触发 VTK 重绘）
    QPointer<QWidget> m_hoverCanvas;
    QPointer<QLabel> m_hoverTooltip;
    QTimer* m_hoverTimer{};
    vtkSmartPointer<vtkCellPicker> m_hoverPicker;
    vtkSmartPointer<vtkCommand> m_hoverObserver;
    bool m_hoverHooked{false};
    bool m_hoverButtonsDown{false};
    int m_hoverDisplayPos[2]{0, 0};
    int m_lastHoverPickedPos[2]{-1, -1};
    QString m_lastHoverHtml;
    QHash<vtkDataSet*, CellLocatorEntry> m_cellLocators;

    // 交互
    vtkSmartPointer<vtkCellPicker> m_picker;
    vtkSmartPointer<vtkCommand> m_clickObserver;
    vtkSmartPointer<vtkPointLocator> m_pointLocator;
    vtkDataSet* m_locatorDataSet{};
    bool m_hooked{false};
    bool m_leftDown{false};
    int m_pressPos[2]{0, 0};
    bool m_hasPendingEnabledState{false};
    bool m_pendingEnabledState{false};

    // 行号与 3D 标点记录（与表格行顺序一致：0 为最新）
    int m_rowCounter{0};
    QVector<ProbeRecord> m_records;
};

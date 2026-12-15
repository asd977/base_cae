#include "ProbeSettingsWidget.h"

#include <EventManager.h>
#include <PublicConstants.h>
#include <ScientificText.h>
#include <ServiceRegistry.h>
#include <StyleManager.h>
#include <services/VisualWidgetService.h>
#include <vtkActor.h>
#include <vtkAlgorithm.h>
#include <vtkAlgorithmOutput.h>
#include <vtkCallbackCommand.h>
#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellPicker.h>
#include <vtkCommand.h>
#include <vtkCoordinate.h>
#include <vtkDataArray.h>
#include <vtkDataSet.h>
#include <vtkDataSetMapper.h>
#include <vtkIdList.h>
#include <vtkLookupTable.h>
#include <vtkMapper.h>
#include <vtkPointData.h>
#include <vtkPointLocator.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkPropCollection.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>
#include <vtkScalarBarActor.h>
#include <vtkStaticCellLocator.h>
#include <vtkTextActor.h>
#include <vtkTextProperty.h>

#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QDebug>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTextStream>
#include <QTimer>
#include <cmath>
#include <limits>

#include "PostComboBoxPerformance.h"
#include "PostVisualUtils.h"
#include "ResultDisplayNames.h"
#include "ui_ProbeSettingsWidget.h"

namespace
{
QString formatSmartNumber(double v, bool isCoordinate = false)
{
    if (!std::isfinite(v))
        return QStringLiteral("—");
    const double absV = std::abs(v);
    if (absV == 0.0)
        return isCoordinate ? QStringLiteral("0.000") : QStringLiteral("0");
    if (isCoordinate)
    {
        if (absV >= 1.0e-3 && absV < 1.0e6)
            return QString::number(v, 'f', 3);
        return QString::number(v, 'e', 3);
    }
    if (absV >= 1.0e-3 && absV < 1.0e5)
        return QString::number(v, 'g', 6);
    return QString::number(v, 'e', 4);
}

QString probeYaHeiFontPath()
{
#ifdef Q_OS_WIN
    const QString fontDir =
        QDir(qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows"))).filePath("Fonts");
    for (const QString& name :
         {QStringLiteral("msyh.ttc"), QStringLiteral("msyh.ttf"), QStringLiteral("msyhui.ttf")})
    {
        const QString path = QDir(fontDir).filePath(name);
        if (QFileInfo::exists(path))
            return path;
    }
#endif
    return QString();
}

QString csvEscaped(QString text)
{
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}
} // namespace

ProbeSettingsWidget::ProbeSettingsWidget(VisualWidgetService* postProcessingWidget, QWidget* parent)
    : ui(new Ui::ProbeSettingsWidget), BasePage("Probe"), m_visualService(postProcessingWidget)
{
    ui->setupUi(this);

    if (ui->enableProbeCheckBox)
        ui->enableProbeCheckBox->setChecked(false);

    // 补充悬停读数开关、测点标签开关、轻量状态提示 + 删除选中 / 导出 CSV 工具按钮
    m_hoverReadoutCheckBox = new QCheckBox(QStringLiteral("悬停读数"), this);
    m_hoverReadoutCheckBox->setObjectName(QStringLiteral("probeHoverReadoutCheck"));
    m_hoverReadoutCheckBox->setToolTip(
        QStringLiteral("鼠标悬停在三维结果模型上时，实时浮层显示当前位置坐标与物理量数值。"));
    m_hoverReadoutCheckBox->setChecked(postSceneStyle().hoverReadout);

    m_showLabelsCheckBox = new QCheckBox(QStringLiteral("显示测点标签"), this);
    m_showLabelsCheckBox->setObjectName(QStringLiteral("probeShowLabelsCheck"));
    m_showLabelsCheckBox->setToolTip(
        QStringLiteral("控制三维视图中 P1 / P2 等测点文字标牌的显示与隐藏。"));
    m_showLabelsCheckBox->setChecked(true);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setProperty("secondary", true);
    m_hintLabel->setVisible(false);

    m_deleteButton = new QPushButton(QStringLiteral("删除选中"), this);
    m_deleteButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_deleteButton->setEnabled(false);

    m_exportButton = new QPushButton(QStringLiteral("导出 CSV"), this);
    m_exportButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_exportButton->setEnabled(false);

    if (ui->toolbarLayout)
    {
        ui->toolbarLayout->insertWidget(1, m_hoverReadoutCheckBox);
        ui->toolbarLayout->insertWidget(2, m_showLabelsCheckBox);
        ui->toolbarLayout->insertWidget(3, m_hintLabel);
        const int clearIdx = ui->toolbarLayout->indexOf(ui->clearPushButton);
        const int insertPos = clearIdx >= 0 ? clearIdx : ui->toolbarLayout->count();
        ui->toolbarLayout->insertWidget(insertPos, m_exportButton);
        ui->toolbarLayout->insertWidget(insertPos + 1, m_deleteButton);
    }

    setupTableIfNeeded();

    m_picker = vtkSmartPointer<vtkCellPicker>::New();
    m_picker->SetTolerance(1e-3);

    m_hoverPicker = vtkSmartPointer<vtkCellPicker>::New();
    m_hoverPicker->SetTolerance(4e-3);

    m_hoverTimer = new QTimer(this);
    m_hoverTimer->setSingleShot(true);
    m_hoverTimer->setInterval(25);
    connect(m_hoverTimer, &QTimer::timeout, this, &ProbeSettingsWidget::performHoverPick);

    connect(m_hoverReadoutCheckBox, &QCheckBox::toggled, this, [this](bool checked) {
        postSceneStyle().hoverReadout = checked;
        syncProbeLifecycle();
        notifyPostDisplaySettingsChanged(QStringLiteral("hover-readout"));
    });
    connect(m_showLabelsCheckBox, &QCheckBox::toggled, this, [this](bool) {
        setRecordVisualsVisible(canProbeCurrentScene(), true);
    });
    connect(m_deleteButton, &QPushButton::clicked, this,
            &ProbeSettingsWidget::onDeleteSelectedClicked);
    connect(m_exportButton, &QPushButton::clicked, this, [this]() { exportCsv(this); });
    if (ui->probeTable)
    {
        connect(ui->probeTable, &QTableWidget::itemSelectionChanged, this,
                &ProbeSettingsWidget::onTableSelectionChanged);
    }

    EventManager::instance().registerHandler(
        postViewActiveChangedEvent(), this,
        [this](const QVariantMap&) { syncProbeLifecycle(); });
    EventManager::instance().registerHandler(
        postDisplayContextChangedEvent(), this,
        [this](const QVariantMap&)
        {
            hideHoverTooltip();
            clearCellLocators();
            syncProbeLifecycle();
        });
    EventManager::instance().registerHandler(
        postDisplaySettingsChangedEvent(), this,
        [this](const QVariantMap&)
        {
            if (m_hoverReadoutCheckBox &&
                m_hoverReadoutCheckBox->isChecked() != postSceneStyle().hoverReadout)
            {
                const QSignalBlocker blocker(m_hoverReadoutCheckBox);
                m_hoverReadoutCheckBox->setChecked(postSceneStyle().hoverReadout);
            }
            syncProbeLifecycle();
        });
    EventManager::instance().registerHandler(
        PublicConstants::kEventUiThemeChanged, this,
        [this](const QVariantMap&) { applyHoverTooltipTheme(); });

    updateToolbarButtons();
}

ProbeSettingsWidget::~ProbeSettingsWidget()
{
    unhookInteractor();
    unhookHoverInteractor();
    clearCellLocators();
    if (m_hoverCanvas)
        m_hoverCanvas->removeEventFilter(this);
    if (m_hoverTooltip)
        delete m_hoverTooltip;
    removeAllRecordVisuals(false);
    delete ui;
}

void ProbeSettingsWidget::beforeLoad()
{
    ensureVisualService();
    if (m_hasPendingEnabledState)
    {
        m_hasPendingEnabledState = false;
        ui->enableProbeCheckBox->setChecked(m_pendingEnabledState);
    }
    syncProbeLifecycle();
}

QJsonObject ProbeSettingsWidget::saveJson()
{
    QJsonObject object;
    object.insert(QStringLiteral("enabled"),
                  ui->enableProbeCheckBox && ui->enableProbeCheckBox->isChecked());
    object.insert(QStringLiteral("showLabels"),
                  !m_showLabelsCheckBox || m_showLabelsCheckBox->isChecked());
    return object;
}

void ProbeSettingsWidget::loadJson(const QJsonObject& object)
{
    m_pendingEnabledState = object.value(QStringLiteral("enabled")).toBool(false);
    m_hasPendingEnabledState = true;
    if (m_showLabelsCheckBox)
        m_showLabelsCheckBox->setChecked(object.value(QStringLiteral("showLabels")).toBool(true));
}

void ProbeSettingsWidget::beforeUnload()
{
    unhookInteractor();
    unhookHoverInteractor();
}

bool ProbeSettingsWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched && watched == m_hoverCanvas && event)
    {
        const QEvent::Type t = event->type();
        if (t == QEvent::Leave || t == QEvent::Hide || t == QEvent::Resize ||
            t == QEvent::FocusOut)
        {
            hideHoverTooltip();
        }
    }
    return BasePage::eventFilter(watched, event);
}

void ProbeSettingsWidget::setProbeEnabled(bool enabled)
{
    if (ui->enableProbeCheckBox)
        ui->enableProbeCheckBox->setChecked(enabled);
}

bool ProbeSettingsWidget::isProbeEnabled() const
{
    return ui->enableProbeCheckBox && ui->enableProbeCheckBox->isChecked();
}

bool ProbeSettingsWidget::hasProbeData() const
{
    return !m_records.isEmpty();
}

bool ProbeSettingsWidget::canProbeCurrentScene() const
{
    return isPostViewActive() && postDisplayFieldContext().valid;
}

void ProbeSettingsWidget::syncProbeLifecycle()
{
    const bool wanted = isProbeEnabled();
    const bool allowed = canProbeCurrentScene();
    const bool hoverWanted = postSceneStyle().hoverReadout;

    if (m_hoverReadoutCheckBox && m_hoverReadoutCheckBox->isChecked() != hoverWanted)
    {
        const QSignalBlocker blocker(m_hoverReadoutCheckBox);
        m_hoverReadoutCheckBox->setChecked(hoverWanted);
    }

    if (wanted && allowed)
    {
        hookInteractor();
    }
    else
    {
        unhookInteractor();
    }

    if (hoverWanted && allowed)
    {
        hookHoverInteractor();
    }
    else
    {
        unhookHoverInteractor();
    }

    setRecordVisualsVisible(allowed, true);

    if (m_hintLabel)
    {
        if (wanted && !allowed)
        {
            m_hintLabel->setText(QStringLiteral("（当前非三维场结果视图，已暂停拾取）"));
            m_hintLabel->setVisible(true);
        }
        else if (wanted && allowed)
        {
            m_hintLabel->setText(QStringLiteral("（左键单击模型拾取测点）"));
            m_hintLabel->setVisible(true);
        }
        else
        {
            m_hintLabel->clear();
            m_hintLabel->setVisible(false);
        }
    }
}

bool ProbeSettingsWidget::ensureVisualService()
{
    if (!m_visualService)
        m_visualService = ServiceRegistry::instance().getService<VisualWidgetService>();

    if (!m_visualService)
        qWarning() << "[ProbeSettingsWidget] VisualWidgetService is not available.";

    return m_visualService != nullptr;
}

void ProbeSettingsWidget::hookInteractor()
{
    if (m_hooked)
        return;
    if (!ensureVisualService())
        return;
    auto rw = m_visualService ? m_visualService->renderWindow() : nullptr;
    if (!rw)
        return;
    auto iren = rw->GetInteractor();
    if (!iren)
        return;

    auto cb = vtkSmartPointer<vtkCallbackCommand>::New();
    cb->SetClientData(this);
    // vtkInteractorStyleTrackballCamera::OnLeftButtonDown() 会调用 GrabFocus()，
    // 导致非 Passive 观察者收不到第一次单击的 LeftButtonReleaseEvent（只能靠双击/第二次点击触发）。
    // 开启 PassiveObserverOn() 后可在不影响左键拖拽旋转的同时，稳定收到首次单击的松开事件。
    cb->PassiveObserverOn();
    cb->SetCallback(
        [](vtkObject* caller, unsigned long eid, void* clientData, void* callData)
        {
            Q_UNUSED(callData);
            auto self = static_cast<ProbeSettingsWidget*>(clientData);
            if (!self || !self->canProbeCurrentScene())
                return;
            auto iren = static_cast<vtkRenderWindowInteractor*>(caller);
            if (!iren)
                return;
            int x = iren->GetEventPosition()[0];
            int y = iren->GetEventPosition()[1];
            // 仅在左键单击（松开且未拖拽）时触发拾取，避免拖动旋转视角时误触发；
            // 同时监听 LeftButtonDoubleClickEvent，保证快速连续采点时每次点击都生效。
            if (eid == vtkCommand::LeftButtonPressEvent ||
                eid == vtkCommand::LeftButtonDoubleClickEvent)
            {
                self->m_leftDown = true;
                self->m_pressPos[0] = x;
                self->m_pressPos[1] = y;
            }
            else if (eid == vtkCommand::LeftButtonReleaseEvent && self->m_leftDown)
            {
                self->m_leftDown = false;
                const int dx = x - self->m_pressPos[0];
                const int dy = y - self->m_pressPos[1];
                const qreal dpr = qMax<qreal>(1.0, self->devicePixelRatioF());
                const int tolPx = qMax(6, qRound(6.0 * dpr));
                if (dx * dx + dy * dy <= tolPx * tolPx)
                {
                    // 延迟到当前事件栈完成后执行，确保 InteractorStyle 先完成 EndRotate/ReleaseFocus
                    QPointer<ProbeSettingsWidget> guard(self);
                    QTimer::singleShot(0, self, [guard, x, y]()
                    {
                        if (guard)
                            guard->handlePick(x, y);
                    });
                }
            }
        });

    iren->AddObserver(vtkCommand::LeftButtonPressEvent, cb, 1.0f);
    iren->AddObserver(vtkCommand::LeftButtonDoubleClickEvent, cb, 1.0f);
    iren->AddObserver(vtkCommand::LeftButtonReleaseEvent, cb, 1.0f);
    m_clickObserver = cb;
    m_hooked = true;
}

void ProbeSettingsWidget::unhookInteractor()
{
    m_leftDown = false;
    if (!m_hooked)
        return;
    auto rw = m_visualService ? m_visualService->renderWindow() : nullptr;
    if (rw && m_clickObserver)
    {
        if (auto iren = rw->GetInteractor())
            iren->RemoveObserver(m_clickObserver);
    }
    m_clickObserver = nullptr;
    m_hooked = false;
}

void ProbeSettingsWidget::ensureHoverTooltip()
{
    if (!ensureVisualService())
        return;
    QWidget* canvas = m_visualService->renderCanvasWidget();
    if (!canvas)
        return;

    if (m_hoverCanvas != canvas)
    {
        if (m_hoverCanvas)
            m_hoverCanvas->removeEventFilter(this);
        if (m_hoverTooltip)
            delete m_hoverTooltip;
        m_hoverCanvas = canvas;
        m_hoverCanvas->setMouseTracking(true);
        m_hoverCanvas->installEventFilter(this);
        m_hoverTooltip = new QLabel(canvas);
        m_hoverTooltip->setObjectName(QStringLiteral("postHoverReadoutTooltip"));
        m_hoverTooltip->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_hoverTooltip->setTextFormat(Qt::RichText);
        m_hoverTooltip->setWordWrap(false);
        m_hoverTooltip->hide();
        applyHoverTooltipTheme();
    }
}

void ProbeSettingsWidget::applyHoverTooltipTheme()
{
    if (!m_hoverTooltip)
        return;
    const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
    m_hoverTooltip->setStyleSheet(
        dark ? QStringLiteral(
                   "QLabel#postHoverReadoutTooltip {"
                   " background: rgba(30, 35, 43, 240);"
                   " color: #E6ECF3;"
                   " border: 1px solid #485466;"
                   " border-radius: 5px;"
                   " padding: 5px 9px;"
                   " font-family: 'Microsoft YaHei UI', 'Segoe UI', sans-serif;"
                   " font-size: 12px;"
                   "}")
             : QStringLiteral(
                   "QLabel#postHoverReadoutTooltip {"
                   " background: rgba(255, 255, 255, 242);"
                   " color: #1E2A38;"
                   " border: 1px solid #B6CBE2;"
                   " border-radius: 5px;"
                   " padding: 5px 9px;"
                   " font-family: 'Microsoft YaHei UI', 'Segoe UI', sans-serif;"
                   " font-size: 12px;"
                   "}"));
}

void ProbeSettingsWidget::hideHoverTooltip()
{
    if (m_hoverTimer)
        m_hoverTimer->stop();
    if (m_hoverTooltip)
        m_hoverTooltip->hide();
    m_lastHoverHtml.clear();
    m_lastHoverPickedPos[0] = -1;
    m_lastHoverPickedPos[1] = -1;
}

void ProbeSettingsWidget::hookHoverInteractor()
{
    ensureHoverTooltip();
    if (m_hoverHooked)
        return;
    if (!ensureVisualService())
        return;
    auto rw = m_visualService ? m_visualService->renderWindow() : nullptr;
    if (!rw)
        return;
    auto iren = rw->GetInteractor();
    if (!iren)
        return;

    auto cb = vtkSmartPointer<vtkCallbackCommand>::New();
    cb->SetClientData(this);
    cb->PassiveObserverOn();
    cb->SetCallback(
        [](vtkObject* caller, unsigned long eid, void* clientData, void* callData)
        {
            Q_UNUSED(callData);
            auto* self = static_cast<ProbeSettingsWidget*>(clientData);
            if (!self)
                return;
            if (eid == vtkCommand::LeftButtonPressEvent ||
                eid == vtkCommand::MiddleButtonPressEvent ||
                eid == vtkCommand::RightButtonPressEvent)
            {
                self->m_hoverButtonsDown = true;
                self->hideHoverTooltip();
                return;
            }
            if (eid == vtkCommand::LeftButtonReleaseEvent ||
                eid == vtkCommand::MiddleButtonReleaseEvent ||
                eid == vtkCommand::RightButtonReleaseEvent)
            {
                self->m_hoverButtonsDown = false;
                return;
            }
            if (eid == vtkCommand::LeaveEvent ||
                eid == vtkCommand::MouseWheelForwardEvent ||
                eid == vtkCommand::MouseWheelBackwardEvent)
            {
                self->hideHoverTooltip();
                return;
            }
            if (eid == vtkCommand::MouseMoveEvent)
            {
                if (QApplication::mouseButtons() == Qt::NoButton)
                    self->m_hoverButtonsDown = false;
                if (self->m_hoverButtonsDown || QApplication::mouseButtons() != Qt::NoButton ||
                    !self->canProbeCurrentScene() || !postSceneStyle().hoverReadout)
                {
                    self->hideHoverTooltip();
                    return;
                }
                auto* rwi = static_cast<vtkRenderWindowInteractor*>(caller);
                if (!rwi)
                    return;
                const int* evPos = rwi->GetEventPosition();
                if (evPos[0] == self->m_hoverDisplayPos[0] &&
                    evPos[1] == self->m_hoverDisplayPos[1] &&
                    self->m_hoverTooltip && self->m_hoverTooltip->isVisible())
                {
                    return;
                }
                self->m_hoverDisplayPos[0] = evPos[0];
                self->m_hoverDisplayPos[1] = evPos[1];
                // 采用节流而非防抖重置：持续移动鼠标时每 25ms 采样最新光标位置，避免拖尾卡顿感。
                if (self->m_hoverTimer && !self->m_hoverTimer->isActive())
                    self->m_hoverTimer->start();
            }
        });

    iren->AddObserver(vtkCommand::MouseMoveEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::LeftButtonPressEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::LeftButtonReleaseEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::MiddleButtonPressEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::MiddleButtonReleaseEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::RightButtonPressEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::RightButtonReleaseEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::MouseWheelForwardEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::MouseWheelBackwardEvent, cb, 0.5f);
    iren->AddObserver(vtkCommand::LeaveEvent, cb, 0.5f);
    m_hoverObserver = cb;
    m_hoverHooked = true;
}

void ProbeSettingsWidget::unhookHoverInteractor()
{
    m_hoverButtonsDown = false;
    hideHoverTooltip();
    clearCellLocators();
    if (!m_hoverHooked)
        return;
    auto rw = m_visualService ? m_visualService->renderWindow() : nullptr;
    if (rw && m_hoverObserver)
    {
        if (auto iren = rw->GetInteractor())
            iren->RemoveObserver(m_hoverObserver);
    }
    m_hoverObserver = nullptr;
    m_hoverHooked = false;
}

void ProbeSettingsWidget::clearCellLocators()
{
    m_cellLocators.clear();
    if (m_hoverPicker)
    {
        m_hoverPicker->RemoveAllLocators();
        m_hoverPicker->InitializePickList();
        m_hoverPicker->PickFromListOff();
    }
    if (m_picker)
        m_picker->RemoveAllLocators();
}

bool ProbeSettingsWidget::preparePickerLocators(vtkCellPicker* picker, vtkRenderer* ren,
                                                bool hoverOnly)
{
    if (!picker || !ren)
        return false;

    QSet<vtkDataSet*> activeDataSets;
    QVector<vtkActor*> pickActors;
    if (vtkPropCollection* props = ren->GetViewProps())
    {
        props->InitTraversal();
        while (vtkProp* prop = props->GetNextProp())
        {
            if (!prop || !prop->GetVisibility() || !prop->GetPickable())
                continue;
            auto* actor = vtkActor::SafeDownCast(prop);
            if (!actor)
                continue;
            vtkDataSet* ds = datasetFromActor(actor, /*allowUpdate=*/!hoverOnly);
            if (!ds || ds->GetNumberOfCells() <= 0)
                continue;
            pickActors.push_back(actor);
            activeDataSets.insert(ds);
        }
    }

    for (auto it = m_cellLocators.begin(); it != m_cellLocators.end();)
    {
        if (!activeDataSets.contains(it.key()))
            it = m_cellLocators.erase(it);
        else
            ++it;
    }

    picker->RemoveAllLocators();
    for (vtkDataSet* ds : activeDataSets)
    {
        if (ds->GetNumberOfCells() < 256)
            continue;
        const vtkMTimeType curMTime = ds->GetMTime();
        auto it = m_cellLocators.find(ds);
        if (it == m_cellLocators.end() || !it->locator || it->mtime != curMTime)
        {
            auto loc = vtkSmartPointer<vtkStaticCellLocator>::New();
            loc->SetDataSet(ds);
            loc->BuildLocator();
            CellLocatorEntry entry;
            entry.locator = loc;
            entry.mtime = curMTime;
            it = m_cellLocators.insert(ds, entry);
        }
        picker->AddLocator(it->locator);
    }

    if (hoverOnly)
    {
        picker->InitializePickList();
        for (vtkActor* actor : pickActors)
            picker->AddPickList(actor);
        picker->PickFromListOn();
        return !pickActors.isEmpty();
    }
    return true;
}

bool ProbeSettingsWidget::samplePickedAt(vtkCellPicker* picker, int displayX, int displayY,
                                         double outPos[3], QString& outShownName,
                                         QString& outAssocStr, double& outValue, bool hoverOnly)
{
    if (!picker || !canProbeCurrentScene() || !ensureVisualService())
        return false;

    auto rw = m_visualService ? m_visualService->renderWindow() : nullptr;
    if (!rw)
        return false;

    vtkRenderer* ren = m_visualService ? m_visualService->renderer() : nullptr;

    bool picked = false;
    if (ren)
    {
        if (preparePickerLocators(picker, ren, hoverOnly))
            picked = picker->Pick(displayX, displayY, 0.0, ren) != 0;
    }

    if (!picked && !hoverOnly)
    {
        auto rc = rw->GetRenderers();
        if (!rc || rc->GetNumberOfItems() == 0)
            return false;

        rc->InitTraversal();
        while (auto* candidate = rc->GetNextItem())
        {
            if (candidate == ren)
                continue;
            if (picker->Pick(displayX, displayY, 0.0, candidate))
            {
                picked = true;
                break;
            }
        }
    }

    if (!picked)
        return false;

    picker->GetPickPosition(outPos);
    vtkActor* actor = picker->GetActor();
    if (!actor)
        return false;

    vtkDataSet* ds = datasetFromActor(actor, /*allowUpdate=*/!hoverOnly);
    if (!ds)
        return false;

    auto mapper = actor->GetMapper();
    QString arrayName = activeArrayNameFromMapper(mapper);
    int assoc = arrayAssociationFromMapper(mapper);

    if (arrayName.isEmpty())
    {
        if (auto sa = ds->GetPointData()->GetScalars())
        {
            arrayName = QString::fromUtf8(sa->GetName() ? sa->GetName() : "");
            assoc = 0;
        }
        else if (auto ca = ds->GetCellData()->GetScalars())
        {
            arrayName = QString::fromUtf8(ca->GetName() ? ca->GetName() : "");
            assoc = 1;
        }
    }
    if (assoc < 0)
    {
        assoc = ds->GetPointData()->HasArray(arrayName.toUtf8().constData())
                    ? 0
                    : (ds->GetCellData()->HasArray(arrayName.toUtf8().constData()) ? 1 : 0);
    }

    long long pointId = picker->GetPointId();
    long long cellId = picker->GetCellId();

    double value = std::numeric_limits<double>::quiet_NaN();
    int components = 0;
    bool ok = false;

    // 节点场优先按命中单元的形函数插值，使悬停读数与单击测点数值与屏幕颜色平滑一致。
    if (assoc == 0 && cellId >= 0 && cellId < ds->GetNumberOfCells() && !arrayName.isEmpty())
    {
        const QByteArray encodedName = arrayName.toUtf8();
        vtkDataArray* arr =
            ds->GetPointData() ? ds->GetPointData()->GetArray(encodedName.constData()) : nullptr;
        vtkCell* cell = arr ? ds->GetCell(static_cast<vtkIdType>(cellId)) : nullptr;
        if (arr && cell && cell->GetNumberOfPoints() > 0 && arr->GetNumberOfComponents() > 0)
        {
            const int npts = cell->GetNumberOfPoints();
            const int ncomp = arr->GetNumberOfComponents();
            double pcoords[3]{0.0, 0.0, 0.0};
            picker->GetPCoords(pcoords);
            QVector<double> weights(npts, 0.0);
            cell->InterpolateFunctions(pcoords, weights.data());

            double weightSum = 0.0;
            for (double w : weights)
                if (std::isfinite(w))
                    weightSum += w;

            if (std::abs(weightSum) > 1.0e-6)
            {
                QVector<double> compVals(ncomp, 0.0);
                bool allValid = true;
                for (int i = 0; i < npts; ++i)
                {
                    const vtkIdType pid = cell->GetPointId(i);
                    if (pid < 0 || pid >= arr->GetNumberOfTuples())
                    {
                        allValid = false;
                        break;
                    }
                    for (int c = 0; c < ncomp; ++c)
                        compVals[c] += weights[i] * arr->GetComponent(pid, c);
                }
                if (allValid)
                {
                    components = ncomp;
                    if (ncomp == 1)
                    {
                        value = compVals[0];
                    }
                    else
                    {
                        double sq = 0.0;
                        for (double cv : compVals)
                            sq += cv * cv;
                        value = std::sqrt(sq);
                    }
                    ok = std::isfinite(value);
                }
            }
        }
    }

    if (!ok)
    {
        if (assoc == 0 && pointId < 0)
        {
            if (!m_pointLocator || m_locatorDataSet != ds)
            {
                m_pointLocator = vtkSmartPointer<vtkPointLocator>::New();
                m_pointLocator->SetDataSet(ds);
                m_pointLocator->BuildLocator();
                m_locatorDataSet = ds;
            }
            pointId = m_pointLocator->FindClosestPoint(outPos);
        }
        ok = fetchScalarValue(ds, arrayName, assoc, pointId, cellId, value, components);
    }

    if (!ok)
        return false;

    outShownName = ResultDisplayNames::displayName(arrayName);
    if (components > 1)
        outShownName += QStringLiteral("（模长）");
    outAssocStr = (assoc == 0 ? QStringLiteral("节点") : QStringLiteral("单元"));
    outValue = value;
    return true;
}

void ProbeSettingsWidget::performHoverPick()
{
    if (m_hoverButtonsDown || QApplication::mouseButtons() != Qt::NoButton ||
        !canProbeCurrentScene() || !postSceneStyle().hoverReadout)
    {
        hideHoverTooltip();
        return;
    }

    ensureHoverTooltip();
    if (!m_hoverCanvas || !m_hoverTooltip)
        return;

    if (m_hoverDisplayPos[0] == m_lastHoverPickedPos[0] &&
        m_hoverDisplayPos[1] == m_lastHoverPickedPos[1] &&
        m_hoverTooltip->isVisible())
    {
        return;
    }

    double pos[3]{0.0, 0.0, 0.0};
    QString shownName;
    QString assocStr;
    double value = 0.0;
    if (!samplePickedAt(m_hoverPicker, m_hoverDisplayPos[0], m_hoverDisplayPos[1], pos,
                        shownName, assocStr, value, /*hoverOnly=*/true))
    {
        m_hoverTooltip->hide();
        m_lastHoverHtml.clear();
        m_lastHoverPickedPos[0] = m_hoverDisplayPos[0];
        m_lastHoverPickedPos[1] = m_hoverDisplayPos[1];
        return;
    }

    m_lastHoverPickedPos[0] = m_hoverDisplayPos[0];
    m_lastHoverPickedPos[1] = m_hoverDisplayPos[1];

    const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
    const QString accentHex = dark ? QStringLiteral("#70B8FF") : QStringLiteral("#0B4F9C");
    const QString mutedHex = dark ? QStringLiteral("#9EB0C5") : QStringLiteral("#56697F");
    const QString titleHtml = PostScientificText::toHtml(shownName);
    const QString valStr = formatSmartNumber(value, false).toHtmlEscaped();
    const QString coordStr = QStringLiteral("(%1, %2, %3) m · %4")
                                 .arg(formatSmartNumber(pos[0], true),
                                      formatSmartNumber(pos[1], true),
                                      formatSmartNumber(pos[2], true),
                                      assocStr)
                                 .toHtmlEscaped();

    const QString html =
        QStringLiteral(
            "<div style='line-height:1.35;'>"
            "<span>%1：</span><b style='color:%2;'>%3</b><br/>"
            "<span style='color:%4; font-size:11px;'>%5</span>"
            "</div>")
            .arg(titleHtml, accentHex, valStr, mutedHex, coordStr);
    if (html != m_lastHoverHtml)
    {
        m_lastHoverHtml = html;
        m_hoverTooltip->setText(html);
        m_hoverTooltip->adjustSize();
    }

    const qreal dpr = qMax<qreal>(1.0, m_hoverCanvas->devicePixelRatioF());
    const int qx = qRound(m_hoverDisplayPos[0] / dpr);
    const int qy = m_hoverCanvas->height() - 1 - qRound(m_hoverDisplayPos[1] / dpr);
    const int w = m_hoverTooltip->width();
    const int h = m_hoverTooltip->height();
    const int cw = m_hoverCanvas->width();
    const int ch = m_hoverCanvas->height();

    int tx = qx + 16;
    int ty = qy + 14;
    if (tx + w > cw - 8)
        tx = qx - w - 12;
    if (ty + h > ch - 8)
        ty = qy - h - 12;
    tx = qBound(6, tx, qMax(6, cw - w - 6));
    ty = qBound(6, ty, qMax(6, ch - h - 6));

    m_hoverTooltip->move(tx, ty);
    m_hoverTooltip->raise();
    m_hoverTooltip->show();
}

void ProbeSettingsWidget::handlePick(int displayX, int displayY)
{
    double pos[3]{0.0, 0.0, 0.0};
    QString shownName;
    QString assocStr;
    double value = 0.0;
    if (!samplePickedAt(m_picker, displayX, displayY, pos, shownName, assocStr, value))
        return;

    appendRow(pos, shownName, assocStr, value);
}

void ProbeSettingsWidget::createRecordVisuals(ProbeRecord& record)
{
    if (!ensureVisualService())
        return;

    record.pinPropId = QStringLiteral("post.probe.pin.%1").arg(record.id);
    record.labelPropId = QStringLiteral("post.probe.label.%1").arg(record.id);

    auto pts = vtkSmartPointer<vtkPoints>::New();
    const vtkIdType pid = pts->InsertNextPoint(record.pos[0], record.pos[1], record.pos[2]);
    auto verts = vtkSmartPointer<vtkCellArray>::New();
    verts->InsertNextCell(1, &pid);
    auto poly = vtkSmartPointer<vtkPolyData>::New();
    poly->SetPoints(pts);
    poly->SetVerts(verts);

    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputData(poly);
    mapper->ScalarVisibilityOff();

    auto pin = vtkSmartPointer<vtkActor>::New();
    pin->SetMapper(mapper);
    pin->PickableOff();
    pin->GetProperty()->LightingOff();
    pin->GetProperty()->SetColor(0.08, 0.42, 0.85);
    pin->GetProperty()->SetPointSize(11.0);
    pin->GetProperty()->RenderPointsAsSpheresOn();
    record.pinActor = pin;

    auto label = vtkSmartPointer<vtkTextActor>::New();
    const QByteArray textUtf8 = QStringLiteral(" P%1 ").arg(record.id).toUtf8();
    label->SetInput(textUtf8.constData());
    auto worldCoord = vtkSmartPointer<vtkCoordinate>::New();
    worldCoord->SetCoordinateSystemToWorld();
    worldCoord->SetValue(record.pos[0], record.pos[1], record.pos[2]);
    label->GetPositionCoordinate()->SetCoordinateSystemToDisplay();
    label->GetPositionCoordinate()->SetReferenceCoordinate(worldCoord);
    label->GetPositionCoordinate()->SetValue(0.0, 10.0, 0.0);
    label->PickableOff();
    vtkTextProperty* tp = label->GetTextProperty();
    tp->SetFontSize(12);
    tp->SetBold(1);
    tp->SetShadow(0);
    tp->SetColor(0.08, 0.28, 0.58);
    tp->SetJustificationToCentered();
    tp->SetVerticalJustificationToBottom();
    tp->SetBackgroundColor(1.0, 1.0, 1.0);
    tp->SetBackgroundOpacity(0.86);
    tp->SetFrame(1);
    tp->SetFrameColor(0.55, 0.70, 0.88);
    tp->SetFrameWidth(1);
    const QString fontPath = probeYaHeiFontPath();
    if (!fontPath.isEmpty())
    {
        const QByteArray bytes = fontPath.toLocal8Bit();
        tp->SetFontFamily(VTK_FONT_FILE);
        tp->SetFontFile(bytes.constData());
    }
    record.labelActor = label;

    addPostPropByService(m_visualService, record.pinPropId, record.pinActor,
                         QStringLiteral("探针点 P%1").arg(record.id), false);
    addPostPropByService(m_visualService, record.labelPropId, record.labelActor,
                         QStringLiteral("探针标注 P%1").arg(record.id), false);
    if (m_showLabelsCheckBox && !m_showLabelsCheckBox->isChecked())
        m_visualService->setVisible(record.labelPropId, false, false);
}

void ProbeSettingsWidget::removeRecordVisuals(ProbeRecord& record, bool renderNow)
{
    if (!m_visualService)
        return;
    if (!record.pinPropId.isEmpty())
        removePostPropByService(m_visualService, record.pinPropId, record.pinActor, false);
    if (!record.labelPropId.isEmpty())
        removePostPropByService(m_visualService, record.labelPropId, record.labelActor, false);
    record.pinActor = nullptr;
    record.labelActor = nullptr;
    if (renderNow)
        m_visualService->render();
}

void ProbeSettingsWidget::removeAllRecordVisuals(bool renderNow)
{
    for (ProbeRecord& r : m_records)
        removeRecordVisuals(r, false);
    if (renderNow && m_visualService)
        m_visualService->render();
}

void ProbeSettingsWidget::setRecordVisualsVisible(bool visible, bool renderNow)
{
    if (!m_visualService || m_records.isEmpty())
        return;
    const bool labelsAllowed = visible && (!m_showLabelsCheckBox || m_showLabelsCheckBox->isChecked());
    for (const ProbeRecord& r : m_records)
    {
        if (!r.pinPropId.isEmpty())
            m_visualService->setVisible(r.pinPropId, visible, false);
        if (!r.labelPropId.isEmpty())
            m_visualService->setVisible(r.labelPropId, labelsAllowed, false);
    }
    if (renderNow)
        m_visualService->render();
}

void ProbeSettingsWidget::updateMarkerHighlight(int selectedRecordId)
{
    if (!m_visualService || m_records.isEmpty())
        return;
    for (ProbeRecord& r : m_records)
    {
        const bool selected = (r.id == selectedRecordId);
        if (r.pinActor)
        {
            r.pinActor->GetProperty()->SetColor(selected ? 0.88 : 0.08, selected ? 0.24 : 0.42,
                                                selected ? 0.14 : 0.85);
            r.pinActor->GetProperty()->SetPointSize(selected ? 14.5 : 10.5);
        }
        if (r.labelActor && r.labelActor->GetTextProperty())
        {
            vtkTextProperty* tp = r.labelActor->GetTextProperty();
            tp->SetColor(selected ? 0.76 : 0.08, selected ? 0.16 : 0.30, selected ? 0.10 : 0.62);
            tp->SetFrameColor(selected ? 0.88 : 0.68, selected ? 0.42 : 0.78,
                              selected ? 0.36 : 0.90);
        }
    }
    m_visualService->render();
}

vtkDataSet* ProbeSettingsWidget::datasetFromActor(vtkActor* actor, bool allowUpdate) const
{
    if (!actor)
        return nullptr;
    auto mapper = actor->GetMapper();
    if (!mapper)
        return nullptr;

    if (allowUpdate)
        mapper->Update();
    if (auto ds = vtkDataSet::SafeDownCast(mapper->GetInput()))
        return ds;

    if (auto alg = mapper->GetInputConnection(0, 0)
                       ? mapper->GetInputConnection(0, 0)->GetProducer()
                       : nullptr)
    {
        if (allowUpdate)
            alg->Update();
        if (auto out = alg->GetOutputDataObject(0))
            return vtkDataSet::SafeDownCast(out);
    }
    return nullptr;
}

QString ProbeSettingsWidget::activeArrayNameFromMapper(vtkMapper* mapper) const
{
    if (!mapper)
        return {};
    const char* n = mapper->GetArrayName();
    if (n && *n)
        return QString::fromUtf8(n);
    return {};
}

int ProbeSettingsWidget::arrayAssociationFromMapper(vtkMapper* mapper) const
{
    if (!mapper)
        return -1;
    switch (mapper->GetScalarMode())
    {
    case VTK_SCALAR_MODE_USE_POINT_FIELD_DATA:
        return 0;
    case VTK_SCALAR_MODE_USE_CELL_FIELD_DATA:
        return 1;
    default:
        return -1;
    }
}

QString ProbeSettingsWidget::fallbackArrayNameFromScalarBar() const
{
    if (!m_visualService)
        return {};
    auto sb = m_visualService->scalarBarActor();
    if (!sb)
        return {};
    const char* title = sb->GetTitle();
    if (title && *title)
        return QString::fromUtf8(title);
    return {};
}

bool ProbeSettingsWidget::fetchScalarValue(vtkDataSet* ds, const QString& arrayName, int assoc,
                                           long long pointId, long long cellId, double& outValue,
                                           int& outComponents) const
{
    outComponents = 0;
    if (!ds || arrayName.isEmpty())
        return false;

    vtkDataArray* arr = nullptr;
    vtkIdType tupleId = -1;
    const QByteArray encodedName = arrayName.toUtf8();
    if (assoc == 0)
    {
        arr = ds->GetPointData() ? ds->GetPointData()->GetArray(encodedName.constData()) : nullptr;
        tupleId = static_cast<vtkIdType>(pointId);
    }
    else
    {
        arr = ds->GetCellData() ? ds->GetCellData()->GetArray(encodedName.constData()) : nullptr;
        tupleId = static_cast<vtkIdType>(cellId);
    }

    if (!arr || tupleId < 0 || tupleId >= arr->GetNumberOfTuples())
        return false;

    outComponents = arr->GetNumberOfComponents();
    if (outComponents <= 0)
        return false;

    if (outComponents == 1)
    {
        outValue = arr->GetComponent(tupleId, 0);
    }
    else
    {
        double sumSquares = 0.0;
        for (int component = 0; component < outComponents; ++component)
        {
            const double value = arr->GetComponent(tupleId, component);
            sumSquares += value * value;
        }
        outValue = std::sqrt(sumSquares);
    }
    return std::isfinite(outValue);
}

void ProbeSettingsWidget::setupTableIfNeeded()
{
    if (!ui->probeTable)
        return;
    if (ui->probeTable->columnCount() == 0)
    {
        ui->probeTable->setColumnCount(7);
        QStringList headers{QStringLiteral("测点"), QStringLiteral("X (m)"), QStringLiteral("Y (m)"),
                            QStringLiteral("Z (m)"), QStringLiteral("物理量"),
                            QStringLiteral("类型"), QStringLiteral("数值")};
        ui->probeTable->setHorizontalHeaderLabels(headers);
        ui->probeTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        ui->probeTable->verticalHeader()->setVisible(false);
        ui->probeTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        ui->probeTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        ui->probeTable->setSelectionMode(QAbstractItemView::SingleSelection);
        ui->probeTable->setSortingEnabled(false);
    }
}

void ProbeSettingsWidget::appendRow(const double pos[3], const QString& arrayName,
                                    const QString& assocStr, double value)
{
    setupTableIfNeeded();
    if (!ui->probeTable)
        return;

    constexpr int kMaximumProbeRows = 500;

    ProbeRecord record;
    record.id = ++m_rowCounter;
    record.pos[0] = pos[0];
    record.pos[1] = pos[1];
    record.pos[2] = pos[2];
    record.arrayName = arrayName;
    record.assocStr = assocStr;
    record.value = value;
    createRecordVisuals(record);

    m_records.prepend(record);
    ui->probeTable->insertRow(0);
    while (ui->probeTable->rowCount() > kMaximumProbeRows && !m_records.isEmpty())
    {
        removeRecordVisuals(m_records.last(), false);
        m_records.removeLast();
        ui->probeTable->removeRow(ui->probeTable->rowCount() - 1);
    }

    auto makeItem = [](const QString& s)
    {
        auto* it = new QTableWidgetItem(s);
        it->setTextAlignment(Qt::AlignCenter);
        return it;
    };

    ui->probeTable->setItem(0, 0, makeItem(QStringLiteral("P%1").arg(record.id)));
    ui->probeTable->setItem(0, 1, makeItem(formatSmartNumber(pos[0], true)));
    ui->probeTable->setItem(0, 2, makeItem(formatSmartNumber(pos[1], true)));
    ui->probeTable->setItem(0, 3, makeItem(formatSmartNumber(pos[2], true)));
    ui->probeTable->setItem(0, 4, makeItem(arrayName));
    ui->probeTable->setItem(0, 5, makeItem(assocStr));
    ui->probeTable->setItem(0, 6, makeItem(formatSmartNumber(value, false)));

    ui->probeTable->clearSelection();
    ui->probeTable->selectRow(0);
    ui->probeTable->scrollToTop();
    updateMarkerHighlight(record.id);
    updateToolbarButtons();
}

void ProbeSettingsWidget::updateToolbarButtons()
{
    const bool hasRows = !m_records.isEmpty();
    const bool hasSel = ui->probeTable && ui->probeTable->currentRow() >= 0 &&
                        ui->probeTable->currentRow() < m_records.size();
    if (m_exportButton)
        m_exportButton->setEnabled(hasRows);
    if (m_deleteButton)
        m_deleteButton->setEnabled(hasSel);
    if (ui->clearPushButton)
        ui->clearPushButton->setEnabled(hasRows);
}

void ProbeSettingsWidget::onTableSelectionChanged()
{
    updateToolbarButtons();
    if (!ui->probeTable)
        return;
    const int row = ui->probeTable->currentRow();
    const int selectedId = (row >= 0 && row < m_records.size()) ? m_records.at(row).id : -1;
    updateMarkerHighlight(selectedId);
}

void ProbeSettingsWidget::onDeleteSelectedClicked()
{
    if (!ui->probeTable)
        return;
    const int row = ui->probeTable->currentRow();
    if (row < 0 || row >= m_records.size())
        return;
    removeRecordVisuals(m_records[row], true);
    m_records.removeAt(row);
    ui->probeTable->removeRow(row);
    updateToolbarButtons();
    onTableSelectionChanged();
}

bool ProbeSettingsWidget::exportCsv(QWidget* parent)
{
    if (m_records.isEmpty())
        return false;

    const QString filePath = QFileDialog::getSaveFileName(
        parent ? parent : this, tr("导出点探针数据"), QStringLiteral("probe_points.csv"),
        tr("CSV 表格 (*.csv)"));
    if (filePath.isEmpty())
        return false;

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        QMessageBox::warning(parent ? parent : this, tr("导出点探针数据"),
                             tr("无法写入文件：%1").arg(filePath));
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << QChar(0xFEFF);
    out << QStringLiteral("测点,X (m),Y (m),Z (m),物理量,类型,数值\n");

    // 按采集时间升序（P1, P2, ...）导出更符合工程表格习惯
    for (int i = m_records.size() - 1; i >= 0; --i)
    {
        const ProbeRecord& r = m_records.at(i);
        out << QStringLiteral("P%1").arg(r.id) << ','
            << QString::number(r.pos[0], 'g', 12) << ','
            << QString::number(r.pos[1], 'g', 12) << ','
            << QString::number(r.pos[2], 'g', 12) << ','
            << csvEscaped(r.arrayName) << ','
            << csvEscaped(r.assocStr) << ','
            << QString::number(r.value, 'g', 12) << '\n';
    }

    if (!file.commit())
    {
        QMessageBox::warning(parent ? parent : this, tr("导出点探针数据"),
                             tr("保存 CSV 失败：%1").arg(filePath));
        return false;
    }
    return true;
}

void ProbeSettingsWidget::on_enableProbeCheckBox_toggled(bool)
{
    syncProbeLifecycle();
}

void ProbeSettingsWidget::on_clearPushButton_clicked()
{
    removeAllRecordVisuals(true);
    m_records.clear();
    if (ui->probeTable)
        ui->probeTable->setRowCount(0);
    m_rowCounter = 0;
    updateToolbarButtons();
}

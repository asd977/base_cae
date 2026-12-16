#include "UiFrame.h"

#include <EventManager.h>
#include <PublicConstants.h>
#include <ServiceRegistry.h>
#include <services/MaterialManagerService.h>
#include <services/SolverService.h>
#include <StyleManager.h>
#include <ThemedIcon.h>
#include <SettingsLayout.h>
#include <QCloseEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QShowEvent>

#include <DockAreaWidget.h>
#include <DockAreaTitleBar.h>
#include <DockAreaTabBar.h>
#include <DockWidgetTab.h>
#include <SARibbonSeparatorWidget.h>
#include <QStyle>
#include <QPointer>

#include <QAbstractButton>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QFrame>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QSettings>
#include <QStackedWidget>
#include <QString>
#include <QSizePolicy>
#include <QSlider>
#include <QTabBar>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>
#include <QStatusBar>
#include <QPushButton>
#include <QProgressBar>
#include <QElapsedTimer>
#include <services/VisualWidgetService.h>
#include <PickManager.h>
#include <QTextEdit>
#include <QShortcut>
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QAbstractSpinBox>

// SARibbon
#include "SARibbonApplicationButton.h"
#include "SARibbonBar.h"
#include "SARibbonButtonGroupWidget.h"
#include "SARibbonCategory.h"
#include "SARibbonCheckBox.h"
#include "SARibbonComboBox.h"
#include "SARibbonMenu.h"
#include "SARibbonPannel.h"
#include "SARibbonTabBar.h"
#include "SARibbonElementFactory.h"

namespace
{
struct ThemeColors
{
    QString id;
    QString text;
    QString secondaryText;
    QString accent;
    QString window;
    QString manager;
    QString surface;
    QString surfaceAlt;
    QString panel;
    QString border;
    QString borderStrong;
    QString hover;
    QString pressed;
    QString selection;
    QString splitter;
    QString splitterHover;
    QString file;
    QString fileHover;
    QString filePressed;
    QString iconTint;
};

ThemeColors currentThemeColors()
{
    const QString theme = StyleManager::currentThemeName();
    if (theme == QStringLiteral("dark"))
    {
        return {theme,
                QStringLiteral("#e7edf2"), QStringLiteral("#aeb8c1"),
                QStringLiteral("#6aa6d1"), QStringLiteral("#1d2329"),
                QStringLiteral("#151a20"), QStringLiteral("#242b32"),
                QStringLiteral("#28313a"), QStringLiteral("#28313a"),
                QStringLiteral("#36414c"), QStringLiteral("#596672"),
                QStringLiteral("#313b45"), QStringLiteral("#3a4856"),
                QStringLiteral("#34506a"), QStringLiteral("#2e3740"),
                QStringLiteral("#5c6c79"), QStringLiteral("#2f78b7"),
                QStringLiteral("#3b89c6"), QStringLiteral("#27689f"),
                QStringLiteral("#dce5ec")};
    }
    if (theme == QStringLiteral("blue"))
    {
        return {theme,
                QStringLiteral("#103259"), QStringLiteral("#3b638f"),
                QStringLiteral("#1e6bc0"), QStringLiteral("#a3c4e6"),
                QStringLiteral("#9cbde0"), QStringLiteral("#dfecfa"),
                QStringLiteral("#cde0f5"), QStringLiteral("#dfecfa"),
                QStringLiteral("#89afd8"), QStringLiteral("#367dc9"),
                QStringLiteral("#bad8f6"), QStringLiteral("#9ec6ef"),
                QStringLiteral("#b5d5f5"), QStringLiteral("#9ec0e4"),
                QStringLiteral("#1e6bc0"), QStringLiteral("#1b62b3"),
                QStringLiteral("#2978d1"), QStringLiteral("#144d8f"), QString()};
    }
    return {QStringLiteral("light"),
            QStringLiteral("#1d2733"), QStringLiteral("#616e7c"),
            QStringLiteral("#2a638f"), QStringLiteral("#eef1f5"),
            QStringLiteral("#e2e7ed"), QStringLiteral("#ffffff"),
            QStringLiteral("#f2f5f8"), QStringLiteral("#fafcfd"),
            QStringLiteral("#cfd7df"), QStringLiteral("#b2beca"),
            QStringLiteral("#e8eef4"), QStringLiteral("#dce5ed"),
            QStringLiteral("#e3ebf2"), QStringLiteral("#d5dde5"),
            QStringLiteral("#8fa3b5"), QStringLiteral("#2a638f"),
            QStringLiteral("#3675a3"), QStringLiteral("#225277"), QString()};
}

QString dockFocusBorder(const ThemeColors& colors)
{
    if (colors.id == QStringLiteral("dark"))
        return QStringLiteral("#55728c");
    if (colors.id == QStringLiteral("blue"))
        return QStringLiteral("#3e7ec4");
    return QStringLiteral("#8ba3b8");
}

QString themedStyle(QString style, const ThemeColors& c)
{
    const QPair<QString, QString> tokens[] = {
        {QStringLiteral("@text@"), c.text},
        {QStringLiteral("@secondaryText@"), c.secondaryText},
        {QStringLiteral("@accent@"), c.accent},
        {QStringLiteral("@window@"), c.window},
        {QStringLiteral("@manager@"), c.manager},
        {QStringLiteral("@surface@"), c.surface},
        {QStringLiteral("@surfaceAlt@"), c.surfaceAlt},
        {QStringLiteral("@panel@"), c.panel},
        {QStringLiteral("@border@"), c.border},
        {QStringLiteral("@borderStrong@"), c.borderStrong},
        {QStringLiteral("@hover@"), c.hover},
        {QStringLiteral("@pressed@"), c.pressed},
        {QStringLiteral("@selection@"), c.selection},
        {QStringLiteral("@splitter@"), c.splitter},
        {QStringLiteral("@splitterHover@"), c.splitterHover},
        {QStringLiteral("@file@"), c.file},
        {QStringLiteral("@fileHover@"), c.fileHover},
        {QStringLiteral("@filePressed@"), c.filePressed}};
    for (const auto& token : tokens)
        style.replace(token.first, token.second);
    return style;
}

QIcon themedIcon(const QString& path)
{
    return ThemedIcon::icon(path);
}

inline void bindEvent(UiFrame* ctx, QAction* act, const char* eventKey)
{
    QObject::connect(act, &QAction::triggered, ctx,
                     [eventKey]()
                     {
                         EventManager::instance().sendEvent(eventKey);
                     });
}

inline void addActionToPanel(SARibbonPannel* panel, QAction* act,
                             int actionType /*1 small 2 medium 3 large*/)
{
    if (!panel || !act)
        return;

    switch (actionType)
    {
    case 1:
        panel->addSmallAction(act);
        break;
    case 2:
        panel->addMediumAction(act);
        break;
    case 3:
        panel->addLargeAction(act);
        break;
    default:
        panel->addSmallAction(act);
        break;
    }
}

inline QAction* makeAction(UiFrame* ctx, const QString& icon, const QString& text)
{
    auto* action = new QAction(themedIcon(icon), text, ctx);
    action->setProperty("themeIconPath", icon);
    return action;
}

inline void applyActionIcon(QAction* action, const QString& icon)
{
    if (!action || icon.isEmpty())
        return;
    action->setProperty("themeIconPath", icon);
    action->setIcon(themedIcon(icon));
}

QString dockActionIconPath(const QString& name)
{
    const QString lower = name.toLower();
    if (lower.contains(QStringLiteral("可视化")) || lower.contains(QStringLiteral("图形")) ||
        lower.contains(QStringLiteral("视图")) || lower.contains(QStringLiteral("viewer")) ||
        lower.contains(QStringLiteral("render")))
        return QStringLiteral(":/resources/menu/concept/view-visualization.svg");

    if (lower.contains(QStringLiteral("模型")) || lower.contains(QStringLiteral("工程")) ||
        lower.contains(QStringLiteral("tree")) || lower.contains(QStringLiteral("manager")))
        return QStringLiteral(":/resources/menu/concept/view-model.svg");

    if (lower.contains(QStringLiteral("质量")) || lower.contains(QStringLiteral("quality")))
        return QStringLiteral(":/resources/menu/minimal/mesh-quality.svg");

    if (lower.contains(QStringLiteral("结果显示")))
        return QStringLiteral(":/resources/menu/minimal/post-config.svg");

    if (lower.contains(QStringLiteral("显示控制")))
        return QStringLiteral(":/resources/menu/minimal/mesh-edit.svg");

    if (lower.contains(QStringLiteral("物理")) || lower.contains(QStringLiteral("量")) ||
        lower.contains(QStringLiteral("probe")) || lower.contains(QStringLiteral("result")))
        return QStringLiteral(":/resources/menu/concept/view-quantity.svg");

    if (lower.contains(QStringLiteral("设置")) || lower.contains(QStringLiteral("属性")) ||
        lower.contains(QStringLiteral("panel")) || lower.contains(QStringLiteral("property")))
        return QStringLiteral(":/resources/menu/concept/view-settings.svg");

    if (lower.contains(QStringLiteral("日志")) || lower.contains(QStringLiteral("输出")) ||
        lower.contains(QStringLiteral("消息")) || lower.contains(QStringLiteral("log")) ||
        lower.contains(QStringLiteral("console")))
        return QStringLiteral(":/resources/menu/concept/view-log.svg");

    return QStringLiteral(":/resources/menu/concept/view-window.svg");
}

class RibbonTabGapBar final : public SARibbonBar
{
  public:
    explicit RibbonTabGapBar(QWidget* parent = nullptr) : SARibbonBar(parent) {}

  protected:
    void paintTabbarBaseLine(QPainter& painter) override
    {
        const QColor lineColor = tabBarBaseLineColor();
        if (!lineColor.isValid())
            return;

        QTabBar* tabBar = ribbonTabBar();
        if (!tabBar)
        {
            SARibbonBar::paintTabbarBaseLine(painter);
            return;
        }

        const QRect tabBarRect = tabBar->geometry();
        const int lineY = tabBarRect.bottom();
        const QMargins border = contentsMargins();
        const int lineLeft = border.left();
        const int lineRight = width() - border.right() - 1;
        if (lineRight < lineLeft)
            return;

        QRect selectedGap;
        const int current = currentIndex();
        if (current >= 0)
            selectedGap = tabBar->tabRect(current).translated(tabBarRect.topLeft());

        painter.save();
        painter.setPen(QPen(lineColor, 1, Qt::SolidLine));

        const auto drawSegment = [&painter, lineY](int startX, int endX)
        {
            if (endX >= startX)
                painter.drawLine(QPoint(startX, lineY), QPoint(endX, lineY));
        };

        const QRect lineRect(lineLeft, lineY, lineRight - lineLeft + 1, 1);
        if (selectedGap.isValid() && selectedGap.intersects(lineRect))
        {
            drawSegment(lineLeft, qMin(selectedGap.left(), lineRight));
            drawSegment(qMax(selectedGap.right(), lineLeft), lineRight);
        }
        else
        {
            drawSegment(lineLeft, lineRight);
        }

        painter.restore();
    }
};

} // namespace

UiFrame::UiFrame(QWidget* parent, SARibbonMainWindowStyles style)
    : SARibbonMainWindow(parent, style)
{
    initSARibbon();
    initDockManager();

    ServiceRegistry::instance().registerService<UiFrameService>(this);

    setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                   Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);

    EventManager::instance().registerHandler(PublicConstants::kEventLoadComplete, this,
                                             [this](const QVariantMap&)
                                             {
                                                 qInfo() << "restoreUiState";
                                                 this->restoreUiState();
                                                 qInfo() << "end restoreUiState";
                                             });
    EventManager::instance().registerHandler(PublicConstants::kEventQuitApp, this,
                                             [this](const QVariantMap&)
                                             {
                                                 this->storeUiState();
                                             });

    // 常驻状态栏：左侧轻量就绪提示 + 右侧静默视角快捷键提示 + 求解进度条（空闲自动隐藏）
    {
        auto* bar = statusBar();
        bar->setSizeGripEnabled(true);
        bar->showMessage(QStringLiteral("就绪"));

        auto* navHint = new QLabel(
            QStringLiteral("左键旋转  ·  中键平移  ·  滚轮缩放  ·  空格自适应"), bar);
        navHint->setObjectName(QStringLiteral("statusNavHintLabel"));
        navHint->setProperty("secondary", true);
        navHint->setContentsMargins(0, 0, 10, 0);
        bar->addPermanentWidget(navHint);

        // 实时显示当前拾取状态与快捷键，空闲时恢复默认就绪状态。
        const QPointer<QStatusBar> safeBar(bar);
        connect(&PickManager::instance(), &PickManager::interactionStatusChanged, this,
                [safeBar](const QString& statusText, bool pickingActive)
                {
                    if (!safeBar)
                        return;
                    if (pickingActive && !statusText.isEmpty())
                        safeBar->showMessage(statusText);
                    else
                        safeBar->showMessage(QStringLiteral("就绪"));
                });

        auto* solverBar = new QWidget(bar);
        auto* sLayout = new QHBoxLayout(solverBar);
        sLayout->setContentsMargins(6, 0, 6, 0);
        sLayout->setSpacing(8);

        auto* progress = new QProgressBar(solverBar);
        progress->setRange(0, 0);
        progress->setFixedSize(110, 14);
        auto* label = new QLabel(QStringLiteral("正在计算..."), solverBar);
        auto* stopBtn = new QPushButton(QStringLiteral("停止计算"), solverBar);
        stopBtn->setFixedHeight(20);
        stopBtn->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: #d9363e; color: white; border: none; border-radius: 3px; padding: 0 8px; font-weight: 600; }"
            "QPushButton:hover { background-color: #ff4d4f; }"));
        sLayout->addWidget(progress);
        sLayout->addWidget(label);
        sLayout->addWidget(stopBtn);
        solverBar->hide();
        bar->addPermanentWidget(solverBar);

        auto* elapsed = new QElapsedTimer();
        auto* tickTimer = new QTimer(this);
        tickTimer->setInterval(1000);
        auto* activeName = new QString();

        connect(tickTimer, &QTimer::timeout, this, [label, elapsed, activeName]() {
            const qint64 secs = elapsed->elapsed() / 1000;
            const qint64 mm = secs / 60;
            const qint64 ss = secs % 60;
            label->setText(QStringLiteral("正在计算：%1（已耗时 %2:%3）")
                               .arg(*activeName)
                               .arg(mm, 2, 10, QLatin1Char('0'))
                               .arg(ss, 2, 10, QLatin1Char('0')));
        });
        connect(stopBtn, &QPushButton::clicked, this, []() {
            EventManager::instance().sendEvent(QStringLiteral("solver.process.stop_request"));
        });
        EventManager::instance().registerHandler(
            QStringLiteral("solver.process.started"), this,
            [solverBar, label, elapsed, tickTimer, activeName](const QVariantMap& data) {
                *activeName = data.value(QStringLiteral("name"), QStringLiteral("有限元计算")).toString();
                elapsed->start();
                label->setText(QStringLiteral("正在计算：%1（已耗时 00:00）").arg(*activeName));
                solverBar->show();
                tickTimer->start();
            });
        auto hideSolverBar = [solverBar, tickTimer](const QVariantMap&) {
            tickTimer->stop();
            solverBar->hide();
        };
        EventManager::instance().registerHandler(QStringLiteral("solver.process.finished"), this, hideSolverBar);
        EventManager::instance().registerHandler(PublicConstants::kEventSolverFinished, this, hideSolverBar);
    }

    // 2. 如果你使用的是 ads::CDockManager，它会接管中央区域
    // 你需要针对 Dock 容器设置，否则背景会被覆盖
    //    if (m_dockManager) { // 假设你的 DockManager 变量名是这个
    //        m_dockManager->setStyleSheet("ads--CDockContainerWidget {
    //        background-color: white; }");
    //    }
    setWindowIcon(StyleManager::appIcon());
}

UiFrame::~UiFrame()
{
    // 你原注释“析构时存储布局”，这里顺便补上
    storeUiState();
}

void UiFrame::closeEvent(QCloseEvent* event)
{
    if (auto* solver = ServiceRegistry::instance().getService<SolverService>();
        solver && solver->isComputing())
    {
        const auto reply = QMessageBox::question(
            this, QStringLiteral("确认退出"),
            QStringLiteral("当前有求解计算正在运行，是否终止计算并退出软件？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes)
        {
            if (event)
                event->ignore();
            return;
        }
        solver->stopActiveComputation();
    }
    storeUiState();
    SARibbonMainWindow::closeEvent(event);
}

void UiFrame::showEvent(QShowEvent* event)
{
    SARibbonMainWindow::showEvent(event);
    StyleManager::applyNativeWindowIcon(this);
}

void UiFrame::changeEvent(QEvent* event)
{
    SARibbonMainWindow::changeEvent(event);
    if (event && (event->type() == QEvent::WinIdChange ||
                  event->type() == QEvent::DevicePixelRatioChange))
    {
        StyleManager::applyNativeWindowIcon(this);
    }
}

void UiFrame::initDockManager()
{
    ads::CDockManager::setConfigFlag(ads::CDockManager::DockAreaHasCloseButton, false);
    ads::CDockManager::setConfigFlag(ads::CDockManager::ActiveTabHasCloseButton, false);
    ads::CDockManager::setConfigFlag(ads::CDockManager::DockAreaHasTabsMenuButton, true);
    ads::CDockManager::setConfigFlag(ads::CDockManager::DockAreaDynamicTabsMenuButtonVisibility, true);
    ads::CDockManager::setConfigFlag(ads::CDockManager::DockAreaHasUndockButton, false);

    ads::CDockManager::setConfigFlag(ads::CDockManager::OpaqueSplitterResize, true);
    ads::CDockManager::setConfigFlag(ads::CDockManager::XmlCompressionEnabled, false);
    ads::CDockManager::setConfigFlag(ads::CDockManager::FocusHighlighting, true);
    ads::CDockManager::setAutoHideConfigFlags(ads::CDockManager::AutoHideFlags());
    ads::CDockManager::setConfigFlag(ads::CDockManager::AlwaysShowTabs, true);

    m_dockManager = new ads::CDockManager(this);

    connect(m_dockManager, &ads::CDockManager::dockAreaCreated, this,
            [this](ads::CDockAreaWidget* area)
            {
                if (!area)
                    return;
                QPointer<ads::CDockAreaWidget> safeArea(area);
                auto titleBar = area->titleBar();
                auto tabBar = titleBar ? titleBar->tabBar() : nullptr;
                if (tabBar)
                {
                    connect(tabBar, &ads::CDockAreaTabBar::tabInserted, this,
                            [this, safeArea]() { if (safeArea) this->updateAreaTabStyle(safeArea); });
                    connect(tabBar, &ads::CDockAreaTabBar::tabClosed, this,
                            [this, safeArea]() { if (safeArea) this->updateAreaTabStyle(safeArea); });
                    connect(tabBar, &ads::CDockAreaTabBar::tabOpened, this,
                            [this, safeArea]() { if (safeArea) this->updateAreaTabStyle(safeArea); });
                    connect(tabBar, &ads::CDockAreaTabBar::removingTab, this,
                            [this, safeArea]()
                            {
                                QMetaObject::invokeMethod(this,
                                                          [this, safeArea]()
                                                          {
                                                              if (safeArea)
                                                                  this->updateAreaTabStyle(safeArea);
                                                          },
                                                          Qt::QueuedConnection);
                            });
                }
                if (safeArea)
                    this->updateAreaTabStyle(safeArea);
            });

    m_dockManager->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_dockManager->setContentsMargins(0, 0, 0, 0);

    if (auto layout = m_dockManager->layout())
    {
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
    }

    QWidget* central = new QWidget(this);
    QVBoxLayout* centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    centralLayout->addWidget(m_dockManager);
    setCentralWidget(central);
    setDockWidgetStyle();

    captureDefaultDockState();
}

QAction* UiFrame::addWidget(QWidget* widget, QString name)
{
    ads::CDockWidget* dockWidget = new ads::CDockWidget(name);
    if (widget)
    {
        widget->setProperty("uiFrameDockWidget",
                            QVariant::fromValue(static_cast<QObject*>(dockWidget)));
    }

    if (name == QStringLiteral("模型管理"))
        m_modelDockWidget = dockWidget;
    else if (name == QStringLiteral("设置"))
    {
        m_settingsDockWidget = dockWidget;
        if (widget)
        {
            connect(widget, &QWidget::windowTitleChanged, dockWidget,
                    [dockWidget](const QString& title)
                    {
                        const QString clean = title.trimmed();
                        const QString dockTitle =
                            (clean.isEmpty() || clean == QStringLiteral("设置") ||
                             clean == QStringLiteral("参数"))
                                ? QStringLiteral("设置")
                                : QStringLiteral("设置 · %1").arg(clean);
                        dockWidget->setWindowTitle(dockTitle);
                        if (QAction* toggleAct = dockWidget->toggleViewAction())
                            toggleAct->setText(QStringLiteral("设置"));
                    });
        }
    }
    else if (name == QStringLiteral("可视化"))
        m_visualDockWidget = dockWidget;
    else if (name == QStringLiteral("物理量"))
        m_physicalDockWidget = dockWidget;
    else if (name == QStringLiteral("日志"))
        m_logDockWidget = dockWidget;

    // ADS 默认会为普通 QWidget 再套一层 QScrollArea。可视化这类自适应画布不需要
    // 外层滚动区，否则窗口变窄时会出现横向滚动条，并把右侧工具按钮推到视口外。
    const bool forceNoScrollArea =
        widget && widget->property("dockForceNoScrollArea").toBool();
    dockWidget->setWidget(widget, forceNoScrollArea ? ads::CDockWidget::ForceNoScrollArea
                                                    : ads::CDockWidget::AutoScrollArea);

    dockWidget->setFeature(ads::CDockWidget::DockWidgetClosable, true);
    dockWidget->setFeature(ads::CDockWidget::DockWidgetMovable, true);
    dockWidget->setFeature(ads::CDockWidget::DockWidgetFloatable, true);

    const ads::DockWidgetArea area = preferDockArea(name);
    const bool isVisualControlPanel =
        widget && widget->property("visualControlPanel").toBool();
    if(isVisualControlPanel)
        CaeSettingsLayout::prepare(widget);
    ads::CDockAreaWidget* visualControlArea =
        m_visualControlAnchorDockWidget
            ? m_visualControlAnchorDockWidget->dockAreaWidget()
            : nullptr;
    ads::CDockAreaWidget* targetArea = m_centerDockArea;
    if (isVisualControlPanel && m_visualDockWidget && m_visualDockWidget->dockAreaWidget())
    {
        targetArea = m_visualDockWidget->dockAreaWidget();
    }

    if (isVisualControlPanel && visualControlArea)
    {
        m_dockManager->addDockWidgetTabToArea(dockWidget, visualControlArea);
    }
    else if (!targetArea)
    {
        targetArea = m_dockManager->addDockWidget(area, dockWidget);
        if (area == ads::CenterDockWidgetArea)
            m_centerDockArea = targetArea;
    }
    else if (area == ads::CenterDockWidgetArea)
    {
        m_dockManager->addDockWidgetTabToArea(dockWidget, targetArea);
    }
    else
    {
        m_dockManager->addDockWidget(area, dockWidget, targetArea);
    }

    if (isVisualControlPanel)
    {
        m_visualControlDockWidgets.append(dockWidget);
        if (!m_visualControlAnchorDockWidget)
            m_visualControlAnchorDockWidget = dockWidget;
    }

    if (!m_centerDockArea && targetArea)
        m_centerDockArea = targetArea;

    captureDefaultDockState();
    updateAllContainersTabStyle();

    QAction* toggleAction = dockWidget->toggleViewAction();
    registerDockToggleAction(toggleAction, name);
    arrangeDefaultDockLayout();
    return toggleAction;
}

void UiFrame::setWidgetVisible(QWidget* widget, bool visible)
{
    if (!widget)
        return;

    QObject* dockObject = widget->property("uiFrameDockWidget").value<QObject*>();
    auto* dockWidget = qobject_cast<ads::CDockWidget*>(dockObject);
    if (!dockWidget)
        return;

    dockWidget->toggleView(visible);
    if (visible)
        dockWidget->raise();
}

bool UiFrame::isWidgetVisible(QWidget* widget) const
{
    if (!widget)
        return false;

    QObject* dockObject = widget->property("uiFrameDockWidget").value<QObject*>();
    auto* dockWidget = qobject_cast<ads::CDockWidget*>(dockObject);
    if (!dockWidget)
        return false;

    return !dockWidget->isClosed();
}

void UiFrame::showWidgetInLogArea(QWidget* widget, QString name)
{
    if (!widget || !m_dockManager)
        return;

    if (!m_logContextDockWidget)
    {
        m_logContextDockWidget = new ads::CDockWidget(name);
        m_logContextStack = new QStackedWidget(m_logContextDockWidget);
        m_logContextStack->setContentsMargins(0, 0, 0, 0);
        m_logContextDockWidget->setWidget(
            m_logContextStack, ads::CDockWidget::ForceNoScrollArea);
        m_logContextDockWidget->setFeatures(ads::CDockWidget::DockWidgetMovable);

        ads::CDockAreaWidget* outputArea =
            m_logDockWidget ? m_logDockWidget->dockAreaWidget() : nullptr;
        if (!outputArea && m_physicalDockWidget)
            outputArea = m_physicalDockWidget->dockAreaWidget();

        if (outputArea)
        {
            m_dockManager->addDockWidgetTabToArea(m_logContextDockWidget, outputArea);
        }
        else if (m_visualDockWidget && m_visualDockWidget->dockAreaWidget())
        {
            m_dockManager->addDockWidget(ads::BottomDockWidgetArea,
                                         m_logContextDockWidget,
                                         m_visualDockWidget->dockAreaWidget());
        }
        else
        {
            m_dockManager->addDockWidget(ads::BottomDockWidgetArea,
                                         m_logContextDockWidget);
        }
    }

    if (!m_logContextStack || !m_logContextDockWidget)
        return;

    if (m_logContextStack->indexOf(widget) < 0)
        m_logContextStack->addWidget(widget);
    m_logContextStack->setCurrentWidget(widget);
    m_logContextDockWidget->setWindowTitle(name);
    widget->setProperty("uiFrameDockWidget",
                        QVariant::fromValue(static_cast<QObject*>(m_logContextDockWidget.data())));

    m_logContextDockWidget->toggleView(true);
    m_logContextDockWidget->raise();
    updateAllContainersTabStyle();
}

QAction* UiFrame::addWidgetForTabwidget(QWidget* widget, QString name)
{
    ads::CDockWidget* dockWidget = new ads::CDockWidget(name);
    if (widget)
    {
        widget->setProperty("uiFrameDockWidget",
                            QVariant::fromValue(static_cast<QObject*>(dockWidget)));
    }
    dockWidget->setWidget(widget);

    dockWidget->setFeature(ads::CDockWidget::DockWidgetMovable, true);
    dockWidget->setFeature(ads::CDockWidget::DockWidgetClosable, true);
    dockWidget->setFeature(ads::CDockWidget::DockWidgetFloatable, false);
    dockWidget->toggleView(false);

    if (!m_centerDockArea)
        m_centerDockArea = m_dockManager->addDockWidget(ads::CenterDockWidgetArea, dockWidget);
    else
        m_dockManager->addDockWidgetTabToArea(dockWidget, m_centerDockArea);

    captureDefaultDockState();
    updateAllContainersTabStyle();

    QAction* toggleAction = dockWidget->toggleViewAction();
    registerDockToggleAction(toggleAction, name);
    return toggleAction;
}

void UiFrame::restoreUiState()
{
    QSettings settings("config/file.ini", QSettings::IniFormat);
    const QByteArray savedState = settings.value("stateData").toByteArray();

    if (!savedState.isEmpty())
        m_dockManager->restoreState(savedState);

    // Older layouts may not contain control panels added by newer plug-ins.
    ads::CDockAreaWidget* visualControlArea =
        m_visualControlAnchorDockWidget
            ? m_visualControlAnchorDockWidget->dockAreaWidget()
            : nullptr;
    if (!visualControlArea)
    {
        for (const auto& dockWidget : m_visualControlDockWidgets)
        {
            if (dockWidget && dockWidget->dockAreaWidget())
            {
                visualControlArea = dockWidget->dockAreaWidget();
                break;
            }
        }
    }

    for (const auto& dockWidget : m_visualControlDockWidgets)
    {
        if (!dockWidget || dockWidget->dockAreaWidget())
            continue;

        if (visualControlArea)
        {
            m_dockManager->addDockWidgetTabToArea(dockWidget, visualControlArea);
        }
        else if (m_visualDockWidget && m_visualDockWidget->dockAreaWidget())
        {
            visualControlArea = m_dockManager->addDockWidget(
                ads::RightDockWidgetArea, dockWidget, m_visualDockWidget->dockAreaWidget());
        }
        dockWidget->toggleView(false);
    }

    if (settings.contains("windowSize"))
        resize(settings.value("windowSize").toSize());

    // m_defaultDockState 保留插件首次创建窗口时的布局，用于“恢复默认布局”。
    // 用户保存的布局只负责启动恢复，不能覆盖真正的默认布局。

    setDockWidgetStyle();
    updateAllContainersTabStyle();
    show();
}

void UiFrame::storeUiState()
{
    if (!m_dockManager)
        return;

    QDir dir;
    if (!dir.exists("config"))
        dir.mkpath("config");

    const QByteArray state = m_dockManager->saveState();

    QSettings settings("config/file.ini", QSettings::IniFormat);
    settings.setValue("stateData", QVariant(state));
    settings.setValue("windowSize", size());

    // 如果你在用 perspectives，这行保留
    m_dockManager->savePerspectives(settings);
}

void UiFrame::setDockWidgetStyle()
{
    if (!m_dockManager)
        return;

    const ThemeColors c = currentThemeColors();
    QString qss = QString::fromUtf8(R"(
        ads--CDockManager,
        ads--CDockContainerWidget {
            background: @manager@;
        }

        ads--CDockContainerWidget {
            padding: 3px;
        }

        ads--CDockAreaWidget {
            background: @surface@;
            border: 1px solid @border@;
            border-radius: 4px;
        }

        ads--CDockAreaWidget[focused="true"] {
            border-color: @dockFocusBorder@;
        }

        QSplitter::handle {
            width: 3px;
            height: 3px;
            background: transparent;
        }

        QSplitter::handle:hover {
            background: @splitterHover@;
        }

        QScrollArea#dockWidgetScrollArea {
            padding: 0px;
            border: none;
        }

        ads--CDockAreaWidget #tabsMenuButton::menu-indicator {
            image: none;
        }

        #dockAreaAutoHideButton {
            qproperty-icon: url(:/resources/images/vs-pin-button.svg),
                url(:/resources/images/vs-pin-button-disabled.svg) disabled;
            qproperty-iconSize: 13px;
        }

        ads--CAutoHideDockContainer #dockAreaAutoHideButton {
            qproperty-icon: url(:/resources/images/vs-pin-button-pinned-focused.svg);
            qproperty-iconSize: 13px;
        }

        ads--CAutoHideSideBar {
            background: @surfaceAlt@;
            border: none;
            qproperty-spacing: 8;
        }

        ads--CAutoHideTab {
            color: @text@;
            background: transparent;
            border: none;
            border-radius: 2px;
            padding: 4px;
            qproperty-iconSize: 14px 14px;
        }

        ads--CAutoHideTab:hover,
        ads--CAutoHideTab[activeTab="true"] {
            color: @accent@;
            background: @hover@;
        }

        ads--CAutoHideDockContainer {
            background: @surface@;
            border: 1px solid @borderStrong@;
        }
    )");

    if (c.id == QStringLiteral("dark"))
    {
        qss += QString::fromUtf8(R"(
            #dockAreaAutoHideButton {
                qproperty-icon: url(:/resources/images/dock-pin-light.svg);
            }
            ads--CAutoHideDockContainer #dockAreaAutoHideButton {
                qproperty-icon: url(:/resources/images/dock-pin-pinned-light.svg);
            }
        )");
    }


    qss.replace(QStringLiteral("@dockFocusBorder@"), dockFocusBorder(c));
    m_dockManager->setStyleSheet(themedStyle(qss, c));
}


void UiFrame::updateAreaTabStyle(ads::CDockAreaWidget* area)
{
    if (!area)
        return;

    auto* titleBar = area->titleBar();
    if (!titleBar)
        return;

    const ThemeColors c = currentThemeColors();
    const bool isSingle = area->openDockWidgetsCount() <= 1;

    QString titleStyle = QString::fromUtf8(R"(
        ads--CDockAreaTitleBar {
            background: @surfaceAlt@;
            border: none;
            border-bottom: 1px solid @border@;
            border-top-left-radius: 3px;
            border-top-right-radius: 3px;
            min-height: 30px;
            max-height: 30px;
        }

        ads--CDockAreaTitleBar ads--CTitleBarButton {
            background: transparent;
            border: 1px solid transparent;
            border-radius: 3px;
            min-width: 22px;
            min-height: 22px;
            max-width: 22px;
            max-height: 22px;
            margin: 4px 2px;
            padding: 3px;
        }

        ads--CDockAreaTitleBar ads--CTitleBarButton:hover {
            background: @hover@;
            border-color: @border@;
        }

        ads--CDockAreaTitleBar ads--CTitleBarButton:pressed {
            background: @pressed@;
            border-color: @borderStrong@;
        }

        ads--CDockAreaTitleBar #dockAreaCloseButton {
            qproperty-icon: url(:/resources/images/close-button.svg);
            qproperty-iconSize: 12px;
        }

        ads--CDockAreaTitleBar #dockAreaCloseButton:hover {
            background: #c84a4a;
            qproperty-icon: url(:/resources/images/close-button-focused.svg);
        }

        ads--CDockAreaTitleBar #dockAreaAutoHideButton {
            qproperty-icon: url(:/resources/images/vs-pin-button.svg);
            qproperty-iconSize: 12px;
        }

        ads--CAutoHideDockContainer ads--CDockAreaTitleBar #dockAreaAutoHideButton {
            qproperty-icon: url(:/resources/images/vs-pin-button-pinned-focused.svg);
            qproperty-iconSize: 12px;
        }

        ads--CDockAreaTitleBar #tabsMenuButton {
            qproperty-icon: url(:/resources/images/tabs-menu-button.svg);
            qproperty-iconSize: 12px;
        }

        ads--CDockAreaTitleBar #tabsMenuButton::menu-indicator {
            image: none;
        }

        ads--CDockAreaTitleBar #dockAreaUndockButton {
            qproperty-icon: url(:/resources/images/detach-button.svg);
            qproperty-iconSize: 12px;
        }
    )");

    if (c.id == QStringLiteral("dark"))
    {
        titleStyle += QString::fromUtf8(R"(
            ads--CDockAreaTitleBar #dockAreaCloseButton {
                qproperty-icon: url(:/resources/images/dock-close-light.svg);
            }
            ads--CDockAreaTitleBar #dockAreaAutoHideButton {
                qproperty-icon: url(:/resources/images/dock-pin-light.svg);
            }
            ads--CAutoHideDockContainer ads--CDockAreaTitleBar #dockAreaAutoHideButton {
                qproperty-icon: url(:/resources/images/dock-pin-pinned-light.svg);
            }
            ads--CDockAreaTitleBar #tabsMenuButton {
                qproperty-icon: url(:/resources/images/dock-menu-light.svg);
            }
            ads--CDockAreaTitleBar #dockAreaUndockButton {
                qproperty-icon: url(:/resources/images/dock-detach-light.svg);
            }
        )");
    }

    if (c.id == QStringLiteral("blue"))
    {
        titleStyle += QString::fromUtf8(R"(
            ads--CDockAreaTitleBar {
                background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                            stop:0 #dfecfa, stop:1 #cde0f5);
                border-bottom: 1px solid #8eb4da;
            }
        )");
    }

    titleBar->setStyleSheet(themedStyle(titleStyle, c));
    if (auto* tabsMenuBtn = titleBar->findChild<QAbstractButton*>(QStringLiteral("tabsMenuButton")))
    {
        tabsMenuBtn->setVisible(!isSingle);
    }

    auto* tabBar = titleBar->tabBar();
    if (!tabBar)
        return;

    tabBar->setStyleSheet(QStringLiteral("background: transparent; border: none;"));

    QString singleTabStyle = themedStyle(QString::fromUtf8(R"(
        ads--CDockWidgetTab,
        ads--CDockWidgetTab:hover,
        ads--CDockWidgetTab[activeTab="true"],
        ads--CDockWidgetTab[focused="true"] {
            color: @text@;
            background: transparent;
            border: none;
            min-height: 29px;
            max-height: 29px;
            margin: 0px;
            padding: 0px 10px;
        }

        ads--CDockWidgetTab QLabel#dockWidgetTabLabel,
        ads--CDockWidgetTab:hover QLabel#dockWidgetTabLabel,
        ads--CDockWidgetTab[activeTab="true"] QLabel#dockWidgetTabLabel,
        ads--CDockWidgetTab[focused="true"] QLabel#dockWidgetTabLabel {
            color: @text@;
            background: transparent;
            font-family: "Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI", "微软雅黑", sans-serif;
            font-size: 10pt;
            font-weight: 600;
        }
    )"), c);

    // 多标签停靠区采用克制的“文字 + 齐底 2px 强调线”样式，干练无台阶。
    QString multiTabStyle = themedStyle(QString::fromUtf8(R"(
        ads--CDockWidgetTab {
            color: @secondaryText@;
            background: transparent;
            border: none;
            border-bottom: 2px solid transparent;
            border-radius: 0px;
            min-height: 29px;
            max-height: 29px;
            margin: 0px;
            padding: 0px 13px;
        }

        ads--CDockWidgetTab:hover {
            color: @accent@;
            background: @hover@;
            border-bottom-color: transparent;
        }

        ads--CDockWidgetTab[focused="true"] {
            background: transparent;
        }

        ads--CDockWidgetTab[activeTab="true"] {
            color: @accent@;
            background: transparent;
            border-bottom: 2px solid @accent@;
        }

        ads--CDockWidgetTab QLabel#dockWidgetTabLabel {
            color: @secondaryText@;
            background: transparent;
            font-family: "Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI", "微软雅黑", sans-serif;
            font-size: 10pt;
            font-weight: 400;
        }

        ads--CDockWidgetTab:hover QLabel#dockWidgetTabLabel {
            color: @accent@;
        }

        ads--CDockWidgetTab[activeTab="true"] QLabel#dockWidgetTabLabel {
            color: @accent@;
            font-weight: 600;
        }
    )"), c);

    for (int i = 0; i < tabBar->count(); ++i)
    {
        auto* tab = tabBar->tab(i);
        if (tab)
            tab->setStyleSheet(isSingle ? singleTabStyle : multiTabStyle);
    }
}


void UiFrame::updateAllContainersTabStyle()
{
    if (!m_dockManager)
        return;
    for (auto area : m_dockManager->findChildren<ads::CDockAreaWidget*>())
    {
        updateAreaTabStyle(area);
    }
}

void UiFrame::applyThemeToUi()
{
    const ThemeColors c = currentThemeColors();

    if (m_ribbon)
    {
        m_ribbon->setTabBarBaseLineColor(QColor(c.border));
        m_ribbon->setStyleSheet(themedStyle(QString::fromUtf8(R"(
            SARibbonBar#geoCaeRibbonBar {
                background: @surfaceAlt@;
                border: none;
                border-bottom: 1px solid @border@;
            }

            SARibbonBar#geoCaeRibbonBar QLabel {
                color: @text@;
            }

            SARibbonBar#geoCaeRibbonBar QStackedWidget {
                background: @surface@;
                border: none;
                margin: 0px;
                padding: 0px;
            }

            SARibbonBar#geoCaeRibbonBar QStackedWidget > QWidget,
            SARibbonBar#geoCaeRibbonBar SARibbonCategory {
                background: @surface@;
                border: none;
                margin: 0px;
                padding: 0px;
            }

            SARibbonBar#geoCaeRibbonBar SARibbonPannel {
                background: @surface@;
                border: none;
                border-radius: 0px;
            }

            SARibbonBar#geoCaeRibbonBar SARibbonPannel > QWidget {
                background: transparent;
                border: none;
                border-radius: 0px;
            }

            SARibbonBar#geoCaeRibbonBar SARibbonSeparatorWidget {
                background: @border@;
                border: none;
                min-width: 1px;
                max-width: 1px;
                margin: 10px 3px;
            }

            SARibbonBar#geoCaeRibbonBar SARibbonCategoryScrollButton,
            SARibbonBar#geoCaeRibbonBar SARibbonButtonGroupWidget {
                color: @text@;
                background: @surface@;
                border: none;
            }

            SARibbonBar#geoCaeRibbonBar QToolButton {
                color: @text@;
                background: transparent;
                border: 1px solid transparent;
                border-radius: 4px;
                padding: 4px 10px;
                margin: 2px 3px;
                font-size: 9.5pt;
                font-weight: 400;
            }

            SARibbonBar#geoCaeRibbonBar QToolButton:hover {
                color: @accent@;
                background: @hover@;
                border-color: @border@;
            }

            SARibbonBar#geoCaeRibbonBar QToolButton:pressed,
            SARibbonBar#geoCaeRibbonBar QToolButton:checked {
                color: @accent@;
                background: @pressed@;
                border-color: @borderStrong@;
            }

            SARibbonBar#geoCaeRibbonBar QToolButton:disabled {
                color: @secondaryText@;
                background: transparent;
                border-color: transparent;
            }

            SARibbonBar#geoCaeRibbonBar QToolButton::menu-button {
                width: 13px;
                background: transparent;
                border: none;
                border-left: 1px solid transparent;
            }

            SARibbonBar#geoCaeRibbonBar QToolButton:hover::menu-button {
                border-left-color: @border@;
            }
        )"), c));

        if (auto* categoryTabBar = m_ribbon->findChild<QTabBar*>())
        {
            categoryTabBar->setDocumentMode(true);
            categoryTabBar->setExpanding(false);
            categoryTabBar->setDrawBase(false);
            categoryTabBar->setStyleSheet(themedStyle(QString::fromUtf8(R"(
                QTabBar {
                    background: transparent;
                    border: none;
                    margin-top: 2px;
                }

                QTabBar::tab {
                    color: @secondaryText@;
                    background: transparent;
                    border: 1px solid transparent;
                    border-bottom: none;
                    border-top-left-radius: 4px;
                    border-top-right-radius: 4px;
                    min-width: 0px;
                    min-height: 28px;
                    padding: 0px 13px;
                    margin: 0px 1px;
                    font-size: 10pt;
                    font-weight: 400;
                }

                QTabBar::tab:hover:!selected {
                    color: @text@;
                    background: @hover@;
                }

                QTabBar::tab:selected {
                    color: @accent@;
                    background: @surface@;
                    border-left: 1px solid @border@;
                    border-top: 2px solid @accent@;
                    border-right: 1px solid @border@;
                    border-bottom: none;
                    margin-bottom: 0px;
                    font-weight: 600;
                }
            )"), c));

            if (c.id == QStringLiteral("blue"))
            {
                m_ribbon->setStyleSheet(m_ribbon->styleSheet() + QStringLiteral(
                    "SARibbonBar#geoCaeRibbonBar { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, "
                    "stop:0 #d4e6f8, stop:1 #c0d8f2); border-bottom: 1px solid #86add6; }"
                    "SARibbonBar#geoCaeRibbonBar QStackedWidget, "
                    "SARibbonBar#geoCaeRibbonBar QStackedWidget > QWidget, "
                    "SARibbonBar#geoCaeRibbonBar SARibbonCategory, "
                    "SARibbonBar#geoCaeRibbonBar SARibbonPannel { "
                    "background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #eef6fe, stop:1 #d9e9fa); }"
                    "SARibbonBar#geoCaeRibbonBar SARibbonSeparatorWidget { background: #a4c3e2; }"));
                categoryTabBar->setStyleSheet(categoryTabBar->styleSheet() + QStringLiteral(
                    "QTabBar::tab { color: #244a75; background: transparent; }"
                    "QTabBar::tab:hover:!selected { color: #0e3a6e; background: #d6e7f9; }"
                    "QTabBar::tab:selected { color: #0e3d75; background: #eef6fe; "
                    "border-left: 1px solid #86add6; border-top: 2px solid #1e6bc0; border-right: 1px solid #86add6; }"));
            }

            // 隐藏每个 Ribbon 页签最后一个分组右侧多余的悬空竖线（用样式置透明，避免布局重排时被 SARibbonCategoryLayout 重新 show()）
            for (SARibbonCategory* cat : m_ribbon->categoryPages())
            {
                if (!cat)
                    continue;
                const auto seps = cat->findChildren<SARibbonSeparatorWidget*>(
                    QString(), Qt::FindDirectChildrenOnly);
                if (!seps.isEmpty() && seps.size() == cat->pannelList().size())
                    seps.last()->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
            }
        }

        if (QAbstractButton* button = m_ribbon->applicationButton())
        {
            button->setStyleSheet(themedStyle(QString::fromUtf8(R"(
                QAbstractButton#geoCaeFileButton {
                    color: #ffffff;
                    background: @file@;
                    border: none;
                    border-radius: 3px;
                    padding: 0px 15px;
                    margin: 3px 6px 2px 6px;
                    font-size: 10pt;
                    font-weight: 600;
                }

                QAbstractButton#geoCaeFileButton:hover {
                    color: #ffffff;
                    background: @fileHover@;
                }

                QAbstractButton#geoCaeFileButton:pressed,
                QAbstractButton#geoCaeFileButton:checked {
                    color: #ffffff;
                    background: @filePressed@;
                }
            )"), c));
        }

    }

    QString menuStyle = themedStyle(QString::fromUtf8(R"(
        QMenu {
            color: @text@;
            background: @surface@;
            border: 1px solid @border@;
            border-radius: 5px;
            padding: 5px;
        }

        QMenu::icon {
            padding-left: 8px;
        }

        QMenu::item {
            min-height: 22px;
            padding: 5px 20px 5px 26px;
            background: transparent;
            border: none;
            border-left: 3px solid transparent;
            border-radius: 3px;
        }

        QMenu::item:selected {
            color: @text@;
            background: @hover@;
            border-left-color: @accent@;
        }

        QMenu::item:disabled {
            color: @secondaryText@;
        }

        QMenu::separator {
            height: 1px;
            margin: 5px 8px;
            background: @border@;
        }

        QMenu::right-arrow {
            image: url(:/resources/style/@menuArrow@);
            width: 11px;
            height: 11px;
            right: 6px;
        }
    )"), c);
    menuStyle.replace(QStringLiteral("@menuArrow@"),
                      c.id == QStringLiteral("dark")
                          ? QStringLiteral("chevron_right_light.svg")
                          : QStringLiteral("chevron_right.svg"));
    for (QMenu* menu : findChildren<QMenu*>())
    {
        if (!menu)
            continue;
        menu->setStyleSheet(menuStyle);
        menu->style()->unpolish(menu);
        menu->style()->polish(menu);
    }
    if (m_applicationMenu)
        m_applicationMenu->setStyleSheet(menuStyle);

    setDockWidgetStyle();
    updateAllContainersTabStyle();
    updateThemedActionIcons();
    updateThemeActionChecks();
    update();
}

void UiFrame::switchTheme(const QString& themeName)
{
    auto* app = qobject_cast<QApplication*>(QApplication::instance());
    if (!app)
        return;

    const QString normalized = StyleManager::normalizeThemeName(themeName);
    if (!StyleManager::applyTheme(*app, normalized))
        return;

    const QString settingsPath =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config/file.ini"));
    QSettings settings(settingsPath, QSettings::IniFormat);
    settings.setValue(QStringLiteral("General/uiTheme"), normalized);
    settings.sync();

    applyThemeToUi();

    QVariantMap data;
    data.insert(QStringLiteral("theme"), normalized);
    EventManager::instance().sendEvent(PublicConstants::kEventUiThemeChanged, data,
                                       EventManager::Dispatch::Direct);
}

void UiFrame::updateThemeActionChecks()
{
    const QString theme = StyleManager::currentThemeName();
    if (m_themeLightAction)
        m_themeLightAction->setChecked(theme == QStringLiteral("light"));
    if (m_themeBlueAction)
        m_themeBlueAction->setChecked(theme == QStringLiteral("blue"));
    if (m_themeDarkAction)
        m_themeDarkAction->setChecked(theme == QStringLiteral("dark"));
}

void UiFrame::updateThemedActionIcons()
{
    ThemedIcon::clearCache();
    const QList<QAction*> actions = findChildren<QAction*>();
    for (QAction* action : actions)
    {
        if (!action)
            continue;
        const QString path = action->property("themeIconPath").toString();
        if (!path.isEmpty())
            action->setIcon(themedIcon(path));
    }
    for (QWidget* w : QApplication::allWidgets())
    {
        if (w && w->isVisible())
            w->update();
    }
}

void UiFrame::registerDockToggleAction(QAction* action, const QString& name)
{
    if (!action)
        return;

    for (const QPointer<QAction>& existing : m_dockToggleActions)
    {
        if (existing == action)
            return;
    }

    action->setText(name);
    action->setToolTip(tr("显示或隐藏%1窗口").arg(name));
    applyActionIcon(action, dockActionIconPath(name));
    m_dockToggleActions.append(action);

    addDockActionToWindowPanel(action, name);
}

void UiFrame::addDockActionToWindowPanel(QAction* toggleAction, const QString& name)
{
    if (!m_windowPanel || !toggleAction)
        return;

    // DockWidget 的原始 toggleViewAction 是可勾选 QAction。直接放进 Ribbon 后，
    // 窗口处于显示状态时按钮会长期绘制 checked 背景，看起来像一排色块。
    // Ribbon 使用无勾选状态的展示 Action，点击时再转发给真正的窗口开关。
    auto* viewAction = makeAction(this, dockActionIconPath(name), name);
    viewAction->setToolTip(tr("显示或隐藏%1窗口").arg(name));
    viewAction->setCheckable(false);
    viewAction->setEnabled(toggleAction->isEnabled());
    viewAction->setProperty("dockToggleFacade", true);

    connect(viewAction, &QAction::triggered, this,
            [toggleAction]()
            {
                if (toggleAction)
                    toggleAction->trigger();
            });

    connect(toggleAction, &QAction::changed, viewAction,
            [viewAction, toggleAction]()
            {
                if (viewAction && toggleAction)
                    viewAction->setEnabled(toggleAction->isEnabled());
            });

    addActionToPanel(m_windowPanel, viewAction, 3);
}

void UiFrame::showAllDockWidgets()
{
    for (const QPointer<QAction>& action : m_dockToggleActions)
    {
        if (action && !action->isChecked())
            action->trigger();
    }
    updateAllContainersTabStyle();
}

void UiFrame::resetDockLayout()
{
    if (!m_dockManager)
        return;

    bool restored = false;
    if (!m_defaultDockState.isEmpty())
        restored = m_dockManager->restoreState(m_defaultDockState);

    if (!restored)
        showAllDockWidgets();

    setDockWidgetStyle();
    updateAllContainersTabStyle();
}

void UiFrame::showAboutDialog()
{
    QString versionLine;
    const QString version = QCoreApplication::applicationVersion().trimmed();
    if (!version.isEmpty())
        versionLine = tr("<p>版本：%1</p>").arg(version.toHtmlEscaped());

    const QString text =
        tr("<h3>POWERCHINA-GEOCAE</h3>"
           "<p>电建岩土工程仿真平台</p>"
           "%1"
           "<p>用于岩土工程的几何、网格、材料、约束荷载、计算分析与结果处理。</p>")
            .arg(versionLine);

    QMessageBox::about(this, tr("关于 POWERCHINA-GEOCAE"), text);
}

ads::DockWidgetArea UiFrame::preferDockArea(const QString& name) const
{
    const QString lower = name.toLower();

    if (lower.contains(QString("模型")) || lower.contains("model") ||
        lower.contains(QString("工程")) || lower.contains("tree"))
        return ads::LeftDockWidgetArea;

    if (lower.contains(QString("日志")) || lower.contains("log") ||
        lower.contains(QString("输出")) || lower.contains(QString("进度")) ||
        lower.contains("console") || lower.contains("message"))
        return ads::BottomDockWidgetArea;

    if (lower.contains(QString("图形")) || lower.contains(QString("视图")) ||
        lower.contains("render") || lower.contains("viewer"))
        return ads::CenterDockWidgetArea;

    if (lower.contains(QString("属性")) || lower.contains(QString("设置")) ||
        lower.contains("property") || lower.contains("panel"))
        return ads::RightDockWidgetArea;

    return ads::RightDockWidgetArea;
}

void UiFrame::captureDefaultDockState()
{
    if (!m_dockManager)
        return;
    m_defaultDockState = m_dockManager->saveState();
}

void UiFrame::arrangeDefaultDockLayout()
{
    if (m_defaultLayoutArranged || !m_dockManager || !m_modelDockWidget ||
        !m_settingsDockWidget || !m_visualDockWidget || !m_physicalDockWidget ||
        !m_logDockWidget)
        return;

    // 固定默认结构：模型管理在左、设置在中、可视化在右上，
    // 物理量与日志作为右下方同一停靠区的标签页。
    ads::CDockAreaWidget* modelArea =
        m_dockManager->addDockWidget(ads::LeftDockWidgetArea, m_modelDockWidget);
    ads::CDockAreaWidget* settingsArea =
        m_dockManager->addDockWidget(ads::RightDockWidgetArea, m_settingsDockWidget, modelArea);
    ads::CDockAreaWidget* visualArea =
        m_dockManager->addDockWidget(ads::RightDockWidgetArea, m_visualDockWidget, settingsArea);
    ads::CDockAreaWidget* outputArea =
        m_dockManager->addDockWidget(ads::BottomDockWidgetArea, m_physicalDockWidget, visualArea);
    m_dockManager->addDockWidgetTabToArea(m_logDockWidget, outputArea);

    // Initial proportions follow the current font; users remain free to resize.
    const QFontMetrics metrics(font());
    const int modelWidth=metrics.horizontalAdvance(QStringLiteral("地质模型 / 分析工况示例"))+4*metrics.height();
    const int settingsWidth=metrics.horizontalAdvance(QStringLiteral("参考参数 / 单位 -000000.000000"))+4*metrics.height();
    m_dockManager->setSplitterSizes(modelArea, {modelWidth,settingsWidth,3*settingsWidth});
    const int outputHeight=6*metrics.lineSpacing();
    m_dockManager->setSplitterSizes(outputArea, {4*outputHeight,outputHeight});

    m_centerDockArea = settingsArea;
    m_defaultLayoutArranged = true;
    captureDefaultDockState();
    setDockWidgetStyle();
    updateAllContainersTabStyle();
}

void UiFrame::initSARibbon()
{
    setWindowTitle(QStringLiteral("POWERCHINA-GEOCAE"));

    auto* ribbon = new RibbonTabGapBar(this);
    setRibbonBar(ribbon);
    m_ribbon = ribbonBar();
    m_ribbon->setObjectName(QStringLiteral("geoCaeRibbonBar"));
    m_ribbon->setRibbonStyle(SARibbonBar::RibbonStyleCompactTwoRow);
    setRibbonTheme(SARibbonTheme::RibbonThemeOffice2013);

    buildRibbonAppButton();
    buildRibbonTabs();
    applyThemeToUi();
}


void UiFrame::buildRibbonAppButton()
{
    QAbstractButton* btn = m_ribbon->applicationButton();
    btn->setObjectName(QStringLiteral("geoCaeFileButton"));
    btn->setText(QStringLiteral("文件"));
    btn->setMinimumWidth(64);
    m_applicationMenu = new SARibbonMenu(this);
    auto* appBtn = qobject_cast<SARibbonApplicationButton*>(btn);
    appBtn->setMenu(m_applicationMenu);

    auto* actNew = makeAction(this, ":/resources/menu/minimal/app-new.svg", "新建工程");
    auto* actOpen = makeAction(this, ":/resources/menu/minimal/app-open.svg", "打开工程");
    auto* actSave = makeAction(this, ":/resources/menu/minimal/app-save.svg", "保存工程");
    auto* actExit = makeAction(this, ":/resources/menu/minimal/app-exit.svg", "退出");

    actNew->setShortcut(QKeySequence::New);
    actOpen->setShortcut(QKeySequence::Open);
    actSave->setShortcut(QKeySequence::Save);
    actNew->setShortcutContext(Qt::WindowShortcut);
    actOpen->setShortcutContext(Qt::WindowShortcut);
    actSave->setShortcutContext(Qt::WindowShortcut);
    addAction(actNew);
    addAction(actOpen);
    addAction(actSave);

    m_applicationMenu->addAction(actNew);
    m_applicationMenu->addAction(actOpen);
    m_applicationMenu->addAction(actSave);
    m_applicationMenu->addSeparator();
    m_applicationMenu->addAction(actExit);

    auto isTextInputFocused = []() -> bool {
        QWidget* fw = QApplication::focusWidget();
        return fw && (qobject_cast<QLineEdit*>(fw) || qobject_cast<QTextEdit*>(fw) ||
                      qobject_cast<QPlainTextEdit*>(fw) || qobject_cast<QAbstractSpinBox*>(fw));
    };

    auto* scUndo = new QShortcut(QKeySequence::Undo, this);
    scUndo->setContext(Qt::WindowShortcut);
    connect(scUndo, &QShortcut::activated, this, [isTextInputFocused]() {
        if (!isTextInputFocused())
            EventManager::instance().sendEvent(PublicConstants::kActionGeomUndo);
    });

    auto* scRedo = new QShortcut(QKeySequence::Redo, this);
    scRedo->setContext(Qt::WindowShortcut);
    connect(scRedo, &QShortcut::activated, this, [isTextInputFocused]() {
        if (!isTextInputFocused())
            EventManager::instance().sendEvent(PublicConstants::kActionGeomRedo);
    });

    auto* scFit = new QShortcut(QKeySequence(Qt::Key_Space), this);
    scFit->setContext(Qt::WindowShortcut);
    connect(scFit, &QShortcut::activated, this, [isTextInputFocused]() {
        QWidget* fw = QApplication::focusWidget();
        if (isTextInputFocused() || (fw && qobject_cast<QAbstractButton*>(fw)))
            return;
        if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
            visual->resetCamera(true);
    });

    auto* scEsc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    scEsc->setContext(Qt::WindowShortcut);
    connect(scEsc, &QShortcut::activated, this, [isTextInputFocused]() {
        if (isTextInputFocused())
            return;
        if (PickManager::instance().hasActivePolygon())
            PickManager::instance().cancelActivePolygon();
    });

    bindEvent(this, actNew, PublicConstants::kActionNewProject);
    bindEvent(this, actOpen, PublicConstants::kActionOpenProject);
    bindEvent(this, actSave, PublicConstants::kActionSaveProject);

    connect(actExit, &QAction::triggered, this,
            [this]()
            {
                EventManager::instance().sendEvent(PublicConstants::kEventQuitApp);
                close();
            });
}


void UiFrame::buildRibbonTabs()
{

    // =========================
    // 几何
    // =========================
    {
        auto* cate = m_ribbon->addCategoryPage("几何");
        cate->setObjectName("geomObj");

               // ---------- 文件 ----------
        {
            auto* panel = cate->addPannel("文件");

            auto* actImport = makeAction(this, ":/resources/menu/minimal/import.svg", "&导入");
            auto* actExport = makeAction(this, ":/resources/menu/minimal/export.svg", "&导出");

            addActionToPanel(panel, actImport, 3);
            addActionToPanel(panel, actExport, 3);

            bindEvent(this, actImport, PublicConstants::kActionPreprocessImportGeometry);
            bindEvent(this, actExport, PublicConstants::kActionPreprocessExportGeometry);
        }

        // ---------- 创建 ----------
        {
            auto* panel = cate->addPannel("创建");

                   // =========================
                   // 1) 三维实体
                   // =========================
            auto* actSolidMain =
                makeAction(this, ":/resources/menu/minimal/cuboid.svg", "实体");
            actSolidMain->setToolTip("创建长方体、圆柱体、球体、圆锥体或圆环");

            auto* solidMenu = new SARibbonMenu(this);

            auto* actBox =
                makeAction(this, ":/resources/menu/minimal/cuboid.svg", "&长方体");
            auto* actCylinder =
                makeAction(this, ":/resources/menu/minimal/cylinder.svg", "&圆柱体");
            auto* actSphere =
                makeAction(this, ":/resources/menu/minimal/sphere.svg", "&球体");
            auto* actCone =
                makeAction(this, ":/resources/menu/minimal/cone.svg", "&圆锥体");
            auto* actTorus =
                makeAction(this, ":/resources/menu/minimal/torus.svg", "&圆环");

            solidMenu->addAction(actBox);
            solidMenu->addAction(actCylinder);
            solidMenu->addAction(actSphere);
            solidMenu->addAction(actCone);
            solidMenu->addAction(actTorus);

            actSolidMain->setMenu(solidMenu);
            addActionToPanel(panel, actSolidMain, 3);

            bindEvent(this, actBox, PublicConstants::kActionPreprocessBox);
            bindEvent(this, actCylinder, PublicConstants::kActionPreprocessCylinder);
            bindEvent(this, actSphere, PublicConstants::kActionPreprocessSphere);
            bindEvent(this, actCone, PublicConstants::kActionPreprocessCone);
            bindEvent(this, actTorus, PublicConstants::kActionPreprocessTorus);

                   // =========================
                   // 2) 二维轮廓
                   // =========================
            auto* actProfileMain =
                makeAction(this, ":/resources/menu/geometry/sketch.svg", "草图");
            actProfileMain->setToolTip("创建二维草图、矩形、圆、椭圆或多边形");

            auto* profileMenu = new SARibbonMenu(this);

            auto* actSketch =
                makeAction(this, ":/resources/menu/geometry/sketch.svg", "&二维草图");
            auto* actProfileRect =
                makeAction(this, ":/resources/menu/minimal/rectangle.svg", "&矩形");
            auto* actProfileCircle =
                makeAction(this, ":/resources/menu/minimal/circle.svg", "&圆");
            auto* actProfileRing =
                makeAction(this, ":/resources/menu/minimal/ring.svg", "&椭圆");
            auto* actProfilePolygon =
                makeAction(this, ":/resources/menu/minimal/polygon.svg", "&多边形");

            profileMenu->addAction(actSketch);
            auto* actTerrain = makeAction(this, ":/resources/menu/geometry/terrain.svg", "等高线地形");
            actTerrain->setToolTip("导入带高程的等高线，构建三维地形面");
            profileMenu->addAction(actTerrain);
            bindEvent(this, actTerrain, PublicConstants::kActionGeomTerrainSurface);
            profileMenu->addSeparator();
            profileMenu->addAction(actProfileRect);
            profileMenu->addAction(actProfileCircle);
            profileMenu->addAction(actProfileRing);
            profileMenu->addAction(actProfilePolygon);

            actProfileMain->setMenu(profileMenu);
            addActionToPanel(panel, actProfileMain, 3);

            bindEvent(this, actSketch, PublicConstants::kActionGeomSketch2D);
            bindEvent(this, actProfileRect, PublicConstants::kActionGeomCreatePlanarRect);
            bindEvent(this, actProfileCircle, PublicConstants::kActionGeomCreatePlanarCircle);
            bindEvent(this, actProfileRing, PublicConstants::kActionGeomCreateEllipse);
            bindEvent(this, actProfilePolygon, PublicConstants::kActionGeomCreatePlanarPolygon);

            auto* actTemplateMain =
                makeAction(this, ":/resources/menu/geometry/template.svg", "模板");
            actTemplateMain->setToolTip("创建重力坝、土石坝、边坡或洞室模板");
            auto* templateMenu = new SARibbonMenu(this);

            auto* actGravityDam =
                makeAction(this, ":/resources/menu/minimal/analysis-dam.svg", "&重力坝");
            auto* actEarthRockfillDam =
                makeAction(this, ":/resources/menu/geometry/dam-earth.svg", "&土石坝");
            auto* actSlopeTemplate =
                makeAction(this, ":/resources/menu/minimal/analysis-slope.svg", "&边坡");
            auto* actCavernTemplate =
                makeAction(this, ":/resources/menu/minimal/analysis-cave.svg", "&洞室");

            templateMenu->addAction(actGravityDam);
            templateMenu->addAction(actEarthRockfillDam);
            templateMenu->addAction(actSlopeTemplate);
            templateMenu->addAction(actCavernTemplate);
            actTemplateMain->setMenu(templateMenu);
            addActionToPanel(panel, actTemplateMain, 3);

            bindEvent(this, actGravityDam, PublicConstants::kActionPreprocessGravityDam);
            bindEvent(this, actEarthRockfillDam, PublicConstants::kActionPreprocessEarthRockfillDam);
            bindEvent(this, actSlopeTemplate, PublicConstants::kActionPreprocessSlopeTemplate);
            bindEvent(this, actCavernTemplate, PublicConstants::kActionPreprocessCavernTemplate);
        }


        // ---------- 参数化特征 ----------
        {
            auto* panel = cate->addPannel("特征");
            auto* actBuildMain = makeAction(this, ":/resources/menu/geometry/extrude.svg", "成形");
            actBuildMain->setToolTip("拉伸、旋转、扫掠、放样及拉伸切除");
            auto* buildMenu = new SARibbonMenu(this);
            auto* actExtrude = makeAction(this, ":/resources/menu/geometry/extrude.svg", "&拉伸");
            auto* actRevolve = makeAction(this, ":/resources/menu/geometry/revolve.svg", "&旋转生成");
            auto* actSweep = makeAction(this, ":/resources/menu/geometry/sweep.svg", "&扫掠");
            auto* actLoft = makeAction(this, ":/resources/menu/geometry/loft.svg", "&放样");
            auto* actCutExtrude = makeAction(this, ":/resources/menu/geometry/cut-extrude.svg", "&拉伸切除");
            buildMenu->addAction(actExtrude);
            buildMenu->addAction(actRevolve);
            buildMenu->addAction(actSweep);
            buildMenu->addAction(actLoft);
            buildMenu->addAction(actCutExtrude);
            actBuildMain->setMenu(buildMenu);
            addActionToPanel(panel, actBuildMain, 3);

            auto* actModifyMain = makeAction(this, ":/resources/menu/geometry/fillet.svg", "修饰");
            actModifyMain->setToolTip("圆角、倒角、分割及缝合");
            auto* modifyMenu = new SARibbonMenu(this);
            auto* actFillet = makeAction(this, ":/resources/menu/geometry/fillet.svg", "&圆角");
            auto* actChamfer = makeAction(this, ":/resources/menu/geometry/chamfer.svg", "&倒角");
            auto* actSplit = makeAction(this, ":/resources/menu/geometry/split.svg", "&分割");
            auto* actSew = makeAction(this, ":/resources/menu/geometry/sew.svg", "&缝合");
            modifyMenu->addAction(actFillet);
            modifyMenu->addAction(actChamfer);
            modifyMenu->addAction(actSplit);
            modifyMenu->addAction(actSew);
            actModifyMain->setMenu(modifyMenu);
            addActionToPanel(panel, actModifyMain, 3);

            auto* actBooleanMain = makeAction(this, ":/resources/menu/minimal/boolean-fuse.svg", "布尔");
            actBooleanMain->setToolTip("实体并集、差集及交集运算");
            auto* booleanMenu = new SARibbonMenu(this);
            auto* actFuse = makeAction(this, ":/resources/menu/minimal/boolean-fuse.svg", "&并集");
            auto* actCut = makeAction(this, ":/resources/menu/minimal/boolean-cut.svg", "&差集");
            auto* actCommon = makeAction(this, ":/resources/menu/minimal/boolean-common.svg", "&交集");
            booleanMenu->addAction(actFuse);
            booleanMenu->addAction(actCut);
            booleanMenu->addAction(actCommon);
            actBooleanMain->setMenu(booleanMenu);
            addActionToPanel(panel, actBooleanMain, 3);

            bindEvent(this, actExtrude, PublicConstants::kActionGeomAddExtrude);
            bindEvent(this, actRevolve, PublicConstants::kActionGeomAddRevolve);
            bindEvent(this, actSweep, PublicConstants::kActionGeomAddSweep);
            bindEvent(this, actLoft, PublicConstants::kActionGeomAddLoft);
            bindEvent(this, actCutExtrude, PublicConstants::kActionGeomAddCutExtrude);
            bindEvent(this, actChamfer, PublicConstants::kActionGeomAddChamfer);
            bindEvent(this, actFillet, PublicConstants::kActionGeomAddFillet);
            bindEvent(this, actSplit, PublicConstants::kActionGeomAddSplit);
            bindEvent(this, actSew, PublicConstants::kActionGeomAddSew);
            bindEvent(this, actFuse, PublicConstants::kActionGeomFuse);
            bindEvent(this, actCut, PublicConstants::kActionGeomCut);
            bindEvent(this, actCommon, PublicConstants::kActionGeomCommon);
        }

        // ---------- 变换与分割 ----------
        {
            auto* panel = cate->addPannel("变换");
            auto* actTransform = makeAction(this, ":/resources/menu/geometry/transform.svg", "&对象变换");
            auto* actMirror = makeAction(this, ":/resources/menu/geometry/mirror.svg", "&镜像");
            auto* actPattern = makeAction(this, ":/resources/menu/geometry/pattern.svg", "&阵列");
            addActionToPanel(panel, actTransform, 2);
            addActionToPanel(panel, actMirror, 2);
            addActionToPanel(panel, actPattern, 2);
            bindEvent(this, actTransform, PublicConstants::kActionGeomAddTransform);
            bindEvent(this, actMirror, PublicConstants::kActionGeomAddMirror);
            bindEvent(this, actPattern, PublicConstants::kActionGeomAddPattern);
        }

        // ---------- 编辑历史 ----------
        {
            auto* panel = cate->addPannel("编辑");
            auto* actUndo = makeAction(this, ":/resources/menu/geometry/undo.svg", "&撤销");
            auto* actRedo = makeAction(this, ":/resources/menu/geometry/redo.svg", "&重做");
            addActionToPanel(panel, actUndo, 2);
            addActionToPanel(panel, actRedo, 2);
            bindEvent(this, actUndo, PublicConstants::kActionGeomUndo);
            bindEvent(this, actRedo, PublicConstants::kActionGeomRedo);
        }

        // ---------- 检查与测量 ----------
        {
            // auto* panel = cate->addPannel("检查");
            // auto* actCheck = makeAction(this, ":/resources/menu/geometry/check-repair.svg", "&检查修复");
            // auto* actMeasure = makeAction(this, ":/resources/menu/geometry/measure.svg", "&测量");
            // addActionToPanel(panel, actCheck, 2);
            // addActionToPanel(panel, actMeasure, 2);
            // bindEvent(this, actCheck, PublicConstants::kActionGeomCheckRepair);
            // bindEvent(this, actMeasure, PublicConstants::kActionGeomMeasure);
        }
    }

           // =========================
           // 网格
           // =========================
    {
        auto* cate = m_ribbon->addCategoryPage("网格");
        cate->setObjectName("gridObj");

               // ---------- 文件 ----------
        {
            auto* panel = cate->addPannel("文件");

            auto* actImport = makeAction(this, ":/resources/menu/minimal/import.svg", "&导入");
            auto* actExport = makeAction(this, ":/resources/menu/minimal/export.svg", "&导出");

            addActionToPanel(panel, actImport, 3);
            addActionToPanel(panel, actExport, 3);

            bindEvent(this, actImport, PublicConstants::kActionPreprocessImportGrid);
            bindEvent(this, actExport, PublicConstants::kActionPreprocessExportGrid);
        }

               // ---------- 剖分 ----------
        {
            auto* panel = cate->addPannel("剖分");

            auto* actGlobal =
                makeAction(this, ":/resources/menu/minimal/mesh-global.svg", "&整体剖分");

            addActionToPanel(panel, actGlobal, 3);

            bindEvent(this, actGlobal, PublicConstants::kActionPreprocessMeshGlobal);
        }

               // ---------- 局部网格设置 ----------
        {
            auto* panel = cate->addPannel("局部网格");
            auto* actVolume = makeAction(this, ":/resources/menu/minimal/mesh-vol.svg", "体网格设置");
            auto* actFace = makeAction(this, ":/resources/menu/minimal/mesh-face.svg", "面网格设置");
            auto* actEdge = makeAction(this, ":/resources/menu/minimal/mesh-edge.svg", "边网格设置");
            auto* actSweep = makeAction(this, ":/resources/menu/minimal/mesh-sweep.svg", "扫掠网格");
            auto* actPartition = makeAction(this, ":/resources/menu/minimal/mesh-partition.svg", "扫掠分块");
            addActionToPanel(panel, actVolume, 2);
            addActionToPanel(panel, actFace, 2);
            addActionToPanel(panel, actEdge, 2);
            addActionToPanel(panel, actSweep, 2);
            addActionToPanel(panel, actPartition, 2);
            bindEvent(this, actVolume, PublicConstants::kActionPreprocessMeshSingle);
            bindEvent(this, actFace, PublicConstants::kActionPreprocessMeshLocalFace);
            bindEvent(this, actEdge, PublicConstants::kActionPreprocessMeshLocalEdge);
            bindEvent(this, actSweep, PublicConstants::kActionPreprocessMeshSweep);
            bindEvent(this, actPartition, PublicConstants::kActionPreprocessMeshPartition);
        }

               // ---------- 网格工具 ----------
        {
            auto* panel = cate->addPannel("网格工具");

            auto* actMeshEdit =
                makeAction(this, ":/resources/menu/minimal/mesh-edit.svg", "&显示控制");
            auto* actBarElements =
                makeAction(this, ":/resources/menu/minimal/mesh-bar-placement.svg", "&锚杆");
            auto* barMenu = new QMenu(this);
            auto* actNewBarPlacement =
                barMenu->addAction(themedIcon(QStringLiteral(":/resources/actions/act-add.svg")),
                                   tr("新建锚杆布置"));
            actNewBarPlacement->setProperty("themeIconPath",
                                            QStringLiteral(":/resources/actions/act-add.svg"));
            actBarElements->setMenu(barMenu);
            actBarElements->setToolTip(tr("打开上次的锚杆布置；用下拉菜单新建布置。"));
            auto* actMeshGrouping =
                makeAction(this, ":/resources/menu/minimal/mesh-group.svg", "&网格分组");
            auto* actQuality =
                makeAction(this, ":/resources/menu/minimal/mesh-quality.svg", "&质量检查");

            addActionToPanel(panel, actMeshEdit, 3);
            panel->addLargeAction(actBarElements, QToolButton::MenuButtonPopup);
            addActionToPanel(panel, actMeshGrouping, 3);
            addActionToPanel(panel, actQuality, 3);

            bindEvent(this, actMeshEdit, PublicConstants::kActionPreprocessMeshEdit);
            bindEvent(this, actBarElements, PublicConstants::kActionPreprocessOpenBarElements);
            bindEvent(this, actNewBarPlacement, PublicConstants::kActionPreprocessBarElements);
            bindEvent(this, actMeshGrouping, PublicConstants::kActionPreprocessMeshGrouping);
            bindEvent(this, actQuality, PublicConstants::kActionPreprocessQualityStd);
        }
    }

           // =========================
           // 材料
           // =========================
    {
        auto* cate = m_ribbon->addCategoryPage("材料");
        cate->setObjectName("materialObj");

        auto addMaterialAction = [this](QAction* action, const QString& materialKey)
        {
            connect(action, &QAction::triggered, this,
                    [materialKey]()
                    {
                        auto* materialService =
                            ServiceRegistry::instance().getService<MaterialManagerService>();
                        if (materialService)
                            materialService->addMaterialFromMenu(materialKey);
                    });
        };

               // ---------- 本构模型 ----------
        {
            auto* commonPanel = cate->addPannel("常用本构");
            auto* otherPanel = cate->addPannel("其他本构");

            auto* actSoilEb =
                makeAction(this, ":/resources/menu/minimal/mat-soil-eb.svg", "E-B本构");
            auto* actMohrCoulomb =
                makeAction(this, ":/resources/menu/minimal/mat-mohr-coulomb.svg", "摩尔-库仑本构");
            auto* actHoekBrown =
                makeAction(this, ":/resources/menu/minimal/mat-hoek-brown.svg", "霍克-布朗本构");
            auto* actSoilEmu =
                makeAction(this, ":/resources/menu/minimal/mat-soil-emu.svg", "E-μ本构");
            auto* actSoilEmuCrush =
                makeAction(this, ":/resources/menu/minimal/mat-soil-emu-crush.svg", "E-μ破碎本构");
            auto* actNanshui =
                makeAction(this, ":/resources/menu/minimal/mat-nanshui.svg", "南水非线性本构");
            auto* actKg =
                makeAction(this, ":/resources/menu/minimal/mat-kg.svg", "K-G本构");
            auto* actDp =
                makeAction(this, ":/resources/menu/minimal/mat-drucker-prager.svg", "Drucker–Prager本构");
            auto* actHjp =
                makeAction(this, ":/resources/menu/minimal/mat-hjp.svg", "围岩开挖模型");
            auto* actDynamic =
                makeAction(this, ":/resources/menu/minimal/mat-dynamic.svg", "坝料动力本构");
            auto* actBar =
                makeAction(this, ":/resources/menu/minimal/mat-bar.svg", "锚杆单元模型");

            addActionToPanel(commonPanel, actSoilEb, 2);
            addActionToPanel(commonPanel, actMohrCoulomb, 2);
            addActionToPanel(commonPanel, actHoekBrown, 2);
            addActionToPanel(commonPanel, actDp, 2);

            addActionToPanel(otherPanel, actSoilEmu, 2);
            addActionToPanel(otherPanel, actSoilEmuCrush, 2);
            addActionToPanel(otherPanel, actNanshui, 2);
            addActionToPanel(otherPanel, actKg, 2);
            addActionToPanel(otherPanel, actHjp, 2);
            addActionToPanel(otherPanel, actDynamic, 2);
            addActionToPanel(otherPanel, actBar, 2);

            addMaterialAction(actSoilEb, QStringLiteral("soil_eb"));
            addMaterialAction(actMohrCoulomb, QStringLiteral("dagangshan_isotropic"));
            addMaterialAction(actHoekBrown, QStringLiteral("hoek_brown_rock"));
            addMaterialAction(actDp, QStringLiteral("drucker_prager_rock"));
            addMaterialAction(actSoilEmu, QStringLiteral("soil_emu"));
            addMaterialAction(actSoilEmuCrush, QStringLiteral("soil_emu_crush"));
            addMaterialAction(actNanshui, QStringLiteral("soil_nanshui"));
            addMaterialAction(actKg, QStringLiteral("soil_kg"));

            addMaterialAction(actHjp, QStringLiteral("huangjinping_underground_plant"));
            addMaterialAction(actDynamic, QStringLiteral("dam_dynamic"));
            addMaterialAction(actBar, QStringLiteral("huangjinping_bar_element"));
        }

               // ---------- 材料参考 ----------
        {
            auto* panel = cate->addPannel("材料参考");

            auto* actBuiltinMaterial =
                makeAction(this, ":/resources/menu/minimal/mat-builtin-material.svg", "材料示例");
            auto* actBuiltinSeepage =
                makeAction(this, ":/resources/menu/minimal/mat-builtin-seepage.svg", "渗流示例");
            addActionToPanel(panel, actBuiltinMaterial, 3);
            addActionToPanel(panel, actBuiltinSeepage, 3);

            connect(actBuiltinMaterial, &QAction::triggered, this,
                    []()
                    {
                        auto* materialService =
                            ServiceRegistry::instance().getService<MaterialManagerService>();
                        if (materialService)
                            materialService->showBuiltinMaterialListDialog();
                    });

            connect(actBuiltinSeepage, &QAction::triggered, this,
                    []()
                    {
                        auto* materialService =
                            ServiceRegistry::instance().getService<MaterialManagerService>();
                        if (materialService)
                            materialService->showBuiltinSeepageListDialog();
                    });
        }
    }

           // =========================
           // 约束与荷载
           // =========================
    {
        auto* cate = m_ribbon->addCategoryPage("约束与荷载");
        cate->setObjectName("boundObj");

               // ---------- 公共边界 ----------
        {
            auto* panel = cate->addPannel("公共边界");

            auto* actDisplacement =
                makeAction(this, ":/resources/menu/minimal/constraint.svg", "&位移约束");
            auto* actSeismicAndAddedMass =
                makeAction(this, ":/resources/menu/minimal/load-seismic.svg", "&地震表");

            addActionToPanel(panel, actDisplacement, 3);
            addActionToPanel(panel, actSeismicAndAddedMass, 3);

            bindEvent(this, actDisplacement,
                      PublicConstants::kActionPhysicalDisplacementConstraint);
            bindEvent(this, actSeismicAndAddedMass,
                      PublicConstants::kActionPhysicalSeismicAndAddedMass);
        }

               // ---------- 通用静力 ----------
        {
            auto* panel = cate->addPannel("通用静力");

            auto* actGeneralStatic =
                makeAction(this, ":/resources/tree/tree-analysis.svg", "&通用静力");
            actGeneralStatic->setToolTip(
                QStringLiteral("新建通用静力分析工况，适用于任意二维/三维模型的静力荷载计算。"));

            addActionToPanel(panel, actGeneralStatic, 3);
            bindEvent(this, actGeneralStatic, PublicConstants::kActionGeneralStaticKey);
        }

               // ---------- 静力荷载（自动绑定到当前通用静力分析） ----------
        {
            auto* panel = cate->addPannel("静力荷载");

            auto* actBodyForce =
                makeAction(this, ":/resources/menu/minimal/load-body-force.svg", "&体积力");
            auto* actConcentratedForce =
                makeAction(this, ":/resources/menu/minimal/load-concentrated.svg", "&集中力");
            auto* actLinearForce =
                makeAction(this, ":/resources/menu/minimal/load-linear.svg", "&线力");
            auto* actSurfaceForce =
                makeAction(this, ":/resources/menu/minimal/load-surface.svg", "&面力");
            auto* actTemperatureLoad =
                makeAction(this, ":/resources/menu/minimal/load-temperature.svg", "&变温");
            auto* actBeamLoad =
                makeAction(this, ":/resources/menu/minimal/load-beam.svg", "&梁单元");

            addActionToPanel(panel, actBodyForce, 2);
            addActionToPanel(panel, actConcentratedForce, 2);
            addActionToPanel(panel, actLinearForce, 2);
            addActionToPanel(panel, actSurfaceForce, 2);
            addActionToPanel(panel, actTemperatureLoad, 2);
            addActionToPanel(panel, actBeamLoad, 2);

            bindEvent(this, actBodyForce, PublicConstants::kActionPhysicalBodyForce);
            bindEvent(this, actConcentratedForce,
                      PublicConstants::kActionPhysicalConcentratedForce);
            bindEvent(this, actLinearForce, PublicConstants::kActionPhysicalLinearForce);
            bindEvent(this, actSurfaceForce, PublicConstants::kActionPhysicalSurfaceForce);
            bindEvent(this, actTemperatureLoad, PublicConstants::kActionPhysicalTemperatureLoad);
            bindEvent(this, actBeamLoad, PublicConstants::kActionPhysicalBeamLoad);
        }
    }

    {
        auto* cate = m_ribbon->addCategoryPage("渗流");
        cate->setObjectName("seepageAnalysisObj");
        {
            auto* panel = cate->addPannel("分析");
            auto* actParam =
                makeAction(this, ":/resources/menu/minimal/analysis-seepage.svg", "&渗流分析");
            addActionToPanel(panel, actParam, 3);
            bindEvent(this, actParam, PublicConstants::kActionSeepageKey);
        }
        {
            auto* panel = cate->addPannel("边界条件");
            auto* actUp =
                makeAction(this, ":/resources/menu/minimal/load-surface.svg", "上游边界");
            auto* actDown =
                makeAction(this, ":/resources/menu/minimal/load-linear.svg", "下游边界");
            auto* actNatural =
                makeAction(this, ":/resources/menu/minimal/mat-builtin-seepage.svg", "天然初始面");
            auto* actDrain =
                makeAction(this, ":/resources/menu/minimal/mesh-bar-placement.svg", "排水井区域");
            addActionToPanel(panel, actUp, 2);
            addActionToPanel(panel, actDown, 2);
            addActionToPanel(panel, actNatural, 2);
            addActionToPanel(panel, actDrain, 2);
            bindEvent(this, actUp, PublicConstants::kActionSeepageUpstreamBoundary);
            bindEvent(this, actDown, PublicConstants::kActionSeepageDownstreamBoundary);
            bindEvent(this, actNatural, PublicConstants::kActionSeepageNaturalBoundary);
            bindEvent(this, actDrain, PublicConstants::kActionSeepageDrainWell);
        }
    }

           // =========================
           // 渗流 / 土石坝 / 洞室 / 边坡
           // =========================

    {
        auto* cate = m_ribbon->addCategoryPage("土石坝");
        cate->setObjectName("damAnalysisObj");
        {
            auto* panel = cate->addPannel("计算");
            auto* actStress =
                makeAction(this, ":/resources/menu/minimal/analysis-dam.svg", "&土石坝计算");
            addActionToPanel(panel, actStress, 3);
            bindEvent(this, actStress, PublicConstants::kActionStressStrainKey);
        }
        {
            auto* panel = cate->addPannel("工况与边界");
            auto* actFill =
                makeAction(this, ":/resources/menu/geometry/dam-earth.svg", "填筑蓄水");
            auto* actDyn =
                makeAction(this, ":/resources/menu/minimal/load-seismic.svg", "动力分析");
            auto* actUp =
                makeAction(this, ":/resources/menu/minimal/load-surface.svg", "上游水压力面");
            auto* actBase =
                makeAction(this, ":/resources/menu/minimal/load-linear.svg", "坝基扬压力面");
            auto* actIce =
                makeAction(this, ":/resources/menu/minimal/load-temperature.svg", "结冰区域");
            addActionToPanel(panel, actFill, 2);
            addActionToPanel(panel, actDyn, 2);
            addActionToPanel(panel, actUp, 2);
            addActionToPanel(panel, actBase, 2);
            addActionToPanel(panel, actIce, 2);
            bindEvent(this, actFill, PublicConstants::kActionDamFillCycle);
            bindEvent(this, actDyn, PublicConstants::kActionDamDynamic);
            bindEvent(this, actUp, PublicConstants::kActionDamUpstreamFace);
            bindEvent(this, actBase, PublicConstants::kActionDamBaseFace);
            bindEvent(this, actIce, PublicConstants::kActionDamIceRegion);
        }
    }

    {
        auto* cate = m_ribbon->addCategoryPage("洞室");
        cate->setObjectName("caveAnalysisObj");
        {
            auto* panel = cate->addPannel("分析");
            auto* actCave =
                makeAction(this, ":/resources/menu/minimal/analysis-cave.svg", "&洞室开挖");
            auto* actBlock =
                makeAction(this, ":/resources/menu/minimal/analysis-block.svg", "&块体稳定");
            addActionToPanel(panel, actCave, 3);
            addActionToPanel(panel, actBlock, 3);
            bindEvent(this, actCave, PublicConstants::kActionCaveExcavationKey);
            bindEvent(this, actBlock, PublicConstants::kActionCaveBlockStabilityKey);
        }
        {
            auto* panel = cate->addPannel("地应力与开挖");
            auto* actGeo =
                makeAction(this, ":/resources/menu/minimal/load-geostress-point.svg", "地应力回归");
            auto* actSupport =
                makeAction(this, ":/resources/menu/minimal/mesh-bar-placement.svg", "开挖与加固");
            auto* actAddBody =
                makeAction(this, ":/resources/menu/minimal/boolean-cut.svg", "新增开挖体");
            auto* actAddPlane =
                makeAction(this, ":/resources/menu/minimal/post-slice.svg", "新增滑块面");
            addActionToPanel(panel, actGeo, 2);
            addActionToPanel(panel, actSupport, 2);
            addActionToPanel(panel, actAddBody, 2);
            addActionToPanel(panel, actAddPlane, 2);
            bindEvent(this, actGeo, PublicConstants::kActionCaveGeoStress);
            bindEvent(this, actSupport, PublicConstants::kActionCaveSupport);
            bindEvent(this, actAddBody, PublicConstants::kActionCaveAddExcavationBody);
            bindEvent(this, actAddPlane, PublicConstants::kActionCaveAddBlockPlane);
        }
    }

    {
        auto* cate = m_ribbon->addCategoryPage("边坡");
        cate->setObjectName("slopeAnalysisObj");
        {
            auto* panel = cate->addPannel("分析");
            auto* actSlope =
                makeAction(this, ":/resources/menu/minimal/analysis-slope.svg", "&边坡分析");
            auto* actSpecification =
                makeAction(this,
                           ":/resources/menu/minimal/analysis-specification.svg",
                           "&规范验算");
            addActionToPanel(panel, actSlope, 3);
            addActionToPanel(panel, actSpecification, 3);
            bindEvent(this, actSlope, PublicConstants::kActionSlopeStabilityKey);
            bindEvent(this, actSpecification, PublicConstants::kActionSpecificationCheckKey);
        }
        {
            auto* panel = cate->addPannel("开挖与动力");
            auto* actStage =
                makeAction(this, ":/resources/menu/minimal/boolean-cut.svg", "新增开挖级");
            auto* actQuiet =
                makeAction(this, ":/resources/menu/minimal/load-seismic.svg", "粘弹性边界");
            addActionToPanel(panel, actStage, 2);
            addActionToPanel(panel, actQuiet, 2);
            bindEvent(this, actStage, PublicConstants::kActionSlopeAddExcavationStage);
            bindEvent(this, actQuiet, PublicConstants::kActionSlopeQuietBoundary);
        }
    }

           // =========================
           // 结果
           // =========================
    {
        auto* cate = m_ribbon->addCategoryPage("结果");
        cate->setObjectName("resultObj");

               // ---------- 云图显示 ----------
        {
            auto* panel = cate->addPannel("显示");

            auto* actDisplayControl =
                makeAction(this, ":/resources/menu/minimal/post-config.svg", "&显示控制");
            auto* actNeph =
                makeAction(this, ":/resources/menu/minimal/post-nephogram.svg", "&云图");
            auto* actVec =
                makeAction(this, ":/resources/menu/minimal/post-vector.svg", "&矢量");
            auto* actAnimation =
                makeAction(this, ":/resources/menu/minimal/post-animation.svg", "&动画");
            auto* actSlc =
                makeAction(this, ":/resources/menu/minimal/post-slice.svg", "&切面");
            auto* actDice =
                makeAction(this, ":/resources/menu/minimal/post-block.svg", "&切块");
            addActionToPanel(panel, actDisplayControl, 3);
            addActionToPanel(panel, actNeph, 3);
            addActionToPanel(panel, actVec, 3);
            addActionToPanel(panel, actAnimation, 3);
            addActionToPanel(panel, actSlc, 2);
            addActionToPanel(panel, actDice, 2);

            bindEvent(this, actDisplayControl,
                      PublicConstants::kActionPostProcessDisplayControl);
            bindEvent(this, actNeph, PublicConstants::kActionPostProcessNephogram);
            bindEvent(this, actVec, PublicConstants::kActionPostProcessVector);
            bindEvent(this, actAnimation, PublicConstants::kActionPostProcessAnimation);
            bindEvent(this, actSlc, PublicConstants::kActionPostProcessSection);
            bindEvent(this, actDice, PublicConstants::kActionPostProcessDice);
        }

               // ---------- 提取 ----------
        {
            auto* panel = cate->addPannel("提取");

            auto* actIso =
                makeAction(this, ":/resources/menu/minimal/post-isosurface.svg", "&等值面");
            auto* actIsoS =
                makeAction(this, ":/resources/menu/minimal/post-isosurface-seg.svg",
                           "&等值面分割");
            auto* actXY =
                makeAction(this, ":/resources/menu/minimal/post-curve.svg", "&曲线");
            auto* actComparison =
                makeAction(this, ":/resources/menu/minimal/post-comparison.svg", "工况对比");
            auto* actProbe =
                makeAction(this, ":/resources/menu/minimal/post-probe.svg", "&点探针");
            auto* actExport =
                makeAction(this, ":/resources/menu/minimal/post-export.svg", "&数据导出");

            addActionToPanel(panel, actIso, 3);
            addActionToPanel(panel, actIsoS, 3);
            addActionToPanel(panel, actXY, 3);
            addActionToPanel(panel, actComparison, 3);
            addActionToPanel(panel, actProbe, 2);
            addActionToPanel(panel, actExport, 2);

            bindEvent(this, actIso, PublicConstants::kActionPostProcessIsosurface);
            bindEvent(this, actIsoS,
                      PublicConstants::kActionPostProcessIsosurfaceSegmentation);
            bindEvent(this, actXY, PublicConstants::kActionPostProcessXyPlot);
            bindEvent(this, actComparison, PublicConstants::kActionPostProcessComparison);
            bindEvent(this, actProbe, PublicConstants::kActionPostProcessPickPhysical);
            bindEvent(this, actExport, PublicConstants::kActionPostProcessDataExport);
        }

    }

    // =========================
    // 视图
    // =========================
    {
        auto* cate = m_ribbon->addCategoryPage(QStringLiteral("视图"));
        cate->setObjectName(QStringLiteral("viewObj"));

        // ---------- 面板 ----------
        m_windowPanel = cate->addPannel(QStringLiteral("窗口"));
        for (const QPointer<QAction>& action : m_dockToggleActions)
        {
            if (action)
                addDockActionToWindowPanel(action, action->text());
        }

        // ---------- 布局 ----------
        {
            auto* panel = cate->addPannel(QStringLiteral("布局"));
            auto* actShowAll =
                makeAction(this, ":/resources/menu/concept/view-show-all.svg", "全部窗口");
            actShowAll->setToolTip(QStringLiteral("显示全部停靠窗口"));
            auto* actReset =
                makeAction(this, ":/resources/menu/concept/view-reset-layout.svg", "重置布局");
            actReset->setToolTip(QStringLiteral("恢复默认窗口布局"));

            addActionToPanel(panel, actShowAll, 3);
            addActionToPanel(panel, actReset, 3);

            connect(actShowAll, &QAction::triggered, this, &UiFrame::showAllDockWidgets);
            connect(actReset, &QAction::triggered, this, &UiFrame::resetDockLayout);
        }

        // ---------- 界面 ----------
        {
            auto* panel = cate->addPannel(QStringLiteral("界面"));
            auto* actTheme =
                makeAction(this, ":/resources/menu/concept/view-theme.svg", "主题");
            actTheme->setToolTip(QStringLiteral("切换界面主题（浅灰 / 深蓝 / 暗色）"));
            auto* themeMenu = new SARibbonMenu(this);

            m_themeActionGroup = new QActionGroup(this);
            m_themeActionGroup->setExclusive(true);

            m_themeLightAction = themeMenu->addAction(
                ThemedIcon::swatchIcon(QColor("#f6f7f8"), QColor("#2f6f9f"), QColor("#bac5cc")),
                QStringLiteral("浅灰"));
            m_themeBlueAction = themeMenu->addAction(
                ThemedIcon::swatchIcon(QColor("#dfecfa"), QColor("#1e6bc0"), QColor("#709bcb")),
                QStringLiteral("深蓝"));
            m_themeDarkAction = themeMenu->addAction(
                ThemedIcon::swatchIcon(QColor("#242b32"), QColor("#6aa6d1"), QColor("#596672")),
                QStringLiteral("暗色"));

            const QList<QPair<QAction*, QString>> themeActions = {
                {m_themeLightAction, QStringLiteral("light")},
                {m_themeBlueAction, QStringLiteral("blue")},
                {m_themeDarkAction, QStringLiteral("dark")}};
            for (const auto& one : themeActions)
            {
                one.first->setCheckable(true);
                one.first->setData(one.second);
                m_themeActionGroup->addAction(one.first);
            }

            connect(m_themeActionGroup, &QActionGroup::triggered, this,
                    [this](QAction* action)
                    {
                        if (action)
                            switchTheme(action->data().toString());
                    });

            actTheme->setMenu(themeMenu);
            addActionToPanel(panel, actTheme, 3);
            updateThemeActionChecks();
        }
    }

    // =========================
    // 帮助
    // =========================
    {
        auto* cate = m_ribbon->addCategoryPage(QStringLiteral("帮助"));
        cate->setObjectName(QStringLiteral("helpObj"));

        auto* panel = cate->addPannel(QStringLiteral("软件"));
        auto* actAbout = makeAction(this, ":/resources/menu/concept/help-about.svg", "关于软件");
        addActionToPanel(panel, actAbout, 3);
        connect(actAbout, &QAction::triggered, this, &UiFrame::showAboutDialog);
    }

}

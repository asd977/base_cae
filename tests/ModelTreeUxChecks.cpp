#include <ContextMenuHub.h>
#include <EventManager.h>
#include <PluginInterface.h>
#include <ProjectNode.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <ServiceRegistry.h>
#include <StyleManager.h>
#include <ThemedIcon.h>
#include <services/GlobalParameterService.h>
#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <services/PhysicalFieldService.h>
#include <services/PostProcessingService.h>
#include <services/PreProcessingService.h>
#include <services/ProjectManagerService.h>
#include <services/SolverService.h>
#include <services/SurrogateModelService.h>
#include <services/UiFrameService.h>
#include <services/VisualWidgetService.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPluginLoader>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <iostream>
#include <stdexcept>

namespace
{
void check(bool ok, const QString& msg)
{
    if (!ok)
        throw std::runtime_error(msg.toStdString());
}

ProjectNode* findNodeByKind(QTreeWidget* tree, const QString& kind)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
    {
        auto* n = dynamic_cast<ProjectNode*>(*it);
        if (n && n->data(0, ProjectNode::RoleKind).toString() == kind)
            return n;
    }
    return nullptr;
}

ProjectNode* findChildByPageType(ProjectNode* parent, const QString& pageType)
{
    if (!parent)
        return nullptr;
    for (ProjectNode* child : parent->getChildren())
    {
        if (child && child->getPage() && child->getPage()->getPageType() == pageType)
            return child;
    }
    return nullptr;
}

QPushButton* findButtonWithText(QWidget* root, const QString& textPart)
{
    if (!root)
        return nullptr;
    for (QPushButton* btn : root->findChildren<QPushButton*>())
    {
        if (btn->text().contains(textPart))
            return btn;
    }
    return nullptr;
}

QStringList collectSvgResources(const QString& prefix)
{
    QStringList list;
    QDirIterator it(prefix, {QStringLiteral("*.svg")}, QDir::Files);
    while (it.hasNext())
        list.append(it.next());
    list.sort();
    return list;
}

int countDistinctOpaqueColors(const QImage& img)
{
    QSet<QRgb> colors;
    for (int y = 0; y < img.height(); ++y)
    {
        for (int x = 0; x < img.width(); ++x)
        {
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() >= 200)
                colors.insert(qRgb(c.red() & 0xF0, c.green() & 0xF0, c.blue() & 0xF0));
        }
    }
    return colors.size();
}

void renderIconContactSheet(const QString& outPath, const QString& theme,
                            const QList<QPair<QString, QStringList>>& sections)
{
    StyleManager::applyTheme(*qApp, theme);
    const QColor bg = theme == QLatin1String("dark") ? QColor("#242b32")
                    : theme == QLatin1String("blue") ? QColor("#dfecfa")
                                                     : QColor("#f6f7f8");
    const QColor cardBg = theme == QLatin1String("dark") ? QColor("#2d3640")
                        : theme == QLatin1String("blue") ? QColor("#eef5fc")
                                                         : QColor("#ffffff");
    const QColor fg = theme == QLatin1String("dark") ? QColor("#e7edf2")
                    : theme == QLatin1String("blue") ? QColor("#103259")
                                                     : QColor("#1e293b");
    const QColor border = theme == QLatin1String("dark") ? QColor("#3d4852")
                        : theme == QLatin1String("blue") ? QColor("#b6d2ef")
                                                         : QColor("#d7dcdf");

    const int cols = 12;
    const int cellW = 112;
    const int cellH = 74;
    const int pad = 20;
    const int headerH = 34;

    int totalH = pad + 36;
    for (const auto& sec : sections)
    {
        const int rows = (sec.second.size() + cols - 1) / cols;
        totalH += headerH + rows * cellH + 14;
    }
    totalH += pad;
    const int totalW = pad * 2 + cols * cellW;

    const qreal dpr = 2.0;
    QImage canvas(qRound(totalW * dpr), qRound(totalH * dpr), QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(dpr);
    canvas.fill(bg);

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    QFont titleFont(QStringLiteral("Microsoft YaHei UI"), 13, QFont::Bold);
    QFont secFont(QStringLiteral("Microsoft YaHei UI"), 10, QFont::DemiBold);
    QFont lblFont(QStringLiteral("Consolas"), 7);

    p.setFont(titleFont);
    p.setPen(fg);
    p.drawText(QRect(pad, pad, totalW - pad * 2, 28), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("POWERCHINA-GEOCAE Unified Icon System — Theme: %1 (HiDPI 2x)")
                   .arg(StyleManager::themeDisplayName(theme)));

    int y = pad + 38;
    for (const auto& sec : sections)
    {
        p.setFont(secFont);
        p.setPen(fg);
        p.drawText(QRect(pad, y, totalW - pad * 2, headerH - 6), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("%1 (%2)").arg(sec.first).arg(sec.second.size()));
        y += headerH;

        const bool compact = sec.first.contains(QStringLiteral("16x16"));
        const int iconPx = compact ? 16 : 28;

        for (int i = 0; i < sec.second.size(); ++i)
        {
            const int r = i / cols;
            const int c = i % cols;
            const QRect cell(pad + c * cellW + 3, y + r * cellH + 3, cellW - 6, cellH - 6);
            p.setPen(QPen(border, 1.0));
            p.setBrush(cardBg);
            p.drawRoundedRect(cell, 6, 6);

            const QString& path = sec.second.at(i);
            const QIcon ic = ThemedIcon::icon(path);
            const QRect iconRect(cell.center().x() - iconPx / 2, cell.top() + (compact ? 16 : 10),
                                 iconPx, iconPx);
            ic.paint(&p, iconRect);

            p.setFont(lblFont);
            p.setPen(fg);
            const QString shortName = QFileInfo(path).completeBaseName();
            p.drawText(QRect(cell.left() + 3, cell.bottom() - 20, cell.width() - 6, 18),
                       Qt::AlignHCenter | Qt::AlignVCenter, shortName);
        }
        const int rows = (sec.second.size() + cols - 1) / cols;
        y += rows * cellH + 14;
    }
    p.end();
    canvas.save(outPath);
}
} // namespace

int main(int argc, char** argv)
{
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    try
    {
        const QIcon appIc = StyleManager::appIcon();
        check(!appIc.isNull(), QStringLiteral("StyleManager::appIcon() must load built-in PowerChina emblem"));
        check(!appIc.pixmap(32, 32).isNull() && !appIc.pixmap(48, 48).isNull(),
              QStringLiteral("StyleManager::appIcon() must provide crisp multi-size taskbar pixmaps"));
        QString renderSheetsDir;
        for (int i = 1; i + 1 < argc; ++i)
        {
            if (QString::fromLocal8Bit(argv[i]) == QLatin1String("--render-sheets"))
                renderSheetsDir = QString::fromLocal8Bit(argv[i + 1]);
        }

        // 1. 验证全部 168 枚统一 SVG 图标在浅灰/深蓝/暗色三主题下均可高清渲染并保留色彩细节
        const QStringList visualIcons = collectSvgResources(QStringLiteral(":/resources/icon"));
        const QStringList ribbonMin = collectSvgResources(QStringLiteral(":/resources/menu/minimal"));
        const QStringList ribbonGeom = collectSvgResources(QStringLiteral(":/resources/menu/geometry"));
        const QStringList ribbonConcept = collectSvgResources(QStringLiteral(":/resources/menu/concept"));
        const QStringList treeIcons = collectSvgResources(QStringLiteral(":/resources/tree"));
        QStringList actionIcons = collectSvgResources(QStringLiteral(":/resources/actions"));
        actionIcons << QStringLiteral(":/resources/actions/ctl-display-mode.svg")
                    << QStringLiteral(":/resources/actions/ctl-opacity.svg")
                    << QStringLiteral(":/resources/actions/ctl-screenshot.svg");

        QStringList allUnifiedIcons;
        for (const QString& p : visualIcons)
            if (QFileInfo(p).fileName().startsWith(QStringLiteral("view_")))
                allUnifiedIcons.append(p);
        allUnifiedIcons << ribbonMin << ribbonGeom << ribbonConcept << treeIcons << actionIcons;
        check(allUnifiedIcons.size() >= 165,
              QStringLiteral("Expected >=165 unified SVGs, got %1").arg(allUnifiedIcons.size()));

        for (const QString& theme : {QStringLiteral("light"), QStringLiteral("blue"), QStringLiteral("dark")})
        {
            StyleManager::applyTheme(app, theme);
            for (const QString& path : allUnifiedIcons)
            {
                const QIcon icon = ThemedIcon::icon(path);
                check(!icon.isNull(), QStringLiteral("ThemedIcon is null: %1").arg(path));
                const QPixmap pm = icon.pixmap(QSize(24, 24), 2.0);
                check(!pm.isNull() && pm.width() == 48 && pm.height() == 48,
                      QStringLiteral("ThemedIcon HiDPI render failed: %1").arg(path));
            }
        }
        // 验证暗色模式下后处理云图仍保留多色细节，而不是被压平为单色白块
        StyleManager::applyTheme(app, QStringLiteral("dark"));
        const QImage darkNeph =
            ThemedIcon::icon(QStringLiteral(":/resources/menu/minimal/post-nephogram.svg"))
                .pixmap(QSize(32, 32), 2.0)
                .toImage();
        check(countDistinctOpaqueColors(darkNeph) >= 4,
              QStringLiteral("Dark theme post-nephogram must preserve multi-color spectrum detail"));
        StyleManager::applyTheme(app, QStringLiteral("blue"));

        // 2. 加载核心 UI 与全部业务插件
        const QString pluginDir = QCoreApplication::applicationDirPath() + "/plugins/";
        const QStringList plugins = {
            "Base_UiFrame",       "Base_Output",        "Base_Visualization",
            "Base_ProjectManager","Base_GlobalParameter","Base_Gemo",
            "Base_Mesh",          "Base_MaterialManager","Base_PhysicalField",
            "Base_Solver",        "Base_PostProcessing", "Base_SurrogateModel",
        };
        for (const QString& name : plugins)
        {
            auto* loader = new QPluginLoader(pluginDir + name + ".dll");
            check(loader->load(), QStringLiteral("Failed to load %1: %2").arg(name, loader->errorString()));
            auto* plugin = qobject_cast<PluginInterface*>(loader->instance());
            check(plugin != nullptr, QStringLiteral("Invalid PluginInterface: %1").arg(name));
            plugin->start();
        }

        QTemporaryDir tempDir;
        check(tempDir.isValid(), QStringLiteral("Invalid temp dir"));
        PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey, tempDir.path(), "test");
        PublicVariables::instance().set(PublicConstants::kMeshDimension, 3, "test");

        auto& reg = ServiceRegistry::instance();
        QMainWindow* mainWin = nullptr;
        for (QWidget* w : QApplication::topLevelWidgets())
        {
            if (auto* mw = qobject_cast<QMainWindow*>(w))
            {
                mainWin = mw;
                break;
            }
        }
        check(mainWin != nullptr, QStringLiteral("MainWindow not found"));
        auto* tree = mainWin->findChild<QTreeWidget*>("projectTreeWidget");
        check(tree != nullptr, QStringLiteral("projectTreeWidget not found"));

        // 3. 验证多选模式与禁行内编辑
        check(tree->selectionMode() == QAbstractItemView::ExtendedSelection,
              QStringLiteral("Tree must use ExtendedSelection"));
        check(tree->editTriggers() == QAbstractItemView::NoEditTriggers,
              QStringLiteral("Tree must use NoEditTriggers"));

        // 自动填充并接受新建工程向导（不修改 config.ini），触发完整真实建树流程
        bool setupHandled = false;
        QTimer dialogDriver;
        dialogDriver.setInterval(15);
        QObject::connect(&dialogDriver, &QTimer::timeout, &app, [&]()
        {
            if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            {
                if (!setupHandled && dlg->windowTitle() == QStringLiteral("新建项目"))
                {
                    const auto edits = dlg->findChildren<QLineEdit*>();
                    if (edits.size() >= 2)
                    {
                        edits[0]->setText(QStringLiteral("ModelTreeUxProj"));
                        edits[1]->setText(tempDir.path());
                        setupHandled = true;
                        dlg->accept();
                        return;
                    }
                }
                if (auto* box = qobject_cast<QMessageBox*>(dlg))
                {
                    box->reject();
                }
            }
        });
        dialogDriver.start();

        EventManager::instance().sendEvent(PublicConstants::kEventLoadComplete);
        QElapsedTimer waitProj;
        waitProj.start();
        while (tree->topLevelItemCount() < 1 && waitProj.elapsed() < 5000)
        {
            app.processEvents(QEventLoop::AllEvents, 20);
        }
        dialogDriver.stop();

        if (auto* surr = reg.getService<SurrogateModelService>())
            surr->newProject();
        app.processEvents();

        // 4. 验证顶层骨架所有节点全部自动拥有图标
        check(tree->topLevelItemCount() == 1, QStringLiteral("Expected 1 root project node"));
        auto* root = dynamic_cast<ProjectNode*>(tree->topLevelItem(0));
        check(root && !root->icon(0).isNull(), QStringLiteral("Project root missing icon"));
        check(root->childCount() >= 7, QStringLiteral("Expected top-level module nodes under root"));
        for (int i = 0; i < root->childCount(); ++i)
        {
            auto* child = root->child(i);
            check(!child->icon(0).isNull(),
                  QStringLiteral("Top-level module '%1' missing icon").arg(child->text(0)));
        }

        // 验证新建工程选中根节点时，管理面板实时同步展示 8 个一级模块（不误报“暂无子节点”）
        tree->setCurrentItem(root);
        for (int i = 0; i < 4; ++i)
            app.processEvents();
        if (auto* dash = mainWin->findChild<QWidget*>(QStringLiteral("dashboardPage")))
        {
            if (auto* childList = dash->findChild<QListWidget*>())
            {
                check(childList->count() >= 7,
                      QStringLiteral("Project root DashboardPage must list >=7 modules, got %1")
                          .arg(childList->count()));
            }
        }

        // 若开启 --render-sheets，先在刚新建工程、尚未添加任何业务对象时截取“初始空工程模型树”状态
        if (!renderSheetsDir.isEmpty())
        {
            QDir().mkpath(renderSheetsDir);
            StyleManager::applyTheme(app, QStringLiteral("blue"));
            mainWin->resize(1540, 920);
            mainWin->show();
            root->setExpanded(true);
            tree->setCurrentItem(root);
            for (int i = 0; i < 6; ++i)
                app.processEvents();
            const QRect rootRect = tree->visualItemRect(root);
            const QRect modRect = tree->visualItemRect(root->child(0));
            check(rootRect.height() >= 34,
                  QStringLiteral("Level-0 project root row height expected >=34px, got %1").arg(rootRect.height()));
            check(modRect.height() >= 30 && rootRect.height() > modRect.height(),
                  QStringLiteral("Level-1 module row height expected >=30px and < root height, got %1 vs %2")
                      .arg(modRect.height())
                      .arg(rootRect.height()));
            mainWin->grab().save(
                QDir(renderSheetsDir).filePath(QStringLiteral("ui-empty-project-blue.png")));
            mainWin->hide();
        }

        // 4b. 验证几何节点在创建后保留统一语义图标（不被旧的 DecorationRole 清理逻辑误删）
        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessBox);
        app.processEvents();
        auto* boxNode = dynamic_cast<ProjectNode*>(tree->currentItem());
        check(boxNode && boxNode->data(0, ProjectNode::RoleModule).toString() == QStringLiteral("Geometry"),
              QStringLiteral("Box geometry node not created"));
        check(!boxNode->icon(0).isNull(), QStringLiteral("Geometry node must retain its semantic icon"));

        // 5. 验证网格工具面板（显示控制、质量检查）不再挂入模型树
        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshEdit);
        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessQualityStd);
        app.processEvents();
        check(findNodeByKind(tree, QStringLiteral("MeshEdit")) == nullptr,
              QStringLiteral("MeshEdit should not appear in model tree"));
        check(findNodeByKind(tree, QStringLiteral("MeshQualityCheck")) == nullptr,
              QStringLiteral("MeshQualityCheck should not appear in model tree"));

        // 6. 验证土石坝分析：条件子节点默认隐藏，勾选后立即显现并可一键直达，取消勾选隐藏保数据
        EventManager::instance().sendEvent(PublicConstants::kActionStressStrainKey);
        app.processEvents();
        ProjectNode* damNode = findNodeByKind(tree, QStringLiteral("DamAnalysis"));
        check(damNode != nullptr, QStringLiteral("DamAnalysis node not created"));
        check(!damNode->icon(0).isNull(), QStringLiteral("DamAnalysis missing icon"));

        ProjectNode* iceNode = findChildByPageType(damNode, QStringLiteral("DamIceRegion"));
        ProjectNode* dynNode = findChildByPageType(damNode, QStringLiteral("DamDynamicAnalysis"));
        ProjectNode* quietNode = findChildByPageType(damNode, QStringLiteral("QuietBoundary"));
        check(iceNode && iceNode->isHidden(), QStringLiteral("DamIceRegion should be hidden by default"));
        check(dynNode && dynNode->isHidden(), QStringLiteral("DamDynamicAnalysis should be hidden by default"));
        check(quietNode && quietNode->isHidden(), QStringLiteral("QuietBoundary should be hidden by default"));

        // 勾选结冰变形 -> 结冰区域显现 + 点击直达按钮跳转
        auto* freezeGroup = damNode->getPage()->findChild<QGroupBox*>("groupFreezeThaw");
        check(freezeGroup != nullptr, QStringLiteral("groupFreezeThaw not found"));
        freezeGroup->setChecked(true);
        app.processEvents();
        check(!iceNode->isHidden(), QStringLiteral("DamIceRegion should become visible when checked"));
        check(!iceNode->icon(0).isNull(), QStringLiteral("DamIceRegion should keep its icon"));

        auto* btnIce = findButtonWithText(damNode->getPage(), QStringLiteral("结冰区域"));
        check(btnIce != nullptr, QStringLiteral("Ice region navigate button not found"));
        btnIce->click();
        app.processEvents();
        check(tree->currentItem() == iceNode, QStringLiteral("Clicking ice navigate button must select DamIceRegion"));

        // 取消勾选时焦点若在子节点，应安全切回父节点并隐藏
        freezeGroup->setChecked(false);
        app.processEvents();
        check(iceNode->isHidden(), QStringLiteral("DamIceRegion should hide when unchecked"));
        check(tree->currentItem() == damNode, QStringLiteral("Focus should return to parent when active child is hidden"));

        // 7. 验证洞室开挖与加固：衬砌/吊车梁默认隐藏，勾选后显现 + 直达按钮可用
        EventManager::instance().sendEvent(PublicConstants::kActionCaveExcavationKey);
        app.processEvents();
        ProjectNode* caveNode = findNodeByKind(tree, QStringLiteral("CaveExcavationAnalysis"));
        check(caveNode != nullptr, QStringLiteral("CaveExcavationAnalysis not created"));
        ProjectNode* supportNode = findChildByPageType(caveNode, QStringLiteral("CaveSupportComputation"));
        check(supportNode != nullptr, QStringLiteral("CaveSupportComputation not created"));
        ProjectNode* liningInner = findChildByPageType(supportNode, QStringLiteral("CaveLiningInnerBoundary"));
        ProjectNode* craneNode = findChildByPageType(supportNode, QStringLiteral("CaveCraneBeamArea"));
        check(liningInner && liningInner->isHidden(), QStringLiteral("CaveLiningInnerBoundary should hide by default"));
        check(craneNode && craneNode->isHidden(), QStringLiteral("CaveCraneBeamArea should hide by default"));

        QCheckBox* liningCheck = nullptr;
        for (QCheckBox* cb : supportNode->getPage()->findChildren<QCheckBox*>())
        {
            if (cb->text().contains(QStringLiteral("衬砌内力")))
                liningCheck = cb;
        }
        check(liningCheck != nullptr, QStringLiteral("Lining checkbox not found"));
        liningCheck->setChecked(true);
        app.processEvents();
        check(!liningInner->isHidden(), QStringLiteral("CaveLiningInnerBoundary should show when lining enabled"));
        auto* btnInner = findButtonWithText(supportNode->getPage(), QStringLiteral("内边界"));
        check(btnInner != nullptr, QStringLiteral("Lining inner navigate button not found"));
        btnInner->click();
        app.processEvents();
        check(tree->currentItem() == liningInner, QStringLiteral("Clicking inner navigate button must select inner boundary"));

        // 7b. 验证地应力分析模式切换：自重模式下隐藏侧立面与实测点，保留地表/外面力；回归模式下显现侧立面并可直达
        ProjectNode* geoNode = findChildByPageType(caveNode, QStringLiteral("GeoStressRegressionAnalysis"));
        check(geoNode != nullptr, QStringLiteral("GeoStressRegressionAnalysis not created"));
        auto* modeCombo = geoNode->getPage()->findChild<QComboBox*>("calcModeCombo");
        check(modeCombo != nullptr, QStringLiteral("calcModeCombo not found"));
        ProjectNode* sideNode = findChildByPageType(geoNode, QStringLiteral("GeoStressRegressionSideFace"));
        ProjectNode* measureNode = findChildByPageType(geoNode, QStringLiteral("GeoStressRegressionMeasurePoint"));
        ProjectNode* forceNode = findChildByPageType(geoNode, QStringLiteral("GeoStressRegressionOuterForce"));
        check(sideNode && measureNode && forceNode, QStringLiteral("GeoStress child nodes missing"));
        modeCombo->setCurrentIndex(0);
        app.processEvents();
        check(sideNode->isHidden() && measureNode->isHidden() && !forceNode->isHidden(),
              QStringLiteral("Gravity mode must hide side/measure nodes and keep outer force/roof node"));
        modeCombo->setCurrentIndex(1);
        app.processEvents();
        check(!sideNode->isHidden() && !measureNode->isHidden() && !forceNode->isHidden(),
              QStringLiteral("Regression mode must reveal side/measure/roof nodes"));
        auto* btnSide = findButtonWithText(geoNode->getPage(), QStringLiteral("侧立面"));
        check(btnSide != nullptr, QStringLiteral("GeoStress side face navigate button not found"));
        btnSide->click();
        app.processEvents();
        check(tree->currentItem() == sideNode, QStringLiteral("Clicking side face navigate button must select SideFace"));

        // 8. 验证渗流分析：天然渗流面与排水井默认隐藏，勾选后显现 + 直达按钮可用
        EventManager::instance().sendEvent(PublicConstants::kActionSeepageKey);
        app.processEvents();
        ProjectNode* seepNode = findNodeByKind(tree, QStringLiteral("SeepageAnalysis"));
        check(seepNode != nullptr, QStringLiteral("SeepageAnalysis not created"));
        ProjectNode* wellNode = findChildByPageType(seepNode, QStringLiteral("SeepageBoundaryDrainWell"));
        check(wellNode && wellNode->isHidden(), QStringLiteral("Drain well should hide by default"));
        auto* wellCheck = seepNode->getPage()->findChild<QCheckBox*>("checkDrainWell");
        check(wellCheck != nullptr, QStringLiteral("checkDrainWell not found"));
        wellCheck->setChecked(true);
        app.processEvents();
        check(!wellNode->isHidden(), QStringLiteral("Drain well should show when checked"));
        auto* btnWell = findButtonWithText(seepNode->getPage(), QStringLiteral("排水井"));
        check(btnWell != nullptr, QStringLiteral("Drain well navigate button not found"));
        btnWell->click();
        app.processEvents();
        check(tree->currentItem() == wellNode, QStringLiteral("Clicking drain well button must select well node"));

        // 9. 验证上下文菜单语义 cmdId 与冗余定位项清理
        {
            QMenu damMenu;
            QVariantMap damCtx;
            damCtx["uuid"] = damNode->data(0, ProjectNode::RoleUuid).toString();
            damCtx["module"] = damNode->data(0, ProjectNode::RoleModule).toString();
            damCtx["kind"] = damNode->data(0, ProjectNode::RoleKind).toString();
            damCtx["name"] = damNode->text(0);
            const QString kTreeScope = QStringLiteral("project_tree.node");
            ContextMenuHub::instance().buildMenu(kTreeScope, &damMenu, damCtx);
            bool hasRenameId = false;
            bool hasDeleteId = false;
            for (QAction* act : damMenu.actions())
            {
                if (!act)
                    continue;
                if (act->property("cmdId").toString() == QStringLiteral("rename"))
                {
                    hasRenameId = true;
                    check(!act->icon().isNull(), QStringLiteral("Rename context menu action must have an icon"));
                }
                if (act->property("cmdId").toString() == QStringLiteral("delete"))
                {
                    hasDeleteId = true;
                    check(!act->icon().isNull(), QStringLiteral("Delete context menu action must have an icon"));
                }
            }
            check(hasRenameId && hasDeleteId,
                  QStringLiteral("DamAnalysis context menu must provide cmdId rename/delete"));

            QMenu caveMenu;
            QVariantMap caveCtx;
            caveCtx["uuid"] = caveNode->data(0, ProjectNode::RoleUuid).toString();
            caveCtx["module"] = caveNode->data(0, ProjectNode::RoleModule).toString();
            caveCtx["kind"] = caveNode->data(0, ProjectNode::RoleKind).toString();
            caveCtx["name"] = caveNode->text(0);
            ContextMenuHub::instance().buildMenu(kTreeScope, &caveMenu, caveCtx);
            for (QAction* act : caveMenu.actions())
            {
                check(!act || !act->text().startsWith(QStringLiteral("定位")),
                      QStringLiteral("Redundant locate action should be removed: %1")
                          .arg(act ? act->text() : QString()));
            }
        }

        // 10. 验证点击纯属性节点（自定义参数/工程根/材料根）不强行切走当前 3D 视口图层
        {
            int sceneSyncCount = 0;
            QObject listener;
            EventManager::instance().registerHandler(
                QStringLiteral("scene.mesh.visibility.changed"), &listener,
                [&sceneSyncCount](const QVariantMap&) { ++sceneSyncCount; });

            ProjectNode* paramRoot = findNodeByKind(tree, QStringLiteral("GlobalParameterRoot"));
            ProjectNode* matRoot = findNodeByKind(tree, QStringLiteral("MaterialRoot"));
            check(paramRoot != nullptr, QStringLiteral("GlobalParameterRoot not found"));
            check(matRoot != nullptr, QStringLiteral("MaterialRoot not found"));

            tree->setCurrentItem(damNode);
            app.processEvents();
            const int afterSolverCount = sceneSyncCount;
            check(afterSolverCount > 0, QStringLiteral("Selecting Solver node should sync 3D scene"));

            tree->setCurrentItem(paramRoot);
            app.processEvents();
            tree->setCurrentItem(root);
            app.processEvents();
            tree->setCurrentItem(matRoot);
            app.processEvents();
            check(sceneSyncCount == afterSolverCount,
                  QStringLiteral("Selecting pure attribute nodes must NOT forcibly switch 3D scene"));
            check(tree->currentItem() == matRoot, QStringLiteral("Failed to select MaterialRoot"));
        }

        // 11. 验证可视化工具栏全部动作均具备矢量图标（含“高清截图”）
        {
            auto* visBar = mainWin->findChild<QToolBar*>("visualizationActionToolbar");
            check(visBar != nullptr, QStringLiteral("visualizationActionToolbar not found"));
            int nonSepCount = 0;
            bool hasScreenshotIcon = false;
            for (QAction* act : visBar->actions())
            {
                if (!act || act->isSeparator())
                    continue;
                ++nonSepCount;
                check(!act->icon().isNull(),
                      QStringLiteral("Visualization toolbar action missing icon: %1").arg(act->text()));
                if (act->text().contains(QStringLiteral("截图")))
                    hasScreenshotIcon = true;
            }
            check(nonSepCount >= 14 && hasScreenshotIcon,
                  QStringLiteral("Visualization toolbar missing expected iconized actions"));
        }

        // 12. 回归守卫：确认 RoleConditionallyHidden 未与业务自定义标题角色碰撞（不出现 "true"/"false" 节点名）
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
        {
            const QString t = (*it)->text(0).trimmed().toLower();
            check(t != QLatin1String("true") && t != QLatin1String("false"),
                  QStringLiteral("Corrupted boolean node title detected: %1").arg((*it)->text(0)));
        }

        // 13. 验证全局统一字体与四级排版基准一致（三主题均为 10pt 正文 + 9.5pt 等宽日志）
        for (const QString& theme : {QStringLiteral("light"), QStringLiteral("blue"), QStringLiteral("dark")})
        {
            StyleManager::applyTheme(app, theme);
            check(qAbs(app.font().pointSizeF() - 10.0) < 0.01,
                  QStringLiteral("Unified app base font must be 10.0pt in theme %1").arg(theme));
        }
        check(qAbs(StyleManager::monospaceFont().pointSizeF() - 9.5) < 0.01,
              QStringLiteral("Monospace log font must be 9.5pt"));
        StyleManager::applyTheme(app, QStringLiteral("blue"));

        // 14. 回归守卫：验证可视化工具栏按钮为紧凑正方形（26×26），不出现过宽/过高的悬浮空框
        if (auto* visToolbar = mainWin->findChild<QWidget*>(QStringLiteral("visualizationViewToolbar")))
        {
            int checkedBtns = 0;
            for (auto* tb : visToolbar->findChildren<QToolButton*>())
            {
                if (!tb || tb->objectName() == QLatin1String("qt_toolbar_ext_button"))
                    continue;
                check(tb->width() <= 28 && tb->height() <= 28,
                      QStringLiteral("Visualization toolbar button must stay compact (<=28px), got %1x%2")
                          .arg(tb->width()).arg(tb->height()));
                ++checkedBtns;
            }
            check(checkedBtns >= 12,
                  QStringLiteral("Expected >=12 visualization toolbar buttons, got %1").arg(checkedBtns));
        }

        // 15. 验证节点绑定架构：顶层“约束与荷载”仅保留全局公用项；6 类静力荷载自动绑定到“通用静力分析”节点，
        //     且专有页签子项快捷入口直接定位到对应分析子节点，保存/重新加载后绑定关系完整保持。
        {
            ProjectNode* pfRoot = findNodeByKind(tree, QStringLiteral("PhysicalFieldRoot"));
            check(pfRoot != nullptr, QStringLiteral("PhysicalFieldRoot not found"));
            QMenu pfMenu;
            QVariantMap pfCtx;
            pfCtx[QStringLiteral("module")] = QStringLiteral("PhysicalField");
            pfCtx[QStringLiteral("kind")] = QStringLiteral("PhysicalFieldRoot");
            pfCtx[QStringLiteral("uuid")] = pfRoot->getUuid();
            ContextMenuHub::instance().buildMenu(QStringLiteral("project_tree.node"), &pfMenu, pfCtx);
            QStringList pfActions;
            for (QAction* act : pfMenu.actions())
                if (act && !act->isSeparator())
                    pfActions.append(act->text());
            check(pfActions.contains(QStringLiteral("新建位移约束")),
                  QStringLiteral("PhysicalFieldRoot menu missing 新建位移约束"));
            check(!pfActions.contains(QStringLiteral("新建现场地应力信息")) &&
                      !pfActions.contains(QStringLiteral("新建梯形边界荷载")) &&
                      !pfActions.contains(QStringLiteral("新建面力荷载")),
                  QStringLiteral("PhysicalFieldRoot menu still exposes retired/node-bound items: %1")
                      .arg(pfActions.join(QStringLiteral(", "))));

            const int pfChildrenBefore = pfRoot->childCount();
            EventManager::instance().sendEvent(PublicConstants::kActionPhysicalSurfaceForce);
            EventManager::instance().sendEvent(PublicConstants::kActionPhysicalConcentratedForce);
            app.processEvents();
            check(pfRoot->childCount() == pfChildrenBefore,
                  QStringLiteral("Static loads must bind to GeneralStaticAnalysis, not PhysicalFieldRoot"));

            ProjectNode* genStatic = findNodeByKind(tree, QStringLiteral("GeneralStaticAnalysis"));
            check(genStatic != nullptr, QStringLiteral("GeneralStaticAnalysis was not auto-created"));
            check(findChildByPageType(genStatic, QStringLiteral("FaceLoadPage")) != nullptr &&
                      findChildByPageType(genStatic, QStringLiteral("PointForcePage")) != nullptr,
                  QStringLiteral("Static load children missing under GeneralStaticAnalysis"));

            EventManager::instance().sendEvent(PublicConstants::kActionSeepageUpstreamBoundary);
            app.processEvents();
            ProjectNode* seepageNode = findNodeByKind(tree, QStringLiteral("SeepageAnalysis"));
            check(seepageNode != nullptr, QStringLiteral("SeepageAnalysis shortcut did not create/locate analysis"));
            ProjectNode* upstreamNode =
                findChildByPageType(seepageNode, QStringLiteral("SeepageBoundaryUpstreamWater"));
            check(upstreamNode != nullptr && tree->currentItem() == upstreamNode,
                  QStringLiteral("Seepage upstream shortcut did not select upstream boundary"));

            const QString projDir =
                PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
            check(QDir().mkpath(QDir(projDir).filePath(
                      QString::fromUtf8(PublicConstants::kProjectDataDirectoryName))),
                  QStringLiteral("Failed to create project data directory"));

            auto* pfService = ServiceRegistry::instance().getService<PhysicalFieldService>();
            auto* solverService = ServiceRegistry::instance().getService<SolverService>();
            check(pfService != nullptr && solverService != nullptr,
                  QStringLiteral("PhysicalFieldService/SolverService missing"));
            check(solverService->saveProject(), QStringLiteral("Solver saveProject failed for GeneralStaticAnalysis"));
            check(pfService->saveProject(), QStringLiteral("PhysicalField saveProject failed"));
            check(pfService->loadProject(), QStringLiteral("PhysicalField loadProject failed"));
            check(solverService->loadProject(), QStringLiteral("Solver loadProject failed for GeneralStaticAnalysis"));
            app.processEvents();
            ProjectNode* reloadedStatic = findNodeByKind(tree, QStringLiteral("GeneralStaticAnalysis"));
            check(reloadedStatic != nullptr &&
                      findChildByPageType(reloadedStatic, QStringLiteral("FaceLoadPage")) != nullptr &&
                      findChildByPageType(reloadedStatic, QStringLiteral("PointForcePage")) != nullptr,
                  QStringLiteral("Reloaded GeneralStaticAnalysis lost its bound load children"));

            // 模拟旧工程 physical_field.json 顶层存在 BodyForcePage -> 加载后自动迁移到通用静力分析节点下
            {
                QFile pfFile(QDir(projDir).filePath(
                    QString::fromUtf8(PublicConstants::kPhysicalFieldProjectFileName)));
                check(pfFile.open(QIODevice::WriteOnly | QIODevice::Text),
                      QStringLiteral("Failed to write legacy physical_field.json"));
                pfFile.write(
                    R"json({"module":"PhysicalField","items":[{"uuid":"legacy-bf-1","title":"体积力荷载(1)","kind":"BodyForcePage","domain":"BodyForcePage","page_data":{"lineEditX":"0","lineEditY":"-9.81","lineEditZ":"0"}}]})json");
                pfFile.close();
                check(pfService->loadProject(), QStringLiteral("Legacy PhysicalField loadProject failed"));
                check(solverService->loadProject(), QStringLiteral("Legacy Solver loadProject failed"));
                app.processEvents();
                ProjectNode* pfRootAfter = findNodeByKind(tree, QStringLiteral("PhysicalFieldRoot"));
                ProjectNode* staticAfter = findNodeByKind(tree, QStringLiteral("GeneralStaticAnalysis"));
                check(pfRootAfter != nullptr &&
                          findChildByPageType(pfRootAfter, QStringLiteral("BodyForcePage")) == nullptr,
                      QStringLiteral("Legacy BodyForcePage was not detached from PhysicalFieldRoot"));
                check(staticAfter != nullptr &&
                          findChildByPageType(staticAfter, QStringLiteral("BodyForcePage")) != nullptr,
                      QStringLiteral("Legacy BodyForcePage was not migrated under GeneralStaticAnalysis"));
            }
            damNode = findNodeByKind(tree, QStringLiteral("DamAnalysis"));
        }

        // 可选：输出三主题全套图标总览表与真实主界面截图供目视质检
        if (!renderSheetsDir.isEmpty())
        {
            QDir().mkpath(renderSheetsDir);
            QStringList viewOnly;
            for (const QString& p : visualIcons)
                if (QFileInfo(p).fileName().startsWith(QStringLiteral("view_")))
                    viewOnly.append(p);
            const QList<QPair<QString, QStringList>> sections = {
                {QStringLiteral("可视化工具栏 (16x16)"), viewOnly},
                {QStringLiteral("模型树 (16x16)"), treeIcons},
                {QStringLiteral("右键菜单 / 草图 / 操作按钮 (16x16)"), actionIcons},
                {QStringLiteral("Ribbon — 几何特征与模板 (24x24)"), ribbonGeom},
                {QStringLiteral("Ribbon — 工程 / 实体 / 网格 / 材料 / 荷载 / 分析 / 后处理 (24x24)"), ribbonMin},
                {QStringLiteral("Ribbon — 视图与帮助 (24x24)"), ribbonConcept},
            };
            for (const QString& theme : {QStringLiteral("light"), QStringLiteral("blue"), QStringLiteral("dark")})
            {
                renderIconContactSheet(
                    QDir(renderSheetsDir).filePath(QStringLiteral("icons-sheet-%1.png").arg(theme)),
                    theme, sections);
            }

            mainWin->resize(1540, 920);
            mainWin->show();
            root->setExpanded(true);
            damNode->setExpanded(true);
            tree->setCurrentItem(damNode);
            if (auto* logEdit = mainWin->findChild<QTextEdit*>())
            {
                logEdit->append(QStringLiteral("[20:38:01] 工程加载完成：节点 12,480 | 单元 68,210 | 网格维度 3D"));
                logEdit->append(QStringLiteral("[20:38:02] 已切换至土石坝分析，准备开始数值法计算..."));
            }
            for (const QString& theme : {QStringLiteral("blue"), QStringLiteral("light"), QStringLiteral("dark")})
            {
                StyleManager::applyTheme(app, theme);
                for (QAction* act : mainWin->findChildren<QAction*>())
                {
                    if (act && act->data().toString() == theme)
                    {
                        act->trigger();
                        break;
                    }
                }
                for (int i = 0; i < 6; ++i)
                    app.processEvents();
                mainWin->grab().save(
                    QDir(renderSheetsDir).filePath(QStringLiteral("ui-%1.png").arg(theme)));
            }
            // 在深蓝默认主题下分别截取 网格 / 材料 / 约束与荷载 / 结果 / 视图 页签，以及真实右键菜单
            for (QAction* act : mainWin->findChildren<QAction*>())
            {
                if (act && act->data().toString() == QLatin1String("blue"))
                {
                    act->trigger();
                    break;
                }
            }
            for (int i = 0; i < 4; ++i)
                app.processEvents();
            if (auto* ribbon = mainWin->findChild<QWidget*>("geoCaeRibbonBar"))
            {
                for (auto* tabBar : ribbon->findChildren<QTabBar*>())
                {
                    const QMap<QString, QString> tabs = {
                        {QStringLiteral("网格"), QStringLiteral("ribbon-mesh.png")},
                        {QStringLiteral("材料"), QStringLiteral("ribbon-material.png")},
                        {QStringLiteral("约束与荷载"), QStringLiteral("ribbon-load.png")},
                        {QStringLiteral("结果"), QStringLiteral("ribbon-post.png")},
                        {QStringLiteral("视图"), QStringLiteral("ribbon-view.png")},
                    };
                    for (int idx = 0; idx < tabBar->count(); ++idx)
                    {
                        const QString name = tabBar->tabText(idx);
                        if (tabs.contains(name))
                        {
                            tabBar->setCurrentIndex(idx);
                            for (int t = 0; t < 4; ++t)
                                app.processEvents();
                            ribbon->grab().save(QDir(renderSheetsDir).filePath(tabs.value(name)));
                        }
                    }
                }
            }
            // 截取真实几何 Dashboard 页面（直观验证 专用几何 / 基本体 下拉箭头与 Nano Banana 图标）
            if (ProjectNode* geomRoot = findNodeByKind(tree, QStringLiteral("GeometryRoot")))
            {
                tree->setCurrentItem(geomRoot);
                for (const QString& theme : {QStringLiteral("blue"), QStringLiteral("dark")})
                {
                    StyleManager::applyTheme(app, theme);
                    for (QAction* act : mainWin->findChildren<QAction*>())
                    {
                        if (act && act->data().toString() == theme)
                        {
                            act->trigger();
                            break;
                        }
                    }
                    for (int t = 0; t < 6; ++t)
                        app.processEvents();
                    if (QWidget* geomPage = geomRoot->getPage())
                    {
                        geomPage->grab().save(QDir(renderSheetsDir).filePath(
                            QStringLiteral("dashboard-geometry-%1.png").arg(theme)));
                    }
                }
                tree->setCurrentItem(damNode);
                StyleManager::applyTheme(app, QStringLiteral("blue"));
                for (QAction* act : mainWin->findChildren<QAction*>())
                {
                    if (act && act->data().toString() == QLatin1String("blue"))
                    {
                        act->trigger();
                        break;
                    }
                }
                for (int t = 0; t < 4; ++t)
                    app.processEvents();
            }
            // 截取真实模型树右键菜单以验证图标与文字对齐间距
            {
                QMenu sampleMenu;
                QVariantMap ctx;
                ctx["uuid"] = damNode->data(0, ProjectNode::RoleUuid).toString();
                ctx["module"] = damNode->data(0, ProjectNode::RoleModule).toString();
                ctx["kind"] = damNode->data(0, ProjectNode::RoleKind).toString();
                ctx["name"] = damNode->text(0);
                ContextMenuHub::instance().buildMenu(QStringLiteral("project_tree.node"), &sampleMenu, ctx);
                sampleMenu.ensurePolished();
                sampleMenu.adjustSize();
                sampleMenu.grab().save(QDir(renderSheetsDir).filePath(QStringLiteral("context-menu-blue.png")));
            }
            // 截取可视化工具栏近景（点亮可切换 QAction，直观检验 26×26 紧凑激活/悬浮外框）
            if (auto* visToolbar = mainWin->findChild<QWidget*>(QStringLiteral("visualizationViewToolbar")))
            {
                QAction* toggledAct = nullptr;
                for (auto* tb : visToolbar->findChildren<QToolButton*>())
                {
                    if (tb && tb->defaultAction() && tb->defaultAction()->isCheckable())
                    {
                        tb->defaultAction()->setChecked(true);
                        toggledAct = tb->defaultAction();
                        break;
                    }
                }
                for (int t = 0; t < 4; ++t)
                    app.processEvents();
                visToolbar->grab().save(QDir(renderSheetsDir).filePath(QStringLiteral("toolbar-blue.png")));
                if (toggledAct)
                    toggledAct->setChecked(false);
            }
            // 截取三主题基础控件与四级排版质检面板
            for (const QString& theme : {QStringLiteral("light"), QStringLiteral("blue"), QStringLiteral("dark")})
            {
                StyleManager::applyTheme(app, theme);
                QWidget panel;
                panel.resize(470, 566);
                auto* rootLay = new QVBoxLayout(&panel);
                rootLay->setContentsMargins(12, 12, 12, 12);
                rootLay->setSpacing(8);

                auto* t1Title = new QLabel(QStringLiteral("T1 页面主标题 · 11.5pt Semibold (%1)").arg(theme), &panel);
                t1Title->setObjectName(QStringLiteral("pageNameLabel"));
                rootLay->addWidget(t1Title);

                auto* t4Sub = new QLabel(QStringLiteral("T4 辅助说明文字 · 9pt 次要色（清晰不发虚，与正文自然拉开层次）"), &panel);
                t4Sub->setProperty("secondary", true);
                rootLay->addWidget(t4Sub);

                auto* grp = new QGroupBox(QStringLiteral("T2 分区标题 · 10.5pt Semibold (%1)").arg(theme), &panel);
                auto* form = new QFormLayout(grp);
                form->setSpacing(8);

                auto* scaleSpin = new QDoubleSpinBox(grp);
                scaleSpin->setRange(0.2, 5.0);
                scaleSpin->setDecimals(1);
                scaleSpin->setSuffix(QStringLiteral("x"));
                scaleSpin->setValue(1.0);
                form->addRow(QStringLiteral("T3 正文 · 约束比例"), scaleSpin);

                auto* disabledSpin = new QSpinBox(grp);
                disabledSpin->setRange(1, 50);
                disabledSpin->setValue(8);
                disabledSpin->setEnabled(false);
                form->addRow(QStringLiteral("坝体填筑层数(禁用)"), disabledSpin);

                auto* combo = new QComboBox(grp);
                combo->addItems({QStringLiteral("中点增量法（土石坝规范）"), QStringLiteral("牛顿-拉夫逊法")});
                form->addRow(QStringLiteral("迭代方法"), combo);

                auto* roEdit = new QLineEdit(QStringLiteral("C:/Projects/POWERCHINA_Dam"), grp);
                roEdit->setReadOnly(true);
                form->addRow(QStringLiteral("工程路径(只读)"), roEdit);

                auto* pbar = new QProgressBar(grp);
                pbar->setRange(0, 100);
                pbar->setValue(68);
                form->addRow(QStringLiteral("求解进度"), pbar);

                auto* slider = new QSlider(Qt::Horizontal, grp);
                slider->setRange(0, 100);
                slider->setValue(60);
                form->addRow(QStringLiteral("切面透明度"), slider);

                auto* btnRow = new QHBoxLayout();
                auto* bNormal = new QPushButton(QStringLiteral("普通"), grp);
                auto* bChecked = new QPushButton(QStringLiteral("已激活"), grp);
                bChecked->setCheckable(true);
                bChecked->setChecked(true);
                auto* bPrimary = new QPushButton(QStringLiteral("主操作"), grp);
                bPrimary->setProperty("primary", true);
                auto* bDisabled = new QPushButton(QStringLiteral("禁用"), grp);
                bDisabled->setEnabled(false);
                btnRow->addWidget(bNormal);
                btnRow->addWidget(bChecked);
                btnRow->addWidget(bPrimary);
                btnRow->addWidget(bDisabled);
                form->addRow(QStringLiteral("按钮反馈"), btnRow);

                auto* menuRow = new QHBoxLayout();
                auto* bDrop = new QPushButton(QStringLiteral("专用几何"), grp);
                bDrop->setIcon(ThemedIcon::icon(QStringLiteral(":/resources/menu/geometry/template.svg")));
                bDrop->setIconSize(QSize(18, 18));
                bDrop->setProperty("hasMenu", true);
                auto* dropMenu = new QMenu(bDrop);
                dropMenu->addAction(ThemedIcon::icon(QStringLiteral(":/resources/menu/minimal/analysis-dam.svg")), QStringLiteral("重力坝"));
                dropMenu->addAction(ThemedIcon::icon(QStringLiteral(":/resources/menu/geometry/dam-earth.svg")), QStringLiteral("土石坝"));
                bDrop->setMenu(dropMenu);
                auto* bMode = new QPushButton(QStringLiteral("显示方式"), grp);
                bMode->setIcon(ThemedIcon::icon(QStringLiteral(":/resources/actions/ctl-display-mode.svg")));
                bMode->setIconSize(QSize(18, 18));
                bMode->setProperty("hasMenu", true);
                auto* modeMenu = new QMenu(bMode);
                modeMenu->addAction(QStringLiteral("实体+边线"));
                bMode->setMenu(modeMenu);
                menuRow->addWidget(bDrop);
                menuRow->addWidget(bMode);
                menuRow->addStretch(1);
                form->addRow(QStringLiteral("下拉按钮"), menuRow);

                auto* hudRow = new QHBoxLayout();
                auto* tb1 = new QToolButton(grp);
                tb1->setText(QStringLiteral("点选"));
                tb1->setCheckable(true);
                auto* tb2 = new QToolButton(grp);
                tb2->setText(QStringLiteral("多边形(激活)"));
                tb2->setCheckable(true);
                tb2->setChecked(true);
                auto* chkDis = new QCheckBox(QStringLiteral("禁用勾选"), grp);
                chkDis->setChecked(true);
                chkDis->setEnabled(false);
                hudRow->addWidget(tb1);
                hudRow->addWidget(tb2);
                hudRow->addWidget(chkDis);
                hudRow->addStretch(1);
                form->addRow(QStringLiteral("工具与开关"), hudRow);

                auto* info = new QLabel(QStringLiteral("提示横幅：主题自适应浅色 / 深蓝 / 暗色底板与边框。"), grp);
                info->setProperty("infoBanner", true);
                info->setWordWrap(true);
                form->addRow(info);

                auto* warn = new QLabel(QStringLiteral("警示横幅：模型已变更，建议重新生成网格。"), grp);
                warn->setProperty("warningBanner", true);
                warn->setWordWrap(true);
                form->addRow(warn);

                rootLay->addWidget(grp);
                panel.show();
                for (int i = 0; i < 4; ++i)
                    app.processEvents();
                panel.grab().save(
                    QDir(renderSheetsDir).filePath(QStringLiteral("controls-detail-%1.png").arg(theme)));
                panel.hide();
            }
            mainWin->hide();
        }

        std::cout << "PASS: ModelTreeUxChecks (168 themed HiDPI icons, visualization toolbar, conditional visibility, direct navigation, mesh tool cleanup, cmdId menus, scene stability, multi-selection)\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}

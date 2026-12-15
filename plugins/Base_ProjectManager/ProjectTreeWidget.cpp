#include "ProjectTreeWidget.h"
#include "DashboardPage.h"
#include <SettingsLayout.h>

#include <ContextMenuHub.h>
#include <EventManager.h>
#include <PublicConstants.h>
#include <ThemedIcon.h>
#include <QHeaderView.h>
#include <services/UiFrameService.h>
#include <services/VisualWidgetService.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPalette>
#include <QPainter>
#include <QRegularExpression>
#include <QStyledItemDelegate>
#include <QVariant>
#include <StyleManager.h>

#include "ui_ProjectTreeWidget.h"

namespace
{
const QString kScope_ProjectTreeNode = QStringLiteral("project_tree.node");

QString normalizedPageTitle(QWidget* widget, QTreeWidgetItem* item)
{
    QString title;
    if (widget)
    {
        for (const QLatin1String& name : {QLatin1String("pageHeaderLabel"),
                                          QLatin1String("pageNameLabel"),
                                          QLatin1String("labelTitle")})
        {
            if (auto* header = widget->findChild<QLabel*>(name))
            {
                title = header->text().trimmed();
                if (!title.isEmpty())
                    break;
            }
        }
    }

    if (title.isEmpty() && item)
        title = item->text(0).trimmed();

    // Strip redundant " - 管理面板" suffix from dashboard headers and instance counts like (3)
    if (title.endsWith(QStringLiteral(" - 管理面板")))
        title.chop(7);
    title.remove(QRegularExpression(QStringLiteral("\\(\\d+\\)$")));
    return title.trimmed();
}

class ProjectTreeItemDelegate final : public QStyledItemDelegate
{
  public:
    explicit ProjectTreeItemDelegate(QTreeWidget* tree)
        : QStyledItemDelegate(tree), m_tree(tree)
    {
    }

    static int itemDepth(const QModelIndex& index)
    {
        int d = 0;
        for (QModelIndex p = index.parent(); p.isValid(); p = p.parent())
            ++d;
        return d;
    }

    int visibleChildCount(const QModelIndex& index) const
    {
        if (!m_tree || !index.isValid())
            return 0;
        const int total = index.model() ? index.model()->rowCount(index) : 0;
        if (total <= 0)
            return 0;
        int visible = 0;
        for (int r = 0; r < total; ++r)
        {
            const QModelIndex childIdx = index.model()->index(r, 0, index);
            if (!m_tree->isRowHidden(r, index))
                ++visible;
            Q_UNUSED(childIdx);
        }
        return visible;
    }

    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (!option)
            return;
        const int depth = itemDepth(index);
        if (depth == 0)
        {
            option->font.setPointSizeF(11.0);
            option->font.setWeight(QFont::DemiBold);
            option->decorationSize = QSize(20, 20);
        }
        else if (depth == 1)
        {
            option->font.setPointSizeF(10.5);
            option->font.setWeight(QFont::DemiBold);
            option->decorationSize = QSize(18, 18);
        }
        else
        {
            option->font.setPointSizeF(10.0);
            option->font.setWeight(option->state.testFlag(QStyle::State_Selected)
                                       ? QFont::DemiBold
                                       : QFont::Normal);
            option->decorationSize = QSize(16, 16);
        }
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QSize sz = QStyledItemDelegate::sizeHint(option, index);
        const int depth = itemDepth(index);
        const int minH = (depth == 0) ? 36 : (depth == 1 ? 32 : 29);
        sz.setHeight(qMax(minH, sz.height()));
        return sz;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        if (!painter)
            return;

        const int depth = itemDepth(index);
        const int count = (depth == 1) ? visibleChildCount(index) : 0;

        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);

        // Paint standard item (selection, hover, icon, text) with badge clearance if needed.
        QStyledItemDelegate::paint(painter, opt, index);

        const QString theme = StyleManager::currentThemeName();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        if (opt.state.testFlag(QStyle::State_Selected))
        {
            // Sleek rounded accent pill anchored along the true left edge of the tree viewport.
            const QColor accent = (theme == QLatin1String("dark"))   ? QColor(QStringLiteral("#6aa6d1"))
                                  : (theme == QLatin1String("blue")) ? QColor(QStringLiteral("#1e6bc0"))
                                                                     : QColor(QStringLiteral("#2f6f9f"));
            painter->save();
            if (m_tree && m_tree->viewport())
                painter->setClipRect(m_tree->viewport()->rect());
            painter->setPen(Qt::NoPen);
            painter->setBrush(accent);
            const QRectF barRect(2.0, option.rect.top() + 5.0, 3.0,
                                 qMax(12.0, option.rect.height() - 10.0));
            painter->drawRoundedRect(barRect, 1.5, 1.5);
            painter->restore();
        }

        if (depth == 0)
        {
            // Subtle full-width bottom anchor rule under the Project Root row.
            const QColor sep = (theme == QLatin1String("dark"))   ? QColor(QStringLiteral("#3a4550"))
                               : (theme == QLatin1String("blue")) ? QColor(QStringLiteral("#bfd7ef"))
                                                                  : QColor(QStringLiteral("#dfe4e8"));
            painter->save();
            if (m_tree && m_tree->viewport())
                painter->setClipRect(m_tree->viewport()->rect());
            painter->setPen(QPen(sep, 1.0));
            painter->drawLine(QPointF(10.0, option.rect.bottom() - 0.5),
                              QPointF(option.rect.right() - 10.0, option.rect.bottom() - 0.5));
            painter->restore();
        }
        else if (depth == 1 && count > 0)
        {
            // Whisper-quiet right-aligned child count pill for populated module pillars.
            const QString badgeText = QString::number(count);
            QFont badgeFont = opt.font;
            badgeFont.setPointSizeF(8.5);
            badgeFont.setWeight(QFont::DemiBold);
            painter->setFont(badgeFont);

            const QFontMetrics fm(badgeFont);
            const int pillW = qMax(20, fm.horizontalAdvance(badgeText) + 12);
            const int pillH = 18;
            const int rightMargin = 8;
            const QRect pillRect(option.rect.right() - rightMargin - pillW,
                                 option.rect.center().y() - pillH / 2, pillW, pillH);

            if (pillRect.left() > option.rect.left() + 80)
            {
                const bool selected = opt.state.testFlag(QStyle::State_Selected);
                QColor pillBg;
                QColor pillFg;
                if (theme == QLatin1String("dark"))
                {
                    pillBg = selected ? QColor(QStringLiteral("#466a8c"))
                                      : QColor(QStringLiteral("#323c46"));
                    pillFg = selected ? QColor(QStringLiteral("#f0f6fb"))
                                      : QColor(QStringLiteral("#a8bac9"));
                }
                else if (theme == QLatin1String("blue"))
                {
                    pillBg = selected ? QColor(QStringLiteral("#9ec6ee"))
                                      : QColor(QStringLiteral("#d6e7f8"));
                    pillFg = selected ? QColor(QStringLiteral("#0a3261"))
                                      : QColor(QStringLiteral("#23558a"));
                }
                else
                {
                    pillBg = selected ? QColor(QStringLiteral("#cedce3"))
                                      : QColor(QStringLiteral("#edf1f4"));
                    pillFg = selected ? QColor(QStringLiteral("#1d3e52"))
                                      : QColor(QStringLiteral("#4a5b68"));
                }
                painter->setPen(Qt::NoPen);
                painter->setBrush(pillBg);
                painter->drawRoundedRect(QRectF(pillRect), 9.0, 9.0);
                painter->setPen(pillFg);
                painter->drawText(pillRect, Qt::AlignCenter, badgeText);
            }
        }

        painter->restore();
    }

  private:
    QTreeWidget* m_tree = nullptr;
};
}

ProjectTreeWidget::ProjectTreeWidget(QWidget* parent)
    : QWidget(parent), ui(new Ui::ProjectTreeWidget)
{
    ui->setupUi(this);
    init();
}

ProjectTreeWidget::~ProjectTreeWidget()
{
    delete ui;
}

void ProjectTreeWidget::init()
{
    auto* layout = new QHBoxLayout(this);
    m_treeWidget = new QTreeWidget(this);
    layout->addWidget(m_treeWidget);
    layout->setContentsMargins(0, 0, 0, 0);

    applyTreeTheme();
    connect(m_treeWidget, &QTreeWidget::currentItemChanged, this,
            &ProjectTreeWidget::onCurItemChanged);
    connect(m_treeWidget, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem* item, int)
            {
                auto* node = dynamic_cast<ProjectNode*>(item);
                BasePage* page = node ? node->getPage() : nullptr;
                QWidget* widget = page ? page->getWidget() : nullptr;
                if (!widget || !widget->property("projectTreeDockPanel").toBool())
                    return;
                if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
                    uiFrame->setWidgetVisible(widget, true);
            });
}

void ProjectTreeWidget::applyTreeTheme()
{
    if (!m_treeWidget)
    {
        return;
    }

    m_treeWidget->setIndentation(20);
    m_treeWidget->setObjectName("projectTreeWidget");
    m_treeWidget->setColumnCount(1);
    m_treeWidget->header()->setVisible(false);
    //    m_treeWidget->setContextMenuPolicy(Qt::CustomContextMenu);
    m_treeWidget->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_treeWidget->setExpandsOnDoubleClick(true);
    m_treeWidget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_treeWidget->setAnimated(false);
    m_treeWidget->setUniformRowHeights(false);
    m_treeWidget->setIconSize(QSize(18, 18));
    m_treeWidget->setItemDelegate(new ProjectTreeItemDelegate(m_treeWidget));
    m_treeWidget->setRootIsDecorated(true);
    m_treeWidget->setItemsExpandable(true);
    m_treeWidget->setFocusPolicy(Qt::StrongFocus);
    m_treeWidget->installEventFilter(this);
    m_treeWidget->setHeaderLabel("Setting");
}
void ProjectTreeWidget::buildDefaultProjectTree(const QString& projectName)
{
    m_activeSettingsPage = nullptr;
    m_treeWidget->clear();
    nodeMap.clear();

    m_rootNode = new ProjectNode(projectName);
    m_rootNode->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    QFont rootFont = m_rootNode->font(0);
    rootFont.setWeight(QFont::DemiBold);
    m_rootNode->setFont(0, rootFont);
    m_rootNode->setData(0, Qt::UserRole, QVariant::fromValue(m_rootNode));
    m_rootNode->setData(0, ProjectNode::RoleModule, QStringLiteral("Project"));
    m_rootNode->setData(0, ProjectNode::RoleKind, QStringLiteral("ProjectRoot"));
    m_treeWidget->addTopLevelItem(m_rootNode);
    m_rootNode->setExpanded(true);
    m_treeWidget->setCurrentItem(m_rootNode);
}

void ProjectTreeWidget::onCurItemChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous)
{
    if (!current)
        return;

    // 建议使用 dynamic_cast 确保安全，或者确认 ProjectNode 继承自 QTreeWidgetItem
    auto* node = dynamic_cast<ProjectNode*>(current);
    if (!node)
        return;

    BasePage* page = node->getPage();
    if (!page)
    {
        page = new DashboardPage(node, this);
        node->setPage(page);
    }

    QWidget* widget = page->getWidget();
    if (widget && widget->property("projectTreeDockPanel").toBool())
    {
        page->applyDeferredLoadJson();
        page->beforeLoad();

        // Dock 型控制页是当前场景的辅助工具，不等同于切换到它所属的模块。
        // 例如在后处理云图中打开“网格显示控制”，应该只修改筛选条件，
        // 不能因为节点属于 Mesh 就把网格 Actor 强制显示出来覆盖云图。
        QWidget* activeWidget = m_activeSettingsPage ? m_activeSettingsPage->getWidget() : nullptr;
        const bool preserveActivePostScene =
            widget->property("preserveSceneOnActivation").toBool() &&
            activeWidget && activeWidget->property("postDisplayActive").toBool();
        if (!preserveActivePostScene)
            ensureSceneVisibleForCurrentNode(current);
        return;
    }

    // 1. 处理旧页面的卸载（同页重入不触发 unload）
    Q_UNUSED(previous);
    BasePage* prevPage = m_activeSettingsPage.data();
    if (prevPage && prevPage != page)
        prevPage->beforeUnload();

    // 2. 获取并配置新页面
    // 关键修正：确保新页面具有拉伸属性
    if (widget->sizePolicy().verticalPolicy() != QSizePolicy::Expanding)
    {
        widget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    }

    if (m_stackWidget->indexOf(widget) == -1)
    {
        m_stackWidget->addWidget(widget);
    }

    const bool switchedToDifferentPage = (prevPage != page);
    if (switchedToDifferentPage)
    {
        page->applyDeferredLoadJson();
        page->beforeLoad();
        CaeSettingsLayout::prepare(widget);
    }
    m_activeSettingsPage = page;
    m_stackWidget->setCurrentWidget(widget);

    const QString pageTitle = normalizedPageTitle(widget, current);
    if (!pageTitle.isEmpty())
        m_stackWidget->setWindowTitle(pageTitle);

    ensureSceneVisibleForCurrentNode(current);

    // 3. 强制更新 UI 几何结构
    widget->updateGeometry();
}

QString ProjectTreeWidget::resolveNodeModule(QTreeWidgetItem* node) const
{
    QTreeWidgetItem* cur = node;
    while (cur)
    {
        const QString module = cur->data(0, ProjectNode::RoleModule).toString();
        if (!module.isEmpty())
        {
            return module;
        }
        cur = cur->parent();
    }
    return QString();
}

void ProjectTreeWidget::ensureSceneVisibleForCurrentNode(QTreeWidgetItem* current)
{
    auto* visual=ServiceRegistry::instance().getService<VisualWidgetService>();
    if(!visual||!current)return;
    const QString module=resolveNodeModule(current);
    auto* node=dynamic_cast<ProjectNode*>(current);
    const QString kind = node ? node->data(0, ProjectNode::RoleKind).toString() : QString();
    // 纯属性/管理类节点不强行切换当前 3D 视口图层（例如看云图时查材料总览或自定义参数）
    if (module.isEmpty() || module == QLatin1String("Project") ||
        module == QLatin1String("GlobalParameter") || module == QLatin1String("SurrogateModel") ||
        (module == QLatin1String("Material") && kind != QLatin1String("MaterialEntry")))
    {
        return;
    }
    if(node&&node->getPage()&&node->getPage()->getWidget()
       &&node->getPage()->getWidget()->property("mesh.ownsScene").toBool())
    {
        visual->setGroupVisible(QStringLiteral("post"),false,false);
        visual->render();
        return;
    }
    const QString pageType=node&&node->getPage()?node->getPage()->getPageType():QString();
    const bool section=pageType.startsWith(QStringLiteral("SlopeLimitEquilibrium"));
    const bool meshAvailable=visual->getProp("mesh.imported.surface")||visual->getProp("mesh.imported.line")
        ||visual->getProp("mesh.global.surf")||visual->getProp("mesh.global.wire");
    const bool post=module==QLatin1String("PostProcessing") &&
        pageType!=QLatin1String(PublicConstants::kPagePostProcessComparison);
    const bool meshVisible=meshAvailable&&module!=QLatin1String("Geometry")&&!post&&!section;
    const bool geometryVisible=!post&&!section&&(module==QLatin1String("Geometry")||!meshAvailable);
    // Module visibility is a mask. Never overwrite each object's saved choice.
    visual->setGroupVisible(QStringLiteral("Geometry"),geometryVisible,false);
    visual->setGroupVisible(QStringLiteral("GeometryPreview"),geometryVisible,false);
    visual->setGroupVisible(QStringLiteral("网格"),meshVisible,false);
    visual->setGroupVisible(QStringLiteral("Mesh"),meshVisible,false);
    visual->setGroupVisible(QStringLiteral("post"),post,false);
    EventManager::instance().sendEvent(QStringLiteral("scene.mesh.visibility.changed"),
        {{QStringLiteral("visible"),meshVisible}});
    visual->render();
}

void ProjectTreeWidget::deletePage(QTreeWidgetItem* item)
{
    if (!item || !m_treeWidget)
    {
        return;
    }
    auto* node = dynamic_cast<ProjectNode*>(item);
    if (!node || !node->getChildren().isEmpty())
    {
        return;
    }

    if (BasePage* page = node->getPage())
    {
        if (m_activeSettingsPage == page)
            m_activeSettingsPage = nullptr;
        const QString uuid = page->getUuid();
        QWidget* widget = page->getWidget();
        m_stackWidget->removeWidget(widget);
        emit deletePageSig(uuid);
    }

    if (QTreeWidgetItem* parentItem = item->parent())
    {
        if (auto* parentNode = dynamic_cast<ProjectNode*>(parentItem))
        {
            parentNode->removeChild(node);
        }
    }

    delete node;
}

void ProjectTreeWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* node = dynamic_cast<ProjectNode*>(m_treeWidget->itemAt(event->pos()));
    if (!node)
        return;

    // 仅在点击项不在当前多选集合内时才切换焦点，保留几何/批量操作的多选集合
    if (!m_treeWidget->selectedItems().contains(node))
        m_treeWidget->setCurrentItem(node);

    QVariantMap ctx;
    ctx["uuid"] = node->data(0, ProjectNode::RoleUuid).toString();
    ctx["module"] = node->data(0, ProjectNode::RoleModule).toString();
    ctx["kind"] = node->data(0, ProjectNode::RoleKind).toString();
    ctx["name"] = node->text(0);

    QMenu menu(this);

    // 模块扩展：同步往菜单里塞 action
    ContextMenuHub::instance().buildMenu(kScope_ProjectTreeNode, &menu, ctx);

    // 工程根节点由 ProjectManager 自己管理，不交给各业务模块注册菜单。
    // 这里只提供“显示名称重命名”；工程目录和 .xml 清单文件路径保持不变。
    QAction* renameProjectAction = nullptr;
    if (node == m_rootNode)
    {
        if (!menu.isEmpty())
            menu.addSeparator();
        renameProjectAction = menu.addAction(
            ThemedIcon::icon(QStringLiteral(":/resources/actions/act-rename.svg")),
            QStringLiteral("重命名"));
    }

    if (menu.isEmpty())
        return;

    QAction* chosen = menu.exec(event->globalPos());
    // Closing a context menu also returns nullptr.  For non-root nodes the
    // project rename action is nullptr as well, so comparing the two pointers
    // directly used to treat a dismissed menu as "Rename".
    if (!renameProjectAction || chosen != renameProjectAction)
        return;

    bool accepted = false;
    QString newName = QInputDialog::getText(
        this, QStringLiteral("重命名工程"), QStringLiteral("工程名称"),
        QLineEdit::Normal, node->text(0), &accepted).trimmed();
    if (!accepted)
        return;
    if (newName.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("重命名工程"),
                             QStringLiteral("工程名称不能为空。"));
        return;
    }
    if (newName == node->text(0).trimmed())
        return;

    emit projectRenameRequested(newName);
}

void ProjectTreeWidget::deleteProjectNode(ProjectNode* node)
{
    if (!m_rootNode)
        return;
    // 页面析构的时候调用此函数
    for (ProjectNode* child : node->getChildren())
    {
        deleteProjectNode(child);
    }
    if (node->getPage())
    {
        BasePage* page = node->getPage();
        if (m_activeSettingsPage == page)
            m_activeSettingsPage = nullptr;
        QWidget* pageWidget = page->getWidget();
        if (pageWidget && pageWidget->property("projectTreeDockPanel").toBool())
            node->setPage(nullptr);
        else
            delete page;
    }
    delete node;
}

void ProjectTreeWidget::addTopLevelItem(QTreeWidgetItem* node)
{
    m_treeWidget->addTopLevelItem(node);
}

void ProjectTreeWidget::blockSignal(bool value)
{
    if (!m_treeWidget)
        return;

    if (value)
    {
        m_treeWidget->blockSignals(true);
    }
    else
    {
        m_treeWidget->blockSignals(false);
    }
}

void ProjectTreeWidget::triggerContextMenuShortcut(ProjectNode* node, bool isDelete)
{
    if (!node)
        return;

    if (!isDelete && node == m_rootNode)
    {
        bool accepted = false;
        const QString newName = QInputDialog::getText(
            this, QStringLiteral("重命名工程"), QStringLiteral("工程名称"),
            QLineEdit::Normal, node->text(0), &accepted);
        const QString trimmed = newName.trimmed();
        if (accepted && !trimmed.isEmpty() && trimmed != node->text(0))
            emit projectRenameRequested(trimmed);
        return;
    }

    QMenu menu(this);
    QVariantMap ctx;
    ctx.insert("uuid", node->data(0, ProjectNode::RoleUuid).toString());
    ctx.insert("module", node->data(0, ProjectNode::RoleModule).toString());
    ctx.insert("kind", node->data(0, ProjectNode::RoleKind).toString());
    ctx.insert("name", node->text(0));
    ctx.insert("projectTreeWidget", QVariant::fromValue(static_cast<QObject*>(this)));
    ContextMenuHub::instance().buildMenu(kScope_ProjectTreeNode, &menu, ctx);

    const QString targetCmdId = isDelete ? QStringLiteral("delete") : QStringLiteral("rename");
    for (QAction* act : menu.actions())
    {
        if (!act || act->isSeparator() || !act->isEnabled() || act->menu())
            continue;
        if (act->property("cmdId").toString() == targetCmdId)
        {
            act->trigger();
            return;
        }
    }

    const QString keyword = isDelete ? QStringLiteral("删除") : QStringLiteral("重命名");
    for (QAction* act : menu.actions())
    {
        if (!act || act->isSeparator() || !act->isEnabled() || act->menu())
            continue;
        if (act->text().contains(keyword))
        {
            act->trigger();
            return;
        }
    }
}

bool ProjectTreeWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_treeWidget && event && event->type() == QEvent::KeyPress)
    {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_F2)
        {
            if (auto* node = dynamic_cast<ProjectNode*>(m_treeWidget->currentItem()))
            {
                triggerContextMenuShortcut(node, ke->key() == Qt::Key_Delete);
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

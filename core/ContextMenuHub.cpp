#include "ContextMenuHub.h"
#include "ThemedIcon.h"

#include <QAction>
#include <QMenu>
#include <algorithm>

namespace
{
QString defaultContextActionIconPath(const QString& text, const QString& commandId)
{
    // 1. 优先匹配明确指令 ID 与基础编辑操作
    if (commandId == QLatin1String("delete") || text.contains(QStringLiteral("删除")) ||
        text.contains(QStringLiteral("移除")))
        return QStringLiteral(":/resources/actions/act-delete.svg");
    if (commandId == QLatin1String("rename") || text.contains(QStringLiteral("重命名")))
        return QStringLiteral(":/resources/actions/act-rename.svg");

    // 2. 领域语义直连 Nano Banana 2.5D 专业图标（涵盖管理面板快捷操作与右键菜单/子菜单）
    // 几何与模板
    if (text.contains(QStringLiteral("二维草图")) || text.contains(QStringLiteral("草图")))
        return QStringLiteral(":/resources/menu/geometry/sketch.svg");
    if (text.contains(QStringLiteral("等高线")) || text.contains(QStringLiteral("地形")))
        return QStringLiteral(":/resources/menu/geometry/terrain.svg");
    if (text.contains(QStringLiteral("专用几何")) || text.contains(QStringLiteral("模板")))
        return QStringLiteral(":/resources/menu/geometry/template.svg");
    if (text.contains(QStringLiteral("基本体")) || text.contains(QStringLiteral("长方体")))
        return QStringLiteral(":/resources/menu/minimal/cuboid.svg");
    if (text.contains(QStringLiteral("圆柱")))
        return QStringLiteral(":/resources/menu/minimal/cylinder.svg");
    if (text.contains(QStringLiteral("球体")))
        return QStringLiteral(":/resources/menu/minimal/sphere.svg");
    if (text.contains(QStringLiteral("圆锥")))
        return QStringLiteral(":/resources/menu/minimal/cone.svg");
    if (text.contains(QStringLiteral("圆环")))
        return QStringLiteral(":/resources/menu/minimal/torus.svg");
    if (text.contains(QStringLiteral("重力坝")))
        return QStringLiteral(":/resources/menu/minimal/analysis-dam.svg");
    if (text.contains(QStringLiteral("土石坝")))
        return QStringLiteral(":/resources/menu/geometry/dam-earth.svg");
    if (text.contains(QStringLiteral("边坡")))
        return QStringLiteral(":/resources/menu/minimal/analysis-slope.svg");
    if (text.contains(QStringLiteral("洞室")))
        return QStringLiteral(":/resources/menu/minimal/analysis-cave.svg");
    if (text.contains(QStringLiteral("显示方式")))
        return QStringLiteral(":/resources/actions/ctl-display-mode.svg");
    if (text.contains(QStringLiteral("透明度")) || text.contains(QStringLiteral("不透明")))
        return QStringLiteral(":/resources/actions/ctl-opacity.svg");
    if (text.contains(QStringLiteral("截图")))
        return QStringLiteral(":/resources/actions/ctl-screenshot.svg");
    if (text.contains(QStringLiteral("隔离")))
        return QStringLiteral(":/resources/actions/act-eye-on.svg");

    // 网格
    if (text.contains(QStringLiteral("整体剖分")))
        return QStringLiteral(":/resources/menu/minimal/mesh-global.svg");
    if (text.contains(QStringLiteral("体网格")) || text.contains(QStringLiteral("四面体")) ||
        text.contains(QStringLiteral("体细化")))
        return QStringLiteral(":/resources/menu/minimal/mesh-vol.svg");
    if (text.contains(QStringLiteral("面网格")) || text.contains(QStringLiteral("面细化")))
        return QStringLiteral(":/resources/menu/minimal/mesh-face.svg");
    if (text.contains(QStringLiteral("边网格")) || text.contains(QStringLiteral("边细化")))
        return QStringLiteral(":/resources/menu/minimal/mesh-edge.svg");
    if (text.contains(QStringLiteral("扫掠")) || text.contains(QStringLiteral("六面体")))
        return QStringLiteral(":/resources/menu/minimal/mesh-sweep.svg");
    if (text.contains(QStringLiteral("分块")) || text.contains(QStringLiteral("分域")))
        return QStringLiteral(":/resources/menu/minimal/mesh-partition.svg");
    if (text.contains(QStringLiteral("锚杆")))
        return QStringLiteral(":/resources/menu/minimal/mesh-bar-placement.svg");
    if (text.contains(QStringLiteral("分组")))
        return QStringLiteral(":/resources/menu/minimal/mesh-group.svg");

    // 约束与荷载
    if (text.contains(QStringLiteral("位移约束")) || text.contains(QStringLiteral("约束")))
        return QStringLiteral(":/resources/menu/minimal/constraint.svg");
    if (text.contains(QStringLiteral("地应力")))
        return QStringLiteral(":/resources/menu/minimal/load-geostress-point.svg");
    if (text.contains(QStringLiteral("梯形边界")))
        return QStringLiteral(":/resources/menu/minimal/load-geostress-face.svg");
    if (text.contains(QStringLiteral("体积力")))
        return QStringLiteral(":/resources/menu/minimal/load-body-force.svg");
    if (text.contains(QStringLiteral("集中力")))
        return QStringLiteral(":/resources/menu/minimal/load-concentrated.svg");
    if (text.contains(QStringLiteral("线力")))
        return QStringLiteral(":/resources/menu/minimal/load-linear.svg");
    if (text.contains(QStringLiteral("面力")))
        return QStringLiteral(":/resources/menu/minimal/load-surface.svg");
    if (text.contains(QStringLiteral("变温")))
        return QStringLiteral(":/resources/menu/minimal/load-temperature.svg");
    if (text.contains(QStringLiteral("梁单元")))
        return QStringLiteral(":/resources/menu/minimal/load-beam.svg");
    if (text.contains(QStringLiteral("地震")))
        return QStringLiteral(":/resources/menu/minimal/load-seismic.svg");

    // 计算分析
    if (text.contains(QStringLiteral("通用静力")))
        return QStringLiteral(":/resources/tree/tree-analysis.svg");
    if (text.contains(QStringLiteral("渗流")))
        return QStringLiteral(":/resources/menu/minimal/analysis-seepage.svg");
    if (text.contains(QStringLiteral("极限平衡")) || text.contains(QStringLiteral("规范验算")))
        return QStringLiteral(":/resources/menu/minimal/analysis-specification.svg");
    if (text.contains(QStringLiteral("块体")))
        return QStringLiteral(":/resources/menu/minimal/analysis-block.svg");

    // 后处理
    if (text.contains(QStringLiteral("云图")))
        return QStringLiteral(":/resources/menu/minimal/post-nephogram.svg");
    if (text.contains(QStringLiteral("矢量")))
        return QStringLiteral(":/resources/menu/minimal/post-vector.svg");
    if (text.contains(QStringLiteral("动画")))
        return QStringLiteral(":/resources/menu/minimal/post-animation.svg");
    if (text.contains(QStringLiteral("切面")))
        return QStringLiteral(":/resources/menu/minimal/post-slice.svg");
    if (text.contains(QStringLiteral("切块")))
        return QStringLiteral(":/resources/menu/minimal/post-block.svg");
    if (text.contains(QStringLiteral("等值面分割")))
        return QStringLiteral(":/resources/menu/minimal/post-isosurface-seg.svg");
    if (text.contains(QStringLiteral("等值面")))
        return QStringLiteral(":/resources/menu/minimal/post-isosurface.svg");
    if (text.contains(QStringLiteral("曲线")))
        return QStringLiteral(":/resources/menu/minimal/post-curve.svg");
    if (text.contains(QStringLiteral("对比")))
        return QStringLiteral(":/resources/menu/minimal/post-comparison.svg");
    if (text.contains(QStringLiteral("探针")))
        return QStringLiteral(":/resources/menu/minimal/post-probe.svg");

    // 材料
    if (text.contains(QStringLiteral("合并到其他材料")) || text.contains(QStringLiteral("赋予其他材料")))
        return QStringLiteral(":/resources/menu/minimal/mat-builtin-material.svg");

    // 3. 通用操作兜底
    if (text.contains(QStringLiteral("导入")))
        return QStringLiteral(":/resources/menu/minimal/import.svg");
    if (text.contains(QStringLiteral("导出")))
        return QStringLiteral(":/resources/menu/minimal/export.svg");
    if (text.contains(QStringLiteral("新增")) || text.contains(QStringLiteral("新建")) ||
        text.contains(QStringLiteral("添加")))
        return QStringLiteral(":/resources/actions/act-add.svg");
    if (text.contains(QStringLiteral("复制")) || text.contains(QStringLiteral("克隆")))
        return QStringLiteral(":/resources/actions/act-copy.svg");
    if (text.contains(QStringLiteral("目录")) || text.contains(QStringLiteral("文件夹")) ||
        text.contains(QStringLiteral("打开")))
        return QStringLiteral(":/resources/actions/act-folder.svg");
    if (text.contains(QStringLiteral("上移")))
        return QStringLiteral(":/resources/actions/act-move-up.svg");
    if (text.contains(QStringLiteral("下移")))
        return QStringLiteral(":/resources/actions/act-move-down.svg");
    if (text.contains(QStringLiteral("清空")) || text.contains(QStringLiteral("清除")))
        return QStringLiteral(":/resources/actions/act-clear.svg");
    if (text.contains(QStringLiteral("重置")) || text.contains(QStringLiteral("恢复")))
        return QStringLiteral(":/resources/actions/act-reset.svg");
    if (text.contains(QStringLiteral("隐藏")))
        return QStringLiteral(":/resources/actions/act-eye-off.svg");
    if (text.contains(QStringLiteral("显示")) || text.contains(QStringLiteral("预览")))
        return QStringLiteral(":/resources/actions/act-eye-on.svg");
    if (text.contains(QStringLiteral("停止")))
        return QStringLiteral(":/resources/actions/act-stop.svg");
    if (text.contains(QStringLiteral("计算")) || text.contains(QStringLiteral("运行")) ||
        text.contains(QStringLiteral("求解")))
        return QStringLiteral(":/resources/actions/act-play.svg");
    if (text.contains(QStringLiteral("编辑")) || text.contains(QStringLiteral("修改")) ||
        text.contains(QStringLiteral("设置")))
        return QStringLiteral(":/resources/actions/act-edit.svg");
    return QString();
}

void applySemanticIconsToMenu(QMenu* menu)
{
    if (!menu)
        return;
    for (QAction* act : menu->actions())
    {
        if (!act || act->isSeparator())
            continue;
        if (act->icon().isNull())
        {
            const QString iconPath = defaultContextActionIconPath(
                act->text(), act->property("cmdId").toString());
            if (!iconPath.isEmpty())
                act->setIcon(ThemedIcon::icon(iconPath));
        }
        if (QMenu* sub = act->menu())
            applySemanticIconsToMenu(sub);
    }
}
} // namespace

ContextMenuHub& ContextMenuHub::instance()
{
    static ContextMenuHub s;
    return s;
}

void ContextMenuHub::registerProvider(const QString& scope, QObject* owner, BuildFn build,
                                      int priority, AcceptFn accept)
{
    if (scope.isEmpty() || !build)
        return;

    Provider p;
    p.scope = scope;
    p.priority = priority;
    p.owner = owner;
    p.accept = std::move(accept);
    p.build = std::move(build);

    m_providers.push_back(std::move(p));

    std::sort(m_providers.begin(), m_providers.end(),
              [](const Provider& a, const Provider& b)
              {
                  return a.priority > b.priority;
              });
}

void ContextMenuHub::buildMenu(const QString& scope, QMenu* menu, const QVariantMap& ctx)
{
    if (!menu || scope.isEmpty())
        return;

    // 懒清理：owner 已销毁的 provider
    for (int i = m_providers.size() - 1; i >= 0; --i)
    {
        if (m_providers[i].owner == nullptr)
            continue;
        if (!m_providers[i].owner.isNull())
            continue;
        m_providers.removeAt(i);
    }

    for (const auto& p : m_providers)
    {
        if (p.scope != scope)
            continue;

        if (p.owner != nullptr && p.owner.isNull())
            continue;

        if (p.accept && !p.accept(ctx))
            continue;

        p.build(menu, ctx);
    }

    applySemanticIconsToMenu(menu);
}

QAction* ContextMenuHub::addAction(QMenu* menu, QObject* owner, const QString& text,
                                   std::function<void()> fn, const QString& commandId)
{
    if (!menu || text.isEmpty() || !fn)
        return nullptr;

    QAction* act = menu->addAction(text);
    const QString iconPath = defaultContextActionIconPath(text, commandId);
    if (!iconPath.isEmpty())
        act->setIcon(ThemedIcon::icon(iconPath));
    if (!commandId.isEmpty())
        act->setProperty("cmdId", commandId);

    // 用 owner 作为上下文：owner 析构后信号自动断开
    QObject* ctxObj = owner ? owner : menu;

    QObject::connect(act, &QAction::triggered, ctxObj,
                     [guard = QPointer<QObject>(owner), fn]() mutable
                     {
                         if (guard && guard.isNull())
                             return; // owner 已死，啥也不做
                         fn();
                     });
    return act;
}

void ContextMenuHub::addSeparator(QMenu* menu)
{
    if (menu)
        menu->addSeparator();
}

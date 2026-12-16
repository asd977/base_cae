#include "ProjectNode.h"
#include "ThemedIcon.h"

#include <QIcon>
#include <qdebug.h>

ProjectNode::ProjectNode(const QString& n, const QString& id, BasePage* p)
    : name(n), uuid(id), page(p)
{
    setText(0, n);
    if (p != nullptr)
        page->m_uuid = uuid;
}

QString ProjectNode::defaultIconPath(const QString& module, const QString& kind)
{
    if (module == QLatin1String("Project") || kind == QLatin1String("ProjectRoot"))
        return QStringLiteral(":/resources/tree/tree-project.svg");

    if (module == QLatin1String("GlobalParameter") || kind == QLatin1String("GlobalParameterRoot"))
        return QStringLiteral(":/resources/tree/tree-param.svg");

    if (module == QLatin1String("Geometry"))
    {
        if (kind.isEmpty() || kind == QLatin1String("GeometryRoot"))
            return QStringLiteral(":/resources/tree/tree-geometry.svg");
        if (kind == QLatin1String("Sketch2D") || kind.startsWith(QLatin1String("Planar")))
            return QStringLiteral(":/resources/tree/tree-geom-sketch.svg");
        if (kind == QLatin1String("StepAssemblyGroup") || kind == QLatin1String("GeometryGroup"))
            return QStringLiteral(":/resources/tree/tree-project.svg");
        return QStringLiteral(":/resources/tree/tree-geom-shape.svg");
    }

    if (module == QLatin1String("Mesh"))
    {
        if (kind.isEmpty() || kind == QLatin1String("MeshRoot"))
            return QStringLiteral(":/resources/tree/tree-mesh.svg");
        if (kind == QLatin1String("MeshGrouping") || kind == QLatin1String("BarElementPlacement"))
            return QStringLiteral(":/resources/tree/tree-mesh-item.svg");
        return QStringLiteral(":/resources/tree/tree-mesh-domain.svg");
    }

    if (module == QLatin1String("Material"))
    {
        if (kind.isEmpty() || kind == QLatin1String("MaterialRoot") ||
            kind == QLatin1String("MaterialModel"))
            return QStringLiteral(":/resources/tree/tree-material.svg");
        return QStringLiteral(":/resources/tree/tree-material-item.svg");
    }

    if (module == QLatin1String("PhysicalField"))
    {
        if (kind.isEmpty() || kind == QLatin1String("PhysicalFieldRoot"))
            return QStringLiteral(":/resources/tree/tree-load.svg");
        return QStringLiteral(":/resources/tree/tree-load-item.svg");
    }

    if (module == QLatin1String("Solver"))
    {
        if (kind.isEmpty() || kind == QLatin1String("SolverRoot"))
            return QStringLiteral(":/resources/tree/tree-solver.svg");
        if (kind == QLatin1String("GeneralStaticAnalysis") ||
            kind == QLatin1String("SeepageAnalysis") || kind == QLatin1String("DamAnalysis") ||
            kind == QLatin1String("SlopeStabilityAnalysis") ||
            kind == QLatin1String("SlopeLimitEquilibriumAnalysis") ||
            kind == QLatin1String("CaveExcavationAnalysis") ||
            kind == QLatin1String("CaveBlockStabilityAnalysis"))
            return QStringLiteral(":/resources/tree/tree-analysis.svg");
        if (kind == QLatin1String("FillStorageCycle") ||
            kind == QLatin1String("DamDynamicAnalysis") ||
            kind == QLatin1String("GeoStressRegression") ||
            kind == QLatin1String("CaveSupportComputation") ||
            kind == QLatin1String("SlopeExcavationStage") ||
            kind == QLatin1String("SlopeReinforcementField") ||
            kind == QLatin1String("CaveExcavationBody") ||
            kind == QLatin1String("SlopeLimitEquilibriumSection"))
            return QStringLiteral(":/resources/tree/tree-task.svg");
        return QStringLiteral(":/resources/tree/tree-load-item.svg");
    }

    if (module == QLatin1String("PostProcessing"))
    {
        if (kind.isEmpty() || kind == QLatin1String("PostProcessingRoot"))
            return QStringLiteral(":/resources/tree/tree-post.svg");
        return QStringLiteral(":/resources/tree/tree-post-item.svg");
    }

    if (module == QLatin1String("SurrogateModel"))
        return QStringLiteral(":/resources/tree/tree-surrogate.svg");

    return QString();
}

void ProjectNode::updateDefaultIcon()
{
    const QString module = data(0, RoleModule).toString();
    const QString kind = data(0, RoleKind).toString();
    const QString path = defaultIconPath(module, kind);
    if (!path.isEmpty())
        setIcon(0, ThemedIcon::icon(path));
}

void ProjectNode::setData(int column, int role, const QVariant& value)
{
    QTreeWidgetItem::setData(column, role, value);
    if (column == 0 && (role == RoleModule || role == RoleKind))
        updateDefaultIcon();
    else if (column == 0 && role == RoleConditionallyHidden && treeWidget() != nullptr)
        setHidden(value.toBool());
}

void ProjectNode::syncSubtreeHiddenState()
{
    if (!treeWidget())
        return;
    const QVariant hiddenVar = data(0, RoleConditionallyHidden);
    if (hiddenVar.isValid())
        setHidden(hiddenVar.toBool());
    for (int i = 0; i < childCount(); ++i)
    {
        if (auto* childNode = dynamic_cast<ProjectNode*>(child(i)))
            childNode->syncSubtreeHiddenState();
    }
}

void ProjectNode::addChild(ProjectNode* child)
{
    if (!child)
    {
        return;
    }
    if (!children.contains(child))
        children.append(child);
    QTreeWidgetItem::addChild(child);
    if (treeWidget() != nullptr)
        child->syncSubtreeHiddenState();
}

bool ProjectNode::removeChild(ProjectNode* child)
{
    if (!child)
    {
        return false;
    }
    children.removeOne(child);
    QTreeWidgetItem::removeChild(child);
    return true;
}

#include "HighlightOverlay.h"

#include "ServiceRegistry.h"
#include "services/VisualWidgetService.h"

#include <vtkActor.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkExtractCells.h>
#include <vtkIdList.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>

HighlightOverlay& HighlightOverlay::instance()
{
    static HighlightOverlay inst;
    return inst;
}

QString HighlightOverlay::makePropId(const QString& channel, const QString& key)
{
    return QStringLiteral("highlight.%1.%2").arg(channel, key);
}

void HighlightOverlay::applyStyle(vtkActor* actor,
                                  vtkPolyDataMapper* mapper,
                                  const HighlightStyle& style)
{
    if (mapper)
    {
        mapper->ScalarVisibilityOff();
        mapper->SetResolveCoincidentTopologyToPolygonOffset();
        mapper->SetRelativeCoincidentTopologyPolygonOffsetParameters(
            style.polygonOffsetFactor, style.polygonOffsetUnits);
    }
    if (!actor)
        return;

    auto* prop = actor->GetProperty();
    if (!prop)
        return;

    prop->SetRepresentationToSurface();
    prop->SetInterpolationToFlat();
    if (style.lighting)
    {
        prop->LightingOn();
    }
    else
    {
        prop->LightingOff();
        prop->SetAmbient(1.0);
        prop->SetDiffuse(0.0);
        prop->SetSpecular(0.0);
    }
    prop->SetColor(style.r, style.g, style.b);
    prop->SetOpacity(style.opacity);
    prop->SetEdgeVisibility(style.edgeVisible ? 1 : 0);
    prop->SetEdgeColor(style.edgeR, style.edgeG, style.edgeB);
    prop->SetLineWidth(static_cast<float>(style.lineWidth));
    prop->SetPointSize(static_cast<float>(style.pointSize));
}

HighlightOverlay::Slot* HighlightOverlay::ensureSlot(const QString& channel,
                                                     const QString& key,
                                                     const QString& group,
                                                     const QString& displayName)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return nullptr;

    auto& chanMap = m_channels[channel];
    auto it = chanMap.find(key);
    if (it != chanMap.end() && it->actor && visual->getProp(it->propId) != nullptr)
        return &(*it);

    Slot slot;
    slot.propId = makePropId(channel, key);
    slot.group = group;
    slot.polyData = vtkSmartPointer<vtkPolyData>::New();
    slot.mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    slot.mapper->SetInputData(slot.polyData);
    slot.mapper->ScalarVisibilityOff();
    slot.actor = vtkSmartPointer<vtkActor>::New();
    slot.actor->SetMapper(slot.mapper);
    slot.actor->PickableOff();

    const QString label = displayName.isEmpty() ? slot.propId : displayName;
    visual->addProp(slot.propId, slot.actor, group, label, false, false);
    if (!group.isEmpty())
        visual->setGroupVisible(group, true, false);

    auto inserted = chanMap.insert(key, std::move(slot));
    return &(*inserted);
}

bool HighlightOverlay::setPolyData(const QString& channel,
                                   const QString& key,
                                   const QString& group,
                                   const QString& displayName,
                                   vtkPolyData* poly,
                                   const HighlightStyle& style,
                                   bool renderNow)
{
    Slot* slot = ensureSlot(channel, key, group, displayName);
    if (!slot)
        return false;

    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!poly || poly->GetNumberOfPoints() <= 0)
    {
        slot->polyData->Initialize();
        slot->polyData->Modified();
        slot->actor->SetVisibility(false);
        if (visual) visual->setVisible(slot->propId, false, false);
    }
    else
    {
        slot->polyData->ShallowCopy(poly);
        slot->polyData->Modified();
        applyStyle(slot->actor, slot->mapper, style);
        slot->actor->SetVisibility(true);
        if (visual) visual->setVisible(slot->propId, true, false);
    }

    if (renderNow)
        render();
    return true;
}

bool HighlightOverlay::setStyle(const QString& channel,
                                const QString& key,
                                const HighlightStyle& style,
                                bool visible,
                                bool renderNow)
{
    auto chanIt = m_channels.find(channel);
    if (chanIt == m_channels.end())
        return false;
    auto slotIt = chanIt->find(key);
    if (slotIt == chanIt->end() || !slotIt->actor)
        return false;

    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual || visual->getProp(slotIt->propId) == nullptr)
        return false;

    applyStyle(slotIt->actor, slotIt->mapper, style);
    slotIt->actor->SetVisibility(visible ? 1 : 0);
    visual->setVisible(slotIt->propId, visible, false);

    if (renderNow)
        render();
    return true;
}

bool HighlightOverlay::setMeshCells(const QString& channel,
                                    const QString& key,
                                    const QString& group,
                                    const QString& displayName,
                                    vtkUnstructuredGrid* grid,
                                    const QVector<qint64>& cellIds,
                                    const HighlightStyle& style,
                                    bool renderNow,
                                    int maxCells)
{
    if (!grid || grid->GetNumberOfCells() <= 0 || cellIds.isEmpty())
    {
        return setPolyData(channel, key, group, displayName, nullptr, style, renderNow);
    }

    const vtkIdType totalCells = grid->GetNumberOfCells();
    const int limit = maxCells > 0 ? std::min<int>(cellIds.size(), maxCells) : cellIds.size();
    vtkNew<vtkIdList> ids;
    ids->SetNumberOfIds(limit);
    vtkIdType validCount = 0;
    for (int i = 0; i < limit; ++i)
    {
        const vtkIdType cid = static_cast<vtkIdType>(cellIds[i]);
        if (cid >= 0 && cid < totalCells)
            ids->SetId(validCount++, cid);
    }
    if (validCount <= 0)
        return setPolyData(channel, key, group, displayName, nullptr, style, renderNow);
    ids->SetNumberOfIds(validCount);

    vtkNew<vtkExtractCells> extract;
    extract->SetInputData(grid);
    extract->SetCellList(ids);
    extract->Update();

    vtkNew<vtkDataSetSurfaceFilter> surface;
    surface->SetInputConnection(extract->GetOutputPort());
    surface->Update();

    return setPolyData(channel, key, group, displayName, surface->GetOutput(), style, renderNow);
}

bool HighlightOverlay::hasSlot(const QString& channel, const QString& key) const
{
    auto chanIt = m_channels.constFind(channel);
    if (chanIt == m_channels.constEnd())
        return false;
    auto slotIt = chanIt->constFind(key);
    if (slotIt == chanIt->constEnd() || !slotIt->actor)
        return false;
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    return visual && visual->getProp(slotIt->propId) != nullptr;
}

void HighlightOverlay::hideUnusedKeys(const QString& channel,
                                      const QSet<QString>& activeKeys,
                                      bool renderNow)
{
    auto chanIt = m_channels.find(channel);
    if (chanIt == m_channels.end())
        return;

    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    for (auto it = chanIt->begin(); it != chanIt->end(); ++it)
    {
        if (!activeKeys.contains(it.key()) && it->actor)
        {
            it->actor->SetVisibility(false);
            if (visual) visual->setVisible(it->propId, false, false);
        }
    }

    if (renderNow)
        render();
}

void HighlightOverlay::clearChannel(const QString& channel, bool renderNow)
{
    auto chanIt = m_channels.find(channel);
    if (chanIt == m_channels.end())
        return;

    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
    {
        for (auto it = chanIt->begin(); it != chanIt->end(); ++it)
            visual->removeProp(it->propId, false);
    }
    m_channels.erase(chanIt);

    if (renderNow)
        render();
}

void HighlightOverlay::clearAll(bool renderNow)
{
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
    {
        for (auto chanIt = m_channels.begin(); chanIt != m_channels.end(); ++chanIt)
        {
            for (auto it = chanIt->begin(); it != chanIt->end(); ++it)
                visual->removeProp(it->propId, false);
        }
    }
    m_channels.clear();

    if (renderNow)
        render();
}

void HighlightOverlay::render()
{
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
        visual->render();
}

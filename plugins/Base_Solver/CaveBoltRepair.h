#pragma once

#include "EmbeddedBarCoordinates.h"
#include <QMap>
#include <QSet>
#include <atomic>

namespace CaveBoltRepair
{
using EmbeddedBar::Point;
struct Conflict
{
    int element = 0, end = 0, node = 0, stage = 0, material = 0;
    Point original{}, opposite{}, proposed{};
    double length = 0, movement = 0;
    bool repairable = false;
};

struct Inspection
{
    QVector<Conflict> conflicts;
    int checked = 0;
    bool complete = false;
};

// Keep the far end and the rod direction fixed. Intersect the segment with
// retained rock, then verify the new endpoint at the exported precision.
inline bool propose(const EmbeddedBar::Index& rock, Conflict& c)
{
    Point direction{};
    for (int k = 0; k < 3; ++k)
        direction[k] = c.opposite[k] - c.original[k];
    if (!(c.length > 1.e-4) || !rock.find(c.opposite).element)
        return false;
    for (double& value : direction)
        value /= c.length;
    const auto at = [&](double distance) {
        Point p{};
        for (int k = 0; k < 3; ++k)
            p[k] = c.original[k] + distance * direction[k];
        return p;
    };
    const auto inside = [&](double distance) {
        return rock.find(at(distance)).location.error2 < 1.e-14;
    };
    const int segments = std::clamp(int(std::ceil(c.length / 0.05)), 16, 2000);
    double outside = 0;
    for (int i = 1; i <= segments; ++i)
    {
        double hit = c.length * i / segments;
        if (!inside(hit))
        {
            outside = hit;
            continue;
        }
        for (int j = 0; j < 24; ++j)
        {
            const double mid = (outside + hit) * 0.5;
            if (inside(mid))
                hit = mid;
            else
                outside = mid;
        }
        // One tenth of a millimetre into rock avoids snapping back to
        // the excavated side when IIIN rounds node coordinates to 5 decimals.
        c.movement = hit + 1.e-4;
        if (c.movement >= c.length - EmbeddedBar::snapTolerance)
            return false;
        c.proposed = at(c.movement);
        Point rounded = c.proposed;
        for (double& value : rounded)
            value = std::round(value * 1.e5) * 1.e-5;
        return rock.find(rounded).location.error2 < 1.e-12;
    }
    return false;
}

inline Inspection inspect(const EmbeddedBar::Mesh& mesh, const QMap<int,int>& removal,
                          int lastStage, const std::atomic_bool* cancel = nullptr)
{
    Inspection result;
    EmbeddedBar::Index rock(mesh), scheduled(mesh);
    QVector<int> references(mesh.points.size(), 0);
    QVector<bool> sharedWithRock(mesh.points.size(), false);
    for (int id = 1; id < mesh.elements.size(); ++id)
    {
        const auto& cell = mesh.elements[id];
        const bool solid = cell.type != 1 && cell.type != 21 && cell.material > 1;
        const bool retained = solid && !removal.contains(id);
        for (int node : cell.nodes)
        {
            if (node > 0 && node < references.size())
            {
                ++references[node];
                if (retained)
                    sharedWithRock[node] = true;
            }
        }
        if (solid)
            (retained ? rock : scheduled).add(id);
    }
    rock.prepare();
    scheduled.prepare();
    for (int id = 1; id < mesh.elements.size(); ++id)
    {
        if (cancel && cancel->load())
            return {};
        const auto& bar = mesh.elements[id];
        const int install = std::max(1, std::abs(bar.layer));
        if (bar.type != 1 || bar.material == 1 || install > lastStage)
            continue;
        if (bar.nodes[0] <= 0 || bar.nodes[1] <= 0 ||
            bar.nodes[0] >= mesh.points.size() || bar.nodes[1] >= mesh.points.size())
            return {};
        ++result.checked;
        for (int end = 0; end < 2; ++end)
        {
            const int node = bar.nodes[end];
            const auto& p = mesh.points[node];
            if (sharedWithRock[node] || rock.find(p).element)
                continue;
            const auto host = scheduled.find(p);
            const int stage = std::max(install, removal.value(host.element, install));
            if (stage > lastStage)
                continue;
            Conflict c;
            c.element = id;
            c.node = node;
            c.end = end + 1;
            c.material = bar.material;
            c.stage = stage;
            c.original = p;
            c.opposite = mesh.points[bar.nodes[1-end]];
            Point delta{};
            for (int k = 0; k < 3; ++k)
                delta[k] = c.opposite[k] - c.original[k];
            c.length = std::sqrt(EmbeddedBar::norm2(delta));
            if (references[node] == 1 && host.element)
                c.repairable = propose(rock, c);
            result.conflicts.push_back(c);
        }
    }
    result.complete = true;
    return result;
}
}

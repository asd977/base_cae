#pragma once

#include <QPointF>
#include <QVector>
#include <algorithm>
#include <cmath>

enum class CellPickTool
{
    Click = 0,
    Box = 1,
    Polygon = 2
};

enum class CellPickDepth
{
    Visible = 0,
    Through = 1
};

enum class CellPickContainment
{
    Centroid = 0,
    AllNodes = 1,
    Crossing = 2
};

enum class CellPickBoolean
{
    Add = 0,
    Remove = 1
};

namespace CellAreaPickGeometry
{
inline bool pointOnSegment2D(const QPointF& p, const QPointF& a, const QPointF& b, double eps = 1.0e-6)
{
    const double minX = std::min(a.x(), b.x()) - eps;
    const double maxX = std::max(a.x(), b.x()) + eps;
    const double minY = std::min(a.y(), b.y()) - eps;
    const double maxY = std::max(a.y(), b.y()) + eps;
    if (p.x() < minX || p.x() > maxX || p.y() < minY || p.y() > maxY)
        return false;

    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double len2 = dx * dx + dy * dy;
    if (len2 <= eps * eps)
        return std::hypot(p.x() - a.x(), p.y() - a.y()) <= eps;

    const double cross = std::abs(dx * (p.y() - a.y()) - dy * (p.x() - a.x()));
    return (cross / std::sqrt(len2)) <= eps;
}

inline bool pointInPolygon2D(double x, double y, const QVector<QPointF>& polygon)
{
    const int n = polygon.size();
    if (n < 3)
        return false;

    const QPointF pt(x, y);
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
    {
        const QPointF& pi = polygon[i];
        const QPointF& pj = polygon[j];
        if (pointOnSegment2D(pt, pj, pi))
            return true;

        const bool intersect =
            ((pi.y() > y) != (pj.y() > y)) &&
            (x < (pj.x() - pi.x()) * (y - pi.y()) / ((pj.y() - pi.y()) + 1.0e-30) + pi.x());
        if (intersect)
            inside = !inside;
    }
    return inside;
}

inline bool segmentsIntersect2D(const QPointF& a1, const QPointF& a2,
                                 const QPointF& b1, const QPointF& b2)
{
    auto orient = [](const QPointF& p, const QPointF& q, const QPointF& r) -> double
    {
        return (q.x() - p.x()) * (r.y() - p.y()) - (q.y() - p.y()) * (r.x() - p.x());
    };

    if (std::max(a1.x(), a2.x()) < std::min(b1.x(), b2.x()) - 1.0e-6 ||
        std::max(b1.x(), b2.x()) < std::min(a1.x(), a2.x()) - 1.0e-6 ||
        std::max(a1.y(), a2.y()) < std::min(b1.y(), b2.y()) - 1.0e-6 ||
        std::max(b1.y(), b2.y()) < std::min(a1.y(), a2.y()) - 1.0e-6)
        return false;

    const double d1 = orient(b1, b2, a1);
    const double d2 = orient(b1, b2, a2);
    const double d3 = orient(a1, a2, b1);
    const double d4 = orient(a1, a2, b2);

    if (((d1 > 0.0 && d2 < 0.0) || (d1 < 0.0 && d2 > 0.0)) &&
        ((d3 > 0.0 && d4 < 0.0) || (d3 < 0.0 && d4 > 0.0)))
        return true;

    return pointOnSegment2D(a1, b1, b2) || pointOnSegment2D(a2, b1, b2) ||
           pointOnSegment2D(b1, a1, a2) || pointOnSegment2D(b2, a1, a2);
}

inline bool cellMatchesArea2D(const QVector<QPointF>& projectedCellPts,
                              const QPointF& projectedCentroid,
                              const QVector<QPointF>& polygon,
                              CellPickContainment containment)
{
    if (polygon.size() < 3 || projectedCellPts.isEmpty())
        return false;

    if (containment == CellPickContainment::Centroid)
        return pointInPolygon2D(projectedCentroid.x(), projectedCentroid.y(), polygon);

    if (containment == CellPickContainment::AllNodes)
    {
        for (const QPointF& pt : projectedCellPts)
        {
            if (!pointInPolygon2D(pt.x(), pt.y(), polygon))
                return false;
        }
        return true;
    }

    // Crossing: centroid inside OR any node inside OR any edge pair intersects
    // OR polygon vertices lie inside the cell's projected bounding triangle/hull.
    if (pointInPolygon2D(projectedCentroid.x(), projectedCentroid.y(), polygon))
        return true;

    for (const QPointF& pt : projectedCellPts)
    {
        if (pointInPolygon2D(pt.x(), pt.y(), polygon))
            return true;
    }

    const int m = projectedCellPts.size();
    const int n = polygon.size();
    for (int ci = 0; ci < m; ++ci)
    {
        const QPointF& c1 = projectedCellPts[ci];
        for (int cj = ci + 1; cj < m; ++cj)
        {
            const QPointF& c2 = projectedCellPts[cj];
            for (int pi = 0, pj = n - 1; pi < n; pj = pi++)
            {
                if (segmentsIntersect2D(c1, c2, polygon[pj], polygon[pi]))
                    return true;
            }
        }
    }

    if (m >= 3)
    {
        // Check if first polygon vertex is strictly inside the projected cell hull
        // (covers zoomed-in large cell enclosing the whole small polygon).
        const QPointF& probe = polygon.first();
        for (int i = 1; i + 1 < m; ++i)
        {
            const QVector<QPointF> tri = {projectedCellPts[0], projectedCellPts[i], projectedCellPts[i + 1]};
            if (pointInPolygon2D(probe.x(), probe.y(), tri))
                return true;
        }
    }
    return false;
}
} // namespace CellAreaPickGeometry

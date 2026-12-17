#pragma once

#include <PickManager.h>
#include <vtkCell.h>
#include <vtkIdList.h>
#include <vtkUnstructuredGrid.h>

#include <QVector>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace ExteriorBoundaryHelper
{
struct BoundaryElement
{
    vtkIdType key = -1;
    std::array<double, 3> center{0.0, 0.0, 0.0};
    std::array<double, 3> outwardNormal{0.0, 0.0, 0.0};
    double measure = 0.0; // face area (3D) or edge length (2D)
};

inline QVector<BoundaryElement> collectExteriorElements(vtkUnstructuredGrid* grid, bool faceMode)
{
    QVector<BoundaryElement> result;
    if (!grid || grid->GetNumberOfCells() <= 0 || grid->GetNumberOfPoints() <= 0)
        return result;

    const vtkIdType numCells = grid->GetNumberOfCells();
    PickManager& pm = PickManager::instance();

    if (faceMode)
    {
        struct FaceEntry
        {
            std::array<vtkIdType, 4> sortedIds;
            vtkIdType cellId = -1;
            int localFace = -1;
        };
        std::vector<FaceEntry> entries;
        entries.reserve(static_cast<std::size_t>(numCells) * 4u);

        for (vtkIdType c = 0; c < numCells; ++c)
        {
            vtkCell* cell = grid->GetCell(c);
            if (!cell || cell->GetCellDimension() != 3)
                continue;
            const int nf = cell->GetNumberOfFaces();
            for (int f = 0; f < nf; ++f)
            {
                vtkCell* face = cell->GetFace(f);
                vtkIdList* ids = face ? face->GetPointIds() : nullptr;
                const int npts = ids ? int(ids->GetNumberOfIds()) : 0;
                if (npts < 3 || npts > 4)
                    continue;
                FaceEntry e;
                e.sortedIds = {
                    ids->GetId(0),
                    ids->GetId(1),
                    ids->GetId(2),
                    npts == 4 ? ids->GetId(3) : vtkIdType(-1)
                };
                std::sort(e.sortedIds.begin(), e.sortedIds.end());
                e.cellId = c;
                e.localFace = f;
                entries.push_back(e);
            }
        }

        std::sort(entries.begin(), entries.end(), [](const FaceEntry& a, const FaceEntry& b)
        {
            return a.sortedIds < b.sortedIds;
        });

        for (std::size_t i = 0; i < entries.size();)
        {
            std::size_t j = i + 1;
            while (j < entries.size() && entries[j].sortedIds == entries[i].sortedIds)
                ++j;
            const bool isExterior = (j - i == 1);
            const FaceEntry& e = entries[i];
            i = j;
            if (!isExterior)
                continue;

            vtkCell* cell = grid->GetCell(e.cellId);
            vtkCell* face = cell ? cell->GetFace(e.localFace) : nullptr;
            vtkIdList* fids = face ? face->GetPointIds() : nullptr;
            if (!fids || fids->GetNumberOfIds() < 3)
                continue;

            const int npts = int(fids->GetNumberOfIds());
            double pts[4][3] = {};
            std::array<double, 3> faceCenter{0.0, 0.0, 0.0};
            for (int k = 0; k < npts; ++k)
            {
                grid->GetPoint(fids->GetId(k), pts[k]);
                faceCenter[0] += pts[k][0];
                faceCenter[1] += pts[k][1];
                faceCenter[2] += pts[k][2];
            }
            faceCenter[0] /= npts;
            faceCenter[1] /= npts;
            faceCenter[2] /= npts;

            auto crossAdd = [](const double a[3], const double b[3], const double c[3], double out[3])
            {
                const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
                const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
                out[0] += 0.5 * (uy * vz - uz * vy);
                out[1] += 0.5 * (uz * vx - ux * vz);
                out[2] += 0.5 * (ux * vy - uy * vx);
            };
            double areaVec[3] = {0.0, 0.0, 0.0};
            crossAdd(pts[0], pts[1], pts[2], areaVec);
            if (npts == 4)
                crossAdd(pts[0], pts[2], pts[3], areaVec);
            const double area = std::sqrt(areaVec[0] * areaVec[0]
                                          + areaVec[1] * areaVec[1]
                                          + areaVec[2] * areaVec[2]);
            if (!(area > 1.0e-18))
                continue;

            std::array<double, 3> normal{areaVec[0] / area, areaVec[1] / area, areaVec[2] / area};

            vtkIdList* cids = cell->GetPointIds();
            const int cn = cids ? int(cids->GetNumberOfIds()) : 0;
            if (cn > 0)
            {
                double cellCenter[3] = {0.0, 0.0, 0.0};
                for (int k = 0; k < cn; ++k)
                {
                    double cp[3] = {0.0, 0.0, 0.0};
                    grid->GetPoint(cids->GetId(k), cp);
                    cellCenter[0] += cp[0];
                    cellCenter[1] += cp[1];
                    cellCenter[2] += cp[2];
                }
                cellCenter[0] /= cn;
                cellCenter[1] /= cn;
                cellCenter[2] /= cn;
                const double dot = normal[0] * (faceCenter[0] - cellCenter[0])
                                   + normal[1] * (faceCenter[1] - cellCenter[1])
                                   + normal[2] * (faceCenter[2] - cellCenter[2]);
                if (dot < 0.0)
                {
                    normal[0] = -normal[0];
                    normal[1] = -normal[1];
                    normal[2] = -normal[2];
                }
            }

            BoundaryElement elem;
            elem.key = pm.packFaceKey(e.cellId, e.localFace);
            elem.center = faceCenter;
            elem.outwardNormal = normal;
            elem.measure = area;
            result.push_back(elem);
        }
        return result;
    }

    // 2D edge mode
    struct EdgeEntry
    {
        std::array<vtkIdType, 2> sortedIds;
        vtkIdType cellId = -1;
        int localEdge = -1;
    };
    std::vector<EdgeEntry> entries;
    entries.reserve(static_cast<std::size_t>(numCells) * 4u);

    for (vtkIdType c = 0; c < numCells; ++c)
    {
        vtkCell* cell = grid->GetCell(c);
        if (!cell || cell->GetCellDimension() != 2)
            continue;
        const int ne = cell->GetNumberOfEdges();
        for (int e = 0; e < ne; ++e)
        {
            vtkCell* edge = cell->GetEdge(e);
            vtkIdList* ids = edge ? edge->GetPointIds() : nullptr;
            if (!ids || ids->GetNumberOfIds() < 2)
                continue;
            vtkIdType a = ids->GetId(0);
            vtkIdType b = ids->GetId(ids->GetNumberOfIds() - 1);
            if (a > b)
                std::swap(a, b);
            entries.push_back(EdgeEntry{{a, b}, c, e});
        }
    }

    std::sort(entries.begin(), entries.end(), [](const EdgeEntry& a, const EdgeEntry& b)
    {
        return a.sortedIds < b.sortedIds;
    });

    for (std::size_t i = 0; i < entries.size();)
    {
        std::size_t j = i + 1;
        while (j < entries.size() && entries[j].sortedIds == entries[i].sortedIds)
            ++j;
        const bool isExterior = (j - i == 1);
        const EdgeEntry& e = entries[i];
        i = j;
        if (!isExterior)
            continue;

        vtkCell* cell = grid->GetCell(e.cellId);
        vtkCell* edge = cell ? cell->GetEdge(e.localEdge) : nullptr;
        vtkIdList* eids = edge ? edge->GetPointIds() : nullptr;
        if (!eids || eids->GetNumberOfIds() < 2)
            continue;

        double p0[3] = {0.0, 0.0, 0.0};
        double p1[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(eids->GetId(0), p0);
        grid->GetPoint(eids->GetId(eids->GetNumberOfIds() - 1), p1);
        const double dx = p1[0] - p0[0];
        const double dy = p1[1] - p0[1];
        const double len = std::hypot(dx, dy);
        if (!(len > 1.0e-18))
            continue;

        std::array<double, 3> edgeCenter{0.5 * (p0[0] + p1[0]), 0.5 * (p0[1] + p1[1]),
                                         0.5 * (p0[2] + p1[2])};
        std::array<double, 3> normal{dy / len, -dx / len, 0.0};

        vtkIdList* cids = cell->GetPointIds();
        const int cn = cids ? int(cids->GetNumberOfIds()) : 0;
        if (cn > 0)
        {
            double cellCenter[3] = {0.0, 0.0, 0.0};
            for (int k = 0; k < cn; ++k)
            {
                double cp[3] = {0.0, 0.0, 0.0};
                grid->GetPoint(cids->GetId(k), cp);
                cellCenter[0] += cp[0];
                cellCenter[1] += cp[1];
                cellCenter[2] += cp[2];
            }
            cellCenter[0] /= cn;
            cellCenter[1] /= cn;
            const double dot = normal[0] * (edgeCenter[0] - cellCenter[0])
                               + normal[1] * (edgeCenter[1] - cellCenter[1]);
            if (dot < 0.0)
            {
                normal[0] = -normal[0];
                normal[1] = -normal[1];
            }
        }

        BoundaryElement elem;
        elem.key = pm.packEdgeKey(e.cellId, e.localEdge);
        elem.center = edgeCenter;
        elem.outwardNormal = normal;
        elem.measure = len;
        result.push_back(elem);
    }

    return result;
}

// Compute dominant coordinate axis (1=X, 2=Y, 3=Z) from area/length-weighted normals of selected keys.
// Returns 0 if selection is empty or no clear dominant direction exists.
inline int inferDominantNormalAxis(vtkUnstructuredGrid* grid,
                                   const QVector<vtkIdType>& selectedKeys,
                                   bool faceMode)
{
    if (!grid || selectedKeys.isEmpty())
        return 0;

    PickManager& pm = PickManager::instance();
    double weight[3] = {0.0, 0.0, 0.0};
    for (vtkIdType key : selectedKeys)
    {
        const vtkIdType cellId = faceMode ? pm.unpackFaceCellId(key) : pm.unpackEdgeCellId(key);
        const int localId = faceMode ? pm.unpackFaceLocalId(key) : pm.unpackEdgeLocalId(key);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            continue;
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell)
            continue;

        if (faceMode)
        {
            vtkIdList* ids = nullptr;
            if (cell->GetCellDimension() == 2)
                ids = cell->GetPointIds();
            else if (localId >= 0 && localId < cell->GetNumberOfFaces())
            {
                vtkCell* face = cell->GetFace(localId);
                ids = face ? face->GetPointIds() : nullptr;
            }
            if (!ids || ids->GetNumberOfIds() < 3)
                continue;
            const int npts = std::min<int>(int(ids->GetNumberOfIds()), 4);
            double pts[4][3] = {};
            for (int k = 0; k < npts; ++k)
                grid->GetPoint(ids->GetId(k), pts[k]);
            double areaVec[3] = {0.0, 0.0, 0.0};
            auto crossAdd = [](const double a[3], const double b[3], const double c[3], double out[3])
            {
                const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
                const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
                out[0] += 0.5 * (uy * vz - uz * vy);
                out[1] += 0.5 * (uz * vx - ux * vz);
                out[2] += 0.5 * (ux * vy - uy * vx);
            };
            crossAdd(pts[0], pts[1], pts[2], areaVec);
            if (npts == 4)
                crossAdd(pts[0], pts[2], pts[3], areaVec);
            weight[0] += std::abs(areaVec[0]);
            weight[1] += std::abs(areaVec[1]);
            weight[2] += std::abs(areaVec[2]);
        }
        else
        {
            vtkIdList* ids = nullptr;
            if (cell->GetCellDimension() == 1 || localId == 15)
                ids = cell->GetPointIds();
            else if (localId >= 0 && localId < cell->GetNumberOfEdges())
            {
                vtkCell* edge = cell->GetEdge(localId);
                ids = edge ? edge->GetPointIds() : nullptr;
            }
            if (!ids || ids->GetNumberOfIds() < 2)
                continue;
            double p0[3] = {0.0, 0.0, 0.0};
            double p1[3] = {0.0, 0.0, 0.0};
            grid->GetPoint(ids->GetId(0), p0);
            grid->GetPoint(ids->GetId(ids->GetNumberOfIds() - 1), p1);
            // In 2D XY, edge normal is perpendicular to tangent (dx, dy) -> (|dy|, |dx|, 0).
            weight[0] += std::abs(p1[1] - p0[1]);
            weight[1] += std::abs(p1[0] - p0[0]);
        }
    }

    const double sum = weight[0] + weight[1] + weight[2];
    if (!(sum > 1.0e-18))
        return 0;

    int best = 0;
    if (weight[1] > weight[best])
        best = 1;
    if (weight[2] > weight[best])
        best = 2;
    return (weight[best] >= 0.5 * sum) ? (best + 1) : 0;
}

// Ensure 3D face corners satisfy Fortran TRAN3D outward normal convention:
// (P2 - P1) x (P3 - P1) points away from the owning 3D cell centroid,
// so PL(1) = -PCON pushes strictly inward into the rock mass.
inline void ensureOutwardFaceWinding(vtkUnstructuredGrid* grid, vtkCell* cell,
                                     vtkIdType cornerPids[4], int cornerCount)
{
    if (!grid || !cell || cell->GetCellDimension() != 3 || cornerCount < 3)
        return;

    const vtkIdType nCellPts = cell->GetNumberOfPoints();
    if (nCellPts <= 0)
        return;
    double cellCenter[3] = {0.0, 0.0, 0.0};
    for (vtkIdType pi = 0; pi < nCellPts; ++pi)
    {
        double pt[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(cell->GetPointId(pi), pt);
        cellCenter[0] += pt[0];
        cellCenter[1] += pt[1];
        cellCenter[2] += pt[2];
    }
    cellCenter[0] /= nCellPts;
    cellCenter[1] /= nCellPts;
    cellCenter[2] /= nCellPts;

    double pts[4][3] = {};
    double faceCenter[3] = {0.0, 0.0, 0.0};
    for (int k = 0; k < cornerCount; ++k)
    {
        grid->GetPoint(cornerPids[k], pts[k]);
        faceCenter[0] += pts[k][0];
        faceCenter[1] += pts[k][1];
        faceCenter[2] += pts[k][2];
    }
    faceCenter[0] /= cornerCount;
    faceCenter[1] /= cornerCount;
    faceCenter[2] /= cornerCount;

    const double ux = pts[1][0] - pts[0][0];
    const double uy = pts[1][1] - pts[0][1];
    const double uz = pts[1][2] - pts[0][2];
    const double vx = pts[2][0] - pts[0][0];
    const double vy = pts[2][1] - pts[0][1];
    const double vz = pts[2][2] - pts[0][2];
    const double nx = uy * vz - uz * vy;
    const double ny = uz * vx - ux * vz;
    const double nz = ux * vy - uy * vx;

    const double dot = nx * (faceCenter[0] - cellCenter[0])
                       + ny * (faceCenter[1] - cellCenter[1])
                       + nz * (faceCenter[2] - cellCenter[2]);
    if (dot < 0.0)
        std::reverse(cornerPids, cornerPids + cornerCount);
}

// Ensure 2D edge (pidA -> pidB) satisfies Fortran TRAN2D outward normal convention:
// FNORM = (yB - yA, -(xB - xA)) / |B - A| points away from the owning 2D cell centroid.
inline void ensureOutwardEdgeOrientation(vtkUnstructuredGrid* grid, vtkCell* cell,
                                         vtkIdType& pidA, vtkIdType& pidB)
{
    if (!grid || !cell || cell->GetCellDimension() != 2 || pidA < 0 || pidB < 0)
        return;

    const vtkIdType nCellPts = cell->GetNumberOfPoints();
    if (nCellPts <= 0)
        return;
    double cellCenter[3] = {0.0, 0.0, 0.0};
    for (vtkIdType pi = 0; pi < nCellPts; ++pi)
    {
        double pt[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(cell->GetPointId(pi), pt);
        cellCenter[0] += pt[0];
        cellCenter[1] += pt[1];
    }
    cellCenter[0] /= nCellPts;
    cellCenter[1] /= nCellPts;

    double pA[3] = {0.0, 0.0, 0.0};
    double pB[3] = {0.0, 0.0, 0.0};
    grid->GetPoint(pidA, pA);
    grid->GetPoint(pidB, pB);
    const double nx = pB[1] - pA[1];
    const double ny = -(pB[0] - pA[0]);
    const double midX = 0.5 * (pA[0] + pB[0]);
    const double midY = 0.5 * (pA[1] + pB[1]);
    const double dot = nx * (midX - cellCenter[0]) + ny * (midY - cellCenter[1]);
    if (dot < 0.0)
        std::swap(pidA, pidB);
}

struct OppositeSideCheck
{
    bool hasOppositeSides = false;
    double posMeasure = 0.0;
    double negMeasure = 0.0;
};

// Detect whether selected faces/edges contain significant area/length on BOTH +axis and -axis
// opposite exterior sides (which in GEOSTR releases all constraints in that direction).
inline OppositeSideCheck checkOppositeSidesAlongAxis(vtkUnstructuredGrid* grid,
                                                     const QVector<vtkIdType>& selectedKeys,
                                                     bool faceMode, int axis0Based)
{
    OppositeSideCheck out;
    if (!grid || selectedKeys.isEmpty() || axis0Based < 0 || axis0Based > 2)
        return out;

    PickManager& pm = PickManager::instance();
    for (vtkIdType key : selectedKeys)
    {
        const vtkIdType cellId = faceMode ? pm.unpackFaceCellId(key) : pm.unpackEdgeCellId(key);
        const int localId = faceMode ? pm.unpackFaceLocalId(key) : pm.unpackEdgeLocalId(key);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            continue;
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell)
            continue;

        const vtkIdType nCellPts = cell->GetNumberOfPoints();
        if (nCellPts <= 0)
            continue;
        double cellCenter[3] = {0.0, 0.0, 0.0};
        for (vtkIdType pi = 0; pi < nCellPts; ++pi)
        {
            double pt[3] = {0.0, 0.0, 0.0};
            grid->GetPoint(cell->GetPointId(pi), pt);
            cellCenter[0] += pt[0];
            cellCenter[1] += pt[1];
            cellCenter[2] += pt[2];
        }
        cellCenter[0] /= nCellPts;
        cellCenter[1] /= nCellPts;
        cellCenter[2] /= nCellPts;

        if (faceMode)
        {
            if (cell->GetCellDimension() != 3 || localId < 0 || localId >= cell->GetNumberOfFaces())
                continue;
            vtkCell* face = cell->GetFace(localId);
            vtkIdList* ids = face ? face->GetPointIds() : nullptr;
            const int npts = ids ? std::min<int>(int(ids->GetNumberOfIds()), 4) : 0;
            if (npts < 3)
                continue;
            double pts[4][3] = {};
            double faceCenter[3] = {0.0, 0.0, 0.0};
            for (int k = 0; k < npts; ++k)
            {
                grid->GetPoint(ids->GetId(k), pts[k]);
                faceCenter[0] += pts[k][0];
                faceCenter[1] += pts[k][1];
                faceCenter[2] += pts[k][2];
            }
            faceCenter[0] /= npts;
            faceCenter[1] /= npts;
            faceCenter[2] /= npts;

            auto crossAdd = [](const double a[3], const double b[3], const double c[3], double outV[3])
            {
                const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
                const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
                outV[0] += 0.5 * (uy * vz - uz * vy);
                outV[1] += 0.5 * (uz * vx - ux * vz);
                outV[2] += 0.5 * (ux * vy - uy * vx);
            };
            double areaVec[3] = {0.0, 0.0, 0.0};
            crossAdd(pts[0], pts[1], pts[2], areaVec);
            if (npts == 4)
                crossAdd(pts[0], pts[2], pts[3], areaVec);
            const double area = std::sqrt(areaVec[0] * areaVec[0]
                                          + areaVec[1] * areaVec[1]
                                          + areaVec[2] * areaVec[2]);
            if (!(area > 1.0e-18))
                continue;
            double n[3] = {areaVec[0] / area, areaVec[1] / area, areaVec[2] / area};
            const double dot = n[0] * (faceCenter[0] - cellCenter[0])
                               + n[1] * (faceCenter[1] - cellCenter[1])
                               + n[2] * (faceCenter[2] - cellCenter[2]);
            if (dot < 0.0)
            {
                n[0] = -n[0];
                n[1] = -n[1];
                n[2] = -n[2];
            }
            if (n[axis0Based] > 0.5)
                out.posMeasure += area;
            else if (n[axis0Based] < -0.5)
                out.negMeasure += area;
        }
        else
        {
            if (cell->GetCellDimension() != 2 || localId < 0 || localId >= cell->GetNumberOfEdges())
                continue;
            vtkCell* edge = cell->GetEdge(localId);
            vtkIdList* ids = edge ? edge->GetPointIds() : nullptr;
            if (!ids || ids->GetNumberOfIds() < 2)
                continue;
            double p0[3] = {0.0, 0.0, 0.0};
            double p1[3] = {0.0, 0.0, 0.0};
            grid->GetPoint(ids->GetId(0), p0);
            grid->GetPoint(ids->GetId(ids->GetNumberOfIds() - 1), p1);
            const double dx = p1[0] - p0[0];
            const double dy = p1[1] - p0[1];
            const double len = std::hypot(dx, dy);
            if (!(len > 1.0e-18))
                continue;
            double n[3] = {dy / len, -dx / len, 0.0};
            const double midX = 0.5 * (p0[0] + p1[0]);
            const double midY = 0.5 * (p0[1] + p1[1]);
            if (n[0] * (midX - cellCenter[0]) + n[1] * (midY - cellCenter[1]) < 0.0)
            {
                n[0] = -n[0];
                n[1] = -n[1];
            }
            if (n[axis0Based] > 0.5)
                out.posMeasure += len;
            else if (n[axis0Based] < -0.5)
                out.negMeasure += len;
        }
    }

    const double total = out.posMeasure + out.negMeasure;
    if (out.posMeasure > 0.0 && out.negMeasure > 0.0 && total > 1.0e-18)
        out.hasOppositeSides = (std::min(out.posMeasure, out.negMeasure) > 0.05 * total);
    return out;
}
} // namespace ExteriorBoundaryHelper

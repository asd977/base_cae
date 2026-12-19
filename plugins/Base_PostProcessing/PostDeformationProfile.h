#pragma once

#include "ResultDisplayNames.h"

#include <QString>
#include <QVector>

#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkCutter.h>
#include <vtkDataArray.h>
#include <vtkFeatureEdges.h>
#include <vtkFloatArray.h>
#include <vtkGeometryFilter.h>
#include <vtkIdList.h>
#include <vtkPlane.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkSmartPointer.h>
#include <vtkStaticCleanUnstructuredGrid.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace PostDeformationProfile
{

struct LabelSample
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double inPlaneDispMm = 0.0;
    double totalDispMm = 0.0;
    bool isPeak = false;
    QString text;
};

struct BoundaryCache
{
    bool valid = false;
    bool is2D = false;
    bool hasCavernWall = false;
    double unitFactorToMeters = 1.0;
    QString sourceUnitLabel;
    vtkSmartPointer<vtkPolyData> fullSurface;   // 3D: outer+inner boundary polygons; 2D: boundary lines
    vtkSmartPointer<vtkPolyData> cavernSurface; // 3D: enclosed cavern wall polygons; 2D: inner cavern loops
    std::array<double, 6> fullBounds{{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
    std::array<double, 6> cavernBounds{{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
};

struct ProfileResult
{
    bool valid = false;
    bool usedCavernOnly = false;
    int segmentCount = 0;
    double maxInPlaneDispMm = 0.0;
    double maxTotalDispMm = 0.0;
    double autoScaleFactor = 100.0;
    double appliedScaleFactor = 100.0;
    std::array<double, 6> bounds{{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
    bool hasBounds = false;
    vtkSmartPointer<vtkPolyData> originalLines;
    vtkSmartPointer<vtkPolyData> deformedLines;
    vtkSmartPointer<vtkPolyData> linkLines;
    QVector<LabelSample> labels;
};

namespace detail
{

inline double unitScaleToMeters(const QString& unitText)
{
    const QString u = unitText.trimmed().toLower();
    if (u == QStringLiteral("mm"))
        return 1.0e-3;
    if (u == QStringLiteral("cm"))
        return 1.0e-2;
    if (u == QStringLiteral("m"))
        return 1.0;
    return 1.0;
}

inline double niceEngineeringScale(double rawScale)
{
    if (!std::isfinite(rawScale) || rawScale <= 0.0)
        return 100.0;
    const double clamped = std::clamp(rawScale, 1.0, 50000.0);
    const double exp10 = std::pow(10.0, std::floor(std::log10(clamped)));
    const double mant = clamped / exp10;
    double rounded = 1.0;
    if (mant >= 5.0)
        rounded = 5.0;
    else if (mant >= 2.0)
        rounded = 2.0;
    else
        rounded = 1.0;
    return std::clamp(rounded * exp10, 1.0, 50000.0);
}

inline QString formatMmLabel(double mm, bool isPeak)
{
    const int decimals = (mm >= 100.0) ? 0 : (mm >= 10.0 ? 1 : 2);
    const QString val = QString::number(mm, 'f', decimals) + QStringLiteral(" mm");
    return isPeak ? (QStringLiteral("最大 ") + val) : val;
}

} // namespace detail

inline vtkSmartPointer<vtkFloatArray> extractDisplacementMetersArray(
    vtkUnstructuredGrid* grid,
    double* outUnitFactor = nullptr,
    QString* outUnitLabel = nullptr)
{
    if (!grid || !grid->GetPointData() || grid->GetNumberOfPoints() <= 0)
        return nullptr;

    vtkPointData* pd = grid->GetPointData();
    vtkDataArray* uxArr = nullptr;
    vtkDataArray* uyArr = nullptr;
    vtkDataArray* uzArr = nullptr;
    vtkDataArray* vecArr = nullptr;
    QString uxName, vecName;

    const int nArrays = pd->GetNumberOfArrays();
    for (int i = 0; i < nArrays; ++i)
    {
        vtkDataArray* arr = pd->GetArray(i);
        if (!arr || !arr->GetName())
            continue;
        const QString rawName = QString::fromUtf8(arr->GetName());
        if (ResultDisplayNames::isInternalField(rawName))
            continue;
        const QString unit = ResultDisplayNames::unitOf(rawName);
        if (unit.contains(QLatin1Char('/')) ||
            unit.contains(QStringLiteral("rad"), Qt::CaseInsensitive) ||
            unit.contains(QStringLiteral("pa"), Qt::CaseInsensitive))
        {
            continue;
        }
        const QString key = ResultDisplayNames::keyOf(rawName);
        if (arr->GetNumberOfComponents() == 1)
        {
            if (!uxArr && (key == QStringLiteral("UX") || key == QStringLiteral("DX") ||
                           key == QStringLiteral("U1")))
            {
                uxArr = arr;
                uxName = rawName;
            }
            else if (!uyArr && (key == QStringLiteral("UY") || key == QStringLiteral("DY") ||
                                key == QStringLiteral("U2")))
            {
                uyArr = arr;
            }
            else if (!uzArr && (key == QStringLiteral("UZ") || key == QStringLiteral("DZ") ||
                                key == QStringLiteral("U3")))
            {
                uzArr = arr;
            }
        }
        else if (arr->GetNumberOfComponents() >= 2 && !vecArr &&
                 (key == QStringLiteral("U") || key == QStringLiteral("DISP") ||
                  key == QStringLiteral("DISPLACEMENT") || key == QStringLiteral("UXYZ")))
        {
            vecArr = arr;
            vecName = rawName;
        }
    }

    const vtkIdType nPts = grid->GetNumberOfPoints();
    auto dispMeters = vtkSmartPointer<vtkFloatArray>::New();
    dispMeters->SetName("DispMeters");
    dispMeters->SetNumberOfComponents(3);
    dispMeters->SetNumberOfTuples(nPts);

    if (uxArr && uyArr)
    {
        const QString unit = ResultDisplayNames::unitOf(uxName);
        const double factor = detail::unitScaleToMeters(unit);
        if (outUnitFactor)
            *outUnitFactor = factor;
        if (outUnitLabel)
            *outUnitLabel = unit.isEmpty() ? QStringLiteral("m") : unit;

        for (vtkIdType i = 0; i < nPts; ++i)
        {
            const double ux = uxArr->GetTuple1(i) * factor;
            const double uy = uyArr->GetTuple1(i) * factor;
            const double uz = uzArr ? (uzArr->GetTuple1(i) * factor) : 0.0;
            dispMeters->SetTuple3(i,
                                  std::isfinite(ux) ? ux : 0.0,
                                  std::isfinite(uy) ? uy : 0.0,
                                  std::isfinite(uz) ? uz : 0.0);
        }
        return dispMeters;
    }

    if (vecArr)
    {
        const QString unit = ResultDisplayNames::unitOf(vecName);
        const double factor = detail::unitScaleToMeters(unit);
        if (outUnitFactor)
            *outUnitFactor = factor;
        if (outUnitLabel)
            *outUnitLabel = unit.isEmpty() ? QStringLiteral("m") : unit;

        const int nComp = vecArr->GetNumberOfComponents();
        for (vtkIdType i = 0; i < nPts; ++i)
        {
            const double ux = vecArr->GetComponent(i, 0) * factor;
            const double uy = vecArr->GetComponent(i, 1) * factor;
            const double uz = (nComp >= 3) ? (vecArr->GetComponent(i, 2) * factor) : 0.0;
            dispMeters->SetTuple3(i,
                                  std::isfinite(ux) ? ux : 0.0,
                                  std::isfinite(uy) ? uy : 0.0,
                                  std::isfinite(uz) ? uz : 0.0);
        }
        return dispMeters;
    }

    return nullptr;
}

inline BoundaryCache prepareBoundaryCache(vtkUnstructuredGrid* grid)
{
    BoundaryCache cache;
    if (!grid || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
        return cache;

    auto dispMeters = extractDisplacementMetersArray(
        grid, &cache.unitFactorToMeters, &cache.sourceUnitLabel);
    if (!dispMeters)
        return cache;

    // Determine max cell dimension (3D solid vs 2D planar mesh) and filter out 1D bars/bolts.
    const vtkIdType nCells = grid->GetNumberOfCells();
    int maxDim = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        const int ct = grid->GetCellType(cid);
        if (ct == VTK_TETRA || ct == VTK_HEXAHEDRON || ct == VTK_WEDGE ||
            ct == VTK_PYRAMID || ct == VTK_POLYHEDRON ||
            ct == VTK_QUADRATIC_HEXAHEDRON || ct == VTK_QUADRATIC_TETRA ||
            ct == VTK_QUADRATIC_WEDGE || ct == VTK_QUADRATIC_PYRAMID)
        {
            maxDim = 3;
            break;
        }
        if (ct == VTK_TRIANGLE || ct == VTK_QUAD || ct == VTK_POLYGON ||
            ct == VTK_QUADRATIC_TRIANGLE || ct == VTK_QUADRATIC_QUAD)
        {
            maxDim = std::max(maxDim, 2);
        }
    }
    if (maxDim < 2)
        return cache;

    cache.is2D = (maxDim == 2);

    // Build lightweight grid with only maxDim cells + DispMeters PointData.
    auto filtered = vtkSmartPointer<vtkUnstructuredGrid>::New();
    filtered->SetPoints(grid->GetPoints());
    filtered->GetPointData()->AddArray(dispMeters);
    filtered->Allocate(nCells);

    auto idList = vtkSmartPointer<vtkIdList>::New();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        const int ct = grid->GetCellType(cid);
        int dim = 0;
        if (ct == VTK_TETRA || ct == VTK_HEXAHEDRON || ct == VTK_WEDGE ||
            ct == VTK_PYRAMID || ct == VTK_POLYHEDRON ||
            ct == VTK_QUADRATIC_HEXAHEDRON || ct == VTK_QUADRATIC_TETRA ||
            ct == VTK_QUADRATIC_WEDGE || ct == VTK_QUADRATIC_PYRAMID)
            dim = 3;
        else if (ct == VTK_TRIANGLE || ct == VTK_QUAD || ct == VTK_POLYGON ||
                 ct == VTK_QUADRATIC_TRIANGLE || ct == VTK_QUADRATIC_QUAD)
            dim = 2;

        if (dim != maxDim)
            continue;

        grid->GetCellPoints(cid, idList);
        if (ct == VTK_POLYHEDRON)
        {
            vtkCell* cell = grid->GetCell(cid);
            if (!cell)
                continue;
            const int nFaces = cell->GetNumberOfFaces();
            std::vector<vtkIdType> stream;
            stream.reserve(static_cast<std::size_t>(nFaces) * 5 + 4);
            for (int fi = 0; fi < nFaces; ++fi)
            {
                vtkCell* f = cell->GetFace(fi);
                if (!f || !f->GetPointIds())
                    continue;
                const vtkIdType nf = f->GetPointIds()->GetNumberOfIds();
                stream.push_back(nf);
                for (vtkIdType k = 0; k < nf; ++k)
                    stream.push_back(f->GetPointId(k));
            }
            if (nFaces >= 4 && !stream.empty())
                filtered->InsertNextCell(VTK_POLYHEDRON, nFaces, stream.data());
        }
        else
        {
            filtered->InsertNextCell(ct, idList);
        }
    }

    if (filtered->GetNumberOfCells() <= 0)
        return cache;

    // Weld exact coincident points across MATYPE VTM blocks so internal domain interfaces disappear.
    auto weld = vtkSmartPointer<vtkStaticCleanUnstructuredGrid>::New();
    weld->SetInputData(filtered);
    weld->SetTolerance(0.0);
    weld->Update();

    auto geom = vtkSmartPointer<vtkGeometryFilter>::New();
    geom->SetInputConnection(weld->GetOutputPort());
    geom->Update();

    vtkSmartPointer<vtkPolyData> boundary = vtkSmartPointer<vtkPolyData>::New();
    if (cache.is2D)
    {
        auto edges = vtkSmartPointer<vtkFeatureEdges>::New();
        edges->SetInputConnection(geom->GetOutputPort());
        edges->BoundaryEdgesOn();
        edges->FeatureEdgesOff();
        edges->ManifoldEdgesOff();
        edges->NonManifoldEdgesOff();
        edges->ColoringOff();
        edges->Update();
        if (edges->GetOutput())
            boundary->ShallowCopy(edges->GetOutput());
    }
    else if (geom->GetOutput())
    {
        boundary->ShallowCopy(geom->GetOutput());
    }

    if (!boundary || boundary->GetNumberOfPoints() <= 0 || boundary->GetNumberOfCells() <= 0)
        return cache;

    double fb[6]{};
    boundary->GetBounds(fb);
    for (int i = 0; i < 6; ++i)
        cache.fullBounds[i] = fb[i];
    cache.fullSurface = boundary;

    // Separate enclosed inner cavern walls (or 2D inner loops) from the primary outer shell.
    auto conn = vtkSmartPointer<vtkPolyDataConnectivityFilter>::New();
    conn->SetInputData(boundary);
    conn->SetExtractionModeToAllRegions();
    conn->ColorRegionsOn();
    conn->Update();

    vtkPolyData* colored = conn->GetOutput();
    vtkDataArray* cellRegionArr =
        (colored && colored->GetCellData()) ? colored->GetCellData()->GetArray("RegionId") : nullptr;
    vtkDataArray* ptRegionArr =
        (colored && colored->GetPointData()) ? colored->GetPointData()->GetArray("RegionId") : nullptr;
    const int nRegions = conn->GetNumberOfExtractedRegions();

    auto regionOfCell = [&](vtkIdType ci) -> int
    {
        if (cellRegionArr && ci >= 0 && ci < cellRegionArr->GetNumberOfTuples())
            return static_cast<int>(cellRegionArr->GetTuple1(ci));
        if (ptRegionArr && colored)
        {
            vtkIdType nCellPts = 0;
            const vtkIdType* cellPts = nullptr;
            colored->GetCellPoints(ci, nCellPts, cellPts);
            if (cellPts && nCellPts > 0 && cellPts[0] >= 0 &&
                cellPts[0] < ptRegionArr->GetNumberOfTuples())
            {
                return static_cast<int>(ptRegionArr->GetTuple1(cellPts[0]));
            }
        }
        return -1;
    };

    if (colored && (cellRegionArr || ptRegionArr) && nRegions > 1)
    {
        struct RegionStat
        {
            int cellCount = 0;
            std::array<double, 6> b{{
                std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()
            }};
            double diag = 0.0;
        };
        std::vector<RegionStat> stats(static_cast<std::size_t>(nRegions));
        const vtkIdType nBCells = colored->GetNumberOfCells();
        for (vtkIdType ci = 0; ci < nBCells; ++ci)
        {
            const int r = regionOfCell(ci);
            if (r < 0 || r >= nRegions)
                continue;
            auto& st = stats[static_cast<std::size_t>(r)];
            ++st.cellCount;
            double cb[6]{};
            colored->GetCellBounds(ci, cb);
            st.b[0] = std::min(st.b[0], cb[0]);
            st.b[1] = std::max(st.b[1], cb[1]);
            st.b[2] = std::min(st.b[2], cb[2]);
            st.b[3] = std::max(st.b[3], cb[3]);
            st.b[4] = std::min(st.b[4], cb[4]);
            st.b[5] = std::max(st.b[5], cb[5]);
        }

        int outerRegion = 0;
        double maxDiag = -1.0;
        for (int r = 0; r < nRegions; ++r)
        {
            auto& st = stats[static_cast<std::size_t>(r)];
            if (st.cellCount <= 0)
                continue;
            const double dx = st.b[1] - st.b[0];
            const double dy = st.b[3] - st.b[2];
            const double dz = st.b[5] - st.b[4];
            st.diag = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (st.diag > maxDiag ||
                (std::abs(st.diag - maxDiag) < 1.0e-6 &&
                 st.cellCount > stats[static_cast<std::size_t>(outerRegion)].cellCount))
            {
                maxDiag = st.diag;
                outerRegion = r;
            }
        }

        const auto& ob = stats[static_cast<std::size_t>(outerRegion)].b;
        const double eps = std::max(maxDiag * 1.0e-4, 1.0e-4);
        const int minCavernCells = 4;
        const double minCavernDiag = maxDiag * 0.015;

        std::vector<uint8_t> isCavernRegion(static_cast<std::size_t>(nRegions), 0);
        int cavernRegionCount = 0;
        for (int r = 0; r < nRegions; ++r)
        {
            if (r == outerRegion)
                continue;
            const auto& st = stats[static_cast<std::size_t>(r)];
            if (st.cellCount < minCavernCells || st.diag < minCavernDiag)
                continue;
            const bool insideOuter =
                st.b[0] >= ob[0] - eps && st.b[1] <= ob[1] + eps &&
                st.b[2] >= ob[2] - eps && st.b[3] <= ob[3] + eps &&
                st.b[4] >= ob[4] - eps && st.b[5] <= ob[5] + eps;
            const bool strictlyInside =
                st.b[0] > ob[0] + eps || st.b[1] < ob[1] - eps ||
                st.b[2] > ob[2] + eps || st.b[3] < ob[3] - eps ||
                (!cache.is2D && (st.b[4] > ob[4] + eps || st.b[5] < ob[5] - eps));
            if (insideOuter && strictlyInside)
            {
                isCavernRegion[static_cast<std::size_t>(r)] = 1;
                ++cavernRegionCount;
            }
        }

        if (cavernRegionCount > 0)
        {
            auto cavernPoly = vtkSmartPointer<vtkPolyData>::New();
            cavernPoly->SetPoints(colored->GetPoints());
            cavernPoly->GetPointData()->ShallowCopy(colored->GetPointData());
            auto cells = vtkSmartPointer<vtkCellArray>::New();
            auto cellPts = vtkSmartPointer<vtkIdList>::New();
            for (vtkIdType ci = 0; ci < nBCells; ++ci)
            {
                const int r = regionOfCell(ci);
                if (r < 0 || r >= nRegions || !isCavernRegion[static_cast<std::size_t>(r)])
                    continue;
                colored->GetCellPoints(ci, cellPts);
                cells->InsertNextCell(cellPts);
            }
            if (cache.is2D)
                cavernPoly->SetLines(cells);
            else
                cavernPoly->SetPolys(cells);
            cavernPoly->Modified();

            auto cleanCav = vtkSmartPointer<vtkCleanPolyData>::New();
            cleanCav->SetInputData(cavernPoly);
            cleanCav->PointMergingOff();
            cleanCav->Update();
            if (cleanCav->GetOutput() && cleanCav->GetOutput()->GetNumberOfCells() > 0)
            {
                cache.cavernSurface = vtkSmartPointer<vtkPolyData>::New();
                cache.cavernSurface->ShallowCopy(cleanCav->GetOutput());
                double cb[6]{};
                cache.cavernSurface->GetBounds(cb);
                for (int i = 0; i < 6; ++i)
                    cache.cavernBounds[i] = cb[i];
                cache.hasCavernWall = true;
            }
        }
    }

    cache.valid = true;
    return cache;
}

inline ProfileResult buildProfile(const BoundaryCache& cache,
                                  int planeAxis,
                                  double sectionCoord,
                                  bool onlyCavernWall,
                                  double requestedScaleFactor,
                                  bool buildLinks)
{
    ProfileResult res;
    if (!cache.valid || !cache.fullSurface)
        return res;

    const bool useCavern = onlyCavernWall && cache.hasCavernWall && cache.cavernSurface;
    vtkPolyData* sourcePoly = useCavern ? cache.cavernSurface.GetPointer()
                                        : cache.fullSurface.GetPointer();
    res.usedCavernOnly = useCavern;

    vtkSmartPointer<vtkPolyData> cutLines;
    if (cache.is2D)
    {
        auto clean = vtkSmartPointer<vtkCleanPolyData>::New();
        clean->SetInputData(sourcePoly);
        clean->PointMergingOn();
        clean->SetTolerance(0.0);
        clean->Update();
        cutLines = vtkSmartPointer<vtkPolyData>::New();
        if (clean->GetOutput())
            cutLines->ShallowCopy(clean->GetOutput());
    }
    else
    {
        const int axis = std::clamp(planeAxis, 0, 2);
        double origin[3] = {
            0.5 * (cache.fullBounds[0] + cache.fullBounds[1]),
            0.5 * (cache.fullBounds[2] + cache.fullBounds[3]),
            0.5 * (cache.fullBounds[4] + cache.fullBounds[5])
        };
        double normal[3] = {0.0, 0.0, 0.0};
        origin[axis] = sectionCoord;
        normal[axis] = 1.0;

        auto plane = vtkSmartPointer<vtkPlane>::New();
        plane->SetOrigin(origin);
        plane->SetNormal(normal);

        auto cutter = vtkSmartPointer<vtkCutter>::New();
        cutter->SetInputData(sourcePoly);
        cutter->SetCutFunction(plane);
        cutter->Update();

        auto clean = vtkSmartPointer<vtkCleanPolyData>::New();
        clean->SetInputConnection(cutter->GetOutputPort());
        clean->PointMergingOn();
        clean->SetTolerance(0.0);
        clean->Update();

        cutLines = vtkSmartPointer<vtkPolyData>::New();
        if (clean->GetOutput())
            cutLines->ShallowCopy(clean->GetOutput());
    }

    if (!cutLines || cutLines->GetNumberOfPoints() <= 0 || cutLines->GetNumberOfLines() <= 0)
        return res;

    vtkDataArray* dispArr = cutLines->GetPointData()
                                ? cutLines->GetPointData()->GetArray("DispMeters")
                                : nullptr;
    if (!dispArr || dispArr->GetNumberOfComponents() < 3)
        return res;

    const vtkIdType nPts = cutLines->GetNumberOfPoints();
    const int axis = std::clamp(planeAxis, 0, 2);

    double origBounds[6]{};
    cutLines->GetBounds(origBounds);
    const double dxB = origBounds[1] - origBounds[0];
    const double dyB = origBounds[3] - origBounds[2];
    const double dzB = origBounds[5] - origBounds[4];
    const double profileDiag = std::max(std::sqrt(dxB * dxB + dyB * dyB + dzB * dzB), 1.0e-3);

    double maxInPlaneMeters = 0.0;
    double maxTotalMeters = 0.0;
    vtkIdType peakPointId = -1;

    std::vector<std::array<double, 3>> inPlaneDisps(static_cast<std::size_t>(nPts));
    std::vector<double> inPlaneMags(static_cast<std::size_t>(nPts), 0.0);
    std::vector<double> totalMags(static_cast<std::size_t>(nPts), 0.0);

    for (vtkIdType i = 0; i < nPts; ++i)
    {
        double u[3]{};
        dispArr->GetTuple(i, u);
        for (int k = 0; k < 3; ++k)
        {
            if (!std::isfinite(u[k]))
                u[k] = 0.0;
        }
        const double totalMag = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        totalMags[static_cast<std::size_t>(i)] = totalMag;
        if (totalMag > maxTotalMeters)
            maxTotalMeters = totalMag;

        // Project displacement onto the cross-section plane for 3D cuts so the deformed contour
        // lies cleanly coplanar with the original section outline (matching TASK_CAVE3DLINE).
        if (!cache.is2D)
            u[axis] = 0.0;
        else
            u[2] = 0.0;

        inPlaneDisps[static_cast<std::size_t>(i)] = {{u[0], u[1], u[2]}};
        const double ipMag = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        inPlaneMags[static_cast<std::size_t>(i)] = ipMag;
        if (ipMag > maxInPlaneMeters)
        {
            maxInPlaneMeters = ipMag;
            peakPointId = i;
        }
    }

    res.maxInPlaneDispMm = maxInPlaneMeters * 1000.0;
    res.maxTotalDispMm = maxTotalMeters * 1000.0;

    // Cap auto-scale by each individual cut loop's minor span (<= 18% of opening height/width)
    // so opposing cavern walls (arch subsidence + floor heave) never shoot past each other
    // even when distant caverns inflate the global section diagonal.
    double safeRawScale = (maxInPlaneMeters > 1.0e-12)
                              ? ((0.08 * profileDiag) / maxInPlaneMeters)
                              : 100.0;
    if (maxInPlaneMeters > 1.0e-12)
    {
        auto loopConn = vtkSmartPointer<vtkPolyDataConnectivityFilter>::New();
        loopConn->SetInputData(cutLines);
        loopConn->SetExtractionModeToAllRegions();
        loopConn->ColorRegionsOn();
        loopConn->Update();
        vtkPolyData* looped = loopConn->GetOutput();
        vtkDataArray* ptReg =
            (looped && looped->GetPointData()) ? looped->GetPointData()->GetArray("RegionId") : nullptr;
        const int nLoops = loopConn->GetNumberOfExtractedRegions();
        if (looped && ptReg && nLoops > 0 && looped->GetNumberOfPoints() == nPts)
        {
            const int uAxis = cache.is2D ? 0 : (axis == 0 ? 1 : 0);
            const int vAxis = cache.is2D ? 1 : (axis == 2 ? 1 : 2);
            struct LoopBox
            {
                double uMin = std::numeric_limits<double>::max();
                double uMax = -std::numeric_limits<double>::max();
                double vMin = std::numeric_limits<double>::max();
                double vMax = -std::numeric_limits<double>::max();
                double maxDisp = 0.0;
                int count = 0;
            };
            std::vector<LoopBox> boxes(static_cast<std::size_t>(nLoops));
            for (vtkIdType i = 0; i < nPts; ++i)
            {
                const int r = static_cast<int>(ptReg->GetTuple1(i));
                if (r < 0 || r >= nLoops)
                    continue;
                double p[3]{};
                cutLines->GetPoint(i, p);
                auto& b = boxes[static_cast<std::size_t>(r)];
                b.uMin = std::min(b.uMin, p[uAxis]);
                b.uMax = std::max(b.uMax, p[uAxis]);
                b.vMin = std::min(b.vMin, p[vAxis]);
                b.vMax = std::max(b.vMax, p[vAxis]);
                b.maxDisp = std::max(b.maxDisp, inPlaneMags[static_cast<std::size_t>(i)]);
                ++b.count;
            }
            for (const auto& b : boxes)
            {
                if (b.count < 3 || b.maxDisp < maxInPlaneMeters * 0.25)
                    continue;
                const double spanU = b.uMax - b.uMin;
                const double spanV = b.vMax - b.vMin;
                const double minorSpan = std::min(spanU, spanV);
                const double refSpan = (minorSpan > 1.0e-3) ? minorSpan : std::max(spanU, spanV);
                if (refSpan > 1.0e-3)
                    safeRawScale = std::min(safeRawScale, (0.18 * refSpan) / b.maxDisp);
            }
        }
    }

    res.autoScaleFactor = (maxInPlaneMeters > 1.0e-12)
                              ? detail::niceEngineeringScale(safeRawScale)
                              : 100.0;
    res.appliedScaleFactor = (requestedScaleFactor > 0.0 && std::isfinite(requestedScaleFactor))
                                 ? requestedScaleFactor
                                 : res.autoScaleFactor;

    auto origPoly = vtkSmartPointer<vtkPolyData>::New();
    origPoly->SetPoints(cutLines->GetPoints());
    origPoly->SetLines(cutLines->GetLines());
    origPoly->Modified();

    auto defPts = vtkSmartPointer<vtkPoints>::New();
    defPts->SetDataTypeToDouble();
    defPts->SetNumberOfPoints(nPts);

    for (vtkIdType i = 0; i < nPts; ++i)
    {
        double p[3]{};
        cutLines->GetPoint(i, p);
        const auto& u = inPlaneDisps[static_cast<std::size_t>(i)];
        defPts->SetPoint(i,
                         p[0] + u[0] * res.appliedScaleFactor,
                         p[1] + u[1] * res.appliedScaleFactor,
                         p[2] + u[2] * res.appliedScaleFactor);
    }

    auto defPoly = vtkSmartPointer<vtkPolyData>::New();
    defPoly->SetPoints(defPts);
    defPoly->SetLines(cutLines->GetLines());
    defPoly->Modified();

    // Build spatially thinned displacement connector links (orig -> deformed) so arrows stay crisp.
    auto linkPoly = vtkSmartPointer<vtkPolyData>::New();
    if (buildLinks && maxInPlaneMeters > 1.0e-12)
    {
        auto lPts = vtkSmartPointer<vtkPoints>::New();
        lPts->SetDataTypeToDouble();
        auto lCells = vtkSmartPointer<vtkCellArray>::New();
        const double minDist2 = std::pow(profileDiag * 0.022, 2.0);
        std::vector<std::array<double, 3>> keptLinkOrigins;

        auto emitLink = [&](vtkIdType idx)
        {
            if (inPlaneMags[static_cast<std::size_t>(idx)] <= maxInPlaneMeters * 1.0e-3)
                return;
            double p0[3]{};
            double p1[3]{};
            cutLines->GetPoint(idx, p0);
            defPts->GetPoint(idx, p1);
            const vtkIdType a = lPts->InsertNextPoint(p0);
            const vtkIdType b = lPts->InsertNextPoint(p1);
            vtkIdType ids[2] = {a, b};
            lCells->InsertNextCell(2, ids);
            keptLinkOrigins.push_back({{p0[0], p0[1], p0[2]}});
        };

        if (peakPointId >= 0)
            emitLink(peakPointId);

        for (vtkIdType i = 0; i < nPts; ++i)
        {
            if (i == peakPointId)
                continue;
            double p0[3]{};
            cutLines->GetPoint(i, p0);
            bool tooClose = false;
            for (const auto& q : keptLinkOrigins)
            {
                const double dx = p0[0] - q[0];
                const double dy = p0[1] - q[1];
                const double dz = p0[2] - q[2];
                if (dx * dx + dy * dy + dz * dz < minDist2)
                {
                    tooClose = true;
                    break;
                }
            }
            if (!tooClose)
                emitLink(i);
        }

        linkPoly->SetPoints(lPts);
        linkPoly->SetLines(lCells);
        linkPoly->Modified();
    }

    // Build well-spaced peak & representative displacement labels (in mm).
    if (maxInPlaneMeters > 1.0e-12)
    {
        std::vector<vtkIdType> order(static_cast<std::size_t>(nPts));
        for (vtkIdType i = 0; i < nPts; ++i)
            order[static_cast<std::size_t>(i)] = i;
        std::sort(order.begin(), order.end(),
                  [&](vtkIdType a, vtkIdType b)
                  {
                      return inPlaneMags[static_cast<std::size_t>(a)] >
                             inPlaneMags[static_cast<std::size_t>(b)];
                  });

        const double labelMinDist2 = std::pow(profileDiag * 0.09, 2.0);
        constexpr int kMaxLabels = 20;

        for (vtkIdType idx : order)
        {
            if (res.labels.size() >= kMaxLabels)
                break;
            const double magMm = inPlaneMags[static_cast<std::size_t>(idx)] * 1000.0;
            if (idx != peakPointId && magMm < res.maxInPlaneDispMm * 0.05)
                break;

            double p1[3]{};
            defPts->GetPoint(idx, p1);
            bool tooClose = false;
            for (const auto& existing : res.labels)
            {
                const double dx = p1[0] - existing.x;
                const double dy = p1[1] - existing.y;
                const double dz = p1[2] - existing.z;
                if (dx * dx + dy * dy + dz * dz < labelMinDist2)
                {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose)
                continue;

            LabelSample sample;
            sample.x = p1[0];
            sample.y = p1[1];
            sample.z = p1[2];
            sample.inPlaneDispMm = magMm;
            sample.totalDispMm = totalMags[static_cast<std::size_t>(idx)] * 1000.0;
            sample.isPeak = (idx == peakPointId);
            sample.text = detail::formatMmLabel(sample.inPlaneDispMm, sample.isPeak);
            res.labels.push_back(sample);
        }
    }

    double defBounds[6]{};
    defPoly->GetBounds(defBounds);
    res.bounds = {{
        std::min(origBounds[0], defBounds[0]), std::max(origBounds[1], defBounds[1]),
        std::min(origBounds[2], defBounds[2]), std::max(origBounds[3], defBounds[3]),
        std::min(origBounds[4], defBounds[4]), std::max(origBounds[5], defBounds[5])
    }};
    res.hasBounds = true;
    res.segmentCount = static_cast<int>(origPoly->GetNumberOfLines());
    res.originalLines = origPoly;
    res.deformedLines = defPoly;
    res.linkLines = linkPoly;
    res.valid = true;
    return res;
}

} // namespace PostDeformationProfile

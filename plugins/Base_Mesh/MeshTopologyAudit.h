#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkHexahedron.h>
#include <vtkIdList.h>
#include <vtkPolyData.h>
#include <vtkPyramid.h>
#include <vtkSmartPointer.h>
#include <vtkTetra.h>
#include <vtkUnstructuredGrid.h>
#include <vtkWedge.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MeshTopologyAudit
{

enum class DefectSeverity : uint8_t
{
    None = 0,
    Mild = 1,     // 轻：平整 1四对2三（弱不协调，通常可接受）
    Moderate = 2, // 中：局部错位、翘曲折叠、未缝合缝隙/空腔
    Severe = 3    // 严重：负/零体积或极扁单元、3单元以上空间重叠
};

struct DefectCategory
{
    QString key;
    QString label;
    DefectSeverity severity = DefectSeverity::None;
    int faceCount = 0;
    int groupCount = 0;
    int excavationInvolvedCount = 0;
    QString countSummary;
    QString detailText;
    QVector<qint64> sampleElemIds;
    QVector<qint64> affectedCellIds;
    std::array<double, 6> bounds{{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
    bool hasBounds = false;
    vtkSmartPointer<vtkPolyData> highlightPolyData;
};

struct NonConformingReport
{
    int totalSolidCells = 0;
    int degenerateFacesDropped = 0;
    int quadTriPairCount = 0;         // exact 1-quad <-> 2-triangle non-conforming sets
    int quadTriFaceCount = 0;         // faces in exact 1-quad <-> 2-triangle sets
    int quadTriPlanarPairCount = 0;   // opposite-side & dihedral <= 30 deg
    int quadTriPlanarFaceCount = 0;
    int quadTriWarpedPairCount = 0;   // dihedral > 30 deg or same-side/folded
    int quadTriWarpedFaceCount = 0;
    int quadTriFoldedPairCount = 0;   // subset of warped pairs with same-side/folded normals
    double quadTriMedianDihedralDeg = 0.0;
    double quadTriMaxDihedralDeg = 0.0;

    int partialQuadTriPairCount = 0;  // quads in partial 1-quad <-> 1-triangle overlaps
    int partialQuadTriFaceCount = 0;  // faces in partial 1-quad <-> 1-triangle overlaps
    int interiorGapFaceCount = 0;     // faces in disconnected interior slits/pockets
    int interiorGapComponentCount = 0;
    int totalNonConformingFaces = 0;  // quadTriFaceCount + partialQuadTriFaceCount + interiorGapFaceCount

    int multiOwnerFaceCount = 0;         // faces shared by >= 3 solid cells (spatial overlap)
    int multiOwnerExcavOverlapCount = 0; // >=3-owner faces mixing LAYER<0 and LAYER>=0
    int negativeVolumeCellCount = 0;     // inverted solid cells (signed vol < 0)
    int zeroVolumeCellCount = 0;         // zero-volume solid cells
    int sliverCellCount = 0;             // extreme slivers (vol / Lmax^3 < 1e-4)
    int degenerateHex7Count = 0;         // 7-unique-node degenerate hexahedra
    int excavationInvolvedFaceCount = 0; // non-conforming/overlap faces touching LAYER < 0
    int excavationInterfaceFaceCount = 0;// faces crossing LAYER < 0 and LAYER >= 0

    QHash<int, int> faceCountByMatype;
    QVector<qint64> affectedCellIds;  // 0-based VTK cell IDs owning any flagged defect
    vtkSmartPointer<vtkPolyData> highlightPolyData;
    QVector<DefectCategory> categories;

    bool hasAnyIssue() const noexcept
    {
        return totalNonConformingFaces > 0 || multiOwnerFaceCount > 0 ||
               negativeVolumeCellCount > 0 || zeroVolumeCellCount > 0 ||
               sliverCellCount > 0;
    }
};

namespace detail
{

struct Vec3
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline Vec3 operator-(const Vec3& a, const Vec3& b) noexcept
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3 cross(const Vec3& a, const Vec3& b) noexcept
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline double dot(const Vec3& a, const Vec3& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline double norm2(const Vec3& a) noexcept
{
    return dot(a, a);
}

inline double norm(const Vec3& a) noexcept
{
    return std::sqrt(norm2(a));
}

inline Vec3 readPoint(vtkUnstructuredGrid* grid, vtkIdType pid)
{
    double p[3]{};
    grid->GetPoint(pid, p);
    return {p[0], p[1], p[2]};
}

struct FaceKey
{
    std::array<vtkIdType, 4> v{{-1, -1, -1, -1}};
    bool operator==(const FaceKey& o) const noexcept
    {
        return v == o.v;
    }
};

struct FaceKeyHash
{
    std::size_t operator()(const FaceKey& k) const noexcept
    {
        std::size_t h = static_cast<std::size_t>(k.v[0]);
        h ^= static_cast<std::size_t>(k.v[1]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(k.v[2]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(k.v[3]) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }
};

struct EdgeKey
{
    vtkIdType a = -1;
    vtkIdType b = -1;
    bool operator==(const EdgeKey& o) const noexcept
    {
        return a == o.a && b == o.b;
    }
};

struct EdgeKeyHash
{
    std::size_t operator()(const EdgeKey& k) const noexcept
    {
        std::size_t h = static_cast<std::size_t>(k.a);
        h ^= static_cast<std::size_t>(k.b) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }
};

inline FaceKey makeFaceKey(const vtkIdType* pts, uint8_t npts) noexcept
{
    FaceKey key;
    if (npts == 3)
    {
        vtkIdType a = pts[0], b = pts[1], c = pts[2];
        if (a > b) std::swap(a, b);
        if (b > c) std::swap(b, c);
        if (a > b) std::swap(a, b);
        key.v = {{a, b, c, -1}};
    }
    else
    {
        vtkIdType a = pts[0], b = pts[1], c = pts[2], d = pts[3];
        if (a > b) std::swap(a, b);
        if (c > d) std::swap(c, d);
        if (a > c) std::swap(a, c);
        if (b > d) std::swap(b, d);
        if (b > c) std::swap(b, c);
        key.v = {{a, b, c, d}};
    }
    return key;
}

inline EdgeKey makeEdgeKey(vtkIdType u, vtkIdType v) noexcept
{
    return (u <= v) ? EdgeKey{u, v} : EdgeKey{v, u};
}

struct FaceEntry
{
    vtkIdType cellId = -1;
    vtkIdType secondCellId = -1;
    vtkIdType thirdCellId = -1;
    int matype = 0;
    int layer = 0;
    std::array<vtkIdType, 4> pts{{-1, -1, -1, -1}};
    uint8_t npts = 0;
    uint8_t ownerCount = 0;
    bool hasExcavLayer = false;
    bool hasRetainedLayer = false;
};

// Signed volume + maximum edge length for linear 3D solid cells.
// Uses exact outward face divergence so degenerate 8-node hexes (tet/pyramid/wedge/7-node)
// from IIIN.DAT produce exact right-handed signed volumes.
inline bool computeSolidVolumeAndMaxEdge(vtkUnstructuredGrid* grid,
                                         int cellType,
                                         const vtkIdType* cellPts,
                                         vtkIdType nCellPts,
                                         double& outSignedVol,
                                         double& outMaxEdge)
{
    outSignedVol = 0.0;
    outMaxEdge = 0.0;
    if (!cellPts)
        return false;

    auto edgeMax = [&](const Vec3* p, const int (*edges)[2], int nEdges) -> double
    {
        double m2 = 0.0;
        for (int i = 0; i < nEdges; ++i)
            m2 = std::max(m2, norm2(p[edges[i][0]] - p[edges[i][1]]));
        return std::sqrt(m2);
    };

    if (cellType == VTK_TETRA && nCellPts >= 4)
    {
        Vec3 p[4];
        for (int i = 0; i < 4; ++i)
            p[i] = readPoint(grid, cellPts[i]);
        static constexpr int kEdges[6][2] = {{0, 1}, {1, 2}, {2, 0}, {0, 3}, {1, 3}, {2, 3}};
        outMaxEdge = edgeMax(p, kEdges, 6);
        outSignedVol = dot(p[1] - p[0], cross(p[2] - p[0], p[3] - p[0])) / 6.0;
        return true;
    }

    if (cellType == VTK_HEXAHEDRON && nCellPts >= 8)
    {
        Vec3 p[8];
        for (int i = 0; i < 8; ++i)
            p[i] = readPoint(grid, cellPts[i]);
        static constexpr int kEdges[12][2] = {
            {0, 1}, {1, 2}, {2, 3}, {3, 0},
            {4, 5}, {5, 6}, {6, 7}, {7, 4},
            {0, 4}, {1, 5}, {2, 6}, {3, 7}
        };
        outMaxEdge = edgeMax(p, kEdges, 12);
        const Vec3 o = p[0];
        Vec3 q[8];
        for (int i = 0; i < 8; ++i)
            q[i] = p[i] - o;
        static constexpr int kOutFaces[6][4] = {
            {0, 3, 2, 1}, {4, 5, 6, 7},
            {0, 1, 5, 4}, {1, 2, 6, 5},
            {2, 3, 7, 6}, {3, 0, 4, 7}
        };
        double v6 = 0.0;
        for (int fi = 0; fi < 6; ++fi)
        {
            const int a = kOutFaces[fi][0];
            const int b = kOutFaces[fi][1];
            const int c = kOutFaces[fi][2];
            const int d = kOutFaces[fi][3];
            v6 += dot(q[a], cross(q[b], q[c])) + dot(q[a], cross(q[c], q[d]));
        }
        outSignedVol = v6 / 6.0;
        return true;
    }

    if (cellType == VTK_PYRAMID && nCellPts >= 5)
    {
        Vec3 p[5];
        for (int i = 0; i < 5; ++i)
            p[i] = readPoint(grid, cellPts[i]);
        static constexpr int kEdges[8][2] = {
            {0, 1}, {1, 2}, {2, 3}, {3, 0},
            {0, 4}, {1, 4}, {2, 4}, {3, 4}
        };
        outMaxEdge = edgeMax(p, kEdges, 8);
        const Vec3 o = p[0];
        Vec3 q[5];
        for (int i = 0; i < 5; ++i)
            q[i] = p[i] - o;
        double v6 = dot(q[0], cross(q[3], q[2])) + dot(q[0], cross(q[2], q[1]));
        static constexpr int kSideTris[4][3] = {{0, 1, 4}, {1, 2, 4}, {2, 3, 4}, {3, 0, 4}};
        for (int fi = 0; fi < 4; ++fi)
            v6 += dot(q[kSideTris[fi][0]], cross(q[kSideTris[fi][1]], q[kSideTris[fi][2]]));
        outSignedVol = v6 / 6.0;
        return true;
    }

    if (cellType == VTK_WEDGE && nCellPts >= 6)
    {
        Vec3 p[6];
        for (int i = 0; i < 6; ++i)
            p[i] = readPoint(grid, cellPts[i]);
        static constexpr int kEdges[9][2] = {
            {0, 1}, {1, 2}, {2, 0},
            {3, 4}, {4, 5}, {5, 3},
            {0, 3}, {1, 4}, {2, 5}
        };
        outMaxEdge = edgeMax(p, kEdges, 9);
        const Vec3 o = p[0];
        Vec3 q[6];
        for (int i = 0; i < 6; ++i)
            q[i] = p[i] - o;
        // Native VTK_WEDGE outward faces: bottom (0,1,2), top (3,5,4), sides (0,3,4,1), (1,4,5,2), (2,5,3,0)
        double v6 = dot(q[0], cross(q[1], q[2])) + dot(q[3], cross(q[5], q[4]));
        static constexpr int kSideQuads[3][4] = {{0, 3, 4, 1}, {1, 4, 5, 2}, {2, 5, 3, 0}};
        for (int fi = 0; fi < 3; ++fi)
        {
            const int a = kSideQuads[fi][0];
            const int b = kSideQuads[fi][1];
            const int c = kSideQuads[fi][2];
            const int d = kSideQuads[fi][3];
            v6 += dot(q[a], cross(q[b], q[c])) + dot(q[a], cross(q[c], q[d]));
        }
        outSignedVol = v6 / 6.0;
        return true;
    }

    return false;
}

inline Vec3 cellCentroid(vtkUnstructuredGrid* grid, vtkIdType cid)
{
    vtkIdType nPts = 0;
    const vtkIdType* pts = nullptr;
    grid->GetCellPoints(cid, nPts, pts);
    if (!pts || nPts <= 0)
        return {};
    std::array<vtkIdType, 20> uniq{};
    int uCount = 0;
    Vec3 sum{};
    for (vtkIdType i = 0; i < nPts && uCount < 20; ++i)
    {
        bool seen = false;
        for (int j = 0; j < uCount; ++j)
        {
            if (uniq[j] == pts[i])
            {
                seen = true;
                break;
            }
        }
        if (!seen)
        {
            uniq[uCount++] = pts[i];
            const Vec3 p = readPoint(grid, pts[i]);
            sum.x += p.x;
            sum.y += p.y;
            sum.z += p.z;
        }
    }
    if (uCount <= 0)
        return {};
    return {sum.x / uCount, sum.y / uCount, sum.z / uCount};
}

inline Vec3 faceOutwardUnitNormal(vtkUnstructuredGrid* grid,
                                  vtkIdType cid,
                                  const std::array<vtkIdType, 4>& pts,
                                  uint8_t npts)
{
    if (npts < 3)
        return {};
    const Vec3 p0 = readPoint(grid, pts[0]);
    const Vec3 p1 = readPoint(grid, pts[1]);
    const Vec3 p2 = readPoint(grid, pts[2]);
    Vec3 n = cross(p1 - p0, p2 - p0);
    if (npts == 4)
    {
        const Vec3 p3 = readPoint(grid, pts[3]);
        const Vec3 n2 = cross(p2 - p0, p3 - p0);
        n.x += n2.x;
        n.y += n2.y;
        n.z += n2.z;
    }
    const double len = norm(n);
    if (len <= 1.0e-15)
        return {};
    n = {n.x / len, n.y / len, n.z / len};

    Vec3 fc{};
    for (uint8_t k = 0; k < npts; ++k)
    {
        const Vec3 pk = readPoint(grid, pts[k]);
        fc.x += pk.x;
        fc.y += pk.y;
        fc.z += pk.z;
    }
    fc = {fc.x / npts, fc.y / npts, fc.z / npts};
    const Vec3 c = cellCentroid(grid, cid);
    if (dot(n, fc - c) < 0.0)
        n = {-n.x, -n.y, -n.z};
    return n;
}

inline QString formatSampleElemIds(const QVector<qint64>& ids, int maxShown = 5)
{
    if (ids.isEmpty())
        return QString();
    QStringList parts;
    const int n = std::min<int>(static_cast<int>(ids.size()), maxShown);
    for (int i = 0; i < n; ++i)
        parts << QString::number(ids[i]);
    if (ids.size() > maxShown)
        return parts.join(QStringLiteral("、")) + QStringLiteral(" 等");
    return parts.join(QStringLiteral("、"));
}

} // namespace detail

// Comprehensive topological + geometric audit for 3D solid meshes:
//  1) Deduplicates collapsed faces ([a,b,c,c] -> [a,b,c]) and drops zero-area faces (<3 unique vertices).
//  2) Checks cell-level volume quality (negative/inverted, zero-volume, extreme sliver vol/Lmax^3 < 1e-4)
//     and 7-node degenerate hexahedra.
//  3) Detects >=3-owner faces (true 3D element overlap).
//  4) Splits 1-quad <-> 2-triangle pairs into planar opposite-side (dihedral <= 30 deg, mild)
//     vs warped/folded (dihedral > 30 deg or same-side normals, moderate/severe).
//  5) Detects partial 1-quad <-> 1-triangle mismatches and disconnected interior seams/cavities.
//  6) Produces per-category highlight polydata, bounding boxes, excavation-interface counts, and sample elem IDs.
inline NonConformingReport analyzeNonConformingFaces(vtkUnstructuredGrid* grid)
{
    NonConformingReport report;
    if (!grid || grid->GetNumberOfCells() <= 0 || !grid->GetPoints())
        return report;

    const vtkIdType nCells = grid->GetNumberOfCells();
    vtkDataArray* matypeArr =
        grid->GetCellData() ? grid->GetCellData()->GetArray("MATYPE") : nullptr;
    vtkDataArray* layerArr =
        grid->GetCellData() ? grid->GetCellData()->GetArray("LAYER") : nullptr;
    vtkDataArray* elemIdArr =
        grid->GetCellData() ? grid->GetCellData()->GetArray("elem_id") : nullptr;
    vtkDataArray* patternArr =
        grid->GetCellData() ? grid->GetCellData()->GetArray("IIIN_CONNECTIVITY_PATTERN") : nullptr;

    auto elemIdOf = [&](vtkIdType cid) -> qint64
    {
        if (elemIdArr && cid >= 0 && cid < elemIdArr->GetNumberOfTuples())
        {
            const qint64 v = static_cast<qint64>(std::llround(elemIdArr->GetTuple1(cid)));
            if (v > 0)
                return v;
        }
        return static_cast<qint64>(cid + 1);
    };

    auto layerOf = [&](vtkIdType cid) -> int
    {
        if (layerArr && cid >= 0 && cid < layerArr->GetNumberOfTuples())
            return static_cast<int>(std::llround(layerArr->GetTuple1(cid)));
        return 0;
    };

    std::unordered_map<detail::FaceKey, detail::FaceEntry, detail::FaceKeyHash> faceMap;
    faceMap.reserve(static_cast<std::size_t>(nCells) * 2 + 16);

    auto registerRawFace = [&](vtkIdType cid, int matype, int layer, const vtkIdType* rawPts, int rawCount)
    {
        if (!rawPts || rawCount < 3 || rawCount > 4)
            return;

        std::array<vtkIdType, 4> uniquePts{{-1, -1, -1, -1}};
        uint8_t uniqueCount = 0;
        for (int k = 0; k < rawCount; ++k)
        {
            const vtkIdType pid = rawPts[k];
            bool dup = false;
            for (uint8_t j = 0; j < uniqueCount; ++j)
            {
                if (uniquePts[j] == pid)
                {
                    dup = true;
                    break;
                }
            }
            if (!dup)
                uniquePts[uniqueCount++] = pid;
        }
        if (uniqueCount < 3)
        {
            ++report.degenerateFacesDropped;
            return;
        }

        const detail::FaceKey key = detail::makeFaceKey(uniquePts.data(), uniqueCount);
        auto [it, inserted] = faceMap.try_emplace(key);
        auto& entry = it->second;
        if (inserted || entry.ownerCount == 0)
        {
            entry.cellId = cid;
            entry.matype = matype;
            entry.layer = layer;
            entry.pts = uniquePts;
            entry.npts = uniqueCount;
            entry.ownerCount = 1;
            entry.hasExcavLayer = (layer < 0);
            entry.hasRetainedLayer = (layer >= 0);
        }
        else if (entry.cellId != cid && entry.secondCellId != cid && entry.thirdCellId != cid)
        {
            if (entry.ownerCount == 1)
                entry.secondCellId = cid;
            else if (entry.ownerCount == 2)
                entry.thirdCellId = cid;
            if (entry.ownerCount < 255)
                ++entry.ownerCount;
            if (layer < 0)
                entry.hasExcavLayer = true;
            else
                entry.hasRetainedLayer = true;
        }
    };

    struct WedgeVolSample
    {
        vtkIdType cid = -1;
        double signedVol = 0.0;
        double maxEdge = 0.0;
    };
    std::vector<WedgeVolSample> nativeWedgeSamples;
    int nativeWedgeNegCount = 0;
    int nativeWedgePosCount = 0;

    enum BadVolKind : uint8_t
    {
        VolOk = 0,
        VolNegative = 1,
        VolZero = 2,
        VolSliver = 3
    };
    std::vector<std::pair<vtkIdType, BadVolKind>> badVolumeCells;

    auto classifyVolume = [](double signedVol, double maxEdge) -> BadVolKind
    {
        const double l3 = maxEdge * maxEdge * maxEdge;
        if (l3 <= 1.0e-30)
            return VolZero;
        const double ratio = signedVol / l3;
        if (ratio < -1.0e-12)
            return VolNegative;
        if (ratio <= 1.0e-12)
            return VolZero;
        if (ratio < 1.0e-4)
            return VolSliver;
        return VolOk;
    };

    auto patternCodeOf = [&](vtkIdType cid) -> int
    {
        if (patternArr && cid >= 0 && cid < patternArr->GetNumberOfTuples())
            return static_cast<int>(std::llround(patternArr->GetTuple1(cid)));
        return -1;
    };

    auto reconstructLegacyHex8 = [](int patternCode,
                                    const vtkIdType* localPts,
                                    vtkIdType nLocalPts,
                                    vtkIdType outHex8[8]) -> bool
    {
        if (patternCode < 0 || !localPts || nLocalPts <= 0)
            return false;
        for (int slot = 0; slot < 8; ++slot)
        {
            const int local = (patternCode >> (slot * 3)) & 0x7;
            if (local < 0 || local >= nLocalPts)
                return false;
            outHex8[slot] = localPts[local];
        }
        return true;
    };

    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        const int cellType = grid->GetCellType(cid);
        const int matype = (matypeArr && cid < matypeArr->GetNumberOfTuples())
                               ? static_cast<int>(matypeArr->GetTuple1(cid))
                               : 0;
        const int layer = layerOf(cid);
        const int patCode = patternCodeOf(cid);

        if (cellType == VTK_TETRA || cellType == VTK_HEXAHEDRON ||
            cellType == VTK_WEDGE || cellType == VTK_PYRAMID)
        {
            ++report.totalSolidCells;
            vtkIdType nCellPts = 0;
            const vtkIdType* cellPts = nullptr;
            grid->GetCellPoints(cid, nCellPts, cellPts);
            if (!cellPts)
                continue;

            if (cellType == VTK_HEXAHEDRON && nCellPts == 8)
            {
                std::array<vtkIdType, 8> uniq{};
                int uCount = 0;
                for (int k = 0; k < 8; ++k)
                {
                    bool seen = false;
                    for (int j = 0; j < uCount; ++j)
                    {
                        if (uniq[j] == cellPts[k])
                        {
                            seen = true;
                            break;
                        }
                    }
                    if (!seen)
                        uniq[uCount++] = cellPts[k];
                }
                if (uCount == 7)
                    ++report.degenerateHex7Count;
            }

            double signedVol = 0.0;
            double maxEdge = 0.0;
            vtkIdType legacyHex8[8]{};
            if (reconstructLegacyHex8(patCode, cellPts, nCellPts, legacyHex8))
            {
                if (detail::computeSolidVolumeAndMaxEdge(grid, VTK_HEXAHEDRON, legacyHex8, 8, signedVol, maxEdge))
                {
                    const BadVolKind kind = classifyVolume(signedVol, maxEdge);
                    if (kind != VolOk)
                        badVolumeCells.push_back({cid, kind});
                }
            }
            else if (detail::computeSolidVolumeAndMaxEdge(grid, cellType, cellPts, nCellPts, signedVol, maxEdge))
            {
                if (cellType == VTK_WEDGE)
                {
                    nativeWedgeSamples.push_back({cid, signedVol, maxEdge});
                    if (signedVol < 0.0)
                        ++nativeWedgeNegCount;
                    else if (signedVol > 0.0)
                        ++nativeWedgePosCount;
                }
                else
                {
                    const BadVolKind kind = classifyVolume(signedVol, maxEdge);
                    if (kind != VolOk)
                        badVolumeCells.push_back({cid, kind});
                }
            }

            const int nFaces = (cellType == VTK_TETRA) ? 4
                             : (cellType == VTK_HEXAHEDRON) ? 6 : 5;
            for (int fi = 0; fi < nFaces; ++fi)
            {
                const vtkIdType* localIds = nullptr;
                int fPts = 0;
                switch (cellType)
                {
                case VTK_TETRA:
                    localIds = vtkTetra::GetFaceArray(fi);
                    fPts = 3;
                    break;
                case VTK_HEXAHEDRON:
                    localIds = vtkHexahedron::GetFaceArray(fi);
                    fPts = 4;
                    break;
                case VTK_WEDGE:
                    localIds = vtkWedge::GetFaceArray(fi);
                    fPts = (fi < 2) ? 3 : 4;
                    break;
                case VTK_PYRAMID:
                    localIds = vtkPyramid::GetFaceArray(fi);
                    fPts = (fi == 0) ? 4 : 3;
                    break;
                default:
                    break;
                }
                if (!localIds || fPts < 3)
                    continue;

                vtkIdType rawPts[4]{};
                bool valid = true;
                for (int k = 0; k < fPts; ++k)
                {
                    if (localIds[k] < 0 || localIds[k] >= nCellPts)
                    {
                        valid = false;
                        break;
                    }
                    rawPts[k] = cellPts[localIds[k]];
                }
                if (valid)
                    registerRawFace(cid, matype, layer, rawPts, fPts);
            }
            continue;
        }

        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != 3)
            continue;
        ++report.totalSolidCells;

        if (cellType == VTK_POLYHEDRON && cell->GetPointIds())
        {
            const vtkIdType nPolyPts = cell->GetPointIds()->GetNumberOfIds();
            if (nPolyPts == 7)
                ++report.degenerateHex7Count;
            if (patCode >= 0 && nPolyPts > 0 && nPolyPts <= 8)
            {
                vtkIdType polyLocalPts[8]{};
                for (vtkIdType k = 0; k < nPolyPts; ++k)
                    polyLocalPts[k] = cell->GetPointId(k);
                vtkIdType legacyHex8[8]{};
                double signedVol = 0.0;
                double maxEdge = 0.0;
                if (reconstructLegacyHex8(patCode, polyLocalPts, nPolyPts, legacyHex8) &&
                    detail::computeSolidVolumeAndMaxEdge(grid, VTK_HEXAHEDRON, legacyHex8, 8, signedVol, maxEdge))
                {
                    const BadVolKind kind = classifyVolume(signedVol, maxEdge);
                    if (kind != VolOk)
                        badVolumeCells.push_back({cid, kind});
                }
            }
        }

        const int nFaces = cell->GetNumberOfFaces();
        for (int fi = 0; fi < nFaces; ++fi)
        {
            vtkCell* face = cell->GetFace(fi);
            if (!face || !face->GetPointIds())
                continue;
            const int nFacePts = static_cast<int>(face->GetPointIds()->GetNumberOfIds());
            if (nFacePts < 3)
                continue;
            int cornerCount = nFacePts;
            if (face->GetCellType() == VTK_QUADRATIC_TRIANGLE ||
                face->GetCellType() == VTK_BIQUADRATIC_TRIANGLE || nFacePts == 6)
                cornerCount = 3;
            else if (face->GetCellType() == VTK_QUADRATIC_QUAD ||
                     face->GetCellType() == VTK_BIQUADRATIC_QUAD ||
                     face->GetCellType() == VTK_QUADRATIC_LINEAR_QUAD ||
                     nFacePts == 8 || nFacePts == 9)
                cornerCount = 4;
            if (cornerCount < 3 || cornerCount > 4)
                continue;

            vtkIdType rawPts[4]{};
            for (int k = 0; k < cornerCount; ++k)
                rawPts[k] = face->GetPointId(k);
            registerRawFace(cid, matype, layer, rawPts, cornerCount);
        }
    }

    if (report.totalSolidCells <= 0)
        return report;

    // Resolve native VTK_WEDGE orientation convention (handles both VTK CW and ANSYS CCW wedges cleanly).
    if (!nativeWedgeSamples.empty())
    {
        const double wedgeSign =
            (nativeWedgeNegCount > nativeWedgePosCount * 9 && nativeWedgeNegCount > 0) ? -1.0 : 1.0;
        for (const auto& s : nativeWedgeSamples)
        {
            const BadVolKind kind = classifyVolume(s.signedVol * wedgeSign, s.maxEdge);
            if (kind != VolOk)
                badVolumeCells.push_back({s.cid, kind});
        }
    }

    for (const auto& [cid, kind] : badVolumeCells)
    {
        Q_UNUSED(cid);
        if (kind == VolNegative)
            ++report.negativeVolumeCellCount;
        else if (kind == VolZero)
            ++report.zeroVolumeCellCount;
        else if (kind == VolSliver)
            ++report.sliverCellCount;
    }

    // Collect 1-owner faces and >=3-owner faces.
    std::vector<detail::FaceKey> oneOwnerKeys;
    std::unordered_map<detail::FaceKey, int, detail::FaceKeyHash> oneOwnerIndex;
    std::vector<detail::FaceKey> multiOwnerKeys;

    for (const auto& kv : faceMap)
    {
        if (kv.second.ownerCount == 1)
        {
            const int idx = static_cast<int>(oneOwnerKeys.size());
            oneOwnerKeys.push_back(kv.first);
            oneOwnerIndex.emplace(kv.first, idx);
        }
        else if (kv.second.ownerCount >= 3)
        {
            multiOwnerKeys.push_back(kv.first);
        }
    }

    const int nOneOwner = static_cast<int>(oneOwnerKeys.size());

    enum Flag : uint8_t
    {
        None = 0,
        QuadTriPlanar = 1,
        QuadTriWarped = 2,
        QuadTriPartial = 3,
        InteriorGap = 4
    };
    std::vector<uint8_t> faceFlags(static_cast<std::size_t>(nOneOwner), None);
    std::vector<double> quadTriDihedrals;

    constexpr double kWarpedDihedralThresholdDeg = 30.0;
    constexpr double kRadToDeg = 57.295779513082320876;

    // Step 1: Match 1-quad <-> 2-triangle (split into planar vs warped/folded) & partial 1-quad <-> 1-triangle.
    for (int i = 0; i < nOneOwner; ++i)
    {
        const detail::FaceEntry& quad = faceMap.at(oneOwnerKeys[i]);
        if (quad.npts != 4)
            continue;

        const vtkIdType a = quad.pts[0];
        const vtkIdType b = quad.pts[1];
        const vtkIdType c = quad.pts[2];
        const vtkIdType d = quad.pts[3];

        const vtkIdType diagTris[2][2][3] = {
            {{a, b, c}, {a, c, d}},
            {{a, b, d}, {b, c, d}}
        };

        bool exactMatched = false;
        for (int diag = 0; diag < 2; ++diag)
        {
            const detail::FaceKey k1 = detail::makeFaceKey(diagTris[diag][0], 3);
            const detail::FaceKey k2 = detail::makeFaceKey(diagTris[diag][1], 3);
            const auto it1 = oneOwnerIndex.find(k1);
            const auto it2 = oneOwnerIndex.find(k2);
            if (it1 != oneOwnerIndex.end() && it2 != oneOwnerIndex.end())
            {
                const detail::FaceEntry& e1 = faceMap.at(k1);
                const detail::FaceEntry& e2 = faceMap.at(k2);
                if (e1.cellId != quad.cellId && e2.cellId != quad.cellId)
                {
                    const detail::Vec3 pa = detail::readPoint(grid, a);
                    const detail::Vec3 pb = detail::readPoint(grid, b);
                    const detail::Vec3 pc = detail::readPoint(grid, c);
                    const detail::Vec3 pd = detail::readPoint(grid, d);
                    const detail::Vec3 nA = (diag == 0)
                                                ? detail::cross(pb - pa, pc - pa)
                                                : detail::cross(pb - pa, pd - pa);
                    const detail::Vec3 nB = (diag == 0)
                                                ? detail::cross(pc - pa, pd - pa)
                                                : detail::cross(pc - pb, pd - pb);
                    const double lenA = detail::norm(nA);
                    const double lenB = detail::norm(nB);
                    double dihedralDeg = 0.0;
                    if (lenA > 1.0e-15 && lenB > 1.0e-15)
                    {
                        const double cosA = std::clamp(detail::dot(nA, nB) / (lenA * lenB), -1.0, 1.0);
                        dihedralDeg = std::acos(cosA) * kRadToDeg;
                    }
                    quadTriDihedrals.push_back(dihedralDeg);

                    const detail::Vec3 nq = detail::faceOutwardUnitNormal(grid, quad.cellId, quad.pts, quad.npts);
                    const detail::Vec3 nt1 = detail::faceOutwardUnitNormal(grid, e1.cellId, e1.pts, e1.npts);
                    const detail::Vec3 nt2 = detail::faceOutwardUnitNormal(grid, e2.cellId, e2.pts, e2.npts);
                    const bool folded = (detail::dot(nq, nt1) >= -0.2 || detail::dot(nq, nt2) >= -0.2);
                    const bool warped = folded || (dihedralDeg > kWarpedDihedralThresholdDeg);

                    const uint8_t targetFlag = warped ? QuadTriWarped : QuadTriPlanar;
                    faceFlags[i] = targetFlag;
                    faceFlags[it1->second] = targetFlag;
                    faceFlags[it2->second] = targetFlag;

                    ++report.quadTriPairCount;
                    if (warped)
                    {
                        ++report.quadTriWarpedPairCount;
                        if (folded)
                            ++report.quadTriFoldedPairCount;
                    }
                    else
                    {
                        ++report.quadTriPlanarPairCount;
                    }

                    const bool anyExcav = (quad.layer < 0) || (e1.layer < 0) || (e2.layer < 0);
                    const bool anyRetained = (quad.layer >= 0) || (e1.layer >= 0) || (e2.layer >= 0);
                    if (anyExcav && anyRetained)
                        report.excavationInterfaceFaceCount += 3;

                    exactMatched = true;
                    break;
                }
            }
        }

        if (!exactMatched)
        {
            const vtkIdType allTris[4][3] = {
                {a, b, c}, {a, c, d}, {a, b, d}, {b, c, d}
            };
            bool matchedAnyPartial = false;
            bool crossesExcav = false;
            for (int t = 0; t < 4; ++t)
            {
                const detail::FaceKey kt = detail::makeFaceKey(allTris[t], 3);
                const auto it = oneOwnerIndex.find(kt);
                if (it != oneOwnerIndex.end() &&
                    faceMap.at(kt).cellId != quad.cellId)
                {
                    if (faceFlags[i] == None)
                        faceFlags[i] = QuadTriPartial;
                    if (faceFlags[it->second] == None)
                        faceFlags[it->second] = QuadTriPartial;
                    matchedAnyPartial = true;
                    const int triLayer = faceMap.at(kt).layer;
                    if ((quad.layer < 0) != (triLayer < 0))
                        crossesExcav = true;
                }
            }
            if (matchedAnyPartial)
            {
                ++report.partialQuadTriPairCount;
                if (crossesExcav)
                    report.excavationInterfaceFaceCount += 2;
            }
        }
    }

    if (!quadTriDihedrals.empty())
    {
        std::sort(quadTriDihedrals.begin(), quadTriDihedrals.end());
        report.quadTriMedianDihedralDeg = quadTriDihedrals[quadTriDihedrals.size() / 2];
        report.quadTriMaxDihedralDeg = quadTriDihedrals.back();
    }

    // Step 2: Edge-connected components of remaining 1-owner faces.
    std::unordered_map<detail::EdgeKey, std::vector<int>, detail::EdgeKeyHash> edgeToFaces;
    edgeToFaces.reserve(static_cast<std::size_t>(nOneOwner) * 2 + 16);
    for (int i = 0; i < nOneOwner; ++i)
    {
        if (faceFlags[i] != None)
            continue;
        const detail::FaceEntry& f = faceMap.at(oneOwnerKeys[i]);
        for (uint8_t k = 0; k < f.npts; ++k)
        {
            const detail::EdgeKey ek =
                detail::makeEdgeKey(f.pts[k], f.pts[(k + 1) % f.npts]);
            edgeToFaces[ek].push_back(i);
        }
    }

    struct ComponentInfo
    {
        std::vector<int> faceIndices;
        std::array<double, 6> bounds{{
            std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
            std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
            std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()
        }};
        bool hasNonManifoldOrOpenEdge = false;
    };

    std::vector<uint8_t> visited(static_cast<std::size_t>(nOneOwner), 0);
    std::vector<ComponentInfo> components;
    std::queue<int> bfs;

    for (int start = 0; start < nOneOwner; ++start)
    {
        if (faceFlags[start] != None || visited[start])
            continue;

        ComponentInfo comp;
        visited[start] = 1;
        bfs.push(start);
        std::unordered_map<detail::EdgeKey, int, detail::EdgeKeyHash> compEdgeCount;

        while (!bfs.empty())
        {
            const int cur = bfs.front();
            bfs.pop();
            comp.faceIndices.push_back(cur);

            const detail::FaceEntry& f = faceMap.at(oneOwnerKeys[cur]);
            for (uint8_t k = 0; k < f.npts; ++k)
            {
                double xyz[3]{};
                grid->GetPoint(f.pts[k], xyz);
                comp.bounds[0] = std::min(comp.bounds[0], xyz[0]);
                comp.bounds[1] = std::max(comp.bounds[1], xyz[0]);
                comp.bounds[2] = std::min(comp.bounds[2], xyz[1]);
                comp.bounds[3] = std::max(comp.bounds[3], xyz[1]);
                comp.bounds[4] = std::min(comp.bounds[4], xyz[2]);
                comp.bounds[5] = std::max(comp.bounds[5], xyz[2]);

                const detail::EdgeKey ek =
                    detail::makeEdgeKey(f.pts[k], f.pts[(k + 1) % f.npts]);
                ++compEdgeCount[ek];
                const auto eIt = edgeToFaces.find(ek);
                if (eIt != edgeToFaces.end())
                {
                    for (int nb : eIt->second)
                    {
                        if (!visited[nb])
                        {
                            visited[nb] = 1;
                            bfs.push(nb);
                        }
                    }
                }
            }
        }

        for (const auto& ec : compEdgeCount)
        {
            if (ec.second != 2)
            {
                comp.hasNonManifoldOrOpenEdge = true;
                break;
            }
        }
        components.push_back(std::move(comp));
    }

    if (components.size() > 1)
    {
        std::sort(components.begin(), components.end(),
                  [](const ComponentInfo& a, const ComponentInfo& b)
                  { return a.faceIndices.size() > b.faceIndices.size(); });

        const auto& outer = components[0].bounds;
        const double diag = std::max({outer[1] - outer[0], outer[3] - outer[2], outer[5] - outer[4], 1.0});
        const double eps = diag * 1.0e-6;

        for (std::size_t ci = 1; ci < components.size(); ++ci)
        {
            const auto& comp = components[ci];
            const auto& b = comp.bounds;
            const bool insideAllAxes =
                b[0] >= outer[0] - eps && b[1] <= outer[1] + eps &&
                b[2] >= outer[2] - eps && b[3] <= outer[3] + eps &&
                b[4] >= outer[4] - eps && b[5] <= outer[5] + eps;
            const bool strictlyInsideAtLeastOneAxis =
                b[0] > outer[0] + eps || b[1] < outer[1] - eps ||
                b[2] > outer[2] + eps || b[3] < outer[3] - eps ||
                b[4] > outer[4] + eps || b[5] < outer[5] - eps;
            const bool enclosedInPrimary = insideAllAxes && strictlyInsideAtLeastOneAxis;

            if (comp.hasNonManifoldOrOpenEdge || enclosedInPrimary)
            {
                ++report.interiorGapComponentCount;
                for (int idx : comp.faceIndices)
                    faceFlags[idx] = InteriorGap;
            }
        }
    }

    // Helper builder for per-category highlight polydata, bounds, affected cells, and sample elem IDs.
    struct CategoryBuilder
    {
        DefectCategory cat;
        vtkSmartPointer<vtkCellArray> polys;
        QSet<qint64> cellSet;
        QSet<qint64> sampleSet;

        CategoryBuilder(const QString& key, const QString& label, DefectSeverity sev)
        {
            cat.key = key;
            cat.label = label;
            cat.severity = sev;
            cat.bounds = {{
                std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()
            }};
            polys = vtkSmartPointer<vtkCellArray>::New();
        }

        void addFace(vtkUnstructuredGrid* g,
                     const std::array<vtkIdType, 4>& pts,
                     uint8_t npts,
                     vtkIdType cid,
                     qint64 eid,
                     bool isExcav)
        {
            polys->InsertNextCell(static_cast<vtkIdType>(npts));
            for (uint8_t k = 0; k < npts; ++k)
            {
                polys->InsertCellPoint(pts[k]);
                double xyz[3]{};
                g->GetPoint(pts[k], xyz);
                cat.bounds[0] = std::min(cat.bounds[0], xyz[0]);
                cat.bounds[1] = std::max(cat.bounds[1], xyz[0]);
                cat.bounds[2] = std::min(cat.bounds[2], xyz[1]);
                cat.bounds[3] = std::max(cat.bounds[3], xyz[1]);
                cat.bounds[4] = std::min(cat.bounds[4], xyz[2]);
                cat.bounds[5] = std::max(cat.bounds[5], xyz[2]);
                cat.hasBounds = true;
            }
            ++cat.faceCount;
            if (isExcav)
                ++cat.excavationInvolvedCount;
            if (cid >= 0)
                cellSet.insert(static_cast<qint64>(cid));
            if (eid > 0 && cat.sampleElemIds.size() < 6 && !sampleSet.contains(eid))
            {
                sampleSet.insert(eid);
                cat.sampleElemIds.push_back(eid);
            }
        }

        DefectCategory finalize(vtkUnstructuredGrid* g)
        {
            cat.affectedCellIds = cellSet.values().toVector();
            std::sort(cat.affectedCellIds.begin(), cat.affectedCellIds.end());
            if (!cat.hasBounds)
                cat.bounds = {{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
            if (cat.faceCount > 0)
            {
                auto pd = vtkSmartPointer<vtkPolyData>::New();
                pd->SetPoints(g->GetPoints());
                pd->SetPolys(polys);
                pd->Modified();
                cat.highlightPolyData = pd;
            }
            return std::move(cat);
        }
    };

    CategoryBuilder bBadVol(QStringLiteral("bad_volume"),
                            QStringLiteral("负/零体积及极扁单元"),
                            DefectSeverity::Severe);
    CategoryBuilder bMulti(QStringLiteral("multi_owner"),
                           QStringLiteral("3单元以上共面（重叠）"),
                           DefectSeverity::Severe);
    CategoryBuilder bGap(QStringLiteral("interior_gap"),
                         QStringLiteral("内部错位缝 / 空腔面"),
                         DefectSeverity::Moderate);
    CategoryBuilder bWarped(QStringLiteral("quad_tri_warped"),
                            QStringLiteral("1四对2三（翘曲/折叠）"),
                            DefectSeverity::Moderate);
    CategoryBuilder bPartial(QStringLiteral("quad_tri_partial"),
                             QStringLiteral("1四对1三（半匹配错位）"),
                             DefectSeverity::Moderate);
    CategoryBuilder bPlanar(QStringLiteral("quad_tri_planar"),
                            QStringLiteral("1四对2三（平整/弱不协调）"),
                            DefectSeverity::Mild);

    auto combinedPoly = vtkSmartPointer<vtkPolyData>::New();
    combinedPoly->SetPoints(grid->GetPoints());
    auto combinedPolys = vtkSmartPointer<vtkCellArray>::New();
    combinedPoly->SetPolys(combinedPolys);

    QSet<qint64> allAffectedCells;

    // Populate 1-owner non-conforming categories.
    for (int i = 0; i < nOneOwner; ++i)
    {
        const uint8_t flag = faceFlags[i];
        if (flag == None)
            continue;

        const detail::FaceEntry& f = faceMap.at(oneOwnerKeys[i]);
        const qint64 eid = elemIdOf(f.cellId);
        const bool isExcav = (f.layer < 0);
        if (isExcav)
            ++report.excavationInvolvedFaceCount;

        if (flag == QuadTriPlanar)
        {
            ++report.quadTriFaceCount;
            ++report.quadTriPlanarFaceCount;
            bPlanar.addFace(grid, f.pts, f.npts, f.cellId, eid, isExcav);
        }
        else if (flag == QuadTriWarped)
        {
            ++report.quadTriFaceCount;
            ++report.quadTriWarpedFaceCount;
            bWarped.addFace(grid, f.pts, f.npts, f.cellId, eid, isExcav);
        }
        else if (flag == QuadTriPartial)
        {
            ++report.partialQuadTriFaceCount;
            bPartial.addFace(grid, f.pts, f.npts, f.cellId, eid, isExcav);
        }
        else if (flag == InteriorGap)
        {
            ++report.interiorGapFaceCount;
            bGap.addFace(grid, f.pts, f.npts, f.cellId, eid, isExcav);
        }

        ++report.totalNonConformingFaces;
        report.faceCountByMatype[f.matype] = report.faceCountByMatype.value(f.matype, 0) + 1;
        allAffectedCells.insert(static_cast<qint64>(f.cellId));

        combinedPolys->InsertNextCell(static_cast<vtkIdType>(f.npts));
        for (uint8_t k = 0; k < f.npts; ++k)
            combinedPolys->InsertCellPoint(f.pts[k]);
    }

    // Populate >=3-owner overlap faces.
    report.multiOwnerFaceCount = static_cast<int>(multiOwnerKeys.size());
    for (const auto& key : multiOwnerKeys)
    {
        const detail::FaceEntry& f = faceMap.at(key);
        const bool mixesExcav = (f.hasExcavLayer && f.hasRetainedLayer);
        if (mixesExcav)
        {
            ++report.multiOwnerExcavOverlapCount;
            ++report.excavationInterfaceFaceCount;
        }
        if (f.hasExcavLayer)
            ++report.excavationInvolvedFaceCount;

        bMulti.addFace(grid, f.pts, f.npts, f.cellId, elemIdOf(f.cellId), f.hasExcavLayer);
        allAffectedCells.insert(static_cast<qint64>(f.cellId));
        if (f.secondCellId >= 0)
        {
            bMulti.cellSet.insert(static_cast<qint64>(f.secondCellId));
            allAffectedCells.insert(static_cast<qint64>(f.secondCellId));
        }
        if (f.thirdCellId >= 0)
        {
            bMulti.cellSet.insert(static_cast<qint64>(f.thirdCellId));
            allAffectedCells.insert(static_cast<qint64>(f.thirdCellId));
        }
        report.faceCountByMatype[f.matype] = report.faceCountByMatype.value(f.matype, 0) + 1;

        combinedPolys->InsertNextCell(static_cast<vtkIdType>(f.npts));
        for (uint8_t k = 0; k < f.npts; ++k)
            combinedPolys->InsertCellPoint(f.pts[k]);
    }

    // Populate bad-volume (negative/zero/sliver) cell faces for 3D highlighting.
    int badVolExcavCells = 0;
    for (const auto& [cid, kind] : badVolumeCells)
    {
        Q_UNUSED(kind);
        allAffectedCells.insert(static_cast<qint64>(cid));
        const qint64 eid = elemIdOf(cid);
        const int layer = layerOf(cid);
        if (layer < 0)
            ++badVolExcavCells;

        const int cellType = grid->GetCellType(cid);
        if (cellType != VTK_TETRA && cellType != VTK_HEXAHEDRON &&
            cellType != VTK_WEDGE && cellType != VTK_PYRAMID)
        {
            vtkCell* cell = grid->GetCell(cid);
            if (!cell)
                continue;
            const int nFaces = cell->GetNumberOfFaces();
            for (int fi = 0; fi < nFaces; ++fi)
            {
                vtkCell* face = cell->GetFace(fi);
                if (!face || !face->GetPointIds())
                    continue;
                const int fPts = static_cast<int>(face->GetPointIds()->GetNumberOfIds());
                if (fPts < 3 || fPts > 4)
                    continue;
                std::array<vtkIdType, 4> uniq{{-1, -1, -1, -1}};
                uint8_t uCount = 0;
                for (int k = 0; k < fPts; ++k)
                {
                    const vtkIdType pid = face->GetPointId(k);
                    bool dup = false;
                    for (uint8_t j = 0; j < uCount; ++j)
                    {
                        if (uniq[j] == pid) { dup = true; break; }
                    }
                    if (!dup)
                        uniq[uCount++] = pid;
                }
                if (uCount >= 3)
                    bBadVol.addFace(grid, uniq, uCount, cid, eid, false);
            }
            continue;
        }
        vtkIdType nCellPts = 0;
        const vtkIdType* cellPts = nullptr;
        grid->GetCellPoints(cid, nCellPts, cellPts);
        if (!cellPts)
            continue;
        const int nFaces = (cellType == VTK_TETRA) ? 4
                         : (cellType == VTK_HEXAHEDRON) ? 6 : 5;
        for (int fi = 0; fi < nFaces; ++fi)
        {
            const vtkIdType* localIds = nullptr;
            int fPts = 0;
            switch (cellType)
            {
            case VTK_TETRA: localIds = vtkTetra::GetFaceArray(fi); fPts = 3; break;
            case VTK_HEXAHEDRON: localIds = vtkHexahedron::GetFaceArray(fi); fPts = 4; break;
            case VTK_WEDGE: localIds = vtkWedge::GetFaceArray(fi); fPts = (fi < 2) ? 3 : 4; break;
            case VTK_PYRAMID: localIds = vtkPyramid::GetFaceArray(fi); fPts = (fi == 0) ? 4 : 3; break;
            default: break;
            }
            if (!localIds || fPts < 3)
                continue;
            std::array<vtkIdType, 4> uniq{{-1, -1, -1, -1}};
            uint8_t uCount = 0;
            bool ok = true;
            for (int k = 0; k < fPts; ++k)
            {
                if (localIds[k] < 0 || localIds[k] >= nCellPts)
                {
                    ok = false;
                    break;
                }
                const vtkIdType pid = cellPts[localIds[k]];
                bool dup = false;
                for (uint8_t j = 0; j < uCount; ++j)
                {
                    if (uniq[j] == pid)
                    {
                        dup = true;
                        break;
                    }
                }
                if (!dup)
                    uniq[uCount++] = pid;
            }
            if (ok && uCount >= 3)
                bBadVol.addFace(grid, uniq, uCount, cid, eid, false);
        }
    }
    bBadVol.cat.excavationInvolvedCount = badVolExcavCells;

    // Finalize summaries & descriptions for all 6 ordered categories.
    const int badVolTotal =
        report.negativeVolumeCellCount + report.zeroVolumeCellCount + report.sliverCellCount;
    bBadVol.cat.groupCount = badVolTotal;
    if (badVolTotal == 0)
    {
        bBadVol.cat.severity = DefectSeverity::None;
        bBadVol.cat.countSummary = QStringLiteral("0 单元");
        bBadVol.cat.detailText = QStringLiteral("未发现负体积、零体积或极扁畸形实体单元。");
    }
    else
    {
        bBadVol.cat.countSummary = QStringLiteral("%1 单元").arg(badVolTotal);
        QStringList parts;
        if (report.negativeVolumeCellCount > 0)
            parts << QStringLiteral("负体积 %1 个").arg(report.negativeVolumeCellCount);
        if (report.zeroVolumeCellCount > 0)
            parts << QStringLiteral("零体积 %1 个").arg(report.zeroVolumeCellCount);
        if (report.sliverCellCount > 0)
            parts << QStringLiteral("极扁单元 %1 个").arg(report.sliverCellCount);
        bBadVol.cat.detailText =
            QStringLiteral("包含%1（示例单元：%2）。此类单元极易导致雅可比病态和局部假应力极值，建议优先排查。")
                .arg(parts.join(QStringLiteral("、")),
                     detail::formatSampleElemIds(bBadVol.cat.sampleElemIds));
    }

    bMulti.cat.groupCount = report.multiOwnerFaceCount;
    if (report.multiOwnerFaceCount == 0)
    {
        bMulti.cat.severity = DefectSeverity::None;
        bMulti.cat.countSummary = QStringLiteral("0 面");
        bMulti.cat.detailText = QStringLiteral("未发现 3 个及以上实体单元共用同一面的空间重叠区域。");
    }
    else
    {
        bMulti.cat.countSummary = QStringLiteral("%1 面").arg(report.multiOwnerFaceCount);
        QString extra;
        if (report.multiOwnerExcavOverlapCount > 0)
        {
            extra = QStringLiteral("，其中 %1 个面同时叠压了开挖体与保留围岩")
                        .arg(report.multiOwnerExcavOverlapCount);
        }
        bMulti.cat.detailText =
            QStringLiteral("共 %1 个面被 3 个及以上实体单元共用（涉及 %2 个单元%3；示例单元：%4）。同一空间重复叠放单元会造成双倍刚度/自重或开挖后残留。")
                .arg(report.multiOwnerFaceCount)
                .arg(bMulti.cellSet.size())
                .arg(extra, detail::formatSampleElemIds(bMulti.cat.sampleElemIds));
    }

    bGap.cat.groupCount = report.interiorGapComponentCount;
    if (report.interiorGapFaceCount == 0)
    {
        bGap.cat.severity = DefectSeverity::None;
        bGap.cat.countSummary = QStringLiteral("0 处");
        bGap.cat.detailText = QStringLiteral("未发现内部错位悬挂节点接缝、穿插块或封闭空腔。");
    }
    else
    {
        bGap.cat.countSummary =
            QStringLiteral("%1 处 / %2 面")
                .arg(report.interiorGapComponentCount)
                .arg(report.interiorGapFaceCount);
        bGap.cat.detailText =
            QStringLiteral("共 %1 处独立内部裂面/空腔（%2 面，涉及 %3 个单元；示例单元：%4）。多为悬挂节点错位接缝、悬空插穿单元或缺失单元空洞。")
                .arg(report.interiorGapComponentCount)
                .arg(report.interiorGapFaceCount)
                .arg(bGap.cellSet.size())
                .arg(detail::formatSampleElemIds(bGap.cat.sampleElemIds));
    }

    bWarped.cat.groupCount = report.quadTriWarpedPairCount;
    if (report.quadTriWarpedPairCount == 0)
    {
        bWarped.cat.severity = DefectSeverity::None;
        bWarped.cat.countSummary = QStringLiteral("0 组");
        bWarped.cat.detailText = QStringLiteral("未发现严重翘曲（二面角 > 30°）或同向折叠的 1四对2三 接口。");
    }
    else
    {
        bWarped.cat.countSummary =
            QStringLiteral("%1 组 / %2 面")
                .arg(report.quadTriWarpedPairCount)
                .arg(report.quadTriWarpedFaceCount);
        const QString foldPart =
            report.quadTriFoldedPairCount > 0
                ? QStringLiteral("（含 %1 组同向折叠）").arg(report.quadTriFoldedPairCount)
                : QString();
        bWarped.cat.detailText =
            QStringLiteral("共 %1 组%2（%3 面，最大二面角 %4°；示例单元：%5）。该处四边形严重非平面或两侧翻折，易出现局部应力集中。")
                .arg(report.quadTriWarpedPairCount)
                .arg(foldPart)
                .arg(report.quadTriWarpedFaceCount)
                .arg(report.quadTriMaxDihedralDeg, 0, 'f', 1)
                .arg(detail::formatSampleElemIds(bWarped.cat.sampleElemIds));
    }

    bPartial.cat.groupCount = report.partialQuadTriPairCount;
    if (report.partialQuadTriFaceCount == 0)
    {
        bPartial.cat.severity = DefectSeverity::None;
        bPartial.cat.countSummary = QStringLiteral("0 组");
        bPartial.cat.detailText = QStringLiteral("未发现仅半边对上的 1四对1三 错位接口。");
    }
    else
    {
        bPartial.cat.countSummary =
            QStringLiteral("%1 组 / %2 面")
                .arg(report.partialQuadTriPairCount)
                .arg(report.partialQuadTriFaceCount);
        bPartial.cat.detailText =
            QStringLiteral("共 %1 组（%2 面，涉及 %3 个单元；示例单元：%4）。四边形仅一半对上三角形，另一半存在再细分或局部缺面错位。")
                .arg(report.partialQuadTriPairCount)
                .arg(report.partialQuadTriFaceCount)
                .arg(bPartial.cellSet.size())
                .arg(detail::formatSampleElemIds(bPartial.cat.sampleElemIds));
    }

    bPlanar.cat.groupCount = report.quadTriPlanarPairCount;
    if (report.quadTriPlanarPairCount == 0)
    {
        bPlanar.cat.severity = DefectSeverity::None;
        bPlanar.cat.countSummary = QStringLiteral("0 组");
        bPlanar.cat.detailText = QStringLiteral("未发现平整的 1四对2三 过渡面。");
    }
    else
    {
        bPlanar.cat.countSummary =
            QStringLiteral("%1 组 / %2 面")
                .arg(report.quadTriPlanarPairCount)
                .arg(report.quadTriPlanarFaceCount);
        bPlanar.cat.detailText =
            QStringLiteral("共 %1 组（%2 面，涉及 %3 个单元，二面角 ≤ 30°）。4 个角点完全共用节点、无悬挂点，属于过渡区常见的弱不协调；远离洞壁时对整体变形与宏观应力影响很小。")
                .arg(report.quadTriPlanarPairCount)
                .arg(report.quadTriPlanarFaceCount)
                .arg(bPlanar.cellSet.size());
    }

    report.categories.push_back(bBadVol.finalize(grid));
    report.categories.push_back(bMulti.finalize(grid));
    report.categories.push_back(bGap.finalize(grid));
    report.categories.push_back(bWarped.finalize(grid));
    report.categories.push_back(bPartial.finalize(grid));
    report.categories.push_back(bPlanar.finalize(grid));

    report.affectedCellIds = allAffectedCells.values().toVector();
    std::sort(report.affectedCellIds.begin(), report.affectedCellIds.end());
    if (combinedPolys->GetNumberOfCells() > 0)
    {
        combinedPoly->Modified();
        report.highlightPolyData = combinedPoly;
    }
    return report;
}

} // namespace MeshTopologyAudit

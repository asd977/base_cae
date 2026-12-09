#pragma once

// Internal module included by SMESHBridge.cpp inside its anonymous namespace.
// Encapsulates:
// 1. NativeFailureDiagnosis: structured SMESH subMesh failure inspection
//    independent of truncated text error logs.
// 2. SweepHypothesisLedger: reference-counted ownership ledger for hypotheses
//    attached to CAD solids, shared faces, and shared edges so in-place sweep
//    downgrades never leave stale hypotheses on released shared entities.

enum class NativeFailureKind
{
    None = 0,
    Edge1D,
    Surface2D,
    VolumeOverlap3D,
    VolumeInconsistent3D,
    VolumeRetryLimit3D,
    VolumeOther3D,
    SweepFailed
};

inline const char* failureKindTag(NativeFailureKind k)
{
    switch (k)
    {
    case NativeFailureKind::Edge1D:               return "Edge1D";
    case NativeFailureKind::Surface2D:            return "Surface2D";
    case NativeFailureKind::VolumeOverlap3D:      return "Overlap3D";
    case NativeFailureKind::VolumeInconsistent3D: return "Inconsistent3D";
    case NativeFailureKind::VolumeRetryLimit3D:   return "RetryLimit3D";
    case NativeFailureKind::VolumeOther3D:        return "Volume3D";
    case NativeFailureKind::SweepFailed:          return "Sweep";
    case NativeFailureKind::None:
    default:                                      return "None";
    }
}

struct NativeFailedSolidInfo
{
    int solidIndex = 0;
    bool isSweep = false;
    bool hasEdgeFailure = false;
    bool hasSurfaceFailure = false;
    bool hasVolumeFailure = false;
    NativeFailureKind primaryKind = NativeFailureKind::None;
    std::vector<int> failedFaceShapeIds;
    std::vector<int> overlapFaceShapeIds;
    std::string volumeComment;
};

struct NativeFailureDiagnosis
{
    std::vector<NativeFailedSolidInfo> solids;
    std::set<int> solidSet;
    std::set<int> failedFaceShapeIds;
    std::set<int> overlapFaceShapeIds;
    bool hasRetriableSurfaceOrTetFailure = false;
    bool hasSurfaceFailure = false;
    bool hasOverlapFailure = false;
    bool hasSweepFailure = false;
};

struct OverlapTri
{
    double p[3][3]{};
    double bmin[3]{};
    double bmax[3]{};
    smIdType n[3]{};
    int cadFaceId = 0;
};

inline bool segmentIntersectsTriangle3D(const double s0[3],
                                        const double s1[3],
                                        const double t0[3],
                                        const double t1[3],
                                        const double t2[3])
{
    const double dir[3] = {s1[0] - s0[0], s1[1] - s0[1], s1[2] - s0[2]};
    const double e1[3] = {t1[0] - t0[0], t1[1] - t0[1], t1[2] - t0[2]};
    const double e2[3] = {t2[0] - t0[0], t2[1] - t0[1], t2[2] - t0[2]};
    const double h[3] = {
        dir[1] * e2[2] - dir[2] * e2[1],
        dir[2] * e2[0] - dir[0] * e2[2],
        dir[0] * e2[1] - dir[1] * e2[0]
    };
    const double det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
    if (std::abs(det) < 1.0e-12)
        return false;
    const double invDet = 1.0 / det;
    const double s[3] = {s0[0] - t0[0], s0[1] - t0[1], s0[2] - t0[2]};
    const double u = invDet * (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]);
    if (u < -1.0e-5 || u > 1.0 + 1.0e-5)
        return false;
    const double q[3] = {
        s[1] * e1[2] - s[2] * e1[1],
        s[2] * e1[0] - s[0] * e1[2],
        s[0] * e1[1] - s[1] * e1[0]
    };
    const double v = invDet * (dir[0] * q[0] + dir[1] * q[1] + dir[2] * q[2]);
    if (v < -1.0e-5 || u + v > 1.0 + 1.0e-5)
        return false;
    const double t = invDet * (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]);
    return t > 1.0e-4 && t < 1.0 - 1.0e-4;
}

inline bool trianglesIntersect3D(const OverlapTri& a, const OverlapTri& b)
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (a.n[i] == b.n[j])
                return false;
    for (int k = 0; k < 3; ++k)
    {
        if (a.bmax[k] < b.bmin[k] || b.bmax[k] < a.bmin[k])
            return false;
    }
    if (segmentIntersectsTriangle3D(a.p[0], a.p[1], b.p[0], b.p[1], b.p[2]) ||
        segmentIntersectsTriangle3D(a.p[1], a.p[2], b.p[0], b.p[1], b.p[2]) ||
        segmentIntersectsTriangle3D(a.p[2], a.p[0], b.p[0], b.p[1], b.p[2]) ||
        segmentIntersectsTriangle3D(b.p[0], b.p[1], a.p[0], a.p[1], a.p[2]) ||
        segmentIntersectsTriangle3D(b.p[1], b.p[2], a.p[0], a.p[1], a.p[2]) ||
        segmentIntersectsTriangle3D(b.p[2], b.p[0], a.p[0], a.p[1], a.p[2]))
    {
        return true;
    }

    // Coplanar fallback: catch planar hole/plate triangles lying in the same plane.
    const double ae1[3] = {a.p[1][0] - a.p[0][0], a.p[1][1] - a.p[0][1], a.p[1][2] - a.p[0][2]};
    const double ae2[3] = {a.p[2][0] - a.p[0][0], a.p[2][1] - a.p[0][1], a.p[2][2] - a.p[0][2]};
    const double be1[3] = {b.p[1][0] - b.p[0][0], b.p[1][1] - b.p[0][1], b.p[1][2] - b.p[0][2]};
    const double be2[3] = {b.p[2][0] - b.p[0][0], b.p[2][1] - b.p[0][1], b.p[2][2] - b.p[0][2]};
    const double nA[3] = {
        ae1[1] * ae2[2] - ae1[2] * ae2[1],
        ae1[2] * ae2[0] - ae1[0] * ae2[2],
        ae1[0] * ae2[1] - ae1[1] * ae2[0]
    };
    const double nB[3] = {
        be1[1] * be2[2] - be1[2] * be2[1],
        be1[2] * be2[0] - be1[0] * be2[2],
        be1[0] * be2[1] - be1[1] * be2[0]
    };
    const double lenA2 = nA[0] * nA[0] + nA[1] * nA[1] + nA[2] * nA[2];
    const double lenB2 = nB[0] * nB[0] + nB[1] * nB[1] + nB[2] * nB[2];
    if (lenA2 <= 1.0e-30 || lenB2 <= 1.0e-30)
        return false;
    const double crossAB[3] = {
        nA[1] * nB[2] - nA[2] * nB[1],
        nA[2] * nB[0] - nA[0] * nB[2],
        nA[0] * nB[1] - nA[1] * nB[0]
    };
    const double crossAB2 = crossAB[0] * crossAB[0] + crossAB[1] * crossAB[1] + crossAB[2] * crossAB[2];
    if (crossAB2 > 1.0e-6 * lenA2 * lenB2)
        return false;

    const double invLenA = 1.0 / std::sqrt(lenA2);
    const double uA[3] = {nA[0] * invLenA, nA[1] * invLenA, nA[2] * invLenA};
    const double scale = std::max({
        a.bmax[0] - a.bmin[0], a.bmax[1] - a.bmin[1], a.bmax[2] - a.bmin[2],
        b.bmax[0] - b.bmin[0], b.bmax[1] - b.bmin[1], b.bmax[2] - b.bmin[2], 1.0e-6});
    double maxDist = 0.0;
    for (int i = 0; i < 3; ++i)
    {
        const double d = std::abs(
            uA[0] * (b.p[i][0] - a.p[0][0]) +
            uA[1] * (b.p[i][1] - a.p[0][1]) +
            uA[2] * (b.p[i][2] - a.p[0][2]));
        maxDist = std::max(maxDist, d);
    }
    if (maxDist > 1.0e-4 * scale)
        return false;

    const int drop = (std::abs(uA[0]) >= std::abs(uA[1]) && std::abs(uA[0]) >= std::abs(uA[2])) ? 0
                   : (std::abs(uA[1]) >= std::abs(uA[2]) ? 1 : 2);
    const int c0 = (drop + 1) % 3;
    const int c1 = (drop + 2) % 3;
    double pa[3][2], pb[3][2];
    for (int i = 0; i < 3; ++i)
    {
        pa[i][0] = a.p[i][c0];
        pa[i][1] = a.p[i][c1];
        pb[i][0] = b.p[i][c0];
        pb[i][1] = b.p[i][c1];
    }
    auto orient2 = [](const double p[2], const double q[2], const double r[2]) {
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0]);
    };
    const double eps2 = 1.0e-9 * scale * scale;
    for (int i = 0; i < 3; ++i)
    {
        const int i2 = (i + 1) % 3;
        for (int j = 0; j < 3; ++j)
        {
            const int j2 = (j + 1) % 3;
            const double o1 = orient2(pa[i], pa[i2], pb[j]);
            const double o2 = orient2(pa[i], pa[i2], pb[j2]);
            const double o3 = orient2(pb[j], pb[j2], pa[i]);
            const double o4 = orient2(pb[j], pb[j2], pa[i2]);
            if ((o1 > eps2 && o2 < -eps2 || o1 < -eps2 && o2 > eps2) &&
                (o3 > eps2 && o4 < -eps2 || o3 < -eps2 && o4 > eps2))
                return true;
        }
    }
    auto pointInside2 = [&](const double pt[2], const double tri[3][2]) {
        const double d0 = orient2(tri[0], tri[1], pt);
        const double d1 = orient2(tri[1], tri[2], pt);
        const double d2 = orient2(tri[2], tri[0], pt);
        return (d0 > eps2 && d1 > eps2 && d2 > eps2) || (d0 < -eps2 && d1 < -eps2 && d2 < -eps2);
    };
    for (int i = 0; i < 3; ++i)
    {
        if (pointInside2(pa[i], pb) || pointInside2(pb[i], pa))
            return true;
    }
    return false;
}

inline void localizeOverlappingCadFaces(SMESH_Mesh& mesh,
                                        const TopoDS_Shape& solid,
                                        std::vector<int>& outSolidFaces,
                                        std::set<int>& outDiagFaces,
                                        std::size_t maxFaces = 24)
{
    SMESHDS_Mesh* ds = mesh.GetMeshDS();
    if (!ds || solid.IsNull())
        return;

    TopTools_IndexedMapOfShape sFaces;
    TopExp::MapShapes(solid, TopAbs_FACE, sFaces);
    std::vector<OverlapTri> tris;
    tris.reserve(4096);

    auto pushTri = [&](const SMDS_MeshNode* n0, const SMDS_MeshNode* n1, const SMDS_MeshNode* n2, int cadFaceId) {
        if (!n0 || !n1 || !n2)
            return;
        OverlapTri tri;
        tri.cadFaceId = cadFaceId;
        const SMDS_MeshNode* nodes[3] = {n0, n1, n2};
        for (int k = 0; k < 3; ++k)
        {
            tri.n[k] = nodes[k]->GetID();
            tri.p[k][0] = nodes[k]->X();
            tri.p[k][1] = nodes[k]->Y();
            tri.p[k][2] = nodes[k]->Z();
        }
        for (int c = 0; c < 3; ++c)
        {
            tri.bmin[c] = std::min({tri.p[0][c], tri.p[1][c], tri.p[2][c]});
            tri.bmax[c] = std::max({tri.p[0][c], tri.p[1][c], tri.p[2][c]});
        }
        tris.push_back(tri);
    };

    for (int fi = 1; fi <= sFaces.Extent(); ++fi)
    {
        const TopoDS_Shape& f = sFaces(fi);
        const int cadFaceId = ds->ShapeToIndex(f);
        if (cadFaceId <= 0)
            continue;
        auto* fsm = mesh.GetSubMesh(f);
        if (!fsm)
            continue;
        auto* fds = fsm->GetSubMeshDS();
        if (!fds)
            continue;
        auto elemIt = fds->GetElements();
        while (elemIt && elemIt->more())
        {
            const SMDS_MeshElement* elem = elemIt->next();
            if (!elem || elem->GetType() != SMDSAbs_Face)
                continue;
            const int nb = elem->NbNodes();
            if (nb == 3)
                pushTri(elem->GetNode(0), elem->GetNode(1), elem->GetNode(2), cadFaceId);
            else if (nb >= 4)
            {
                pushTri(elem->GetNode(0), elem->GetNode(1), elem->GetNode(2), cadFaceId);
                pushTri(elem->GetNode(0), elem->GetNode(2), elem->GetNode(3), cadFaceId);
            }
            if (tris.size() > 200000)
                return;
        }
    }

    if (tris.size() < 2)
        return;

    double gMin[3] = {tris[0].bmin[0], tris[0].bmin[1], tris[0].bmin[2]};
    double gMax[3] = {tris[0].bmax[0], tris[0].bmax[1], tris[0].bmax[2]};
    for (const auto& t : tris)
    {
        for (int c = 0; c < 3; ++c)
        {
            gMin[c] = std::min(gMin[c], t.bmin[c]);
            gMax[c] = std::max(gMax[c], t.bmax[c]);
        }
    }

    const int N = std::clamp(int(std::cbrt(double(tris.size()) / 4.0)), 4, 32);
    double invSpan[3]{};
    for (int c = 0; c < 3; ++c)
        invSpan[c] = double(N) / std::max(gMax[c] - gMin[c], 1.0e-6);

    std::vector<std::vector<std::size_t>> cells(static_cast<std::size_t>(N * N * N));
    std::vector<std::size_t> oversizedTris;
    std::vector<bool> isOversized(tris.size(), false);

    for (std::size_t ti = 0; ti < tris.size(); ++ti)
    {
        const auto& t = tris[ti];
        const int ix0 = std::clamp(int((t.bmin[0] - gMin[0]) * invSpan[0]), 0, N - 1);
        const int ix1 = std::clamp(int((t.bmax[0] - gMin[0]) * invSpan[0]), 0, N - 1);
        const int iy0 = std::clamp(int((t.bmin[1] - gMin[1]) * invSpan[1]), 0, N - 1);
        const int iy1 = std::clamp(int((t.bmax[1] - gMin[1]) * invSpan[1]), 0, N - 1);
        const int iz0 = std::clamp(int((t.bmin[2] - gMin[2]) * invSpan[2]), 0, N - 1);
        const int iz1 = std::clamp(int((t.bmax[2] - gMin[2]) * invSpan[2]), 0, N - 1);
        const std::size_t cover = static_cast<std::size_t>(ix1 - ix0 + 1) *
                                  static_cast<std::size_t>(iy1 - iy0 + 1) *
                                  static_cast<std::size_t>(iz1 - iz0 + 1);
        if (cover > 64)
        {
            isOversized[ti] = true;
            oversizedTris.push_back(ti);
        }
        else
        {
            for (int iz = iz0; iz <= iz1; ++iz)
                for (int iy = iy0; iy <= iy1; ++iy)
                    for (int ix = ix0; ix <= ix1; ++ix)
                        cells[static_cast<std::size_t>((iz * N + iy) * N + ix)].push_back(ti);
        }
    }

    std::set<int> foundSet(outSolidFaces.begin(), outSolidFaces.end());
    std::size_t pairChecks = 0;
    constexpr std::size_t kMaxPairChecks = 3000000;
    auto recordHit = [&](const OverlapTri& a, const OverlapTri& b) {
        if (a.cadFaceId > 0 && foundSet.insert(a.cadFaceId).second)
        {
            outSolidFaces.push_back(a.cadFaceId);
            outDiagFaces.insert(a.cadFaceId);
        }
        if (b.cadFaceId > 0 && foundSet.insert(b.cadFaceId).second)
        {
            outSolidFaces.push_back(b.cadFaceId);
            outDiagFaces.insert(b.cadFaceId);
        }
    };

    for (std::size_t ti : oversizedTris)
    {
        const auto& a = tris[ti];
        for (std::size_t tj = 0; tj < tris.size(); ++tj)
        {
            if (tj == ti || (isOversized[tj] && tj < ti))
                continue;
            const auto& b = tris[tj];
            if (a.bmax[0] < b.bmin[0] || b.bmax[0] < a.bmin[0] ||
                a.bmax[1] < b.bmin[1] || b.bmax[1] < a.bmin[1] ||
                a.bmax[2] < b.bmin[2] || b.bmax[2] < a.bmin[2])
                continue;
            if (++pairChecks > kMaxPairChecks)
                return;
            if (trianglesIntersect3D(a, b))
            {
                recordHit(a, b);
                if (foundSet.size() >= maxFaces)
                    return;
            }
        }
    }

    for (const auto& cell : cells)
    {
        if (cell.size() < 2)
            continue;
        const std::size_t lim = std::min<std::size_t>(cell.size(), 256);
        for (std::size_t i = 0; i < lim; ++i)
        {
            const std::size_t ia = cell[i];
            const auto& a = tris[ia];
            for (std::size_t j = i + 1; j < lim; ++j)
            {
                const std::size_t ib = cell[j];
                if (ia == ib)
                    continue;
                if (++pairChecks > kMaxPairChecks)
                    return;
                const auto& b = tris[ib];
                if (trianglesIntersect3D(a, b))
                {
                    recordHit(a, b);
                    if (foundSet.size() >= maxFaces)
                        return;
                }
            }
        }
    }
}

inline NativeFailureDiagnosis diagnoseMeshFailures(
    SMESH_Mesh& mesh,
    int solidCount,
    const std::function<TopoDS_Shape(int)>& getSolid,
    const std::function<bool(int)>& isSelected,
    const std::function<bool(int)>& isSweep)
{
    NativeFailureDiagnosis diag;
    SMESHDS_Mesh* ds = mesh.GetMeshDS();
    for (int i = 1; i <= solidCount; ++i)
    {
        if (!isSelected(i)) continue;
        const TopoDS_Shape solid = getSolid(i);
        if (solid.IsNull()) continue;

        NativeFailedSolidInfo info;
        info.solidIndex = i;
        info.isSweep = isSweep ? isSweep(i) : false;

        if (auto* sm = mesh.GetSubMesh(solid))
        {
            const auto err = sm->GetComputeError();
            if (err && !err->IsOK())
            {
                info.hasVolumeFailure = true;
                info.volumeComment = err->myComment;
            }
            else if (sm->GetComputeState() == SMESH_subMesh::FAILED_TO_COMPUTE)
            {
                info.hasVolumeFailure = true;
            }
        }

        TopTools_IndexedMapOfShape sFaces;
        TopExp::MapShapes(solid, TopAbs_FACE, sFaces);
        for (int fi = 1; fi <= sFaces.Extent(); ++fi)
        {
            const TopoDS_Shape& f = sFaces(fi);
            if (auto* fsm = mesh.GetSubMesh(f))
            {
                const auto ferr = fsm->GetComputeError();
                const bool failed = (ferr && !ferr->IsOK()) ||
                                    fsm->GetComputeState() == SMESH_subMesh::FAILED_TO_COMPUTE;
                if (failed)
                {
                    info.hasSurfaceFailure = true;
                    const int fid = ds ? ds->ShapeToIndex(f) : 0;
                    if (fid > 0)
                    {
                        info.failedFaceShapeIds.push_back(fid);
                        diag.failedFaceShapeIds.insert(fid);
                    }
                }
            }
        }

        TopTools_IndexedMapOfShape sEdges;
        TopExp::MapShapes(solid, TopAbs_EDGE, sEdges);
        for (int ei = 1; ei <= sEdges.Extent(); ++ei)
        {
            if (auto* esm = mesh.GetSubMesh(sEdges(ei)))
            {
                const auto eerr = esm->GetComputeError();
                if ((eerr && !eerr->IsOK()) ||
                    esm->GetComputeState() == SMESH_subMesh::FAILED_TO_COMPUTE)
                {
                    info.hasEdgeFailure = true;
                    break;
                }
            }
        }

        if (!info.hasVolumeFailure && !info.hasSurfaceFailure && !info.hasEdgeFailure)
            continue;

        const bool isOverlap =
            info.volumeComment.find("overlap") != std::string::npos ||
            info.volumeComment.find("overlaps") != std::string::npos;
        const bool isInconsistent =
            info.volumeComment.find("surface mesh not consistent") != std::string::npos;
        const bool isTooManyAttempts =
            info.volumeComment.find("too many attempts") != std::string::npos;

        if (isOverlap && ds && !info.volumeComment.empty())
        {
            std::istringstream iss(info.volumeComment);
            std::string token;
            while (iss >> token)
            {
                if (token != "face") continue;
                long long elemId = 0;
                if (!(iss >> elemId)) break;
                if (const auto* elem = ds->FindElement(elemId))
                {
                    const int cadFaceId = elem->GetShapeID();
                    if (cadFaceId > 0)
                    {
                        info.overlapFaceShapeIds.push_back(cadFaceId);
                        diag.overlapFaceShapeIds.insert(cadFaceId);
                    }
                }
            }
        }
        if (isOverlap && ds && info.overlapFaceShapeIds.empty())
        {
            localizeOverlappingCadFaces(mesh, solid, info.overlapFaceShapeIds, diag.overlapFaceShapeIds);
        }

        if (info.isSweep)
        {
            info.primaryKind = NativeFailureKind::SweepFailed;
            diag.hasSweepFailure = true;
        }
        else if (isOverlap)
        {
            info.primaryKind = NativeFailureKind::VolumeOverlap3D;
            diag.hasOverlapFailure = true;
            diag.hasRetriableSurfaceOrTetFailure = true;
            if (info.hasSurfaceFailure) diag.hasSurfaceFailure = true;
        }
        else if (info.hasSurfaceFailure)
        {
            info.primaryKind = NativeFailureKind::Surface2D;
            diag.hasSurfaceFailure = true;
            diag.hasRetriableSurfaceOrTetFailure = true;
        }
        else if (isInconsistent)
        {
            info.primaryKind = NativeFailureKind::VolumeInconsistent3D;
            diag.hasRetriableSurfaceOrTetFailure = true;
        }
        else if (isTooManyAttempts)
        {
            info.primaryKind = NativeFailureKind::VolumeRetryLimit3D;
            diag.hasRetriableSurfaceOrTetFailure = true;
        }
        else if (info.hasVolumeFailure)
        {
            info.primaryKind = NativeFailureKind::VolumeOther3D;
            diag.hasRetriableSurfaceOrTetFailure = true;
        }
        else
        {
            info.primaryKind = NativeFailureKind::Edge1D;
            diag.hasRetriableSurfaceOrTetFailure = true;
        }

        diag.solidSet.insert(i);
        diag.solids.push_back(std::move(info));
    }
    return diag;
}

inline double steppedRecoveryMinSize(double curMin, double maxSz, double factor = 0.25)
{
    if (curMin <= 0.0) return 0.0;
    const double next = curMin * factor;
    return (maxSz > 0.0 && next < maxSz * 0.004) ? 0.0 : next;
}

inline std::string formatSolidPreviewList(const std::vector<int>& sids)
{
    std::string idList;
    const std::size_t previewCount = std::min<std::size_t>(sids.size(), 8);
    for (std::size_t k = 0; k < previewCount; ++k)
    {
        if (k > 0) idList += u8"、";
        idList += std::to_string(sids[k]);
    }
    if (sids.size() > previewCount)
        idList += u8" 等 " + std::to_string(sids.size()) + u8" 个";
    return idList;
}

inline bool applyCurvatureProximityRecovery(NETGENPlugin_Hypothesis* hyp,
                                            int tier,
                                            double maxScale,
                                            int targetVolOptSteps,
                                            bool isVolume,
                                            double minSizeFloor = 0.0)
{
    if (!hyp)
        return false;
    bool changed = false;
    if (!hyp->GetMeshSizeFile().empty())
    {
        hyp->SetMeshSizeFile("");
        changed = true;
    }
    const double targetMin = (minSizeFloor > 0.0)
        ? ((hyp->GetMinSize() > 0.0) ? std::min(hyp->GetMinSize(), minSizeFloor) : minSizeFloor)
        : 0.0;
    if (std::abs(hyp->GetMinSize() - targetMin) > 1.0e-9 && hyp->GetMinSize() > targetMin + 1.0e-9)
    {
        hyp->SetMinSize(targetMin);
        changed = true;
    }
    const double curMax = hyp->GetMaxSize();
    if (curMax > 0.0 && maxScale > 0.0 && maxScale < 0.999)
    {
        hyp->SetMaxSize(curMax * maxScale);
        changed = true;
    }

    const int t = std::clamp(tier, 0, 2);
    static constexpr double kGrowthRates[3] = {0.55, 0.45, 0.40};
    static constexpr double kSegPerEdges[3] = {1.00, 1.40, 1.80};
    static constexpr double kSegPerRadii[3] = {2.00, 2.80, 3.50};
    const double tierGR = kGrowthRates[t];
    const double tierEdge = (minSizeFloor > 0.0)
        ? std::min(kSegPerEdges[t], t == 0 ? 0.85 : 1.20)
        : kSegPerEdges[t];
    const double tierRad = (minSizeFloor > 0.0)
        ? std::min(kSegPerRadii[t], t == 0 ? 1.60 : 2.20)
        : kSegPerRadii[t];

    if (hyp->GetFineness() != NETGENPlugin_Hypothesis::UserDefined)
    {
        // SetFineness overwrites growth/curvature density fields unless called before them.
        hyp->SetFineness(NETGENPlugin_Hypothesis::UserDefined);
        hyp->SetGrowthRate(tierGR);
        hyp->SetNbSegPerEdge(tierEdge);
        hyp->SetNbSegPerRadius(tierRad);
        changed = true;
    }
    else
    {
        if (hyp->GetGrowthRate() > tierGR + 1.0e-6)
        {
            hyp->SetGrowthRate(tierGR);
            changed = true;
        }
        if (hyp->GetNbSegPerEdge() < tierEdge - 1.0e-6)
        {
            hyp->SetNbSegPerEdge(tierEdge);
            changed = true;
        }
        if (hyp->GetNbSegPerRadius() < tierRad - 1.0e-6)
        {
            hyp->SetNbSegPerRadius(tierRad);
            changed = true;
        }
    }

    if (!hyp->GetSurfaceCurvature())
    {
        hyp->SetSurfaceCurvature(true);
        changed = true;
    }
    if (!hyp->GetOptimize())
    {
        hyp->SetOptimize(true);
        changed = true;
    }
    if (hyp->GetNbSurfOptSteps() < 2)
    {
        hyp->SetNbSurfOptSteps(2);
        changed = true;
    }
    if (isVolume)
    {
        const int clampedVol = std::min(hyp->GetNbVolOptSteps(), std::max(0, targetVolOptSteps));
        if (hyp->GetNbVolOptSteps() != clampedVol)
        {
            hyp->SetNbVolOptSteps(clampedVol);
            changed = true;
        }
    }
    return changed;
}

inline double computeSurgicalFaceMinSizeFloor(const TopoDS_Shape& face,
                                              double baseMax,
                                              double inheritedMin,
                                              int tier)
{
    if (face.IsNull() || tier >= 2)
        return 0.0;
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(face, TopAbs_EDGE, edges);
    if (edges.Extent() < 16)
        return 0.0;
    const double refMin = (inheritedMin > 0.0)
        ? inheritedMin
        : (baseMax > 0.0 ? baseMax * 0.015 : 0.0);
    if (refMin <= 0.0)
        return 0.0;
    const double factor = (tier == 0) ? 0.50 : 0.25;
    return std::max(refMin * factor, baseMax * (tier == 0 ? 0.008 : 0.004));
}

inline int countNonDegeneratedFaceEdges(const TopoDS_Shape& face)
{
    if (face.IsNull() || face.ShapeType() != TopAbs_FACE)
        return 0;
    TopTools_IndexedMapOfShape fEdges;
    TopExp::MapShapes(face, TopAbs_EDGE, fEdges);
    int count = 0;
    for (int ei = 1; ei <= fEdges.Extent(); ++ei)
    {
        if (!BRep_Tool::Degenerated(TopoDS::Edge(fEdges(ei))))
            ++count;
    }
    return count;
}

inline int faceBoundarySegmentCount(const SMESH_Mesh& mesh, const TopoDS_Shape& face)
{
    if (face.IsNull() || face.ShapeType() != TopAbs_FACE)
        return 0;
    TopTools_IndexedMapOfShape fEdges;
    TopExp::MapShapes(face, TopAbs_EDGE, fEdges);
    int totalSegs = 0;
    for (int ei = 1; ei <= fEdges.Extent(); ++ei)
    {
        if (BRep_Tool::Degenerated(TopoDS::Edge(fEdges(ei))))
            continue;
        auto* eSub = const_cast<SMESH_Mesh&>(mesh).GetSubMesh(fEdges(ei));
        if (!eSub || !eSub->IsMeshComputed() || !eSub->GetSubMeshDS())
            return 0;
        const int n = eSub->GetSubMeshDS()->NbElements();
        if (n <= 0)
            return 0;
        totalSegs += n;
    }
    return totalSegs;
}

inline bool isPlanarCadFace(const TopoDS_Shape& face)
{
    if (face.IsNull() || face.ShapeType() != TopAbs_FACE)
        return false;
    try
    {
        return BRepAdaptor_Surface(TopoDS::Face(face), false).GetType() == GeomAbs_Plane;
    }
    catch (...)
    {
        return false;
    }
}

inline bool applyCurvedOverlapChordalError(NETGENPlugin_Hypothesis* hyp,
                                           const TopoDS_Shape& shape,
                                           double baseMax,
                                           int tier,
                                           bool conservativeForHeavySolid = false)
{
    if (!hyp || shape.IsNull())
        return false;
    bool hasCurved = false;
    if (shape.ShapeType() == TopAbs_FACE)
    {
        const BRepAdaptor_Surface surf(TopoDS::Face(shape), false);
        hasCurved = (surf.GetType() != GeomAbs_Plane);
    }
    else
    {
        TopTools_IndexedMapOfShape sFaces;
        TopExp::MapShapes(shape, TopAbs_FACE, sFaces);
        for (int fi = 1; fi <= sFaces.Extent(); ++fi)
        {
            const BRepAdaptor_Surface surf(TopoDS::Face(sFaces(fi)), false);
            if (surf.GetType() != GeomAbs_Plane)
            {
                hasCurved = true;
                break;
            }
        }
    }
    if (!hasCurved)
        return false;

    double minEdgeLen = 0.0;
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    for (int ei = 1; ei <= edges.Extent(); ++ei)
    {
        GProp_GProps gp;
        BRepGProp::LinearProperties(edges(ei), gp);
        const double len = std::abs(double(gp.Mass()));
        if (std::isfinite(len) && len > 1.0e-4)
            minEdgeLen = (minEdgeLen <= 0.0) ? len : std::min(minEdgeLen, len);
    }
    const double refMax = (baseMax > 0.0) ? baseMax : hyp->GetMaxSize();
    if (refMax <= 0.0)
        return false;
    const int t = std::clamp(tier, 0, 2);
    const bool largeMultiHoleFace = (shape.ShapeType() == TopAbs_FACE && edges.Extent() >= 64);
    const double lo = (conservativeForHeavySolid || largeMultiHoleFace)
        ? std::max(1.0e-4, refMax * (t == 0 ? 0.0080 : 0.0040))
        : std::max(1.0e-4, refMax * (t == 0 ? 0.0015 : 0.0008));
    const double hi = (conservativeForHeavySolid || largeMultiHoleFace)
        ? std::max(lo, refMax * (t == 0 ? 0.0200 : 0.0100))
        : std::max(lo, refMax * (t == 0 ? 0.0060 : 0.0030));
    double target = (minEdgeLen > 0.0)
        ? (minEdgeLen * (t == 0 ? 0.20 : 0.12))
        : (refMax * 0.0035);
    target = std::clamp(target, lo, hi);
    if (!hyp->GetChordalErrorEnabled() || hyp->GetChordalError() <= 0.0 || target < hyp->GetChordalError())
    {
        hyp->SetChordalErrorEnabled(true);
        hyp->SetChordalError(target);
        return true;
    }
    return false;
}

inline std::set<int> collectNonExcludedOneRingFaces(
    const TopoDS_Shape& solid,
    const std::set<int>& seedFaceIds,
    const SMESHDS_Mesh& ds,
    const TopTools_IndexedMapOfShape& excludedFaces)
{
    std::set<int> result;
    if (solid.IsNull() || seedFaceIds.empty())
        return result;

    TopTools_IndexedDataMapOfShapeListOfShape edgeToFaces;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, edgeToFaces);

    for (int fid : seedFaceIds)
    {
        if (fid <= 0)
            continue;
        const TopoDS_Shape f = ds.IndexToShape(fid);
        if (f.IsNull() || f.ShapeType() != TopAbs_FACE)
            continue;

        TopTools_IndexedMapOfShape fEdges;
        TopExp::MapShapes(f, TopAbs_EDGE, fEdges);
        for (int ei = 1; ei <= fEdges.Extent(); ++ei)
        {
            const int idx = edgeToFaces.FindIndex(fEdges(ei));
            if (idx <= 0)
                continue;
            const TopTools_ListOfShape& nbFaces = edgeToFaces.FindFromIndex(idx);
            for (TopTools_ListIteratorOfListOfShape it(nbFaces); it.More(); it.Next())
            {
                const TopoDS_Shape& nbF = it.Value();
                if (nbF.IsNull() || nbF.IsSame(f) || excludedFaces.Contains(nbF))
                    continue;
                const int nbFid = ds.ShapeToIndex(nbF);
                if (nbFid > 0)
                    result.insert(nbFid);
            }
        }
    }
    return result;
}

inline double computeMefistoFallbackEdgeLength(const TopoDS_Shape& face, double baseMax)
{
    double faceDiag = 0.0;
    if (!face.IsNull())
    {
        Bnd_Box box;
        BRepBndLib::Add(face, box, false);
        if (!box.IsVoid())
        {
            Standard_Real x0 = 0.0, y0 = 0.0, z0 = 0.0, x1 = 0.0, y1 = 0.0, z1 = 0.0;
            box.Get(x0, y0, z0, x1, y1, z1);
            const double dx = double(x1 - x0);
            const double dy = double(y1 - y0);
            const double dz = double(z1 - z0);
            const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (std::isfinite(d) && d > 0.0)
                faceDiag = d;
        }
    }

    double minEdgeLen = 0.0;
    if (!face.IsNull())
    {
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(face, TopAbs_EDGE, edges);
        for (int ei = 1; ei <= edges.Extent(); ++ei)
        {
            GProp_GProps gp;
            BRepGProp::LinearProperties(edges(ei), gp);
            const double len = std::abs(double(gp.Mass()));
            if (std::isfinite(len) && len > 1.0e-5)
                minEdgeLen = (minEdgeLen <= 0.0) ? len : std::min(minEdgeLen, len);
        }
    }

    const double refMax = (baseMax > 0.0) ? baseMax : (faceDiag > 0.0 ? faceDiag : 1.0);
    const double hi = std::max(1.0e-3, refMax * 0.35);
    const double lo = std::max(1.0e-4, refMax * 0.04);
    double target = (faceDiag > 0.0) ? (faceDiag / 8.0) : hi;
    if (minEdgeLen > 0.0)
        target = std::min(target, std::max(minEdgeLen * 0.5, lo));
    return std::clamp(target, lo, hi);
}

inline double computeMefistoFallbackEdgeLengthForEdge(const TopoDS_Shape& edge, double baseMax)
{
    double edgeLen = 0.0;
    if (!edge.IsNull() && edge.ShapeType() == TopAbs_EDGE)
    {
        GProp_GProps gp;
        BRepGProp::LinearProperties(edge, gp);
        const double len = std::abs(double(gp.Mass()));
        if (std::isfinite(len) && len > 0.0)
            edgeLen = len;
    }
    const double refMax = (baseMax > 0.0) ? baseMax : (edgeLen > 0.0 ? edgeLen : 1.0);
    bool isLine = false;
    if (!edge.IsNull() && edge.ShapeType() == TopAbs_EDGE)
    {
        try
        {
            isLine = (BRepAdaptor_Curve(TopoDS::Edge(edge)).GetType() == GeomAbs_Line);
        }
        catch (...)
        {
            isLine = false;
        }
    }
    if (isLine)
    {
        const double hi = std::max(1.0e-3, refMax * 0.50);
        const double lo = std::max(1.0e-4, refMax * 0.05);
        if (edgeLen > 0.0 && edgeLen <= lo)
            return std::max(1.0e-4, edgeLen);
        return std::clamp(edgeLen > 0.0 ? edgeLen * 0.5 : hi, lo, hi);
    }
    const double hi = std::max(1.0e-3, refMax * 0.35);
    const double lo = std::max(1.0e-4, refMax * 0.03);
    if (edgeLen > 0.0)
        return std::clamp(edgeLen / 8.0, std::min(std::max(1.0e-4, edgeLen * 0.25), lo), hi);
    return hi;
}

struct Surface2DRecoveryState
{
    std::map<int, SMESH_Hypothesis*> faceNetgenAlgos;
    std::map<int, NETGENPlugin_Hypothesis_2D*> faceNetgenHyps;
    std::map<int, int> faceNetgenAttempts;
    std::set<int> mefistoFaces;
    std::map<int, int> mefistoFailedAttempts;
    std::map<int, SMESH_Hypothesis*> mefistoEdgeHyps;
    std::set<int> mefistoNeedMinSegs;
    StdMeshers_MEFISTO_2D* mefistoAlgo = nullptr;
    StdMeshers_Regular_1D* mefistoReg1D = nullptr;
};

template <typename MakeHypFn, typename RequireHypFn>
inline void ensureMefisto1DOnCleanedEdgesShared(
    SMESH_Gen* gen,
    SMESH_Mesh& mesh,
    Surface2DRecoveryState& state,
    double defaultMaxSize,
    const SMESH_HypoFilter& anyAlgoFilter,
    const TopTools_IndexedMapOfShape* protectedEdges,
    MakeHypFn&& make,
    RequireHypFn&& requireHyp)
{
    if (state.mefistoFaces.empty())
        return;
    SMESHDS_Mesh* ds = mesh.GetMeshDS();
    if (!ds)
        return;

    for (int fid : state.mefistoFaces)
    {
        const TopoDS_Shape f = ds->IndexToShape(fid);
        if (f.IsNull() || f.ShapeType() != TopAbs_FACE)
            continue;
        TopTools_IndexedMapOfShape fEdges;
        TopExp::MapShapes(f, TopAbs_EDGE, fEdges);
        const int nonDegEdges = countNonDegeneratedFaceEdges(f);
        const bool forceMinSegs = (nonDegEdges <= 2) || (state.mefistoNeedMinSegs.count(fid) != 0);
        const int minSegsPerEdge = (nonDegEdges <= 1) ? 4 : 2;
        const double edgeLen = computeMefistoFallbackEdgeLength(f, defaultMaxSize);
        for (int ei = 1; ei <= fEdges.Extent(); ++ei)
        {
            const TopoDS_Shape& e = fEdges(ei);
            if (BRep_Tool::Degenerated(TopoDS::Edge(e)))
                continue;
            if (protectedEdges && protectedEdges->Contains(e))
                continue;
            auto* eSub = mesh.GetSubMesh(e);
            if (eSub && eSub->IsMeshComputed() &&
                eSub->GetSubMeshDS() && eSub->GetSubMeshDS()->NbElements() > 0)
                continue;
            const int eid = ds->ShapeToIndex(e);
            if (eid <= 0)
                continue;
            if (auto itPrev = state.mefistoEdgeHyps.find(eid); itPrev != state.mefistoEdgeHyps.end())
            {
                if (!forceMinSegs)
                    continue;
                if (auto* prevSeg = dynamic_cast<StdMeshers_NumberOfSegments*>(itPrev->second);
                    prevSeg && prevSeg->GetNumberOfSegments() >= minSegsPerEdge)
                    continue;
                if (itPrev->second)
                    (void)mesh.RemoveHypothesis(e, itPrev->second->GetID());
                auto* segHyp = make(new StdMeshers_NumberOfSegments(gen->GetANewId(), gen));
                segHyp->SetNumberOfSegments(minSegsPerEdge);
                requireHyp(mesh, e, *segHyp, "MEFISTO fallback NumberOfSegments on Edge");
                itPrev->second = segHyp;
                continue;
            }
            std::list<const SMESHDS_Hypothesis*> directEdgeHyps;
            mesh.GetHypotheses(e, anyAlgoFilter, directEdgeHyps, false);
            if (!directEdgeHyps.empty())
                continue;
            if (!state.mefistoReg1D)
                state.mefistoReg1D = make(new StdMeshers_Regular_1D(gen->GetANewId(), gen));
            requireHyp(mesh, e, *state.mefistoReg1D, "MEFISTO fallback Regular_1D on Edge");
            if (forceMinSegs)
            {
                auto* segHyp = make(new StdMeshers_NumberOfSegments(gen->GetANewId(), gen));
                segHyp->SetNumberOfSegments(minSegsPerEdge);
                requireHyp(mesh, e, *segHyp, "MEFISTO fallback NumberOfSegments on Edge");
                state.mefistoEdgeHyps[eid] = segHyp;
            }
            else
            {
                auto* locLen = make(new StdMeshers_LocalLength(gen->GetANewId(), gen));
                locLen->SetLength(edgeLen);
                requireHyp(mesh, e, *locLen, "MEFISTO fallback LocalLength on Edge");
                state.mefistoEdgeHyps[eid] = locLen;
            }
        }
    }
}

template <typename MakeHypFn, typename RequireHypFn>
inline bool switchFaceToMefisto2DShared(
    SMESH_Gen* gen,
    SMESH_Mesh& mesh,
    Surface2DRecoveryState& state,
    const TopoDS_Shape& face,
    int fid,
    const SMESH_HypoFilter& directNetgen2dFilter,
    MakeHypFn&& make,
    RequireHypFn&& requireHyp)
{
    if (face.IsNull() || fid <= 0 || state.mefistoFaces.count(fid))
        return false;
    if (auto itA = state.faceNetgenAlgos.find(fid); itA != state.faceNetgenAlgos.end())
    {
        if (itA->second)
            (void)mesh.RemoveHypothesis(face, itA->second->GetID());
        state.faceNetgenAlgos.erase(itA);
    }
    if (auto itH = state.faceNetgenHyps.find(fid); itH != state.faceNetgenHyps.end())
    {
        if (itH->second)
            (void)mesh.RemoveHypothesis(face, itH->second->GetID());
        state.faceNetgenHyps.erase(itH);
    }
    std::list<const SMESHDS_Hypothesis*> directHyps;
    mesh.GetHypotheses(face, directNetgen2dFilter, directHyps, false);
    for (const auto* h : directHyps)
    {
        if (dynamic_cast<const NETGENPlugin_NETGEN_2D*>(h) ||
            dynamic_cast<const NETGENPlugin_NETGEN_2D_ONLY*>(h) ||
            dynamic_cast<const NETGENPlugin_Hypothesis_2D*>(h))
        {
            (void)mesh.RemoveHypothesis(face, h->GetID());
        }
    }
    if (!state.mefistoAlgo)
        state.mefistoAlgo = make(new StdMeshers_MEFISTO_2D(gen->GetANewId(), gen));
    requireHyp(mesh, face, *state.mefistoAlgo, "Surgical face MEFISTO_2D fallback");
    state.mefistoFaces.insert(fid);
    return true;
}

template <typename ActiveHypFn, typename MakeHypFn, typename RequireHypFn>
inline bool ensureSurgicalFaceNetgen2DShared(
    SMESH_Gen* gen,
    SMESH_Mesh& mesh,
    Surface2DRecoveryState& state,
    const TopoDS_Shape& face,
    int fid,
    double fallbackMax,
    double defaultMaxSize,
    int recoveryTier,
    double maxScale,
    bool isOverlapFace,
    bool isHeavySolid,
    ActiveHypFn&& activeSurfHypFn,
    MakeHypFn&& make,
    RequireHypFn&& requireHyp,
    std::set<const NETGENPlugin_Hypothesis_2D*>* outModHyps = nullptr,
    std::set<int>* outModFaces = nullptr)
{
    if (face.IsNull() || fid <= 0 || state.mefistoFaces.count(fid))
        return false;
    if (outModFaces)
        outModFaces->insert(fid);
    const auto* inherited = activeSurfHypFn(face, false);
    const double inheritedMin = inherited ? inherited->GetMinSize() : 0.0;
    const double effFallbackMax = (fallbackMax > 0.0) ? fallbackMax : defaultMaxSize;
    NETGENPlugin_Hypothesis_2D* fHyp = nullptr;
    if (auto fhIt = state.faceNetgenHyps.find(fid); fhIt != state.faceNetgenHyps.end() && fhIt->second)
    {
        fHyp = fhIt->second;
    }
    else if (auto* exactExisting = const_cast<NETGENPlugin_Hypothesis_2D*>(activeSurfHypFn(face, true)))
    {
        fHyp = exactExisting;
        state.faceNetgenHyps[fid] = fHyp;
    }
    else
    {
        const double baseMax = (inherited && inherited->GetMaxSize() > 0.0)
            ? inherited->GetMaxSize() : effFallbackMax;
        auto* algo2d = make(new NETGENPlugin_NETGEN_2D(gen->GetANewId(), gen));
        fHyp = make(new NETGENPlugin_Hypothesis_2D(gen->GetANewId(), gen));
        fHyp->SetMaxSize(baseMax > 0.0 ? baseMax : defaultMaxSize);
        fHyp->SetMinSize(inheritedMin > 0.0 ? inheritedMin : 0.0);
        fHyp->SetQuadAllowed(false);
        requireHyp(mesh, face, *algo2d, "Surgical recovery 2D algo");
        requireHyp(mesh, face, *fHyp, "Surgical recovery 2D params");
        state.faceNetgenAlgos[fid] = algo2d;
        state.faceNetgenHyps[fid] = fHyp;
    }
    const double faceFloor = computeSurgicalFaceMinSizeFloor(
        face, effFallbackMax, inheritedMin, recoveryTier);
    bool changed = applyCurvatureProximityRecovery(
        fHyp, recoveryTier, maxScale, 0, /*isVolume=*/false, faceFloor);
    if (isOverlapFace)
        changed |= applyCurvedOverlapChordalError(
            fHyp, face, effFallbackMax, recoveryTier, isHeavySolid);
    if (outModHyps)
        outModHyps->insert(fHyp);
    return changed;
}

class SweepHypothesisLedger
{
public:
    struct ShapeHypRecord
    {
        TopoDS_Shape shape;
        std::vector<int> hypIds;
        std::set<int> owners;
    };

    void attach(SMESH_Mesh& mesh, const TopoDS_Shape& shape, int hypId,
                const std::vector<int>& sweepOwners)
    {
        if (shape.IsNull() || hypId < 0 || sweepOwners.empty())
            return;
        SMESHDS_Mesh* ds = mesh.GetMeshDS();
        const int shapeId = ds ? ds->ShapeToIndex(shape) : 0;
        if (shapeId <= 0)
            return;
        auto& rec = records_[shapeId];
        if (rec.shape.IsNull())
            rec.shape = shape;
        if (std::find(rec.hypIds.begin(), rec.hypIds.end(), hypId) == rec.hypIds.end())
            rec.hypIds.push_back(hypId);
        for (int owner : sweepOwners)
        {
            if (owner >= 0)
                rec.owners.insert(owner);
        }
    }

    void addOwner(SMESH_Mesh& mesh, const TopoDS_Shape& shape, int sweepOwner)
    {
        if (shape.IsNull() || sweepOwner < 0)
            return;
        SMESHDS_Mesh* ds = mesh.GetMeshDS();
        const int shapeId = ds ? ds->ShapeToIndex(shape) : 0;
        if (shapeId <= 0)
            return;
        auto it = records_.find(shapeId);
        if (it != records_.end())
            it->second.owners.insert(sweepOwner);
    }

    void detachHyp(SMESH_Mesh& mesh, const TopoDS_Shape& shape, int hypId)
    {
        if (shape.IsNull() || hypId < 0)
            return;
        (void)mesh.RemoveHypothesis(shape, hypId);
        SMESHDS_Mesh* ds = mesh.GetMeshDS();
        const int shapeId = ds ? ds->ShapeToIndex(shape) : 0;
        if (shapeId <= 0)
            return;
        auto it = records_.find(shapeId);
        if (it != records_.end())
        {
            auto& ids = it->second.hypIds;
            ids.erase(std::remove(ids.begin(), ids.end(), hypId), ids.end());
            if (ids.empty())
                records_.erase(it);
        }
    }

    std::vector<TopoDS_Shape> releaseOwner(SMESH_Mesh& mesh, int sweepIdx)
    {
        std::vector<TopoDS_Shape> releasedShapes;
        for (auto it = records_.begin(); it != records_.end();)
        {
            it->second.owners.erase(sweepIdx);
            if (it->second.owners.empty())
            {
                for (int hypId : it->second.hypIds)
                {
                    if (!it->second.shape.IsNull())
                        (void)mesh.RemoveHypothesis(it->second.shape, hypId);
                }
                if (!it->second.shape.IsNull())
                    releasedShapes.push_back(it->second.shape);
                it = records_.erase(it);
            }
            else
            {
                ++it;
            }
        }
        return releasedShapes;
    }

private:
    std::map<int, ShapeHypRecord> records_;
};

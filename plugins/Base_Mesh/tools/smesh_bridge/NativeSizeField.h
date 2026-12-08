#pragma once

#include "../core/MeshSizeField.h"

// Internal module included by SMESHBridge.cpp inside its anonymous namespace.
// Encapsulates NETGEN native .msz background mesh size field generation and temp file guard.

struct TempSizeFieldGuard
{
    std::vector<std::filesystem::path> paths;

    void release(const std::filesystem::path& target)
    {
        if (target.empty()) return;
        paths.erase(std::remove(paths.begin(), paths.end(), target), paths.end());
    }

    ~TempSizeFieldGuard()
    {
        std::error_code ec;
        for (const auto& p : paths)
            std::filesystem::remove(p, ec);
    }
};

static std::string writeNetgenSizeFieldFile(
    int solidOriginal,
    const TopoDS_Shape& solid,
    double solidSize,
    double solidMinSize,
    int solidFineness,
    const std::map<int, double>& faceNeighborSize,
    const TopTools_IndexedMapOfShape& allFaces,
    const SMESHDS_Mesh* ds,
    TempSizeFieldGuard& cleaner,
    std::size_t& outLineCount,
    double& outMinH,
    double& outMaxH)
{
    outLineCount = 0;
    outMinH = 0.0;
    outMaxH = 0.0;
    if (std::getenv("CAE_SMESH_DISABLE_SIZEFIELD") != nullptr)
        return {};
    if (solid.IsNull() || !(solidSize > 0.0) || !ds)
        return {};

    const bool isVeryCoarse = (solidFineness == NETGENPlugin_Hypothesis::VeryCoarse);
    const double effMinFloor = std::max({solidMinSize, solidSize * 0.18, 1.0e-4});
    const double upperCap = solidSize * 0.85;
    const double triggerLimit = solidSize * (isVeryCoarse ? 0.60 : 0.72);
    if (effMinFloor >= upperCap)
        return {};

    struct MszLine { double x1, y1, z1, x2, y2, z2, h; };
    std::vector<MszLine> candidates;
    std::set<int> addedEdgeIds;

    auto appendSegment = [&](const gp_Pnt& a, const gp_Pnt& b, double h) {
        if (a.SquareDistance(b) < 1.0e-12) return;
        candidates.push_back({a.X(), a.Y(), a.Z(), b.X(), b.Y(), b.Z(), h});
    };

    // Approximate linear edges by 1 segment, open curved edges by 2 chords, and
    // closed loops (e.g. full circular hole edges) by 4 chords so p0 == p1 is never skipped.
    auto appendCurveSegments = [&](const TopoDS_Edge& edge, double hTarget, std::size_t softCap) -> bool {
        if (candidates.size() >= softCap) return false;
        try
        {
            BRepAdaptor_Curve curve(edge);
            const double u0 = curve.FirstParameter();
            const double u1 = curve.LastParameter();
            if (!std::isfinite(u0) || !std::isfinite(u1) || std::abs(u1 - u0) <= 1.0e-12)
                return false;
            const gp_Pnt p0 = curve.Value(u0);
            const gp_Pnt p1 = curve.Value(u1);
            if (curve.GetType() == GeomAbs_Line)
            {
                appendSegment(p0, p1, hTarget);
                return true;
            }
            const bool closed = (p0.SquareDistance(p1) < 1.0e-12) ||
                ((curve.GetType() == GeomAbs_Circle || curve.GetType() == GeomAbs_Ellipse) &&
                 std::abs(u1 - u0) > 5.0);
            const int subs = closed ? 4 : 2;
            gp_Pnt prev = p0;
            for (int k = 1; k <= subs && candidates.size() < softCap; ++k)
            {
                const double uk = u0 + (u1 - u0) * (double(k) / double(subs));
                const gp_Pnt cur = (k == subs) ? p1 : curve.Value(uk);
                appendSegment(prev, cur, hTarget);
                prev = cur;
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    };

    TopTools_IndexedMapOfShape solidFaces;
    TopExp::MapShapes(solid, TopAbs_FACE, solidFaces);
    for (int fi = 1; fi <= solidFaces.Extent() && candidates.size() < 288; ++fi)
    {
        const TopoDS_Shape& f = solidFaces(fi);
        const int fid = allFaces.FindIndex(f);
        if (fid <= 0) continue;
        const auto nbIt = faceNeighborSize.find(fid);
        if (nbIt == faceNeighborSize.end() || !(nbIt->second > 0.0) || nbIt->second >= triggerLimit)
            continue;
        const double hTarget = std::clamp(std::max(nbIt->second, effMinFloor), effMinFloor, upperCap);
        TopTools_IndexedMapOfShape faceEdges;
        TopExp::MapShapes(f, TopAbs_EDGE, faceEdges);
        for (int ei = 1; ei <= faceEdges.Extent() && candidates.size() < 288; ++ei)
        {
            const TopoDS_Edge edge = TopoDS::Edge(faceEdges(ei));
            if (BRep_Tool::Degenerated(edge)) continue;
            const int edgeId = ds->ShapeToIndex(edge);
            if (edgeId > 0 && !addedEdgeIds.insert(edgeId).second) continue;
            (void)appendCurveSegments(edge, hTarget, 288);
        }
    }

    // Add short geometric feature edges only when multi-scale interface grading was triggered
    // or the solid already permits smaller features than solidSize * 0.45 (skipped on VeryCoarse).
    if (!isVeryCoarse && (!candidates.empty() || solidMinSize <= solidSize * 0.45))
    {
        TopTools_IndexedMapOfShape solidEdges;
        TopExp::MapShapes(solid, TopAbs_EDGE, solidEdges);
        std::size_t featureCount = 0;
        for (int ei = 1; ei <= solidEdges.Extent() && featureCount < 96 && candidates.size() < 512; ++ei)
        {
            const TopoDS_Edge edge = TopoDS::Edge(solidEdges(ei));
            if (BRep_Tool::Degenerated(edge)) continue;
            const int edgeId = ds->ShapeToIndex(edge);
            if (edgeId > 0 && addedEdgeIds.count(edgeId)) continue;
            GProp_GProps props;
            BRepGProp::LinearProperties(edge, props);
            const double len = std::abs(props.Mass());
            if (!(len >= effMinFloor && len < solidSize * 0.45)) continue;
            if (edgeId > 0) addedEdgeIds.insert(edgeId);
            const double hTarget = std::clamp(len, effMinFloor, upperCap);
            if (appendCurveSegments(edge, hTarget, 512))
                ++featureCount;
        }
    }

    if (candidates.empty())
        return {};

    // Smooth candidate target sizes along 3D Euclidean Lipschitz gradient before export.
    if (candidates.size() >= 2)
    {
        std::vector<MeshSizeField::Sample> midSamples;
        midSamples.reserve(candidates.size());
        for (const auto& seg : candidates)
        {
            midSamples.push_back({gp_Pnt(0.5 * (seg.x1 + seg.x2), 0.5 * (seg.y1 + seg.y2), 0.5 * (seg.z1 + seg.z2)), seg.h});
        }
        const double growth = isVeryCoarse ? 0.50 : 0.35;
        MeshSizeField::smoothSamples(midSamples, growth, effMinFloor, upperCap);
        for (auto& seg : candidates)
        {
            const gp_Pnt mid(0.5 * (seg.x1 + seg.x2), 0.5 * (seg.y1 + seg.y2), 0.5 * (seg.z1 + seg.z2));
            double smoothed = seg.h;
            for (const auto& s : midSamples)
            {
                if (s.h >= smoothed) break;
                const double d2 = mid.SquareDistance(s.pt);
                const double slack = (smoothed - s.h) / growth;
                if (d2 < slack * slack)
                    smoothed = std::min(smoothed, s.h + growth * std::sqrt(d2));
            }
            seg.h = std::clamp(smoothed, effMinFloor, upperCap);
        }
    }

    // Prioritize smallest target sizes (critical fine features/interfaces) before capping line count.
    std::vector<MszLine> chosen;
    constexpr std::size_t kMaxLines = 384;
    if (candidates.size() <= kMaxLines)
    {
        chosen = std::move(candidates);
    }
    else
    {
        std::stable_sort(candidates.begin(), candidates.end(), [](const MszLine& a, const MszLine& b) {
            return a.h < b.h;
        });
        chosen.assign(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(kMaxLines));
    }

    static std::atomic<std::uint64_t> g_mszSeq{1};
    const std::uint64_t seq = g_mszSeq.fetch_add(1, std::memory_order_relaxed);
    std::filesystem::path mszPath = std::filesystem::temp_directory_path() /
        ("cae_ng_msz_" + std::to_string(seq) + "_s" + std::to_string(solidOriginal) + ".msz");
    std::ofstream out(mszPath, std::ios::trunc);
    if (!out)
        return {};

    out << "0\n" << chosen.size() << '\n' << std::fixed << std::setprecision(8);
    double minH = std::numeric_limits<double>::max();
    double maxH = 0.0;
    for (const auto& seg : chosen)
    {
        out << seg.x1 << ' ' << seg.y1 << ' ' << seg.z1 << ' '
            << seg.x2 << ' ' << seg.y2 << ' ' << seg.z2 << ' '
            << seg.h << '\n';
        minH = std::min(minH, seg.h);
        maxH = std::max(maxH, seg.h);
    }
    out.flush();
    if (!out.good())
        return {};
    out.close();

    cleaner.paths.push_back(mszPath);
    outLineCount = chosen.size();
    outMinH = minH;
    outMaxH = maxH;
    return mszPath.string();
}

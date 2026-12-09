#pragma once

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_CurveType.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Circ.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

struct MeshSizeFieldConfig
{
    double globalMaxSize = 0.0;
    double globalMinSize = 0.0;
    int fineness = 2; // 0=VeryCoarse .. 4=VeryFine
    double growthRate = 0.3;
};

// Unified 3D continuous Lipschitz size field h(x) over the assembly CAD.
// Produces smooth, COMSOL-aligned element grading across shared boundaries,
// curved holes, and local controls without relying on NETGEN internal guessing.
class MeshSizeField
{
public:
    struct Sample
    {
        gp_Pnt pt;
        double h = 0.0;
    };

    static double defaultMinRatio(int fineness) noexcept
    {
        constexpr double kComsolMinRatio[5] = {0.12, 0.08, 0.05, 0.025, 0.012};
        return kComsolMinRatio[std::clamp(fineness, 0, 4)];
    }

    static double defaultSegsPer2Pi(int fineness) noexcept
    {
        constexpr double kSegsPer2Pi[5] = {6.7, 8.5, 12.0, 16.0, 22.0};
        return kSegsPer2Pi[std::clamp(fineness, 0, 4)];
    }

    // Apply exact Euclidean Lipschitz smoothing |h_i - h_j| <= growthRate * ||p_i - p_j||
    // over a bounded set of samples (mutates samples in place).
    static void smoothSamples(std::vector<Sample>& samples, double growthRate, double minH, double maxH)
    {
        if (samples.size() < 2)
            return;
        const double g = std::clamp(growthRate, 0.12, 0.85);
        for (auto& s : samples)
            s.h = std::clamp(s.h, minH, maxH);

        // Sort ascending by initial target size so propagation along shortest sources
        // converges in a single triangle-inequality pass.
        std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) {
            return a.h < b.h;
        });

        const std::size_t n = samples.size();
        for (std::size_t i = 0; i < n; ++i) {
            const double hi = samples[i].h;
            if (hi >= maxH)
                break;
            const gp_Pnt& pi = samples[i].pt;
            for (std::size_t j = i + 1; j < n; ++j) {
                const double curJ = samples[j].h;
                if (curJ <= hi)
                    continue;
                const double slack = (curJ - hi) / g;
                const double d2 = pi.SquareDistance(samples[j].pt);
                if (d2 < slack * slack)
                    samples[j].h = hi + g * std::sqrt(d2);
            }
        }
        std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) {
            return a.h < b.h;
        });
    }

    bool build(const TopoDS_Shape& shape,
               const MeshSizeFieldConfig& cfg,
               const std::map<int, double>& volumeTargets = {},
               const std::map<int, double>& faceTargets = {},
               const std::map<int, double>& edgeTargets = {})
    {
        m_valid = false;
        m_sources.clear();
        if (shape.IsNull() || !std::isfinite(cfg.globalMaxSize) || cfg.globalMaxSize <= 0.0)
            return false;

        Bnd_Box box;
        BRepBndLib::Add(shape, box, false);
        if (box.IsVoid())
            return false;
        Standard_Real x0 = 0.0, y0 = 0.0, z0 = 0.0, x1 = 0.0, y1 = 0.0, z1 = 0.0;
        box.Get(x0, y0, z0, x1, y1, z1);
        const double dx = std::max(0.0, double(x1 - x0));
        const double dy = std::max(0.0, double(y1 - y0));
        const double dz = std::max(0.0, double(z1 - z0));
        m_span = std::sqrt(dx * dx + dy * dy + dz * dz);
        m_origin = gp_Pnt(x0, y0, z0);

        const int tf = std::clamp(cfg.fineness, 0, 4);
        m_maxSize = cfg.globalMaxSize;
        const double rawMin = (std::isfinite(cfg.globalMinSize) && cfg.globalMinSize > 0.0)
            ? std::min(cfg.globalMinSize, m_maxSize)
            : (m_maxSize * defaultMinRatio(tf));
        m_minSize = std::clamp(rawMin, m_maxSize * 1.0e-5, m_maxSize);
        m_growth = std::clamp(std::isfinite(cfg.growthRate) && cfg.growthRate > 0.0 ? cfg.growthRate : 0.3, 0.12, 0.85);

        const double cellStep = std::max({m_span / 28.0, m_minSize * 0.5, 1.0e-6});
        std::unordered_map<std::uint64_t, std::size_t> bucketToIdx;
        std::vector<Sample> rawSamples;
        constexpr std::size_t kMaxSources = 2400;

        auto packKey = [&](const gp_Pnt& p) -> std::uint64_t {
            const auto ix = static_cast<std::int64_t>(std::llround((p.X() - m_origin.X()) / cellStep)) & 0xFFFFFLL;
            const auto iy = static_cast<std::int64_t>(std::llround((p.Y() - m_origin.Y()) / cellStep)) & 0xFFFFFLL;
            const auto iz = static_cast<std::int64_t>(std::llround((p.Z() - m_origin.Z()) / cellStep)) & 0xFFFFFLL;
            return (static_cast<std::uint64_t>(ix) << 40) |
                   (static_cast<std::uint64_t>(iy) << 20) |
                   static_cast<std::uint64_t>(iz);
        };

        auto addSample = [&](const gp_Pnt& p, double hVal, bool forceIfSmall) {
            if (!std::isfinite(hVal) || hVal <= 0.0)
                return;
            const double clamped = std::clamp(hVal, m_minSize, m_maxSize);
            if (clamped >= m_maxSize * 0.9995)
                return;
            const std::uint64_t key = packKey(p);
            const auto it = bucketToIdx.find(key);
            if (it != bucketToIdx.end()) {
                if (clamped < rawSamples[it->second].h) {
                    rawSamples[it->second].h = clamped;
                    rawSamples[it->second].pt = p;
                }
                return;
            }
            if (rawSamples.size() >= kMaxSources && !forceIfSmall)
                return;
            bucketToIdx.emplace(key, rawSamples.size());
            rawSamples.push_back({p, clamped});
        };

        TopTools_IndexedMapOfShape solids, faces, edges;
        TopExp::MapShapes(shape, TopAbs_SOLID, solids);
        TopExp::MapShapes(shape, TopAbs_FACE, faces);
        TopExp::MapShapes(shape, TopAbs_EDGE, edges);

        auto sampleEdge = [&](const TopoDS_Edge& edge, double hVal, int count, bool force) {
            try {
                if (BRep_Tool::Degenerated(edge))
                    return;
                BRepAdaptor_Curve curve(edge);
                const double u0 = curve.FirstParameter();
                const double u1 = curve.LastParameter();
                if (!std::isfinite(u0) || !std::isfinite(u1) || std::abs(u1 - u0) <= 1.0e-12)
                    return;
                const int steps = std::max(2, count);
                for (int k = 0; k < steps; ++k) {
                    const double u = u0 + (u1 - u0) * (double(k) / double(steps - 1));
                    addSample(curve.Value(u), hVal, force);
                }
            } catch (...) {
            }
        };

        // 1. Explicit edge controls
        for (const auto& kv : edgeTargets) {
            if (kv.first >= 1 && kv.first <= edges.Extent() && kv.second > 0.0)
                sampleEdge(TopoDS::Edge(edges(kv.first)), kv.second, 3, true);
        }

        // 2. Explicit face controls
        for (const auto& kv : faceTargets) {
            if (kv.first < 1 || kv.first > faces.Extent() || !(kv.second > 0.0))
                continue;
            const TopoDS_Face face = TopoDS::Face(faces(kv.first));
            try {
                BRepAdaptor_Surface surf(face, false);
                const double uMid = 0.5 * (surf.FirstUParameter() + surf.LastUParameter());
                const double vMid = 0.5 * (surf.FirstVParameter() + surf.LastVParameter());
                if (std::isfinite(uMid) && std::isfinite(vMid))
                    addSample(surf.Value(uMid, vMid), kv.second, true);
            } catch (...) {
            }
            TopTools_IndexedMapOfShape fe;
            TopExp::MapShapes(face, TopAbs_EDGE, fe);
            const int step = std::max(1, fe.Extent() / 6);
            for (int i = 1; i <= fe.Extent(); i += step)
                sampleEdge(TopoDS::Edge(fe(i)), kv.second, 2, true);
        }

        // 3. Explicit volume controls
        for (const auto& kv : volumeTargets) {
            if (kv.first < 1 || kv.first > solids.Extent() || !(kv.second > 0.0) || kv.second >= m_maxSize * 0.999)
                continue;
            TopTools_IndexedMapOfShape sf;
            TopExp::MapShapes(solids(kv.first), TopAbs_FACE, sf);
            const int maxVolSamples = (sf.Extent() > 48) ? 96 : 12;
            const int step = std::max(1, sf.Extent() / maxVolSamples);
            for (int fi = 1; fi <= sf.Extent(); fi += step) {
                try {
                    BRepAdaptor_Surface surf(TopoDS::Face(sf(fi)), false);
                    const double uMid = 0.5 * (surf.FirstUParameter() + surf.LastUParameter());
                    const double vMid = 0.5 * (surf.FirstVParameter() + surf.LastVParameter());
                    if (std::isfinite(uMid) && std::isfinite(vMid))
                        addSample(surf.Value(uMid, vMid), kv.second, false);
                } catch (...) {
                }
            }
        }

        // 4. Genuine closed circular curvature refinement (bounded sample count)
        const double segs2Pi = defaultSegsPer2Pi(tf);
        const int circLimit = std::min(edges.Extent(), 3000);
        for (int i = 0; i < circLimit && rawSamples.size() < kMaxSources; ++i) {
            const int idx = (circLimit == edges.Extent())
                ? (i + 1)
                : (1 + static_cast<int>((static_cast<long long>(i) * edges.Extent()) / circLimit));
            const TopoDS_Edge edge = TopoDS::Edge(edges(idx));
            if (BRep_Tool::Degenerated(edge))
                continue;
            try {
                BRepAdaptor_Curve curve(edge);
                if (curve.GetType() != GeomAbs_Circle)
                    continue;
                const bool closed = TopExp::FirstVertex(edge).IsSame(TopExp::LastVertex(edge)) ||
                    std::abs(curve.LastParameter() - curve.FirstParameter()) > 5.0;
                if (!closed)
                    continue;
                const double r = curve.Circle().Radius();
                if (!std::isfinite(r) || r <= m_minSize * 0.25)
                    continue;
                const double hCurv = std::clamp(
                    (2.0 * 3.14159265358979323846 * r) / segs2Pi,
                    m_minSize,
                    std::min(m_maxSize, 0.85 * r));
                if (hCurv < m_maxSize * 0.98)
                    sampleEdge(edge, hCurv, 4, false);
            } catch (...) {
            }
        }

        smoothSamples(rawSamples, m_growth, m_minSize, m_maxSize);
        m_sources = std::move(rawSamples);
        m_valid = true;
        return true;
    }

    bool valid() const noexcept { return m_valid; }
    double globalMaxSize() const noexcept { return m_maxSize; }
    double globalMinSize() const noexcept { return m_minSize; }
    double growthRate() const noexcept { return m_growth; }
    std::size_t sourceCount() const noexcept { return m_sources.size(); }

    double evaluate(const gp_Pnt& p) const noexcept
    {
        if (!m_valid)
            return 0.0;
        double best = m_maxSize;
        for (const auto& s : m_sources) {
            if (s.h >= best)
                break;
            const double slack = (best - s.h) / m_growth;
            const double d2 = p.SquareDistance(s.pt);
            if (d2 < slack * slack)
                best = std::min(best, s.h + m_growth * std::sqrt(d2));
        }
        return std::clamp(best, m_minSize, m_maxSize);
    }

    double edgeMeanSize(const TopoDS_Edge& edge) const
    {
        if (!m_valid)
            return 0.0;
        try {
            if (BRep_Tool::Degenerated(edge))
                return m_maxSize;
            BRepAdaptor_Curve curve(edge);
            const double u0 = curve.FirstParameter();
            const double u1 = curve.LastParameter();
            if (!std::isfinite(u0) || !std::isfinite(u1) || std::abs(u1 - u0) <= 1.0e-12)
                return m_maxSize;
            constexpr double kT[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
            constexpr double kW[5] = {0.125, 0.25, 0.25, 0.25, 0.125};
            double acc = 0.0;
            for (int i = 0; i < 5; ++i) {
                const gp_Pnt pt = curve.Value(u0 + (u1 - u0) * kT[i]);
                acc += kW[i] * evaluate(pt);
            }
            return std::clamp(acc, m_minSize, m_maxSize);
        } catch (...) {
            return m_maxSize;
        }
    }

    int edgeTargetDivisions(const TopoDS_Edge& edge, int maxDivs = 200) const
    {
        if (!m_valid)
            return 1;
        try {
            GProp_GProps props;
            BRepGProp::LinearProperties(edge, props);
            const double len = std::abs(props.Mass());
            if (!std::isfinite(len) || len <= 1.0e-12)
                return 1;
            BRepAdaptor_Curve curve(edge);
            const double u0 = curve.FirstParameter();
            const double u1 = curve.LastParameter();
            if (!std::isfinite(u0) || !std::isfinite(u1) || std::abs(u1 - u0) <= 1.0e-12)
                return std::clamp(int(std::ceil(len / m_maxSize)), 1, std::max(1, maxDivs));
            constexpr double kT[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
            constexpr double kW[5] = {0.125, 0.25, 0.25, 0.25, 0.125};
            double invIntegral = 0.0;
            for (int i = 0; i < 5; ++i) {
                const double h = std::max(m_minSize, evaluate(curve.Value(u0 + (u1 - u0) * kT[i])));
                invIntegral += kW[i] / h;
            }
            const double est = len * invIntegral;
            if (!std::isfinite(est) || est <= 0.0)
                return 1;
            return std::clamp(int(std::ceil(est)), 1, std::max(1, maxDivs));
        } catch (...) {
            return 1;
        }
    }

    double solidMinTarget(const TopoDS_Shape& solid) const
    {
        if (!m_valid || solid.IsNull())
            return m_maxSize;
        double best = m_maxSize;
        TopTools_IndexedMapOfShape vertices, edges;
        TopExp::MapShapes(solid, TopAbs_VERTEX, vertices);
        TopExp::MapShapes(solid, TopAbs_EDGE, edges);
        const int vStep = std::max(1, vertices.Extent() / 48);
        for (int i = 1; i <= vertices.Extent(); i += vStep) {
            best = std::min(best, evaluate(BRep_Tool::Pnt(TopoDS::Vertex(vertices(i)))));
        }
        const int eStep = std::max(1, edges.Extent() / 48);
        for (int i = 1; i <= edges.Extent(); i += eStep) {
            try {
                BRepAdaptor_Curve curve(TopoDS::Edge(edges(i)));
                const double uMid = 0.5 * (curve.FirstParameter() + curve.LastParameter());
                if (std::isfinite(uMid))
                    best = std::min(best, evaluate(curve.Value(uMid)));
            } catch (...) {
            }
        }
        return std::clamp(best, m_minSize, m_maxSize);
    }

private:
    bool m_valid = false;
    double m_maxSize = 0.0;
    double m_minSize = 0.0;
    double m_growth = 0.3;
    double m_span = 0.0;
    gp_Pnt m_origin;
    std::vector<Sample> m_sources;
};

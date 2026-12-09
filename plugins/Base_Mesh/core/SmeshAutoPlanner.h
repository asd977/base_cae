#pragma once

#include "../SmeshMeshGenerator.h"
#include "../tools/SMESHBridgeApi.h"
#include "MeshSizeField.h"
#include "SmeshIntervalSolver.h"
#include "SmeshSweepMipSolver.h"
#include <SmeshSweepAnalysis.h>

#include <BRepAdaptor_Curve.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <QCryptographicHash>
#include <TopExp.hxx>
#include <TopoDS.hxx>
#include <gp_Vec.hxx>
#include <QCryptographicHash>
#include <TopoDS.hxx>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QMap>
#include <QSet>
#include <Standard_Failure.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace SmeshAutoPlanner
{
struct Input
{
    TopoDS_Shape shape;
    QString snapshotPath;
    QHash<int, int> regionIds;
    QSet<int> manualVolumes;
    QHash<int, int> requiredMethods; // final solid index -> SmeshMeshOptions::AlgorithmMode
    QSet<int> controlledFaces;
    QHash<int, double> volumeSizeTargets;
    QHash<int, double> faceSizeTargets;
    QMap<int, QPair<int, double>> edgeSegments;
    QSet<int> excludedMappedSolids;
    QSet<int> excludedSweepSolids;
    QHash<int, QString> autoDecomposedTags;
    QHash<int, double> solidSurfaceSizeCap; // solid index -> max interface edge size cap for ultra-complex thin solids
    bool interiorOnlyTet = false;
    const MeshSizeField* sizeField = nullptr;
};

struct Choice
{
    CaeSMESHSweepRequest sweep{};
    QVector3D direction;
};

inline QVector3D directionBetween(const TopoDS_Shape& source, const TopoDS_Shape& target)
{
    GProp_GProps a, b;
    BRepGProp::SurfaceProperties(source, a);
    BRepGProp::SurfaceProperties(target, b);
    const gp_Vec v(a.CentreOfMass(), b.CentreOfMass());
    return QVector3D(float(v.X()), float(v.Y()), float(v.Z())).normalized();
}

inline QVector<int> layerEdges(const TopoDS_Shape& solid, const TopoDS_Shape& source,
                                const TopoDS_Shape& target, const TopTools_IndexedMapOfShape& globalEdges)
{
    TopTools_IndexedMapOfShape all, caps;
    TopExp::MapShapes(solid, TopAbs_EDGE, all);
    TopExp::MapShapes(source, TopAbs_EDGE, caps);
    TopExp::MapShapes(target, TopAbs_EDGE, caps);
    QVector<int> edges;
    for (int i = 1; i <= all.Extent(); ++i)
        if (!caps.Contains(all(i))) edges.push_back(globalEdges.FindIndex(all(i)));
    return edges;
}

// The generator serializes calls to the planner. Cache only geometric
// candidates, since the settings and interface choices can change each job.
inline QByteArray geometryCacheKey(const QString& snapshotPath)
{
    QFile snapshot(snapshotPath);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return snapshot.open(QIODevice::ReadOnly) && hash.addData(&snapshot)
        ? hash.result() : QByteArray();
}

inline QVariantMap analyze(int id, const TopoDS_Shape& solid,
                           const QByteArray& key, SmeshAutoPlan& plan,
                           const std::function<bool()>& stop)
{
    static QByteArray geometryKey;
    static QHash<int, QVariantMap> analyses;
    if (geometryKey != key) {
        geometryKey = key;
        analyses.clear();
    }
    if (!key.isEmpty()) {
        const auto cached = analyses.constFind(id);
        if (cached != analyses.cend()) {
            ++plan.reusedAnalyses;
            return cached.value();
        }
    }
    QVariantMap result;
    try {
        result = SmeshSweepAnalysis::analyze(solid, stop);
    } catch (const Standard_Failure&) {
        result.insert(QStringLiteral("message"), QStringLiteral("该实体的端面无法稳定匹配。"));
    }
    if (!key.isEmpty() && !result.value(QStringLiteral("cancelled")).toBool())
        analyses.insert(id, result);
    return result;
}

inline SmeshSweepAnalysis::MappedHexAnalysis analyzeMappedHexCached(
    int id, const TopoDS_Shape& solid, double tol,
    const QByteArray& key, SmeshAutoPlan& plan,
    const std::function<bool()>& stop)
{
    static QByteArray geometryKey;
    static QHash<int, SmeshSweepAnalysis::MappedHexAnalysis> analyses;
    if (geometryKey != key) {
        geometryKey = key;
        analyses.clear();
    }
    if (!key.isEmpty()) {
        const auto cached = analyses.constFind(id);
        if (cached != analyses.cend()) {
            ++plan.reusedAnalyses;
            return cached.value();
        }
    }
    SmeshSweepAnalysis::MappedHexAnalysis result;
    try {
        result = SmeshSweepAnalysis::analyzeMappedHex(solid, tol, stop);
    } catch (const Standard_Failure&) {
        result.valid = false;
    }
    if (!key.isEmpty() && !(stop && stop()))
        analyses.insert(id, result);
    return result;
}

namespace detail
{
struct UnionFind
{
    mutable std::vector<int> parent;
    explicit UnionFind(int n = 0) : parent(std::size_t(n + 1)) {
        std::iota(parent.begin(), parent.end(), 0);
    }
    int find(int x) const {
        while (parent[std::size_t(x)] != x) {
            parent[std::size_t(x)] = parent[std::size_t(parent[std::size_t(x)])];
            x = parent[std::size_t(x)];
        }
        return x;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::size_t(b)] = a;
    }
};

struct GlobalEdgeChain
{
    std::vector<int> globalEdges;
    double totalLength = 0.0;
};

struct MappedCandidate
{
    int solidId = 0;
    bool composite = false;
    double desiredSize = 1.0;
    std::vector<GlobalEdgeChain> axisChains[3];
    double axisMaxLen[3] = {0.0, 0.0, 0.0};
};

struct SweepOption
{
    int sourceFace = 0;
    int targetFace = 0;
    double distance = 0.0;
    double baseScore = 0.0;
    double plannedSourceSize = 1.0;
    int plannedLayers = 1;
    bool generalSweep = false;
    bool rotationalSweep = false;
    bool curvedPathSweep = false;
    double rotationAngleDeg = 0.0;
    bool planarSource = true;
    QVector3D direction;
    QVector<int> verticalEdges;
    QMap<int, int> verticalEdgeDivs;
    bool hasSplitVertical = false;
    int hardFixedLayers = 0; // Non-zero only when total layers are hard-locked (user/MappedHex/ManualSweep)
    int minChainLayers = 1;  // Minimum feasible layers from split vertical chain structure
    QMap<int, int> hardEdgeDivs; // Only true hard-fixed per-edge divisions
};

struct VerticalChainInfo
{
    QVector<QVector<int>> chains;
    QVector<QVector<double>> chainLengths;
    QVector<int> allVerticalEdges;
    bool hasSplitChain = false;
    bool clean = true;
};

inline VerticalChainInfo extractVerticalChains(const TopoDS_Shape& solid, const TopoDS_Shape& source,
                                               const TopoDS_Shape& target,
                                               const TopTools_IndexedMapOfShape& globalEdges)
{
    VerticalChainInfo info;
    TopTools_IndexedMapOfShape sourceVerts, targetVerts, caps, allEdges, solidVerts;
    TopExp::MapShapes(source, TopAbs_VERTEX, sourceVerts);
    TopExp::MapShapes(target, TopAbs_VERTEX, targetVerts);
    TopExp::MapShapes(source, TopAbs_EDGE, caps);
    TopExp::MapShapes(target, TopAbs_EDGE, caps);
    TopExp::MapShapes(solid, TopAbs_EDGE, allEdges);

    for (int i = 1; i <= sourceVerts.Extent(); ++i) {
        if (targetVerts.Contains(sourceVerts(i))) {
            info.clean = false;
            return info;
        }
    }

    struct NonCapEdge
    {
        int globalEdgeId = 0;
        int va = 0;
        int vb = 0;
        double len = 0.0;
        gp_Vec dirAtA;
        gp_Vec dirAtB;
        bool validTangent = false;
    };
    QVector<NonCapEdge> nonCapEdges;
    QHash<int, QVector<int>> vertToEdges;

    auto edgeTangents = [](const TopoDS_Edge& edge, gp_Vec& dirAtFirst, gp_Vec& dirAtLast) -> bool {
        try {
            BRepAdaptor_Curve curve(edge);
            const double u0 = curve.FirstParameter();
            const double u1 = curve.LastParameter();
            gp_Pnt p;
            gp_Vec d1a, d1b;
            curve.D1(u0, p, d1a);
            curve.D1(u1, p, d1b);
            if (d1a.Magnitude() < 1.0e-12 || d1b.Magnitude() < 1.0e-12)
                return false;
            if (edge.Orientation() == TopAbs_REVERSED) {
                dirAtFirst = -d1b.Normalized();
                dirAtLast = -d1a.Normalized();
            } else {
                dirAtFirst = d1a.Normalized();
                dirAtLast = d1b.Normalized();
            }
            return true;
        } catch (...) {
            return false;
        }
    };

    for (int i = 1; i <= allEdges.Extent(); ++i) {
        if (caps.Contains(allEdges(i))) continue;
        const TopoDS_Edge edge = TopoDS::Edge(allEdges(i));
        if (BRep_Tool::Degenerated(edge)) continue;
        const int gEdge = globalEdges.FindIndex(edge);
        if (gEdge <= 0) {
            info.clean = false;
            return info;
        }
        TopoDS_Vertex vFirst, vLast;
        TopExp::Vertices(edge, vFirst, vLast, true);
        if (vFirst.IsNull() || vLast.IsNull() || vFirst.IsSame(vLast)) {
            info.clean = false;
            return info;
        }
        const int va = solidVerts.Add(vFirst);
        const int vb = solidVerts.Add(vLast);
        NonCapEdge item;
        item.globalEdgeId = gEdge;
        item.va = va;
        item.vb = vb;
        GProp_GProps props;
        BRepGProp::LinearProperties(edge, props);
        item.len = std::max(1.0e-9, std::abs(props.Mass()));
        item.validTangent = edgeTangents(edge, item.dirAtA, item.dirAtB);
        if (!item.validTangent) {
            const gp_Vec chord(BRep_Tool::Pnt(vFirst), BRep_Tool::Pnt(vLast));
            if (chord.Magnitude() > 1.0e-12) {
                item.dirAtA = chord.Normalized();
                item.dirAtB = item.dirAtA;
                item.validTangent = true;
            }
        }
        const int idx = nonCapEdges.size();
        nonCapEdges.push_back(item);
        vertToEdges[va].push_back(idx);
        vertToEdges[vb].push_back(idx);
    }

    if (nonCapEdges.isEmpty()) {
        info.clean = false;
        return info;
    }

    QVector<bool> visited(nonCapEdges.size(), false);
    QSet<int> usedEdgeIds;

    for (int ei = 0; ei < nonCapEdges.size(); ++ei) {
        const auto& start = nonCapEdges[ei];
        const bool aIsSrc = sourceVerts.Contains(solidVerts(start.va));
        const bool bIsSrc = sourceVerts.Contains(solidVerts(start.vb));
        if (aIsSrc == bIsSrc) continue; // Only start from an edge anchored at one source vertex.
        if (visited[ei]) continue;

        QVector<int> chain;
        QVector<double> chainLens;
        int prevEdge = ei;
        int curV = aIsSrc ? start.va : start.vb;
        int nextV = aIsSrc ? start.vb : start.va;
        visited[ei] = true;
        chain.push_back(start.globalEdgeId);
        chainLens.push_back(start.len);
        usedEdgeIds.insert(start.globalEdgeId);

        int guard = 0;
        while (!targetVerts.Contains(solidVerts(nextV)) && guard++ <= nonCapEdges.size()) {
            if (sourceVerts.Contains(solidVerts(nextV))) {
                info.clean = false;
                return info;
            }
            const auto& pe = nonCapEdges[prevEdge];
            const gp_Vec incomingDir = (nextV == pe.vb) ? pe.dirAtB : -pe.dirAtA;
            int bestNext = -1;
            double bestDot = 0.75;
            for (int cand : vertToEdges.value(nextV)) {
                if (visited[cand]) continue;
                const auto& ce = nonCapEdges[cand];
                const gp_Vec outDir = (ce.va == nextV) ? ce.dirAtA : -ce.dirAtB;
                if (!pe.validTangent || !ce.validTangent) continue;
                const double dot = incomingDir.Dot(outDir);
                if (dot > bestDot) {
                    bestDot = dot;
                    bestNext = cand;
                }
            }
            if (bestNext < 0) {
                info.clean = false;
                return info;
            }
            visited[bestNext] = true;
            const auto& picked = nonCapEdges[bestNext];
            chain.push_back(picked.globalEdgeId);
            chainLens.push_back(picked.len);
            usedEdgeIds.insert(picked.globalEdgeId);
            curV = nextV;
            nextV = (picked.va == curV) ? picked.vb : picked.va;
            prevEdge = bestNext;
        }
        if (!targetVerts.Contains(solidVerts(nextV))) {
            info.clean = false;
            return info;
        }
        if (chain.size() > 1)
            info.hasSplitChain = true;
        info.chains.push_back(std::move(chain));
        info.chainLengths.push_back(std::move(chainLens));
    }

    // Any remaining unvisited non-cap edge must be strictly internal to intermediate
    // vertices (a horizontal seam on a split side face). If it touches a cap vertex,
    // the pillar topology is non-standard -> fall back cleanly.
    for (int ei = 0; ei < nonCapEdges.size(); ++ei) {
        if (visited[ei]) continue;
        const auto& e = nonCapEdges[ei];
        if (sourceVerts.Contains(solidVerts(e.va)) || targetVerts.Contains(solidVerts(e.va)) ||
            sourceVerts.Contains(solidVerts(e.vb)) || targetVerts.Contains(solidVerts(e.vb))) {
            info.clean = false;
            return info;
        }
    }

    if (info.chains.isEmpty()) {
        info.clean = false;
        return info;
    }
    QList<int> sortedIds = usedEdgeIds.values();
    std::sort(sortedIds.begin(), sortedIds.end());
    info.allVerticalEdges = QVector<int>(sortedIds.begin(), sortedIds.end());
    return info;
}

inline bool allocateChainSegments(const QVector<double>& lengths, int totalSegs,
                                  const QVector<int>& fixedSegs, QVector<int>& outSegs)
{
    const int k = lengths.size();
    if (k <= 0 || fixedSegs.size() != k || totalSegs < k) return false;
    outSegs.assign(k, 0);
    int fixedSum = 0;
    std::vector<int> freeIndices;
    std::vector<double> freeLengths;
    for (int i = 0; i < k; ++i) {
        if (fixedSegs[i] > 0) {
            outSegs[i] = fixedSegs[i];
            fixedSum += fixedSegs[i];
        } else {
            freeIndices.push_back(i);
            freeLengths.push_back(std::max(1.0e-9, lengths[i]));
        }
    }
    if (freeIndices.empty())
        return fixedSum == totalSegs;
    const int remTotal = totalSegs - fixedSum;
    if (remTotal < int(freeIndices.size()))
        return false;
    double sumLen = 0.0;
    for (double l : freeLengths) sumLen += l;
    struct RemItem { double frac; int pos; };
    std::vector<RemItem> remainders;
    remainders.reserve(freeIndices.size());
    int assigned = 0;
    const int freeBudget = remTotal - int(freeIndices.size());
    for (std::size_t j = 0; j < freeIndices.size(); ++j) {
        const double exact = double(freeBudget) * (freeLengths[j] / std::max(1.0e-12, sumLen));
        const int fl = int(std::floor(exact));
        outSegs[freeIndices[j]] = 1 + fl;
        assigned += fl;
        remainders.push_back({exact - fl, freeIndices[j]});
    }
    std::sort(remainders.begin(), remainders.end(), [](const RemItem& a, const RemItem& b) {
        return a.frac > b.frac;
    });
    for (int r = 0; r < freeBudget - assigned && r < int(remainders.size()); ++r)
        ++outSegs[remainders[std::size_t(r)].pos];
    return true;
}

inline double computeEdgeLength(const TopoDS_Shape& edgeShape)
{
    GProp_GProps props;
    BRepGProp::LinearProperties(edgeShape, props);
    return std::max(0.0, props.Mass());
}

inline std::vector<int> distributeLargestRemainder(const std::vector<double>& lengths, int total)
{
    const int n = int(lengths.size());
    std::vector<int> counts(std::size_t(n), 1);
    if (n == 0) return counts;
    int remaining = std::max(0, total - n);
    double sumLen = 0.0;
    for (double l : lengths) sumLen += std::max(1.0e-12, l);
    struct Remainder { double frac; int idx; };
    std::vector<Remainder> rem;
    rem.reserve(std::size_t(n));
    int added = 0;
    for (int i = 0; i < n; ++i) {
        const double exact = remaining * (std::max(1.0e-12, lengths[std::size_t(i)]) / sumLen);
        const int floorVal = int(std::floor(exact));
        counts[std::size_t(i)] += floorVal;
        added += floorVal;
        rem.push_back({exact - floorVal, i});
    }
    std::sort(rem.begin(), rem.end(), [](const Remainder& a, const Remainder& b) {
        return a.frac > b.frac;
    });
    for (int k = 0; k < remaining - added && k < n; ++k)
        ++counts[std::size_t(rem[std::size_t(k)].idx)];
    return counts;
}
} // namespace detail

inline SmeshAutoPlan plan(const Input& input, const SmeshMeshingRequest& request,
                          std::vector<CaeSMESHSweepRequest>& sweeps,
                          QMap<int, QPair<int, double>>* plannedEdgeSegments = nullptr)
{
    if (plannedEdgeSegments) plannedEdgeSegments->clear();
    SmeshAutoPlan report;
    QElapsedTimer elapsed;
    elapsed.start();
    const QByteArray key = geometryCacheKey(input.snapshotPath);

    TopTools_IndexedMapOfShape solids, faces, edges;
    TopExp::MapShapes(input.shape, TopAbs_SOLID, solids);
    TopExp::MapShapes(input.shape, TopAbs_FACE, faces);
    TopExp::MapShapes(input.shape, TopAbs_EDGE, edges);
    TopTools_IndexedDataMapOfShapeListOfShape owners;
    TopExp::MapShapesAndAncestors(input.shape, TopAbs_FACE, TopAbs_SOLID, owners);

    QHash<int, Choice> choices;
    QSet<int> manualSweepSolids;
    QHash<int, int> manualSweepEdgeDivs;
    QSet<int> manualTargetFaces;
    const auto addChoice = [&](const Choice& choice, const QVector<int>& verticalEdges) {
        choices.insert(choice.sweep.volumeShapeIndex, choice);
        for (int edge : verticalEdges)
            manualSweepEdgeDivs.insert(edge, choice.sweep.layers);
    };
    for (const auto& sweep : sweeps) {
        if (sweep.quadrangleSource == 2) {
            Choice c;
            c.sweep = sweep;
            choices.insert(sweep.volumeShapeIndex, c);
            manualSweepSolids.insert(sweep.volumeShapeIndex);
            continue;
        }
        const auto& source = faces(sweep.sourceShapeIndex);
        const auto& target = faces(sweep.targetShapeIndex);
        addChoice({sweep, directionBetween(source, target)},
                  layerEdges(solids(sweep.volumeShapeIndex), source, target, edges));
        manualSweepSolids.insert(sweep.volumeShapeIndex);
        manualTargetFaces.insert(sweep.targetShapeIndex);
    }

    const auto cancelled = [&] { return request.cancelled && request.cancelled->load(); };
    constexpr int maximumFaces = 2048;
    constexpr int maximumEdges = 8192;
    constexpr int maximumLayers = 10000;
    constexpr qint64 solidBudgetMs = 2000;
    constexpr qint64 planBudgetMs = 60000;
    const int nSolids = solids.Extent();

    struct SolidState
    {
        bool isManualSweep = false;
        bool blocked = false;
        SmeshAutoMethod finalMethod = SmeshAutoMethod::Tetrahedron;
        QString reason;
        double desiredSize = 1.0;
        TopTools_IndexedMapOfShape localFaces;
        TopTools_IndexedMapOfShape localEdges;
        QSet<int> neighborSolids;
        SmeshSweepAnalysis::MappedHexAnalysis mapped;
        bool hasSweepInfo = false;
        QVariantMap sweepInfo;
        QVector<detail::SweepOption> sweepOptions;
        bool committedMapped = false;
        bool committedSweep = false;
        bool isRadialPrism = false;
        double radialThickness = 0.0;
    };
    QVector<SolidState> states(nSolids + 1);

    auto desiredSolidSize = [&](int id, const TopTools_IndexedMapOfShape& localFaces) {
        double size = input.volumeSizeTargets.contains(id)
            ? input.volumeSizeTargets.value(id) : request.lenMax;
        for (int f = 1; f <= localFaces.Extent(); ++f) {
            const int gFace = faces.FindIndex(localFaces(f));
            if (input.faceSizeTargets.contains(gFace))
                size = std::min(size, input.faceSizeTargets.value(gFace));
        }
        return std::max(1.0e-9, size);
    };

    // Phase 1: Upfront solid discovery, neighbor graph, and MappedHex recognition.
    for (int id = 1; id <= nSolids && !cancelled(); ++id) {
        SolidState& st = states[id];
        if (manualSweepSolids.contains(id)) {
            st.isManualSweep = true;
            st.blocked = true;
            st.finalMethod = SmeshAutoMethod::ManualSweep;
            st.reason = QStringLiteral("沿用已设置的扫掠任务。");
            continue;
        }
        TopExp::MapShapes(solids(id), TopAbs_FACE, st.localFaces);
        TopExp::MapShapes(solids(id), TopAbs_EDGE, st.localEdges);
        st.desiredSize = desiredSolidSize(id, st.localFaces);

        bool forcedTetByControl = input.manualVolumes.contains(id);
        for (int f = 1; f <= st.localFaces.Extent(); ++f) {
            const auto& face = st.localFaces(f);
            const int gFace = faces.FindIndex(face);
            if (input.controlledFaces.contains(gFace))
                forcedTetByControl = true;
            const auto& adj = owners.FindFromKey(face);
            for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                const int otherId = solids.FindIndex(it.Value());
                if (otherId > 0 && otherId != id)
                    st.neighborSolids.insert(otherId);
            }
        }

        if (forcedTetByControl) {
            st.blocked = true;
            st.finalMethod = SmeshAutoMethod::ManualTetrahedron;
            st.reason = QStringLiteral("沿用已指定的四面体网格控制。");
            continue;
        }
        if (input.interiorOnlyTet) {
            st.blocked = true;
            st.finalMethod = request.allowTetFallback ? SmeshAutoMethod::Tetrahedron : SmeshAutoMethod::NeedsInput;
            st.reason = QStringLiteral("模型包含仅控制内部尺寸的体设置，当前混合划分要求同时控制表面和内部。");
            report.executable &= request.allowTetFallback;
            continue;
        }
        if (st.localFaces.Extent() > maximumFaces || st.localEdges.Extent() > maximumEdges) {
            st.blocked = true;
            st.finalMethod = request.allowTetFallback ? SmeshAutoMethod::Tetrahedron : SmeshAutoMethod::NeedsInput;
            st.reason = QStringLiteral("边界面或边数量较多，已跳过自动结构化扫掠识别。");
            report.executable &= request.allowTetFallback;
            continue;
        }
        const int required = input.requiredMethods.value(id, SmeshMeshOptions::Inherit);
        if ((required == SmeshMeshOptions::Inherit || required == SmeshMeshOptions::MappedHex) &&
            !input.excludedMappedSolids.contains(id)) {
            QElapsedTimer solidTime;
            solidTime.start();
            st.mapped = analyzeMappedHexCached(id, solids(id), request.tolerance, key, report, [&] {
                return cancelled() || solidTime.elapsed() >= solidBudgetMs || elapsed.elapsed() >= planBudgetMs;
            });
        }
    }

    // Phase 2: Global MappedHex Union-Find + composite chain coordination.
    std::vector<double> globalEdgeLen(std::size_t(edges.Extent() + 1), 0.0);
    std::vector<int> globalEdgeMinCurvDiv(std::size_t(edges.Extent() + 1), 1);
    constexpr double kPi = 3.14159265358979323846;
    const int effFineness = (request.nativeFineness >= 0 && request.nativeFineness <= 4)
        ? request.nativeFineness
        : (request.nativeFineness == 5
            ? 2
            : std::clamp(int(std::lround(std::clamp(request.fineness, 0.0, 1.0) * 4.0)), 0, 4));
    constexpr double kMaxArcAngle[5] = {kPi / 4.0, kPi / 4.0, kPi / 6.0, kPi / 8.0, kPi / 12.0};
    constexpr int kSplineMinDiv[5] = {2, 3, 4, 6, 8};
    const double maxArcAngle = request.surfaceCurvature ? kMaxArcAngle[effFineness] : (kPi / 4.0);
    const int splineMinDiv = request.surfaceCurvature ? kSplineMinDiv[effFineness] : 2;
    for (int e = 1; e <= edges.Extent(); ++e) {
        const auto& edgeShape = edges(e);
        globalEdgeLen[std::size_t(e)] = detail::computeEdgeLength(edgeShape);
        const TopoDS_Edge occEdge = TopoDS::Edge(edgeShape);
        if (BRep_Tool::Degenerated(occEdge)) continue;
        try {
            const BRepAdaptor_Curve curve(occEdge);
            const auto ct = curve.GetType();
            if (ct == GeomAbs_Circle || ct == GeomAbs_Ellipse) {
                const double angle = std::abs(curve.LastParameter() - curve.FirstParameter());
                if (std::isfinite(angle) && angle > 0.35) {
                    const int arcSegs = std::clamp(
                        int(std::ceil(angle / maxArcAngle - 1.0e-6)), 2, 32);
                    globalEdgeMinCurvDiv[std::size_t(e)] = std::max(globalEdgeMinCurvDiv[std::size_t(e)], arcSegs);
                }
            } else if (ct == GeomAbs_BSplineCurve || ct == GeomAbs_BezierCurve) {
                const double first = curve.FirstParameter();
                const double last = curve.LastParameter();
                if (std::isfinite(first) && std::isfinite(last) && last > first) {
                    const double chord = curve.Value(first).Distance(curve.Value(last));
                    const double arcLen = globalEdgeLen[std::size_t(e)];
                    if (chord > 1.0e-9 && arcLen > chord * 1.015)
                globalEdgeMinCurvDiv[std::size_t(e)] = std::max(globalEdgeMinCurvDiv[std::size_t(e)], splineMinDiv);
                }
            }
        } catch (const Standard_Failure&) {
        }
    }

    std::vector<int> globalEdgeMinInterfaceDiv(std::size_t(edges.Extent() + 1), 1);
    TopTools_IndexedDataMapOfShapeListOfShape edgeSolidOwners;
    if (!input.solidSurfaceSizeCap.isEmpty()) {
        TopExp::MapShapesAndAncestors(input.shape, TopAbs_EDGE, TopAbs_SOLID, edgeSolidOwners);
        for (int e = 1; e <= edges.Extent(); ++e) {
            const int idx = edgeSolidOwners.FindIndex(edges(e));
            if (idx <= 0) continue;
            double capH = 0.0;
            for (TopTools_ListIteratorOfListOfShape it(edgeSolidOwners.FindFromIndex(idx)); it.More(); it.Next()) {
                const int oid = solids.FindIndex(it.Value());
                const double c = input.solidSurfaceSizeCap.value(oid, 0.0);
                if (c > 0.0)
                    capH = (capH > 0.0) ? std::min(capH, c) : c;
            }
            if (capH > 0.0 && globalEdgeLen[std::size_t(e)] > capH) {
                globalEdgeMinInterfaceDiv[std::size_t(e)] = std::clamp(
                    int(std::ceil(globalEdgeLen[std::size_t(e)] / capH - 1.0e-9)), 1, maximumLayers);
            }
        }
    }

    QSet<int> initialActiveMapped;
    for (int id = 1; id <= nSolids; ++id)
        if (!states[id].blocked && states[id].mapped.valid)
            initialActiveMapped.insert(id);

    // Reject MappedHex on solids adjacent to ManualSweep target caps or triangle-forced ManualSweep sources.
    for (int id : QList<int>(initialActiveMapped.begin(), initialActiveMapped.end())) {
        const SolidState& st = states[id];
        bool incompatibleManual = false;
        for (int f = 1; f <= st.localFaces.Extent(); ++f) {
            const auto& face = st.localFaces(f);
            const int gFace = faces.FindIndex(face);
            const auto& adj = owners.FindFromKey(face);
            for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                const int otherId = solids.FindIndex(it.Value());
                if (!manualSweepSolids.contains(otherId)) continue;
                const auto& mSweep = choices.value(otherId).sweep;
                if (gFace == mSweep.targetShapeIndex ||
                    (gFace == mSweep.sourceShapeIndex && mSweep.quadrangleSource == 0)) {
                    incompatibleManual = true;
                    break;
                }
            }
            if (incompatibleManual) break;
        }
        if (incompatibleManual)
            initialActiveMapped.remove(id);
    }

    // Fixed edge constraints (explicit user edge segments & ManualSweep vertical layer edges).
    QHash<int, int> hardEdgeDiv;
    QSet<int> invalidBiasEdges;
    for (auto it = input.edgeSegments.constBegin(); it != input.edgeSegments.constEnd(); ++it) {
        if (it.value().first <= 0) continue;
        if (std::abs(it.value().second - 1.0) > 1.0e-9)
            invalidBiasEdges.insert(it.key());
        else
            hardEdgeDiv.insert(it.key(), it.value().first);
    }
    for (auto it = manualSweepEdgeDivs.constBegin(); it != manualSweepEdgeDivs.constEnd(); ++it) {
        if (it.value() <= 0) continue;
        if (hardEdgeDiv.contains(it.key()) && hardEdgeDiv.value(it.key()) != it.value())
            invalidBiasEdges.insert(it.key());
        else
            hardEdgeDiv.insert(it.key(), it.value());
    }

    const int nEdges = edges.Extent();
    auto solveMapped = [&](const QSet<int>& seedMapped,
                           const QVector<QVector<int>>& bridgeEdgeGroups,
                           QSet<int>& outActiveMapped,
                           QMap<int, int>& outSolvedEdgeDivs) {
        outActiveMapped = seedMapped;
        outSolvedEdgeDivs.clear();
        for (int pass = 0; pass < 8 && !outActiveMapped.isEmpty(); ++pass) {
            QList<int> sortedIds = outActiveMapped.values();
            std::sort(sortedIds.begin(), sortedIds.end());

            // Map each candidate's chains to global edge indices and unify component sizes.
            std::vector<detail::MappedCandidate> candidates;
            candidates.reserve(std::size_t(sortedIds.size()));
            detail::UnionFind solidUf(nSolids);
            for (int id : sortedIds) {
                for (int nb : states[id].neighborSolids)
                    if (outActiveMapped.contains(nb)) solidUf.unite(id, nb);
            }
            QHash<int, double> compSize;
            for (int id : sortedIds) {
                const int root = solidUf.find(id);
                compSize[root] = compSize.contains(root)
                    ? std::min(compSize.value(root), states[id].desiredSize)
                    : states[id].desiredSize;
            }

            for (int id : sortedIds) {
                const auto& st = states[id];
                detail::MappedCandidate mc;
                mc.solidId = id;
                mc.composite = st.mapped.composite;
                mc.desiredSize = compSize.value(solidUf.find(id), st.desiredSize);
                for (int a = 0; a < 3; ++a) {
                    mc.axisMaxLen[a] = st.mapped.axisMaxLength[a];
                    for (const auto& ch : st.mapped.axisEdgeChains[a]) {
                        detail::GlobalEdgeChain gc;
                        gc.totalLength = ch.totalLength;
                        for (int le : ch.localEdgeIndices) {
                            const int ge = edges.FindIndex(st.localEdges(le));
                            if (ge > 0) gc.globalEdges.push_back(ge);
                        }
                        if (!gc.globalEdges.empty())
                            mc.axisChains[a].push_back(std::move(gc));
                    }
                }
                candidates.push_back(std::move(mc));
            }

            // Edge equivalence classes among non-composite single-edge axes.
            detail::UnionFind edgeUf(nEdges);
            for (const auto& mc : candidates) {
                if (mc.composite) continue;
                for (int a = 0; a < 3; ++a) {
                    int anchor = 0;
                    for (const auto& gc : mc.axisChains[a]) {
                        if (gc.globalEdges.size() != 1) continue;
                        const int ge = gc.globalEdges[0];
                        if (anchor == 0) anchor = ge;
                        else edgeUf.unite(anchor, ge);
                    }
                }
            }

            // Unite opposite edges of every 4-edge sub-face of every MappedHex candidate
            // (ensures internal CompositeHexa_3D seam edges match opposite sub-face edges).
            QVector<QVector<std::array<int, 4>>> candidateSubFaces(int(candidates.size()));
            for (int ci = 0; ci < int(candidates.size()); ++ci) {
                const auto& mc = candidates[std::size_t(ci)];
                const auto& st = states[mc.solidId];
                for (int f = 1; f <= st.localFaces.Extent(); ++f) {
                    const TopoDS_Face face = TopoDS::Face(st.localFaces(f));
                    TopTools_IndexedMapOfShape wires;
                    TopExp::MapShapes(face, TopAbs_WIRE, wires);
                    if (wires.Extent() != 1) continue;
                    QVector<int> quadEdges;
                    quadEdges.reserve(4);
                    bool okLoop = true;
                    for (BRepTools_WireExplorer wx(TopoDS::Wire(wires(1)), face); wx.More(); wx.Next()) {
                        const TopoDS_Edge& we = wx.Current();
                        if (BRep_Tool::Degenerated(we)) continue;
                        const int ge = edges.FindIndex(we);
                        if (ge <= 0 || quadEdges.contains(ge)) {
                            okLoop = false;
                            break;
                        }
                        quadEdges.push_back(ge);
                    }
                    if (!okLoop || quadEdges.size() != 4) continue;
                    const std::array<int, 4> q{quadEdges[0], quadEdges[1], quadEdges[2], quadEdges[3]};
                    edgeUf.unite(q[0], q[2]);
                    edgeUf.unite(q[1], q[3]);
                    candidateSubFaces[ci].push_back(q);
                }
            }

            // Coordinate soft-bridged edge groups implied by connecting Sweep candidates.
            QVector<int> activeBridgeHardEdges;
            if (!bridgeEdgeGroups.isEmpty()) {
                QHash<int, bool> ufInvalidBias;
                QHash<int, int> ufHardDiv;
                QSet<int> ufHardConflict;
                for (auto it = invalidBiasEdges.constBegin(); it != invalidBiasEdges.constEnd(); ++it)
                    ufInvalidBias[edgeUf.find(*it)] = true;
                for (auto it = hardEdgeDiv.constBegin(); it != hardEdgeDiv.constEnd(); ++it) {
                    const int r = edgeUf.find(it.key());
                    if (ufHardDiv.contains(r) && ufHardDiv.value(r) != it.value())
                        ufHardConflict.insert(r);
                    else
                        ufHardDiv[r] = it.value();
                }
                for (const auto& group : bridgeEdgeGroups) {
                    QVector<int> validEdges;
                    validEdges.reserve(group.size());
                    bool safe = true;
                    int groupHardDiv = 0;
                    for (int ge : group) {
                        if (ge <= 0 || ge > nEdges) continue;
                        const int r = edgeUf.find(ge);
                        if (ufInvalidBias.value(r, false) || ufHardConflict.contains(r)) {
                            safe = false;
                            break;
                        }
                        if (ufHardDiv.contains(r)) {
                            const int fd = ufHardDiv.value(r);
                            if (groupHardDiv > 0 && groupHardDiv != fd) {
                                safe = false;
                                break;
                            }
                            groupHardDiv = fd;
                        }
                        validEdges.push_back(ge);
                    }
                    if (!safe || validEdges.size() < 2) continue;
                    const int anchor = validEdges.first();
                    for (int i = 1; i < validEdges.size(); ++i)
                        edgeUf.unite(anchor, validEdges[i]);
                    const int newRoot = edgeUf.find(anchor);
                    if (groupHardDiv > 0) {
                        ufHardDiv[newRoot] = groupHardDiv;
                        for (int ge : validEdges)
                            if (hardEdgeDiv.contains(ge))
                                activeBridgeHardEdges.push_back(ge);
                    }
                }
            }

            // Resolve UF edge component divisions.
            QHash<int, int> rootDiv;
            QHash<int, int> rootMinCurvDiv;
            QHash<int, double> rootMaxLen;
            QHash<int, double> rootMinSize;
            QHash<int, bool> rootConflict;
            QSet<int> usedEdges;
            auto registerUsedEdge = [&](int ge, double desiredSize) {
                usedEdges.insert(ge);
                const int r = edgeUf.find(ge);
                rootMaxLen[r] = std::max(rootMaxLen.value(r, 0.0), globalEdgeLen[std::size_t(ge)]);
                rootMinCurvDiv[r] = std::max({rootMinCurvDiv.value(r, 1),
                                              globalEdgeMinCurvDiv[std::size_t(ge)],
                                              globalEdgeMinInterfaceDiv[std::size_t(ge)]});
                rootMinSize[r] = rootMinSize.contains(r)
                    ? std::min(rootMinSize.value(r), desiredSize)
                    : desiredSize;
                if (invalidBiasEdges.contains(ge))
                    rootConflict[r] = true;
                if (hardEdgeDiv.contains(ge)) {
                    const int fd = hardEdgeDiv.value(ge);
                    if (rootDiv.contains(r) && rootDiv.value(r) != fd)
                        rootConflict[r] = true;
                    else
                        rootDiv[r] = fd;
                }
            };
            for (int ci = 0; ci < int(candidates.size()); ++ci) {
                const auto& mc = candidates[std::size_t(ci)];
                for (int a = 0; a < 3; ++a) {
                    for (const auto& gc : mc.axisChains[a]) {
                        for (int ge : gc.globalEdges)
                            registerUsedEdge(ge, mc.desiredSize);
                    }
                }
                for (const auto& q : candidateSubFaces[ci]) {
                    for (int ge : q)
                        registerUsedEdge(ge, mc.desiredSize);
                }
            }
            for (int ge : activeBridgeHardEdges) {
                const int r = edgeUf.find(ge);
                const int fd = hardEdgeDiv.value(ge);
                if (fd > 0) {
                    if (rootDiv.contains(r) && rootDiv.value(r) != fd)
                        rootConflict[r] = true;
                    else
                        rootDiv[r] = fd;
                }
            }
            for (int ge : usedEdges) {
                const int r = edgeUf.find(ge);
                if (rootConflict.value(r, false)) continue;
                if (!rootDiv.contains(r)) {
                    const double sz = std::max(1.0e-9, rootMinSize.value(r, request.lenMax));
                    const double len = rootMaxLen.value(r, sz);
                    const int div = std::max({1, rootMinCurvDiv.value(r, 1), int(std::ceil(len / sz - 1.0e-9))});
                    rootDiv[r] = std::min(div, maximumLayers);
                }
            }

            // Relax composite chains against UF divisions (monotonic deficit fill when flexible).
            QSet<int> failingSolids;
            QMap<int, int> edgeDiv;
            auto rebuildEdgeDivs = [&]() {
                edgeDiv.clear();
                for (int ge : usedEdges) {
                    const int r = edgeUf.find(ge);
                    if (rootConflict.value(r, false)) continue;
                    edgeDiv[ge] = rootDiv.value(r, 1);
                }
            };
            for (int relax = 0; relax < 16; ++relax) {
                rebuildEdgeDivs();
                // Also record which roots are hard-fixed so we never overwrite a hard user/ManualSweep constraint.
                QSet<int> hardRoots;
                for (int ge : usedEdges)
                    if (hardEdgeDiv.contains(ge)) hardRoots.insert(edgeUf.find(ge));
                for (int ge : activeBridgeHardEdges)
                    hardRoots.insert(edgeUf.find(ge));

                bool changed = false;
                for (const auto& mc : candidates) {
                    if (!mc.composite) continue;
                    for (int a = 0; a < 3; ++a) {
                        if (mc.axisChains[a].empty()) continue;
                        // Find target sum across chains on this axis.
                        int fixedTargetSum = -1;
                        int maxHardOrSharedSum = 0;
                        bool axisFailed = false;
                        for (const auto& gc : mc.axisChains[a]) {
                            bool allHard = !gc.globalEdges.empty();
                            int sum = 0;
                            for (int ge : gc.globalEdges) {
                                allHard &= hardEdgeDiv.contains(ge);
                                sum += edgeDiv.value(ge, 1);
                            }
                            if (allHard) {
                                if (fixedTargetSum > 0 && fixedTargetSum != sum) {
                                    axisFailed = true;
                                    break;
                                }
                                fixedTargetSum = sum;
                            }
                            maxHardOrSharedSum = std::max(maxHardOrSharedSum, sum);
                        }
                        if (axisFailed) continue;
                        const int targetSum = fixedTargetSum > 0
                            ? fixedTargetSum
                            : std::max(1, maxHardOrSharedSum);
                        if (targetSum > maximumLayers) continue;
                        for (const auto& gc : mc.axisChains[a]) {
                            int sum = 0;
                            int hardSum = 0;
                            std::vector<int> flexIdx;
                            std::vector<double> flexLen;
                            for (int k = 0; k < int(gc.globalEdges.size()); ++k) {
                                const int ge = gc.globalEdges[std::size_t(k)];
                                const int d = edgeDiv.value(ge, 1);
                                sum += d;
                                if (hardRoots.contains(edgeUf.find(ge)))
                                    hardSum += d;
                                else {
                                    flexIdx.push_back(ge);
                                    flexLen.push_back(globalEdgeLen[std::size_t(ge)]);
                                }
                            }
                            if (sum == targetSum) continue;
                            if (flexIdx.empty() || targetSum - hardSum < int(flexIdx.size()))
                                continue;
                            if (fixedTargetSum > 0) {
                                const auto distributed = detail::distributeLargestRemainder(flexLen, targetSum - hardSum);
                                for (std::size_t k = 0; k < flexIdx.size(); ++k) {
                                    const int r = edgeUf.find(flexIdx[k]);
                                    if (rootDiv.value(r) != distributed[k]) {
                                        rootDiv[r] = distributed[k];
                                        changed = true;
                                    }
                                }
                            } else if (sum < targetSum) {
                                int delta = targetSum - sum;
                                QHash<int, int> rootCount;
                                std::vector<int> curDiv(flexIdx.size(), 1);
                                for (std::size_t k = 0; k < flexIdx.size(); ++k) {
                                    const int r = edgeUf.find(flexIdx[k]);
                                    rootCount[r] = rootCount.value(r, 0) + 1;
                                    curDiv[k] = edgeDiv.value(flexIdx[k], 1);
                                }
                                while (delta > 0) {
                                    int bestK = -1;
                                    double bestRatio = -1.0;
                                    for (int k = 0; k < int(flexIdx.size()); ++k) {
                                        const int r = edgeUf.find(flexIdx[std::size_t(k)]);
                                        if (rootCount.value(r) > delta) continue;
                                        const double ratio = flexLen[std::size_t(k)] / double(std::max(1, curDiv[std::size_t(k)]));
                                        if (bestK < 0 || ratio > bestRatio) {
                                            bestRatio = ratio;
                                            bestK = k;
                                        }
                                    }
                                    if (bestK < 0) break;
                                    const int chosenRoot = edgeUf.find(flexIdx[std::size_t(bestK)]);
                                    const int nextDiv = curDiv[std::size_t(bestK)] + 1;
                                    if (nextDiv > maximumLayers) break;
                                    if (rootDiv.value(chosenRoot, 1) < nextDiv) {
                                        rootDiv[chosenRoot] = nextDiv;
                                        changed = true;
                                    }
                                    for (std::size_t m = 0; m < flexIdx.size(); ++m) {
                                        if (edgeUf.find(flexIdx[m]) == chosenRoot)
                                            ++curDiv[m];
                                    }
                                    delta -= rootCount.value(chosenRoot);
                                }
                            }
                        }
                    }
                }
                if (!changed) break;
            }

            // Rebuild final edgeDiv from converged rootDiv and strictly verify every candidate.
            rebuildEdgeDivs();
            failingSolids.clear();
            for (int ci = 0; ci < int(candidates.size()); ++ci) {
                const auto& mc = candidates[std::size_t(ci)];
                bool failed = false;
                for (const auto& q : candidateSubFaces[ci]) {
                    for (int ge : q) {
                        if (rootConflict.value(edgeUf.find(ge), false)) {
                            failed = true;
                            break;
                        }
                    }
                    if (failed) break;
                    const int d0 = edgeDiv.value(q[0], 0);
                    const int d1 = edgeDiv.value(q[1], 0);
                    const int d2 = edgeDiv.value(q[2], 0);
                    const int d3 = edgeDiv.value(q[3], 0);
                    if (d0 <= 0 || d1 <= 0 || d0 != d2 || d1 != d3) {
                        failed = true;
                        break;
                    }
                }
                if (!failed) {
                    for (int a = 0; a < 3 && !failed; ++a) {
                        if (mc.axisChains[a].empty()) continue;
                        int expectedSum = -1;
                        for (const auto& gc : mc.axisChains[a]) {
                            int sum = 0;
                            for (int ge : gc.globalEdges) {
                                if (rootConflict.value(edgeUf.find(ge), false)) {
                                    failed = true;
                                    break;
                                }
                                sum += edgeDiv.value(ge, 0);
                            }
                            if (failed || sum <= 0 || sum > maximumLayers) {
                                failed = true;
                                break;
                            }
                            if (expectedSum < 0) expectedSum = sum;
                            else if (sum != expectedSum) {
                                failed = true;
                                break;
                            }
                        }
                    }
                }
                if (failed)
                    failingSolids.insert(mc.solidId);
            }

            if (failingSolids.isEmpty()) {
                outSolvedEdgeDivs = edgeDiv;
                break;
            }
            for (int fid : failingSolids)
                outActiveMapped.remove(fid);
        }
    };

    const auto countNonDegeneratedEdges = [](const TopoDS_Shape& shape) -> int {
        TopTools_IndexedMapOfShape emap;
        TopExp::MapShapes(shape, TopAbs_EDGE, emap);
        int count = 0;
        for (int ei = 1; ei <= emap.Extent(); ++ei) {
            if (!BRep_Tool::Degenerated(TopoDS::Edge(emap(ei))))
                ++count;
        }
        return count;
    };

    QSet<int> activeMapped;
    QMap<int, int> solvedEdgeDivs;
    solveMapped(initialActiveMapped, {}, activeMapped, solvedEdgeDivs);

    // Pre-scan Sweep candidates to discover soft MappedHex vertical-edge groups bridged by Sweep solids.
    if (!activeMapped.isEmpty()) {
        QVector<QVector<int>> bridgeEdgeGroups;
        for (int id = 1; id <= nSolids && !cancelled(); ++id) {
            SolidState& st = states[id];
            if (st.blocked || activeMapped.contains(id)) continue;
            const int required = input.requiredMethods.value(id, SmeshMeshOptions::Inherit);
            if (required == SmeshMeshOptions::MappedHex ||
                input.excludedSweepSolids.contains(id) ||
                required == SmeshMeshOptions::RadialSweep)
                continue;
            QElapsedTimer solidTime;
            solidTime.start();
            st.sweepInfo = analyze(id, solids(id), key, report, [&] {
                return cancelled() || solidTime.elapsed() >= solidBudgetMs || elapsed.elapsed() >= planBudgetMs;
            });
            st.hasSweepInfo = true;
            const QVariantList candList = st.sweepInfo.value(QStringLiteral("candidates")).toList();
            for (const auto& value : candList) {
                const auto candidate = value.toMap();
                const int localA = candidate.value(QStringLiteral("sourceLocalFaceIndex")).toInt();
                const int localB = candidate.value(QStringLiteral("targetLocalFaceIndex")).toInt();
                if (localA <= 0 || localA > st.localFaces.Extent() ||
                    localB <= 0 || localB > st.localFaces.Extent())
                    continue;
                const int a = faces.FindIndex(st.localFaces(localA));
                const int b = faces.FindIndex(st.localFaces(localB));
                if (countNonDegeneratedEdges(faces(a)) != countNonDegeneratedEdges(faces(b)))
                    continue;
                const auto vertical = layerEdges(solids(id), faces(a), faces(b), edges);
                QVector<int> group;
                bool badBias = false;
                QSet<int> distinctSolvedDivs;
                QSet<int> distinctHardDivs;
                for (int e : vertical) {
                    const auto [count, bias] = input.edgeSegments.value(e, {0, 1.0});
                    if (std::abs(bias - 1.0) > 1.0e-12) {
                        badBias = true;
                        break;
                    }
                    const int manualLay = manualSweepEdgeDivs.value(e, 0);
                    if (count > 0 && manualLay > 0 && count != manualLay) {
                        badBias = true;
                        break;
                    }
                    const int hard = count > 0 ? count : manualLay;
                    const bool inSolved = solvedEdgeDivs.contains(e);
                    if (inSolved || hard > 0) {
                        group.push_back(e);
                        if (inSolved)
                            distinctSolvedDivs.insert(solvedEdgeDivs.value(e));
                        if (hard > 0) {
                            distinctHardDivs.insert(hard);
                            distinctSolvedDivs.insert(hard);
                        }
                    }
                }
                if (!badBias && group.size() >= 2 &&
                    distinctSolvedDivs.size() >= 2 && distinctHardDivs.size() <= 1) {
                    bridgeEdgeGroups.push_back(std::move(group));
                }
            }
        }
        if (!bridgeEdgeGroups.isEmpty()) {
            QSet<int> bridgedActiveMapped;
            QMap<int, int> bridgedSolvedEdgeDivs;
            solveMapped(initialActiveMapped, bridgeEdgeGroups, bridgedActiveMapped, bridgedSolvedEdgeDivs);
            if (bridgedActiveMapped.size() >= activeMapped.size()) {
                activeMapped = std::move(bridgedActiveMapped);
                solvedEdgeDivs = std::move(bridgedSolvedEdgeDivs);
            }
        }
    }

    QSet<int> mappedFaceSet;

    for (int id : activeMapped) {
        SolidState& st = states[id];
        st.committedMapped = true;
        st.finalMethod = SmeshAutoMethod::MappedHex;
        st.reason = st.mapped.composite
            ? QStringLiteral("识别为可映射复合六面体域（CompositeHexa_3D）。")
            : QStringLiteral("识别为规则六面体映射域（Hexa_3D）。");
        for (int f = 1; f <= st.localFaces.Extent(); ++f)
            mappedFaceSet.insert(faces.FindIndex(st.localFaces(f)));
    }
    if (plannedEdgeSegments) {
        for (auto it = solvedEdgeDivs.constBegin(); it != solvedEdgeDivs.constEnd(); ++it)
            plannedEdgeSegments->insert(it.key(), {it.value(), 1.0});
    }

    // Phase 3: Global Sweep Coordination (HiGHS MIP #1) + Global Interval Assignment (HiGHS MIP #2).
    // Only true hard constraints (user edgeSegments, MappedHex solvedEdgeDivs, ManualSweep vertical edges)
    // are kept immutable; heuristic splits and recommended layers stay soft for MIP #2 coordination.
    auto hardPrescribedEdgeDiv = [&](int edge, bool& hasConflict) -> int {
        const int userSeg = input.edgeSegments.value(edge, {0, 1.0}).first;
        const int mappedDiv = solvedEdgeDivs.value(edge, 0);
        const int manualDiv = manualSweepEdgeDivs.value(edge, 0);
        int val = 0;
        for (int d : {userSeg, mappedDiv, manualDiv}) {
            if (d > 0) {
                if (val > 0 && val != d)
                    hasConflict = true;
                else
                    val = d;
            }
        }
        return val;
    };

    QList<int> sweepCandidateIds;
    for (int id = 1; id <= nSolids && !cancelled(); ++id) {
        SolidState& st = states[id];
        if (st.blocked || st.committedMapped) continue;
        const int required = input.requiredMethods.value(id, SmeshMeshOptions::Inherit);
        if (required == SmeshMeshOptions::MappedHex) {
            st.reason = QStringLiteral("指定了结构化映射，但未找到兼容的映射及边分段方案。");
            continue;
        }
        if (input.excludedSweepSolids.contains(id)) {
            st.blocked = true;
            const bool keepRequired = (required >= SmeshMeshOptions::MappedHex);
            st.finalMethod = (!keepRequired && request.allowTetFallback)
                ? SmeshAutoMethod::Tetrahedron : SmeshAutoMethod::NeedsInput;
            st.reason = keepRequired
                ? QStringLiteral("该区域在网格生成阶段未通过，因已显式指定算法未降级为四面体。")
                : QStringLiteral("局部失败回退：该几何体已降级为四面体网格。");
            report.executable &= (!keepRequired && request.allowTetFallback);
            continue;
        }
        if (required == SmeshMeshOptions::RadialSweep) {
            st.isRadialPrism = SmeshSweepAnalysis::isRadialShellCandidate(solids(id), &st.radialThickness);
            st.reason = QStringLiteral("未识别到符合要求的嵌套壳径向扫掠体。");
            continue;
        }
        if (!st.hasSweepInfo) {
            QElapsedTimer solidTime;
            solidTime.start();
            st.sweepInfo = analyze(id, solids(id), key, report, [&] {
                return cancelled() || solidTime.elapsed() >= solidBudgetMs || elapsed.elapsed() >= planBudgetMs;
            });
            st.hasSweepInfo = true;
        }
        QString lastReason = st.sweepInfo.value(QStringLiteral("message")).toString();
        const QVariantList candList = st.sweepInfo.value(QStringLiteral("candidates")).toList();
        for (const auto& value : candList) {
            const auto candidate = value.toMap();
            const int localA = candidate.value(QStringLiteral("sourceLocalFaceIndex")).toInt();
            const int localB = candidate.value(QStringLiteral("targetLocalFaceIndex")).toInt();
            if (localA <= 0 || localA > st.localFaces.Extent() ||
                localB <= 0 || localB > st.localFaces.Extent())
                continue;
            const int a = faces.FindIndex(st.localFaces(localA));
            const int b = faces.FindIndex(st.localFaces(localB));
            if (countNonDegeneratedEdges(faces(a)) != countNonDegeneratedEdges(faces(b))) {
                lastReason = QStringLiteral("扫掠源面与目标面拓扑边数不一致，无法使用 Prism_3D。");
                continue;
            }
            const double distance = candidate.value(QStringLiteral("distance")).toDouble();
            const QString candKind = candidate.value(QStringLiteral("candidateKind")).toString();
            const bool isGeneral = (candKind == QLatin1String("general"));
            const bool isRotational = (candKind == QLatin1String("rotational"));
            const bool isCurvedPath = (candKind == QLatin1String("curved_path"));
            const double rotAngleDeg = candidate.value(QStringLiteral("rotationAngleDeg")).toDouble();
            const double candScore = candidate.value(QStringLiteral("score")).toDouble();

            for (const bool reverse : {false, true}) {
                const int src = reverse ? b : a;
                const int dst = reverse ? a : b;
                // Target cap cannot touch a MappedHex face or an existing ManualSweep target cap.
                if (mappedFaceSet.contains(dst) || manualTargetFaces.contains(dst)) {
                    lastReason = QStringLiteral("目标端面与结构化/扫掠端面冲突，无法作为 Prism_3D 目标面。");
                    continue;
                }
                const auto chainInfo = detail::extractVerticalChains(solids(id), faces(src), faces(dst), edges);
                QVector<int> vertical;
                int fixedLayers = 0;
                int minChainLayers = 1;
                int conflictingEdge = 0;
                QMap<int, int> splitEdgeDivs;
                QMap<int, int> hardEdgeDivs;
                bool useSplitChains = false;

                double srcSize = st.desiredSize;
                // Inherit finer cap size from any adjacent ManualSweep on source/target cap.
                for (int cid : {src, dst}) {
                    const auto& adj = owners.FindFromKey(faces(cid));
                    for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                        const int oid = solids.FindIndex(it.Value());
                        if (manualSweepSolids.contains(oid))
                            srcSize = std::min(srcSize, choices.value(oid).sweep.sourceSize);
                        if (input.solidSurfaceSizeCap.contains(oid))
                            srcSize = std::min(srcSize, input.solidSurfaceSizeCap.value(oid));
                    }
                    if (!input.solidSurfaceSizeCap.isEmpty()) {
                        TopTools_IndexedMapOfShape capEdges;
                        TopExp::MapShapes(faces(cid), TopAbs_EDGE, capEdges);
                        for (int ce = 1; ce <= capEdges.Extent(); ++ce) {
                            const int eOwnerIdx = edgeSolidOwners.FindIndex(capEdges(ce));
                            if (eOwnerIdx <= 0) continue;
                            for (TopTools_ListIteratorOfListOfShape it(edgeSolidOwners.FindFromIndex(eOwnerIdx));
                                 it.More(); it.Next()) {
                                const int oid = solids.FindIndex(it.Value());
                                if (input.solidSurfaceSizeCap.contains(oid))
                                    srcSize = std::min(srcSize, input.solidSurfaceSizeCap.value(oid));
                            }
                        }
                    }
                }

                if (chainInfo.clean && chainInfo.hasSplitChain) {
                    useSplitChains = true;
                    vertical = chainInfo.allVerticalEdges;
                    for (int edge : vertical) {
                        const double bias = input.edgeSegments.value(edge, {0, 1.0}).second;
                        bool edgeConflict = false;
                        const int prescribed = hardPrescribedEdgeDiv(edge, edgeConflict);
                        if (std::abs(bias - 1.0) > 1.0e-12 || edgeConflict) {
                            conflictingEdge = edge;
                            break;
                        }
                        if (prescribed > 0)
                            hardEdgeDivs.insert(edge, prescribed);
                    }
                    if (!conflictingEdge) {
                        for (int ci = 0; ci < chainInfo.chains.size(); ++ci) {
                            const auto& ch = chainInfo.chains[ci];
                            minChainLayers = std::max(minChainLayers, int(ch.size()));
                            int fixedSum = 0;
                            int freeCount = 0;
                            for (int edge : ch) {
                                const int prescribed = hardEdgeDivs.value(edge, 0);
                                if (prescribed > 0) fixedSum += prescribed;
                                else ++freeCount;
                            }
                            if (freeCount == 0) {
                                if (fixedLayers > 0 && fixedLayers != fixedSum) {
                                    conflictingEdge = ch.first();
                                    break;
                                }
                                fixedLayers = fixedSum;
                            } else {
                                minChainLayers = std::max(minChainLayers, fixedSum + freeCount);
                            }
                        }
                    }
                    if (!conflictingEdge && fixedLayers > 0 && fixedLayers < minChainLayers)
                        conflictingEdge = vertical.isEmpty() ? 1 : vertical.first();
                } else {
                    vertical = layerEdges(solids(id), faces(src), faces(dst), edges);
                    for (int edge : vertical) {
                        const double bias = input.edgeSegments.value(edge, {0, 1.0}).second;
                        bool edgeConflict = false;
                        const int prescribed = hardPrescribedEdgeDiv(edge, edgeConflict);
                        if (std::abs(bias - 1.0) > 1.0e-12 || edgeConflict ||
                            (fixedLayers > 0 && prescribed > 0 && fixedLayers != prescribed)) {
                            conflictingEdge = edge;
                            break;
                        }
                        if (prescribed > 0) {
                            fixedLayers = prescribed;
                            hardEdgeDivs.insert(edge, prescribed);
                        }
                    }
                }
                if (conflictingEdge) {
                    lastReason = QStringLiteral("共享边或已设置的边 %1 的分段数、偏置与扫掠层数冲突。").arg(conflictingEdge);
                    continue;
                }
                int fieldTargetLayers = 0;
                if (fixedLayers <= 0 && input.sizeField && input.sizeField->valid() && !vertical.isEmpty()) {
                    if (useSplitChains && chainInfo.clean && !chainInfo.chains.isEmpty()) {
                        // Sum target divisions along each complete logical chain before averaging across chains,
                        // so a logical edge split into k sub-edges does not underestimate total required layers by k.
                        double sumChainDivs = 0.0;
                        int chainCnt = 0;
                        for (const auto& ch : chainInfo.chains) {
                            double chainDiv = 0.0;
                            bool chainValid = false;
                            for (int e : ch) {
                                const int hd = hardEdgeDivs.value(e, 0);
                                if (hd > 0) {
                                    chainDiv += double(hd);
                                    chainValid = true;
                                } else if (e >= 1 && e <= edges.Extent()) {
                                    chainDiv += double(input.sizeField->edgeTargetDivisions(
                                        TopoDS::Edge(edges(e)), maximumLayers));
                                    chainValid = true;
                                }
                            }
                            if (chainValid) {
                                sumChainDivs += chainDiv;
                                ++chainCnt;
                            }
                        }
                        if (chainCnt > 0) {
                            fieldTargetLayers = std::clamp(
                                int(std::llround(sumChainDivs / double(chainCnt))),
                                minChainLayers, maximumLayers);
                        }
                    } else {
                        double avgDiv = 0.0;
                        int divCnt = 0;
                        for (int e : vertical) {
                            if (e >= 1 && e <= edges.Extent()) {
                                avgDiv += double(input.sizeField->edgeTargetDivisions(TopoDS::Edge(edges(e)), maximumLayers));
                                ++divCnt;
                            }
                        }
                        if (divCnt > 0) {
                            fieldTargetLayers = std::clamp(
                                int(std::llround(avgDiv / double(divCnt))),
                                minChainLayers, maximumLayers);
                        }
                    }
                }
                int ifaceMinLayers = 1;
                if (fixedLayers <= 0 && !input.solidSurfaceSizeCap.isEmpty()) {
                    if (useSplitChains && chainInfo.clean && !chainInfo.chains.isEmpty()) {
                        for (const auto& ch : chainInfo.chains) {
                            int chSum = 0;
                            for (int e : ch) {
                                const int hd = hardEdgeDivs.value(e, 0);
                                chSum += (hd > 0)
                                    ? hd
                                    : std::max(1, (e >= 1 && e <= edges.Extent()) ? globalEdgeMinInterfaceDiv[std::size_t(e)] : 1);
                            }
                            ifaceMinLayers = std::max(ifaceMinLayers, chSum);
                        }
                    } else {
                        for (int e : vertical) {
                            if (e >= 1 && e <= edges.Extent())
                                ifaceMinLayers = std::max(ifaceMinLayers, globalEdgeMinInterfaceDiv[std::size_t(e)]);
                        }
                    }
                    if (fieldTargetLayers > 0)
                        fieldTargetLayers = std::clamp(std::max(fieldTargetLayers, ifaceMinLayers), minChainLayers, maximumLayers);
                }
                const int effMinLayers = std::max(minChainLayers, ifaceMinLayers);
                const double layers = fixedLayers > 0
                    ? double(fixedLayers)
                    : (fieldTargetLayers > 0
                        ? double(fieldTargetLayers)
                        : double(std::max(effMinLayers, int(std::ceil(distance / srcSize)))));
                if (!std::isfinite(layers) || layers < 1.0 || layers > maximumLayers) {
                    lastReason = QStringLiteral("预计扫掠层数超过上限，请调整网格尺寸。");
                    continue;
                }
                if (useSplitChains) {
                    const int targetTotal = int(layers);
                    bool allocOk = true;
                    for (int ci = 0; ci < chainInfo.chains.size() && allocOk; ++ci) {
                        const auto& ch = chainInfo.chains[ci];
                        QVector<int> fixedVec(ch.size(), 0);
                        QVector<double> subWeights = chainInfo.chainLengths[ci];
                        for (int k = 0; k < ch.size(); ++k) {
                            fixedVec[k] = hardEdgeDivs.value(ch[k], 0);
                            if (fixedVec[k] <= 0 && ch[k] >= 1 && ch[k] <= edges.Extent()) {
                                if (input.sizeField && input.sizeField->valid()) {
                                    subWeights[k] = std::max(1.0, double(input.sizeField->edgeTargetDivisions(
                                        TopoDS::Edge(edges(ch[k])), maximumLayers)));
                                }
                                subWeights[k] = std::max(
                                    subWeights[k],
                                    double(globalEdgeMinInterfaceDiv[std::size_t(ch[k])]));
                            }
                        }
                        QVector<int> allocated;
                        if (!detail::allocateChainSegments(subWeights, targetTotal, fixedVec, allocated)) {
                            allocOk = false;
                            break;
                        }
                        for (int k = 0; k < ch.size(); ++k) {
                            if (splitEdgeDivs.contains(ch[k]) && splitEdgeDivs.value(ch[k]) != allocated[k]) {
                                allocOk = false;
                                break;
                            }
                            splitEdgeDivs.insert(ch[k], allocated[k]);
                        }
                    }
                    if (!allocOk) {
                        lastReason = QStringLiteral("分段垂直侧边链的分段分配与固定边界条件冲突。");
                        continue;
                    }
                }
                QVector3D dir = directionBetween(faces(src), faces(dst));
                if (dir.lengthSquared() < 1.0e-12f)
                {
                    dir = candidate.value(QStringLiteral("direction")).value<QVector3D>();
                    if (reverse) dir = -dir;
                }
                if (dir.lengthSquared() < 1.0e-12f) continue;

                // Must also be compatible with fixed ManualSweep neighbors.
                bool incompatibleWithManual = false;
                for (int f = 1; f <= st.localFaces.Extent(); ++f) {
                    const int gFace = faces.FindIndex(st.localFaces(f));
                    const bool isCap = (gFace == src || gFace == dst);
                    const auto& adj = owners.FindFromKey(faces(gFace));
                    for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                        const int oid = solids.FindIndex(it.Value());
                        if (!manualSweepSolids.contains(oid)) continue;
                        const auto& other = choices.value(oid);
                        const bool otherCap = (gFace == other.sweep.sourceShapeIndex || gFace == other.sweep.targetShapeIndex);
                        if (isCap != otherCap ||
                            (!isCap && QVector3D::dotProduct(dir, other.direction) < 0.70) ||
                            (isCap && gFace == dst && gFace == other.sweep.targetShapeIndex)) {
                            incompatibleWithManual = true;
                            break;
                        }
                        if (isCap && (!other.sweep.quadrangleSource || other.sweep.sourceSize > request.lenMax)) {
                            incompatibleWithManual = true;
                            break;
                        }
                    }
                    if (incompatibleWithManual) break;
                }
                if (incompatibleWithManual) {
                    lastReason = QStringLiteral("与相邻手动扫掠任务的端面或方向冲突。");
                    continue;
                }

                detail::SweepOption opt;
                opt.sourceFace = src;
                opt.targetFace = dst;
                opt.distance = distance;
                opt.baseScore = candScore + (mappedFaceSet.contains(src) ? 50.0 : 0.0) + (reverse ? -0.1 : 0.0);
                opt.plannedSourceSize = srcSize;
                opt.plannedLayers = std::max(1, int(layers));
                opt.generalSweep = isGeneral;
                opt.rotationalSweep = isRotational;
                opt.curvedPathSweep = isCurvedPath;
                opt.rotationAngleDeg = rotAngleDeg;
                opt.planarSource = candidate.value(QStringLiteral("sourcePlanar"), true).toBool();
                opt.direction = dir;
                opt.verticalEdges = vertical;
                opt.verticalEdgeDivs = std::move(splitEdgeDivs);
                opt.hasSplitVertical = useSplitChains;
                opt.hardFixedLayers = fixedLayers;
                opt.minChainLayers = minChainLayers;
                opt.hardEdgeDivs = std::move(hardEdgeDivs);
                st.sweepOptions.push_back(std::move(opt));
            }
        }
        st.reason = lastReason;
        if (!st.sweepOptions.isEmpty())
            sweepCandidateIds.push_back(id);
        else if (required == SmeshMeshOptions::Inherit && SmeshSweepAnalysis::isRadialShellCandidate(solids(id), &st.radialThickness))
            st.isRadialPrism = true;
    }

    auto optionsCompatible = [&](int idA, const detail::SweepOption& a, int idB, const detail::SweepOption& b) -> bool {
        // Check shared faces between idA and idB.
        const auto& stA = states[idA];
        for (int f = 1; f <= stA.localFaces.Extent(); ++f) {
            const int gFace = faces.FindIndex(stA.localFaces(f));
            const auto& adj = owners.FindFromKey(faces(gFace));
            bool sharesB = false;
            for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                if (solids.FindIndex(it.Value()) == idB) { sharesB = true; break; }
            }
            if (!sharesB) continue;
            const bool aCap = (gFace == a.sourceFace || gFace == a.targetFace);
            const bool bCap = (gFace == b.sourceFace || gFace == b.targetFace);
            if (aCap != bCap) return false;
            if (!aCap && QVector3D::dotProduct(a.direction, b.direction) < 0.70) return false;
            if (aCap && gFace == a.targetFace && gFace == b.targetFace) return false;
        }
        // Check shared vertical layer edges ONLY against genuine hard constraints:
        // Fixed vs Recommended and Recommended vs Recommended stay compatible so HiGHS #2 can unify them.
        auto hardDivOnEdge = [](const detail::SweepOption& opt, int edgeId) -> int {
            if (opt.hardEdgeDivs.contains(edgeId))
                return opt.hardEdgeDivs.value(edgeId);
            if (!opt.hasSplitVertical && opt.hardFixedLayers > 0)
                return opt.hardFixedLayers;
            return 0;
        };
        QSet<int> bVert(b.verticalEdges.begin(), b.verticalEdges.end());
        for (int e : a.verticalEdges) {
            if (!bVert.contains(e))
                continue;
            const int hA = hardDivOnEdge(a, e);
            const int hB = hardDivOnEdge(b, e);
            if (hA > 0 && hB > 0) {
                if (hA != hB)
                    return false;
            } else if (hA > 0) {
                if (!b.hasSplitVertical && hA < b.minChainLayers)
                    return false;
            } else if (hB > 0) {
                if (!a.hasSplitVertical && hB < a.minChainLayers)
                    return false;
            }
        }
        return true;
    };

    // HiGHS 0-1 MIP Sweep Coordination (#1) + HiGHS Global Interval Assignment (#2) feedback loop.
    QHash<int, detail::SweepOption> chosenSweepOpts;
    if (!sweepCandidateIds.isEmpty() && !cancelled()) {
        std::vector<SmeshSweepMipSolver::SweepMipSolid> mipSolids;
        mipSolids.reserve(std::size_t(sweepCandidateIds.size()));
        QHash<int, int> solidIdToMipIdx;
        QHash<int, double> solidVolumes;
        for (int id : sweepCandidateIds) {
            SmeshSweepMipSolver::SweepMipSolid ms;
            ms.solidId = id;
            ms.required = (input.requiredMethods.value(id, SmeshMeshOptions::Inherit) == SmeshMeshOptions::AutoSweep);
            GProp_GProps vProps;
            BRepGProp::VolumeProperties(solids(id), vProps);
            const double vol = std::abs(vProps.Mass());
            ms.volume = (std::isfinite(vol) && vol > 0.0) ? vol : 1.0;
            solidVolumes.insert(id, ms.volume);

            const auto& opts = states[id].sweepOptions;
            for (const auto& opt : opts) {
                SmeshSweepMipSolver::SweepMipOption mo;
                mo.sourceFace = opt.sourceFace;
                mo.targetFace = opt.targetFace;
                mo.baseScore = opt.baseScore;
                mo.direction = opt.direction;
                ms.options.push_back(mo);
            }
            if (!ms.options.empty()) {
                solidIdToMipIdx.insert(id, int(mipSolids.size()));
                mipSolids.push_back(std::move(ms));
            }
        }

        std::vector<SmeshSweepMipSolver::SweepMipConflict> conflicts;
        std::vector<SmeshSweepMipSolver::SweepMipAlignment> alignments;
        std::map<int, std::vector<int>> sweepsByVertEdge;
        for (int i = 0; i < int(mipSolids.size()); ++i) {
            const int id = mipSolids[std::size_t(i)].solidId;
            for (const auto& opt : states[id].sweepOptions) {
                for (int e : opt.verticalEdges)
                    sweepsByVertEdge[e].push_back(i);
            }
        }
        for (int i = 0; i < int(mipSolids.size()); ++i) {
            const int idA = mipSolids[std::size_t(i)].solidId;
            QSet<int> coupledB;
            for (int nb : states[idA].neighborSolids) {
                const int j = solidIdToMipIdx.value(nb, -1);
                if (j > i) coupledB.insert(j);
            }
            for (const auto& opt : states[idA].sweepOptions) {
                for (int e : opt.verticalEdges) {
                    const auto it = sweepsByVertEdge.find(e);
                    if (it == sweepsByVertEdge.end()) continue;
                    for (int j : it->second) {
                        if (j > i) coupledB.insert(j);
                    }
                }
            }
            for (int j : coupledB) {
                const int idB = mipSolids[std::size_t(j)].solidId;
                const auto& optsA = states[idA].sweepOptions;
                const auto& optsB = states[idB].sweepOptions;
                const bool faceNeighbors = states[idA].neighborSolids.contains(idB);
                for (int oA = 0; oA < optsA.size(); ++oA) {
                    for (int oB = 0; oB < optsB.size(); ++oB) {
                        if (!optionsCompatible(idA, optsA[oA], idB, optsB[oB])) {
                            conflicts.push_back({i, oA, j, oB});
                        } else if (faceNeighbors) {
                            const double dot = std::abs(double(QVector3D::dotProduct(optsA[oA].direction, optsB[oB].direction)));
                            alignments.push_back({i, oA, j, oB, dot});
                        }
                    }
                }
            }
        }

        struct IntervalBuildData
        {
            std::map<int, int> edgeToLocal;
            std::vector<int> localToEdge;
            detail::UnionFind vertUf;
            std::map<int, int> rootToVarId;
            std::vector<SmeshIntervalSolver::IntervalVariable> ivVars;
            std::vector<SmeshIntervalSolver::IntervalSumConstraint> sumConstraints;
            QHash<int, int> splitTotalVarBySolid;
            std::set<int> conflictVarIds;
            bool hasHardConflict = false;
        };

        auto buildIntervalProblem = [&](const QList<int>& activeIds) -> IntervalBuildData {
            IntervalBuildData bd;
            std::set<int> allVertEdgeIds;
            for (int id : activeIds) {
                for (int e : chosenSweepOpts.value(id).verticalEdges)
                    allVertEdgeIds.insert(e);
            }
            if (allVertEdgeIds.empty())
                return bd;

            for (int e : allVertEdgeIds) {
                bd.edgeToLocal[e] = int(bd.localToEdge.size());
                bd.localToEdge.push_back(e);
            }
            bd.vertUf = detail::UnionFind(int(bd.localToEdge.size()));
            for (int id : activeIds) {
                const auto& opt = chosenSweepOpts.value(id);
                if (opt.hasSplitVertical || opt.verticalEdges.size() < 2)
                    continue;
                const int r0 = bd.edgeToLocal[opt.verticalEdges.first()];
                for (int k = 1; k < opt.verticalEdges.size(); ++k)
                    bd.vertUf.unite(r0, bd.edgeToLocal[opt.verticalEdges[k]]);
            }

            std::map<int, std::vector<int>> rootEdges;
            for (int li = 0; li < int(bd.localToEdge.size()); ++li)
                rootEdges[bd.vertUf.find(li)].push_back(bd.localToEdge[std::size_t(li)]);

            std::map<int, std::vector<int>> edgeTargetLayers;
            QSet<int> hardSplitPartRoots;
            for (int id : activeIds) {
                const auto& opt = chosenSweepOpts.value(id);
                for (int e : opt.verticalEdges) {
                    edgeTargetLayers[e].push_back(opt.verticalEdgeDivs.value(e, opt.plannedLayers));
                    if (opt.hasSplitVertical && opt.hardFixedLayers > 0) {
                        const auto eIt = bd.edgeToLocal.find(e);
                        if (eIt != bd.edgeToLocal.end())
                            hardSplitPartRoots.insert(bd.vertUf.find(eIt->second));
                    }
                }
            }

            for (const auto& kv : rootEdges) {
                SmeshIntervalSolver::IntervalVariable var;
                var.id = int(bd.ivVars.size());
                var.lowerBound = 1;
                var.upperBound = maximumLayers;
                int fixedVal = -1;
                int ifaceLower = 1;
                bool conflictFixed = false;
                double sumTarget = 0.0;
                int cntTarget = 0;
                for (int e : kv.second) {
                    if (e >= 1 && e <= edges.Extent())
                        ifaceLower = std::max(ifaceLower, globalEdgeMinInterfaceDiv[std::size_t(e)]);
                    bool edgeConflict = false;
                    const int fv = hardPrescribedEdgeDiv(e, edgeConflict);
                    if (edgeConflict)
                        conflictFixed = true;
                    if (fv > 0) {
                        if (fixedVal < 0) fixedVal = fv;
                        else if (fixedVal != fv) conflictFixed = true;
                    }
                    for (int tl : edgeTargetLayers[e]) {
                        sumTarget += double(std::max(1, tl));
                        ++cntTarget;
                    }
                }
                if (conflictFixed) {
                    // Never relax conflicting hard constraints! Keep hard constraint conflict flagged
                    // so feedback cuts / fallback resolve it explicitly.
                    bd.hasHardConflict = true;
                    bd.conflictVarIds.insert(var.id);
                    var.fixed = true;
                    var.target = double(std::max(1, fixedVal));
                } else if (fixedVal > 0) {
                    var.fixed = true;
                    var.target = double(fixedVal);
                } else {
                    if (!hardSplitPartRoots.contains(kv.first) && ifaceLower > 1)
                        var.lowerBound = std::min(maximumLayers, std::max(var.lowerBound, ifaceLower));
                    const double avgT = (cntTarget > 0) ? (sumTarget / double(cntTarget)) : 1.0;
                    var.target = std::max(avgT, double(var.lowerBound));
                }
                bd.rootToVarId[kv.first] = var.id;
                bd.ivVars.push_back(var);
            }

            for (int id : activeIds) {
                const auto& opt = chosenSweepOpts.value(id);
                if (!opt.hasSplitVertical)
                    continue;
                const auto chainInfo = detail::extractVerticalChains(
                    solids(id), faces(opt.sourceFace), faces(opt.targetFace), edges);
                if (!chainInfo.clean || chainInfo.chains.isEmpty())
                    continue;
                int maxChainEdges = 1;
                int chainIfaceMin = 1;
                for (const auto& ch : chainInfo.chains) {
                    maxChainEdges = std::max(maxChainEdges, int(ch.size()));
                    if (opt.hardFixedLayers <= 0 && !input.solidSurfaceSizeCap.isEmpty()) {
                        int chSum = 0;
                        for (int e : ch) {
                            const int hd = opt.hardEdgeDivs.value(e, 0);
                            if (hd > 0) {
                                chSum += hd;
                            } else {
                                chSum += (e >= 1 && e <= edges.Extent())
                                    ? std::max(1, globalEdgeMinInterfaceDiv[std::size_t(e)])
                                    : 1;
                            }
                        }
                        chainIfaceMin = std::max(chainIfaceMin, chSum);
                    }
                }
                SmeshIntervalSolver::IntervalVariable totalVar;
                totalVar.id = int(bd.ivVars.size());
                totalVar.lowerBound = std::min(maximumLayers, std::max({opt.minChainLayers, maxChainEdges, chainIfaceMin}));
                totalVar.upperBound = maximumLayers;
                totalVar.target = double(std::max(totalVar.lowerBound, opt.plannedLayers));
                if (opt.hardFixedLayers > 0) {
                    totalVar.fixed = true;
                    totalVar.target = double(opt.hardFixedLayers);
                    if (opt.hardFixedLayers < totalVar.lowerBound || opt.hardFixedLayers > totalVar.upperBound) {
                        bd.hasHardConflict = true;
                        bd.conflictVarIds.insert(totalVar.id);
                    }
                }
                bd.splitTotalVarBySolid.insert(id, totalVar.id);
                bd.ivVars.push_back(totalVar);
                for (const auto& ch : chainInfo.chains) {
                    SmeshIntervalSolver::IntervalSumConstraint sc;
                    sc.totalVarId = totalVar.id;
                    for (int e : ch) {
                        const auto eIt = bd.edgeToLocal.find(e);
                        if (eIt != bd.edgeToLocal.end())
                            sc.partVarIds.push_back(bd.rootToVarId[bd.vertUf.find(eIt->second)]);
                    }
                    if (!sc.partVarIds.empty())
                        bd.sumConstraints.push_back(std::move(sc));
                }
            }
            return bd;
        };

        auto applyIntervalSolution = [&](const QList<int>& activeIds,
                                           const IntervalBuildData& bd,
                                           const SmeshIntervalSolver::IntervalResult& ivRes) {
            if (!ivRes.solved || int(ivRes.values.size()) != int(bd.ivVars.size()))
                return;
            for (int id : activeIds) {
                auto opt = chosenSweepOpts.value(id);
                if (opt.verticalEdges.isEmpty())
                    continue;
                if (!opt.hasSplitVertical) {
                    const int li = bd.edgeToLocal.at(opt.verticalEdges.first());
                    const int varId = bd.rootToVarId.at(bd.vertUf.find(li));
                    const int unified = ivRes.values[std::size_t(varId)];
                    if (unified >= 1 && unified <= maximumLayers)
                        opt.plannedLayers = unified;
                } else {
                    for (int e : opt.verticalEdges) {
                        const int li = bd.edgeToLocal.at(e);
                        const int varId = bd.rootToVarId.at(bd.vertUf.find(li));
                        opt.verticalEdgeDivs[e] = ivRes.values[std::size_t(varId)];
                    }
                    if (bd.splitTotalVarBySolid.contains(id)) {
                        const int tot = ivRes.values[std::size_t(bd.splitTotalVarBySolid.value(id))];
                        if (tot >= 1 && tot <= maximumLayers)
                            opt.plannedLayers = tot;
                    }
                }
                chosenSweepOpts[id] = opt;
            }
        };

        auto lowestPriorityFirst = [&](int a, int b) {
            const bool ra = (input.requiredMethods.value(a, SmeshMeshOptions::Inherit) == SmeshMeshOptions::AutoSweep);
            const bool rb = (input.requiredMethods.value(b, SmeshMeshOptions::Inherit) == SmeshMeshOptions::AutoSweep);
            if (ra != rb) return !ra && rb;
            const double va = solidVolumes.value(a, 1.0);
            const double vb = solidVolumes.value(b, 1.0);
            if (std::abs(va - vb) > 1.0e-12) return va < vb;
            return a > b;
        };

        auto findConflictingSolidGroups = [&](const QList<int>& activeIds,
                                              const IntervalBuildData& bd) -> QVector<QList<int>> {
            const int nVars = int(bd.ivVars.size());
            if (nVars <= 0)
                return {};
            detail::UnionFind varUf(nVars);
            std::vector<bool> compHasSumOrFixed(std::size_t(nVars), false);
            for (const auto& sc : bd.sumConstraints) {
                if (sc.totalVarId < 0 || sc.totalVarId >= nVars)
                    continue;
                compHasSumOrFixed[std::size_t(sc.totalVarId)] = true;
                for (int pid : sc.partVarIds) {
                    if (pid >= 0 && pid < nVars) {
                        varUf.unite(sc.totalVarId, pid);
                        compHasSumOrFixed[std::size_t(pid)] = true;
                    }
                }
            }
            for (int v = 0; v < nVars; ++v) {
                if (bd.ivVars[std::size_t(v)].fixed)
                    compHasSumOrFixed[std::size_t(v)] = true;
            }
            std::set<int> brokenCompRoots;
            for (int vid : bd.conflictVarIds)
                brokenCompRoots.insert(varUf.find(vid));

            // Always inspect every variable component not yet flagged so independent infeasible
            // components (e.g. a sumConstraint conflict alongside an explicit hard conflict) are found too.
            std::map<int, std::vector<int>> compVars;
            for (int v = 0; v < nVars; ++v)
                compVars[varUf.find(v)].push_back(v);
            for (const auto& kv : compVars) {
                if (cancelled() || elapsed.elapsed() >= planBudgetMs)
                    break;
                if (brokenCompRoots.count(kv.first))
                    continue;
                bool interesting = false;
                for (int v : kv.second) {
                    if (compHasSumOrFixed[std::size_t(v)]) { interesting = true; break; }
                }
                if (!interesting) continue;
                std::map<int, int> localVarMap;
                std::vector<SmeshIntervalSolver::IntervalVariable> subVars;
                for (int v : kv.second) {
                    localVarMap[v] = int(subVars.size());
                    SmeshIntervalSolver::IntervalVariable sv = bd.ivVars[std::size_t(v)];
                    sv.id = int(subVars.size());
                    subVars.push_back(sv);
                }
                std::vector<SmeshIntervalSolver::IntervalSumConstraint> subSum;
                for (const auto& sc : bd.sumConstraints) {
                    if (!localVarMap.count(sc.totalVarId)) continue;
                    SmeshIntervalSolver::IntervalSumConstraint ssc;
                    ssc.totalVarId = localVarMap[sc.totalVarId];
                    for (int pid : sc.partVarIds) {
                        if (localVarMap.count(pid))
                            ssc.partVarIds.push_back(localVarMap[pid]);
                    }
                    if (!ssc.partVarIds.empty())
                        subSum.push_back(std::move(ssc));
                }
                const double subSec = std::max(0.02, std::min(0.10, double(planBudgetMs - elapsed.elapsed()) * 0.001));
                const auto subRes = SmeshIntervalSolver::solve(subVars, subSum, subSec);
                if (!subRes.solved && subRes.status == SmeshIntervalSolver::IntervalStatus::Infeasible)
                    brokenCompRoots.insert(kv.first);
            }

            std::map<int, QList<int>> solidsByBrokenRoot;
            for (int id : activeIds) {
                std::set<int> touchedRoots;
                if (bd.splitTotalVarBySolid.contains(id)) {
                    const int r = varUf.find(bd.splitTotalVarBySolid.value(id));
                    if (brokenCompRoots.count(r))
                        touchedRoots.insert(r);
                }
                const auto& opt = chosenSweepOpts.value(id);
                for (int e : opt.verticalEdges) {
                    const auto eIt = bd.edgeToLocal.find(e);
                    if (eIt == bd.edgeToLocal.end()) continue;
                    const int vid = bd.rootToVarId.at(bd.vertUf.find(eIt->second));
                    const int r = varUf.find(vid);
                    if (brokenCompRoots.count(r))
                        touchedRoots.insert(r);
                }
                for (int r : touchedRoots)
                    solidsByBrokenRoot[r].push_back(id);
            }
            QVector<QList<int>> groups;
            groups.reserve(int(solidsByBrokenRoot.size()));
            for (auto& kv : solidsByBrokenRoot) {
                std::sort(kv.second.begin(), kv.second.end());
                groups.push_back(std::move(kv.second));
            }
            return groups;
        };

        auto currentIntervalsValid = [&](const QList<int>& activeIds) -> bool {
            QHash<int, int> assignedEdgeDiv;
            for (int id : activeIds) {
                const auto& opt = chosenSweepOpts.value(id);
                if (opt.plannedLayers < std::max(1, opt.minChainLayers) || opt.plannedLayers > maximumLayers)
                    return false;
                if (opt.hardFixedLayers > 0 && opt.plannedLayers != opt.hardFixedLayers)
                    return false;
                for (int e : opt.verticalEdges) {
                    bool eConflict = false;
                    (void)hardPrescribedEdgeDiv(e, eConflict);
                    if (eConflict)
                        return false;
                }
                if (!opt.hasSplitVertical) {
                    for (int e : opt.verticalEdges) {
                        bool eConflict = false;
                        const int hd = std::max(opt.hardEdgeDivs.value(e, 0), hardPrescribedEdgeDiv(e, eConflict));
                        if (eConflict || (hd > 0 && hd != opt.plannedLayers))
                            return false;
                        if (assignedEdgeDiv.contains(e) && assignedEdgeDiv.value(e) != opt.plannedLayers)
                            return false;
                        assignedEdgeDiv.insert(e, opt.plannedLayers);
                    }
                } else {
                    const auto chainInfo = detail::extractVerticalChains(
                        solids(id), faces(opt.sourceFace), faces(opt.targetFace), edges);
                    if (!chainInfo.clean || chainInfo.chains.isEmpty())
                        return false;
                    for (const auto& ch : chainInfo.chains) {
                        int sum = 0;
                        for (int e : ch) {
                            const int d = opt.verticalEdgeDivs.value(e, 0);
                            bool eConflict = false;
                            const int hd = std::max(opt.hardEdgeDivs.value(e, 0), hardPrescribedEdgeDiv(e, eConflict));
                            if (eConflict || d < 1 || d > maximumLayers || (hd > 0 && hd != d))
                                return false;
                            if (assignedEdgeDiv.contains(e) && assignedEdgeDiv.value(e) != d)
                                return false;
                            assignedEdgeDiv.insert(e, d);
                            sum += d;
                        }
                        if (sum != opt.plannedLayers)
                            return false;
                    }
                }
            }
            return true;
        };

        constexpr int kMaxCoordRounds = 4;
        std::vector<SmeshSweepMipSolver::SweepMipNoGoodCut> extraNoGoodCuts;
        std::set<SmeshSweepMipSolver::SweepMipNoGoodCut> seenNoGoodCuts;
        QHash<int, QString> initialReasons;
        for (int id : sweepCandidateIds)
            initialReasons.insert(id, states[id].reason);

        for (int round = 0; round < kMaxCoordRounds && !cancelled(); ++round) {
            chosenSweepOpts.clear();
            for (int id : sweepCandidateIds) {
                states[id].committedSweep = false;
                states[id].reason = initialReasons.value(id);
            }

            const double remBudgetSec = std::max(0.25, double(planBudgetMs - elapsed.elapsed()) * 0.001);
            const auto mipRes = SmeshSweepMipSolver::solve(
                mipSolids, conflicts, alignments, 0.25, std::min(2.0, remBudgetSec), extraNoGoodCuts, cancelled);
            report.sweepMipComponentsSolved = mipRes.componentsSolved;
            report.sweepMipHighsComponents = mipRes.mipComponents;
            report.sweepMipOptimalComponents = mipRes.optimalComponents;
            report.sweepMipTimeLimitComponents = mipRes.timeLimitComponents;
            report.sweepMipGreedyFallbackComponents = mipRes.greedyFallbackComponents;
            report.sweepMipCycleCutsAdded += mipRes.cycleCutsAdded;
            report.sweepMipUsedHighs |= mipRes.usedHighs;
            report.intervalCoordinationRounds = round + 1;

            QHash<int, int> chosenOptIdxBySolid;
            for (const auto& kv : mipRes.chosenOptionBySolidId) {
                const int id = kv.first;
                const int optIdx = kv.second;
                if (optIdx < 0 || optIdx >= states[id].sweepOptions.size())
                    continue;
                chosenOptIdxBySolid.insert(id, optIdx);
                chosenSweepOpts.insert(id, states[id].sweepOptions[optIdx]);
                states[id].committedSweep = true;
            }

            QList<int> sweepIds = chosenSweepOpts.keys();
            std::sort(sweepIds.begin(), sweepIds.end());

            // Unify sourceSize along connected Prism_3D sweep chains (cap-to-cap connections).
            if (!sweepIds.isEmpty()) {
                detail::UnionFind chainUf(nSolids);
                for (int idA : sweepIds) {
                    const auto& optA = chosenSweepOpts.value(idA);
                    for (int idB : sweepIds) {
                        if (idA >= idB) continue;
                        const auto& optB = chosenSweepOpts.value(idB);
                        if (optA.sourceFace == optB.targetFace || optA.targetFace == optB.sourceFace)
                            chainUf.unite(idA, idB);
                    }
                }
                QHash<int, double> chainMinSize;
                for (int id : sweepIds) {
                    const int r = chainUf.find(id);
                    const double sz = chosenSweepOpts.value(id).plannedSourceSize;
                    chainMinSize[r] = chainMinSize.contains(r) ? std::min(chainMinSize.value(r), sz) : sz;
                }
                for (int id : sweepIds) {
                    auto opt = chosenSweepOpts.value(id);
                    const double unifiedSize = chainMinSize.value(chainUf.find(id), opt.plannedSourceSize);
                    if (unifiedSize < opt.plannedSourceSize) {
                        opt.plannedSourceSize = unifiedSize;
                        // Adjust target layers ONLY if no hard edge/layer constraint exists.
                        if (opt.hardFixedLayers <= 0 && opt.hardEdgeDivs.isEmpty() && !opt.hasSplitVertical) {
                            const int newLayers = std::max(1, int(std::ceil(opt.distance / unifiedSize)));
                            if (newLayers <= maximumLayers)
                                opt.plannedLayers = newLayers;
                        }
                        chosenSweepOpts[id] = opt;
                    }
                }
            }

            if (sweepIds.isEmpty()) {
                report.intervalSolverUsedHighs = true;
                report.intervalSolverOptimal = true;
                break;
            }

            IntervalBuildData bd = buildIntervalProblem(sweepIds);
            SmeshIntervalSolver::IntervalResult ivRes;
            if (bd.hasHardConflict) {
                ivRes.status = SmeshIntervalSolver::IntervalStatus::Infeasible;
            } else {
                ivRes = SmeshIntervalSolver::solve(bd.ivVars, bd.sumConstraints, 0.20);
                if (ivRes.status == SmeshIntervalSolver::IntervalStatus::TimeLimit &&
                    elapsed.elapsed() + 900 < planBudgetMs) {
                    ivRes = SmeshIntervalSolver::solve(bd.ivVars, bd.sumConstraints, 0.80);
                }
            }

            if (!bd.hasHardConflict && ivRes.solved) {
                report.intervalSolverUsedHighs = ivRes.usedHighs;
                report.intervalSolverOptimal = ivRes.optimal;
                applyIntervalSolution(sweepIds, bd, ivRes);
                break;
            }

            if (!bd.hasHardConflict && ivRes.status == SmeshIntervalSolver::IntervalStatus::TimeLimit) {
                report.intervalSolverUsedHighs = ivRes.usedHighs;
                report.intervalSolverOptimal = false;
                if (currentIntervalsValid(sweepIds))
                    break;
                // TimeLimit without a valid initial assignment: drop smallest non-required coupled sweep solid(s).
                QList<int> dropOrder = sweepIds;
                std::sort(dropOrder.begin(), dropOrder.end(), lowestPriorityFirst);
                QList<int> surviving = sweepIds;
                for (int dropId : dropOrder) {
                    if (cancelled() || elapsed.elapsed() >= planBudgetMs)
                        break;
                    surviving.removeOne(dropId);
                    chosenSweepOpts.remove(dropId);
                    states[dropId].committedSweep = false;
                    states[dropId].reason = QStringLiteral("边分段整数协调超时且初始分段不兼容，已局部降级为四面体。");
                    IntervalBuildData sbd = buildIntervalProblem(surviving);
                    if (!sbd.hasHardConflict) {
                        const double subSec = std::max(0.02, std::min(0.30, double(planBudgetMs - elapsed.elapsed()) * 0.001));
                        const auto sres = SmeshIntervalSolver::solve(sbd.ivVars, sbd.sumConstraints, subSec);
                        if (sres.solved) {
                            report.intervalSolverUsedHighs = sres.usedHighs;
                            report.intervalSolverOptimal = sres.optimal;
                            applyIntervalSolution(surviving, sbd, sres);
                            break;
                        }
                    }
                }
                break;
            }

            // Hard conflict, mathematical infeasibility, or solver error in Interval Assignment.
            if (bd.hasHardConflict || ivRes.status == SmeshIntervalSolver::IntervalStatus::Infeasible)
                ++report.intervalHardConflictsResolved;

            const QVector<QList<int>> conflictGroups = findConflictingSolidGroups(sweepIds, bd);
            if (round + 1 < kMaxCoordRounds && !conflictGroups.isEmpty() &&
                !cancelled() && elapsed.elapsed() < planBudgetMs) {
                bool addedCut = false;
                for (const QList<int>& grp : conflictGroups) {
                    SmeshSweepMipSolver::SweepMipNoGoodCut cut;
                    for (int sid : grp) {
                        if (solidIdToMipIdx.contains(sid) && chosenOptIdxBySolid.contains(sid))
                            cut.emplace_back(solidIdToMipIdx.value(sid), chosenOptIdxBySolid.value(sid));
                    }
                    std::sort(cut.begin(), cut.end());
                    if (!cut.empty() && seenNoGoodCuts.insert(cut).second) {
                        extraNoGoodCuts.push_back(std::move(cut));
                        addedCut = true;
                    }
                }
                if (addedCut)
                    continue;
            }

            // Final fallback: independently degrade lowest-priority solid from EVERY broken group
            // until all remaining sweeps solve cleanly and pass invariant validation.
            QList<int> surviving = sweepIds;
            while (!surviving.isEmpty() && !cancelled()) {
                IntervalBuildData sbd = buildIntervalProblem(surviving);
                if (!sbd.hasHardConflict) {
                    const double subSec = std::max(0.02, std::min(0.25, double(planBudgetMs - elapsed.elapsed()) * 0.001));
                    const auto sres = SmeshIntervalSolver::solve(sbd.ivVars, sbd.sumConstraints, subSec);
                    if (sres.solved) {
                        report.intervalSolverUsedHighs = sres.usedHighs;
                        report.intervalSolverOptimal = sres.optimal;
                        applyIntervalSolution(surviving, sbd, sres);
                        if (currentIntervalsValid(surviving))
                            break;
                    }
                }
                if (elapsed.elapsed() >= planBudgetMs)
                    break;
                QVector<QList<int>> groups = findConflictingSolidGroups(surviving, sbd);
                if (groups.isEmpty())
                    groups.push_back(surviving);
                bool droppedAny = false;
                for (const QList<int>& grp : groups) {
                    if (grp.isEmpty())
                        continue;
                    QList<int> ordered = grp;
                    std::sort(ordered.begin(), ordered.end(), lowestPriorityFirst);
                    const int dropId = ordered.front();
                    if (surviving.removeOne(dropId)) {
                        chosenSweepOpts.remove(dropId);
                        states[dropId].committedSweep = false;
                        states[dropId].reason = QStringLiteral("共享边固定分段硬约束冲突，无法协调一致扫掠层数，已降级为四面体。");
                        droppedAny = true;
                    }
                }
                if (!droppedAny)
                    break;
            }
            break;
        }

        // Unconditional final validity guard: never emit uncoordinated/inconsistent sweep intervals to SMESH.
        QList<int> finalSweepIds = chosenSweepOpts.keys();
        std::sort(finalSweepIds.begin(), finalSweepIds.end());
        while (!finalSweepIds.isEmpty() && !currentIntervalsValid(finalSweepIds)) {
            if (cancelled()) {
                for (int sid : finalSweepIds) {
                    chosenSweepOpts.remove(sid);
                    states[sid].committedSweep = false;
                    states[sid].reason = QStringLiteral("网格规划已取消。");
                }
                break;
            }
            IntervalBuildData gbd = buildIntervalProblem(finalSweepIds);
            if (!gbd.hasHardConflict) {
                const double subSec = std::max(0.02, std::min(0.25, double(planBudgetMs - elapsed.elapsed()) * 0.001));
                const auto gres = SmeshIntervalSolver::solve(gbd.ivVars, gbd.sumConstraints, subSec);
                if (gres.solved) {
                    report.intervalSolverUsedHighs = gres.usedHighs;
                    report.intervalSolverOptimal = gres.optimal;
                    applyIntervalSolution(finalSweepIds, gbd, gres);
                    if (currentIntervalsValid(finalSweepIds))
                        break;
                }
            }
            QVector<QList<int>> groups = findConflictingSolidGroups(finalSweepIds, gbd);
            if (groups.isEmpty())
                groups.push_back(finalSweepIds);
            bool droppedAny = false;
            for (const QList<int>& grp : groups) {
                if (grp.isEmpty())
                    continue;
                QList<int> ordered = grp;
                std::sort(ordered.begin(), ordered.end(), lowestPriorityFirst);
                const int dropId = ordered.front();
                if (finalSweepIds.removeOne(dropId)) {
                    chosenSweepOpts.remove(dropId);
                    states[dropId].committedSweep = false;
                    if (states[dropId].reason.isEmpty() || states[dropId].reason == initialReasons.value(dropId))
                        states[dropId].reason = QStringLiteral("最终分段合法性校验未通过，已安全降级为四面体。");
                    droppedAny = true;
                }
            }
            if (!droppedAny)
                break;
            if (!finalSweepIds.isEmpty() && !cancelled()) {
                IntervalBuildData sbd = buildIntervalProblem(finalSweepIds);
                if (!sbd.hasHardConflict) {
                    const double subSec = std::max(0.02, std::min(0.25, double(planBudgetMs - elapsed.elapsed()) * 0.001));
                    const auto sres = SmeshIntervalSolver::solve(sbd.ivVars, sbd.sumConstraints, subSec);
                    if (sres.solved) {
                        report.intervalSolverUsedHighs = sres.usedHighs;
                        report.intervalSolverOptimal = sres.optimal;
                        applyIntervalSolution(finalSweepIds, sbd, sres);
                    }
                }
            }
        }

        for (const auto& ms : mipSolids) {
            if (!chosenSweepOpts.contains(ms.solidId) && states[ms.solidId].reason.isEmpty())
                states[ms.solidId].reason = QStringLiteral("与相邻已规划扫掠/映射体的方向、端面或层数冲突，无法兼容扫掠。");
        }
    }

    // Finalize regions and output sweep requests in original solid index order.
    for (int id = 1; id <= nSolids; ++id) {
        const SolidState& st = states[id];
        SmeshAutoRegion row;
        row.regionId = input.regionIds.value(id, id);
        row.solidIndex = id;

        if (st.isManualSweep) {
            row.method = SmeshAutoMethod::ManualSweep;
            row.reason = st.reason;
        } else if (st.blocked) {
            row.method = st.finalMethod;
            row.reason = st.reason;
        } else if (st.committedMapped) {
            row.method = SmeshAutoMethod::MappedHex;
            row.reason = st.reason;
            CaeSMESHSweepRequest mappedReq{};
            mappedReq.volumeShapeIndex = id;
            mappedReq.sourceShapeIndex = 0;
            mappedReq.targetShapeIndex = 0;
            mappedReq.layers = 1;
            mappedReq.sourceSize = st.desiredSize;
            mappedReq.quadrangleSource = 2;
            mappedReq.tolerance = request.tolerance;
            sweeps.push_back(mappedReq);
        } else if (st.committedSweep) {
            const auto& opt = chosenSweepOpts.value(id);
            row.method = SmeshAutoMethod::Sweep;
            row.reason = opt.curvedPathSweep
                ? QStringLiteral("识别为沿曲线路径扫掠域（路径长 %1，预计 %2 层）。").arg(opt.distance, 0, 'f', 2).arg(opt.plannedLayers)
                : (opt.rotationalSweep
                    ? QStringLiteral("识别为旋转扫掠域（约 %1°，预计 %2 层）。").arg(qRound(opt.rotationAngleDeg)).arg(opt.plannedLayers)
                    : (opt.generalSweep
                        ? QStringLiteral("识别为变截面/倾斜端面扫掠域，预计 %1 层。").arg(opt.plannedLayers)
                        : QStringLiteral("找到匹配端面，预计 %1 层。").arg(opt.plannedLayers)));
            CaeSMESHSweepRequest sweepReq{};
            sweepReq.volumeShapeIndex = id;
            sweepReq.sourceShapeIndex = opt.sourceFace;
            sweepReq.targetShapeIndex = opt.targetFace;
            sweepReq.layers = opt.plannedLayers;
            sweepReq.sourceSize = opt.plannedSourceSize;
            sweepReq.quadrangleSource = 1;
            sweepReq.tolerance = request.tolerance;
            sweeps.push_back(sweepReq);
            if (plannedEdgeSegments && opt.hasSplitVertical) {
                for (auto itDiv = opt.verticalEdgeDivs.constBegin(); itDiv != opt.verticalEdgeDivs.constEnd(); ++itDiv) {
                    if (!plannedEdgeSegments->contains(itDiv.key()))
                        plannedEdgeSegments->insert(itDiv.key(), {itDiv.value(), 1.0});
                }
            }
        } else if (st.isRadialPrism) {
            row.method = SmeshAutoMethod::RadialPrism;
            const double thick = st.radialThickness > 1.0e-9 ? st.radialThickness : st.desiredSize;
            const int layers = std::clamp(int(std::ceil(thick / st.desiredSize)), 1, maximumLayers);
            row.reason = QStringLiteral("识别为嵌套壳径向扫掠域（RadialPrism_3D），预计 %1 层。").arg(layers);
            CaeSMESHSweepRequest radialReq{};
            radialReq.volumeShapeIndex = id;
            radialReq.sourceShapeIndex = 0;
            radialReq.targetShapeIndex = 0;
            radialReq.layers = layers;
            radialReq.sourceSize = st.desiredSize;
            radialReq.quadrangleSource = 3;
            radialReq.tolerance = request.tolerance;
            sweeps.push_back(radialReq);
        } else {
            row.method = request.allowTetFallback ? SmeshAutoMethod::Tetrahedron : SmeshAutoMethod::NeedsInput;
            row.reason = st.reason.isEmpty()
                ? (request.allowTetFallback ? QStringLiteral("未找到兼容的扫掠方向，将按四面体划分。")
                                            : QStringLiteral("未找到兼容的扫掠方向。")) : st.reason;
            report.executable &= request.allowTetFallback;
        }
        const int required = input.requiredMethods.value(id, SmeshMeshOptions::Inherit);
        row.requiredMethod = (required >= SmeshMeshOptions::MappedHex);
        const bool methodMatches = required == SmeshMeshOptions::Inherit ||
            (required == SmeshMeshOptions::MappedHex && row.method == SmeshAutoMethod::MappedHex) ||
            (required == SmeshMeshOptions::AutoSweep && row.method == SmeshAutoMethod::Sweep) ||
            (required == SmeshMeshOptions::RadialSweep && row.method == SmeshAutoMethod::RadialPrism);
        if (!methodMatches) {
            row.method = SmeshAutoMethod::NeedsInput;
            const QString name = required == SmeshMeshOptions::MappedHex ? QStringLiteral("结构化映射")
                : required == SmeshMeshOptions::AutoSweep ? QStringLiteral("自动扫掠") : QStringLiteral("径向扫掠");
            row.reason = QStringLiteral("指定的%1不可用，不会自动改用其他算法。%2").arg(name, st.reason);
            report.executable = false;
        }
        if (input.autoDecomposedTags.contains(id) && !st.isManualSweep) {
            row.reason = QStringLiteral("[%1] %2").arg(input.autoDecomposedTags.value(id), row.reason);
        }
        report.regions.push_back(row);
    }

    report.elapsedMs = elapsed.elapsed();
    return report;
}
} // namespace SmeshAutoPlanner

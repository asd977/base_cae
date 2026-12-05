#pragma once

#include "../SmeshMeshGenerator.h"
#include "../tools/SMESHBridgeApi.h"
#include <SmeshSweepAnalysis.h>

#include <BRep_Tool.hxx>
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
    bool interiorOnlyTet = false;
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
    std::vector<int> parent;
    explicit UnionFind(int n = 0) : parent(std::size_t(n + 1)) {
        std::iota(parent.begin(), parent.end(), 0);
    }
    int find(int x) {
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
};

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
    QHash<int, int> layersByEdge;
    QSet<int> manualTargetFaces;
    const auto addChoice = [&](const Choice& choice, const QVector<int>& verticalEdges) {
        choices.insert(choice.sweep.volumeShapeIndex, choice);
        for (int edge : verticalEdges)
            layersByEdge.insert(edge, choice.sweep.layers);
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
                        int(std::ceil(angle / (3.14159265358979323846 / 4.0) - 1.0e-6)), 2, 16);
                    globalEdgeMinCurvDiv[std::size_t(e)] = std::max(globalEdgeMinCurvDiv[std::size_t(e)], arcSegs);
                }
            } else if (ct == GeomAbs_BSplineCurve || ct == GeomAbs_BezierCurve) {
                const double first = curve.FirstParameter();
                const double last = curve.LastParameter();
                if (std::isfinite(first) && std::isfinite(last) && last > first) {
                    const double chord = curve.Value(first).Distance(curve.Value(last));
                    const double arcLen = globalEdgeLen[std::size_t(e)];
                    if (chord > 1.0e-9 && arcLen > chord * 1.015)
                        globalEdgeMinCurvDiv[std::size_t(e)] = std::max(globalEdgeMinCurvDiv[std::size_t(e)], 4);
                }
            }
        } catch (const Standard_Failure&) {
        }
    }

    QSet<int> activeMapped;
    for (int id = 1; id <= nSolids; ++id)
        if (!states[id].blocked && states[id].mapped.valid)
            activeMapped.insert(id);

    // Reject MappedHex on solids adjacent to ManualSweep target caps or triangle-forced ManualSweep sources.
    for (int id : QList<int>(activeMapped.begin(), activeMapped.end())) {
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
            activeMapped.remove(id);
    }

    QMap<int, int> solvedEdgeDivs;
    QSet<int> mappedFaceSet;
    for (int pass = 0; pass < 8 && !activeMapped.isEmpty(); ++pass) {
        QList<int> sortedIds = activeMapped.values();
        std::sort(sortedIds.begin(), sortedIds.end());

        // Map each candidate's chains to global edge indices and unify component sizes.
        std::vector<detail::MappedCandidate> candidates;
        candidates.reserve(std::size_t(sortedIds.size()));
        detail::UnionFind solidUf(nSolids);
        for (int id : sortedIds) {
            for (int nb : states[id].neighborSolids)
                if (activeMapped.contains(nb)) solidUf.unite(id, nb);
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
        const int nEdges = edges.Extent();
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
        for (auto it = layersByEdge.constBegin(); it != layersByEdge.constEnd(); ++it) {
            if (it.value() <= 0) continue;
            if (hardEdgeDiv.contains(it.key()) && hardEdgeDiv.value(it.key()) != it.value())
                invalidBiasEdges.insert(it.key());
            else
                hardEdgeDiv.insert(it.key(), it.value());
        }

        // Resolve UF edge component divisions.
        QHash<int, int> rootDiv;
        QHash<int, int> rootMinCurvDiv;
        QHash<int, double> rootMaxLen;
        QHash<int, double> rootMinSize;
        QHash<int, bool> rootConflict;
        QSet<int> usedEdges;
        for (const auto& mc : candidates) {
            for (int a = 0; a < 3; ++a) {
                for (const auto& gc : mc.axisChains[a]) {
                    for (int ge : gc.globalEdges) {
                        usedEdges.insert(ge);
                        const int r = edgeUf.find(ge);
                        rootMaxLen[r] = std::max(rootMaxLen.value(r, 0.0), globalEdgeLen[std::size_t(ge)]);
                        rootMinCurvDiv[r] = std::max(rootMinCurvDiv.value(r, 1), globalEdgeMinCurvDiv[std::size_t(ge)]);
                        rootMinSize[r] = rootMinSize.contains(r)
                            ? std::min(rootMinSize.value(r), mc.desiredSize)
                            : mc.desiredSize;
                        if (invalidBiasEdges.contains(ge))
                            rootConflict[r] = true;
                        if (hardEdgeDiv.contains(ge)) {
                            const int fd = hardEdgeDiv.value(ge);
                            if (rootDiv.contains(r) && rootDiv.value(r) != fd)
                                rootConflict[r] = true;
                            else
                                rootDiv[r] = fd;
                        }
                    }
                }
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

        // Relax composite chains against UF divisions (up to 4 iterations).
        QSet<int> failingSolids;
        QMap<int, int> edgeDiv;
        for (int relax = 0; relax < 4; ++relax) {
            edgeDiv.clear();
            for (int ge : usedEdges) {
                const int r = edgeUf.find(ge);
                if (rootConflict.value(r, false)) continue;
                edgeDiv[ge] = rootDiv.value(r, 1);
            }
            // Also record which roots are hard-fixed so we never overwrite a hard user/ManualSweep constraint.
            QSet<int> hardRoots;
            for (int ge : usedEdges)
                if (hardEdgeDiv.contains(ge)) hardRoots.insert(edgeUf.find(ge));

            bool changed = false;
            failingSolids.clear();
            for (const auto& mc : candidates) {
                // Check non-composite UF conflicts or biased edges first.
                for (int a = 0; a < 3; ++a) {
                    for (const auto& gc : mc.axisChains[a]) {
                        for (int ge : gc.globalEdges) {
                            if (rootConflict.value(edgeUf.find(ge), false))
                                failingSolids.insert(mc.solidId);
                        }
                    }
                }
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
                    if (axisFailed) {
                        failingSolids.insert(mc.solidId);
                        continue;
                    }
                    const int targetSum = fixedTargetSum > 0
                        ? fixedTargetSum
                        : std::max(1, maxHardOrSharedSum);
                    if (targetSum > maximumLayers) {
                        failingSolids.insert(mc.solidId);
                        continue;
                    }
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
                        if (flexIdx.empty() || targetSum - hardSum < int(flexIdx.size())) {
                            failingSolids.insert(mc.solidId);
                            continue;
                        }
                        const auto distributed = detail::distributeLargestRemainder(flexLen, targetSum - hardSum);
                        for (std::size_t k = 0; k < flexIdx.size(); ++k) {
                            const int r = edgeUf.find(flexIdx[k]);
                            if (rootDiv.value(r) != distributed[k]) {
                                rootDiv[r] = distributed[k];
                                changed = true;
                            }
                        }
                    }
                }
            }
            if (!changed) break;
        }

        if (failingSolids.isEmpty()) {
            solvedEdgeDivs = edgeDiv;
            break;
        }
        for (int fid : failingSolids)
            activeMapped.remove(fid);
    }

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

    // Phase 3: Global MRV + Neighbor-Consensus Prism_3D Sweep Coordination.
    QHash<int, int> mappedOrPlannedEdgeDivs;
    for (auto it = solvedEdgeDivs.constBegin(); it != solvedEdgeDivs.constEnd(); ++it)
        mappedOrPlannedEdgeDivs.insert(it.key(), it.value());
    for (auto it = layersByEdge.constBegin(); it != layersByEdge.constEnd(); ++it)
        mappedOrPlannedEdgeDivs[it.key()] = it.value();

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
        QElapsedTimer solidTime;
        solidTime.start();
        st.sweepInfo = analyze(id, solids(id), key, report, [&] {
            return cancelled() || solidTime.elapsed() >= solidBudgetMs || elapsed.elapsed() >= planBudgetMs;
        });
        st.hasSweepInfo = true;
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
                const auto vertical = layerEdges(solids(id), faces(src), faces(dst), edges);
                int fixedLayers = 0;
                int conflictingEdge = 0;
                for (int edge : vertical) {
                    const auto [count, bias] = input.edgeSegments.value(edge, {0, 1.0});
                    const int planned = mappedOrPlannedEdgeDivs.value(edge, 0);
                    const int prescribed = count > 0 ? count : planned;
                    if (std::abs(bias - 1.0) > 1.0e-12 ||
                        (count > 0 && planned > 0 && count != planned) ||
                        (fixedLayers > 0 && prescribed > 0 && fixedLayers != prescribed)) {
                        conflictingEdge = edge;
                        break;
                    }
                    if (prescribed > 0) fixedLayers = prescribed;
                }
                if (conflictingEdge) {
                    lastReason = QStringLiteral("共享边或已设置的边 %1 的分段数、偏置与扫掠层数冲突。").arg(conflictingEdge);
                    continue;
                }
                double srcSize = st.desiredSize;
                // Inherit finer cap size from any adjacent ManualSweep on source/target cap.
                for (int cid : {src, dst}) {
                    const auto& adj = owners.FindFromKey(faces(cid));
                    for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next()) {
                        const int oid = solids.FindIndex(it.Value());
                        if (!manualSweepSolids.contains(oid)) continue;
                        srcSize = std::min(srcSize, choices.value(oid).sweep.sourceSize);
                    }
                }
                const double layers = fixedLayers > 0 ? double(fixedLayers) : std::ceil(distance / srcSize);
                if (!std::isfinite(layers) || layers < 1.0 || layers > maximumLayers) {
                    lastReason = QStringLiteral("预计扫掠层数超过上限，请调整网格尺寸。");
                    continue;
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
        // Check shared vertical layer edges.
        QSet<int> bVert(b.verticalEdges.begin(), b.verticalEdges.end());
        for (int e : a.verticalEdges) {
            if (bVert.contains(e) && a.plannedLayers != b.plannedLayers)
                return false;
        }
        return true;
    };

    // MRV + 1-step neighbor lookahead solver across all sweep candidates.
    QHash<int, detail::SweepOption> chosenSweepOpts;
    QSet<int> undecided(sweepCandidateIds.begin(), sweepCandidateIds.end());
    auto validOptionsFor = [&](int id) {
        QVector<int> valid;
        const auto& opts = states[id].sweepOptions;
        for (int k = 0; k < opts.size(); ++k) {
            bool ok = true;
            for (int nb : states[id].neighborSolids) {
                if (chosenSweepOpts.contains(nb) && !optionsCompatible(id, opts[k], nb, chosenSweepOpts.value(nb))) {
                    ok = false;
                    break;
                }
            }
            // Check shared vertical edges against already-committed sweeps (which need not be face neighbors).
            if (ok) {
                for (int e : opts[k].verticalEdges) {
                    if (layersByEdge.contains(e) && layersByEdge.value(e) != opts[k].plannedLayers) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok) valid.push_back(k);
        }
        return valid;
    };

    while (!undecided.isEmpty() && !cancelled()) {
        int pickId = -1;
        QVector<int> pickValid;
        int bestDegree = -1;
        QList<int> sortedUndecided = undecided.values();
        std::sort(sortedUndecided.begin(), sortedUndecided.end());
        for (int id : sortedUndecided) {
            const auto valid = validOptionsFor(id);
            if (valid.isEmpty()) {
                states[id].reason = QStringLiteral("与相邻已规划扫掠/映射体的方向、端面或层数冲突，无法兼容扫掠。");
                undecided.remove(id);
                continue;
            }
            int deg = 0;
            for (int nb : states[id].neighborSolids)
                if (undecided.contains(nb)) ++deg;
            if (pickId < 0 || valid.size() < pickValid.size() ||
                (valid.size() == pickValid.size() && deg > bestDegree)) {
                pickId = id;
                pickValid = valid;
                bestDegree = deg;
            }
        }
        if (pickId < 0) break;
        undecided.remove(pickId);

        int bestIdx = pickValid[0];
        double bestTotal = -1.0e18;
        for (int idx : pickValid) {
            const auto& opt = states[pickId].sweepOptions[idx];
            double total = opt.baseScore;
            for (int nb : states[pickId].neighborSolids) {
                if (!undecided.contains(nb)) continue;
                int compatCount = 0;
                double maxDot = 0.0;
                for (int nbIdx : validOptionsFor(nb)) {
                    const auto& nbOpt = states[nb].sweepOptions[nbIdx];
                    if (optionsCompatible(pickId, opt, nb, nbOpt)) {
                        ++compatCount;
                        maxDot = std::max(maxDot, double(std::abs(QVector3D::dotProduct(opt.direction, nbOpt.direction))));
                    }
                }
                if (compatCount == 0) total -= 10000.0;
                else total += 200.0 + 50.0 * maxDot + std::min(10, compatCount);
            }
            if (total > bestTotal) {
                bestTotal = total;
                bestIdx = idx;
            }
        }
        const auto& chosen = states[pickId].sweepOptions[bestIdx];
        chosenSweepOpts.insert(pickId, chosen);
        states[pickId].committedSweep = true;
        for (int e : chosen.verticalEdges)
            layersByEdge.insert(e, chosen.plannedLayers);
    }

    // Unify sourceSize along connected Prism_3D sweep chains (cap-to-cap connections).
    QList<int> sweepIds = chosenSweepOpts.keys();
    std::sort(sweepIds.begin(), sweepIds.end());
    {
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
                // Only adjust layers if no hard constraint already fixed it.
                bool hasHard = false;
                for (int e : opt.verticalEdges) {
                    if (input.edgeSegments.contains(e) || mappedOrPlannedEdgeDivs.contains(e)) {
                        hasHard = true;
                        break;
                    }
                }
                if (!hasHard) {
                    const int newLayers = std::max(1, int(std::ceil(opt.distance / unifiedSize)));
                    if (newLayers <= maximumLayers)
                        opt.plannedLayers = newLayers;
                }
                chosenSweepOpts[id] = opt;
            }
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

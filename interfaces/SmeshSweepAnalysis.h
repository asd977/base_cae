#pragma once

#include <QVariantMap>
#include <QVector3D>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Precision.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <gp_Ax1.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Lin.hxx>
#include <gp_Torus.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace SmeshSweepAnalysis
{
struct MappedHexEdgeChain
{
    std::vector<int> localEdgeIndices; // 1-based local edges inside the solid
    double totalLength = 0.0;
};

struct MappedHexAnalysis
{
    bool valid = false;
    bool composite = false;
    std::vector<int> localFaceIndices;
    std::vector<MappedHexEdgeChain> axisEdgeChains[3];
    double axisMaxLength[3] = {0.0, 0.0, 0.0};
    double axisMeanLength[3] = {0.0, 0.0, 0.0};
};

inline bool isRadialShellCandidate(const TopoDS_Shape& inputSolid, double* estimatedThickness = nullptr)
{
    if (inputSolid.IsNull())
        return false;
    TopTools_IndexedMapOfShape shells;
    TopExp::MapShapes(inputSolid, TopAbs_SHELL, shells);
    if (shells.Extent() != 2)
        return false;
    if (estimatedThickness)
    {
        double thickness = 0.0;
        try
        {
            BRepExtrema_DistShapeShape dist(shells(1), shells(2));
            if (dist.IsDone() && dist.Value() > 0.0)
                thickness = dist.Value();
        }
        catch (...) {}
        if (!(thickness > 0.0))
        {
            Bnd_Box b1, b2;
            BRepBndLib::Add(shells(1), b1);
            BRepBndLib::Add(shells(2), b2);
            if (!b1.IsVoid() && !b2.IsVoid())
            {
                Standard_Real x1a, y1a, z1a, x1b, y1b, z1b;
                Standard_Real x2a, y2a, z2a, x2b, y2b, z2b;
                b1.Get(x1a, y1a, z1a, x1b, y1b, z1b);
                b2.Get(x2a, y2a, z2a, x2b, y2b, z2b);
                const double dx = std::abs((x1b - x1a) - (x2b - x2a)) * 0.5;
                const double dy = std::abs((y1b - y1a) - (y2b - y2a)) * 0.5;
                const double dz = std::abs((z1b - z1a) - (z2b - z2a)) * 0.5;
                thickness = std::max({dx, dy, dz});
            }
        }
        *estimatedThickness = thickness;
    }
    return true;
}

inline MappedHexAnalysis analyzeMappedHex(const TopoDS_Shape& inputSolid,
                                          double tol = 1.0e-6,
                                          const std::function<bool()>& stop = {})
{
    MappedHexAnalysis result;
    if (inputSolid.IsNull() || (stop && stop()))
        return result;

    TopoDS_Shape solid = inputSolid;
    if (solid.ShapeType() != TopAbs_SOLID)
    {
        for (TopExp_Explorer ex(inputSolid, TopAbs_SOLID); ex.More(); ex.Next())
        {
            solid = ex.Current();
            break;
        }
    }
    if (solid.IsNull() || solid.ShapeType() != TopAbs_SOLID)
        return result;

    TopTools_IndexedMapOfShape faces, edges, vertices;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    TopExp::MapShapes(solid, TopAbs_EDGE, edges);
    TopExp::MapShapes(solid, TopAbs_VERTEX, vertices);
    if (faces.Extent() < 6 || faces.Extent() > 24 || edges.Extent() < 12 || vertices.Extent() < 8)
        return result;

    for (int f = 1; f <= faces.Extent(); ++f)
        result.localFaceIndices.push_back(f);

    std::vector<double> edgeLengths(std::size_t(edges.Extent() + 1), 0.0);
    std::vector<std::pair<int, int>> edgeEndpoints(std::size_t(edges.Extent() + 1), {0, 0});
    for (int e = 1; e <= edges.Extent(); ++e)
    {
        if (stop && stop())
            return {};
        const TopoDS_Edge edge = TopoDS::Edge(edges(e));
        GProp_GProps props;
        BRepGProp::LinearProperties(edge, props);
        edgeLengths[std::size_t(e)] = std::max(0.0, props.Mass());
        TopoDS_Vertex v1, v2;
        TopExp::Vertices(edge, v1, v2, true);
        if (v1.IsNull() || v2.IsNull())
            return {};
        const int id1 = vertices.FindIndex(v1);
        const int id2 = vertices.FindIndex(v2);
        if (id1 <= 0 || id2 <= 0 || id1 == id2)
            return {};
        edgeEndpoints[std::size_t(e)] = {id1, id2};
    }

    auto orderedFaceEdges = [&](const TopoDS_Face& face) -> std::vector<int>
    {
        TopTools_IndexedMapOfShape wires;
        TopExp::MapShapes(face, TopAbs_WIRE, wires);
        if (wires.Extent() != 1)
            return {};
        std::vector<int> out;
        for (BRepTools_WireExplorer wx(TopoDS::Wire(wires(1)), face); wx.More(); wx.Next())
        {
            const int eid = edges.FindIndex(wx.Current());
            if (eid <= 0 || std::find(out.begin(), out.end(), eid) != out.end())
                return {};
            out.push_back(eid);
        }
        return out;
    };

    // Simple logical 6-face brick (StdMeshers_Hexa_3D: supports planar, slanted, and curved quad faces).
    if (faces.Extent() == 6 && edges.Extent() == 12 && vertices.Extent() == 8)
    {
        std::vector<int> vertexDegree(9, 0);
        for (int e = 1; e <= 12; ++e)
        {
            const auto [v1, v2] = edgeEndpoints[std::size_t(e)];
            ++vertexDegree[std::size_t(v1)];
            ++vertexDegree[std::size_t(v2)];
        }
        for (int v = 1; v <= 8; ++v)
        {
            if (vertexDegree[std::size_t(v)] != 3)
                return {};
        }

        int parent[13]{};
        for (int e = 1; e <= 12; ++e)
            parent[e] = e;
        std::function<int(int)> findRoot = [&](int x) {
            return parent[x] == x ? x : (parent[x] = findRoot(parent[x]));
        };
        auto unite = [&](int a, int b) {
            a = findRoot(a);
            b = findRoot(b);
            if (a != b)
                parent[b] = a;
        };

        for (int f = 1; f <= 6; ++f)
        {
            const std::vector<int> loop = orderedFaceEdges(TopoDS::Face(faces(f)));
            if (loop.size() != 4)
                return {};
            TopTools_IndexedMapOfShape fv;
            TopExp::MapShapes(faces(f), TopAbs_VERTEX, fv);
            if (fv.Extent() != 4)
                return {};
            unite(loop[0], loop[2]);
            unite(loop[1], loop[3]);
        }

        std::map<int, std::vector<int>> groups;
        for (int e = 1; e <= 12; ++e)
            groups[findRoot(e)].push_back(e);
        if (groups.size() != 3)
            return {};

        int axis = 0;
        for (const auto& kv : groups)
        {
            if (kv.second.size() != 4)
                return {};
            double maxLen = 0.0;
            double sumLen = 0.0;
            for (int e : kv.second)
            {
                const double len = edgeLengths[std::size_t(e)];
                maxLen = std::max(maxLen, len);
                sumLen += len;
                MappedHexEdgeChain chain;
                chain.localEdgeIndices = {e};
                chain.totalLength = len;
                result.axisEdgeChains[axis].push_back(std::move(chain));
            }
            result.axisMaxLength[axis] = maxLen;
            result.axisMeanLength[axis] = sumLen / 4.0;
            ++axis;
        }
        result.valid = true;
        result.composite = false;
        return result;
    }

    // Composite 6-sided planar brick (for BOPAlgo_Builder coplanar face splits).
    const int nFaces = faces.Extent();
    Bnd_Box box;
    BRepBndLib::Add(solid, box);
    if (box.IsVoid())
        return {};
    Standard_Real xmin=0.0, ymin=0.0, zmin=0.0, xmax=0.0, ymax=0.0, zmax=0.0;
    box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
    const double dx = std::max(0.0, double(xmax - xmin));
    const double dy = std::max(0.0, double(ymax - ymin));
    const double dz = std::max(0.0, double(zmax - zmin));
    const double diag = std::max(1.0e-12, std::sqrt(dx*dx + dy*dy + dz*dz));
    const double planeTol = std::max({tol * 20.0, diag * 1.0e-6, double(Precision::Confusion()) * 25.0});

    struct PlanarPatch
    {
        gp_Dir normal;
        gp_Pnt center;
    };
    std::vector<PlanarPatch> patchInfo(std::size_t(nFaces + 1));
    for (int f = 1; f <= nFaces; ++f)
    {
        if (stop && stop())
            return {};
        const TopoDS_Face face = TopoDS::Face(faces(f));
        TopTools_IndexedMapOfShape wires;
        TopExp::MapShapes(face, TopAbs_WIRE, wires);
        if (wires.Extent() != 1)
            return {};
        const std::vector<int> loop = orderedFaceEdges(face);
        // Require every sub-face of a composite logical face to itself be quad-friendly (4 edges)
        // or 5 edges if an exterior boundary edge is split collinearly.
        if (loop.size() < 4 || loop.size() > 8)
            return {};
        try
        {
            BRepAdaptor_Surface surf(face, true);
            if (surf.GetType() != GeomAbs_Plane)
                return {};
            GProp_GProps props;
            BRepGProp::SurfaceProperties(face, props);
            if (!(props.Mass() > Precision::Confusion()))
                return {};
            patchInfo[std::size_t(f)] = {surf.Plane().Axis().Direction(), props.CentreOfMass()};
        }
        catch (...)
        {
            return {};
        }
    }

    TopTools_IndexedDataMapOfShapeListOfShape edgeToFaces;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, edgeToFaces);
    std::vector<std::vector<int>> faceAdj(std::size_t(nFaces + 1));
    for (int e = 1; e <= edges.Extent(); ++e)
    {
        const auto& fl = edgeToFaces.FindFromKey(edges(e));
        std::vector<int> owners;
        for (TopTools_ListIteratorOfListOfShape it(fl); it.More(); it.Next())
            owners.push_back(faces.FindIndex(it.Value()));
        if (owners.size() != 2 || owners[0] <= 0 || owners[1] <= 0)
            return {};
        if (owners[0] != owners[1])
        {
            faceAdj[std::size_t(owners[0])].push_back(owners[1]);
            faceAdj[std::size_t(owners[1])].push_back(owners[0]);
        }
    }

    auto coplanarAdjacent = [&](int fa, int fb) -> bool
    {
        const auto& a = patchInfo[std::size_t(fa)];
        const auto& b = patchInfo[std::size_t(fb)];
        if (std::abs(a.normal.Dot(b.normal)) < 0.9999)
            return false;
        const gp_Vec diff(a.center, b.center);
        return std::abs(diff.Dot(a.normal)) <= planeTol;
    };

    std::vector<int> logicalOfFace(std::size_t(nFaces + 1), -1);
    int nLogical = 0;
    for (int f = 1; f <= nFaces; ++f)
    {
        if (logicalOfFace[std::size_t(f)] >= 0)
            continue;
        std::queue<int> q;
        q.push(f);
        logicalOfFace[std::size_t(f)] = nLogical;
        while (!q.empty())
        {
            const int cur = q.front();
            q.pop();
            for (int nb : faceAdj[std::size_t(cur)])
            {
                if (logicalOfFace[std::size_t(nb)] < 0 && coplanarAdjacent(cur, nb))
                {
                    logicalOfFace[std::size_t(nb)] = nLogical;
                    q.push(nb);
                }
            }
        }
        ++nLogical;
    }
    if (nLogical != 6)
        return {};

    // Build non-seam edge graph separating distinct logical faces.
    std::vector<bool> isNonSeamEdge(std::size_t(edges.Extent() + 1), false);
    std::vector<std::pair<int, int>> edgeLogicalPair(std::size_t(edges.Extent() + 1), {-1, -1});
    std::vector<std::vector<int>> vertNonSeamEdges(std::size_t(vertices.Extent() + 1));
    std::vector<std::set<int>> vertLogicalFaces(std::size_t(vertices.Extent() + 1));
    for (int f = 1; f <= nFaces; ++f)
    {
        TopTools_IndexedMapOfShape fv;
        TopExp::MapShapes(faces(f), TopAbs_VERTEX, fv);
        for (int i = 1; i <= fv.Extent(); ++i)
        {
            const int vid = vertices.FindIndex(fv(i));
            if (vid > 0)
                vertLogicalFaces[std::size_t(vid)].insert(logicalOfFace[std::size_t(f)]);
        }
    }
    for (int e = 1; e <= edges.Extent(); ++e)
    {
        const auto& fl = edgeToFaces.FindFromKey(edges(e));
        int l0 = -1, l1 = -1;
        for (TopTools_ListIteratorOfListOfShape it(fl); it.More(); it.Next())
        {
            const int fid = faces.FindIndex(it.Value());
            const int lf = logicalOfFace[std::size_t(fid)];
            if (l0 < 0) l0 = lf;
            else l1 = lf;
        }
        if (l0 >= 0 && l1 >= 0 && l0 != l1)
        {
            isNonSeamEdge[std::size_t(e)] = true;
            edgeLogicalPair[std::size_t(e)] = {std::min(l0, l1), std::max(l0, l1)};
            const auto [v1, v2] = edgeEndpoints[std::size_t(e)];
            vertNonSeamEdges[std::size_t(v1)].push_back(e);
            vertNonSeamEdges[std::size_t(v2)].push_back(e);
        }
    }

    std::vector<int> corners;
    for (int v = 1; v <= vertices.Extent(); ++v)
    {
        const int deg = int(vertNonSeamEdges[std::size_t(v)].size());
        if (deg == 3)
        {
            if (vertLogicalFaces[std::size_t(v)].size() != 3)
                return {};
            corners.push_back(v);
        }
        else if (deg == 2)
        {
            if (vertLogicalFaces[std::size_t(v)].size() != 2)
                return {};
        }
        else if (deg != 0)
        {
            return {};
        }
        else
        {
            // An isolated interior vertex inside a composite face means internal 2D topology
            // that simple edge-chain coordination cannot predict safely.
            return {};
        }
    }
    if (corners.size() != 8)
        return {};

    // Trace the 12 logical box edge chains connecting the 8 corner vertices.
    struct BoxChain
    {
        std::vector<int> edges;
        double length = 0.0;
        int c0 = 0;
        int c1 = 0;
        int lf0 = -1;
        int lf1 = -1;
    };
    std::vector<BoxChain> chains;
    std::vector<bool> usedEdge(std::size_t(edges.Extent() + 1), false);
    for (int cStart : corners)
    {
        for (int startEdge : vertNonSeamEdges[std::size_t(cStart)])
        {
            if (usedEdge[std::size_t(startEdge)])
                continue;
            BoxChain chain;
            chain.c0 = cStart;
            std::tie(chain.lf0, chain.lf1) = edgeLogicalPair[std::size_t(startEdge)];
            int curV = cStart;
            int curE = startEdge;
            while (true)
            {
                if (usedEdge[std::size_t(curE)])
                    return {};
                if (edgeLogicalPair[std::size_t(curE)] != std::make_pair(chain.lf0, chain.lf1))
                    return {};
                usedEdge[std::size_t(curE)] = true;
                chain.edges.push_back(curE);
                chain.length += edgeLengths[std::size_t(curE)];
                const auto [v1, v2] = edgeEndpoints[std::size_t(curE)];
                const int nextV = (v1 == curV) ? v2 : v1;
                if (vertNonSeamEdges[std::size_t(nextV)].size() == 3)
                {
                    chain.c1 = nextV;
                    break;
                }
                const auto& inc = vertNonSeamEdges[std::size_t(nextV)];
                const int nextE = (inc[0] == curE) ? inc[1] : inc[0];
                curV = nextV;
                curE = nextE;
            }
            chains.push_back(std::move(chain));
        }
    }
    for (int e = 1; e <= edges.Extent(); ++e)
    {
        if (isNonSeamEdge[std::size_t(e)] && !usedEdge[std::size_t(e)])
            return {};
    }
    if (chains.size() != 12)
        return {};

    // Verify each of the 6 logical faces has an ordered 4-chain boundary loop.
    int parent[12]{};
    for (int i = 0; i < 12; ++i)
        parent[i] = i;
    std::function<int(int)> findRoot = [&](int x) {
        return parent[x] == x ? x : (parent[x] = findRoot(parent[x]));
    };
    auto unite = [&](int a, int b) {
        a = findRoot(a);
        b = findRoot(b);
        if (a != b)
            parent[b] = a;
    };

    for (int lf = 0; lf < 6; ++lf)
    {
        std::vector<int> sideChains;
        for (int ci = 0; ci < 12; ++ci)
        {
            if (chains[std::size_t(ci)].lf0 == lf || chains[std::size_t(ci)].lf1 == lf)
                sideChains.push_back(ci);
        }
        if (sideChains.size() != 4)
            return {};
        // Order the 4 chains sequentially around the logical face's corner cycle.
        std::vector<int> ordered{sideChains[0]};
        std::vector<bool> picked(4, false);
        picked[0] = true;
        int curCorner = chains[std::size_t(sideChains[0])].c1;
        for (int step = 1; step < 4; ++step)
        {
            int foundIdx = -1;
            int nextCorner = 0;
            for (int k = 0; k < 4; ++k)
            {
                if (picked[std::size_t(k)])
                    continue;
                const auto& ch = chains[std::size_t(sideChains[std::size_t(k)])];
                if (ch.c0 == curCorner) { foundIdx = k; nextCorner = ch.c1; break; }
                if (ch.c1 == curCorner) { foundIdx = k; nextCorner = ch.c0; break; }
            }
            if (foundIdx < 0)
                return {};
            picked[std::size_t(foundIdx)] = true;
            ordered.push_back(sideChains[std::size_t(foundIdx)]);
            curCorner = nextCorner;
        }
        if (curCorner != chains[std::size_t(ordered[0])].c0)
            return {};
        unite(ordered[0], ordered[2]);
        unite(ordered[1], ordered[3]);
    }

    std::map<int, std::vector<int>> groups;
    for (int i = 0; i < 12; ++i)
        groups[findRoot(i)].push_back(i);
    if (groups.size() != 3)
        return {};

    int axis = 0;
    for (const auto& kv : groups)
    {
        if (kv.second.size() != 4)
            return {};
        double maxLen = 0.0;
        double sumLen = 0.0;
        for (int ci : kv.second)
        {
            const auto& ch = chains[std::size_t(ci)];
            maxLen = std::max(maxLen, ch.length);
            sumLen += ch.length;
            MappedHexEdgeChain outChain;
            outChain.localEdgeIndices = ch.edges;
            outChain.totalLength = ch.length;
            result.axisEdgeChains[axis].push_back(std::move(outChain));
        }
        result.axisMaxLength[axis] = maxLen;
        result.axisMeanLength[axis] = sumLen / 4.0;
        ++axis;
    }
    result.valid = true;
    result.composite = true;
    return result;
}

// Analyze a snapshot-local solid. The optional callback bounds automatic work
// without changing the existing manual sweep analysis.
inline QVariantMap analyze(const TopoDS_Shape& inputSolid,
                           const std::function<bool()>& stop = {})
{
    QVariantMap out;
    out.insert(QStringLiteral("valid"), false);
    out.insert(QStringLiteral("sweepable"), false);
    out.insert(QStringLiteral("candidateCount"), 0);
    out.insert(QStringLiteral("ambiguous"), false);
    out.insert(QStringLiteral("candidates"), QVariantList{});

    auto interrupted = [&] {
        return QVariantMap{{QStringLiteral("cancelled"), true},
                           {QStringLiteral("message"), QStringLiteral("扫掠识别达到计算预算或已取消。")}};
    };
    if (stop && stop()) return interrupted();

    if (inputSolid.IsNull())
    {
        out.insert(QStringLiteral("message"), QStringLiteral("实体为空，无法进行 Sweep 自动分析。"));
        return out;
    }

    TopoDS_Shape solid = inputSolid;
    if (solid.ShapeType() != TopAbs_SOLID)
    {
        for (TopExp_Explorer ex(inputSolid, TopAbs_SOLID); ex.More(); ex.Next())
        {
            solid = ex.Current();
            break;
        }
    }
    if (solid.IsNull() || solid.ShapeType() != TopAbs_SOLID)
    {
        out.insert(QStringLiteral("message"), QStringLiteral("所选对象不是可分析的 OCC Solid。"));
        return out;
    }

    Bnd_Box box;
    BRepBndLib::Add(solid, box);
    if (box.IsVoid())
    {
        out.insert(QStringLiteral("message"), QStringLiteral("无法取得实体包围盒。"));
        return out;
    }
    Standard_Real xmin=0.0, ymin=0.0, zmin=0.0, xmax=0.0, ymax=0.0, zmax=0.0;
    box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
    const double dx = std::max(0.0, double(xmax - xmin));
    const double dy = std::max(0.0, double(ymax - ymin));
    const double dz = std::max(0.0, double(zmax - zmin));
    const double diag = std::max(1.0e-12, std::sqrt(dx*dx + dy*dy + dz*dz));
    const double tol = std::max({double(Precision::Confusion()) * 25.0, diag * 2.0e-6, 1.0e-9});
    const double tol2 = tol * tol;
    constexpr double kParallel = 0.9995;

    // V8.5: Source/Target 只相互平移匹配仍然不够。对于带孔栅格/薄板，
    // 某些侧面也可能成对平移对应，但用它们做 Source/Target 会把整个体
    // 沿错误方向重新拉伸。严格平移 Sweep 必须同时满足：
    //     Volume ~= SourceArea * SweepDistance
    // 这是全局体积守恒检查，不需要分析 Linking Faces，而且代价非常低。
    GProp_GProps solidVolumeProps;
    BRepGProp::VolumeProperties(solid, solidVolumeProps);
    const double solidVolume = std::abs(solidVolumeProps.Mass());

    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() < 3)
    {
        out.insert(QStringLiteral("valid"), true);
        out.insert(QStringLiteral("message"), QStringLiteral("边界面少于 3 个，不能形成普通三维平移 Sweep。"));
        return out;
    }

    auto edgeLength = [](const TopoDS_Edge& edge)
    {
        GProp_GProps props;
        BRepGProp::LinearProperties(edge, props);
        return std::max(0.0, props.Mass());
    };

    auto sampleEdge = [](const TopoDS_Edge& edge, int count)
    {
        std::vector<gp_Pnt> pts;
        try
        {
            BRepAdaptor_Curve curve(edge);
            const double first = curve.FirstParameter();
            const double last = curve.LastParameter();
            if (!std::isfinite(first) || !std::isfinite(last) || !(last > first))
                return pts;
            const int n = std::max(4, count);
            pts.reserve(std::size_t(n));
            for (int i = 0; i < n; ++i)
            {
                // 不取最后一个参数，避免闭合圆边首尾重复导致匹配退化。
                const double u = first + (last - first) * (double(i) / double(n));
                pts.push_back(curve.Value(u));
            }
        }
        catch (...)
        {
            pts.clear();
        }
        return pts;
    };

    auto sqDist = [](const gp_Pnt& a, const gp_Pnt& b)
    {
        const double x = a.X() - b.X();
        const double y = a.Y() - b.Y();
        const double z = a.Z() - b.Z();
        return x*x + y*y + z*z;
    };

    auto boundaryEdges = [](const TopoDS_Face& face)
    {
        std::vector<TopoDS_Edge> edges;
        TopTools_IndexedMapOfShape map;
        TopExp::MapShapes(face, TopAbs_EDGE, map);
        edges.reserve(std::size_t(std::max(0, map.Extent())));
        for (int i = 1; i <= map.Extent(); ++i)
            edges.push_back(TopoDS::Edge(map(i)));
        return edges;
    };

    auto translatedEdgeMatches = [&](const TopoDS_Edge& source,
                                      const TopoDS_Edge& target,
                                      const gp_Vec& tr) -> bool
    {
        const double la = edgeLength(source);
        const double lb = edgeLength(target);
        const double lscale = std::max({la, lb, tol});
        if (!(la > 0.0) || !(lb > 0.0) || std::abs(la - lb) > lscale * 2.0e-3)
            return false;

        try
        {
            BRepAdaptor_Curve ca(source), cb(target);
            if (ca.GetType() == GeomAbs_Line && cb.GetType() == GeomAbs_Line)
            {
                const gp_Pnt a0 = ca.Value(ca.FirstParameter()).Translated(tr);
                const gp_Pnt a1 = ca.Value(ca.LastParameter()).Translated(tr);
                const gp_Pnt b0 = cb.Value(cb.FirstParameter());
                const gp_Pnt b1 = cb.Value(cb.LastParameter());
                const double endpointTol = tol * 4.0;
                return (a0.Distance(b0) <= endpointTol && a1.Distance(b1) <= endpointTol) ||
                       (a0.Distance(b1) <= endpointTol && a1.Distance(b0) <= endpointTol);
            }
            if (ca.GetType() == GeomAbs_Circle && cb.GetType() == GeomAbs_Circle)
            {
                const gp_Circ aa = ca.Circle();
                const gp_Circ bb = cb.Circle();
                const gp_Pnt expected = aa.Location().Translated(tr);
                return expected.Distance(bb.Location()) <= tol * 4.0 &&
                       std::abs(aa.Radius() - bb.Radius()) <= std::max(tol * 4.0, aa.Radius() * 2.0e-6);
            }
            if (ca.GetType() == GeomAbs_Ellipse && cb.GetType() == GeomAbs_Ellipse)
            {
                const gp_Elips aa = ca.Ellipse();
                const gp_Elips bb = cb.Ellipse();
                const gp_Pnt expected = aa.Location().Translated(tr);
                return expected.Distance(bb.Location()) <= tol * 4.0 &&
                       std::abs(aa.MajorRadius() - bb.MajorRadius()) <= std::max(tol * 4.0, aa.MajorRadius() * 2.0e-6) &&
                       std::abs(aa.MinorRadius() - bb.MinorRadius()) <= std::max(tol * 4.0, aa.MinorRadius() * 2.0e-6);
            }
            // 其它修剪曲线继续用实际几何采样，不依赖 STEP 暴露出的曲线类型名称。
        }
        catch (...) {}

        const auto aPts = sampleEdge(source, 24);
        const auto bPts = sampleEdge(target, 24);
        if (aPts.empty() || bPts.empty())
            return false;

        // 对闭合圆/椭圆允许不同 seam 参数起点：用点集最近距离，而不是要求参数一一对应。
        for (const gp_Pnt& p : aPts)
        {
            const gp_Pnt expected = p.Translated(tr);
            double best = std::numeric_limits<double>::max();
            for (const gp_Pnt& q : bPts)
                best = std::min(best, sqDist(expected, q));
            if (best > tol2 * 16.0)
                return false;
        }
        for (const gp_Pnt& q : bPts)
        {
            double best = std::numeric_limits<double>::max();
            for (const gp_Pnt& p : aPts)
                best = std::min(best, sqDist(p.Translated(tr), q));
            if (best > tol2 * 16.0)
                return false;
        }
        return true;
    };

    auto translatedBoundaryMatches = [&](const TopoDS_Face& source,
                                          const TopoDS_Face& target,
                                          const gp_Vec& tr) -> bool
    {
        const auto aEdges = boundaryEdges(source);
        const auto bEdges = boundaryEdges(target);
        if (aEdges.empty() || bEdges.empty())
            return false;

        // 快速路径：规则拉伸体（圆柱、长方体、棱柱等）通常两端边界 Edge
        // 可以直接按真实曲线几何匹配。这里完全不做 BRepExtrema 点到 Shape 距离，
        // 对上百个重复零件会比旧逻辑快几个数量级。
        // 若 STEP seam/BooleanFragments 把一条几何边拆成多段，快速路径失败后
        // 再进入下面的稳健 fallback，因此不会牺牲 V8.2 对坏拓扑的兼容。
        struct EdgeQuickInfo
        {
            TopoDS_Edge edge;
            gp_Pnt center;
            double length = 0.0;
            bool valid = false;
        };
        auto makeEdgeQuickInfo = [&](const TopoDS_Edge& e) -> EdgeQuickInfo
        {
            EdgeQuickInfo info;
            info.edge = e;
            try
            {
                GProp_GProps props;
                BRepGProp::LinearProperties(e, props);
                info.length = std::max(0.0, props.Mass());
                info.center = props.CentreOfMass();
                info.valid = info.length > 0.0;
            }
            catch (...) { info.valid = false; }
            return info;
        };

        // V8.6：批量栅格/多孔板的端面可能包含数百条 Edge。旧代码会对
        // Source 的每条 Edge 与 Target 的所有 Edge 都执行 BRepAdaptor/GProp，
        // 复杂截面会退化成很重的 O(E^2) 几何调用。现在先用“边质心平移后位置
        // + 边长”做极便宜的候选过滤，只对极少数近邻 Edge 做精确曲线匹配；
        // 若 STEP 把边拆碎导致快速路径失败，后面的整体边界 fallback 仍然保留。
        auto everyEdgeHasGeometricMate = [&](const std::vector<TopoDS_Edge>& from,
                                              const std::vector<TopoDS_Edge>& to,
                                              const gp_Vec& move) -> bool
        {
            std::vector<EdgeQuickInfo> toInfo;
            toInfo.reserve(to.size());
            for (const TopoDS_Edge& e : to) toInfo.push_back(makeEdgeQuickInfo(e));

            const double centerTol = tol * 8.0;
            const double centerTol2 = centerTol * centerTol;
            for (const TopoDS_Edge& e : from)
            {
                const EdgeQuickInfo src = makeEdgeQuickInfo(e);
                if (!src.valid) return false;
                const gp_Pnt expectedCenter = src.center.Translated(move);
                bool matched = false;
                for (const EdgeQuickInfo& candidate : toInfo)
                {
                    if (stop && stop()) return false;
                    if (!candidate.valid) continue;
                    const double lscale = std::max({src.length, candidate.length, tol});
                    if (std::abs(src.length - candidate.length) > lscale * 2.0e-3) continue;
                    if (sqDist(expectedCenter, candidate.center) > centerTol2) continue;
                    if (translatedEdgeMatches(e, candidate.edge, move))
                    {
                        matched = true;
                        break;
                    }
                }
                if (!matched) return false;
            }
            return true;
        };
        const gp_Vec reverseMove(-tr.X(), -tr.Y(), -tr.Z());
        if (everyEdgeHasGeometricMate(aEdges, bEdges, tr) &&
            everyEdgeHasGeometricMate(bEdges, aEdges, reverseMove))
            return true;

        // STEP/OCC BooleanFragments 经常会把同一条几何边拆成多条拓扑 Edge。
        // 因此这里不再要求 Source/Target 的 Edge 数量完全相同，也不分析 Linking Faces。
        // 只验证“Source 边界整体平移后是否落在 Target 的真实 OCC 边界上”，反向再验证一次。
        BRep_Builder builder;
        TopoDS_Compound aBoundary, bBoundary;
        builder.MakeCompound(aBoundary);
        builder.MakeCompound(bBoundary);
        for (const TopoDS_Edge& e : aEdges) builder.Add(aBoundary, e);
        for (const TopoDS_Edge& e : bEdges) builder.Add(bBoundary, e);

        auto pointDistanceToShape = [](const gp_Pnt& p, const TopoDS_Shape& shape) -> double
        {
            try
            {
                const TopoDS_Vertex v = BRepBuilderAPI_MakeVertex(p).Vertex();
                BRepExtrema_DistShapeShape dist(v, shape);
                dist.Perform();
                if (dist.IsDone() && dist.NbSolution() > 0)
                    return dist.Value();
            }
            catch (...) {}
            return std::numeric_limits<double>::max();
        };

        const double matchTol = tol * 12.0;
        for (const TopoDS_Edge& e : aEdges)
        {
            const auto pts = sampleEdge(e, 20);
            if (pts.empty()) return false;
            for (const gp_Pnt& p : pts)
            {
                if (stop && stop()) return false;
                if (pointDistanceToShape(p.Translated(tr), bBoundary) > matchTol)
                    return false;
            }
        }

        const gp_Vec back(-tr.X(), -tr.Y(), -tr.Z());
        for (const TopoDS_Edge& e : bEdges)
        {
            const auto pts = sampleEdge(e, 20);
            if (pts.empty()) return false;
            for (const gp_Pnt& p : pts)
            {
                if (stop && stop()) return false;
                if (pointDistanceToShape(p.Translated(back), aBoundary) > matchTol)
                    return false;
            }
        }
        return true;
    };

    struct PlaneFace
    {
        int localId = -1;
        TopoDS_Face face;
        gp_Pnt center;
        gp_Dir normal;
        double area = 0.0;
        std::vector<TopoDS_Edge> edges;
    };

    std::vector<PlaneFace> planar;
    for (int i = 1; i <= faces.Extent(); ++i)
    {
        if (stop && stop()) return interrupted();
        const TopoDS_Face face = TopoDS::Face(faces(i));
        try
        {
            BRepAdaptor_Surface adaptor(face, true);
            if (adaptor.GetType() != GeomAbs_Plane)
                continue;
            GProp_GProps props;
            BRepGProp::SurfaceProperties(face, props);
            const double area = std::max(0.0, props.Mass());
            if (!(area > Precision::Confusion()))
                continue;
            PlaneFace f;
            f.localId = i;
            f.face = face;
            f.center = props.CentreOfMass();
            f.normal = adaptor.Plane().Axis().Direction();
            f.area = area;
            f.edges = boundaryEdges(face);
            if (!f.edges.empty())
                planar.push_back(std::move(f));
        }
        catch (...) {}
    }

    out.insert(QStringLiteral("valid"), true);
    if (planar.size() < 2)
    {
        out.insert(QStringLiteral("message"), QStringLiteral("没有找到两张可作为 Source/Target 的平面端面。"));
        return out;
    }

    QVariantList candidates;

    // V8.4 批量优化：Source/Target 必须位于同一法向族的两个最外层平面。
    // 旧代码对所有平面 Face 做 O(F^2) 两两比较，并在很多候选上进入昂贵的
    // BRepExtrema fallback；栅格/多孔板拥有大量平面侧壁时会非常慢。
    // 对一个严格直线 Sweep Solid，真正的两个端盖一定是该扫掠法向上的
    // min/max 外层面，因此先按法向分桶，只比较两端极值带中的 Face。
    struct NormalBucketKey
    {
        int x = 0, y = 0, z = 0;
        bool operator<(const NormalBucketKey& o) const
        {
            if (x != o.x) return x < o.x;
            if (y != o.y) return y < o.y;
            return z < o.z;
        }
    };
    struct BucketFace
    {
        int planarIndex = -1;
        double projection = 0.0;
    };

    auto canonicalNormal = [](const gp_Dir& in) -> gp_Dir
    {
        double x = in.X(), y = in.Y(), z = in.Z();
        const double a[3] = {std::abs(x), std::abs(y), std::abs(z)};
        int d = 0;
        if (a[1] > a[d]) d = 1;
        if (a[2] > a[d]) d = 2;
        const double dominant = d == 0 ? x : (d == 1 ? y : z);
        if (dominant < 0.0) { x = -x; y = -y; z = -z; }
        return gp_Dir(x, y, z);
    };
    auto normalKey = [&](const gp_Dir& n) -> NormalBucketKey
    {
        const gp_Dir c = canonicalNormal(n);
        constexpr double q = 1000000.0; // ~1e-6 normal quantization
        return { int(std::llround(c.X() * q)), int(std::llround(c.Y() * q)), int(std::llround(c.Z() * q)) };
    };

    std::map<NormalBucketKey, std::vector<BucketFace>> buckets;
    for (int i = 0; i < int(planar.size()); ++i)
    {
        const gp_Dir n = canonicalNormal(planar[std::size_t(i)].normal);
        const gp_Pnt& c = planar[std::size_t(i)].center;
        const double projection = c.X()*n.X() + c.Y()*n.Y() + c.Z()*n.Z();
        buckets[normalKey(n)].push_back({i, projection});
    }

    for (auto& kv : buckets)
    {
        auto& bf = kv.second;
        if (bf.size() < 2) continue;
        std::sort(bf.begin(), bf.end(), [](const BucketFace& a, const BucketFace& b)
        {
            return a.projection < b.projection;
        });
        const double pMin = bf.front().projection;
        const double pMax = bf.back().projection;
        const double span = pMax - pMin;
        if (!(span > tol)) continue;
        const double extremeTol = std::max(tol * 20.0, std::abs(span) * 1.0e-8);

        std::vector<int> low, high;
        for (const BucketFace& f : bf)
        {
            if (std::abs(f.projection - pMin) <= extremeTol) low.push_back(f.planarIndex);
            if (std::abs(f.projection - pMax) <= extremeTol) high.push_back(f.planarIndex);
        }

        for (int ia : low)
        {
            for (int ib : high)
            {
                if (stop && stop()) return interrupted();
                if (ia == ib) continue;
                PlaneFace a = planar[std::size_t(ia)];
                PlaneFace b = planar[std::size_t(ib)];

                gp_Vec tr(a.center, b.center);
                double distance = tr.Magnitude();
                if (!(distance > tol)) continue;
                gp_Dir dir(tr);
                if (std::abs(a.normal.Dot(dir)) < kParallel) continue;

                const double areaScale = std::max({a.area, b.area, tol * tol});
                if (std::abs(a.area - b.area) > areaScale * 2.0e-3) continue;

                // V8.5 全局 Sweep 一致性：一个严格平移拉伸体的体积必须等于
                // 端面净面积（含孔洞扣除）乘扫掠距离。这样可直接排除“侧壁恰好
                // 也有一对相同平面，但并不是整个实体端盖”的假候选。
                const double meanCapArea = 0.5 * (a.area + b.area);
                const double predictedVolume = meanCapArea * distance;
                const double volumeScale = std::max({solidVolume, predictedVolume, tol * tol * tol});
                const double sweepVolumeRelError = std::abs(predictedVolume - solidVolume) / volumeScale;
                constexpr double kSweepVolumeRelTol = 5.0e-3; // 0.5%，兼容 STEP/OCC 数值误差
                if (solidVolume > tol * tol * tol && sweepVolumeRelError > kSweepVolumeRelTol)
                    continue;
                const bool matched = translatedBoundaryMatches(a.face, b.face, tr);
                if (stop && stop()) return interrupted();
                if (!matched) continue;

                // 保证方向稳定：优先 +X/+Y/+Z，避免同一几何每次 Source/Target 翻转。
                const double comps[3] = {tr.X(), tr.Y(), tr.Z()};
                int dominant = 0;
                if (std::abs(comps[1]) > std::abs(comps[dominant])) dominant = 1;
                if (std::abs(comps[2]) > std::abs(comps[dominant])) dominant = 2;
                if (comps[dominant] < 0.0)
                {
                    std::swap(a, b);
                    tr.Reverse();
                    distance = tr.Magnitude();
                    dir = gp_Dir(tr);
                }

                QVariantMap c;
                c.insert(QStringLiteral("sourceLocalFaceIndex"), a.localId);
                c.insert(QStringLiteral("targetLocalFaceIndex"), b.localId);
                const QVector3D translation(float(tr.X()), float(tr.Y()), float(tr.Z()));
                const QVector3D direction(float(dir.X()), float(dir.Y()), float(dir.Z()));
                c.insert(QStringLiteral("translation"), QVariant::fromValue(translation));
                c.insert(QStringLiteral("direction"), QVariant::fromValue(direction));
                c.insert(QStringLiteral("distance"), distance);
                c.insert(QStringLiteral("sourceArea"), a.area);
                c.insert(QStringLiteral("targetArea"), b.area);
                c.insert(QStringLiteral("solidVolume"), solidVolume);
                c.insert(QStringLiteral("predictedSweepVolume"), predictedVolume);
                c.insert(QStringLiteral("sweepVolumeRelativeError"), sweepVolumeRelError);
                // score 越大越优：先看整体验证，再把扫掠长度作为同分候选的次要偏好。
                c.insert(QStringLiteral("score"), 1.0 / (1.0 + sweepVolumeRelError));
                c.insert(QStringLiteral("candidateKind"), QStringLiteral("translation"));
                c.insert(QStringLiteral("sourcePlanar"), true);
                candidates.push_back(c);
            }
        }
    }

    // Tier B: Relaxed topological general sweep recognition (supports tapered/frustum,
    // slanted non-parallel planar caps, and curved/terrain caps with Prism_3D).
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(solid, TopAbs_EDGE, edges);
    if (!(stop && stop()) && faces.Extent() <= 96 && edges.Extent() <= 320)
    {
        std::set<std::pair<int, int>> existingCapPairs;
        for (const QVariant& item : candidates)
        {
            const QVariantMap m = item.toMap();
            const int a = m.value(QStringLiteral("sourceLocalFaceIndex")).toInt();
            const int b = m.value(QStringLiteral("targetLocalFaceIndex")).toInt();
            existingCapPairs.insert({std::min(a, b), std::max(a, b)});
        }

        TopTools_IndexedMapOfShape vertices;
        TopExp::MapShapes(solid, TopAbs_VERTEX, vertices);
        const int nFaces = faces.Extent();
        const int nEdges = edges.Extent();
        const int nVerts = vertices.Extent();

        if (nFaces >= 3 && nEdges >= 3 && nVerts >= 2)
        {
            struct GeneralFaceInfo
            {
                bool planar = false;
                int wireCount = 0;
                double area = 0.0;
                gp_Pnt center;
                std::vector<int> verts;
                std::vector<int> edges;
            };
            std::vector<GeneralFaceInfo> gf(std::size_t(nFaces + 1));
            for (int f = 1; f <= nFaces; ++f)
            {
                const TopoDS_Face face = TopoDS::Face(faces(f));
                TopTools_IndexedMapOfShape fw, fe, fv;
                TopExp::MapShapes(face, TopAbs_WIRE, fw);
                TopExp::MapShapes(face, TopAbs_EDGE, fe);
                TopExp::MapShapes(face, TopAbs_VERTEX, fv);
                gf[std::size_t(f)].wireCount = fw.Extent();
                for (int i = 1; i <= fe.Extent(); ++i)
                    gf[std::size_t(f)].edges.push_back(edges.FindIndex(fe(i)));
                for (int i = 1; i <= fv.Extent(); ++i)
                    gf[std::size_t(f)].verts.push_back(vertices.FindIndex(fv(i)));
                std::sort(gf[std::size_t(f)].edges.begin(), gf[std::size_t(f)].edges.end());
                std::sort(gf[std::size_t(f)].verts.begin(), gf[std::size_t(f)].verts.end());
                try
                {
                    BRepAdaptor_Surface adaptor(face, true);
                    gf[std::size_t(f)].planar = (adaptor.GetType() == GeomAbs_Plane);
                    GProp_GProps props;
                    BRepGProp::SurfaceProperties(face, props);
                    gf[std::size_t(f)].area = std::max(0.0, props.Mass());
                    gf[std::size_t(f)].center = props.CentreOfMass();
                }
                catch (...) {}
            }

            std::vector<std::pair<int, int>> edgeVerts(std::size_t(nEdges + 1), {0, 0});
            std::vector<double> edgeLen(std::size_t(nEdges + 1), 0.0);
            std::vector<gp_Vec> edgeChord(std::size_t(nEdges + 1), gp_Vec(0, 0, 0));
            for (int e = 1; e <= nEdges; ++e)
            {
                const TopoDS_Edge edge = TopoDS::Edge(edges(e));
                TopoDS_Vertex v1, v2;
                TopExp::Vertices(edge, v1, v2, true);
                if (!v1.IsNull() && !v2.IsNull())
                {
                    edgeVerts[std::size_t(e)] = {vertices.FindIndex(v1), vertices.FindIndex(v2)};
                    edgeChord[std::size_t(e)] = gp_Vec(BRep_Tool::Pnt(v1), BRep_Tool::Pnt(v2));
                }
                edgeLen[std::size_t(e)] = edgeLength(edge);
            }

            for (int fi = 1; fi <= nFaces; ++fi)
            {
                if (stop && stop()) return interrupted();
                const auto& a = gf[std::size_t(fi)];
                if (a.edges.empty() || a.wireCount <= 0 || !(a.area > tol2))
                    continue;
                for (int fj = fi + 1; fj <= nFaces; ++fj)
                {
                    if (stop && stop()) return interrupted();
                    if (existingCapPairs.count({fi, fj}))
                        continue;
                    const auto& b = gf[std::size_t(fj)];
                    if (b.wireCount != a.wireCount || b.edges.size() != a.edges.size() || !(b.area > tol2))
                        continue;

                    // Disjoint vertex partition: V(a) U V(b) == V(solid), V(a) ^ V(b) == empty.
                    if (int(a.verts.size() + b.verts.size()) != nVerts)
                        continue;
                    bool disjointVerts = true;
                    {
                        std::size_t ia = 0, ib = 0;
                        while (ia < a.verts.size() && ib < b.verts.size())
                        {
                            if (a.verts[ia] == b.verts[ib]) { disjointVerts = false; break; }
                            if (a.verts[ia] < b.verts[ib]) ++ia;
                            else ++ib;
                        }
                    }
                    if (!disjointVerts)
                        continue;

                    std::vector<bool> isVertA(std::size_t(nVerts + 1), false);
                    for (int v : a.verts) isVertA[std::size_t(v)] = true;
                    std::vector<bool> isEdgeA(std::size_t(nEdges + 1), false);
                    std::vector<bool> isEdgeB(std::size_t(nEdges + 1), false);
                    for (int e : a.edges) isEdgeA[std::size_t(e)] = true;
                    for (int e : b.edges) isEdgeB[std::size_t(e)] = true;

                    // All remaining edges must be lateral edges connecting cap A and cap B.
                    bool validLateralEdges = true;
                    std::vector<int> lateralEdges;
                    gp_Vec sumLatVec(0, 0, 0);
                    double sumLatLen = 0.0;
                    for (int e = 1; e <= nEdges; ++e)
                    {
                        if (isEdgeA[std::size_t(e)] || isEdgeB[std::size_t(e)])
                            continue;
                        const auto [v1, v2] = edgeVerts[std::size_t(e)];
                        if (v1 <= 0 || v2 <= 0 || isVertA[std::size_t(v1)] == isVertA[std::size_t(v2)])
                        {
                            validLateralEdges = false;
                            break;
                        }
                        if (!(edgeLen[std::size_t(e)] > tol))
                        {
                            validLateralEdges = false;
                            break;
                        }
                        gp_Vec vec = edgeChord[std::size_t(e)];
                        if (!isVertA[std::size_t(v1)])
                            vec.Reverse();
                        sumLatVec += vec;
                        sumLatLen += edgeLen[std::size_t(e)];
                        lateralEdges.push_back(e);
                    }
                    if (!validLateralEdges || lateralEdges.empty())
                        continue;

                    const double meanLatLen = sumLatLen / double(lateralEdges.size());
                    if (!(meanLatLen > tol))
                        continue;

                    // Check every remaining face bridges cap A and cap B without internal rings.
                    bool validSides = true;
                    for (int fk = 1; fk <= nFaces; ++fk)
                    {
                        if (fk == fi || fk == fj)
                            continue;
                        bool touchesA = false, touchesB = false;
                        for (int e : gf[std::size_t(fk)].edges)
                        {
                            if (isEdgeA[std::size_t(e)]) touchesA = true;
                            else if (isEdgeB[std::size_t(e)]) touchesB = true;
                        }
                        if (!touchesA || !touchesB)
                        {
                            validSides = false;
                            break;
                        }
                    }
                    if (!validSides)
                        continue;

                    // Tier B-Rev: Rotational sweep check (planar congruent caps connected by
                    // coaxial circular-arc lateral edges around a shared axis of revolution).
                    if (a.planar && b.planar &&
                        std::abs(a.area - b.area) <= 0.05 * std::max(a.area, b.area))
                    {
                        bool allCircles = true;
                        bool axisInit = false;
                        gp_Ax1 revAxis;
                        double sumTheta = 0.0;
                        double thetaMin = 100.0;
                        double thetaMax = 0.0;
                        const double axisDistTol = std::max({tol * 50.0, diag * 1.0e-3, double(Precision::Confusion()) * 50.0});
                        for (int e : lateralEdges)
                        {
                            try
                            {
                                BRepAdaptor_Curve curve(TopoDS::Edge(edges(e)));
                                if (curve.GetType() != GeomAbs_Circle)
                                {
                                    allCircles = false;
                                    break;
                                }
                                const gp_Circ circ = curve.Circle();
                                const gp_Ax1 cAx = circ.Axis();
                                const double dTheta = std::abs(curve.LastParameter() - curve.FirstParameter());
                                if (dTheta <= 0.01 || dTheta >= 2.0 * 3.14159265358979323846 - 0.01)
                                {
                                    allCircles = false;
                                    break;
                                }
                                if (!axisInit)
                                {
                                    revAxis = cAx;
                                    axisInit = true;
                                }
                                else
                                {
                                    if (std::abs(cAx.Direction().Dot(revAxis.Direction())) < 0.995)
                                    {
                                        allCircles = false;
                                        break;
                                    }
                                    const gp_Lin line(revAxis);
                                    if (line.Distance(cAx.Location()) > axisDistTol)
                                    {
                                        allCircles = false;
                                        break;
                                    }
                                }
                                sumTheta += dTheta;
                                thetaMin = std::min(thetaMin, dTheta);
                                thetaMax = std::max(thetaMax, dTheta);
                            }
                            catch (...)
                            {
                                allCircles = false;
                                break;
                            }
                        }
                        if (allCircles && axisInit && (thetaMax - thetaMin) <= 0.05)
                        {
                            bool sidesAxisymmetric = true;
                            const gp_Lin revLine(revAxis);
                            for (int fk = 1; fk <= nFaces; ++fk)
                            {
                                if (fk == fi || fk == fj)
                                    continue;
                                try
                                {
                                    BRepAdaptor_Surface surf(TopoDS::Face(faces(fk)), true);
                                    const GeomAbs_SurfaceType st = surf.GetType();
                                    gp_Ax1 surfAx;
                                    bool checkAx = false;
                                    if (st == GeomAbs_Plane)
                                    {
                                        if (std::abs(surf.Plane().Axis().Direction().Dot(revAxis.Direction())) < 0.995)
                                            sidesAxisymmetric = false;
                                    }
                                    else if (st == GeomAbs_Cylinder)
                                    {
                                        surfAx = surf.Cylinder().Axis();
                                        checkAx = true;
                                    }
                                    else if (st == GeomAbs_Cone)
                                    {
                                        surfAx = surf.Cone().Axis();
                                        checkAx = true;
                                    }
                                    else if (st == GeomAbs_Torus)
                                    {
                                        surfAx = surf.Torus().Axis();
                                        checkAx = true;
                                    }
                                    else if (st != GeomAbs_SurfaceOfRevolution)
                                    {
                                        sidesAxisymmetric = false;
                                    }
                                    if (checkAx)
                                    {
                                        if (std::abs(surfAx.Direction().Dot(revAxis.Direction())) < 0.995 ||
                                            revLine.Distance(surfAx.Location()) > axisDistTol)
                                            sidesAxisymmetric = false;
                                    }
                                }
                                catch (...)
                                {
                                    sidesAxisymmetric = false;
                                }
                                if (!sidesAxisymmetric)
                                    break;
                            }
                            if (sidesAxisymmetric)
                            {
                                gp_Vec rTr(a.center, b.center);
                                if (rTr.Magnitude() <= tol)
                                    rTr = sumLatVec * (1.0 / double(lateralEdges.size()));
                                if (rTr.Magnitude() > tol)
                                {
                                    int rSrc = fi;
                                    int rDst = fj;
                                    const double comps[3] = {rTr.X(), rTr.Y(), rTr.Z()};
                                    int dominant = 0;
                                    if (std::abs(comps[1]) > std::abs(comps[dominant])) dominant = 1;
                                    if (std::abs(comps[2]) > std::abs(comps[dominant])) dominant = 2;
                                    if (comps[dominant] < 0.0)
                                    {
                                        std::swap(rSrc, rDst);
                                        rTr.Reverse();
                                    }
                                    gp_Dir rDir(rTr);
                                    const double meanTheta = sumTheta / double(lateralEdges.size());
                                    const double predictedVol = 0.5 * (a.area + b.area) * meanLatLen;
                                    const double volScale = std::max({solidVolume, predictedVol, tol * tol * tol});
                                    const double relErr = std::abs(predictedVol - solidVolume) / volScale;
                                    QVariantMap c;
                                    c.insert(QStringLiteral("sourceLocalFaceIndex"), rSrc);
                                    c.insert(QStringLiteral("targetLocalFaceIndex"), rDst);
                                    c.insert(QStringLiteral("translation"),
                                             QVariant::fromValue(QVector3D(float(rTr.X()), float(rTr.Y()), float(rTr.Z()))));
                                    c.insert(QStringLiteral("direction"),
                                             QVariant::fromValue(QVector3D(float(rDir.X()), float(rDir.Y()), float(rDir.Z()))));
                                    c.insert(QStringLiteral("distance"), meanLatLen);
                                    c.insert(QStringLiteral("sourceArea"), gf[std::size_t(rSrc)].area);
                                    c.insert(QStringLiteral("targetArea"), gf[std::size_t(rDst)].area);
                                    c.insert(QStringLiteral("solidVolume"), solidVolume);
                                    c.insert(QStringLiteral("predictedSweepVolume"), predictedVol);
                                    c.insert(QStringLiteral("sweepVolumeRelativeError"), relErr);
                                    c.insert(QStringLiteral("score"), 0.90);
                                    c.insert(QStringLiteral("candidateKind"), QStringLiteral("rotational"));
                                    c.insert(QStringLiteral("rotationAngleDeg"),
                                             meanTheta * (180.0 / 3.14159265358979323846));
                                    c.insert(QStringLiteral("sourcePlanar"), true);
                                    candidates.push_back(c);
                                    continue;
                                }
                            }
                        }
                    }

                    // Tier B-Path: General curved-path sweep recognition (e.g., 3D spline/arc pipes
                    // and elbows whose lateral edges curve cleanly between two topologically matched caps).
                    {
                        bool hasCurvedLateral = false;
                        for (int e : lateralEdges)
                        {
                            const double chord = edgeChord[std::size_t(e)].Magnitude();
                            if (edgeLen[std::size_t(e)] > chord * 1.02)
                            {
                                hasCurvedLateral = true;
                                break;
                            }
                            try
                            {
                                BRepAdaptor_Curve curve(TopoDS::Edge(edges(e)));
                                if (curve.GetType() != GeomAbs_Line)
                                {
                                    hasCurvedLateral = true;
                                    break;
                                }
                            }
                            catch (...) {}
                        }

                        if (hasCurvedLateral &&
                            std::min(a.area, b.area) > 0.05 * std::max(a.area, b.area))
                        {
                            struct TangPair { gp_Dir startDir; gp_Dir endDir; bool ok = false; };
                            std::vector<TangPair> tangs;
                            tangs.reserve(lateralEdges.size());
                            gp_Vec sumStart(0, 0, 0), sumEnd(0, 0, 0);
                            bool tangOk = true;
                            for (int e : lateralEdges)
                            {
                                const auto [v1, v2] = edgeVerts[std::size_t(e)];
                                const int vA = isVertA[std::size_t(v1)] ? v1 : v2;
                                const int vB = isVertA[std::size_t(v1)] ? v2 : v1;
                                const gp_Pnt pA = BRep_Tool::Pnt(TopoDS::Vertex(vertices(vA)));
                                try
                                {
                                    BRepAdaptor_Curve curve(TopoDS::Edge(edges(e)));
                                    const double u0 = curve.FirstParameter();
                                    const double u1 = curve.LastParameter();
                                    gp_Pnt p0, p1;
                                    gp_Vec d0, d1;
                                    curve.D1(u0, p0, d0);
                                    curve.D1(u1, p1, d1);
                                    gp_Vec tStart = (p0.Distance(pA) <= p1.Distance(pA)) ? d0 : -d1;
                                    gp_Vec tEnd = (p0.Distance(pA) <= p1.Distance(pA)) ? d1 : -d0;
                                    if (tStart.Magnitude() <= 1.0e-9 || tEnd.Magnitude() <= 1.0e-9)
                                    {
                                        tangOk = false;
                                        break;
                                    }
                                    tStart.Normalize();
                                    tEnd.Normalize();
                                    sumStart += tStart;
                                    sumEnd += tEnd;
                                    tangs.push_back({gp_Dir(tStart), gp_Dir(tEnd), true});
                                }
                                catch (...)
                                {
                                    tangOk = false;
                                    break;
                                }
                            }

                            if (tangOk && sumStart.Magnitude() > 1.0e-6 && sumEnd.Magnitude() > 1.0e-6)
                            {
                                const gp_Dir meanStartDir(sumStart);
                                const gp_Dir meanEndDir(sumEnd);
                                for (const TangPair& tp : tangs)
                                {
                                    if (tp.startDir.Dot(meanStartDir) <= 0.60 ||
                                        tp.endDir.Dot(meanEndDir) <= 0.60)
                                    {
                                        tangOk = false;
                                        break;
                                    }
                                }
                            }
                            else
                            {
                                tangOk = false;
                            }

                            if (tangOk)
                            {
                                const gp_Dir meanStartDir(sumStart);
                                int srcIdx = fi;
                                int dstIdx = fj;
                                gp_Vec tr(a.center, b.center);
                                if (tr.Magnitude() <= tol)
                                    tr = gp_Vec(meanStartDir) * meanLatLen;
                                if (!a.planar && b.planar)
                                {
                                    srcIdx = fj;
                                    dstIdx = fi;
                                    tr.Reverse();
                                }
                                else if (a.planar == b.planar)
                                {
                                    const gp_Vec refVec = tr.Magnitude() > tol ? tr : gp_Vec(meanStartDir);
                                    const double comps[3] = {refVec.X(), refVec.Y(), refVec.Z()};
                                    int dominant = 0;
                                    if (std::abs(comps[1]) > std::abs(comps[dominant])) dominant = 1;
                                    if (std::abs(comps[2]) > std::abs(comps[dominant])) dominant = 2;
                                    if (comps[dominant] < 0.0)
                                    {
                                        std::swap(srcIdx, dstIdx);
                                        tr.Reverse();
                                    }
                                }
                                const gp_Dir dir = tr.Magnitude() > tol ? gp_Dir(tr) : meanStartDir;
                                const auto& src = gf[std::size_t(srcIdx)];
                                const auto& dst = gf[std::size_t(dstIdx)];
                                const double meanCapArea = 0.5 * (src.area + dst.area);
                                const double predictedVolume = meanCapArea * meanLatLen;
                                const double volumeScale = std::max({solidVolume, predictedVolume, tol * tol * tol});
                                const double relErr = std::abs(predictedVolume - solidVolume) / volumeScale;
                                const double score = (src.planar && dst.planar) ? 0.88 : (src.planar ? 0.80 : 0.72);

                                QVariantMap c;
                                c.insert(QStringLiteral("sourceLocalFaceIndex"), srcIdx);
                                c.insert(QStringLiteral("targetLocalFaceIndex"), dstIdx);
                                c.insert(QStringLiteral("translation"),
                                         QVariant::fromValue(QVector3D(float(tr.X()), float(tr.Y()), float(tr.Z()))));
                                c.insert(QStringLiteral("direction"),
                                         QVariant::fromValue(QVector3D(float(dir.X()), float(dir.Y()), float(dir.Z()))));
                                c.insert(QStringLiteral("distance"), meanLatLen);
                                c.insert(QStringLiteral("sourceArea"), src.area);
                                c.insert(QStringLiteral("targetArea"), dst.area);
                                c.insert(QStringLiteral("solidVolume"), solidVolume);
                                c.insert(QStringLiteral("predictedSweepVolume"), predictedVolume);
                                c.insert(QStringLiteral("sweepVolumeRelativeError"), relErr);
                                c.insert(QStringLiteral("score"), score);
                                c.insert(QStringLiteral("candidateKind"), QStringLiteral("curved_path"));
                                c.insert(QStringLiteral("sourcePlanar"), src.planar);
                                candidates.push_back(c);
                                continue;
                            }
                        }
                    }

                    gp_Vec tr(a.center, b.center);
                    if (tr.Magnitude() <= tol)
                        tr = sumLatVec * (1.0 / double(lateralEdges.size()));
                    if (tr.Magnitude() <= tol)
                        continue;
                    gp_Dir dir(tr);
                    bool dirConsistent = true;
                    for (int e : lateralEdges)
                    {
                        gp_Vec vec = edgeChord[std::size_t(e)];
                        if (!isVertA[std::size_t(edgeVerts[std::size_t(e)].first)])
                            vec.Reverse();
                        if (vec.Magnitude() > tol && gp_Dir(vec).Dot(dir) < 0.05)
                        {
                            dirConsistent = false;
                            break;
                        }
                    }
                    if (!dirConsistent)
                        continue;

                    int srcIdx = fi;
                    int dstIdx = fj;
                    const bool aPlanar = a.planar;
                    const bool bPlanar = b.planar;
                    if (!aPlanar && bPlanar)
                    {
                        srcIdx = fj;
                        dstIdx = fi;
                        tr.Reverse();
                        dir = gp_Dir(tr);
                    }
                    else if (aPlanar == bPlanar)
                    {
                        const double comps[3] = {tr.X(), tr.Y(), tr.Z()};
                        int dominant = 0;
                        if (std::abs(comps[1]) > std::abs(comps[dominant])) dominant = 1;
                        if (std::abs(comps[2]) > std::abs(comps[dominant])) dominant = 2;
                        if (comps[dominant] < 0.0)
                        {
                            std::swap(srcIdx, dstIdx);
                            tr.Reverse();
                            dir = gp_Dir(tr);
                        }
                    }

                    const auto& src = gf[std::size_t(srcIdx)];
                    const auto& dst = gf[std::size_t(dstIdx)];
                    const double meanCapArea = 0.5 * (src.area + dst.area);
                    const double predictedVolume = meanCapArea * meanLatLen;
                    const double volumeScale = std::max({solidVolume, predictedVolume, tol * tol * tol});
                    const double relErr = std::abs(predictedVolume - solidVolume) / volumeScale;
                    const double score = (src.planar && dst.planar) ? 0.85 : (src.planar ? 0.75 : 0.65);

                    QVariantMap c;
                    c.insert(QStringLiteral("sourceLocalFaceIndex"), srcIdx);
                    c.insert(QStringLiteral("targetLocalFaceIndex"), dstIdx);
                    c.insert(QStringLiteral("translation"),
                             QVariant::fromValue(QVector3D(float(tr.X()), float(tr.Y()), float(tr.Z()))));
                    c.insert(QStringLiteral("direction"),
                             QVariant::fromValue(QVector3D(float(dir.X()), float(dir.Y()), float(dir.Z()))));
                    c.insert(QStringLiteral("distance"), meanLatLen);
                    c.insert(QStringLiteral("sourceArea"), src.area);
                    c.insert(QStringLiteral("targetArea"), dst.area);
                    c.insert(QStringLiteral("solidVolume"), solidVolume);
                    c.insert(QStringLiteral("predictedSweepVolume"), predictedVolume);
                    c.insert(QStringLiteral("sweepVolumeRelativeError"), relErr);
                    c.insert(QStringLiteral("score"), score);
                    c.insert(QStringLiteral("candidateKind"), QStringLiteral("general"));
                    c.insert(QStringLiteral("sourcePlanar"), src.planar);
                    candidates.push_back(c);
                }
            }
        }
    }

    // 排序优先保证 Strict Translation (score ~1.0) > Planar-to-Planar General (0.85) > Planar-to-Curved (0.75).
    std::sort(candidates.begin(), candidates.end(), [](const QVariant& va, const QVariant& vb)
    {
        const QVariantMap a = va.toMap();
        const QVariantMap b = vb.toMap();
        const double sa = a.value(QStringLiteral("score")).toDouble();
        const double sb = b.value(QStringLiteral("score")).toDouble();
        if (std::abs(sa - sb) > 1.0e-6) return sa > sb;
        const double ea = a.value(QStringLiteral("sweepVolumeRelativeError")).toDouble();
        const double eb = b.value(QStringLiteral("sweepVolumeRelativeError")).toDouble();
        if (std::abs(ea - eb) > 1.0e-12) return ea < eb;
        const double da = a.value(QStringLiteral("distance")).toDouble();
        const double db = b.value(QStringLiteral("distance")).toDouble();
        if (std::abs(da - db) > 1.0e-12) return da > db;
        return a.value(QStringLiteral("sourceLocalFaceIndex")).toInt() <
               b.value(QStringLiteral("sourceLocalFaceIndex")).toInt();
    });

    out.insert(QStringLiteral("candidates"), candidates);
    out.insert(QStringLiteral("candidateCount"), candidates.size());
    out.insert(QStringLiteral("sweepable"), !candidates.isEmpty());
    out.insert(QStringLiteral("ambiguous"), candidates.size() > 1);
    if (candidates.isEmpty())
        out.insert(QStringLiteral("message"), QStringLiteral("没有找到可自动映射或扫掠的端面候选，可使用辅助分块或手动 Source/Target 兜底。"));
    else if (candidates.size() == 1)
        out.insert(QStringLiteral("message"), QStringLiteral("检测到 1 组可扫掠的 Source/Target 端面候选，方向和距离可自动确定。"));
    else
        out.insert(QStringLiteral("message"), QStringLiteral("检测到 %1 组扫掠候选方向，将按全局约束协调选择。").arg(candidates.size()));
    return out;
}
} // namespace SmeshSweepAnalysis

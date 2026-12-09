#pragma once

#include <Bnd_Box.hxx>
#include <BOPAlgo_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_FindPlane.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <ElSLib.hxx>
#include <GProp_GProps.hxx>
#include <Geom_Plane.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <ShapeFix_Face.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <QString>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace OccPlanarFaceBuilder
{
struct Result
{
    std::vector<TopoDS_Face> faces;
    std::vector<TopoDS_Edge> openEdges;
    int inputEdges = 0;
    int splitEdges = 0;
    int mergedOrDuplicateEdges = 0;
    int danglingEdges = 0;
    int invalidFaces = 0;
    QString error;
};

inline bool detectCommonPlane(const TopoDS_Shape& shape, gp_Pln& outPlane, double tol = 1.0e-5)
{
    if (shape.IsNull())
        return false;
    try
    {
        BRepBuilderAPI_FindPlane finder(shape, tol);
        if (finder.Found() && !finder.Plane().IsNull())
        {
            outPlane = finder.Plane()->Pln();
            return true;
        }
    }
    catch (const Standard_Failure&)
    {
    }

    double zMin = std::numeric_limits<double>::max();
    double zMax = std::numeric_limits<double>::lowest();
    bool hasVertex = false;
    for (TopExp_Explorer exp(shape, TopAbs_VERTEX); exp.More(); exp.Next())
    {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(exp.Current()));
        zMin = std::min(zMin, p.Z());
        zMax = std::max(zMax, p.Z());
        hasVertex = true;
    }
    if (hasVertex && (zMax - zMin) <= tol)
    {
        outPlane = gp_Pln(gp_Pnt(0.0, 0.0, 0.5 * (zMin + zMax)), gp::DZ());
        return true;
    }
    return false;
}

inline TopoDS_Shape facesToShape(const std::vector<TopoDS_Face>& faces)
{
    if (faces.empty())
        return TopoDS_Shape();
    if (faces.size() == 1)
        return faces.front();
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    for (const auto& f : faces)
        builder.Add(compound, f);
    return compound;
}

inline Result build(const TopoDS_Shape& edgeShape, const gp_Pln& plane, double fuzzyTol = 0.0)
{
    Result res;
    if (edgeShape.IsNull())
        return res;

    std::vector<TopoDS_Edge> validEdges;
    Bnd_Box bbox;
    for (TopExp_Explorer exp(edgeShape, TopAbs_EDGE); exp.More(); exp.Next())
    {
        const TopoDS_Edge edge = TopoDS::Edge(exp.Current());
        if (edge.IsNull() || BRep_Tool::Degenerated(edge))
            continue;
        GProp_GProps lProps;
        BRepGProp::LinearProperties(edge, lProps);
        if (std::abs(lProps.Mass()) <= 1.0e-12)
            continue;
        validEdges.push_back(edge);
        BRepBndLib::Add(edge, bbox, false);
    }

    res.inputEdges = static_cast<int>(validEdges.size());
    if (validEdges.empty() || bbox.IsVoid())
        return res;

    Standard_Real x0 = 0.0, y0 = 0.0, z0 = 0.0;
    Standard_Real x1 = 0.0, y1 = 0.0, z1 = 0.0;
    bbox.Get(x0, y0, z0, x1, y1, z1);

    double uMin = std::numeric_limits<double>::max();
    double uMax = std::numeric_limits<double>::lowest();
    double vMin = std::numeric_limits<double>::max();
    double vMax = std::numeric_limits<double>::lowest();
    for (int ix = 0; ix < 2; ++ix)
    {
        for (int iy = 0; iy < 2; ++iy)
        {
            for (int iz = 0; iz < 2; ++iz)
            {
                const gp_Pnt pt(ix ? x1 : x0, iy ? y1 : y0, iz ? z1 : z0);
                Standard_Real u = 0.0, v = 0.0;
                ElSLib::Parameters(plane, pt, u, v);
                uMin = std::min(uMin, double(u));
                uMax = std::max(uMax, double(u));
                vMin = std::min(vMin, double(v));
                vMax = std::max(vMax, double(v));
            }
        }
    }

    const double diag = std::hypot(uMax - uMin, vMax - vMin);
    if (!std::isfinite(diag) || diag <= 1.0e-12)
        return res;

    const double tol = (fuzzyTol > 0.0) ? fuzzyTol : std::clamp(diag * 1.0e-7, 1.0e-7, 1.0e-4);
    const double areaTol = tol * tol * 10.0;
    const double pad = std::max(1.0, 0.25 * diag);

    TopoDS_Face bgFace;
    try
    {
        bgFace = BRepBuilderAPI_MakeFace(plane, uMin - pad, uMax + pad, vMin - pad, vMax + pad).Face();
    }
    catch (const Standard_Failure& ex)
    {
        const char* msg = ex.GetMessageString();
        res.error = msg ? QString::fromLocal8Bit(msg) : QStringLiteral("OCC 背景平面构造失败。");
        return res;
    }

    BOPAlgo_Splitter splitter;
    splitter.AddArgument(bgFace);
    for (const auto& e : validEdges)
        splitter.AddTool(e);
    splitter.SetFuzzyValue(tol);
    splitter.SetRunParallel(Standard_True);
    splitter.SetNonDestructive(Standard_True);
    splitter.Perform();
    if (splitter.HasErrors())
    {
        res.error = QStringLiteral("OCC 平面切分构面失败。");
        return res;
    }

    const TopoDS_Shape splitShape = splitter.Shape();
    if (splitShape.IsNull())
        return res;

    auto isOnBgFrame = [&](const TopoDS_Vertex& v) -> bool {
        if (v.IsNull())
            return false;
        Standard_Real u = 0.0, vCoord = 0.0;
        ElSLib::Parameters(plane, BRep_Tool::Pnt(v), u, vCoord);
        return (u < uMin - 0.5 * pad) || (u > uMax + 0.5 * pad) ||
               (vCoord < vMin - 0.5 * pad) || (vCoord > vMax + 0.5 * pad);
    };

    auto touchesBgFrame = [&](const TopoDS_Shape& s) -> bool {
        for (TopExp_Explorer vExp(s, TopAbs_VERTEX); vExp.More(); vExp.Next())
        {
            if (isOnBgFrame(TopoDS::Vertex(vExp.Current())))
                return true;
        }
        return false;
    };

    auto faceArea = [](const TopoDS_Face& f) -> double {
        try
        {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(f, props);
            return std::abs(props.Mass());
        }
        catch (const Standard_Failure&)
        {
            return 0.0;
        }
    };

    auto fixAndValidate = [&](TopoDS_Face candidate) -> TopoDS_Face {
        if (candidate.IsNull())
            return TopoDS_Face();
        if (BRepCheck_Analyzer(candidate, Standard_True).IsValid())
            return candidate;
        try
        {
            ShapeFix_Face sff(candidate);
            sff.FixOrientation();
            sff.Perform();
            TopoDS_Face fixed = sff.Face();
            if (!fixed.IsNull() && BRepCheck_Analyzer(fixed, Standard_True).IsValid())
                return fixed;
        }
        catch (const Standard_Failure&)
        {
        }
        return TopoDS_Face();
    };

    auto rebuildWithoutSpurs = [&](const TopoDS_Face& rawFace) -> TopoDS_Face {
        TopTools_IndexedMapOfShape edgeMap;
        std::vector<int> counts;
        std::vector<TopoDS_Edge> orientedEdges;
        for (TopExp_Explorer eExp(rawFace, TopAbs_EDGE); eExp.More(); eExp.Next())
        {
            const TopoDS_Edge e = TopoDS::Edge(eExp.Current());
            if (e.IsNull() || BRep_Tool::Degenerated(e))
                continue;
            const int idx = edgeMap.FindIndex(e);
            if (idx == 0)
            {
                edgeMap.Add(e);
                counts.push_back(1);
                orientedEdges.push_back(e);
            }
            else
            {
                ++counts[static_cast<std::size_t>(idx - 1)];
            }
        }

        Handle(TopTools_HSequenceOfShape) boundaryEdges = new TopTools_HSequenceOfShape();
        for (std::size_t i = 0; i < counts.size(); ++i)
        {
            const TopAbs_Orientation ori = orientedEdges[i].Orientation();
            if (counts[i] == 1 && (ori == TopAbs_FORWARD || ori == TopAbs_REVERSED))
                boundaryEdges->Append(orientedEdges[i]);
        }
        if (boundaryEdges->IsEmpty())
            return TopoDS_Face();

        Handle(TopTools_HSequenceOfShape) wires = new TopTools_HSequenceOfShape();
        ShapeAnalysis_FreeBounds::ConnectEdgesToWires(boundaryEdges, tol, Standard_False, wires);
        if (wires->IsEmpty())
            return TopoDS_Face();

        TopoDS_Compound closedWires, openWires;
        ShapeAnalysis_FreeBounds::DispatchWires(wires, closedWires, openWires);

        struct WireItem
        {
            TopoDS_Wire wire;
            double area = 0.0;
        };
        std::vector<WireItem> closed;
        for (TopExp_Explorer wExp(closedWires, TopAbs_WIRE); wExp.More(); wExp.Next())
        {
            const TopoDS_Wire w = TopoDS::Wire(wExp.Current());
            BRepBuilderAPI_MakeFace fm(plane, w, Standard_True);
            if (!fm.IsDone() || fm.Face().IsNull())
                continue;
            const double a = faceArea(fm.Face());
            if (a > areaTol)
                closed.push_back({w, a});
        }
        if (closed.empty())
            return TopoDS_Face();

        std::sort(closed.begin(), closed.end(), [](const WireItem& l, const WireItem& r) {
            return l.area > r.area;
        });

        BRepBuilderAPI_MakeFace maker(plane, closed.front().wire, Standard_True);
        for (std::size_t i = 1; i < closed.size(); ++i)
            maker.Add(closed[i].wire);
        maker.Build();
        if (!maker.IsDone() || maker.Face().IsNull())
            return TopoDS_Face();

        try
        {
            ShapeFix_Face sff(maker.Face());
            sff.FixOrientation();
            sff.Perform();
            TopoDS_Face fixed = sff.Face();
            if (!fixed.IsNull() && BRepCheck_Analyzer(fixed, Standard_True).IsValid())
                return fixed;
        }
        catch (const Standard_Failure&)
        {
        }
        return TopoDS_Face();
    };

    for (TopExp_Explorer fExp(splitShape, TopAbs_FACE); fExp.More(); fExp.Next())
    {
        const TopoDS_Face f = TopoDS::Face(fExp.Current());
        if (f.IsNull() || touchesBgFrame(f))
            continue;

        bool hasSpurOrInternal = false;
        TopTools_IndexedMapOfShape seenFaceEdges;
        for (TopExp_Explorer eExp(f, TopAbs_EDGE); eExp.More(); eExp.Next())
        {
            const TopoDS_Edge e = TopoDS::Edge(eExp.Current());
            const TopAbs_Orientation ori = e.Orientation();
            if (ori == TopAbs_INTERNAL || ori == TopAbs_EXTERNAL || !seenFaceEdges.Add(e))
            {
                hasSpurOrInternal = true;
                break;
            }
        }

        const TopoDS_Face validated = hasSpurOrInternal ? rebuildWithoutSpurs(f) : fixAndValidate(f);
        if (validated.IsNull() || faceArea(validated) <= areaTol)
        {
            ++res.invalidFaces;
            continue;
        }
        res.faces.push_back(validated);
    }

    TopTools_IndexedMapOfShape usedBoundaryEdges;
    for (const auto& f : res.faces)
    {
        for (TopExp_Explorer eExp(f, TopAbs_EDGE); eExp.More(); eExp.Next())
            usedBoundaryEdges.Add(eExp.Current());
    }

    if (res.faces.size() >= 2)
    {
        try
        {
            BRepBuilderAPI_Sewing sewing(tol, Standard_True, Standard_True, Standard_True, Standard_False);
            for (const auto& f : res.faces)
                sewing.Add(f);
            sewing.Perform();
            const TopoDS_Shape sewed = sewing.SewedShape();
            if (!sewed.IsNull())
            {
                std::vector<TopoDS_Face> sewedFaces;
                for (TopExp_Explorer sExp(sewed, TopAbs_FACE); sExp.More(); sExp.Next())
                {
                    const TopoDS_Face sf = TopoDS::Face(sExp.Current());
                    if (!sf.IsNull() && BRepCheck_Analyzer(sf, Standard_True).IsValid() &&
                        faceArea(sf) > areaTol)
                    {
                        sewedFaces.push_back(sf);
                    }
                }
                if (sewedFaces.size() == res.faces.size())
                    res.faces = std::move(sewedFaces);
            }
        }
        catch (const Standard_Failure&)
        {
        }
    }

    TopTools_IndexedMapOfShape splitEdgeMap;
    for (TopExp_Explorer eExp(splitShape, TopAbs_EDGE); eExp.More(); eExp.Next())
    {
        const TopoDS_Edge e = TopoDS::Edge(eExp.Current());
        if (e.IsNull() || BRep_Tool::Degenerated(e) || touchesBgFrame(e))
            continue;
        if (!splitEdgeMap.Add(e))
            continue;
        if (!usedBoundaryEdges.Contains(e))
            res.openEdges.push_back(e);
    }
    res.splitEdges = splitEdgeMap.Extent();
    res.danglingEdges = static_cast<int>(res.openEdges.size());
    res.mergedOrDuplicateEdges = std::max(0, res.inputEdges - res.splitEdges);

    if (res.faces.empty())
    {
        res.openEdges = validEdges;
        res.danglingEdges = res.inputEdges;
    }
    return res;
}
} // namespace OccPlanarFaceBuilder

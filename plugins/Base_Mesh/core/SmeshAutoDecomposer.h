#pragma once
#include <SmeshWorkflowData.h>

#include <SmeshSweepAnalysis.h>

#include <QHash>
#include <QMap>
#include <QSet>
#include <QString>
#include <QVector>

#include <BOPAlgo_Builder.hxx>
#include <BOPAlgo_Splitter.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepTools_History.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <Precision.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Torus.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace SmeshAutoDecomposer
{
struct Result
{
    bool modified = false;
    TopoDS_Shape shape;
    QMap<int, QMap<int, QVector<int>>> controlImages;
    QVector<int> solidOwners;
    QHash<int, QString> solidTags;
};

using Logger = std::function<void(const QString&)>;

namespace detail
{
constexpr double kPi = 3.14159265358979323846;

inline double solidVolume(const TopoDS_Shape& shape)
{
    if (shape.IsNull())
        return 0.0;
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return std::abs(props.Mass());
}

inline double shapeArea(const TopoDS_Shape& face)
{
    if (face.IsNull())
        return 0.0;
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return std::abs(props.Mass());
}

inline gp_Pnt shapeCenter(const TopoDS_Shape& face)
{
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}

inline double shapeDiag(const TopoDS_Shape& shape)
{
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    if (box.IsVoid())
        return 0.0;
    Standard_Real x0 = 0.0, y0 = 0.0, z0 = 0.0, x1 = 0.0, y1 = 0.0, z1 = 0.0;
    box.Get(x0, y0, z0, x1, y1, z1);
    const double dx = std::max(0.0, double(x1 - x0));
    const double dy = std::max(0.0, double(y1 - y0));
    const double dz = std::max(0.0, double(z1 - z0));
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline void canonicalAxisDir(gp_Dir& dir)
{
    const double c[3] = {dir.X(), dir.Y(), dir.Z()};
    for (double v : c)
    {
        if (std::abs(v) > 1.0e-4)
        {
            if (v < 0.0)
                dir.Reverse();
            return;
        }
    }
}

inline bool isPlaneFace(const TopoDS_Face& face, gp_Pln& plnOut)
{
    try
    {
        BRepAdaptor_Surface surf(face, true);
        if (surf.GetType() != GeomAbs_Plane)
            return false;
        plnOut = surf.Plane();
        return true;
    }
    catch (...)
    {
        return false;
    }
}

inline bool faceAxis(const TopoDS_Face& face, gp_Ax1& axisOut, GeomAbs_SurfaceType& typeOut)
{
    try
    {
        BRepAdaptor_Surface surf(face, true);
        typeOut = surf.GetType();
        if (typeOut == GeomAbs_Cylinder)
        {
            axisOut = surf.Cylinder().Axis();
            return true;
        }
        if (typeOut == GeomAbs_Cone)
        {
            axisOut = surf.Cone().Axis();
            return true;
        }
        if (typeOut == GeomAbs_Torus)
        {
            axisOut = surf.Torus().Axis();
            return true;
        }
        return false;
    }
    catch (...)
    {
        return false;
    }
}

inline TopoDS_Face makeQuadSheet(const gp_Pnt& p0, const gp_Pnt& p1,
                                const gp_Pnt& p2, const gp_Pnt& p3)
{
    BRepBuilderAPI_MakePolygon poly;
    poly.Add(p0);
    poly.Add(p1);
    poly.Add(p2);
    poly.Add(p3);
    poly.Close();
    if (!poly.IsDone())
        return {};
    BRepBuilderAPI_MakeFace mf(poly.Wire(), Standard_True);
    if (!mf.IsDone())
        return {};
    return mf.Face();
}

struct SplitOutput
{
    bool ok = false;
    std::vector<TopoDS_Shape> solids;
    std::vector<std::vector<TopoDS_Shape>> modifiedPerDim[4];
};

inline bool runSplitterOnSolid(const TopoDS_Shape& solid,
                               const TopTools_ListOfShape& tools,
                               double fuzzyTol,
                               const std::vector<TopoDS_Shape>* trackedPerDim[4],
                               SplitOutput& out)
{
    out = SplitOutput{};
    if (solid.IsNull() || tools.IsEmpty())
        return false;
    const double origVol = solidVolume(solid);
    if (!(origVol > 0.0))
        return false;

    TopTools_ListOfShape args;
    args.Append(solid);
    BOPAlgo_Splitter splitter;
    splitter.SetArguments(args);
    splitter.SetTools(tools);
    splitter.SetRunParallel(Standard_False);
    splitter.SetNonDestructive(Standard_True);
    splitter.SetFuzzyValue(std::max(fuzzyTol, double(Precision::Confusion())));
    splitter.Perform();
    if (splitter.HasErrors())
        return false;

    TopTools_IndexedMapOfShape children;
    TopExp::MapShapes(splitter.Shape(), TopAbs_SOLID, children);
    if (children.Extent() <= 0)
        return false;

    double sumVol = 0.0;
    const double sliverLimit = std::max(origVol * 1.0e-6, 1.0e-20);
    for (int i = 1; i <= children.Extent(); ++i)
    {
        const double v = solidVolume(children(i));
        if (!(v > sliverLimit))
            return false;
        sumVol += v;
        out.solids.push_back(children(i));
    }
    if (std::abs(sumVol - origVol) > std::max(1.0e-4 * origVol, 1.0e-12))
        return false;

    for (int dim = 1; dim <= 3; ++dim)
    {
        if (!trackedPerDim[dim])
            continue;
        out.modifiedPerDim[dim].resize(trackedPerDim[dim]->size());
        for (std::size_t idx = 0; idx < trackedPerDim[dim]->size(); ++idx)
        {
            const TopoDS_Shape& origSub = (*trackedPerDim[dim])[idx];
            if (origSub.IsNull())
                continue;
            const TopTools_ListOfShape& modList = splitter.Modified(origSub);
            if (!modList.IsEmpty())
            {
                for (TopTools_ListIteratorOfListOfShape it(modList); it.More(); it.Next())
                    out.modifiedPerDim[dim][idx].push_back(it.Value());
            }
            else if (!splitter.IsDeleted(origSub))
            {
                out.modifiedPerDim[dim][idx].push_back(origSub);
            }
        }
    }
    out.ok = true;
    return true;
}

inline void applyBopHistoryToTracked(BOPAlgo_Splitter& splitter,
                                     std::vector<std::vector<TopoDS_Shape>> tracked[4])
{
    for (int dim = 1; dim <= 3; ++dim)
    {
        for (auto& bucket : tracked[dim])
        {
            std::vector<TopoDS_Shape> nextBucket;
            for (const TopoDS_Shape& s : bucket)
            {
                if (s.IsNull())
                    continue;
                const TopTools_ListOfShape& modList = splitter.Modified(s);
                if (!modList.IsEmpty())
                {
                    for (TopTools_ListIteratorOfListOfShape it(modList); it.More(); it.Next())
                        nextBucket.push_back(it.Value());
                }
                else if (!splitter.IsDeleted(s))
                {
                    nextBucket.push_back(s);
                }
            }
            bucket = std::move(nextBucket);
        }
    }
}

inline void applyUnifyHistoryToTracked(const TopoDS_Shape& beforeSolid,
                                       const TopoDS_Shape& afterSolid,
                                       const Handle(BRepTools_History)& hist,
                                       std::vector<std::vector<TopoDS_Shape>> tracked[4])
{
    if (beforeSolid.IsNull() || afterSolid.IsNull() || hist.IsNull())
        return;

    TopTools_IndexedMapOfShape subMaps[3];
    TopExp::MapShapes(beforeSolid, TopAbs_EDGE, subMaps[1]);
    TopExp::MapShapes(beforeSolid, TopAbs_FACE, subMaps[2]);

    for (auto& bucket : tracked[3])
    {
        std::vector<TopoDS_Shape> nextBucket;
        for (const TopoDS_Shape& s : bucket)
        {
            if (s.IsSame(beforeSolid))
                nextBucket.push_back(afterSolid);
            else
                nextBucket.push_back(s);
        }
        bucket = std::move(nextBucket);
    }

    for (int dim = 1; dim <= 2; ++dim)
    {
        for (auto& bucket : tracked[dim])
        {
            std::vector<TopoDS_Shape> nextBucket;
            for (const TopoDS_Shape& s : bucket)
            {
                if (s.IsNull())
                    continue;
                if (!subMaps[dim].Contains(s))
                {
                    nextBucket.push_back(s);
                    continue;
                }
                const TopTools_ListOfShape& modList = hist->Modified(s);
                if (!modList.IsEmpty())
                {
                    for (TopTools_ListIteratorOfListOfShape it(modList); it.More(); it.Next())
                        nextBucket.push_back(it.Value());
                }
                else if (!hist->IsRemoved(s))
                {
                    nextBucket.push_back(s);
                }
            }
            bucket = std::move(nextBucket);
        }
    }
}

inline bool unifySolidSameDomain(const TopoDS_Shape& solid,
                                 double tol,
                                 TopoDS_Shape& outSolid,
                                 Handle(BRepTools_History)& outHistory)
{
    outSolid.Nullify();
    outHistory.Nullify();
    if (solid.IsNull())
        return false;
    const double origVol = solidVolume(solid);
    if (!(origVol > 0.0))
        return false;

    try
    {
        ShapeUpgrade_UnifySameDomain unifier(solid, Standard_True, Standard_True, Standard_False);
        unifier.SetSafeInputMode(Standard_True);
        unifier.SetLinearTolerance(std::max(tol * 2.0, double(Precision::Confusion())));
        unifier.SetAngularTolerance(0.01);
        unifier.Build();

        TopTools_IndexedMapOfShape solids;
        TopExp::MapShapes(unifier.Shape(), TopAbs_SOLID, solids);
        if (solids.Extent() != 1)
            return false;
        const TopoDS_Shape candidate = solids(1);
        const double newVol = solidVolume(candidate);
        if (std::abs(newVol - origVol) > std::max(1.0e-4 * origVol, 1.0e-12))
            return false;

        outSolid = candidate;
        outHistory = unifier.History();
        return !outSolid.IsNull() && !outHistory.IsNull();
    }
    catch (...)
    {
        return false;
    }
}

inline bool isOGridEligibleQuick(const TopoDS_Shape& solid, double tol);

inline bool isSweepOrHexQuick(const TopoDS_Shape& solid, double tol, const std::function<bool()>& stop)
{
    if (SmeshSweepAnalysis::analyzeMappedHex(solid, tol, stop).valid)
        return true;
    const QVariantMap info = SmeshSweepAnalysis::analyze(solid, stop);
    return info.value(QStringLiteral("sweepable")).toBool();
}

// Pass 0: PrePoMax/Gmsh-style same-domain virtual-topology cleanup for split STEP faces/edges.
inline bool tryUnifySameDomainCleanup(const TopoDS_Shape& solid,
                                      double tol,
                                      bool requireMappedHex,
                                      const std::function<bool()>& stop,
                                      const std::vector<TopoDS_Shape>* trackedPerDim[4],
                                      SplitOutput& accepted)
{
    if (stop && stop())
        return false;
    if (isSweepOrHexQuick(solid, tol, stop))
        return false;

    TopTools_IndexedMapOfShape beforeFaces, beforeEdges;
    TopExp::MapShapes(solid, TopAbs_FACE, beforeFaces);
    TopExp::MapShapes(solid, TopAbs_EDGE, beforeEdges);

    TopoDS_Shape cleaned;
    Handle(BRepTools_History) hist;
    if (!unifySolidSameDomain(solid, tol, cleaned, hist))
        return false;

    TopTools_IndexedMapOfShape afterFaces, afterEdges;
    TopExp::MapShapes(cleaned, TopAbs_FACE, afterFaces);
    TopExp::MapShapes(cleaned, TopAbs_EDGE, afterEdges);
    if (afterFaces.Extent() >= beforeFaces.Extent() &&
        afterEdges.Extent() >= beforeEdges.Extent())
        return false;

    const bool ready = requireMappedHex
        ? SmeshSweepAnalysis::analyzeMappedHex(cleaned, tol, stop).valid
        : isSweepOrHexQuick(cleaned, tol, stop);
    if (!ready)
        return false;

    accepted = SplitOutput{};
    for (int dim = 1; dim <= 3; ++dim)
    {
        if (!trackedPerDim[dim])
            continue;
        accepted.modifiedPerDim[dim].resize(trackedPerDim[dim]->size());
        for (std::size_t idx = 0; idx < trackedPerDim[dim]->size(); ++idx)
            accepted.modifiedPerDim[dim][idx] = {(*trackedPerDim[dim])[idx]};
    }
    applyUnifyHistoryToTracked(solid, cleaned, hist, accepted.modifiedPerDim);
    accepted.solids.push_back(cleaned);
    accepted.ok = true;
    return true;
}

// Pass A: FieldCraft automatic stepped-body multi-layer decomposition.
inline bool trySteppedDecompose(const TopoDS_Shape& solid,
                                double tol,
                                const std::function<bool()>& stop,
                                const std::vector<TopoDS_Shape>* trackedPerDim[4],
                                SplitOutput& accepted)
{
    if (stop && stop())
        return false;
    if (isSweepOrHexQuick(solid, tol, stop))
        return false;

    const double origVol = solidVolume(solid);
    const double diag = std::max(1.0e-9, shapeDiag(solid));
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() < 5 || faces.Extent() > 2048)
        return false;

    struct PlanarCap
    {
        int faceIdx = 0;
        gp_Dir normal;
        double height = 0.0;
        double area = 0.0;
    };
    struct GeomFaceSummary
    {
        bool isPlane = false;
        gp_Dir axis;
        double area = 0.0;
    };

    std::vector<PlanarCap> planars;
    std::vector<GeomFaceSummary> faceSummaries(std::size_t(faces.Extent() + 1));
    for (int f = 1; f <= faces.Extent(); ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        const double area = shapeArea(face);
        faceSummaries[std::size_t(f)].area = area;
        gp_Pln pln;
        if (isPlaneFace(face, pln))
        {
            gp_Dir n = pln.Axis().Direction();
            canonicalAxisDir(n);
            const gp_Pnt c = shapeCenter(face);
            const double h = gp_Vec(c.XYZ()).Dot(gp_Vec(n));
            planars.push_back({f, n, h, area});
            faceSummaries[std::size_t(f)].isPlane = true;
            faceSummaries[std::size_t(f)].axis = n;
        }
        else
        {
            gp_Ax1 ax;
            GeomAbs_SurfaceType st = GeomAbs_OtherSurface;
            if (faceAxis(face, ax, st) && (st == GeomAbs_Cylinder || st == GeomAbs_Cone))
            {
                gp_Dir d = ax.Direction();
                canonicalAxisDir(d);
                faceSummaries[std::size_t(f)].axis = d;
            }
        }
    }
    if (planars.size() < 3)
        return false;

    struct AxisCandidate
    {
        gp_Dir dir;
        double capArea = 0.0;
        double minH = 0.0;
        double maxH = 0.0;
        std::vector<double> heights;
        std::vector<int> interiorCapFaces;
    };
    std::vector<AxisCandidate> axisCandidates;
    const double hTol = std::max({tol * 20.0, diag * 1.0e-4, 1.0e-6});

    for (const PlanarCap& pc : planars)
    {
        int foundCluster = -1;
        for (int ci = 0; ci < int(axisCandidates.size()); ++ci)
        {
            if (std::abs(axisCandidates[std::size_t(ci)].dir.Dot(pc.normal)) > 0.995)
            {
                foundCluster = ci;
                break;
            }
        }
        if (foundCluster < 0)
        {
            AxisCandidate ac;
            ac.dir = pc.normal;
            ac.capArea = pc.area;
            axisCandidates.push_back(std::move(ac));
        }
        else
        {
            axisCandidates[std::size_t(foundCluster)].capArea += pc.area;
        }
    }

    for (AxisCandidate& ac : axisCandidates)
    {
        std::vector<double> rawH;
        std::vector<std::pair<int, double>> faceHs;
        double totalSurfaceArea = 0.0;
        double compatibleArea = 0.0;
        for (int f = 1; f <= faces.Extent(); ++f)
            totalSurfaceArea += faceSummaries[std::size_t(f)].area;

        for (const PlanarCap& pc : planars)
        {
            if (std::abs(pc.normal.Dot(ac.dir)) > 0.995)
            {
                const gp_Pnt c = shapeCenter(TopoDS::Face(faces(pc.faceIdx)));
                const double h = gp_Vec(c.XYZ()).Dot(gp_Vec(ac.dir));
                rawH.push_back(h);
                faceHs.push_back({pc.faceIdx, h});
                compatibleArea += pc.area;
            }
        }
        for (int f = 1; f <= faces.Extent(); ++f)
        {
            const auto& fs = faceSummaries[std::size_t(f)];
            if (fs.isPlane)
            {
                if (std::abs(fs.axis.Dot(ac.dir)) < 0.05)
                    compatibleArea += fs.area;
            }
            else if (std::abs(fs.axis.Dot(ac.dir)) > 0.99)
            {
                compatibleArea += fs.area;
            }
        }
        if (totalSurfaceArea > 0.0 && compatibleArea / totalSurfaceArea < 0.55)
            continue;

        std::sort(rawH.begin(), rawH.end());
        for (double h : rawH)
        {
            if (ac.heights.empty() || std::abs(h - ac.heights.back()) > hTol)
                ac.heights.push_back(h);
        }
        if (ac.heights.size() >= 3)
        {
            ac.minH = ac.heights.front();
            ac.maxH = ac.heights.back();
            for (const auto& [fIdx, h] : faceHs)
            {
                if (h > ac.minH + hTol && h < ac.maxH - hTol)
                    ac.interiorCapFaces.push_back(fIdx);
            }
        }
        else
        {
            ac.heights.clear();
        }
    }

    axisCandidates.erase(
        std::remove_if(axisCandidates.begin(), axisCandidates.end(),
                       [](const AxisCandidate& ac) {
                           return ac.heights.size() < 3 || ac.heights.size() > 18;
                       }),
        axisCandidates.end());
    if (axisCandidates.empty())
        return false;

    std::sort(axisCandidates.begin(), axisCandidates.end(),
              [](const AxisCandidate& a, const AxisCandidate& b) {
                  if (std::abs(a.capArea - b.capArea) > 1.0e-6)
                      return a.capArea > b.capArea;
                  return a.heights.size() < b.heights.size();
              });

    const double half = std::max(1.0, diag * 2.5);
    TopTools_IndexedDataMapOfShapeListOfShape edgeOwners;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, edgeOwners);

    const int maxAxesToTry = std::min(2, int(axisCandidates.size()));
    for (int ai = 0; ai < maxAxesToTry; ++ai)
    {
        if (stop && stop())
            return false;
        const AxisCandidate& ac = axisCandidates[std::size_t(ai)];
        const double span = std::max(1.0e-6, ac.maxH - ac.minH);
        const double pad = std::max(0.2 * span, diag * 0.25);

        TopTools_ListOfShape hSheets;
        for (std::size_t hi = 1; hi + 1 < ac.heights.size(); ++hi)
        {
            const gp_Pnt origin(ac.dir.X() * ac.heights[hi],
                                ac.dir.Y() * ac.heights[hi],
                                ac.dir.Z() * ac.heights[hi]);
            BRepBuilderAPI_MakeFace mf(gp_Pln(origin, ac.dir), -half, half, -half, half);
            if (mf.IsDone())
                hSheets.Append(mf.Face());
        }
        if (hSheets.IsEmpty())
            continue;

        // Build vertical curtain sheets along d from edges of interior horizontal faces
        // that border vertical side walls.
        TopTools_ListOfShape allSheets;
        for (TopTools_ListIteratorOfListOfShape it(hSheets); it.More(); it.Next())
            allSheets.Append(it.Value());

        int curtainCount = 0;
        std::set<int> usedEdges;
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(solid, TopAbs_EDGE, edges);
        const gp_Vec sweepSpanVec(ac.dir.X() * (span + 2.0 * pad),
                                  ac.dir.Y() * (span + 2.0 * pad),
                                  ac.dir.Z() * (span + 2.0 * pad));

        // Extrude only concave step edges where the adjacent vertical wall rises into the
        // outward-normal side of the interior step face (skips through-holes & flush outer walls).
        constexpr int maxCurtains = 128;
        for (int fIdx : ac.interiorCapFaces)
        {
            if (curtainCount >= maxCurtains)
                break;
            const TopoDS_Face capFace = TopoDS::Face(faces(fIdx));
            gp_Pln capPln;
            if (!isPlaneFace(capFace, capPln))
                continue;
            gp_Dir outwardNormal = capPln.Axis().Direction();
            if (capFace.Orientation() == TopAbs_REVERSED)
                outwardNormal.Reverse();
            const gp_Pnt capCenter = shapeCenter(capFace);

            TopTools_IndexedMapOfShape capEdges;
            TopExp::MapShapes(capFace, TopAbs_EDGE, capEdges);
            for (int ce = 1; ce <= capEdges.Extent() && curtainCount < maxCurtains; ++ce)
            {
                const TopoDS_Edge edge = TopoDS::Edge(capEdges(ce));
                const int eId = edges.FindIndex(edge);
                if (eId <= 0 || !usedEdges.insert(eId).second)
                    continue;
                bool bordersStepWall = false;
                if (edgeOwners.Contains(edge))
                {
                    const auto& adjFaces = edgeOwners.FindFromKey(edge);
                    for (TopTools_ListIteratorOfListOfShape fit(adjFaces); fit.More(); fit.Next())
                    {
                        const int adjIdx = faces.FindIndex(fit.Value());
                        if (adjIdx <= 0 || adjIdx == fIdx)
                            continue;
                        const auto& fs = faceSummaries[std::size_t(adjIdx)];
                        if ((fs.isPlane && std::abs(fs.axis.Dot(ac.dir)) < 0.05) ||
                            (!fs.isPlane && std::abs(fs.axis.Dot(ac.dir)) > 0.99))
                        {
                            const gp_Pnt adjCenter = shapeCenter(TopoDS::Face(faces(adjIdx)));
                            if (gp_Vec(capCenter, adjCenter).Dot(gp_Vec(outwardNormal)) > hTol)
                            {
                                bordersStepWall = true;
                                break;
                            }
                        }
                    }
                }
                if (!bordersStepWall)
                    continue;

                try
                {
                    // Shift edge to ac.minH - pad along ac.dir and prism across full height + 2*pad
                    gp_Trsf shift;
                    const double eh = gp_Vec(capCenter.XYZ()).Dot(gp_Vec(ac.dir));
                    const double dz = (ac.minH - pad) - eh;
                    shift.SetTranslation(gp_Vec(ac.dir.X() * dz, ac.dir.Y() * dz, ac.dir.Z() * dz));
                    const TopoDS_Shape shiftedEdge = edge.Moved(TopLoc_Location(shift));
                    BRepPrimAPI_MakePrism mkSheet(shiftedEdge, sweepSpanVec);
                    if (mkSheet.IsDone() && !mkSheet.Shape().IsNull())
                    {
                        for (TopExp_Explorer fx(mkSheet.Shape(), TopAbs_FACE); fx.More(); fx.Next())
                        {
                            allSheets.Append(fx.Current());
                            ++curtainCount;
                        }
                    }
                }
                catch (...) {}
            }
        }

        auto evaluateSplit = [&](const SplitOutput& cand) -> double {
            if (!cand.ok || cand.solids.size() < 2 || cand.solids.size() > 256)
                return -1.0;
            double covered = 0.0;
            for (const TopoDS_Shape& ch : cand.solids)
            {
                if (stop && stop())
                    return -1.0;
                const double cv = solidVolume(ch);
                if (cv < origVol * 1.0e-6)
                    return -1.0;
                if (isSweepOrHexQuick(ch, tol, stop) || isOGridEligibleQuick(ch, tol))
                    covered += cv;
            }
            const double ratio = covered / std::max(origVol, 1.0e-30);
            return ratio >= 0.50 ? ratio : -1.0;
        };

        SplitOutput outCurtains;
        if (curtainCount > 0 && curtainCount < maxCurtains &&
            runSplitterOnSolid(solid, allSheets, tol, trackedPerDim, outCurtains))
        {
            if (evaluateSplit(outCurtains) >= 0.50)
            {
                accepted = std::move(outCurtains);
                return true;
            }
        }

        SplitOutput outHorizOnly;
        if (runSplitterOnSolid(solid, hSheets, tol, trackedPerDim, outHorizOnly))
        {
            if (evaluateSplit(outHorizOnly) >= 0.50)
            {
                accepted = std::move(outHorizOnly);
                return true;
            }
        }
    }
    return false;
}

// Pass B: 360-deg off-axis revolved ring/collar -> 4 mapped quad/hex quadrants.
inline bool tryRevolved360Decompose(const TopoDS_Shape& solid,
                                    double tol,
                                    const std::function<bool()>& stop,
                                    const std::vector<TopoDS_Shape>* trackedPerDim[4],
                                    SplitOutput& accepted)
{
    if (stop && stop())
        return false;
    if (isSweepOrHexQuick(solid, tol, stop))
        return false;

    const double diag = std::max(1.0e-9, shapeDiag(solid));
    const double axisDistTol = std::max({tol * 40.0, diag * 1.0e-3, double(Precision::Confusion()) * 50.0});
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() < 3 || faces.Extent() > 64)
        return false;

    gp_Ax1 revAxis;
    gp_Dir uDir(1, 0, 0);
    bool foundRevAxis = false;
    bool hasMeridianPlane = false;

    for (int f = 1; f <= faces.Extent(); ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        gp_Ax1 ax;
        GeomAbs_SurfaceType st = GeomAbs_OtherSurface;
        if (faceAxis(face, ax, st))
        {
            if (!foundRevAxis)
            {
                revAxis = ax;
                try
                {
                    BRepAdaptor_Surface s(face, true);
                    if (st == GeomAbs_Cylinder) uDir = s.Cylinder().Position().XDirection();
                    else if (st == GeomAbs_Cone) uDir = s.Cone().Position().XDirection();
                    else if (st == GeomAbs_Torus) uDir = s.Torus().Position().XDirection();
                }
                catch (...) {}
                foundRevAxis = true;
            }
            else
            {
                const gp_Lin line(revAxis);
                if (std::abs(ax.Direction().Dot(revAxis.Direction())) < 0.995 ||
                    line.Distance(ax.Location()) > axisDistTol)
                    return false;
            }
            continue;
        }
        gp_Pln pln;
        if (isPlaneFace(face, pln))
        {
            const gp_Dir& n = pln.Axis().Direction();
            if (std::abs(n.Dot(revAxis.Direction())) < 0.995)
                hasMeridianPlane = true;
            continue;
        }
        // Any non-plane non-revolved surface rejects 360-deg simple revolution
        return false;
    }
    if (!foundRevAxis || hasMeridianPlane)
        return false;

    // Ensure off-axis ring (every vertex is strictly away from the revolution axis).
    const gp_Lin axisLine(revAxis);
    const double minR = std::max(tol * 10.0, diag * 1.0e-4);
    TopTools_IndexedMapOfShape verts;
    TopExp::MapShapes(solid, TopAbs_VERTEX, verts);
    if (verts.Extent() == 0)
    {
        // Vertices on full circles still exist at seam vertices in OCC.
        return false;
    }
    for (int v = 1; v <= verts.Extent(); ++v)
    {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(verts(v)));
        if (axisLine.Distance(p) <= minR)
            return false;
    }

    // Orthonormal frame (uDir, vDir, revAxis.Direction())
    const gp_Dir d = revAxis.Direction();
    gp_Vec uVec(uDir);
    uVec -= gp_Vec(d) * uVec.Dot(gp_Vec(d));
    if (uVec.Magnitude() < 1.0e-6)
        return false;
    uDir = gp_Dir(uVec);
    const gp_Dir vDir = d.Crossed(uDir);

    const double half = std::max(1.0, diag * 2.5);
    BRepBuilderAPI_MakeFace f1(gp_Pln(revAxis.Location(), vDir), -half, half, -half, half);
    BRepBuilderAPI_MakeFace f2(gp_Pln(revAxis.Location(), uDir), -half, half, -half, half);
    if (!f1.IsDone() || !f2.IsDone())
        return false;

    TopTools_ListOfShape tools;
    tools.Append(f1.Face());
    tools.Append(f2.Face());

    SplitOutput candidate;
    if (!runSplitterOnSolid(solid, tools, tol, trackedPerDim, candidate))
        return false;
    if (candidate.solids.size() != 4)
        return false;
    for (const TopoDS_Shape& ch : candidate.solids)
    {
        if (!SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
            return false;
    }
    accepted = std::move(candidate);
    return true;
}

struct OGridCapSignature
{
    bool valid = false;
    bool isFullCircle = false; // true = C1 full cylinder/frustum; false = C2 annular tube
    gp_Ax1 axis;
    gp_Dir uDir;
    gp_Dir vDir;
    double r0 = 0.0;
    double r1 = 0.0;
    double z0 = 0.0;
    double z1 = 0.0;
};

inline OGridCapSignature inspectCircularC1(const TopoDS_Shape& solid, double tol)
{
    OGridCapSignature sig;
    TopTools_IndexedMapOfShape faces, edges;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    TopExp::MapShapes(solid, TopAbs_EDGE, edges);
    if (faces.Extent() != 3)
        return sig;

    int capIndices[2] = {0, 0};
    int capCount = 0;
    int wallIdx = 0;
    gp_Ax1 wallAxis;
    gp_Dir wallU(1, 0, 0);
    double rWall0 = 0.0, rWall1 = 0.0;

    for (int f = 1; f <= 3; ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        try
        {
            BRepAdaptor_Surface surf(face, true);
            if (surf.GetType() == GeomAbs_Plane)
            {
                if (capCount >= 2)
                    return {};
                capIndices[capCount++] = f;
            }
            else if (surf.GetType() == GeomAbs_Cylinder)
            {
                if (wallIdx)
                    return {};
                wallIdx = f;
                wallAxis = surf.Cylinder().Axis();
                wallU = surf.Cylinder().Position().XDirection();
                rWall0 = rWall1 = surf.Cylinder().Radius();
            }
            else if (surf.GetType() == GeomAbs_Cone)
            {
                if (wallIdx)
                    return {};
                wallIdx = f;
                wallAxis = surf.Cone().Axis();
                wallU = surf.Cone().Position().XDirection();
            }
            else
                return {};
        }
        catch (...)
        {
            return {};
        }
    }
    if (capCount != 2 || wallIdx == 0)
        return sig;

    auto checkCapCircle = [&](int faceIdx, gp_Dir& nOut, double& zOut, double& rOut) -> bool {
        const TopoDS_Face face = TopoDS::Face(faces(faceIdx));
        TopTools_IndexedMapOfShape wires, fEdges;
        TopExp::MapShapes(face, TopAbs_WIRE, wires);
        TopExp::MapShapes(face, TopAbs_EDGE, fEdges);
        if (wires.Extent() != 1 || fEdges.Extent() != 1)
            return false;
        try
        {
            BRepAdaptor_Surface ps(face, true);
            nOut = ps.Plane().Axis().Direction();
            BRepAdaptor_Curve c(TopoDS::Edge(fEdges(1)));
            if (c.GetType() != GeomAbs_Circle)
                return false;
            const gp_Circ circ = c.Circle();
            rOut = circ.Radius();
            zOut = gp_Vec(wallAxis.Location(), circ.Location()).Dot(gp_Vec(wallAxis.Direction()));
            const gp_Lin lin(wallAxis);
            if (lin.Distance(circ.Location()) > std::max(tol * 20.0, rOut * 1.0e-3 + 1.0e-6))
                return false;
            return rOut > tol && std::abs(nOut.Dot(wallAxis.Direction())) > 0.995;
        }
        catch (...)
        {
            return false;
        }
    };

    gp_Dir n0, n1;
    double z0 = 0.0, z1 = 0.0, r0 = 0.0, r1 = 0.0;
    if (!checkCapCircle(capIndices[0], n0, z0, r0) ||
        !checkCapCircle(capIndices[1], n1, z1, r1))
        return sig;
    if (std::abs(z1 - z0) <= tol)
        return sig;
    if (z1 < z0)
    {
        std::swap(z0, z1);
        std::swap(r0, r1);
    }
    if (std::min(r0, r1) < 0.15 * std::max(r0, r1))
        return sig;

    const gp_Dir d = wallAxis.Direction();
    gp_Vec uVec(wallU);
    uVec -= gp_Vec(d) * uVec.Dot(gp_Vec(d));
    if (uVec.Magnitude() < 1.0e-6)
        return sig;
    sig.valid = true;
    sig.isFullCircle = true;
    sig.axis = wallAxis;
    sig.uDir = gp_Dir(uVec);
    sig.vDir = d.Crossed(sig.uDir);
    sig.r0 = r0;
    sig.r1 = r1;
    sig.z0 = z0;
    sig.z1 = z1;
    return sig;
}

inline OGridCapSignature inspectAnnularC2(const TopoDS_Shape& solid, double tol)
{
    OGridCapSignature sig;
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() != 4)
        return sig;

    int capCount = 0;
    int cylCount = 0;
    gp_Ax1 axis;
    gp_Dir wallU(1, 0, 0);
    bool axisInit = false;
    const double diag = std::max(1.0e-9, shapeDiag(solid));
    const double axTol = std::max({tol * 40.0, diag * 1.0e-3, double(Precision::Confusion()) * 50.0});

    for (int f = 1; f <= 4; ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        try
        {
            BRepAdaptor_Surface surf(face, true);
            if (surf.GetType() == GeomAbs_Plane)
            {
                TopTools_IndexedMapOfShape wires, fEdges;
                TopExp::MapShapes(face, TopAbs_WIRE, wires);
                TopExp::MapShapes(face, TopAbs_EDGE, fEdges);
                if (wires.Extent() != 2 || fEdges.Extent() != 2)
                    return {};
                ++capCount;
            }
            else if (surf.GetType() == GeomAbs_Cylinder || surf.GetType() == GeomAbs_Cone)
            {
                const gp_Ax1 ax = (surf.GetType() == GeomAbs_Cylinder)
                    ? surf.Cylinder().Axis() : surf.Cone().Axis();
                if (!axisInit)
                {
                    axis = ax;
                    wallU = (surf.GetType() == GeomAbs_Cylinder)
                        ? surf.Cylinder().Position().XDirection()
                        : surf.Cone().Position().XDirection();
                    axisInit = true;
                }
                else
                {
                    const gp_Lin lin(axis);
                    if (std::abs(ax.Direction().Dot(axis.Direction())) < 0.995 ||
                        lin.Distance(ax.Location()) > axTol)
                        return {};
                }
                ++cylCount;
            }
            else
                return {};
        }
        catch (...)
        {
            return {};
        }
    }
    if (capCount != 2 || cylCount != 2 || !axisInit)
        return sig;

    const gp_Dir d = axis.Direction();
    gp_Vec uVec(wallU);
    uVec -= gp_Vec(d) * uVec.Dot(gp_Vec(d));
    if (uVec.Magnitude() < 1.0e-6)
        return sig;
    sig.valid = true;
    sig.isFullCircle = false;
    sig.axis = axis;
    sig.uDir = gp_Dir(uVec);
    sig.vDir = d.Crossed(sig.uDir);
    return sig;
}

struct HolePlateSignature
{
    bool valid = false;
    gp_Ax1 holeAxis;
    gp_Dir uDir;
    gp_Dir vDir;
    double holeRadius = 0.0;
    double zMin = 0.0;
    double zMax = 0.0;
    double maxRadius = 0.0;
    std::vector<gp_Dir> rayDirs; // 8 sorted planar spoke directions perpendicular to holeAxis
};

inline HolePlateSignature inspectHolePlateC3(const TopoDS_Shape& solid, double tol)
{
    HolePlateSignature sig;
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() != 7)
        return sig;

    int capFaces[2] = {0, 0};
    int capCount = 0;
    int holeFace = 0;
    int outerWallFaces[4] = {0, 0, 0, 0};
    int outerCount = 0;
    gp_Ax1 holeAx;
    gp_Dir holeU(1, 0, 0);
    double holeRadius = 0.0;

    for (int f = 1; f <= 7; ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        try
        {
            BRepAdaptor_Surface surf(face, true);
            if (surf.GetType() == GeomAbs_Cylinder)
            {
                if (holeFace)
                    return {};
                holeFace = f;
                holeAx = surf.Cylinder().Axis();
                holeU = surf.Cylinder().Position().XDirection();
                holeRadius = surf.Cylinder().Radius();
            }
            else if (surf.GetType() == GeomAbs_Plane)
            {
                TopTools_IndexedMapOfShape wires;
                TopExp::MapShapes(face, TopAbs_WIRE, wires);
                if (wires.Extent() == 2)
                {
                    if (capCount >= 2)
                        return {};
                    capFaces[capCount++] = f;
                }
                else if (wires.Extent() == 1)
                {
                    if (outerCount >= 4)
                        return {};
                    outerWallFaces[outerCount++] = f;
                }
                else
                    return {};
            }
            else
                return {};
        }
        catch (...)
        {
            return {};
        }
    }
    if (capCount != 2 || holeFace == 0 || outerCount != 4 || !(holeRadius > tol))
        return sig;

    const gp_Dir d = holeAx.Direction();
    for (int i = 0; i < 4; ++i)
    {
        gp_Pln wp;
        if (!isPlaneFace(TopoDS::Face(faces(outerWallFaces[i])), wp) ||
            std::abs(wp.Axis().Direction().Dot(d)) > 0.05)
            return sig;
    }

    // Extract 4 outer corner vertices + 1 circle edge on capFaces[0].
    std::vector<gp_Pnt> corners;
    double z0 = 0.0, z1 = 0.0;
    gp_Pnt circCenter;
    bool foundCirc = false;
    {
        const TopoDS_Face c0 = TopoDS::Face(faces(capFaces[0]));
        const TopoDS_Face c1 = TopoDS::Face(faces(capFaces[1]));
        gp_Pln p0, p1;
        if (!isPlaneFace(c0, p0) || !isPlaneFace(c1, p1) ||
            std::abs(p0.Axis().Direction().Dot(d)) < 0.995 ||
            std::abs(p1.Axis().Direction().Dot(d)) < 0.995)
            return sig;
        z0 = gp_Vec(holeAx.Location(), shapeCenter(c0)).Dot(gp_Vec(d));
        z1 = gp_Vec(holeAx.Location(), shapeCenter(c1)).Dot(gp_Vec(d));
        if (std::abs(z1 - z0) <= tol)
            return sig;
        if (z1 < z0)
            std::swap(z0, z1);

        TopTools_IndexedMapOfShape c0Wires;
        TopExp::MapShapes(c0, TopAbs_WIRE, c0Wires);
        for (int wi = 1; wi <= 2; ++wi)
        {
            std::vector<TopoDS_Edge> wEdges;
            std::vector<gp_Pnt> wVerts;
            for (BRepTools_WireExplorer wx(TopoDS::Wire(c0Wires(wi)), c0); wx.More(); wx.Next())
            {
                wEdges.push_back(wx.Current());
                wVerts.push_back(BRep_Tool::Pnt(wx.CurrentVertex()));
            }
            if (wEdges.size() == 1)
            {
                try
                {
                    BRepAdaptor_Curve cur(wEdges[0]);
                    if (cur.GetType() != GeomAbs_Circle)
                        return sig;
                    circCenter = cur.Circle().Location();
                    foundCirc = true;
                }
                catch (...)
                {
                    return sig;
                }
            }
            else if (wEdges.size() == 4)
            {
                for (const TopoDS_Edge& we : wEdges)
                {
                    try
                    {
                        BRepAdaptor_Curve cur(we);
                        if (cur.GetType() != GeomAbs_Line)
                            return sig;
                    }
                    catch (...)
                    {
                        return sig;
                    }
                }
                corners = wVerts;
            }
            else
                return sig;
        }
    }
    if (!foundCirc || corners.size() != 4)
        return sig;

    gp_Vec uVec(holeU);
    uVec -= gp_Vec(d) * uVec.Dot(gp_Vec(d));
    if (uVec.Magnitude() < 1.0e-6)
        return sig;
    const gp_Dir uDir(uVec);
    const gp_Dir vDir = d.Crossed(uDir);

    struct RayAngle { double ang; gp_Dir dir; };
    std::vector<RayAngle> rays;
    double maxR = holeRadius;

    auto addRay = [&](const gp_Vec& vec) {
        gp_Vec flat = vec - gp_Vec(d) * vec.Dot(gp_Vec(d));
        const double len = flat.Magnitude();
        maxR = std::max(maxR, len);
        if (len <= tol)
            return false;
        flat *= (1.0 / len);
        const double ang = std::atan2(flat.Dot(gp_Vec(vDir)), flat.Dot(gp_Vec(uDir)));
        rays.push_back({ang, gp_Dir(flat)});
        return true;
    };

    for (const gp_Pnt& cp : corners)
    {
        gp_Vec dv(circCenter, cp);
        dv -= gp_Vec(d) * dv.Dot(gp_Vec(d));
        if (dv.Magnitude() < holeRadius * 1.15)
            return sig;
        if (!addRay(dv))
            return sig;
    }
    // Add 4 hole-seam-aligned orthogonal rays (0, 90, 180, 270 deg)
    addRay(gp_Vec(uDir));
    addRay(gp_Vec(vDir));
    addRay(-gp_Vec(uDir));
    addRay(-gp_Vec(vDir));

    std::sort(rays.begin(), rays.end(), [](const RayAngle& a, const RayAngle& b) {
        return a.ang < b.ang;
    });
    for (int i = 0; i < 8; ++i)
    {
        const double a1 = rays[std::size_t(i)].ang;
        const double a2 = (i + 1 < 8) ? rays[std::size_t(i + 1)].ang : (rays[0].ang + 2.0 * kPi);
        if (a2 - a1 < 0.14) // Require >= ~8 deg angular separation around hole
            return sig;
    }

    sig.valid = true;
    sig.holeAxis = holeAx;
    sig.uDir = uDir;
    sig.vDir = vDir;
    sig.holeRadius = holeRadius;
    sig.zMin = z0;
    sig.zMax = z1;
    sig.maxRadius = maxR;
    for (const RayAngle& r : rays)
        sig.rayDirs.push_back(r.dir);
    return sig;
}

inline bool isOGridEligibleQuick(const TopoDS_Shape& solid, double tol)
{
    if (inspectCircularC1(solid, tol).valid)
        return true;
    if (inspectAnnularC2(solid, tol).valid)
        return true;
    if (inspectHolePlateC3(solid, tol).valid)
        return true;
    return false;
}

// Pass C: Automatic O-Grid pure-hexahedral decomposition.
inline bool tryOGridDecompose(const TopoDS_Shape& solid,
                              double tol,
                              const std::function<bool()>& stop,
                              const std::vector<TopoDS_Shape>* trackedPerDim[4],
                              const gp_Dir* overrideUDir,
                              SplitOutput& accepted)
{
    if (stop && stop())
        return false;
    if (SmeshSweepAnalysis::analyzeMappedHex(solid, tol, stop).valid)
        return false;

    const double diag = std::max(1.0e-9, shapeDiag(solid));

    // C1: Full circular cylinder or conical frustum -> 5 MappedHex butterfly blocks
    const OGridCapSignature c1 = inspectCircularC1(solid, tol);
    if (c1.valid)
    {
        const gp_Dir d = c1.axis.Direction();
        const gp_Dir u = overrideUDir ? *overrideUDir : c1.uDir;
        const gp_Dir v = d.Crossed(u);
        const gp_Pnt& O = c1.axis.Location();
        const double w0 = 0.55 * c1.r0;
        const double w1 = 0.55 * c1.r1;
        const double H = c1.z1 - c1.z0;
        const double ext = 0.25 * H;
        const double Rext = std::max({c1.r0, c1.r1}) * 1.6 + ext;

        auto ptAt = [&](double z, double cu, double cv) {
            return gp_Pnt(O.X() + d.X() * z + u.X() * cu + v.X() * cv,
                          O.Y() + d.Y() * z + u.Y() * cu + v.Y() * cv,
                          O.Z() + d.Z() * z + u.Z() * cu + v.Z() * cv);
        };
        const std::array<std::pair<double, double>, 4> unitDirs = {{
            {1.0, 0.0}, {0.0, 1.0}, {-1.0, 0.0}, {0.0, -1.0}
        }};
        std::array<gp_Pnt, 4> extBot, extTop, spokeOuterBot, spokeOuterTop;
        for (int i = 0; i < 4; ++i)
        {
            const gp_Pnt b = ptAt(c1.z0, w0 * unitDirs[std::size_t(i)].first, w0 * unitDirs[std::size_t(i)].second);
            const gp_Pnt t = ptAt(c1.z1, w1 * unitDirs[std::size_t(i)].first, w1 * unitDirs[std::size_t(i)].second);
            const gp_Vec bt(b, t);
            extBot[std::size_t(i)] = gp_Pnt(b.XYZ() - bt.XYZ() * 0.25);
            extTop[std::size_t(i)] = gp_Pnt(t.XYZ() + bt.XYZ() * 0.25);
            spokeOuterBot[std::size_t(i)] = ptAt(c1.z0 - ext, Rext * unitDirs[std::size_t(i)].first,
                                                 Rext * unitDirs[std::size_t(i)].second);
            spokeOuterTop[std::size_t(i)] = ptAt(c1.z1 + ext, Rext * unitDirs[std::size_t(i)].first,
                                                 Rext * unitDirs[std::size_t(i)].second);
        }

        TopTools_ListOfShape tools;
        for (int i = 0; i < 4; ++i)
        {
            const int j = (i + 1) % 4;
            const TopoDS_Face coreWall = makeQuadSheet(extBot[std::size_t(i)], extBot[std::size_t(j)],
                                                       extTop[std::size_t(j)], extTop[std::size_t(i)]);
            const TopoDS_Face spoke = makeQuadSheet(extBot[std::size_t(i)], spokeOuterBot[std::size_t(i)],
                                                    spokeOuterTop[std::size_t(i)], extTop[std::size_t(i)]);
            if (coreWall.IsNull() || spoke.IsNull())
                return false;
            tools.Append(coreWall);
            tools.Append(spoke);
        }

        SplitOutput out;
        if (!runSplitterOnSolid(solid, tools, tol, trackedPerDim, out))
            return false;
        if (out.solids.size() != 5)
            return false;
        for (const TopoDS_Shape& ch : out.solids)
            if (!SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
                return false;
        accepted = std::move(out);
        return true;
    }

    // C2: Coaxial annular tube / hollow cylinder -> 4 MappedHex quadrants
    const OGridCapSignature c2 = inspectAnnularC2(solid, tol);
    if (c2.valid)
    {
        const gp_Dir u = overrideUDir ? *overrideUDir : c2.uDir;
        const gp_Dir v = c2.axis.Direction().Crossed(u);
        const double half = std::max(1.0, diag * 2.5);
        BRepBuilderAPI_MakeFace f1(gp_Pln(c2.axis.Location(), v), -half, half, -half, half);
        BRepBuilderAPI_MakeFace f2(gp_Pln(c2.axis.Location(), u), -half, half, -half, half);
        if (!f1.IsDone() || !f2.IsDone())
            return false;
        TopTools_ListOfShape tools;
        tools.Append(f1.Face());
        tools.Append(f2.Face());
        SplitOutput out;
        if (!runSplitterOnSolid(solid, tools, tol, trackedPerDim, out))
            return false;
        if (out.solids.size() != 4)
            return false;
        for (const TopoDS_Shape& ch : out.solids)
            if (!SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
                return false;
        accepted = std::move(out);
        return true;
    }

    // C3: Rectangular box/plate with circular through-hole -> 8 MappedHex octant blocks
    const HolePlateSignature c3 = inspectHolePlateC3(solid, tol);
    if (c3.valid)
    {
        const gp_Dir d = c3.holeAxis.Direction();
        const gp_Pnt& C = c3.holeAxis.Location();
        const double span = std::max(1.0e-6, c3.zMax - c3.zMin);
        const double ext = std::max(0.25 * span, diag * 0.15);
        const double zBot = c3.zMin - ext;
        const double zTop = c3.zMax + ext;
        const double rIn = std::max(tol, 0.25 * c3.holeRadius);
        const double rOut = c3.maxRadius * 1.5 + ext;

        TopTools_ListOfShape tools;
        for (const gp_Dir& rd : c3.rayDirs)
        {
            const gp_Pnt p0(C.X() + d.X() * zBot + rd.X() * rIn,
                            C.Y() + d.Y() * zBot + rd.Y() * rIn,
                            C.Z() + d.Z() * zBot + rd.Z() * rIn);
            const gp_Pnt p1(C.X() + d.X() * zBot + rd.X() * rOut,
                            C.Y() + d.Y() * zBot + rd.Y() * rOut,
                            C.Z() + d.Z() * zBot + rd.Z() * rOut);
            const gp_Pnt p2(C.X() + d.X() * zTop + rd.X() * rOut,
                            C.Y() + d.Y() * zTop + rd.Y() * rOut,
                            C.Z() + d.Z() * zTop + rd.Z() * rOut);
            const gp_Pnt p3(C.X() + d.X() * zTop + rd.X() * rIn,
                            C.Y() + d.Y() * zTop + rd.Y() * rIn,
                            C.Z() + d.Z() * zTop + rd.Z() * rIn);
            const TopoDS_Face sheet = makeQuadSheet(p0, p1, p2, p3);
            if (sheet.IsNull())
                return false;
            tools.Append(sheet);
        }
        SplitOutput out;
        if (!runSplitterOnSolid(solid, tools, tol, trackedPerDim, out))
            return false;
        if (out.solids.size() != 8)
            return false;
        for (const TopoDS_Shape& ch : out.solids)
            if (!SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
                return false;
        accepted = std::move(out);
        return true;
    }

    return false;
}

// FieldCraft continuous Rotation-Minimizing Frame (RMF) + PrePoMax same-domain cleanup
// 4-quadrant hex blocking for coaxial hollow circular pipes (single elbows and multi-segment 3D bent pipes).
inline bool tryHollowPipeRMFDecompose(
    const TopoDS_Shape& solid,
    const TopTools_IndexedMapOfShape& faces,
    const TopTools_IndexedMapOfShape& edges,
    const std::map<std::pair<int, int>, std::vector<int>>& sharedEdges,
    const std::vector<std::vector<int>>& rings,
    double tol,
    double diag,
    const std::function<bool()>& stop,
    const std::vector<TopoDS_Shape>* trackedPerDim[4],
    SplitOutput& accepted)
{
    if (stop && stop())
        return false;

    const int K = int(rings.size()) - 2;
    if (K < 1 || rings.front().size() != 1 || rings.back().size() != 1)
        return false;

    const double origVol = solidVolume(solid);
    if (!(origVol > 0.0))
        return false;

    auto wireCount = [](const TopoDS_Face& f) -> int {
        TopTools_IndexedMapOfShape w;
        TopExp::MapShapes(f, TopAbs_WIRE, w);
        return w.Extent();
    };
    const TopoDS_Face startCap = TopoDS::Face(faces(rings.front()[0]));
    const TopoDS_Face endCap = TopoDS::Face(faces(rings.back()[0]));
    gp_Pln startPln, endPln;
    if (!isPlaneFace(startCap, startPln) || !isPlaneFace(endCap, endPln))
        return false;
    if (wireCount(startCap) != 2 || wireCount(endCap) != 2)
        return false;

    const double planeTol = std::max({tol * 50.0, diag * 1.0e-3, 1.0e-5});

    struct BoundaryInfo
    {
        gp_Pln pln;
        gp_Pnt center;
        TopoDS_Face sheet;
    };
    std::vector<BoundaryInfo> boundaries(std::size_t(K + 1));
    TopTools_ListOfShape junctionSheets;

    for (int m = 0; m <= K; ++m)
    {
        std::vector<int> bEdges;
        for (int fa : rings[std::size_t(m)])
        {
            for (int fb : rings[std::size_t(m + 1)])
            {
                const auto it = sharedEdges.find({std::min(fa, fb), std::max(fa, fb)});
                if (it != sharedEdges.end())
                    bEdges.insert(bEdges.end(), it->second.begin(), it->second.end());
            }
        }
        std::sort(bEdges.begin(), bEdges.end());
        bEdges.erase(std::unique(bEdges.begin(), bEdges.end()), bEdges.end());
        if (bEdges.empty())
            return false;

        bool hasPln = false;
        gp_Pln pln;
        gp_XYZ centerSum(0, 0, 0);
        int centerCount = 0;
        std::vector<gp_Pnt> samples;
        for (int eid : bEdges)
        {
            try
            {
                BRepAdaptor_Curve curve(TopoDS::Edge(edges(eid)));
                if (curve.GetType() != GeomAbs_Circle)
                    return false;
                const gp_Circ circ = curve.Circle();
                if (!hasPln)
                {
                    pln = gp_Pln(circ.Position());
                    hasPln = true;
                }
                else
                {
                    if (std::abs(circ.Axis().Direction().Dot(pln.Axis().Direction())) < 0.995)
                        return false;
                }
                centerSum += circ.Location().XYZ();
                ++centerCount;
                const double u0 = curve.FirstParameter();
                const double u1 = curve.LastParameter();
                for (int s = 0; s < 8; ++s)
                    samples.push_back(curve.Value(u0 + (u1 - u0) * (double(s) / 7.0)));
            }
            catch (...)
            {
                return false;
            }
        }
        if (!hasPln || centerCount <= 0 || samples.size() < 3)
            return false;
        const gp_Pnt avgCenter(centerSum * (1.0 / double(centerCount)));
        for (int eid : bEdges)
        {
            try
            {
                BRepAdaptor_Curve curve(TopoDS::Edge(edges(eid)));
                if (curve.Circle().Location().Distance(avgCenter) > planeTol)
                    return false;
            }
            catch (...)
            {
                return false;
            }
        }
        for (const gp_Pnt& p : samples)
        {
            if (pln.Distance(p) > planeTol)
                return false;
        }
        boundaries[std::size_t(m)].pln = pln;
        boundaries[std::size_t(m)].center = avgCenter;

        if (m >= 1 && m <= K - 1)
        {
            const gp_Pnt orig = pln.Location();
            const gp_Dir xDir = pln.XAxis().Direction();
            const gp_Dir yDir = pln.YAxis().Direction();
            double uMin = 1.0e30, uMax = -1.0e30, vMin = 1.0e30, vMax = -1.0e30;
            for (const gp_Pnt& p : samples)
            {
                const gp_Vec vp(orig, p);
                const double u = vp.Dot(gp_Vec(xDir));
                const double v = vp.Dot(gp_Vec(yDir));
                uMin = std::min(uMin, u);
                uMax = std::max(uMax, u);
                vMin = std::min(vMin, v);
                vMax = std::max(vMax, v);
            }
            const double spanUV = std::max({uMax - uMin, vMax - vMin, tol * 10.0});
            const double pad = std::max(0.20 * spanUV, tol * 50.0);
            BRepBuilderAPI_MakeFace mf(pln, uMin - pad, uMax + pad, vMin - pad, vMax + pad);
            if (!mf.IsDone() || mf.Face().IsNull())
                return false;
            boundaries[std::size_t(m)].sheet = mf.Face();
            junctionSheets.Append(mf.Face());
        }
    }

    struct PipeSegment
    {
        bool isBend = false;
        double rIn = 0.0;
        double rOut = 0.0;
        double length = 0.0;
        double rMaj = 0.0;
        double theta = 0.0;
        gp_Pnt bendCenter;
        gp_Dir bendAxis;
        gp_Dir tIn;
        gp_Dir tOut;
    };
    std::vector<PipeSegment> segs(static_cast<std::size_t>(K));

    for (int r = 1; r <= K; ++r)
    {
        if (rings[std::size_t(r)].size() != 2)
            return false;
        const int fid0 = rings[std::size_t(r)][0];
        const int fid1 = rings[std::size_t(r)][1];
        try
        {
            BRepAdaptor_Surface s0(TopoDS::Face(faces(fid0)), true);
            BRepAdaptor_Surface s1(TopoDS::Face(faces(fid1)), true);
            const GeomAbs_SurfaceType t0 = s0.GetType();
            const GeomAbs_SurfaceType t1 = s1.GetType();
            if (t0 != t1)
                return false;

            PipeSegment& seg = segs[std::size_t(r - 1)];
            const gp_Pnt& cA = boundaries[std::size_t(r - 1)].center;
            const gp_Pnt& cB = boundaries[std::size_t(r)].center;
            const gp_Dir& nA = boundaries[std::size_t(r - 1)].pln.Axis().Direction();
            const gp_Dir& nB = boundaries[std::size_t(r)].pln.Axis().Direction();

            if (t0 == GeomAbs_Cylinder)
            {
                const gp_Cylinder cy0 = s0.Cylinder();
                const gp_Cylinder cy1 = s1.Cylinder();
                const gp_Ax1 ax0 = cy0.Axis();
                const gp_Ax1 ax1 = cy1.Axis();
                if (std::abs(ax0.Direction().Dot(ax1.Direction())) < 0.999)
                    return false;
                if (gp_Lin(ax0).Distance(ax1.Location()) > planeTol)
                    return false;
                seg.isBend = false;
                seg.rIn = std::min(cy0.Radius(), cy1.Radius());
                seg.rOut = std::max(cy0.Radius(), cy1.Radius());
                if (seg.rOut - seg.rIn <= tol * 5.0)
                    return false;
                seg.length = cA.Distance(cB);
                if (seg.length <= tol * 10.0)
                    return false;
                gp_Dir dirAB(gp_Vec(cA, cB));
                if (std::abs(dirAB.Dot(ax0.Direction())) < 0.995 ||
                    gp_Lin(ax0).Distance(cA) > planeTol)
                    return false;
                if (std::abs(dirAB.Dot(nA)) < 0.995 || std::abs(dirAB.Dot(nB)) < 0.995)
                    return false;
                seg.tIn = dirAB;
                seg.tOut = dirAB;
            }
            else if (t0 == GeomAbs_Torus)
            {
                const gp_Torus tor0 = s0.Torus();
                const gp_Torus tor1 = s1.Torus();
                const gp_Ax1 ax0 = tor0.Axis();
                const gp_Ax1 ax1 = tor1.Axis();
                if (std::abs(ax0.Direction().Dot(ax1.Direction())) < 0.999)
                    return false;
                if (tor0.Location().Distance(tor1.Location()) > planeTol)
                    return false;
                if (std::abs(tor0.MajorRadius() - tor1.MajorRadius()) > planeTol)
                    return false;
                seg.isBend = true;
                seg.rIn = std::min(tor0.MinorRadius(), tor1.MinorRadius());
                seg.rOut = std::max(tor0.MinorRadius(), tor1.MinorRadius());
                seg.rMaj = 0.5 * (tor0.MajorRadius() + tor1.MajorRadius());
                if (seg.rOut - seg.rIn <= tol * 5.0 || seg.rMaj <= seg.rOut + tol * 5.0)
                    return false;
                seg.bendCenter = gp_Pnt(0.5 * (tor0.Location().XYZ() + tor1.Location().XYZ()));

                const int outerFid = (tor0.MinorRadius() >= tor1.MinorRadius()) ? fid0 : fid1;
                const BRepAdaptor_Surface& outerSurf = (tor0.MinorRadius() >= tor1.MinorRadius()) ? s0 : s1;
                const gp_Dir b0 = ax0.Direction();
                const gp_Vec bVec(b0);

                auto projPerp = [&](const gp_Pnt& p) -> gp_Vec {
                    gp_Vec v(seg.bendCenter, p);
                    return v - bVec * v.Dot(bVec);
                };
                const gp_Vec r0Perp = projPerp(cA);
                const gp_Vec r1Perp = projPerp(cB);
                const double majTol = std::max(planeTol * 2.0, seg.rMaj * 0.02);
                if (std::abs(r0Perp.Magnitude() - seg.rMaj) > majTol ||
                    std::abs(r1Perp.Magnitude() - seg.rMaj) > majTol)
                    return false;

                gp_Pnt pMid;
                bool hasMid = false;
                try
                {
                    const double uMid = 0.5 * (outerSurf.FirstUParameter() + outerSurf.LastUParameter());
                    const double vMid = 0.5 * (outerSurf.FirstVParameter() + outerSurf.LastVParameter());
                    pMid = outerSurf.Value(uMid, vMid);
                    hasMid = true;
                }
                catch (...) {}
                if (!hasMid || projPerp(pMid).Magnitude() <= tol)
                    pMid = shapeCenter(faces(outerFid));
                const gp_Vec rMidPerp = projPerp(pMid);
                if (rMidPerp.Magnitude() <= std::max(0.1 * (seg.rMaj - seg.rOut), tol))
                    return false;

                const gp_Dir eX(r0Perp);
                const gp_Dir eY = b0.Crossed(eX);
                auto angleInFrame = [&](const gp_Vec& vp) -> double {
                    double a = std::atan2(vp.Dot(gp_Vec(eY)), vp.Dot(gp_Vec(eX)));
                    if (a < 0.0)
                        a += 2.0 * kPi;
                    return a;
                };
                double angMid = angleInFrame(rMidPerp);
                double angEnd = angleInFrame(r1Perp);
                gp_Dir bendDir = b0;
                if (angMid > angEnd)
                {
                    bendDir.Reverse();
                    if (angMid > 1.0e-9)
                        angMid = 2.0 * kPi - angMid;
                    if (angEnd > 1.0e-9)
                        angEnd = 2.0 * kPi - angEnd;
                }
                if (angMid <= 0.005 || angEnd <= angMid + 0.005 || angEnd >= 2.0 * kPi - 0.01)
                    return false;

                gp_Pnt rotCheck = cA;
                gp_Trsf checkRot;
                checkRot.SetRotation(gp_Ax1(seg.bendCenter, bendDir), angEnd);
                rotCheck.Transform(checkRot);
                if (rotCheck.Distance(cB) > majTol)
                    return false;

                seg.bendAxis = bendDir;
                seg.theta = angEnd;
                seg.tIn = bendDir.Crossed(eX);
                seg.tOut = bendDir.Crossed(gp_Dir(r1Perp));
                if (std::abs(seg.tIn.Dot(nA)) < 0.99 || std::abs(seg.tOut.Dot(nB)) < 0.99)
                    return false;
            }
            else
            {
                return false;
            }
        }
        catch (...)
        {
            return false;
        }
    }

    for (int k = 1; k < K; ++k)
    {
        if (segs[std::size_t(k)].tIn.Dot(segs[std::size_t(k - 1)].tOut) < 0.99)
            return false;
    }

    // Step A: Split at interior junction planes (when K >= 2) and map children to segment order 0..K-1.
    std::vector<std::vector<TopoDS_Shape>> baseTracked[4];
    for (int dim = 1; dim <= 3; ++dim)
    {
        if (!trackedPerDim[dim])
            continue;
        baseTracked[dim].resize(trackedPerDim[dim]->size());
        for (std::size_t idx = 0; idx < trackedPerDim[dim]->size(); ++idx)
            baseTracked[dim][idx] = {(*trackedPerDim[dim])[idx]};
    }

    std::vector<TopoDS_Shape> segSolids(static_cast<std::size_t>(K));
    if (K == 1)
    {
        segSolids[0] = solid;
    }
    else
    {
        TopTools_ListOfShape args;
        args.Append(solid);
        BOPAlgo_Splitter splitter;
        splitter.SetArguments(args);
        splitter.SetTools(junctionSheets);
        splitter.SetRunParallel(Standard_False);
        splitter.SetNonDestructive(Standard_True);
        splitter.SetFuzzyValue(std::max(tol, double(Precision::Confusion())));
        splitter.Perform();
        if (splitter.HasErrors())
            return false;

        TopTools_IndexedMapOfShape children;
        TopExp::MapShapes(splitter.Shape(), TopAbs_SOLID, children);
        if (children.Extent() != K)
            return false;

        double sumVol = 0.0;
        const double sliverLimit = std::max(origVol * 1.0e-6, 1.0e-20);
        std::vector<TopTools_IndexedMapOfShape> childFaceMaps(static_cast<std::size_t>(K));
        for (int i = 1; i <= K; ++i)
        {
            const TopoDS_Shape ch = children(i);
            const double v = solidVolume(ch);
            if (!(v > sliverLimit))
                return false;
            sumVol += v;
            TopExp::MapShapes(ch, TopAbs_FACE, childFaceMaps[std::size_t(i - 1)]);
        }
        if (std::abs(sumVol - origVol) > std::max(1.0e-4 * origVol, 1.0e-12))
            return false;

        applyBopHistoryToTracked(splitter, baseTracked);

        std::vector<bool> usedChild(std::size_t(K), false);
        for (int r = 1; r <= K; ++r)
        {
            const TopoDS_Shape& origF = faces(rings[std::size_t(r)][0]);
            std::vector<TopoDS_Shape> candFaces;
            const TopTools_ListOfShape& modList = splitter.Modified(origF);
            if (!modList.IsEmpty())
            {
                for (TopTools_ListIteratorOfListOfShape it(modList); it.More(); it.Next())
                    candFaces.push_back(it.Value());
            }
            else if (!splitter.IsDeleted(origF))
            {
                candFaces.push_back(origF);
            }
            int matchedChild = -1;
            for (const TopoDS_Shape& cf : candFaces)
            {
                for (int ci = 0; ci < K; ++ci)
                {
                    if (childFaceMaps[std::size_t(ci)].Contains(cf))
                    {
                        if (matchedChild >= 0 && matchedChild != ci)
                            return false;
                        matchedChild = ci;
                    }
                }
            }
            if (matchedChild < 0 || usedChild[std::size_t(matchedChild)])
                return false;
            usedChild[std::size_t(matchedChild)] = true;
            segSolids[std::size_t(r - 1)] = children(matchedChild + 1);
        }
    }

    // Step B: Propagate continuous RMF (U, V) along segments, slice into 4 quadrants,
    // and dissolve stray STEP seam edges/vertices via ShapeUpgrade_UnifySameDomain.
    const gp_Dir tStart = segs[0].tIn;
    gp_Vec refUp(0, 0, 1);
    if (std::abs(refUp.Dot(gp_Vec(tStart))) > 0.9)
        refUp = gp_Vec(1, 0, 0);
    const gp_Dir uBase(gp_Vec(tStart).Crossed(refUp));
    const gp_Dir vBase = tStart.Crossed(uBase);

    const std::array<double, 3> rollOffsets = {0.0, kPi / 4.0, kPi / 6.0};
    for (double alpha0 : rollOffsets)
    {
        if (stop && stop())
            return false;

        std::vector<std::vector<TopoDS_Shape>> curTracked[4];
        for (int dim = 1; dim <= 3; ++dim)
            curTracked[dim] = baseTracked[dim];

        gp_Dir uDir(gp_Vec(uBase) * std::cos(alpha0) + gp_Vec(vBase) * std::sin(alpha0));
        gp_Dir vDir = tStart.Crossed(uDir);

        std::vector<TopoDS_Shape> allSectors;
        allSectors.reserve(std::size_t(4 * K));
        double totalSectorVol = 0.0;
        bool attemptOk = true;

        for (int k = 0; k < K && attemptOk; ++k)
        {
            const PipeSegment& seg = segs[std::size_t(k)];
            const gp_Pnt& cStart = boundaries[std::size_t(k)].center;
            const gp_Pnt& cEnd = boundaries[std::size_t(k + 1)].center;

            TopTools_ListOfShape quadTools;
            if (!seg.isBend)
            {
                const double w = std::max(seg.rOut * 1.35, seg.rOut + tol * 50.0);
                const double pad = std::max(0.05 * seg.length, tol * 50.0);
                const gp_Vec tV(seg.tIn);
                const gp_Vec uV(uDir);
                const gp_Vec vV(vDir);
                const gp_Pnt sBase = cStart.Translated(-tV * pad);
                const gp_Pnt eBase = cEnd.Translated(tV * pad);

                const TopoDS_Face sheetU = makeQuadSheet(
                    sBase.Translated(-uV * w), sBase.Translated(uV * w),
                    eBase.Translated(uV * w), eBase.Translated(-uV * w));
                const TopoDS_Face sheetV = makeQuadSheet(
                    sBase.Translated(-vV * w), sBase.Translated(vV * w),
                    eBase.Translated(vV * w), eBase.Translated(-vV * w));
                if (sheetU.IsNull() || sheetV.IsNull())
                {
                    attemptOk = false;
                    break;
                }
                quadTools.Append(sheetU);
                quadTools.Append(sheetV);
            }
            else
            {
                const double w = seg.rOut + std::min(0.25 * seg.rOut, 0.45 * (seg.rMaj - seg.rOut));
                const double angPad = std::max(0.0, std::min({0.05, 0.1 * seg.theta, 0.45 * (2.0 * kPi - 0.05 - seg.theta)}));
                const double totalAng = seg.theta + 2.0 * angPad;
                if (!(totalAng > 0.01 && totalAng < 2.0 * kPi - 0.01))
                {
                    attemptOk = false;
                    break;
                }
                const gp_Ax1 revAx(seg.bendCenter, seg.bendAxis);
                gp_Trsf backRot;
                backRot.SetRotation(revAx, -angPad);

                for (int planeIdx = 0; planeIdx < 2; ++planeIdx)
                {
                    const gp_Vec dVec = (planeIdx == 0) ? gp_Vec(uDir) : gp_Vec(vDir);
                    const gp_Pnt pA = cStart.Translated(-dVec * w).Transformed(backRot);
                    const gp_Pnt pB = cStart.Translated(dVec * w).Transformed(backRot);
                    const TopoDS_Edge lineEdge = BRepBuilderAPI_MakeEdge(pA, pB).Edge();
                    BRepPrimAPI_MakeRevol revol(lineEdge, revAx, totalAng, Standard_True);
                    if (!revol.IsDone() || revol.Shape().IsNull())
                    {
                        attemptOk = false;
                        break;
                    }
                    TopTools_IndexedMapOfShape rFaces;
                    TopExp::MapShapes(revol.Shape(), TopAbs_FACE, rFaces);
                    if (rFaces.Extent() < 1)
                    {
                        attemptOk = false;
                        break;
                    }
                    for (int rf = 1; rf <= rFaces.Extent(); ++rf)
                        quadTools.Append(rFaces(rf));
                }
                if (!attemptOk)
                    break;

                gp_Trsf fwdRot;
                fwdRot.SetRotation(revAx, seg.theta);
                gp_Vec uNext = gp_Vec(uDir).Transformed(fwdRot);
                uNext -= gp_Vec(seg.tOut) * uNext.Dot(gp_Vec(seg.tOut));
                if (uNext.Magnitude() <= 1.0e-9)
                {
                    attemptOk = false;
                    break;
                }
                uDir = gp_Dir(uNext);
                vDir = seg.tOut.Crossed(uDir);
            }

            const double segVol = solidVolume(segSolids[std::size_t(k)]);
            TopTools_ListOfShape segArgs;
            segArgs.Append(segSolids[std::size_t(k)]);
            BOPAlgo_Splitter qSplit;
            qSplit.SetArguments(segArgs);
            qSplit.SetTools(quadTools);
            qSplit.SetRunParallel(Standard_False);
            qSplit.SetNonDestructive(Standard_True);
            qSplit.SetFuzzyValue(std::max(tol, double(Precision::Confusion())));
            qSplit.Perform();
            if (qSplit.HasErrors())
            {
                attemptOk = false;
                break;
            }

            TopTools_IndexedMapOfShape qChildren;
            TopExp::MapShapes(qSplit.Shape(), TopAbs_SOLID, qChildren);
            if (qChildren.Extent() != 4)
            {
                attemptOk = false;
                break;
            }

            double sumSegQ = 0.0;
            const double qSliver = std::max(segVol * 1.0e-5, 1.0e-20);
            for (int qi = 1; qi <= 4; ++qi)
            {
                const double qv = solidVolume(qChildren(qi));
                if (!(qv > qSliver))
                {
                    attemptOk = false;
                    break;
                }
                sumSegQ += qv;
            }
            if (!attemptOk || std::abs(sumSegQ - segVol) > std::max(1.0e-4 * segVol, 1.0e-12))
            {
                attemptOk = false;
                break;
            }

            applyBopHistoryToTracked(qSplit, curTracked);

            for (int qi = 1; qi <= 4; ++qi)
            {
                const TopoDS_Shape qRaw = qChildren(qi);
                TopoDS_Shape qClean;
                Handle(BRepTools_History) qHist;
                if (unifySolidSameDomain(qRaw, tol, qClean, qHist))
                {
                    applyUnifyHistoryToTracked(qRaw, qClean, qHist, curTracked);
                }
                else
                {
                    qClean = qRaw;
                }
                if (!SmeshSweepAnalysis::analyzeMappedHex(qClean, tol, stop).valid)
                {
                    attemptOk = false;
                    break;
                }
                totalSectorVol += solidVolume(qClean);
                allSectors.push_back(qClean);
            }
        }

        if (attemptOk && allSectors.size() == std::size_t(4 * K) &&
            std::abs(totalSectorVol - origVol) <= std::max(1.0e-4 * origVol, 1.0e-12))
        {
            accepted = SplitOutput{};
            accepted.solids = std::move(allSectors);
            for (int dim = 1; dim <= 3; ++dim)
                accepted.modifiedPerDim[dim] = std::move(curTracked[dim]);
            accepted.ok = true;
            return true;
        }
    }

    return false;
}

// Pass B2: Multi-segment curved-path pipe/duct decomposition at miter/junction planes.
inline bool tryCurvedPathDecompose(const TopoDS_Shape& solid,
                                   double tol,
                                   const std::function<bool()>& stop,
                                   const std::vector<TopoDS_Shape>* trackedPerDim[4],
                                   SplitOutput& accepted)
{
    if (stop && stop())
        return false;
    if (isSweepOrHexQuick(solid, tol, stop))
        return false;

    const double origVol = solidVolume(solid);
    const double diag = std::max(1.0e-9, shapeDiag(solid));
    TopTools_IndexedMapOfShape faces, edges;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    TopExp::MapShapes(solid, TopAbs_EDGE, edges);
    const int nFaces = faces.Extent();
    if (nFaces < 4 || nFaces > 128)
        return false;

    TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, edgeFaces);

    std::vector<std::vector<int>> faceAdj(std::size_t(nFaces + 1));
    std::map<std::pair<int, int>, std::vector<int>> sharedEdges;
    for (int e = 1; e <= edges.Extent(); ++e)
    {
        if (!edgeFaces.Contains(edges(e)))
            continue;
        const auto& adj = edgeFaces.FindFromKey(edges(e));
        std::vector<int> fIds;
        for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next())
        {
            const int fid = faces.FindIndex(it.Value());
            if (fid > 0 && std::find(fIds.begin(), fIds.end(), fid) == fIds.end())
                fIds.push_back(fid);
        }
        if (fIds.size() == 2)
        {
            const int fa = fIds[0];
            const int fb = fIds[1];
            faceAdj[std::size_t(fa)].push_back(fb);
            faceAdj[std::size_t(fb)].push_back(fa);
            const std::pair<int, int> key = {std::min(fa, fb), std::max(fa, fb)};
            sharedEdges[key].push_back(e);
        }
    }
    for (int f = 1; f <= nFaces; ++f)
    {
        auto& v = faceAdj[std::size_t(f)];
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    }

    std::vector<int> startCandidates;
    for (int f = 1; f <= nFaces; ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        gp_Pln pln;
        if (!isPlaneFace(face, pln))
            continue;
        TopTools_IndexedMapOfShape wires;
        TopExp::MapShapes(face, TopAbs_WIRE, wires);
        if (wires.Extent() >= 1 && wires.Extent() <= 2)
            startCandidates.push_back(f);
        if (startCandidates.size() >= 24)
            break;
    }

    const double planeTol = std::max({tol * 50.0, diag * 1.0e-3, 1.0e-5});
    for (int fStart : startCandidates)
    {
        if (stop && stop())
            return false;

        std::vector<bool> visited(std::size_t(nFaces + 1), false);
        std::vector<std::vector<int>> rings;
        rings.push_back({fStart});
        visited[std::size_t(fStart)] = true;
        int visitedCount = 1;

        while (true)
        {
            std::vector<int> nextRing;
            for (int f : rings.back())
            {
                for (int nb : faceAdj[std::size_t(f)])
                {
                    if (!visited[std::size_t(nb)])
                    {
                        visited[std::size_t(nb)] = true;
                        nextRing.push_back(nb);
                        ++visitedCount;
                    }
                }
            }
            if (nextRing.empty())
                break;
            rings.push_back(std::move(nextRing));
        }

        if (visitedCount != nFaces || rings.size() < 3 || rings.back().size() != 1)
            continue;

        const int K = int(rings.size()) - 2;
        const std::size_t ringSize = rings[1].size();
        if (ringSize < 1 || ringSize > 16)
            continue;
        bool uniformRings = true;
        for (int r = 1; r <= K; ++r)
        {
            if (rings[std::size_t(r)].size() != ringSize)
            {
                uniformRings = false;
                break;
            }
        }
        if (!uniformRings)
            continue;

        if (ringSize == 2 &&
            tryHollowPipeRMFDecompose(solid, faces, edges, sharedEdges, rings, tol, diag,
                                      stop, trackedPerDim, accepted))
        {
            return true;
        }
        if (K < 2)
            continue;

        TopTools_ListOfShape junctionSheets;
        bool sheetsOk = true;
        for (int r = 1; r <= K - 1 && sheetsOk; ++r)
        {
            std::vector<int> juncEdges;
            for (int fa : rings[std::size_t(r)])
            {
                for (int fb : rings[std::size_t(r + 1)])
                {
                    const auto it = sharedEdges.find({std::min(fa, fb), std::max(fa, fb)});
                    if (it != sharedEdges.end())
                        juncEdges.insert(juncEdges.end(), it->second.begin(), it->second.end());
                }
            }
            std::sort(juncEdges.begin(), juncEdges.end());
            juncEdges.erase(std::unique(juncEdges.begin(), juncEdges.end()), juncEdges.end());
            if (juncEdges.empty())
            {
                sheetsOk = false;
                break;
            }

            bool hasPln = false;
            gp_Pln pln;
            std::vector<gp_Pnt> samples;
            for (int eid : juncEdges)
            {
                try
                {
                    BRepAdaptor_Curve curve(TopoDS::Edge(edges(eid)));
                    if (!hasPln && curve.GetType() == GeomAbs_Circle)
                    {
                        pln = gp_Pln(curve.Circle().Position());
                        hasPln = true;
                    }
                    else if (!hasPln && curve.GetType() == GeomAbs_Ellipse)
                    {
                        pln = gp_Pln(curve.Ellipse().Position());
                        hasPln = true;
                    }
                    const double u0 = curve.FirstParameter();
                    const double u1 = curve.LastParameter();
                    for (int s = 0; s < 8; ++s)
                    {
                        const double u = u0 + (u1 - u0) * (double(s) / 7.0);
                        samples.push_back(curve.Value(u));
                    }
                }
                catch (...)
                {
                    sheetsOk = false;
                    break;
                }
            }
            if (!sheetsOk || samples.size() < 3)
            {
                sheetsOk = false;
                break;
            }

            if (!hasPln)
            {
                gp_XYZ sum(0, 0, 0);
                for (const gp_Pnt& p : samples)
                    sum += p.XYZ();
                const gp_Pnt centroid(sum * (1.0 / double(samples.size())));
                gp_Vec bestCross(0, 0, 0);
                double bestNorm = 0.0;
                for (std::size_t i = 0; i < samples.size(); ++i)
                {
                    const gp_Vec va(centroid, samples[i]);
                    for (std::size_t j = i + 1; j < samples.size(); ++j)
                    {
                        const gp_Vec cr = va.Crossed(gp_Vec(centroid, samples[j]));
                        const double m = cr.Magnitude();
                        if (m > bestNorm)
                        {
                            bestNorm = m;
                            bestCross = cr;
                        }
                    }
                }
                if (bestNorm <= 1.0e-9)
                {
                    sheetsOk = false;
                    break;
                }
                pln = gp_Pln(centroid, gp_Dir(bestCross));
                hasPln = true;
            }

            for (const gp_Pnt& p : samples)
            {
                if (pln.Distance(p) > planeTol)
                {
                    sheetsOk = false;
                    break;
                }
            }
            if (!sheetsOk)
                break;

            const gp_Pnt orig = pln.Location();
            const gp_Dir xDir = pln.XAxis().Direction();
            const gp_Dir yDir = pln.YAxis().Direction();
            double uMin = 1.0e30, uMax = -1.0e30, vMin = 1.0e30, vMax = -1.0e30;
            for (const gp_Pnt& p : samples)
            {
                const gp_Vec vp(orig, p);
                const double u = vp.Dot(gp_Vec(xDir));
                const double v = vp.Dot(gp_Vec(yDir));
                uMin = std::min(uMin, u);
                uMax = std::max(uMax, u);
                vMin = std::min(vMin, v);
                vMax = std::max(vMax, v);
            }
            const double spanUV = std::max({uMax - uMin, vMax - vMin, tol * 10.0});
            const double pad = std::max(0.15 * spanUV, tol * 50.0);
            BRepBuilderAPI_MakeFace mf(pln, uMin - pad, uMax + pad, vMin - pad, vMax + pad);
            if (!mf.IsDone() || mf.Face().IsNull())
            {
                sheetsOk = false;
                break;
            }
            junctionSheets.Append(mf.Face());
        }
        if (!sheetsOk || junctionSheets.IsEmpty())
            continue;

        SplitOutput out;
        if (!runSplitterOnSolid(solid, junctionSheets, tol, trackedPerDim, out))
            continue;
        if (out.solids.size() < 2 || out.solids.size() > std::size_t(K + 2))
            continue;

        double covered = 0.0;
        bool validChildren = true;
        for (const TopoDS_Shape& ch : out.solids)
        {
            const double cv = solidVolume(ch);
            if (cv < origVol * 1.0e-5)
            {
                validChildren = false;
                break;
            }
            if (isSweepOrHexQuick(ch, tol, stop))
                covered += cv;
        }
        if (validChildren && covered / std::max(origVol, 1.0e-30) >= 0.95)
        {
            accepted = std::move(out);
            return true;
        }
        if (validChildren)
        {
            double cleanedCovered = 0.0;
            for (std::size_t ci = 0; ci < out.solids.size(); ++ci)
            {
                TopoDS_Shape ch = out.solids[ci];
                if (!isSweepOrHexQuick(ch, tol, stop))
                {
                    TopoDS_Shape chClean;
                    Handle(BRepTools_History) chHist;
                    if (unifySolidSameDomain(ch, tol, chClean, chHist))
                    {
                        applyUnifyHistoryToTracked(ch, chClean, chHist, out.modifiedPerDim);
                        out.solids[ci] = chClean;
                        ch = chClean;
                    }
                }
                if (isSweepOrHexQuick(ch, tol, stop))
                    cleanedCovered += solidVolume(ch);
            }
            if (cleanedCovered / std::max(origVol, 1.0e-30) >= 0.95)
            {
                accepted = std::move(out);
                return true;
            }
        }
    }
    return false;
}

// Pass B3a: Multi-hole rectangular plate -> grid/bisector split into single-hole C3 plates or MappedHex blocks.
inline bool tryMultiHolePlateDecompose(const TopoDS_Shape& solid,
                                       double tol,
                                       const std::function<bool()>& stop,
                                       const std::vector<TopoDS_Shape>* trackedPerDim[4],
                                       SplitOutput& accepted)
{
    if (stop && stop())
        return false;

    const double origVol = solidVolume(solid);
    const double diag = std::max(1.0e-9, shapeDiag(solid));
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() < 8 || faces.Extent() > 128)
        return false;

    std::vector<int> multiWirePlanars;
    for (int f = 1; f <= faces.Extent(); ++f)
    {
        gp_Pln pln;
        if (!isPlaneFace(TopoDS::Face(faces(f)), pln))
            continue;
        TopTools_IndexedMapOfShape wires;
        TopExp::MapShapes(faces(f), TopAbs_WIRE, wires);
        if (wires.Extent() >= 3 && wires.Extent() <= 17)
            multiWirePlanars.push_back(f);
    }
    if (multiWirePlanars.size() != 2)
        return false;

    const TopoDS_Face c0 = TopoDS::Face(faces(multiWirePlanars[0]));
    const TopoDS_Face c1 = TopoDS::Face(faces(multiWirePlanars[1]));
    gp_Pln p0, p1;
    if (!isPlaneFace(c0, p0) || !isPlaneFace(c1, p1))
        return false;
    gp_Dir d = p0.Axis().Direction();
    canonicalAxisDir(d);
    if (std::abs(p1.Axis().Direction().Dot(d)) < 0.995)
        return false;

    const double area0 = shapeArea(c0);
    const double area1 = shapeArea(c1);
    if (!(area0 > tol * tol) || std::abs(area0 - area1) > 0.01 * std::max(area0, area1))
        return false;

    TopTools_IndexedMapOfShape w0, w1;
    TopExp::MapShapes(c0, TopAbs_WIRE, w0);
    TopExp::MapShapes(c1, TopAbs_WIRE, w1);
    if (w0.Extent() != w1.Extent())
        return false;
    const int K = w0.Extent() - 1;
    if (K < 2 || K > 16)
        return false;

    const gp_Pnt cen0 = shapeCenter(c0);
    const gp_Pnt cen1 = shapeCenter(c1);
    double zMin = 0.0;
    double zMax = gp_Vec(cen0, cen1).Dot(gp_Vec(d));
    if (std::abs(zMax) <= tol)
        return false;
    if (zMax < zMin)
        std::swap(zMin, zMax);

    for (int f = 1; f <= faces.Extent(); ++f)
    {
        if (f == multiWirePlanars[0] || f == multiWirePlanars[1])
            continue;
        const TopoDS_Face face = TopoDS::Face(faces(f));
        gp_Pln wp;
        if (isPlaneFace(face, wp))
        {
            if (std::abs(wp.Axis().Direction().Dot(d)) > 0.05)
                return false;
        }
        else
        {
            gp_Ax1 ax;
            GeomAbs_SurfaceType st = GeomAbs_OtherSurface;
            if (!faceAxis(face, ax, st) || st != GeomAbs_Cylinder ||
                std::abs(ax.Direction().Dot(d)) < 0.995)
                return false;
        }
    }

    std::vector<gp_Pnt> outerCorners;
    struct HoleCircle { gp_Pnt center; double r = 0.0; };
    std::vector<HoleCircle> circles;
    for (int wi = 1; wi <= w0.Extent(); ++wi)
    {
        std::vector<TopoDS_Edge> we;
        std::vector<gp_Pnt> wv;
        for (BRepTools_WireExplorer wx(TopoDS::Wire(w0(wi)), c0); wx.More(); wx.Next())
        {
            we.push_back(wx.Current());
            wv.push_back(BRep_Tool::Pnt(wx.CurrentVertex()));
        }
        if (we.size() == 1)
        {
            try
            {
                BRepAdaptor_Curve cur(we[0]);
                if (cur.GetType() != GeomAbs_Circle)
                    return false;
                circles.push_back({cur.Circle().Location(), cur.Circle().Radius()});
            }
            catch (...)
            {
                return false;
            }
        }
        else if (we.size() == 4 && outerCorners.empty())
        {
            for (const TopoDS_Edge& edge : we)
            {
                try
                {
                    if (BRepAdaptor_Curve(edge).GetType() != GeomAbs_Line)
                        return false;
                }
                catch (...)
                {
                    return false;
                }
            }
            outerCorners = wv;
        }
        else
        {
            return false;
        }
    }
    if (outerCorners.size() != 4 || int(circles.size()) != K)
        return false;

    int bestEdgeIdx = 0;
    double bestEdgeLen = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const double len = outerCorners[std::size_t(i)].Distance(outerCorners[std::size_t((i + 1) % 4)]);
        if (len > bestEdgeLen)
        {
            bestEdgeLen = len;
            bestEdgeIdx = i;
        }
    }
    if (bestEdgeLen <= tol)
        return false;

    const gp_Pnt origin = cen0;
    gp_Vec uVec(outerCorners[std::size_t(bestEdgeIdx)], outerCorners[std::size_t((bestEdgeIdx + 1) % 4)]);
    uVec -= gp_Vec(d) * uVec.Dot(gp_Vec(d));
    if (uVec.Magnitude() <= tol)
        return false;
    gp_Dir uDir(uVec);
    canonicalAxisDir(uDir);
    const gp_Dir vDir = d.Crossed(uDir);

    double uMin = 1.0e30, uMax = -1.0e30, vMin = 1.0e30, vMax = -1.0e30;
    for (const gp_Pnt& pt : outerCorners)
    {
        const gp_Vec vp(origin, pt);
        const double u = vp.Dot(gp_Vec(uDir));
        const double v = vp.Dot(gp_Vec(vDir));
        uMin = std::min(uMin, u);
        uMax = std::max(uMax, u);
        vMin = std::min(vMin, v);
        vMax = std::max(vMax, v);
    }

    struct Hole2D { double u = 0.0, v = 0.0, r = 0.0; };
    std::vector<Hole2D> holes;
    holes.reserve(circles.size());
    double minR = 1.0e30;
    for (const HoleCircle& hc : circles)
    {
        const gp_Vec vp(origin, hc.center);
        holes.push_back({vp.Dot(gp_Vec(uDir)), vp.Dot(gp_Vec(vDir)), hc.r});
        minR = std::min(minR, hc.r);
    }
    const double clearTol = std::max(tol * 20.0, 0.05 * minR);

    auto findAxisCuts = [&](bool alongU) {
        std::vector<Hole2D> sorted = holes;
        std::sort(sorted.begin(), sorted.end(), [&](const Hole2D& a, const Hole2D& b) {
            return (alongU ? a.u : a.v) < (alongU ? b.u : b.v);
        });
        std::vector<double> cuts;
        double runMax = (alongU ? sorted[0].u : sorted[0].v) + sorted[0].r;
        for (std::size_t i = 1; i < sorted.size(); ++i)
        {
            const double lo = (alongU ? sorted[i].u : sorted[i].v) - sorted[i].r;
            if (runMax + clearTol < lo)
                cuts.push_back(0.5 * (runMax + lo));
            runMax = std::max(runMax, (alongU ? sorted[i].u : sorted[i].v) + sorted[i].r);
        }
        return cuts;
    };

    const std::vector<double> uCuts = findAxisCuts(true);
    const std::vector<double> vCuts = findAxisCuts(false);

    auto pt3d = [&](double u, double v, double z) {
        return gp_Pnt(origin.X() + uDir.X() * u + vDir.X() * v + d.X() * z,
                      origin.Y() + uDir.Y() * u + vDir.Y() * v + d.Y() * z,
                      origin.Z() + uDir.Z() * u + vDir.Z() * v + d.Z() * z);
    };
    const double spanZ = std::max(1.0e-6, zMax - zMin);
    const double padZ = std::max(0.25 * spanZ, diag * 0.15);
    const double padUV = std::max(0.25 * std::max(uMax - uMin, vMax - vMin), diag * 0.15);
    const double zBot = zMin - padZ;
    const double zTop = zMax + padZ;

    bool gridSeparated = false;
    if (!uCuts.empty() || !vCuts.empty())
    {
        std::map<std::pair<int, int>, int> cellCounts;
        gridSeparated = true;
        for (const Hole2D& h : holes)
        {
            int bu = 0;
            while (bu < int(uCuts.size()) && h.u > uCuts[std::size_t(bu)])
                ++bu;
            int bv = 0;
            while (bv < int(vCuts.size()) && h.v > vCuts[std::size_t(bv)])
                ++bv;
            if (++cellCounts[{bu, bv}] > 1)
            {
                gridSeparated = false;
                break;
            }
        }
    }

    TopTools_ListOfShape tools;
    if (gridSeparated)
    {
        for (double uc : uCuts)
        {
            const TopoDS_Face sheet = makeQuadSheet(
                pt3d(uc, vMin - padUV, zBot), pt3d(uc, vMax + padUV, zBot),
                pt3d(uc, vMax + padUV, zTop), pt3d(uc, vMin - padUV, zTop));
            if (sheet.IsNull())
                return false;
            tools.Append(sheet);
        }
        for (double vc : vCuts)
        {
            const TopoDS_Face sheet = makeQuadSheet(
                pt3d(uMin - padUV, vc, zBot), pt3d(uMax + padUV, vc, zBot),
                pt3d(uMax + padUV, vc, zTop), pt3d(uMin - padUV, vc, zTop));
            if (sheet.IsNull())
                return false;
            tools.Append(sheet);
        }
    }
    else if (K == 2)
    {
        const double du = holes[1].u - holes[0].u;
        const double dv = holes[1].v - holes[0].v;
        const double dist = std::hypot(du, dv);
        if (dist <= holes[0].r + holes[1].r + clearTol)
            return false;
        const double ux = du / dist;
        const double vx = dv / dist;
        const double tMid = holes[0].r + 0.5 * (dist - holes[0].r - holes[1].r);
        const double cu = holes[0].u + ux * tMid;
        const double cv = holes[0].v + vx * tMid;
        const double ext = std::hypot(uMax - uMin, vMax - vMin) + padUV;
        const double px = -vx;
        const double py = ux;
        const TopoDS_Face sheet = makeQuadSheet(
            pt3d(cu - px * ext, cv - py * ext, zBot), pt3d(cu + px * ext, cv + py * ext, zBot),
            pt3d(cu + px * ext, cv + py * ext, zTop), pt3d(cu - px * ext, cv - py * ext, zTop));
        if (sheet.IsNull())
            return false;
        tools.Append(sheet);
    }
    else
    {
        return false;
    }

    if (tools.IsEmpty())
        return false;

    SplitOutput out;
    if (!runSplitterOnSolid(solid, tools, tol, trackedPerDim, out))
        return false;
    if (out.solids.size() < 2 || out.solids.size() > 32)
        return false;

    for (const TopoDS_Shape& ch : out.solids)
    {
        if (solidVolume(ch) < origVol * 1.0e-5)
            return false;
        if (!inspectHolePlateC3(ch, tol).valid &&
            !SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
            return false;
    }
    accepted = std::move(out);
    return true;
}

// Pass B3b: General FieldCraft 2D cross-section decomposition (concave orthogonal & general polygons).
inline bool tryCrossSectionDecompose(const TopoDS_Shape& solid,
                                       double tol,
                                       const std::function<bool()>& stop,
                                       const std::vector<TopoDS_Shape>* trackedPerDim[4],
                                       SplitOutput& accepted)
{
    if (stop && stop())
        return false;
    if (SmeshSweepAnalysis::analyzeMappedHex(solid, tol, stop).valid)
        return false;

    const double origVol = solidVolume(solid);
    const double diag = std::max(1.0e-9, shapeDiag(solid));
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    if (faces.Extent() < 7 || faces.Extent() > 66)
        return false;

    int capFaces[2] = {0, 0};
    int sideFaces = 0;
    const int expectedSides = faces.Extent() - 2;
    std::vector<gp_Pln> facePlns(std::size_t(faces.Extent() + 1));
    std::vector<int> wireCounts(std::size_t(faces.Extent() + 1), 0);
    std::vector<int> wireEdgeCounts(std::size_t(faces.Extent() + 1), 0);
    for (int f = 1; f <= faces.Extent(); ++f)
    {
        const TopoDS_Face face = TopoDS::Face(faces(f));
        if (!isPlaneFace(face, facePlns[std::size_t(f)]))
            return false;
        TopTools_IndexedMapOfShape wires, fEdges;
        TopExp::MapShapes(face, TopAbs_WIRE, wires);
        TopExp::MapShapes(face, TopAbs_EDGE, fEdges);
        wireCounts[std::size_t(f)] = wires.Extent();
        wireEdgeCounts[std::size_t(f)] = fEdges.Extent();
        if (wires.Extent() != 1)
            return false;
    }

    // Identify the pair of parallel congruent caps having N >= 5 straight edges and vertical walls elsewhere.
    bool foundCaps = false;
    gp_Dir d(0, 0, 1);
    for (int fi = 1; fi <= faces.Extent() && !foundCaps; ++fi)
    {
        if (wireEdgeCounts[std::size_t(fi)] != expectedSides)
            continue;
        gp_Dir ni = facePlns[std::size_t(fi)].Axis().Direction();
        canonicalAxisDir(ni);
        const double ai = shapeArea(faces(fi));
        if (!(ai > tol * tol))
            continue;
        for (int fj = fi + 1; fj <= faces.Extent(); ++fj)
        {
            if (wireEdgeCounts[std::size_t(fj)] != expectedSides)
                continue;
            if (std::abs(facePlns[std::size_t(fj)].Axis().Direction().Dot(ni)) < 0.995)
                continue;
            const double aj = shapeArea(faces(fj));
            if (std::abs(ai - aj) > 0.01 * std::max(ai, aj))
                continue;
            bool allSideVert = true;
            sideFaces = 0;
            for (int fk = 1; fk <= faces.Extent(); ++fk)
            {
                if (fk == fi || fk == fj)
                    continue;
                if (std::abs(facePlns[std::size_t(fk)].Axis().Direction().Dot(ni)) > 0.05)
                {
                    allSideVert = false;
                    break;
                }
                ++sideFaces;
            }
            if (allSideVert && sideFaces == expectedSides)
            {
                capFaces[0] = fi;
                capFaces[1] = fj;
                d = ni;
                foundCaps = true;
                break;
            }
        }
    }
    if (!foundCaps)
        return false;

    const TopoDS_Face c0 = TopoDS::Face(faces(capFaces[0]));
    const TopoDS_Face c1 = TopoDS::Face(faces(capFaces[1]));
    const gp_Pnt origin = shapeCenter(c0);
    double zMin = 0.0;
    double zMax = gp_Vec(origin, shapeCenter(c1)).Dot(gp_Vec(d));
    if (std::abs(zMax) <= tol)
        return false;
    if (zMax < zMin)
        std::swap(zMin, zMax);

    TopTools_IndexedMapOfShape c0Wires;
    TopExp::MapShapes(c0, TopAbs_WIRE, c0Wires);
    std::vector<gp_Pnt> loop3D;
    for (BRepTools_WireExplorer wx(TopoDS::Wire(c0Wires(1)), c0); wx.More(); wx.Next())
    {
        try
        {
            if (BRepAdaptor_Curve(wx.Current()).GetType() != GeomAbs_Line)
                return false;
        }
        catch (...)
        {
            return false;
        }
        loop3D.push_back(BRep_Tool::Pnt(wx.CurrentVertex()));
    }
    const int N = int(loop3D.size());
    if (N != expectedSides || N < 5 || N > 64)
        return false;

    int bestEdge = 0;
    double bestLen = 0.0;
    for (int i = 0; i < N; ++i)
    {
        const double len = loop3D[std::size_t(i)].Distance(loop3D[std::size_t((i + 1) % N)]);
        if (len > bestLen)
        {
            bestLen = len;
            bestEdge = i;
        }
    }
    if (bestLen <= tol)
        return false;
    gp_Vec uVec(loop3D[std::size_t(bestEdge)], loop3D[std::size_t((bestEdge + 1) % N)]);
    uVec -= gp_Vec(d) * uVec.Dot(gp_Vec(d));
    if (uVec.Magnitude() <= tol)
        return false;
    gp_Dir uDir(uVec);
    canonicalAxisDir(uDir);
    const gp_Dir vDir = d.Crossed(uDir);

    struct Pt2 { double u = 0.0, v = 0.0; };
    std::vector<Pt2> poly;
    poly.reserve(std::size_t(N));
    double uMin = 1.0e30, uMax = -1.0e30, vMin = 1.0e30, vMax = -1.0e30;
    for (const gp_Pnt& p : loop3D)
    {
        const gp_Vec vp(origin, p);
        const double u = vp.Dot(gp_Vec(uDir));
        const double v = vp.Dot(gp_Vec(vDir));
        poly.push_back({u, v});
        uMin = std::min(uMin, u);
        uMax = std::max(uMax, u);
        vMin = std::min(vMin, v);
        vMax = std::max(vMax, v);
    }

    auto signedArea2 = [](const std::vector<Pt2>& pts) {
        double s = 0.0;
        const std::size_t n = pts.size();
        for (std::size_t i = 0; i < n; ++i)
        {
            const std::size_t j = (i + 1) % n;
            s += pts[i].u * pts[j].v - pts[j].u * pts[i].v;
        }
        return 0.5 * s;
    };
    if (signedArea2(poly) < 0.0)
        std::reverse(poly.begin(), poly.end());

    const double spanUV = std::max(1.0e-6, std::hypot(uMax - uMin, vMax - vMin));
    const double cTol = std::max(tol * 20.0, spanUV * 1.0e-5);
    const double spanZ = std::max(1.0e-6, zMax - zMin);
    const double padZ = std::max(0.25 * spanZ, diag * 0.15);
    const double padUV = std::max(0.25 * spanUV, diag * 0.15);
    const double zBot = zMin - padZ;
    const double zTop = zMax + padZ;

    auto pt3d = [&](const Pt2& q, double z) {
        return gp_Pnt(origin.X() + uDir.X() * q.u + vDir.X() * q.v + d.X() * z,
                      origin.Y() + uDir.Y() * q.u + vDir.Y() * q.v + d.Y() * z,
                      origin.Z() + uDir.Z() * q.u + vDir.Z() * q.v + d.Z() * z);
    };
    auto cross2 = [](const Pt2& a, const Pt2& b, const Pt2& c) {
        return (b.u - a.u) * (c.v - a.v) - (b.v - a.v) * (c.u - a.u);
    };
    auto dist2 = [](const Pt2& a, const Pt2& b) {
        return std::hypot(b.u - a.u, b.v - a.v);
    };
    auto findReflex = [&](const std::vector<Pt2>& pts) {
        std::vector<int> idx;
        const int m = int(pts.size());
        for (int i = 0; i < m; ++i)
        {
            const Pt2& prev = pts[std::size_t((i + m - 1) % m)];
            const Pt2& curr = pts[std::size_t(i)];
            const Pt2& next = pts[std::size_t((i + 1) % m)];
            const double l1 = std::max(cTol, dist2(prev, curr));
            const double l2 = std::max(cTol, dist2(curr, next));
            if (cross2(prev, curr, next) / (l1 * l2) < -1.0e-3)
                idx.push_back(i);
        }
        return idx;
    };

    const std::vector<int> reflexVerts = findReflex(poly);
    bool allOrthogonal = true;
    for (int i = 0; i < N; ++i)
    {
        const Pt2& a = poly[std::size_t(i)];
        const Pt2& b = poly[std::size_t((i + 1) % N)];
        const double len = std::max(cTol, dist2(a, b));
        if (std::abs(b.u - a.u) > 0.02 * len && std::abs(b.v - a.v) > 0.02 * len)
        {
            allOrthogonal = false;
            break;
        }
    }

    // Mode 1: Orthogonal rectilinear concave polygons -> axis-aligned reflex cuts -> 100% MappedHex.
    if (allOrthogonal && !reflexVerts.empty())
    {
        auto uniqueSorted = [&](std::vector<double> vals, double lo, double hi) {
            std::sort(vals.begin(), vals.end());
            std::vector<double> out;
            for (double val : vals)
            {
                if (val <= lo + cTol || val >= hi - cTol)
                    continue;
                if (out.empty() || std::abs(val - out.back()) > cTol)
                    out.push_back(val);
            }
            return out;
        };
        std::vector<double> rawU, rawV;
        for (int r : reflexVerts)
        {
            rawU.push_back(poly[std::size_t(r)].u);
            rawV.push_back(poly[std::size_t(r)].v);
        }
        const std::vector<double> uCuts = uniqueSorted(rawU, uMin, uMax);
        const std::vector<double> vCuts = uniqueSorted(rawV, vMin, vMax);
        if (!uCuts.empty() && uCuts.size() + vCuts.size() <= 12 ||
            (uCuts.empty() && !vCuts.empty() && vCuts.size() <= 12))
        {
            TopTools_ListOfShape tools;
            for (double uc : uCuts)
            {
                const TopoDS_Face sh = makeQuadSheet(
                    pt3d({uc, vMin - padUV}, zBot), pt3d({uc, vMax + padUV}, zBot),
                    pt3d({uc, vMax + padUV}, zTop), pt3d({uc, vMin - padUV}, zTop));
                if (!sh.IsNull())
                    tools.Append(sh);
            }
            for (double vc : vCuts)
            {
                const TopoDS_Face sh = makeQuadSheet(
                    pt3d({uMin - padUV, vc}, zBot), pt3d({uMax + padUV, vc}, zBot),
                    pt3d({uMax + padUV, vc}, zTop), pt3d({uMin - padUV, vc}, zTop));
                if (!sh.IsNull())
                    tools.Append(sh);
            }
            SplitOutput out;
            if (!tools.IsEmpty() && runSplitterOnSolid(solid, tools, tol, trackedPerDim, out) &&
                out.solids.size() >= 2 && out.solids.size() <= 48)
            {
                bool allHex = true;
                for (const TopoDS_Shape& ch : out.solids)
                {
                    if (solidVolume(ch) < origVol * 1.0e-5 ||
                        !SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
                    {
                        allHex = false;
                        break;
                    }
                }
                if (allHex)
                {
                    accepted = std::move(out);
                    return true;
                }
            }
        }
    }

    // Mode 2: General 2D recursive polygon decomposition (non-orthogonal concave & convex N>=5 polygons).
    auto pointOnSeg = [&](const Pt2& p, const Pt2& a, const Pt2& b) {
        const double len = dist2(a, b);
        if (len <= cTol)
            return false;
        const double area = std::abs(cross2(a, b, p)) / len;
        if (area > cTol)
            return false;
        const double dot = (p.u - a.u) * (b.u - a.u) + (p.v - a.v) * (b.v - a.v);
        return dot >= -cTol * len && dot <= len * len + cTol * len;
    };
    auto pointInPoly = [&](const Pt2& p, const std::vector<Pt2>& pts) {
        const std::size_t m = pts.size();
        for (std::size_t i = 0; i < m; ++i)
            if (pointOnSeg(p, pts[i], pts[(i + 1) % m]))
                return false;
        bool inside = false;
        for (std::size_t i = 0, j = m - 1; i < m; j = i++)
        {
            const bool yi = pts[i].v > p.v;
            const bool yj = pts[j].v > p.v;
            if (yi != yj)
            {
                const double xInt = (pts[j].u - pts[i].u) * (p.v - pts[i].v) / (pts[j].v - pts[i].v) + pts[i].u;
                if (p.u < xInt)
                    inside = !inside;
            }
        }
        return inside;
    };
    auto segIntersectProper = [&](const Pt2& a, const Pt2& b, const Pt2& c, const Pt2& e) {
        const double c1 = cross2(a, b, c);
        const double c2 = cross2(a, b, e);
        const double c3 = cross2(c, e, a);
        const double c4 = cross2(c, e, b);
        return (c1 * c2 < -cTol * cTol) && (c3 * c4 < -cTol * cTol);
    };
    auto segmentInsidePoly = [&](const Pt2& a, const Pt2& b, const std::vector<Pt2>& pts, int skipA, int skipEdge) {
        const int m = int(pts.size());
        for (double t : {0.25, 0.5, 0.75})
        {
            const Pt2 mid{a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t};
            if (!pointInPoly(mid, pts))
                return false;
        }
        for (int e = 0; e < m; ++e)
        {
            const int eNext = (e + 1) % m;
            if (e == skipEdge || e == skipA || eNext == skipA)
                continue;
            if (segIntersectProper(a, b, pts[std::size_t(e)], pts[std::size_t(eNext)]))
                return false;
            if (dist2(b, pts[std::size_t(e)]) > cTol && dist2(b, pts[std::size_t(eNext)]) > cTol &&
                pointOnSeg(pts[std::size_t(e)], a, b))
                return false;
        }
        return true;
    };
    auto sinAngle = [&](const Pt2& prev, const Pt2& v, const Pt2& q) {
        const double l1 = std::max(cTol, dist2(prev, v));
        const double l2 = std::max(cTol, dist2(v, q));
        return std::abs(cross2(prev, v, q)) / (l1 * l2);
    };

    struct Cut2D { Pt2 a, b; };
    std::vector<Cut2D> cuts2d;
    std::function<void(const std::vector<Pt2>&, int)> decomposePoly2D =
        [&](const std::vector<Pt2>& pts, int depth)
    {
        const int m = int(pts.size());
        if (m <= 4 || depth > 8 || cuts2d.size() >= 12)
            return;
        const std::vector<int> reflex = findReflex(pts);

        struct CandCut
        {
            int idxA = -1;
            int idxB = -1;     // >=0 if vertex-to-vertex
            int hitEdge = -1;  // >=0 if edge hit
            Pt2 targetPt;
            double score = -1.0e30;
        } best;

        if (!reflex.empty())
        {
            std::vector<bool> isRef(std::size_t(m), false);
            for (int r : reflex)
                isRef[std::size_t(r)] = true;

            for (int ri : reflex)
            {
                const Pt2& a = pts[std::size_t(ri)];
                const Pt2& aPrev = pts[std::size_t((ri + m - 1) % m)];
                const Pt2& aNext = pts[std::size_t((ri + 1) % m)];

                // (a) Vertex-to-vertex internal diagonals resolving reflex angle at ri
                for (int rj = 0; rj < m; ++rj)
                {
                    if (rj == ri || rj == (ri + 1) % m || rj == (ri + m - 1) % m)
                        continue;
                    const Pt2& b = pts[std::size_t(rj)];
                    const double len = dist2(a, b);
                    if (len <= cTol || !segmentInsidePoly(a, b, pts, ri, -1))
                        continue;
                    // Check left (aPrev, a, b) and right (b, a, aNext) corners at ri are convex (< 180 deg)
                    const double s1 = cross2(aPrev, a, b) / (std::max(cTol, dist2(aPrev, a)) * len);
                    const double s2 = cross2(b, a, aNext) / (len * std::max(cTol, dist2(a, aNext)));
                    if (s1 < 0.342 || s2 < 0.342) // >= 20 deg
                        continue;
                    const Pt2& bPrev = pts[std::size_t((rj + m - 1) % m)];
                    const Pt2& bNext = pts[std::size_t((rj + 1) % m)];
                    const double sb1 = sinAngle(bPrev, b, a);
                    const double sb2 = sinAngle(a, b, bNext);
                    const double minSin = std::min({s1, s2, sb1, sb2});
                    if (minSin < 0.342)
                        continue;
                    const int lenA = (rj - ri + m) % m + 1;
                    const int lenB = (ri - rj + m) % m + 1;
                    double sc = 2.0 * minSin - 0.2 * (len / spanUV);
                    if (isRef[std::size_t(rj)]) sc += 4.0;
                    if (lenA == 4 || lenB == 4 || (lenA % 2 == 0 && lenB % 2 == 0)) sc += 3.0;
                    if (sc > best.score)
                        best = {ri, rj, -1, b, sc};
                }

                // (b) Edge extension rays along aPrev->a and aNext->a
                for (const Pt2& srcNbr : {aPrev, aNext})
                {
                    const double el = dist2(srcNbr, a);
                    if (el <= cTol)
                        continue;
                    const Pt2 rDir{(a.u - srcNbr.u) / el, (a.v - srcNbr.v) / el};
                    double bestT = 1.0e30;
                    int hitE = -1;
                    Pt2 hitQ{};
                    for (int e = 0; e < m; ++e)
                    {
                        const int eNext = (e + 1) % m;
                        if (e == ri || eNext == ri)
                            continue;
                        const Pt2& p1 = pts[std::size_t(e)];
                        const Pt2& p2 = pts[std::size_t(eNext)];
                        const Pt2 seg{p2.u - p1.u, p2.v - p1.v};
                        const double denom = rDir.u * seg.v - rDir.v * seg.u;
                        if (std::abs(denom) <= 1.0e-12)
                            continue;
                        const double t = ((p1.u - a.u) * seg.v - (p1.v - a.v) * seg.u) / denom;
                        const double s = ((p1.u - a.u) * rDir.v - (p1.v - a.v) * rDir.u) / denom;
                        if (t > cTol && s > 0.05 && s < 0.95 && t < bestT)
                        {
                            bestT = t;
                            hitE = e;
                            hitQ = {a.u + rDir.u * t, a.v + rDir.v * t};
                        }
                    }
                    if (hitE >= 0 && segmentInsidePoly(a, hitQ, pts, ri, hitE))
                    {
                        const Pt2& p1 = pts[std::size_t(hitE)];
                        const Pt2& p2 = pts[std::size_t((hitE + 1) % m)];
                        const double sOther = (&srcNbr == &aPrev)
                            ? sinAngle(hitQ, a, aNext)
                            : sinAngle(aPrev, a, hitQ);
                        const double sh1 = sinAngle(p1, hitQ, a);
                        const double minSin = std::min(sOther, sh1);
                        if (minSin >= 0.342)
                        {
                            const int nVertsA = ((hitE - ri + m) % m) + 2;
                            const int nVertsB = m - nVertsA + 4;
                            double sc = 2.0 * minSin - 0.2 * (bestT / spanUV);
                            if (nVertsA == 4 || nVertsB == 4) sc += 3.0;
                            if (sc > best.score)
                                best = {ri, -1, hitE, hitQ, sc};
                        }
                    }
                }
            }
        }
        else
        {
            // Convex polygon with m >= 5: split via best internal quad/even chord.
            for (int i = 0; i < m; ++i)
            {
                for (int step = 2; step <= m - 2; ++step)
                {
                    const int j = (i + step) % m;
                    if (j <= i)
                        continue;
                    const Pt2& a = pts[std::size_t(i)];
                    const Pt2& b = pts[std::size_t(j)];
                    const Pt2& aPrev = pts[std::size_t((i + m - 1) % m)];
                    const Pt2& aNext = pts[std::size_t((i + 1) % m)];
                    const Pt2& bPrev = pts[std::size_t((j + m - 1) % m)];
                    const Pt2& bNext = pts[std::size_t((j + 1) % m)];
                    const double minSin = std::min({sinAngle(aPrev, a, b), sinAngle(b, a, aNext),
                                                    sinAngle(bPrev, b, a), sinAngle(a, b, bNext)});
                    if (minSin < 0.342)
                        continue;
                    const int lenA = step + 1;
                    const int lenB = m - step + 1;
                    double sc = 2.0 * minSin - 0.2 * (dist2(a, b) / spanUV);
                    if (lenA == 4 || lenB == 4) sc += 3.0;
                    if (lenA % 2 == 0 && lenB % 2 == 0) sc += 1.5;
                    if (sc > best.score)
                        best = {i, j, -1, b, sc};
                }
            }
        }

        if (best.idxA < 0)
            return;
        cuts2d.push_back({pts[std::size_t(best.idxA)], best.targetPt});

        std::vector<Pt2> subA, subB;
        if (best.idxB >= 0)
        {
            for (int k = best.idxA; ; k = (k + 1) % m)
            {
                subA.push_back(pts[std::size_t(k)]);
                if (k == best.idxB) break;
            }
            for (int k = best.idxB; ; k = (k + 1) % m)
            {
                subB.push_back(pts[std::size_t(k)]);
                if (k == best.idxA) break;
            }
        }
        else if (best.hitEdge >= 0)
        {
            for (int k = best.idxA; ; k = (k + 1) % m)
            {
                subA.push_back(pts[std::size_t(k)]);
                if (k == best.hitEdge) break;
            }
            subA.push_back(best.targetPt);
            subB.push_back(best.targetPt);
            for (int k = (best.hitEdge + 1) % m; ; k = (k + 1) % m)
            {
                subB.push_back(pts[std::size_t(k)]);
                if (k == best.idxA) break;
            }
        }
        decomposePoly2D(subA, depth + 1);
        decomposePoly2D(subB, depth + 1);
    };

    decomposePoly2D(poly, 0);
    if (cuts2d.empty())
        return false;

    auto onOuterPoly = [&](const Pt2& q) {
        for (int i = 0; i < N; ++i)
            if (pointOnSeg(q, poly[std::size_t(i)], poly[std::size_t((i + 1) % N)]))
                return true;
        return false;
    };
    const double edgeExt = std::max(tol * 50.0, 0.01 * spanUV);
    TopTools_ListOfShape tools;
    for (const Cut2D& c : cuts2d)
    {
        const double cl = dist2(c.a, c.b);
        if (cl <= cTol)
            continue;
        const double dx = (c.b.u - c.a.u) / cl;
        const double dy = (c.b.v - c.a.v) / cl;
        Pt2 qa = c.a;
        Pt2 qb = c.b;
        if (onOuterPoly(qa)) { qa.u -= dx * edgeExt; qa.v -= dy * edgeExt; }
        if (onOuterPoly(qb)) { qb.u += dx * edgeExt; qb.v += dy * edgeExt; }
        const TopoDS_Face sh = makeQuadSheet(pt3d(qa, zBot), pt3d(qb, zBot),
                                             pt3d(qb, zTop), pt3d(qa, zTop));
        if (!sh.IsNull())
            tools.Append(sh);
    }
    if (tools.IsEmpty())
        return false;

    SplitOutput out;
    if (!runSplitterOnSolid(solid, tools, tol, trackedPerDim, out))
        return false;
    if (out.solids.size() < 2 || out.solids.size() > 32)
        return false;

    double hexVol = 0.0;
    for (const TopoDS_Shape& ch : out.solids)
    {
        const double cv = solidVolume(ch);
        if (cv < origVol * 1.0e-5 || !isSweepOrHexQuick(ch, tol, stop))
            return false;
        if (SmeshSweepAnalysis::analyzeMappedHex(ch, tol, stop).valid)
            hexVol += cv;
    }
    if (hexVol / std::max(origVol, 1.0e-30) < 0.90)
        return false;
    accepted = std::move(out);
    return true;
}
} // namespace detail

inline Result decompose(const TopoDS_Shape& inputShape,
                        const QSet<int>& skipSolids,
                        double tol = 1.0e-6,
                        const std::function<bool()>& stop = {},
                        const Logger& log = {},
                        int strategies = SmeshMeshOptions::All)
{
    Result result;
    result.shape = inputShape;
    if (!strategies || inputShape.IsNull() || (stop && stop()))
        return result;

    TopTools_IndexedMapOfShape origSolids;
    TopExp::MapShapes(inputShape, TopAbs_SOLID, origSolids);
    const int nOrig = origSolids.Extent();
    if (nOrig <= 0)
        return result;

    TopTools_IndexedMapOfShape origMaps[4];
    for (int dim = 1; dim <= 3; ++dim)
        TopExp::MapShapes(inputShape,
                          dim == 1 ? TopAbs_EDGE : (dim == 2 ? TopAbs_FACE : TopAbs_SOLID),
                          origMaps[dim]);

    // Initialize owner tracking and per-original-subshape image vectors.
    std::vector<TopoDS_Shape> tracked[4];
    for (int dim = 1; dim <= 3; ++dim)
    {
        tracked[dim].resize(std::size_t(origMaps[dim].Extent() + 1));
        for (int i = 1; i <= origMaps[dim].Extent(); ++i)
            tracked[dim][std::size_t(i)] = origMaps[dim](i);
    }

    // Track per-original-solid subshape ownership so splitter history only updates affected shapes.
    QVector<QVector<std::vector<TopoDS_Shape>>> solidTracked[4];
    for (int dim = 1; dim <= 3; ++dim)
    {
        solidTracked[dim].resize(nOrig + 1);
        for (int sid = 1; sid <= nOrig; ++sid)
        {
            TopTools_IndexedMapOfShape local;
            TopExp::MapShapes(origSolids(sid),
                              dim == 1 ? TopAbs_EDGE : (dim == 2 ? TopAbs_FACE : TopAbs_SOLID),
                              local);
            solidTracked[dim][sid].resize(std::size_t(local.Extent()));
            for (int k = 1; k <= local.Extent(); ++k)
                solidTracked[dim][sid][std::size_t(k - 1)] = {local(k)};
        }
    }

    TopTools_IndexedDataMapOfShapeListOfShape origFaceOwners;
    TopExp::MapShapesAndAncestors(inputShape, TopAbs_FACE, TopAbs_SOLID, origFaceOwners);
    QVector<bool> sharesFaceExternally(nOrig + 1, false);
    for (int f = 1; f <= origMaps[2].Extent(); ++f)
    {
        const auto& adj = origFaceOwners.FindFromKey(origMaps[2](f));
        if (adj.Extent() > 1)
        {
            for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next())
            {
                const int sid = origSolids.FindIndex(it.Value());
                if (sid > 0)
                    sharesFaceExternally[sid] = true;
            }
        }
    }

    struct Piece
    {
        TopoDS_Shape solid;
        int owner = 0;
        QString tag;
    };
    std::vector<Piece> pieces;
    pieces.reserve(std::size_t(nOrig));

    auto applySplitHistory = [&](int sid,
                                 const TopTools_IndexedMapOfShape& stageMap1,
                                 const TopTools_IndexedMapOfShape& stageMap2,
                                 const TopTools_IndexedMapOfShape& stageMap3,
                                 const detail::SplitOutput& split) {
        const TopTools_IndexedMapOfShape* stageMaps[4] = {nullptr, &stageMap1, &stageMap2, &stageMap3};
        for (int dim = 1; dim <= 3; ++dim)
        {
            for (auto& bucket : solidTracked[dim][sid])
            {
                std::vector<TopoDS_Shape> nextBucket;
                for (const TopoDS_Shape& s : bucket)
                {
                    const int idx = stageMaps[dim]->FindIndex(s);
                    if (idx > 0 && std::size_t(idx - 1) < split.modifiedPerDim[dim].size())
                    {
                        for (const TopoDS_Shape& img : split.modifiedPerDim[dim][std::size_t(idx - 1)])
                            nextBucket.push_back(img);
                    }
                    else
                    {
                        nextBucket.push_back(s);
                    }
                }
                bucket = std::move(nextBucket);
            }
        }
    };

    // Pass A & B: Stepped multi-layer and 360-deg off-axis revolved ring per original solid.
    QSet<int> modifiedOwners;
    int cleanupCount = 0;
    int steppedCount = 0;
    int revolvedCount = 0;
    int curvedCount = 0;
    int multiHoleCount = 0;
    int crossSecCount = 0;
    int ogridCount = 0;
    for (int sid = 1; sid <= nOrig; ++sid)
    {
        const TopoDS_Shape origSolid = origSolids(sid);
        if (stop && stop())
        {
            pieces.push_back({origSolid, sid, {}});
            continue;
        }
        if (skipSolids.contains(sid))
        {
            pieces.push_back({origSolid, sid, {}});
            continue;
        }

        TopTools_IndexedMapOfShape sMap1, sMap2, sMap3;
        TopExp::MapShapes(origSolid, TopAbs_EDGE, sMap1);
        TopExp::MapShapes(origSolid, TopAbs_FACE, sMap2);
        if (sMap2.Extent() >= 100)
        {
            int freeformFaces = 0;
            for (int f = 1; f <= sMap2.Extent(); ++f)
            {
                const BRepAdaptor_Surface surf(TopoDS::Face(sMap2(f)), false);
                switch (surf.GetType())
                {
                case GeomAbs_Sphere:
                case GeomAbs_Torus:
                case GeomAbs_BezierSurface:
                case GeomAbs_BSplineSurface:
                case GeomAbs_SurfaceOfRevolution:
                case GeomAbs_SurfaceOfExtrusion:
                case GeomAbs_OffsetSurface:
                case GeomAbs_OtherSurface:
                    ++freeformFaces;
                    break;
                default:
                    break;
                }
                if (freeformFaces >= 4)
                    break;
            }
            if (freeformFaces >= 4)
            {
                pieces.push_back({origSolid, sid, {}});
                continue;
            }
        }
        TopExp::MapShapes(origSolid, TopAbs_SOLID, sMap3);
        std::vector<TopoDS_Shape> stageVecs[4];
        const TopTools_IndexedMapOfShape* sMaps[4] = {nullptr, &sMap1, &sMap2, &sMap3};
        const std::vector<TopoDS_Shape>* ptrs[4] = {nullptr, &stageVecs[1], &stageVecs[2], &stageVecs[3]};
        for (int dim = 1; dim <= 3; ++dim)
        {
            stageVecs[dim].resize(std::size_t(sMaps[dim]->Extent()));
            for (int k = 1; k <= sMaps[dim]->Extent(); ++k)
                stageVecs[dim][std::size_t(k - 1)] = (*sMaps[dim])(k);
        }

        // Pass 0a: Heal split STEP faces/edges before structural splitters when unification
        // yields a pure 6-face MappedHex block (preserves multi-segment MappedHex ducts for Pass B2).
        if (!sharesFaceExternally[sid])
        {
            detail::SplitOutput split0;
            if (detail::tryUnifySameDomainCleanup(origSolid, tol, true, stop, ptrs, split0))
            {
                result.modified = true;
                applySplitHistory(sid, sMap1, sMap2, sMap3, split0);
                for (const TopoDS_Shape& child : split0.solids)
                    pieces.push_back({child, sid, QStringLiteral("自动拓扑清理")});
                modifiedOwners.insert(sid);
                ++cleanupCount;
                continue;
            }
        }

        detail::SplitOutput splitA;
        if ((strategies & SmeshMeshOptions::Stepped) && detail::trySteppedDecompose(origSolid, tol, stop, ptrs, splitA))
        {
            result.modified = true;
            applySplitHistory(sid, sMap1, sMap2, sMap3, splitA);
            for (const TopoDS_Shape& child : splitA.solids)
                pieces.push_back({child, sid, QStringLiteral("自动台阶分块")});
            modifiedOwners.insert(sid);
            ++steppedCount;
            continue;
        }

        detail::SplitOutput splitB;
        if ((strategies & SmeshMeshOptions::Revolved) && detail::tryRevolved360Decompose(origSolid, tol, stop, ptrs, splitB))
        {
            result.modified = true;
            applySplitHistory(sid, sMap1, sMap2, sMap3, splitB);
            for (const TopoDS_Shape& child : splitB.solids)
                pieces.push_back({child, sid, QStringLiteral("自动旋转分块")});
            modifiedOwners.insert(sid);
            ++revolvedCount;
            continue;
        }

        detail::SplitOutput splitB2;
        if ((strategies & SmeshMeshOptions::CurvedPath) && detail::tryCurvedPathDecompose(origSolid, tol, stop, ptrs, splitB2))
        {
            result.modified = true;
            applySplitHistory(sid, sMap1, sMap2, sMap3, splitB2);
            for (const TopoDS_Shape& child : splitB2.solids)
                pieces.push_back({child, sid, QStringLiteral("自动路径分块")});
            modifiedOwners.insert(sid);
            ++curvedCount;
            continue;
        }

        // Pass 0b: Fallback virtual-topology unification when structural splitters didn't split the body
        // (heals split-face cylindrical/prismatic bodies into clean Sweep / O-Grid candidates).
        if (!sharesFaceExternally[sid])
        {
            detail::SplitOutput split0b;
            if (detail::tryUnifySameDomainCleanup(origSolid, tol, false, stop, ptrs, split0b))
            {
                result.modified = true;
                applySplitHistory(sid, sMap1, sMap2, sMap3, split0b);
                for (const TopoDS_Shape& child : split0b.solids)
                    pieces.push_back({child, sid, QStringLiteral("自动拓扑清理")});
                modifiedOwners.insert(sid);
                ++cleanupCount;
                continue;
            }
        }

        pieces.push_back({origSolid, sid, {}});
    }

    // Pass B3: Multi-hole rectangular plates & FieldCraft 2D cross-section decomposition.
    {
        std::vector<Piece> sectionPieces;
        sectionPieces.reserve(pieces.size() * 2);
        for (const Piece& p : pieces)
        {
            if (!(strategies & (SmeshMeshOptions::MultiHole | SmeshMeshOptions::CrossSection)) ||
                skipSolids.contains(p.owner) || sharesFaceExternally[p.owner] || (stop && stop()))
            {
                sectionPieces.push_back(p);
                continue;
            }
            TopTools_IndexedMapOfShape pMap1, pMap2, pMap3;
            TopExp::MapShapes(p.solid, TopAbs_EDGE, pMap1);
            TopExp::MapShapes(p.solid, TopAbs_FACE, pMap2);
            TopExp::MapShapes(p.solid, TopAbs_SOLID, pMap3);
            std::vector<TopoDS_Shape> stageVecs[4];
            const TopTools_IndexedMapOfShape* pMaps[4] = {nullptr, &pMap1, &pMap2, &pMap3};
            const std::vector<TopoDS_Shape>* ptrs[4] = {nullptr, &stageVecs[1], &stageVecs[2], &stageVecs[3]};
            for (int dim = 1; dim <= 3; ++dim)
            {
                stageVecs[dim].resize(std::size_t(pMaps[dim]->Extent()));
                for (int k = 1; k <= pMaps[dim]->Extent(); ++k)
                    stageVecs[dim][std::size_t(k - 1)] = (*pMaps[dim])(k);
            }

            detail::SplitOutput splitHole;
            if ((strategies & SmeshMeshOptions::MultiHole) && detail::tryMultiHolePlateDecompose(p.solid, tol, stop, ptrs, splitHole))
            {
                result.modified = true;
                applySplitHistory(p.owner, pMap1, pMap2, pMap3, splitHole);
                const QString tag = p.tag.isEmpty()
                    ? QStringLiteral("自动多孔分块")
                    : (p.tag + QStringLiteral(" + 自动多孔分块"));
                for (const TopoDS_Shape& child : splitHole.solids)
                    sectionPieces.push_back({child, p.owner, tag});
                modifiedOwners.insert(p.owner);
                ++multiHoleCount;
                continue;
            }

            detail::SplitOutput splitSec;
            if ((strategies & SmeshMeshOptions::CrossSection) && detail::tryCrossSectionDecompose(p.solid, tol, stop, ptrs, splitSec))
            {
                result.modified = true;
                applySplitHistory(p.owner, pMap1, pMap2, pMap3, splitSec);
                const QString tag = p.tag.isEmpty()
                    ? QStringLiteral("自动截面分块")
                    : (p.tag + QStringLiteral(" + 自动截面分块"));
                for (const TopoDS_Shape& child : splitSec.solids)
                    sectionPieces.push_back({child, p.owner, tag});
                modifiedOwners.insert(p.owner);
                ++crossSecCount;
                continue;
            }

            sectionPieces.push_back(p);
        }
        pieces = std::move(sectionPieces);
    }

    // Build shared-face / sibling-O-Grid compatibility check across current pieces before Pass C.
    TopoDS_Compound midCompound;
    BRep_Builder midBuilder;
    midBuilder.MakeCompound(midCompound);
    for (const Piece& p : pieces)
        midBuilder.Add(midCompound, p.solid);

    TopTools_IndexedDataMapOfShapeListOfShape pieceFaceOwners;
    TopExp::MapShapesAndAncestors(midCompound, TopAbs_FACE, TopAbs_SOLID, pieceFaceOwners);

    // Precompute O-Grid capability for each piece.
    std::vector<detail::OGridCapSignature> c1Sigs(pieces.size());
    std::vector<detail::OGridCapSignature> c2Sigs(pieces.size());
    std::vector<detail::HolePlateSignature> c3Sigs(pieces.size());
    std::vector<bool> pieceOGridSafe(pieces.size(), false);

    for (std::size_t pi = 0; pi < pieces.size(); ++pi)
    {
        if (!(strategies & SmeshMeshOptions::OGrid) || skipSolids.contains(pieces[pi].owner))
            continue;
        c1Sigs[pi] = detail::inspectCircularC1(pieces[pi].solid, tol);
        c2Sigs[pi] = detail::inspectAnnularC2(pieces[pi].solid, tol);
        c3Sigs[pi] = detail::inspectHolePlateC3(pieces[pi].solid, tol);
    }

    for (std::size_t pi = 0; pi < pieces.size(); ++pi)
    {
        if (!(strategies & SmeshMeshOptions::OGrid) || skipSolids.contains(pieces[pi].owner))
            continue;
        if (!c1Sigs[pi].valid && !c2Sigs[pi].valid && !c3Sigs[pi].valid)
            continue;

        // Allow Pass C on coaxial C1/C2 siblings or same-axis C3 hole-plate siblings separated
        // by a clean 4-line planar interface (exact midpoint radial spoke alignment).
        bool unsafeContact = false;
        TopTools_IndexedMapOfShape pFaces;
        TopExp::MapShapes(pieces[pi].solid, TopAbs_FACE, pFaces);
        for (int f = 1; f <= pFaces.Extent() && !unsafeContact; ++f)
        {
            const TopoDS_Shape& face = pFaces(f);
            if (!pieceFaceOwners.Contains(face))
                continue;
            const auto& adj = pieceFaceOwners.FindFromKey(face);
            if (adj.Extent() <= 1)
                continue;
            for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next())
            {
                if (it.Value().IsSame(pieces[pi].solid))
                    continue;
                int otherIdx = -1;
                for (std::size_t pj = 0; pj < pieces.size(); ++pj)
                    if (pieces[pj].solid.IsSame(it.Value())) { otherIdx = int(pj); break; }
                if (otherIdx < 0)
                    continue;
                if (pieces[otherIdx].owner != pieces[pi].owner)
                {
                    unsafeContact = true;
                    break;
                }
                if (c3Sigs[pi].valid && c3Sigs[std::size_t(otherIdx)].valid &&
                    std::abs(c3Sigs[pi].holeAxis.Direction().Dot(c3Sigs[std::size_t(otherIdx)].holeAxis.Direction())) > 0.995)
                {
                    gp_Pln sharedPln;
                    TopTools_IndexedMapOfShape sfWires, sfEdges;
                    TopExp::MapShapes(face, TopAbs_WIRE, sfWires);
                    TopExp::MapShapes(face, TopAbs_EDGE, sfEdges);
                    if (detail::isPlaneFace(TopoDS::Face(face), sharedPln) &&
                        sfWires.Extent() == 1 && sfEdges.Extent() == 4)
                        continue;
                }
                const auto& sigA = c1Sigs[pi].valid ? c1Sigs[pi] : c2Sigs[pi];
                const auto& sigB = c1Sigs[std::size_t(otherIdx)].valid
                    ? c1Sigs[std::size_t(otherIdx)]
                    : c2Sigs[std::size_t(otherIdx)];
                if (!sigA.valid || !sigB.valid)
                {
                    unsafeContact = true;
                    break;
                }
                const gp_Lin axLine(sigA.axis);
                if (std::abs(sigA.axis.Direction().Dot(sigB.axis.Direction())) < 0.995 ||
                    axLine.Distance(sigB.axis.Location()) > std::max(tol * 40.0, 1.0e-4))
                {
                    unsafeContact = true;
                    break;
                }
            }
        }
        // Also guard if original solid shared an external face with another assembly solid and Pass C wasn't isolated.
        if (!unsafeContact && sharesFaceExternally[pieces[pi].owner] && pieces[pi].tag.isEmpty())
            unsafeContact = true;

        pieceOGridSafe[pi] = !unsafeContact;
    }

    // Pass C: Run O-Grid on eligible safe pieces (keeping canonical seam direction per owner).
    std::vector<Piece> finalPieces;
    finalPieces.reserve(pieces.size() * 4);
    for (std::size_t pi = 0; pi < pieces.size(); ++pi)
    {
        const Piece& p = pieces[pi];
        if (!pieceOGridSafe[pi] || (stop && stop()))
        {
            finalPieces.push_back(p);
            continue;
        }

        TopTools_IndexedMapOfShape pMap1, pMap2, pMap3;
        TopExp::MapShapes(p.solid, TopAbs_EDGE, pMap1);
        TopExp::MapShapes(p.solid, TopAbs_FACE, pMap2);
        TopExp::MapShapes(p.solid, TopAbs_SOLID, pMap3);
        std::vector<TopoDS_Shape> stageVecs[4];
        const TopTools_IndexedMapOfShape* pMaps[4] = {nullptr, &pMap1, &pMap2, &pMap3};
        const std::vector<TopoDS_Shape>* ptrs[4] = {nullptr, &stageVecs[1], &stageVecs[2], &stageVecs[3]};
        for (int dim = 1; dim <= 3; ++dim)
        {
            stageVecs[dim].resize(std::size_t(pMaps[dim]->Extent()));
            for (int k = 1; k <= pMaps[dim]->Extent(); ++k)
                stageVecs[dim][std::size_t(k - 1)] = (*pMaps[dim])(k);
        }

        detail::SplitOutput splitC;
        if (detail::tryOGridDecompose(p.solid, tol, stop, ptrs, nullptr, splitC))
        {
            result.modified = true;
            applySplitHistory(p.owner, pMap1, pMap2, pMap3, splitC);
            const QString tag = p.tag.isEmpty()
                ? QStringLiteral("自动 O-Grid")
                : (p.tag + QStringLiteral(" + 自动 O-Grid"));
            for (const TopoDS_Shape& child : splitC.solids)
                finalPieces.push_back({child, p.owner, tag});
            modifiedOwners.insert(p.owner);
            ++ogridCount;
            continue;
        }

        finalPieces.push_back(p);
    }

    if (!result.modified)
        return result;

    if (log && !modifiedOwners.isEmpty())
    {
        int decomposedPieces = 0;
        for (const Piece& fp : finalPieces)
        {
            if (modifiedOwners.contains(fp.owner))
                ++decomposedPieces;
        }
        QStringList strategyParts;
        if (steppedCount > 0) strategyParts << QStringLiteral("台阶 %1 处").arg(steppedCount);
        if (revolvedCount > 0) strategyParts << QStringLiteral("旋转 %1 处").arg(revolvedCount);
        if (curvedCount > 0) strategyParts << QStringLiteral("路径 %1 处").arg(curvedCount);
        if (multiHoleCount > 0) strategyParts << QStringLiteral("多孔 %1 处").arg(multiHoleCount);
        if (crossSecCount > 0) strategyParts << QStringLiteral("截面 %1 处").arg(crossSecCount);
        if (ogridCount > 0) strategyParts << QStringLiteral("O-Grid %1 处").arg(ogridCount);
        if (cleanupCount > 0) strategyParts << QStringLiteral("拓扑清理 %1 处").arg(cleanupCount);
        const QString detail = strategyParts.isEmpty()
            ? QString()
            : QStringLiteral("（%1）").arg(strategyParts.join(QStringLiteral("，")));
        log(QStringLiteral("自动辅助分块完成：已将 %1 个实体拆分为 %2 个规则/六面体子域%3。")
                .arg(modifiedOwners.size())
                .arg(decomposedPieces)
                .arg(detail));
    }

    // If decomposition created > 1 piece total, run BOPAlgo_Builder (GeneralFuse) across
    // pieces derived from modified original solids so all cut sibling interfaces share exact topology.
    TopoDS_Shape outputShape;
    if (finalPieces.size() == 1)
    {
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, finalPieces[0].solid);
        outputShape = comp;
    }
    else
    {
        TopTools_ListOfShape fuseArgs;
        for (const Piece& p : finalPieces)
            fuseArgs.Append(p.solid);
        BOPAlgo_Builder fuse;
        fuse.SetArguments(fuseArgs);
        fuse.SetRunParallel(Standard_False);
        fuse.SetNonDestructive(Standard_True);
        fuse.SetFuzzyValue(std::max(tol, double(Precision::Confusion())));
        fuse.Perform();
        if (fuse.HasErrors())
        {
            result = Result{};
            result.shape = inputShape;
            return result;
        }
        TopTools_IndexedMapOfShape fusedSolids;
        TopExp::MapShapes(fuse.Shape(), TopAbs_SOLID, fusedSolids);
        if (fusedSolids.Extent() != int(finalPieces.size()))
        {
            // Fallback safe abort: unexpected overlap/merge if piece count shifted
            result = Result{};
            result.shape = inputShape;
            return result;
        }
        for (std::size_t pi = 0; pi < finalPieces.size(); ++pi)
        {
            const TopTools_ListOfShape& imgs = fuse.Modified(finalPieces[pi].solid);
            if (imgs.Extent() == 1)
                finalPieces[pi].solid = imgs.First();
        }
        for (int sid = 1; sid <= nOrig; ++sid)
        {
            for (int dim = 1; dim <= 3; ++dim)
            {
                for (auto& bucket : solidTracked[dim][sid])
                {
                    std::vector<TopoDS_Shape> nextBucket;
                    for (const TopoDS_Shape& s : bucket)
                    {
                        const TopTools_ListOfShape& modList = fuse.Modified(s);
                        if (!modList.IsEmpty())
                        {
                            for (TopTools_ListIteratorOfListOfShape it(modList); it.More(); it.Next())
                                nextBucket.push_back(it.Value());
                        }
                        else if (!fuse.IsDeleted(s))
                        {
                            nextBucket.push_back(s);
                        }
                    }
                    bucket = std::move(nextBucket);
                }
            }
        }
        outputShape = fuse.Shape();
    }

    TopTools_IndexedMapOfShape finalMaps[4];
    for (int dim = 1; dim <= 3; ++dim)
        TopExp::MapShapes(outputShape,
                          dim == 1 ? TopAbs_EDGE : (dim == 2 ? TopAbs_FACE : TopAbs_SOLID),
                          finalMaps[dim]);

    const int nOut = finalMaps[3].Extent();
    if (nOut <= 0)
    {
        result = Result{};
        result.shape = inputShape;
        return result;
    }

    result.shape = outputShape;
    result.solidOwners.fill(0, nOut);
    for (const Piece& p : finalPieces)
    {
        const int idx = finalMaps[3].FindIndex(p.solid);
        if (idx <= 0)
        {
            result = Result{};
            result.shape = inputShape;
            return result;
        }
        result.solidOwners[idx - 1] = p.owner;
        if (!p.tag.isEmpty())
            result.solidTags.insert(idx, p.tag);
    }
    if (result.solidOwners.contains(0))
    {
        result = Result{};
        result.shape = inputShape;
        return result;
    }

    // Build controlImages[dim][origId] -> final 1-based shape indices in result.shape
    for (int dim = 1; dim <= 3; ++dim)
    {
        for (int sid = 1; sid <= nOrig; ++sid)
        {
            TopTools_IndexedMapOfShape localOrig;
            TopExp::MapShapes(origSolids(sid),
                              dim == 1 ? TopAbs_EDGE : (dim == 2 ? TopAbs_FACE : TopAbs_SOLID),
                              localOrig);
            for (int k = 1; k <= localOrig.Extent(); ++k)
            {
                const int origGlobalId = origMaps[dim].FindIndex(localOrig(k));
                if (origGlobalId <= 0 || std::size_t(k - 1) >= solidTracked[dim][sid].size())
                    continue;
                auto& outVec = result.controlImages[dim][origGlobalId];
                for (const TopoDS_Shape& s : solidTracked[dim][sid][std::size_t(k - 1)])
                {
                    const int finalId = finalMaps[dim].FindIndex(s);
                    if (finalId > 0 && !outVec.contains(finalId))
                        outVec.push_back(finalId);
                }
            }
        }
    }

    return result;
}
} // namespace SmeshAutoDecomposer

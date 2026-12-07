#pragma once

#include "MeshAutoSizingFormula.h"
#include <NativeCadSnapshot.h>
#include <SmeshWorkflowData.h>

#include <Bnd_Box.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom2d_Curve.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopAbs_State.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Torus.hxx>

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

enum class MeshDomainClass
{
    MappedHex = 0,
    SimpleSweep = 1,
    PerforatedPlate = 2,
    ComplexCurved = 3
};

struct MeshDomainSolidStats
{
    int solidUiId = 0;
    MeshDomainClass domainClass = MeshDomainClass::ComplexCurved;
    double extent = 0.0;
    double minDim = 0.0;
    double volume = 0.0;
    double surfaceArea = 0.0;
    double characteristicThickness = 0.0;
    double oppositeWallThickness = 0.0;
    double minCylRadius = 0.0;
    double minClosedCircleRadius = 0.0;
    double minHoleRadius = 0.0;
    double featureEdgeLength = 0.0;
    int faceCount = 0;
    int edgeCount = 0;
    int cylindricalFaceCount = 0;
    int planarFaceCount = 0;
    int freeformFaceCount = 0;
    int filletFaceCount = 0;
    int holeCylCount = 0;
    int innerHoleCount = 0;
    int scaleBucket = 0;
    bool hasThinWall = false;
};

struct MeshDomainGroup
{
    QString name;
    MeshDomainClass domainClass = MeshDomainClass::ComplexCurved;
    QVector<int> solidUiIds;
    double minExtent = 0.0;
    double maxExtent = 0.0;
    double medianExtent = 0.0;
    double recommendedMaxSize = 0.0;
    double recommendedMinSize = 0.0;
    int recommendedMinMode = 0; // 0 = 自动, 1 = 指定尺寸
    int recommendedFineness = 2;
    int recommendedSurfaceCurvature = 1; // 0 = 关闭, 1 = 启用
    int recommendedOptimize = -1; // -1 = 跟随整体, 0 = 关闭, 1 = 启用
    int recommendedAlgorithmMode = SmeshMeshOptions::Inherit;
    qint64 estimatedCells = 0;
    QString summary;
};

struct MeshDomainClassificationResult
{
    QVector<MeshDomainGroup> groups;
    QVector<MeshDomainSolidStats> solids;
    qint64 totalEstimatedCells = 0;
};

class MeshDomainClassifier
{
public:
    static QString domainClassName(MeshDomainClass dc)
    {
        switch (dc)
        {
        case MeshDomainClass::MappedHex:
            return QStringLiteral("规则六面体");
        case MeshDomainClass::SimpleSweep:
            return QStringLiteral("简单扫掠");
        case MeshDomainClass::PerforatedPlate:
            return QStringLiteral("多孔板件");
        case MeshDomainClass::ComplexCurved:
            return QStringLiteral("复杂曲面");
        }
        return QStringLiteral("未分类");
    }

    static MeshDomainSolidStats analyzeSolid(const TopoDS_Shape& shape, int solidUiId)
    {
        MeshDomainSolidStats stats;
        stats.solidUiId = solidUiId;
        if (shape.IsNull())
            return stats;

        Bnd_Box box;
        BRepBndLib::Add(shape, box);
        if (!box.IsVoid())
        {
            Standard_Real xmin = 0.0, ymin = 0.0, zmin = 0.0;
            Standard_Real xmax = 0.0, ymax = 0.0, zmax = 0.0;
            box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
            const double dx = std::max(0.0, double(xmax - xmin));
            const double dy = std::max(0.0, double(ymax - ymin));
            const double dz = std::max(0.0, double(zmax - zmin));
            stats.extent = std::max({dx, dy, dz});
            double minPos = stats.extent;
            for (double d : {dx, dy, dz})
            {
                if (d > stats.extent * 1.0e-7)
                    minPos = std::min(minPos, d);
            }
            stats.minDim = minPos;
        }

        GProp_GProps props;
        BRepGProp::VolumeProperties(shape, props);
        stats.volume = std::abs(props.Mass());

        GProp_GProps sprops;
        BRepGProp::SurfaceProperties(shape, sprops);
        stats.surfaceArea = std::abs(sprops.Mass());
        stats.characteristicThickness =
            (stats.surfaceArea > 1.0e-12 && stats.volume > 0.0)
                ? (2.0 * stats.volume / stats.surfaceArea) : 0.0;
        stats.hasThinWall =
            (stats.characteristicThickness > 0.0 && stats.extent > 0.0 &&
             stats.extent / stats.characteristicThickness >= 8.0);

        TopTools_IndexedMapOfShape faces, edges;
        TopExp::MapShapes(shape, TopAbs_FACE, faces);
        TopExp::MapShapes(shape, TopAbs_EDGE, edges);
        stats.faceCount = faces.Extent();
        stats.edgeCount = edges.Extent();

        TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
        TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, edgeFaces);

        const int nf = faces.Extent();
        std::vector<gp_Dir> faceNormals(std::size_t(nf + 1), gp_Dir(0.0, 0.0, 1.0));
        std::vector<bool> faceNormalValid(std::size_t(nf + 1), false);
        std::vector<gp_Pnt> faceCenters(std::size_t(nf + 1));
        std::vector<GeomAbs_SurfaceType> faceTypes(std::size_t(nf + 1), GeomAbs_OtherSurface);
        std::vector<double> faceRadii(std::size_t(nf + 1), 0.0);
        std::vector<Bnd_Box> faceBoxes(std::size_t(nf <= 64 ? nf + 1 : 0));

        for (int f = 1; f <= nf; ++f)
        {
            const TopoDS_Face face = TopoDS::Face(faces(f));
            const BRepAdaptor_Surface surf(face, true);
            const GeomAbs_SurfaceType st = surf.GetType();
            faceTypes[std::size_t(f)] = st;
            try
            {
                const double u0 = surf.FirstUParameter(), u1 = surf.LastUParameter();
                const double v0 = surf.FirstVParameter(), v1 = surf.LastVParameter();
                if (std::isfinite(u0) && std::isfinite(u1) && std::isfinite(v0) && std::isfinite(v1))
                {
                    const double um = 0.5 * (u0 + u1), vm = 0.5 * (v0 + v1);
                    BRepLProp_SLProps props(surf, um, vm, 1, 1.0e-7);
                    if (props.IsNormalDefined())
                    {
                        gp_Dir n = props.Normal();
                        if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
                        faceNormals[std::size_t(f)] = n;
                        faceNormalValid[std::size_t(f)] = true;
                        faceCenters[std::size_t(f)] = props.Value();
                    }
                }
            }
            catch (...) {}

            if (nf <= 64)
                BRepBndLib::Add(face, faceBoxes[std::size_t(f)], false);

            switch (st)
            {
            case GeomAbs_Plane:
                ++stats.planarFaceCount;
                break;
            case GeomAbs_Cylinder:
                ++stats.cylindricalFaceCount;
                {
                    const double r = surf.Cylinder().Radius();
                    if (std::isfinite(r) && r > stats.extent * 1.0e-6)
                    {
                        faceRadii[std::size_t(f)] = r;
                        stats.minCylRadius = (stats.minCylRadius <= 0.0)
                            ? r : std::min(stats.minCylRadius, r);
                    }
                }
                break;
            case GeomAbs_Torus:
                ++stats.freeformFaceCount;
                try
                {
                    const double rMin = surf.Torus().MinorRadius();
                    if (std::isfinite(rMin) && rMin > stats.extent * 1.0e-6)
                        faceRadii[std::size_t(f)] = rMin;
                }
                catch (...) {}
                break;
            case GeomAbs_Cone:
            case GeomAbs_Sphere:
            case GeomAbs_BezierSurface:
            case GeomAbs_BSplineSurface:
            case GeomAbs_SurfaceOfRevolution:
            case GeomAbs_SurfaceOfExtrusion:
            case GeomAbs_OffsetSurface:
            case GeomAbs_OtherSurface:
                ++stats.freeformFaceCount;
                break;
            }
        }

        // Count only inner wires whose adjacent wall enters the solid (-nLocal) rather than
        // protruding outward as a convex boss (+nLocal).
        for (int f = 1; f <= nf; ++f)
        {
            const TopoDS_Face face = TopoDS::Face(faces(f));
            const TopoDS_Wire outerWire = BRepTools::OuterWire(face);
            const BRepAdaptor_Surface surfLocal(face, true);
            for (TopExp_Explorer wEx(face, TopAbs_WIRE); wEx.More(); wEx.Next())
            {
                const TopoDS_Wire wire = TopoDS::Wire(wEx.Current());
                if (wire.IsSame(outerWire))
                    continue;
                bool protrudesOutward = false;
                for (TopExp_Explorer eEx(wire, TopAbs_EDGE); eEx.More() && !protrudesOutward; eEx.Next())
                {
                    const TopoDS_Edge edge = TopoDS::Edge(eEx.Current());
                    if (BRep_Tool::Degenerated(edge) || !edgeFaces.Contains(edge))
                        continue;
                    gp_Pnt pEdgeMid;
                    bool hasEdgeMid = false;
                    try
                    {
                        const BRepAdaptor_Curve c(edge);
                        const double t0 = c.FirstParameter(), t1 = c.LastParameter();
                        if (std::isfinite(t0) && std::isfinite(t1))
                        {
                            pEdgeMid = c.Value(0.5 * (t0 + t1));
                            hasEdgeMid = true;
                        }
                    }
                    catch (...) {}
                    if (!hasEdgeMid)
                        continue;

                    gp_Dir nLocal = faceNormals[std::size_t(f)];
                    bool hasLocalNormal = faceNormalValid[std::size_t(f)];
                    try
                    {
                        double pf = 0.0, pl = 0.0;
                        const Handle(Geom2d_Curve) pc = BRep_Tool::CurveOnSurface(edge, face, pf, pl);
                        if (!pc.IsNull() && std::isfinite(pf) && std::isfinite(pl))
                        {
                            const gp_Pnt2d uv = pc->Value(0.5 * (pf + pl));
                            BRepLProp_SLProps lp(surfLocal, uv.X(), uv.Y(), 1, 1.0e-7);
                            if (lp.IsNormalDefined())
                            {
                                nLocal = lp.Normal();
                                if (face.Orientation() == TopAbs_REVERSED) nLocal.Reverse();
                                hasLocalNormal = true;
                            }
                        }
                    }
                    catch (...) {}
                    if (!hasLocalNormal)
                        continue;

                    const TopTools_ListOfShape& adj = edgeFaces.FindFromKey(edge);
                    for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next())
                    {
                        const int nb = faces.FindIndex(it.Value());
                        if (nb <= 0 || nb == f || !faceNormalValid[std::size_t(nb)])
                            continue;
                        const gp_Vec toAdj(pEdgeMid, faceCenters[std::size_t(nb)]);
                        if (toAdj.Dot(gp_Vec(nLocal)) > stats.extent * 1.0e-5)
                        {
                            protrudesOutward = true;
                            break;
                        }
                    }
                }
                if (!protrudesOutward)
                    ++stats.innerHoleCount;
            }
        }

        // Lightweight AAG classification: evaluate shared-edge G1 continuity for fillets,
        // inward-normal concavity for genuine holes, and solid-interior containment for thin walls.
        auto edgeBoundaryG1Aligned = [&](int fA, int fB, const TopoDS_Edge& edge, double cosLimit) -> bool {
            try
            {
                const TopoDS_Face faceA = TopoDS::Face(faces(fA));
                const TopoDS_Face faceB = TopoDS::Face(faces(fB));
                Standard_Real uA0 = 0.0, uA1 = 0.0, uB0 = 0.0, uB1 = 0.0;
                const Handle(Geom2d_Curve) pcA = BRep_Tool::CurveOnSurface(edge, faceA, uA0, uA1);
                const Handle(Geom2d_Curve) pcB = BRep_Tool::CurveOnSurface(edge, faceB, uB0, uB1);
                if (!pcA.IsNull() && !pcB.IsNull() &&
                    std::isfinite(uA0) && std::isfinite(uA1) && std::abs(uA1 - uA0) > 1.0e-12 &&
                    std::isfinite(uB0) && std::isfinite(uB1) && std::abs(uB1 - uB0) > 1.0e-12)
                {
                    const gp_Pnt2d uvA = pcA->Value(0.5 * (uA0 + uA1));
                    const gp_Pnt2d uvB = pcB->Value(0.5 * (uB0 + uB1));
                    const BRepAdaptor_Surface surfA(faceA, true);
                    const BRepAdaptor_Surface surfB(faceB, true);
                    BRepLProp_SLProps propA(surfA, uvA.X(), uvA.Y(), 1, 1.0e-7);
                    BRepLProp_SLProps propB(surfB, uvB.X(), uvB.Y(), 1, 1.0e-7);
                    if (propA.IsNormalDefined() && propB.IsNormalDefined())
                    {
                        gp_Dir nA = propA.Normal();
                        gp_Dir nB = propB.Normal();
                        if (faceA.Orientation() == TopAbs_REVERSED) nA.Reverse();
                        if (faceB.Orientation() == TopAbs_REVERSED) nB.Reverse();
                        return nA.Dot(nB) > cosLimit;
                    }
                }
            }
            catch (...) {}
            return faceNormalValid[std::size_t(fA)] && faceNormalValid[std::size_t(fB)] &&
                   faceNormals[std::size_t(fA)].Dot(faceNormals[std::size_t(fB)]) > cosLimit;
        };

        for (int f = 1; f <= nf; ++f)
        {
            const GeomAbs_SurfaceType st = faceTypes[std::size_t(f)];
            if (st != GeomAbs_Cylinder && st != GeomAbs_Torus)
                continue;
            const double r = faceRadii[std::size_t(f)];
            if (!(r > stats.extent * 1.0e-6))
                continue;

            int smoothEdgeCount = 0;
            bool isFullLoop = false;
            TopTools_IndexedMapOfShape fEdges;
            TopExp::MapShapes(faces(f), TopAbs_EDGE, fEdges);
            if (st == GeomAbs_Cylinder && faceNormalValid[std::size_t(f)])
            {
                const BRepAdaptor_Surface surf(TopoDS::Face(faces(f)), true);
                if (std::abs(surf.LastUParameter() - surf.FirstUParameter()) > 6.2)
                    isFullLoop = true;
            }
            if (faceNormalValid[std::size_t(f)])
            {
                for (int ei = 1; ei <= fEdges.Extent(); ++ei)
                {
                    const TopoDS_Edge edge = TopoDS::Edge(fEdges(ei));
                    if (BRep_Tool::Degenerated(edge)) continue;
                    const int ancIdx = edgeFaces.FindIndex(edge);
                    if (ancIdx <= 0) continue;
                    const TopTools_ListOfShape& adj = edgeFaces.FindFromIndex(ancIdx);
                    for (TopTools_ListIteratorOfListOfShape it(adj); it.More(); it.Next())
                    {
                        const int nb = faces.FindIndex(it.Value());
                        if (nb <= 0 || nb == f || !faceNormalValid[std::size_t(nb)]) continue;
                        if (edgeBoundaryG1Aligned(f, nb, edge, 0.985))
                        {
                            ++smoothEdgeCount;
                            break;
                        }
                    }
                }
            }
            if (!isFullLoop && smoothEdgeCount >= 2 && r < 0.06 * stats.extent)
            {
                ++stats.filletFaceCount;
            }
            else if (st == GeomAbs_Cylinder && faceNormalValid[std::size_t(f)])
            {
                bool isConcaveHole = false;
                try
                {
                    const BRepAdaptor_Surface csurf(TopoDS::Face(faces(f)), true);
                    const gp_Ax1 axis = csurf.Cylinder().Axis();
                    const gp_Vec axisDir(axis.Direction());
                    const gp_Vec fromAxis(axis.Location(), faceCenters[std::size_t(f)]);
                    const gp_Vec radial = fromAxis - axisDir * fromAxis.Dot(axisDir);
                    isConcaveHole = (radial.Magnitude() > 1.0e-12 &&
                                     gp_Vec(faceNormals[std::size_t(f)]).Dot(radial) < 0.0);
                }
                catch (...) {}
                if (isConcaveHole)
                {
                    ++stats.holeCylCount;
                    stats.minHoleRadius = (stats.minHoleRadius <= 0.0)
                        ? r : std::min(stats.minHoleRadius, r);
                }
            }
        }

        // True opposite-wall thickness between non-adjacent opposing planar faces:
        // require outward normals pointing away across solid material (signedDist < 0)
        // and verify the midpoint lies inside the solid (not across an empty slot/cavity).
        if (nf <= 64)
        {
            const bool canClassifySolid = (shape.ShapeType() == TopAbs_SOLID);
            const double classTol = std::max(1.0e-6, stats.extent * 1.0e-6);
            double bestThick = 0.0;
            for (int i = 1; i <= nf; ++i)
            {
                if (faceTypes[std::size_t(i)] != GeomAbs_Plane || !faceNormalValid[std::size_t(i)])
                    continue;
                TopTools_IndexedMapOfShape adjSet;
                TopTools_IndexedMapOfShape iEdges;
                TopExp::MapShapes(faces(i), TopAbs_EDGE, iEdges);
                for (int ei = 1; ei <= iEdges.Extent(); ++ei)
                {
                    const int ancIdx = edgeFaces.FindIndex(iEdges(ei));
                    if (ancIdx <= 0) continue;
                    for (TopTools_ListIteratorOfListOfShape it(edgeFaces.FindFromIndex(ancIdx)); it.More(); it.Next())
                    {
                        const int nb = faces.FindIndex(it.Value());
                        if (nb > 0) adjSet.Add(faces(nb));
                    }
                }
                double xi0 = 0, yi0 = 0, zi0 = 0, xi1 = 0, yi1 = 0, zi1 = 0;
                if (!faceBoxes[std::size_t(i)].IsVoid())
                    faceBoxes[std::size_t(i)].Get(xi0, yi0, zi0, xi1, yi1, zi1);

                for (int j = i + 1; j <= nf; ++j)
                {
                    if (faceTypes[std::size_t(j)] != GeomAbs_Plane || !faceNormalValid[std::size_t(j)])
                        continue;
                    if (adjSet.Contains(faces(j)))
                        continue;
                    if (faceNormals[std::size_t(i)].Dot(faceNormals[std::size_t(j)]) > -0.95)
                        continue;
                    const gp_Dir& n = faceNormals[std::size_t(i)];
                    const gp_Vec diff(faceCenters[std::size_t(i)], faceCenters[std::size_t(j)]);
                    const double signedDist = diff.Dot(gp_Vec(n));
                    if (!(signedDist < -stats.extent * 1.0e-5))
                        continue;
                    const double d = -signedDist;

                    std::vector<gp_Pnt> samplesOnI;
                    if (!faceBoxes[std::size_t(i)].IsVoid() && !faceBoxes[std::size_t(j)].IsVoid())
                    {
                        double xj0 = 0, yj0 = 0, zj0 = 0, xj1 = 0, yj1 = 0, zj1 = 0;
                        faceBoxes[std::size_t(j)].Get(xj0, yj0, zj0, xj1, yj1, zj1);
                        const double ax = std::abs(n.X()), ay = std::abs(n.Y()), az = std::abs(n.Z());
                        constexpr double kFracs[5][2] = {{0.5, 0.5}, {0.25, 0.25}, {0.75, 0.75}, {0.25, 0.75}, {0.75, 0.25}};
                        bool overlap2d = true;
                        if (ax >= ay && ax >= az)
                        {
                            const double yLo = std::max(yi0, yj0), yHi = std::min(yi1, yj1);
                            const double zLo = std::max(zi0, zj0), zHi = std::min(zi1, zj1);
                            overlap2d = (yHi > yLo) && (zHi > zLo);
                            if (overlap2d)
                            {
                                for (const auto& fr : kFracs)
                                {
                                    const double ym = yLo + fr[0] * (yHi - yLo);
                                    const double zm = zLo + fr[1] * (zHi - zLo);
                                    const double xm = faceCenters[std::size_t(i)].X() -
                                        ((ym - faceCenters[std::size_t(i)].Y()) * n.Y() +
                                         (zm - faceCenters[std::size_t(i)].Z()) * n.Z()) / n.X();
                                    samplesOnI.emplace_back(xm, ym, zm);
                                }
                            }
                        }
                        else if (ay >= ax && ay >= az)
                        {
                            const double xLo = std::max(xi0, xj0), xHi = std::min(xi1, xj1);
                            const double zLo = std::max(zi0, zj0), zHi = std::min(zi1, zj1);
                            overlap2d = (xHi > xLo) && (zHi > zLo);
                            if (overlap2d)
                            {
                                for (const auto& fr : kFracs)
                                {
                                    const double xm = xLo + fr[0] * (xHi - xLo);
                                    const double zm = zLo + fr[1] * (zHi - zLo);
                                    const double ym = faceCenters[std::size_t(i)].Y() -
                                        ((xm - faceCenters[std::size_t(i)].X()) * n.X() +
                                         (zm - faceCenters[std::size_t(i)].Z()) * n.Z()) / n.Y();
                                    samplesOnI.emplace_back(xm, ym, zm);
                                }
                            }
                        }
                        else
                        {
                            const double xLo = std::max(xi0, xj0), xHi = std::min(xi1, xj1);
                            const double yLo = std::max(yi0, yj0), yHi = std::min(yi1, yj1);
                            overlap2d = (xHi > xLo) && (yHi > yLo);
                            if (overlap2d)
                            {
                                for (const auto& fr : kFracs)
                                {
                                    const double xm = xLo + fr[0] * (xHi - xLo);
                                    const double ym = yLo + fr[1] * (yHi - yLo);
                                    const double zm = faceCenters[std::size_t(i)].Z() -
                                        ((xm - faceCenters[std::size_t(i)].X()) * n.X() +
                                         (ym - faceCenters[std::size_t(i)].Y()) * n.Y()) / n.Z();
                                    samplesOnI.emplace_back(xm, ym, zm);
                                }
                            }
                        }
                        if (!overlap2d)
                            continue;
                    }
                    else
                    {
                        samplesOnI.push_back(faceCenters[std::size_t(i)]);
                    }
                    if (canClassifySolid)
                    {
                        bool insideMaterial = false;
                        for (const gp_Pnt& ptOnI : samplesOnI)
                        {
                            const gp_Pnt mid = ptOnI.Translated(gp_Vec(n) * (0.5 * signedDist));
                            BRepClass3d_SolidClassifier classifier(shape, mid, classTol);
                            if (classifier.State() == TopAbs_IN)
                            {
                                insideMaterial = true;
                                break;
                            }
                        }
                        if (!insideMaterial)
                            continue;
                    }
                    if (std::isfinite(d))
                        bestThick = (bestThick <= 0.0) ? d : std::min(bestThick, d);
                }
            }
            if (bestThick > 0.0)
            {
                stats.oppositeWallThickness = bestThick;
                const double effThick = (stats.characteristicThickness > 0.0)
                    ? std::min(stats.characteristicThickness, bestThick)
                    : bestThick;
                stats.hasThinWall = (effThick > 0.0 && stats.extent > 0.0 && stats.extent / effThick >= 8.0);
            }
        }

        // Sample closed circular edges to catch genuine holes even on non-cylindrical
        // faces, while ignoring short fillet/blend arcs that should not constrain coarse minSize.
        const int circLimit = std::min(edges.Extent(), 4096);
        for (int i = 0; i < circLimit; ++i)
        {
            const int idx = (circLimit == edges.Extent())
                ? (i + 1)
                : (1 + static_cast<int>((static_cast<long long>(i) * edges.Extent()) / circLimit));
            const TopoDS_Edge edge = TopoDS::Edge(edges(idx));
            const BRepAdaptor_Curve curve(edge);
            if (curve.GetType() == GeomAbs_Circle &&
                (TopExp::FirstVertex(edge).IsSame(TopExp::LastVertex(edge)) ||
                 std::abs(curve.LastParameter() - curve.FirstParameter()) > 5.0))
            {
                const double r = curve.Circle().Radius();
                if (std::isfinite(r) && r > stats.extent * 1.0e-6)
                {
                    stats.minCylRadius = (stats.minCylRadius <= 0.0)
                        ? r : std::min(stats.minCylRadius, r);
                    stats.minClosedCircleRadius = (stats.minClosedCircleRadius <= 0.0)
                        ? r : std::min(stats.minClosedCircleRadius, r);
                }
            }
        }

        // Sample up to 256 edges to measure robust short feature length (10th percentile).
        const int edgeLimit = std::min(edges.Extent(), 256);
        if (edgeLimit > 0 && stats.extent > 0.0)
        {
            std::vector<double> edgeLengths;
            edgeLengths.reserve(static_cast<std::size_t>(edgeLimit));
            for (int i = 0; i < edgeLimit; ++i)
            {
                const int idx = 1 + static_cast<int>((static_cast<long long>(i) * edges.Extent()) / edgeLimit);
                GProp_GProps eprops;
                BRepGProp::LinearProperties(edges(idx), eprops);
                const double len = eprops.Mass();
                if (std::isfinite(len) && len > stats.extent * 1.0e-6)
                    edgeLengths.push_back(len);
            }
            if (!edgeLengths.empty())
            {
                std::sort(edgeLengths.begin(), edgeLengths.end());
                stats.featureEdgeLength = edgeLengths[(edgeLengths.size() - 1) / 10];
            }
        }

        if (stats.faceCount == 6 && stats.freeformFaceCount == 0)
            stats.domainClass = MeshDomainClass::MappedHex;
        else if (((stats.holeCylCount >= 6 || stats.innerHoleCount >= 6) ||
                  (stats.cylindricalFaceCount >= 12 && stats.holeCylCount >= 4)) &&
                 stats.planarFaceCount >= 2 && stats.freeformFaceCount <= 2)
            stats.domainClass = MeshDomainClass::PerforatedPlate;
        else if (stats.faceCount <= 48 && stats.freeformFaceCount == 0 &&
                 (stats.planarFaceCount >= 2 || stats.cylindricalFaceCount >= 1))
            stats.domainClass = MeshDomainClass::SimpleSweep;
        else
            stats.domainClass = MeshDomainClass::ComplexCurved;

        const double safeExtent = std::max(stats.extent, 1.0e-12);
        stats.scaleBucket = static_cast<int>(std::floor(std::log10(safeExtent) * 2.0));
        return stats;
    }

    static qint64 estimateSolidCells(const MeshDomainSolidStats& stats, double maxSize, bool surfaceCurvature)
    {
        const double h = std::max(maxSize, 1.0e-9);
        const double cube = h * h * h;
        const double base = (stats.volume > 0.0 && cube > 0.0) ? (stats.volume / cube) : 1.0;
        double est = 1.0;
        switch (stats.domainClass)
        {
        case MeshDomainClass::MappedHex:
            est = std::max(8.0, base * 1.2);
            break;
        case MeshDomainClass::SimpleSweep:
        case MeshDomainClass::PerforatedPlate:
            est = std::max(24.0, base * 2.5 + stats.cylindricalFaceCount * (surfaceCurvature ? 80.0 : 18.0));
            break;
        case MeshDomainClass::ComplexCurved:
            est = std::max(64.0, base * 5.0 + stats.cylindricalFaceCount * (surfaceCurvature ? 120.0 : 25.0) +
                                     stats.freeformFaceCount * 40.0);
            break;
        }
        const double clamped = std::clamp(est, 1.0, 500000000.0);
        return static_cast<qint64>(std::llround(clamped));
    }

    static MeshDomainClassificationResult classify(const TopTools_IndexedMapOfShape& solids,
                                                   const QVector<int>& solidUiIds = {},
                                                   const QSet<int>& excludedUiIds = {},
                                                   int targetFineness = 0)
    {
        const int tf = std::clamp(targetFineness, 0, 4);
        MeshDomainClassificationResult result;
        if (solids.IsEmpty())
            return result;

        QVector<int> ids;
        if (solidUiIds.isEmpty())
        {
            ids.reserve(solids.Extent());
            for (int i = 1; i <= solids.Extent(); ++i)
            {
                if (!excludedUiIds.contains(i))
                    ids.push_back(i);
            }
        }
        else
        {
            QSet<int> seen;
            ids.reserve(solidUiIds.size());
            for (int id : solidUiIds)
            {
                if (id >= 1 && id <= solids.Extent() && !excludedUiIds.contains(id) && !seen.contains(id))
                {
                    seen.insert(id);
                    ids.push_back(id);
                }
            }
        }
        if (ids.isEmpty())
            return result;

        QMap<QPair<int, int>, QVector<MeshDomainSolidStats>> buckets;
        result.solids.reserve(ids.size());
        for (int uiId : ids)
        {
            const MeshDomainSolidStats stats = analyzeSolid(solids(uiId), uiId);
            result.solids.push_back(stats);
            buckets[qMakePair(static_cast<int>(stats.domainClass), stats.scaleBucket)].push_back(stats);
        }

        struct BucketCluster
        {
            MeshDomainClass domainClass = MeshDomainClass::ComplexCurved;
            int scaleBucket = 0;
            QVector<MeshDomainSolidStats> members;
        };
        QVector<BucketCluster> clusters;
        clusters.reserve(buckets.size());
        for (auto it = buckets.begin(); it != buckets.end(); ++it)
        {
            BucketCluster c;
            c.domainClass = static_cast<MeshDomainClass>(it.key().first);
            c.scaleBucket = it.key().second;
            c.members = it.value();
            clusters.push_back(std::move(c));
        }

        // Collapse small adjacent-scale buckets of the SAME domainClass if total clusters > 8.
        while (clusters.size() > 8)
        {
            int mergeIdxA = -1;
            int mergeIdxB = -1;
            int bestCombinedCount = std::numeric_limits<int>::max();
            int bestBucketDiff = std::numeric_limits<int>::max();
            for (int i = 0; i < clusters.size(); ++i)
            {
                for (int j = i + 1; j < clusters.size(); ++j)
                {
                    if (clusters[i].domainClass != clusters[j].domainClass)
                        continue;
                    const int bucketDiff = std::abs(clusters[i].scaleBucket - clusters[j].scaleBucket);
                    const int combinedCount = clusters[i].members.size() + clusters[j].members.size();
                    if (bucketDiff < bestBucketDiff ||
                        (bucketDiff == bestBucketDiff && combinedCount < bestCombinedCount))
                    {
                        bestBucketDiff = bucketDiff;
                        bestCombinedCount = combinedCount;
                        mergeIdxA = i;
                        mergeIdxB = j;
                    }
                }
            }
            if (mergeIdxA < 0 || mergeIdxB < 0)
                break;
            clusters[mergeIdxA].members += clusters[mergeIdxB].members;
            clusters[mergeIdxA].scaleBucket =
                std::min(clusters[mergeIdxA].scaleBucket, clusters[mergeIdxB].scaleBucket);
            clusters.removeAt(mergeIdxB);
        }

        std::sort(clusters.begin(), clusters.end(), [](const BucketCluster& a, const BucketCluster& b) {
            if (a.domainClass != b.domainClass)
                return static_cast<int>(a.domainClass) < static_cast<int>(b.domainClass);
            if (a.members.size() != b.members.size())
                return a.members.size() > b.members.size();
            return a.scaleBucket < b.scaleBucket;
        });

        QMap<int, int> classCounts;
        for (const auto& c : clusters)
            classCounts[static_cast<int>(c.domainClass)] += 1;

        QMap<int, int> classIndex;
        for (const auto& c : clusters)
        {
            MeshDomainGroup group;
            group.domainClass = c.domainClass;
            group.solidUiIds.reserve(c.members.size());

            std::vector<double> extents;
            std::vector<double> minDims;
            extents.reserve(static_cast<std::size_t>(c.members.size()));
            minDims.reserve(static_cast<std::size_t>(c.members.size()));
            int maxCylFaces = 0;
            int maxFreeformFaces = 0;
            int maxTotalFaces = 0;
            int groupInnerHoles = 0;
            int groupThinWallCount = 0;
            int groupFilletFaces = 0;
            double groupMinCylRadius = 0.0;
            double groupMinClosedCircleRadius = 0.0;
            double groupMinHoleRadius = 0.0;

            for (const auto& m : c.members)
            {
                group.solidUiIds.push_back(m.solidUiId);
                extents.push_back(std::max(m.extent, 1.0e-6));
                minDims.push_back(std::max(m.minDim, 1.0e-6));
                maxCylFaces = std::max(maxCylFaces, m.cylindricalFaceCount);
                maxFreeformFaces = std::max(maxFreeformFaces, m.freeformFaceCount);
                maxTotalFaces = std::max(maxTotalFaces, m.faceCount);
                groupInnerHoles += m.innerHoleCount;
                groupFilletFaces += m.filletFaceCount;
                if (m.hasThinWall)
                    ++groupThinWallCount;
                if (m.minCylRadius > 0.0)
                {
                    groupMinCylRadius = (groupMinCylRadius <= 0.0)
                        ? m.minCylRadius : std::min(groupMinCylRadius, m.minCylRadius);
                }
                if (m.minClosedCircleRadius > 0.0)
                {
                    groupMinClosedCircleRadius = (groupMinClosedCircleRadius <= 0.0)
                        ? m.minClosedCircleRadius : std::min(groupMinClosedCircleRadius, m.minClosedCircleRadius);
                }
                if (m.minHoleRadius > 0.0)
                {
                    groupMinHoleRadius = (groupMinHoleRadius <= 0.0)
                        ? m.minHoleRadius : std::min(groupMinHoleRadius, m.minHoleRadius);
                }
            }
            std::sort(group.solidUiIds.begin(), group.solidUiIds.end());
            std::sort(extents.begin(), extents.end());
            std::sort(minDims.begin(), minDims.end());

            group.minExtent = extents.front();
            group.maxExtent = extents.back();
            group.medianExtent = extents[extents.size() / 2];
            const double medianMinDim = minDims[minDims.size() / 2];

            const double effHoleRadius = (groupMinHoleRadius > 0.0) ? groupMinHoleRadius : groupMinCylRadius;
            const auto safeMinSizeFloor = [&](double maxSize) -> double {
                constexpr double kComsolMinRatio[5] = {0.12, 0.08, 0.05, 0.025, 0.012};
                double hMin = maxSize * kComsolMinRatio[tf];
                const double effClosedR = (groupMinClosedCircleRadius > 0.0)
                    ? groupMinClosedCircleRadius
                    : ((group.domainClass == MeshDomainClass::PerforatedPlate ||
                        group.domainClass == MeshDomainClass::ComplexCurved) ? effHoleRadius : 0.0);
                if (effClosedR > 0.0)
                {
                    constexpr double kSegsPer2Pi[5] = {6.7, 8.5, 12.0, 16.0, 22.0};
                    const double hCurv = std::min(
                        (2.0 * 3.14159265358979323846 * effClosedR) / kSegsPer2Pi[tf],
                        0.85 * effClosedR);
                    hMin = std::min(hMin, hCurv);
                }
                return std::clamp(hMin, maxSize * 0.005, maxSize * 0.25);
            };

            switch (group.domainClass)
            {
            case MeshDomainClass::MappedHex:
            {
                constexpr double kMapDiv[5] = {5.0, 8.0, 12.0, 18.0, 26.0};
                constexpr double kMapMinDiv[5] = {10.0, 16.0, 24.0, 32.0, 44.0};
                constexpr double kMapMaxDiv[5] = {3.0, 4.0, 5.0, 6.0, 8.0};
                const double minDimMult = (tf == 0) ? 4.0 : 3.0;
                const double rawMax = std::min(
                    group.medianExtent / kMapDiv[tf],
                    std::max(medianMinDim * minDimMult, group.medianExtent / kMapMinDiv[tf]));
                group.recommendedMaxSize = std::clamp(
                    rawMax, group.medianExtent / kMapMinDiv[tf], group.medianExtent / kMapMaxDiv[tf]);
                group.recommendedMinMode = 1;
                group.recommendedMinSize = safeMinSizeFloor(group.recommendedMaxSize);
                group.recommendedFineness = (tf == 0 || (tf == 1 && group.solidUiIds.size() >= 30)) ? 0 : tf;
                group.recommendedSurfaceCurvature = (maxCylFaces == 0 && maxFreeformFaces == 0) ? 0 : 1;
                group.recommendedOptimize = 1;
                break;
            }
            case MeshDomainClass::SimpleSweep:
            {
                group.recommendedMaxSize = MeshAutoSizingFormula::maximumFromSpan(group.medianExtent, tf);
                group.recommendedMinMode = 1;
                group.recommendedMinSize = safeMinSizeFloor(group.recommendedMaxSize);
                group.recommendedFineness = tf;
                group.recommendedSurfaceCurvature = 1;
                group.recommendedOptimize = 1;
                break;
            }
            case MeshDomainClass::PerforatedPlate:
            {
                const double plateMax = MeshAutoSizingFormula::maximumFromSpan(group.medianExtent, tf);
                group.recommendedMaxSize = plateMax;
                group.recommendedMinMode = 1;
                group.recommendedMinSize = safeMinSizeFloor(plateMax);
                group.recommendedFineness = (tf <= 1) ? 0 : (tf == 2 ? 1 : tf - 1);
                const bool safeToDisableCurvature =
                    (groupMinCylRadius <= 0.0) ||
                    (group.recommendedMaxSize <= 0.85 * groupMinCylRadius);
                group.recommendedSurfaceCurvature = safeToDisableCurvature ? 0 : 1;
                group.recommendedOptimize = 1;
                break;
            }
            case MeshDomainClass::ComplexCurved:
            {
                const bool highComplexity = (maxCylFaces >= 24 || maxTotalFaces >= 200);
                const double curvedMax = MeshAutoSizingFormula::maximumFromSpan(group.medianExtent, tf);
                group.recommendedMaxSize = curvedMax;
                group.recommendedFineness = highComplexity ? std::max(0, tf - 1) : tf;
                group.recommendedMinMode = 1;
                group.recommendedMinSize = safeMinSizeFloor(curvedMax);
                const bool safeToDisableCurvature =
                    (maxCylFaces >= 24) && (maxFreeformFaces == 0) &&
                    (groupMinCylRadius <= 0.0 || group.recommendedMaxSize <= 0.85 * groupMinCylRadius);
                group.recommendedSurfaceCurvature = safeToDisableCurvature ? 0 : 1;
                group.recommendedOptimize = 1;
                break;
            }
            }
            // Do not prematurely force ForceTet during Stage 02 feature
            // classification; let Stage 04 decide sweep/decompose feasibility
            // on the post-Partition computational topology.
            (void)maxFreeformFaces;
            group.recommendedAlgorithmMode = SmeshMeshOptions::Inherit;

            qint64 estSum = 0;
            for (const auto& m : c.members)
            {
                estSum += estimateSolidCells(m, group.recommendedMaxSize, group.recommendedSurfaceCurvature != 0);
            }
            group.estimatedCells = estSum;
            result.totalEstimatedCells += estSum;

            const int classKey = static_cast<int>(group.domainClass);
            const int nth = ++classIndex[classKey];
            QString baseName;
            switch (group.domainClass)
            {
            case MeshDomainClass::MappedHex:
                baseName = QStringLiteral("规则六面体域");
                break;
            case MeshDomainClass::SimpleSweep:
                baseName = QStringLiteral("简单扫掠域");
                break;
            case MeshDomainClass::PerforatedPlate:
                baseName = QStringLiteral("多孔扫掠板域");
                break;
            case MeshDomainClass::ComplexCurved:
                baseName = QStringLiteral("复杂曲面域");
                break;
            }
            if (classCounts.value(classKey) > 1)
                group.name = QStringLiteral("%1-%2").arg(baseName).arg(nth);
            else
                group.name = baseName;

            QStringList notes;
            notes << QStringLiteral("%1 体").arg(group.solidUiIds.size());
            notes << QStringLiteral("尺度 %1~%2")
                         .arg(group.minExtent, 0, 'g', 4)
                         .arg(group.maxExtent, 0, 'g', 4);
            if (maxCylFaces >= 12)
                notes << QStringLiteral("最多 %1 柱面 / %2 面").arg(maxCylFaces).arg(maxTotalFaces);
            if (effHoleRadius > 0.0)
                notes << QStringLiteral("最小孔半径 %1").arg(effHoleRadius, 0, 'g', 4);
            if (groupFilletFaces > 0)
                notes << QStringLiteral("圆角/倒角 %1 面").arg(groupFilletFaces);
            if (groupThinWallCount > 0)
                notes << QStringLiteral("薄壁特征");
            if (groupInnerHoles > 0)
                notes << QStringLiteral("含内孔");
            if (group.recommendedSurfaceCurvature == 0)
                notes << QStringLiteral("孔径与网格尺寸匹配，已关闭曲率细化");
            else if (group.recommendedMinMode == 1)
                notes << QStringLiteral("最小尺寸下限 %1（避免细小倒角/窄面加密爆炸）")
                             .arg(group.recommendedMinSize, 0, 'g', 4);
            else if (group.recommendedFineness == 0)
                notes << QStringLiteral("采用很粗档位与自动最小尺寸，兼顾小孔特征与单元规模");
            if (group.recommendedOptimize == 0)
                notes << QStringLiteral("很粗快速模式关闭3轮优化以大幅提速");
            group.summary = notes.join(QStringLiteral("；"));
            result.groups.push_back(std::move(group));
        }

        return result;
    }

    static MeshDomainClassificationResult classify(const NativeCadSnapshot& cad,
                                                   const QVector<int>& scopeUiIds = {},
                                                   const QSet<int>& excludedUiIds = {},
                                                   int targetFineness = 0)
    {
        if (cad.shape.IsNull())
            return {};
        return classify(cad.entities[3], scopeUiIds, excludedUiIds, targetFineness);
    }
};

#include "TemplateGeometryBuilder.h"

#include "BooleanBuilder.h"
#include "GeometryBuildUtils.h"

#include "CadBody.h"
#include "CadDocument.h"
#include <GeometryDisplayManager.h>

#include <BOPAlgo_Builder.hxx>
#include <BOPAlgo_Splitter.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GC_MakeArcOfEllipse.hxx>
#include <GProp_GProps.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Dir.hxx>
#include <gp_Elips.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <QColor>
#include <QPointF>
#include <QVector>
#include <QtGlobal>
#include <vtkProperty.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace GeometryBuildUtils;

namespace
{

constexpr double kBopFuzzy = 1.0e-5;
constexpr double kMinSolidVolume = 1.0e-5;
constexpr double kPi = 3.14159265358979323846;

double solidVolume(const TopoDS_Shape& shape)
{
    if (shape.IsNull())
        return 0.0;
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

gp_Pnt solidCentroid(const TopoDS_Shape& shape)
{
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.CentreOfMass();
}

struct NamedSolid
{
    TopoDS_Shape shape;
    QString name;
};

TopoDS_Shape collectValidSolids(const TopoDS_Shape& shape)
{
    if (shape.IsNull())
        return TopoDS_Shape();
    std::vector<TopoDS_Shape> solids;
    for (TopExp_Explorer exp(shape, TopAbs_SOLID); exp.More(); exp.Next())
    {
        const TopoDS_Shape& s = exp.Current();
        if (solidVolume(s) > kMinSolidVolume)
            solids.push_back(s);
    }
    if (solids.empty())
        return TopoDS_Shape();
    if (solids.size() == 1)
        return solids.front();

    TopoDS_Compound comp;
    BRep_Builder builder;
    builder.MakeCompound(comp);
    for (const auto& s : solids)
        builder.Add(comp, s);
    return comp;
}

// General Fuse (BOPAlgo_Builder) makes all touching solids share exact conformal topological faces
// while tracking each input solid's semantic zone name through BOP history.
TopoDS_Shape makeConformalCompoundNamed(const std::vector<NamedSolid>& inputs,
                                        QHash<int, QString>* outSolidNames)
{
    if (outSolidNames)
        outSolidNames->clear();

    std::vector<NamedSolid> valid;
    valid.reserve(inputs.size());
    for (const auto& item : inputs)
    {
        if (item.shape.IsNull())
            continue;
        for (TopExp_Explorer exp(item.shape, TopAbs_SOLID); exp.More(); exp.Next())
        {
            if (solidVolume(exp.Current()) > kMinSolidVolume)
                valid.push_back({exp.Current(), item.name});
        }
    }
    if (valid.empty())
        return TopoDS_Shape();
    if (valid.size() == 1)
    {
        if (outSolidNames && !valid[0].name.isEmpty())
            outSolidNames->insert(1, valid[0].name);
        return valid[0].shape;
    }

    try
    {
        BOPAlgo_Builder bop;
        bop.SetNonDestructive(Standard_True);
        bop.SetFuzzyValue(kBopFuzzy);
        bop.SetRunParallel(Standard_True);
        for (const auto& item : valid)
            bop.AddArgument(item.shape);
        bop.Perform();
        if (!bop.HasErrors())
        {
            TopoDS_Shape result = collectValidSolids(bop.Shape());
            if (!result.IsNull())
            {
                if (outSolidNames)
                {
                    TopTools_IndexedMapOfShape resultSolids;
                    TopExp::MapShapes(result, TopAbs_SOLID, resultSolids);
                    for (const auto& item : valid)
                    {
                        if (item.name.isEmpty())
                            continue;
                        const TopTools_ListOfShape& mod = bop.Modified(item.shape);
                        if (!mod.IsEmpty())
                        {
                            for (TopTools_ListIteratorOfListOfShape it(mod); it.More(); it.Next())
                            {
                                for (TopExp_Explorer exp(it.Value(), TopAbs_SOLID); exp.More(); exp.Next())
                                {
                                    const int idx = resultSolids.FindIndex(exp.Current());
                                    if (idx > 0 && !outSolidNames->contains(idx))
                                        outSolidNames->insert(idx, item.name);
                                }
                            }
                        }
                        else if (!bop.IsDeleted(item.shape))
                        {
                            const int idx = resultSolids.FindIndex(item.shape);
                            if (idx > 0 && !outSolidNames->contains(idx))
                                outSolidNames->insert(idx, item.name);
                        }
                    }
                    // Fallback by nearest centroid if any output solid was missed
                    if (outSolidNames->size() < resultSolids.Extent())
                    {
                        std::vector<gp_Pnt> srcCenters;
                        srcCenters.reserve(valid.size());
                        for (const auto& item : valid)
                            srcCenters.push_back(solidCentroid(item.shape));
                        for (int idx = 1; idx <= resultSolids.Extent(); ++idx)
                        {
                            if (outSolidNames->contains(idx))
                                continue;
                            const gp_Pnt c = solidCentroid(resultSolids(idx));
                            double bestDist = 1.0e30;
                            QString bestName;
                            for (std::size_t k = 0; k < valid.size(); ++k)
                            {
                                if (valid[k].name.isEmpty())
                                    continue;
                                const double d = c.SquareDistance(srcCenters[k]);
                                if (d < bestDist)
                                {
                                    bestDist = d;
                                    bestName = valid[k].name;
                                }
                            }
                            if (!bestName.isEmpty())
                                outSolidNames->insert(idx, bestName);
                        }
                    }
                }
                return result;
            }
        }
    }
    catch (...)
    {
    }

    TopoDS_Compound comp;
    BRep_Builder builder;
    builder.MakeCompound(comp);
    for (std::size_t i = 0; i < valid.size(); ++i)
    {
        builder.Add(comp, valid[i].shape);
        if (outSolidNames && !valid[i].name.isEmpty())
            outSolidNames->insert(static_cast<int>(i) + 1, valid[i].name);
    }
    return comp;
}

bool appendBandSolidNamed(std::vector<NamedSolid>& outSolids,
                          const QString& zoneName,
                          double outerLeft0, double outerRight0,
                          double outerLeft1, double outerRight1,
                          double regionLeft0, double regionRight0,
                          double regionLeft1, double regionRight1,
                          double z0, double z1, double yStart, double length);

TopoDS_Shape splitSolidsByFaces(const TopoDS_Shape& target,
                                const std::vector<TopoDS_Shape>& toolFaces)
{
    if (target.IsNull() || toolFaces.empty())
        return target;
    try
    {
        BOPAlgo_Splitter splitter;
        splitter.SetNonDestructive(Standard_True);
        splitter.SetFuzzyValue(kBopFuzzy);
        splitter.SetRunParallel(Standard_True);
        for (TopExp_Explorer exp(target, TopAbs_SOLID); exp.More(); exp.Next())
            splitter.AddArgument(exp.Current());
        for (const auto& f : toolFaces)
        {
            if (!f.IsNull())
                splitter.AddTool(f);
        }
        splitter.Perform();
        if (!splitter.HasErrors())
        {
            TopoDS_Shape res = collectValidSolids(splitter.Shape());
            if (!res.IsNull())
                return res;
        }
    }
    catch (...)
    {
    }
    return target;
}

TopoDS_Face makeHorizontalPlaneFace(double xMin, double xMax,
                                    double yMin, double yMax,
                                    double z)
{
    gp_Pln pln(gp_Pnt(0.0, 0.0, z), gp_Dir(0.0, 0.0, 1.0));
    return BRepBuilderAPI_MakeFace(pln, xMin, xMax, yMin, yMax).Face();
}

TopoDS_Face makeInclinedPlaneFaceXZ(double originX, double originZ,
                                    double normalX, double normalZ,
                                    double uSpan, double yMin, double yMax)
{
    gp_Dir n(normalX, 0.0, normalZ);
    gp_Dir xDir(normalZ, 0.0, -normalX); // tangent in XZ plane
    gp_Ax3 ax(gp_Pnt(originX, 0.5 * (yMin + yMax), originZ), n, xDir);
    gp_Pln pln(ax);
    const double halfY = 0.5 * (yMax - yMin) + 10.0;
    return BRepBuilderAPI_MakeFace(pln, -uSpan, uSpan, -halfY, halfY).Face();
}

TopoDS_Edge makeSmoothArchEdgeXZ(double centerX, double springZ, double halfSpan, double archH)
{
    const gp_Pnt pRight(centerX + halfSpan, 0.0, springZ);
    const gp_Pnt pCrown(centerX, 0.0, springZ + archH);
    const gp_Pnt pLeft(centerX - halfSpan, 0.0, springZ);

    if (archH <= halfSpan + 1.0e-6)
    {
        GC_MakeArcOfCircle arc(pRight, pCrown, pLeft);
        if (arc.IsDone())
            return BRepBuilderAPI_MakeEdge(arc.Value()).Edge();
    }
    else
    {
        // Tall arch (archH > halfSpan): use exact semi-ellipse to stay within [-halfSpan, +halfSpan].
        gp_Ax2 ax(gp_Pnt(centerX, 0.0, springZ), gp_Dir(0.0, -1.0, 0.0), gp_Dir(0.0, 0.0, 1.0));
        gp_Elips elips(ax, archH, halfSpan);
        GC_MakeArcOfEllipse arc(elips, pRight, pLeft, Standard_True);
        if (arc.IsDone())
            return BRepBuilderAPI_MakeEdge(arc.Value()).Edge();
    }
    return BRepBuilderAPI_MakeEdge(pRight, pLeft).Edge();
}

TopoDS_Edge makeArc3PtsXZ(const gp_Pnt& p1, const gp_Pnt& pMid, const gp_Pnt& p2)
{
    GC_MakeArcOfCircle arc(p1, pMid, p2);
    if (arc.IsDone())
        return BRepBuilderAPI_MakeEdge(arc.Value()).Edge();
    return BRepBuilderAPI_MakeEdge(p1, p2).Edge();
}

TopoDS_Shape makePrismFromProfileXZ(const QVector<QPointF>& profile, double yStart, double length)
{
    if (profile.size() < 3 || length <= kEps)
        return TopoDS_Shape();

    BRepBuilderAPI_MakePolygon polygon;
    QPointF lastPoint;
    bool hasLast = false;
    int validCount = 0;

    for (const QPointF& point : profile)
    {
        if (hasLast && qAbs(point.x() - lastPoint.x()) < kEps && qAbs(point.y() - lastPoint.y()) < kEps)
            continue;
        polygon.Add(gp_Pnt(point.x(), yStart, point.y()));
        lastPoint = point;
        hasLast = true;
        ++validCount;
    }

    if (validCount < 3)
        return TopoDS_Shape();

    polygon.Close();
    BRepBuilderAPI_MakeFace faceMaker(polygon.Wire());
    if (!faceMaker.IsDone())
        return TopoDS_Shape();

    return BRepPrimAPI_MakePrism(faceMaker.Face(), gp_Vec(0.0, length, 0.0)).Shape();
}

TopoDS_Face buildCavernSectionFaceXZ(CavernSectionType sectionType,
                                     double centerX,
                                     double span,
                                     double wallH,
                                     double archH,
                                     double craneBenchW,
                                     double craneBenchH)
{
    if (span <= kEps)
        return TopoDS_Face();
    const double halfB = 0.5 * span;

    if (sectionType == CavernSectionType::Circular)
    {
        gp_Ax2 ax(gp_Pnt(centerX, 0.0, halfB), gp_Dir(0.0, -1.0, 0.0), gp_Dir(1.0, 0.0, 0.0));
        gp_Circ circ(ax, halfB);
        TopoDS_Edge edge = BRepBuilderAPI_MakeEdge(circ).Edge();
        TopoDS_Wire wire = BRepBuilderAPI_MakeWire(edge).Wire();
        BRepBuilderAPI_MakeFace fm(wire, Standard_True);
        return fm.IsDone() ? fm.Face() : TopoDS_Face();
    }

    if (wallH <= kEps || archH <= kEps)
        return TopoDS_Face();

    BRepBuilderAPI_MakeWire wm;

    if (sectionType == CavernSectionType::ArchWall)
    {
        const gp_Pnt pBL(centerX - halfB, 0.0, 0.0);
        const gp_Pnt pBR(centerX + halfB, 0.0, 0.0);
        const gp_Pnt pTR(centerX + halfB, 0.0, wallH);
        const gp_Pnt pTL(centerX - halfB, 0.0, wallH);

        wm.Add(BRepBuilderAPI_MakeEdge(pBL, pBR).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(pBR, pTR).Edge());
        wm.Add(makeSmoothArchEdgeXZ(centerX, wallH, halfB, archH));
        wm.Add(BRepBuilderAPI_MakeEdge(pTL, pBL).Edge());
    }
    else if (sectionType == CavernSectionType::Horseshoe)
    {
        // Classic 4-arc hydraulic horseshoe: shallow inverted-arch floor + slightly outward curved sidewalls + circular arch crown
        const double invZ = std::min(wallH * 0.12, span * 0.08);
        const gp_Pnt pBL(centerX - span * 0.44, 0.0, invZ);
        const gp_Pnt pBot(centerX, 0.0, 0.0);
        const gp_Pnt pBR(centerX + span * 0.44, 0.0, invZ);
        const gp_Pnt pMR(centerX + span * 0.52, 0.0, 0.54 * wallH);
        const gp_Pnt pTR(centerX + halfB, 0.0, wallH);
        const gp_Pnt pTL(centerX - halfB, 0.0, wallH);
        const gp_Pnt pML(centerX - span * 0.52, 0.0, 0.54 * wallH);

        wm.Add(makeArc3PtsXZ(pBL, pBot, pBR));
        wm.Add(makeArc3PtsXZ(pBR, pMR, pTR));
        wm.Add(makeSmoothArchEdgeXZ(centerX, wallH, halfB, archH));
        wm.Add(makeArc3PtsXZ(pTL, pML, pBL));
    }
    else // CraneBeamArchWall
    {
        const double benchW = std::clamp(craneBenchW, 0.2, span * 0.20);
        const double benchH = std::clamp(craneBenchH, 0.5, wallH * 0.65);
        const double zLedge = wallH - benchH;
        const double zBevel = std::min(zLedge - 0.1, std::max(0.25 * zLedge, zLedge - benchW));
        const double halfLow = halfB - benchW;

        const gp_Pnt pBL(centerX - halfLow, 0.0, 0.0);
        const gp_Pnt pBR(centerX + halfLow, 0.0, 0.0);
        const gp_Pnt pBevelR(centerX + halfLow, 0.0, zBevel);
        const gp_Pnt pLedgeR(centerX + halfB, 0.0, zLedge);
        const gp_Pnt pTR(centerX + halfB, 0.0, wallH);
        const gp_Pnt pTL(centerX - halfB, 0.0, wallH);
        const gp_Pnt pLedgeL(centerX - halfB, 0.0, zLedge);
        const gp_Pnt pBevelL(centerX - halfLow, 0.0, zBevel);

        wm.Add(BRepBuilderAPI_MakeEdge(pBL, pBR).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(pBR, pBevelR).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(pBevelR, pLedgeR).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(pLedgeR, pTR).Edge());
        wm.Add(makeSmoothArchEdgeXZ(centerX, wallH, halfB, archH));
        wm.Add(BRepBuilderAPI_MakeEdge(pTL, pLedgeL).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(pLedgeL, pBevelL).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(pBevelL, pBL).Edge());
    }

    if (!wm.IsDone())
        return TopoDS_Face();
    BRepBuilderAPI_MakeFace fm(wm.Wire(), Standard_True);
    return fm.IsDone() ? fm.Face() : TopoDS_Face();
}

TopoDS_Shape buildBranchCavernSolid(double branchSpan, double branchHeight,
                                    double xStart, double xEnd, double centerY)
{
    if (branchSpan <= kEps || branchHeight <= kEps || xEnd - xStart <= kEps)
        return TopoDS_Shape();
    const double bArch = std::min(branchSpan * 0.30, branchHeight * 0.40);
    const double bWall = std::max(branchHeight - bArch, branchHeight * 0.5);
    TopoDS_Face faceXZ = buildCavernSectionFaceXZ(
        CavernSectionType::ArchWall, 0.0, branchSpan, bWall, bArch, 0.0, 0.0);
    if (faceXZ.IsNull())
        return TopoDS_Shape();

    // Extrude along Y by (xEnd - xStart), then rotate -90 deg around Z so prism runs along +X from xStart to xEnd.
    TopoDS_Shape raw = BRepPrimAPI_MakePrism(faceXZ, gp_Vec(0.0, xEnd - xStart, 0.0)).Shape();
    gp_Trsf rot;
    rot.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), -kPi * 0.5);
    gp_Trsf trans;
    trans.SetTranslation(gp_Vec(xStart, centerY, 0.0));
    gp_Trsf combined = trans * rot;
    return BRepBuilderAPI_Transform(raw, combined, Standard_True).Shape();
}

bool appendBandSolidNamed(std::vector<NamedSolid>& outSolids,
                          const QString& zoneName,
                          double outerLeft0, double outerRight0,
                          double outerLeft1, double outerRight1,
                          double regionLeft0, double regionRight0,
                          double regionLeft1, double regionRight1,
                          double z0, double z1, double yStart, double length)
{
    const double left0 = qMax(outerLeft0, regionLeft0);
    const double right0 = qMin(outerRight0, regionRight0);
    const double left1 = qMax(outerLeft1, regionLeft1);
    const double right1 = qMin(outerRight1, regionRight1);

    if ((right0 - left0 <= kEps) && (right1 - left1 <= kEps))
        return false;

    QVector<QPointF> profile;
    if (right0 - left0 > kEps)
        profile << QPointF(left0, z0) << QPointF(right0, z0);
    if (right1 - left1 > kEps)
        profile << QPointF(right1, z1) << QPointF(left1, z1);

    TopoDS_Shape solid = makePrismFromProfileXZ(profile, yStart, length);
    if (solid.IsNull())
        return false;
    outSolids.push_back({solid, zoneName});
    return true;
}

QVector<QPointF> buildSlopeProfile2D(const SlopeTemplateParams& p)
{
    QVector<QPointF> profile;
    if (p.height <= kEps || p.topPlatform < 0.0 || p.benchWidth < 0.0 ||
        p.stageWidth <= kEps || p.toeExtension < 0.0 || p.baseHeight <= kEps ||
        p.benchCount <= 0)
        return profile;

    profile << QPointF(0.0, -p.baseHeight);
    profile << QPointF(0.0, p.height);

    double x = 0.0;
    double z = p.height;
    const double dz = p.height / static_cast<double>(p.benchCount);

    if (p.topPlatform > kEps)
    {
        x += p.topPlatform;
        profile << QPointF(x, z);
    }

    for (int i = 0; i < p.benchCount; ++i)
    {
        x += p.stageWidth;
        z = qMax(0.0, p.height - (i + 1) * dz);
        profile << QPointF(x, z);

        if (i != p.benchCount - 1 && p.benchWidth > kEps)
        {
            x += p.benchWidth;
            profile << QPointF(x, z);
        }
    }

    if (p.toeExtension > kEps)
    {
        x += p.toeExtension;
        profile << QPointF(x, 0.0);
    }

    profile << QPointF(x, -p.baseHeight);
    return profile;
}

} // namespace

// ===================== JSON Serialization =====================

CavernTemplateParams CavernTemplateParams::fromJson(const QJsonObject& obj)
{
    CavernTemplateParams p;
    p.sectionType = static_cast<CavernSectionType>(
        qBound(0, obj.value(QStringLiteral("sectionType")).toInt(0), 3));
    p.layoutType = static_cast<CavernLayoutType>(
        qBound(0, obj.value(QStringLiteral("layoutType")).toInt(0), 2));
    p.span = obj.value(QStringLiteral("span")).toDouble(p.span);
    p.wallHeight = obj.value(QStringLiteral("wh")).toDouble(p.wallHeight);
    p.archHeight = obj.value(QStringLiteral("ah")).toDouble(p.archHeight);
    p.length = obj.value(QStringLiteral("len")).toDouble(p.length);
    if (obj.contains(QStringLiteral("stage")))
        p.stageCount = qMax(1, obj.value(QStringLiteral("stage")).toInt(p.stageCount));
    else if (obj.contains(QStringLiteral("lining")))
        p.stageCount = qMax(1, qRound(obj.value(QStringLiteral("lining")).toDouble(p.stageCount)));
    p.sideRock = obj.value(QStringLiteral("sideRock")).toDouble(p.sideRock);
    p.topRock = obj.value(QStringLiteral("topRock")).toDouble(p.topRock);
    p.bottomRock = obj.value(QStringLiteral("bottomRock")).toDouble(p.bottomRock);
    p.craneBenchWidth = obj.value(QStringLiteral("craneBenchWidth")).toDouble(p.craneBenchWidth);
    p.craneBenchHeight = obj.value(QStringLiteral("craneBenchHeight")).toDouble(p.craneBenchHeight);
    p.pillarWidth = obj.value(QStringLiteral("pillarWidth")).toDouble(p.pillarWidth);
    p.auxScale = obj.value(QStringLiteral("auxScale")).toDouble(p.auxScale);
    p.branchSpan = obj.value(QStringLiteral("branchSpan")).toDouble(p.branchSpan);
    p.branchHeight = obj.value(QStringLiteral("branchHeight")).toDouble(p.branchHeight);
    p.branchLength = obj.value(QStringLiteral("branchLength")).toDouble(p.branchLength);
    return p;
}

QJsonObject CavernTemplateParams::toJson() const
{
    QJsonObject obj;
    obj[QStringLiteral("sectionType")] = static_cast<int>(sectionType);
    obj[QStringLiteral("layoutType")] = static_cast<int>(layoutType);
    obj[QStringLiteral("span")] = span;
    obj[QStringLiteral("wh")] = wallHeight;
    obj[QStringLiteral("ah")] = archHeight;
    obj[QStringLiteral("len")] = length;
    obj[QStringLiteral("stage")] = stageCount;
    obj[QStringLiteral("sideRock")] = sideRock;
    obj[QStringLiteral("topRock")] = topRock;
    obj[QStringLiteral("bottomRock")] = bottomRock;
    obj[QStringLiteral("craneBenchWidth")] = craneBenchWidth;
    obj[QStringLiteral("craneBenchHeight")] = craneBenchHeight;
    obj[QStringLiteral("pillarWidth")] = pillarWidth;
    obj[QStringLiteral("auxScale")] = auxScale;
    obj[QStringLiteral("branchSpan")] = branchSpan;
    obj[QStringLiteral("branchHeight")] = branchHeight;
    obj[QStringLiteral("branchLength")] = branchLength;
    return obj;
}

SlopeTemplateParams SlopeTemplateParams::fromJson(const QJsonObject& obj)
{
    SlopeTemplateParams p;
    p.height = obj.value(QStringLiteral("h")).toDouble(p.height);
    p.topPlatform = obj.value(QStringLiteral("top")).toDouble(p.topPlatform);
    p.benchWidth = obj.value(QStringLiteral("bw")).toDouble(p.benchWidth);
    p.stageWidth = obj.contains(QStringLiteral("w"))
                       ? obj.value(QStringLiteral("w")).toDouble(p.stageWidth)
                       : obj.value(QStringLiteral("s")).toDouble(p.stageWidth);
    p.toeExtension = obj.value(QStringLiteral("toe")).toDouble(p.toeExtension);
    p.baseHeight = obj.value(QStringLiteral("baseH")).toDouble(p.baseHeight);
    p.length = obj.value(QStringLiteral("l")).toDouble(p.length);
    p.benchCount = qMax(1, obj.value(QStringLiteral("bc")).toInt(p.benchCount));
    p.enableOverburden = obj.value(QStringLiteral("enableOverburden")).toBool(false);
    p.overburdenDepth = obj.value(QStringLiteral("overburdenDepth")).toDouble(p.overburdenDepth);
    p.enableWeakLayer = obj.value(QStringLiteral("enableWeakLayer")).toBool(false);
    p.weakDipAngleDeg = obj.value(QStringLiteral("weakDipAngleDeg")).toDouble(p.weakDipAngleDeg);
    p.weakThickness = obj.value(QStringLiteral("weakThickness")).toDouble(p.weakThickness);
    p.weakToeElevation = obj.value(QStringLiteral("weakToeElevation")).toDouble(p.weakToeElevation);
    return p;
}

QJsonObject SlopeTemplateParams::toJson() const
{
    QJsonObject obj;
    obj[QStringLiteral("h")] = height;
    obj[QStringLiteral("top")] = topPlatform;
    obj[QStringLiteral("bw")] = benchWidth;
    obj[QStringLiteral("w")] = stageWidth;
    obj[QStringLiteral("toe")] = toeExtension;
    obj[QStringLiteral("baseH")] = baseHeight;
    obj[QStringLiteral("l")] = length;
    obj[QStringLiteral("bc")] = benchCount;
    obj[QStringLiteral("enableOverburden")] = enableOverburden;
    obj[QStringLiteral("overburdenDepth")] = overburdenDepth;
    obj[QStringLiteral("enableWeakLayer")] = enableWeakLayer;
    obj[QStringLiteral("weakDipAngleDeg")] = weakDipAngleDeg;
    obj[QStringLiteral("weakThickness")] = weakThickness;
    obj[QStringLiteral("weakToeElevation")] = weakToeElevation;
    return obj;
}

EarthRockfillDamParams EarthRockfillDamParams::fromJson(const QJsonObject& obj)
{
    EarthRockfillDamParams p;
    p.damType = static_cast<EarthDamType>(
        qBound(0, obj.value(QStringLiteral("damType")).toInt(0), 2));
    p.height = obj.value(QStringLiteral("h")).toDouble(p.height);
    p.crestWidth = obj.value(QStringLiteral("crest")).toDouble(p.crestWidth);
    p.upWidth = obj.contains(QStringLiteral("upW"))
                    ? obj.value(QStringLiteral("upW")).toDouble(p.upWidth)
                    : obj.value(QStringLiteral("up")).toDouble(p.upWidth);
    p.downWidth = obj.contains(QStringLiteral("downW"))
                      ? obj.value(QStringLiteral("downW")).toDouble(p.downWidth)
                      : obj.value(QStringLiteral("down")).toDouble(p.downWidth);
    p.length = obj.value(QStringLiteral("len")).toDouble(p.length);
    p.layerCount = qMax(1, obj.value(QStringLiteral("layers")).toInt(p.layerCount));
    p.coreTop = obj.contains(QStringLiteral("coreTop"))
                    ? obj.value(QStringLiteral("coreTop")).toDouble(p.coreTop)
                    : obj.value(QStringLiteral("core")).toDouble(p.coreTop);
    p.coreBottom = obj.value(QStringLiteral("coreBottom")).toDouble(p.coreBottom);
    p.filterWidth = obj.value(QStringLiteral("filter")).toDouble(p.filterWidth);
    p.coreOffset = obj.value(QStringLiteral("coreOffset")).toDouble(p.coreOffset);
    p.faceSlabThick = obj.value(QStringLiteral("faceSlabThick")).toDouble(p.faceSlabThick);
    p.cushionWidth = obj.value(QStringLiteral("cushionWidth")).toDouble(p.cushionWidth);
    p.drainHeightRatio = obj.value(QStringLiteral("drainHeightRatio")).toDouble(p.drainHeightRatio);
    p.enableFoundation = obj.value(QStringLiteral("enableFoundation")).toBool(false);
    p.foundationDepth = obj.value(QStringLiteral("foundationDepth")).toDouble(p.foundationDepth);
    p.foundationExtend = obj.value(QStringLiteral("foundationExtend")).toDouble(p.foundationExtend);
    p.enableCutoffWall = obj.value(QStringLiteral("enableCutoffWall")).toBool(false);
    p.cutoffThickness = obj.value(QStringLiteral("cutoffThickness")).toDouble(p.cutoffThickness);
    p.cutoffDepth = obj.value(QStringLiteral("cutoffDepth")).toDouble(p.cutoffDepth);
    return p;
}

QJsonObject EarthRockfillDamParams::toJson() const
{
    QJsonObject obj;
    obj[QStringLiteral("damType")] = static_cast<int>(damType);
    obj[QStringLiteral("h")] = height;
    obj[QStringLiteral("crest")] = crestWidth;
    obj[QStringLiteral("upW")] = upWidth;
    obj[QStringLiteral("downW")] = downWidth;
    obj[QStringLiteral("len")] = length;
    obj[QStringLiteral("layers")] = layerCount;
    obj[QStringLiteral("coreTop")] = coreTop;
    obj[QStringLiteral("coreBottom")] = coreBottom;
    obj[QStringLiteral("filter")] = filterWidth;
    obj[QStringLiteral("coreOffset")] = coreOffset;
    obj[QStringLiteral("faceSlabThick")] = faceSlabThick;
    obj[QStringLiteral("cushionWidth")] = cushionWidth;
    obj[QStringLiteral("drainHeightRatio")] = drainHeightRatio;
    obj[QStringLiteral("enableFoundation")] = enableFoundation;
    obj[QStringLiteral("foundationDepth")] = foundationDepth;
    obj[QStringLiteral("foundationExtend")] = foundationExtend;
    obj[QStringLiteral("enableCutoffWall")] = enableCutoffWall;
    obj[QStringLiteral("cutoffThickness")] = cutoffThickness;
    obj[QStringLiteral("cutoffDepth")] = cutoffDepth;
    return obj;
}

GravityDamParams GravityDamParams::fromJson(const QJsonObject& obj)
{
    GravityDamParams p;
    p.height = obj.value(QStringLiteral("height")).toDouble(p.height);
    p.crestWidth = obj.value(QStringLiteral("crestWidth")).toDouble(p.crestWidth);
    p.upstreamSlope = obj.value(QStringLiteral("upstreamSlope")).toDouble(p.upstreamSlope);
    p.downstreamSlope = obj.value(QStringLiteral("downstreamSlope")).toDouble(p.downstreamSlope);
    p.length = obj.value(QStringLiteral("length")).toDouble(p.length);
    p.layerCount = qMax(1, obj.value(QStringLiteral("layerCount")).toInt(p.layerCount));
    p.x = obj.contains(QStringLiteral("x")) ? obj.value(QStringLiteral("x")).toDouble(0.0)
                                            : obj.value(QStringLiteral("X")).toDouble(0.0);
    p.y = obj.contains(QStringLiteral("y")) ? obj.value(QStringLiteral("y")).toDouble(0.0)
                                            : obj.value(QStringLiteral("Y")).toDouble(0.0);
    p.z = obj.contains(QStringLiteral("z")) ? obj.value(QStringLiteral("z")).toDouble(0.0)
                                            : obj.value(QStringLiteral("Z")).toDouble(0.0);
    p.enableUpstreamBreak = obj.value(QStringLiteral("enableUpstreamBreak")).toBool(false);
    p.upstreamBreakRatio = obj.value(QStringLiteral("upstreamBreakRatio")).toDouble(p.upstreamBreakRatio);
    p.enableFoundation = obj.value(QStringLiteral("enableFoundation")).toBool(false);
    p.foundationDepth = obj.value(QStringLiteral("foundationDepth")).toDouble(p.foundationDepth);
    p.foundationUpExtend = obj.value(QStringLiteral("foundationUpExtend")).toDouble(p.foundationUpExtend);
    p.foundationDownExtend = obj.value(QStringLiteral("foundationDownExtend")).toDouble(p.foundationDownExtend);
    p.enableGallery = obj.value(QStringLiteral("enableGallery")).toBool(false);
    p.galleryWidth = obj.value(QStringLiteral("galleryWidth")).toDouble(p.galleryWidth);
    p.galleryHeight = obj.value(QStringLiteral("galleryHeight")).toDouble(p.galleryHeight);
    return p;
}

QJsonObject GravityDamParams::toJson() const
{
    QJsonObject obj;
    obj[QStringLiteral("height")] = height;
    obj[QStringLiteral("crestWidth")] = crestWidth;
    obj[QStringLiteral("upstreamSlope")] = upstreamSlope;
    obj[QStringLiteral("downstreamSlope")] = downstreamSlope;
    obj[QStringLiteral("length")] = length;
    obj[QStringLiteral("layerCount")] = layerCount;
    obj[QStringLiteral("x")] = x;
    obj[QStringLiteral("y")] = y;
    obj[QStringLiteral("z")] = z;
    obj[QStringLiteral("enableUpstreamBreak")] = enableUpstreamBreak;
    obj[QStringLiteral("upstreamBreakRatio")] = upstreamBreakRatio;
    obj[QStringLiteral("enableFoundation")] = enableFoundation;
    obj[QStringLiteral("foundationDepth")] = foundationDepth;
    obj[QStringLiteral("foundationUpExtend")] = foundationUpExtend;
    obj[QStringLiteral("foundationDownExtend")] = foundationDownExtend;
    obj[QStringLiteral("enableGallery")] = enableGallery;
    obj[QStringLiteral("galleryWidth")] = galleryWidth;
    obj[QStringLiteral("galleryHeight")] = galleryHeight;
    return obj;
}

SeepageTemplateParams SeepageTemplateParams::fromJson(const QJsonObject& obj)
{
    SeepageTemplateParams p;
    p.seepageType = static_cast<SeepageTemplateType>(
        qBound(0, obj.value(QStringLiteral("seepageType")).toInt(0), 2));
    p.length = obj.value(QStringLiteral("length")).toDouble(p.length);
    p.depth = obj.value(QStringLiteral("depth")).toDouble(p.depth);
    p.thickness = obj.value(QStringLiteral("thickness")).toDouble(p.thickness);
    p.enableTwoLayer = obj.value(QStringLiteral("enableTwoLayer")).toBool(p.enableTwoLayer);
    p.upperLayerDepth = obj.value(QStringLiteral("upperLayerDepth")).toDouble(p.upperLayerDepth);
    p.cutoffThickness = obj.value(QStringLiteral("cutoffThickness")).toDouble(p.cutoffThickness);
    p.cutoffDepth = obj.value(QStringLiteral("cutoffDepth")).toDouble(p.cutoffDepth);
    p.cutoffPosRatio = obj.value(QStringLiteral("cutoffPosRatio")).toDouble(p.cutoffPosRatio);
    p.enableDrainBlanket = obj.value(QStringLiteral("enableDrainBlanket")).toBool(p.enableDrainBlanket);
    p.drainLength = obj.value(QStringLiteral("drainLength")).toDouble(p.drainLength);
    p.drainThickness = obj.value(QStringLiteral("drainThickness")).toDouble(p.drainThickness);
    p.pitWidth = obj.value(QStringLiteral("pitWidth")).toDouble(p.pitWidth);
    p.pitDepth = obj.value(QStringLiteral("pitDepth")).toDouble(p.pitDepth);
    p.drainHoleCount = qBound(1, obj.value(QStringLiteral("drainHoleCount")).toInt(p.drainHoleCount), 12);
    p.drainHoleRadius = obj.value(QStringLiteral("drainHoleRadius")).toDouble(p.drainHoleRadius);
    p.drainHoleDepth = obj.value(QStringLiteral("drainHoleDepth")).toDouble(p.drainHoleDepth);
    return p;
}

QJsonObject SeepageTemplateParams::toJson() const
{
    QJsonObject obj;
    obj[QStringLiteral("seepageType")] = static_cast<int>(seepageType);
    obj[QStringLiteral("length")] = length;
    obj[QStringLiteral("depth")] = depth;
    obj[QStringLiteral("thickness")] = thickness;
    obj[QStringLiteral("enableTwoLayer")] = enableTwoLayer;
    obj[QStringLiteral("upperLayerDepth")] = upperLayerDepth;
    obj[QStringLiteral("cutoffThickness")] = cutoffThickness;
    obj[QStringLiteral("cutoffDepth")] = cutoffDepth;
    obj[QStringLiteral("cutoffPosRatio")] = cutoffPosRatio;
    obj[QStringLiteral("enableDrainBlanket")] = enableDrainBlanket;
    obj[QStringLiteral("drainLength")] = drainLength;
    obj[QStringLiteral("drainThickness")] = drainThickness;
    obj[QStringLiteral("pitWidth")] = pitWidth;
    obj[QStringLiteral("pitDepth")] = pitDepth;
    obj[QStringLiteral("drainHoleCount")] = drainHoleCount;
    obj[QStringLiteral("drainHoleRadius")] = drainHoleRadius;
    obj[QStringLiteral("drainHoleDepth")] = drainHoleDepth;
    return obj;
}

// ===================== Pure B-Rep Builders =====================

TopoDS_Shape TemplateGeometryBuilder::buildCavernExcavationVoid(const CavernTemplateParams& p,
                                                                QString* errorMessage)
{
    const bool isCircular = (p.sectionType == CavernSectionType::Circular);
    if (p.span <= kEps || p.length <= kEps ||
        (!isCircular && (p.wallHeight <= kEps || p.archHeight <= kEps)))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("洞室尺寸与进深必须大于 0。");
        return TopoDS_Shape();
    }

    const double mainCenterX = 0.5 * p.span;
    TopoDS_Face mainFace = buildCavernSectionFaceXZ(
        p.sectionType, mainCenterX, p.span, p.wallHeight, p.archHeight,
        p.craneBenchWidth, p.craneBenchHeight);
    if (mainFace.IsNull())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法构建主洞断面。");
        return TopoDS_Shape();
    }

    TopoDS_Shape mainSolid = BRepPrimAPI_MakePrism(mainFace, gp_Vec(0.0, p.length, 0.0)).Shape();
    if (p.layoutType == CavernLayoutType::Single)
        return mainSolid;

    if (p.layoutType == CavernLayoutType::TwinParallel)
    {
        const double scale = std::clamp(p.auxScale, 0.35, 1.0);
        const double pillar = std::max(p.pillarWidth, 1.0);
        const double auxSpan = p.span * scale;
        const double auxWall = p.wallHeight * scale;
        const double auxArch = p.archHeight * scale;
        const double auxCenterX = p.span + pillar + 0.5 * auxSpan;

        TopoDS_Face auxFace = buildCavernSectionFaceXZ(
            p.sectionType, auxCenterX, auxSpan, auxWall, auxArch,
            p.craneBenchWidth * scale, p.craneBenchHeight * scale);
        if (auxFace.IsNull())
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("无法构建副洞断面。");
            return TopoDS_Shape();
        }
        TopoDS_Shape auxSolid = BRepPrimAPI_MakePrism(auxFace, gp_Vec(0.0, p.length, 0.0)).Shape();

        TopoDS_Compound pair;
        BRep_Builder bb;
        bb.MakeCompound(pair);
        bb.Add(pair, mainSolid);
        bb.Add(pair, auxSolid);
        return pair;
    }

    // T-shaped CrossBranch: perpendicular branch tunnel joining the main cavern cleanly.
    const double bSpan = std::clamp(p.branchSpan, 1.0, p.length * 0.65);
    const double mainTotalH = isCircular ? p.span : (p.wallHeight + p.archHeight);
    const double bHeight = std::clamp(p.branchHeight, 1.0, mainTotalH * 0.95);
    const double bLen = std::max(p.branchLength, 2.0);
    TopoDS_Shape branchSolid = buildBranchCavernSolid(
        bSpan, bHeight, mainCenterX, p.span + bLen, 0.5 * p.length);
    if (branchSolid.IsNull())
        return mainSolid;

    BRepAlgoAPI_Fuse fuser(mainSolid, branchSolid);
    fuser.SetFuzzyValue(kBopFuzzy);
    fuser.Build();
    if (fuser.IsDone() && !fuser.HasErrors())
    {
        TopoDS_Shape fused = collectValidSolids(fuser.Shape());
        if (!fused.IsNull())
            return fused;
    }
    return mainSolid;
}

TopoDS_Shape TemplateGeometryBuilder::buildCavernShape(const CavernTemplateParams& p,
                                                       QString* errorMessage,
                                                       QHash<int, QString>* outSolidNames)
{
    const int stages = qMax(1, p.stageCount);
    if (p.sideRock <= kEps || p.topRock <= kEps || p.bottomRock <= kEps)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("围岩余量必须大于 0。");
        return TopoDS_Shape();
    }

    TopoDS_Shape cavernVoid = buildCavernExcavationVoid(p, errorMessage);
    if (cavernVoid.IsNull())
        return TopoDS_Shape();

    Bnd_Box cavBox;
    BRepBndLib::Add(cavernVoid, cavBox);
    if (cavBox.IsVoid())
        return TopoDS_Shape();

    double xMinC = 0.0, yMinC = 0.0, zMinC = 0.0, xMaxC = 0.0, yMaxC = 0.0, zMaxC = 0.0;
    cavBox.Get(xMinC, yMinC, zMinC, xMaxC, yMaxC, zMaxC);

    const double minX = xMinC - p.sideRock;
    const double maxX = xMaxC + p.sideRock;
    const double minZ = zMinC - p.bottomRock;
    const double maxZ = zMaxC + p.topRock;

    TopoDS_Shape rockBox = BRepPrimAPI_MakeBox(
        gp_Pnt(minX, 0.0, minZ), gp_Pnt(maxX, p.length, maxZ)).Shape();

    // Retained surrounding rock = rockBox \ cavernVoid
    BRepAlgoAPI_Cut rockCutter(rockBox, cavernVoid);
    rockCutter.SetFuzzyValue(kBopFuzzy);
    rockCutter.Build();
    if (!rockCutter.IsDone() || rockCutter.HasErrors())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("围岩布尔挖空失败，请检查洞室与围岩尺寸。");
        return TopoDS_Shape();
    }
    TopoDS_Shape retainedRock = collectValidSolids(rockCutter.Shape());
    if (retainedRock.IsNull())
        return TopoDS_Shape();

    // Slice cavernVoid horizontally into exact curved-boundary excavation stages.
    TopoDS_Shape stagedVoid = cavernVoid;
    if (stages > 1)
    {
        std::vector<TopoDS_Shape> cutPlanes;
        cutPlanes.reserve(static_cast<std::size_t>(stages - 1));
        const double cavH = zMaxC - zMinC;
        for (int i = 1; i < stages; ++i)
        {
            const double zCut = zMinC + cavH * static_cast<double>(i) / static_cast<double>(stages);
            cutPlanes.push_back(makeHorizontalPlaneFace(minX - 5.0, maxX + 5.0, -5.0, p.length + 5.0, zCut));
        }
        stagedVoid = splitSolidsByFaces(cavernVoid, cutPlanes);
    }

    std::vector<NamedSolid> namedInputs;
    namedInputs.push_back({retainedRock, QStringLiteral("围岩")});

    // Label excavation stages top-down (Stage 1 = arch crown, Stage N = invert floor)
    struct StageItem
    {
        TopoDS_Shape solid;
        double cx = 0.0;
        double cz = 0.0;
    };
    std::vector<StageItem> mainStages;
    std::vector<StageItem> auxStages;
    const double splitMidX = p.span + 0.5 * std::max(p.pillarWidth, 1.0);
    for (TopExp_Explorer exp(stagedVoid, TopAbs_SOLID); exp.More(); exp.Next())
    {
        if (solidVolume(exp.Current()) <= kMinSolidVolume)
            continue;
        const gp_Pnt c = solidCentroid(exp.Current());
        if (p.layoutType == CavernLayoutType::TwinParallel && c.X() > splitMidX)
            auxStages.push_back({exp.Current(), c.X(), c.Z()});
        else
            mainStages.push_back({exp.Current(), c.X(), c.Z()});
    }
    auto sortTopDown = [](const StageItem& a, const StageItem& b) { return a.cz > b.cz; };
    std::sort(mainStages.begin(), mainStages.end(), sortTopDown);
    std::sort(auxStages.begin(), auxStages.end(), sortTopDown);

    for (std::size_t i = 0; i < mainStages.size(); ++i)
    {
        const QString label = (p.layoutType == CavernLayoutType::TwinParallel)
                                  ? QStringLiteral("主洞第%1级开挖").arg(i + 1)
                                  : QStringLiteral("第%1级开挖").arg(i + 1);
        namedInputs.push_back({mainStages[i].solid, label});
    }
    for (std::size_t i = 0; i < auxStages.size(); ++i)
    {
        namedInputs.push_back({auxStages[i].solid, QStringLiteral("副洞第%1级开挖").arg(i + 1)});
    }

    // Conformal multi-solid partition: surrounding rock + all excavation stages share exact faces!
    return makeConformalCompoundNamed(namedInputs, outSolidNames);
}

TopoDS_Shape TemplateGeometryBuilder::buildSlopeShape(const SlopeTemplateParams& p,
                                                      QString* errorMessage,
                                                      QHash<int, QString>* outSolidNames)
{
    if (outSolidNames)
        outSolidNames->clear();
    if (p.height <= kEps || p.topPlatform < 0.0 || p.benchWidth < 0.0 ||
        p.stageWidth <= kEps || p.toeExtension < 0.0 || p.baseHeight <= kEps ||
        p.length <= kEps || p.benchCount <= 0)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("边坡几何参数无效，请确保坡高、坡宽、底厚、厚度和级数为正值。");
        return TopoDS_Shape();
    }

    const QVector<QPointF> profile = buildSlopeProfile2D(p);
    TopoDS_Shape slopeSolid = makePrismFromProfileXZ(profile, 0.0, p.length);
    if (slopeSolid.IsNull())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法构建边坡断面实体。");
        return TopoDS_Shape();
    }

    if (!p.enableOverburden && !p.enableWeakLayer)
    {
        if (outSolidNames)
            outSolidNames->insert(1, QStringLiteral("边坡基岩"));
        return slopeSolid;
    }

    Bnd_Box box;
    BRepBndLib::Add(slopeSolid, box);
    double xMin = 0.0, yMin = 0.0, zMin = 0.0, xMax = 0.0, yMax = 0.0, zMax = 0.0;
    box.Get(xMin, yMin, zMin, xMax, yMax, zMax);
    const double diag = std::hypot(xMax - xMin, zMax - zMin) + 20.0;

    std::vector<TopoDS_Shape> cutFaces;
    const bool hasOb = p.enableOverburden && p.overburdenDepth > kEps &&
                       p.overburdenDepth < p.height + p.baseHeight - kEps;
    const double zOverburden = p.height - p.overburdenDepth;

    if (hasOb)
        cutFaces.push_back(makeHorizontalPlaneFace(xMin - 10.0, xMax + 10.0, yMin - 10.0, yMax + 10.0, zOverburden));

    const bool hasWeak = p.enableWeakLayer && p.weakThickness > kEps;
    const double dipRad = std::clamp(p.weakDipAngleDeg, 3.0, 82.0) * kPi / 180.0;
    const double toeX = p.topPlatform +
                        p.stageWidth * static_cast<double>(p.benchCount) +
                        p.benchWidth * static_cast<double>(qMax(0, p.benchCount - 1));
    const double zRef = std::clamp(p.weakToeElevation, -p.baseHeight * 0.8, p.height * 0.85);
    const double nx = std::sin(dipRad);
    const double nz = std::cos(dipRad);
    const double halfT = 0.5 * p.weakThickness;

    if (hasWeak)
    {
        cutFaces.push_back(makeInclinedPlaneFaceXZ(
            toeX + nx * halfT, zRef + nz * halfT, nx, nz, diag, yMin, yMax));
        cutFaces.push_back(makeInclinedPlaneFaceXZ(
            toeX - nx * halfT, zRef - nz * halfT, nx, nz, diag, yMin, yMax));
    }

    if (cutFaces.empty())
    {
        if (outSolidNames)
            outSolidNames->insert(1, QStringLiteral("边坡基岩"));
        return slopeSolid;
    }

    TopoDS_Shape result = splitSolidsByFaces(slopeSolid, cutFaces);
    if (outSolidNames && !result.IsNull())
    {
        TopTools_IndexedMapOfShape solids;
        TopExp::MapShapes(result, TopAbs_SOLID, solids);
        for (int i = 1; i <= solids.Extent(); ++i)
        {
            const gp_Pnt c = solidCentroid(solids(i));
            const double signedWeak = (c.X() - toeX) * nx + (c.Z() - zRef) * nz;
            if (hasWeak && std::abs(signedWeak) < halfT + 1.0e-3)
                outSolidNames->insert(i, QStringLiteral("软弱夹层"));
            else if (hasOb && c.Z() > zOverburden)
                outSolidNames->insert(i, QStringLiteral("覆盖层 / 强风化层"));
            else if (hasWeak && signedWeak > halfT)
                outSolidNames->insert(i, QStringLiteral("上部滑体"));
            else
                outSolidNames->insert(i, QStringLiteral("边坡基岩"));
        }
    }
    return result;
}

TopoDS_Shape TemplateGeometryBuilder::buildEarthRockfillDamShape(const EarthRockfillDamParams& p,
                                                                 QString* errorMessage,
                                                                 QHash<int, QString>* outSolidNames)
{
    if (p.height <= kEps || p.crestWidth <= kEps || p.upWidth <= kEps ||
        p.downWidth <= kEps || p.length <= kEps || p.layerCount <= 0)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("土石坝主尺寸与分层数必须大于 0。");
        return TopoDS_Shape();
    }

    const double totalWidth = p.upWidth + p.crestWidth + p.downWidth;
    const double layerH = p.height / static_cast<double>(p.layerCount);

    auto outerLeftAt = [&](double z) { return p.upWidth * z / p.height; };
    auto outerRightAt = [&](double z) { return totalWidth - p.downWidth * z / p.height; };
    auto layerTag = [&](const QString& base, int i) {
        return p.layerCount > 1 ? QStringLiteral("%1（第%2层）").arg(base).arg(i + 1) : base;
    };

    std::vector<NamedSolid> solids;
    double cutoffCenterX = p.upWidth + p.crestWidth * 0.5 + p.coreOffset;

    if (p.damType == EarthDamType::CoreWall)
    {
        if (p.coreTop <= kEps || p.coreBottom <= kEps || p.filterWidth <= kEps)
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("心墙与反滤层尺寸必须大于 0。");
            return TopoDS_Shape();
        }
        const double center = p.upWidth + p.crestWidth * 0.5 + p.coreOffset;
        cutoffCenterX = center;

        const double topLeftWithFilter = center - p.coreTop * 0.5 - p.filterWidth;
        const double topRightWithFilter = center + p.coreTop * 0.5 + p.filterWidth;
        const double botLeftWithFilter = center - p.coreBottom * 0.5 - p.filterWidth;
        const double botRightWithFilter = center + p.coreBottom * 0.5 + p.filterWidth;
        if (topLeftWithFilter <= p.upWidth + kEps || topRightWithFilter >= p.upWidth + p.crestWidth - kEps ||
            botLeftWithFilter <= kEps || botRightWithFilter >= totalWidth - kEps)
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("心墙与反滤层超出坝顶或坝底轮廓范围，请调小宽度或偏心距。");
            return TopoDS_Shape();
        }

        auto coreHalfAt = [&](double z) {
            return p.coreBottom * 0.5 + (p.coreTop - p.coreBottom) * 0.5 * z / p.height;
        };

        for (int i = 0; i < p.layerCount; ++i)
        {
            const double z0 = i * layerH;
            const double z1 = (i + 1) * layerH;
            const double oL0 = outerLeftAt(z0), oR0 = outerRightAt(z0);
            const double oL1 = outerLeftAt(z1), oR1 = outerRightAt(z1);
            const double h0 = coreHalfAt(z0), h1 = coreHalfAt(z1);
            const double cL0 = center - h0, cR0 = center + h0;
            const double cL1 = center - h1, cR1 = center + h1;

            appendBandSolidNamed(solids, layerTag(QStringLiteral("上游坝壳"), i),
                                 oL0, oR0, oL1, oR1, -1e12, cL0 - p.filterWidth, -1e12, cL1 - p.filterWidth, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("上游反滤层"), i),
                                 oL0, oR0, oL1, oR1, cL0 - p.filterWidth, cL0, cL1 - p.filterWidth, cL1, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("粘土心墙"), i),
                                 oL0, oR0, oL1, oR1, cL0, cR0, cL1, cR1, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("下游反滤层"), i),
                                 oL0, oR0, oL1, oR1, cR0, cR0 + p.filterWidth, cR1, cR1 + p.filterWidth, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("下游坝壳"), i),
                                 oL0, oR0, oL1, oR1, cR0 + p.filterWidth, 1e12, cR1 + p.filterWidth, 1e12, z0, z1, 0.0, p.length);
        }
    }
    else if (p.damType == EarthDamType::ConcreteFace)
    {
        const double slabW = std::clamp(p.faceSlabThick, 0.3, p.crestWidth * 0.35);
        const double cushionW = std::clamp(p.cushionWidth, 0.5, p.crestWidth * 0.55);
        const double mainSplitX = p.upWidth + p.crestWidth * 0.5;
        cutoffCenterX = slabW * 0.5;

        for (int i = 0; i < p.layerCount; ++i)
        {
            const double z0 = i * layerH;
            const double z1 = (i + 1) * layerH;
            const double oL0 = outerLeftAt(z0), oR0 = outerRightAt(z0);
            const double oL1 = outerLeftAt(z1), oR1 = outerRightAt(z1);

            appendBandSolidNamed(solids, layerTag(QStringLiteral("混凝土面板"), i),
                                 oL0, oR0, oL1, oR1, oL0, oL0 + slabW, oL1, oL1 + slabW, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("垫层过渡区"), i),
                                 oL0, oR0, oL1, oR1, oL0 + slabW, oL0 + slabW + cushionW,
                                 oL1 + slabW, oL1 + slabW + cushionW, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("主堆石区"), i),
                                 oL0, oR0, oL1, oR1, oL0 + slabW + cushionW, mainSplitX,
                                 oL1 + slabW + cushionW, mainSplitX, z0, z1, 0.0, p.length);
            appendBandSolidNamed(solids, layerTag(QStringLiteral("次堆石区"), i),
                                 oL0, oR0, oL1, oR1, mainSplitX, oR0, mainSplitX, oR1, z0, z1, 0.0, p.length);
        }
    }
    else // Homogeneous + downstream rockfill drainage toe
    {
        const double drainH = p.height * std::clamp(p.drainHeightRatio, 0.10, 0.45);
        const double drainCrestX = outerRightAt(drainH) - std::max(4.0, p.crestWidth * 0.5);
        cutoffCenterX = p.upWidth * 0.5;

        for (int i = 0; i < p.layerCount; ++i)
        {
            const double z0 = i * layerH;
            const double z1 = (i + 1) * layerH;
            const double oL0 = outerLeftAt(z0), oR0 = outerRightAt(z0);
            const double oL1 = outerLeftAt(z1), oR1 = outerRightAt(z1);

            if (z0 >= drainH - kEps)
            {
                appendBandSolidNamed(solids, layerTag(QStringLiteral("均质坝体"), i),
                                     oL0, oR0, oL1, oR1, -1e12, 1e12, -1e12, 1e12, z0, z1, 0.0, p.length);
            }
            else
            {
                const double zMid = qMin(z1, drainH);
                const double oRMid = outerRightAt(zMid);
                const double dL0 = drainCrestX - (drainH - z0) * 1.0;
                const double dLMid = drainCrestX - (drainH - zMid) * 1.0;
                appendBandSolidNamed(solids, layerTag(QStringLiteral("均质坝体"), i),
                                     oL0, oR0, outerLeftAt(zMid), oRMid,
                                     -1e12, dL0, -1e12, dLMid, z0, zMid, 0.0, p.length);
                appendBandSolidNamed(solids, QStringLiteral("下游排水棱体"),
                                     oL0, oR0, outerLeftAt(zMid), oRMid,
                                     dL0, 1e12, dLMid, 1e12, z0, zMid, 0.0, p.length);
                if (z1 > drainH + kEps)
                {
                    appendBandSolidNamed(solids, layerTag(QStringLiteral("均质坝体"), i),
                                         outerLeftAt(zMid), oRMid, oL1, oR1,
                                         -1e12, 1e12, -1e12, 1e12, zMid, z1, 0.0, p.length);
                }
            }
        }
    }

    // Optional foundation + cutoff wall
    if (p.enableFoundation && p.foundationDepth > kEps)
    {
        const double ext = qMax(0.0, p.foundationExtend);
        TopoDS_Shape foundBox = BRepPrimAPI_MakeBox(
            gp_Pnt(-ext, 0.0, -p.foundationDepth),
            gp_Pnt(totalWidth + ext, p.length, 0.0)).Shape();

        if (p.enableCutoffWall && p.cutoffThickness > kEps && p.cutoffDepth > kEps)
        {
            const double cwDepth = std::min(p.cutoffDepth, p.foundationDepth);
            const double halfT = 0.5 * p.cutoffThickness;
            const double cx = std::clamp(cutoffCenterX, halfT, totalWidth - halfT);
            TopoDS_Shape cutoffSolid = BRepPrimAPI_MakeBox(
                gp_Pnt(cx - halfT, 0.0, -cwDepth),
                gp_Pnt(cx + halfT, p.length, 0.0)).Shape();

            BRepAlgoAPI_Cut foundCut(foundBox, cutoffSolid);
            foundCut.SetFuzzyValue(kBopFuzzy);
            foundCut.Build();
            if (foundCut.IsDone() && !foundCut.HasErrors())
            {
                TopoDS_Shape cutFound = collectValidSolids(foundCut.Shape());
                if (!cutFound.IsNull())
                {
                    int foundParts = 0;
                    for (TopExp_Explorer exp(cutFound, TopAbs_SOLID); exp.More(); exp.Next())
                        ++foundParts;
                    for (TopExp_Explorer exp(cutFound, TopAbs_SOLID); exp.More(); exp.Next())
                    {
                        const QString fName = foundParts >= 2
                                                  ? (solidCentroid(exp.Current()).X() < cx
                                                         ? QStringLiteral("上游坝基")
                                                         : QStringLiteral("下游坝基"))
                                                  : QStringLiteral("坝基覆盖层");
                        solids.push_back({exp.Current(), fName});
                    }
                }
                solids.push_back({cutoffSolid, QStringLiteral("地基防渗墙")});
            }
            else
            {
                solids.push_back({foundBox, QStringLiteral("坝基覆盖层")});
            }
        }
        else
        {
            solids.push_back({foundBox, QStringLiteral("坝基覆盖层")});
        }
    }

    return makeConformalCompoundNamed(solids, outSolidNames);
}

TopoDS_Shape TemplateGeometryBuilder::buildGravityDamShape(const GravityDamParams& p,
                                                           QString* errorMessage,
                                                           QHash<int, QString>* outSolidNames)
{
    if (p.height <= kEps || p.crestWidth <= kEps || p.upstreamSlope < 0.0 ||
        p.downstreamSlope < 0.0 || p.length <= kEps || p.layerCount <= 0)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("重力坝尺寸与分层数无效。");
        return TopoDS_Shape();
    }

    // Build 2D section in XZ (at y = p.y)
    QVector<QPointF> section;
    double upBaseW = p.height * p.upstreamSlope;
    const double breakH = p.height * std::clamp(p.upstreamBreakRatio, 0.15, 0.85);
    if (p.enableUpstreamBreak && p.upstreamSlope > kEps)
    {
        upBaseW = breakH * p.upstreamSlope;
        const double downBaseW = p.height * p.downstreamSlope;
        section << QPointF(p.x, p.z)
                << QPointF(p.x + upBaseW, p.z + breakH)
                << QPointF(p.x + upBaseW, p.z + p.height)
                << QPointF(p.x + upBaseW + p.crestWidth, p.z + p.height)
                << QPointF(p.x + upBaseW + p.crestWidth + downBaseW, p.z);
    }
    else
    {
        const double downBaseW = p.height * p.downstreamSlope;
        section << QPointF(p.x, p.z)
                << QPointF(p.x + upBaseW, p.z + p.height)
                << QPointF(p.x + upBaseW + p.crestWidth, p.z + p.height)
                << QPointF(p.x + upBaseW + p.crestWidth + downBaseW, p.z);
    }

    TopoDS_Shape damSolid = makePrismFromProfileXZ(section, p.y, p.length);
    if (damSolid.IsNull())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法构建重力坝实体。");
        return TopoDS_Shape();
    }

    const double baseW = section.last().x() - p.x;

    // Optional arched drainage & grouting gallery near upstream heel
    if (p.enableGallery && p.galleryWidth > kEps && p.galleryHeight > kEps)
    {
        const double gW = std::clamp(p.galleryWidth, 1.0, baseW * 0.25);
        const double gH = std::clamp(p.galleryHeight, 1.5, p.height * 0.25);
        const double gArch = std::min(gW * 0.35, gH * 0.35);
        const double gWall = std::max(gH - gArch, gH * 0.5);
        const double gCenterX = p.x + upBaseW + std::max(gW * 1.1, baseW * 0.14);
        const double gBaseZ = p.z + std::max(2.5, p.height * 0.08);

        TopoDS_Face gFace = buildCavernSectionFaceXZ(
            CavernSectionType::ArchWall, gCenterX, gW, gWall, gArch, 0.0, 0.0);
        if (!gFace.IsNull())
        {
            gp_Trsf tr;
            tr.SetTranslation(gp_Vec(0.0, p.y - 1.0, gBaseZ));
            TopoDS_Shape gFaceMoved = BRepBuilderAPI_Transform(gFace, tr, Standard_True).Shape();
            TopoDS_Shape galleryVoid =
                BRepPrimAPI_MakePrism(gFaceMoved, gp_Vec(0.0, p.length + 2.0, 0.0)).Shape();

            BRepAlgoAPI_Cut cut(damSolid, galleryVoid);
            cut.SetFuzzyValue(kBopFuzzy);
            cut.Build();
            if (cut.IsDone() && !cut.HasErrors())
            {
                TopoDS_Shape cutDam = collectValidSolids(cut.Shape());
                if (!cutDam.IsNull())
                    damSolid = cutDam;
            }
        }
    }

    // Slice horizontally into concrete lifts
    TopoDS_Shape stagedDam = damSolid;
    if (p.layerCount > 1)
    {
        std::vector<TopoDS_Shape> cutPlanes;
        for (int i = 1; i < p.layerCount; ++i)
        {
            const double zCut = p.z + p.height * static_cast<double>(i) / static_cast<double>(p.layerCount);
            cutPlanes.push_back(makeHorizontalPlaneFace(
                p.x - 10.0, p.x + baseW + 10.0, p.y - 10.0, p.y + p.length + 10.0, zCut));
        }
        stagedDam = splitSolidsByFaces(damSolid, cutPlanes);
    }

    std::vector<std::pair<double, TopoDS_Shape>> lifts;
    for (TopExp_Explorer exp(stagedDam, TopAbs_SOLID); exp.More(); exp.Next())
    {
        if (solidVolume(exp.Current()) > kMinSolidVolume)
            lifts.push_back({solidCentroid(exp.Current()).Z(), exp.Current()});
    }
    std::sort(lifts.begin(), lifts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    std::vector<NamedSolid> parts;
    for (std::size_t i = 0; i < lifts.size(); ++i)
    {
        const QString liftName = lifts.size() > 1
                                     ? QStringLiteral("坝体第%1浇筑层").arg(i + 1)
                                     : QStringLiteral("混凝土坝体");
        parts.push_back({lifts[i].second, liftName});
    }

    if (p.enableFoundation && p.foundationDepth > kEps)
    {
        const double upExt = qMax(0.0, p.foundationUpExtend);
        const double dnExt = qMax(0.0, p.foundationDownExtend);
        TopoDS_Shape found = BRepPrimAPI_MakeBox(
            gp_Pnt(p.x - upExt, p.y, p.z - p.foundationDepth),
            gp_Pnt(p.x + baseW + dnExt, p.y + p.length, p.z)).Shape();
        parts.push_back({found, QStringLiteral("坝基岩体")});
    }

    return makeConformalCompoundNamed(parts, outSolidNames);
}

TopoDS_Shape TemplateGeometryBuilder::buildSeepageShape(const SeepageTemplateParams& p,
                                                        QString* errorMessage,
                                                        QHash<int, QString>* outSolidNames)
{
    if (outSolidNames)
        outSolidNames->clear();
    if (p.length <= kEps || p.depth <= kEps || p.thickness <= kEps)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("渗流模型总长、深度和厚度必须大于 0。");
        return TopoDS_Shape();
    }

    std::vector<NamedSolid> parts;

    if (p.seepageType == SeepageTemplateType::CutoffFoundation)
    {
        const double cwT = std::clamp(p.cutoffThickness, 0.3, p.length * 0.15);
        const double cwD = std::clamp(p.cutoffDepth, 1.0, p.depth);
        const double cwX = std::clamp(p.length * p.cutoffPosRatio, cwT + 2.0, p.length - cwT - 2.0);
        const double halfT = 0.5 * cwT;

        TopoDS_Shape domainBox = BRepPrimAPI_MakeBox(
            gp_Pnt(0.0, 0.0, -p.depth), gp_Pnt(p.length, p.thickness, 0.0)).Shape();
        TopoDS_Shape cutoffSolid = BRepPrimAPI_MakeBox(
            gp_Pnt(cwX - halfT, 0.0, -cwD), gp_Pnt(cwX + halfT, p.thickness, 0.0)).Shape();

        TopoDS_Shape cutDomain = domainBox;
        {
            BRepAlgoAPI_Cut cut(cutDomain, cutoffSolid);
            cut.SetFuzzyValue(kBopFuzzy);
            cut.Build();
            if (cut.IsDone() && !cut.HasErrors())
            {
                TopoDS_Shape res = collectValidSolids(cut.Shape());
                if (!res.IsNull())
                    cutDomain = res;
            }
        }

        TopoDS_Shape drainSolid;
        const bool hasDrain = p.enableDrainBlanket && p.drainLength > kEps && p.drainThickness > kEps;
        if (hasDrain)
        {
            const double dLen = std::clamp(p.drainLength, 2.0, p.length - (cwX + halfT) - 2.0);
            const double dThick = std::clamp(p.drainThickness, 0.5, p.depth * 0.25);
            if (dLen > 1.0)
            {
                drainSolid = BRepPrimAPI_MakeBox(
                    gp_Pnt(p.length - dLen, 0.0, -dThick), gp_Pnt(p.length, p.thickness, 0.0)).Shape();
                BRepAlgoAPI_Cut cutD(cutDomain, drainSolid);
                cutD.SetFuzzyValue(kBopFuzzy);
                cutD.Build();
                if (cutD.IsDone() && !cutD.HasErrors())
                {
                    TopoDS_Shape res = collectValidSolids(cutD.Shape());
                    if (!res.IsNull())
                        cutDomain = res;
                }
            }
        }

        const bool hasTwoLayer = p.enableTwoLayer && p.upperLayerDepth > 1.0 && p.upperLayerDepth < p.depth - 1.0;
        const double zSplit = -p.upperLayerDepth;
        if (hasTwoLayer)
        {
            TopoDS_Face plane = makeHorizontalPlaneFace(-10.0, p.length + 10.0, -10.0, p.thickness + 10.0, zSplit);
            cutDomain = splitSolidsByFaces(cutDomain, {plane});
        }

        for (TopExp_Explorer exp(cutDomain, TopAbs_SOLID); exp.More(); exp.Next())
        {
            if (solidVolume(exp.Current()) <= kMinSolidVolume)
                continue;
            const gp_Pnt c = solidCentroid(exp.Current());
            QString zName;
            if (hasTwoLayer)
                zName = (c.Z() > zSplit) ? QStringLiteral("上层强透水基") : QStringLiteral("下层弱透水基");
            else
                zName = (c.X() < cwX) ? QStringLiteral("上游透水坝基") : QStringLiteral("下游透水坝基");
            parts.push_back({exp.Current(), zName});
        }
        parts.push_back({cutoffSolid, QStringLiteral("地基防渗墙")});
        if (!drainSolid.IsNull())
            parts.push_back({drainSolid, QStringLiteral("下游排水褥垫")});
    }
    else if (p.seepageType == SeepageTemplateType::ExcavationPit)
    {
        const double pitW = std::clamp(p.pitWidth, 4.0, p.length * 0.65);
        const double pitD = std::clamp(p.pitDepth, 2.0, p.depth * 0.65);
        const double sideM = 0.5 * (p.length - pitW);
        const double cwT = std::clamp(p.cutoffThickness, 0.4, sideM * 0.35);
        const double cwD = std::clamp(std::max(p.cutoffDepth, pitD + 3.0), pitD + 2.0, p.depth);

        TopoDS_Shape soilBox = BRepPrimAPI_MakeBox(
            gp_Pnt(0.0, 0.0, -p.depth), gp_Pnt(p.length, p.thickness, 0.0)).Shape();
        TopoDS_Shape pitVoid = BRepPrimAPI_MakeBox(
            gp_Pnt(sideM, -1.0, -pitD), gp_Pnt(sideM + pitW, p.thickness + 1.0, 1.0)).Shape();
        TopoDS_Shape leftWall = BRepPrimAPI_MakeBox(
            gp_Pnt(sideM - cwT, 0.0, -cwD), gp_Pnt(sideM, p.thickness, 0.0)).Shape();
        TopoDS_Shape rightWall = BRepPrimAPI_MakeBox(
            gp_Pnt(sideM + pitW, 0.0, -cwD), gp_Pnt(sideM + pitW + cwT, p.thickness, 0.0)).Shape();

        TopoDS_Shape cutSoil = soilBox;
        for (const auto& tool : {pitVoid, leftWall, rightWall})
        {
            BRepAlgoAPI_Cut cut(cutSoil, tool);
            cut.SetFuzzyValue(kBopFuzzy);
            cut.Build();
            if (cut.IsDone() && !cut.HasErrors())
            {
                TopoDS_Shape res = collectValidSolids(cut.Shape());
                if (!res.IsNull())
                    cutSoil = res;
            }
        }

        const bool hasTwoLayer = p.enableTwoLayer && p.upperLayerDepth > 1.0 && p.upperLayerDepth < p.depth - 1.0;
        const double zSplit = -p.upperLayerDepth;
        if (hasTwoLayer)
        {
            TopoDS_Face plane = makeHorizontalPlaneFace(-10.0, p.length + 10.0, -10.0, p.thickness + 10.0, zSplit);
            cutSoil = splitSolidsByFaces(cutSoil, {plane});
        }

        for (TopExp_Explorer exp(cutSoil, TopAbs_SOLID); exp.More(); exp.Next())
        {
            if (solidVolume(exp.Current()) <= kMinSolidVolume)
                continue;
            const gp_Pnt c = solidCentroid(exp.Current());
            QString sName;
            if (hasTwoLayer)
                sName = (c.Z() > zSplit) ? QStringLiteral("上层透水土层") : QStringLiteral("下层弱透水层");
            else
                sName = QStringLiteral("基坑土体");
            parts.push_back({exp.Current(), sName});
        }
        parts.push_back({leftWall, QStringLiteral("左侧止水帷幕")});
        parts.push_back({rightWall, QStringLiteral("右侧止水帷幕")});
    }
    else // DrainageCurtain: rock foundation + upstream grout curtain + downstream vertical drainage holes
    {
        const double cwT = std::clamp(p.cutoffThickness, 0.4, p.length * 0.12);
        const double cwD = std::clamp(p.cutoffDepth, 2.0, p.depth);
        const double cwX = std::clamp(p.length * p.cutoffPosRatio, cwT + 3.0, p.length * 0.60);
        const double halfT = 0.5 * cwT;

        TopoDS_Shape rockBox = BRepPrimAPI_MakeBox(
            gp_Pnt(0.0, 0.0, -p.depth), gp_Pnt(p.length, p.thickness, 0.0)).Shape();
        TopoDS_Shape groutCurtain = BRepPrimAPI_MakeBox(
            gp_Pnt(cwX - halfT, 0.0, -cwD), gp_Pnt(cwX + halfT, p.thickness, 0.0)).Shape();

        TopoDS_Shape cutRock = rockBox;
        {
            BRepAlgoAPI_Cut cut(cutRock, groutCurtain);
            cut.SetFuzzyValue(kBopFuzzy);
            cut.Build();
            if (cut.IsDone() && !cut.HasErrors())
            {
                TopoDS_Shape res = collectValidSolids(cut.Shape());
                if (!res.IsNull())
                    cutRock = res;
            }
        }

        // Cut vertical cylindrical drainage holes downstream of grout curtain
        const int nHoles = qBound(1, p.drainHoleCount, 12);
        const double holeR = std::clamp(p.drainHoleRadius, 0.25, std::min(p.thickness / (nHoles * 3.0), 2.5));
        const double holeD = std::clamp(p.drainHoleDepth, 2.0, p.depth - 1.5);
        const double holeX = std::min(p.length - holeR - 3.0, cwX + halfT + std::max(5.0, p.length * 0.12));

        for (int i = 0; i < nHoles; ++i)
        {
            const double hy = p.thickness * (static_cast<double>(i) + 0.5) / static_cast<double>(nHoles);
            gp_Ax2 cylAx(gp_Pnt(holeX, hy, -holeD), gp_Dir(0.0, 0.0, 1.0));
            TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(cylAx, holeR, holeD + 1.0).Shape();
            BRepAlgoAPI_Cut cutH(cutRock, cyl);
            cutH.SetFuzzyValue(kBopFuzzy);
            cutH.Build();
            if (cutH.IsDone() && !cutH.HasErrors())
            {
                TopoDS_Shape res = collectValidSolids(cutH.Shape());
                if (!res.IsNull())
                    cutRock = res;
            }
        }

        const bool hasTwoLayer = p.enableTwoLayer && p.upperLayerDepth > 1.0 && p.upperLayerDepth < p.depth - 1.0;
        const double zSplit = -p.upperLayerDepth;
        if (hasTwoLayer)
        {
            TopoDS_Face plane = makeHorizontalPlaneFace(-10.0, p.length + 10.0, -10.0, p.thickness + 10.0, zSplit);
            cutRock = splitSolidsByFaces(cutRock, {plane});
        }

        for (TopExp_Explorer exp(cutRock, TopAbs_SOLID); exp.More(); exp.Next())
        {
            if (solidVolume(exp.Current()) <= kMinSolidVolume)
                continue;
            const gp_Pnt c = solidCentroid(exp.Current());
            const QString rName = hasTwoLayer
                                      ? ((c.Z() > zSplit) ? QStringLiteral("表层裂隙岩体") : QStringLiteral("深部微透水岩体"))
                                      : QStringLiteral("坝基岩体");
            parts.push_back({exp.Current(), rName});
        }
        parts.push_back({groutCurtain, QStringLiteral("防渗灌浆帷幕")});
    }

    return makeConformalCompoundNamed(parts, outSolidNames);
}

// ===================== Rich Recreation Entrypoints =====================

bool TemplateGeometryBuilder::recreateCavern(const QString& uuid, const QString& name,
                                             const CavernTemplateParams& params,
                                             QString* errorMessage)
{
    QHash<int, QString> solidNames;
    TopoDS_Shape shape = buildCavernShape(params, errorMessage, &solidNames);
    if (shape.IsNull())
        return false;
    registerShape(uuid, name, new TopoDS_Shape(shape));
    if (auto* doc = GeomManager::CadDocument::getInstance())
    {
        if (auto* body = doc->getGeomShapeObject(uuid))
            body->setSolidNames(solidNames);
    }
    return true;
}

bool TemplateGeometryBuilder::recreateCavernLinked(const QString& uuid, const QString& name,
                                                   const QString& targetUuid,
                                                   const CavernTemplateParams& params,
                                                   double posX, double posY, double posZ,
                                                   QString* errorMessage,
                                                   int* outFaceCount)
{
    auto* doc = GeomManager::CadDocument::getInstance();
    if (!doc || !doc->getGeomShapeObject(targetUuid))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("未找到目标地质体。");
        return false;
    }

    TopoDS_Shape voidSolid = buildCavernExcavationVoid(params, errorMessage);
    if (voidSolid.IsNull())
        return false;

    Bnd_Box b;
    BRepBndLib::Add(voidSolid, b);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    b.Get(xmin, ymin, zmin, xmax, ymax, zmax);

    gp_Trsf trsf;
    trsf.SetTranslation(gp_Vec(posX - 0.5 * (xmin + xmax), posY - 0.5 * (ymin + ymax), posZ - zmin));
    TopoDS_Shape placedVoid = BRepBuilderAPI_Transform(voidSolid, trsf, Standard_True).Shape();

    TopoDS_Shape cutGeology;
    QVector<int> newFaceIndices;
    QString err;
    if (!BooleanBuilder::excavateFromGeology(targetUuid, placedVoid, cutGeology, newFaceIndices, err))
    {
        if (errorMessage)
            *errorMessage = err;
        return false;
    }

    CadBody* targetBody = doc->getGeomShapeObject(targetUuid);
    const QString targetName = targetBody ? targetBody->getName() : QStringLiteral("地质体");
    registerShape(targetUuid, targetName, new TopoDS_Shape(cutGeology));
    if (auto* body = doc->getGeomShapeObject(targetUuid))
        body->addFaceGroup({QStringLiteral("洞室开挖面组"), QStringLiteral("Excavation"), newFaceIndices});
    GeometryDisplayManager::removeTerrainPreview(targetUuid);

    registerShape(uuid, name, new TopoDS_Shape(placedVoid));
    if (auto* voidBody = doc->getGeomShapeObject(uuid))
    {
        voidBody->setDisplayColor(QColor(242, 140, 38, 102));
        if (auto surfActor = voidBody->getSurfActor())
        {
            surfActor->GetProperty()->SetColor(0.95, 0.55, 0.15);
            surfActor->GetProperty()->SetOpacity(0.4);
        }
    }
    if (outFaceCount)
        *outFaceCount = newFaceIndices.size();
    return true;
}

bool TemplateGeometryBuilder::recreateSlope(const QString& uuid, const QString& name,
                                            const SlopeTemplateParams& params,
                                            QString* errorMessage)
{
    QHash<int, QString> solidNames;
    TopoDS_Shape shape = buildSlopeShape(params, errorMessage, &solidNames);
    if (shape.IsNull())
        return false;
    registerShape(uuid, name, new TopoDS_Shape(shape));
    if (auto* doc = GeomManager::CadDocument::getInstance())
    {
        if (auto* body = doc->getGeomShapeObject(uuid))
            body->setSolidNames(solidNames);
    }
    return true;
}

bool TemplateGeometryBuilder::recreateSlopeLinked(const QString& uuid, const QString& name,
                                                  const QString& targetUuid,
                                                  const SlopeTemplateParams& params,
                                                  double posX, double posY, double posZ,
                                                  QString* errorMessage,
                                                  int* outFaceCount)
{
    auto* doc = GeomManager::CadDocument::getInstance();
    if (!doc || !doc->getGeomShapeObject(targetUuid))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("未找到目标地质体。");
        return false;
    }

    const QVector<QPointF> profile = buildSlopeProfile2D(params);
    TopoDS_Shape slopeSolid = makePrismFromProfileXZ(profile, 0.0, params.length);
    if (slopeSolid.IsNull())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法构建边坡开挖体实体。");
        return false;
    }

    gp_Trsf trsf;
    trsf.SetTranslation(gp_Vec(posX, posY - params.length * 0.5, posZ));
    TopoDS_Shape placedSlope = BRepBuilderAPI_Transform(slopeSolid, trsf, Standard_True).Shape();

    TopoDS_Shape cutGeology;
    QVector<int> newFaceIndices;
    QString err;
    if (!BooleanBuilder::excavateFromGeology(targetUuid, placedSlope, cutGeology, newFaceIndices, err))
    {
        if (errorMessage)
            *errorMessage = err;
        return false;
    }

    CadBody* targetBody = doc->getGeomShapeObject(targetUuid);
    const QString targetName = targetBody ? targetBody->getName() : QStringLiteral("地质体");
    registerShape(targetUuid, targetName, new TopoDS_Shape(cutGeology));
    if (auto* body = doc->getGeomShapeObject(targetUuid))
        body->addFaceGroup({QStringLiteral("边坡开挖面组"), QStringLiteral("Excavation"), newFaceIndices});
    GeometryDisplayManager::removeTerrainPreview(targetUuid);

    registerShape(uuid, name, new TopoDS_Shape(placedSlope));
    if (auto* voidBody = doc->getGeomShapeObject(uuid))
    {
        voidBody->setDisplayColor(QColor(51, 178, 217, 102));
        if (auto surfActor = voidBody->getSurfActor())
        {
            surfActor->GetProperty()->SetColor(0.2, 0.7, 0.85);
            surfActor->GetProperty()->SetOpacity(0.4);
        }
    }
    if (outFaceCount)
        *outFaceCount = newFaceIndices.size();
    return true;
}

bool TemplateGeometryBuilder::recreateEarthRockfillDam(const QString& uuid, const QString& name,
                                                       const EarthRockfillDamParams& params,
                                                       QString* errorMessage)
{
    QHash<int, QString> solidNames;
    TopoDS_Shape shape = buildEarthRockfillDamShape(params, errorMessage, &solidNames);
    if (shape.IsNull())
        return false;
    registerShape(uuid, name, new TopoDS_Shape(shape));
    if (auto* doc = GeomManager::CadDocument::getInstance())
    {
        if (auto* body = doc->getGeomShapeObject(uuid))
            body->setSolidNames(solidNames);
    }
    return true;
}

bool TemplateGeometryBuilder::recreateEarthRockfillDamLinked(const QString& uuid, const QString& name,
                                                             const QString& targetUuid,
                                                             const EarthRockfillDamParams& params,
                                                             double posX, double posY, double posZ,
                                                             QString* errorMessage,
                                                             int* outFaceCount)
{
    if (params.height <= kEps || params.crestWidth <= kEps || params.upWidth <= kEps ||
        params.downWidth <= kEps || params.length <= kEps)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("大坝尺寸必须大于 0。");
        return false;
    }
    auto* doc = GeomManager::CadDocument::getInstance();
    if (!doc || !doc->getGeomShapeObject(targetUuid))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("未找到目标地质体。");
        return false;
    }

    const double bottomW = params.upWidth + params.crestWidth + params.downWidth;
    QVector<QPointF> profile;
    profile << QPointF(0.0, 0.0)
            << QPointF(bottomW, 0.0)
            << QPointF(params.upWidth + params.crestWidth, params.height)
            << QPointF(params.upWidth, params.height);
    TopoDS_Shape rawDam = makePrismFromProfileXZ(profile, 0.0, params.length);
    if (rawDam.IsNull())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法构建大坝基础实体。");
        return false;
    }

    gp_Trsf trsf;
    trsf.SetTranslation(gp_Vec(posX - bottomW * 0.5, posY - params.length * 0.5, posZ));
    TopoDS_Shape placedDam = BRepBuilderAPI_Transform(rawDam, trsf, Standard_True).Shape();

    TopoDS_Shape fittedDam;
    QVector<int> contactFaces;
    QString err;
    if (!BooleanBuilder::fitDamToValley(targetUuid, placedDam, fittedDam, contactFaces, err))
    {
        if (errorMessage)
            *errorMessage = err;
        return false;
    }

    registerShape(uuid, name, new TopoDS_Shape(fittedDam));
    if (auto* body = doc->getGeomShapeObject(uuid))
        body->addFaceGroup({QStringLiteral("土石坝基底接触面组"), QStringLiteral("Contact"), contactFaces});
    if (outFaceCount)
        *outFaceCount = contactFaces.size();
    return true;
}

bool TemplateGeometryBuilder::recreateGravityDam(const QString& uuid, const QString& name,
                                                 const GravityDamParams& params,
                                                 QString* errorMessage)
{
    QHash<int, QString> solidNames;
    TopoDS_Shape shape = buildGravityDamShape(params, errorMessage, &solidNames);
    if (shape.IsNull())
        return false;
    registerShape(uuid, name, new TopoDS_Shape(shape));
    if (auto* doc = GeomManager::CadDocument::getInstance())
    {
        if (auto* body = doc->getGeomShapeObject(uuid))
            body->setSolidNames(solidNames);
    }
    return true;
}

bool TemplateGeometryBuilder::recreateSeepage(const QString& uuid, const QString& name,
                                              const SeepageTemplateParams& params,
                                              QString* errorMessage)
{
    QHash<int, QString> solidNames;
    TopoDS_Shape shape = buildSeepageShape(params, errorMessage, &solidNames);
    if (shape.IsNull())
        return false;
    registerShape(uuid, name, new TopoDS_Shape(shape));
    if (auto* doc = GeomManager::CadDocument::getInstance())
    {
        if (auto* body = doc->getGeomShapeObject(uuid))
            body->setSolidNames(solidNames);
    }
    return true;
}

bool TemplateGeometryBuilder::recreateGravityDamLinked(const QString& uuid, const QString& name,
                                                       const QString& targetUuid,
                                                       const GravityDamParams& params,
                                                       double posX, double posY, double posZ,
                                                       QString* errorMessage,
                                                       int* outFaceCount)
{
    if (params.height <= kEps || params.crestWidth <= kEps || params.length <= kEps)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("重力坝尺寸必须大于 0。");
        return false;
    }
    auto* doc = GeomManager::CadDocument::getInstance();
    if (!doc || !doc->getGeomShapeObject(targetUuid))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("未找到目标地质体。");
        return false;
    }

    GravityDamParams bodyOnly = params;
    bodyOnly.layerCount = 1;
    bodyOnly.enableFoundation = false;
    bodyOnly.x = 0.0;
    bodyOnly.y = 0.0;
    bodyOnly.z = 0.0;

    TopoDS_Shape rawDam = buildGravityDamShape(bodyOnly, errorMessage);
    if (rawDam.IsNull())
        return false;

    Bnd_Box b;
    BRepBndLib::Add(rawDam, b);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    b.Get(xmin, ymin, zmin, xmax, ymax, zmax);

    gp_Trsf trsf;
    trsf.SetTranslation(gp_Vec(posX - 0.5 * (xmin + xmax), posY - 0.5 * (ymin + ymax), posZ - zmin));
    TopoDS_Shape placedDam = BRepBuilderAPI_Transform(rawDam, trsf, Standard_True).Shape();

    TopoDS_Shape fittedDam;
    QVector<int> contactFaces;
    QString err;
    if (!BooleanBuilder::fitDamToValley(targetUuid, placedDam, fittedDam, contactFaces, err))
    {
        if (errorMessage)
            *errorMessage = err;
        return false;
    }

    registerShape(uuid, name, new TopoDS_Shape(fittedDam));
    if (auto* body = doc->getGeomShapeObject(uuid))
        body->addFaceGroup({QStringLiteral("重力坝基底接触面组"), QStringLiteral("Contact"), contactFaces});
    if (outFaceCount)
        *outFaceCount = contactFaces.size();
    return true;
}

// ===================== Legacy Overloads =====================

bool TemplateGeometryBuilder::recreateGravityDam(const QString& uuid, const QString& name,
                                                 double height, double crestWidth, double upSlope,
                                                 double downSlope, double length, int layerCount,
                                                 double x, double y, double z)
{
    GravityDamParams p;
    p.height = height;
    p.crestWidth = crestWidth;
    p.upstreamSlope = upSlope;
    p.downstreamSlope = downSlope;
    p.length = length;
    p.layerCount = layerCount;
    p.x = x;
    p.y = y;
    p.z = z;
    return recreateGravityDam(uuid, name, p);
}

bool TemplateGeometryBuilder::recreateEarthRockfillDam(const QString& uuid, const QString& name,
                                                       double height, double crestWidth,
                                                       double upSlope, double downSlope,
                                                       double length, int layerCount,
                                                       double coreTop, double coreBottom,
                                                       double filter, double coreOffset)
{
    EarthRockfillDamParams p;
    p.damType = EarthDamType::CoreWall;
    p.height = height;
    p.crestWidth = crestWidth;
    p.upWidth = upSlope;
    p.downWidth = downSlope;
    p.length = length;
    p.layerCount = layerCount;
    p.coreTop = coreTop;
    p.coreBottom = coreBottom;
    p.filterWidth = filter;
    p.coreOffset = coreOffset;
    return recreateEarthRockfillDam(uuid, name, p);
}

bool TemplateGeometryBuilder::recreateSlopeTemplate(const QString& uuid, const QString& name,
                                                    double height, double benchWidth,
                                                    double slope, double length, int benchCount,
                                                    double top, double toe, double baseH)
{
    SlopeTemplateParams p;
    p.height = height;
    p.benchWidth = benchWidth;
    p.stageWidth = slope;
    p.length = length;
    p.benchCount = benchCount;
    p.topPlatform = top;
    p.toeExtension = toe;
    p.baseHeight = baseH;
    return recreateSlope(uuid, name, p);
}

bool TemplateGeometryBuilder::recreateCavernTemplate(const QString& uuid, const QString& name,
                                                     double span, double wallH, double archH,
                                                     double length, double stage,
                                                     double sideRock, double topRock,
                                                     double bottomRock)
{
    CavernTemplateParams p;
    p.span = span;
    p.wallHeight = wallH;
    p.archHeight = archH;
    p.length = length;
    p.stageCount = qMax(1, qRound(stage));
    p.sideRock = sideRock;
    p.topRock = topRock;
    p.bottomRock = bottomRock;
    return recreateCavern(uuid, name, p);
}

bool TemplateGeometryBuilder::recreateSlopeTemplateLinked(
    const QString& uuid, const QString& name, const QString& targetUuid,
    double height, double benchWidth, double slope, double length,
    int benchCount, double top, double toe, double baseH,
    double posX, double posY, double posZ)
{
    SlopeTemplateParams p;
    p.height = height;
    p.benchWidth = benchWidth;
    p.stageWidth = slope;
    p.length = length;
    p.benchCount = benchCount;
    p.topPlatform = top;
    p.toeExtension = toe;
    p.baseHeight = baseH;
    return recreateSlopeLinked(uuid, name, targetUuid, p, posX, posY, posZ);
}

bool TemplateGeometryBuilder::recreateCavernTemplateLinked(
    const QString& uuid, const QString& name, const QString& targetUuid,
    double span, double wallH, double archH, double length,
    double posX, double posY, double posZ)
{
    CavernTemplateParams p;
    p.span = span;
    p.wallHeight = wallH;
    p.archHeight = archH;
    p.length = length;
    return recreateCavernLinked(uuid, name, targetUuid, p, posX, posY, posZ);
}

bool TemplateGeometryBuilder::recreateEarthRockfillDamLinked(
    const QString& uuid, const QString& name, const QString& targetUuid,
    double height, double crestWidth, double upSlope, double downSlope,
    double length, double posX, double posY, double posZ)
{
    EarthRockfillDamParams p;
    p.height = height;
    p.crestWidth = crestWidth;
    p.upWidth = upSlope;
    p.downWidth = downSlope;
    p.length = length;
    return recreateEarthRockfillDamLinked(uuid, name, targetUuid, p, posX, posY, posZ);
}

bool TemplateGeometryBuilder::recreateGravityDamLinked(
    const QString& uuid, const QString& name, const QString& targetUuid,
    double height, double crestWidth, double upSlope, double downSlope,
    double length, double posX, double posY, double posZ)
{
    GravityDamParams p;
    p.height = height;
    p.crestWidth = crestWidth;
    p.upstreamSlope = upSlope;
    p.downstreamSlope = downSlope;
    p.length = length;
    return recreateGravityDamLinked(uuid, name, targetUuid, p, posX, posY, posZ);
}

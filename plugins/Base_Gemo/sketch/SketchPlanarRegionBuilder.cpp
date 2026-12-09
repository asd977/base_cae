#include "SketchPlanarRegionBuilder.h"
#include "SketchShapeBuilder.h"
#include "../builders/OccPlanarFaceBuilder.h"

#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <exception>

namespace GeometrySketch
{
namespace
{
gp_Pln planeFromSettings(const PlaneSettings& settings)
{
    const gp_Pnt origin = toWorldPoint(settings, 0.0, 0.0);
    const gp_Vec vx(origin, toWorldPoint(settings, 1.0, 0.0));
    const gp_Vec vy(origin, toWorldPoint(settings, 0.0, 1.0));
    return gp_Pln(gp_Ax3(origin, gp_Dir(vx.Crossed(vy)), gp_Dir(vx)));
}
} // namespace

PlanarRegionReport SketchPlanarRegionBuilder::build(const std::vector<SketchDocument>& docs,
                                                    const PlaneSettings& settings)
{
    PlanarRegionReport report;
    report.sourceObjects = static_cast<int>(docs.size());
    try
    {
        PlaneSettings curveSettings = settings;
        curveSettings.outputMode = OutputMode::Curve;

        BRep_Builder builder;
        TopoDS_Compound edgeCompound;
        builder.MakeCompound(edgeCompound);

        for (const SketchDocument& d : docs)
        {
            if (!d.isRenderable() || d.isConstruction())
                continue;
            const ShapeBuildResult result = SketchShapeBuilder::build(d, curveSettings);
            if (!result.ok || result.shape.IsNull())
            {
                ++report.ignoredOpenCurves;
                continue;
            }
            int docEdges = 0;
            for (TopExp_Explorer exp(result.shape, TopAbs_EDGE); exp.More(); exp.Next())
            {
                builder.Add(edgeCompound, exp.Current());
                ++docEdges;
                ++report.sourceSegments;
            }
            if (docEdges == 0)
                ++report.ignoredOpenCurves;
        }

        if (report.sourceSegments == 0)
        {
            report.error = QStringLiteral("选中对象未形成可建面的闭合曲线或线网。");
            return report;
        }

        const OccPlanarFaceBuilder::Result built =
            OccPlanarFaceBuilder::build(edgeCompound, planeFromSettings(settings));
        report.faces = static_cast<int>(built.faces.size());
        report.invalidFaces = built.invalidFaces;
        report.danglingSegments = built.danglingEdges;
        report.duplicateSegments = built.mergedOrDuplicateEdges;
        report.splitIntersections = std::max(0, built.splitEdges - built.inputEdges);

        if (!built.error.isEmpty())
        {
            report.error = built.error;
            return report;
        }
        if (built.faces.empty())
        {
            report.error = QStringLiteral(
                "未找到有效闭合区域。请检查外边界端点、缺口和重叠线，不能按外接矩形自动补面。");
            return report;
        }

        report.shape = OccPlanarFaceBuilder::facesToShape(built.faces);
    }
    catch (const Standard_Failure& e)
    {
        const char* msg = e.GetMessageString();
        report.error = QStringLiteral("OCC 构面失败：%1")
                           .arg(msg ? QString::fromLocal8Bit(msg) : QStringLiteral("未知错误"));
    }
    catch (const std::exception& e)
    {
        report.error = QStringLiteral("构面失败：%1").arg(QString::fromLocal8Bit(e.what()));
    }
    return report;
}
} // namespace GeometrySketch

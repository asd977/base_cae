#include "ModifyBuilder.h"

#include "GeometryBuildUtils.h"

#include <BOPAlgo_MakerVolume.hxx>
#include <BOPAlgo_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepTools.hxx>
#include <Precision.hxx>
#include <ShapeFix_Solid.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Face.hxx>

#include <QObject>
#include <QSet>
#include <CadBody.h>

#include <algorithm>
#include <cmath>

using namespace GeometryBuildUtils;

namespace
{
constexpr Standard_Real kModifyFuzzyValue = 1.0e-7;

bool validResult(const TopoDS_Shape& shape)
{
    if (shape.IsNull())
        return false;
    try
    {
        TopTools_IndexedMapOfShape vertices;
        TopExp::MapShapes(shape, TopAbs_VERTEX, vertices);
        return vertices.Extent() > 0;
    }
    catch (...)
    {
        return false;
    }
}

void cleanResult(TopoDS_Shape& shape)
{
    if (shape.IsNull())
        return;
    try
    {
        BRepTools::Clean(shape);
    }
    catch (...)
    {
    }
}

QVector<TopoDS_Shape> extractIndependentParts(const TopoDS_Shape& shape)
{
    QVector<TopoDS_Shape> parts;
    if (shape.IsNull())
        return parts;

    auto collect = [&](TopAbs_ShapeEnum type)
    {
        TopTools_IndexedMapOfShape indexed;
        TopExp::MapShapes(shape, type, indexed);
        parts.reserve(indexed.Extent());
        for (int index = 1; index <= indexed.Extent(); ++index)
        {
            const TopoDS_Shape current = indexed(index);
            if (!current.IsNull())
                parts.push_back(current);
        }
    };

    collect(TopAbs_SOLID);
    if (parts.isEmpty())
        collect(TopAbs_SHELL);
    if (parts.isEmpty())
        collect(TopAbs_FACE);
    if (parts.isEmpty())
        parts.push_back(shape);

    struct PartKey
    {
        double measure = 0.0;
        gp_Pnt center;
    };
    auto keyForShape = [](const TopoDS_Shape& part)
    {
        PartKey key;
        try
        {
            GProp_GProps properties;
            TopTools_IndexedMapOfShape solids;
            TopExp::MapShapes(part, TopAbs_SOLID, solids);
            if (solids.Extent() > 0)
                BRepGProp::VolumeProperties(part, properties);
            else
            {
                TopTools_IndexedMapOfShape faces;
                TopExp::MapShapes(part, TopAbs_FACE, faces);
                if (faces.Extent() > 0)
                    BRepGProp::SurfaceProperties(part, properties);
                else
                    BRepGProp::LinearProperties(part, properties);
            }
            key.measure = std::abs(properties.Mass());
            key.center = properties.CentreOfMass();
        }
        catch (...)
        {
        }
        return key;
    };
    struct PartEntry
    {
        TopoDS_Shape shape;
        PartKey key;
    };
    QVector<PartEntry> entries;
    entries.reserve(parts.size());
    for (const TopoDS_Shape& part : parts)
        entries.push_back({part, keyForShape(part)});
    std::sort(entries.begin(), entries.end(), [](const PartEntry& left, const PartEntry& right)
    {
        const double scale = std::max({1.0, left.key.measure, right.key.measure});
        if (std::abs(left.key.measure - right.key.measure) > scale * 1.0e-9)
            return left.key.measure > right.key.measure;
        if (std::abs(left.key.center.X() - right.key.center.X()) > 1.0e-9)
            return left.key.center.X() < right.key.center.X();
        if (std::abs(left.key.center.Y() - right.key.center.Y()) > 1.0e-9)
            return left.key.center.Y() < right.key.center.Y();
        return left.key.center.Z() < right.key.center.Z();
    });
    parts.clear();
    parts.reserve(entries.size());
    for (const PartEntry& entry : entries)
        parts.push_back(entry.shape);
    return parts;
}
}


bool ModifyBuilder::buildFilletShape(const QString& sourceUuid,
                                     double radius,
                                     const QString& edgeSelection,
                                     TopoDS_Shape& result,
                                     QString* message)
{
    result.Nullify();
    if (radius <= kEps)
    {
        if (message)
            *message = QObject::tr("圆角半径必须大于 0。");
        return false;
    }

    GeomShapeObject* sourceObj = validShapeObject(sourceUuid);
    if (!sourceObj)
    {
        if (message)
            *message = QObject::tr("源对象不存在。");
        return false;
    }

    try
    {
        const TopoDS_Shape& source = *(sourceObj->getShape());
        TopTools_IndexedMapOfShape indexedEdges;
        TopExp::MapShapes(source, TopAbs_EDGE, indexedEdges);

        bool selectionOk = true;
        const QSet<int> selectedEdges =
            resolveStableEdgeSelection(source, edgeSelection, selectionOk);
        if (!selectionOk || selectedEdges.isEmpty())
        {
            if (message)
                *message = QObject::tr("已选边无法在当前几何中定位，请重新选择边。");
            return false;
        }

        BRepFilletAPI_MakeFillet fillet(source);
        for (int edgeIndex : selectedEdges)
        {
            if (edgeIndex <= 0 || edgeIndex > indexedEdges.Extent())
                continue;
            fillet.Add(radius, TopoDS::Edge(indexedEdges(edgeIndex)));
        }
        fillet.Build();
        if (!fillet.IsDone())
        {
            if (message)
                *message = QObject::tr("圆角生成失败，请减小半径或检查相邻边。");
            return false;
        }

        result = fillet.Shape();
        cleanResult(result);
        if (!validResult(result))
        {
            if (message)
                *message = QObject::tr("圆角结果无效，请调整半径或所选边。");
            return false;
        }
        if (message)
            message->clear();
        return true;
    }
    catch (const Standard_Failure&)
    {
        if (message)
            *message = QObject::tr("圆角计算失败，请调整半径或所选边。");
        return false;
    }
    catch (...)
    {
        if (message)
            *message = QObject::tr("圆角计算失败。");
        return false;
    }
}

bool ModifyBuilder::buildChamferShape(const QString& sourceUuid,
                                      double distance,
                                      const QString& edgeSelection,
                                      TopoDS_Shape& result,
                                      QString* message)
{
    result.Nullify();
    if (distance <= kEps)
    {
        if (message)
            *message = QObject::tr("倒角距离必须大于 0。");
        return false;
    }

    GeomShapeObject* sourceObj = validShapeObject(sourceUuid);
    if (!sourceObj)
    {
        if (message)
            *message = QObject::tr("源对象不存在。");
        return false;
    }

    try
    {
        const TopoDS_Shape& source = *(sourceObj->getShape());
        TopTools_IndexedMapOfShape indexedEdges;
        TopExp::MapShapes(source, TopAbs_EDGE, indexedEdges);

        bool selectionOk = true;
        const QSet<int> selectedEdges =
            resolveStableEdgeSelection(source, edgeSelection, selectionOk);
        if (!selectionOk || selectedEdges.isEmpty())
        {
            if (message)
                *message = QObject::tr("已选边无法在当前几何中定位，请重新选择边。");
            return false;
        }

        BRepFilletAPI_MakeChamfer chamfer(source);
        for (int edgeIndex : selectedEdges)
        {
            if (edgeIndex <= 0 || edgeIndex > indexedEdges.Extent())
                continue;
            chamfer.Add(distance, TopoDS::Edge(indexedEdges(edgeIndex)));
        }
        chamfer.Build();
        if (!chamfer.IsDone())
        {
            if (message)
                *message = QObject::tr("倒角生成失败，请减小距离或检查相邻面。");
            return false;
        }

        result = chamfer.Shape();
        cleanResult(result);
        if (!validResult(result))
        {
            if (message)
                *message = QObject::tr("倒角结果无效，请调整距离或所选边。");
            return false;
        }
        if (message)
            message->clear();
        return true;
    }
    catch (const Standard_Failure&)
    {
        if (message)
            *message = QObject::tr("倒角计算失败，请调整距离或所选边。");
        return false;
    }
    catch (...)
    {
        if (message)
            *message = QObject::tr("倒角计算失败。");
        return false;
    }
}

bool ModifyBuilder::buildSplitShape(const QString& sourceUuid,
                                    const QString& toolUuid,
                                    TopoDS_Shape& result,
                                    QString* message)
{
    result.Nullify();
    GeomShapeObject* sourceObj = validShapeObject(sourceUuid);
    GeomShapeObject* toolObj = validShapeObject(toolUuid);
    if (!sourceObj || !toolObj || sourceUuid == toolUuid)
    {
        if (message)
            *message = QObject::tr("分割对象或工具无效。");
        return false;
    }

    try
    {
        BOPAlgo_Splitter splitter;
        splitter.SetNonDestructive(Standard_True);
        splitter.SetRunParallel(Standard_True);
        splitter.SetFuzzyValue(kModifyFuzzyValue);
        splitter.AddArgument(*(sourceObj->getShape()));
        splitter.AddTool(*(toolObj->getShape()));
        splitter.Perform();
        if (splitter.HasErrors())
        {
            if (message)
                *message = QObject::tr("分割失败，请确认工具与源对象真实相交。");
            return false;
        }

        result = splitter.Shape();
        cleanResult(result);
        if (!validResult(result))
        {
            if (message)
                *message = QObject::tr("分割结果为空。");
            return false;
        }

        const QVector<TopoDS_Shape> sourceParts =
            extractIndependentParts(*(sourceObj->getShape()));
        const QVector<TopoDS_Shape> parts = extractIndependentParts(result);
        if (result.IsSame(*(sourceObj->getShape())) ||
            parts.size() <= sourceParts.size())
        {
            result.Nullify();
            if (message)
                *message = QObject::tr("工具没有将源对象真正切开，请确认两者相交并穿过源对象。");
            return false;
        }
        if (message)
            *message = QObject::tr("已生成 %1 个独立分块。").arg(parts.size());
        return true;
    }
    catch (const Standard_Failure&)
    {
        if (message)
            *message = QObject::tr("分割失败，请检查两个对象是否能够相交或切分。");
        return false;
    }
    catch (...)
    {
        if (message)
            *message = QObject::tr("分割计算失败。");
        return false;
    }
}

QVector<TopoDS_Shape> ModifyBuilder::splitResultParts(const TopoDS_Shape& shape)
{
    return extractIndependentParts(shape);
}

bool ModifyBuilder::recreateFillet(const QString& uuid,
                                   const QString& name,
                                   const QString& sourceUuid,
                                   double radius,
                                   const QString& edgeSelection)
{
    TopoDS_Shape result;
    if (!buildFilletShape(sourceUuid, radius, edgeSelection, result, nullptr))
        return false;

    registerShape(uuid, name, new TopoDS_Shape(result));
    hideSourceGeometry(sourceUuid);
    return true;
}

bool ModifyBuilder::recreateChamfer(const QString& uuid,
                                    const QString& name,
                                    const QString& sourceUuid,
                                    double distance,
                                    const QString& edgeSelection)
{
    TopoDS_Shape result;
    if (!buildChamferShape(sourceUuid, distance, edgeSelection, result, nullptr))
        return false;

    registerShape(uuid, name, new TopoDS_Shape(result));
    hideSourceGeometry(sourceUuid);
    return true;
}

bool ModifyBuilder::recreateSplit(const QString& uuid,
                                  const QString& name,
                                  const QString& sourceUuid,
                                  const QString& toolUuid)
{
    TopoDS_Shape result;
    if (!buildSplitShape(sourceUuid, toolUuid, result, nullptr))
        return false;

    registerShape(uuid, name, new TopoDS_Shape(result));
    hideSourceGeometry(sourceUuid);
    // 工具只是参考对象，不应因为分割被隐藏或从最终模型中移除。
    return true;
}


bool ModifyBuilder::sewShape(const TopoDS_Shape& source,
                           bool createSolid,
                           bool autoTolerance,
                           double tolerance,
                           TopoDS_Shape& result,
                           SewReport* report,
                           QString* message)
{
    result.Nullify();
    SewReport localReport;
    if (report)
        *report = localReport;
    if (message)
        message->clear();

    if (source.IsNull())
    {
        if (message)
            *message = QObject::tr("输入几何为空。");
        return false;
    }

    auto countShape = [](const TopoDS_Shape& s, TopAbs_ShapeEnum kind) {
        TopTools_IndexedMapOfShape map;
        TopExp::MapShapes(s, kind, map);
        return map.Extent();
    };
    auto countFreeEdges = [](const TopoDS_Shape& s) {
        TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
        TopExp::MapShapesAndAncestors(s, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
        int freeCount = 0;
        for (int i = 1; i <= edgeFaces.Extent(); ++i)
        {
            const TopoDS_Edge edge = TopoDS::Edge(edgeFaces.FindKey(i));
            if (BRep_Tool::Degenerated(edge))
                continue;
            if (edgeFaces.FindFromIndex(i).Extent() == 1)
                ++freeCount;
        }
        return freeCount;
    };

    TopTools_IndexedMapOfShape faceMap;
    TopExp::MapShapes(source, TopAbs_FACE, faceMap);
    localReport.inputFaces = faceMap.Extent();
    localReport.inputSolids = countShape(source, TopAbs_SOLID);
    if (localReport.inputFaces == 0)
    {
        if (message)
            *message = QObject::tr("所选对象中不包含可缝合的曲面。");
        return false;
    }

    std::vector<TopoDS_Face> faces;
    faces.reserve(size_t(faceMap.Extent()));
    for (int i = 1; i <= faceMap.Extent(); ++i)
    {
        const TopoDS_Face f = TopoDS::Face(faceMap(i));
        if (!f.IsNull())
            faces.push_back(f);
    }

    Bnd_Box bbox;
    BRepBndLib::Add(source, bbox, false);
    if (bbox.IsVoid())
    {
        if (message)
            *message = QObject::tr("无法计算几何包围盒。");
        return false;
    }
    Standard_Real xmin = 0.0, ymin = 0.0, zmin = 0.0;
    Standard_Real xmax = 0.0, ymax = 0.0, zmax = 0.0;
    bbox.Get(xmin, ymin, zmin, xmax, ymax, zmax);
    double extents[3] = {std::abs(xmax - xmin), std::abs(ymax - ymin), std::abs(zmax - zmin)};
    std::sort(extents, extents + 3);
    const double diag = std::sqrt(extents[0] * extents[0] + extents[1] * extents[1] + extents[2] * extents[2]);
    const bool flat2d = (extents[2] <= 1.0e-9 || extents[0] <= std::max(1.0e-6, extents[2] * 1.0e-6));

    const Standard_Real baseTol = (autoTolerance || tolerance <= 0.0)
        ? std::clamp(diag * 1.0e-6, 1.0e-6, 1.0e-2)
        : std::max<Standard_Real>(tolerance, Precision::Confusion());
    const Standard_Real fallbackTol = autoTolerance
        ? std::clamp(diag * 1.0e-5, 1.0e-4, 1.0e-1)
        : baseTol;

    auto collectValidatedSolid = [](TopoDS_Solid solid, std::vector<TopoDS_Solid>& outSolids) {
        if (solid.IsNull())
            return;
        BRepLib::OrientClosedSolid(solid);
        GProp_GProps vProps;
        BRepGProp::VolumeProperties(solid, vProps);
        if (vProps.Mass() < 0.0)
        {
            solid.Reverse();
            BRepGProp::VolumeProperties(solid, vProps);
        }
        if (vProps.Mass() <= 1.0e-12)
            return;
        if (!BRepCheck_Analyzer(solid, Standard_True).IsValid())
        {
            try
            {
                ShapeFix_Solid sfs(solid);
                sfs.Perform();
                const TopoDS_Shape fixed = sfs.Solid();
                if (!fixed.IsNull() && fixed.ShapeType() == TopAbs_SOLID)
                {
                    TopoDS_Solid fixedSolid = TopoDS::Solid(fixed);
                    BRepLib::OrientClosedSolid(fixedSolid);
                    GProp_GProps fixedProps;
                    BRepGProp::VolumeProperties(fixedSolid, fixedProps);
                    if (fixedProps.Mass() < 0.0)
                    {
                        fixedSolid.Reverse();
                        BRepGProp::VolumeProperties(fixedSolid, fixedProps);
                    }
                    if (fixedProps.Mass() > 1.0e-12 && BRepCheck_Analyzer(fixedSolid, Standard_True).IsValid())
                        solid = fixedSolid;
                }
            }
            catch (const Standard_Failure&)
            {
            }
        }
        if (BRepCheck_Analyzer(solid, Standard_True).IsValid())
            outSolids.push_back(solid);
    };

    auto runSewing = [&](Standard_Real tol, TopoDS_Shape& sewedOut) -> bool {
        try
        {
            BRepBuilderAPI_Sewing sew(tol, Standard_True, Standard_True, Standard_True, Standard_False);
            for (const auto& f : faces)
                sew.Add(f);
            sew.Perform();
            sewedOut = sew.SewedShape();
            return validResult(sewedOut);
        }
        catch (const Standard_Failure&)
        {
            sewedOut.Nullify();
            return false;
        }
    };

    try
    {
        if (createSolid && !flat2d)
        {
            std::vector<TopoDS_Solid> solids;
            Standard_Real usedTol = baseTol;
            auto tryMakerVolume = [&](Standard_Real fuzzyTol) {
                solids.clear();
                try
                {
                    BOPAlgo_MakerVolume maker;
                    for (const auto& f : faces)
                        maker.AddArgument(f);
                    maker.SetIntersect(Standard_True);
                    maker.SetRunParallel(Standard_True);
                    maker.SetAvoidInternalShapes(Standard_True);
                    maker.SetFuzzyValue(fuzzyTol);
                    maker.Perform();
                    if (maker.HasErrors() || maker.Shape().IsNull())
                        return;
                    for (TopExp_Explorer exp(maker.Shape(), TopAbs_SOLID); exp.More(); exp.Next())
                        collectValidatedSolid(TopoDS::Solid(exp.Current()), solids);
                }
                catch (const Standard_Failure&)
                {
                    solids.clear();
                }
            };

            tryMakerVolume(baseTol);
            if (solids.empty() && autoTolerance && fallbackTol > baseTol)
            {
                tryMakerVolume(fallbackTol);
                if (!solids.empty())
                    usedTol = fallbackTol;
            }

            if (solids.empty())
            {
                auto trySewToSolid = [&](Standard_Real tol) {
                    solids.clear();
                    TopoDS_Shape sewed;
                    if (!runSewing(tol, sewed))
                        return;
                    for (TopExp_Explorer shExp(sewed, TopAbs_SHELL); shExp.More(); shExp.Next())
                    {
                        const TopoDS_Shell shell = TopoDS::Shell(shExp.Current());
                        if (shell.IsNull() || !shell.Closed())
                            continue;
                        BRepBuilderAPI_MakeSolid ms(shell);
                        if (ms.IsDone() && !ms.Solid().IsNull())
                            collectValidatedSolid(ms.Solid(), solids);
                    }
                };
                trySewToSolid(baseTol);
                if (!solids.empty())
                    usedTol = baseTol;
                else if (autoTolerance && fallbackTol > baseTol)
                {
                    trySewToSolid(fallbackTol);
                    if (!solids.empty())
                        usedTol = fallbackTol;
                }
            }

            if (!solids.empty())
            {
                if (solids.size() == 1)
                    result = solids.front();
                else
                {
                    BRep_Builder builder;
                    TopoDS_Compound comp;
                    builder.MakeCompound(comp);
                    for (const auto& s : solids)
                        builder.Add(comp, s);
                    result = comp;
                }
                cleanResult(result);
                localReport.outputSolids = countShape(result, TopAbs_SOLID);
                localReport.outputShells = countShape(result, TopAbs_SHELL);
                localReport.outputFaces = countShape(result, TopAbs_FACE);
                localReport.freeEdges = countFreeEdges(result);
                localReport.usedTolerance = usedTol;
                localReport.createdSolid = true;
                localReport.summary = QObject::tr("输入 %1 个面 → 生成 %2 个实体、%3 个面（%4 条开放边）。")
                                          .arg(localReport.inputFaces)
                                          .arg(localReport.outputSolids)
                                          .arg(localReport.outputFaces)
                                          .arg(localReport.freeEdges);
                if (report)
                    *report = localReport;
                if (message)
                    *message = localReport.summary;
                return true;
            }
        }

        TopoDS_Shape sewed;
        if (!runSewing(baseTol, sewed))
        {
            if (message)
                *message = QObject::tr("缝合失败：未能生成有效的缝合壳或实体。");
            return false;
        }
        cleanResult(sewed);
        result = sewed;
        localReport.outputSolids = countShape(result, TopAbs_SOLID);
        localReport.outputShells = countShape(result, TopAbs_SHELL);
        localReport.outputFaces = countShape(result, TopAbs_FACE);
        localReport.freeEdges = countFreeEdges(result);
        localReport.usedTolerance = baseTol;
        localReport.createdSolid = localReport.outputSolids > 0;
        if (createSolid)
        {
            localReport.summary = flat2d
                ? QObject::tr("输入 %1 个共面二维面 → 已缝合为壳（%2 条开放边），共面几何无法生成三维实体。")
                      .arg(localReport.inputFaces)
                      .arg(localReport.freeEdges)
                : QObject::tr("输入 %1 个面 → 已缝合为 %2 个壳（剩余 %3 条开放边），尚未封闭，未能生成实体；请检查缺口或适当增大容差。")
                      .arg(localReport.inputFaces)
                      .arg(localReport.outputShells)
                      .arg(localReport.freeEdges);
        }
        else
        {
            localReport.summary = QObject::tr("输入 %1 个面 → 已缝合为 %2 个壳、%3 个面（%4 条开放边）。")
                                      .arg(localReport.inputFaces)
                                      .arg(localReport.outputShells)
                                      .arg(localReport.outputFaces)
                                      .arg(localReport.freeEdges);
        }
        if (report)
            *report = localReport;
        if (message)
            *message = localReport.summary;
        return true;
    }
    catch (const Standard_Failure& failure)
    {
        if (message)
        {
            const char* msg = failure.GetMessageString();
            *message = msg ? QObject::tr("缝合失败：%1").arg(QString::fromLocal8Bit(msg))
                           : QObject::tr("缝合失败。");
        }
        return false;
    }
    catch (...)
    {
        if (message)
            *message = QObject::tr("缝合计算失败。");
        return false;
    }
}

bool ModifyBuilder::buildSewShape(const QStringList& sourceUuids,
                                bool createSolid,
                                bool autoTolerance,
                                double tolerance,
                                TopoDS_Shape& result,
                                SewReport* report,
                                QString* message)
{
    result.Nullify();
    QStringList validUuids;
    for (const QString& raw : sourceUuids)
    {
        const QString uuid = raw.trimmed();
        if (!uuid.isEmpty() && !validUuids.contains(uuid))
            validUuids.push_back(uuid);
    }
    if (validUuids.isEmpty())
    {
        if (message)
            *message = QObject::tr("请至少选择一个包含曲面的输入对象。");
        return false;
    }

    QVector<TopoDS_Shape> inputShapes;
    inputShapes.reserve(validUuids.size());
    for (const QString& uuid : validUuids)
    {
        GeomShapeObject* obj = validShapeObject(uuid);
        if (!obj)
        {
            if (message)
                *message = QObject::tr("部分输入对象不存在或尚未生成有效几何。");
            return false;
        }
        inputShapes.push_back(*(obj->getShape()));
    }

    TopoDS_Shape combined;
    if (inputShapes.size() == 1)
    {
        combined = inputShapes.front();
    }
    else
    {
        BRep_Builder builder;
        TopoDS_Compound comp;
        builder.MakeCompound(comp);
        for (const auto& s : inputShapes)
            builder.Add(comp, s);
        combined = comp;
    }

    return sewShape(combined, createSolid, autoTolerance, tolerance, result, report, message);
}

bool ModifyBuilder::recreateSew(const QString& uuid,
                                const QString& name,
                                const QStringList& sourceUuids,
                                bool createSolid,
                                bool autoTolerance,
                                double tolerance,
                                SewReport* report,
                                QString* message)
{
    TopoDS_Shape result;
    if (!buildSewShape(sourceUuids, createSolid, autoTolerance, tolerance, result, report, message))
        return false;

    registerShape(uuid, name, new TopoDS_Shape(result));
    QSet<QString> hidden;
    for (const QString& src : sourceUuids)
    {
        const QString trimmed = src.trimmed();
        if (!trimmed.isEmpty() && trimmed != uuid && !hidden.contains(trimmed))
        {
            hidden.insert(trimmed);
            hideSourceGeometry(trimmed);
        }
    }
    return true;
}

bool ModifyBuilder::recreateSplitPart(const QString& uuid,
                                      const QString& name,
                                      const QString& splitUuid,
                                      int partIndex)
{
    if (partIndex < 0)
        return false;
    GeomShapeObject* splitObject = validShapeObject(splitUuid);
    if (!splitObject)
        return false;
    const QVector<TopoDS_Shape> parts = splitResultParts(*(splitObject->getShape()));
    if (partIndex >= parts.size() || parts.at(partIndex).IsNull())
        return false;
    registerShape(uuid, name, new TopoDS_Shape(parts.at(partIndex)));
    return validShapeObject(uuid) != nullptr;
}

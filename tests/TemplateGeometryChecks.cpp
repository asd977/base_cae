#include <TemplateGeometryBuilder.h>

#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <QCoreApplication>
#include <QJsonObject>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
void check(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error("FAIL: " + message);
}

struct ShapeAudit
{
    int solidCount = 0;
    int sharedFaceCount = 0;
    bool valid = false;
    double volume = 0.0;
};

ShapeAudit auditShape(const TopoDS_Shape& shape)
{
    ShapeAudit a;
    if (shape.IsNull())
        return a;

    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(shape, TopAbs_SOLID, solids);
    a.solidCount = solids.Extent();

    TopTools_IndexedDataMapOfShapeListOfShape faceToSolids;
    TopExp::MapShapesAndAncestors(shape, TopAbs_FACE, TopAbs_SOLID, faceToSolids);
    for (int i = 1; i <= faceToSolids.Extent(); ++i)
    {
        if (faceToSolids.FindFromIndex(i).Extent() >= 2)
            ++a.sharedFaceCount;
    }

    BRepCheck_Analyzer analyzer(shape);
    a.valid = analyzer.IsValid() == Standard_True;

    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    a.volume = props.Mass();
    return a;
}

void verifyConformal(const std::string& name,
                     const TopoDS_Shape& shape,
                     int minSolids,
                     bool requireSharedFaces = true,
                     const QHash<int, QString>* solidNames = nullptr)
{
    check(!shape.IsNull(), name + ": shape is null");
    const ShapeAudit a = auditShape(shape);
    std::cout << "  [" << name << "] solids=" << a.solidCount
              << " sharedFaces=" << a.sharedFaceCount
              << " valid=" << (a.valid ? "true" : "false")
              << " vol=" << a.volume;
    if (solidNames)
        std::cout << " named=" << solidNames->size();
    std::cout << '\n';
    check(a.valid, name + ": BRepCheck_Analyzer failed");
    check(a.solidCount >= minSolids,
          name + ": expected >= " + std::to_string(minSolids) + " solids, got " + std::to_string(a.solidCount));
    check(a.volume > 10.0, name + ": positive volume expected");
    if (requireSharedFaces && a.solidCount > 1)
    {
        check(a.sharedFaceCount > 0,
              name + ": multi-solid template MUST share conformal topological faces (BOPAlgo)");
    }
    if (solidNames)
    {
        check(solidNames->size() == a.solidCount,
              name + ": every solid must have a semantic zone name");
        for (int i = 1; i <= a.solidCount; ++i)
        {
            check(!solidNames->value(i).trimmed().isEmpty(),
                  name + ": solid #" + std::to_string(i) + " missing semantic name");
        }
    }
}

void testCavernTemplates()
{
    QString err;

    // 1. ArchWall single 4-stage
    {
        CavernTemplateParams p;
        p.sectionType = CavernSectionType::ArchWall;
        p.layoutType = CavernLayoutType::Single;
        p.stageCount = 4;
        QHash<int, QString> names;
        verifyConformal("Cavern-ArchWall-4stage", TemplateGeometryBuilder::buildCavernShape(p, &err, &names), 5, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("围岩")) && vals.contains(QStringLiteral("第1级开挖")) &&
                  vals.contains(QStringLiteral("第4级开挖")),
              "Cavern semantic names include 围岩 and 第1~4级开挖");
    }

    // 2. Horseshoe single 3-stage
    {
        CavernTemplateParams p;
        p.sectionType = CavernSectionType::Horseshoe;
        p.layoutType = CavernLayoutType::Single;
        p.stageCount = 3;
        verifyConformal("Cavern-Horseshoe-3stage", TemplateGeometryBuilder::buildCavernShape(p, &err), 4);
    }

    // 3. Circular tunnel 2-stage
    {
        CavernTemplateParams p;
        p.sectionType = CavernSectionType::Circular;
        p.layoutType = CavernLayoutType::Single;
        p.span = 12.0;
        p.stageCount = 2;
        verifyConformal("Cavern-Circular-2stage", TemplateGeometryBuilder::buildCavernShape(p, &err), 3);
    }

    // 4. CraneBeamArchWall 4-stage
    {
        CavernTemplateParams p;
        p.sectionType = CavernSectionType::CraneBeamArchWall;
        p.layoutType = CavernLayoutType::Single;
        p.stageCount = 4;
        verifyConformal("Cavern-CraneBeam-4stage", TemplateGeometryBuilder::buildCavernShape(p, &err), 5);
    }

    // 5. TwinParallel 2-stage (1 surrounding rock + 2 main stages + 2 aux stages = 5)
    {
        CavernTemplateParams p;
        p.sectionType = CavernSectionType::ArchWall;
        p.layoutType = CavernLayoutType::TwinParallel;
        p.stageCount = 2;
        p.pillarWidth = 18.0;
        p.auxScale = 0.75;
        verifyConformal("Cavern-TwinParallel-2stage", TemplateGeometryBuilder::buildCavernShape(p, &err), 5);
    }

    // 6. T-shaped CrossBranch 2-stage
    {
        CavernTemplateParams p;
        p.sectionType = CavernSectionType::ArchWall;
        p.layoutType = CavernLayoutType::CrossBranch;
        p.stageCount = 2;
        p.branchSpan = 8.0;
        p.branchHeight = 8.0;
        p.branchLength = 20.0;
        verifyConformal("Cavern-CrossBranch-2stage", TemplateGeometryBuilder::buildCavernShape(p, &err), 3);
    }

    // JSON round-trip & legacy compatibility
    {
        CavernTemplateParams orig;
        orig.sectionType = CavernSectionType::CraneBeamArchWall;
        orig.layoutType = CavernLayoutType::TwinParallel;
        orig.span = 22.0;
        orig.craneBenchWidth = 2.1;
        orig.pillarWidth = 24.0;
        const CavernTemplateParams rt = CavernTemplateParams::fromJson(orig.toJson());
        check(rt.sectionType == orig.sectionType && rt.layoutType == orig.layoutType &&
                  std::abs(rt.span - 22.0) < 1e-9 && std::abs(rt.craneBenchWidth - 2.1) < 1e-9 &&
                  std::abs(rt.pillarWidth - 24.0) < 1e-9,
              "CavernTemplateParams JSON round-trip");

        QJsonObject legacy;
        legacy[QStringLiteral("span")] = 16.0;
        legacy[QStringLiteral("wh")] = 10.0;
        legacy[QStringLiteral("ah")] = 4.0;
        legacy[QStringLiteral("len")] = 60.0;
        legacy[QStringLiteral("lining")] = 3.0;
        const CavernTemplateParams leg = CavernTemplateParams::fromJson(legacy);
        check(leg.sectionType == CavernSectionType::ArchWall &&
                  leg.layoutType == CavernLayoutType::Single && leg.stageCount == 3,
              "CavernTemplateParams legacy JSON fallback");
    }
}

void testSlopeTemplates()
{
    QString err;

    // 1. Plain multi-bench slope
    {
        SlopeTemplateParams p;
        verifyConformal("Slope-Plain", TemplateGeometryBuilder::buildSlopeShape(p, &err), 1, false);
    }

    // 2. Slope + Overburden + Inclined Weak Interlayer
    {
        SlopeTemplateParams p;
        p.enableOverburden = true;
        p.overburdenDepth = 10.0;
        p.enableWeakLayer = true;
        p.weakDipAngleDeg = 28.0;
        p.weakThickness = 2.5;
        p.weakToeElevation = 5.0;
        QHash<int, QString> names;
        verifyConformal("Slope-Overburden-WeakLayer", TemplateGeometryBuilder::buildSlopeShape(p, &err, &names), 4, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("软弱夹层")) && vals.contains(QStringLiteral("边坡基岩")),
              "Slope semantic names include 软弱夹层 and 边坡基岩");
    }

    // JSON round-trip
    {
        SlopeTemplateParams orig;
        orig.enableOverburden = true;
        orig.overburdenDepth = 9.5;
        orig.enableWeakLayer = true;
        orig.weakDipAngleDeg = 32.0;
        orig.weakThickness = 1.8;
        const SlopeTemplateParams rt = SlopeTemplateParams::fromJson(orig.toJson());
        check(rt.enableOverburden && rt.enableWeakLayer &&
                  std::abs(rt.overburdenDepth - 9.5) < 1e-9 &&
                  std::abs(rt.weakDipAngleDeg - 32.0) < 1e-9,
              "SlopeTemplateParams JSON round-trip");
    }
}

void testEarthRockfillDamTemplates()
{
    QString err;

    // 1. CoreWall + Foundation + CutoffWall
    {
        EarthRockfillDamParams p;
        p.damType = EarthDamType::CoreWall;
        p.layerCount = 4;
        p.enableFoundation = true;
        p.foundationDepth = 30.0;
        p.enableCutoffWall = true;
        p.cutoffDepth = 20.0;
        QHash<int, QString> names;
        verifyConformal("EarthDam-CoreWall-Found-Cutoff",
                        TemplateGeometryBuilder::buildEarthRockfillDamShape(p, &err, &names), 20, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("地基防渗墙")) && vals.contains(QStringLiteral("粘土心墙（第1层）")),
              "EarthDam semantic names include 地基防渗墙 and 粘土心墙");
    }

    // 2. ConcreteFace (CFRD) + Foundation + Full-penetration CutoffWall
    {
        EarthRockfillDamParams p;
        p.damType = EarthDamType::ConcreteFace;
        p.layerCount = 4;
        p.enableFoundation = true;
        p.foundationDepth = 25.0;
        p.enableCutoffWall = true;
        p.cutoffDepth = 25.0; // full penetration splits foundation into 2 blocks + wall
        verifyConformal("EarthDam-CFRD-Found-FullCutoff",
                        TemplateGeometryBuilder::buildEarthRockfillDamShape(p, &err), 15);
    }

    // 3. Homogeneous + Downstream Drainage Toe
    {
        EarthRockfillDamParams p;
        p.damType = EarthDamType::Homogeneous;
        p.layerCount = 4;
        p.drainHeightRatio = 0.30;
        verifyConformal("EarthDam-Homogeneous-Drain",
                        TemplateGeometryBuilder::buildEarthRockfillDamShape(p, &err), 5);
    }

    // JSON round-trip
    {
        EarthRockfillDamParams orig;
        orig.damType = EarthDamType::ConcreteFace;
        orig.faceSlabThick = 1.2;
        orig.enableFoundation = true;
        orig.enableCutoffWall = true;
        orig.cutoffDepth = 18.0;
        const EarthRockfillDamParams rt = EarthRockfillDamParams::fromJson(orig.toJson());
        check(rt.damType == EarthDamType::ConcreteFace && rt.enableFoundation &&
                  rt.enableCutoffWall && std::abs(rt.cutoffDepth - 18.0) < 1e-9,
              "EarthRockfillDamParams JSON round-trip");
    }
}

void testGravityDamTemplates()
{
    QString err;

    // 1. Classic gravity dam with lifts
    {
        GravityDamParams p;
        p.layerCount = 4;
        verifyConformal("GravityDam-Classic-4lift", TemplateGeometryBuilder::buildGravityDamShape(p, &err), 4);
    }

    // 2. Full engineering gravity dam: upstream heel break + arched gallery + conformal foundation
    {
        GravityDamParams p;
        p.layerCount = 4;
        p.enableUpstreamBreak = true;
        p.upstreamBreakRatio = 0.5;
        p.enableGallery = true;
        p.galleryWidth = 3.5;
        p.galleryHeight = 4.5;
        p.enableFoundation = true;
        p.foundationDepth = 40.0;
        QHash<int, QString> names;
        verifyConformal("GravityDam-Break-Gallery-Found",
                        TemplateGeometryBuilder::buildGravityDamShape(p, &err, &names), 5, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("坝基岩体")) && vals.contains(QStringLiteral("坝体第1浇筑层")),
              "GravityDam semantic names include 坝基岩体 and 坝体第1浇筑层");
    }

    // JSON round-trip
    {
        GravityDamParams orig;
        orig.enableUpstreamBreak = true;
        orig.upstreamBreakRatio = 0.45;
        orig.enableGallery = true;
        orig.galleryWidth = 4.0;
        orig.enableFoundation = true;
        orig.foundationDepth = 35.0;
        const GravityDamParams rt = GravityDamParams::fromJson(orig.toJson());
        check(rt.enableUpstreamBreak && rt.enableGallery && rt.enableFoundation &&
                  std::abs(rt.galleryWidth - 4.0) < 1e-9 &&
                  std::abs(rt.foundationDepth - 35.0) < 1e-9,
              "GravityDamParams JSON round-trip");
    }
}

void testSeepageTemplates()
{
    QString err;

    // 1. CutoffFoundation (2-layer + cutoff wall + downstream drainage blanket)
    {
        SeepageTemplateParams p;
        p.seepageType = SeepageTemplateType::CutoffFoundation;
        p.enableTwoLayer = true;
        p.enableDrainBlanket = true;
        QHash<int, QString> names;
        verifyConformal("Seepage-CutoffFoundation",
                        TemplateGeometryBuilder::buildSeepageShape(p, &err, &names), 4, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("地基防渗墙")) && vals.contains(QStringLiteral("下游排水褥垫")),
              "CutoffFoundation semantic names include 地基防渗墙 and 下游排水褥垫");
    }

    // 2. ExcavationPit (2-layer + open pit + left/right waterproof curtains)
    {
        SeepageTemplateParams p;
        p.seepageType = SeepageTemplateType::ExcavationPit;
        p.enableTwoLayer = true;
        QHash<int, QString> names;
        verifyConformal("Seepage-ExcavationPit",
                        TemplateGeometryBuilder::buildSeepageShape(p, &err, &names), 4, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("左侧止水帷幕")) && vals.contains(QStringLiteral("右侧止水帷幕")),
              "ExcavationPit semantic names include 左侧止水帷幕 and 右侧止水帷幕");
    }

    // 3. DrainageCurtain (rock foundation + grout curtain + 3 vertical drainage holes)
    {
        SeepageTemplateParams p;
        p.seepageType = SeepageTemplateType::DrainageCurtain;
        p.drainHoleCount = 3;
        QHash<int, QString> names;
        verifyConformal("Seepage-DrainageCurtain",
                        TemplateGeometryBuilder::buildSeepageShape(p, &err, &names), 2, true, &names);
        const QStringList vals = names.values();
        check(vals.contains(QStringLiteral("防渗灌浆帷幕")),
              "DrainageCurtain semantic names include 防渗灌浆帷幕");
    }

    // JSON round-trip
    {
        SeepageTemplateParams orig;
        orig.seepageType = SeepageTemplateType::DrainageCurtain;
        orig.length = 140.0;
        orig.drainHoleCount = 5;
        orig.drainHoleDepth = 25.0;
        const SeepageTemplateParams rt = SeepageTemplateParams::fromJson(orig.toJson());
        check(rt.seepageType == SeepageTemplateType::DrainageCurtain &&
                  std::abs(rt.length - 140.0) < 1e-9 && rt.drainHoleCount == 5,
              "SeepageTemplateParams JSON round-trip");
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try
    {
        std::cout << "Running conformal B-Rep template geometry checks...\n";
        testCavernTemplates();
        testSlopeTemplates();
        testEarthRockfillDamTemplates();
        testGravityDamTemplates();
        testSeepageTemplates();
        std::cout << "PASS: all conformal B-Rep templates valid with shared faces, semantic zone names & JSON round-trip\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

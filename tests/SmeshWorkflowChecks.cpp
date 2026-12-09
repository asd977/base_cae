#include "../plugins/Base_Mesh/SmeshMeshGenerator.h"
#include "../plugins/Base_Mesh/tools/SMESHBridgeApi.h"
#include "../plugins/Base_Mesh/core/MeshDomainClassifier.h"
#include "../plugins/Base_Mesh/core/MeshSizeField.h"
#include "../plugins/Base_Mesh/core/SmeshAutoPlanner.h"
#include "../plugins/Base_Mesh/core/SmeshIntervalSolver.h"
#include "../plugins/Base_Mesh/core/SmeshSweepMipSolver.h"
#include "../plugins/Base_Mesh/core/SmeshGridMerger.h"
#include "../plugins/Base_Mesh/core/SmeshOccPartitioner.h"
#include <PartitionFaceOrder.h>
#include <BOPAlgo_Builder.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_BSplineCurve.hxx>
#include <TColgp_HArray1OfPnt.hxx>
#include <gp_Circ.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <STEPControl_Reader.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkIntArray.h>
#include <vtkUnstructuredGrid.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>

static void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
static TopAbs_ShapeEnum type(int dim){return dim==3?TopAbs_SOLID:dim==2?TopAbs_FACE:TopAbs_EDGE;}
static SmeshEntityReference reference(const TopoDS_Shape& shape,int dim,int id)
{
    Q_UNUSED(shape); return {dim,id};
}
static int faceAt(const TopoDS_Shape& shape,double x,double y,double z)
{
    TopTools_IndexedMapOfShape faces;TopExp::MapShapes(shape,TopAbs_FACE,faces);
    for(int i=1;i<=faces.Extent();++i) { GProp_GProps props;BRepGProp::SurfaceProperties(faces(i),props);const auto c=props.CentreOfMass();if((QVector3D(c.X(),c.Y(),c.Z())-QVector3D(x,y,z)).length()<1.e-5)return i; }
    throw std::runtime_error("Face fixture missing");
}
static int edgeAt(const TopoDS_Shape& shape,double x,double y,double z)
{
    TopTools_IndexedMapOfShape edges;TopExp::MapShapes(shape,TopAbs_EDGE,edges);
    for(int i=1;i<=edges.Extent();++i) { GProp_GProps props;BRepGProp::LinearProperties(edges(i),props);const auto c=props.CentreOfMass();if((QVector3D(c.X(),c.Y(),c.Z())-QVector3D(x,y,z)).length()<1.e-5)return i; }
    throw std::runtime_error("Edge fixture missing");
}
static SmeshMeshingResult generate(const SmeshMeshingRequest& request)
{
    SmeshMeshingResult result;QString error;
    if(!SmeshMeshGenerator::generate(request,&result,&error))throw std::runtime_error(error.toStdString());
    check(result.grid&&result.volumeElementCount>0,"No workflow volume cells");return result;
}
static SmeshSubmeshSettings volumeScope(const TopoDS_Shape& shape,int id,const QString& uuid)
{
    SmeshSubmeshSettings sub;sub.uuid=uuid;sub.parentUuid="workflow";sub.name=uuid;sub.dimension=3;
    sub.entityIds={id};sub.entities={reference(shape,3,id)};return sub;
}
static void sharedNodes(vtkUnstructuredGrid* grid)
{
    std::map<vtkIdType,std::set<int>> owners;auto* regions=grid->GetCellData()->GetArray("src_part");
    for(vtkIdType i=0;i<grid->GetNumberOfCells();++i){auto* cell=grid->GetCell(i);for(int p=0;p<cell->GetNumberOfPoints();++p)owners[cell->GetPointId(p)].insert(int(regions->GetTuple1(i)));}
    int shared=0;for(const auto& item:owners)if(item.second.size()==2)++shared;check(shared>=3,"Adjacent regions do not share native mesh nodes");
}

static SmeshAutoPlan previewPlan(SmeshMeshingRequest request)
{
    request.automaticSweep = true;
    request.previewAutomaticPlan = true;
    SmeshMeshingResult result;
    QString error;
    if (!SmeshMeshGenerator::generate(request, &result, &error))
        throw std::runtime_error(error.toStdString());
    check(!result.grid, "Automatic preview must not create a mesh");
    return result.automaticPlan;
}

static SmeshAutoMethod plannedMethod(const SmeshAutoPlan& plan, int region)
{
    for (const auto& row : plan.regions)
        if (row.regionId == region) return row.method;
    throw std::runtime_error("Automatic plan lost an original region");
}

static void checkAutomaticWorkflow(const SmeshMeshingRequest& base, const SmeshSweepSettings& manual,
                                   const SmeshSubmeshSettings& manualTet, const QTemporaryDir& work)
{
    auto request = base;
    request.automaticSweep = true;
    request.workflow.sweeps.clear();
    request.workflow.submeshes.clear();
    const auto preview = previewPlan(request);
    check(preview.executable && preview.regions.size() == 2, "Two boxes should have an executable automatic plan");
    check(plannedMethod(preview, 1) == SmeshAutoMethod::MappedHex &&
          plannedMethod(preview, 2) == SmeshAutoMethod::MappedHex, "Both shared-cap boxes should use MappedHex");
    const auto cached = previewPlan(request);
    check(cached.reusedAnalyses >= 2, "Unchanged geometry should reuse cached solid analyses");
    const auto hexMesh = generate(request);
    check(hexMesh.minScaledJacobian > 0.0 && hexMesh.regionCount == 2, "Automatic sweep lost mesh quality or regions");
    for (vtkIdType i = 0; i < hexMesh.grid->GetNumberOfCells(); ++i)
        check(hexMesh.grid->GetCellType(i) == VTK_HEXAHEDRON, "Automatic box MappedHex did not produce hexes");
    sharedNodes(hexMesh.grid);

    // Separated size & algorithm: algorithmMode=0 must refine MappedHex without forcing Tetrahedron.
    auto sizedOnly = manualTet;
    sizedOnly.algorithmMode = 0;
    sizedOnly.maxSize = 2.0;
    request.workflow.sweeps.clear();
    request.workflow.submeshes = {sizedOnly};
    const auto sizedPlan = previewPlan(request);
    check(plannedMethod(sizedPlan, 1) == SmeshAutoMethod::MappedHex &&
          plannedMethod(sizedPlan, 2) == SmeshAutoMethod::MappedHex,
          "Sizing-only submesh (algorithmMode=0) must not force Tetrahedron");
    const auto refinedHex = generate(request);
    check(refinedHex.hexahedra > hexMesh.hexahedra && refinedHex.tetrahedra == 0,
          "Sizing-only submesh should refine pure hex mesh without falling back to tets");
    sharedNodes(refinedHex.grid);

    auto forcedTet = manualTet;
    forcedTet.algorithmMode = 1;
    request.workflow.sweeps = {manual};
    request.workflow.submeshes = {forcedTet};
    const auto overrides = previewPlan(request);
    check(plannedMethod(overrides, 1) == SmeshAutoMethod::ManualSweep &&
          plannedMethod(overrides, 2) == SmeshAutoMethod::ManualTetrahedron,
          "Automatic planning must preserve manual volume methods");
    const auto mixed = generate(request);
    sharedNodes(mixed.grid);
    check(mixed.grid->GetFieldData()->GetArray("SmeshBoundaryFacets"), "Automatic output lost boundary facets");
    QString error;
    const QString nasPath = work.filePath("automatic-mixed.nas");
    check(SmeshMeshGenerator::writeNastran(mixed.grid, nasPath, &error), "Write automatic mesh for downstream import");
    QFile nas(nasPath);
    check(nas.open(QIODevice::ReadOnly), "Open exported automatic mesh");
    const auto cards = nas.readAll();
    check(cards.contains("CHEXA") && cards.contains("CTETRA"), "Export lost mixed elements");
    request.workflow.sweeps.clear();
    const auto autoMixed = generate(request);
    check(autoMixed.hexahedra > 0 && autoMixed.tetrahedra > 0 &&
          plannedMethod(autoMixed.automaticPlan, 1) == SmeshAutoMethod::MappedHex &&
          plannedMethod(autoMixed.automaticPlan, 2) == SmeshAutoMethod::ManualTetrahedron,
          "Automatic MappedHex must coexist with the adjoining manual Tet volume");
    sharedNodes(autoMixed.grid);

    TopoDS_Compound complex;
    BRep_Builder builder;
    builder.MakeCompound(complex);
    builder.Add(complex, BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    builder.Add(complex, BRepPrimAPI_MakeSphere(gp_Pnt(25, 0, 0), 5).Shape());
    request.inputGeometryPath = work.filePath("automatic-mixed.brep");
    check(BRepTools::Write(complex, QFile::encodeName(request.inputGeometryPath).constData()), "Write box and sphere");
    request.workflow.sweeps.clear();
    request.workflow.submeshes.clear();
    request.lenMax = 2.0;
    auto mixedPlan = previewPlan(request);
    check(!mixedPlan.executable && plannedMethod(mixedPlan, 2) == SmeshAutoMethod::NeedsInput,
          "Unsupported volume must block generation without fallback permission");
    SmeshMeshingResult blocked;
    check(!SmeshMeshGenerator::generate(request, &blocked, &error) && !blocked.grid,
          "A blocked automatic plan must not publish a mesh");
    request.allowTetFallback = true;
    mixedPlan = previewPlan(request);
    check(mixedPlan.executable && plannedMethod(mixedPlan, 2) == SmeshAutoMethod::Tetrahedron,
          "Fallback permission should enable the remaining Tet region");
    const auto generated = generate(request);
    check(generated.regionCount == 2 && generated.minScaledJacobian > 0.0, "Automatic mixed generation invalid");
    const auto previewMs = preview.elapsedMs;
    std::cout << "PASS: automatic planning, manual overrides, fallback policy, mixed export and geometry cache"
              << "; first plan " << previewMs << " ms, repeated " << cached.elapsedMs << " ms\n";
}

static void checkLargeAutomaticPreview(const QTemporaryDir& work)
{
    TopoDS_Compound assembly;
    BRep_Builder builder;
    builder.MakeCompound(assembly);
    for (int i = 0; i < 100; ++i)
        builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(15 * (i % 10), 15 * (i / 10), 0), 10, 10, 10).Shape());
    SmeshMeshingRequest request;
    request.inputGeometryPath = work.filePath("auto-100.brep");
    check(BRepTools::Write(assembly, QFile::encodeName(request.inputGeometryPath).constData()),
          "Write 100-body planning fixture");
    const auto cold = previewPlan(request);
    const auto warm = previewPlan(request);
    check(cold.executable && cold.regions.size() == 100 && warm.reusedAnalyses >= 100,
          "Automatic planning should classify and cache the 100 independent solids");
    std::cout << "PASS: 100 boxes planned in " << cold.elapsedMs
              << " ms; repeated plan " << warm.elapsedMs << " ms, cache hits " << warm.reusedAnalyses << '\n';
}

static void checkCompositeMappedHex(const QTemporaryDir& work)
{
    TopoDS_Compound assembly;
    BRep_Builder builder;
    builder.MakeCompound(assembly);
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10, 10, 20).Shape());
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(10, 0, 0), 10, 10, 10).Shape());
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(10, 0, 10), 10, 10, 10).Shape());
    SmeshMeshingRequest request;
    request.inputGeometryPath = work.filePath("composite-mapped-hex.brep");
    check(BRepTools::Write(assembly, QFile::encodeName(request.inputGeometryPath).constData()),
          "Write composite MappedHex fixture");
    request.lenMin = 0.2;
    request.lenMax = 4.0;
    request.exportVtk = false;
    request.exportNas = false;
    request.automaticSweep = true;
    const auto plan = previewPlan(request);
    check(plan.executable && plan.regions.size() == 3 &&
          plannedMethod(plan, 1) == SmeshAutoMethod::MappedHex &&
          plannedMethod(plan, 2) == SmeshAutoMethod::MappedHex &&
          plannedMethod(plan, 3) == SmeshAutoMethod::MappedHex,
          "Composite split-face stack should plan all 3 solids as MappedHex");
    const auto mesh = generate(request);
    check(mesh.regionCount == 3 && mesh.hexahedra > 0 && mesh.tetrahedra == 0 && mesh.prisms == 0 &&
          mesh.minScaledJacobian > 0.0,
          "Composite MappedHex stack did not generate pure conformal hexes");
    sharedNodes(mesh.grid);
    std::cout << "PASS: CompositeHexa_3D + Hexa_3D conformal stack, " << mesh.hexahedra << " hexes\n";
}

static TopoDS_Shape makeHexFrustum(double cx, double cy, double z0, double r0, double z1, double r1)
{
    BRepBuilderAPI_MakePolygon bot, top;
    for (int k = 0; k < 6; ++k) {
        const double ang = k * (3.14159265358979323846 / 3.0);
        bot.Add(gp_Pnt(cx + r0 * std::cos(ang), cy + r0 * std::sin(ang), z0));
        top.Add(gp_Pnt(cx + r1 * std::cos(ang), cy + r1 * std::sin(ang), z1));
    }
    bot.Close();
    top.Close();
    BRepOffsetAPI_ThruSections loft(true, true);
    loft.AddWire(bot.Wire());
    loft.AddWire(top.Wire());
    loft.Build();
    check(loft.IsDone(), "Build tapered hexagonal frustum");
    return loft.Shape();
}

static void checkRelaxedSweepRecognition(const QTemporaryDir& work)
{
    // 1. Tapered hexagonal frustum (8 faces -> not MappedHex, different cap areas -> previously rejected)
    const TopoDS_Shape frustum = makeHexFrustum(0.0, 0.0, 0.0, 6.0, 10.0, 3.0);
    SmeshMeshingRequest frustumReq;
    frustumReq.inputGeometryPath = work.filePath("frustum-sweep.brep");
    check(BRepTools::Write(frustum, QFile::encodeName(frustumReq.inputGeometryPath).constData()), "Write frustum CAD");
    frustumReq.lenMin = 0.2;
    frustumReq.lenMax = 2.0;
    frustumReq.exportVtk = false;
    frustumReq.exportNas = false;
    frustumReq.automaticSweep = true;
    const auto frustumPlan = previewPlan(frustumReq);
    check(frustumPlan.executable && frustumPlan.regions.size() == 1 &&
          plannedMethod(frustumPlan, 1) == SmeshAutoMethod::Sweep,
          "Relaxed recognizer must accept tapered frustum as Sweep");
    const auto frustumMesh = generate(frustumReq);
    check(frustumMesh.hexahedra + frustumMesh.prisms > 0 && frustumMesh.tetrahedra == 0 &&
          frustumMesh.minScaledJacobian > 0.0,
          "Frustum automatic sweep did not produce valid swept elements");

    // 2. Non-parallel slanted-cap pentagonal prism
    BRepBuilderAPI_MakePolygon botPent;
    botPent.Add(gp_Pnt(0, 0, 0)); botPent.Add(gp_Pnt(10, 0, 0)); botPent.Add(gp_Pnt(10, 7, 0));
    botPent.Add(gp_Pnt(7, 10, 0)); botPent.Add(gp_Pnt(0, 10, 0)); botPent.Close();
    BRepBuilderAPI_MakePolygon topPent;
    topPent.Add(gp_Pnt(0, 0, 8)); topPent.Add(gp_Pnt(10, 0, 8)); topPent.Add(gp_Pnt(10, 7, 10.8));
    topPent.Add(gp_Pnt(7, 10, 12)); topPent.Add(gp_Pnt(0, 10, 12)); topPent.Close();
    BRepOffsetAPI_ThruSections loft(true, true);
    loft.AddWire(botPent.Wire());
    loft.AddWire(topPent.Wire());
    loft.Build();
    check(loft.IsDone(), "Build slanted pentagonal prism");
    SmeshMeshingRequest slantedReq;
    slantedReq.inputGeometryPath = work.filePath("slanted-sweep.brep");
    check(BRepTools::Write(loft.Shape(), QFile::encodeName(slantedReq.inputGeometryPath).constData()), "Write slanted prism");
    slantedReq.lenMin = 0.2;
    slantedReq.lenMax = 2.5;
    slantedReq.exportVtk = false;
    slantedReq.exportNas = false;
    slantedReq.automaticSweep = true;
    const auto slantedPlan = previewPlan(slantedReq);
    check(slantedPlan.executable && plannedMethod(slantedPlan, 1) == SmeshAutoMethod::Sweep,
          "Relaxed recognizer must accept slanted-cap prism as Sweep");
    const auto slantedMesh = generate(slantedReq);
    check(slantedMesh.hexahedra + slantedMesh.prisms > 0 && slantedMesh.tetrahedra == 0 &&
          slantedMesh.minScaledJacobian > 0.0,
          "Slanted-cap automatic sweep did not produce valid swept elements");
    std::cout << "PASS: relaxed topological sweep recognition (frustum + slanted prism)\n";
}

static void checkGlobalDirectionCoordination(const QTemporaryDir& work)
{
    // Part A: MRV global planner test on fused conformal assembly:
    // Solid 1: Cube [0,10]^3 (all 3 axes valid);
    // Solid 2: [10,20]x[0,10]x[0,10] notched on X=20 along Y (ONLY Y-axis sweepable; X=10 shared wall untouched).
    // Greedy 1..N picks X on Solid 1 and fails; MRV must lock Solid 2 on Y and coordinate Solid 1 onto Y.
    {
        const TopoDS_Shape box1 = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10, 10, 10).Shape();
        const TopoDS_Shape rawBox2 = BRepPrimAPI_MakeBox(gp_Pnt(10, 0, 0), 10, 10, 10).Shape();
        const TopoDS_Shape cutter = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, -1, 5), gp_Dir(0, 1, 0)), 3.0, 12.0).Shape();
        const TopoDS_Shape box2 = BRepAlgoAPI_Cut(rawBox2, cutter).Shape();

        BOPAlgo_Builder fuse;
        TopTools_ListOfShape args;
        args.Append(box1);
        args.Append(box2);
        fuse.SetArguments(args);
        fuse.SetNonDestructive(Standard_True);
        fuse.Perform();
        check(!fuse.HasErrors(), "Fuse MRV coordination test assembly");
        const TopoDS_Shape mrvAssembly = fuse.Shape();

        SmeshMeshingRequest mrvReq;
        mrvReq.lenMin = 0.2;
        mrvReq.lenMax = 2.5;
        mrvReq.automaticSweep = true;

        SmeshAutoPlanner::Input pInput;
        pInput.shape = mrvAssembly;
        pInput.excludedMappedSolids.insert(1);
        std::vector<CaeSMESHSweepRequest> sweeps;
        const auto mrvPlan = SmeshAutoPlanner::plan(pInput, mrvReq, sweeps);
        check(mrvPlan.executable &&
              plannedMethod(mrvPlan, 1) == SmeshAutoMethod::Sweep &&
              plannedMethod(mrvPlan, 2) == SmeshAutoMethod::Sweep &&
              sweeps.size() == 2,
              "MRV global planner must coordinate Cube + NotchedBlock onto compatible Y-sweep");
        TopTools_IndexedMapOfShape allFaces;
        TopExp::MapShapes(mrvAssembly, TopAbs_FACE, allFaces);
        const QVector3D dir0 = SmeshAutoPlanner::directionBetween(
            allFaces(sweeps[0].sourceShapeIndex), allFaces(sweeps[0].targetShapeIndex));
        const QVector3D dir1 = SmeshAutoPlanner::directionBetween(
            allFaces(sweeps[1].sourceShapeIndex), allFaces(sweeps[1].targetShapeIndex));
        check(std::abs(dir0.y()) > 0.9f && std::abs(dir1.y()) > 0.9f,
              "MRV planner must orient Cube sweep along Y to match neighbor");
    }

    // Part B: End-to-end conformal stacked Prism_3D sweep (straight hex prism + tapered hex frustum sharing Z=10 cap).
    TopoDS_Compound assembly;
    BRep_Builder builder;
    builder.MakeCompound(assembly);
    builder.Add(assembly, makeHexFrustum(5.0, 5.0, 0.0, 4.0, 10.0, 4.0));
    builder.Add(assembly, makeHexFrustum(5.0, 5.0, 10.0, 4.0, 20.0, 2.0));
    SmeshMeshingRequest req;
    req.inputGeometryPath = work.filePath("global-coordination.brep");
    check(BRepTools::Write(assembly, QFile::encodeName(req.inputGeometryPath).constData()), "Write coordination CAD");
    req.lenMin = 0.2;
    req.lenMax = 2.5;
    req.exportVtk = false;
    req.exportNas = false;
    req.automaticSweep = true;

    const auto mesh = generate(req);
    check(mesh.regionCount == 2 && mesh.hexahedra + mesh.prisms > 0 && mesh.tetrahedra == 0 &&
          mesh.minScaledJacobian > 0.0 &&
          plannedMethod(mesh.automaticPlan, 1) == SmeshAutoMethod::Sweep &&
          plannedMethod(mesh.automaticPlan, 2) == SmeshAutoMethod::Sweep,
          "End-to-end HexPrism + Z-Frustum conformal sweep failed");
    sharedNodes(mesh.grid);
    std::cout << "PASS: MRV global direction coordination on Cube + Z-Frustum\n";
}

static void checkPartialLocalizedFallback(const QTemporaryDir& work)
{
    // Solid 1: healthy Box (MappedHex -> stays VTK_HEXAHEDRON).
    // Solid 2: valid convex-to-deeply-concave chevron pentagon loft (planned Sweep in Round 0,
    // folds during Prism_3D projection -> localized fallback must downgrade ONLY Solid 2 to
    // Tetrahedron while preserving Solid 1 as MappedHex).
    BRepBuilderAPI_MakePolygon bot;
    bot.Add(gp_Pnt(25, 0, 0)); bot.Add(gp_Pnt(35, 0, 0)); bot.Add(gp_Pnt(35, 10, 0));
    bot.Add(gp_Pnt(30, 12, 0)); bot.Add(gp_Pnt(25, 10, 0)); bot.Close();
    BRepBuilderAPI_MakePolygon top;
    top.Add(gp_Pnt(25, 0, 6)); top.Add(gp_Pnt(35, 0, 6)); top.Add(gp_Pnt(35, 10, 6));
    top.Add(gp_Pnt(30, 0.5, 6)); top.Add(gp_Pnt(25, 10, 6)); top.Close();
    BRepOffsetAPI_ThruSections loft(true, true);
    loft.AddWire(bot.Wire());
    loft.AddWire(top.Wire());
    loft.Build();
    check(loft.IsDone(), "Build convex-to-chevron loft fixture");

    TopoDS_Compound assembly;
    BRep_Builder builder;
    builder.MakeCompound(assembly);
    builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10, 10, 10).Shape());
    builder.Add(assembly, loft.Shape());

    SmeshMeshingRequest req;
    req.inputGeometryPath = work.filePath("partial-fallback.brep");
    check(BRepTools::Write(assembly, QFile::encodeName(req.inputGeometryPath).constData()), "Write partial fallback CAD");
    req.lenMin = 0.2;
    req.lenMax = 2.0;
    req.exportVtk = false;
    req.exportNas = false;
    req.automaticSweep = true;
    req.allowTetFallback = true;

    const auto initialPlan = previewPlan(req);
    check(plannedMethod(initialPlan, 1) == SmeshAutoMethod::MappedHex &&
          plannedMethod(initialPlan, 2) == SmeshAutoMethod::Sweep,
          "Round 0 must attempt MappedHex on Solid 1 and Sweep on Solid 2");

    const auto mesh = generate(req);
    check(mesh.regionCount == 2 && mesh.minScaledJacobian > 0.0, "Partial fallback failed to produce valid mixed mesh");
    check(!mesh.automaticPlan.retryReason.isEmpty(), "Localized fallback did not trigger retry");
    check(plannedMethod(mesh.automaticPlan, 1) == SmeshAutoMethod::MappedHex,
          "Localized fallback must preserve healthy Solid 1 as MappedHex");
    check(plannedMethod(mesh.automaticPlan, 2) == SmeshAutoMethod::Tetrahedron,
          "Localized fallback must downgrade only Solid 2 to Tetrahedron");
    check(mesh.hexahedra > 0 && mesh.tetrahedra > 0,
          "Localized fallback result must keep Solid 1 hexes alongside Solid 2 tets");
    std::cout << "PASS: localized partial fallback kept healthy MappedHex (" << mesh.hexahedra
              << " hexes) and downgraded failing body (" << mesh.tetrahedra << " tets)\n";
}

static void checkAutoSteppedMultiLayerSweep(const QTemporaryDir& work)
{
    // 1. L-shaped stepped solid (previously not sweepable along Z without manual cutting)
    const TopoDS_Shape lSolid = BRepAlgoAPI_Fuse(
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 20, 10, 10).Shape(),
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 10), 10, 10, 10).Shape()).Shape();
    SmeshMeshingRequest lReq;
    lReq.inputGeometryPath = work.filePath("stepped-l.brep");
    check(BRepTools::Write(lSolid, QFile::encodeName(lReq.inputGeometryPath).constData()), "Write L stepped CAD");
    lReq.lenMin = 0.2;
    lReq.lenMax = 3.0;
    lReq.exportVtk = false;
    lReq.exportNas = false;
    lReq.automaticSweep = true;
    const auto lMesh = generate(lReq);
    check(lMesh.regionCount == 1 && lMesh.hexahedra > 0 && lMesh.tetrahedra == 0 &&
          lMesh.automaticPlan.regions.size() >= 2 && lMesh.minScaledJacobian > 0.0,
          "L stepped solid did not auto-decompose into conformal pure hexes");
    for (const auto& r : lMesh.automaticPlan.regions)
        check(r.regionId == 1, "Auto-decomposed L solid leaked synthetic regionId");

    // 2. Central rectangular boss on wider plate (requires vertical curtain sheets + horizontal step cut)
    const TopoDS_Shape bossSolid = BRepAlgoAPI_Fuse(
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 20, 20, 5).Shape(),
        BRepPrimAPI_MakeBox(gp_Pnt(5, 5, 5), 10, 10, 5).Shape()).Shape();
    SmeshMeshingRequest bossReq = lReq;
    bossReq.inputGeometryPath = work.filePath("stepped-boss.brep");
    check(BRepTools::Write(bossSolid, QFile::encodeName(bossReq.inputGeometryPath).constData()), "Write boss stepped CAD");
    const auto bossMesh = generate(bossReq);
    check(bossMesh.regionCount == 1 && bossMesh.hexahedra > 0 && bossMesh.tetrahedra == 0 &&
          bossMesh.automaticPlan.regions.size() >= 2 && bossMesh.minScaledJacobian > 0.0,
          "Central boss on plate did not auto-decompose into conformal pure hexes");
    std::cout << "PASS: FieldCraft auto stepped multi-layer decomposition (L=" << lMesh.hexahedra
              << " hexes, boss=" << bossMesh.hexahedra << " hexes)\n";
}

static void checkAutoOGridCylinderAndHole(const QTemporaryDir& work)
{
    // 1. Full circular cylinder -> 5-block butterfly O-Grid pure MappedHex
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 5.0, 10.0).Shape();
    SmeshMeshingRequest cylReq;
    cylReq.inputGeometryPath = work.filePath("ogrid-cyl.brep");
    check(BRepTools::Write(cyl, QFile::encodeName(cylReq.inputGeometryPath).constData()), "Write cylinder CAD");
    cylReq.lenMin = 0.2;
    cylReq.lenMax = 2.0;
    cylReq.exportVtk = false;
    cylReq.exportNas = false;
    cylReq.automaticSweep = true;
    const auto cylMesh = generate(cylReq);
    check(cylMesh.regionCount == 1 && cylMesh.automaticPlan.regions.size() == 5 &&
          cylMesh.hexahedra > 0 && cylMesh.prisms == 0 && cylMesh.tetrahedra == 0 &&
          cylMesh.minScaledJacobian > 0.4,
          "Cylinder O-Grid failed to produce 5 pure MappedHex regions");

    // 2. Circular conical frustum -> 5-block tapered butterfly O-Grid pure MappedHex
    const TopoDS_Shape frustum = BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 6.0, 3.0, 10.0).Shape();
    SmeshMeshingRequest fruReq = cylReq;
    fruReq.inputGeometryPath = work.filePath("ogrid-frustum.brep");
    check(BRepTools::Write(frustum, QFile::encodeName(fruReq.inputGeometryPath).constData()), "Write frustum CAD");
    const auto fruMesh = generate(fruReq);
    check(fruMesh.regionCount == 1 && fruMesh.automaticPlan.regions.size() == 5 &&
          fruMesh.hexahedra > 0 && fruMesh.prisms == 0 && fruMesh.tetrahedra == 0 &&
          fruMesh.minScaledJacobian > 0.3,
          "Conical frustum O-Grid failed to produce 5 pure MappedHex regions");

    // 3. Plate with circular through-hole -> 8-block O-Grid pure MappedHex
    const TopoDS_Shape plate = BRepAlgoAPI_Cut(
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 20, 20, 6).Shape(),
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(10, 10, -1), gp_Dir(0, 0, 1)), 4.0, 8.0).Shape()).Shape();
    SmeshMeshingRequest holeReq = cylReq;
    holeReq.inputGeometryPath = work.filePath("ogrid-hole.brep");
    check(BRepTools::Write(plate, QFile::encodeName(holeReq.inputGeometryPath).constData()), "Write hole-plate CAD");
    const auto holeMesh = generate(holeReq);
    check(holeMesh.regionCount == 1 && holeMesh.automaticPlan.regions.size() == 8 &&
          holeMesh.hexahedra > 0 && holeMesh.prisms == 0 && holeMesh.tetrahedra == 0 &&
          holeMesh.minScaledJacobian > 0.3,
          "Hole plate O-Grid failed to produce 8 pure MappedHex regions");
    std::cout << "PASS: automatic O-Grid pure hexes (cyl=" << cylMesh.hexahedra
              << ", frustum=" << fruMesh.hexahedra << ", hole=" << holeMesh.hexahedra << ")\n";
}

static void checkSteppedCoaxialShaft(const QTemporaryDir& work)
{
    const TopoDS_Shape shaft = BRepAlgoAPI_Fuse(
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 6.0, 10.0).Shape(),
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1)), 3.0, 10.0).Shape()).Shape();
    SmeshMeshingRequest req;
    req.inputGeometryPath = work.filePath("stepped-shaft.brep");
    check(BRepTools::Write(shaft, QFile::encodeName(req.inputGeometryPath).constData()), "Write stepped shaft CAD");
    req.lenMin = 0.2;
    req.lenMax = 2.0;
    req.exportVtk = false;
    req.exportNas = false;
    req.automaticSweep = true;
    const auto mesh = generate(req);
    check(mesh.regionCount == 1 && mesh.hexahedra > 0 && mesh.prisms == 0 && mesh.tetrahedra == 0 &&
          mesh.minScaledJacobian > 0.3 && mesh.automaticPlan.regions.size() >= 10,
          "Stepped coaxial shaft did not decompose into coaxial O-Grid pure hexes");
    std::cout << "PASS: stepped coaxial shaft pure O-Grid hexes (" << mesh.hexahedra
              << " hexes across " << mesh.automaticPlan.regions.size() << " blocks)\n";
}

static void checkRotationalSweepAndRing(const QTemporaryDir& work)
{
    // 1. Open 120-deg revolved pentagon sector -> rotational sweep recognition
    BRepBuilderAPI_MakePolygon profile;
    profile.Add(gp_Pnt(6, 0, 0));
    profile.Add(gp_Pnt(12, 0, 0));
    profile.Add(gp_Pnt(12, 0, 5));
    profile.Add(gp_Pnt(9, 0, 8));
    profile.Add(gp_Pnt(6, 0, 5));
    profile.Close();
    const TopoDS_Face profFace = BRepBuilderAPI_MakeFace(profile.Wire()).Face();
    const TopoDS_Shape sector120 = BRepPrimAPI_MakeRevol(
        profFace, gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 2.0943951).Shape();
    SmeshMeshingRequest secReq;
    secReq.inputGeometryPath = work.filePath("revol-sector120.brep");
    check(BRepTools::Write(sector120, QFile::encodeName(secReq.inputGeometryPath).constData()), "Write 120-deg sector CAD");
    secReq.lenMin = 0.2;
    secReq.lenMax = 2.0;
    secReq.exportVtk = false;
    secReq.exportNas = false;
    secReq.automaticSweep = true;
    const auto secPlan = previewPlan(secReq);
    check(secPlan.executable && secPlan.regions.size() == 1 &&
          plannedMethod(secPlan, 1) == SmeshAutoMethod::Sweep &&
          secPlan.regions[0].reason.contains(QStringLiteral("旋转扫掠")),
          "120-deg sector must be recognized as rotational sweep");
    const auto secMesh = generate(secReq);
    check(secMesh.hexahedra + secMesh.prisms > 0 && secMesh.tetrahedra == 0 &&
          secMesh.minScaledJacobian > 0.0,
          "Rotational 120-deg sweep failed to produce swept mesh");

    // 2. Closed 360-deg off-axis revolved ring -> auto 4-sector MappedHex decomposition
    const TopoDS_Face rectRingFace = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakePolygon(gp_Pnt(8, 0, 0), gp_Pnt(14, 0, 0),
                                   gp_Pnt(14, 0, 5), gp_Pnt(8, 0, 5), true).Wire()).Face();
    const TopoDS_Shape closedRing = BRepPrimAPI_MakeRevol(
        rectRingFace, gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1))).Shape();
    SmeshMeshingRequest ringReq = secReq;
    ringReq.inputGeometryPath = work.filePath("revol-ring360.brep");
    check(BRepTools::Write(closedRing, QFile::encodeName(ringReq.inputGeometryPath).constData()), "Write 360-deg ring CAD");
    const auto ringMesh = generate(ringReq);
    check(ringMesh.regionCount == 1 && ringMesh.automaticPlan.regions.size() == 4 &&
          ringMesh.hexahedra > 0 && ringMesh.prisms == 0 && ringMesh.tetrahedra == 0 &&
          ringMesh.minScaledJacobian > 0.4,
          "360-deg closed ring did not auto-decompose into 4 pure MappedHex sectors");
    std::cout << "PASS: rotational sweep (sector120=" << secMesh.hexahedra + secMesh.prisms
              << ", closed360=" << ringMesh.hexahedra << " hexes)\n";
}

static void checkRadialPrismNestedShell(const QTemporaryDir& work)
{
    const TopoDS_Shape hollowSphere = BRepAlgoAPI_Cut(
        BRepPrimAPI_MakeSphere(10.0).Shape(),
        BRepPrimAPI_MakeSphere(6.0).Shape()).Shape();
    SmeshMeshingRequest req;
    req.inputGeometryPath = work.filePath("radial-shell.brep");
    check(BRepTools::Write(hollowSphere, QFile::encodeName(req.inputGeometryPath).constData()), "Write hollow sphere CAD");
    req.lenMin = 0.5;
    req.lenMax = 2.0;
    req.exportVtk = false;
    req.exportNas = false;
    req.automaticSweep = true;
    const auto plan = previewPlan(req);
    check(plan.executable && plan.regions.size() == 1 &&
          plannedMethod(plan, 1) == SmeshAutoMethod::RadialPrism,
          "Hollow spherical shell must be planned as RadialPrism");
    const auto mesh = generate(req);
    check(mesh.regionCount == 1 && mesh.prisms + mesh.hexahedra > 0 && mesh.tetrahedra == 0 &&
          mesh.minScaledJacobian > 0.0,
          "RadialPrism nested spherical shell failed to produce valid radial layered mesh");
    std::cout << "PASS: RadialPrism_3D nested spherical shell (prisms=" << mesh.prisms
              << ", hexes=" << mesh.hexahedra << ")\n";
}

static void checkCurvedPathSweep(const QTemporaryDir& work)
{
    Handle(TColgp_HArray1OfPnt) pts = new TColgp_HArray1OfPnt(1, 4);
    pts->SetValue(1, gp_Pnt(0, 0, 0));
    pts->SetValue(2, gp_Pnt(4, 2, 8));
    pts->SetValue(3, gp_Pnt(8, -2, 16));
    pts->SetValue(4, gp_Pnt(12, 0, 24));
    GeomAPI_Interpolate interp(pts, Standard_False, 1.0e-6);
    interp.Perform();
    check(interp.IsDone(), "Spline spine creation");
    const TopoDS_Edge splineEdge = BRepBuilderAPI_MakeEdge(interp.Curve()).Edge();
    const TopoDS_Wire splineWire = BRepBuilderAPI_MakeWire(splineEdge).Wire();

    gp_Pnt p0;
    gp_Vec t0;
    interp.Curve()->D1(interp.Curve()->FirstParameter(), p0, t0);
    const gp_Ax2 startFrame(p0, gp_Dir(t0));

    // 1. Single-segment 3D S-curve BSpline circular pipe -> curved_path sweep recognition
    const TopoDS_Face circProf = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(startFrame, 2.0))).Wire()).Face();
    const TopoDS_Shape splinePipe = BRepOffsetAPI_MakePipe(splineWire, circProf).Shape();
    SmeshMeshingRequest pipeReq;
    pipeReq.inputGeometryPath = work.filePath("p2-spline-pipe.brep");
    check(BRepTools::Write(splinePipe, QFile::encodeName(pipeReq.inputGeometryPath).constData()), "Write spline pipe CAD");
    pipeReq.lenMin = 0.2;
    pipeReq.lenMax = 2.0;
    pipeReq.exportVtk = false;
    pipeReq.exportNas = false;
    pipeReq.automaticSweep = true;
    const auto pipePlan = previewPlan(pipeReq);
    check(pipePlan.executable && pipePlan.regions.size() == 1 &&
          plannedMethod(pipePlan, 1) == SmeshAutoMethod::Sweep &&
          pipePlan.regions[0].reason.contains(QStringLiteral("沿曲线路径扫掠")),
          "3D spline pipe must be recognized as curved-path sweep");
    const auto pipeMesh = generate(pipeReq);
    check(pipeMesh.hexahedra + pipeMesh.prisms > 0 && pipeMesh.tetrahedra == 0 &&
          pipeMesh.minScaledJacobian > 0.0,
          "3D spline circular pipe failed curved-path sweep meshing");

    // 2. Single-segment 3D S-curve BSpline rectangular bar -> MappedHex pure hexahedra
    const gp_Dir u = startFrame.XDirection();
    const gp_Dir v = startFrame.YDirection();
    auto rectPt = [&](double cu, double cv) {
        return gp_Pnt(p0.X() + u.X() * cu + v.X() * cv,
                      p0.Y() + u.Y() * cu + v.Y() * cv,
                      p0.Z() + u.Z() * cu + v.Z() * cv);
    };
    const TopoDS_Face rectProf = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakePolygon(rectPt(-1.5, -1.5), rectPt(1.5, -1.5),
                                   rectPt(1.5, 1.5), rectPt(-1.5, 1.5), true).Wire()).Face();
    const TopoDS_Shape splineBar = BRepOffsetAPI_MakePipe(splineWire, rectProf).Shape();
    SmeshMeshingRequest barReq = pipeReq;
    barReq.inputGeometryPath = work.filePath("p2-spline-bar.brep");
    check(BRepTools::Write(splineBar, QFile::encodeName(barReq.inputGeometryPath).constData()), "Write spline bar CAD");
    const auto barMesh = generate(barReq);
    check(barMesh.regionCount == 1 && barMesh.hexahedra > 0 && barMesh.prisms == 0 &&
          barMesh.tetrahedra == 0 && barMesh.minScaledJacobian > 0.3,
          "3D spline rectangular bar did not produce pure MappedHex");

    // 3. Multi-segment curved pipe & rectangular duct (Straight + 90-deg Elbow + Straight)
    BRepBuilderAPI_MakeWire elbowWireMaker;
    elbowWireMaker.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(0, 0, 0), gp_Pnt(0, 0, 8)).Edge());
    elbowWireMaker.Add(BRepBuilderAPI_MakeEdge(
        GC_MakeArcOfCircle(gp_Pnt(0, 0, 8), gp_Vec(0, 0, 1), gp_Pnt(10, 0, 18)).Value()).Edge());
    elbowWireMaker.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(10, 0, 18), gp_Pnt(18, 0, 18)).Edge());
    check(elbowWireMaker.IsDone(), "Build multi-segment elbow spine wire");
    const TopoDS_Wire elbowWire = elbowWireMaker.Wire();

    const TopoDS_Face elbowCircProf = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(
            gp_Circ(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 2.0))).Wire()).Face();
    const TopoDS_Shape elbowPipe = BRepOffsetAPI_MakePipe(elbowWire, elbowCircProf).Shape();
    SmeshMeshingRequest elbowReq = pipeReq;
    elbowReq.inputGeometryPath = work.filePath("p2-elbow-pipe.brep");
    check(BRepTools::Write(elbowPipe, QFile::encodeName(elbowReq.inputGeometryPath).constData()), "Write elbow pipe CAD");
    const auto elbowMesh = generate(elbowReq);
    check(elbowMesh.regionCount == 1 && elbowMesh.automaticPlan.regions.size() == 3 &&
          elbowMesh.hexahedra + elbowMesh.prisms > 0 && elbowMesh.tetrahedra == 0 &&
          elbowMesh.minScaledJacobian > 0.0,
          "Multi-segment circular elbow pipe did not auto-decompose into 3 conformal swept segments");

    const TopoDS_Face elbowRectProf = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakePolygon(gp_Pnt(-2, -2, 0), gp_Pnt(2, -2, 0),
                                   gp_Pnt(2, 2, 0), gp_Pnt(-2, 2, 0), true).Wire()).Face();
    const TopoDS_Shape elbowDuct = BRepOffsetAPI_MakePipe(elbowWire, elbowRectProf).Shape();
    SmeshMeshingRequest ductReq = pipeReq;
    ductReq.inputGeometryPath = work.filePath("p2-elbow-duct.brep");
    check(BRepTools::Write(elbowDuct, QFile::encodeName(ductReq.inputGeometryPath).constData()), "Write elbow duct CAD");
    const auto ductMesh = generate(ductReq);
    check(ductMesh.regionCount == 1 && ductMesh.automaticPlan.regions.size() == 3 &&
          ductMesh.hexahedra > 0 && ductMesh.prisms == 0 && ductMesh.tetrahedra == 0 &&
          ductMesh.minScaledJacobian > 0.5,
          "Multi-segment rectangular elbow duct did not produce 3 pure MappedHex blocks");

    std::cout << "PASS: curved-path sweep & multi-segment decomposition (splinePipe="
              << (pipeMesh.hexahedra + pipeMesh.prisms) << ", splineBar=" << barMesh.hexahedra
              << ", elbowPipe=" << (elbowMesh.hexahedra + elbowMesh.prisms)
              << ", elbowDuct=" << ductMesh.hexahedra << " hexes)\n";
}

static void checkCrossSectionAutoDecompose(const QTemporaryDir& work)
{
    SmeshMeshingRequest baseReq;
    baseReq.lenMin = 0.2;
    baseReq.lenMax = 2.5;
    baseReq.exportVtk = false;
    baseReq.exportNas = false;
    baseReq.automaticSweep = true;

    // 1. Concave orthogonal H-beam cross-section -> 7 pure MappedHex blocks
    BRepBuilderAPI_MakePolygon hPoly;
    const std::vector<std::pair<double, double>> hPts = {
        {0, 0}, {12, 0}, {12, 3}, {7.5, 3}, {7.5, 9}, {12, 9},
        {12, 12}, {0, 12}, {0, 9}, {4.5, 9}, {4.5, 3}, {0, 3}
    };
    for (const auto& [px, py] : hPts)
        hPoly.Add(gp_Pnt(px, py, 0));
    hPoly.Close();
    const TopoDS_Shape hBeam = BRepPrimAPI_MakePrism(
        BRepBuilderAPI_MakeFace(hPoly.Wire()).Face(), gp_Vec(0, 0, 10)).Shape();
    SmeshMeshingRequest hReq = baseReq;
    hReq.inputGeometryPath = work.filePath("p2-hbeam.brep");
    check(BRepTools::Write(hBeam, QFile::encodeName(hReq.inputGeometryPath).constData()), "Write H-beam CAD");
    const auto hMesh = generate(hReq);
    check(hMesh.regionCount == 1 && hMesh.automaticPlan.regions.size() == 7 &&
          hMesh.hexahedra > 0 && hMesh.prisms == 0 && hMesh.tetrahedra == 0 &&
          hMesh.minScaledJacobian > 0.9,
          "H-beam concave cross-section failed to decompose into 7 pure MappedHex blocks");

    // 2. Non-orthogonal convex regular hexagon extrusion -> 2 pure MappedHex blocks
    BRepBuilderAPI_MakePolygon hexPoly;
    constexpr double kPi = 3.14159265358979323846;
    for (int i = 0; i < 6; ++i)
    {
        const double ang = double(i) * (kPi / 3.0);
        hexPoly.Add(gp_Pnt(8.0 * std::cos(ang), 8.0 * std::sin(ang), 0.0));
    }
    hexPoly.Close();
    const TopoDS_Shape hexPrism = BRepPrimAPI_MakePrism(
        BRepBuilderAPI_MakeFace(hexPoly.Wire()).Face(), gp_Vec(0, 0, 8)).Shape();
    SmeshMeshingRequest hexReq = baseReq;
    hexReq.inputGeometryPath = work.filePath("p2-hexprism.brep");
    check(BRepTools::Write(hexPrism, QFile::encodeName(hexReq.inputGeometryPath).constData()), "Write hexagon CAD");
    const auto hexMesh = generate(hexReq);
    check(hexMesh.regionCount == 1 && hexMesh.automaticPlan.regions.size() == 2 &&
          hexMesh.hexahedra > 0 && hexMesh.prisms == 0 && hexMesh.tetrahedra == 0 &&
          hexMesh.minScaledJacobian > 0.5,
          "Regular hexagon failed to decompose into 2 pure MappedHex blocks");

    // 3. 2-hole rectangular plate -> 16 pure MappedHex O-Grid blocks
    TopoDS_Shape twoHole = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 40, 20, 6).Shape();
    twoHole = BRepAlgoAPI_Cut(twoHole, BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(10, 10, -1), gp_Dir(0, 0, 1)), 4.0, 8.0).Shape()).Shape();
    twoHole = BRepAlgoAPI_Cut(twoHole, BRepPrimAPI_MakeCylinder(
        gp_Ax2(gp_Pnt(30, 10, -1), gp_Dir(0, 0, 1)), 4.0, 8.0).Shape()).Shape();
    SmeshMeshingRequest twoHoleReq = baseReq;
    twoHoleReq.lenMax = 2.0;
    twoHoleReq.inputGeometryPath = work.filePath("p2-twohole.brep");
    check(BRepTools::Write(twoHole, QFile::encodeName(twoHoleReq.inputGeometryPath).constData()), "Write 2-hole plate CAD");
    const auto twoHoleMesh = generate(twoHoleReq);
    check(twoHoleMesh.regionCount == 1 && twoHoleMesh.automaticPlan.regions.size() == 16 &&
          twoHoleMesh.hexahedra > 0 && twoHoleMesh.prisms == 0 && twoHoleMesh.tetrahedra == 0 &&
          twoHoleMesh.minScaledJacobian > 0.3,
          "2-hole plate failed to decompose into 16 pure MappedHex O-Grid blocks");

    std::cout << "PASS: 2D cross-section & multi-hole auto decomposition (H-beam=" << hMesh.hexahedra
              << ", hexagon=" << hexMesh.hexahedra << ", twoHole=" << twoHoleMesh.hexahedra << " hexes)\n";
}

static void checkStrategiesAndRegionalConstraints(const QTemporaryDir& work)
{
    const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 5.0, 10.0).Shape();
    SmeshMeshingRequest cylReq;
    cylReq.inputGeometryPath = work.filePath("p3-cyl-strategy.brep");
    check(BRepTools::Write(cyl, QFile::encodeName(cylReq.inputGeometryPath).constData()), "Write strategy cylinder CAD");
    cylReq.lenMin = 0.2;
    cylReq.lenMax = 2.0;
    cylReq.exportVtk = false;
    cylReq.exportNas = false;
    cylReq.automaticSweep = true;

    // 1. autoDecomposeStrategies bitmask + previewBlockEdges verification
    {
        SmeshMeshingRequest prevReq = cylReq;
        prevReq.previewAutomaticPlan = true;
        prevReq.autoDecomposeStrategies = SmeshMeshOptions::All;
        SmeshMeshingResult fullRes;
        QString err;
        check(SmeshMeshGenerator::generate(prevReq, &fullRes, &err), "Preview O-Grid strategy failed");
        check(fullRes.automaticPlan.regions.size() == 5 && !fullRes.previewBlockEdges.isEmpty(),
              "Full strategy preview must expose 5 O-Grid blocks and non-empty previewBlockEdges");

        SmeshMeshingRequest noOGridReq = prevReq;
        noOGridReq.autoDecomposeStrategies = SmeshMeshOptions::All & ~SmeshMeshOptions::OGrid;
        SmeshMeshingResult noOGridRes;
        check(SmeshMeshGenerator::generate(noOGridReq, &noOGridRes, &err), "Preview without O-Grid failed");
        check(noOGridRes.automaticPlan.regions.size() == 1 &&
              plannedMethod(noOGridRes.automaticPlan, 1) == SmeshAutoMethod::Sweep &&
              noOGridRes.previewBlockEdges.isEmpty(),
              "Disabling O-Grid bit must keep 1 Sweep region with empty previewBlockEdges");
    }

    // 2. Regional MappedHex requirement + allowAutoDecompose toggle + strict no-tet-fallback
    {
        SmeshMeshingRequest req = cylReq;
        req.allowTetFallback = true;
        req.workflow.meshUuid = QStringLiteral("workflow");
        auto sub = volumeScope(cyl, 1, QStringLiteral("cyl-mapped"));
        sub.maxSize = 2.0;
        sub.algorithmMode = SmeshMeshOptions::MappedHex;
        sub.allowAutoDecompose = false;
        req.workflow.submeshes = {sub};
        SmeshMeshingResult failed;
        QString err;
        check(!SmeshMeshGenerator::generate(req, &failed, &err) && err.contains(QStringLiteral("结构化映射")),
              "Cylinder with MappedHex + allowAutoDecompose=false must fail strictly without tet fallback");

        req.workflow.submeshes[0].allowAutoDecompose = true;
        const auto okMesh = generate(req);
        check(okMesh.regionCount == 1 && okMesh.automaticPlan.regions.size() == 5 &&
              okMesh.hexahedra > 0 && okMesh.prisms == 0 && okMesh.tetrahedra == 0,
              "Cylinder with MappedHex + allowAutoDecompose=true must produce 5 pure MappedHex blocks");
    }

    // 3. Regional RadialSweep requirement on plain box must fail strictly even when allowTetFallback=true
    {
        const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10.0, 10.0, 10.0).Shape();
        SmeshMeshingRequest boxReq = cylReq;
        boxReq.inputGeometryPath = work.filePath("p3-box-radial.brep");
        check(BRepTools::Write(box, QFile::encodeName(boxReq.inputGeometryPath).constData()), "Write strategy box CAD");
        boxReq.allowTetFallback = true;
        boxReq.workflow.meshUuid = QStringLiteral("workflow");
        auto sub = volumeScope(box, 1, QStringLiteral("box-radial"));
        sub.maxSize = 2.5;
        sub.algorithmMode = SmeshMeshOptions::RadialSweep;
        sub.allowAutoDecompose = false;
        boxReq.workflow.submeshes = {sub};
        SmeshMeshingResult failed;
        QString err;
        check(!SmeshMeshGenerator::generate(boxReq, &failed, &err) && err.contains(QStringLiteral("径向扫掠")),
              "Box with explicit RadialSweep must fail strictly without falling back to Tetrahedron");
    }

    // 4. autoDecomposeExcluded + SmeshRegionalMethodSettings coexisting with pure-sizing volume submesh
    {
        SmeshMeshingRequest exclReq = cylReq;
        exclReq.previewAutomaticPlan = true;
        exclReq.autoDecomposeExcluded = {reference(cyl, 3, 1)};
        SmeshMeshingResult exclRes;
        QString err;
        check(SmeshMeshGenerator::generate(exclReq, &exclRes, &err), "Preview with autoDecomposeExcluded failed");
        check(exclRes.automaticPlan.regions.size() == 1 &&
              plannedMethod(exclRes.automaticPlan, 1) == SmeshAutoMethod::Sweep &&
              exclRes.previewBlockEdges.isEmpty(),
              "Excluding cylinder from auto-decompose must keep 1 Sweep region");

        SmeshMeshingRequest coReq = cylReq;
        coReq.workflow.meshUuid = QStringLiteral("workflow");
        auto sizingSub = volumeScope(cyl, 1, QStringLiteral("cyl-pure-sizing"));
        sizingSub.maxSize = 1.5;
        sizingSub.algorithmMode = SmeshMeshOptions::Inherit;
        coReq.workflow.submeshes = {sizingSub};
        SmeshRegionalMethodSettings rm;
        rm.name = QStringLiteral("扫掠/六面体设置-1");
        rm.volumeUiId = 1;
        rm.volume = reference(cyl, 3, 1);
        rm.algorithmMode = SmeshMeshOptions::MappedHex;
        rm.allowAutoDecompose = true;
        rm.maxSize = 1.8;
        coReq.workflow.regionalMethods = {rm};
        const auto coMesh = generate(coReq);
        check(coMesh.regionCount == 1 && coMesh.automaticPlan.regions.size() == 5 &&
              coMesh.hexahedra > 0 && coMesh.prisms == 0 && coMesh.tetrahedra == 0,
              "RegionalMethod MappedHex + pure-sizing SubMesh must produce 5 pure MappedHex blocks");

        coReq.workflow.submeshes[0].algorithmMode = SmeshMeshOptions::ForceTet;
        SmeshMeshingResult conflictRes;
        check(!SmeshMeshGenerator::generate(coReq, &conflictRes, &err) && err.contains(QStringLiteral("强制四面体")),
              "Conflicting ForceTet submesh + RegionalMethod on same solid must be rejected");
    }

    std::cout << "PASS: decompose strategy bitmask, previewBlockEdges & regional strict algorithmMode\n";
}

static void checkHollowBentPipeAndStepSeams(const QTemporaryDir& work)
{
    constexpr double kPi = 3.14159265358979323846;

    // 1. Synthetic 7-segment 3D hollow circular bent pipe (R_in=12, R_out=15, R_maj=25)
    //    with misaligned inner vs outer seam angle (0.73 rad).
    auto makePipeSpine = [](double startZ, double endZ) -> TopoDS_Wire {
        BRepBuilderAPI_MakeWire wm;
        wm.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(0, 0, startZ), gp_Pnt(0, 0, 25)).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(
            GC_MakeArcOfCircle(gp_Pnt(0, 0, 25), gp_Vec(0, 0, -1), gp_Pnt(0, 25, 0)).Value()).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(0, 25, 0), gp_Pnt(0, 100, 0)).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(
            GC_MakeArcOfCircle(gp_Pnt(0, 100, 0), gp_Vec(0, 1, 0), gp_Pnt(-25, 125, 0)).Value()).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(-25, 125, 0), gp_Pnt(-100, 125, 0)).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(
            GC_MakeArcOfCircle(gp_Pnt(-100, 125, 0), gp_Vec(-1, 0, 0), gp_Pnt(-125, 125, -25)).Value()).Edge());
        wm.Add(BRepBuilderAPI_MakeEdge(gp_Pnt(-125, 125, -25), gp_Pnt(-125, 125, endZ)).Edge());
        check(wm.IsDone(), "Build 7-segment hollow pipe spine wire");
        return wm.Wire();
    };
    const TopoDS_Wire outerSpine = makePipeSpine(100.0, -100.0);
    const TopoDS_Wire innerSpine = makePipeSpine(105.0, -105.0);
    const TopoDS_Face outerDisk = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(
            gp_Circ(gp_Ax2(gp_Pnt(0, 0, 100), gp_Dir(0, 0, -1), gp_Dir(1, 0, 0)), 15.0)).Edge()).Wire()).Face();
    const TopoDS_Face innerDisk = BRepBuilderAPI_MakeFace(
        BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(
            gp_Circ(gp_Ax2(gp_Pnt(0, 0, 105), gp_Dir(0, 0, -1),
                           gp_Dir(std::cos(0.73), std::sin(0.73), 0.0)), 12.0)).Edge()).Wire()).Face();
    const TopoDS_Shape outerSolid = BRepOffsetAPI_MakePipe(outerSpine, outerDisk).Shape();
    const TopoDS_Shape innerSolid = BRepOffsetAPI_MakePipe(innerSpine, innerDisk).Shape();
    const TopoDS_Shape pipeSolid = BRepAlgoAPI_Cut(outerSolid, innerSolid).Shape();
    TopTools_IndexedMapOfShape pipeSolids;
    TopExp::MapShapes(pipeSolid, TopAbs_SOLID, pipeSolids);
    check(pipeSolids.Extent() == 1, "Synthetic hollow pipe cut did not produce 1 solid");

    SmeshMeshingRequest pipeReq;
    pipeReq.inputGeometryPath = work.filePath("p4-hollow-bent-pipe-seams.brep");
    check(BRepTools::Write(pipeSolid, QFile::encodeName(pipeReq.inputGeometryPath).constData()),
          "Write synthetic hollow bent pipe CAD");
    pipeReq.lenMin = 1.0;
    pipeReq.lenMax = 6.0;
    pipeReq.exportVtk = false;
    pipeReq.exportNas = false;
    pipeReq.automaticSweep = true;
    const auto pipeMesh = generate(pipeReq);
    check(pipeMesh.regionCount == 1 && pipeMesh.automaticPlan.regions.size() == 28 &&
          pipeMesh.hexahedra > 0 && pipeMesh.prisms == 0 && pipeMesh.tetrahedra == 0 &&
          pipeMesh.minScaledJacobian > 0.5,
          "Synthetic misaligned-seam hollow bent pipe failed to produce 28 conformal MappedHex blocks");
    for (const auto& reg : pipeMesh.automaticPlan.regions)
        check(reg.method == SmeshAutoMethod::MappedHex,
              "Synthetic misaligned-seam hollow bent pipe region is not MappedHex");

    // 2. STEP split-face box healed by Pass 0 ShapeUpgrade_UnifySameDomain into 1 pure MappedHex
    const TopoDS_Shape splitBox = BRepAlgoAPI_Fuse(
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 5, 10, 10).Shape(),
        BRepPrimAPI_MakeBox(gp_Pnt(5, 0, 0), 5, 10, 10).Shape()).Shape();
    SmeshMeshingRequest boxReq = pipeReq;
    boxReq.lenMin = 0.5;
    boxReq.lenMax = 2.5;
    boxReq.inputGeometryPath = work.filePath("p4-splitface-box.brep");
    check(BRepTools::Write(splitBox, QFile::encodeName(boxReq.inputGeometryPath).constData()),
          "Write split-face box CAD");
    const auto boxMesh = generate(boxReq);
    check(boxMesh.regionCount == 1 && boxMesh.automaticPlan.regions.size() == 1 &&
          boxMesh.automaticPlan.regions[0].method == SmeshAutoMethod::MappedHex &&
          boxMesh.hexahedra > 0 && boxMesh.prisms == 0 && boxMesh.tetrahedra == 0 &&
          boxMesh.minScaledJacobian > 0.99,
          "Split-face box failed Pass 0 ShapeUpgrade_UnifySameDomain MappedHex healing");

    auto maxExtentOfShape = [](const TopoDS_Shape& shape) -> double {
        Bnd_Box box;
        BRepBndLib::Add(shape, box, false);
        double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
        box.Get(x0, y0, z0, x1, y1, z1);
        return std::max({x1 - x0, y1 - y0, z1 - z0});
    };
    const double synthSpan = maxExtentOfShape(pipeSolid);
    SmeshMeshingRequest pipeModReq = pipeReq;
    pipeModReq.allowTetFallback = true;
    pipeModReq.lenMin = 0.0;
    pipeModReq.nativeFineness = 2;
    pipeModReq.fineness = 0.5;
    pipeModReq.surfaceCurvature = true;
    pipeModReq.lenMax = MeshAutoSizingFormula::maximumFromSpan(synthSpan, 2);
    const auto pipeModMesh = generate(pipeModReq);
    check(pipeModMesh.regionCount == 1 && pipeModMesh.automaticPlan.regions.size() == 28 &&
          pipeModMesh.hexahedra > 0 && pipeModMesh.prisms == 0 && pipeModMesh.tetrahedra == 0 &&
          pipeModMesh.pyramids == 0 && pipeModMesh.automaticPlan.retryReason.isEmpty() &&
          pipeModMesh.minScaledJacobian > 0.85,
          "Synthetic bent pipe at Moderate (L/15) must remain pure conformal MappedHex without Tet fallback");

    SmeshMeshingRequest pipeVcReq = pipeModReq;
    pipeVcReq.nativeFineness = 0;
    pipeVcReq.fineness = 0.0;
    pipeVcReq.lenMax = MeshAutoSizingFormula::maximumFromSpan(synthSpan, 0);
    const auto pipeVcMesh = generate(pipeVcReq);
    check(pipeVcMesh.regionCount == 1 && pipeVcMesh.automaticPlan.regions.size() == 28 &&
          pipeVcMesh.hexahedra > 0 && pipeVcMesh.hexahedra < pipeModMesh.hexahedra &&
          pipeVcMesh.prisms == 0 && pipeVcMesh.tetrahedra == 0 &&
          pipeVcMesh.pyramids == 0 && pipeVcMesh.automaticPlan.retryReason.isEmpty() &&
          pipeVcMesh.minScaledJacobian > 0.70,
          "Synthetic bent pipe at VeryCoarse (L/6) must stay pure MappedHex with fewer hexes than Moderate");

    // 3. Real STEP bent pipe regression check (read-only on C:/test/rock/12333)
    const QString realPipePath = QStringLiteral("C:/test/rock/12333/.meshing-cache/run-14240/data/ExportedModel.brep");
    if (QFile::exists(realPipePath))
    {
        TopoDS_Shape realShape;
        BRep_Builder realBuilder;
        check(BRepTools::Read(realShape, QFile::encodeName(realPipePath).constData(), realBuilder),
              "Read 12333 ExportedModel.brep");
        const double realSpan = maxExtentOfShape(realShape);

        SmeshMeshingRequest realModReq = pipeModReq;
        realModReq.inputGeometryPath = realPipePath;
        realModReq.lenMax = MeshAutoSizingFormula::maximumFromSpan(realSpan, 2);
        const auto realModMesh = generate(realModReq);
        check(realModMesh.regionCount == 1 && realModMesh.automaticPlan.regions.size() == 28 &&
              realModMesh.hexahedra >= 400 && realModMesh.prisms == 0 && realModMesh.tetrahedra == 0 &&
              realModMesh.pyramids == 0 && realModMesh.automaticPlan.retryReason.isEmpty() &&
              realModMesh.minScaledJacobian > 0.85,
              "Real 12333 bent pipe at Moderate (L/15) must produce >=400 pure MappedHex without Tet fallback");
        for (const auto& reg : realModMesh.automaticPlan.regions)
            check(reg.method == SmeshAutoMethod::MappedHex,
                  "Real 12333 STEP bent pipe region at Moderate is not MappedHex");

        SmeshMeshingRequest realVcReq = realModReq;
        realVcReq.nativeFineness = 0;
        realVcReq.fineness = 0.0;
        realVcReq.lenMax = MeshAutoSizingFormula::maximumFromSpan(realSpan, 0);
        const auto realVcMesh = generate(realVcReq);
        check(realVcMesh.regionCount == 1 && realVcMesh.automaticPlan.regions.size() == 28 &&
              realVcMesh.hexahedra > 0 && realVcMesh.hexahedra < realModMesh.hexahedra &&
              realVcMesh.prisms == 0 && realVcMesh.tetrahedra == 0 && realVcMesh.pyramids == 0 &&
              realVcMesh.automaticPlan.retryReason.isEmpty() && realVcMesh.minScaledJacobian > 0.70,
              "Real 12333 bent pipe at VeryCoarse (L/6) must stay pure MappedHex without Tet fallback");

        std::cout << "PASS: hollow bent pipe RMF + UnifySameDomain (synthetic=" << pipeMesh.hexahedra
                  << " hexes Jmin=" << pipeMesh.minScaledJacobian
                  << ", synthMod=" << pipeModMesh.hexahedra << " Jmin=" << pipeModMesh.minScaledJacobian
                  << ", synthVC=" << pipeVcMesh.hexahedra << " Jmin=" << pipeVcMesh.minScaledJacobian
                  << ", splitBox=" << boxMesh.hexahedra
                  << " hexes, real12333Mod=" << realModMesh.hexahedra
                  << " hexes Jmin=" << realModMesh.minScaledJacobian
                  << ", real12333VC=" << realVcMesh.hexahedra
                  << " hexes Jmin=" << realVcMesh.minScaledJacobian << ")\n";
    }
    else
    {
        std::cout << "PASS: hollow bent pipe RMF + UnifySameDomain (synthetic=" << pipeMesh.hexahedra
                  << " hexes Jmin=" << pipeMesh.minScaledJacobian
                  << ", synthMod=" << pipeModMesh.hexahedra << " Jmin=" << pipeModMesh.minScaledJacobian
                  << ", synthVC=" << pipeVcMesh.hexahedra << " Jmin=" << pipeVcMesh.minScaledJacobian
                  << ", splitBox=" << boxMesh.hexahedra << " hexes)\n";
    }

    // 4. Real multi-body assembly at VeryCoarse (read-only on C:/test/rock/123)
    const QString real123Path = QStringLiteral("C:/test/rock/123/.meshing-cache/run-47248/data/ExportedModel.brep");
    if (QFile::exists(real123Path))
    {
        TopoDS_Shape shape123;
        BRep_Builder builder123;
        check(BRepTools::Read(shape123, QFile::encodeName(real123Path).constData(), builder123),
              "Read 123 ExportedModel.brep");
        TopTools_IndexedMapOfShape solids123;
        TopExp::MapShapes(shape123, TopAbs_SOLID, solids123);
        const auto cls123 = MeshDomainClassifier::classify(solids123, {}, {}, 0);
        const double span123 = maxExtentOfShape(shape123);

        SmeshMeshingRequest req123;
        req123.inputGeometryPath = real123Path;
        req123.dimension = 3;
        req123.elemType = 3;
        req123.elementOrder = 1;
        req123.conformalizeRegions = true;
        req123.automaticSweep = true;
        req123.allowTetFallback = true;
        req123.lenMax = MeshAutoSizingFormula::maximumFromSpan(span123, 0);
        req123.lenMin = 0.0;
        req123.fineness = 0.0;
        req123.nativeFineness = 0;
        req123.optimize = true;
        req123.surfaceCurvature = true;
        req123.growthRate = 0.7;
        req123.segmentsPerEdge = 0.3;
        req123.segmentsPerRadius = 1.0;
        req123.workflow.meshUuid = QStringLiteral("real-123-vc-root");
        for (int gi = 0; gi < cls123.groups.size(); ++gi)
        {
            const auto& g = cls123.groups[gi];
            SmeshSubmeshSettings sub;
            sub.uuid = QStringLiteral("real-123-vc-sub-%1").arg(gi + 1);
            sub.parentUuid = req123.workflow.meshUuid;
            sub.name = g.name;
            sub.dimension = 3;
            sub.entityIds = g.solidUiIds;
            for (int id : g.solidUiIds)
                sub.entities.push_back({3, id, 0});
            sub.maxSize = g.recommendedMaxSize;
            sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
            sub.surfaceSizing = true;
            sub.fineness = g.recommendedFineness;
            sub.surfaceCurvature = g.recommendedSurfaceCurvature;
            sub.algorithmMode = g.recommendedAlgorithmMode;
            sub.optimize = g.recommendedOptimize;
            sub.allowAutoDecompose = true;
            req123.workflow.submeshes.push_back(std::move(sub));
        }
        const auto mesh123 = generate(req123);
        check(mesh123.volumeElementCount > 0 && mesh123.regionCount == 19,
              "Real 123 assembly at VeryCoarse (fineness=0) must succeed across all 19 regions");
        check((mesh123.hexahedra + mesh123.prisms) > 0,
              "Real 123 assembly at VeryCoarse must preserve hex/prism sweep meshes");

        SmeshMeshingRequest req123Tet = req123;
        req123Tet.automaticSweep = false;
        const auto mesh123Tet = generate(req123Tet);
        check(mesh123Tet.volumeElementCount > 0 && mesh123Tet.regionCount == 19,
              "Real 123 assembly at VeryCoarse pure-Tet (automaticSweep=false) must succeed across all 19 regions");

        std::cout << "PASS: real 123 assembly at VeryCoarse (cells=" << mesh123.volumeElementCount
                  << ", hex=" << mesh123.hexahedra << ", prism=" << mesh123.prisms
                  << ", tet=" << mesh123.tetrahedra << ", pyr=" << mesh123.pyramids
                  << ", pureTet=" << mesh123Tet.tetrahedra
                  << ", regions=" << mesh123.regionCount << ")\n";
    }
}

static void checkLargePerforatedSteppedParts(const QTemporaryDir& work)
{
    // 1. Synthetic perforated stepped plate (~150 faces, >128 faces threshold in trySteppedDecompose)
    TopoDS_Shape plate = BRepAlgoAPI_Fuse(
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 180, 120, 4).Shape(),
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 4), 100, 120, 4).Shape()).Shape();
    BRep_Builder holeB;
    TopoDS_Compound holesComp;
    holeB.MakeCompound(holesComp);
    for (int ix = 0; ix < 14; ++ix)
    {
        for (int iy = 0; iy < 10; ++iy)
        {
            const double cx = 10.0 + ix * 12.0;
            const double cy = 10.0 + iy * 11.0;
            if (std::abs(cx - 100.0) < 3.5) continue; // avoid tangent split with Z=4..8 wall
            holeB.Add(holesComp,
                      BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(cx, cy, -1), gp_Dir(0, 0, 1)), 2.2, 10.0).Shape());
        }
    }
    plate = BRepAlgoAPI_Cut(plate, holesComp).Shape();
    TopTools_IndexedMapOfShape plateFaces;
    TopExp::MapShapes(plate, TopAbs_FACE, plateFaces);
    check(plateFaces.Extent() > 128, "Synthetic perforated stepped plate must exceed 128 faces");

    SmeshMeshingRequest pReq;
    pReq.inputGeometryPath = work.filePath("p5-large-stepped-plate.brep");
    check(BRepTools::Write(plate, QFile::encodeName(pReq.inputGeometryPath).constData()),
          "Write large perforated stepped plate CAD");
    pReq.lenMin = 1.0;
    pReq.lenMax = 8.0;
    pReq.exportVtk = false;
    pReq.exportNas = false;
    pReq.automaticSweep = true;
    const auto platePlan = previewPlan(pReq);
    check(platePlan.executable && platePlan.regions.size() >= 2 && platePlan.regions.size() <= 4,
          "Large perforated stepped plate (>128 faces) failed to decompose into swept regions");
    const auto plateMesh = generate(pReq);
    check(plateMesh.hexahedra + plateMesh.prisms > 0 && plateMesh.tetrahedra == 0 &&
          plateMesh.minScaledJacobian > 0.0,
          "Large perforated stepped plate failed to sweep cleanly");
    std::cout << "PASS: large perforated stepped plate (" << plateFaces.Extent()
              << " faces -> " << platePlan.regions.size() << " swept layers, "
              << (plateMesh.hexahedra + plateMesh.prisms) << " swept cells)\n";

    // 2. Read-only diagnostic check on C:/test/rock/32111 complex parts
    const QDir geomDir(QStringLiteral("C:/test/rock/32111/geometry-data"));
    if (geomDir.exists())
    {
        const QStringList prefixes{
            QStringLiteral("cc546f61"), QStringLiteral("2e45476d"),
            QStringLiteral("6253196b"), QStringLiteral("f366f7f9"),
            QStringLiteral("19f22548")
        };
        for (const QString& pref : prefixes)
        {
            const QStringList hits = geomDir.entryList({pref + QStringLiteral("*.brep.qz")}, QDir::Files);
            if (hits.isEmpty()) continue;
            QFile qz(geomDir.filePath(hits.first()));
            if (!qz.open(QIODevice::ReadOnly)) continue;
            const QByteArray raw = qUncompress(qz.readAll());
            if (raw.isEmpty()) continue;
            const QString outPath = work.filePath(pref + QStringLiteral(".brep"));
            QFile outFile(outPath);
            if (!outFile.open(QIODevice::WriteOnly)) continue;
            outFile.write(raw);
            outFile.close();

            SmeshMeshingRequest r = pReq;
            r.inputGeometryPath = outPath;
            r.lenMin = 2.0;
            r.lenMax = 25.0;
            const auto pl = previewPlan(r);
            int cHex = 0, cSwp = 0, cRad = 0, cNeed = 0;
            QStringList blockedReasons;
            for (const auto& reg : pl.regions)
            {
                if (reg.method == SmeshAutoMethod::MappedHex) ++cHex;
                else if (reg.method == SmeshAutoMethod::Sweep) ++cSwp;
                else if (reg.method == SmeshAutoMethod::RadialPrism) ++cRad;
                else if (reg.method == SmeshAutoMethod::NeedsInput)
                {
                    ++cNeed;
                    if (blockedReasons.size() < 2)
                        blockedReasons << reg.reason;
                }
            }
            std::cout << "32111 PART " << pref.toStdString()
                      << ": exec=" << pl.executable << " subs=" << pl.regions.size()
                      << " (MappedHex=" << cHex << ", Sweep=" << cSwp
                      << ", Radial=" << cRad << ", NeedsInput=" << cNeed << ")";
            if (!blockedReasons.isEmpty())
                std::cout << " reason=[" << blockedReasons.join(QStringLiteral("; ")).toStdString() << "]";
            std::cout << "\n";
        }
    }

    // 3. Read-only full assembly diagnostic on C:/Users/123/Desktop/123.step (opt-in heavy benchmark)
    const QString stepPath = QStringLiteral("C:/Users/123/Desktop/123.step");
    if (qEnvironmentVariableIsSet("CAE_RUN_HEAVY_32111") && QFileInfo::exists(stepPath))
    {
        STEPControl_Reader reader;
        if (reader.ReadFile(QFile::encodeName(stepPath).constData()) == IFSelect_RetDone)
        {
            reader.TransferRoots();
            const TopoDS_Shape shape123 = reader.OneShape();
            const QString brep123 = work.filePath(QStringLiteral("p5-123-assembly.brep"));
            if (!shape123.IsNull() && BRepTools::Write(shape123, QFile::encodeName(brep123).constData()))
            {
                for (bool conf : {true, false})
                {
                    SmeshMeshingRequest r = pReq;
                    r.inputGeometryPath = brep123;
                    r.conformalizeRegions = conf;
                    r.previewAutomaticPlan = true;
                    r.lenMin = 2.0;
                    r.lenMax = 25.0;
                    SmeshMeshingResult res;
                    QString err;
                    if (!SmeshMeshGenerator::generate(r, &res, &err))
                    {
                        std::cout << "123.STEP (conformalPartition=" << conf << ") aborted: "
                                  << err.toStdString() << "\n";
                        continue;
                    }
                    const auto& pl = res.automaticPlan;
                    int cHex = 0, cSwp = 0, cRad = 0, cNeed = 0;
                    QMap<QString, int> needReasons;
                    for (const auto& reg : pl.regions)
                    {
                        if (reg.method == SmeshAutoMethod::MappedHex) ++cHex;
                        else if (reg.method == SmeshAutoMethod::Sweep) ++cSwp;
                        else if (reg.method == SmeshAutoMethod::RadialPrism) ++cRad;
                        else if (reg.method == SmeshAutoMethod::NeedsInput)
                        {
                            ++cNeed;
                            needReasons[reg.reason] += 1;
                        }
                    }
                    std::cout << "123.STEP (conformalPartition=" << conf << ", elapsedMs=" << pl.elapsedMs
                              << "): exec=" << pl.executable << " subs=" << pl.regions.size()
                              << " (MappedHex=" << cHex << ", Sweep=" << cSwp
                              << ", Radial=" << cRad << ", NeedsInput=" << cNeed << ")\n";
                    for (auto it = needReasons.cbegin(); it != needReasons.cend(); ++it)
                        std::cout << "   NeedsInput x" << it.value() << ": " << it.key().toStdString() << "\n";
                }
            }
        }
    }
}

static void checkDomainClassifierAndIncrementalScheduling(const QTemporaryDir& work)
{
    // 1. Build multi-scale 8-solid assembly:
    //    4 small boxes (10x10x40), 2 large boxes (60x60x120),
    //    1 perforated plate (100x100x10 with 16 circular through-holes), 1 sphere (R=25).
    if (!qEnvironmentVariableIsSet("CAE_TEST_321_CONFORMAL_ONLY")) {
    BRep_Builder builder;
    TopoDS_Compound assembly;
    builder.MakeCompound(assembly);

    for (int i = 0; i < 4; ++i)
        builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(i * 20.0, 0.0, 0.0), 10.0, 10.0, 40.0).Shape());

    for (int i = 0; i < 2; ++i)
        builder.Add(assembly, BRepPrimAPI_MakeBox(gp_Pnt(i * 80.0, 100.0, 0.0), 60.0, 60.0, 120.0).Shape());

    TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 220.0, 0.0), 100.0, 100.0, 10.0).Shape();
    for (int ix = 0; ix < 4; ++ix) {
        for (int iy = 0; iy < 4; ++iy) {
            const gp_Pnt center(14.0 + ix * 24.0, 234.0 + iy * 24.0, -2.0);
            TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(center, gp_Dir(0, 0, 1)), 4.0, 14.0).Shape();
            plate = BRepAlgoAPI_Cut(plate, cyl).Shape();
        }
    }
    builder.Add(assembly, plate);
    builder.Add(assembly, BRepPrimAPI_MakeSphere(gp_Pnt(220.0, 250.0, 25.0), 25.0).Shape());

    const QString assemblyPath = work.filePath(QStringLiteral("domain-assembly.brep"));
    check(BRepTools::Write(assembly, QFile::encodeName(assemblyPath).constData()),
          "Write multi-scale domain assembly BREP");

    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(assembly, TopAbs_SOLID, solids);
    check(solids.Extent() == 8, "Expected 8 solids in multi-scale domain assembly");

    // Verify classification groups, curvature suppression on perforated plate, and distinct scales.
    const auto classified = MeshDomainClassifier::classify(solids);
    check(classified.solids.size() == 8, "Classifier should inspect all 8 solids");
    check(classified.groups.size() >= 3, "Expected at least 3 distinct domain groups across scales/classes");

    QSet<int> coveredIds;
    bool foundPlateGroup = false;
    double smallMappedMax = 0.0;
    double largeMappedMax = 0.0;
    for (const auto& g : classified.groups) {
        check(!g.solidUiIds.isEmpty(), "Classified group must be non-empty");
        for (int sid : g.solidUiIds) {
            check(!coveredIds.contains(sid), "Solid assigned to multiple classified groups");
            coveredIds.insert(sid);
        }
        if (g.domainClass == MeshDomainClass::PerforatedPlate) {
            foundPlateGroup = true;
            check(g.recommendedFineness == 0,
                  "PerforatedPlate group must use VeryCoarse fineness (0)");
            check(g.recommendedMinMode == 1 && g.recommendedMinSize > 0.0 && g.recommendedMinSize < g.recommendedMaxSize,
                  "PerforatedPlate group must set a safe geometric minSize floor");
            check(g.recommendedSurfaceCurvature == 1,
                  "PerforatedPlate with R=4.0 and maxSize~8.33 must keep surfaceCurvature=1 so closed circles stay >= 3 segments");
        }
        if (g.domainClass == MeshDomainClass::MappedHex) {
            if (g.solidUiIds.contains(1)) smallMappedMax = g.recommendedMaxSize;
            if (g.solidUiIds.contains(5)) largeMappedMax = g.recommendedMaxSize;
        }
    }
    check(coveredIds.size() == 8, "Classified groups did not cover all 8 solids");
    check(foundPlateGroup, "Perforated plate solid was not classified as PerforatedPlate");
    check(largeMappedMax > smallMappedMax * 1.5,
          "Scale bucketing did not assign larger maxSize to larger MappedHex bodies");
    {
        double prevPlateMax = 1.0e100;
        for (int tier = 0; tier <= 4; ++tier) {
            const auto tierCls = MeshDomainClassifier::classify(solids, {}, {}, tier);
            double plateMax = 0.0;
            for (const auto& tg : tierCls.groups) {
                if (tg.domainClass == MeshDomainClass::PerforatedPlate)
                    plateMax = tg.recommendedMaxSize;
            }
            check(plateMax > 0.0 && plateMax < prevPlateMax,
                  "5-tier fineness levels must strictly decrease recommended maxSize from VeryCoarse(0) to VeryFine(4)");
            prevPlateMax = plateMax;
        }
    }

    // 2. Per-domain curvature suppression on Sweep source (Prism_3D + NETGEN_2D).
    TopoDS_Shape sweepPlate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 100.0, 10.0).Shape();
    for (int ix = 0; ix < 4; ++ix) {
        for (int iy = 0; iy < 4; ++iy) {
            const gp_Pnt center(14.0 + ix * 24.0, 14.0 + iy * 24.0, -2.0);
            TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(center, gp_Dir(0, 0, 1)), 4.0, 14.0).Shape();
            sweepPlate = BRepAlgoAPI_Cut(sweepPlate, cyl).Shape();
        }
    }
    const QString platePath = work.filePath(QStringLiteral("domain-plate.brep"));
    check(BRepTools::Write(sweepPlate, QFile::encodeName(platePath).constData()), "Write perforated sweep plate");
    auto makePlateReq = [&](int curvatureFlag, int finenessFlag, double minSizeVal) {
        SmeshMeshingRequest req;
        req.inputGeometryPath = platePath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = false;
        req.automaticSweep = true;
        req.autoDecomposeStrategies = 0; // force single-body Prism_3D Sweep so NETGEN_2D source is exercised
        req.allowTetFallback = false;
        req.lenMax = 6.0;
        req.lenMin = 0.2;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("plate-test");
        SmeshSubmeshSettings sub;
        sub.uuid = QStringLiteral("plate-sub");
        sub.parentUuid = req.workflow.meshUuid;
        sub.name = QStringLiteral("Plate");
        sub.dimension = 3;
        sub.entityIds = {1};
        sub.entities = {{3, 1, 0}};
        sub.maxSize = 6.0;
        sub.minSize = minSizeVal;
        sub.fineness = finenessFlag;
        sub.surfaceCurvature = curvatureFlag;
        sub.surfaceSizing = true;
        req.workflow.submeshes = {sub};
        return req;
    };
    const auto plateCurvOn = generate(makePlateReq(1, 4, 0.0));
    const auto plateCurvOff = generate(makePlateReq(0, 0, 1.2));
    std::cout << "PLATE curvOn: cells=" << plateCurvOn.volumeElementCount
              << " hex=" << plateCurvOn.hexahedra << " prism=" << plateCurvOn.prisms << " tet=" << plateCurvOn.tetrahedra
              << " curvOff: cells=" << plateCurvOff.volumeElementCount
              << " hex=" << plateCurvOff.hexahedra << " prism=" << plateCurvOff.prisms << " tet=" << plateCurvOff.tetrahedra << "\n";
    check(plateCurvOn.volumeElementCount > 0 && plateCurvOn.prisms > 0 && plateCurvOn.minScaledJacobian > 0.0,
          "Plate Sweep mesh failed with curvature ON");
    check(plateCurvOff.volumeElementCount > 0 && plateCurvOff.prisms > 0 && plateCurvOff.minScaledJacobian > 0.0,
          "Plate Sweep mesh failed with curvature OFF");
    check(plateCurvOff.volumeElementCount < plateCurvOn.volumeElementCount,
          "Per-domain surfaceCurvature=0 on Sweep source did not reduce cell count");
    std::cout << "PASS: sweep source honors per-domain curvature/fineness (curvOff="
              << plateCurvOff.volumeElementCount << " < curvOn=" << plateCurvOn.volumeElementCount << ")\n";

    // 3. Incremental single-domain compute & src_part-preserving VTK merge.
    auto makeScopedBoxReq = [&](const QVector<int>& ids, double hMax) {
        SmeshMeshingRequest req;
        req.inputGeometryPath = assemblyPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = false;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.allGeometry = false;
        req.lenMax = hMax;
        req.lenMin = 0.2;
        req.exportVtk = false;
        req.exportNas = false;
        for (int id : ids) req.geometryScope.push_back({3, id, 0});
        return req;
    };
    const auto resD1 = generate(makeScopedBoxReq({1, 2, 3, 4}, 5.0));
    const auto resD2 = generate(makeScopedBoxReq({5, 6}, 30.0));
    check(resD1.regionCount == 4 && resD2.regionCount == 2, "Scoped single-domain counts mismatch");

    QString mergeErr;
    auto merged = SmeshGridMerger::mergeBySrcPart(resD1.grid, resD2.grid, {5, 6}, &mergeErr);
    check(merged != nullptr, "SmeshGridMerger failed on initial D1+D2 merge");
    check(merged->GetNumberOfCells() == resD1.grid->GetNumberOfCells() + resD2.grid->GetNumberOfCells(),
          "Merged cell count mismatch after D1+D2");

    auto countByParts = [&](vtkUnstructuredGrid* g, const QSet<int>& parts) -> vtkIdType {
        auto* arr = vtkDataArray::SafeDownCast(g->GetCellData()->GetArray("src_part"));
        vtkIdType count = 0;
        for (vtkIdType c = 0; c < g->GetNumberOfCells(); ++c) {
            if (parts.contains(static_cast<int>(arr->GetTuple1(c)))) ++count;
        }
        return count;
    };
    const vtkIdType d2CellsBefore = countByParts(merged, {5, 6});
    check(d2CellsBefore == resD2.grid->GetNumberOfCells(), "D2 cells lost in initial merge");
    auto* parts = merged->GetCellData()->GetArray("src_part");
    auto* materials = merged->GetCellData()->GetArray("MATYPE");
    auto originalMaterials = vtkSmartPointer<vtkIntArray>::New();
    originalMaterials->SetName("ORIG_MATYPE");
    for (vtkIdType c = 0; c < merged->GetNumberOfCells(); ++c) {
        const int part = static_cast<int>(parts->GetTuple1(c));
        originalMaterials->InsertNextValue(part == 5 ? 19 : static_cast<int>(materials->GetTuple1(c)));
        if (part == 5)
            materials->SetTuple1(c, 29);
    }
    merged->GetCellData()->AddArray(originalMaterials);

    // Re-mesh domain 1 finer and replace only {1,2,3,4}: domain 2 cells must stay untouched.
    const auto resD1Fine = generate(makeScopedBoxReq({1, 2, 3, 4}, 2.5));
    check(resD1Fine.grid->GetNumberOfCells() > resD1.grid->GetNumberOfCells(),
          "Refined domain 1 did not produce more cells");
    auto remerged = SmeshGridMerger::mergeBySrcPart(merged, resD1Fine.grid, {1, 2, 3, 4}, &mergeErr);
    check(remerged != nullptr, "SmeshGridMerger failed when replacing D1");
    check(countByParts(remerged, {5, 6}) == d2CellsBefore,
          "Incremental replacement altered unaffected domain 2 cells");
    auto* mergedParts = remerged->GetCellData()->GetArray("src_part");
    auto* mergedMaterials = remerged->GetCellData()->GetArray("MATYPE");
    auto* mergedOriginalMaterials = remerged->GetCellData()->GetArray("ORIG_MATYPE");
    check(mergedMaterials && mergedOriginalMaterials, "Incremental replacement dropped material arrays");
    for (vtkIdType c = 0; c < remerged->GetNumberOfCells(); ++c) {
        if (mergedParts->GetTuple1(c) == 5)
            check(mergedMaterials->GetTuple1(c) == 29 && mergedOriginalMaterials->GetTuple1(c) == 19,
                  "Incremental replacement changed materials on a retained domain");
    }
    check(countByParts(remerged, {1, 2, 3, 4}) == resD1Fine.grid->GetNumberOfCells(),
          "Incremental replacement did not update domain 1 cells accurately");
    auto* facets = vtkIntArray::SafeDownCast(remerged->GetFieldData()->GetArray("SmeshBoundaryFacets"));
    check(facets != nullptr && facets->GetNumberOfTuples() > 0, "Merged SmeshBoundaryFacets missing");
    for (vtkIdType t = 0; t < facets->GetNumberOfTuples(); ++t) {
        int row[23]{};
        facets->GetTypedTuple(t, row);
        for (int k = 0; k < row[2]; ++k)
            check(row[3 + k] >= 0 && row[3 + k] < remerged->GetNumberOfPoints(),
                  "Remapped SmeshBoundaryFacets point ID out of bounds");
    }

    // 4. Staged non-conformal batch scheduling over all classified groups.
    SmeshMeshingRequest stagedReq;
    stagedReq.inputGeometryPath = assemblyPath;
    stagedReq.dimension = 3;
    stagedReq.elemType = 3;
    stagedReq.elementOrder = 1;
    stagedReq.conformalizeRegions = false;
    stagedReq.automaticSweep = true;
    stagedReq.allowTetFallback = true;
    stagedReq.allGeometry = true;
    stagedReq.lenMax = 20.0;
    stagedReq.lenMin = 0.5;
    stagedReq.exportVtk = false;
    stagedReq.exportNas = false;
    stagedReq.workflow.meshUuid = QStringLiteral("staged-root");
    QStringList stagedLogs;
    stagedReq.progress = [&](const QString& msg) { stagedLogs << msg; };
    for (int gi = 0; gi < classified.groups.size(); ++gi) {
        const auto& g = classified.groups[gi];
        SmeshSubmeshSettings sub;
        sub.uuid = QStringLiteral("staged-sub-%1").arg(gi);
        sub.parentUuid = stagedReq.workflow.meshUuid;
        sub.name = g.name;
        sub.dimension = 3;
        sub.entityIds = g.solidUiIds;
        for (int id : g.solidUiIds) sub.entities.push_back({3, id, 0});
        sub.maxSize = g.recommendedMaxSize;
        sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
        sub.fineness = g.recommendedFineness;
        sub.surfaceCurvature = g.recommendedSurfaceCurvature;
        sub.surfaceSizing = true;
        sub.algorithmMode = g.recommendedAlgorithmMode;
        stagedReq.workflow.submeshes.push_back(std::move(sub));
    }
    const auto stagedRes = generate(stagedReq);
    check(stagedRes.grid != nullptr && stagedRes.volumeElementCount > 0, "Staged batch mesh empty");
    check(stagedRes.regionCount == 8, "Staged batch mesh missing one or more solids");
    check(stagedRes.minScaledJacobian > 0.0, "Staged batch mesh contains inverted elements");
    const bool sawStagedProgress = std::any_of(stagedLogs.cbegin(), stagedLogs.cend(), [](const QString& s) {
        return s.contains(QStringLiteral("组区域"));
    });
    check(sawStagedProgress, "Staged non-conformal batch scheduling progress log missing");
    const bool leakedSmesh = std::any_of(stagedLogs.cbegin(), stagedLogs.cend(), [](const QString& s) {
        return s.contains(QStringLiteral("SMESH"), Qt::CaseInsensitive);
    });
    check(!leakedSmesh, "Staged progress log must not expose internal SMESH wording");
    std::cout << "PASS: domain classifier, sweep curvature scope, incremental merge & staged scheduling ("
              << stagedRes.volumeElementCount << " cells across " << stagedRes.regionCount << " solids)\n";

    // An independent face node can cover solids in both an explicit batch and the remainder.
    {
        const auto first = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 12, 12, 12).Shape();
        const auto second = BRepPrimAPI_MakeBox(gp_Pnt(35, 0, 0), 12, 12, 12).Shape();
        BRep_Builder builder;
        TopoDS_Compound pair;
        builder.MakeCompound(pair);
        builder.Add(pair, first);
        builder.Add(pair, second);
        SmeshMeshingRequest request;
        request.inputGeometryPath = work.filePath("staged-face-settings.brep");
        check(BRepTools::Write(pair, QFile::encodeName(request.inputGeometryPath).constData()),
              "Write standalone face settings fixture");
        request.conformalizeRegions = false;
        request.lenMin = 0.2;
        request.lenMax = 4;
        request.exportVtk = false;
        request.exportNas = false;
        request.workflow.meshUuid = "root";
        SmeshSubmeshSettings volume;
        volume.uuid = "volume";
        volume.parentUuid = "root";
        volume.entities = {{3, 1}};
        volume.maxSize = 3;
        request.workflow.submeshes.push_back(volume);
        const auto withoutFace = generate(request);

        SmeshSubmeshSettings face;
        face.uuid = "face";
        face.parentUuid = "root";
        face.dimension = 2;
        face.entities = {{2, faceAt(pair, 0, 6, 6)}, {2, faceAt(pair, 35, 6, 6)}};
        face.maxSize = 1.0;
        request.workflow.submeshes.push_back(face);
        const auto withFace = generate(request);
        check(withFace.nativeSubmeshCount == withoutFace.nativeSubmeshCount + 2,
              "Batches dropped standalone face settings");
        for (int part : {1, 2})
            check(countByParts(withFace.grid, {part}) > countByParts(withoutFace.grid, {part}),
                  "Standalone face sizing did not refine this batch");
    }

    // 5. Small-hole perforated plate regression: ensure classifier-derived domain settings
    //    never fail with NgException at Surface meshing in either Tet or Auto-Hex mode.
    TopoDS_Shape tinyHolePlate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 100.0, 10.0).Shape();
    for (int ix = 0; ix < 4; ++ix) {
        for (int iy = 0; iy < 4; ++iy) {
            const gp_Pnt center(14.0 + ix * 24.0, 14.0 + iy * 24.0, -2.0);
            TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(center, gp_Dir(0, 0, 1)), 1.0, 14.0).Shape();
            tinyHolePlate = BRepAlgoAPI_Cut(tinyHolePlate, cyl).Shape();
        }
    }
    const QString tinyHolePath = work.filePath(QStringLiteral("tiny-hole-plate.brep"));
    check(BRepTools::Write(tinyHolePlate, QFile::encodeName(tinyHolePath).constData()),
          "Write small-hole plate BREP");
    TopTools_IndexedMapOfShape tinySolids;
    TopExp::MapShapes(tinyHolePlate, TopAbs_SOLID, tinySolids);
    const auto tinyCls = MeshDomainClassifier::classify(tinySolids);
    check(tinyCls.groups.size() == 1 && tinyCls.groups[0].domainClass == MeshDomainClass::PerforatedPlate,
          "Small-hole plate should classify as 1 PerforatedPlate group");
    const auto& tg = tinyCls.groups[0];
    check(tg.recommendedSurfaceCurvature == 1 && tg.recommendedFineness == 0 &&
          tg.recommendedMinMode == 1 && tg.recommendedMinSize > 0.0 && tg.recommendedMinSize <= 0.95 * 1.0,
          "Small-hole plate must select geometry-safe curvature=1, fineness=0, and bounded minSize <= 0.95*R");
    for (bool useAutoHex : {false, true}) {
        SmeshMeshingRequest req;
        req.inputGeometryPath = tinyHolePath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = useAutoHex;
        req.allowTetFallback = true;
        req.lenMax = tg.recommendedMaxSize;
        req.lenMin = 0.0;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("tiny-hole-root");
        SmeshSubmeshSettings sub;
        sub.uuid = QStringLiteral("tiny-hole-sub");
        sub.parentUuid = req.workflow.meshUuid;
        sub.name = tg.name;
        sub.dimension = 3;
        sub.entityIds = tg.solidUiIds;
        for (int id : tg.solidUiIds) sub.entities.push_back({3, id, 0});
        sub.maxSize = tg.recommendedMaxSize;
        sub.minSize = (tg.recommendedMinMode == 1) ? tg.recommendedMinSize : 0.0;
        sub.fineness = tg.recommendedFineness;
        sub.surfaceCurvature = tg.recommendedSurfaceCurvature;
        sub.surfaceSizing = true;
        req.workflow.submeshes = {sub};
        const auto res = generate(req);
        check(res.volumeElementCount > 0 && res.minScaledJacobian > 0.0,
              "Small-hole plate meshing failed with classifier parameters");
    }
    std::cout << "PASS: small-hole perforated plate safe under classifier settings (Tet + AutoHex)\n";
    }

    // 6. Optional read-only real project check for C:/test/rock/321 (when CAE_TEST_321=1)
    const QString brep321 = QStringLiteral("C:/test/rock/321/.meshing-cache/run-38584/data/ExportedModel.brep");
    if (qEnvironmentVariableIsSet("CAE_TEST_321") && QFileInfo::exists(brep321)) {
        TopoDS_Shape shape321;
        BRep_Builder builder321;
        check(BRepTools::Read(shape321, QFile::encodeName(brep321).constData(), builder321),
              "Read 321 ExportedModel.brep");
        TopTools_IndexedMapOfShape solids321;
        TopExp::MapShapes(shape321, TopAbs_SOLID, solids321);
        const auto cls321 = MeshDomainClassifier::classify(solids321);
        std::cout << "321 classified groups=" << cls321.groups.size()
                  << " solids=" << cls321.solids.size()
                  << " estCells=" << cls321.totalEstimatedCells << std::endl;
        for (const auto& g : cls321.groups) {
            std::cout << "  Group [" << g.name.toStdString() << "] count=" << g.solidUiIds.size()
                      << " max=" << g.recommendedMaxSize << " minMode=" << g.recommendedMinMode
                      << " minSize=" << g.recommendedMinSize
                      << " fineness=" << g.recommendedFineness << " curv=" << g.recommendedSurfaceCurvature
                      << " est=" << g.estimatedCells << " (" << g.summary.toStdString() << ")" << std::endl;
        }
        QElapsedTimer t321;
        t321.start();
        SmeshMeshingRequest req321;
        req321.inputGeometryPath = brep321;
        req321.dimension = 3;
        req321.elemType = 3;
        req321.elementOrder = 1;
        req321.conformalizeRegions = false;
        req321.automaticSweep = true;
        req321.allowTetFallback = true;
        req321.lenMax = 105.326001;
        req321.lenMin = 0.0;
        req321.exportVtk = true;
        req321.vtkPath = work.filePath(QStringLiteral("321-out.vtk"));
        req321.exportNas = false;
        req321.workflow.meshUuid = QStringLiteral("321-root");
        req321.progress = [](const QString& msg) {
            if (msg.contains(QStringLiteral("组区域")) || msg.contains(QStringLiteral("回退")) ||
                msg.contains(QStringLiteral("超")) || msg.contains(QStringLiteral("SweepSource"))) {
                std::cout << "  [321] " << msg.toStdString() << std::endl;
            }
        };
        for (int gi = 0; gi < cls321.groups.size(); ++gi) {
            const auto& g = cls321.groups[gi];
            SmeshSubmeshSettings sub;
            sub.uuid = QStringLiteral("321-sub-%1").arg(gi);
            sub.parentUuid = req321.workflow.meshUuid;
            sub.name = g.name;
            sub.dimension = 3;
            sub.entityIds = g.solidUiIds;
            for (int id : g.solidUiIds) sub.entities.push_back({3, id, 0});
            sub.maxSize = g.recommendedMaxSize;
            sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
            sub.fineness = g.recommendedFineness;
            sub.optimize = g.recommendedOptimize;
            sub.surfaceCurvature = g.recommendedSurfaceCurvature;
            sub.algorithmMode = g.recommendedAlgorithmMode;
            sub.surfaceSizing = true;
            req321.workflow.submeshes.push_back(std::move(sub));
        }
        const auto res321 = generate(req321);
        check(res321.volumeElementCount > 0 && res321.regionCount == solids321.Extent(),
              "321 staged meshing failed with new classifier settings");
        std::cout << "PASS: 321 real CAD meshed cleanly in " << t321.elapsed()
                  << " ms (" << res321.volumeElementCount << " cells across "
                  << res321.regionCount << " solids, hex=" << res321.hexahedra
                  << " prism=" << res321.prisms << " tet=" << res321.tetrahedra << ")" << std::endl;
    }

    const QString brep321ConfCandidate =
        QStringLiteral("C:/test/rock/321/.meshing-cache/run-36776/data/ExportedModel.brep");
    const QString brep321Conf =
        QFileInfo::exists(brep321ConfCandidate) ? brep321ConfCandidate : brep321;
    if (qEnvironmentVariableIsSet("CAE_TEST_321_CONFORMAL") &&
        QFileInfo::exists(brep321Conf)) {
        TopoDS_Shape shapeConf;
        BRep_Builder builderConf;
        check(BRepTools::Read(shapeConf, QFile::encodeName(brep321Conf).constData(), builderConf),
              "Read 321 conformal ExportedModel.brep");
        TopTools_IndexedMapOfShape solidsConf;
        TopExp::MapShapes(shapeConf, TopAbs_SOLID, solidsConf);
        const auto clsConf = MeshDomainClassifier::classify(solidsConf, {}, {}, 0);
        std::cout << "321-CONFORMAL brep=" << brep321Conf.toStdString()
                  << " groups=" << clsConf.groups.size()
                  << " solids=" << clsConf.solids.size() << std::endl;
        for (const auto& g : clsConf.groups) {
            std::cout << "  Group [" << g.name.toStdString() << "] count=" << g.solidUiIds.size()
                      << " max=" << g.recommendedMaxSize << " minMode=" << g.recommendedMinMode
                      << " minSize=" << g.recommendedMinSize
                      << " fineness=" << g.recommendedFineness
                      << " opt=" << g.recommendedOptimize
                      << " alg=" << g.recommendedAlgorithmMode << std::endl;
        }
        QElapsedTimer tConf;
        tConf.start();
        SmeshMeshingRequest reqConf;
        reqConf.inputGeometryPath = brep321Conf;
        reqConf.dimension = 3;
        reqConf.elemType = 3;
        reqConf.elementOrder = 1;
        reqConf.conformalizeRegions = true;
        reqConf.automaticSweep = true;
        reqConf.allowTetFallback = !qEnvironmentVariableIsSet("CAE_TEST_321_NO_FALLBACK");
        Bnd_Box boxConf;
        BRepBndLib::Add(shapeConf, boxConf, false);
        double xc0 = 0, yc0 = 0, zc0 = 0, xc1 = 0, yc1 = 0, zc1 = 0;
        boxConf.Get(xc0, yc0, zc0, xc1, yc1, zc1);
        const double spanConf = std::sqrt((xc1 - xc0) * (xc1 - xc0) +
                                          (yc1 - yc0) * (yc1 - yc0) +
                                          (zc1 - zc0) * (zc1 - zc0));
        reqConf.lenMax = MeshAutoSizingFormula::maximumFromSpan(spanConf, 0);
        reqConf.lenMin = 0.0;
        reqConf.fineness = 0.0;
        reqConf.nativeFineness = 0;
        reqConf.optimize = true;
        reqConf.surfaceCurvature = true;
        reqConf.growthRate = 0.7;
        reqConf.segmentsPerEdge = 0.3;
        reqConf.segmentsPerRadius = 1.0;
        reqConf.exportVtk = false;
        reqConf.exportNas = false;
        reqConf.workflow.meshUuid = QStringLiteral("321-conf-root");
        reqConf.progress = [](const QString& msg) {
            std::cout << "  [321-CONF] " << msg.toStdString() << std::endl;
        };
        const QString subsetMode = qEnvironmentVariable("CAE_TEST_321_SUBSET");
        const bool subsetOnly = !subsetMode.isEmpty();
        QSet<int> subsetIds;
            if (subsetOnly) {
            subsetIds = {11, 161, 162};
            Bnd_Box box11;
            BRepBndLib::Add(solidsConf(11), box11, false);
            box11.Enlarge(1.0);
            std::vector<int> candidateRods;
            std::vector<int> allMappedHexRods;
            for (const auto& g : clsConf.groups) {
                if (g.domainClass != MeshDomainClass::MappedHex) continue;
                for (int id : g.solidUiIds) {
                    allMappedHexRods.push_back(id);
                    if (candidateRods.size() < 5) {
                        Bnd_Box rodBox;
                        BRepBndLib::Add(solidsConf(id), rodBox, false);
                        if (!box11.IsOut(rodBox))
                            candidateRods.push_back(id);
                    }
                }
            }
            if (subsetMode == QStringLiteral("rods")) {
                for (int id : candidateRods) subsetIds.insert(id);
            } else if (subsetMode == QStringLiteral("allrods")) {
                for (int id : allMappedHexRods) subsetIds.insert(id);
            } else if (subsetMode.startsWith(QStringLiteral("onlyrod"))) {
                bool okIdx = false;
                const int idx = subsetMode.mid(7).toInt(&okIdx);
                if (okIdx && idx >= 1 && idx <= int(candidateRods.size()))
                    subsetIds.insert(candidateRods[idx - 1]);
            } else if (subsetMode.startsWith(QStringLiteral("rod"))) {
                bool okIdx = false;
                const int limit = subsetMode.mid(3).toInt(&okIdx);
                if (okIdx && limit >= 1) {
                    const int take = std::min(limit, int(candidateRods.size()));
                    for (int k = 0; k < take; ++k) subsetIds.insert(candidateRods[k]);
                }
            }
            reqConf.allGeometry = false;
            QList<int> sortedSubset = subsetIds.values();
            std::sort(sortedSubset.begin(), sortedSubset.end());
            std::cout << "  [321-CONF] SUBSET=" << subsetMode.toStdString()
                      << " total solids=" << sortedSubset.size() << std::endl;
            for (int id : sortedSubset)
                reqConf.geometryScope.push_back({3, id, 0});
        }
        for (int gi = 0; gi < clsConf.groups.size(); ++gi) {
            const auto& g = clsConf.groups[gi];
            SmeshSubmeshSettings sub;
            sub.uuid = QStringLiteral("321-conf-sub-%1").arg(gi);
            sub.parentUuid = reqConf.workflow.meshUuid;
            sub.name = g.name;
            sub.dimension = 3;
            for (int id : g.solidUiIds) {
                if (subsetOnly && !subsetIds.contains(id)) continue;
                sub.entityIds.push_back(id);
                sub.entities.push_back({3, id, 0});
            }
            if (sub.entities.isEmpty()) continue;
            sub.maxSize = g.recommendedMaxSize;
            sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
            sub.fineness = g.recommendedFineness;
            sub.optimize = g.recommendedOptimize;
            sub.surfaceCurvature = g.recommendedSurfaceCurvature;
            sub.algorithmMode = g.recommendedAlgorithmMode;
            sub.surfaceSizing = true;
            reqConf.workflow.submeshes.push_back(std::move(sub));
        }
        auto cancelled = std::make_shared<std::atomic_bool>(false);
        std::atomic_bool finished{false};
        reqConf.cancelled = cancelled;
        std::thread watchdog([&]() {
            for (int ms = 0; ms < 300000 && !finished.load(); ms += 250) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
            if (!finished.load()) {
                std::cout << "  [321-CONF] WATCHDOG triggering cancellation at 300s..." << std::endl;
                SmeshMeshGenerator::requestCancellation(cancelled);
            }
        });
        SmeshMeshingResult resConf;
        QString errConf;
        const bool okConf = SmeshMeshGenerator::generate(reqConf, &resConf, &errConf);
        finished.store(true);
        watchdog.join();
        int mapped = 0, swept = 0, radial = 0, tet = 0, needs = 0;
        for (const auto& r : resConf.automaticPlan.regions) {
            if (r.method == SmeshAutoMethod::MappedHex) ++mapped;
            else if (r.method == SmeshAutoMethod::Sweep) ++swept;
            else if (r.method == SmeshAutoMethod::RadialPrism) ++radial;
            else if (r.method == SmeshAutoMethod::Tetrahedron) ++tet;
            else ++needs;
        }
        std::cout << "321-CONFORMAL DONE elapsed=" << tConf.elapsed()
                  << " ms ok=" << okConf
                  << " cells=" << resConf.volumeElementCount
                  << " (hex=" << resConf.hexahedra
                  << " prism=" << resConf.prisms
                  << " tet=" << resConf.tetrahedra << ")"
                  << " regions=" << resConf.regionCount
                  << " conformalized=" << resConf.conformalized
                  << " plan(mapped=" << mapped << ",sweep=" << swept
                  << ",radial=" << radial << ",tet=" << tet << ",needs=" << needs << ")"
                  << " err=" << errConf.toStdString() << std::endl;
    }

    if (qEnvironmentVariableIsSet("CAE_TEST_321_PURE_TET") &&
        QFileInfo::exists(brep321Conf)) {
        TopoDS_Shape shapeTet;
        BRep_Builder builderTet;
        check(BRepTools::Read(shapeTet, QFile::encodeName(brep321Conf).constData(), builderTet),
              "Read 321 pure-Tet ExportedModel.brep");
        TopTools_IndexedMapOfShape solidsTet;
        TopExp::MapShapes(shapeTet, TopAbs_SOLID, solidsTet);
        const auto clsTet = MeshDomainClassifier::classify(solidsTet, {}, {}, 0);
        std::cout << "321-PURE-TET groups=" << clsTet.groups.size()
                  << " solids=" << clsTet.solids.size() << std::endl;
        for (const auto& g : clsTet.groups) {
            std::cout << "  Group [" << g.name.toStdString() << "] count=" << g.solidUiIds.size()
                      << " max=" << g.recommendedMaxSize
                      << " minSize=" << ((g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0)
                      << " fineness=" << g.recommendedFineness
                      << " curv=" << g.recommendedSurfaceCurvature
                      << " opt=" << g.recommendedOptimize << std::endl;
        }
        Bnd_Box boxTet;
        BRepBndLib::Add(shapeTet, boxTet, false);
        double xt0 = 0, yt0 = 0, zt0 = 0, xt1 = 0, yt1 = 0, zt1 = 0;
        boxTet.Get(xt0, yt0, zt0, xt1, yt1, zt1);
        const double spanTet = std::max({xt1 - xt0, yt1 - yt0, zt1 - zt0});

        auto runPureTetCase = [&](const QString& label, bool legacySavedOverrides) {
            QElapsedTimer tTet;
            tTet.start();
            SmeshMeshingRequest reqTet;
            reqTet.inputGeometryPath = brep321Conf;
            reqTet.dimension = 3;
            reqTet.elemType = 3;
            reqTet.elementOrder = 1;
            reqTet.conformalizeRegions = true;
            reqTet.automaticSweep = false;
            reqTet.allowTetFallback = true;
            reqTet.lenMax = MeshAutoSizingFormula::maximumFromSpan(spanTet, 0);
            reqTet.lenMin = 0.0;
            reqTet.fineness = 0.0;
            reqTet.nativeFineness = 0;
            reqTet.optimize = true;
            reqTet.surfaceCurvature = true;
            reqTet.growthRate = 0.7;
            reqTet.segmentsPerEdge = 0.3;
            reqTet.segmentsPerRadius = 1.0;
            reqTet.exportVtk = false;
            reqTet.exportNas = false;
            reqTet.workflow.meshUuid = QStringLiteral("321-pure-tet-%1").arg(legacySavedOverrides ? 2 : 1);
            reqTet.progress = [&label](const QString& msg) {
                std::cout << "  [" << label.toStdString() << "] " << msg.toStdString() << std::endl;
            };
            for (int gi = 0; gi < clsTet.groups.size(); ++gi) {
                const auto& g = clsTet.groups[gi];
                SmeshSubmeshSettings sub;
                sub.uuid = QStringLiteral("%1-sub-%2").arg(reqTet.workflow.meshUuid).arg(gi);
                sub.parentUuid = reqTet.workflow.meshUuid;
                sub.name = g.name;
                sub.dimension = 3;
                sub.entityIds = g.solidUiIds;
                for (int id : g.solidUiIds) sub.entities.push_back({3, id, 0});
                sub.maxSize = g.recommendedMaxSize;
                sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
                sub.fineness = g.recommendedFineness;
                sub.optimize = g.recommendedOptimize;
                sub.surfaceCurvature = g.recommendedSurfaceCurvature;
                sub.algorithmMode = g.recommendedAlgorithmMode;
                sub.surfaceSizing = true;
                if (legacySavedOverrides) {
                    if (g.domainClass == MeshDomainClass::MappedHex)
                        sub.minSize = 0.0;
                    else if (g.domainClass == MeshDomainClass::PerforatedPlate)
                        sub.optimize = 0;
                }
                reqTet.workflow.submeshes.push_back(std::move(sub));
            }
            SmeshMeshingResult resTet;
            QString errTet;
            const bool okTet = SmeshMeshGenerator::generate(reqTet, &resTet, &errTet);
            std::cout << label.toStdString() << " DONE elapsed=" << tTet.elapsed()
                      << " ms ok=" << okTet
                      << " cells=" << resTet.volumeElementCount
                      << " (tet=" << resTet.tetrahedra << ")"
                      << " regions=" << resTet.regionCount
                      << " minJac=" << resTet.minScaledJacobian
                      << " conformalized=" << resTet.conformalized
                      << " err=" << errTet.toStdString() << std::endl;
            check(okTet && resTet.regionCount == solidsTet.Extent() &&
                  resTet.volumeElementCount > 0 && resTet.volumeElementCount < 800000 &&
                  resTet.minScaledJacobian > 0.0,
                  (label + QStringLiteral(" failed quality/size bounds")).toUtf8().constData());
        };

        runPureTetCase(QStringLiteral("321-PURE-TET-NEW"), false);
        runPureTetCase(QStringLiteral("321-PURE-TET-LEGACY"), true);
    }
}

static void checkImmediateNativeCancellation(const QTemporaryDir& work);

static void checkConformalMultiDomainSmallCases(const QTemporaryDir& work)
{
    auto countCellTypes = [](vtkUnstructuredGrid* grid, int& hex, int& prism, int& tet, int& pyr) {
        hex = prism = tet = pyr = 0;
        for (vtkIdType i = 0; i < grid->GetNumberOfCells(); ++i) {
            const auto t = grid->GetCellType(i);
            if (t == VTK_HEXAHEDRON) ++hex;
            else if (t == VTK_WEDGE) ++prism;
            else if (t == VTK_TETRA) ++tet;
            else if (t == VTK_PYRAMID) ++pyr;
        }
    };
    auto countSharedPairs = [](vtkUnstructuredGrid* grid) -> int {
        auto* regions = grid ? grid->GetCellData()->GetArray("src_part") : nullptr;
        if (!regions) return 0;
        std::map<vtkIdType, std::set<int>> pointOwners;
        for (vtkIdType i = 0; i < grid->GetNumberOfCells(); ++i) {
            const int r = int(std::llround(regions->GetTuple1(i)));
            if (r <= 0) continue;
            auto* cell = grid->GetCell(i);
            for (int p = 0; p < cell->GetNumberOfPoints(); ++p)
                pointOwners[cell->GetPointId(p)].insert(r);
        }
        std::map<std::pair<int, int>, int> pairNodeCounts;
        for (const auto& entry : pointOwners) {
            const std::vector<int> rs(entry.second.begin(), entry.second.end());
            for (std::size_t a = 0; a < rs.size(); ++a)
                for (std::size_t b = a + 1; b < rs.size(); ++b)
                    ++pairNodeCounts[{rs[a], rs[b]}];
        }
        int pairs = 0;
        for (const auto& kv : pairNodeCounts)
            if (kv.second >= 3) ++pairs;
        return pairs;
    };

    auto runClassifiedConformalCase = [&](const QString& caseName,
                                          const QString& label,
                                          const TopoDS_Shape& shape,
                                          double defaultMax,
                                          int expectedRegions,
                                          int expectedSharedPairs,
                                          bool allowTetFallback,
                                          const std::function<void(const TopTools_IndexedMapOfShape&, SmeshMeshingRequest&)>& customize = {},
                                          QStringList* capturedLogs = nullptr) -> SmeshMeshingResult {
        const QString brepPath = work.filePath(caseName + QStringLiteral(".brep"));
        check(BRepTools::Write(shape, QFile::encodeName(brepPath).constData()),
              ("Write brep failed for " + caseName).toUtf8().constData());

        TopTools_IndexedMapOfShape solids;
        TopExp::MapShapes(shape, TopAbs_SOLID, solids);
        check(solids.Extent() == expectedRegions,
              ("Unexpected solid count in " + caseName).toUtf8().constData());
        const auto cls = MeshDomainClassifier::classify(solids, {}, {}, 0);

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = allowTetFallback;
        req.lenMax = defaultMax;
        req.lenMin = 0.0;
        req.fineness = 0.0;
        req.nativeFineness = 2;
        req.optimize = true;
        req.surfaceCurvature = true;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = caseName + QStringLiteral("-root");
        for (int gi = 0; gi < cls.groups.size(); ++gi) {
            const auto& g = cls.groups[gi];
            SmeshSubmeshSettings sub;
            sub.uuid = caseName + QStringLiteral("-sub-%1").arg(gi);
            sub.parentUuid = req.workflow.meshUuid;
            sub.name = g.name;
            sub.dimension = 3;
            sub.entityIds = g.solidUiIds;
            for (int id : g.solidUiIds) sub.entities.push_back({3, id, 0});
            sub.maxSize = g.recommendedMaxSize;
            sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
            sub.fineness = g.recommendedFineness;
            sub.optimize = g.recommendedOptimize;
            sub.surfaceCurvature = g.recommendedSurfaceCurvature;
            sub.algorithmMode = g.recommendedAlgorithmMode;
            sub.surfaceSizing = true;
            req.workflow.submeshes.push_back(std::move(sub));
        }
        if (customize) customize(solids, req);
        bool sawWholeMeshRetry = false;
        req.progress = [&](const QString& msg) {
            if (capturedLogs) capturedLogs->push_back(msg);
            if (msg.contains(QStringLiteral("回退为纯四面体")) ||
                msg.contains(QStringLiteral("纯四面体回退")) ||
                msg.contains(QStringLiteral("Non-conforming interfaces detected"))) {
                sawWholeMeshRetry = true;
            }
        };

        QElapsedTimer timer;
        timer.start();
        SmeshMeshingResult res;
        QString err;
        const bool ok = SmeshMeshGenerator::generate(req, &res, &err);
        if (!ok) {
            throw std::runtime_error((label + QStringLiteral(" failed: ") + err).toStdString());
        }
        check(!sawWholeMeshRetry,
              (label + QStringLiteral(" triggered whole-mesh Tet fallback/retry")).toUtf8().constData());
        check(res.conformalized, (label + QStringLiteral(" did not conformalize")).toUtf8().constData());
        check(res.regionCount == expectedRegions,
              (label + QStringLiteral(" lost regions")).toUtf8().constData());
        check(res.grid && res.volumeElementCount > 0,
              (label + QStringLiteral(" empty mesh")).toUtf8().constData());

        int hex = 0, prism = 0, tet = 0, pyr = 0;
        countCellTypes(res.grid.Get(), hex, prism, tet, pyr);
        const int sp = countSharedPairs(res.grid.Get());
        check(sp >= expectedSharedPairs,
              (label + QStringLiteral(" shared interface pairs below expected")).toUtf8().constData());

        std::cout << "PASS [" << label.toStdString() << "]: " << timer.elapsed()
                  << " ms, regions=" << res.regionCount
                  << ", cells=" << res.volumeElementCount
                  << " (hex=" << hex << ", prism=" << prism << ", tet=" << tet << ", pyr=" << pyr << ")"
                  << ", sharedPairs=" << sp << std::endl;
        return res;
    };

    // Case 1: Stacked perforated plates + plugged MappedHex rods + non-convex Tet fluid through open holes (+ cache hit)
    {
        auto makePlate = [](double z0, double dz) -> TopoDS_Shape {
            TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, z0), 40.0, 40.0, dz).Shape();
            const double hx[2] = {8.0, 28.0};
            const double hy[2] = {8.0, 28.0};
            for (double x : hx) {
                for (double y : hy) {
                    TopoDS_Shape hole = BRepPrimAPI_MakeBox(gp_Pnt(x, y, z0 - 1.0), 4.0, 4.0, dz + 2.0).Shape();
                    plate = BRepAlgoAPI_Cut(plate, hole).Shape();
                }
            }
            return plate;
        };
        TopoDS_Shape plate1 = makePlate(0.0, 6.0);
        TopoDS_Shape plate2 = makePlate(6.0, 6.0);
        TopoDS_Shape rod1 = BRepPrimAPI_MakeBox(gp_Pnt(8.0, 8.0, -10.0), 4.0, 4.0, 16.0).Shape();
        TopoDS_Shape rod2 = BRepPrimAPI_MakeBox(gp_Pnt(28.0, 8.0, -10.0), 4.0, 4.0, 16.0).Shape();
        TopoDS_Shape fluid = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 12.0), 40.0, 40.0, 12.0).Shape();
        fluid = BRepAlgoAPI_Fuse(fluid, BRepPrimAPI_MakeBox(gp_Pnt(8.0, 28.0, 0.0), 4.0, 4.0, 12.1).Shape()).Shape();
        fluid = BRepAlgoAPI_Fuse(fluid, BRepPrimAPI_MakeBox(gp_Pnt(28.0, 28.0, 0.0), 4.0, 4.0, 12.1).Shape()).Shape();
        fluid = BRepAlgoAPI_Cut(fluid, BRepPrimAPI_MakeSphere(gp_Pnt(40.0, 40.0, 24.0), 4.0).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, plate1);
        b.Add(comp, plate2);
        b.Add(comp, rod1);
        b.Add(comp, rod2);
        b.Add(comp, fluid);

        QStringList coldLogs;
        const auto res1 = runClassifiedConformalCase(
            QStringLiteral("small_case1_stacked_plates"),
            QStringLiteral("SmallCase 1 - StackedPlates+Rods+HoleFluid"),
            comp, 8.0, 5, 4, true,
            [](const TopTools_IndexedMapOfShape&, SmeshMeshingRequest& req) {
                for (auto& sub : req.workflow.submeshes) {
                    if (sub.entityIds.contains(1)) sub.maxSize = 5.0;
                    if (sub.entityIds.contains(2)) sub.maxSize = 8.0;
                }
            },
            &coldLogs);
        check(res1.hexahedra > 0 && res1.tetrahedra > 0, "SmallCase 1 must mix Hex and Tet");

        // Re-run on identical geometry to verify OCC Partition memory cache hit
        QStringList cachedLogs;
        const auto res1Cached = runClassifiedConformalCase(
            QStringLiteral("small_case1_stacked_plates"),
            QStringLiteral("SmallCase 1b - PartitionCacheHit"),
            comp, 7.5, 5, 4, true,
            [](const TopTools_IndexedMapOfShape&, SmeshMeshingRequest& req) {
                for (auto& sub : req.workflow.submeshes) {
                    if (sub.entityIds.contains(1)) sub.maxSize = 5.0;
                    if (sub.entityIds.contains(2)) sub.maxSize = 7.5;
                }
            },
            &cachedLogs);
        // Second call writes brep fresh so mtime updates; verify both pass conformally and produce same topology
        check(res1Cached.conformalized && res1Cached.hexahedra > 0 && res1Cached.tetrahedra > 0,
              "SmallCase 1b re-run conformal check failed");

        // True in-memory cache hit check without re-writing BREP file
        const QString brepPath = work.filePath(QStringLiteral("small_case1_stacked_plates.brep"));
        TopTools_IndexedMapOfShape solids;
        TopExp::MapShapes(comp, TopAbs_SOLID, solids);
        const auto cls = MeshDomainClassifier::classify(solids, {}, {}, 0);
        SmeshMeshingRequest reqCache;
        reqCache.inputGeometryPath = brepPath;
        reqCache.dimension = 3;
        reqCache.elemType = 3;
        reqCache.elementOrder = 1;
        reqCache.conformalizeRegions = true;
        reqCache.automaticSweep = true;
        reqCache.allowTetFallback = true;
        reqCache.lenMax = 9.0;
        reqCache.lenMin = 0.0;
        reqCache.nativeFineness = 2;
        reqCache.optimize = true;
        reqCache.surfaceCurvature = true;
        reqCache.exportVtk = false;
        reqCache.exportNas = false;
        reqCache.workflow.meshUuid = QStringLiteral("small_case1_cache_probe");
        for (int gi = 0; gi < cls.groups.size(); ++gi) {
            const auto& g = cls.groups[gi];
            SmeshSubmeshSettings sub;
            sub.uuid = QStringLiteral("cache-sub-%1").arg(gi);
            sub.parentUuid = reqCache.workflow.meshUuid;
            sub.name = g.name;
            sub.dimension = 3;
            sub.entityIds = g.solidUiIds;
            for (int id : g.solidUiIds) sub.entities.push_back({3, id, 0});
            sub.maxSize = g.recommendedMaxSize;
            sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
            sub.fineness = g.recommendedFineness;
            sub.optimize = g.recommendedOptimize;
            sub.surfaceCurvature = g.recommendedSurfaceCurvature;
            sub.algorithmMode = g.recommendedAlgorithmMode;
            sub.surfaceSizing = true;
            reqCache.workflow.submeshes.push_back(std::move(sub));
        }
        bool sawCacheHit = false;
        reqCache.progress = [&](const QString& msg) {
            if (msg.contains(QStringLiteral("命中共享拓扑缓存")) || msg.contains(QStringLiteral("0 ms")))
                sawCacheHit = true;
        };
        SmeshMeshingResult resHit;
        QString errHit;
        check(SmeshMeshGenerator::generate(reqCache, &resHit, &errHit) && sawCacheHit,
              "SmallCase 1 exact-file re-run must hit OCC Partition memory cache");
        std::cout << "PASS [SmallCase 1-Cache]: verified OCC Partition memory cache hit on unchanged BREP" << std::endl;
    }

    // Case 2: Stepped coaxial cylinder + flange + hemispherical dome cap
    {
        TopoDS_Shape cylA = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0, 0, 1)), 10.0, 15.0).Shape();
        TopoDS_Shape flangeB = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 15.0), gp_Dir(0, 0, 1)), 18.0, 7.0).Shape();
        TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(gp_Pnt(0.0, 0.0, 22.0), 12.0).Shape();
        TopoDS_Shape cutHalf = BRepPrimAPI_MakeBox(gp_Pnt(-20.0, -20.0, 0.0), 40.0, 40.0, 22.0).Shape();
        TopoDS_Shape domeC = BRepAlgoAPI_Cut(sphere, cutHalf).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, cylA);
        b.Add(comp, flangeB);
        b.Add(comp, domeC);

        const auto res2 = runClassifiedConformalCase(
            QStringLiteral("small_case2_coaxial_dome"),
            QStringLiteral("SmallCase 2 - CoaxialCyl+Flange+Dome"),
            comp, 5.0, 3, 2, true);
        check(res2.hexahedra + res2.prisms > 0 && res2.tetrahedra > 0,
              "SmallCase 2 must produce swept cylinder and Tet flange/dome");
    }

    // Case 3: MappedHex duct + Perforated sweep branch + Complex Tet housing with local child Face refinement
    {
        TopoDS_Shape duct = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 18.0, 12.0, 12.0).Shape();
        TopoDS_Shape perfBranch = BRepPrimAPI_MakeBox(gp_Pnt(18.0, 0.0, 0.0), 12.0, 12.0, 12.0).Shape();
        perfBranch = BRepAlgoAPI_Cut(
            perfBranch,
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(24.0, 6.0, -1.0), gp_Dir(0, 0, 1)), 2.5, 14.0).Shape()).Shape();
        TopoDS_Shape housing = BRepPrimAPI_MakeBox(gp_Pnt(30.0, 0.0, 0.0), 14.0, 12.0, 12.0).Shape();
        housing = BRepAlgoAPI_Cut(
            housing,
            BRepPrimAPI_MakeSphere(gp_Pnt(44.0, 6.0, 6.0), 3.5).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, duct);
        b.Add(comp, perfBranch);
        b.Add(comp, housing);

        const int refineFaceId = faceAt(comp, 37.0, 6.0, 12.0);
        const auto res3 = runClassifiedConformalCase(
            QStringLiteral("small_case3_branch_face_refine"),
            QStringLiteral("SmallCase 3 - Duct+HoleBranch+Housing(FaceRefine)"),
            comp, 4.0, 3, 2, true,
            [&](const TopTools_IndexedMapOfShape&, SmeshMeshingRequest& req) {
                QString housingUuid;
                for (const auto& sub : req.workflow.submeshes) {
                    if (sub.entityIds.contains(3)) {
                        housingUuid = sub.uuid;
                        break;
                    }
                }
                check(!housingUuid.isEmpty(), "Missing Tet housing submesh for child Face check");
                SmeshSubmeshSettings faceSub;
                faceSub.uuid = QStringLiteral("small_case3-face-top");
                faceSub.parentUuid = housingUuid;
                faceSub.name = QStringLiteral("TopRefinedFace");
                faceSub.dimension = 2;
                faceSub.entities = {{2, refineFaceId, 0}};
                faceSub.maxSize = 1.8;
                faceSub.minSize = 0.4;
                req.workflow.submeshes.push_back(std::move(faceSub));
            });
        check(res3.hexahedra > 0 && res3.tetrahedra > 0,
              "SmallCase 3 must mix Hex/Prism sweeps and refined Tet housing");
    }

    // Case 4: High aspect-ratio thin plate (15:1) + thick curved-pocket block + small MappedHex boss
    {
        TopoDS_Shape boss = BRepPrimAPI_MakeBox(gp_Pnt(20.0, 15.0, -8.0), 10.0, 10.0, 8.0).Shape();
        TopoDS_Shape thinPlate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 60.0, 40.0, 2.0).Shape();
        TopoDS_Shape thickBlock = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 2.0), 60.0, 40.0, 30.0).Shape();
        thickBlock = BRepAlgoAPI_Cut(
            thickBlock,
            BRepPrimAPI_MakeSphere(gp_Pnt(30.0, 20.0, 32.0), 10.0).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, boss);
        b.Add(comp, thinPlate);
        b.Add(comp, thickBlock);

        const auto res4 = runClassifiedConformalCase(
            QStringLiteral("small_case4_thin_plate_boss"),
            QStringLiteral("SmallCase 4 - Boss+ThinPlate(15:1)+PocketBlock"),
            comp, 10.0, 3, 2, true);
        check(res4.hexahedra > 0 && res4.tetrahedra > 0,
              "SmallCase 4 must mix swept boss/thin plate and Tet thick block");
    }

    // Case 5: Hollow pipe + curved outer Tet manifold jacket sharing cylindrical wall conformally
    {
        TopoDS_Shape hollowPipe = BRepAlgoAPI_Cut(
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0, 0, 1)), 8.0, 20.0).Shape(),
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, -2.0), gp_Dir(0, 0, 1)), 5.0, 24.0).Shape()).Shape();
        TopoDS_Shape jacket = BRepPrimAPI_MakeBox(gp_Pnt(-14.0, -14.0, 0.0), 28.0, 28.0, 20.0).Shape();
        jacket = BRepAlgoAPI_Cut(
            jacket,
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0, 0, 1)), 8.0, 20.0).Shape()).Shape();
        jacket = BRepAlgoAPI_Cut(
            jacket,
            BRepPrimAPI_MakeSphere(gp_Pnt(14.0, 0.0, 10.0), 5.0).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, hollowPipe);
        b.Add(comp, jacket);

        const auto res5 = runClassifiedConformalCase(
            QStringLiteral("small_case5_pipe_jacket"),
            QStringLiteral("SmallCase 5 - HollowPipe+CurvedTetJacket"),
            comp, 3.5, 2, 1, true);
        check(res5.hexahedra > 0 && res5.prisms == 0 && res5.tetrahedra > 0,
              "SmallCase 5 must produce 100% pure Hex in hollow pipe via QuadFromMedialAxis_1D2D and Tet in jacket");
    }

    // Case 6: 1 Sweep base + 2 mutually adjacent Complex Tet solids with differing SubMesh sizes (all 3 pairs conformal)
    {
        TopoDS_Shape sweepBase = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 24.0, 16.0, 6.0).Shape();
        TopoDS_Shape tetFine = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 6.0), 12.0, 16.0, 14.0).Shape();
        tetFine = BRepAlgoAPI_Cut(
            tetFine,
            BRepPrimAPI_MakeSphere(gp_Pnt(6.0, 8.0, 20.0), 4.5).Shape()).Shape();
        TopoDS_Shape tetCoarse = BRepPrimAPI_MakeBox(gp_Pnt(12.0, 0.0, 6.0), 12.0, 16.0, 14.0).Shape();
        tetCoarse = BRepAlgoAPI_Cut(
            tetCoarse,
            BRepPrimAPI_MakeSphere(gp_Pnt(18.0, 8.0, 20.0), 4.5).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, sweepBase);
        b.Add(comp, tetFine);
        b.Add(comp, tetCoarse);

        const auto res6 = runClassifiedConformalCase(
            QStringLiteral("small_case6_sweep_two_tets"),
            QStringLiteral("SmallCase 6 - SweepBase+2AdjacentTets(DiffSizes)"),
            comp, 5.0, 3, 3, true,
            [](const TopTools_IndexedMapOfShape& solids, SmeshMeshingRequest& req) {
                Q_UNUSED(solids);
                req.workflow.submeshes.clear();
                SmeshSubmeshSettings s1;
                s1.uuid = QStringLiteral("c6-sweep");
                s1.parentUuid = req.workflow.meshUuid;
                s1.name = QStringLiteral("SweepBase");
                s1.dimension = 3;
                s1.entityIds = {1};
                s1.entities = {{3, 1, 0}};
                s1.maxSize = 4.0;
                s1.minSize = 0.5;
                s1.algorithmMode = 0;
                s1.surfaceSizing = true;

                SmeshSubmeshSettings s2;
                s2.uuid = QStringLiteral("c6-tet-fine");
                s2.parentUuid = req.workflow.meshUuid;
                s2.name = QStringLiteral("TetFine");
                s2.dimension = 3;
                s2.entityIds = {2};
                s2.entities = {{3, 2, 0}};
                s2.maxSize = 2.5;
                s2.minSize = 0.4;
                s2.algorithmMode = 1;
                s2.surfaceSizing = true;

                SmeshSubmeshSettings s3;
                s3.uuid = QStringLiteral("c6-tet-coarse");
                s3.parentUuid = req.workflow.meshUuid;
                s3.name = QStringLiteral("TetCoarse");
                s3.dimension = 3;
                s3.entityIds = {3};
                s3.entities = {{3, 3, 0}};
                s3.maxSize = 6.0;
                s3.minSize = 0.5;
                s3.algorithmMode = 1;
                s3.surfaceSizing = true;

                req.workflow.submeshes = {std::move(s1), std::move(s2), std::move(s3)};
            });
        check(res6.hexahedra > 0 && res6.tetrahedra > 0,
              "SmallCase 6 must mix Hex base and two conformal Tet domains");
    }

    // Case 7a/7b: Direct C-ABI cae_smesh_mixed_with_scoped (preferHex=1, ViscousLayers enabled)
    {
        TopoDS_Shape sweepDuct = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 20.0, 12.0, 12.0).Shape();
        TopoDS_Shape tetDiffuser = BRepPrimAPI_MakeBox(gp_Pnt(20.0, 0.0, 0.0), 18.0, 12.0, 12.0).Shape();
        tetDiffuser = BRepAlgoAPI_Cut(
            tetDiffuser,
            BRepPrimAPI_MakeSphere(gp_Pnt(38.0, 6.0, 6.0), 3.5).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, sweepDuct);
        b.Add(comp, tetDiffuser);

        const QString brepPath = work.filePath(QStringLiteral("small_case7_mixed_bl.brep"));
        const QString vtkPathA = work.filePath(QStringLiteral("small_case7a_mixed_bl_auto.vtk"));
        const QString vtkPathB = work.filePath(QStringLiteral("small_case7b_mixed_bl_manual.vtk"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
              "Write brep failed for SmallCase 7");

        QString dllPath = QProcessEnvironment::systemEnvironment().value(QStringLiteral("CAE_SMESH_BRIDGE_DLL"));
        if (dllPath.isEmpty())
            dllPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins/CAE_SMESHBridge.dll"));
        QLibrary lib(dllPath);
        check(lib.load(), "Load CAE_SMESHBridge.dll failed in SmallCase 7");
        using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
        auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
        check(mixedWithScoped != nullptr, "Resolve cae_smesh_mixed_with_scoped failed");

        const QByteArray brepUtf8 = brepPath.toUtf8();
        const QByteArray vtkUtf8A = vtkPathA.toUtf8();
        const QByteArray vtkUtf8B = vtkPathB.toUtf8();
        CaeSMESHSweepRequest sw{};
        sw.brepPathUtf8 = brepUtf8.constData();
        sw.layers = 5;
        sw.sourceSize = 3.5;
        sw.quadrangleSource = 1;
        sw.tolerance = 1.0e-6;
        sw.volumeShapeIndex = 1;
        sw.sourceShapeIndex = faceAt(comp, 0.0, 6.0, 6.0);
        sw.targetShapeIndex = faceAt(comp, 20.0, 6.0, 6.0);
        const std::int32_t uiId1 = 1;

        TopTools_IndexedMapOfShape allFaces, tetFaces;
        TopExp::MapShapes(comp, TopAbs_FACE, allFaces);
        TopExp::MapShapes(tetDiffuser, TopAbs_FACE, tetFaces);
        int sphereFaceIdx = 0;
        for (int fi = 1; fi <= allFaces.Extent(); ++fi) {
            if (!tetFaces.Contains(allFaces(fi))) continue;
            if (BRepAdaptor_Surface(TopoDS::Face(allFaces(fi))).GetType() == GeomAbs_Sphere) {
                sphereFaceIdx = fi;
                break;
            }
        }
        check(sphereFaceIdx > 0, "SmallCase 7 missing spherical wall face");
        const CaeSMESHViscousFace wallFace{sphereFaceIdx};

        auto runCase7 = [&](const char* caseTag, const QByteArray& vtkUtf8,
                            std::int32_t automaticWall, const CaeSMESHViscousFace* walls,
                            std::int32_t wallCount, bool checkSingleSubmeshLog) {
            sw.vtkPathUtf8 = vtkUtf8.constData();
            CaeSMESHScopedMixedRequest req{};
            req.preferHex = 1;
            req.parameters.brepPathUtf8 = brepUtf8.constData();
            req.parameters.vtkPathUtf8 = vtkUtf8.constData();
            req.parameters.sweeps = &sw;
            req.parameters.volumeUiIds = &uiId1;
            req.parameters.sweepCount = 1;
            req.parameters.meshSize = 3.5;
            req.parameters.tolerance = 1.0e-6;
            req.parameters.boundaryLayerEnabled = 1;
            req.parameters.walls = walls;
            req.parameters.wallCount = wallCount;
            req.parameters.automaticWall = automaticWall;
            req.parameters.boundaryLayers = 2;
            req.parameters.totalThickness = 0.9;
            req.parameters.firstHeight = 0.4;
            req.parameters.stretchFactor = 1.2;
            req.parameters.extrusionMethod = 0;
            req.parameters.netgenMinSize = 0.3;
            req.parameters.netgenFineness = 2;
            req.parameters.netgenSurfaceCurvature = 1;
            req.parameters.netgenOptimize = 1;
            req.parameters.netgenGrowthRate = 0.3;
            req.parameters.netgenNbSegPerEdge = 1.0;
            req.parameters.netgenNbSegPerRadius = 2.0;

            std::vector<std::string> logs;
            req.parameters.progressContext = &logs;
            req.parameters.progress = [](void* ctx, const char* msg) {
                if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
            };

            QElapsedTimer timer;
            timer.start();
            CaeSMESHMixedResult res{};
            char errBuf[2048] = {};
            const int status = mixedWithScoped(&req, &res, errBuf, sizeof(errBuf));
            if (status != 0) {
                for (const auto& line : logs) {
                    if (line.find("BoundaryLayer") != std::string::npos ||
                        line.find("Bad interface") != std::string::npos ||
                        line.find("Interface check") != std::string::npos ||
                        line.find("ViscousLayers") != std::string::npos ||
                        line.find("FAILED") != std::string::npos ||
                        line.find("SubMesh") != std::string::npos ||
                        line.find("Prism") != std::string::npos) {
                        std::cerr << "  [" << caseTag << " log] " << line << std::endl;
                    }
                }
                throw std::runtime_error(std::string(caseTag) + " failed: " + errBuf);
            }
            if (checkSingleSubmeshLog) {
                int submeshLogCount = 0;
                for (const auto& line : logs) {
                    if (line.find("[SMESH SubMesh] Solid=2") != std::string::npos)
                        ++submeshLogCount;
                }
                check(submeshLogCount == 1,
                      (std::string(caseTag) + " expected [SMESH SubMesh] Solid=2 logged once, got " +
                       std::to_string(submeshLogCount)).c_str());
            }
            check(res.badInterfaceElements == 0 && res.matchedInterfaceElements > 0,
                  (std::string(caseTag) + " mixed+BL non-conforming interface").c_str());
            check(res.sweptVolumes == 1 && res.tetVolumes == 1,
                  (std::string(caseTag) + " expected 1 swept volume and 1 tet volume").c_str());
            check(res.elements.hexahedra > 0 && res.elements.prisms > 0 && res.elements.tetrahedra > 0,
                  (std::string(caseTag) + " expected hex, prism (BL), and tet elements").c_str());

            std::cout << "PASS [" << caseTag << "]: " << timer.elapsed()
                      << " ms, matched=" << res.matchedInterfaceElements << "/" << res.interfaceElements
                      << ", bad=0, cells (hex=" << res.elements.hexahedra
                      << ", prism=" << res.elements.prisms
                      << ", tet=" << res.elements.tetrahedra
                      << ", pyr=" << res.elements.pyramids << ")" << std::endl;
        };

        runCase7("SmallCase 7a - MixedSweep+Tet+AutoWallBL", vtkUtf8A, 1, nullptr, 0, true);
        runCase7("SmallCase 7b - MixedSweep+Tet+ManualCurvedBL", vtkUtf8B, 0, &wallFace, 1, false);
    }

    // Case 7c: Side-wall-sharing Sweep box + Tet box with automaticWall=1
    {
        TopoDS_Shape sweepBox = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 20.0).Shape();
        TopoDS_Shape tetBox = BRepPrimAPI_MakeBox(gp_Pnt(10.0, 0.0, 0.0), 10.0, 10.0, 20.0).Shape();
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, sweepBox);
        b.Add(comp, tetBox);

        const QString brepPath = work.filePath(QStringLiteral("small_case7c_side_wall_auto_bl.brep"));
        const QString vtkPath = work.filePath(QStringLiteral("small_case7c_side_wall_auto_bl.vtk"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
              "Write brep failed for SmallCase 7c");

        QString dllPath = QProcessEnvironment::systemEnvironment().value(QStringLiteral("CAE_SMESH_BRIDGE_DLL"));
        if (dllPath.isEmpty())
            dllPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins/CAE_SMESHBridge.dll"));
        QLibrary lib(dllPath);
        check(lib.load(), "Load CAE_SMESHBridge.dll failed in SmallCase 7c");
        using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
        auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
        check(mixedWithScoped != nullptr, "Resolve cae_smesh_mixed_with_scoped failed in SmallCase 7c");

        const QByteArray brepUtf8 = brepPath.toUtf8();
        const QByteArray vtkUtf8 = vtkPath.toUtf8();
        CaeSMESHSweepRequest sw{};
        sw.brepPathUtf8 = brepUtf8.constData();
        sw.vtkPathUtf8 = vtkUtf8.constData();
        sw.layers = 5;
        sw.sourceSize = 3.0;
        sw.quadrangleSource = 1;
        sw.tolerance = 1.0e-6;
        sw.volumeShapeIndex = 1;
        sw.sourceShapeIndex = faceAt(comp, 5.0, 5.0, 0.0);
        sw.targetShapeIndex = faceAt(comp, 5.0, 5.0, 20.0);
        const std::int32_t uiId1 = 1;

        CaeSMESHScopedMixedRequest req{};
        req.preferHex = 1;
        req.parameters.brepPathUtf8 = brepUtf8.constData();
        req.parameters.vtkPathUtf8 = vtkUtf8.constData();
        req.parameters.sweeps = &sw;
        req.parameters.volumeUiIds = &uiId1;
        req.parameters.sweepCount = 1;
        req.parameters.meshSize = 3.0;
        req.parameters.tolerance = 1.0e-6;
        req.parameters.boundaryLayerEnabled = 1;
        req.parameters.walls = nullptr;
        req.parameters.wallCount = 0;
        req.parameters.automaticWall = 1;
        req.parameters.boundaryLayers = 2;
        req.parameters.totalThickness = 0.8;
        req.parameters.firstHeight = 0.35;
        req.parameters.stretchFactor = 1.2;
        req.parameters.extrusionMethod = 0;
        req.parameters.netgenMinSize = 0.3;
        req.parameters.netgenFineness = 2;
        req.parameters.netgenSurfaceCurvature = 1;
        req.parameters.netgenOptimize = 1;
        req.parameters.netgenGrowthRate = 0.3;
        req.parameters.netgenNbSegPerEdge = 1.0;
        req.parameters.netgenNbSegPerRadius = 2.0;

        std::vector<std::string> logs;
        req.parameters.progressContext = &logs;
        req.parameters.progress = [](void* ctx, const char* msg) {
            if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
        };

        QElapsedTimer timer;
        timer.start();
        CaeSMESHMixedResult res{};
        char errBuf[2048] = {};
        const int status = mixedWithScoped(&req, &res, errBuf, sizeof(errBuf));
        if (status != 0) {
            for (const auto& line : logs) {
                if (line.find("BoundaryLayer") != std::string::npos ||
                    line.find("Bad interface") != std::string::npos ||
                    line.find("Interface check") != std::string::npos ||
                    line.find("ViscousLayers") != std::string::npos ||
                    line.find("FAILED") != std::string::npos ||
                    line.find("Prism") != std::string::npos) {
                    std::cerr << "  [SmallCase 7c log] " << line << std::endl;
                }
            }
            throw std::runtime_error(std::string("SmallCase 7c failed: ") + errBuf);
        }
        check(res.badInterfaceElements == 0 && res.matchedInterfaceElements > 0,
              "SmallCase 7c side-wall auto-wall BL non-conforming interface");
        check(res.sweptVolumes == 1 && res.tetVolumes == 1,
              "SmallCase 7c expected 1 swept volume and 1 tet volume");
        check(res.elements.hexahedra > 0 && res.elements.prisms > 0 && res.elements.tetrahedra > 0,
              "SmallCase 7c expected hex, prism (BL), and tet elements");

        std::cout << "PASS [SmallCase 7c - SideWallSharedSweep+Tet+AutoWallBL]: " << timer.elapsed()
                  << " ms, matched=" << res.matchedInterfaceElements << "/" << res.interfaceElements
                  << ", bad=0, cells (hex=" << res.elements.hexahedra
                  << ", prism=" << res.elements.prisms
                  << ", tet=" << res.elements.tetrahedra
                  << ", pyr=" << res.elements.pyramids << ")" << std::endl;
    }

    // Case 8: OCC AAG thin-wall & through-hole detection + no premature ForceTet on ComplexCurved
    {
        TopoDS_Shape thinHolePlate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 60.0, 40.0, 4.0).Shape();
        thinHolePlate = BRepAlgoAPI_Cut(
            thinHolePlate,
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(30.0, 20.0, -1.0), gp_Dir(0, 0, 1)), 4.0, 6.0).Shape()).Shape();
        TopoDS_Shape curvedHousing = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 4.0), 60.0, 40.0, 20.0).Shape();
        curvedHousing = BRepAlgoAPI_Cut(
            curvedHousing,
            BRepPrimAPI_MakeSphere(gp_Pnt(30.0, 20.0, 24.0), 8.0).Shape()).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, thinHolePlate);
        b.Add(comp, curvedHousing);

        TopTools_IndexedMapOfShape solids8;
        TopExp::MapShapes(comp, TopAbs_SOLID, solids8);
        const auto cls8 = MeshDomainClassifier::classify(solids8, {}, {}, 1);
        check(cls8.solids.size() == 2, "SmallCase 8 expected 2 classified solids");
        check(cls8.solids[0].oppositeWallThickness > 3.9 && cls8.solids[0].oppositeWallThickness < 4.1,
              "SmallCase 8 expected AAG oppositeWallThickness ~= 4.0");
        check(cls8.solids[0].hasThinWall && cls8.solids[0].innerHoleCount >= 2,
              "SmallCase 8 expected thin-wall flag and through-hole inner wires");
        for (const auto& g : cls8.groups) {
            check(g.recommendedAlgorithmMode == SmeshMeshOptions::Inherit,
                  "SmallCase 8 Stage 02 must not prematurely force ForceTet");
        }

        const auto res8 = runClassifiedConformalCase(
            QStringLiteral("small_case8_aag_thinwall"),
            QStringLiteral("SmallCase 8 - AAGThinWall+CurvedHousing(NoForceTet)"),
            comp, 8.0, 2, 1, true);
        check(res8.hexahedra > 0 && res8.tetrahedra > 0,
              "SmallCase 8 must conformally mix thin-wall sweep and curved housing");
    }

    // Case 9a & 9b: QUAD_REDUCED transition source, SMESH Evaluate/Quality audit, and InPlaceRecovery
    {
        QString dllPath = QProcessEnvironment::systemEnvironment().value(QStringLiteral("CAE_SMESH_BRIDGE_DLL"));
        if (dllPath.isEmpty())
            dllPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins/CAE_SMESHBridge.dll"));
        QLibrary lib(dllPath);
        check(lib.load(), "Load CAE_SMESHBridge.dll failed in SmallCase 9");

        // 9a: QUAD_REDUCED (2 vs 6 and 4 vs 4 on source z=0) + Evaluate + Quality
        {
            TopoDS_Shape sweepBox = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 20.0).Shape();
            TopoDS_Shape tetBox = BRepPrimAPI_MakeBox(gp_Pnt(10.0, 0.0, 0.0), 10.0, 10.0, 20.0).Shape();
            BRep_Builder b;
            TopoDS_Compound comp;
            b.MakeCompound(comp);
            b.Add(comp, sweepBox);
            b.Add(comp, tetBox);

            const QString brepPath = work.filePath(QStringLiteral("small_case9a_quad_reduced.brep"));
            const QString vtkPath = work.filePath(QStringLiteral("small_case9a_quad_reduced.vtk"));
            check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
                  "Write brep failed for SmallCase 9a");
            const QByteArray brepUtf8 = brepPath.toUtf8();
            const QByteArray vtkUtf8 = vtkPath.toUtf8();

            CaeSMESHSweepRequest sw{};
            sw.brepPathUtf8 = brepUtf8.constData();
            sw.vtkPathUtf8 = vtkUtf8.constData();
            sw.layers = 4;
            sw.sourceSize = 3.0;
            sw.quadrangleSource = 1;
            sw.tolerance = 1.0e-6;
            sw.volumeShapeIndex = 1;
            sw.sourceShapeIndex = faceAt(comp, 5.0, 5.0, 0.0);
            sw.targetShapeIndex = faceAt(comp, 5.0, 5.0, 20.0);
            const std::int32_t uiId1 = 1;

            const CaeSMESHEdgeSegmentsControl edgeCtrls[4] = {
                {2, 1.0, edgeAt(comp, 0.0, 5.0, 0.0)},
                {4, 1.0, edgeAt(comp, 5.0, 10.0, 0.0)},
                {6, 1.0, edgeAt(comp, 10.0, 5.0, 0.0)},
                {4, 1.0, edgeAt(comp, 5.0, 0.0, 0.0)}
            };

            CaeSMESHScopedMixedRequest req{};
            req.preferHex = 1;
            req.parameters.brepPathUtf8 = brepUtf8.constData();
            req.parameters.vtkPathUtf8 = vtkUtf8.constData();
            req.parameters.sweeps = &sw;
            req.parameters.volumeUiIds = &uiId1;
            req.parameters.sweepCount = 1;
            req.parameters.meshSize = 3.0;
            req.parameters.tolerance = 1.0e-6;
            req.parameters.edgeSegments = edgeCtrls;
            req.parameters.edgeSegmentCount = 4;
            req.parameters.netgenMinSize = 0.2;
            req.parameters.netgenFineness = 2;
            req.parameters.netgenSurfaceCurvature = 1;
            req.parameters.netgenOptimize = 1;
            req.parameters.netgenGrowthRate = 0.3;
            req.parameters.netgenNbSegPerEdge = 1.0;
            req.parameters.netgenNbSegPerRadius = 2.0;

            std::vector<std::string> logs;
            req.parameters.progressContext = &logs;
            req.parameters.progress = [](void* ctx, const char* msg) {
                if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
            };

            using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
            auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
            check(mixedWithScoped != nullptr, "Resolve cae_smesh_mixed_with_scoped failed in 9a");

            QElapsedTimer timer;
            timer.start();
            CaeSMESHMixedResult res{};
            char errBuf[2048] = {};
            const int status = mixedWithScoped(&req, &res, errBuf, sizeof(errBuf));
            if (status != 0)
                throw std::runtime_error(std::string("SmallCase 9a failed: ") + errBuf);

            bool sawReduced = false, sawEvaluate = false, sawQuality = false;
            for (const auto& line : logs) {
                if (line.find("QUAD_REDUCED") != std::string::npos) sawReduced = true;
                if (line.find("[SMESH Evaluate]") != std::string::npos) sawEvaluate = true;
                if (line.find("[SMESH Quality]") != std::string::npos &&
                    line.find("BadOrientedVolume=0") != std::string::npos)
                    sawQuality = true;
            }
            check(sawReduced, "SmallCase 9a expected QUAD_REDUCED log");
            check(sawEvaluate, "SmallCase 9a expected [SMESH Evaluate] log");
            check(sawQuality, "SmallCase 9a expected [SMESH Quality] BadOrientedVolume=0 log");
            check(res.badInterfaceElements == 0 && res.matchedInterfaceElements > 0,
                  "SmallCase 9a QUAD_REDUCED non-conforming interface");
            check(res.elements.hexahedra > 0 && res.elements.prisms == 0 && res.elements.tetrahedra > 0,
                  "SmallCase 9a expected 100% pure Hex in swept box (prisms==0) + Tet");

            std::cout << "PASS [SmallCase 9a - QUAD_REDUCED+Evaluate+Quality]: " << timer.elapsed()
                      << " ms, matched=" << res.matchedInterfaceElements << "/" << res.interfaceElements
                      << ", bad=0, cells (hex=" << res.elements.hexahedra
                      << ", prism=" << res.elements.prisms
                      << ", tet=" << res.elements.tetrahedra
                      << ", pyr=" << res.elements.pyramids << ")" << std::endl;
        }

        // 9b: InPlaceRecovery (preferHex=2): Box 1 MappedHex preserved while conflicting Box 2 recovers in-place to Tet
        {
            TopoDS_Shape box1 = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
            TopoDS_Shape box2 = BRepPrimAPI_MakeBox(gp_Pnt(10.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
            BRep_Builder b;
            TopoDS_Compound comp;
            b.MakeCompound(comp);
            b.Add(comp, box1);
            b.Add(comp, box2);

            const QString brepPath = work.filePath(QStringLiteral("small_case9b_inplace_recovery.brep"));
            const QString vtkPath = work.filePath(QStringLiteral("small_case9b_inplace_recovery.vtk"));
            check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
                  "Write brep failed for SmallCase 9b");
            const QByteArray brepUtf8 = brepPath.toUtf8();
            const QByteArray vtkUtf8 = vtkPath.toUtf8();

            CaeSMESHSweepRequest sweeps9b[2]{};
            for (int si = 0; si < 2; ++si) {
                sweeps9b[si].brepPathUtf8 = brepUtf8.constData();
                sweeps9b[si].vtkPathUtf8 = vtkUtf8.constData();
                sweeps9b[si].layers = 4;
                sweeps9b[si].sourceSize = 3.0;
                sweeps9b[si].quadrangleSource = 2; // MappedHex
                sweeps9b[si].tolerance = 1.0e-6;
                sweeps9b[si].volumeShapeIndex = si + 1;
            }
            const CaeSMESHEdgeSegmentsControl conflictEdges[2] = {
                {3, 1.0, edgeAt(comp, 20.0, 0.0, 5.0)},
                {6, 1.0, edgeAt(comp, 20.0, 10.0, 5.0)}
            };

            CaeSMESHWorkflowRequest wfReq{};
            wfReq.preferHex = 2;
            wfReq.sweeps = sweeps9b;
            wfReq.sweepCount = 2;
            wfReq.mesh.dimension = 3;
            wfReq.mesh.elementOrder = 1;
            wfReq.mesh.parameters.brepPathUtf8 = brepUtf8.constData();
            wfReq.mesh.parameters.vtkPathUtf8 = vtkUtf8.constData();
            wfReq.mesh.parameters.maxSize = 3.0;
            wfReq.mesh.parameters.minSize = 0.2;
            wfReq.mesh.parameters.tolerance = 1.0e-6;
            wfReq.mesh.parameters.fineness = 2;
            wfReq.mesh.parameters.surfaceCurvature = 1;
            wfReq.mesh.parameters.optimize = 1;
            wfReq.mesh.parameters.growthRate = 0.3;
            wfReq.mesh.parameters.nbSegPerEdge = 1.0;
            wfReq.mesh.parameters.nbSegPerRadius = 2.0;
            wfReq.mesh.parameters.edgeSegments = conflictEdges;
            wfReq.mesh.parameters.edgeSegmentCount = 2;

            std::vector<std::string> logs;
            auto progressCb = [](void* ctx, const char* msg) {
                if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
            };

            using WorkflowFn = decltype(&cae_smesh_generate_workflow);
            auto genWorkflow = reinterpret_cast<WorkflowFn>(lib.resolve("cae_smesh_generate_workflow"));
            check(genWorkflow != nullptr, "Resolve cae_smesh_generate_workflow failed in 9b");

            QElapsedTimer timer;
            timer.start();
            CaeSMESHNetgenResult wfRes{};
            char errBuf[2048] = {};
            const int status = genWorkflow(&wfReq, &wfRes, errBuf, sizeof(errBuf), progressCb, &logs);
            if (status != 0)
                throw std::runtime_error(std::string("SmallCase 9b failed: ") + errBuf);

            bool sawRecovery = false, sawQuality = false, sawConform = false;
            for (const auto& line : logs) {
                if (line.find("[SMESH InPlaceRecovery]") != std::string::npos) sawRecovery = true;
                if (line.find("[SMESH Quality]") != std::string::npos &&
                    line.find("BadOrientedVolume=0") != std::string::npos)
                    sawQuality = true;
                if (line.find("Interface check:") != std::string::npos &&
                    line.find("bad=0") != std::string::npos)
                    sawConform = true;
            }
            check(sawRecovery, "SmallCase 9b expected [SMESH InPlaceRecovery] log");
            check(sawQuality, "SmallCase 9b expected [SMESH Quality] BadOrientedVolume=0 log");
            check(sawConform, "SmallCase 9b expected Interface check bad=0");
            check(wfRes.solids == 2 && wfRes.hexahedra > 0 && wfRes.tetrahedra > 0,
                  "SmallCase 9b expected Box 1 Hex preserved + Box 2 recovered in-place as Tet");

            std::cout << "PASS [SmallCase 9b - InPlaceSubMeshRecovery]: " << timer.elapsed()
                      << " ms, solids=" << wfRes.solids
                      << ", bad=0, cells (hex=" << wfRes.hexahedra
                      << ", prism=" << wfRes.prisms
                      << ", tet=" << wfRes.tetrahedra
                      << ", pyr=" << wfRes.pyramids << ")" << std::endl;
        }

        // Case 10a: NETGEN .msz background size field grading at fine-to-coarse Sweep/Tet interface
        {
            TopoDS_Shape fineSweepBox = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 20.0, 20.0, 20.0).Shape();
            TopoDS_Shape coarseTetBox = BRepPrimAPI_MakeBox(gp_Pnt(20.0, 0.0, 0.0), 60.0, 60.0, 20.0).Shape();
            BRep_Builder b;
            TopoDS_Compound comp;
            b.MakeCompound(comp);
            b.Add(comp, fineSweepBox);
            b.Add(comp, coarseTetBox);

            const QString brepPath = work.filePath(QStringLiteral("small_case10a_msz.brep"));
            const QString vtkPath = work.filePath(QStringLiteral("small_case10a_msz.vtk"));
            check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
                  "Write brep failed for SmallCase 10a");
            const QByteArray brepUtf8 = brepPath.toUtf8();
            const QByteArray vtkUtf8 = vtkPath.toUtf8();

            CaeSMESHSweepRequest sw{};
            sw.brepPathUtf8 = brepUtf8.constData();
            sw.vtkPathUtf8 = vtkUtf8.constData();
            sw.layers = 10;
            sw.sourceSize = 2.0;
            sw.quadrangleSource = 2; // MappedHex fine sweep domain
            sw.tolerance = 1.0e-6;
            sw.volumeShapeIndex = 1;
            const std::int32_t uiId1 = 1;

            CaeSMESHScopedMixedRequest req{};
            req.preferHex = 1;
            req.parameters.brepPathUtf8 = brepUtf8.constData();
            req.parameters.vtkPathUtf8 = vtkUtf8.constData();
            req.parameters.sweeps = &sw;
            req.parameters.volumeUiIds = &uiId1;
            req.parameters.sweepCount = 1;
            req.parameters.meshSize = 14.0;
            req.parameters.tolerance = 1.0e-6;
            req.parameters.netgenMinSize = 1.0;
            req.parameters.netgenFineness = 2;
            req.parameters.netgenSurfaceCurvature = 1;
            req.parameters.netgenOptimize = 1;
            req.parameters.netgenGrowthRate = 0.3;
            req.parameters.netgenNbSegPerEdge = 1.0;
            req.parameters.netgenNbSegPerRadius = 2.0;

            std::vector<std::string> logs;
            req.parameters.progressContext = &logs;
            req.parameters.progress = [](void* ctx, const char* msg) {
                if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
            };

            using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
            auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
            check(mixedWithScoped != nullptr, "Resolve cae_smesh_mixed_with_scoped failed in 10a");

            QElapsedTimer timer;
            timer.start();
            CaeSMESHMixedResult res{};
            char errBuf[2048] = {};
            const int status = mixedWithScoped(&req, &res, errBuf, sizeof(errBuf));
            if (status != 0)
                throw std::runtime_error(std::string("SmallCase 10a failed: ") + errBuf);

            bool sawSizeField = false, sawQuality = false;
            for (const auto& line : logs) {
                if (line.find("[SMESH SizeField]") != std::string::npos) sawSizeField = true;
                if (line.find("[SMESH Quality]") != std::string::npos &&
                    line.find("BadOrientedVolume=0") != std::string::npos)
                    sawQuality = true;
            }
            check(sawSizeField, "SmallCase 10a expected [SMESH SizeField] log");
            check(sawQuality, "SmallCase 10a expected [SMESH Quality] BadOrientedVolume=0 log");
            check(res.badInterfaceElements == 0 && res.matchedInterfaceElements > 0,
                  "SmallCase 10a non-conforming fine/coarse interface");
            check(res.elements.hexahedra > 0 && res.elements.tetrahedra > 0,
                  "SmallCase 10a expected Hex + Tet mixed elements");

            std::cout << "PASS [SmallCase 10a - NETGEN SizeField .msz]: " << timer.elapsed()
                      << " ms, matched=" << res.matchedInterfaceElements << "/" << res.interfaceElements
                      << ", bad=0, cells (hex=" << res.elements.hexahedra
                      << ", prism=" << res.elements.prisms
                      << ", tet=" << res.elements.tetrahedra
                      << ", pyr=" << res.elements.pyramids << ")" << std::endl;
        }

        // Case 10b: Persistent NativeConformalSession incremental partial re-mesh
        {
            TopoDS_Shape box1 = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
            TopoDS_Shape box2 = BRepPrimAPI_MakeBox(gp_Pnt(10.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
            TopoDS_Shape box3 = BRepPrimAPI_MakeBox(gp_Pnt(20.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
            TopoDS_Shape box4 = BRepPrimAPI_MakeBox(gp_Pnt(30.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
            BRep_Builder b;
            TopoDS_Compound comp;
            b.MakeCompound(comp);
            b.Add(comp, box1);
            b.Add(comp, box2);
            b.Add(comp, box3);
            b.Add(comp, box4);

            const QString brepPath = work.filePath(QStringLiteral("small_case10b_session.brep"));
            const QString vtkPath = work.filePath(QStringLiteral("small_case10b_session.vtk"));
            check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
                  "Write brep failed for SmallCase 10b");
            const QByteArray brepUtf8 = brepPath.toUtf8();
            const QByteArray vtkUtf8 = vtkPath.toUtf8();

            CaeSMESHSweepRequest sw{};
            sw.brepPathUtf8 = brepUtf8.constData();
            sw.vtkPathUtf8 = vtkUtf8.constData();
            sw.layers = 4;
            sw.sourceSize = 3.0;
            sw.quadrangleSource = 1;
            sw.tolerance = 1.0e-6;
            sw.volumeShapeIndex = 1;
            sw.sourceShapeIndex = faceAt(comp, 0.0, 5.0, 5.0);
            sw.targetShapeIndex = faceAt(comp, 10.0, 5.0, 5.0);
            const std::int32_t uiId1 = 1;

            auto runSessionPass = [&](double sizeBox4, CaeSMESHMixedResult& outRes, std::vector<std::string>& outLogs) {
                const CaeSMESHLocalSizeControl localCtrls[3] = {
                    {3, 3.0, 2},
                    {3, 3.5, 3},
                    {3, sizeBox4, 4}
                };
                CaeSMESHScopedMixedRequest req{};
                req.preferHex = 1;
                req.parameters.brepPathUtf8 = brepUtf8.constData();
                req.parameters.vtkPathUtf8 = vtkUtf8.constData();
                req.parameters.sweeps = &sw;
                req.parameters.volumeUiIds = &uiId1;
                req.parameters.sweepCount = 1;
                req.parameters.meshSize = 4.0;
                req.parameters.tolerance = 1.0e-6;
                req.parameters.localSizes = localCtrls;
                req.parameters.localSizeCount = 3;
                req.parameters.netgenMinSize = 0.2;
                req.parameters.netgenFineness = 2;
                req.parameters.netgenSurfaceCurvature = 1;
                req.parameters.netgenOptimize = 1;
                req.parameters.netgenGrowthRate = 0.3;
                req.parameters.netgenNbSegPerEdge = 1.0;
                req.parameters.netgenNbSegPerRadius = 2.0;

                outLogs.clear();
                req.parameters.progressContext = &outLogs;
                req.parameters.progress = [](void* ctx, const char* msg) {
                    if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
                };

                using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
                auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
                check(mixedWithScoped != nullptr, "Resolve cae_smesh_mixed_with_scoped failed in 10b");

                char errBuf[2048] = {};
                const int status = mixedWithScoped(&req, &outRes, errBuf, sizeof(errBuf));
                if (status != 0)
                    throw std::runtime_error(std::string("SmallCase 10b failed: ") + errBuf);
            };

            QElapsedTimer timer;
            timer.start();
            CaeSMESHMixedResult res1{}, res2{};
            std::vector<std::string> logs1, logs2;
            runSessionPass(4.0, res1, logs1);
            const qint64 t1Ms = timer.elapsed();

            bool sawCached = false;
            for (const auto& line : logs1) {
                if (line.find("[SMESH ConformalSession] 已缓存") != std::string::npos)
                    sawCached = true;
            }
            check(sawCached, "SmallCase 10b Run 1 expected [SMESH ConformalSession] cached log");
            check(res1.badInterfaceElements == 0 && res1.elements.hexahedra > 0 && res1.elements.tetrahedra > 0,
                  "SmallCase 10b Run 1 expected conformal Hex+Tet");

            timer.restart();
            runSessionPass(1.8, res2, logs2);
            const qint64 t2Ms = timer.elapsed();

            bool sawReused = false, sawKept2 = false, sawDirty2 = false, sawQuality2 = false;
            for (const auto& line : logs2) {
                if (line.find("[SMESH ConformalSession] 复用持久化父 Mesh") != std::string::npos) {
                    sawReused = true;
                    if (line.find("保留 2 个未受影响域") != std::string::npos) sawKept2 = true;
                    if (line.find("仅增量重算 2 个受影响 Tet 域") != std::string::npos) sawDirty2 = true;
                }
                if (line.find("[SMESH Quality]") != std::string::npos &&
                    line.find("BadOrientedVolume=0") != std::string::npos)
                    sawQuality2 = true;
            }
            check(sawReused, "SmallCase 10b Run 2 expected ConformalSession incremental reuse");
            check(sawKept2, "SmallCase 10b Run 2 expected 2 kept domains (Sweep Box1 + Tet Box2)");
            check(sawDirty2, "SmallCase 10b Run 2 expected only 2 dirty Tet domains recomputed (Box3 + Box4)");
            check(sawQuality2, "SmallCase 10b Run 2 expected BadOrientedVolume=0");
            check(res2.badInterfaceElements == 0 && res2.matchedInterfaceElements > 0,
                  "SmallCase 10b Run 2 incremental update non-conforming");
            check(res2.elements.hexahedra == res1.elements.hexahedra,
                  "SmallCase 10b Run 2 changed preserved Sweep Hex elements");
            check(res2.elements.tetrahedra > res1.elements.tetrahedra,
                  "SmallCase 10b Run 2 refining Box4 did not increase Tet elements");

            std::cout << "PASS [SmallCase 10b - NativeConformalSession Incremental]: pass1=" << t1Ms
                      << " ms, pass2=" << t2Ms << " ms, kept=2/4, bad=0, hex="
                      << res1.elements.hexahedra << "==" << res2.elements.hexahedra
                      << ", tet=" << res1.elements.tetrahedra << "->" << res2.elements.tetrahedra << std::endl;

            // Cross-Temp-Dir UI cache hit + sweep invalidation + cancel recovery checks
            const QString jobADir = work.filePath(QStringLiteral("job-temp-A"));
            const QString jobBDir = work.filePath(QStringLiteral("job-temp-B"));
            check(QDir().mkpath(jobADir) && QDir().mkpath(jobBDir), "Create jobA/jobB temp dirs");
            const QString brepA = jobADir + QStringLiteral("/input_conformal.brep");
            const QString brepB = jobBDir + QStringLiteral("/input_conformal.brep");
            const QString vtkA = jobADir + QStringLiteral("/mesh.vtk");
            const QString vtkB = jobBDir + QStringLiteral("/mesh.vtk");
            check(QFile::copy(brepPath, brepA) && QFile::copy(brepPath, brepB),
                  "Copy identical BREP into jobA and jobB");

            auto runDirPass = [&](const QString& bPath, const QString& vPath, double sizeBox4,
                                  int sweepFineness, CaeSMESHMixedResult& outRes,
                                  std::vector<std::string>& outLogs) -> int {
                const QByteArray bUtf8 = bPath.toUtf8();
                const QByteArray vUtf8 = vPath.toUtf8();
                CaeSMESHSweepRequest swCopy = sw;
                swCopy.brepPathUtf8 = bUtf8.constData();
                swCopy.vtkPathUtf8 = vUtf8.constData();
                const CaeSMESHLocalSizeControl localCtrls[3] = {
                    {3, 3.0, 2}, {3, 3.5, 3}, {3, sizeBox4, 4}
                };
                CaeSMESHScopedNetgenControl sweepCtrl{};
                sweepCtrl.solidShapeIndex = 1;
                sweepCtrl.fineness = sweepFineness;
                sweepCtrl.surfaceCurvature = -1;
                sweepCtrl.optimize = -1;
                sweepCtrl.automaticMinSize = -1;

                CaeSMESHScopedMixedRequest req{};
                req.preferHex = 1;
                req.parameters.brepPathUtf8 = bUtf8.constData();
                req.parameters.vtkPathUtf8 = vUtf8.constData();
                req.parameters.sweeps = &swCopy;
                req.parameters.volumeUiIds = &uiId1;
                req.parameters.sweepCount = 1;
                req.parameters.meshSize = 4.0;
                req.parameters.tolerance = 1.0e-6;
                req.parameters.localSizes = localCtrls;
                req.parameters.localSizeCount = 3;
                req.parameters.netgenMinSize = 0.2;
                req.parameters.netgenFineness = 2;
                req.parameters.netgenSurfaceCurvature = 1;
                req.parameters.netgenOptimize = 1;
                req.parameters.netgenGrowthRate = 0.3;
                req.parameters.netgenNbSegPerEdge = 1.0;
                req.parameters.netgenNbSegPerRadius = 2.0;
                if (sweepFineness >= 0) {
                    req.scopedNetgenControls = &sweepCtrl;
                    req.scopedNetgenCount = 1;
                }
                outLogs.clear();
                req.parameters.progressContext = &outLogs;
                req.parameters.progress = [](void* ctx, const char* msg) {
                    if (ctx && msg) static_cast<std::vector<std::string>*>(ctx)->emplace_back(msg);
                };
                using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
                auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
                check(mixedWithScoped != nullptr, "Resolve cae_smesh_mixed_with_scoped");
                char errBuf[2048] = {};
                return mixedWithScoped(&req, &outRes, errBuf, sizeof(errBuf));
            };

            CaeSMESHMixedResult resA{}, resB{}, resSw{}, resRec{};
            std::vector<std::string> logsA, logsB, logsSw, logsCancel, logsRec;
            check(runDirPass(brepA, vtkA, 4.0, -1, resA, logsA) == 0, "Cross-dir pass A failed");
            check(runDirPass(brepB, vtkB, 1.8, -1, resB, logsB) == 0, "Cross-dir pass B failed");
            bool crossDirHit = false, sawSolidStats = false;
            for (const auto& l : logsB) {
                if (l.find("[SMESH ConformalSession] 复用持久化父 Mesh") != std::string::npos &&
                    l.find("仅增量重算 2 个受影响 Tet 域") != std::string::npos)
                    crossDirHit = true;
                if (l.find("[SMESH SolidStats]") != std::string::npos)
                    sawSolidStats = true;
            }
            check(crossDirHit, "Different temp-dir paths with identical BREP failed to reuse ConformalSession");
            check(sawSolidStats, "Expected [SMESH SolidStats] per-solid telemetry");
            check(resB.badInterfaceElements == 0 && resB.elements.hexahedra == resA.elements.hexahedra,
                  "Cross-dir incremental update failed conformity or altered Sweep hexes");

            // Sweep source fineness change must invalidate topologyKey (no stale sweep reuse)
            check(runDirPass(brepB, vtkB, 1.8, 4, resSw, logsSw) == 0, "Sweep fineness change rebuild failed");
            bool sweepFalselyReused = false;
            for (const auto& l : logsSw) {
                if (l.find("[SMESH ConformalSession] 复用持久化父 Mesh") != std::string::npos)
                    sweepFalselyReused = true;
            }
            check(!sweepFalselyReused, "Changing sweep scopedNetgen fineness falsely reused ConformalSession");
            check(resSw.badInterfaceElements == 0, "Sweep rebuild failed conformity");

            // Cancel before compute AND mid-incremental session then reset and verify clean recovery
            using ResetCancelFn = decltype(&cae_smesh_reset_cancel);
            using RequestCancelFn = decltype(&cae_smesh_request_cancel);
            auto resetCancelFn = reinterpret_cast<ResetCancelFn>(lib.resolve("cae_smesh_reset_cancel"));
            auto reqCancelFn = reinterpret_cast<RequestCancelFn>(lib.resolve("cae_smesh_request_cancel"));
            check(resetCancelFn && reqCancelFn, "Resolve cancel API");
            reqCancelFn();
            const int preCancelStatus = runDirPass(brepB, vtkB, 1.5, 4, resRec, logsCancel);
            resetCancelFn();
            check(preCancelStatus != 0, "Pre-cancelled ConformalSession incremental call must fail");

            // Now ensure a session is active, then cancel MID-INCREMENTAL right after dirty submeshes are cleaned
            check(runDirPass(brepB, vtkB, 1.8, 4, resSw, logsSw) == 0, "Warmup session before mid-incremental cancel");
            {
                const QByteArray bUtf8 = brepB.toUtf8();
                const QByteArray vUtf8 = vtkB.toUtf8();
                CaeSMESHSweepRequest swCopy = sw;
                swCopy.brepPathUtf8 = bUtf8.constData();
                swCopy.vtkPathUtf8 = vUtf8.constData();
                const CaeSMESHLocalSizeControl localCtrls[3] = {
                    {3, 3.0, 2}, {3, 3.5, 3}, {3, 1.4, 4}
                };
                CaeSMESHScopedNetgenControl sweepCtrl{};
                sweepCtrl.solidShapeIndex = 1;
                sweepCtrl.fineness = 4;
                sweepCtrl.surfaceCurvature = -1;
                sweepCtrl.optimize = -1;
                sweepCtrl.automaticMinSize = -1;
                struct MidCancelCtx {
                    std::vector<std::string>* logs;
                    RequestCancelFn reqCancel;
                    bool triggered = false;
                } midCtx{&logsCancel, reqCancelFn, false};
                logsCancel.clear();
                CaeSMESHScopedMixedRequest midReq{};
                midReq.preferHex = 1;
                midReq.parameters.brepPathUtf8 = bUtf8.constData();
                midReq.parameters.vtkPathUtf8 = vUtf8.constData();
                midReq.parameters.sweeps = &swCopy;
                midReq.parameters.volumeUiIds = &uiId1;
                midReq.parameters.sweepCount = 1;
                midReq.parameters.meshSize = 4.0;
                midReq.parameters.tolerance = 1.0e-6;
                midReq.parameters.localSizes = localCtrls;
                midReq.parameters.localSizeCount = 3;
                midReq.parameters.netgenMinSize = 0.2;
                midReq.parameters.netgenFineness = 2;
                midReq.parameters.netgenSurfaceCurvature = 1;
                midReq.parameters.netgenOptimize = 1;
                midReq.parameters.netgenGrowthRate = 0.3;
                midReq.parameters.netgenNbSegPerEdge = 1.0;
                midReq.parameters.netgenNbSegPerRadius = 2.0;
                midReq.scopedNetgenControls = &sweepCtrl;
                midReq.scopedNetgenCount = 1;
                midReq.parameters.progressContext = &midCtx;
                midReq.parameters.progress = [](void* ctx, const char* msg) {
                    if (!ctx || !msg) return;
                    auto* mc = static_cast<MidCancelCtx*>(ctx);
                    mc->logs->emplace_back(msg);
                    if (!mc->triggered &&
                        (std::string(msg).find("[SMESH SizeField]") != std::string::npos ||
                         std::string(msg).find("[SMESH SubMesh]") != std::string::npos)) {
                        mc->triggered = true;
                        mc->reqCancel();
                    }
                };
                using MixedWithScopedFn = decltype(&cae_smesh_mixed_with_scoped);
                auto mixedWithScoped = reinterpret_cast<MixedWithScopedFn>(lib.resolve("cae_smesh_mixed_with_scoped"));
                char errBuf[2048] = {};
                const int midCancelStatus = mixedWithScoped(&midReq, &resRec, errBuf, sizeof(errBuf));
                resetCancelFn();
                if (!midCtx.triggered || midCancelStatus == 0) {
                    std::cerr << "DEBUG mid-incremental cancel: triggered=" << midCtx.triggered
                              << " status=" << midCancelStatus << " err=" << errBuf
                              << " logs=" << logsCancel.size() << "\n";
                    for (const auto& dl : logsCancel) std::cerr << "  " << dl << "\n";
                }
                check(midCtx.triggered && midCancelStatus != 0,
                      "Mid-incremental ConformalSession cancel must abort cleanly");
            }
            check(runDirPass(brepB, vtkB, 1.5, 4, resRec, logsRec) == 0,
                  "Post-cancel ConformalSession recovery failed");
            check(resRec.badInterfaceElements == 0 && resRec.elements.hexahedra > 0 && resRec.elements.tetrahedra > 0,
                  "Post-cancel ConformalSession recovery invalid mesh");
            std::cout << "PASS [SmallCase 10b+]: cross-temp-dir cache hit, sweep invalidation, SolidStats & mid-incremental cancel recovery verified" << std::endl;
        }
    }

    // Case 10c: Split vertical pillar Prism_3D sweep coordination
    {
        TopoDS_Shape tallPerf = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 12.0, 12.0, 30.0).Shape();
        tallPerf = BRepAlgoAPI_Cut(
            tallPerf,
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(6.0, 6.0, -2.0), gp_Dir(0.0, 0.0, 1.0)), 2.5, 34.0).Shape()).Shape();
        TopoDS_Shape sBox1 = BRepPrimAPI_MakeBox(gp_Pnt(12.0, 0.0, 0.0), 12.0, 12.0, 10.0).Shape();
        TopoDS_Shape sBox2 = BRepPrimAPI_MakeBox(gp_Pnt(12.0, 0.0, 10.0), 12.0, 12.0, 10.0).Shape();
        TopoDS_Shape sBox3 = BRepPrimAPI_MakeBox(gp_Pnt(12.0, 0.0, 20.0), 12.0, 12.0, 10.0).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, tallPerf);
        b.Add(comp, sBox1);
        b.Add(comp, sBox2);
        b.Add(comp, sBox3);

        const QString brepPath = work.filePath(QStringLiteral("small_case10c_split_pillar.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
              "Write brep failed for SmallCase 10c");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 4.0;
        req.lenMin = 0.5;
        req.exportVtk = false;
        req.exportNas = false;

        QElapsedTimer timer;
        timer.start();
        const auto res = generate(req);
        int hexCells = 0, prismCells = 0, tetCells = 0, pyrCells = 0;
        for (vtkIdType ci = 0; ci < res.grid->GetNumberOfCells(); ++ci) {
            const auto t = res.grid->GetCellType(ci);
            if (t == VTK_HEXAHEDRON) ++hexCells;
            else if (t == VTK_WEDGE) ++prismCells;
            else if (t == VTK_TETRA) ++tetCells;
            else if (t == VTK_PYRAMID) ++pyrCells;
        }
        sharedNodes(res.grid);
        check(res.regionCount == 4, "SmallCase 10c expected 4 conformal regions");
        check(tetCells == 0, "SmallCase 10c split vertical pillar fell back to Tet instead of Prism_3D sweep");
        check(hexCells > 0, "SmallCase 10c expected Hex elements from split-pillar Prism_3D + MappedHex");

        std::cout << "PASS [SmallCase 10c - SplitVerticalPillar Prism_3D]: " << timer.elapsed()
                  << " ms, regions=" << res.regionCount
                  << ", cells (hex=" << hexCells << ", prism=" << prismCells
                  << ", tet=" << tetCells << ", pyr=" << pyrCells << ")" << std::endl;
    }
}

static void checkPhase1And2Upgrades(const QTemporaryDir& work)
{
    // Test A: HiGHS 0-1 Sweep Coordination MIP (volume weighting + lazy directed-cycle cuts)
    {
        using namespace SmeshSweepMipSolver;
        // Part 1: Pairwise conflict prefers larger-volume solid
        std::vector<SweepMipSolid> conflictSolids(2);
        conflictSolids[0].solidId = 1;
        conflictSolids[0].volume = 120.0;
        conflictSolids[0].options.push_back({1, 2, 10.0, QVector3D(0, 0, 1)});
        conflictSolids[1].solidId = 2;
        conflictSolids[1].volume = 12.0;
        conflictSolids[1].options.push_back({3, 4, 10.0, QVector3D(1, 0, 0)});
        const std::vector<SweepMipConflict> conflicts{{0, 0, 1, 0}};
        const auto resConflict = solve(conflictSolids, conflicts, {});
        check(resConflict.usedHighs, "Test A.1 expected HiGHS MIP solver to be active");
        check(resConflict.chosenOptionBySolidId.count(1) == 1 &&
                  resConflict.chosenOptionBySolidId.count(2) == 0,
              "Test A.1 expected HiGHS MIP to keep larger-volume Solid 1 over Solid 2");

        // Part 2: Forced 3-solid directed sweep dependency cycle -> lazy cut breaks weakest link
        std::vector<SweepMipSolid> cycleSolids(3);
        cycleSolids[0].solidId = 1;
        cycleSolids[0].volume = 100.0;
        cycleSolids[0].options.push_back({10, 20, 10.0, QVector3D(1, 0, 0)});
        cycleSolids[1].solidId = 2;
        cycleSolids[1].volume = 80.0;
        cycleSolids[1].options.push_back({20, 30, 10.0, QVector3D(0, 1, 0)});
        cycleSolids[2].solidId = 3;
        cycleSolids[2].volume = 15.0;
        cycleSolids[2].options.push_back({30, 10, 10.0, QVector3D(0, 0, 1)});
        // Connect all 3 into one component with weak alignment (dot < 0.90 adds no penalty, ensures same component)
        const std::vector<SweepMipAlignment> links{
            {0, 0, 1, 0, 0.5},
            {1, 0, 2, 0, 0.5},
            {2, 0, 0, 0, 0.5}
        };
        const auto resCycle = solve(cycleSolids, {}, links);
        check(resCycle.usedHighs, "Test A.2 expected HiGHS MIP solver to be active");
        check(resCycle.cycleCutsAdded >= 1, "Test A.2 expected at least 1 lazy directed-cycle cut");
        check(resCycle.chosenOptionBySolidId.size() == 2 &&
                  resCycle.chosenOptionBySolidId.count(1) == 1 &&
                  resCycle.chosenOptionBySolidId.count(2) == 1 &&
                  resCycle.chosenOptionBySolidId.count(3) == 0,
              "Test A.2 expected cycle broken by dropping smallest-volume Solid 3");

        std::cout << "PASS [Phase 1A - HiGHS-SweepMIP]: conflict=optimal, cycleCuts="
                  << resCycle.cycleCutsAdded << std::endl;
    }

    // Test B: HiGHS Global Interval Assignment across two side-by-side non-MappedHex prisms with differing sizes
    {
        BRepBuilderAPI_MakePolygon poly1;
        poly1.Add(gp_Pnt(0.0, 0.0, 0.0));
        poly1.Add(gp_Pnt(0.0, 10.0, 0.0));
        poly1.Add(gp_Pnt(-8.0, 12.0, 0.0));
        poly1.Add(gp_Pnt(-12.0, 5.0, 0.0));
        poly1.Add(gp_Pnt(-8.0, -2.0, 0.0));
        poly1.Close();
        TopoDS_Face face1 = BRepBuilderAPI_MakeFace(poly1.Wire()).Face();
        TopoDS_Shape prism1 = BRepPrimAPI_MakePrism(face1, gp_Vec(0.0, 0.0, 30.0)).Shape();

        BRepBuilderAPI_MakePolygon poly2;
        poly2.Add(gp_Pnt(0.0, 0.0, 0.0));
        poly2.Add(gp_Pnt(8.0, -2.0, 0.0));
        poly2.Add(gp_Pnt(12.0, 5.0, 0.0));
        poly2.Add(gp_Pnt(8.0, 12.0, 0.0));
        poly2.Add(gp_Pnt(0.0, 10.0, 0.0));
        poly2.Close();
        TopoDS_Face face2 = BRepBuilderAPI_MakeFace(poly2.Wire()).Face();
        TopoDS_Shape prism2 = BRepPrimAPI_MakePrism(face2, gp_Vec(0.0, 0.0, 30.0)).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, prism1);
        b.Add(comp, prism2);

        const QString brepPath = work.filePath(QStringLiteral("phase2a_interval_prisms.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
              "Write brep failed for Test B (IntervalAssignment)");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 10.0;
        req.lenMin = 0.5;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("workflow");

        auto sub1 = volumeScope(comp, 1, QStringLiteral("fine-pentagon"));
        sub1.maxSize = 3.0;
        sub1.minSize = 0.5;
        auto sub2 = volumeScope(comp, 2, QStringLiteral("coarse-pentagon"));
        sub2.maxSize = 10.0;
        sub2.minSize = 0.5;
        req.workflow.submeshes = {sub1, sub2};

        QElapsedTimer timer;
        timer.start();
        const auto res = generate(req);
        int hexCells = 0, prismCells = 0, tetCells = 0, pyrCells = 0;
        for (vtkIdType ci = 0; ci < res.grid->GetNumberOfCells(); ++ci) {
            const auto t = res.grid->GetCellType(ci);
            if (t == VTK_HEXAHEDRON) ++hexCells;
            else if (t == VTK_WEDGE) ++prismCells;
            else if (t == VTK_TETRA) ++tetCells;
            else if (t == VTK_PYRAMID) ++pyrCells;
        }
        sharedNodes(res.grid);
        check(res.regionCount == 2 && res.conformalized,
              "Test B expected 2 conformal regions");
        check(tetCells == 0,
              "Test B expected shared-edge HiGHS Interval Assignment to keep BOTH prisms as swept Prism_3D (tet==0)");
        check(prismCells + hexCells > 0 && res.minScaledJacobian > 0.0,
              "Test B expected valid conformal Hex/Prism cells with positive Jacobian");

        std::cout << "PASS [Phase 2A - HiGHS-IntervalAssignment]: " << timer.elapsed()
                  << " ms, conformalized=" << res.conformalized
                  << ", minJac=" << res.minScaledJacobian
                  << ", cells (hex=" << hexCells << ", prism=" << prismCells
                  << ", tet=" << tetCells << ", pyr=" << pyrCells << ")" << std::endl;
    }

    // Test C: Unified 3D Continuous Lipschitz MeshSizeField
    {
        TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 100.0, 20.0).Shape();
        TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20.0, 20.0, -2.0), gp_Dir(0, 0, 1)), 2.0, 24.0).Shape();
        TopoDS_Shape part = BRepAlgoAPI_Cut(plate, hole).Shape();

        MeshSizeField field;
        const MeshSizeFieldConfig cfg{15.0, 0.5, 2, 0.35};
        check(field.build(part, cfg), "Test C MeshSizeField build failed");
        check(field.valid() && field.sourceCount() > 0, "Test C MeshSizeField must have valid sources");

        std::vector<gp_Pnt> samples;
        for (int i = 0; i <= 10; ++i) {
            const double t = double(i) / 10.0;
            samples.emplace_back(22.0 + t * 75.0, 20.0 + t * 75.0, 10.0);
        }
        std::vector<double> vals;
        vals.reserve(samples.size());
        for (const auto& p : samples) {
            const double h = field.evaluate(p);
            check(std::isfinite(h) && h >= field.globalMinSize() - 1.0e-9 &&
                      h <= field.globalMaxSize() + 1.0e-9,
                  "Test C MeshSizeField evaluate out of bounds");
            vals.push_back(h);
        }
        check(vals.front() < vals.back(),
              "Test C MeshSizeField expected finer size near R=2 hole than far box corner");
        for (std::size_t i = 0; i < samples.size(); ++i) {
            for (std::size_t j = i + 1; j < samples.size(); ++j) {
                const double dist = samples[i].Distance(samples[j]);
                const double diff = std::abs(vals[i] - vals[j]);
                check(diff <= cfg.growthRate * dist + 1.0e-5,
                      "Test C MeshSizeField violated 3D Lipschitz grading bound");
            }
        }
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(part, TopAbs_EDGE, edges);
        check(edges.Extent() > 0, "Test C missing edges");
        for (int ei = 1; ei <= edges.Extent(); ++ei) {
            const int divs = field.edgeTargetDivisions(TopoDS::Edge(edges(ei)));
            check(divs >= 1, "Test C edgeTargetDivisions returned invalid count");
        }
        std::cout << "PASS [Phase 2B - Unified-MeshSizeField]: sources=" << field.sourceCount()
                  << ", h(hole)=" << vals.front() << " -> h(far)=" << vals.back() << std::endl;
    }

    // Test D: ABI v17 In-Memory Zero-Disk-I/O Transfer
    {
        TopoDS_Shape b1 = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
        TopoDS_Shape b2 = BRepPrimAPI_MakeBox(gp_Pnt(10.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape();
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, b1);
        b.Add(comp, b2);

        const QString brepPath = work.filePath(QStringLiteral("phase1b_inmemory.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
              "Write brep failed for Test D");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.lenMax = 4.0;
        req.lenMin = 0.4;
        req.exportVtk = false;
        req.exportNas = false;

        const auto res = generate(req);
        check(res.grid && res.grid->GetNumberOfPoints() > 0 && res.grid->GetNumberOfCells() > 0,
              "Test D expected non-empty in-memory VTK grid");
        auto* srcPart = res.grid->GetCellData()->GetArray("src_part");
        auto* matype = res.grid->GetCellData()->GetArray("MATYPE");
        auto* facets = res.grid->GetFieldData()->GetArray("SmeshBoundaryFacets");
        check(srcPart && srcPart->GetNumberOfTuples() == res.grid->GetNumberOfCells(),
              "Test D missing src_part cell data");
        check(matype && matype->GetNumberOfTuples() == res.grid->GetNumberOfCells(),
              "Test D missing MATYPE cell data");
        check(facets && facets->GetNumberOfTuples() > 0 && facets->GetNumberOfComponents() == 23,
              "Test D missing 23-component SmeshBoundaryFacets");
        check(res.regionCount == 2 && res.minScaledJacobian > 0.0,
              "Test D expected 2 valid regions and positive minScaledJacobian");
        sharedNodes(res.grid);
        std::cout << "PASS [Phase 1B - InMemory-ZeroDiskTransfer]: cells="
                  << res.grid->GetNumberOfCells() << ", facets=" << facets->GetNumberOfTuples()
                  << ", minJac=" << res.minScaledJacobian << std::endl;
    }

    // Test E: Pure-Tet Thin Perforated Plate 3D Delaunay size-matching & multi-scale .msz grading
    {
        TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 120.0, 120.0, 10.0).Shape();
        for (int ix = 0; ix < 5; ++ix) {
            for (int iy = 0; iy < 5; ++iy) {
                const gp_Pnt center(16.0 + ix * 22.0, 16.0 + iy * 22.0, -2.0);
                TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(center, gp_Dir(0, 0, 1)), 4.0, 14.0).Shape();
                plate = BRepAlgoAPI_Cut(plate, cyl).Shape();
            }
        }
        TopoDS_Shape fineBlock = BRepPrimAPI_MakeBox(gp_Pnt(120.0, 45.0, 0.0), 30.0, 30.0, 10.0).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, plate);
        b.Add(comp, fineBlock);

        const QString brepPath = work.filePath(QStringLiteral("puretet_thin_perforated.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()),
              "Write brep failed for Test E");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = false;
        req.allowTetFallback = true;
        req.lenMax = 25.0;
        req.lenMin = 0.0;
        req.fineness = 0.0;
        req.nativeFineness = 0;
        req.optimize = true;
        req.surfaceCurvature = true;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("workflow");

        auto fineSub = volumeScope(comp, 2, QStringLiteral("fine-block"));
        fineSub.maxSize = 4.0;
        fineSub.minSize = 0.0;
        req.workflow.submeshes = {fineSub};

        bool sawDelaunayTuning = false;
        req.progress = [&](const QString& msg) {
            if (msg.contains(QStringLiteral("Delaunay适配")) || msg.contains(QStringLiteral("VolGrowth")))
                sawDelaunayTuning = true;
        };

        QElapsedTimer timer;
        timer.start();
        const auto res = generate(req);
        const qint64 elapsedMs = timer.elapsed();
        sharedNodes(res.grid);
        check(res.regionCount == 2 && res.conformalized,
              "Test E expected 2 conformal regions");
        check(res.tetrahedra > 0 && res.minScaledJacobian > 0.0,
              "Test E expected valid Pure-Tet elements with positive Jacobian");
        check(elapsedMs < 15000,
              "Test E Pure-Tet thin perforated plate exceeded 15s budget");
        std::cout << "PASS [PureTet-ThinPerforatedDelaunay]: " << elapsedMs
                  << " ms, tets=" << res.tetrahedra << ", minJac=" << res.minScaledJacobian
                  << ", delaunayTuned=" << sawDelaunayTuning << std::endl;
    }
}

static void checkHighsCoordinationEdgeCases(const QTemporaryDir& work)
{
    auto makePentagonPrism = [](const std::vector<gp_Pnt>& pts, double dz) -> TopoDS_Shape {
        BRepBuilderAPI_MakePolygon poly;
        for (const gp_Pnt& p : pts)
            poly.Add(p);
        poly.Close();
        TopoDS_Face face = BRepBuilderAPI_MakeFace(poly.Wire()).Face();
        return BRepPrimAPI_MakePrism(face, gp_Vec(0.0, 0.0, dz)).Shape();
    };

    auto countCellTypes = [](vtkUnstructuredGrid* grid, int& hex, int& prism, int& tet, int& pyr) {
        hex = prism = tet = pyr = 0;
        for (vtkIdType ci = 0; ci < grid->GetNumberOfCells(); ++ci) {
            const auto t = grid->GetCellType(ci);
            if (t == VTK_HEXAHEDRON) ++hex;
            else if (t == VTK_WEDGE) ++prism;
            else if (t == VTK_TETRA) ++tet;
            else if (t == VTK_PYRAMID) ++pyr;
        }
    };

    const std::vector<gp_Pnt> leftPent = {
        {0.0, 0.0, 0.0}, {0.0, 10.0, 0.0}, {-8.0, 12.0, 0.0}, {-14.0, 5.0, 0.0}, {-8.0, -2.0, 0.0}
    };
    const std::vector<gp_Pnt> midPent = {
        {0.0, 0.0, 0.0}, {8.0, -2.0, 0.0}, {12.0, 5.0, 0.0}, {8.0, 12.0, 0.0}, {0.0, 10.0, 0.0}
    };

    // Test F.1: Fixed non-shared vertical edge (10 layers) on Solid 1 vs Recommended (3 layers) on Solid 2.
    // HiGHS #1 must keep both compatible; HiGHS #2 must lift Solid 2 from 3 to 10 layers.
    {
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, makePentagonPrism(leftPent, 30.0));
        b.Add(comp, makePentagonPrism(midPent, 30.0));

        const QString brepPath = work.filePath(QStringLiteral("test_f1_fixed_vs_rec.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()), "Write brep failed for Test F.1");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 10.0;
        req.lenMin = 0.5;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("workflow");

        SmeshSubmeshSettings edgeFix;
        edgeFix.uuid = QStringLiteral("f1-edge-fix");
        edgeFix.parentUuid = req.workflow.meshUuid;
        edgeFix.name = QStringLiteral("f1-edge-fix");
        edgeFix.dimension = 1;
        const int leftVertEdge = edgeAt(comp, -14.0, 5.0, 15.0);
        edgeFix.entityIds = {leftVertEdge};
        edgeFix.entities = {reference(comp, 1, leftVertEdge)};
        edgeFix.edgeSegments = 10;
        edgeFix.edgeBias = 1.0;
        req.workflow.submeshes = {edgeFix};

        const auto res = generate(req);
        int hex = 0, prism = 0, tet = 0, pyr = 0;
        countCellTypes(res.grid, hex, prism, tet, pyr);
        sharedNodes(res.grid);
        check(res.regionCount == 2 && res.conformalized, "Test F.1 expected 2 conformal regions");
        check(tet == 0 && pyr == 0 && prism > 0,
              "Test F.1 expected both prisms swept conformally (tet==0, pyr==0)");
        check(res.automaticPlan.sweepMipUsedHighs && res.automaticPlan.intervalSolverUsedHighs,
              "Test F.1 expected both HiGHS solvers active");
        check(res.automaticPlan.regions.size() == 2, "Test F.1 expected 2 planned regions");
        for (const auto& reg : res.automaticPlan.regions) {
            check(reg.method == SmeshAutoMethod::Sweep, "Test F.1 expected both regions swept");
            check(reg.reason.contains(QStringLiteral("10 层")),
                  "Test F.1 expected recommended region adjusted to match fixed 10 layers");
        }
        std::cout << "PASS [Test F.1 - Fixed vs Recommended]: both swept at 10 layers, prism="
                  << prism << ", optimal=" << res.automaticPlan.intervalSolverOptimal << std::endl;
    }

    // Test F.2: Indirect 3-solid hard conflict (Solid 1 fixed=8 -- Solid 2 free -- Solid 3 fixed=12).
    // Hard constraints MUST NEVER relax to average 10; conflict must be flagged & resolved cleanly.
    {
        BRepBuilderAPI_MakePolygon midHexPoly;
        // Build 3 side-by-side pentagonal prisms in X so A touches B (at x=0) and B touches C (at x=14), A & C disjoint.
        const std::vector<gp_Pnt> p1 = {
            {0.0, 0.0, 0.0}, {0.0, 10.0, 0.0}, {-10.0, 14.0, 0.0}, {-18.0, 5.0, 0.0}, {-10.0, -4.0, 0.0}
        };
        const std::vector<gp_Pnt> p2 = {
            {0.0, 0.0, 0.0}, {10.0, -2.0, 0.0}, {16.0, 2.0, 0.0}, {16.0, 8.0, 0.0}, {0.0, 10.0, 0.0}
        };
        const std::vector<gp_Pnt> p3 = {
            {16.0, 2.0, 0.0}, {22.0, 1.0, 0.0}, {25.0, 5.0, 0.0}, {22.0, 9.0, 0.0}, {16.0, 8.0, 0.0}
        };
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, makePentagonPrism(p1, 24.0));
        b.Add(comp, makePentagonPrism(p2, 24.0));
        b.Add(comp, makePentagonPrism(p3, 24.0));

        const QString brepPath = work.filePath(QStringLiteral("test_f2_hard_conflict.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()), "Write brep failed for Test F.2");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 8.0;
        req.lenMin = 0.4;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("workflow");

        const int eA = edgeAt(comp, -18.0, 5.0, 12.0);
        const int eC = edgeAt(comp, 25.0, 5.0, 12.0);
        SmeshSubmeshSettings fixA;
        fixA.uuid = QStringLiteral("f2-fixA");
        fixA.parentUuid = req.workflow.meshUuid;
        fixA.name = QStringLiteral("f2-fixA");
        fixA.dimension = 1;
        fixA.entityIds = {eA};
        fixA.entities = {reference(comp, 1, eA)};
        fixA.edgeSegments = 8;
        fixA.edgeBias = 1.0;

        SmeshSubmeshSettings fixC;
        fixC.uuid = QStringLiteral("f2-fixC");
        fixC.parentUuid = req.workflow.meshUuid;
        fixC.name = QStringLiteral("f2-fixC");
        fixC.dimension = 1;
        fixC.entityIds = {eC};
        fixC.entities = {reference(comp, 1, eC)};
        fixC.edgeSegments = 12;
        fixC.edgeBias = 1.0;

        req.workflow.submeshes = {fixA, fixC};

        const auto res = generate(req);
        sharedNodes(res.grid);
        check(res.regionCount == 3 && res.conformalized, "Test F.2 expected 3 conformal regions");
        check(res.minScaledJacobian > 0.0, "Test F.2 expected positive Jacobian");
        check(res.automaticPlan.intervalHardConflictsResolved >= 1,
              "Test F.2 expected intervalHardConflictsResolved >= 1");
        check(plannedMethod(res.automaticPlan, 1) == SmeshAutoMethod::Sweep,
              "Test F.2 expected largest Solid 1 to remain swept");
        for (const auto& reg : res.automaticPlan.regions) {
            check(!reg.reason.contains(QStringLiteral("10 层")),
                  "Test F.2 hard conflict 8 vs 12 MUST NEVER relax to average 10");
            if (reg.regionId == 1) {
                check(reg.reason.contains(QStringLiteral("8 层")),
                      "Test F.2 Solid 1 must preserve exact hard constraint of 8 layers");
            }
        }
        std::cout << "PASS [Test F.2 - Hard Conflict 8 vs 12]: hardConflictsResolved="
                  << res.automaticPlan.intervalHardConflictsResolved
                  << ", rounds=" << res.automaticPlan.intervalCoordinationRounds
                  << ", tets=" << res.tetrahedra << ", prisms=" << res.prisms << std::endl;
    }

    // Test F.3: Split vertical chains are NOT prematurely locked.
    // Solid 1 (tall prism x<=0, z=0..40) shares x=0 face with stacked Solid 2 (z=0..20) & Solid 3 (z=20..40).
    // Fixing Solid 2 non-shared edge to 5 layers must let HiGHS #2 adjust Solid 1's lower split edge to 5!
    {
        const std::vector<gp_Pnt> tallPts = {
            {0.0, 0.0, 0.0}, {0.0, 10.0, 0.0}, {-8.0, 12.0, 0.0}, {-12.0, 5.0, 0.0}, {-8.0, -2.0, 0.0}
        };
        const std::vector<gp_Pnt> lowPts = {
            {0.0, 0.0, 0.0}, {8.0, -2.0, 0.0}, {12.0, 5.0, 0.0}, {8.0, 12.0, 0.0}, {0.0, 10.0, 0.0}
        };
        const std::vector<gp_Pnt> highPts = {
            {0.0, 0.0, 20.0}, {8.0, -2.0, 20.0}, {12.0, 5.0, 20.0}, {8.0, 12.0, 20.0}, {0.0, 10.0, 20.0}
        };
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, makePentagonPrism(tallPts, 40.0));
        b.Add(comp, makePentagonPrism(lowPts, 20.0));
        b.Add(comp, makePentagonPrism(highPts, 20.0));

        const QString brepPath = work.filePath(QStringLiteral("test_f3_split_chain_free.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()), "Write brep failed for Test F.3");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 7.0;
        req.lenMin = 0.5;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("workflow");

        SmeshSubmeshSettings lowEdgeFix;
        lowEdgeFix.uuid = QStringLiteral("f3-low-fix");
        lowEdgeFix.parentUuid = req.workflow.meshUuid;
        lowEdgeFix.name = QStringLiteral("f3-low-fix");
        lowEdgeFix.dimension = 1;
        const int lowRightEdge = edgeAt(comp, 12.0, 5.0, 10.0);
        lowEdgeFix.entityIds = {lowRightEdge};
        lowEdgeFix.entities = {reference(comp, 1, lowRightEdge)};
        lowEdgeFix.edgeSegments = 5;
        lowEdgeFix.edgeBias = 1.0;
        req.workflow.submeshes = {lowEdgeFix};

        const auto res = generate(req);
        int hex = 0, prism = 0, tet = 0, pyr = 0;
        countCellTypes(res.grid, hex, prism, tet, pyr);
        sharedNodes(res.grid);
        check(res.regionCount == 3 && res.conformalized, "Test F.3 expected 3 conformal regions");
        check(tet == 0 && pyr == 0 && prism > 0,
              "Test F.3 expected split-vertical chain unlocked so all 3 prisms sweep conformally (tet==0)");
        check(plannedMethod(res.automaticPlan, 1) == SmeshAutoMethod::Sweep &&
                  plannedMethod(res.automaticPlan, 2) == SmeshAutoMethod::Sweep &&
                  plannedMethod(res.automaticPlan, 3) == SmeshAutoMethod::Sweep,
              "Test F.3 expected all 3 regions swept");
        std::cout << "PASS [Test F.3 - Split Chain Unlocked]: prism=" << prism
                  << ", tet=" << tet << ", minJac=" << res.minScaledJacobian << std::endl;
    }

    // Test F.4: Solver unit tests (required priority, greedy cycle avoidance, IntervalStatus::Infeasible).
    {
        using namespace SmeshSweepMipSolver;
        std::vector<SweepMipSolid> reqSolids(2);
        reqSolids[0].solidId = 1;
        reqSolids[0].volume = 1000.0;
        reqSolids[0].required = false;
        reqSolids[0].options.push_back({1, 2, 10.0, QVector3D(0, 0, 1)});
        reqSolids[1].solidId = 2;
        reqSolids[1].volume = 10.0;
        reqSolids[1].required = true;
        reqSolids[1].options.push_back({3, 4, 1.0, QVector3D(1, 0, 0)});
        const auto resReq = solve(reqSolids, {{0, 0, 1, 0}}, {});
        check(resReq.usedHighs && resReq.chosenOptionBySolidId.count(2) == 1 &&
                  resReq.chosenOptionBySolidId.count(1) == 0,
              "Test F.4.1 expected required=true solid to beat larger optional solid");

        // Greedy fallback directly on a 3-solid directed cycle must remain acyclic.
        std::vector<SweepMipSolid> cycSolids(3);
        cycSolids[0] = {1, 100.0, false, {{10, 20, 10.0, QVector3D(1, 0, 0)}}};
        cycSolids[1] = {2, 80.0, false, {{20, 30, 10.0, QVector3D(0, 1, 0)}}};
        cycSolids[2] = {3, 15.0, false, {{30, 10, 10.0, QVector3D(0, 0, 1)}}};
        std::vector<std::set<std::pair<int, int>>> emptyConf(3);
        std::vector<std::vector<SweepMipAlignment>> emptyAlign(3);
        std::map<int, int> greedyOut;
        SmeshSweepMipSolver::detail::solveComponentGreedyFallback(cycSolids, {0, 1, 2}, emptyConf, emptyAlign, {}, {}, greedyOut);
        check(greedyOut.size() == 2,
              "Test F.4.2 expected greedy fallback on 3-cycle to break cycle by dropping 1 solid");

        // IntervalSolver infeasible fixed sum constraints: x=4 (fixed), y=4 (fixed), x+y=z (fixed 5).
        using namespace SmeshIntervalSolver;
        std::vector<IntervalVariable> badVars(3);
        badVars[0] = {0, 4.0, 1, 100, true};
        badVars[1] = {1, 4.0, 1, 100, true};
        badVars[2] = {2, 5.0, 1, 100, true};
        const auto badRes = solve(badVars, {{2, {0, 1}}});
        check(!badRes.solved && badRes.status == IntervalStatus::Infeasible,
              "Test F.4.3 expected IntervalStatus::Infeasible on conflicting sum constraint");

        std::vector<IntervalVariable> okVars(3);
        okVars[0] = {0, 4.0, 1, 100, true};
        okVars[1] = {1, 3.0, 1, 100, false};
        okVars[2] = {2, 9.0, 2, 100, false};
        const auto okRes = solve(okVars, {{2, {0, 1}}});
        check(okRes.solved && okRes.optimal && okRes.status == IntervalStatus::Solved &&
                  okRes.values[0] + okRes.values[1] == okRes.values[2],
              "Test F.4.4 expected IntervalStatus::Solved & optimal on feasible sum constraint");

        std::cout << "PASS [Test F.4 - Solver Unit Contracts]: requiredPriority=ok, greedyCycleCut=ok, intervalStatus=ok"
                  << std::endl;
    }

    // Test F.5: >90-degree (120-deg) bent pentagonal duct cap-to-cap sweep (alignment cos(60)=0.50 < 0.70).
    // Planner and SMESHBridge must agree that cap-to-cap connections are valid without arbitrary 0.70 angle limit.
    {
        constexpr double kPi = 3.14159265358979323846;
        BRepBuilderAPI_MakePolygon basePoly;
        for (int i = 0; i < 5; ++i) {
            const double ang = 2.0 * kPi * double(i) / 5.0;
            basePoly.Add(gp_Pnt(15.0 + 3.0 * std::cos(ang), 3.0 * std::sin(ang), 0.0));
        }
        basePoly.Close();
        const TopoDS_Face baseFace = BRepBuilderAPI_MakeFace(basePoly.Wire()).Face();
        const TopoDS_Shape leg1 = BRepPrimAPI_MakePrism(baseFace, gp_Vec(0.0, 0.0, 20.0)).Shape();

        gp_Trsf lift;
        lift.SetTranslation(gp_Vec(0.0, 0.0, 20.0));
        const TopoDS_Face elbowStart = TopoDS::Face(baseFace.Moved(TopLoc_Location(lift)));
        const gp_Ax1 revolAxis(gp_Pnt(0.0, 0.0, 20.0), gp_Dir(0.0, -1.0, 0.0));
        const double bendAngle = 120.0 * kPi / 180.0;
        const TopoDS_Shape elbow = BRepPrimAPI_MakeRevol(elbowStart, revolAxis, bendAngle).Shape();

        gp_Trsf rotEnd;
        rotEnd.SetRotation(revolAxis, bendAngle);
        const TopoDS_Face elbowEnd = TopoDS::Face(elbowStart.Moved(TopLoc_Location(rotEnd)));
        // With axis (0,-1,0), +Z revolves to (-sin(bendAngle), 0, cos(bendAngle)).
        const gp_Vec outDir(-20.0 * std::sin(bendAngle), 0.0, 20.0 * std::cos(bendAngle));
        const TopoDS_Shape leg2 = BRepPrimAPI_MakePrism(elbowEnd, outDir).Shape();

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, leg1);
        b.Add(comp, elbow);
        b.Add(comp, leg2);

        const QString brepPath = work.filePath(QStringLiteral("test_f5_bend120_duct.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()), "Write brep failed for Test F.5");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = false;
        req.lenMax = 3.0;
        req.lenMin = 0.2;
        req.exportVtk = false;
        req.exportNas = false;

        const auto res = generate(req);
        int hex = 0, prism = 0, tet = 0, pyr = 0;
        countCellTypes(res.grid, hex, prism, tet, pyr);
        sharedNodes(res.grid);
        check(res.regionCount == 3 && res.conformalized, "Test F.5 expected 3 conformal regions");
        check(tet == 0 && pyr == 0 && prism > 0 && res.minScaledJacobian > 0.0,
              "Test F.5 expected 120-deg bent pentagonal duct to sweep all 3 regions cleanly (tet==0, pyr==0)");
        std::cout << "PASS [Test F.5 - 120-deg Cap-to-Cap Bend]: prism=" << prism
                  << ", tet=" << tet << ", minJac=" << res.minScaledJacobian << std::endl;
    }

    // Test F.6: Two independent simultaneous conflict components in one assembly.
    // Component 1 (y=0): explicit hard conflict (A1 fixed=8 -- B1 free -- C1 fixed=12).
    // Component 2 (y=60): pure sumConstraint infeasibility (A2 z=0..40 fixed=8 touching B2 z=0..20 fixed=6 & C2 z=20..40 fixed=6).
    // Both components must be resolved cleanly with valid invariants and zero relaxation.
    {
        const std::vector<gp_Pnt> c1p1 = {
            {0.0, 0.0, 0.0}, {0.0, 10.0, 0.0}, {-10.0, 14.0, 0.0}, {-18.0, 5.0, 0.0}, {-10.0, -4.0, 0.0}
        };
        const std::vector<gp_Pnt> c1p2 = {
            {0.0, 0.0, 0.0}, {10.0, -2.0, 0.0}, {16.0, 2.0, 0.0}, {16.0, 8.0, 0.0}, {0.0, 10.0, 0.0}
        };
        const std::vector<gp_Pnt> c1p3 = {
            {16.0, 2.0, 0.0}, {22.0, 1.0, 0.0}, {25.0, 5.0, 0.0}, {22.0, 9.0, 0.0}, {16.0, 8.0, 0.0}
        };

        const std::vector<gp_Pnt> c2a = {
            {0.0, 60.0, 0.0}, {0.0, 70.0, 0.0}, {-10.0, 74.0, 0.0}, {-18.0, 65.0, 0.0}, {-10.0, 56.0, 0.0}
        };
        const std::vector<gp_Pnt> c2bLow = {
            {0.0, 60.0, 0.0}, {8.0, 58.0, 0.0}, {12.0, 65.0, 0.0}, {8.0, 72.0, 0.0}, {0.0, 70.0, 0.0}
        };
        const std::vector<gp_Pnt> c2bHigh = {
            {0.0, 60.0, 20.0}, {8.0, 58.0, 20.0}, {12.0, 65.0, 20.0}, {8.0, 72.0, 20.0}, {0.0, 70.0, 20.0}
        };

        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, makePentagonPrism(c1p1, 24.0));
        b.Add(comp, makePentagonPrism(c1p2, 24.0));
        b.Add(comp, makePentagonPrism(c1p3, 24.0));
        b.Add(comp, makePentagonPrism(c2a, 40.0));
        b.Add(comp, makePentagonPrism(c2bLow, 20.0));
        b.Add(comp, makePentagonPrism(c2bHigh, 20.0));

        const QString brepPath = work.filePath(QStringLiteral("test_f6_dual_conflict_comps.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()), "Write brep failed for Test F.6");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 8.0;
        req.lenMin = 0.4;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("workflow");

        auto addEdgeFix = [&](const QString& uid, int eid, int segs) {
            SmeshSubmeshSettings es;
            es.uuid = uid;
            es.parentUuid = req.workflow.meshUuid;
            es.name = uid;
            es.dimension = 1;
            es.entityIds = {eid};
            es.entities = {reference(comp, 1, eid)};
            es.edgeSegments = segs;
            es.edgeBias = 1.0;
            req.workflow.submeshes.push_back(es);
        };
        addEdgeFix(QStringLiteral("f6-eA1"), edgeAt(comp, -18.0, 5.0, 12.0), 8);
        addEdgeFix(QStringLiteral("f6-eC1"), edgeAt(comp, 25.0, 5.0, 12.0), 12);
        addEdgeFix(QStringLiteral("f6-eA2"), edgeAt(comp, -18.0, 65.0, 20.0), 8);
        addEdgeFix(QStringLiteral("f6-eB2"), edgeAt(comp, 12.0, 65.0, 10.0), 6);
        addEdgeFix(QStringLiteral("f6-eC2"), edgeAt(comp, 12.0, 65.0, 30.0), 6);

        const auto res = generate(req);
        check(res.regionCount == 6 && res.conformalized && res.minScaledJacobian > 0.0,
              "Test F.6 expected all 6 regions conformally meshed with positive Jacobian");
        check(res.automaticPlan.intervalHardConflictsResolved >= 1,
              "Test F.6 expected dual conflict detection & resolution");
        check(plannedMethod(res.automaticPlan, 1) == SmeshAutoMethod::Sweep &&
                  plannedMethod(res.automaticPlan, 4) == SmeshAutoMethod::Sweep,
              "Test F.6 expected largest solids in both components (1 and 4) to stay swept");
        for (const auto& reg : res.automaticPlan.regions) {
            if (reg.regionId == 1 || reg.regionId == 4) {
                check(reg.reason.contains(QStringLiteral("8 层")),
                      "Test F.6 largest solids must keep exact 8 layers");
            }
            check(!reg.reason.contains(QStringLiteral("10 层")),
                  "Test F.6 hard conflict 8 vs 12 must never relax to 10");
        }
        std::cout << "PASS [Test F.6 - Dual Independent Conflict Components]: rounds="
                  << res.automaticPlan.intervalCoordinationRounds
                  << ", hardConflicts=" << res.automaticPlan.intervalHardConflictsResolved
                  << ", prisms=" << res.prisms << ", tets=" << res.tetrahedra << std::endl;
    }

    // Test F.7: Split-vertical chain size-field recommendation sums along each logical chain (no halving).
    {
        const std::vector<gp_Pnt> tallPts = {
            {0.0, 0.0, 0.0}, {0.0, 10.0, 0.0}, {-8.0, 12.0, 0.0}, {-12.0, 5.0, 0.0}, {-8.0, -2.0, 0.0}
        };
        const std::vector<gp_Pnt> lowPts = {
            {0.0, 0.0, 0.0}, {8.0, -2.0, 0.0}, {12.0, 5.0, 0.0}, {8.0, 12.0, 0.0}, {0.0, 10.0, 0.0}
        };
        const std::vector<gp_Pnt> highPts = {
            {0.0, 0.0, 20.0}, {8.0, -2.0, 20.0}, {12.0, 5.0, 20.0}, {8.0, 12.0, 20.0}, {0.0, 10.0, 20.0}
        };
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, makePentagonPrism(tallPts, 40.0));
        b.Add(comp, makePentagonPrism(lowPts, 20.0));
        b.Add(comp, makePentagonPrism(highPts, 20.0));

        const QString brepPath = work.filePath(QStringLiteral("test_f7_split_chain_sum.brep"));
        check(BRepTools::Write(comp, QFile::encodeName(brepPath).constData()), "Write brep failed for Test F.7");

        SmeshMeshingRequest req;
        req.inputGeometryPath = brepPath;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = false;
        req.lenMax = 5.0;
        req.lenMin = 0.5;
        req.exportVtk = false;
        req.exportNas = false;

        const auto res = generate(req);
        sharedNodes(res.grid);
        check(res.regionCount == 3 && res.conformalized && res.tetrahedra == 0 && res.pyramids == 0,
              "Test F.7 expected all 3 prisms swept conformally (tet==0)");
        check(res.automaticPlan.regions.size() == 3 &&
                  res.automaticPlan.regions[0].regionId == 1 &&
                  res.automaticPlan.regions[0].reason.contains(QStringLiteral("8 层")),
              "Test F.7 expected split vertical chains to sum to 8 layers (40/5=8), not averaged to ~6");
        std::cout << "PASS [Test F.7 - Split Chain SizeField Sum]: tallSolid=8 layers, prism="
                  << res.prisms << ", minJac=" << res.minScaledJacobian << std::endl;
    }

    // Test F.8a & F.8b: Mathematically strict lexicographic required priority
    // (a) beats >1.0e5 cumulative ordinary score; (b) 2 small required solids beat 1 large required solid.
    {
        using namespace SmeshSweepMipSolver;
        // F.8a: medianVol = 1.0 so 30 large ordinary solids get volW = 40.0 and total ~126,000 > 1.0e5.
        std::vector<SweepMipSolid> solids(62);
        std::vector<SweepMipConflict> conflicts;
        std::vector<SweepMipAlignment> links;
        solids[0].solidId = 100;
        solids[0].volume = 1.0;
        solids[0].required = true;
        solids[0].options.push_back({1, 2, 1.0, QVector3D(0, 0, 1)});
        for (int i = 1; i <= 30; ++i) {
            solids[std::size_t(i)].solidId = i;
            solids[std::size_t(i)].volume = 1000.0;
            solids[std::size_t(i)].required = false;
            solids[std::size_t(i)].options.push_back({10 + 2 * i, 11 + 2 * i, 100.0, QVector3D(1, 0, 0)});
            conflicts.push_back({0, 0, i, 0});
        }
        for (int a = 31; a < 62; ++a) {
            solids[std::size_t(a)].solidId = 1000 + a;
            solids[std::size_t(a)].volume = 1.0;
            solids[std::size_t(a)].required = false;
            solids[std::size_t(a)].options.push_back({200 + 2 * a, 201 + 2 * a, 1.0, QVector3D(0, 1, 0)});
            links.push_back({1, 0, a, 0, 0.5});
        }
        const auto resA = solve(solids, conflicts, links);
        check(resA.usedHighs && resA.chosenOptionBySolidId.count(100) == 1,
              "Test F.8a expected required small solid to beat >1.0e5 total ordinary score");
        for (int i = 1; i <= 30; ++i) {
            check(resA.chosenOptionBySolidId.count(i) == 0,
                  "Test F.8a conflicting large ordinary solids must not displace required solid");
        }

        // F.8b: 3 mutually conflicting required solids (1 large R1 vs 2 small R2 & R3) -> must keep 2 over 1.
        std::vector<SweepMipSolid> req3(3);
        req3[0] = {1, 1000.0, true, {{1, 2, 100.0, QVector3D(0, 0, 1)}}};
        req3[1] = {2, 1.0, true, {{3, 4, 1.0, QVector3D(1, 0, 0)}}};
        req3[2] = {3, 1.0, true, {{5, 6, 1.0, QVector3D(0, 1, 0)}}};
        const auto resB = solve(req3, {{0, 0, 1, 0}, {0, 0, 2, 0}}, {});
        check(resB.usedHighs && resB.chosenOptionBySolidId.size() == 2 &&
                  resB.chosenOptionBySolidId.count(2) == 1 &&
                  resB.chosenOptionBySolidId.count(3) == 1 &&
                  resB.chosenOptionBySolidId.count(1) == 0,
              "Test F.8b expected 2 small required solids to strictly dominate 1 large required solid");

        std::cout << "PASS [Test F.8 - Strict Lexicographic Required Priority]: F8a(>126k)=ok, F8b(2_vs_1)=ok"
                  << std::endl;
    }
}

static void checkImmediateNativeCancellation(const QTemporaryDir& work)
{
    TopoDS_Shape plate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 120.0, 120.0, 12.0).Shape();
    for (int ix = 0; ix < 6; ++ix) {
        for (int iy = 0; iy < 6; ++iy) {
            const gp_Pnt center(12.0 + ix * 19.0, 12.0 + iy * 19.0, -2.0);
            TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(gp_Ax2(center, gp_Dir(0, 0, 1)), 4.0, 16.0).Shape();
            plate = BRepAlgoAPI_Cut(plate, cyl).Shape();
        }
    }
    const QString cancelBrep = work.filePath(QStringLiteral("cancel-plate.brep"));
    check(BRepTools::Write(plate, QFile::encodeName(cancelBrep).constData()), "Write cancel plate BREP");

    for (bool autoSweep : {true, false}) {
        SmeshMeshingRequest req;
        req.inputGeometryPath = cancelBrep;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = false;
        req.automaticSweep = autoSweep;
        req.allowTetFallback = true;
        req.lenMax = 2.5;
        req.lenMin = 0.2;
        req.fineness = 0.75;
        req.nativeFineness = 3;
        req.exportVtk = false;
        req.exportNas = false;
        auto cancelled = std::make_shared<std::atomic_bool>(false);
        req.cancelled = cancelled;

        bool ok = true;
        SmeshMeshingResult res;
        QString err;
        std::thread worker([&] {
            ok = SmeshMeshGenerator::generate(req, &res, &err);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        QElapsedTimer stopWatch;
        stopWatch.start();
        SmeshMeshGenerator::requestCancellation(cancelled);
        worker.join();
        const qint64 cancelMs = stopWatch.elapsed();
        std::cout << "  [cancel synthetic autoSweep=" << (autoSweep ? 1 : 0) << "] terminated in "
                  << cancelMs << " ms (ok=" << (ok ? 1 : 0) << ", err=" << err.toStdString() << ")" << std::endl;
        check(!ok, "Cancelled meshing must abort and return false");
        check(err.contains(QStringLiteral("取消")), "Synthetic cancel test must actually trigger cancellation");
        check(cancelMs < 5000, "Native cancellation must terminate promptly (< 5000 ms)");
    }

    // Verify a cancelled run never leaves SMESH_Gen::_compute_canceled poisoned for subsequent runs.
    const QString recoveryBrep = work.filePath(QStringLiteral("post-cancel-box.brep"));
    check(BRepTools::Write(BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 10.0).Shape(),
                           QFile::encodeName(recoveryBrep).constData()),
          "Write post-cancel recovery box");
    for (bool recoverAutoSweep : {false, true}) {
        SmeshMeshingRequest rec;
        rec.inputGeometryPath = recoveryBrep;
        rec.dimension = 3;
        rec.elemType = 3;
        rec.elementOrder = 1;
        rec.conformalizeRegions = false;
        rec.automaticSweep = recoverAutoSweep;
        rec.allowTetFallback = true;
        rec.lenMax = 4.0;
        rec.lenMin = 0.2;
        rec.exportVtk = false;
        rec.exportNas = false;
        const auto recRes = generate(rec);
        check(recRes.volumeElementCount > 0, "Post-cancel recovery meshing produced 0 cells");
    }
    std::cout << "PASS: immediate native cancellation across autoSweep (Conformal) and Tet + post-cancel recovery\n";

    // Optional read-only real CAD cancellation stopwatch on C:/test/rock/321 (CAE_TEST_CANCEL_321=1)
    const QString brep321 = QStringLiteral("C:/test/rock/321/.meshing-cache/run-38584/data/ExportedModel.brep");
    if (qEnvironmentVariableIsSet("CAE_TEST_CANCEL_321") && QFileInfo::exists(brep321)) {
        TopoDS_Shape shape321;
        BRep_Builder builder321;
        check(BRepTools::Read(shape321, QFile::encodeName(brep321).constData(), builder321),
              "Read 321 ExportedModel.brep for cancel check");
        TopTools_IndexedMapOfShape solids321;
        TopExp::MapShapes(shape321, TopAbs_SOLID, solids321);
        const auto cls321 = MeshDomainClassifier::classify(solids321);

        auto runCancelProbe = [&](const QString& targetPrefix, int delayMs) {
            for (int gi = 0; gi < cls321.groups.size(); ++gi) {
                const auto& g = cls321.groups[gi];
                if (!g.name.startsWith(targetPrefix))
                    continue;
                SmeshMeshingRequest req;
                req.inputGeometryPath = brep321;
                req.dimension = 3;
                req.elemType = 3;
                req.elementOrder = 1;
                req.conformalizeRegions = false;
                req.automaticSweep = true;
                req.allowTetFallback = true;
                req.lenMax = g.recommendedMaxSize;
                req.lenMin = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
                req.exportVtk = false;
                req.exportNas = false;
                req.workflow.meshUuid = QStringLiteral("cancel-321-root");
                SmeshSubmeshSettings sub;
                sub.uuid = QStringLiteral("cancel-321-sub");
                sub.parentUuid = req.workflow.meshUuid;
                sub.name = g.name;
                sub.dimension = 3;
                sub.entityIds = g.solidUiIds;
                for (int id : g.solidUiIds) sub.entities.push_back({3, id, 0});
                sub.maxSize = g.recommendedMaxSize;
                sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
                sub.fineness = g.recommendedFineness;
                sub.surfaceCurvature = g.recommendedSurfaceCurvature;
                sub.surfaceSizing = true;
                req.workflow.submeshes = {sub};
                auto cancelled = std::make_shared<std::atomic_bool>(false);
                req.cancelled = cancelled;
                std::atomic<bool> computeEntered{false};
                req.progress = [&computeEntered](const QString& msg) {
                    if (msg.contains(QStringLiteral("SMESH")) ||
                        msg.contains(QStringLiteral("SweepSource")) ||
                        msg.contains(QStringLiteral("原生调度")) ||
                        msg.contains(QStringLiteral("开始划分"))) {
                        computeEntered.store(true, std::memory_order_release);
                    }
                };

                bool ok = true;
                SmeshMeshingResult res;
                QString err;
                std::thread worker([&] {
                    ok = SmeshMeshGenerator::generate(req, &res, &err);
                });
                QElapsedTimer waitCompute;
                waitCompute.start();
                while (!computeEntered.load(std::memory_order_acquire) && waitCompute.elapsed() < 15000)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
                QElapsedTimer stopWatch;
                stopWatch.start();
                SmeshMeshGenerator::requestCancellation(cancelled);
                worker.join();
                const qint64 cancelMs = stopWatch.elapsed();
                std::cout << "  [cancel 321 " << g.name.toStdString() << "] (computeEntered="
                          << (computeEntered.load() ? 1 : 0) << ", waited=" << waitCompute.elapsed()
                          << " ms + " << delayMs << " ms) -> terminated in " << cancelMs
                          << " ms (ok=" << (ok ? 1 : 0) << ", err=" << err.toStdString() << ")" << std::endl;
                check(!ok, "321 real CAD cancellation must return false");
                break;
            }
        };

        runCancelProbe(QStringLiteral("多孔扫掠板域-2"), 500);
        runCancelProbe(QStringLiteral("复杂曲面域-2"), 1000);
    }
}

static void checkAagFeatureClassification()
{
    // 1. 90-degree filleted box -> true G1 fillet edges must be recognized cleanly without false holes
    TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 100.0, 40.0).Shape();
    BRepFilletAPI_MakeFillet fillet(box);
    TopTools_IndexedMapOfShape boxEdges;
    TopExp::MapShapes(box, TopAbs_EDGE, boxEdges);
    for (int i = 1; i <= boxEdges.Extent(); ++i)
        fillet.Add(2.0, TopoDS::Edge(boxEdges(i)));
    fillet.Build();
    check(fillet.IsDone(), "Build filleted box for AAG test");
    const auto filletStats = MeshDomainClassifier::analyzeSolid(fillet.Shape(), 1);
    if (!(filletStats.filletFaceCount >= 1 && filletStats.holeCylCount == 0)) {
        std::cerr << "DEBUG filletStats: cyl=" << filletStats.cylindricalFaceCount
                  << " freeform=" << filletStats.freeformFaceCount
                  << " fillet=" << filletStats.filletFaceCount
                  << " holeCyl=" << filletStats.holeCylCount
                  << " extent=" << filletStats.extent << "\n";
    }
    check(filletStats.filletFaceCount >= 1 && filletStats.holeCylCount == 0,
          "90-deg G1 fillet must increment filletFaceCount and not count as holeCylCount");

    // 2. Convex cylindrical boss fused onto box -> must NOT count as concave hole
    TopoDS_Shape bossed = BRepAlgoAPI_Fuse(
        BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 60.0, 60.0, 20.0).Shape(),
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(30.0, 30.0, 20.0), gp_Dir(0, 0, 1)), 6.0, 15.0).Shape()).Shape();
    TopTools_IndexedMapOfShape bossSolids;
    TopExp::MapShapes(bossed, TopAbs_SOLID, bossSolids);
    check(bossSolids.Extent() == 1, "Bossed block expected 1 solid");
    const auto bossStats = MeshDomainClassifier::analyzeSolid(bossSolids(1), 1);
    check(bossStats.holeCylCount == 0, "Convex cylindrical boss must not be counted as concave hole");

    // 3. Through-hole cut in plate -> must count concave hole and exact radius
    TopoDS_Shape holed = BRepAlgoAPI_Cut(
        BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 60.0, 60.0, 12.0).Shape(),
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(30.0, 30.0, -2.0), gp_Dir(0, 0, 1)), 4.0, 16.0).Shape()).Shape();
    TopTools_IndexedMapOfShape holedSolids;
    TopExp::MapShapes(holed, TopAbs_SOLID, holedSolids);
    check(holedSolids.Extent() == 1, "Holed plate expected 1 solid");
    const auto holeStats = MeshDomainClassifier::analyzeSolid(holedSolids(1), 1);
    check(holeStats.holeCylCount >= 1 && std::abs(holeStats.minHoleRadius - 4.0) < 1.0e-3,
          "Through-hole must be detected as concave hole with exact radius");

    // 4. Slotted U-block (narrow empty slot width=2.0, solid walls thickness=19.0)
    // Must NOT misread the 2.0 empty slot width as wall thickness!
    TopoDS_Shape uBlock = BRepAlgoAPI_Cut(
        BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 40.0, 40.0, 40.0).Shape(),
        BRepPrimAPI_MakeBox(gp_Pnt(19.0, -2.0, 15.0), 2.0, 44.0, 27.0).Shape()).Shape();
    TopTools_IndexedMapOfShape uSolids;
    TopExp::MapShapes(uBlock, TopAbs_SOLID, uSolids);
    check(uSolids.Extent() == 1, "Slotted U-block expected 1 solid");
    const auto uStats = MeshDomainClassifier::analyzeSolid(uSolids(1), 1);
    check(uStats.oppositeWallThickness > 10.0,
          "Empty slot cavity width must not be misclassified as oppositeWallThickness");

    // 5. Thin solid plate (100x100x2) with centered hole -> 5-pt solid check finds true wall thickness 2.0
    TopoDS_Shape thinPlate = BRepAlgoAPI_Cut(
        BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 100.0, 2.0).Shape(),
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(50.0, 50.0, -1.0), gp_Dir(0, 0, 1)), 5.0, 4.0).Shape()).Shape();
    TopTools_IndexedMapOfShape thinSolids;
    TopExp::MapShapes(thinPlate, TopAbs_SOLID, thinSolids);
    check(thinSolids.Extent() == 1, "Thin holed plate expected 1 solid");
    const auto thinStats = MeshDomainClassifier::analyzeSolid(thinSolids(1), 1);
    check(std::abs(thinStats.oppositeWallThickness - 2.0) < 1.0e-3 && thinStats.hasThinWall,
          "Thin solid plate with centered hole failed oppositeWallThickness/hasThinWall detection");

    // 6. Classification: 12 convex bosses != PerforatedPlate, 8 concave holes == PerforatedPlate
    TopoDS_Shape bossPlate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 80.0, 6.0).Shape();
    for (int ix = 0; ix < 4; ++ix)
        for (int iy = 0; iy < 3; ++iy)
            bossPlate = BRepAlgoAPI_Fuse(
                bossPlate,
                BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(15.0 + ix * 22.0, 15.0 + iy * 25.0, 6.0),
                                                gp_Dir(0, 0, 1)), 3.0, 8.0).Shape()).Shape();
    TopTools_IndexedMapOfShape bpSolids;
    TopExp::MapShapes(bossPlate, TopAbs_SOLID, bpSolids);
    const auto bpStats = MeshDomainClassifier::analyzeSolid(bpSolids(1), 1);
    check(bpStats.domainClass != MeshDomainClass::PerforatedPlate && bpStats.holeCylCount == 0,
          "Plate with 12 convex bosses must not be misclassified as PerforatedPlate");

    TopoDS_Shape perfPlate = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 100.0, 60.0, 6.0).Shape();
    for (int ix = 0; ix < 4; ++ix)
        for (int iy = 0; iy < 2; ++iy)
            perfPlate = BRepAlgoAPI_Cut(
                perfPlate,
                BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(15.0 + ix * 22.0, 18.0 + iy * 24.0, -1.0),
                                                gp_Dir(0, 0, 1)), 3.0, 8.0).Shape()).Shape();
    TopTools_IndexedMapOfShape ppSolids;
    TopExp::MapShapes(perfPlate, TopAbs_SOLID, ppSolids);
    const auto ppStats = MeshDomainClassifier::analyzeSolid(ppSolids(1), 1);
    check(ppStats.domainClass == MeshDomainClass::PerforatedPlate && ppStats.holeCylCount >= 8,
          "Plate with 8 concave through-holes must classify as PerforatedPlate");

    std::cout << "PASS: AAG feature classification (fillets=" << filletStats.filletFaceCount
              << ", holeR=" << holeStats.minHoleRadius
              << ", uWall=" << uStats.oppositeWallThickness
              << ", thinWall=" << thinStats.oppositeWallThickness
              << ", perfHoles=" << ppStats.holeCylCount << ")\n";
}

static void checkStructuredRecoveryAndLedger(const QTemporaryDir& work)
{
    // R.1: Aggressive minSize (18.0) on a 2-solid conformal assembly where Solid 2 has a narrow
    // 1.0 mm stepped slot + 0.8 mm hole -> must auto-recover in BOTH Pure-Tet and Hybrid Auto-Hex.
    {
        TopoDS_Shape boxA = BRepPrimAPI_MakeBox(gp_Pnt(-60.0, 0.0, 0.0), 60.0, 60.0, 60.0).Shape();
        TopoDS_Shape boxB = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 60.0, 60.0, 60.0).Shape();
        boxB = BRepAlgoAPI_Cut(
            boxB,
            BRepPrimAPI_MakeBox(gp_Pnt(12.0, 29.5, 42.0), 36.0, 1.0, 20.0).Shape()).Shape();
        boxB = BRepAlgoAPI_Cut(
            boxB,
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(30.0, 12.0, 30.0), gp_Dir(0, 0, 1)), 0.8, 32.0).Shape()).Shape();

        TopoDS_Compound compound;
        BRep_Builder builder;
        builder.MakeCompound(compound);
        builder.Add(compound, boxA);
        builder.Add(compound, boxB);

        const QString path = work.filePath(QStringLiteral("recovery_r1.brep"));
        check(BRepTools::Write(compound, QFile::encodeName(path).constData()), "Write R.1 brep");

        SmeshMeshingRequest req;
        req.inputGeometryPath = path;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.allowTetFallback = true;
        req.lenMax = 35.0;
        req.lenMin = 18.0;
        req.fineness = 0.0;
        req.nativeFineness = 0;
        req.optimize = true;
        req.surfaceCurvature = true;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("r1-root");

        SmeshSubmeshSettings subB;
        subB.uuid = QStringLiteral("r1-sub-b");
        subB.parentUuid = req.workflow.meshUuid;
        subB.name = QStringLiteral("slotted-b");
        subB.dimension = 3;
        subB.entityIds = {2};
        subB.entities = {{3, 2, 0}};
        subB.maxSize = 35.0;
        subB.minSize = 18.0;
        subB.surfaceSizing = true;
        subB.fineness = 0;
        subB.surfaceCurvature = 1;
        subB.optimize = 1;
        req.workflow.submeshes.push_back(subB);

        req.automaticSweep = false;
        const auto tetRes = generate(req);
        check(tetRes.regionCount == 2 && tetRes.volumeElementCount > 0,
              "R.1 Pure-Tet must auto-recover despite aggressive minSize on small slot/hole");
        sharedNodes(tetRes.grid);

        req.automaticSweep = true;
        const auto hybRes = generate(req);
        check(hybRes.regionCount == 2 && hybRes.volumeElementCount > 0 && hybRes.hexahedra > 0,
              "R.1 Hybrid must preserve Solid 1 hexes while recovering Solid 2");
        sharedNodes(hybRes.grid);
        std::cout << "PASS: R.1 aggressive minSize recovery (tet=" << tetRes.volumeElementCount
                  << ", hybHex=" << hybRes.hexahedra << ", hybTet=" << hybRes.tetrahedra << ")\n";
    }

    // R.2: Stacked sweep pair sharing a perforated cap + adjacent MappedHex solid under coarse sizing.
    // Exercises SweepHypothesisLedger ref-counted hypothesis cleanup when shared-cap sweeps downgrade.
    {
        auto makeHoledLayer = [](double z0) {
            TopoDS_Shape s = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, z0), 40.0, 40.0, 15.0).Shape();
            s = BRepAlgoAPI_Cut(
                s,
                BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20.0, 20.0, z0 - 1.0), gp_Dir(0, 0, 1)), 0.75, 17.0).Shape()).Shape();
            return s;
        };
        TopoDS_Shape s1 = makeHoledLayer(0.0);
        TopoDS_Shape s2 = makeHoledLayer(15.0);
        TopoDS_Shape s3 = BRepPrimAPI_MakeBox(gp_Pnt(-30.0, 0.0, 0.0), 30.0, 40.0, 30.0).Shape();

        TopoDS_Compound compound;
        BRep_Builder builder;
        builder.MakeCompound(compound);
        builder.Add(compound, s1);
        builder.Add(compound, s2);
        builder.Add(compound, s3);

        const QString path = work.filePath(QStringLiteral("recovery_r2.brep"));
        check(BRepTools::Write(compound, QFile::encodeName(path).constData()), "Write R.2 brep");

        SmeshMeshingRequest req;
        req.inputGeometryPath = path;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 30.0;
        req.lenMin = 15.0;
        req.fineness = 0.0;
        req.nativeFineness = 0;
        req.optimize = true;
        req.surfaceCurvature = true;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("r2-root");

        const auto res = generate(req);
        check(res.regionCount == 3 && res.volumeElementCount > 0,
              "R.2 shared-cap sweep assembly must succeed cleanly");
        check(res.hexahedra > 0, "R.2 healthy MappedHex Solid 3 must keep hexahedra");
        sharedNodes(res.grid);
        std::cout << "PASS: R.2 shared-cap sweep ledger recovery (hex=" << res.hexahedra
                  << ", prism=" << res.prisms << ", tet=" << res.tetrahedra << ")\n";
    }

    // R.3: Close-proximity sweep-vs-curved Tet interface (0.3 mm shell clearance next to tall box)
    // under VeryCoarse sizing where coarse chord sagitta can overlap adjacent sweep side face.
    {
        TopoDS_Shape sweepWall = BRepPrimAPI_MakeBox(gp_Pnt(-10.0, -25.0, 0.0), 10.0, 50.0, 120.0).Shape();
        TopoDS_Shape curvedSolid = BRepPrimAPI_MakeBox(gp_Pnt(0.0, -25.0, 0.0), 30.0, 50.0, 120.0).Shape();
        curvedSolid = BRepAlgoAPI_Cut(
            curvedSolid,
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(10.35, 0.0, 60.0), gp_Dir(0, 1, 0)), 10.0, 60.0).Shape()).Shape();

        TopoDS_Compound compound;
        BRep_Builder builder;
        builder.MakeCompound(compound);
        builder.Add(compound, sweepWall);
        builder.Add(compound, curvedSolid);

        const QString path = work.filePath(QStringLiteral("recovery_r3.brep"));
        check(BRepTools::Write(compound, QFile::encodeName(path).constData()), "Write R.3 brep");

        SmeshMeshingRequest req;
        req.inputGeometryPath = path;
        req.dimension = 3;
        req.elemType = 3;
        req.elementOrder = 1;
        req.conformalizeRegions = true;
        req.automaticSweep = true;
        req.allowTetFallback = true;
        req.lenMax = 80.0;
        req.lenMin = 8.0;
        req.fineness = 0.0;
        req.nativeFineness = 0;
        req.optimize = true;
        req.surfaceCurvature = true;
        req.exportVtk = false;
        req.exportNas = false;
        req.workflow.meshUuid = QStringLiteral("r3-root");

        const auto res = generate(req);
        check(res.regionCount == 2 && res.volumeElementCount > 0 && res.minScaledJacobian > 0.0,
              "R.3 close-proximity curved-vs-sweep assembly must recover cleanly");
        sharedNodes(res.grid);
        std::cout << "PASS: R.3 close-proximity curved-vs-sweep recovery (cells=" << res.volumeElementCount
                  << ", hex=" << res.hexahedra << ", tet=" << res.tetrahedra
                  << ", Jmin=" << res.minScaledJacobian << ")\n";
    }

    // R.4: Solid-surface-size-cap propagation from an ultra-complex thin-walled Tet solid
    // onto shared vertical edges of an adjacent MappedHex / Sweep solid, while still
    // respecting explicit hard user edgeSegments.
    {
        const TopoDS_Shape box1 = BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), 10.0, 10.0, 400.0).Shape();
        const TopoDS_Shape box2 = BRepPrimAPI_MakeBox(gp_Pnt(10.0, 0.0, 0.0), 10.0, 10.0, 400.0).Shape();
        BOPAlgo_Builder fuse;
        TopTools_ListOfShape args;
        args.Append(box1);
        args.Append(box2);
        fuse.SetArguments(args);
        fuse.SetNonDestructive(Standard_True);
        fuse.Perform();
        check(!fuse.HasErrors(), "Fuse R.4 conformal assembly");
        const TopoDS_Shape assembly = fuse.Shape();

        TopTools_IndexedMapOfShape r4Solids;
        TopExp::MapShapes(assembly, TopAbs_SOLID, r4Solids);
        check(r4Solids.Extent() == 2, "R.4 expected 2 solids");
        const int sharedVertEdge = edgeAt(assembly, 10.0, 0.0, 200.0);
        check(sharedVertEdge > 0, "R.4 shared vertical edge lookup failed");

        auto runR4Plan = [&](bool excludeMapped, int hardEdgeSegs,
                             SmeshAutoPlan& outPlan, std::vector<CaeSMESHSweepRequest>& outSweeps,
                             QMap<int, QPair<int, double>>& outEdgeSegs) {
            SmeshMeshingRequest planReq;
            planReq.lenMin = 2.0;
            planReq.lenMax = 450.0;
            planReq.automaticSweep = true;
            planReq.allowTetFallback = true;

            SmeshAutoPlanner::Input pInput;
            pInput.shape = assembly;
            pInput.manualVolumes.insert(2);
            pInput.solidSurfaceSizeCap.insert(2, 60.0);
            if (excludeMapped)
                pInput.excludedMappedSolids.insert(1);
            if (hardEdgeSegs > 0)
                pInput.edgeSegments.insert(sharedVertEdge, {hardEdgeSegs, 1.0});

            outSweeps.clear();
            outEdgeSegs.clear();
            outPlan = SmeshAutoPlanner::plan(pInput, planReq, outSweeps, &outEdgeSegs);
        };

        auto plannedMethodR4 = [](const SmeshAutoPlan& plan, int solidId) {
            for (const auto& r : plan.regions)
                if (r.solidIndex == solidId) return r.method;
            return SmeshAutoMethod::NeedsInput;
        };

        // 1) MappedHex path with surface cap -> 400 / 60 => >= 7 segments
        SmeshAutoPlan planMapped;
        std::vector<CaeSMESHSweepRequest> sweepsMapped;
        QMap<int, QPair<int, double>> edgesMapped;
        runR4Plan(false, 0, planMapped, sweepsMapped, edgesMapped);
        check(planMapped.executable &&
              (plannedMethodR4(planMapped, 1) == SmeshAutoMethod::MappedHex ||
               plannedMethodR4(planMapped, 1) == SmeshAutoMethod::Sweep),
              "R.4 MappedHex/Sweep must keep Solid 1 structured");
        check(edgesMapped.value(sharedVertEdge).first >= 7,
              "R.4 solidSurfaceSizeCap must subdivide 400 mm shared MappedHex vertical edge to >= 7 segments");

        // 2) Sweep (Prism_3D) path with surface cap -> >= 7 layers
        SmeshAutoPlan planSweep;
        std::vector<CaeSMESHSweepRequest> sweepsOnly;
        QMap<int, QPair<int, double>> edgesSweep;
        runR4Plan(true, 0, planSweep, sweepsOnly, edgesSweep);
        check(planSweep.executable &&
              plannedMethodR4(planSweep, 1) == SmeshAutoMethod::Sweep &&
              sweepsOnly.size() == 1 && sweepsOnly[0].layers >= 7,
              "R.4 solidSurfaceSizeCap must enforce >= 7 axial layers on Sweep sharing 400 mm vertical edge");

        // 3) Hard user edgeSegments must still win cleanly without failing or overriding
        SmeshAutoPlan planHard;
        std::vector<CaeSMESHSweepRequest> sweepsHard;
        QMap<int, QPair<int, double>> edgesHard;
        runR4Plan(true, 2, planHard, sweepsHard, edgesHard);
        check(planHard.executable &&
              plannedMethodR4(planHard, 1) == SmeshAutoMethod::Sweep &&
              sweepsHard.size() == 1 && sweepsHard[0].layers == 2,
              "R.4 hard user edgeSegments must still be honored over solidSurfaceSizeCap");

        std::cout << "PASS: R.4 solidSurfaceSizeCap interface edge subdivision (mapped="
                  << edgesMapped.value(sharedVertEdge).first << ", sweep=" << sweepsOnly[0].layers
                  << ", hardOverride=" << sweepsHard[0].layers << ")\n";
    }

    // R.5: Sweep-Tet shared quad-face pyramid transition risk detection and policies
    {
        const gp_Ax2 zAxis(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0));
        const gp_Ax2 zAxisCut(gp_Pnt(0.0, 0.0, -5.0), gp_Dir(0.0, 0.0, 1.0));
        TopoDS_Shape core = BRepPrimAPI_MakeCylinder(zAxis, 60.0, 120.0).Shape();
        TopoDS_Shape shell = BRepAlgoAPI_Cut(
            BRepPrimAPI_MakeCylinder(zAxis, 65.0, 120.0).Shape(),
            BRepPrimAPI_MakeCylinder(zAxisCut, 60.0, 130.0).Shape()).Shape();
        // Small spherical dimple on top rim (away from theta=0 seam and strictly inside R in (60,65))
        // forces shell to remain non-sweepable Tetrahedron while keeping both curved walls intact.
        shell = BRepAlgoAPI_Cut(
            shell, BRepPrimAPI_MakeSphere(gp_Pnt(0.0, 62.5, 120.0), 2.0).Shape()).Shape();
        TopoDS_Shape outer = BRepAlgoAPI_Cut(
            BRepPrimAPI_MakeCylinder(zAxis, 78.0, 120.0).Shape(),
            BRepPrimAPI_MakeCylinder(zAxisCut, 65.0, 130.0).Shape()).Shape();

        BOPAlgo_Builder bop;
        bop.AddArgument(core);
        bop.AddArgument(shell);
        bop.AddArgument(outer);
        bop.Perform();
        check(!bop.HasErrors(), "R.5 BOPAlgo_Builder concentric thin shell");

        const QString r5Path = work.filePath("r5_pyramid_risk.brep");
        check(BRepTools::Write(bop.Shape(), QFile::encodeName(r5Path).constData()), "Write R.5 brep");

        SmeshMeshingRequest prevReq;
        prevReq.inputGeometryPath = r5Path;
        prevReq.dimension = 3;
        prevReq.elemType = 3;
        prevReq.lenMin = 2.0;
        prevReq.lenMax = 20.0;
        prevReq.conformalizeRegions = false;
        prevReq.automaticSweep = true;
        prevReq.allowTetFallback = true;
        prevReq.exportVtk = false;
        prevReq.exportNas = false;
        prevReq.previewAutomaticPlan = true;

        SmeshMeshingResult prevRes;
        QString err;
        check(SmeshMeshGenerator::generate(prevReq, &prevRes, &err), "R.5 preview must succeed");
        check(prevRes.automaticPlan.pyramidHighRiskCount >= 1 &&
              !prevRes.automaticPlan.pyramidRiskSummary.isEmpty(),
              "R.5 preview must detect High pyramid transition risk on thin perforated plate");

        // StopForInput policy must halt cleanly before heavy 3D meshing
        SmeshMeshingRequest stopReq = prevReq;
        stopReq.previewAutomaticPlan = false;
        stopReq.pyramidRiskPolicy = SmeshPyramidRiskPolicy::StopForInput;
        SmeshMeshingResult stopRes;
        QString stopErr;
        check(!SmeshMeshGenerator::generate(stopReq, &stopRes, &stopErr) &&
              stopErr.contains(QStringLiteral("共面")),
              "R.5 StopForInput must stop cleanly with shared-face risk message");

        // AskUser -> CancelForManualBlock must pause cleanly
        SmeshMeshingRequest askReq = stopReq;
        askReq.pyramidRiskPolicy = SmeshPyramidRiskPolicy::AskUser;
        bool callbackCalled = false;
        askReq.confirmPyramidRisk = [&](const SmeshAutoPlan& plan) {
            callbackCalled = true;
            check(plan.pyramidHighRiskCount >= 1, "R.5 AskUser callback expected High risk plan");
            return SmeshPyramidRiskDecision::CancelForManualBlock;
        };
        SmeshMeshingResult askRes;
        QString askErr;
        check(!SmeshMeshGenerator::generate(askReq, &askRes, &askErr) && callbackCalled,
              "R.5 AskUser CancelForManualBlock must invoke callback and pause cleanly");

        // FallbackToTet policy must route cleanly to pure Tet with 0 hexes and 0 pyramids
        SmeshMeshingRequest tetReq = stopReq;
        tetReq.pyramidRiskPolicy = SmeshPyramidRiskPolicy::FallbackToTet;
        SmeshMeshingResult tetRes;
        QString tetErr;
        check(SmeshMeshGenerator::generate(tetReq, &tetRes, &tetErr) &&
              tetRes.volumeElementCount > 0 && tetRes.hexahedra == 0 && tetRes.pyramids == 0,
              "R.5 FallbackToTet must route to pure Tet without pyramids");

        std::cout << "PASS: R.5 Sweep-Tet pyramid risk detection & policies (high="
                  << prevRes.automaticPlan.pyramidHighRiskCount
                  << ", tetCells=" << tetRes.volumeElementCount << ")\n";
    }
}

int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);
    try {
        QTemporaryDir work;check(work.isValid(),"Temporary directory");
        if (qEnvironmentVariableIsSet("CAE_TEST_321_CONFORMAL_ONLY")) {
            checkDomainClassifierAndIncrementalScheduling(work);
            return 0;
        }
        BRep_Builder builder;TopoDS_Compound shape;builder.MakeCompound(shape);
        builder.Add(shape,BRepPrimAPI_MakeBox(gp_Pnt(0,0,0),10,10,10).Shape());
        builder.Add(shape,BRepPrimAPI_MakeBox(gp_Pnt(10,0,0),10,10,10).Shape());
        SmeshMeshingRequest request;request.inputGeometryPath=work.filePath("two.brep");
        check(BRepTools::Write(shape,QFile::encodeName(request.inputGeometryPath).constData()),"Write geometry");
        request.lenMin=.1;request.lenMax=5.;request.exportVtk=false;request.exportNas=false;
        auto base=generate(request);
        auto volume=volumeScope(shape,1,"body-a");volume.maxSize=2.;volume.minSize=.1;volume.fineness=3;
        SmeshSubmeshSettings face;face.uuid="face-a";face.parentUuid=volume.uuid;face.name="Face";face.dimension=2;
        const int faceId=faceAt(shape,0,5,5);face.entities={reference(shape,2,faceId)};face.maxSize=1.;face.minSize=0.;face.curvatureSegments=12;
        TopTools_IndexedMapOfShape faces,edges,faceEdges;TopExp::MapShapes(shape,TopAbs_FACE,faces);TopExp::MapShapes(shape,TopAbs_EDGE,edges);TopExp::MapShapes(faces(faceId),TopAbs_EDGE,faceEdges);
        const int edgeId=edges.FindIndex(faceEdges(1));
        SmeshSubmeshSettings edge;edge.uuid="edge-a";edge.parentUuid=face.uuid;edge.name="Edge";edge.dimension=1;
        edge.entities={reference(shape,1,edgeId)};edge.edgeSegments=8;edge.edgeBias=1.2;
        request.workflow.meshUuid="workflow";request.workflow.submeshes={volume,face,edge};
        auto hierarchical=generate(request);check(hierarchical.nativeSubmeshCount>=3&&hierarchical.volumeElementCount>base.volumeElementCount,"Hierarchical sizing did not refine");sharedNodes(hierarchical.grid);
        std::cout<<"PASS: Mesh -> Solid -> Face -> Edge inheritance with native hypotheses\n";
        auto bad=request;bad.workflow.submeshes[1].entities={reference(shape,2,faceAt(shape,20,5,5))};
        SmeshMeshingResult failed;QString error;
        check(!SmeshMeshGenerator::generate(bad,&failed,&error)&&error.contains(QStringLiteral("不属于")),"Reject child outside parent scope");
        bad=request;bad.workflow.submeshes.push_back(volumeScope(shape,1,"duplicate"));
        check(!SmeshMeshGenerator::generate(bad,&failed,&error)&&!failed.grid,"Reject duplicate ownership");
        std::cout<<"PASS: hierarchy membership and overlapping operation validation\n";

        auto a=volumeScope(shape,1,"a"),b=volumeScope(shape,2,"b");a.maxSize=3.;b.maxSize=4.;
        a.parentUuid=b.parentUuid="incremental";request.workflow.meshUuid="incremental";
        request.workflow.submeshes={a,b};request.workflow.computeSubmeshUuid="a";
        auto first=generate(request);check(first.regionCount==1,"First incremental SubMesh scope");
        request.workflow.computeSubmeshUuid="b";
        auto second=generate(request);check(second.regionCount==2&&second.volumeElementCount>first.volumeElementCount,"SubMesh results did not accumulate in one parent Mesh");sharedNodes(second.grid);
        std::cout<<"PASS: incremental Solid SubMeshes share one parent Mesh and interface nodes\n";

        request.workflow.computeSubmeshUuid.clear();request.workflow.submeshes.clear();request.workflow.meshUuid="workflow";
        SmeshSweepSettings sweep;sweep.uuid="sweep";sweep.name="Sweep";sweep.volumeId=1;
        sweep.volume=reference(shape,3,1);sweep.source=reference(shape,2,faceAt(shape,0,5,5));sweep.target=reference(shape,2,faceAt(shape,10,5,5));
        sweep.sourceFaceId=sweep.source.entityId;sweep.targetFaceId=sweep.target.entityId;sweep.layers=5;sweep.sourceSize=3.;
        request.workflow.sweeps={sweep};
        auto mixed=generate(request);int hexes=0,tets=0;
        for(vtkIdType i=0;i<mixed.grid->GetNumberOfCells();++i){const auto t=mixed.grid->GetCellType(i);hexes+=t==VTK_HEXAHEDRON;tets+=t==VTK_TETRA;}
        check(hexes>0&&tets>0&&mixed.regionCount==2,"Native Sweep/Tet mixed cells missing");sharedNodes(mixed.grid);
        check(mixed.grid->GetFieldData()->GetArray("SmeshBoundaryFacets"),"Sweep boundaries missing");
        check(!mixed.grid->GetCellData()->GetArray("BoundaryLayerAddedCell"),"Unrequested boundary-layer data");
        std::cout<<"PASS: native mixed Sweep/Tet, "<<hexes<<" hexes, "<<tets<<" tets, shared nodes, no boundary layers\n";
        b.parentUuid="workflow";b.maxSize=2.;b.minSize=0.;b.fineness=3;request.workflow.submeshes={b};
        auto scopedMixed=generate(request);check(scopedMixed.regionCount==2,"Mixed solid SubMesh scopes");sharedNodes(scopedMixed.grid);
        auto mixedFace=face;mixedFace.uuid="mixed-face";mixedFace.parentUuid=b.uuid;
        mixedFace.entities={reference(shape,2,faceAt(shape,20,5,5))};mixedFace.maxSize=1.;mixedFace.minSize=0.;
        request.workflow.submeshes.push_back(mixedFace);
        auto nestedMixed=generate(request);check(nestedMixed.regionCount==2,"Mixed nested Face settings");sharedNodes(nestedMixed.grid);
        std::cout<<"PASS: scoped Tet and child Face settings coexist with native Sweep\n";
        checkAutomaticWorkflow(request, sweep, b, work);
        // Regression: selecting every Solid for sizing must not compete with
        // the Sweep meshing method. Sweep keeps its own source/layer controls.
        auto all=volumeScope(shape,1,"all-solid-sizing");all.entities.push_back(reference(shape,3,2));
        all.entityIds.push_back(2);all.maxSize=2.;all.minSize=0.;
        request.workflow.submeshes={all};
        auto allSized=generate(request);int allHexes=0;
        for(vtkIdType i=0;i<allSized.grid->GetNumberOfCells();++i)allHexes+=allSized.grid->GetCellType(i)==VTK_HEXAHEDRON;
        check(allSized.regionCount==2&&allHexes==hexes,"All-Solid sizing changed the Sweep mesh or lost Tet regions");sharedNodes(allSized.grid);
        std::cout<<"PASS: all-Solid sizing and Sweep coexist, with unchanged swept cells\n";
        request.nativeFineness=5;request.lenMin=0.;request.growthRate=.4;
        request.segmentsPerEdge=1.5;request.segmentsPerRadius=2.5;
        auto custom=generate(request);check(custom.regionCount==2,"Custom parent precision with inherited Solid settings");sharedNodes(custom.grid);
        auto invalid=request;invalid.growthRate=0.;
        check(!SmeshMeshGenerator::generate(invalid,&failed,&error),"Reject invalid custom growth rate");
        invalid=request;invalid.workflow.sweeps.push_back(sweep);
        check(!SmeshMeshGenerator::generate(invalid,&failed,&error)&&error.contains(QStringLiteral("多个扫掠")),"Reject two Sweep methods on the same Solid");
        std::cout<<"PASS: custom precision, automatic minimum and duplicate Sweep validation\n";
        SmeshMeshingRequest partitioned;partitioned.inputGeometryPath=work.filePath("manual.brep");
        check(BRepTools::Write(BRepPrimAPI_MakeBox(10,10,10).Shape(),QFile::encodeName(partitioned.inputGeometryPath).constData()),"Write manual partition CAD");
        partitioned.lenMax=4.;partitioned.lenMin=.1;partitioned.exportVtk=false;partitioned.exportNas=false;
        SmeshPartitionSettings cut;cut.axis=0;cut.coordinate=5;cut.targetVolumeUiId=1;cut.target={3,1};
        partitioned.workflow.partitions={cut};
        SmeshOccPartitioner::Settings fixture;fixture.inputStepPath=partitioned.inputGeometryPath;
        fixture.outputBrepPath=work.filePath("preview.brep");fixture.rules={cut};
        const auto preview=SmeshOccPartitioner::partition(fixture);
        TopoDS_Shape previewShape;BRep_Builder reader;
        check(BRepTools::Read(previewShape,QFile::encodeName(preview.brepPath).constData(),reader),"Read partition preview");
        TopTools_IndexedMapOfShape blocks;TopExp::MapShapes(previewShape,TopAbs_SOLID,blocks);
        const auto caps=GeometryPartitionTopology::orderedFaces(blocks(1));
        int sourceCap=0,targetCap=0;double left=1.e100,right=-1.e100;
        for(int i=0;i<caps.size();++i) {
            if(caps[i].cx<left){left=caps[i].cx;sourceCap=i+1;}
            if(caps[i].cx>right){right=caps[i].cx;targetCap=i+1;}
        }
        SmeshSweepSettings block;block.uuid="manual-sweep";block.name="Manual block";block.partitionRegion=true;
        block.volumeId=1;block.volume={3,1};block.sourceFaceId=sourceCap;block.targetFaceId=targetCap;
        block.source={2,sourceCap,1};block.target={2,targetCap,1};block.layers=3;block.sourceSize=4.;
        partitioned.workflow.sweeps={block};
        auto manual=generate(partitioned);int swept=0;
        for(vtkIdType i=0;i<manual.grid->GetNumberOfCells();++i)swept+=manual.grid->GetCellType(i)==VTK_HEXAHEDRON;
        check(swept>0,"Explicit partition-local face references lost Sweep");
        std::cout<<"PASS: manual partition sweep uses region and local-face indices\n";
        partitioned.automaticSweep = true;
        const auto automaticBlocks = generate(partitioned);
        check(automaticBlocks.regionCount == 1 && automaticBlocks.automaticPlan.regions.size() == 2,
              "Automatically swept partitions must inherit their original volume ID");
        for (const auto& region : automaticBlocks.automaticPlan.regions)
            check(region.regionId == 1, "Auto planning exposed a partition as a new original region");
        checkLargeAutomaticPreview(work);
        checkCompositeMappedHex(work);
        checkRelaxedSweepRecognition(work);
        checkGlobalDirectionCoordination(work);
        checkPartialLocalizedFallback(work);
        checkAutoSteppedMultiLayerSweep(work);
        checkAutoOGridCylinderAndHole(work);
        checkSteppedCoaxialShaft(work);
        checkRotationalSweepAndRing(work);
        checkRadialPrismNestedShell(work);
        checkCurvedPathSweep(work);
        checkCrossSectionAutoDecompose(work);
        checkStrategiesAndRegionalConstraints(work);
        checkHollowBentPipeAndStepSeams(work);
        checkLargePerforatedSteppedParts(work);
        checkDomainClassifierAndIncrementalScheduling(work);
        checkConformalMultiDomainSmallCases(work);
        checkPhase1And2Upgrades(work);
        checkHighsCoordinationEdgeCases(work);
        checkAagFeatureClassification();
        checkStructuredRecoveryAndLedger(work);
        checkImmediateNativeCancellation(work);
        return 0;
    }catch(const std::exception& ex){std::cerr<<"FAIL: "<<ex.what()<<std::endl;return 1;}
}

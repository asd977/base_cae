#include <QtWidgets>
#include <StyleManager.h>
#include <PluginInterface.h>
#include <ServiceRegistry.h>
#include <services/UiFrameService.h>
#include <services/VisualWidgetService.h>
#include <services/PreProcessingService.h>
#include <services/ProjectManagerService.h>
#include <services/PostProcessingService.h>
#include <services/MaterialManagerService.h>
#include <services/SolverService.h>
#include <services/GlobalParameterService.h>
#include <services/PhySicalFieldService.h>
#include <ProjectNode.h>
#include <BasePage.h>
#include <PickManager.h>
#include "SceneVisibilityMesh.h"
#include "../plugins/Base_Gemo/sketch/SketchCurveTools.h"
#include "../plugins/Base_PostProcessing/PostThresholdDisplay.h"
#include "../plugins/Base_PostProcessing/PostVisualUtils.h"
#include "../plugins/Base_PostProcessing/PostDisplayControlWidget.h"
#include "../plugins/Base_PostProcessing/PostScientificText.h"
#include "../plugins/Base_PostProcessing/ResultDisplayNames.h"
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepGProp.hxx>
#include <BRepTools.hxx>
#include <GProp_GProps.hxx>
#include <gp_Pln.hxx>
#include <vtkPoints.h>
#include <vtkTetra.h>
#include <vtkRenderWindow.h>
#include <vtkDataSetMapper.h>
#include <vtkCamera.h>
#include <vtkXMLUnstructuredGridWriter.h>
#include <vtkUnstructuredGridWriter.h>
#include <vtkXMLPolyDataWriter.h>
#include <vtkWindowToImageFilter.h>
#include <vtkPNGWriter.h>
#include <vtkSphereSource.h>
#include <vtkAppendFilter.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkOpenGLRenderWindow.h>
#include "../plugins/Base_PostProcessing/PostTecplotUtils.h"
#include <vtkFXAAOptions.h>
#include <iostream>
#include <stdexcept>
#include <array>

static void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
using namespace GeometrySketch;
static SketchDocument line(double x1,double y1,double x2,double y2)
{ SketchDocument d; d.setProfile({{x1,y1},{x2,y2}},false,true); return d; }
static double length(const SketchDocument& d)
{ GProp_GProps p; BRepGProp::LinearProperties(SketchCurveTools::shape(d),p); return p.Mass(); }
static void geometryChecks()
{
    std::vector<std::vector<SketchDocument>> parts; QString error;
    auto horizontal=line(0,0,10,0), vertical=line(5,-5,5,5);
    check(SketchCurveTools::splitAtNodes({horizontal,vertical},1e-8,parts,error),"cross split");
    check(parts[0].size()==2 && parts[1].size()==2,"four branches at cross");
    check(SketchCurveTools::splitAtNodes({horizontal},1e-8,parts,error,{vertical}),"selected curve with unselected reference");
    check(parts.size()==1 && parts[0].size()==2,"unselected curve cuts selected curve without being replaced");
    check(std::abs(length(parts[0][0])+length(parts[0][1])-10)<1e-8,"cross preserves length");
    check(SketchCurveTools::splitAtNodes({horizontal,line(5,0,5,5)},1e-8,parts,error),"T split");
    check(parts[0].size()==2 && parts[1].size()==1,"T splits only interior");
    SketchDocument nodes; nodes.appendStandalonePoint(2,0);nodes.appendStandalonePoint(8,0);nodes.appendStandalonePoint(2,0);
    check(SketchCurveTools::splitAtNodes({horizontal,nodes},1e-8,parts,error),"point split");
    check(parts[0].size()==3 && parts[1].size()==1,"standalone nodes deduplicated");
    check(SketchCurveTools::splitAtNodes({horizontal,line(10,0,12,3)},1e-8,parts,error),"common endpoint");
    check(parts[0].size()==1 && parts[1].size()==1,"endpoint not split again");
    check(SketchCurveTools::splitAtNodes({horizontal,line(5,1e-3,5,5)},1e-8,parts,error),"near miss");
    check(parts[0].size()==1,"near miss not a crossing");
    SketchDocument circle;circle.setCircle(0,0,3);circle.setConstruction(true);
    check(SketchCurveTools::splitAtNodes({circle,line(-5,0,5,0)},1e-8,parts,error),"circle intersections");
    double total=0;
    for(const auto& d:parts[0]) { total+=length(d);check(d.isConstruction(),"construction retained");SketchDocument saved;saved.fromJson(d.toJson());check(std::abs(length(d)-length(saved))<1e-8,"split serialization"); }
    check(parts[0].size()>=2 && std::abs(total-6*3.141592653589793)<1e-7,"exact circle arcs");
    check(parts[1].size()==3,"circle gives two real crossings");
    SketchDocument polyline;polyline.setProfile({{0,0},{2,1},{3,4}},false,true);
    check(SketchCurveTools::splitAtNodes({polyline},1e-8,parts,error) && parts[0].size()==2,"polyline breaks at existing node");
    check(SketchCurveTools::splitAtNodes({horizontal,line(3,0,7,0)},1e-8,parts,error),"overlap boundaries");
    check(parts[0].size()==3,"overlap endpoints split without deleting ownership");
    std::vector<SketchDocument> dense;
    for(int i=0;i<30;++i) { double a=i*3.141592653589793/30;dense.push_back(line(-10*std::cos(a),-10*std::sin(a),10*std::cos(a),10*std::sin(a))); }
    const auto snap=SketchCurveTools::snap(dense,{},Point2D{.03,.02},.1);
    check(snap.hit && snap.kind==4 && std::hypot(snap.point.u,snap.point.v)<1e-7,"dense intersection snap");
    std::cout<<"Geometry: cross, T, points, endpoints, tolerance, exact arcs, overlap and dense snapping passed\n";
}

static vtkSmartPointer<vtkUnstructuredGrid> grid()
{
    auto g=vtkSmartPointer<vtkUnstructuredGrid>::New();auto pts=vtkSmartPointer<vtkPoints>::New();
    pts->InsertNextPoint(0,0,0);pts->InsertNextPoint(1,0,0);pts->InsertNextPoint(0,1,0);pts->InsertNextPoint(0,0,1);
    g->SetPoints(pts);vtkIdType ids[4]={0,1,2,3};g->InsertNextCell(VTK_TETRA,4,ids);
    auto values=vtkSmartPointer<vtkDoubleArray>::New();values->SetName("S");
    for(double v:{-1.,1.,1.,1.})values->InsertNextValue(v);g->GetPointData()->AddArray(values);
    auto cell=vtkSmartPointer<vtkDoubleArray>::New();cell->SetName("C");cell->InsertNextValue(2);g->GetCellData()->AddArray(cell);
    return g;
}
static void postChecks()
{
    check(!PostSceneStyle{}.showSurfaceOutline,"surface outline defaults off");
    loadPostDisplaySettings(QJsonObject());
    check(!postSceneStyle().showSurfaceOutline,"legacy missing outline setting defaults off");
    loadPostDisplaySettings(QJsonObject{{"showSurfaceOutline",true}});
    check(!postSceneStyle().showSurfaceOutline,"legacy explicit outline preference remains disabled");
    loadPostDisplaySettings(QJsonObject());
    check(!postSceneStyle().computePointNormals && postSceneStyle().splitSharpEdges
          && postSceneStyle().normalsFeatureAngle==30,"ParaView surface normal defaults");
    postSceneStyle().computePointNormals=true;postSceneStyle().splitSharpEdges=false;postSceneStyle().normalsFeatureAngle=45;
    const auto normalState=savePostDisplaySettings();loadPostDisplaySettings(QJsonObject());loadPostDisplaySettings(normalState);
    check(!postSceneStyle().computePointNormals && postSceneStyle().splitSharpEdges
          && postSceneStyle().normalsFeatureAngle==30,"surface normal settings remain at application defaults");
    loadPostDisplaySettings(QJsonObject());
    const int mode=vtkMapper::GetResolveCoincidentTopology();
    const int faces=vtkMapper::GetResolveCoincidentTopologyPolygonOffsetFaces();
    double factor,units;vtkMapper::GetResolveCoincidentTopologyPolygonOffsetParameters(factor,units);
    double lineFactor,lineUnits,pointUnits;
    vtkMapper::GetResolveCoincidentTopologyLineOffsetParameters(lineFactor,lineUnits);
    vtkMapper::GetResolveCoincidentTopologyPointOffsetParameter(pointUnits);
    setPostCoincidentTopologyActive(true);
    check(vtkMapper::GetResolveCoincidentTopologyPolygonOffsetFaces()==1,"ParaView offset mode");
    double activeFactor,activeUnits;vtkMapper::GetResolveCoincidentTopologyPolygonOffsetParameters(activeFactor,activeUnits);
    check(activeFactor==0 && activeUnits==0,"cloud surface retains original depth");
    vtkMapper::GetResolveCoincidentTopologyLineOffsetParameters(activeFactor,activeUnits);
    check(activeFactor==0 && activeUnits==-4,"ParaView line offset defaults");
    setPostCoincidentTopologyActive(false);
    double restoredFactor,restoredUnits;vtkMapper::GetResolveCoincidentTopologyPolygonOffsetParameters(restoredFactor,restoredUnits);
    check(vtkMapper::GetResolveCoincidentTopology()==mode && vtkMapper::GetResolveCoincidentTopologyPolygonOffsetFaces()==faces
          && restoredFactor==factor && restoredUnits==units,"post exit restores native global offsets");
    vtkMapper::GetResolveCoincidentTopologyLineOffsetParameters(restoredFactor,restoredUnits);
    check(restoredFactor==lineFactor && restoredUnits==lineUnits,"post exit restores line offsets");
    vtkMapper::GetResolveCoincidentTopologyPointOffsetParameter(restoredUnits);
    check(restoredUnits==pointUnits,"post exit restores point offset");
    const QJsonObject legacyDisplay{{"showSurfaceOutline",true},{"surfaceInterpolation",0},
        {"interpolateScalarsBeforeMapping",false},{"computePointNormals",true},{"splitSharpEdges",false},
        {"normalsFeatureAngle",170.0},{"representationMode",1},{"gridLineStrength",48}};
    loadPostDisplaySettings(legacyDisplay);
    check(!postSceneStyle().showSurfaceOutline && postSceneStyle().surfaceInterpolation==1 &&
          postSceneStyle().interpolateScalarsBeforeMapping && !postSceneStyle().computePointNormals &&
          postSceneStyle().splitSharpEdges && postSceneStyle().normalsFeatureAngle==30,"legacy advanced settings cannot override fixed defaults");
    check(postSceneStyle().representationMode==1,"user representation preserved");
    postSceneStyle().surfaceInterpolation=0;postSceneStyle().computePointNormals=true;
    const auto displayState=savePostDisplaySettings();
    check(!displayState.contains("gridLineStrength"),"obsolete mesh strength not saved");
    check(!displayState["showSurfaceOutline"].toBool() && displayState["surfaceInterpolation"].toInt()==1 &&
          !displayState["computePointNormals"].toBool(),"saved project uses application surface defaults");
    postSceneStyle()=PostSceneStyle{};
    loadPostDisplaySettings(QJsonObject());
    for(int legacyStrength:{0,35,48,100}) {
        loadPostDisplaySettings(QJsonObject{{"representationMode",1},{"gridLineStrength",legacyStrength}});
        vtkNew<vtkActor> edgeActor;auto* edgeProperty=edgeActor->GetProperty();edgeProperty->SetOpacity(.63);
        applyPostActorRepresentation(edgeActor);
        const double* edgeColor=edgeProperty->GetEdgeColor();
        check(edgeProperty->GetEdgeVisibility() && edgeColor[0]==0 && edgeColor[1]==0 && edgeColor[2]==0,
              "legacy strength cannot wash out native black mesh edges");
        check(edgeProperty->GetOpacity()==.63,"mesh display changed surface opacity");
        edgeProperty->SetColor(.24,.48,.72);
        postSceneStyle().representationMode=2;applyPostActorRepresentation(edgeActor);
        postSceneStyle().representationMode=0;applyPostActorRepresentation(edgeActor);
        const double* color=edgeProperty->GetColor();
        check(color[0]==.24 && color[1]==.48 && color[2]==.72 && edgeProperty->GetOpacity()==.63,
              "wireframe/surface switching preserves actor color and opacity");
    }
    postSceneStyle()=PostSceneStyle{};
    const auto g=grid();const auto time=g->GetMTime();
    auto parts=splitPostThreshold(g,"S",true,0);
    check(parts.retained->GetNumberOfCells()>0 && parts.below->GetNumberOfCells()>0,"point threshold clips both sides");
    // Clip outputs share their point storage; inspect points referenced by cells.
    for (const auto& output : {parts.retained, parts.below})
    {
        check(output->GetPointData()->GetArray("S"), "clipped output retains named scalar array");
        for (vtkIdType c=0;c<output->GetNumberOfCells();++c)
        {
            auto ids=vtkSmartPointer<vtkIdList>::New();output->GetCellPoints(c,ids);
            for(vtkIdType j=0;j<ids->GetNumberOfIds();++j)
            {
                const double v=output->GetPointData()->GetArray("S")->GetComponent(ids->GetId(j),0);
                check(output==parts.retained ? v>=-1e-8 : v<=1e-8,"threshold cell vertices on correct side");
            }
        }
    }
    check(g->GetNumberOfCells()==1 && g->GetMTime()==time,"source unchanged");
    parts=splitPostThreshold(g,"C",false,2);check(parts.retained->GetNumberOfCells()==1 && !parts.below->GetNumberOfCells(),"equal retained");
    parts=splitPostThreshold(g,"C",false,3);check(!parts.retained->GetNumberOfCells() && parts.below->GetNumberOfCells()==1,"all below");
    parts=splitPostThreshold(g,"S",true,-2);check(parts.retained->GetNumberOfCells()==1,"all above");
    auto plateau=vtkSmartPointer<vtkUnstructuredGrid>::New();
    auto points=vtkSmartPointer<vtkPoints>::New();auto values=vtkSmartPointer<vtkDoubleArray>::New();values->SetName("S");
    for(int i=0;i<2;++i)
    {
        for(vtkIdType j=0;j<4;++j) { double xyz[3];g->GetPoint(j,xyz);points->InsertNextPoint(xyz[0]+3*i,xyz[1],xyz[2]);values->InsertNextValue(i?-1.:0.); }
        vtkIdType ids[4]={4*i,4*i+1,4*i+2,4*i+3};plateau->InsertNextCell(VTK_TETRA,4,ids);
    }
    plateau->SetPoints(points);plateau->GetPointData()->AddArray(values);
    parts=splitPostThreshold(plateau,"S",true,0);
    check(parts.retained->GetNumberOfCells()==1 && parts.below->GetNumberOfCells()==1,"node-result plateau at threshold stays opaque");
    PostDisplayControlWidget controls(nullptr);
    publishPostDisplayContext("S",-1,1,true,true,true,true);
    auto* enable=controls.findChild<QCheckBox*>("postThresholdEnabled");
    auto* threshold=controls.findChild<QDoubleSpinBox*>("postThresholdValue");
    auto* transparency=controls.findChild<QSpinBox*>("postBelowTransparency");
    check(enable && enable->isEnabled(),"threshold UI active for cloud");enable->setChecked(true);
    threshold->setValue(.25);QMetaObject::invokeMethod(threshold,"editingFinished");transparency->setValue(95);
    check(postFieldDisplayStyle("S").thresholdEnabled && postFieldDisplayStyle("S").threshold==.25 && postFieldDisplayStyle("S").belowTransparency==95,"UI commits threshold");
    const auto state=savePostDisplaySettings();postFieldDisplayStyles().clear();loadPostDisplaySettings(state);
    check(postFieldDisplayStyle("S").threshold==.25 && postFieldDisplayStyle("S").belowTransparency==95,"threshold persisted");
    check(!postFieldDisplayStyle("C").thresholdEnabled,"independent field thresholds");
    loadPostDisplaySettings(QJsonObject());check(!postFieldDisplayStyle("S").thresholdEnabled,"old project leaves threshold disabled");
    auto lut=vtkSmartPointer<vtkLookupTable>::New();lut->SetRange(1000.,1000.01);lut->Build();
    auto bar=vtkSmartPointer<vtkScalarBarActor>::New();bar->SetLookupTable(lut);
    postScalarBarStyle().tickMode=1;postScalarBarStyle().tickCount=7;applyStandardPostScalarBar(bar);
    char a[128],b[128];std::snprintf(a,128,bar->GetLabelFormat(),1000.);std::snprintf(b,128,bar->GetLabelFormat(),1000.+.01/6.);
    check(QString(a)!=QString(b),"narrow offset range has distinguishable labels");
    check(PostScientificText::toHtml(ResultDisplayNames::displayName("SXX(MPa)")).contains("<sub>xx</sub>"),"stress names and subscript");
    check(PostScientificText::toHtml("γp_xy").contains("<sup>p</sup><sub>xy</sub>"),"plastic superscript and subscript");
    check(!PostScientificText::hasSubscript("FAILURE_ZONE"),"internal field identifiers not formatted as symbols");
    std::cout<<"Post: threshold geometry, equality, UI, per-field persistence and legend formatting passed\n";
}
class GeometryTestTree : public ProjectManagerService
{
public:
    QTreeWidget* tree;
    explicit GeometryTestTree(QTreeWidget* value):tree(value){}
    void addTreeItem(ProjectNode* n) override { tree->addTopLevelItem(n); }
    void setCurrentItem(ProjectNode* n) override { tree->setCurrentItem(n); }
    ProjectNode* findNodeByUuid(const QString& uuid) override {
        for(QTreeWidgetItemIterator it(tree);*it;++it)
            if(auto* n=dynamic_cast<ProjectNode*>(*it);n && n->getUuid()==uuid)return n;
        return nullptr;
    }
    void setNodeDimmed(const QString&,bool) override {}
};

static void scopedSizeRecommendationChecks(QTreeWidget* tree, MeshModuleControllerService& mesh)
{
    auto& registry = ServiceRegistry::instance();
    auto* loader = new QPluginLoader(QCoreApplication::applicationDirPath() + "/plugins/Base_Gemo.dll");
    check(loader->load(), qPrintable(loader->errorString()));
    auto* plugin = qobject_cast<PluginInterface*>(loader->instance());
    check(plugin, "scoped sizing geometry plugin");
    plugin->start();
    auto* geometry = registry.getService<PreProcessingService>();
    check(geometry, "scoped sizing geometry service");
    geometry->newProject();
    mesh.newProject();

    const auto addBox = [&](double length, double x) {
        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessBox);
        auto* node = dynamic_cast<ProjectNode*>(tree->currentItem());
        auto* page = node ? node->getPage() : nullptr;
        check(page && page->getPageType() == PublicConstants::kPagePreprocessBox, "box settings page");
        page->loadJson({{"length", length}, {"width", length}, {"height", length}, {"x", x}, {"y", 0}, {"z", 0}});
        auto* generate = page->findChild<QPushButton*>("generateButton");
        check(generate, "box generate button");
        generate->click();
    };
    addBox(5., 0.);
    addBox(25., 50.);
    int small = 0;
    int large = 0;
    for (const auto& id : geometry->listEntityIds(3))
    {
        double volume = 0.;
        check(geometry->entityMeasure(3, id.toInt(), volume), "box volume");
        if (std::abs(volume - 125.) < 1.e-4) small = id.toInt();
        if (std::abs(volume - 15625.) < 1.e-4) large = id.toInt();
    }
    check(small > 0 && large > 0, "two CAD regions of different sizes");

    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshGlobal);
    auto* global = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(global && global->getPage() && global->data(0, ProjectNode::RoleKind) == "GlobalMeshing", "global mesh settings page");
    global->getPage()->beforeLoad();
    const double globalSize = global->getPage()->saveJson().value("max_size").toDouble();
    check(std::abs(globalSize - 75.0 / 15.0) < 1.e-5, "global recommendation uses the whole model");
    auto* controller = dynamic_cast<QObject*>(&mesh);
    for (int dimension : {3, 2, 1})
    {
        check(QMetaObject::invokeMethod(controller, "addSmeshSubmesh", Qt::DirectConnection,
                     Q_ARG(int, dimension), Q_ARG(QString, global->getUuid())), "open local mesh page");
        auto* node = dynamic_cast<ProjectNode*>(tree->currentItem());
        auto* page = node ? node->getPage() : nullptr;
        check(page && page != global->getPage(), "local mesh settings page");
        page->beforeLoad();
        auto* entities = page->findChild<QListWidget*>("submeshEntities");
        auto* recommend = page->findChild<QPushButton*>("submeshRecommendSize");
        auto* maximum = page->findChild<QDoubleSpinBox*>("submeshMaxSize");
        check(entities && recommend && maximum && !recommend->isEnabled(), "recommendation requires geometry selection");
        const auto selectEntity = [&](int id) {
            for (int i = 0; i < entities->count(); ++i)
                entities->item(i)->setCheckState(entities->item(i)->data(Qt::UserRole).toInt() == id ? Qt::Checked : Qt::Unchecked);
            check(recommend->isEnabled(), "selected geometry enables recommendation");
        };
        const auto smallIds = geometry->entitySubshapeIds(3, small, dimension);
        check(dimension == 3 || !smallIds.isEmpty(), "small region has subshapes");
        selectEntity(dimension == 3 ? small : smallIds.first().toInt());
        recommend->click();
        check(std::abs(maximum->value() - 5.0 / 15.0) < 1.e-5, "recommendation uses selected geometry span");
        if (dimension >= 2)
            check(page->saveJson().value("min_size").toDouble(-1.) == 0., "recommendation enables local automatic minimum");
        if (dimension == 3)
        {
            selectEntity(large);
            check(std::abs(maximum->value() - 5.0 / 15.0) < 1.e-5, "selection changes leave the current size editable");
            recommend->click();
            check(std::abs(maximum->value() - 25.0 / 15.0) < 1.e-5, "larger region receives a larger size");
            auto* fineness = page->findChild<QComboBox*>("submeshFineness");
            fineness->setCurrentIndex(fineness->findData(4));
            recommend->click();
            check(std::abs(maximum->value() - 25.0 / 38.0) < 1.e-5, "finest preset recommends a smaller size");
            auto* mode = page->findChild<QComboBox*>("submeshMinimumMode");
            mode->setCurrentIndex(mode->findData(1));
            page->findChild<QDoubleSpinBox*>("submeshMinSize")->setValue(1.0);
            recommend->click();
            check(maximum->value() == 1.0 && page->saveJson().value("min_size").toDouble() == 1.0,
                  "recommendation respects explicit minimum");
        }
        if (dimension == 1)
        {
            page->findChild<QSpinBox*>("submeshEdgeSegments")->setValue(8);
            check(!recommend->isEnabled() && !maximum->isEnabled(), "fixed edge divisions disable size recommendation");
        }
        const auto saved = page->saveJson();
        page->loadJson(saved);
        check(page->saveJson() == saved, "recommended settings survive serialization");
        page->beforeUnload();
    }
    check(global->getPage()->saveJson().value("max_size").toDouble() == globalSize,
          "local recommendations leave global parameters unchanged");
    mesh.closeProject();
    geometry->closeProject();
    std::cout << "Mesh: real CAD and volume, face and edge size recommendation controls passed\n";
}

static void meshDomainRebuildChecks(QTreeWidget* tree,VisualWidgetService* visual)
{
    auto& registry=ServiceRegistry::instance();
    auto* loader=new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/Base_Mesh.dll");
    check(loader->load(),qPrintable(loader->errorString()));
    auto* plugin=qobject_cast<PluginInterface*>(loader->instance());check(plugin,"domain mesh plugin");plugin->start();
    GeometryTestTree testTree(tree);auto* previousTree=registry.getService<ProjectManagerService>();
    registry.registerService<ProjectManagerService>(&testTree);
    auto* mesh=registry.getService<MeshModuleControllerService>();check(mesh,"domain mesh service");
    QTemporaryDir project;check(project.isValid(),"domain temporary project");
    check(QDir().mkpath(QFileInfo(QDir(project.path()).filePath(PublicConstants::kMeshProjectFileName)).absolutePath()),
          "domain project data directory");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,project.path(),"domain-test");
    mesh->newProject();

    // Create early wedge members, then hex members after many other groups
    // have been inserted. Growing the group hash must preserve both batches.
    auto grid=vtkSmartPointer<vtkUnstructuredGrid>::New();auto points=vtkSmartPointer<vtkPoints>::New();
    QHash<QString,vtkSmartPointer<vtkIntArray>> arrays;
    for(const QString name:{"MATYPE","LAYER","src_part","KETYPE","CELL_DIM","elem_id"}) {
        auto array=vtkSmartPointer<vtkIntArray>::New();array->SetName(name.toUtf8());arrays.insert(name,array);
        grid->GetCellData()->AddArray(array);
    }
    QHash<MeshTagKey,QSet<MeshIdType>> expected;
    constexpr int groups=96;
    for(int batch=0;batch<3;++batch)for(int group=0;group<groups;++group) {
        const double x=group*2.,z=batch*2.;const vtkIdType start=points->GetNumberOfPoints();
        for(const auto& p:std::array<std::array<double,3>,8>{{{x,0,z},{x+1,0,z},{x+1,1,z},{x,1,z},
                                                           {x,0,z+1},{x+1,0,z+1},{x+1,1,z+1},{x,1,z+1}}})
            points->InsertNextPoint(p.data());
        vtkIdType hex[8]={start,start+1,start+2,start+3,start+4,start+5,start+6,start+7};
        vtkIdType wedge[6]={start,start+1,start+3,start+4,start+5,start+7};
        const vtkIdType cid=grid->InsertNextCell(batch==0?VTK_WEDGE:VTK_HEXAHEDRON,batch==0?6:8,batch==0?wedge:hex);
        const int matype=group+3,layer=group%17+1,region=group+101;
        arrays["MATYPE"]->InsertNextValue(matype);arrays["LAYER"]->InsertNextValue(layer);
        arrays["src_part"]->InsertNextValue(region);arrays["KETYPE"]->InsertNextValue(6);
        arrays["CELL_DIM"]->InsertNextValue(3);arrays["elem_id"]->InsertNextValue(cid+1);
        expected[{"MATYPE",3,matype}].insert(cid);expected[{"LAYER",3,layer}].insert(cid);
        expected[{"REGION",3,region}].insert(cid);
    }
    grid->SetPoints(points);
    const QString path=project.filePath("mixed.vtk");auto writer=vtkSmartPointer<vtkUnstructuredGridWriter>::New();
    writer->SetFileName(path.toUtf8());writer->SetInputData(grid);check(writer->Write(),"write domain fixture");
    QString error;check(mesh->importGeneratedSmeshMesh(path,&error),qPrintable(error));
    const auto verify=[&](bool reloaded) {
        const auto map=mesh->mshPickMapSolid();
        for(auto it=expected.cbegin();it!=expected.cend();++it) {
            const auto& key=it.key();
            // This fixture's IIIN snapshot stores MATYPE/LAYER, but not src_part.
            // Check REGION at import and the solver fields again after reload.
            if(reloaded && key.category=="REGION")continue;
            const auto actual=mesh->domainCells({key.category,key.dim,key.id});
            if(actual!=it.value())std::cerr<<"Incomplete "<<key.category.toStdString()<<'/'<<key.id<<" actual="<<actual.size()<<" expected="<<it.value().size()<<'\n';
            check(actual==it.value(),"all group members retained");
            for(MeshIdType cid:it.value())check(map.cellIdToDomainTags.value(cid).contains(key),"group reverse index complete");
        }
        auto& picker=PickManager::instance();picker.updateStructure();picker.activate("DomainRebuild","fixture",PickMode::Domain);
        auto* surface=vtkActor::SafeDownCast(visual->getProp("mesh.imported.surface"));
        auto* data=surface?vtkDataSet::SafeDownCast(surface->GetMapper()->GetInputDataObject(0,0)):nullptr;
        check(data,"domain displayed surface");auto* matypes=data->GetCellData()->GetArray("MATYPE");
        for(int group=0;group<groups;++group) {
            const int matype=group+3;picker.setSelectedDomain("DomainRebuild","fixture",{"MATYPE",3,matype});
            auto* focus=vtkActor::SafeDownCast(visual->getProp("pick.domain.focus"));
            auto* selected=focus?vtkDataSet::SafeDownCast(focus->GetMapper()->GetInputDataObject(0,0)):nullptr;
            vtkIdType expectedFaces=0;for(vtkIdType cid=0;cid<data->GetNumberOfCells();++cid)
                if(int(matypes->GetTuple1(cid))==matype)++expectedFaces;
            check(expectedFaces>0 && focus && focus->GetVisibility() && selected && selected->GetNumberOfCells()==expectedFaces,
                  "mixed domain highlights every displayed face");
        }
        picker.deactivate("DomainRebuild","fixture",PickMode::Domain);
    };
    verify(false);check(mesh->saveProject(),"save mixed domain project");check(mesh->loadProject(),"reload mixed domain project");verify(true);
    mesh->closeProject();
    scopedSizeRecommendationChecks(tree, *mesh);
    registry.registerService<ProjectManagerService>(previousTree);
    std::cout<<"Mesh: 96 mixed wedge/hex groups retain membership on import and material/layer membership and highlights after reload\n";
}

static void materialTensileStrengthChecks(QTreeWidget* tree)
{
    auto& registry=ServiceRegistry::instance();GeometryTestTree testTree(tree);
    auto* previousTree=registry.getService<ProjectManagerService>();registry.registerService<ProjectManagerService>(&testTree);
    QTemporaryDir project;check(project.isValid(),"tensile strength temporary project");
    QDir().mkpath(project.filePath(QStringLiteral("工程数据")));
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,project.path(),"tensile-test");
    const QJsonObject properties{{"序号","3"},{"变形模量E（GPa）","0.0065"},{"泊松比μ","0.38"},
        {"容重t/m3","1.67"},{"抗剪断强度内摩擦系数","0.363970234266202"},{"凝聚力C‘（MPa）","0.02"},
        {"抗压强度Rc（MPa）","0"},{"抗拉强度Rt（MPa）","0"},{"剪胀角(°)","0"},
        {"残余摩擦系数沿用峰值","1"},{"残余凝聚力沿用峰值","1"}};
    const QString id=QUuid::createUuid().toString();
    const QJsonObject entry{{"id",id},{"name","No tension"},{"applied_matypes",QJsonArray{3}},{"properties",properties}};
    const QJsonObject fixture{{"added_entry_ids",QJsonArray{id}},
        {"models",QJsonArray{QJsonObject{{"key","dagangshan_isotropic"},{"entries",QJsonArray{entry}}}}}};
    QFile materialFile(project.filePath(QStringLiteral("工程数据/material.json")));
    check(materialFile.open(QIODevice::WriteOnly),"write tensile fixture");materialFile.write(QJsonDocument(fixture).toJson());materialFile.close();
    auto* loader=new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/Base_MaterialManager.dll");
    check(loader->load(),qPrintable(loader->errorString()));auto* plugin=qobject_cast<PluginInterface*>(loader->instance());check(plugin,"tensile material plugin");plugin->start();
    auto* materials=registry.getService<MaterialManagerService>();check(materials && materials->loadProject(),"load tensile fixture");
    auto* node=testTree.findNodeByUuid(id);check(node && node->getPage(),"tensile material page");
    auto* option=node->getPage()->findChild<QCheckBox*>("explicitTensileStrength");check(option && !option->isChecked(),"legacy auto tensile mode");
    const auto exportedStrength=[&] {
        check(materials->generateIMATFile(),"export tensile material");
        QFile file(project.filePath(QStringLiteral("工程数据/计算输入/IMAT.DAT")));check(file.open(QIODevice::ReadOnly),"read tensile export");
        QTextStream in(&file);in.readLine();in.readLine();in.readLine();QStringList row;
        for(int parameter=1;parameter<=10;++parameter)row=in.readLine().simplified().split(' ');
        check(row.size()==11,"native material parameter row");return row[2].toDouble();
    };
    check(exportedStrength()>0.,"legacy zero still derives tensile strength");
    option->setChecked(true);check(exportedStrength()==0.,"explicit zero is exported without tensile strength");
    check(materials->saveProject(),"save explicit tensile mode");
    check(materialFile.open(QIODevice::ReadOnly),"read saved tensile mode");
    const auto saved=QJsonDocument::fromJson(materialFile.readAll()).object();materialFile.close();
    bool explicitModeSaved=false;
    for(const auto& model:saved["models"].toArray())for(const auto& value:model.toObject()["entries"].toArray())
        if(value.toObject()["id"].toString()==id)
            explicitModeSaved=value.toObject()["properties"].toObject()["抗拉强度按输入值"].toString()=="1";
    check(explicitModeSaved && exportedStrength()==0.,"explicit zero persists in project data");
    option->setChecked(false);check(exportedStrength()>0.,"returning to legacy auto mode remains supported");
    materials->newProject();registry.registerService<ProjectManagerService>(previousTree);
    std::cout<<"Material: explicit zero tensile strength, legacy automatic strength and project persistence passed\n";
}

class ScenePickingPage final : public BasePage
{
public:
    ScenePickingPage(const QString& type,bool picking,PickMode mode=PickMode::Node)
        :BasePage(type),m_picking(picking),m_mode(mode){}
    void beforeLoad() override {
        if(!m_picking)return;
        auto& picker=PickManager::instance();picker.updateStructure();
        picker.activate(getPageType(),getUuid(),m_mode);
        if(m_mode==PickMode::Domain)picker.setAppliedDomains(getPageType(),getUuid(),{{"MATYPE",3,1}});
    }
    void beforeUnload() override {
        if(!m_picking)return;
        auto& picker=PickManager::instance();
        if(m_mode==PickMode::Domain)picker.setAppliedDomains(getPageType(),getUuid(),{});
        picker.deactivate(getPageType(),getUuid(),m_mode);
    }
private:
    bool m_picking;
    PickMode m_mode;
};

static void sceneVisibilityChecks(QApplication& app,QWidget* frame,VisualWidgetService* visual,const QString& output)
{
    auto& registry=ServiceRegistry::instance();
    // Keep the actual mesh display panel subscribed to post-view events, as it
    // is after opening a project in the application.
    auto* meshLoader=new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/Base_Mesh.dll");
    check(meshLoader->load(),qPrintable(meshLoader->errorString()));
    auto* meshPlugin=qobject_cast<PluginInterface*>(meshLoader->instance());
    check(meshPlugin,"scene mesh plugin");meshPlugin->start();
    auto* tree=frame->findChild<QTreeWidget*>("projectTreeWidget");check(tree,"real project tree");
    GeometryTestTree testTree(tree);auto* originalTree=registry.getService<ProjectManagerService>();
    registry.registerService<ProjectManagerService>(&testTree);
    SceneVisibilityMesh mesh;auto* originalMesh=registry.getService<MeshModuleControllerService>();
    registry.registerService<MeshModuleControllerService>(&mesh);
    PublicVariables::instance().set(PublicConstants::kMeshDimension,3,"scene-test");
    QTemporaryDir project;check(project.isValid(),"scene project");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,project.path(),"scene-test");
    auto points=vtkSmartPointer<vtkPoints>::New();
    auto nodeIds=vtkSmartPointer<vtkIntArray>::New();nodeIds->SetName("node_id");
    for(int part=0;part<2;++part) {
        const double x=part*2.;points->InsertNextPoint(x,0,0);points->InsertNextPoint(x+1,0,0);
        points->InsertNextPoint(x,1,0);points->InsertNextPoint(x,0,1);
        vtkIdType ids[4]={part*4,part*4+1,part*4+2,part*4+3};mesh.solid->InsertNextCell(VTK_TETRA,4,ids);
        for(int i=0;i<4;++i)nodeIds->InsertNextValue(part*4+i+1);
    }
    mesh.solid->SetPoints(points);mesh.solid->GetPointData()->AddArray(nodeIds);
    auto matypes=vtkSmartPointer<vtkIntArray>::New();matypes->SetName("MATYPE");matypes->InsertNextValue(1);matypes->InsertNextValue(2);
    mesh.solid->GetCellData()->AddArray(matypes);
    auto elements=vtkSmartPointer<vtkIntArray>::New();elements->SetName("elem_id");elements->InsertNextValue(1);elements->InsertNextValue(2);
    mesh.solid->GetCellData()->AddArray(elements);
    const auto actorForGrid=[&] {
        auto mapper=vtkSmartPointer<vtkDataSetMapper>::New();mapper->SetInputData(mesh.solid);mapper->ScalarVisibilityOff();
        auto actor=vtkSmartPointer<vtkActor>::New();actor->SetMapper(mapper);return actor;
    };
    auto context=actorForGrid();visual->addProp("mesh.imported.surface",context,QStringLiteral("网格"),"context",false,false);
    auto hidden=actorForGrid();visual->addProp("mesh.user-hidden",hidden,QStringLiteral("网格"),"hidden",false,false);
    visual->setVisible("mesh.user-hidden",false,false);
    auto legacy=actorForGrid();visual->addProp("mesh.global.surf",legacy,QStringLiteral("{mesh} 表面网格"),"legacy",false,false);
    auto& picker=PickManager::instance();picker.updateStructure();
    auto* post=registry.getService<PostProcessingService>();check(post,"scene post service");post->newProject();
    EventManager::instance().sendEvent(PublicConstants::kActionPostProcessNephogram);
    ProjectNode* cloud=nullptr;
    for(QTreeWidgetItemIterator it(tree);*it;++it)
        if(auto* node=dynamic_cast<ProjectNode*>(*it);node && node->getPage()
           && node->getPage()->getPageType()==PublicConstants::kPagePostProcessNephogram)cloud=node;
    check(cloud,"scene cloud page");cloud->setData(0,ProjectNode::RoleModule,"PostProcessing");
    const auto addPage=[&](const QString& type,const QString& module,bool picking,PickMode mode=PickMode::Node) {
        auto* page=new ScenePickingPage(type,picking,mode);auto* node=new ProjectNode(type,page->getUuid(),page);
        node->setData(0,ProjectNode::RoleModule,module);tree->addTopLevelItem(node);return node;
    };
    auto* geometry=addPage("SceneGeometry","Geometry",false);
    auto* meshPage=addPage("SceneMesh","Mesh",false);
    auto* solver=addPage("SceneSolver","Solver",false);
    auto* material=addPage("SceneMaterial","MaterialManager",true,PickMode::Domain);
    auto* boundary=addPage("SceneBoundary","PhysicalField",true);
    auto* camera=visual->renderer()->GetActiveCamera();camera->SetPosition(-3,-4,3);camera->SetFocalPoint(1.5,.5,.5);
    camera->SetViewUp(0,0,1);visual->resetCamera(false);
    const auto capture=[&](const QString& name) {
        visual->render();auto pixels=vtkSmartPointer<vtkWindowToImageFilter>::New();pixels->SetInput(visual->renderWindow());pixels->ReadFrontBufferOff();pixels->Update();
        auto png=vtkSmartPointer<vtkPNGWriter>::New();png->SetInputConnection(pixels->GetOutputPort());png->SetFileName((output+"/"+name+".png").toUtf8());png->Write();
    };
    bool materialVisible=true,boundaryVisible=true,userHidden=true;
    QJsonArray cycles;
    for(int cycle=0;cycle<2;++cycle) {
        tree->setCurrentItem(meshPage);app.processEvents();check(context->GetVisibility(),"initial cloud exit restores mesh");
        check(legacy->GetVisibility(),"cloud exit restores legacy mesh outside standard group masks");
        tree->setCurrentItem(cloud);app.processEvents();check(!context->GetVisibility(),"cloud isolates restored mesh");
        tree->setCurrentItem(meshPage);app.processEvents();
        check(context->GetVisibility(),"leaving cloud restores mesh on mesh page");
        tree->setCurrentItem(cloud);app.processEvents();
        tree->setCurrentItem(solver);app.processEvents();
        check(context->GetVisibility(),"leaving cloud restores mesh on solver page");
        check(!hidden->GetVisibility(),"cloud transition preserves deliberately hidden mesh");
        tree->setCurrentItem(geometry);app.processEvents();check(!context->GetVisibility(),"geometry masks mesh");
        tree->setCurrentItem(cloud);app.processEvents();check(!context->GetVisibility(),"cloud isolates mesh");
        tree->setCurrentItem(material);app.processEvents();
        auto* focus=visual->getProp("pick.domain.focus");
        const bool materialOk=context->GetVisibility() && context->GetProperty()->GetOpacity()>0
            && context->GetProperty()->GetOpacity()<1 && focus && focus->GetVisibility();
        materialVisible=materialVisible && materialOk;
        capture(QString("material-%1").arg(cycle));
        tree->setCurrentItem(boundary);app.processEvents();
        const bool boundaryOk=context->GetVisibility() && std::abs(context->GetProperty()->GetOpacity()-1)<1e-9;
        boundaryVisible=boundaryVisible && boundaryOk;userHidden=userHidden && !hidden->GetVisibility();
        capture(QString("boundary-%1").arg(cycle));
        cycles.append(QJsonObject{{"materialContextVisible",materialOk},{"boundaryMeshVisible",boundaryOk},{"hiddenChoicePreserved",!hidden->GetVisibility()}});
    }
    // Verify Mesh Display Control '显示网格线' checkbox end-to-end with translucent opacity and post-view hiding.
    {
        tree->setCurrentItem(meshPage);app.processEvents();
        context->GetProperty()->EdgeVisibilityOn();
        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshDisplayPanel);
        app.processEvents();
        QCheckBox* edgeCheck=nullptr;
        QSlider* opacitySlider=nullptr;
        for(QWidget* w:QApplication::allWidgets()) {
            if(auto* cb=qobject_cast<QCheckBox*>(w);cb && cb->objectName()==QStringLiteral("checkBoxShowEdges"))
                edgeCheck=cb;
            if(auto* sl=qobject_cast<QSlider*>(w);sl && sl->objectName()==QStringLiteral("visualizationOpacitySlider"))
                opacitySlider=sl;
        }
        check(edgeCheck!=nullptr && edgeCheck->text()==QStringLiteral("显示网格线"),
              "Mesh Display Control exposes checkBoxShowEdges ('显示网格线')");
        check(opacitySlider!=nullptr,"visualizationOpacitySlider exists in scene visibility test");
        check(!edgeCheck->isHidden(),"checkBoxShowEdges is visible in mesh view");

        opacitySlider->setValue(30);app.processEvents();
        check(context->GetProperty()->GetEdgeVisibility()==0 && !edgeCheck->isChecked(),
              "Translucent opacity auto-hides mesh edges and unchecks checkBoxShowEdges");

        edgeCheck->setChecked(true);app.processEvents();
        check(context->GetProperty()->GetEdgeVisibility()==1,
              "Checking checkBoxShowEdges restores mesh edges while translucent");

        opacitySlider->setValue(50);app.processEvents();
        check(context->GetProperty()->GetEdgeVisibility()==1,
              "Explicit edge visibility persists across translucent opacity drags");

        opacitySlider->setValue(100);app.processEvents();
        edgeCheck->setChecked(false);app.processEvents();
        check(context->GetProperty()->GetEdgeVisibility()==0,
              "Unchecking checkBoxShowEdges hides mesh edges when opaque");

        edgeCheck->setChecked(true);app.processEvents();
        check(context->GetProperty()->GetEdgeVisibility()==1,
              "Re-checking checkBoxShowEdges enables mesh edges when opaque");

        tree->setCurrentItem(cloud);app.processEvents();
        check(edgeCheck->isHidden(),"checkBoxShowEdges is hidden while post-processing view is active");
        tree->setCurrentItem(meshPage);app.processEvents();
        check(!edgeCheck->isHidden(),"checkBoxShowEdges reappears after leaving post-processing view");
    }
    tree->setCurrentItem(geometry);picker.resetProjectState();
    registry.registerService<MeshModuleControllerService>(originalMesh);
    registry.registerService<ProjectManagerService>(originalTree);
    QFile report(output+"/scene-visibility.json");check(report.open(QIODevice::WriteOnly),"scene report");report.write(QJsonDocument(cycles).toJson());
    std::cout<<QJsonDocument(cycles).toJson(QJsonDocument::Compact).constData()<<'\n';
    check(materialVisible && boundaryVisible && userHidden,"material transparent context / boundary mesh / hidden object visibility must survive geometry-post transitions");
}

static int layoutOverlaps(QWidget* page)
{
    int overlaps=0;
    for(auto* layout:page->findChildren<QLayout*>()) {
        QList<QWidget*> controls;
        for(int i=0;i<layout->count();++i) {
            auto* widget=layout->itemAt(i)->widget();
            if(!widget || !widget->isVisibleTo(page))continue;
            if(auto* label=qobject_cast<QLabel*>(widget);label && label->text().isEmpty())continue;
            controls.append(widget);
        }
        for(int i=0;i<controls.size();++i)
            for(int j=i+1;j<controls.size();++j) {
                const QRect a(controls[i]->mapTo(page,QPoint()),controls[i]->size());
                const QRect b(controls[j]->mapTo(page,QPoint()),controls[j]->size());
                if(a.intersects(b))++overlaps;
            }
    }
    return overlaps;
}

static void settingsLayoutAudit(QApplication& app,QWidget* frame,const QString& output)
{
    auto& registry=ServiceRegistry::instance();
    auto* tree=frame->findChild<QTreeWidget*>("projectTreeWidget");check(tree,"layout project tree");
    GeometryTestTree testTree(tree);auto* originalTree=registry.getService<ProjectManagerService>();
    registry.registerService<ProjectManagerService>(&testTree);
    SceneVisibilityMesh mesh;auto* originalMesh=registry.getService<MeshModuleControllerService>();
    registry.registerService<MeshModuleControllerService>(&mesh);
    QTemporaryDir project;check(project.isValid(),"layout temporary project");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,project.path(),"layout-test");
    PublicVariables::instance().set(PublicConstants::kMeshDimension,3,"layout-test");
    for(const QString& name:{"Base_GlobalParameter","Base_MaterialManager","Base_Solver","Base_Gemo"}) {
        auto* loader=new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/"+name+".dll");
        check(loader->load(),qPrintable(loader->errorString()));
        auto* plugin=qobject_cast<PluginInterface*>(loader->instance());check(plugin,"layout plugin");plugin->start();
    }
    registry.getService<GlobalParameterService>()->newProject();
    registry.getService<PhysicalFieldService>()->newProject();
    auto* material=registry.getService<MaterialManagerService>();material->newProject();material->addMaterialFromMenu("dagangshan_isotropic");
    registry.getService<SolverService>()->newProject();
    for(const char* action:{PublicConstants::kActionPhysicalDisplacementConstraint,PublicConstants::kActionPhysicalSeismicAndAddedMass,
        PublicConstants::kActionGeneralStaticKey,PublicConstants::kActionPhysicalBodyForce,
        PublicConstants::kActionPhysicalConcentratedForce,PublicConstants::kActionPhysicalLinearForce,
        PublicConstants::kActionPhysicalSurfaceForce,PublicConstants::kActionPhysicalTemperatureLoad,
        PublicConstants::kActionPhysicalBeamLoad,
        PublicConstants::kActionSlopeStabilityKey,PublicConstants::kActionSeepageKey,PublicConstants::kActionStressStrainKey,
        PublicConstants::kActionCaveExcavationKey})
        EventManager::instance().sendEvent(action);
    registry.getService<PreProcessingService>()->newProject();
    EventManager::instance().sendEvent(PublicConstants::kActionGeomTerrainSurface);
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessCavernTemplate);
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessSlopeTemplate);
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessEarthRockfillDam);
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessGravityDam);
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessSeepageTemplate);
    registry.getService<PostProcessingService>()->newProject();
    EventManager::instance().sendEvent(PublicConstants::kActionPostProcessNephogram);
    EventManager::instance().sendEvent(PublicConstants::kActionPostProcessContourReader);
    auto* workspace=frame->findChild<QWidget*>("settingWorkspace");check(workspace,"real settings workspace");
    auto* stack=workspace->findChild<QStackedWidget*>("projectSettingStackWidget");check(stack,"real settings stack");
    QMap<QString,ProjectNode*> pages;
    const QStringList classes{"MaterialModelWidget","MaterialEntryWidget","SolverSettingWidget","GeneralStaticWidget","StressBoundaryPage","SeepageBoundaryPage","SlopeStabilityWidget","TerrainSurfacePanel",
        "CavernTemplateDialog","SlopeTemplateDialog","EarthRockfillDamDialog","GravityDamDialog","SeepageTemplateDialog",
        "NephogramSettingWidget","PostContourReaderWidget",
        "DamAnalysisWidget","SeepageWidget","CaveExcavationWidget","GeoStressMeasurePointPage","GeoStressSideFacePage","GeoStressOuterForcePage","CaveSupportComputationPage","CaveCraneBeamAreaPage","CaveExcavationBodyPage","DisplacementConstraintWidget",
        "BodyForcePage","PointForcePage","LinearForcePage","FaceLoadPage","TemperatureLoadPage","BeamLoadPage","SeismicAndAddedMassPage"};
    for(QTreeWidgetItemIterator it(tree);*it;++it)
        if(auto* node=dynamic_cast<ProjectNode*>(*it);node && node->getPage())
            for(const auto& cls:classes)
                if((node->getPage()->inherits(cls.toUtf8()) || (cls=="TerrainSurfacePanel" && node->getPage()->getPageType()==PublicConstants::kPageGeomTerrainSurface)) &&
                   (!pages.contains(cls) || (pages[cls]->isDisabled() && !node->isDisabled())))pages.insert(cls,node);
    check(pages.size()==classes.size(),qPrintable("Missing layout pages: "+classes.join(',')));
    QJsonArray report;int totalOverlaps=0,totalWideLabels=0;
    for(const auto& cls:classes) {
        // Optional dam boundary pages are hidden/disabled in the default homogeneous
        // dam case. Inspect their real controls in this disposable fixture too.
        pages[cls]->setHidden(false);
        pages[cls]->setDisabled(false);
        auto* page=pages[cls]->getPage();tree->setCurrentItem(pages[cls]);app.processEvents();
        check(stack->currentWidget()==page->getWidget(),qPrintable("Inactive layout page: "+cls+" current="+stack->currentWidget()->metaObject()->className()+" disabled="+QString::number(pages[cls]->isDisabled())+" hidden="+QString::number(pages[cls]->isHidden())));
        if(cls=="DisplacementConstraintWidget") {
            const QList<QPair<QString,double>> values{{"xMinSpinBox",510261.375},{"xMaxSpinBox",510965.0625},
                {"yMinSpinBox",4195866.0},{"yMaxSpinBox",4196255.5},{"zMinSpinBox",2144.214599609},
                {"zMaxSpinBox",2446.555175781},{"coordToleranceSpinBox",0.0000070369}};
            for(const auto& value:values) {
                auto* spin=page->findChild<QDoubleSpinBox*>(value.first);check(spin,"survey coordinate field");spin->setValue(value.second);
            }
            app.processEvents();
        }
        if(cls=="CaveSupportComputationPage") {
            auto* creepChk=page->findChild<QCheckBox*>("checkCreepSchedule");
            check(!creepChk || !creepChk->isVisibleTo(page),"solver-ignored creep schedule must stay hidden");
            check(page->findChild<QComboBox*>("comboLiningOuterWaterMode")!=nullptr,"lining outer water mode combo present");
            check(page->findChild<QCheckBox*>("checkLiningInnerWater")!=nullptr,"lining inner water check present");
            auto* autoStageBtn=page->findChild<QPushButton*>("btnAutoStageFromLayer");
            check(autoStageBtn && autoStageBtn->isVisibleTo(page),"cavern LAYER auto-stage button present");
            auto* loadCombo=page->findChild<QComboBox*>("comboExcavationLoadMethod");
            check(loadCombo && loadCombo->currentText()==QStringLiteral("单元应力释放法")
                  && loadCombo->currentData().toString()==QStringLiteral("2"),
                  "excavation stress release defaults to element stress release method");
            auto* iterCombo=page->findChild<QComboBox*>("comboIterationMethod");
            check(iterCombo && iterCombo->currentText()==QStringLiteral("初应力法"),
                  "iteration method defaults to initial stress method");
            auto* boltCombo=page->findChild<QComboBox*>("comboBoltReleaseRatio");
            check(boltCombo && boltCombo->count()==4 && boltCombo->currentText()==QStringLiteral("40%")
                  && boltCombo->currentData().toInt()==2,
                  "bolt pre-install release ratio defaults to 40% (LOAD_JA=2)");
            auto* craneSpin=page->findChild<QDoubleSpinBox*>("spinCraneBeamReleasePercent");
            check(craneSpin && std::abs(craneSpin->value()-60.0)<1e-6 && craneSpin->suffix().contains('%'),
                  "crane beam pre-install release ratio uses percent and defaults to 60%");
            auto* rfMode=page->findChild<QComboBox*>("comboReinforcementFieldMode");
            auto* rfNotice=page->findChild<QLabel*>("labelReinforcementOverlapNotice");
            check(rfMode && rfMode->count()==3 && rfMode->currentData().toInt()==0
                  && rfMode->currentText()==QStringLiteral("不使用"),
                  "equivalent rock reinforcement defaults to disabled (不使用)");
            // 临时切到逐级开挖 + 加固 + 基于实际杆单元，验证提示联动、互斥模式与截图
            auto* endStageCombo=page->findChild<QComboBox*>("comboExcavationEndStage");
            check(endStageCombo && endStageCombo->currentData().toInt()==0
                  && endStageCombo->currentText().contains(QStringLiteral("全部开挖")),
                  "excavation end range defaults to all stages");
            auto* radioStaged=page->findChild<QRadioButton*>("radioExcavationStaged");
            auto* radioOnce=page->findChild<QRadioButton*>("radioExcavationOnce");
            auto* chkReinf=page->findChild<QCheckBox*>("chkTaskReinforced");
            auto* craneGroup=page->findChild<QGroupBox*>("groupCraneBeam");
            check(radioStaged && radioOnce && chkReinf,
                  "excavation mode radios and support task checkboxes present");
            if (radioStaged && radioOnce && chkReinf) {
                const bool prevStaged = radioStaged->isChecked();
                const bool prevReinf = chkReinf->isChecked();
                radioStaged->setChecked(true);
                chkReinf->setChecked(true);
                app.processEvents();
                check(boltCombo->isVisibleTo(page), "bolt release ratio visible for staged reinforced excavation");
                check(craneGroup && craneGroup->isVisibleTo(page), "crane beam group visible for staged excavation");
                rfMode->setCurrentIndex(1);
                app.processEvents();
                check(rfNotice && rfNotice->isVisibleTo(page), "equivalent reinforcement overlap notice visible when enabled");
                page->getWidget()->grab().save(output + "/cave-support-settings.png");
                rfMode->setCurrentIndex(0);
                // 切到一次成洞 + 加固时隐藏 5 步比例下拉框与吊车梁分组，杜绝 TASK 2 覆写 TASK 4 LOAD_JA
                radioOnce->setChecked(true);
                app.processEvents();
                check(!boltCombo->isVisibleTo(page), "bolt 5-step ratio combo hidden for once-excavation reinforced");
                check(!craneGroup || !craneGroup->isVisibleTo(page), "crane beam group hidden for once-excavation");
                radioStaged->setChecked(prevStaged);
                radioOnce->setChecked(!prevStaged);
                chkReinf->setChecked(prevReinf);
                app.processEvents();
            }
        }
        if(cls=="DamAnalysisWidget") {
            auto* ifIso=page->findChild<QComboBox*>("comboIfIso");
            check(ifIso && !ifIso->isVisibleTo(page),"single-option comboIfIso must stay hidden");
            auto* axisUp=page->findChild<QComboBox*>("comboAxisUp");
            check(axisUp && axisUp->findData(QStringLiteral("3"))<0,"invalid Z upstream axis must be excluded");
        }
        if(cls=="SlopeStabilityWidget") {
            auto* customGrav=page->findChild<QCheckBox*>("customGravityCheck");
            auto* gx=page->findChild<QLineEdit*>("gravityXEdit");
            check(customGrav && !customGrav->isChecked(),"slope customGravityCheck defaults unchecked");
            check(gx && !gx->isVisibleTo(page),"slope raw gravity edits hidden when following vertical axis");
        }
        if(cls=="GeoStressSideFacePage") {
            auto* autoBtn=page->findChild<QPushButton*>("btnAutoDetectSideFace");
            check(autoBtn && autoBtn->isVisibleTo(page),"geostress side face auto-detect button present");
            auto* heightSpin=page->findChild<QDoubleSpinBox*>("heightSpinBox");
            if (heightSpin) {
                const double prev = heightSpin->value();
                heightSpin->setValue(prev + 2500.0);
                app.processEvents();
                check(std::abs(heightSpin->value() - (prev + 2500.0)) < 1e-3,
                      "geostress side face height is not clamped by slider range");
                heightSpin->setValue(prev);
                app.processEvents();
            }
        }
        if(cls=="GeoStressOuterForcePage") {
            auto* autoBtn=page->findChild<QPushButton*>("btnAutoDetectRoof");
            check(autoBtn && autoBtn->isVisibleTo(page),"geostress roof auto-detect button present");
        }
        if(cls=="CaveExcavationWidget") {
            auto* summary=page->findChild<QLabel*>("stageSummaryLabel");
            auto* openBtn=page->findChild<QPushButton*>("openOverviewTabButton");
            check(summary && !summary->text().trimmed().isEmpty(),"cave stage summary label populated");
            check(openBtn!=nullptr,"cave open overview tab button present");
            auto* bottomTable=frame->findChild<QTableWidget*>("caveStageOverviewTable");
            auto* hideRock=frame->findChild<QCheckBox*>("checkHideSurroundingRock");
            auto* focusBtn=frame->findChild<QPushButton*>("btnFocusCaveStage");
            check(bottomTable && bottomTable->columnCount()==5 && bottomTable->rowCount()>=1,"bottom cave stage overview table populated");
            check(hideRock && !hideRock->isChecked(),"bottom cave overview hide-rock check present");
            check(focusBtn && !focusBtn->isEnabled(),"bottom cave overview focus button present");
            if (auto* panel = frame->findChild<QWidget*>("caveStageOverviewPanel")) {
                panel->grab().save(output + "/cave-overview-bottom-tab.png");
            }
        }
        if(cls=="SeismicAndAddedMassPage") {
            auto* table=page->findChild<QTableWidget*>("tableSeismic");check(table,"seismic numeric table");
            table->setRowCount(1);
            const QStringList values{"0.000000","0.250000","1000.000000","-0.125000"};
            for(int column=0;column<values.size();++column)table->setItem(0,column,new QTableWidgetItem(values[column]));
            auto* delegate=dynamic_cast<QStyledItemDelegate*>(table->itemDelegate());check(delegate,"numeric table delegate");
            check(delegate->displayText(table->item(0,1)->data(Qt::DisplayRole),table->locale())=="0.25","native numeric table has padded decimals");
        }
        if(cls=="CavernTemplateDialog" || cls=="SlopeTemplateDialog" ||
           cls=="EarthRockfillDamDialog" || cls=="GravityDamDialog" || cls=="SeepageTemplateDialog") {
            const QString advName =
                cls=="CavernTemplateDialog" ? QStringLiteral("cavernAdvancedGroup")
                : cls=="SlopeTemplateDialog" ? QStringLiteral("slopeAdvancedGroup")
                : cls=="EarthRockfillDamDialog" ? QStringLiteral("earthDamAdvancedGroup")
                : cls=="GravityDamDialog" ? QStringLiteral("gravityDamAdvancedGroup")
                : QStringLiteral("seepageAdvancedGroup");
            auto* adv=page->findChild<QGroupBox*>(advName);
            check(adv && adv->isCheckable() && !adv->isChecked(),qPrintable(cls+" advanced group defaults collapsed"));
            if(cls=="SeepageTemplateDialog") {
                auto* typeCombo=page->findChild<QComboBox*>("seepageTypeCombo");
                check(typeCombo && typeCombo->count()==3,"SeepageTemplateDialog has 3 engineering modes");
                const auto savedBefore=page->saveJson();
                for(int ti=0;ti<typeCombo->count();++ti) {
                    typeCombo->setCurrentIndex(ti);app.processEvents();
                    check(layoutOverlaps(page)==0,qPrintable("SeepageTemplateDialog zero overlaps for mode "+QString::number(ti)));
                }
                page->loadJson(savedBefore);app.processEvents();
            }
        }
        const auto state=page->saveJson();const auto originalStyle=page->styleSheet();
        QByteArray materialBefore;
        const auto materialSnapshot=[&] {
            QDir().mkpath(project.path()+QStringLiteral("/工程数据"));check(material->saveProject(),"material snapshot save");
            QFile file(QDir(project.path()).filePath(PublicConstants::kMaterialProjectFileName));
            check(file.open(QIODevice::ReadOnly),"material snapshot read");return file.readAll();
        };
        if(cls=="MaterialEntryWidget") {
            for(const char* name:{"materialInfoGroup","materialAssignmentSection","materialBasicGroup","materialAdvancedGroup"})
                check(page->findChild<QGroupBox*>(name),"material native group");
            bool foundViewPickCheck = false;
            for (auto* cb : page->findChildren<QCheckBox*>()) {
                if (cb->text().contains(QStringLiteral("启用视图点选"))) {
                    foundViewPickCheck = true;
                    check(!cb->isChecked(), "MaterialEntryWidget view-pick checkbox defaults unchecked");
                }
            }
            check(foundViewPickCheck, "MaterialEntryWidget view-pick checkbox present");
            materialBefore=materialSnapshot();
        }
        const QList<int> widths{220,260,300,380,520,260,520};
        for(int sample=0;sample<widths.size();++sample) {
            const int requested=widths[sample];const bool largeFont=sample>=5;
            if(sample==5)page->setStyleSheet(originalStyle+"\nQWidget {font-size:14pt;}");
            QWidget* child=workspace;QSplitter* splitter=nullptr;
            while(child && child->parentWidget()) {
                if(auto* candidate=qobject_cast<QSplitter*>(child->parentWidget());candidate && candidate->orientation()==Qt::Horizontal){splitter=candidate;break;}
                child=child->parentWidget();
            }
            check(splitter,"settings horizontal splitter");
            auto sizes=splitter->sizes();const int index=splitter->indexOf(child);check(index>=0,"settings splitter index");
            const int delta=sizes[index]-requested;sizes[index]=requested;
            const int neighbour=index+1<sizes.size()?index+1:0;sizes[neighbour]=std::max(1,sizes[neighbour]+delta);
            splitter->setSizes(sizes);for(int i=0;i<3;++i)app.processEvents();
            check(std::abs(workspace->width()-requested)<=4,"settings dock cannot resize to requested width");
            if(cls=="SolverSettingWidget" && !largeFont && requested>=300) {
                auto* scroll=workspace->findChild<QScrollArea*>("settingsPageScrollArea");check(scroll,"settings scroll area");
                check(scroll->horizontalScrollBar()->maximum()==0,"solver overview still needs a wide dock");
            }
            int clippedValues=0,paddedDecimals=0,decimalFields=0;
            for(auto* spin:page->findChildren<QAbstractSpinBox*>()) {
                if(!spin->isVisibleTo(page))continue;
                auto* text=spin->findChild<QLineEdit*>();if(!text)continue;
                const auto margins=text->textMargins();
                if(text->contentsRect().width()-margins.left()-margins.right()+2<text->fontMetrics().horizontalAdvance(text->text()))++clippedValues;
                if(auto* number=qobject_cast<QDoubleSpinBox*>(spin)) {
                    ++decimalFields;const QString value=number->cleanText();
                    bool numeric=false;number->locale().toDouble(value,&numeric);
                    if(numeric && value.contains(number->locale().decimalPoint()) && value.endsWith(number->locale().zeroDigit()))++paddedDecimals;
                }
            }
            check(clippedValues==0,qPrintable("Clipped numeric value in "+cls));
            check(paddedDecimals==0,qPrintable("Padded numeric values in "+cls));
            const int overlaps=layoutOverlaps(page);totalOverlaps+=overlaps;
            int wideLabels=0;
            if(cls=="DisplacementConstraintWidget")
                for(const char* name:{"labelUx","labelUy","labelUz","coordinateToleranceLabel"}) {
                    auto* label=page->findChild<QLabel*>(name);check(label,"constraint label");
                    if(label->width()>label->sizeHint().width()+2)++wideLabels;
                }
            totalWideLabels+=wideLabels;
            const auto shot=QString("%1-%2%3.png").arg(cls).arg(requested).arg(largeFont?"-large-font":"");
            check(workspace->grab().save(output+"/"+shot),"layout screenshot");
            if(cls=="MaterialEntryWidget" && sample==3) {
                auto* group=page->findChild<QGroupBox*>("materialInfoGroup");auto* combo=group->findChild<QComboBox*>();check(combo,"material model choice");
                combo->showPopup();app.processEvents();
                check(combo->view()->window()->grab().save(output+"/material-model-popup.png"),"material model popup screenshot");
                combo->hidePopup();app.processEvents();
            }
            report.append(QJsonObject{{"page",cls},{"requestedWidth",requested},{"actualWidth",workspace->width()},
                {"largeFont",largeFont},{"stackMinimumWidth",stack->minimumSizeHint().width()},{"clippedNumericValues",clippedValues},
                {"overlaps",overlaps},{"wideLabels",wideLabels},
                {"paddedDecimals",paddedDecimals},{"decimalFields",decimalFields},
                {"pageMinimumWidth",page->minimumSizeHint().width()}});
            if(cls=="SlopeStabilityWidget" && sample==5) {
                auto* mode=page->findChild<QComboBox*>("line19Combo");check(mode,"slope calculation mode");
                const int original=mode->currentIndex();
                for(int index=0;index<mode->count();++index) {
                    mode->setCurrentIndex(index);for(int tick=0;tick<4;++tick)app.processEvents();
                    check(layoutOverlaps(page)==0,"overlap after changing slope analysis mode");
                    check(workspace->grab().save(output+QString("/slope-mode-%1-narrow-large-font.png").arg(index)),"slope mode screenshot");
                }
                mode->setCurrentIndex(original);app.processEvents();
            }
        }
        page->setStyleSheet(originalStyle);app.processEvents();
        if(cls=="GeoStressSideFacePage") {
            // Populate a real 1-cell 3D box [0,10]x[0,12]x[0,8] with node_id/elem_id
            // (verticalAxis=2 -> Y max = 12). Intentionally use inverted hex winding on top/bottom
            // so exportDatFile() must correct inward face normals to strictly outward (TRAN3D).
            auto boxGrid=vtkSmartPointer<vtkUnstructuredGrid>::New();
            auto pts=vtkSmartPointer<vtkPoints>::New();
            const double coords[8][3]={{0,0,0},{10,0,0},{10,12,0},{0,12,0},{0,0,8},{10,0,8},{10,12,8},{0,12,8}};
            for(int i=0;i<8;++i)pts->InsertNextPoint(coords[i]);
            boxGrid->SetPoints(pts);
            auto nodeIds=vtkSmartPointer<vtkIntArray>::New();nodeIds->SetName("node_id");
            for(int i=0;i<8;++i)nodeIds->InsertNextValue(i+1);
            boxGrid->GetPointData()->AddArray(nodeIds);
            auto elemIds=vtkSmartPointer<vtkIntArray>::New();elemIds->SetName("elem_id");
            elemIds->InsertNextValue(1);
            boxGrid->GetCellData()->AddArray(elemIds);
            // Inverted hex vertex order (swap top and bottom rings) -> every VTK local face has inward winding
            vtkIdType invertedHex[8]={4,5,6,7,0,1,2,3};boxGrid->InsertNextCell(VTK_HEXAHEDRON,8,invertedHex);
            mesh.solid=boxGrid;
            PickManager::instance().updateStructure();
            const bool wasEnabled=page->isEnabled();
            page->setEnabled(true);
            auto* autoBtn=page->findChild<QPushButton*>("btnAutoDetectSideFace");
            auto* idirCombo=page->findChild<QComboBox*>("idirCombo");
            auto* heightSpin=page->findChild<QDoubleSpinBox*>("heightSpinBox");
            auto* statusLbl=page->findChild<QLabel*>("labelAutoDetectSideFaceStatus");
            if(autoBtn && idirCombo && heightSpin) {
                // 1) Opposite-side guard: select both -X (face 0) and +X (face 1) simultaneously
                QJsonObject bothSides=state;
                bothSides["idir"]=QStringLiteral("1");
                bothSides["height"]=QStringLiteral("12");
                bothSides["picked_faces"]=QJsonArray{qint64(PickManager::instance().packFaceKey(0,0)),
                                                     qint64(PickManager::instance().packFaceKey(0,1))};
                page->loadJson(bothSides);
                for(int tick=0;tick<3;++tick)app.processEvents();
                check(statusLbl && statusLbl->isVisibleTo(page) && statusLbl->text().contains(QStringLiteral("相对两侧")),
                      "selecting opposite +/-X sides must show inline rigid-body warning");
                bool validOpposite=true;QString oppErr;
                check(QMetaObject::invokeMethod(page,"validatePressure",Qt::DirectConnection,
                      Q_RETURN_ARG(bool,validOpposite),Q_ARG(int,2),Q_ARG(QString*,&oppErr)),
                      "invoke validatePressure on opposite sides");
                check(!validOpposite && oppErr.contains(QStringLiteral("相对两侧")),
                      "validatePressure must reject opposite +/-X sides");

                // 2) Auto-detect selects single +X side, clears warning, passes validation,
                //    and exports FA_SIDE1.DAT with strictly outward TRAN3D normal (+X) even on inverted hex!
                autoBtn->click();
                for(int tick=0;tick<4;++tick)app.processEvents();
                check(idirCombo->currentData().toString()==QStringLiteral("1"),"side face 1 auto-detect infers X direction");
                check(std::abs(heightSpin->value()-12.0)<1.0e-3,"side face auto-detect updates H from hardcoded 2000 to mesh vertical max 12");
                bool validSingle=false;QString singleErr;
                check(QMetaObject::invokeMethod(page,"validatePressure",Qt::DirectConnection,
                      Q_RETURN_ARG(bool,validSingle),Q_ARG(int,2),Q_ARG(QString*,&singleErr)),
                      "invoke validatePressure on single side");
                check(validSingle,qPrintable("single side must pass validatePressure: "+singleErr));
                bool exported=false;
                check(QMetaObject::invokeMethod(page,"exportDatFile",Qt::DirectConnection,
                      Q_RETURN_ARG(bool,exported)),"invoke exportDatFile");
                check(exported,"side face exportDatFile succeeded");
                QFile sideDat(QDir(project.path()+QStringLiteral("/工程数据/计算输入")).filePath(QStringLiteral("FA_SIDE1.DAT")));
                check(sideDat.open(QIODevice::ReadOnly|QIODevice::Text),"open exported FA_SIDE1.DAT");
                QTextStream sideStream(&sideDat);
                sideStream.readLine();sideStream.readLine();
                const QStringList rowToks=sideStream.readLine().simplified().split(QLatin1Char(' '),Qt::SkipEmptyParts);
                check(rowToks.size()>=7,"exported FA_SIDE1.DAT has face node row");
                const int j1=rowToks[3].toInt()-1,j2=rowToks[4].toInt()-1,j3=rowToks[5].toInt()-1;
                check(j1>=0&&j1<8&&j2>=0&&j2<8&&j3>=0&&j3<8,"exported node indices valid");
                const double ux=coords[j2][0]-coords[j1][0],uy=coords[j2][1]-coords[j1][1],uz=coords[j2][2]-coords[j1][2];
                const double vx=coords[j3][0]-coords[j1][0],vy=coords[j3][1]-coords[j1][1],vz=coords[j3][2]-coords[j1][2];
                const double nx=uy*vz-uz*vy;
                check(nx>0.0,"exported +X side face must have strictly outward TRAN3D normal (+X) even for inverted cell");

                check(layoutOverlaps(page)==0,"geostress side face overlap after auto-detect");
                check(workspace->grab().save(output+"/geostress-sideface-autodetect.png"),"geostress sideface screenshot");
                page->loadJson(state);app.processEvents();
            }
            page->setEnabled(wasEnabled);
            mesh.solid=vtkSmartPointer<vtkUnstructuredGrid>::New();
            PickManager::instance().updateStructure();
        }
        if(cls=="GeoStressOuterForcePage") {
            auto boxGrid=vtkSmartPointer<vtkUnstructuredGrid>::New();
            auto pts=vtkSmartPointer<vtkPoints>::New();
            const double coords[8][3]={{0,0,0},{10,0,0},{10,12,0},{0,12,0},{0,0,8},{10,0,8},{10,12,8},{0,12,8}};
            for(int i=0;i<8;++i)pts->InsertNextPoint(coords[i]);
            boxGrid->SetPoints(pts);
            vtkIdType hex[8]={0,1,2,3,4,5,6,7};boxGrid->InsertNextCell(VTK_HEXAHEDRON,8,hex);
            mesh.solid=boxGrid;
            PickManager::instance().updateStructure();
            auto* forceGroup=page->findChild<QGroupBox*>("forceGroup");
            auto* autoBtn=page->findChild<QPushButton*>("btnAutoDetectRoof");
            check(forceGroup && forceGroup->isVisibleTo(page),"geostress gravity mode shows outer forceGroup");
            if(auto* parentGeo=dynamic_cast<ProjectNode*>(pages[cls]->parent()); parentGeo && parentGeo->getPage()) {
                if(auto* modeCombo=parentGeo->getPage()->findChild<QComboBox*>("calcModeCombo")) {
                    modeCombo->setCurrentIndex(1);
                    for(int tick=0;tick<3;++tick)app.processEvents();
                    check(!forceGroup->isVisibleTo(page),"geostress regression mode hides outer forceGroup");
                    if(autoBtn) {
                        autoBtn->click();
                        for(int tick=0;tick<4;++tick)app.processEvents();
                        const auto afterDetect=page->saveJson();
                        check(afterDetect.value(QStringLiteral("picked_faces")).toArray().size()==1,"roof auto-detect selects the 1 upward top face of the 3D box");
                        check(layoutOverlaps(page)==0,"geostress roof overlap after auto-detect");
                        check(workspace->grab().save(output+"/geostress-roof-autodetect.png"),"geostress roof screenshot");
                        page->loadJson(state);app.processEvents();
                    }
                    modeCombo->setCurrentIndex(0);
                    for(int tick=0;tick<3;++tick)app.processEvents();
                    check(forceGroup->isVisibleTo(page),"returning to gravity mode restores outer forceGroup");
                }
            }
            mesh.solid=vtkSmartPointer<vtkUnstructuredGrid>::New();
            PickManager::instance().updateStructure();
        }
        if(cls=="SlopeStabilityWidget") {
            auto* customGrav=page->findChild<QCheckBox*>("customGravityCheck");
            auto* gx=page->findChild<QLineEdit*>("gravityXEdit");
            if(customGrav && gx) {
                customGrav->setChecked(true);
                for(int tick=0;tick<3;++tick)app.processEvents();
                check(gx->isVisibleTo(page),"checking customGravityCheck reveals gravityXEdit");
                check(layoutOverlaps(page)==0,"slope custom gravity overlap");
                customGrav->setChecked(false);app.processEvents();
                check(!gx->isVisibleTo(page),"unchecking customGravityCheck hides gravityXEdit again");
                page->loadJson(state);app.processEvents();
            }
        }
        if(cls=="CaveSupportComputationPage") {
            QCheckBox* liningChk=nullptr;
            for(auto* cb:page->findChildren<QCheckBox*>())
                if(cb->text().contains(QStringLiteral("衬砌内力"))) liningChk=cb;
            auto* outerCombo=page->findChild<QComboBox*>("comboLiningOuterWaterMode");
            auto* innerChk=page->findChild<QCheckBox*>("checkLiningInnerWater");
            if(liningChk && outerCombo && innerChk) {
                liningChk->setChecked(true);
                outerCombo->setCurrentIndex(outerCombo->findData(2));
                innerChk->setChecked(true);
                for(int tick=0;tick<4;++tick)app.processEvents();
                check(layoutOverlaps(page)==0,"cave support lining water controls overlap");
                check(workspace->grab().save(output+"/cave-lining-water-expanded.png"),"cave lining water screenshot");
                page->loadJson(state);app.processEvents();
            }
        }
        if(cls=="CaveExcavationWidget") {
            check(frame->grab().save(output+"/cave-overview-bottom-tab.png"),"cave overview bottom tab full window screenshot");
        }
        if(cls=="MaterialEntryWidget") {
            auto* advanced=page->findChild<QGroupBox*>("materialAdvancedGroup");advanced->setChecked(true);
            for(int tick=0;tick<4;++tick)app.processEvents();
            check(layoutOverlaps(page)==0,"material expanded groups overlap");
            check(workspace->grab().save(output+"/material-advanced-expanded.png"),"material advanced screenshot");
            advanced->setChecked(false);app.processEvents();
            check(materialSnapshot()==materialBefore,"material grouping modified saved data");
        }
        check(page->saveJson()==state,"layout changes preserve page settings");
    }
    registry.registerService<MeshModuleControllerService>(originalMesh);
    registry.registerService<ProjectManagerService>(originalTree);
    QFile file(output+"/settings-layout.json");check(file.open(QIODevice::WriteOnly),"layout report");file.write(QJsonDocument(report).toJson());
    std::cout<<"Layout pages="<<pages.size()<<" samples="<<report.size()<<'\n';
    check(totalOverlaps==0,"Overlapping controls in settings pages");
    check(totalWideLabels==0,"Constraint labels consume editor space");
}

static void realProjectChecks(QApplication& app, QWidget* frame, const QString& project, const QString& output)
{
    QFile file(QDir(project).filePath(QStringLiteral("工程数据/preprocessing.json")));
    check(file.open(QIODevice::ReadOnly),"read user geometry snapshot");
    const auto bytes=file.readAll();
    const auto saved=QJsonDocument::fromJson(bytes).object();
    const auto state=saved["geom_items"].toArray()[0].toObject()["state"].toObject();
    const auto original=state["committedDocuments"].toArray();
    const double step=state["gridSnap"].toBool() ? std::min(state["gridStep"].toDouble(1),state["gridSnapStep"].toDouble(1)) : state["gridStep"].toDouble(1);
    const double tolerance=std::max(1e-9,step*1e-6);
    std::vector<SketchDocument> documents;
    for(const auto& value:original) { SketchDocument d;d.fromJson(value.toObject());documents.push_back(d); }
    check(documents.size()>1,"actual multi-line project");
    std::vector<std::vector<SketchDocument>> groups;QString error;
    check(SketchCurveTools::splitAtNodes({documents.front()},tolerance,groups,error),"old selected-only scope reproduction");
    check(groups[0].size()==1,"selected line alone does not expose its crossings");
    std::vector<SketchDocument> references(documents.begin()+1,documents.end());
    check(SketchCurveTools::splitAtNodes({documents.front()},tolerance,groups,error,references),"actual project selected-line crossings");
    const int selectedPieces=int(groups[0].size());check(selectedPieces>1,"actual selected line split at other curves");
    double total=0;for(const auto& d:groups[0])total+=length(d);
    check(std::abs(total-length(documents.front()))<1e-7,"actual line length preserved");
    check(SketchCurveTools::splitAtNodes(documents,tolerance,groups,error),"actual full line network");
    int allPieces=0;for(const auto& group:groups)allPieces+=int(group.size());
    double originalLength=0,splitLength=0;
    for(const auto& d:documents)originalLength+=length(d);
    for(const auto& group:groups)for(const auto& d:group)splitLength+=length(d);
    check(std::abs(originalLength-splitLength)<1e-6,"actual full-network length preserved");

    // Exercise the actual plugin button on a disposable copy, including undo/redo.
    QTemporaryDir temporary;check(temporary.isValid(),"disposable project");
    QDir().mkpath(temporary.path()+QStringLiteral("/工程数据"));
    QFile copy(temporary.path()+QStringLiteral("/工程数据/preprocessing.json"));
    check(copy.open(QIODevice::WriteOnly),"temporary project write");copy.write(bytes);copy.close();
    auto* tree=frame->findChild<QTreeWidget*>("projectTreeWidget");check(tree,"actual model tree");
    auto& registry=ServiceRegistry::instance();auto* oldTree=registry.getService<ProjectManagerService>();
    GeometryTestTree testTree(tree);registry.registerService<ProjectManagerService>(&testTree);
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,temporary.path(),"ui-regression");
    auto* loader=new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/Base_Gemo.dll");
    check(loader->load(),qPrintable(loader->errorString()));
    auto* plugin=qobject_cast<PluginInterface*>(loader->instance());check(plugin,"actual geometry plugin");plugin->start();
    auto* pre=registry.getService<PreProcessingService>();check(pre && pre->loadProject(),"actual geometry project reload");
    BasePage* page=nullptr;ProjectNode* sketchNode=nullptr;
    for(QTreeWidgetItemIterator it(tree);*it;++it)
        if(auto* n=dynamic_cast<ProjectNode*>(*it);n && n->getPage() && n->getPage()->findChild<QPushButton*>("splitAtNodesButton")) { page=n->getPage();sketchNode=n;break; }
    check(page && sketchNode,"actual sketch page");testTree.setCurrentItem(sketchNode);page->applyDeferredLoadJson();app.processEvents();
    auto* table=page->findChild<QTableWidget*>("objectsTable");
    auto* split=page->findChild<QPushButton*>("splitAtNodesButton");
    auto* undo=page->findChild<QPushButton*>("undoButton");auto* redo=page->findChild<QPushButton*>("redoButton");
    check(table && split && undo && redo,"actual controls");
    const auto before=page->saveJson()["committedDocuments"].toArray();
    table->clearSelection();table->selectRow(0);app.processEvents();split->click();app.processEvents();
    const auto after=page->saveJson()["committedDocuments"].toArray();
    check(after.size()==before.size()-1+selectedPieces,"actual selected-line button split");
    for(int i=1;i<before.size();++i)check(after[i-1]==before[i],"unselected geometry unchanged");
    undo->click();check(page->saveJson()["committedDocuments"].toArray()==before,"actual undo restores geometry");
    redo->click();check(page->saveJson()["committedDocuments"].toArray()==after,"actual redo restores split");
    undo->click();table->clearSelection();app.processEvents();split->click();app.processEvents();
    std::cerr<<"Actual all-network objects="<<page->saveJson()["committedDocuments"].toArray().size()<<" expected="<<allPieces<<" tolerance="<<tolerance<<"\n";
    check(page->saveJson()["committedDocuments"].toArray().size()==allPieces,"actual no-selection full-network split");
    const auto fullResult=page->saveJson()["committedDocuments"].toArray();
    split->click();app.processEvents();
    check(page->saveJson()["committedDocuments"].toArray()==fullResult,"repeat split does not create extra fragments");
    QJsonObject report{{"inputObjects",int(documents.size())},{"selectedLinePieces",selectedPieces},{"allOutputObjects",allPieces},{"actualButtonUndoRedo",true}};
    QFile evidence(output+"/actual-project-intersections.json");check(evidence.open(QIODevice::WriteOnly),"write check evidence");evidence.write(QJsonDocument(report).toJson());
    check(frame->grab().save(output+"/actual-project-window.png"),"actual project screenshot");
    registry.registerService<ProjectManagerService>(oldTree);
    std::cout<<"Actual project: "<<documents.size()<<" objects; selected line -> "<<selectedPieces<<" pieces; all -> "<<allPieces<<" objects; actual button and undo/redo passed\n";
}

static void waitPostReady(QApplication& app,QObject* page)
{
    QElapsedTimer timeout;timeout.start();app.processEvents();
    while(page->property("post.preparation.pending").toBool() && timeout.elapsed()<60000) {
        app.processEvents(QEventLoop::AllEvents,10);QThread::msleep(1);
    }
    check(!page->property("post.preparation.pending").toBool(),"background preparation completed");
}

static void cloudLightingChecks(QApplication& app, QWidget* frame, VisualWidgetService* visual,
                                PostDisplayControlWidget* controls,const QString& output)
{
    QTemporaryDir project;check(project.isValid(),"cloud temporary project");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,project.path(),"cloud-test");
    postSceneStyle()=PostSceneStyle{};postContourStyle().enabled=false;postFieldDisplayStyles().clear();
    visual->clearAll(false);
    auto* tree=frame->findChild<QTreeWidget*>("projectTreeWidget");check(tree,"cloud tree");
    auto& registry=ServiceRegistry::instance();auto* previousTree=registry.getService<ProjectManagerService>();
    GeometryTestTree testTree(tree);registry.registerService<ProjectManagerService>(&testTree);
    auto* post=ServiceRegistry::instance().getService<PostProcessingService>();check(post,"post service");post->newProject();
    const int originalLights=visual->renderer()->GetLights()->GetNumberOfItems();
    const bool originalAutomaticLights=visual->renderer()->GetAutomaticLightCreation();
    const int originalSamples=visual->renderWindow()->GetMultiSamples();
    const bool originalFxaa=visual->renderer()->GetUseFXAA();
    auto originalFxaaOptions=vtkSmartPointer<vtkFXAAOptions>(visual->renderer()->GetFXAAOptions());
    EventManager::instance().sendEvent(PublicConstants::kActionPostProcessNephogram);
    BasePage* page=nullptr;
    for(QTreeWidgetItemIterator it(tree);*it;++it)
        if(auto* n=dynamic_cast<ProjectNode*>(*it);n && n->getPage()
           && n->getPage()->getPageType()==PublicConstants::kPagePostProcessNephogram)page=n->getPage();
    check(page,"actual cloud page");page->beforeLoad();
    auto data=vtkSmartPointer<vtkUnstructuredGrid>::New();auto points=vtkSmartPointer<vtkPoints>::New();
    points->SetDataTypeToDouble();auto scalar=vtkSmartPointer<vtkDoubleArray>::New();scalar->SetName("SXX(MPa)");
    for(int z=0;z<4;++z)for(int y=0;y<3;++y)for(int x=0;x<7;++x) {
        points->InsertNextPoint(510000.+x*10,3440000.+y*10,200.+z*10);
        scalar->InsertNextValue(x/6.0);
    }
    data->SetPoints(points);data->GetPointData()->AddArray(scalar);
    const auto id=[](int x,int y,int z)->vtkIdType{return (z*3+y)*7+x;};
    for(int x=0;x<6;++x)for(int y=0;y<2;++y)for(int z=0;z<1+x/2;++z) {
        vtkIdType ids[8]={id(x,y,z),id(x+1,y,z),id(x+1,y+1,z),id(x,y+1,z),
                         id(x,y,z+1),id(x+1,y,z+1),id(x+1,y+1,z+1),id(x,y+1,z+1)};
        data->InsertNextCell(VTK_HEXAHEDRON,8,ids);
    }
    const auto path=project.filePath("stress.vtu").toUtf8();
    auto writer=vtkSmartPointer<vtkXMLUnstructuredGridWriter>::New();writer->SetInputData(data);writer->SetFileName(path);
    check(writer->Write(),"write cloud fixture");
    auto* steps=page->findChild<QComboBox*>("stepComboBox");check(steps,"cloud file selector");
    {QSignalBlocker blocker(steps);steps->clear();steps->addItem("stress",QString::fromUtf8(path));}
    check(QMetaObject::invokeMethod(page,"on_stepComboBox_currentIndexChanged",Q_ARG(int,0)),"load actual cloud");waitPostReady(app,page);
    auto* actor=vtkActor::SafeDownCast(visual->getProp(postActorId(page->getUuid(),"surface")));
    check(actor && actor->GetMapper(),"cloud surface actor");
    auto* property=actor->GetProperty();
    check(property->GetLighting() && property->GetAmbient()==0 && property->GetDiffuse()==1
          && property->GetSpecular()==0 && property->GetInterpolation()==VTK_GOURAUD,"ParaView surface defaults");
    check(visual->renderer()->GetLights()->GetNumberOfItems()==5,"native five-light kit enabled");
    check(visual->renderWindow()->GetMultiSamples()==0 && visual->renderer()->GetUseFXAA(),"ParaView postprocessing antialiasing mode");
    check(std::abs(visual->renderer()->GetFXAAOptions()->GetHardContrastThreshold()-.045)<1e-6,"ParaView FXAA edge threshold");
    check(!visual->getProp(postActorId(page->getUuid(),"surface-outline")),"default cloud skips feature edge pipeline");
    auto source=vtkSmartPointer<vtkDataSet>(vtkDataSet::SafeDownCast(actor->GetMapper()->GetInputDataObject(0,0)));
    const auto time=source->GetMTime();
    auto* interactionMapper=actor->GetMapper();
    for(int i=0;i<3;++i)visual->interactor()->InvokeEvent(vtkCommand::InteractionEvent);
    check(actor->GetMapper()==interactionMapper && interactionMapper->GetInputDataObject(0,0)==source,
          "dragging preserves full mapper and geometry");
    visual->interactor()->InvokeEvent(vtkCommand::EndInteractionEvent);
    check(actor->GetMapper()==interactionMapper && source->GetMTime()==time,"ending drag does not swap geometry");
    auto* camera=visual->renderer()->GetActiveCamera();
    camera->SetPosition(510110.,3439900.,285.);camera->SetFocalPoint(510030.,3440010.,215.);camera->SetViewUp(0,0,1);
    visual->renderer()->ResetCamera();visual->renderer()->ResetCameraClippingRange();
    const auto capture=[&](const QString& name,int scale=1){
        visual->render();app.processEvents();auto image=vtkSmartPointer<vtkWindowToImageFilter>::New();
        image->SetInput(visual->renderWindow());image->SetScale(scale);image->ReadFrontBufferOff();image->Update();
        auto png=vtkSmartPointer<vtkPNGWriter>::New();const auto filename=(output+"/"+name+".png").toUtf8();
        png->SetFileName(filename);png->SetInputConnection(image->GetOutputPort());png->Write();
    };
    property->LightingOff();capture("cloud-before-unlit");property->LightingOn();capture("cloud-paraview");
    // Use the controls owned by the production DLL: its inline display state is
    // distinct from the standalone test executable's copy on Windows.
    QCheckBox* outline=nullptr;
    for(auto* widget:QApplication::allWidgets())
        if(auto* candidate=qobject_cast<QCheckBox*>(widget);candidate && candidate->objectName()=="postSurfaceOutline"
           && (!controls || !controls->isAncestorOf(candidate)))outline=candidate;
    check(outline && !outline->isVisible() && !outline->isEnabled() && !outline->isChecked(),"surface outline is hidden and disabled");
    outline->setChecked(true);
    check(!outline->isChecked() && !visual->getProp(postActorId(page->getUuid(),"surface-outline")),"outline cannot be re-enabled through stale controls");
    capture("cloud-fixed-defaults");
    check(actor->GetMapper()->GetInputDataObject(0,0)==source && source->GetMTime()==time,"native display changes preserve result grid");
    QWidget* productionControls=outline;
    while(productionControls && !productionControls->inherits("PostDisplayControlWidget"))
        productionControls=productionControls->parentWidget();
    check(productionControls,"production display controls");
    check(!productionControls->findChild<QSpinBox*>("postGridLineStrength"),"obsolete mesh intensity control removed");
    auto* shading=productionControls->findChild<QComboBox*>("postSurfaceInterpolation");
    auto* coloring=productionControls->findChild<QCheckBox*>("postScalarInterpolation");
    auto* displayMode=productionControls->findChild<QComboBox*>("displayModeComboBox");
    auto* mapper=vtkDataSetMapper::SafeDownCast(actor->GetMapper());
    check(shading && coloring && displayMode && mapper && coloring->isChecked(),"separate cloud interpolation controls");
    check(!shading->isVisible() && !coloring->isVisible(),"advanced interpolation options are outside the user interface");
    check(property->GetInterpolation()==VTK_GOURAUD && mapper->GetInterpolateScalarsBeforeMapping(),"production cloud retains fixed rendering defaults");
    shading->setCurrentIndex(shading->findData(0));
    check(property->GetInterpolation()==VTK_FLAT && mapper->GetInterpolateScalarsBeforeMapping(),"flat lighting preserves scalar interpolation");
    coloring->setChecked(false);
    check(property->GetInterpolation()==VTK_FLAT && !mapper->GetInterpolateScalarsBeforeMapping(),"scalar interpolation controlled independently");
    shading->setCurrentIndex(shading->findData(1));coloring->setChecked(true);
    displayMode->setCurrentIndex(displayMode->findData(1));
    check(property->GetEdgeVisibility() && property->GetLineWidth()==1.0
          && !visual->getProp(postActorId(page->getUuid(),"surface-outline")),"surface with edges uses native property only");
    const double* edgeColor=property->GetEdgeColor();
    check(edgeColor[0]==0 && edgeColor[1]==0 && edgeColor[2]==0 && property->GetOpacity()==1,
          "production mesh edges are black and leave the surface opaque");
    capture("cloud-native-black-edges");
    auto* edgeWidth=productionControls->findChild<QDoubleSpinBox*>("postMeshEdgeWidth");
    auto* edgeOpacity=productionControls->findChild<QSpinBox*>("postMeshEdgeOpacity");
    check(edgeWidth && edgeOpacity && edgeWidth->isVisibleTo(productionControls) && edgeOpacity->isVisibleTo(productionControls),"edge width and opacity controls available");
    const QString sourceId=postActorId(page->getUuid(),"surface"),edgeId=PostMeshEdges::actorId(sourceId);
    const auto surfaceTime=mapper->GetInput()->GetMTime();
    edgeWidth->setValue(3);edgeOpacity->setValue(40);
    auto* meshEdges=vtkActor::SafeDownCast(visual->getProp(edgeId));
    check(meshEdges && meshEdges->GetProperty()->GetLineWidth()==3 && meshEdges->GetProperty()->GetOpacity()==.4 && property->GetOpacity()==1,
          "native independent edge opacity leaves cloud surface opaque");
    auto* edgeMapper=vtkDataSetMapper::SafeDownCast(meshEdges->GetMapper());
    check(edgeMapper && edgeMapper->GetInputConnection(0,0)==mapper->GetInputConnection(0,0),"production edges share display input");
    const auto edgeMapperTime=edgeMapper->GetMTime();
    edgeOpacity->setValue(50);edgeWidth->setValue(2);
    check(visual->getProp(edgeId)==meshEdges && edgeMapper->GetMTime()==edgeMapperTime && mapper->GetInput()->GetMTime()==surfaceTime,
          "edge appearance changes reuse actors and immutable surface geometry");
    capture("cloud-edge-opacity-50-width-2");
    visual->setGroupVisible("post",false,false);check(!actor->GetVisibility() && !meshEdges->GetVisibility(),"post group hides both layers");
    visual->setGroupVisible("post",true,false);check(actor->GetVisibility() && meshEdges->GetVisibility(),"post group restores both layers");
    visual->setVisible(sourceId,false,false);visual->setGroupVisible("post",false,false);visual->setGroupVisible("post",true,false);
    check(!actor->GetVisibility() && !meshEdges->GetVisibility(),"hidden source remains hidden after group changes");
    visual->setVisible(sourceId,true,false);
    edgeOpacity->setValue(0);check(!visual->getProp(edgeId) && !property->GetEdgeVisibility() && property->GetOpacity()==1,"zero edge opacity hides only edges");
    capture("cloud-edge-opacity-0");
    edgeOpacity->setValue(100);check(!visual->getProp(edgeId) && property->GetEdgeVisibility(),"opaque edges use native single actor");
    capture("cloud-edge-opacity-100-width-2");edgeWidth->setValue(1);
    displayMode->setCurrentIndex(displayMode->findData(2));
    check(property->GetRepresentation()==VTK_WIREFRAME,"native wireframe mode");
    displayMode->setCurrentIndex(displayMode->findData(0));
    check(property->GetRepresentation()==VTK_SURFACE && !property->GetEdgeVisibility() && property->GetSpecular()==0,"surface mode restores no-edge no-highlight cloud");
    auto* computeNormals=productionControls->findChild<QCheckBox*>("postComputePointNormals");
    auto* splitEdges=productionControls->findChild<QCheckBox*>("postSplitSharpEdges");
    auto* featureAngle=productionControls->findChild<QDoubleSpinBox*>("postNormalsFeatureAngle");
    check(computeNormals && splitEdges && featureAngle && !computeNormals->isChecked()
          && splitEdges->isChecked() && featureAngle->value()==30,"ParaView surface normal controls");
    check(!computeNormals->isVisible() && !splitEdges->isVisible() && !featureAngle->isVisible(),"normal options are outside the user interface");
    computeNormals->setChecked(true);waitPostReady(app,page);
    auto* normalSurface=vtkPolyData::SafeDownCast(mapper->GetInput());
    check(normalSurface && normalSurface->GetPointData()->GetNormals(),"missing point normals computed on native external surface");
    check(normalSurface->GetPointData()->GetArray("vtkOriginalPointIds")
          && normalSurface->GetCellData()->GetArray("vtkOriginalCellIds"),"native extraction retains original identifiers");
    const auto normalTime=normalSurface->GetMTime();
    auto* normals=normalSurface->GetPointData()->GetNormals();
    for(vtkIdType p=0;p<normalSurface->GetNumberOfPoints();++p) {
        double n[3];normals->GetTuple(p,n);
        check(std::max({std::abs(n[0]),std::abs(n[1]),std::abs(n[2])})>.999,"thirty-degree splitting preserves ninety-degree corners");
    }
    outline->setChecked(true);check(!visual->getProp(postActorId(page->getUuid(),"surface-outline")),"feature edges stay disabled with normal display input");
    outline->setChecked(false);coloring->setChecked(false);coloring->setChecked(true);
    check(mapper->GetInput()==normalSurface && normalSurface->GetMTime()==normalTime,"color changes reuse native normal output");
    const auto splitPointCount=normalSurface->GetNumberOfPoints();
    splitEdges->setChecked(false);waitPostReady(app,page);
    check(vtkPolyData::SafeDownCast(mapper->GetInput())->GetNumberOfPoints()<splitPointCount,"turning off splitting shares corner normals");
    splitEdges->setChecked(true);waitPostReady(app,page);
    auto* thresholdValue=productionControls->findChild<QDoubleSpinBox*>("postThresholdValue");
    auto* thresholdEnabled=productionControls->findChild<QCheckBox*>("postThresholdEnabled");
    check(thresholdValue && thresholdEnabled,"production threshold controls");
    thresholdValue->setValue(.5);QMetaObject::invokeMethod(thresholdValue,"editingFinished");thresholdEnabled->setChecked(true);waitPostReady(app,page);
    auto* below=vtkActor::SafeDownCast(visual->getProp(postActorId(page->getUuid(),"threshold-below")));
    check(below && below->GetProperty()->GetLighting() && below->GetProperty()->GetAmbient()==0 && below->GetProperty()->GetDiffuse()==1,
          "transparent threshold region uses same lighting");
    check(visual->renderer()->GetUseDepthPeeling() && visual->renderer()->GetMaximumNumberOfPeels()==4
          && visual->renderer()->GetOcclusionRatio()==0,"ParaView transparent rendering settings");
    check(vtkPolyData::SafeDownCast(below->GetMapper()->GetInputDataObject(0,0))->GetPointData()->GetNormals(),"threshold transparent region computes native normals");
    thresholdEnabled->setChecked(false);computeNormals->setChecked(false);waitPostReady(app,page);
    check(mapper->GetInput()->GetNumberOfCells()==source->GetNumberOfCells()
          && source->GetMTime()==time && !mapper->GetInput()->GetPointData()->GetNormals(),"turning normals off restores full faceted surface without modifying its previous output");

    // A coarse curved surface exposes faceting without generated point normals.
    auto sphere=vtkSmartPointer<vtkSphereSource>::New();sphere->SetCenter(510030,3440010,220);
    sphere->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
    sphere->SetRadius(20);sphere->SetThetaResolution(20);sphere->SetPhiResolution(14);sphere->Update();
    auto sphereSurface=vtkSmartPointer<vtkPolyData>::New();sphereSurface->ShallowCopy(sphere->GetOutput());
    sphereSurface->GetPointData()->SetNormals(nullptr);
    auto curveScalars=vtkSmartPointer<vtkDoubleArray>::New();curveScalars->SetName("SXX(MPa)");
    for(vtkIdType i=0;i<sphereSurface->GetNumberOfPoints();++i) {
        double point[3];sphereSurface->GetPoint(i,point);curveScalars->InsertNextValue((point[0]-510010)/40);
    }
    sphereSurface->GetPointData()->AddArray(curveScalars);
    auto append=vtkSmartPointer<vtkAppendFilter>::New();append->AddInputData(sphereSurface);append->Update();
    const auto curvedPath=project.filePath("curved.vtu").toUtf8();writer->SetFileName(curvedPath);writer->SetInputData(append->GetOutput());
    check(writer->Write(),"curved normal fixture");
    {QSignalBlocker blocker(steps);steps->clear();steps->addItem("curved",QString::fromUtf8(curvedPath));}
    check(QMetaObject::invokeMethod(page,"on_stepComboBox_currentIndexChanged",Q_ARG(int,0)),"load curved surface");waitPostReady(app,page);
    steps->addItem("stress",QString::fromUtf8(path));steps->setCurrentIndex(1);waitPostReady(app,page);
    check(mapper->GetInput()->GetNumberOfCells()==source->GetNumberOfCells(),"file selector automatically updates result geometry");
    steps->setCurrentIndex(0);waitPostReady(app,page);
    check(mapper->GetInput()->GetNumberOfCells()==sphereSurface->GetNumberOfCells(),"file selector automatically restores curved result");
    camera->SetPosition(510095,3439920,270);camera->SetFocalPoint(510030,3440010,220);
    visual->renderer()->ResetCamera();visual->renderer()->ResetCameraClippingRange();capture("cloud-curved-faceted");
    auto curvedSource=vtkSmartPointer<vtkDataSet>(mapper->GetInput());const auto curvedTime=curvedSource->GetMTime();
    const auto curvedVolume=PostTecplotUtils::readGrid(QString::fromUtf8(curvedPath));
    computeNormals->setChecked(true);waitPostReady(app,page);capture("cloud-curved-point-normals");
    auto* curvedNormals=mapper->GetInput()->GetPointData()->GetNormals();
    auto* originalPoints=mapper->GetInput()->GetPointData()->GetArray("vtkOriginalPointIds");
    auto* mappedScalars=mapper->GetInput()->GetPointData()->GetArray("SXX(MPa)");
    check(curvedNormals && originalPoints && mappedScalars,"curved surface normals and scalar mapping");
    for(vtkIdType i=0;i<curvedNormals->GetNumberOfTuples();++i) {
        const auto original=static_cast<vtkIdType>(originalPoints->GetComponent(i,0));
        check(mappedScalars->GetComponent(i,0)==curvedVolume->GetPointData()->GetArray("SXX(MPa)")->GetComponent(original,0),"normal splitting preserves scalar values");
    }
    const auto cachedTime=mapper->GetInput()->GetMTime();
    shading->setCurrentIndex(shading->findData(0));shading->setCurrentIndex(shading->findData(1));
    check(mapper->GetInput()->GetMTime()==cachedTime && curvedSource->GetMTime()==curvedTime,"lighting reuses normals without modifying source");
    computeNormals->setChecked(false);waitPostReady(app,page);
    check(mapper->GetInput()==curvedSource && !curvedSource->GetPointData()->GetNormals(),"native normal computation is display-only");
    const QString actualResult=app.arguments().value(3);
    if(!actualResult.isEmpty()) {
        const QFileInfo before(actualResult);
        {QSignalBlocker blocker(steps);steps->clear();steps->addItem("actual",actualResult);}
        QElapsedTimer loadTimer;loadTimer.start();
        qint64 lastTick=0,maxEventGap=0;int ticks=0;QTimer heartbeat;
        QObject::connect(&heartbeat,&QTimer::timeout,[&]{const auto now=loadTimer.elapsed();maxEventGap=std::max(maxEventGap,now-lastTick);lastTick=now;++ticks;});
        heartbeat.start(5);
        check(QMetaObject::invokeMethod(page,"on_stepComboBox_currentIndexChanged",Q_ARG(int,0)),"load actual result read-only");
        const auto loadSubmissionMs=loadTimer.elapsed();waitPostReady(app,page);heartbeat.stop();
        const auto loadReadyMs=loadTimer.elapsed();
        check(ticks>2,"UI heartbeat continues while real result prepares");
        auto* fields=page->findChild<QComboBox*>("scalarComboBox");
        if(fields->count()>1) {
            fields->setCurrentIndex((fields->currentIndex()+1)%fields->count());waitPostReady(app,page);
            check(QString::fromUtf8(mapper->GetArrayName())==ResultDisplayNames::internalName(fields),
                  "field selector automatically updates scalar mapping");
        }
        const int displacement=ResultDisplayNames::findInternalName(fields,"UH(cm)");
        if(displacement>=0)fields->setCurrentIndex(displacement);
        auto actualSource=vtkSmartPointer<vtkDataSet>(mapper->GetInput());const auto actualTime=actualSource->GetMTime();
        visual->renderer()->ResetCamera();visual->renderer()->ResetCameraClippingRange();capture("actual-result-faceted",3);
        QElapsedTimer normalTimer;normalTimer.start();computeNormals->setChecked(true);
        const auto submissionElapsed=normalTimer.elapsed();waitPostReady(app,page);
        const auto elapsed=normalTimer.elapsed();capture("actual-result-point-normals",3);
        auto* actualSurface=vtkPolyData::SafeDownCast(mapper->GetInput());
        check(actualSurface && actualSurface->GetPointData()->GetNormals(),"actual result missing normals generated");
        check(actualSurface->GetPointData()->GetArray("node_id"),"actual node identifiers retained");
        check(actualSource->GetMTime()==actualTime,"actual result grid unchanged by normal computation");
        const QFileInfo after(actualResult);
        check(before.size()==after.size() && before.lastModified()==after.lastModified(),"actual result file unchanged");
        std::cout<<"Actual result: cells="<<actualSource->GetNumberOfCells()<<" surface="<<actualSurface->GetNumberOfCells()
                 <<" normalDisplayUpdateMs="<<elapsed<<'\n';
        auto* fullMapper=actor->GetMapper();const auto fullTime=actualSurface->GetMTime();
        const QString selectedArray=QString::fromUtf8(fullMapper->GetArrayName());
        const int selectedAssociation=fullMapper->GetScalarMode();
        QElapsedTimer interactionTimer;interactionTimer.start();
        for(int i=0;i<20;++i) {
            visual->interactor()->InvokeEvent(vtkCommand::InteractionEvent);
            check(actor->GetMapper()==fullMapper && mapper->GetInput()==actualSurface,
                  "every interaction frame uses the same complete surface and mapper");
            check(QString::fromUtf8(fullMapper->GetArrayName())==selectedArray
                  && fullMapper->GetScalarMode()==selectedAssociation,"interaction preserves selected field and association");
            camera->Azimuth(1);visual->renderer()->ResetCameraClippingRange();visual->render();
            vtkOpenGLRenderWindow::SafeDownCast(visual->renderWindow())->WaitForCompletion();
        }
        const double fullFrameMs=interactionTimer.nsecsElapsed()/20.0/1e6;
        visual->interactor()->InvokeEvent(vtkCommand::EndInteractionEvent);
        check(actor->GetMapper()==fullMapper && mapper->GetInput()==actualSurface && actualSurface->GetMTime()==fullTime,
              "end interaction keeps identical full-resolution geometry");
        displayMode->setCurrentIndex(displayMode->findData(1));
        visual->interactor()->InvokeEvent(vtkCommand::InteractionEvent);
        check(actor->GetMapper()==fullMapper && mapper->GetInput()==actualSurface,"explicit mesh display retains exact grid");
        displayMode->setCurrentIndex(displayMode->findData(0));
        QJsonObject timings{{"loadSubmissionMs",loadSubmissionMs},{"loadReadyMs",loadReadyMs},
            {"uiHeartbeatTicks",ticks},{"uiMaxEventGapMs",maxEventGap},{"normalSubmissionMs",submissionElapsed},
            {"normalReadyMs",elapsed},{"fullSurfaceCells",actualSurface->GetNumberOfCells()},
            {"fullInteractionFrameMs",fullFrameMs},{"interactionUsesFullGeometry",true}};
        QFile performanceFile(output+"/performance.json");check(performanceFile.open(QIODevice::WriteOnly),"performance evidence");
        performanceFile.write(QJsonDocument(timings).toJson());performanceFile.close();
        std::cout<<QJsonDocument(timings).toJson(QJsonDocument::Compact).constData()<<'\n';
        if(app.arguments().value(4)==QLatin1String("--audit-surface")) {
            const auto volumePath=(output+"/audit-input.vtu").toUtf8();
            writer->SetFileName(volumePath);writer->SetInputData(PostTecplotUtils::readGrid(actualResult));
            check(writer->Write(),"export identical audit input");
            auto surfaceWriter=vtkSmartPointer<vtkXMLPolyDataWriter>::New();
            const auto surfacePath=(output+"/audit-current-surface.vtp").toUtf8();
            surfaceWriter->SetFileName(surfacePath);surfaceWriter->SetInputData(actualSurface);
            check(surfaceWriter->Write(),"export current audit surface");
            // Compare appearance in neutral gray, independently of color-map choice.
            const auto vectorJson=[](const double* p){return QJsonArray{p[0],p[1],p[2]};};
            auto* renderer=visual->renderer();auto* window=visual->renderWindow();
            QJsonObject renderState{{"position",vectorJson(camera->GetPosition())},
                {"focalPoint",vectorJson(camera->GetFocalPoint())},{"viewUp",vectorJson(camera->GetViewUp())},
                {"clippingRange",QJsonArray{camera->GetClippingRange()[0],camera->GetClippingRange()[1]}},
                {"parallelProjection",camera->GetParallelProjection()!=0},{"parallelScale",camera->GetParallelScale()},
                {"viewAngle",camera->GetViewAngle()},{"viewSize",QJsonArray{window->GetSize()[0],window->GetSize()[1]}},
                {"multiSamples",window->GetMultiSamples()},{"fxaa",renderer->GetUseFXAA()},
                {"ambient",property->GetAmbient()},{"diffuse",property->GetDiffuse()},{"specular",property->GetSpecular()}};
            QFile renderFile(output+"/audit-render-state.json");check(renderFile.open(QIODevice::WriteOnly),"render state export");
            renderFile.write(QJsonDocument(renderState).toJson());renderFile.close();
            const bool oldGradient=renderer->GetGradientBackground();double oldBackground[3];renderer->GetBackground(oldBackground);
            renderer->GradientBackgroundOff();renderer->SetBackground(.92,.92,.92);
            visual->showScalarBar(false,false);mapper->ScalarVisibilityOff();property->SetColor(.65,.65,.65);
            mapper->SetInputData(actualSource);capture("appearance-current-faceted",3);
            mapper->SetInputData(actualSurface);capture("appearance-current-smooth",3);
            camera->Azimuth(35);renderer->ResetCameraClippingRange();capture("appearance-current-smooth-rotated",3);
            renderState["rotatedPosition"]=vectorJson(camera->GetPosition());
            renderState["rotatedFocalPoint"]=vectorJson(camera->GetFocalPoint());
            renderState["rotatedViewUp"]=vectorJson(camera->GetViewUp());
            renderState["rotatedClippingRange"]=QJsonArray{camera->GetClippingRange()[0],camera->GetClippingRange()[1]};
            check(renderFile.open(QIODevice::WriteOnly|QIODevice::Truncate),"rotated render state export");
            renderFile.write(QJsonDocument(renderState).toJson());renderFile.close();
            property->EdgeVisibilityOn();property->SetEdgeColor(0,0,0);property->SetLineWidth(1);
            capture("appearance-current-edges",3);property->EdgeVisibilityOff();
            visual->setOpacity(postActorId(page->getUuid(),"surface"),.5,false);
            capture("appearance-current-transparent",3);
            renderState["transparentDepthPeeling"]=renderer->GetLastRenderingUsedDepthPeeling()!=0;
            check(renderFile.open(QIODevice::WriteOnly|QIODevice::Truncate),"transparent render state export");
            renderFile.write(QJsonDocument(renderState).toJson());renderFile.close();
            visual->setOpacity(postActorId(page->getUuid(),"surface"),1.0,false);
            renderer->SetGradientBackground(oldGradient);renderer->SetBackground(oldBackground);
        }
    }
    page->beforeUnload();
    check(visual->renderer()->GetLights()->GetNumberOfItems()==originalLights
          && (visual->renderer()->GetAutomaticLightCreation()!=0)==originalAutomaticLights,"post exit restores original lights");
    check(visual->renderWindow()->GetMultiSamples()==originalSamples && visual->renderer()->GetUseFXAA()==originalFxaa
          && visual->renderer()->GetFXAAOptions()==originalFxaaOptions,"post exit restores original antialiasing");
    registry.registerService<ProjectManagerService>(previousTree);
    std::cout<<"Cloud: ParaView surface defaults and light kit, independent interpolation controls, native representations and optional edges, survey-coordinate rotation and unchanged data passed\n";
}

static void meshPreviewChecks(QApplication& app, QWidget* frame, VisualWidgetService* visual)
{
    auto& registry = ServiceRegistry::instance();
    auto* tree = frame->findChild<QTreeWidget*>("projectTreeWidget");
    check(tree, "preview project tree");
    GeometryTestTree testTree(tree);
    auto* previousTree = registry.getService<ProjectManagerService>();
    registry.registerService<ProjectManagerService>(&testTree);
    QTemporaryDir project;
    check(project.isValid(), "preview temporary project");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey, project.path(), "preview-test");
    for (const QString& name : {"Base_Gemo", "Base_Mesh"}) {
        auto* loader = new QPluginLoader(QCoreApplication::applicationDirPath() + "/plugins/" + name + ".dll");
        check(loader->load(), qPrintable(loader->errorString()));
        auto* plugin = qobject_cast<PluginInterface*>(loader->instance());
        check(plugin, "preview plugin");
        plugin->start();
    }
    auto* geometry = registry.getService<PreProcessingService>();
    auto* mesh = registry.getService<MeshModuleControllerService>();
    geometry->newProject();
    mesh->newProject();
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessCylinder);
    auto* cylinder = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(cylinder && cylinder->getPage(), "preview cylinder page");
    cylinder->getPage()->loadJson({{"height", 12}, {"radius", 4}, {"x", 0}, {"y", 0}, {"z", 0}});
    auto* generate = cylinder->getPage()->findChild<QPushButton*>("generateButton");
    check(generate, "preview cylinder creation");
    generate->click();

    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshPartition);
    auto* partition = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(partition && partition->getPage(), "partition page");
    auto* global = dynamic_cast<ProjectNode*>(partition->parent());
    check(global && global->getPage() && !global->getPage()->isVisible(), "global page hidden");
    auto* preview = partition->getPage()->findChild<QPushButton*>("previewAutoDecomposeBtn");
    check(preview && preview->isVisible(), "partition preview button");
    check(preview->text() == QStringLiteral("自动生成方案"), "partition button renamed to auto generate plan");
    check(!global->getPage()->findChild<QPushButton*>("previewAutomaticMeshPlan"), "global page omits duplicate preview button");
    check(!global->getPage()->findChild<QWidget*>("meshAutomaticPlanHost"), "global page omits embedded plan host");
    check(!global->getPage()->findChild<QPushButton*>("automaticDecomposeOptions"), "global page omits redundant decompose options button");
    check(!global->getPage()->findChild<QPushButton*>("autoGroupDomainsButton"), "global page omits redundant auto-group button");
    auto* cancelGlobalBtn = global->getPage()->findChild<QPushButton*>("cancelMeshGeneration");
    check(cancelGlobalBtn != nullptr, "global cancel button present");
    const QString overlay = QStringLiteral("mesh.auto.preview.") + global->getUuid();
    const auto visiblePlan = [](QWidget* origin) -> QWidget* {
        for (auto* panel : origin->findChildren<QWidget*>("automaticMeshPlanResult")) {
            auto* table = panel->findChild<QTableWidget*>("automaticMeshPlanTable");
            if (panel->isVisible() && table && table->isVisible() && table->rowCount() > 0)
                return panel;
        }
        return nullptr;
    };
    const auto waitFor = [&](auto predicate) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && timer.elapsed() < 5000) {
            app.processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        return predicate();
    };
    app.processEvents();
    check(!visiblePlan(partition->getPage()), "entering partition does not auto-compute plan");
    preview->click();
    check(waitFor([&] { return visiblePlan(partition->getPage()); }), "plan shown on partition page");
    check(tree->currentItem() == partition, "preview preserves active settings page");
    auto* panel = visiblePlan(partition->getPage());
    check(!panel->findChild<QPushButton*>("automaticPlanAutoGroup"), "plan panel omits redundant auto-group button");
    auto* table = panel->findChild<QTableWidget*>("automaticMeshPlanTable");
    check(table && table->rowCount() == 5 && table->currentRow() >= 0, "five O-Grid blocks shown");
    check(visual->getProp(overlay) && visual->getProp(overlay)->GetVisibility(), "partition lines visible");
    int verifiedControls = 0;
    for (auto* box : panel->findChildren<QCheckBox*>()) {
        if (box->text() == QStringLiteral("边界线")) {
            box->setChecked(false);
            check(!visual->getProp(overlay)->GetVisibility(), "hide partition lines");
            box->setChecked(true);
            check(visual->getProp(overlay)->GetVisibility(), "show partition lines again");
            ++verifiedControls;
        }
        if (box->text() == QStringLiteral("切分面")) {
            const QString faceOverlay = overlay + QStringLiteral(".faces");
            check(visual->getProp(faceOverlay) && visual->getProp(faceOverlay)->GetVisibility(),
                  "partition faces visible");
            box->setChecked(false);
            check(!visual->getProp(faceOverlay)->GetVisibility(), "hide partition faces");
            box->setChecked(true);
            check(visual->getProp(faceOverlay)->GetVisibility(), "show partition faces again");
            ++verifiedControls;
        }
    }
    auto* onlyBlocked = panel->findChild<QCheckBox*>("automaticPlanOnlyBlocked");
    check(onlyBlocked && !onlyBlocked->isEnabled(), "no blocked rows in the O-Grid plan");
    check(verifiedControls == 2, "line and face controls present");
    tree->setCurrentItem(global);
    check(!visiblePlan(partition->getPage()), "leave partition clears its panel");
    check(!visiblePlan(global->getPage()), "global page stays free of plan panel");
    check(waitFor([&] { return !cancelGlobalBtn->isEnabled(); }), "mesh task released after page switch");

    tree->setCurrentItem(partition);
    auto* partitionTabs = partition->getPage()->findChild<QTabWidget*>();
    check(partitionTabs && partitionTabs->count() == 2, "partition modes");
    partitionTabs->setCurrentIndex(1);
    QPushButton* manualPreview = nullptr;
    for (auto* button : partitionTabs->currentWidget()->findChildren<QPushButton*>())
        if (button->text() == QStringLiteral("预览手动分块")) manualPreview = button;
    check(manualPreview && manualPreview->isVisible(), "manual preview button");
    manualPreview->click();
    bool showsMissingCut = false;
    for (auto* label : partitionTabs->currentWidget()->findChildren<QLabel*>())
        showsMissingCut |= label->isVisible() && label->text().contains(QStringLiteral("请先添加并启用切面"));
    check(showsMissingCut, "manual preview explains missing cuts");
    partitionTabs->setCurrentIndex(0);
    preview->click();
    tree->setCurrentItem(global);
    check(waitFor([&] { return !cancelGlobalBtn->isEnabled(); }), "pending preview ends after page switch");
    check(!visiblePlan(partition->getPage()), "late result stays hidden on the inactive page");
    check(!visiblePlan(global->getPage()), "late result never appears on global page");

    tree->setCurrentItem(cylinder);
    check(!visual->getProp(overlay) && !visual->getProp(overlay + QStringLiteral(".faces")),
          "leaving the plan removes preview geometry");
    check(waitFor([&] { return !cancelGlobalBtn->isEnabled(); }), "preview task released after close");
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshSweep);
    auto* sweep = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(sweep && sweep->getPage() && sweep != global, "sweep settings page");
    QPushButton* sweepPreview = nullptr;
    for (auto* button : sweep->getPage()->findChildren<QPushButton*>())
        if (button->isVisible() && button->text() == QStringLiteral("预览方案")) sweepPreview = button;
    check(sweepPreview, "sweep preview button");
    sweepPreview->click();
    check(waitFor([&] { return visiblePlan(sweep->getPage()); }), "plan shown on sweep page");
    tree->setCurrentItem(cylinder);
    check(!visual->getProp(overlay) && !visual->getProp(overlay + QStringLiteral(".faces")),
          "leaving the sweep plan removes preview geometry");

    // Exercise the real incremental action after saving and restoring the mesh.
    auto* controller = dynamic_cast<QObject*>(mesh);
    check(controller && QMetaObject::invokeMethod(controller, "addSmeshSubmesh", Qt::DirectConnection,
                                                  Q_ARG(int, 3), Q_ARG(QString, global->getUuid())),
          "create an incremental volume node");
    auto* volume = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(volume && volume->getPage() && volume->parent() == global, "incremental volume settings");
    const QString volumeUuid = volume->getUuid();
    auto settings = volume->getPage()->saveJson();
    const int cylinderId = geometry->listEntityIds(3).value(0).toInt();
    check(cylinderId > 0, "cylinder solid id");
    settings["entity_ids"] = QJsonArray{cylinderId};
    volume->getPage()->loadJson(settings);
    auto* generateAll = volume->getPage()->findChild<QPushButton*>("computeSubmesh");
    check(generateAll, "whole mesh generation button");
    generateAll->click();
    check(waitFor([&] { return mesh->getVtkUnstructuredGrid() && !cancelGlobalBtn->isEnabled(); }),
          "generate baseline mesh");
    check(QDir().mkpath(QFileInfo(QDir(project.path()).filePath(PublicConstants::kMeshProjectFileName)).absolutePath()),
          "create mesh storage directory");
    check(mesh->saveProject() && mesh->loadProject(), "restore baseline mesh and domain settings");
    volume = testTree.findNodeByUuid(volumeUuid);
    check(volume && volume->getPage(), "restored domain node");
    global = dynamic_cast<ProjectNode*>(volume->parent());
    check(global && global->getPage(), "restored global settings");
    auto* cancelMesh = global->getPage()->findChild<QPushButton*>("cancelMeshGeneration");
    auto* incremental = volume->getPage()->findChild<QPushButton*>("computeSingleDomainSubmesh");
    check(cancelMesh && incremental, "restored incremental controls");
    tree->setCurrentItem(volume);
    auto beforeIncremental = mesh->getVtkUnstructuredGrid();
    check(beforeIncremental && beforeIncremental->GetFieldData()->GetAbstractArray("SmeshGeometryStamp"),
          "restore generated mesh geometry identity");
    incremental->click();
    check(waitFor([&] { return !cancelMesh->isEnabled() && mesh->getVtkUnstructuredGrid() != beforeIncremental; }),
          "incremental generation succeeds after reopening the mesh");

    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessBox);
    auto* box = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(box && box->getPage(), "second geometry page");
    box->getPage()->loadJson({{"length", 5}, {"width", 5}, {"height", 5}, {"x", 50}, {"y", 0}, {"z", 0}});
    auto* generateBox = box->getPage()->findChild<QPushButton*>("generateButton");
    check(generateBox, "second geometry creation button");
    generateBox->click();
    check(geometry->listEntityIds(3).size() == 2, "mesh geometry has changed");
    tree->setCurrentItem(volume);
    const auto retainedGrid = mesh->getVtkUnstructuredGrid();
    incremental->click();
    check(cancelMesh->isEnabled(), "incremental job began on changed geometry");
    check(waitFor([&] { return !cancelMesh->isEnabled(); }), "changed-geometry incremental job ended");
    check(mesh->getVtkUnstructuredGrid() == retainedGrid, "geometry mismatch preserves the existing mesh");
    bool explainsMismatch = false;
    for (auto* label : volume->getPage()->findChildren<QLabel*>())
        explainsMismatch |= label->isVisible() && label->text().contains(QStringLiteral("原网格已保留"));
    check(explainsMismatch, "incremental page explains geometry mismatch");

    // Fresh heterogeneous multi-solid project: GlobalMeshing auto-creates 辅助分块 + feature domain
    // submeshes without stealing selection, and auto-displays block preview without clicking Preview.
    mesh->newProject();
    geometry->newProject();
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessCylinder);
    auto* cyl2 = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(cyl2 && cyl2->getPage(), "heterogeneous cylinder page");
    cyl2->getPage()->loadJson({{"height", 10}, {"radius", 3}, {"x", 0}, {"y", 0}, {"z", 0}});
    cyl2->getPage()->findChild<QPushButton*>("generateButton")->click();
    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessBox);
    auto* box2 = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(box2 && box2->getPage(), "heterogeneous box page");
    box2->getPage()->loadJson({{"length", 6}, {"width", 6}, {"height", 6}, {"x", 20}, {"y", 0}, {"z", 0}});
    box2->getPage()->findChild<QPushButton*>("generateButton")->click();
    check(geometry->listEntityIds(3).size() == 2, "heterogeneous 2-solid geometry ready");

    EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshGlobal);
    auto* autoGlobal = dynamic_cast<ProjectNode*>(tree->currentItem());
    check(autoGlobal && autoGlobal->data(0, ProjectNode::RoleKind) == QStringLiteral("GlobalMeshing"),
          "opening GlobalMeshing keeps selection on GlobalMeshing");
    check(autoGlobal->getChildren().isEmpty(),
          "opening GlobalMeshing does not auto-create scheme child nodes");
    auto* createSchemeBtn = autoGlobal->getPage()->findChild<QPushButton*>(QStringLiteral("createAutoMeshScheme"));
    auto* generateGlobalBtn = autoGlobal->getPage()->findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* cancelAutoGlobalBtn = autoGlobal->getPage()->findChild<QPushButton*>(QStringLiteral("cancelMeshGeneration"));
    auto* globalFineness = autoGlobal->getPage()->findChild<QComboBox*>(QStringLiteral("smeshFineness"));
    auto* schemeHintLabel = autoGlobal->getPage()->findChild<QLabel*>(QStringLiteral("meshSchemeHintLabel"));
    check(createSchemeBtn != nullptr && generateGlobalBtn != nullptr &&
          createSchemeBtn->isEnabled() && cancelAutoGlobalBtn != nullptr && schemeHintLabel != nullptr,
          "create scheme button, generate button, and scheme hint present");
    check(createSchemeBtn->text() == QStringLiteral("生成方案"),
          "before scheme creation button shows 生成方案");
    check(schemeHintLabel->isVisible(),
          "multi-solid GlobalMeshing without scheme displays non-blocking scheme hint");
    check(globalFineness != nullptr && globalFineness->count() == 10, "GlobalMeshing fineness combo has 9 presets + custom");
    check(!autoGlobal->getPage()->findChild<QSlider*>(QStringLiteral("smeshFinenessSlider")), "fineness slider removed");
    globalFineness->setCurrentIndex(globalFineness->findData(5));
    app.processEvents();
    check(autoGlobal->getChildren().isEmpty(),
          "changing coarseness before scheme creation does not auto-create nodes");
    globalFineness->setCurrentIndex(globalFineness->findData(4)); // 标准
    app.processEvents();

    createSchemeBtn->click();
    app.processEvents();
    check(!cancelAutoGlobalBtn->isEnabled(), "create scheme does not launch mesh generation");
    check(createSchemeBtn->text() == QStringLiteral("重新生成方案"),
          "after scheme creation button switches to 重新生成方案");
    check(!schemeHintLabel->isVisible(),
          "scheme hint hides once scheme nodes exist");
    bool hasPartitionChild = false;
    int autoVolumeChildren = 0;
    for (auto* ch : autoGlobal->getChildren()) {
        const QString k = ch->data(0, ProjectNode::RoleKind).toString();
        if (k == QStringLiteral("SmeshPartition")) hasPartitionChild = true;
        if (k == QStringLiteral("SmeshVolumeSubmesh") && ch->getPage() &&
            ch->getPage()->saveJson().value(QStringLiteral("auto_generated")).toBool())
            ++autoVolumeChildren;
    }
    check(hasPartitionChild, "clicking create scheme creates SmeshPartition node");
    check(autoVolumeChildren >= 2, "clicking create scheme creates feature domain submesh nodes");
    app.processEvents();
    check(!visiblePlan(autoGlobal->getPage()),
          "GlobalMeshing does not auto-display or embed a plan panel");

    QList<ProjectNode*> autoSubNodes;
    for (auto* ch : autoGlobal->getChildren()) {
        if (ch->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("SmeshVolumeSubmesh") &&
            ch->getPage() && ch->getPage()->saveJson().value(QStringLiteral("auto_generated")).toBool())
            autoSubNodes.push_back(ch);
    }
    check(autoSubNodes.size() >= 2, "collect initial auto submesh nodes");
    const QString keptUuid0 = autoSubNodes[0]->getUuid();
    const QString keptUuid1 = autoSubNodes[1]->getUuid();
    const double initialMax0 = autoSubNodes[0]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble();
    const double initialMax1 = autoSubNodes[1]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble();

    auto* advContainer = autoGlobal->getPage()->findChild<QWidget*>(QStringLiteral("meshAdvancedContainer"));
    auto* autoPartitionChk = autoGlobal->getPage()->findChild<QCheckBox*>(QStringLiteral("globalAutoPartition"));
    auto* tetFallbackChk = autoGlobal->getPage()->findChild<QCheckBox*>(QStringLiteral("allowAutomaticTetFallback"));
    check(advContainer && autoPartitionChk && tetFallbackChk &&
          advContainer->isAncestorOf(autoPartitionChk) && advContainer->isAncestorOf(tetFallbackChk) &&
          autoPartitionChk->isChecked() && tetFallbackChk->isChecked(),
          "shared topology and tet fallback moved into advanced container and enabled by default");

    // Changing global coarseness must NOT silently overwrite existing scheme domain sizes.
    globalFineness->setCurrentIndex(globalFineness->findData(5)); // 较细
    app.processEvents();
    globalFineness->setCurrentIndex(globalFineness->findData(8)); // 极细
    app.processEvents();
    check(autoSubNodes[0]->getUuid() == keptUuid0 && autoSubNodes[1]->getUuid() == keptUuid1,
          "switching coarseness preserves scheme domain UUIDs in-place");
    check(std::abs(autoSubNodes[1]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble() - initialMax1) < 1e-6,
          "switching global coarseness never silently overwrites existing scheme domain size");
    Q_UNUSED(initialMax0);

    // Manually editing one domain marks only that domain while leaving others untouched.
    auto* manualMaxSpin = autoSubNodes[0]->getPage()->findChild<QDoubleSpinBox*>(QStringLiteral("submeshMaxSize"));
    auto* autoStateLabel = autoSubNodes[0]->getPage()->findChild<QLabel*>(QStringLiteral("submeshAutoStateLabel"));
    auto* restoreAutoBtn = autoSubNodes[0]->getPage()->findChild<QPushButton*>(QStringLiteral("submeshRestoreAuto"));
    check(manualMaxSpin != nullptr && autoStateLabel != nullptr && restoreAutoBtn != nullptr,
          "auto submesh max spinbox and auto-linkage controls present");
    check(autoStateLabel->text().contains(QStringLiteral("方案预设")) && !restoreAutoBtn->isEnabled(),
          "fresh auto submesh displays scheme preset status and disables restore button");
    const double lockedManualMax = 3.21;
    manualMaxSpin->setValue(lockedManualMax);
    app.processEvents();
    check(!autoSubNodes[0]->getPage()->saveJson().value(QStringLiteral("auto_generated")).toBool(),
          "manual edit marks only edited domain as protected");
    check(autoStateLabel->text().contains(QStringLiteral("已手动修改")) && restoreAutoBtn->isEnabled(),
          "manual edit displays protected status and enables restore button");

    globalFineness->setCurrentIndex(globalFineness->findData(0)); // 极粗
    app.processEvents();
    check(std::abs(autoSubNodes[0]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble() - lockedManualMax) < 1e-6,
          "manually edited domain size stays protected across global coarseness changes");
    check(std::abs(autoSubNodes[1]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble() - initialMax1) < 1e-6,
          "existing untouched scheme domain also stays independent across global coarseness changes");

    // Clicking "重新生成方案" with manual edits asks the user; choosing "仅更新未修改的自动节点" preserves manual edits.
    QTimer::singleShot(0, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            for (auto* btn : box->buttons()) {
                if (btn->text().contains(QStringLiteral("仅更新未修改"))) {
                    btn->click();
                    return;
                }
            }
        }
    });
    createSchemeBtn->click();
    app.processEvents();
    check(std::abs(autoSubNodes[0]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble() - lockedManualMax) < 1e-6,
          "regenerating scheme keeping manual edits preserves lockedManualMax");
    const double coarseMax1 = autoSubNodes[1]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble();
    check(coarseMax1 > initialMax1 && autoSubNodes[1]->getUuid() == keptUuid1,
          "regenerating scheme updates remaining preset node to new 极粗 tier and preserves UUID");

    // Clicking "恢复方案默认" on domain 0 updates ONLY domain 0 without touching domain 1.
    globalFineness->setCurrentIndex(globalFineness->findData(6)); // 细
    app.processEvents();
    restoreAutoBtn->click();
    app.processEvents();
    check(autoSubNodes[0]->getUuid() == keptUuid0 &&
          autoSubNodes[0]->getPage()->saveJson().value(QStringLiteral("auto_generated")).toBool(),
          "clicking restore auto re-enables scheme preset status and preserves UUID");
    check(std::abs(autoSubNodes[0]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble() - lockedManualMax) > 1e-4,
          "clicking restore auto immediately resyncs domain 0 size to current global coarseness");
    check(std::abs(autoSubNodes[1]->getPage()->saveJson().value(QStringLiteral("max_size")).toDouble() - coarseMax1) < 1e-6,
          "clicking restore auto on domain 0 does not alter domain 1");
    check(autoStateLabel->text().contains(QStringLiteral("方案预设")) && !restoreAutoBtn->isEnabled(),
          "restored domain displays scheme preset status again");

    ProjectNode* partChild = nullptr;
    for (auto* ch : autoGlobal->getChildren()) {
        if (ch->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("SmeshPartition")) {
            partChild = ch;
            break;
        }
    }
    check(partChild != nullptr, "partition node exists");
    check(QMetaObject::invokeMethod(controller, "removeSmeshNode", Qt::DirectConnection,
                                    Q_ARG(QString, partChild->getUuid())),
          "delete SmeshPartition node");
    app.processEvents();
    auto findPartitionNode = [&]() -> ProjectNode* {
        for (auto* ch : autoGlobal->getChildren())
            if (ch->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("SmeshPartition"))
                return ch;
        return nullptr;
    };
    check(findPartitionNode() == nullptr, "SmeshPartition node completely deleted");
    check(autoGlobal->getPage()->saveJson().value(QStringLiteral("auto_decompose_strategies")).toInt(-1) == 0,
          "deleting SmeshPartition clears auto decompose strategies");

    tree->setCurrentItem(cyl2);
    app.processEvents();
    tree->setCurrentItem(autoGlobal);
    app.processEvents();
    globalFineness->setCurrentIndex(globalFineness->findData(4));
    app.processEvents();
    check(findPartitionNode() == nullptr, "deleted SmeshPartition never auto-reappears on entry or tier switch");

    for (auto* ch : autoGlobal->getChildren()) {
        check(QMetaObject::invokeMethod(controller, "removeSmeshNode", Qt::DirectConnection,
                                        Q_ARG(QString, ch->getUuid())),
              "delete remaining child node");
    }
    app.processEvents();
    check(autoGlobal->getChildren().isEmpty(), "all child nodes deleted cleanly");
    check(createSchemeBtn->text() == QStringLiteral("生成方案") && schemeHintLabel->isVisible(),
          "deleting all scheme nodes switches button back to 生成方案 and shows hint");
    tree->setCurrentItem(cyl2);
    app.processEvents();
    tree->setCurrentItem(autoGlobal);
    app.processEvents();
    globalFineness->setCurrentIndex(globalFineness->findData(6));
    app.processEvents();
    check(autoGlobal->getChildren().isEmpty(),
          "entering GlobalMeshing or switching coarseness never recreates deleted scheme nodes");

    // Clicking 生成网格 when tree is empty must NEVER auto-create SmeshPartition or domain scheme nodes.
    generateGlobalBtn->click();
    app.processEvents();
    check(autoGlobal->getChildren().isEmpty(),
          "clicking generateButton never auto-creates or resurrects scheme nodes");
    if (cancelAutoGlobalBtn->isEnabled())
        cancelAutoGlobalBtn->click();
    QElapsedTimer waitMeshDone;
    waitMeshDone.start();
    while (!createSchemeBtn->isEnabled() && waitMeshDone.elapsed() < 15000) {
        app.processEvents();
        QThread::msleep(20);
    }
    check(createSchemeBtn->isEnabled(), "mesh worker stopped cleanly after test generate");
    check(autoGlobal->getChildren().isEmpty(),
          "after generate completes with empty tree, children remain empty");

    createSchemeBtn->click();
    app.processEvents();
    check(findPartitionNode() != nullptr && autoGlobal->getChildren().size() >= 3,
          "clicking create scheme recreates SmeshPartition and domain nodes on demand");
    check(autoGlobal->getPage()->saveJson().value(QStringLiteral("auto_decompose_strategies")).toInt(0) == 63,
          "recreating SmeshPartition restores default auto decompose strategies");

    // 2D geometry auto-detects dimension=2 + default quad-dominant (elemType=2), and switches back to 3D on solids.
    {
        mesh->newProject();
        geometry->newProject();
        EventManager::instance().sendEvent(PublicConstants::kActionGeomCreatePlanarRect);
        auto* rectNode = dynamic_cast<ProjectNode*>(tree->currentItem());
        check(rectNode && rectNode->getPage(), "rectangle page for 2d check");
        rectNode->getPage()->loadJson({{"length", 10}, {"width", 10}, {"x", 0}, {"y", 0}, {"z", 0}});
        rectNode->getPage()->findChild<QPushButton*>(QStringLiteral("generateButton"))->click();
        app.processEvents();
        check(geometry->listEntityIds(3).isEmpty() && geometry->listEntityIds(2).size() == 1,
              "pure 2d geometry loaded (0 solids, 1 face)");

        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshGlobal);
        auto* global2d = dynamic_cast<ProjectNode*>(tree->currentItem());
        check(global2d && global2d->getPage() &&
                  global2d->data(0, ProjectNode::RoleKind) == QStringLiteral("GlobalMeshing"),
              "open GlobalMeshing on 2d geometry");
        auto* cmbDim = global2d->getPage()->findChild<QComboBox*>(QStringLiteral("cmbDim"));
        auto* cmbElem = global2d->getPage()->findChild<QComboBox*>(QStringLiteral("cmbElemType"));
        auto* genBtn2d = global2d->getPage()->findChild<QPushButton*>(QStringLiteral("generateButton"));
        check(cmbDim && cmbElem && genBtn2d, "2d GlobalMeshing controls present");
        check(cmbDim->currentData().toInt() == 2, "pure 2d geometry auto-selects 2D surface meshing");
        check(cmbElem->currentData().toInt() == 2, "2D surface meshing defaults to quad-dominant");
        check(genBtn2d->isEnabled(), "2D generateButton is enabled immediately after auto-detection");

        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessBox);
        auto* box3d = dynamic_cast<ProjectNode*>(tree->currentItem());
        check(box3d && box3d->getPage(), "box page for 3d re-detection");
        box3d->getPage()->loadJson({{"length", 6}, {"width", 6}, {"height", 6}, {"x", 20}, {"y", 0}, {"z", 0}});
        box3d->getPage()->findChild<QPushButton*>(QStringLiteral("generateButton"))->click();
        app.processEvents();
        check(!geometry->listEntityIds(3).isEmpty(), "3d solid added");

        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessMeshGlobal);
        app.processEvents();
        check(cmbDim->currentData().toInt() == 3, "adding 3d solid auto-switches back to 3D volume meshing");
        check(cmbElem->currentData().toInt() == 3, "auto-switched 3D resets to 4-node tetrahedra");

        const int idx2d = cmbDim->findData(2);
        cmbDim->setCurrentIndex(idx2d);
        emit cmbDim->activated(idx2d);
        app.processEvents();
        check(cmbDim->currentData().toInt() == 2 && cmbElem->currentData().toInt() == 2,
              "manual switch to 2D defaults to quad-dominant");
        tree->setCurrentItem(box3d);
        app.processEvents();
        tree->setCurrentItem(global2d);
        app.processEvents();
        check(cmbDim->currentData().toInt() == 2 && cmbElem->currentData().toInt() == 2,
              "explicit user 2D choice on 3D solid is preserved across page reloads");

        // Explicit Sew feature UI check: open SewDialog on a surface node, apply, and verify persistence & consumption.
        tree->setCurrentItem(rectNode);
        app.processEvents();
        EventManager::instance().sendEvent(PublicConstants::kActionGeomAddSew);
        auto* sewNode = dynamic_cast<ProjectNode*>(tree->currentItem());
        check(sewNode && sewNode->getPage() &&
                  sewNode->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("Sew"),
              "kActionGeomAddSew creates Sew node and page");
        auto* sewList = sewNode->getPage()->findChild<QListWidget*>(QStringLiteral("sewSourceList"));
        auto* sewApply = sewNode->getPage()->findChild<QPushButton*>(QStringLiteral("applyButton"));
        auto* sewStatus = sewNode->getPage()->findChild<QLabel*>(QStringLiteral("sewStatusLabel"));
        check(sewList && sewList->count() == 1 && sewApply && sewApply->isEnabled(),
              "SewDialog pre-populates selected surface node");
        sewApply->click();
        app.processEvents();
        check(sewStatus && sewStatus->text().contains(QStringLiteral("输入 1 个")),
              "SewDialog apply displays topology result summary");
        const QJsonObject savedSew = sewNode->getPage()->saveJson();
        check(savedSew.value(QStringLiteral("sourceUuids")).toArray().size() == 1 &&
                  savedSew.value(QStringLiteral("createSolid")).toBool() &&
                  savedSew.value(QStringLiteral("autoTolerance")).toBool(),
              "SewDialog saveJson persists parameters");
        check(rectNode->data(0, ProjectNode::RoleDimmed).toBool(),
              "SewDialog consumes input surface node on apply");
    }

    registry.registerService<ProjectManagerService>(previousTree);
    std::cout << "Mesh preview and incremental replacement checks passed\n";
}

static void integrationChecks(QApplication& app, const QString& output, const QString& project)
{
    check(StyleManager::applyTheme(app,"blue"),"deep blue resources");
    app.setWindowIcon(QIcon(":/resources/icon.ico"));
    auto& registry=ServiceRegistry::instance();
    // Actual plugins and the same service wiring as the application launcher.
    for (const QString& name : {"Base_UiFrame", "Base_Visualization", "Base_ProjectManager", "Base_Output", "Base_PhysicalField", "Base_PostProcessing"})
    {
        auto* loader=new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/"+name+".dll");
        check(loader->load(),qPrintable(loader->errorString()));
        auto* plugin=qobject_cast<PluginInterface*>(loader->instance());check(plugin,"plugin interface");plugin->start();
    }
    auto* frameService=registry.getService<UiFrameService>();
    auto* frame=dynamic_cast<QWidget*>(frameService);
    auto* visual=registry.getService<VisualWidgetService>();
    check(frame && visual,"actual main frame and visualization");
    if(project==QLatin1String("--material-tensile")) {
        auto* tree=frame->findChild<QTreeWidget*>("projectTreeWidget");check(tree,"tensile project tree");
        materialTensileStrengthChecks(tree);return;
    }
    if(project==QLatin1String("--mesh-domains")) {
        auto* tree=frame->findChild<QTreeWidget*>("projectTreeWidget");check(tree,"domain project tree");
        meshDomainRebuildChecks(tree,visual);return;
    }
    if (project == QLatin1String("--mesh-preview")) {
        frame->resize(1400, 900);
        frame->show();
        app.processEvents();
        meshPreviewChecks(app, frame, visual);
        frame->hide();
        return;
    }
    if(project==QLatin1String("--layout-audit")) {
        frame->resize(1500,950);frame->show();app.processEvents();QDir().mkpath(output);
        settingsLayoutAudit(app,frame,output);frame->hide();return;
    }
    if(project==QLatin1String("--scene-visibility")) {
        frame->resize(1400,900);frame->show();app.processEvents();QDir().mkpath(output);
        sceneVisibilityChecks(app,frame,visual,output);frame->hide();return;
    }
    if(project==QLatin1String("--cloud")) {
        frame->resize(1400,900);frame->show();app.processEvents();QDir().mkpath(output);
        cloudLightingChecks(app,frame,visual,nullptr,output);frame->hide();return;
    }
    auto* badge=frame->findChild<QFrame*>("powerChinaBrandingBadge");
    check(badge,"top branding");
    auto* ribbon=frame->findChild<QWidget*>("geoCaeRibbonBar");
    auto* toolbar=frame->findChild<QWidget*>("visualizationViewToolbar");
    auto* viewport=badge->parentWidget();
    check(ribbon && toolbar && viewport && viewport->inherits("QVTKOpenGLNativeWidget") &&
          !toolbar->isAncestorOf(badge) && !ribbon->isAncestorOf(badge),"branding is inside VTK canvas, outside all toolbars");
    check(!frame->windowIcon().isNull(),"native window icon");
    check(!toolbar->findChild<QToolButton*>("clipPlaneButton"),"clip button removed from visualization toolbar");
    for (const auto* act : toolbar->findChildren<QAction*>())
        check(act->text() != QStringLiteral("动态焦点"), "dynamic pivot action removed from visualization toolbar");
    bool modulesOrdered=false;
    for(auto* tabs:ribbon->findChildren<QTabBar*>()) {
        QStringList names;for(int i=0;i<tabs->count();++i)names.append(tabs->tabText(i));
        const int seepage=names.indexOf(QStringLiteral("渗流"));
        // Modeling tabs precede the independent analysis modules in the current ribbon.
        if(names.indexOf(QStringLiteral("几何"))==0 && seepage>0 &&
           names.indexOf(QStringLiteral("土石坝"))==seepage+1 &&
           names.indexOf(QStringLiteral("洞室"))==seepage+2 &&
           names.indexOf(QStringLiteral("边坡"))==seepage+3)modulesOrdered=true;
    }
    check(modulesOrdered,"modeling tabs followed by independent analysis modules");
    auto* controls=new PostDisplayControlWidget(visual);
    frameService->addWidget(controls,QStringLiteral("结果显示"));
    auto source=grid();const auto pieces=splitPostThreshold(source,"S",true,.25);
    auto lut=vtkSmartPointer<vtkLookupTable>::New();applyStandardPostLookupTable(lut,-1,1);
    for(const auto& g : {pieces.retained,pieces.below})
    {
        auto mapper=vtkSmartPointer<vtkDataSetMapper>::New();mapper->SetInputData(g);
        mapper->SetScalarModeToUsePointFieldData();mapper->SelectColorArray("S");mapper->SetLookupTable(lut);mapper->SetScalarRange(-1,1);
        auto actor=vtkSmartPointer<vtkActor>::New();actor->SetMapper(mapper);actor->GetProperty()->LightingOff();
        actor->GetProperty()->SetOpacity(g==pieces.below ? .2 : 1.0);
        check(visual->addProp(g==pieces.below?"post.test.threshold-below":"post.test.surface",actor,"post","阈值云图",false,false),"actual display registry");
    }
    visual->setLookupTable(lut,false,false);visual->setScalarBarTitle(QStringLiteral("σ_xx（MPa）"),false);
    publishPostDisplayContext("S",-1,1,true,true,true,true);
    postFieldDisplayStyle("S").thresholdEnabled=true;postFieldDisplayStyle("S").threshold=.25;controls->syncFromState();
    frame->resize(1600,950);frame->show();
    for(int i=0;i<5;++i)app.processEvents();
    // 验证全局透明度：降低整体透明度时自动隐藏网格黑线，但高亮/预览对象不受全局透明度衰减，且 focusBounds 可精准聚焦目标包围盒。
    {
        auto surfActor = vtkSmartPointer<vtkActor>::New();
        surfActor->GetProperty()->SetOpacity(1.0);
        surfActor->GetProperty()->EdgeVisibilityOn();
        auto hlActor = vtkSmartPointer<vtkActor>::New();
        hlActor->GetProperty()->SetOpacity(1.0);
        check(visual->addProp(QStringLiteral("mesh.imported.surface"), surfActor,
                              QStringLiteral("网格"), QStringLiteral("测试网格"), false, false),
              "add synthetic mesh surface for opacity check");
        check(visual->addProp(QStringLiteral("cave.stage.overview.excavation"), hlActor,
                              QStringLiteral("cave.stage.overview"), QStringLiteral("测试开挖高亮"), false, false),
              "add synthetic cave highlight for opacity check");
        QSlider* opacitySlider = nullptr;
        for (QWidget* w : QApplication::allWidgets())
        {
            if (auto* s = qobject_cast<QSlider*>(w);
                s && s->objectName() == QStringLiteral("visualizationOpacitySlider"))
            {
                opacitySlider = s;
                break;
            }
        }
        check(opacitySlider != nullptr, "visualizationOpacitySlider exists");
        opacitySlider->setValue(30);
        app.processEvents();
        check(std::abs(surfActor->GetProperty()->GetOpacity() - 0.30) < 1e-3,
              "mesh.imported.surface scales with global opacity");
        check(surfActor->GetProperty()->GetEdgeVisibility() == 0,
              "mesh.imported.surface hides black wireframe edges when translucent");
        check(std::abs(hlActor->GetProperty()->GetOpacity() - 1.0) < 1e-3,
              "cave.stage.overview highlight stays 100% opaque regardless of global opacity");
        // Verify explicit mesh edge override persists across translucent opacity drags.
        surfActor->GetProperty()->EdgeVisibilityOn();
        EventManager::instance().sendEvent(
            QStringLiteral("mesh.display.edges.changed"),
            QVariantMap{{QStringLiteral("visible"), true},
                        {QStringLiteral("userExplicit"), true}});
        opacitySlider->setValue(50);
        app.processEvents();
        check(surfActor->GetProperty()->GetEdgeVisibility() == 1,
              "explicit mesh edge override persists across translucent opacity drags");
        opacitySlider->setValue(100);
        app.processEvents();
        check(std::abs(surfActor->GetProperty()->GetOpacity() - 1.0) < 1e-3,
              "mesh.imported.surface restores full opacity at 100%");
        check(surfActor->GetProperty()->GetEdgeVisibility() == 1,
              "mesh.imported.surface restores wireframe edges at 100%");

        const double targetBounds[6] = {10.0, 30.0, 20.0, 40.0, 5.0, 15.0};
        visual->focusBounds(targetBounds, 1.45, false);
        double focal[3] = {0.0, 0.0, 0.0};
        double pos[3] = {0.0, 0.0, 0.0};
        auto* cam = visual->renderer()->GetActiveCamera();
        cam->GetFocalPoint(focal);
        cam->GetPosition(pos);
        const double camDist = std::sqrt((pos[0] - focal[0]) * (pos[0] - focal[0]) +
                                         (pos[1] - focal[1]) * (pos[1] - focal[1]) +
                                         (pos[2] - focal[2]) * (pos[2] - focal[2]));
        check(std::abs(focal[0] - 20.0) < 1e-4 &&
                  std::abs(focal[1] - 30.0) < 1e-4 &&
                  std::abs(focal[2] - 10.0) < 1e-4,
              "focusBounds centers camera focal point on target bounding box");
        check(camDist > 20.0 && camDist < 200.0,
              "focusBounds positions perspective camera cleanly around target bounding box");
        check(cam->GetParallelScale() > 15.0 && cam->GetParallelScale() < 40.0,
              "focusBounds syncs parallel scale in perspective mode");

        const bool wasParallel = visual->isParallelProjection();
        visual->setParallelProjection(true, false);
        visual->focusBounds(targetBounds, 1.45, false);
        check(cam->GetParallelScale() > 15.0 && cam->GetParallelScale() < 40.0,
              "focusBounds zooms parallel scale cleanly to target bounding box");
        visual->setParallelProjection(wasParallel, false);

        visual->removeProp(QStringLiteral("cave.stage.overview.excavation"), false);
        visual->removeProp(QStringLiteral("mesh.imported.surface"), false);
    }
    visual->renderer()->GetActiveCamera()->SetPosition(-2,-3,2);
    visual->renderer()->GetActiveCamera()->SetFocalPoint(.25,.25,.25);
    visual->resetCamera(false);visual->render();
    check(!visual->renderer()->GetRenderWindow()->GetOffScreenRendering(),"native on-screen viewport");
    QDir().mkpath(output);check(frame->grab().save(output+"/deep-blue-window.png"),"main window screenshot");
    check(viewport->rect().contains(badge->geometry()) && badge->y()==12 &&
          viewport->width()-badge->geometry().right()-1==12,"branding at VTK upper right");
    frame->resize(1100,750);app.processEvents();
    check(frame->grab().save(output+"/compact-window.png"),"compact screenshot");
    if(!project.isEmpty()){frame->resize(1600,950);app.processEvents();realProjectChecks(app,frame,project,output);}
    std::cout<<"Integration: blue surfaces, native icon, canvas branding and modeling/analysis tab order passed\n";
    frame->hide();
}
int main(int argc,char** argv)
{
    std::cout.setf(std::ios::unitbuf);
    QApplication app(argc,argv);
    try { geometryChecks();postChecks();if(argc>1) integrationChecks(app,QString::fromLocal8Bit(argv[1]),argc>2?QString::fromLocal8Bit(argv[2]):QString());return 0; }
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

#include "PostTestVisual.h"
#include "../plugins/Base_PostProcessing/BlockSettingsWidget.h"
#include "../plugins/Base_PostProcessing/SliceSettingsWidget.h"
#include "../plugins/Base_PostProcessing/IsosurfaceSettingsWidget.h"
#include "../plugins/Base_PostProcessing/IsosurfaceSegmentationWidget.h"
#include "../plugins/Base_PostProcessing/PostVisualUtils.h"
#include "../plugins/Base_PostProcessing/PostResultSelectionUtils.h"
#include "../plugins/Base_PostProcessing/PostDeformationProfile.h"
#include <PublicVariables.h>
#include <PublicConstants.h>
#include <vtkPoints.h>
#include <vtkActor.h>
#include <vtkMapper.h>
#include <vtkAlgorithm.h>
#include <vtkDoubleArray.h>
#include <vtkPointData.h>
#include <vtkXMLUnstructuredGridWriter.h>
#include <iostream>
#include <array>
#include <type_traits>
#include <stdexcept>

static void check(bool ok,const QString& message)
{if(!ok)throw std::runtime_error(message.toStdString());}
static void writeFixture(const QString& path,double offset)
{
    auto grid=vtkSmartPointer<vtkUnstructuredGrid>::New();auto points=vtkSmartPointer<vtkPoints>::New();
    for(const auto& p:std::initializer_list<std::array<double,3>>{
            {0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}})
        points->InsertNextPoint(p.data());
    grid->SetPoints(points);
    const vtkIdType cells[6][4]={{0,1,2,6},{0,2,3,6},{0,3,7,6},{0,7,4,6},{0,4,5,6},{0,5,1,6}};
    for(const auto& cell:cells)grid->InsertNextCell(VTK_TETRA,4,cell);
    for(int field=0;field<2;++field) {
        auto values=vtkSmartPointer<vtkDoubleArray>::New();values->SetName(field?"SYY(MPa)":"SXX(MPa)");
        for(vtkIdType i=0;i<points->GetNumberOfPoints();++i) {
            double p[3];points->GetPoint(i,p);values->InsertNextValue(offset+(field?3-.5*(p[0]+p[1]+p[2]):p[0]+p[1]+p[2]));
        }
        grid->GetPointData()->AddArray(values);
    }
    auto writer=vtkSmartPointer<vtkXMLUnstructuredGridWriter>::New();writer->SetInputData(grid);
    writer->SetFileName(path.toUtf8());check(writer->Write(),"write refresh fixture");
}
template<class F>static void oneFrame(TestVisual& visual,const QString& action,F perform)
{
    const int before=visual.totalRenderRequests();perform();
    const int frames=visual.totalRenderRequests()-before;
    std::cout<<action.toStdString()<<": render requests="<<frames<<'\n';
    check(frames==1,action+QStringLiteral(" must draw once, got %1").arg(frames));
}
template<class Page>static void pageChecks(const QString& name,const QString& first,const QString& second)
{
    postSceneStyle()=PostSceneStyle{};postContourStyle().enabled=false;postFieldDisplayStyles().clear();
    PostResultSelectionUtils::sharedResultSelection().fieldName="SYY(MPa)";
    TestVisual visual;Page page(&visual);page.setProperty("postDisplayActive",true);
    auto* steps=page.template findChild<QComboBox*>("stepComboBox");check(steps,name+" result selector");
    {const QSignalBlocker block(steps);steps->clear();steps->addItem("first",first);steps->addItem("second",second);}
    oneFrame(visual,name+" initial result",[&]{
        check(QMetaObject::invokeMethod(&page,"on_stepComboBox_currentIndexChanged",Q_ARG(int,0)),"load result slot");
    });
    int clipExecutions=0;vtkAlgorithm* clip=nullptr;
    if constexpr(std::is_same_v<Page,BlockSettingsWidget>) {
        auto* actor=vtkActor::SafeDownCast(visual.getProp(postActorId(page.getUuid(),"block")));
        check(actor && actor->GetMapper(),"clip actor");clip=actor->GetMapper()->GetInputAlgorithm();
        auto callback=vtkSmartPointer<vtkCallbackCommand>::New();callback->SetClientData(&clipExecutions);
        callback->SetCallback([](vtkObject*,unsigned long,void* count,void*){++*static_cast<int*>(count);});
        clip->AddObserver(vtkCommand::EndEvent,callback);
    }
    oneFrame(visual,name+" result selection",[&]{steps->setCurrentIndex(1);});
    if(clip) {
        std::cout<<"Block result selection: native clip executions="<<clipExecutions<<'\n';
        check(clipExecutions==1,"changing result runs native clipping once");
    }
    clipExecutions=0;
    auto* fields=page.template findChild<QComboBox*>("scalarComboBox");check(fields && fields->count()==2,name+" scalar fields");
    oneFrame(visual,name+" field selection",[&]{fields->setCurrentIndex((fields->currentIndex()+1)%fields->count());});
    if(clip)check(clipExecutions==0,"changing color field does not rerun clipping");
    if(auto* position=page.template findChild<QDoubleSpinBox*>("slicePositionSpin"))
        oneFrame(visual,name+" position",[&]{position->setValue(.6);});
    if constexpr(std::is_same_v<Page,SliceSettingsWidget>) {
        const auto checkContext=[&] {
            const double position=page.template findChild<QDoubleSpinBox*>("slicePositionSpin")->value();
            for(bool model : {false,true})for(bool lines : {false,true}) {
                postSceneStyle().showContextOutline=model;postSceneStyle().showContextLines=lines;
                EventManager::instance().sendEvent(postDisplaySettingsChangedEvent(),{{"reason","context-outline"}});
                check(bool(visual.getProp(postActorId(page.getUuid(),"context-model")))==model,"slice reference model visibility is independent");
                check(bool(visual.getProp(postActorId(page.getUuid(),"context-outline")))==lines,"slice outline line visibility is independent");
                bool hasSlice=false,hasIndicator=false;
                for(const QString& id:visual.allIds()) {
                    const bool slice=id.startsWith(postActorId(page.getUuid(),"slice"));
                    const bool indicator=id.startsWith(postActorId(page.getUuid(),"cut-indicator"));
                    hasSlice=hasSlice||slice;
                    hasIndicator=hasIndicator||indicator;
                }
                check(hasSlice,"reference model toggles keep the selected slice results visible");
                check(hasIndicator==model,"cutting-plane backplates follow reference model visibility without hiding slices");
                check(page.template findChild<QDoubleSpinBox*>("slicePositionSpin")->value()==position,"visibility toggles retain slice position");
            }
        };
        checkContext();
        auto* multi=page.template findChild<QRadioButton*>("multiSliceRadioButton");
        check(multi,"multi-slice mode");multi->setChecked(true);
        check(QMetaObject::invokeMethod(&page,"on_confirmButton_clicked"),"generate multi-slices");
        checkContext();
        page.beforeUnload();
        check(!visual.getProp(postActorId(page.getUuid(),"context-model")) && !visual.getProp(postActorId(page.getUuid(),"context-outline")),"leaving slices removes both context layers");
    }
    if(auto* position=page.template findChild<QDoubleSpinBox*>("blockPositionSpin"))
        oneFrame(visual,name+" position",[&]{position->setValue(.6);});
    if(auto* percent=page.template findChild<QRadioButton*>("percentModeRadioButton")) {
        if(!percent->isChecked())percent->setChecked(true);
        auto* slider=page.template findChild<QSlider*>("isoSlider");check(slider,name+" iso slider");
        int contourExecutions=0;vtkAlgorithm* contour=nullptr;unsigned long contourObserver=0;
        if constexpr(std::is_same_v<Page,IsosurfaceSettingsWidget>) {
            auto* actor=vtkActor::SafeDownCast(visual.getProp(postActorId(page.getUuid(),"single")));
            check(actor && actor->GetMapper(),"single iso actor");contour=actor->GetMapper()->GetInputAlgorithm();
            auto callback=vtkSmartPointer<vtkCallbackCommand>::New();callback->SetClientData(&contourExecutions);
            callback->SetCallback([](vtkObject*,unsigned long,void* count,void*){++*static_cast<int*>(count);});
            contourObserver=contour->AddObserver(vtkCommand::EndEvent,callback);
        }
        oneFrame(visual,name+" iso threshold",[&]{slider->setValue(slider->value()==45?55:45);});
        if(contour) {
            check(contourExecutions==1,"changed iso threshold runs native contour once");contourExecutions=0;
            oneFrame(visual,name+" unchanged threshold refresh",[&]{
                check(QMetaObject::invokeMethod(&page,"on_isoSlider_valueChanged",Q_ARG(int,slider->value())),"refresh same iso threshold");
            });
            check(contourExecutions==0,"unchanged native contour is not forced to execute again");
            contour->RemoveObserver(contourObserver);
        }
        if(auto* value=page.template findChild<QRadioButton*>("valueModeRadioButton"))
            oneFrame(visual,name+" mode change",[&]{value->setChecked(true);});
    }
    if constexpr(std::is_same_v<Page,BlockSettingsWidget> || std::is_same_v<Page,IsosurfaceSegmentationWidget>) {
        {const QSignalBlocker block(steps);steps->clear();}
        oneFrame(visual,name+" node entry",[&]{page.beforeLoad();});
        check(steps->count()>0,name+" node entry loads result list");
    }
}
static void deformationProfileChecks()
{
    // 1. 3D hollow cavern (3x3x3 hex grid minus center [1..2]^3 cavern) with cm displacement
    {
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        auto pts = vtkSmartPointer<vtkPoints>::New();
        auto pid = [](int x, int y, int z) -> vtkIdType { return z * 16 + y * 4 + x; };
        for (int z = 0; z < 4; ++z)
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x)
                    pts->InsertNextPoint(x * 10.0, y * 10.0, z * 10.0); // 30m cube, cavern [10..20]^3
        grid->SetPoints(pts);

        for (int z = 0; z < 3; ++z)
        {
            for (int y = 0; y < 3; ++y)
            {
                for (int x = 0; x < 3; ++x)
                {
                    if (x == 1 && y == 1 && z == 1)
                        continue; // excavated cavern
                    const vtkIdType h[8] = {
                        pid(x, y, z), pid(x + 1, y, z), pid(x + 1, y + 1, z), pid(x, y + 1, z),
                        pid(x, y, z + 1), pid(x + 1, y, z + 1), pid(x + 1, y + 1, z + 1), pid(x, y + 1, z + 1)
                    };
                    grid->InsertNextCell(VTK_HEXAHEDRON, 8, h);
                }
            }
        }
        // Add a 1D bolt line that must be ignored during boundary extraction.
        const vtkIdType bolt[2] = {pid(1, 1, 1), pid(0, 1, 1)};
        grid->InsertNextCell(VTK_LINE, 2, bolt);

        // Assign UX(cm), UY(cm), UZ(cm): cavern walls converge inward by 2.0 cm (= 20 mm = 0.02 m)
        auto ux = vtkSmartPointer<vtkDoubleArray>::New(); ux->SetName("UX(cm)");
        auto uy = vtkSmartPointer<vtkDoubleArray>::New(); uy->SetName("UY(cm)");
        auto uz = vtkSmartPointer<vtkDoubleArray>::New(); uz->SetName("UZ(cm)");
        for (vtkIdType i = 0; i < pts->GetNumberOfPoints(); ++i)
        {
            double p[3]{};
            pts->GetPoint(i, p);
            const double dx = 15.0 - p[0];
            const double dy = 15.0 - p[1];
            const double dz = 15.0 - p[2];
            const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
            const double s = (d > 1.0e-6) ? (2.0 / d) : 0.0; // 2.0 cm radial convergence
            ux->InsertNextValue(dx * s);
            uy->InsertNextValue(dy * s);
            uz->InsertNextValue(dz * s);
        }
        grid->GetPointData()->AddArray(ux);
        grid->GetPointData()->AddArray(uy);
        grid->GetPointData()->AddArray(uz);

        const auto cache = PostDeformationProfile::prepareBoundaryCache(grid);
        check(cache.valid && !cache.is2D, "3D hollow cavern cache valid");
        check(cache.hasCavernWall, "3D hollow cavern must detect enclosed cavern wall");
        check(std::abs(cache.unitFactorToMeters - 0.01) < 1e-12, "cm displacement converts to meters");
        check(std::abs(cache.cavernBounds[0] - 10.0) < 1e-6 &&
                  std::abs(cache.cavernBounds[1] - 20.0) < 1e-6,
              "cavern bounds match excavated [10..20] cavity");

        // Cut at X = 15m (cavern center) with onlyCavernWall=true
        const auto profCav = PostDeformationProfile::buildProfile(cache, 0, 15.0, true, 50.0, true);
        check(profCav.valid && profCav.usedCavernOnly, "cavern-only X=15m profile valid");
        check(profCav.originalLines && profCav.originalLines->GetNumberOfLines() >= 4,
              "cavern-only X=15m section has closed square segments");
        double ob[6]{};
        profCav.originalLines->GetBounds(ob);
        check(std::abs(ob[2] - 10.0) < 1e-4 && std::abs(ob[3] - 20.0) < 1e-4,
              "cavern-only Y span is [10..20], excluding [0..30] outer mountain");
        check(profCav.maxInPlaneDispMm > 10.0 && profCav.maxInPlaneDispMm <= 20.5,
              "max in-plane displacement is in expected ~16-20 mm range");
        check(profCav.linkLines && profCav.linkLines->GetNumberOfLines() > 0,
              "displacement connector links generated");
        check(!profCav.labels.isEmpty() && profCav.labels.first().isPeak,
              "peak displacement label generated");

        // Deformed profile must remain strictly coplanar at X = 15m and converge inward
        double db[6]{};
        profCav.deformedLines->GetBounds(db);
        check(std::abs(db[0] - 15.0) < 1e-5 && std::abs(db[1] - 15.0) < 1e-5,
              "3D section deformed profile stays coplanar on X=15m");
        check(db[2] > ob[2] + 0.2 && db[3] < ob[3] - 0.2,
              "deformed cavern converges inward under inward displacement");

        // Full profile (onlyCavernWall=false) includes outer [0..30] boundary
        const auto profFull = PostDeformationProfile::buildProfile(cache, 0, 15.0, false, 0.0, false);
        check(profFull.valid && !profFull.usedCavernOnly, "full-model X=15m profile valid");
        double fb[6]{};
        profFull.originalLines->GetBounds(fb);
        check(std::abs(fb[2] - 0.0) < 1e-4 && std::abs(fb[3] - 30.0) < 1e-4,
              "full profile spans entire [0..30] outer boundary");
    }

    // 2. 2D planar tunnel mesh (3x3 quads minus center quad)
    {
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        auto pts = vtkSmartPointer<vtkPoints>::New();
        auto pid = [](int x, int y) -> vtkIdType { return y * 4 + x; };
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                pts->InsertNextPoint(x * 5.0, y * 5.0, 0.0);
        grid->SetPoints(pts);
        for (int y = 0; y < 3; ++y)
        {
            for (int x = 0; x < 3; ++x)
            {
                if (x == 1 && y == 1)
                    continue;
                const vtkIdType q[4] = {pid(x, y), pid(x + 1, y), pid(x + 1, y + 1), pid(x, y + 1)};
                grid->InsertNextCell(VTK_QUAD, 4, q);
            }
        }
        auto ux = vtkSmartPointer<vtkDoubleArray>::New(); ux->SetName("UX(cm)");
        auto uy = vtkSmartPointer<vtkDoubleArray>::New(); uy->SetName("UY(cm)");
        for (vtkIdType i = 0; i < pts->GetNumberOfPoints(); ++i)
        {
            double p[3]{};
            pts->GetPoint(i, p);
            ux->InsertNextValue((7.5 - p[0]) * 0.2);
            uy->InsertNextValue((7.5 - p[1]) * 0.2);
        }
        grid->GetPointData()->AddArray(ux);
        grid->GetPointData()->AddArray(uy);

        const auto cache = PostDeformationProfile::prepareBoundaryCache(grid);
        check(cache.valid && cache.is2D && cache.hasCavernWall, "2D tunnel detects inner loop");
        const auto prof = PostDeformationProfile::buildProfile(cache, 2, 0.0, true, 0.0, true);
        check(prof.valid && prof.usedCavernOnly && prof.originalLines->GetNumberOfLines() == 4,
              "2D tunnel builds 4-edge inner deformation profile automatically");
    }

    // 3. Multi-cavern anti-crossover auto-scale check: a distant secondary cavity must NOT
    // inflate the auto-scale factor so much that a shallow cavern's roof crosses its floor.
    {
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        auto pts = vtkSmartPointer<vtkPoints>::New();
        // Build a 3x5x5 grid with X in {0, 10, 20, 30}, Y in {0, 10, 20, 180, 190, 200},
        // Z in {0, 10, 15, 145, 155, 165}.
        const double xs[4] = {0.0, 10.0, 20.0, 30.0};
        const double ys[6] = {0.0, 10.0, 20.0, 180.0, 190.0, 200.0};
        const double zs[6] = {0.0, 10.0, 15.0, 145.0, 155.0, 165.0};
        auto pid = [](int ix, int iy, int iz) -> vtkIdType { return (iz * 6 + iy) * 4 + ix; };
        for (int iz = 0; iz < 6; ++iz)
            for (int iy = 0; iy < 6; ++iy)
                for (int ix = 0; ix < 4; ++ix)
                    pts->InsertNextPoint(xs[ix], ys[iy], zs[iz]);
        grid->SetPoints(pts);

        for (int iz = 0; iz < 5; ++iz)
        {
            for (int iy = 0; iy < 5; ++iy)
            {
                for (int ix = 0; ix < 3; ++ix)
                {
                    // Cavity A (shallow 5m-high arch): ix==1, iy==1, iz==1 (Y=[10..20], Z=[10..15])
                    // Cavity B (distant cavity ~220m away): ix==1, iy==3, iz==3 (Y=[180..190], Z=[145..155])
                    if ((ix == 1 && iy == 1 && iz == 1) || (ix == 1 && iy == 3 && iz == 3))
                        continue;
                    const vtkIdType h[8] = {
                        pid(ix, iy, iz), pid(ix + 1, iy, iz), pid(ix + 1, iy + 1, iz), pid(ix, iy + 1, iz),
                        pid(ix, iy, iz + 1), pid(ix + 1, iy, iz + 1), pid(ix + 1, iy + 1, iz + 1), pid(ix, iy + 1, iz + 1)
                    };
                    grid->InsertNextCell(VTK_HEXAHEDRON, 8, h);
                }
            }
        }

        // Assign 5.0 cm (= 50 mm = 0.05 m) inward convergence on Cavity A's roof (Z=15) & floor (Z=10)
        auto ux = vtkSmartPointer<vtkDoubleArray>::New(); ux->SetName("UX(cm)");
        auto uy = vtkSmartPointer<vtkDoubleArray>::New(); uy->SetName("UY(cm)");
        auto uz = vtkSmartPointer<vtkDoubleArray>::New(); uz->SetName("UZ(cm)");
        for (vtkIdType i = 0; i < pts->GetNumberOfPoints(); ++i)
        {
            double p[3]{};
            pts->GetPoint(i, p);
            double dzCm = 0.0;
            if (p[1] >= 9.9 && p[1] <= 20.1 && p[2] >= 9.9 && p[2] <= 15.1)
                dzCm = (p[2] > 12.5) ? -5.0 : 5.0; // roof subsides -50mm, floor heaves +50mm
            ux->InsertNextValue(0.0);
            uy->InsertNextValue(0.0);
            uz->InsertNextValue(dzCm);
        }
        grid->GetPointData()->AddArray(ux);
        grid->GetPointData()->AddArray(uy);
        grid->GetPointData()->AddArray(uz);

        const auto cache = PostDeformationProfile::prepareBoundaryCache(grid);
        check(cache.valid && cache.hasCavernWall, "multi-cavern cache valid");
        const auto prof = PostDeformationProfile::buildProfile(cache, 0, 15.0, true, 0.0, true);
        check(prof.valid && prof.usedCavernOnly, "multi-cavern X=15m profile valid");
        // Without per-loop cap, 0.08 * 240m / 0.05m ~= 384x -> 19.2m shift > 5m height (total inversion!).
        // With per-loop cap (<= 18% of 5m = 0.9m), autoScaleFactor must stay <= 18.0!
        check(prof.autoScaleFactor > 0.0 && prof.autoScaleFactor <= 18.01,
              "multi-cavern auto-scale capped by smallest opening span (<= 18x)");

        double minDefRoofZ = 1.0e9;
        double maxDefFloorZ = -1.0e9;
        auto* origPts = prof.originalLines->GetPoints();
        auto* defPts = prof.deformedLines->GetPoints();
        check(origPts && defPts && origPts->GetNumberOfPoints() == defPts->GetNumberOfPoints(),
              "multi-cavern point correspondence preserved");
        for (vtkIdType i = 0; i < origPts->GetNumberOfPoints(); ++i)
        {
            double op[3]{}, dp[3]{};
            origPts->GetPoint(i, op);
            defPts->GetPoint(i, dp);
            if (op[1] >= 9.9 && op[1] <= 20.1)
            {
                if (std::abs(op[2] - 15.0) < 1e-4)
                    minDefRoofZ = std::min(minDefRoofZ, dp[2]);
                else if (std::abs(op[2] - 10.0) < 1e-4)
                    maxDefFloorZ = std::max(maxDefFloorZ, dp[2]);
            }
        }
        check(minDefRoofZ > maxDefFloorZ + 2.5,
              "shallow cavern deformed roof must remain strictly above deformed floor (no crossover)");
    }
}

int main(int argc,char** argv)
{
    QApplication app(argc,argv);
    try {
        deformationProfileChecks();
        QTemporaryDir project;check(project.isValid(),"temporary refresh project");
        PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey,project.path(),"refresh-test");
        const auto first=project.filePath("first.vtu"),second=project.filePath("second.vtu");
        writeFixture(first,0);writeFixture(second,10);
        const auto writeText=[&](const QString& name,const QByteArray& bytes) {
            QFile file(project.filePath(name));check(file.open(QIODevice::WriteOnly),"write solver fixture");file.write(bytes);
        };
        writeText("IIIN.DAT","8 3 1 8 3\n8 3\n0 0 0 10\n1 0 0 20\n1 1 0 30\n0 1 0 40\n0 0 1 50\n1 0 1 60\n1 1 1 70\n0 1 1 80\n1 10 20 30 40 50 60 70 80 6 2 1\n");
        QByteArray nodal="NUMNP NCOM\nJD V1 V2 V3 SL\n";
        for(int i=1;i<=8;++i)nodal+=QByteArray::number(i*10)+" 11 22 33 "+QByteArray::number(i/10.0)+"\n";
        writeText("NODCMM.TXT",nodal);
        pageChecks<SliceSettingsWidget>("Slice",first,second);
        pageChecks<BlockSettingsWidget>("Block",first,second);
        pageChecks<IsosurfaceSettingsWidget>("Isosurface",first,second);
        pageChecks<IsosurfaceSegmentationWidget>("Segmentation",first,second);
        std::cout<<"PASS: result, field, position and threshold actions draw once\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}

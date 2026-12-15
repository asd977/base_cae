#include <QApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QElapsedTimer>
#include <iostream>
#include <cmath>
#include "../plugins/Base_Gemo/terrain/TerrainSurfaceBuilder.h"
#include "../plugins/Base_Gemo/builders/BooleanBuilder.h"
#include "../plugins/Base_Gemo/builders/ImportGeometryBuilder.h"
#include "../plugins/Base_Gemo/builders/ModifyBuilder.h"
#include "../plugins/Base_Gemo/builders/OccPlanarFaceBuilder.h"
#include "../plugins/Base_Gemo/core/CadDocument.h"
#include "../plugins/Base_Gemo/core/CadBody.h"
#include <vtkPolyData.h>
#include <vtkPointData.h>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <Bnd_Box.hxx>
#include <BRepBndLib.hxx>
#include <GProp_GProps.hxx>
#include <Geom_Circle.hxx>
#include <IGESControl_Writer.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

using namespace GeometryTerrain;

static void writeSampleDxf(const QString& filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        throw std::runtime_error("Failed to create sample DXF file");

    QTextStream out(&file);
    out << "0\nSECTION\n2\nENTITIES\n";
    out << "0\nPOLYLINE\n8\nCONTOUR_50\n66\n1\n70\n8\n";
    out << "0\nVERTEX\n8\nCONTOUR_50\n10\n0.0\n20\n0.0\n30\n50.0\n";
    out << "0\nVERTEX\n8\nCONTOUR_50\n10\n100.0\n20\n0.0\n30\n50.0\n";
    out << "0\nVERTEX\n8\nCONTOUR_50\n10\n100.0\n20\n100.0\n30\n50.0\n";
    out << "0\nVERTEX\n8\nCONTOUR_50\n10\n0.0\n20\n100.0\n30\n50.0\n";
    out << "0\nSEQEND\n";
    out << "0\nPOINT\n8\nSUMMIT\n10\n50.0\n20\n50.0\n30\n120.0\n";
    out << "0\nENDSEC\n0\nEOF\n";
    file.close();
}

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid()) return 1;
    std::cout << "=== Running GDAL Terrain Regression & Quality Checks ===" << std::endl;

    // 1. Synthetic DXF Read & Gridding
    const QString sampleDxf = temporary.filePath("test_sample.dxf");
    writeSampleDxf(sampleDxf);
    QVector<Source> sampleSources;
    QString diag;
    bool readOk = TerrainSurfaceBuilder::readDxf(sampleDxf, sampleSources, diag);
    QFile::remove(sampleDxf);
    if (!readOk || sampleSources.isEmpty())
    {
        std::cerr << "FAIL: readDxf failed: " << diag.toStdString() << std::endl;
        return 1;
    }
    std::cout << "[Check 1] Synthetic DXF read: PASS (" << sampleSources.size() << " sources)" << std::endl;

    GridOptions sampleOpts;
    sampleOpts.spacing = 10.0;
    Result sampleRes = TerrainSurfaceBuilder::buildGrid(sampleSources, sampleOpts);
    if (!sampleRes.ok() || sampleRes.triangles <= 0 || sampleRes.shape.IsNull())
    {
        std::cerr << "FAIL: Synthetic buildGrid failed: " << sampleRes.error.toStdString() << std::endl;
        return 1;
    }
    std::cout << "[Check 2] Synthetic buildGrid: PASS (" << sampleRes.triangles << " triangles)" << std::endl;

    // Exercise the booleans on generated data only; never rewrite a user project.
    GridOptions opts;
    opts.spacing = 5.0;
    opts.algorithm = 2;
    const Result terrain = TerrainSurfaceBuilder::buildGrid(sampleSources, opts);
    if (!terrain.ok() || !terrain.isSolid) return 1;
    if (TerrainSurfaceBuilder::buildGrid({}, opts).ok()) return 1;
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(terrain.shape, TopAbs_FACE, faces);
    if (faces.Extent() != 6 || terrain.faceGroups.isEmpty()) return 1;

    // 5. Test Geotechnical Boolean Excavation Linkage
    auto* docMgr = GeomManager::CadDocument::getInstance();
    const QString geoUuid = "synthetic_terrain";
    docMgr->appendGeomShapeObject(new CadBody(geoUuid, new TopoDS_Shape(terrain.shape), "SyntheticTerrain", false));

    Bnd_Box geoBox;
    BRepBndLib::Add(terrain.shape, geoBox);
    double xmin, ymin, zmin, xmax, ymax, zmax;
    geoBox.Get(xmin, ymin, zmin, xmax, ymax, zmax);

    BRepBuilderAPI_MakePolygon poly;
    poly.Add(gp_Pnt(0, 0, 0));
    poly.Add(gp_Pnt(40, 0, 0));
    poly.Add(gp_Pnt(40, 0, 25));
    poly.Add(gp_Pnt(20, 0, 35));
    poly.Add(gp_Pnt(0, 0, 25));
    poly.Close();
    BRepBuilderAPI_MakeFace mf(poly.Wire());
    TopoDS_Shape cavernTool = BRepPrimAPI_MakePrism(mf.Face(), gp_Vec(0, 80, 0)).Shape();

    gp_Trsf cavernTrsf;
    cavernTrsf.SetTranslation(gp_Vec((xmin + xmax) * 0.5 - 20, (ymin + ymax) * 0.5 - 40, zmin + (zmax - zmin) * 0.3));
    BRepBuilderAPI_Transform xformCavern(cavernTool, cavernTrsf);
    TopoDS_Shape placedCavern = xformCavern.Shape();

    TopoDS_Shape cutGeology;
    QVector<int> excavationFaces;
    QString excErr;
    bool excOk = BooleanBuilder::excavateFromGeology(geoUuid, placedCavern, cutGeology, excavationFaces, excErr);
    if (!excOk || cutGeology.IsNull() || excavationFaces.isEmpty())
    {
        std::cerr << "FAIL: excavateFromGeology failed: " << excErr.toStdString()
                  << ", faces=" << excavationFaces.size() << std::endl;
        return 1;
    }
    TopTools_IndexedMapOfShape cutFaces;
    TopExp::MapShapes(cutGeology, TopAbs_FACE, cutFaces);
    std::cout << "[Check 5] Cavern Excavation Boolean Linkage: PASS" << std::endl;
    std::cout << "          Cut Geology Faces: " << cutFaces.Extent()
              << ", Excavation Inner Faces: " << excavationFaces.size() << " [";
    for (int idx : excavationFaces) std::cout << idx << " ";
    std::cout << "]" << std::endl;

    // 6. Test Geotechnical Boolean Dam Valley Fitting
    BRepBuilderAPI_MakePolygon damPoly;
    double damW = 30.0, damH = 100.0, damL = 120.0;
    damPoly.Add(gp_Pnt(0, 0, 0));
    damPoly.Add(gp_Pnt(damW, 0, 0));
    damPoly.Add(gp_Pnt(damW * 0.7, 0, damH));
    damPoly.Add(gp_Pnt(damW * 0.3, 0, damH));
    damPoly.Close();
    BRepBuilderAPI_MakeFace damFaceMaker(damPoly.Wire());
    TopoDS_Shape rawDam = BRepPrimAPI_MakePrism(damFaceMaker.Face(), gp_Vec(0, damL, 0)).Shape();

    // Place the synthetic dam across the generated terrain.
    gp_Trsf damTrsf;
    damTrsf.SetTranslation(gp_Vec((xmin + xmax) * 0.5 - damW * 0.5, (ymin + ymax) * 0.5 - damL * 0.5, terrain.minElevation - 40.0));
    BRepBuilderAPI_Transform xformDam(rawDam, damTrsf);
    TopoDS_Shape placedDam = xformDam.Shape();

    TopoDS_Shape fittedDam;
    QVector<int> contactFaces;
    QString damErr;
    bool damOk = BooleanBuilder::fitDamToValley(geoUuid, placedDam, fittedDam, contactFaces, damErr);
    if (!damOk || fittedDam.IsNull() || contactFaces.isEmpty())
    {
        std::cerr << "FAIL: fitDamToValley failed: " << damErr.toStdString()
                  << ", contacts=" << contactFaces.size() << std::endl;
        return 1;
    }
    TopTools_IndexedMapOfShape fittedDamFaces;
    TopExp::MapShapes(fittedDam, TopAbs_FACE, fittedDamFaces);
    std::cout << "[Check 6] Dam Valley Fitting Boolean Linkage: PASS" << std::endl;
    std::cout << "          Fitted Dam Faces: " << fittedDamFaces.Extent()
              << ", Contact Valley Faces: " << contactFaces.size() << " [";
    for (int idx : contactFaces) std::cout << idx << " ";
    std::cout << "]" << std::endl;

    // 7. Test Geotechnical Boolean Slope Excavation Linkage
    BRepBuilderAPI_MakePolygon slopePoly;
    double slopeW = 60.0, slopeH = 80.0, slopeL = 80.0;
    slopePoly.Add(gp_Pnt(0, 0, 0));
    slopePoly.Add(gp_Pnt(slopeW, 0, 0));
    slopePoly.Add(gp_Pnt(slopeW, 0, slopeH));
    slopePoly.Add(gp_Pnt(0, 0, slopeH));
    slopePoly.Close();
    BRepBuilderAPI_MakeFace slopeFaceMaker(slopePoly.Wire());
    TopoDS_Shape rawSlopeTool = BRepPrimAPI_MakePrism(slopeFaceMaker.Face(), gp_Vec(0, slopeL, 0)).Shape();

    gp_Trsf slopeTrsf;
    slopeTrsf.SetTranslation(gp_Vec(xmin - 20.0, (ymin + ymax) * 0.5 - slopeL * 0.5, (zmin + zmax) * 0.5));
    BRepBuilderAPI_Transform xformSlope(rawSlopeTool, slopeTrsf);
    TopoDS_Shape placedSlopeTool = xformSlope.Shape();

    TopoDS_Shape cutSlopeGeology;
    QVector<int> slopeFaces;
    QString slopeErr;
    bool slopeOk = BooleanBuilder::excavateFromGeology(geoUuid, placedSlopeTool, cutSlopeGeology, slopeFaces, slopeErr);
    if (!slopeOk || cutSlopeGeology.IsNull() || slopeFaces.isEmpty())
    {
        std::cerr << "FAIL: slope excavation failed: " << slopeErr.toStdString()
                  << ", faces=" << slopeFaces.size() << std::endl;
        return 1;
    }
    TopTools_IndexedMapOfShape cutSlopeMap;
    TopExp::MapShapes(cutSlopeGeology, TopAbs_FACE, cutSlopeMap);
    std::cout << "[Check 7] Slope Excavation Boolean Linkage: PASS" << std::endl;
    std::cout << "          Cut Geology Faces: " << cutSlopeMap.Extent()
              << ", Slope Cut Faces: " << slopeFaces.size() << " [";
    for (int idx : slopeFaces) std::cout << idx << " ";
    std::cout << "]" << std::endl;

    // Check A: Synthetic shared-boundary 2-domain DXF (internal boundary drawn twice in opposite directions)
    {
        const QString sharedDxf = temporary.filePath("shared_two_domains.dxf");
        {
            QFile f(sharedDxf);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
            {
                std::cerr << "FAIL: cannot write synthetic shared DXF" << std::endl;
                return 1;
            }
            QTextStream out(&f);
            out << "0\nSECTION\n2\nENTITIES\n";
            // Bottom domain: (0,0)->(2,0)->(2,1)->(1,0.5)->(0,1)->(0,0)
            out << "0\nLWPOLYLINE\n8\nDOMAIN1\n90\n6\n70\n0\n";
            out << "10\n0.0\n20\n0.0\n10\n2.0\n20\n0.0\n10\n2.0\n20\n1.0\n";
            out << "10\n1.0\n20\n0.5\n10\n0.0\n20\n1.0\n10\n0.0\n20\n0.0\n";
            // Top domain sharing (0,1)->(1,0.5)->(2,1) in opposite order
            out << "0\nLWPOLYLINE\n8\nDOMAIN1\n90\n6\n70\n0\n";
            out << "10\n0.0\n20\n1.0\n10\n1.0\n20\n0.5\n10\n2.0\n20\n1.0\n";
            out << "10\n2.0\n20\n2.0\n10\n0.0\n20\n2.0\n10\n0.0\n20\n1.0\n";
            out << "0\nENDSEC\n0\nEOF\n";
        }
        TopoDS_Shape dxfShape;
        QString dxfErr;
        if (!ImportGeometryBuilder::readDxfShape(sharedDxf, dxfShape, dxfErr) || dxfShape.IsNull())
        {
            std::cerr << "FAIL: readDxfShape synthetic shared DXF: " << dxfErr.toStdString() << std::endl;
            return 1;
        }
        TopTools_IndexedMapOfShape dxfFaces;
        TopExp::MapShapes(dxfShape, TopAbs_FACE, dxfFaces);
        if (dxfFaces.Extent() != 2)
        {
            std::cerr << "FAIL: expected 2 faces for shared DXF, got " << dxfFaces.Extent() << std::endl;
            return 1;
        }
        for (int i = 1; i <= dxfFaces.Extent(); ++i)
        {
            if (!BRepCheck_Analyzer(dxfFaces(i), Standard_True).IsValid())
            {
                std::cerr << "FAIL: synthetic shared DXF face " << i << " invalid" << std::endl;
                return 1;
            }
        }
        TopTools_IndexedDataMapOfShapeListOfShape edgeOwners;
        TopExp::MapShapesAndAncestors(dxfShape, TopAbs_EDGE, TopAbs_FACE, edgeOwners);
        int sharedEdges = 0;
        for (int i = 1; i <= edgeOwners.Extent(); ++i)
        {
            if (edgeOwners(i).Extent() == 2)
                ++sharedEdges;
        }
        if (sharedEdges < 2)
        {
            std::cerr << "FAIL: expected >= 2 shared interface edges in synthetic DXF, got " << sharedEdges << std::endl;
            return 1;
        }
        std::cout << "[Check A] Synthetic shared-boundary DXF: PASS (faces=2, sharedEdges="
                  << sharedEdges << ")" << std::endl;
    }

    // Check B: Mixed curve + line planar arrangement (10x10 square + intersecting circle at (10,5), r=3)
    {
        BRepBuilderAPI_MakePolygon poly;
        poly.Add(gp_Pnt(0.0, 0.0, 0.0));
        poly.Add(gp_Pnt(10.0, 0.0, 0.0));
        poly.Add(gp_Pnt(10.0, 10.0, 0.0));
        poly.Add(gp_Pnt(0.0, 10.0, 0.0));
        poly.Close();
        Handle(Geom_Circle) gc = new Geom_Circle(gp_Ax2(gp_Pnt(10.0, 5.0, 0.0), gp::DZ()), 3.0);
        BRep_Builder b;
        TopoDS_Compound comp;
        b.MakeCompound(comp);
        b.Add(comp, poly.Wire());
        b.Add(comp, BRepBuilderAPI_MakeEdge(gc).Edge());

        const auto arranged = OccPlanarFaceBuilder::build(comp, gp_Pln(gp::XOY()));
        if (!arranged.error.isEmpty() || arranged.faces.size() != 3)
        {
            std::cerr << "FAIL: mixed curve+line planar arrangement expected 3 faces, got "
                      << arranged.faces.size() << " (" << arranged.error.toStdString() << ")" << std::endl;
            return 1;
        }
        for (std::size_t i = 0; i < arranged.faces.size(); ++i)
        {
            if (!BRepCheck_Analyzer(arranged.faces[i], Standard_True).IsValid())
            {
                std::cerr << "FAIL: mixed curve+line arranged face " << i << " invalid" << std::endl;
                return 1;
            }
        }
        std::cout << "[Check B] Mixed curve+line planar arrangement: PASS (faces=3)" << std::endl;
    }

    // Check C: Real C:/test/应力腐蚀.dxf (when present on disk)
    const QString realCorrodeDxf = QStringLiteral("C:/test/应力腐蚀.dxf");
    if (QFileInfo::exists(realCorrodeDxf))
    {
        TopoDS_Shape realShape;
        QString realErr;
        if (!ImportGeometryBuilder::readDxfShape(realCorrodeDxf, realShape, realErr) || realShape.IsNull())
        {
            std::cerr << "FAIL: readDxfShape real C:/test/应力腐蚀.dxf: " << realErr.toStdString() << std::endl;
            return 1;
        }
        TopTools_IndexedMapOfShape realFaces;
        TopExp::MapShapes(realShape, TopAbs_FACE, realFaces);
        if (realFaces.Extent() != 2)
        {
            std::cerr << "FAIL: real 应力腐蚀.dxf expected 2 faces, got " << realFaces.Extent() << std::endl;
            return 1;
        }
        for (int i = 1; i <= realFaces.Extent(); ++i)
        {
            if (!BRepCheck_Analyzer(realFaces(i), Standard_True).IsValid())
            {
                std::cerr << "FAIL: real 应力腐蚀.dxf face " << i << " invalid" << std::endl;
                return 1;
            }
        }
        TopTools_IndexedDataMapOfShapeListOfShape edgeOwners;
        TopExp::MapShapesAndAncestors(realShape, TopAbs_EDGE, TopAbs_FACE, edgeOwners);
        int sharedEdges = 0;
        for (int i = 1; i <= edgeOwners.Extent(); ++i)
        {
            if (edgeOwners(i).Extent() == 2)
                ++sharedEdges;
        }
        if (sharedEdges < 2)
        {
            std::cerr << "FAIL: real 应力腐蚀.dxf expected conformal shared edges, got "
                      << sharedEdges << std::endl;
            return 1;
        }
        std::cout << "[Check C] Real 应力腐蚀.dxf conformal 2-domain import: PASS (faces=2, sharedEdges="
                  << sharedEdges << ")" << std::endl;
    }

    // Check D: Faithful IGES import (no silent solidification) + explicit ModifyBuilder::sewShape
    {
        TopoDS_Compound loose3dFaces;
        BRep_Builder looseBuilder;
        looseBuilder.MakeCompound(loose3dFaces);
        const TopoDS_Shape refBox = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
        for (TopExp_Explorer exp(refBox, TopAbs_FACE); exp.More(); exp.Next())
            looseBuilder.Add(loose3dFaces, exp.Current());

        const QString closedIgesPath = temporary.filePath(QStringLiteral("loose_box.igs"));
        IGESControl_Writer writer3d;
        writer3d.AddShape(loose3dFaces);
        writer3d.ComputeModel();
        if (!writer3d.Write(closedIgesPath.toUtf8().constData()))
        {
            std::cerr << "FAIL: write loose 3d box iges" << std::endl;
            return 1;
        }

        TopoDS_Shape imported3d;
        QString err3d;
        if (!ImportGeometryBuilder::readIgesShape(closedIgesPath, imported3d, err3d))
        {
            std::cerr << "FAIL: readIgesShape failed on closed 3d loose faces: " << err3d.toStdString() << std::endl;
            return 1;
        }
        int solidsRaw = 0, facesRaw = 0;
        for (TopExp_Explorer exp(imported3d, TopAbs_SOLID); exp.More(); exp.Next()) ++solidsRaw;
        for (TopExp_Explorer exp(imported3d, TopAbs_FACE); exp.More(); exp.Next()) ++facesRaw;
        if (solidsRaw != 0 || facesRaw != 6)
        {
            std::cerr << "FAIL: IGES import must stay faithful (expected solids=0 faces=6, got solids="
                      << solidsRaw << " faces=" << facesRaw << ")" << std::endl;
            return 1;
        }

        TopoDS_Shape sewnShell;
        ModifyBuilder::SewReport shellReport;
        QString shellMsg;
        if (!ModifyBuilder::sewShape(imported3d, false, true, 0.0, sewnShell, &shellReport, &shellMsg) ||
            shellReport.outputSolids != 0 || shellReport.freeEdges != 0)
        {
            std::cerr << "FAIL: sewShape shell-only mode expected solids=0 freeEdges=0, got solids="
                      << shellReport.outputSolids << " freeEdges=" << shellReport.freeEdges
                      << " (" << shellMsg.toStdString() << ")" << std::endl;
            return 1;
        }

        TopoDS_Shape sewnSolid;
        ModifyBuilder::SewReport solidReport;
        QString solidMsg;
        if (!ModifyBuilder::sewShape(imported3d, true, true, 0.0, sewnSolid, &solidReport, &solidMsg) ||
            solidReport.outputSolids != 1 || !solidReport.createdSolid)
        {
            std::cerr << "FAIL: sewShape create-solid mode expected 1 solid, got "
                      << solidReport.outputSolids << " (" << solidMsg.toStdString() << ")" << std::endl;
            return 1;
        }
        GProp_GProps volProps;
        BRepGProp::VolumeProperties(sewnSolid, volProps);
        if (std::abs(volProps.Mass() - 6000.0) >= 1.0e-2)
        {
            std::cerr << "FAIL: sewn 3d solid volume expected 6000, got " << volProps.Mass() << std::endl;
            return 1;
        }
        if (!BRepCheck_Analyzer(sewnSolid, Standard_True).IsValid())
        {
            std::cerr << "FAIL: sewn 3d solid invalid BRepCheck" << std::endl;
            return 1;
        }

        const QString planarIgesPath = temporary.filePath(QStringLiteral("planar_2d.igs"));
        const TopoDS_Shape planarFace = BRepBuilderAPI_MakeFace(
            gp_Pln(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), 0.0, 10.0, 0.0, 10.0).Face();
        IGESControl_Writer writer2d;
        writer2d.AddShape(planarFace);
        writer2d.ComputeModel();
        if (!writer2d.Write(planarIgesPath.toUtf8().constData()))
        {
            std::cerr << "FAIL: write planar 2d iges" << std::endl;
            return 1;
        }

        TopoDS_Shape imported2d;
        QString err2d;
        if (!ImportGeometryBuilder::readIgesShape(planarIgesPath, imported2d, err2d))
        {
            std::cerr << "FAIL: readIgesShape failed on 2d planar IGES: " << err2d.toStdString() << std::endl;
            return 1;
        }
        int solids2d = 0, faces2d = 0;
        for (TopExp_Explorer exp(imported2d, TopAbs_SOLID); exp.More(); exp.Next()) ++solids2d;
        for (TopExp_Explorer exp(imported2d, TopAbs_FACE); exp.More(); exp.Next()) ++faces2d;
        if (solids2d != 0 || faces2d != 1)
        {
            std::cerr << "FAIL: 2d planar IGES expected solids=0 faces=1, got solids="
                      << solids2d << " faces=" << faces2d << std::endl;
            return 1;
        }
        std::cout << "[Check D] Faithful IGES import (raw solids=" << solidsRaw << ", faces=" << facesRaw
                  << ") + explicit Sew (shell freeEdges=" << shellReport.freeEdges
                  << ", solid vol=" << volProps.Mass() << ") & 2D planar (faces=" << faces2d << "): PASS" << std::endl;
    }

    const QString envIges = QString::fromLocal8Bit(qgetenv("CAE_IGES_TEST_FILE"));
    if (!envIges.isEmpty())
    {
        for (const QString& path : envIges.split(QLatin1Char(';'), Qt::SkipEmptyParts))
        {
            TopoDS_Shape s;
            QString err;
            if (!ImportGeometryBuilder::readIgesShape(path.trimmed(), s, err))
            {
                std::cerr << "FAIL: CAE_IGES_TEST_FILE import failed: "
                          << path.trimmed().toUtf8().constData() << " -> " << err.toStdString() << std::endl;
                return 1;
            }
            int solids = 0, faces = 0;
            for (TopExp_Explorer exp(s, TopAbs_SOLID); exp.More(); exp.Next()) ++solids;
            for (TopExp_Explorer exp(s, TopAbs_FACE); exp.More(); exp.Next()) ++faces;
            const bool valid = BRepCheck_Analyzer(s, Standard_True).IsValid();
            std::cout << "PASS CAE_IGES_TEST_FILE RAW: " << path.trimmed().toUtf8().constData()
                      << " -> solids=" << solids << ", faces=" << faces
                      << ", valid=" << (valid ? 1 : 0) << std::endl;
            if (solids == 0 && faces > 1)
            {
                TopoDS_Shape sewn;
                ModifyBuilder::SewReport rep;
                QString sewMsg;
                if (!ModifyBuilder::sewShape(s, true, true, 0.0, sewn, &rep, &sewMsg) ||
                    rep.outputSolids < 1 || rep.freeEdges != 0)
                {
                    std::cerr << "FAIL: CAE_IGES_TEST_FILE explicit sew failed: "
                              << sewMsg.toStdString() << std::endl;
                    return 1;
                }
                GProp_GProps vProps;
                BRepGProp::VolumeProperties(sewn, vProps);
                std::cout << "PASS CAE_IGES_TEST_FILE SEWN: " << path.trimmed().toUtf8().constData()
                          << " -> solids=" << rep.outputSolids << ", faces=" << rep.outputFaces
                          << ", freeEdges=" << rep.freeEdges << ", volume=" << vProps.Mass() << std::endl;
            }
        }
    }

    std::cout << "=== ALL TERRAIN REGRESSION CHECKS PASSED ===" << std::endl;
    return 0;
}

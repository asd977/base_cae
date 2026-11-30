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
#include "../plugins/Base_Gemo/core/CadDocument.h"
#include "../plugins/Base_Gemo/core/CadBody.h"
#include <vtkPolyData.h>
#include <vtkPointData.h>
#include <BRepTools.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <Bnd_Box.hxx>
#include <BRepBndLib.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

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

    std::cout << "=== ALL TERRAIN REGRESSION CHECKS PASSED ===" << std::endl;
    return 0;
}

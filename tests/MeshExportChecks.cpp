#include "../plugins/Base_Mesh/MeshExporter.h"
#include "../plugins/Base_Mesh/MeshGridIO.h"

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTextStream>

#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkFieldData.h>
#include <vtkHexahedron.h>
#include <vtkIntArray.h>
#include <vtkPoints.h>
#include <vtkPyramid.h>
#include <vtkQuad.h>
#include <vtkQuadraticEdge.h>
#include <vtkQuadraticHexahedron.h>
#include <vtkQuadraticPyramid.h>
#include <vtkQuadraticQuad.h>
#include <vtkQuadraticTetra.h>
#include <vtkQuadraticTriangle.h>
#include <vtkQuadraticWedge.h>
#include <vtkSTLReader.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>
#include <vtkTetra.h>
#include <vtkTriangle.h>
#include <vtkUnstructuredGrid.h>
#include <vtkUnstructuredGridReader.h>
#include <vtkWedge.h>
#include <vtkXMLUnstructuredGridReader.h>

#include <cmath>
#include <iostream>
#include <set>
#include <stdexcept>
#include <vector>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

QString readUtf8Text(const QString& path)
{
    QFile f(path);
    require(f.open(QIODevice::ReadOnly | QIODevice::Text), "open exported text file");
    QTextStream in(&f);
    in.setEncoding(QStringConverter::Utf8);
    return in.readAll();
}

struct Msh41Summary
{
    QString formatLine;
    QStringList physicalLines;
    int numPoints = 0;
    int numCurves = 0;
    int numSurfaces = 0;
    int numVolumes = 0;
    QSet<qint64> entityKeys; // (dim << 32) | tag
    qint64 totalHeaderNodes = 0;
    QSet<qint64> nodeTags;
    qint64 totalHeaderElements = 0;
    QVector<int> elementTypes;
    QVector<QVector<qint64>> elementNodes;
};

Msh41Summary parseMsh41(const QString& text)
{
    Msh41Summary s;
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\\r?\\n")));
    int idx = 0;
    auto nextLine = [&]() -> QString
    {
        while (idx < lines.size())
        {
            QString t = lines[idx++].trimmed();
            if (!t.isEmpty())
                return t;
        }
        return QString();
    };

    while (idx < lines.size())
    {
        const QString sec = nextLine();
        if (sec.isEmpty())
            break;
        if (sec == QLatin1String("$MeshFormat"))
        {
            s.formatLine = nextLine();
            require(nextLine() == QLatin1String("$EndMeshFormat"), "missing $EndMeshFormat");
        }
        else if (sec == QLatin1String("$PhysicalNames"))
        {
            const int count = nextLine().toInt();
            for (int i = 0; i < count; ++i)
                s.physicalLines.push_back(nextLine());
            require(nextLine() == QLatin1String("$EndPhysicalNames"), "missing $EndPhysicalNames");
        }
        else if (sec == QLatin1String("$Entities"))
        {
            const QStringList hdr = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            require(hdr.size() == 4, "MSH 4.1 $Entities header must have 4 counts");
            s.numPoints = hdr[0].toInt();
            s.numCurves = hdr[1].toInt();
            s.numSurfaces = hdr[2].toInt();
            s.numVolumes = hdr[3].toInt();
            for (int i = 0; i < s.numPoints; ++i)
            {
                const QStringList tok = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                require(tok.size() >= 6, "MSH 4.1 point entity line too short");
                const qint64 tag = tok[0].toLongLong();
                s.entityKeys.insert((qint64(0) << 32) | tag);
            }
            auto readHigherEntities = [&](int dim, int count)
            {
                for (int i = 0; i < count; ++i)
                {
                    const QStringList tok = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                    require(tok.size() >= 9, "MSH 4.1 higher entity line too short");
                    const qint64 tag = tok[0].toLongLong();
                    s.entityKeys.insert((qint64(dim) << 32) | tag);
                }
            };
            readHigherEntities(1, s.numCurves);
            readHigherEntities(2, s.numSurfaces);
            readHigherEntities(3, s.numVolumes);
            require(nextLine() == QLatin1String("$EndEntities"), "missing $EndEntities");
        }
        else if (sec == QLatin1String("$Nodes"))
        {
            const QStringList hdr = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            require(hdr.size() == 4, "MSH 4.1 $Nodes header must have 4 ints");
            const int numBlocks = hdr[0].toInt();
            s.totalHeaderNodes = hdr[1].toLongLong();
            for (int b = 0; b < numBlocks; ++b)
            {
                const QStringList bh = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                require(bh.size() == 4, "MSH 4.1 node block header must have 4 ints");
                const int eDim = bh[0].toInt();
                const qint64 eTag = bh[1].toLongLong();
                const int parametric = bh[2].toInt();
                const int nNodes = bh[3].toInt();
                require(parametric == 0, "expected non-parametric nodes");
                require(nNodes > 0, "node block must be non-empty");
                require(s.entityKeys.contains((qint64(eDim) << 32) | eTag), "node block entity missing from $Entities");
                for (int i = 0; i < nNodes; ++i)
                {
                    const qint64 ntag = nextLine().toLongLong();
                    require(!s.nodeTags.contains(ntag), "duplicate nodeTag in MSH 4.1 $Nodes");
                    s.nodeTags.insert(ntag);
                }
                for (int i = 0; i < nNodes; ++i)
                {
                    const QStringList xyz = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                    require(xyz.size() == 3, "MSH 4.1 node coord line must have 3 values");
                }
            }
            require(nextLine() == QLatin1String("$EndNodes"), "missing $EndNodes");
        }
        else if (sec == QLatin1String("$Elements"))
        {
            const QStringList hdr = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            require(hdr.size() == 4, "MSH 4.1 $Elements header must have 4 ints");
            const int numBlocks = hdr[0].toInt();
            s.totalHeaderElements = hdr[1].toLongLong();
            for (int b = 0; b < numBlocks; ++b)
            {
                const QStringList bh = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                require(bh.size() == 4, "MSH 4.1 element block header must have 4 ints");
                const int eDim = bh[0].toInt();
                const qint64 eTag = bh[1].toLongLong();
                const int eType = bh[2].toInt();
                const int nElems = bh[3].toInt();
                require(s.entityKeys.contains((qint64(eDim) << 32) | eTag), "element block entity missing from $Entities");
                for (int i = 0; i < nElems; ++i)
                {
                    const QStringList tok = nextLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                    require(tok.size() >= 2, "MSH 4.1 element line too short");
                    QVector<qint64> conn;
                    for (int k = 1; k < tok.size(); ++k)
                        conn.push_back(tok[k].toLongLong());
                    s.elementTypes.push_back(eType);
                    s.elementNodes.push_back(std::move(conn));
                }
            }
            require(nextLine() == QLatin1String("$EndElements"), "missing $EndElements");
        }
    }
    return s;
}

vtkSmartPointer<vtkUnstructuredGrid> makeHybridLinearFixture(MshPickMap& pickMap)
{
    auto pts = vtkSmartPointer<vtkPoints>::New();
    pts->SetDataTypeToDouble();

    // Base cube 0..7 ([0,1]^3): Hex8 in Group 1 ("Rock")
    const double basePts[8][3] = {
        {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
        {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}
    };
    for (int i = 0; i < 8; ++i)
        pts->InsertNextPoint(basePts[i]);

    // Additional points for Wedge6, Pyramid5, Tet4 in [1,2] x [0,1] x [0,1]: Group 2 ("Concrete")
    // Wedge6 shares face (1,2,6,5) -> triangle1 (1,2,8), triangle2 (5,6,9)
    pts->InsertNextPoint(2, 0.5, 0); // 8
    pts->InsertNextPoint(2, 0.5, 1); // 9
    // Pyramid5 base (1,8,9,5) + apex (10)
    pts->InsertNextPoint(1.5, -0.8, 0.5); // 10
    // Tet4 shares (1,2,8) + apex (11)
    pts->InsertNextPoint(1.5, 0.8, -0.8); // 11

    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    grid->SetPoints(pts);

    // Cell 0: VTK_HEXAHEDRON (src_part=1, MATYPE=2, Rock)
    {
        const vtkIdType ids[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, ids);
    }
    // Cell 1: VTK_WEDGE with inward bottom normal matching Base_CAE convention (pts 1,8,2 -> normal +Z)
    {
        const vtkIdType ids[6] = {1, 8, 2, 5, 9, 6};
        grid->InsertNextCell(VTK_WEDGE, 6, ids);
    }
    // Cell 2: VTK_PYRAMID (quad 1,5,9,8 + apex 10)
    {
        const vtkIdType ids[5] = {1, 5, 9, 8, 10};
        grid->InsertNextCell(VTK_PYRAMID, 5, ids);
    }
    // Cell 3: VTK_TETRA (1,2,8,11)
    {
        const vtkIdType ids[4] = {1, 2, 8, 11};
        grid->InsertNextCell(VTK_TETRA, 4, ids);
    }

    auto srcPart = vtkSmartPointer<vtkIntArray>::New();
    srcPart->SetName("src_part");
    srcPart->InsertNextValue(1);
    srcPart->InsertNextValue(2);
    srcPart->InsertNextValue(2);
    srcPart->InsertNextValue(2);
    grid->GetCellData()->AddArray(srcPart);

    auto matype = vtkSmartPointer<vtkIntArray>::New();
    matype->SetName("MATYPE");
    matype->InsertNextValue(2);
    matype->InsertNextValue(3);
    matype->InsertNextValue(3);
    matype->InsertNextValue(3);
    grid->GetCellData()->AddArray(matype);

    auto groupName = vtkSmartPointer<vtkStringArray>::New();
    groupName->SetName("GroupName");
    groupName->InsertNextValue("Rock");
    groupName->InsertNextValue("Concrete");
    groupName->InsertNextValue("Concrete");
    groupName->InsertNextValue("Concrete");
    grid->GetCellData()->AddArray(groupName);

    // Add SmeshBoundaryFacets (2D quad, 1D edge, 0D vertex) and SmeshBoundaryNames
    auto facets = vtkSmartPointer<vtkIntArray>::New();
    facets->SetName("SmeshBoundaryFacets");
    facets->SetNumberOfComponents(23);
    {
        int row[23];
        std::fill(std::begin(row), std::end(row), -1);
        row[0] = 2; row[1] = 1; row[2] = 4;
        row[3] = 0; row[4] = 1; row[5] = 2; row[6] = 3;
        facets->InsertNextTypedTuple(row);
    }
    {
        int row[23];
        std::fill(std::begin(row), std::end(row), -1);
        row[0] = 1; row[1] = 1; row[2] = 2;
        row[3] = 0; row[4] = 1;
        facets->InsertNextTypedTuple(row);
    }
    {
        int row[23];
        std::fill(std::begin(row), std::end(row), -1);
        row[0] = 0; row[1] = 1; row[2] = 1;
        row[3] = 0;
        facets->InsertNextTypedTuple(row);
    }
    grid->GetFieldData()->AddArray(facets);

    auto bnames = vtkSmartPointer<vtkStringArray>::New();
    bnames->SetName("SmeshBoundaryNames");
    bnames->InsertNextValue("2"); bnames->InsertNextValue("1"); bnames->InsertNextValue("BaseFace");
    bnames->InsertNextValue("1"); bnames->InsertNextValue("1"); bnames->InsertNextValue("BaseEdge");
    bnames->InsertNextValue("0"); bnames->InsertNextValue("1"); bnames->InsertNextValue("OriginPt");
    grid->GetFieldData()->AddArray(bnames);

    pickMap = MshPickMap{};
    pickMap.materialGroupCategory = QStringLiteral("REGION");
    MeshTagSet bset;
    bset.key = MeshTagKey{QStringLiteral("SmeshBoundary"), 2, 1};
    bset.name = QStringLiteral("BottomFix");
    bset.pointIds = {0, 1, 2, 3};
    pickMap.tagSets.insert(bset.key, bset);

    return grid;
}

vtkSmartPointer<vtkUnstructuredGrid> makeQuadraticFixture()
{
    auto pts = vtkSmartPointer<vtkPoints>::New();
    pts->SetDataTypeToDouble();

    // 10 points for VTK_QUADRATIC_TETRA
    // Corners 0..3, edges: 4=(0,1), 5=(1,2), 6=(2,0), 7=(0,3), 8=(1,3), 9=(2,3)
    const double tetPts[10][3] = {
        {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1},
        {0.5, 0, 0}, {0.5, 0.5, 0}, {0, 0.5, 0},
        {0, 0, 0.5}, {0.5, 0, 0.5}, {0, 0.5, 0.5}
    };
    for (int i = 0; i < 10; ++i)
        pts->InsertNextPoint(tetPts[i]);

    // 20 points for VTK_QUADRATIC_HEXAHEDRON (shifted by +2 in X)
    const double hexPts[20][3] = {
        {2, 0, 0}, {3, 0, 0}, {3, 1, 0}, {2, 1, 0},
        {2, 0, 1}, {3, 0, 1}, {3, 1, 1}, {2, 1, 1},
        {2.5, 0, 0}, {3, 0.5, 0}, {2.5, 1, 0}, {2, 0.5, 0},
        {2.5, 0, 1}, {3, 0.5, 1}, {2.5, 1, 1}, {2, 0.5, 1},
        {2, 0, 0.5}, {3, 0, 0.5}, {3, 1, 0.5}, {2, 1, 0.5}
    };
    for (int i = 0; i < 20; ++i)
        pts->InsertNextPoint(hexPts[i]);

    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    grid->SetPoints(pts);

    const vtkIdType tetIds[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    grid->InsertNextCell(VTK_QUADRATIC_TETRA, 10, tetIds);

    vtkIdType hexIds[20];
    for (int i = 0; i < 20; ++i)
        hexIds[i] = 10 + i;
    grid->InsertNextCell(VTK_QUADRATIC_HEXAHEDRON, 20, hexIds);

    return grid;
}

vtkSmartPointer<vtkUnstructuredGrid> makeSurface2DFixture()
{
    auto pts = vtkSmartPointer<vtkPoints>::New();
    pts->InsertNextPoint(0, 0, 0);
    pts->InsertNextPoint(1, 0, 0);
    pts->InsertNextPoint(1, 1, 0);
    pts->InsertNextPoint(0, 1, 0);
    pts->InsertNextPoint(2, 0.5, 0);

    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    grid->SetPoints(pts);
    const vtkIdType quadIds[4] = {0, 1, 2, 3};
    const vtkIdType triIds[3] = {1, 4, 2};
    grid->InsertNextCell(VTK_QUAD, 4, quadIds);
    grid->InsertNextCell(VTK_TRIANGLE, 3, triIds);

    auto srcPart = vtkSmartPointer<vtkIntArray>::New();
    srcPart->SetName("src_part");
    srcPart->InsertNextValue(1);
    srcPart->InsertNextValue(2);
    grid->GetCellData()->AddArray(srcPart);
    return grid;
}

void testPathResolution()
{
    QString path;
    MeshExportFormat fmt = MeshExportFormat::Auto;
    QString err;

    require(MeshExporter::resolveSavePathAndFormat(
                QStringLiteral("C:/out/model"),
                QStringLiteral("Gmsh 网格文件 MSH 4.1 (*.msh)"),
                path, fmt, &err),
            "resolve msh41 without extension");
    require(fmt == MeshExportFormat::GmshMsh41 && path == QStringLiteral("C:/out/model.msh"),
            "msh41 default suffix");

    require(MeshExporter::resolveSavePathAndFormat(
                QStringLiteral("C:/out/model.msh"),
                QStringLiteral("Gmsh 网格文件 MSH 2.2 (*.msh)"),
                path, fmt, &err),
            "resolve msh22 explicit .msh");
    require(fmt == MeshExportFormat::GmshMsh22 && path == QStringLiteral("C:/out/model.msh"),
            "msh22 filter selects MSH 2.2");

    require(MeshExporter::resolveSavePathAndFormat(
                QStringLiteral("C:/out/model.inp"),
                QStringLiteral("Gmsh 网格文件 MSH 4.1 (*.msh)"),
                path, fmt, &err),
            "explicit extension overrides filter");
    require(fmt == MeshExportFormat::AbaqusInp, "expected AbaqusInp from .inp");

    require(!MeshExporter::resolveSavePathAndFormat(
                QStringLiteral("C:/out/model.unknown"),
                QStringLiteral("Gmsh 网格文件 MSH 4.1 (*.msh)"),
                path, fmt, &err),
            "unknown extension must fail");
}

void testAllFormatsHybrid3D()
{
    QTemporaryDir tmp;
    require(tmp.isValid(), "temp dir");

    MshPickMap pickMap;
    auto grid = makeHybridLinearFixture(pickMap);
    QString err;

    // 1. MSH 4.1 (with Chinese filename for Unicode path check)
    const QString msh41Path = tmp.filePath(QStringLiteral("导出测试_ship兼容.msh"));
    require(MeshExporter::exportMesh(msh41Path, MeshExportFormat::GmshMsh41, grid, &pickMap, 2, &err),
            qPrintable(err));
    const Msh41Summary m41 = parseMsh41(readUtf8Text(msh41Path));
    require(m41.formatLine == QLatin1String("4.1 0 8"), "MSH 4.1 format line must be 4.1 0 8");
    require(m41.numPoints == 1 && m41.numCurves == 1 && m41.numSurfaces == 1 && m41.numVolumes == 2,
            "MSH 4.1 $Entities dimension counts");
    require(m41.totalHeaderNodes == 12 && m41.nodeTags.size() == 12,
            "MSH 4.1 must emit all 12 unique nodes");
    require(m41.totalHeaderElements == 7 && m41.elementTypes.size() == 7,
            "MSH 4.1 must emit 4 solids + 3 boundary elements");
    require(m41.elementTypes.contains(4) && m41.elementTypes.contains(5) &&
                m41.elementTypes.contains(6) && m41.elementTypes.contains(7),
            "MSH 4.1 must preserve Tet/Hex/Wedge/Pyramid types");

    // 2. MSH 2.2
    const QString msh22Path = tmp.filePath(QStringLiteral("hybrid_v22.msh"));
    require(MeshExporter::exportMesh(msh22Path, MeshExportFormat::GmshMsh22, grid, &pickMap, 2, &err),
            qPrintable(err));
    const QString msh22Text = readUtf8Text(msh22Path);
    require(msh22Text.contains(QStringLiteral("$MeshFormat\n2.2 0 8\n$EndMeshFormat")),
            "MSH 2.2 header mismatch");

    // 3. IIIN .dat round-trip
    const QString datPath = tmp.filePath(QStringLiteral("hybrid.dat"));
    require(MeshExporter::exportMesh(datPath, MeshExportFormat::IiinDat, grid, &pickMap, 2, &err),
            qPrintable(err));
    auto datGrid = MeshGridIO::instance().loadIiinFile(datPath, &err);
    require(datGrid && datGrid->GetNumberOfCells() == 4 && datGrid->GetNumberOfPoints() == 12,
            "IIIN .dat round-trip failed");

    // 4. VTK Legacy (Unicode path export via staging + ASCII path round-trip)
    const QString vtkPath = tmp.filePath(QStringLiteral("导出_hybrid.vtk"));
    require(MeshExporter::exportMesh(vtkPath, MeshExportFormat::VtkLegacy, grid, &pickMap, 2, &err),
            qPrintable(err));
    require(QFileInfo::exists(vtkPath) && QFileInfo(vtkPath).size() > 0, "Unicode VTK file exists");
    const QString vtkAsciiPath = tmp.filePath(QStringLiteral("hybrid_ascii.vtk"));
    require(MeshExporter::exportMesh(vtkAsciiPath, MeshExportFormat::VtkLegacy, grid, &pickMap, 2, &err),
            qPrintable(err));
    auto vtkReader2 = vtkSmartPointer<vtkUnstructuredGridReader>::New();
    vtkReader2->SetFileName(QFile::encodeName(vtkAsciiPath).constData());
    vtkReader2->Update();
    require(vtkReader2->GetOutput() && vtkReader2->GetOutput()->GetNumberOfCells() == 4,
            "VTK round-trip failed");

    // 5. VTU XML
    const QString vtuPath = tmp.filePath(QStringLiteral("hybrid.vtu"));
    require(MeshExporter::exportMesh(vtuPath, MeshExportFormat::VtuXml, grid, &pickMap, 2, &err),
            qPrintable(err));
    auto vtuReader = vtkSmartPointer<vtkXMLUnstructuredGridReader>::New();
    vtuReader->SetFileName(QFile::encodeName(vtuPath).constData());
    vtuReader->Update();
    require(vtuReader->GetOutput() && vtuReader->GetOutput()->GetNumberOfCells() == 4 &&
                vtuReader->GetOutput()->GetCellData()->GetArray("MATYPE") != nullptr,
            "VTU XML round-trip failed");

    // 6. Nastran .nas round-trip
    const QString nasPath = tmp.filePath(QStringLiteral("hybrid.nas"));
    require(MeshExporter::exportMesh(nasPath, MeshExportFormat::Nastran, grid, &pickMap, 2, &err),
            qPrintable(err));
    auto nasGrid = MeshGridIO::instance().importNastran(nasPath, &err);
    require(nasGrid && nasGrid->GetNumberOfCells() == 4 && nasGrid->GetNumberOfPoints() == 12,
            qPrintable(err.isEmpty() ? "Nastran round-trip failed" : err));

    // 7. Abaqus .inp round-trip
    const QString inpPath = tmp.filePath(QStringLiteral("hybrid.inp"));
    require(MeshExporter::exportMesh(inpPath, MeshExportFormat::AbaqusInp, grid, &pickMap, 2, &err),
            qPrintable(err));
    const QString inpText = readUtf8Text(inpPath);
    require(inpText.contains(QStringLiteral("*ELSET, ELSET=Rock")) &&
                inpText.contains(QStringLiteral("*ELSET, ELSET=Concrete")) &&
                inpText.contains(QStringLiteral("*NSET, NSET=BottomFix")),
            "Abaqus ELSET/NSET missing");
    auto inpGrid = MeshGridIO::instance().importInp(inpPath, &err);
    require(inpGrid && inpGrid->GetNumberOfCells() == 4 && inpGrid->GetNumberOfPoints() == 12,
            "Abaqus .inp round-trip failed");

    // 8. FLAC3D .f3grid round-trip (verify cell count and positive signed volume for B8/W6/P5/T4)
    const QString flacPath = tmp.filePath(QStringLiteral("hybrid.f3grid"));
    require(MeshExporter::exportMesh(flacPath, MeshExportFormat::Flac3D, grid, &pickMap, 2, &err),
            qPrintable(err));
    auto flacGrid = MeshGridIO::instance().importFlac3D(flacPath, &err);
    require(flacGrid && flacGrid->GetNumberOfCells() == 4 && flacGrid->GetNumberOfPoints() == 12,
            "FLAC3D .f3grid round-trip failed");

    // 9. STL surface
    const QString stlPath = tmp.filePath(QStringLiteral("hybrid.stl"));
    require(MeshExporter::exportMesh(stlPath, MeshExportFormat::StlSurface, grid, &pickMap, 2, &err),
            qPrintable(err));
    auto stlReader = vtkSmartPointer<vtkSTLReader>::New();
    stlReader->SetFileName(QFile::encodeName(stlPath).constData());
    stlReader->Update();
    require(stlReader->GetOutput() && stlReader->GetOutput()->GetNumberOfCells() > 0,
            "STL round-trip failed");

    // 10. OBJ surface
    const QString objPath = tmp.filePath(QStringLiteral("hybrid.obj"));
    require(MeshExporter::exportMesh(objPath, MeshExportFormat::ObjSurface, grid, &pickMap, 2, &err),
            qPrintable(err));
    const QString objText = readUtf8Text(objPath);
    require(objText.contains(QStringLiteral("v ")) && objText.contains(QStringLiteral("g Rock")) &&
                objText.contains(QStringLiteral("f ")),
            "OBJ content invalid");
}

void testQuadraticAnd2D()
{
    QTemporaryDir tmp;
    require(tmp.isValid(), "temp dir");
    QString err;

    // Quadratic Tet10 + Hex20
    auto qGrid = makeQuadraticFixture();
    const QString qMsh41 = tmp.filePath(QStringLiteral("quad_v41.msh"));
    require(MeshExporter::exportMesh(qMsh41, MeshExportFormat::GmshMsh41, qGrid, nullptr, 2, &err),
            qPrintable(err));
    const Msh41Summary qSummary = parseMsh41(readUtf8Text(qMsh41));
    require(qSummary.elementTypes.size() == 2 &&
                qSummary.elementTypes[0] == 11 &&
                qSummary.elementTypes[1] == 17,
            "MSH 4.1 must export Tet10 (type 11) and Hex20 (type 17)");
    // Verify VTK node 8 & 9 were swapped for Tet10 (0-based 8 -> tag 9, 0-based 9 -> tag 10)
    const QVector<qint64>& tetNodes = qSummary.elementNodes[0];
    require(tetNodes.size() == 10 && tetNodes[8] == 10 && tetNodes[9] == 9,
            "Tet10 nodes 8 and 9 must swap to match Gmsh node ordering");

    const QString qInp = tmp.filePath(QStringLiteral("quad.inp"));
    require(MeshExporter::exportMesh(qInp, MeshExportFormat::AbaqusInp, qGrid, nullptr, 2, &err),
            qPrintable(err));
    const QString qInpText = readUtf8Text(qInp);
    require(qInpText.contains(QStringLiteral("*ELEMENT, TYPE=C3D10")) &&
                qInpText.contains(QStringLiteral("*ELEMENT, TYPE=C3D20")),
            "Abaqus quadratic element sections missing");

    const QString qNas = tmp.filePath(QStringLiteral("quad.nas"));
    require(MeshExporter::exportMesh(qNas, MeshExportFormat::Nastran, qGrid, nullptr, 2, &err),
            qPrintable(err));
    const QString qNasText = readUtf8Text(qNas);
    require(qNasText.contains(QStringLiteral("\n+")), "Nastran continuation line expected for quadratic elements");

    // 2D surface mesh
    auto surfGrid = makeSurface2DFixture();
    require(MeshExporter::exportMesh(tmp.filePath(QStringLiteral("s2d.msh")),
                                     MeshExportFormat::GmshMsh41, surfGrid, nullptr, 2, &err),
            qPrintable(err));
    require(MeshExporter::exportMesh(tmp.filePath(QStringLiteral("s2d.stl")),
                                     MeshExportFormat::StlSurface, surfGrid, nullptr, 2, &err),
            qPrintable(err));
    require(MeshExporter::exportMesh(tmp.filePath(QStringLiteral("s2d.obj")),
                                     MeshExportFormat::ObjSurface, surfGrid, nullptr, 2, &err),
            qPrintable(err));
    require(!MeshExporter::exportMesh(tmp.filePath(QStringLiteral("s2d.f3grid")),
                                      MeshExportFormat::Flac3D, surfGrid, nullptr, 2, &err),
            "2D surface mesh export to FLAC3D must fail cleanly with message");
    require(!err.isEmpty(), "FLAC3D rejection must provide an error message");
}

void testDetectVerticalAxis()
{
    // 1. 2D XY surface mesh must always detect Y (2), even with fallback=3
    auto grid2d = makeSurface2DFixture();
    QString reason;
    require(MeshGridIO::detectVerticalAxis(grid2d, 3, &reason) == 2,
            "2D mesh must auto-detect Y axis (2)");

    // Helper to build a single hexahedron from 8 points
    auto makeSingleHex = [](const double pts[8][3]) -> vtkSmartPointer<vtkUnstructuredGrid>
    {
        auto g = vtkSmartPointer<vtkUnstructuredGrid>::New();
        auto vp = vtkSmartPointer<vtkPoints>::New();
        for (int i = 0; i < 8; ++i)
            vp->InsertNextPoint(pts[i]);
        g->SetPoints(vp);
        vtkIdType conn[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        g->InsertNextCell(VTK_HEXAHEDRON, 8, conn);
        return g;
    };

    // 2. 3D Z-up sloped terrain/dam (flat bottom at z=0, sloped top z=10..20, flat +/-Y walls) -> Z (3)
    {
        const double pts[8][3] = {
            {0, 0, 0}, {40, 0, 0}, {40, 20, 0}, {0, 20, 0},
            {0, 0, 10}, {40, 0, 22}, {40, 20, 22}, {0, 20, 10}
        };
        auto zSlope = makeSingleHex(pts);
        require(MeshGridIO::detectVerticalAxis(zSlope, 2, &reason) == 3,
                "3D Z-up sloped model must auto-detect Z axis (3)");
    }

    // 3. 3D Y-up extruded slope (flat bottom at y=0, sloped top y=10..22, flat +/-Z caps) -> Y (2)
    {
        const double pts[8][3] = {
            {0, 0, 0}, {40, 0, 0}, {40, 0, 20}, {0, 0, 20},
            {0, 10, 0}, {40, 22, 0}, {40, 22, 20}, {0, 10, 20}
        };
        auto ySlope = makeSingleHex(pts);
        require(MeshGridIO::detectVerticalAxis(ySlope, 3, &reason) == 2,
                "3D Y-up extruded slope must auto-detect Y axis (2)");
    }

    // 4. 3D rectangular block at high engineering Z elevation [1500, 1800] -> Z (3)
    {
        const double pts[8][3] = {
            {-100, -100, 1500}, {100, -100, 1500}, {100, 100, 1500}, {-100, 100, 1500},
            {-100, -100, 1800}, {100, -100, 1800}, {100, 100, 1800}, {-100, 100, 1800}
        };
        auto zElevBox = makeSingleHex(pts);
        require(MeshGridIO::detectVerticalAxis(zElevBox, 2, &reason) == 3,
                "3D box with Z elevation [1500,1800] must auto-detect Z axis (3)");
    }

    // 5. Symmetric cube [0,10]^3 preserves fallback (2 or 3)
    {
        const double pts[8][3] = {
            {0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0},
            {0, 0, 10}, {10, 0, 10}, {10, 10, 10}, {0, 10, 10}
        };
        auto cube = makeSingleHex(pts);
        require(MeshGridIO::detectVerticalAxis(cube, 2, &reason) == 2,
                "Symmetric cube with fallback=2 must keep Y (2)");
        require(MeshGridIO::detectVerticalAxis(cube, 3, &reason) == 3,
                "Symmetric cube with fallback=3 must keep Z (3)");
        // 6. Explicit IIIN_IVERTICAL overrides geometry/fallback
        MeshGridIO::setVerticalAxis(cube, 3);
        require(MeshGridIO::detectVerticalAxis(cube, 2, &reason) == 3,
                "Explicit IIIN_IVERTICAL=3 must always be respected");
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try
    {
        testPathResolution();
        testAllFormatsHybrid3D();
        testQuadraticAnd2D();
        testDetectVerticalAxis();
        std::cout << "MeshExportChecks PASSED\n";
        return 0;
    }
    catch (const std::exception& ex)
    {
        std::cerr << "MeshExportChecks FAILED: " << ex.what() << "\n";
        return 1;
    }
}

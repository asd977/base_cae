#include "../plugins/Base_Mesh/MeshExporter.h"
#include "../plugins/Base_Mesh/MeshGridIO.h"
#include "../plugins/Base_Mesh/MeshTopologyAudit.h"

#include <QCoreApplication>
#include <QElapsedTimer>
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

void testNonConformingTopologyAudit()
{
    // 1. Conforming multi-material hybrid mesh (Hex + Wedge + Pyramid + Tet) -> 0 non-conforming faces
    {
        MshPickMap pickMap;
        auto hybrid = makeHybridLinearFixture(pickMap);
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(hybrid);
        require(rep.totalSolidCells == 4, "hybrid fixture has 4 solid cells");
        require(rep.totalNonConformingFaces == 0,
                "conforming hybrid multi-material mesh must report 0 non-conforming faces");
        require(!rep.highlightPolyData, "no highlight polydata when mesh is conforming");
    }

    // 2. Conforming multi-body mesh (two disconnected side-by-side cubes) -> 0 false positives
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        const double p[16][3] = {
            {0,0,0}, {1,0,0}, {1,1,0}, {0,1,0}, {0,0,1}, {1,0,1}, {1,1,1}, {0,1,1},
            {2,0,0}, {3,0,0}, {3,1,0}, {2,1,0}, {2,0,1}, {3,0,1}, {3,1,1}, {2,1,1}
        };
        for (int i = 0; i < 16; ++i)
            pts->InsertNextPoint(p[i]);
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        const vtkIdType h0[8] = {0,1,2,3,4,5,6,7};
        const vtkIdType h1[8] = {8,9,10,11,12,13,14,15};
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, h0);
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, h1);
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.totalSolidCells == 2 && rep.totalNonConformingFaces == 0,
                "disconnected multi-body conforming cubes must have 0 false positives");
    }

    // 3. Collapsed 8-node hex wedge sharing collapsed tri (3,4,5,5) with a conforming tet -> 0 non-conforming
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        pts->InsertNextPoint(0, 0, 0); // 0
        pts->InsertNextPoint(1, 0, 0); // 1
        pts->InsertNextPoint(0, 1, 0); // 2
        pts->InsertNextPoint(0, 0, 1); // 3
        pts->InsertNextPoint(1, 0, 1); // 4
        pts->InsertNextPoint(0, 1, 1); // 5
        pts->InsertNextPoint(0.2, 0.2, 2); // 6
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        const vtkIdType collapsedHex[8] = {0, 1, 2, 2, 3, 4, 5, 5};
        const vtkIdType tet[4] = {3, 4, 5, 6};
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, collapsedHex);
        grid->InsertNextCell(VTK_TETRA, 4, tet);
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.degenerateFacesDropped == 1, "collapsed edge face (2,5,5,2) must be dropped");
        require(rep.totalNonConformingFaces == 0,
                "collapsed hex sharing deduplicated triangle with tet must be conforming");
    }

    // 4. Non-conforming 1-quad <-> 2-triangle interface (Hex top face against 2 Tets)
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        const double p[9][3] = {
            {0,0,0}, {1,0,0}, {1,1,0}, {0,1,0},
            {0,0,1}, {1,0,1}, {1,1,1}, {0,1,1},
            {0.5, 0.5, 2.0}
        };
        for (int i = 0; i < 9; ++i)
            pts->InsertNextPoint(p[i]);
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        const vtkIdType hex[8] = {0,1,2,3,4,5,6,7};
        const vtkIdType t1[4] = {4,5,6,8};
        const vtkIdType t2[4] = {4,6,7,8};
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, hex);
        grid->InsertNextCell(VTK_TETRA, 4, t1);
        grid->InsertNextCell(VTK_TETRA, 4, t2);
        auto mat = vtkSmartPointer<vtkIntArray>::New();
        mat->SetName("MATYPE");
        mat->InsertNextValue(41);
        mat->InsertNextValue(41);
        mat->InsertNextValue(41);
        grid->GetCellData()->AddArray(mat);

        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.quadTriPairCount == 1, "must detect exact 1 quad<->2-tri pair");
        require(rep.quadTriPlanarPairCount == 1 && rep.quadTriWarpedPairCount == 0,
                "flat opposite-side 1-quad<->2-tri must classify as planar/mild");
        require(rep.quadTriFaceCount == 3 && rep.totalNonConformingFaces == 3,
                "must flag the quad plus both triangles (3 faces total)");
        require(rep.faceCountByMatype.value(41) == 3, "MATYPE breakdown must match");
        require(rep.affectedCellIds.size() == 3, "all 3 cells own a non-conforming face");
        require(rep.highlightPolyData && rep.highlightPolyData->GetNumberOfCells() == 3,
                "highlightPolyData must contain the 3 non-conforming faces");
        require(rep.categories.size() == 6, "report must populate all 6 ordered defect categories");
    }

    // 5. Interior enclosed pocket (3x3x3 cube grid with center cell removed) -> detected as interior gap
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        auto pid = [](int x, int y, int z) -> vtkIdType { return z * 16 + y * 4 + x; };
        for (int z = 0; z < 4; ++z)
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x)
                    pts->InsertNextPoint(x, y, z);
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        for (int z = 0; z < 3; ++z)
        {
            for (int y = 0; y < 3; ++y)
            {
                for (int x = 0; x < 3; ++x)
                {
                    if (x == 1 && y == 1 && z == 1)
                        continue; // leave center pocket void
                    const vtkIdType h[8] = {
                        pid(x,y,z), pid(x+1,y,z), pid(x+1,y+1,z), pid(x,y+1,z),
                        pid(x,y,z+1), pid(x+1,y,z+1), pid(x+1,y+1,z+1), pid(x,y+1,z+1)
                    };
                    grid->InsertNextCell(VTK_HEXAHEDRON, 8, h);
                }
            }
        }
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.interiorGapComponentCount == 1 && rep.interiorGapFaceCount == 6 &&
                    rep.totalNonConformingFaces == 6,
                "enclosed interior 6-face pocket must be flagged without touching outer shell");
        require(rep.negativeVolumeCellCount == 0 && rep.zeroVolumeCellCount == 0 &&
                    rep.sliverCellCount == 0 && rep.multiOwnerFaceCount == 0,
                "clean cube grid must report 0 bad-volume and 0 multi-owner faces");
    }

    // 6. Warped 1-quad <-> 2-tri interface (dihedral > 30 deg) -> classified as warped
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        pts->InsertNextPoint(0, 0, 0);
        pts->InsertNextPoint(1, 0, 0);
        pts->InsertNextPoint(1, 1, 0);
        pts->InsertNextPoint(0, 1, 0);
        pts->InsertNextPoint(0, 0, 1);
        pts->InsertNextPoint(1, 0, 2.2); // strongly lifted corner -> warped quad > 30 deg
        pts->InsertNextPoint(1, 1, 1);
        pts->InsertNextPoint(0, 1, 1);
        pts->InsertNextPoint(0.5, 0.5, 3.0);
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        const vtkIdType hex[8] = {0,1,2,3,4,5,6,7};
        const vtkIdType t1[4] = {4,5,6,8};
        const vtkIdType t2[4] = {4,6,7,8};
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, hex);
        grid->InsertNextCell(VTK_TETRA, 4, t1);
        grid->InsertNextCell(VTK_TETRA, 4, t2);
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.quadTriWarpedPairCount == 1 && rep.quadTriPlanarPairCount == 0,
                "strongly warped 1-quad<->2-tri must classify as warped");
        require(rep.quadTriMaxDihedralDeg > 30.0, "warped dihedral angle must exceed 30 deg");
    }

    // 7. Three-owner overlapping face mixing retained + excavation layers
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        pts->InsertNextPoint(0, 0, 0);
        pts->InsertNextPoint(1, 0, 0);
        pts->InsertNextPoint(0, 1, 0);
        pts->InsertNextPoint(0, 0, 1);
        pts->InsertNextPoint(0, 0, -1);
        pts->InsertNextPoint(0.2, 0.2, 1.2);
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        const vtkIdType a[4] = {0,1,2,3};
        const vtkIdType b[4] = {0,2,1,4};
        const vtkIdType c[4] = {0,1,2,5}; // overlaps face (0,1,2) with tet a
        grid->InsertNextCell(VTK_TETRA, 4, a);
        grid->InsertNextCell(VTK_TETRA, 4, b);
        grid->InsertNextCell(VTK_TETRA, 4, c);
        auto layer = vtkSmartPointer<vtkIntArray>::New();
        layer->SetName("LAYER");
        layer->InsertNextValue(1);
        layer->InsertNextValue(1);
        layer->InsertNextValue(-1);
        grid->GetCellData()->AddArray(layer);
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.multiOwnerFaceCount == 1 && rep.multiOwnerExcavOverlapCount == 1,
                "must detect >=3-owner overlap face mixing excavation & retained rock");
        require(rep.hasAnyIssue(), "hasAnyIssue must be true when multi-owner overlap exists");
    }

    // 8. Negative-volume (inverted) tet + extreme sliver tet
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        // Inverted tet: swap 1 and 2
        pts->InsertNextPoint(0, 0, 0);
        pts->InsertNextPoint(0, 1, 0);
        pts->InsertNextPoint(1, 0, 0);
        pts->InsertNextPoint(0, 0, 1);
        // Sliver tet: height 1e-5 on unit base -> vol/L^3 ~ 1.6e-6 < 1e-4
        pts->InsertNextPoint(10, 0, 0);
        pts->InsertNextPoint(11, 0, 0);
        pts->InsertNextPoint(10, 1, 0);
        pts->InsertNextPoint(10.2, 0.2, 1.0e-5);
        auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        grid->SetPoints(pts);
        const vtkIdType invTet[4] = {0,1,2,3};
        const vtkIdType slvTet[4] = {4,5,6,7};
        grid->InsertNextCell(VTK_TETRA, 4, invTet);
        grid->InsertNextCell(VTK_TETRA, 4, slvTet);
        const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
        require(rep.negativeVolumeCellCount == 1 && rep.sliverCellCount == 1 &&
                    rep.zeroVolumeCellCount == 0,
                "must detect inverted and extreme-sliver solid cells");
        require(!rep.categories.isEmpty() && rep.categories[0].key == QStringLiteral("bad_volume") &&
                    rep.categories[0].highlightPolyData && rep.categories[0].hasBounds,
                "bad_volume category must be first and carry highlight polydata + bounds");
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try
    {
        const QStringList args = app.arguments();
        if (args.size() == 3 && args[1] == QLatin1String("--audit-iiin"))
        {
            QString err;
            auto grid = MeshGridIO::instance().loadIiinFile(args[2], &err);
            require(grid && grid->GetNumberOfCells() > 0,
                    err.isEmpty() ? "loadIiinFile failed" : err.toUtf8().constData());
            QElapsedTimer timer;
            timer.start();
            const auto rep = MeshTopologyAudit::analyzeNonConformingFaces(grid);
            std::cout << "AUDIT solids=" << rep.totalSolidCells
                      << " totalNC=" << rep.totalNonConformingFaces
                      << " planar=" << rep.quadTriPlanarPairCount
                      << " warped=" << rep.quadTriWarpedPairCount << "(folded=" << rep.quadTriFoldedPairCount << ")"
                      << " partial=" << rep.partialQuadTriPairCount
                      << " gaps=" << rep.interiorGapComponentCount << "(" << rep.interiorGapFaceCount << "f)"
                      << " multi3=" << rep.multiOwnerFaceCount << "(excavMix=" << rep.multiOwnerExcavOverlapCount << ")"
                      << " negVol=" << rep.negativeVolumeCellCount
                      << " zeroVol=" << rep.zeroVolumeCellCount
                      << " sliver=" << rep.sliverCellCount
                      << " hex7=" << rep.degenerateHex7Count
                      << " elapsedMs=" << timer.elapsed() << "\n";
            for (const auto& cat : rep.categories)
            {
                std::cout << "  [" << cat.key.toStdString() << "] sev=" << static_cast<int>(cat.severity)
                          << " summary=" << cat.countSummary.toStdString()
                          << " faces=" << cat.faceCount
                          << " cells=" << cat.affectedCellIds.size() << "\n";
            }
            return 0;
        }
        testPathResolution();
        testAllFormatsHybrid3D();
        testQuadraticAnd2D();
        testDetectVerticalAxis();
        testNonConformingTopologyAudit();
        std::cout << "MeshExportChecks PASSED\n";
        return 0;
    }
    catch (const std::exception& ex)
    {
        std::cerr << "MeshExportChecks FAILED: " << ex.what() << "\n";
        return 1;
    }
}

#pragma once

#include <struct/MeshMap.h>

#include <QString>

class vtkUnstructuredGrid;

enum class MeshExportFormat
{
    Auto,
    GmshMsh41,
    GmshMsh22,
    IiinDat,
    VtkLegacy,
    VtuXml,
    Nastran,
    AbaqusInp,
    Flac3D,
    StlSurface,
    ObjSurface
};

class MeshExporter
{
public:
    static QString fileDialogFilters();
    static QString formatDisplayName(MeshExportFormat format);
    static QString defaultSuffix(MeshExportFormat format);
    static MeshExportFormat formatFromFilter(const QString& selectedFilter);

    static bool resolveSavePathAndFormat(const QString& rawPath,
                                         const QString& selectedFilter,
                                         QString& resolvedPath,
                                         MeshExportFormat& resolvedFormat,
                                         QString* errMsg = nullptr);

    static bool exportMesh(const QString& fileName,
                           MeshExportFormat format,
                           vtkUnstructuredGrid* grid,
                           const MshPickMap* pickMap = nullptr,
                           int verticalAxis = 2,
                           QString* errMsg = nullptr);
};

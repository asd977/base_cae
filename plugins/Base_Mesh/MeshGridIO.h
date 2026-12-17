#pragma once

#include <struct/MeshMap.h>
#include <vtkSmartPointer.h>

#include <QString>

class vtkUnstructuredGrid;

class MeshGridIO
{
  public:
    // ===== 单例入口 =====
    static MeshGridIO& instance();

    // 禁止拷贝/移动
    MeshGridIO(const MeshGridIO&) = delete;
    MeshGridIO& operator=(const MeshGridIO&) = delete;
    MeshGridIO(MeshGridIO&&) = delete;
    MeshGridIO& operator=(MeshGridIO&&) = delete;

  private:
    // ===== 构造/析构私有化 =====
    MeshGridIO() = default;
    ~MeshGridIO() = default;

  public:
    // 读取 IIIN：兼容旧 KETYPE=6 的 8 槽位退化实体，并在 CAE 内部规范化为
    // 标准 VTK Tet/Pyramid/Wedge/Hex；无标准等价但面拓扑闭合时转 Polyhedron。
    vtkSmartPointer<vtkUnstructuredGrid> loadIiinFile(const QString& fileName,
                                                      QString* errMsg = nullptr);
    vtkSmartPointer<vtkUnstructuredGrid> importFlac3D(const QString& fileName,
                                                      QString* errMsg = nullptr);
    vtkSmartPointer<vtkUnstructuredGrid> importInp(const QString& fileName,
                                                   QString* errMsg = nullptr);
    vtkSmartPointer<vtkUnstructuredGrid> importNastran(const QString& fileName,
                                                       QString* errMsg = nullptr);
    // 求解器专用 IIIN.DAT 导出：旧 KETYPE=6 单元恢复原 8 槽位连接；
    // 标准混合 Tet/Pyramid/Wedge/Hex 也仅在 Solver 出口适配为当前 8 槽位协议。
    // MSH/VTK 等通用导出仍保持标准拓扑，不受这里影响。
    bool exportIiinFile(const QString& fileName, vtkUnstructuredGrid* grid,
                        QString* errMsg = nullptr, int verticalAxis = 0) const;

    static int verticalAxisOfGrid(vtkUnstructuredGrid* grid, int fallback = 2);
    static int detectVerticalAxis(vtkUnstructuredGrid* grid, int fallback = 2,
                                  QString* reason = nullptr);
    static void setVerticalAxis(vtkUnstructuredGrid* grid, int axis);
    static int objectTypeOfGrid(vtkUnstructuredGrid* grid, int fallback = 0);
    static void setObjectType(vtkUnstructuredGrid* grid, int objectType);

    static QString defaultIiinOutputPath(const QString& sourceFile);

    MshPickMap getMeshMap();
    const MshPickMap& getMeshMapRef() const;
    MshPickMap& getMeshMapMutable();
    void finalizeMeshMapChange(bool normalizeBoundaries = false);
    void setMeshMap(const MshPickMap& pickMap);

  private:
    vtkSmartPointer<vtkUnstructuredGrid> loadFlac3dGrid(const QString& fileName) const;
    vtkSmartPointer<vtkUnstructuredGrid> loadAbaqusInpGrid(const QString& fileName);
    vtkSmartPointer<vtkUnstructuredGrid> loadAnsysInpGrid(const QString& fileName,
                                                         QString* errMsg = nullptr);

    // 确保网格上有这些数组：point: node_id；cell:
    // MATYPE/LAYER/KETYPE/TOPOLOGY_TYPE/elem_id/src_part/TAIL1/TAIL2
    void ensureDefaultArrays(vtkUnstructuredGrid* grid) const;

    void clearPickMap();

    MshPickMap m_mshPickMap;
};

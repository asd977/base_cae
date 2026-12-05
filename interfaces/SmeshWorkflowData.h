#pragma once
#include <QString>
#include <QVector>
#include <QVector3D>

// Shared values for persisted UI choices and the automatic planner.
namespace SmeshMeshOptions {
    enum AlgorithmMode { Inherit = 0, ForceTet = 1, MappedHex = 2, AutoSweep = 3, RadialSweep = 4 };
    enum DecomposeStrategy {
        Stepped = 1 << 0, Revolved = 1 << 1, CurvedPath = 1 << 2,
        MultiHole = 1 << 3, CrossSection = 1 << 4, OGrid = 1 << 5,
        All = Stepped | Revolved | CurvedPath | MultiHole | CrossSection | OGrid
    };
}

// Explicit topology indices; OCC history carries them through mesh preparation.
struct SmeshEntityReference {
    int dimension = 3;
    int entityId = 0;
    int parentRegion = 0; // nonzero for a partition-local face index
};

struct SmeshSubmeshSettings {
    QString uuid;
    QString parentUuid;
    QString name;
    int dimension = 3;
    QVector<int> entityIds;
    QVector<SmeshEntityReference> entities;
    // Negative settings inherit the nearest enclosing domain / parent Mesh.
    double maxSize = -1.0;
    double minSize = -1.0;
    int fineness = -1;
    int optimize = -1;
    int surfaceCurvature = -1;
    bool surfaceSizing = true;
    int edgeSegments = 0;
    double edgeBias = 1.0;
    int curvatureSegments = 0;
    // 0 = 跟随整体（仅控制尺寸，不改变自动MappedHex/Sweep算法）
    // 1 = 强制四面体（禁用所选体/面的自动六面体/扫掠）
    int algorithmMode = SmeshMeshOptions::Inherit;
    bool allowAutoDecompose = true;
};

struct SmeshSweepSettings {
    QString uuid;
    QString name;
    int volumeId = 0;
    int sourceFaceId = 0;
    int targetFaceId = 0;
    SmeshEntityReference volume;
    SmeshEntityReference source;
    SmeshEntityReference target;
    int layers = 10;
    double sourceSize = 5.0;
    bool quadrangleSource = true;
    bool partitionRegion = false;
};

// Cutters apply to a temporary meshing copy, never the project CAD.
struct SmeshPartitionSettings {
    bool enabled = true;
    int axis = 0;
    double coordinate = 0.0;
    QVector3D origin;
    QVector3D normal;
    SmeshEntityReference target;
    int targetVolumeUiId = 0;
    int sourceFaceUiId = 0;
    QVector3D planeOrigin() const {
        if(axis==3)return origin;
        return axis==0?QVector3D(coordinate,0,0):axis==1?QVector3D(0,coordinate,0):QVector3D(0,0,coordinate);
    }
    QVector3D planeNormal() const {
        return axis==3?normal.normalized():axis==0?QVector3D(1,0,0):axis==1?QVector3D(0,1,0):QVector3D(0,0,1);
    }
};

// Regional algorithm override configured under 扫掠/六面体设置.
struct SmeshRegionalMethodSettings {
    QString name;
    int volumeUiId = 0;
    SmeshEntityReference volume;
    int algorithmMode = SmeshMeshOptions::MappedHex; // MappedHex / AutoSweep / RadialSweep
    bool allowAutoDecompose = true;
    double maxSize = -1.0; // <= 0 inherits global or volume sizing
};

struct SmeshWorkflowSettings {
    QString meshUuid;
    QVector<SmeshSubmeshSettings> submeshes;
    QVector<SmeshSweepSettings> sweeps;
    QVector<SmeshPartitionSettings> partitions;
    QVector<SmeshRegionalMethodSettings> regionalMethods;
    bool preferHex = true;
    QString computeSubmeshUuid; // empty = rebuild the whole parent Mesh
};

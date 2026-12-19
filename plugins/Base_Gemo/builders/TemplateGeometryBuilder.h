#pragma once

#include "geometry_global.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <TopoDS_Shape.hxx>

enum class CavernSectionType : int
{
    ArchWall = 0,         // 圆拱直墙（城门洞）
    Horseshoe = 1,        // 马蹄形（曲墙仰拱底）
    Circular = 2,         // 圆形隧洞
    CraneBeamArchWall = 3 // 岩锚吊车梁城门洞
};

enum class CavernLayoutType : int
{
    Single = 0,       // 单洞室
    TwinParallel = 1, // 双洞并行（主洞 + 副洞）
    CrossBranch = 2   // T 型交叉洞室（主洞 + 垂直支洞）
};

struct GEOMETRY_EXPORT CavernTemplateParams
{
    CavernSectionType sectionType = CavernSectionType::ArchWall;
    CavernLayoutType layoutType = CavernLayoutType::Single;
    double span = 18.0;
    double wallHeight = 12.0;
    double archHeight = 4.5;
    double length = 80.0;
    int stageCount = 4;
    double sideRock = 25.0;
    double topRock = 25.0;
    double bottomRock = 15.0;
    // 岩锚吊车梁岩台参数
    double craneBenchWidth = 1.8;
    double craneBenchHeight = 3.0;
    // 双洞并行参数
    double pillarWidth = 20.0;
    double auxScale = 0.75;
    // T 型交叉支洞参数
    double branchSpan = 10.0;
    double branchHeight = 10.0;
    double branchLength = 25.0;

    static CavernTemplateParams fromJson(const QJsonObject& obj);
    QJsonObject toJson() const;
};

struct GEOMETRY_EXPORT SlopeTemplateParams
{
    double height = 65.0;
    double topPlatform = 20.0;
    double benchWidth = 8.0;
    double stageWidth = 18.0;
    double toeExtension = 30.0;
    double baseHeight = 20.0;
    double length = 120.0;
    int benchCount = 3;
    // 地质构造分层（可选）
    bool enableOverburden = false;
    double overburdenDepth = 8.0;
    bool enableWeakLayer = false;
    double weakDipAngleDeg = 28.0;
    double weakThickness = 2.0;
    double weakToeElevation = 5.0;

    static SlopeTemplateParams fromJson(const QJsonObject& obj);
    QJsonObject toJson() const;
};

enum class EarthDamType : int
{
    CoreWall = 0,     // 心墙土石坝
    ConcreteFace = 1, // 混凝土面板堆石坝
    Homogeneous = 2   // 均质土石坝（带下游排水棱体）
};

struct GEOMETRY_EXPORT EarthRockfillDamParams
{
    EarthDamType damType = EarthDamType::CoreWall;
    double height = 90.0;
    double crestWidth = 16.0;
    double upWidth = 180.0;
    double downWidth = 150.0;
    double length = 220.0;
    int layerCount = 6;
    // 心墙坝参数
    double coreTop = 6.0;
    double coreBottom = 24.0;
    double filterWidth = 3.0;
    double coreOffset = 0.0;
    // 面板堆石坝参数
    double faceSlabThick = 1.5;
    double cushionWidth = 5.0;
    // 均质坝排水棱体参数
    double drainHeightRatio = 0.25;
    // 地基与防渗墙（可选）
    bool enableFoundation = false;
    double foundationDepth = 30.0;
    double foundationExtend = 40.0;
    bool enableCutoffWall = false;
    double cutoffThickness = 1.5;
    double cutoffDepth = 20.0;

    static EarthRockfillDamParams fromJson(const QJsonObject& obj);
    QJsonObject toJson() const;
};

struct GEOMETRY_EXPORT GravityDamParams
{
    double height = 80.0;
    double crestWidth = 10.0;
    double upstreamSlope = 0.2;
    double downstreamSlope = 0.75;
    double length = 180.0;
    int layerCount = 6;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    // 上游底部折坡
    bool enableUpstreamBreak = false;
    double upstreamBreakRatio = 0.5;
    // 坝基岩体
    bool enableFoundation = false;
    double foundationDepth = 40.0;
    double foundationUpExtend = 50.0;
    double foundationDownExtend = 60.0;
    // 排水灌浆廊道
    bool enableGallery = false;
    double galleryWidth = 3.5;
    double galleryHeight = 4.5;

    static GravityDamParams fromJson(const QJsonObject& obj);
    QJsonObject toJson() const;
};

enum class SeepageTemplateType : int
{
    CutoffFoundation = 0, // 坝基防渗墙渗流
    ExcavationPit = 1,    // 深基坑止水帷幕降水
    DrainageCurtain = 2   // 岩基灌浆帷幕 + 排水孔幕
};

struct GEOMETRY_EXPORT SeepageTemplateParams
{
    SeepageTemplateType seepageType = SeepageTemplateType::CutoffFoundation;
    double length = 120.0;        // 渗流方向总长 X
    double depth = 40.0;          // 地基/土层总深 Z
    double thickness = 30.0;      // 沿轴线/纵深厚度 Y
    // 双层地基/土层（可选）
    bool enableTwoLayer = true;
    double upperLayerDepth = 18.0;
    // 防渗墙 / 灌浆帷幕 / 止水帷幕
    double cutoffThickness = 1.5;
    double cutoffDepth = 24.0;
    double cutoffPosRatio = 0.40;
    // 下游排水褥垫（CutoffFoundation 可选）
    bool enableDrainBlanket = true;
    double drainLength = 25.0;
    double drainThickness = 2.0;
    // 基坑开挖参数（ExcavationPit）
    double pitWidth = 36.0;
    double pitDepth = 12.0;
    // 排水孔幕参数（DrainageCurtain）
    int drainHoleCount = 3;
    double drainHoleRadius = 0.6;
    double drainHoleDepth = 20.0;

    static SeepageTemplateParams fromJson(const QJsonObject& obj);
    QJsonObject toJson() const;
};

class GEOMETRY_EXPORT TemplateGeometryBuilder
{
  public:
    // Pure conformal OpenCASCADE B-Rep builders (testable without UI / CadDocument)
    static TopoDS_Shape buildCavernShape(const CavernTemplateParams& params,
                                         QString* errorMessage = nullptr,
                                         QHash<int, QString>* outSolidNames = nullptr);
    static TopoDS_Shape buildCavernExcavationVoid(const CavernTemplateParams& params,
                                                  QString* errorMessage = nullptr);
    static TopoDS_Shape buildSlopeShape(const SlopeTemplateParams& params,
                                        QString* errorMessage = nullptr,
                                        QHash<int, QString>* outSolidNames = nullptr);
    static TopoDS_Shape buildEarthRockfillDamShape(const EarthRockfillDamParams& params,
                                                   QString* errorMessage = nullptr,
                                                   QHash<int, QString>* outSolidNames = nullptr);
    static TopoDS_Shape buildGravityDamShape(const GravityDamParams& params,
                                             QString* errorMessage = nullptr,
                                             QHash<int, QString>* outSolidNames = nullptr);
    static TopoDS_Shape buildSeepageShape(const SeepageTemplateParams& params,
                                          QString* errorMessage = nullptr,
                                          QHash<int, QString>* outSolidNames = nullptr);

    // Rich parameter-struct recreation entrypoints
    static bool recreateCavern(const QString& uuid, const QString& name,
                               const CavernTemplateParams& params,
                               QString* errorMessage = nullptr);
    static bool recreateCavernLinked(const QString& uuid, const QString& name,
                                     const QString& targetUuid,
                                     const CavernTemplateParams& params,
                                     double posX, double posY, double posZ,
                                     QString* errorMessage = nullptr,
                                     int* outFaceCount = nullptr);
    static bool recreateSlope(const QString& uuid, const QString& name,
                              const SlopeTemplateParams& params,
                              QString* errorMessage = nullptr);
    static bool recreateSlopeLinked(const QString& uuid, const QString& name,
                                    const QString& targetUuid,
                                    const SlopeTemplateParams& params,
                                    double posX, double posY, double posZ,
                                    QString* errorMessage = nullptr,
                                    int* outFaceCount = nullptr);
    static bool recreateEarthRockfillDam(const QString& uuid, const QString& name,
                                         const EarthRockfillDamParams& params,
                                         QString* errorMessage = nullptr);
    static bool recreateEarthRockfillDamLinked(const QString& uuid, const QString& name,
                                               const QString& targetUuid,
                                               const EarthRockfillDamParams& params,
                                               double posX, double posY, double posZ,
                                               QString* errorMessage = nullptr,
                                               int* outFaceCount = nullptr);
    static bool recreateGravityDam(const QString& uuid, const QString& name,
                                   const GravityDamParams& params,
                                   QString* errorMessage = nullptr);
    static bool recreateGravityDamLinked(const QString& uuid, const QString& name,
                                         const QString& targetUuid,
                                         const GravityDamParams& params,
                                         double posX, double posY, double posZ,
                                         QString* errorMessage = nullptr,
                                         int* outFaceCount = nullptr);
    static bool recreateSeepage(const QString& uuid, const QString& name,
                                const SeepageTemplateParams& params,
                                QString* errorMessage = nullptr);

    // Legacy overloads preserved for backwards compatibility
    static bool recreateGravityDam(const QString& uuid, const QString& name,
                                   double height, double crestWidth, double upSlope,
                                   double downSlope, double length, int layerCount,
                                   double x, double y, double z);
    static bool recreateEarthRockfillDam(const QString& uuid, const QString& name,
                                         double height, double crestWidth, double upSlope,
                                         double downSlope, double length, int layerCount,
                                         double coreTop, double coreBottom, double filter,
                                         double coreOffset);
    static bool recreateSlopeTemplate(const QString& uuid, const QString& name,
                                      double height, double benchWidth, double slope,
                                      double length, int benchCount, double top,
                                      double toe, double baseH);
    static bool recreateCavernTemplate(const QString& uuid, const QString& name,
                                       double span, double wallH, double archH,
                                       double length, double stage, double sideRock,
                                       double topRock, double bottomRock);

    static bool recreateSlopeTemplateLinked(const QString& uuid, const QString& name,
                                            const QString& targetUuid, double height,
                                            double benchWidth, double slope, double length,
                                            int benchCount, double top, double toe,
                                            double baseH, double posX, double posY, double posZ);
    static bool recreateCavernTemplateLinked(const QString& uuid, const QString& name,
                                             const QString& targetUuid, double span,
                                             double wallH, double archH, double length,
                                             double posX, double posY, double posZ);
    static bool recreateEarthRockfillDamLinked(const QString& uuid, const QString& name,
                                               const QString& targetUuid, double height,
                                               double crestWidth, double upSlope,
                                               double downSlope, double length,
                                               double posX, double posY, double posZ);
    static bool recreateGravityDamLinked(const QString& uuid, const QString& name,
                                         const QString& targetUuid, double height,
                                         double crestWidth, double upSlope, double downSlope,
                                         double length, double posX, double posY, double posZ);
};

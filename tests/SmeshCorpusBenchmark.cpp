#include "../plugins/Base_Mesh/SmeshMeshGenerator.h"
#include "../plugins/Base_Mesh/core/MeshAutoSizingFormula.h"
#include "../plugins/Base_Mesh/core/MeshDomainClassifier.h"

#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <STEPControl_Reader.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <vector>

namespace
{
double maxExtentOfShape(const TopoDS_Shape& shape)
{
    Bnd_Box box;
    BRepBndLib::Add(shape, box, false);
    if (box.IsVoid())
        return 100.0;
    Standard_Real x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
    box.Get(x0, y0, z0, x1, y1, z1);
    return std::max({1.0e-3, double(x1 - x0), double(y1 - y0), double(z1 - z0)});
}

QString findNewestExportedBrep(const QString& projectDir)
{
    const QDir cacheDir(QDir(projectDir).filePath(QStringLiteral(".meshing-cache")));
    if (!cacheDir.exists())
        return {};
    QString bestPath;
    QDateTime bestTime;
    const QStringList runs = cacheDir.entryList(QStringList{QStringLiteral("run-*")},
                                                QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& run : runs)
    {
        const QString cand = cacheDir.filePath(run + QStringLiteral("/data/ExportedModel.brep"));
        const QFileInfo fi(cand);
        if (fi.exists() && fi.size() > 0 && (!bestTime.isValid() || fi.lastModified() > bestTime))
        {
            bestTime = fi.lastModified();
            bestPath = cand;
        }
    }
    return bestPath;
}

bool loadProjectMeshJson(const QString& projectDir,
                         const QString& brepPath,
                         SmeshMeshingRequest& outReq,
                         QString& outConfigTag)
{
    const QString jsonPath = QDir(projectDir).filePath(QStringLiteral("工程数据/mesh.json"));
    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return false;

    const QJsonArray nodes = doc.object().value(QStringLiteral("nodes")).toArray();
    for (const QJsonValue& nv : nodes)
    {
        const QJsonObject node = nv.toObject();
        if (node.value(QStringLiteral("kind")).toString() != QStringLiteral("GlobalMeshing"))
            continue;

        const QJsonObject pd = node.value(QStringLiteral("page_data")).toObject();
        outReq = SmeshMeshingRequest{};
        outReq.inputGeometryPath = brepPath;
        outReq.dimension = pd.value(QStringLiteral("dimension")).toInt(3);
        outReq.elemType = pd.value(QStringLiteral("element_type")).toInt(3);
        outReq.elementOrder = pd.value(QStringLiteral("element_order")).toInt(1);
        outReq.lenMax = pd.value(QStringLiteral("max_size")).toDouble(10.0);
        const bool autoMin = pd.value(QStringLiteral("automatic_min_size")).toBool(true);
        outReq.lenMin = autoMin ? 0.0 : pd.value(QStringLiteral("min_size")).toDouble(0.0);
        const int nf = pd.value(QStringLiteral("smesh_fineness")).toInt(
            pd.value(QStringLiteral("fineness")).toInt(0));
        outReq.nativeFineness = std::clamp(nf, 0, 5);
        outReq.fineness = double(std::clamp(nf, 0, 4)) / 4.0;
        outReq.growthRate = pd.value(QStringLiteral("growth_rate")).toDouble(0.7);
        outReq.segmentsPerEdge = pd.value(QStringLiteral("segments_per_edge")).toDouble(0.3);
        outReq.segmentsPerRadius = pd.value(QStringLiteral("segments_per_radius")).toDouble(1.0);
        outReq.optimize = pd.value(QStringLiteral("optimize")).toBool(true);
        outReq.surfaceCurvature = pd.value(QStringLiteral("curvature")).toBool(true);
        outReq.tolerance = pd.value(QStringLiteral("tolerance")).toDouble(1.0e-6);
        outReq.conformalizeRegions = pd.value(QStringLiteral("auto_partition")).toBool(true);
        outReq.allGeometry = pd.value(QStringLiteral("all_geometry")).toBool(true);
        outReq.automaticSweep = pd.value(QStringLiteral("automatic_sweep")).toBool(true);
        outReq.allowTetFallback = pd.value(QStringLiteral("allow_tet_fallback")).toBool(true);
        outReq.autoDecomposeStrategies = pd.value(QStringLiteral("auto_decompose_strategies")).toInt(SmeshMeshOptions::All);
        outReq.exportVtk = false;
        outReq.exportNas = false;
        outReq.workflow.meshUuid = node.value(QStringLiteral("uuid")).toString(QStringLiteral("corpus-root"));

        const QJsonArray children = node.value(QStringLiteral("children")).toArray();
        for (const QJsonValue& cv : children)
        {
            const QJsonObject child = cv.toObject();
            const QString kind = child.value(QStringLiteral("kind")).toString();
            const QJsonObject cpd = child.value(QStringLiteral("page_data")).toObject();
            if (kind == QStringLiteral("SmeshPartition"))
            {
                const QJsonObject ad = cpd.value(QStringLiteral("auto_decompose")).toObject();
                if (ad.contains(QStringLiteral("strategies")))
                    outReq.autoDecomposeStrategies = ad.value(QStringLiteral("strategies")).toInt(outReq.autoDecomposeStrategies);
                for (const QJsonValue& ev : ad.value(QStringLiteral("excluded_volume_ids")).toArray())
                    outReq.autoDecomposeExcluded.push_back({3, ev.toInt(), 0});
                continue;
            }
            if (kind != QStringLiteral("SmeshVolumeSubmesh") &&
                kind != QStringLiteral("SmeshFaceSubmesh") &&
                kind != QStringLiteral("SmeshEdgeSubmesh"))
                continue;

            SmeshSubmeshSettings sub;
            sub.uuid = child.value(QStringLiteral("uuid")).toString();
            sub.parentUuid = outReq.workflow.meshUuid;
            sub.name = cpd.value(QStringLiteral("name")).toString(child.value(QStringLiteral("title")).toString());
            sub.dimension = cpd.value(QStringLiteral("dimension")).toInt(3);
            sub.maxSize = cpd.value(QStringLiteral("max_size")).toDouble(-1.0);
            sub.minSize = cpd.value(QStringLiteral("min_size")).toDouble(-1.0);
            sub.surfaceSizing = cpd.value(QStringLiteral("surface_sizing")).toBool(true);
            sub.fineness = cpd.value(QStringLiteral("fineness")).toInt(-1);
            sub.surfaceCurvature = cpd.value(QStringLiteral("curvature")).toInt(-1);
            sub.curvatureSegments = cpd.value(QStringLiteral("curvature_segments")).toInt(0);
            sub.edgeSegments = cpd.value(QStringLiteral("edge_segments")).toInt(0);
            sub.edgeBias = cpd.value(QStringLiteral("edge_bias")).toDouble(1.0);
            sub.optimize = cpd.value(QStringLiteral("optimize")).toInt(-1);
            sub.algorithmMode = cpd.value(QStringLiteral("algorithm_mode")).toInt(SmeshMeshOptions::Inherit);
            sub.allowAutoDecompose = cpd.value(QStringLiteral("allow_auto_decompose")).toBool(true);
            for (const QJsonValue& idVal : cpd.value(QStringLiteral("entity_ids")).toArray())
            {
                const int id = idVal.toInt();
                if (id > 0)
                {
                    sub.entityIds.push_back(id);
                    sub.entities.push_back({sub.dimension, id, 0});
                }
            }
            if (!sub.entities.isEmpty())
                outReq.workflow.submeshes.push_back(std::move(sub));
        }
        outConfigTag = QStringLiteral("project(nf=%1,sub=%2)")
                           .arg(outReq.nativeFineness)
                           .arg(outReq.workflow.submeshes.size());
        return true;
    }
    return false;
}

bool buildClassifiedRequest(const QString& geomPath, int fineness, SmeshMeshingRequest& outReq, QString& outTag)
{
    TopoDS_Shape shape;
    if (geomPath.endsWith(QStringLiteral(".brep"), Qt::CaseInsensitive))
    {
        BRep_Builder b;
        if (!BRepTools::Read(shape, QFile::encodeName(geomPath).constData(), b) || shape.IsNull())
            return false;
    }
    else
    {
        STEPControl_Reader reader;
        if (reader.ReadFile(QFile::encodeName(geomPath).constData()) != IFSelect_RetDone)
            return false;
        reader.TransferRoots();
        shape = reader.OneShape();
        if (shape.IsNull())
            return false;
    }
    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(shape, TopAbs_SOLID, solids);
    const double span = maxExtentOfShape(shape);
    const auto cls = MeshDomainClassifier::classify(solids, {}, {}, fineness);

    outReq = SmeshMeshingRequest{};
    outReq.inputGeometryPath = geomPath;
    outReq.dimension = 3;
    outReq.elemType = 3;
    outReq.elementOrder = 1;
    outReq.conformalizeRegions = true;
    outReq.automaticSweep = true;
    outReq.allowTetFallback = true;
    outReq.lenMax = MeshAutoSizingFormula::maximumFromSpan(span, fineness);
    outReq.lenMin = 0.0;
    outReq.nativeFineness = fineness;
    outReq.fineness = double(fineness) / 4.0;
    outReq.optimize = true;
    outReq.surfaceCurvature = true;
    outReq.growthRate = (fineness == 0) ? 0.7 : 0.3;
    outReq.segmentsPerEdge = (fineness == 0) ? 0.3 : 1.0;
    outReq.segmentsPerRadius = (fineness == 0) ? 1.0 : 2.0;
    outReq.exportVtk = false;
    outReq.exportNas = false;
    outReq.workflow.meshUuid = QStringLiteral("tier-%1-root").arg(fineness);
    for (int gi = 0; gi < cls.groups.size(); ++gi)
    {
        const auto& g = cls.groups[gi];
        SmeshSubmeshSettings sub;
        sub.uuid = QStringLiteral("tier-%1-sub-%2").arg(fineness).arg(gi + 1);
        sub.parentUuid = outReq.workflow.meshUuid;
        sub.name = g.name;
        sub.dimension = 3;
        sub.entityIds = g.solidUiIds;
        for (int id : g.solidUiIds)
            sub.entities.push_back({3, id, 0});
        sub.maxSize = g.recommendedMaxSize;
        sub.minSize = (g.recommendedMinMode == 1) ? g.recommendedMinSize : 0.0;
        sub.surfaceSizing = true;
        sub.fineness = g.recommendedFineness;
        sub.surfaceCurvature = g.recommendedSurfaceCurvature;
        sub.algorithmMode = g.recommendedAlgorithmMode;
        sub.optimize = g.recommendedOptimize;
        sub.allowAutoDecompose = true;
        outReq.workflow.submeshes.push_back(std::move(sub));
    }
    outTag = QStringLiteral("nf=%1(sub=%2)").arg(fineness).arg(outReq.workflow.submeshes.size());
    return true;
}

struct TargetEntry
{
    QString label;
    QString projectDir;
    QString geomPath;
};

void collectTargets(const QString& inputPath, const QString& filter, std::vector<TargetEntry>& out)
{
    const QFileInfo fi(inputPath);
    if (!fi.exists())
        return;
    if (fi.isFile())
    {
        if (filter.isEmpty() || fi.fileName().contains(filter, Qt::CaseInsensitive))
            out.push_back({fi.fileName(), QString(), fi.absoluteFilePath()});
        return;
    }
    const QString brepHere = findNewestExportedBrep(fi.absoluteFilePath());
    const QString jsonHere = QDir(fi.absoluteFilePath()).filePath(QStringLiteral("工程数据/mesh.json"));
    if (!brepHere.isEmpty() || QFileInfo::exists(jsonHere))
    {
        if (!brepHere.isEmpty() && (filter.isEmpty() || fi.fileName().contains(filter, Qt::CaseInsensitive)))
            out.push_back({fi.fileName(), fi.absoluteFilePath(), brepHere});
        return;
    }

    const QDir dir(fi.absoluteFilePath());
    for (const QFileInfo& child : dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot))
    {
        if (!filter.isEmpty() && !child.fileName().contains(filter, Qt::CaseInsensitive))
            continue;
        if (child.isDir())
        {
            const QString subBrep = findNewestExportedBrep(child.absoluteFilePath());
            if (!subBrep.isEmpty())
                out.push_back({child.fileName(), child.absoluteFilePath(), subBrep});
        }
        else if (child.suffix().compare(QStringLiteral("brep"), Qt::CaseInsensitive) == 0 ||
                 child.suffix().compare(QStringLiteral("step"), Qt::CaseInsensitive) == 0 ||
                 child.suffix().compare(QStringLiteral("stp"), Qt::CaseInsensitive) == 0)
        {
            out.push_back({child.fileName(), QString(), child.absoluteFilePath()});
        }
    }
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    if (qEnvironmentVariableIsEmpty("CAE_SMESH_BRIDGE_DLL"))
    {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            QDir(appDir).filePath(QStringLiteral("plugins/CAE_SMESHBridge.dll")),
            QDir(appDir).filePath(QStringLiteral("../plugins/CAE_SMESHBridge.dll"))
        };
        for (const QString& c : candidates)
        {
            if (QFileInfo::exists(c))
            {
                qputenv("CAE_SMESH_BRIDGE_DLL", QFile::encodeName(QFileInfo(c).absoluteFilePath()));
                break;
            }
        }
    }

    QString targetPath;
    QStringList modes{QStringLiteral("hybrid"), QStringLiteral("tet")};
    QStringList tiers;
    QString filter;
    SmeshPyramidRiskPolicy pyramidPolicy = SmeshPyramidRiskPolicy::WarnOnly;
    bool verbose = false;

    for (int i = 1; i < argc; ++i)
    {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QStringLiteral("--modes") && i + 1 < argc)
            modes = QString::fromLocal8Bit(argv[++i]).split(QLatin1Char(','), Qt::SkipEmptyParts);
        else if (arg == QStringLiteral("--tiers") && i + 1 < argc)
            tiers = QString::fromLocal8Bit(argv[++i]).split(QLatin1Char(','), Qt::SkipEmptyParts);
        else if (arg == QStringLiteral("--filter") && i + 1 < argc)
            filter = QString::fromLocal8Bit(argv[++i]);
        else if (arg == QStringLiteral("--pyramid-policy") && i + 1 < argc)
        {
            const QString val = QString::fromLocal8Bit(argv[++i]).toLower();
            if (val == QStringLiteral("tet"))
                pyramidPolicy = SmeshPyramidRiskPolicy::FallbackToTet;
            else if (val == QStringLiteral("stop"))
                pyramidPolicy = SmeshPyramidRiskPolicy::StopForInput;
            else
                pyramidPolicy = SmeshPyramidRiskPolicy::WarnOnly;
        }
        else if (arg == QStringLiteral("--verbose"))
            verbose = true;
        else if (!arg.startsWith(QStringLiteral("--")) && targetPath.isEmpty())
            targetPath = arg;
    }

    if (targetPath.isEmpty())
    {
        std::cerr << "Usage: SmeshCorpusBenchmark <project_or_corpus_dir_or_brep> "
                  << "[--modes hybrid,tet] [--tiers project,0,2] [--filter substr] "
                  << "[--pyramid-policy warn|tet|stop] [--verbose]\n";
        return 2;
    }

    std::vector<TargetEntry> targets;
    collectTargets(targetPath, filter, targets);
    if (targets.empty())
    {
        std::cerr << "No meshing targets found under: " << targetPath.toStdString() << '\n';
        return 2;
    }

    int totalCases = 0;
    int passedCases = 0;
    std::cout << "Model | Mode | Config | Status | Time(s) | Regions | Total | Hex | Prism | Tet | Pyr | MinJac | Note\n";
    std::cout << "------|------|--------|--------|---------|---------|-------|-----|-------|-----|-----|--------|-----\n";

    for (const auto& t : targets)
    {
        QStringList activeTiers = tiers;
        if (activeTiers.isEmpty())
            activeTiers = !t.projectDir.isEmpty()
                ? QStringList{QStringLiteral("project")}
                : QStringList{QStringLiteral("0"), QStringLiteral("2")};

        for (const QString& tierSpec : activeTiers)
        {
            SmeshMeshingRequest baseReq;
            QString cfgTag;
            bool okPrep = false;
            if (tierSpec.compare(QStringLiteral("project"), Qt::CaseInsensitive) == 0 && !t.projectDir.isEmpty())
            {
                okPrep = loadProjectMeshJson(t.projectDir, t.geomPath, baseReq, cfgTag);
            }
            else
            {
                bool okInt = false;
                const int fin = tierSpec.toInt(&okInt);
                if (okInt)
                    okPrep = buildClassifiedRequest(t.geomPath, fin, baseReq, cfgTag);
            }
            if (!okPrep)
            {
                std::cerr << "Skipping invalid target/tier: " << t.label.toStdString()
                          << " / " << tierSpec.toStdString() << '\n';
                continue;
            }

            for (const QString& mode : modes)
            {
                SmeshMeshingRequest req = baseReq;
                const bool isHybrid = (mode.compare(QStringLiteral("hybrid"), Qt::CaseInsensitive) == 0);
                req.automaticSweep = isHybrid;
                req.pyramidRiskPolicy = pyramidPolicy;
                if (verbose)
                {
                    req.progress = [](const QString& msg) {
                        std::cout << "  [log] " << msg.toStdString() << std::endl;
                    };
                }

                ++totalCases;
                QElapsedTimer timer;
                timer.start();
                SmeshMeshingResult res;
                QString err;
                const bool ok = SmeshMeshGenerator::generate(req, &res, &err);
                const double sec = double(timer.elapsed()) / 1000.0;
                const bool validOk = ok && res.volumeElementCount > 0;
                if (validOk)
                    ++passedCases;

                if (verbose && (res.automaticPlan.pyramidHighRiskCount > 0 || res.automaticPlan.pyramidWarningRiskCount > 0))
                {
                    std::cout << "  [pyramid-risk] high=" << res.automaticPlan.pyramidHighRiskCount
                              << " warn=" << res.automaticPlan.pyramidWarningRiskCount << '\n';
                }

                QString note;
                if (!validOk)
                {
                    note = err.simplified().left(160);
                }
                else if (!res.automaticPlan.retryReason.isEmpty())
                {
                    note = QStringLiteral("recovered(%1)").arg(res.automaticPlan.retryReason.split(QLatin1Char('\n')).size());
                }
                else
                {
                    note = QStringLiteral("ok");
                }

                std::cout << t.label.toStdString() << " | "
                          << (isHybrid ? "hybrid" : "tet") << " | "
                          << cfgTag.toStdString() << " | "
                          << (validOk ? "PASS" : "FAIL") << " | "
                          << std::fixed << std::setprecision(2) << sec << " | "
                          << res.regionCount << " | "
                          << res.volumeElementCount << " | "
                          << res.hexahedra << " | "
                          << res.prisms << " | "
                          << res.tetrahedra << " | "
                          << res.pyramids << " | "
                          << std::setprecision(3) << res.minScaledJacobian << " | "
                          << note.toStdString() << '\n';
                std::cout.flush();
            }
        }
    }

    std::cout << "\nSummary: " << passedCases << "/" << totalCases << " cases passed.\n";
    return (totalCases > 0 && passedCases == totalCases) ? 0 : 1;
}

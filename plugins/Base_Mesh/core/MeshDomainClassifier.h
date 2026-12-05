#pragma once

#include "MeshAutoSizingFormula.h"
#include <NativeCadSnapshot.h>
#include <SmeshWorkflowData.h>

#include <Bnd_Box.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

enum class MeshDomainClass
{
    MappedHex = 0,
    SimpleSweep = 1,
    PerforatedPlate = 2,
    ComplexCurved = 3
};

struct MeshDomainSolidStats
{
    int solidUiId = 0;
    MeshDomainClass domainClass = MeshDomainClass::ComplexCurved;
    double extent = 0.0;
    double minDim = 0.0;
    double volume = 0.0;
    double minCylRadius = 0.0;
    double featureEdgeLength = 0.0;
    int faceCount = 0;
    int edgeCount = 0;
    int cylindricalFaceCount = 0;
    int planarFaceCount = 0;
    int freeformFaceCount = 0;
    int scaleBucket = 0;
};

struct MeshDomainGroup
{
    QString name;
    MeshDomainClass domainClass = MeshDomainClass::ComplexCurved;
    QVector<int> solidUiIds;
    double minExtent = 0.0;
    double maxExtent = 0.0;
    double medianExtent = 0.0;
    double recommendedMaxSize = 0.0;
    double recommendedMinSize = 0.0;
    int recommendedMinMode = 0; // 0 = 自动, 1 = 指定尺寸
    int recommendedFineness = 2;
    int recommendedSurfaceCurvature = 1; // 0 = 关闭, 1 = 启用
    int recommendedOptimize = -1; // -1 = 跟随整体, 0 = 关闭, 1 = 启用
    int recommendedAlgorithmMode = SmeshMeshOptions::Inherit;
    qint64 estimatedCells = 0;
    QString summary;
};

struct MeshDomainClassificationResult
{
    QVector<MeshDomainGroup> groups;
    QVector<MeshDomainSolidStats> solids;
    qint64 totalEstimatedCells = 0;
};

class MeshDomainClassifier
{
public:
    static QString domainClassName(MeshDomainClass dc)
    {
        switch (dc)
        {
        case MeshDomainClass::MappedHex:
            return QStringLiteral("规则六面体");
        case MeshDomainClass::SimpleSweep:
            return QStringLiteral("简单扫掠");
        case MeshDomainClass::PerforatedPlate:
            return QStringLiteral("多孔板件");
        case MeshDomainClass::ComplexCurved:
            return QStringLiteral("复杂曲面");
        }
        return QStringLiteral("未分类");
    }

    static MeshDomainSolidStats analyzeSolid(const TopoDS_Shape& shape, int solidUiId)
    {
        MeshDomainSolidStats stats;
        stats.solidUiId = solidUiId;
        if (shape.IsNull())
            return stats;

        Bnd_Box box;
        BRepBndLib::Add(shape, box);
        if (!box.IsVoid())
        {
            Standard_Real xmin = 0.0, ymin = 0.0, zmin = 0.0;
            Standard_Real xmax = 0.0, ymax = 0.0, zmax = 0.0;
            box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
            const double dx = std::max(0.0, double(xmax - xmin));
            const double dy = std::max(0.0, double(ymax - ymin));
            const double dz = std::max(0.0, double(zmax - zmin));
            stats.extent = std::max({dx, dy, dz});
            double minPos = stats.extent;
            for (double d : {dx, dy, dz})
            {
                if (d > stats.extent * 1.0e-7)
                    minPos = std::min(minPos, d);
            }
            stats.minDim = minPos;
        }

        GProp_GProps props;
        BRepGProp::VolumeProperties(shape, props);
        stats.volume = std::abs(props.Mass());

        TopTools_IndexedMapOfShape faces, edges;
        TopExp::MapShapes(shape, TopAbs_FACE, faces);
        TopExp::MapShapes(shape, TopAbs_EDGE, edges);
        stats.faceCount = faces.Extent();
        stats.edgeCount = edges.Extent();

        for (int f = 1; f <= faces.Extent(); ++f)
        {
            const TopoDS_Face face = TopoDS::Face(faces(f));
            const BRepAdaptor_Surface surf(face, false);
            switch (surf.GetType())
            {
            case GeomAbs_Plane:
                ++stats.planarFaceCount;
                break;
            case GeomAbs_Cylinder:
                ++stats.cylindricalFaceCount;
                {
                    const double r = surf.Cylinder().Radius();
                    if (std::isfinite(r) && r > stats.extent * 1.0e-6)
                    {
                        stats.minCylRadius = (stats.minCylRadius <= 0.0)
                            ? r : std::min(stats.minCylRadius, r);
                    }
                }
                break;
            case GeomAbs_Cone:
            case GeomAbs_Sphere:
            case GeomAbs_Torus:
            case GeomAbs_BezierSurface:
            case GeomAbs_BSplineSurface:
            case GeomAbs_SurfaceOfRevolution:
            case GeomAbs_SurfaceOfExtrusion:
            case GeomAbs_OffsetSurface:
            case GeomAbs_OtherSurface:
                ++stats.freeformFaceCount;
                break;
            }
        }

        // Sample closed circular edges to catch genuine holes even on non-cylindrical
        // faces, while ignoring short fillet/blend arcs that should not constrain coarse minSize.
        const int circLimit = std::min(edges.Extent(), 4096);
        for (int i = 0; i < circLimit; ++i)
        {
            const int idx = (circLimit == edges.Extent())
                ? (i + 1)
                : (1 + static_cast<int>((static_cast<long long>(i) * edges.Extent()) / circLimit));
            const TopoDS_Edge edge = TopoDS::Edge(edges(idx));
            const BRepAdaptor_Curve curve(edge);
            if (curve.GetType() == GeomAbs_Circle &&
                std::abs(curve.LastParameter() - curve.FirstParameter()) > 5.0)
            {
                const double r = curve.Circle().Radius();
                if (std::isfinite(r) && r > stats.extent * 1.0e-6)
                {
                    stats.minCylRadius = (stats.minCylRadius <= 0.0)
                        ? r : std::min(stats.minCylRadius, r);
                }
            }
        }

        // Sample up to 256 edges to measure robust short feature length (10th percentile).
        const int edgeLimit = std::min(edges.Extent(), 256);
        if (edgeLimit > 0 && stats.extent > 0.0)
        {
            std::vector<double> edgeLengths;
            edgeLengths.reserve(static_cast<std::size_t>(edgeLimit));
            for (int i = 0; i < edgeLimit; ++i)
            {
                const int idx = 1 + static_cast<int>((static_cast<long long>(i) * edges.Extent()) / edgeLimit);
                GProp_GProps eprops;
                BRepGProp::LinearProperties(edges(idx), eprops);
                const double len = eprops.Mass();
                if (std::isfinite(len) && len > stats.extent * 1.0e-6)
                    edgeLengths.push_back(len);
            }
            if (!edgeLengths.empty())
            {
                std::sort(edgeLengths.begin(), edgeLengths.end());
                stats.featureEdgeLength = edgeLengths[(edgeLengths.size() - 1) / 10];
            }
        }

        if (stats.faceCount == 6 && stats.freeformFaceCount == 0)
            stats.domainClass = MeshDomainClass::MappedHex;
        else if (stats.cylindricalFaceCount >= 12 && stats.planarFaceCount >= 2 && stats.freeformFaceCount <= 2)
            stats.domainClass = MeshDomainClass::PerforatedPlate;
        else if (stats.faceCount <= 48 && stats.freeformFaceCount == 0 &&
                 (stats.planarFaceCount >= 2 || stats.cylindricalFaceCount >= 1))
            stats.domainClass = MeshDomainClass::SimpleSweep;
        else
            stats.domainClass = MeshDomainClass::ComplexCurved;

        const double safeExtent = std::max(stats.extent, 1.0e-12);
        stats.scaleBucket = static_cast<int>(std::floor(std::log10(safeExtent) * 2.0));
        return stats;
    }

    static qint64 estimateSolidCells(const MeshDomainSolidStats& stats, double maxSize, bool surfaceCurvature)
    {
        const double h = std::max(maxSize, 1.0e-9);
        const double cube = h * h * h;
        const double base = (stats.volume > 0.0 && cube > 0.0) ? (stats.volume / cube) : 1.0;
        double est = 1.0;
        switch (stats.domainClass)
        {
        case MeshDomainClass::MappedHex:
            est = std::max(8.0, base * 1.2);
            break;
        case MeshDomainClass::SimpleSweep:
        case MeshDomainClass::PerforatedPlate:
            est = std::max(24.0, base * 2.5 + stats.cylindricalFaceCount * (surfaceCurvature ? 80.0 : 18.0));
            break;
        case MeshDomainClass::ComplexCurved:
            est = std::max(64.0, base * 5.0 + stats.cylindricalFaceCount * (surfaceCurvature ? 120.0 : 25.0) +
                                     stats.freeformFaceCount * 40.0);
            break;
        }
        const double clamped = std::clamp(est, 1.0, 500000000.0);
        return static_cast<qint64>(std::llround(clamped));
    }

    static MeshDomainClassificationResult classify(const TopTools_IndexedMapOfShape& solids,
                                                   const QVector<int>& solidUiIds = {},
                                                   const QSet<int>& excludedUiIds = {},
                                                   int targetFineness = 0)
    {
        const int tf = std::clamp(targetFineness, 0, 2);
        MeshDomainClassificationResult result;
        if (solids.IsEmpty())
            return result;

        QVector<int> ids;
        if (solidUiIds.isEmpty())
        {
            ids.reserve(solids.Extent());
            for (int i = 1; i <= solids.Extent(); ++i)
            {
                if (!excludedUiIds.contains(i))
                    ids.push_back(i);
            }
        }
        else
        {
            QSet<int> seen;
            ids.reserve(solidUiIds.size());
            for (int id : solidUiIds)
            {
                if (id >= 1 && id <= solids.Extent() && !excludedUiIds.contains(id) && !seen.contains(id))
                {
                    seen.insert(id);
                    ids.push_back(id);
                }
            }
        }
        if (ids.isEmpty())
            return result;

        QMap<QPair<int, int>, QVector<MeshDomainSolidStats>> buckets;
        result.solids.reserve(ids.size());
        for (int uiId : ids)
        {
            const MeshDomainSolidStats stats = analyzeSolid(solids(uiId), uiId);
            result.solids.push_back(stats);
            buckets[qMakePair(static_cast<int>(stats.domainClass), stats.scaleBucket)].push_back(stats);
        }

        struct BucketCluster
        {
            MeshDomainClass domainClass = MeshDomainClass::ComplexCurved;
            int scaleBucket = 0;
            QVector<MeshDomainSolidStats> members;
        };
        QVector<BucketCluster> clusters;
        clusters.reserve(buckets.size());
        for (auto it = buckets.begin(); it != buckets.end(); ++it)
        {
            BucketCluster c;
            c.domainClass = static_cast<MeshDomainClass>(it.key().first);
            c.scaleBucket = it.key().second;
            c.members = it.value();
            clusters.push_back(std::move(c));
        }

        // Collapse small adjacent-scale buckets of the SAME domainClass if total clusters > 8.
        while (clusters.size() > 8)
        {
            int mergeIdxA = -1;
            int mergeIdxB = -1;
            int bestCombinedCount = std::numeric_limits<int>::max();
            int bestBucketDiff = std::numeric_limits<int>::max();
            for (int i = 0; i < clusters.size(); ++i)
            {
                for (int j = i + 1; j < clusters.size(); ++j)
                {
                    if (clusters[i].domainClass != clusters[j].domainClass)
                        continue;
                    const int bucketDiff = std::abs(clusters[i].scaleBucket - clusters[j].scaleBucket);
                    const int combinedCount = clusters[i].members.size() + clusters[j].members.size();
                    if (bucketDiff < bestBucketDiff ||
                        (bucketDiff == bestBucketDiff && combinedCount < bestCombinedCount))
                    {
                        bestBucketDiff = bucketDiff;
                        bestCombinedCount = combinedCount;
                        mergeIdxA = i;
                        mergeIdxB = j;
                    }
                }
            }
            if (mergeIdxA < 0 || mergeIdxB < 0)
                break;
            clusters[mergeIdxA].members += clusters[mergeIdxB].members;
            clusters[mergeIdxA].scaleBucket =
                std::min(clusters[mergeIdxA].scaleBucket, clusters[mergeIdxB].scaleBucket);
            clusters.removeAt(mergeIdxB);
        }

        std::sort(clusters.begin(), clusters.end(), [](const BucketCluster& a, const BucketCluster& b) {
            if (a.domainClass != b.domainClass)
                return static_cast<int>(a.domainClass) < static_cast<int>(b.domainClass);
            if (a.members.size() != b.members.size())
                return a.members.size() > b.members.size();
            return a.scaleBucket < b.scaleBucket;
        });

        QMap<int, int> classCounts;
        for (const auto& c : clusters)
            classCounts[static_cast<int>(c.domainClass)] += 1;

        QMap<int, int> classIndex;
        for (const auto& c : clusters)
        {
            MeshDomainGroup group;
            group.domainClass = c.domainClass;
            group.solidUiIds.reserve(c.members.size());

            std::vector<double> extents;
            std::vector<double> minDims;
            extents.reserve(static_cast<std::size_t>(c.members.size()));
            minDims.reserve(static_cast<std::size_t>(c.members.size()));
            int maxCylFaces = 0;
            int maxFreeformFaces = 0;
            int maxTotalFaces = 0;
            double groupMinCylRadius = 0.0;

            for (const auto& m : c.members)
            {
                group.solidUiIds.push_back(m.solidUiId);
                extents.push_back(std::max(m.extent, 1.0e-6));
                minDims.push_back(std::max(m.minDim, 1.0e-6));
                maxCylFaces = std::max(maxCylFaces, m.cylindricalFaceCount);
                maxFreeformFaces = std::max(maxFreeformFaces, m.freeformFaceCount);
                maxTotalFaces = std::max(maxTotalFaces, m.faceCount);
                if (m.minCylRadius > 0.0)
                {
                    groupMinCylRadius = (groupMinCylRadius <= 0.0)
                        ? m.minCylRadius : std::min(groupMinCylRadius, m.minCylRadius);
                }
            }
            std::sort(group.solidUiIds.begin(), group.solidUiIds.end());
            std::sort(extents.begin(), extents.end());
            std::sort(minDims.begin(), minDims.end());

            group.minExtent = extents.front();
            group.maxExtent = extents.back();
            group.medianExtent = extents[extents.size() / 2];
            const double medianMinDim = minDims[minDims.size() / 2];

            const auto safeMinSizeFloor = [&](double maxSize) -> double {
                if (groupMinCylRadius > 0.0)
                {
                    const double radiusFactor = (tf == 0) ? 0.90 : (tf == 1 ? 0.75 : 0.55);
                    return std::clamp(groupMinCylRadius * radiusFactor, maxSize * 0.02, maxSize * 0.25);
                }
                const double spanDiv = (tf == 0) ? 80.0 : (tf == 1 ? 120.0 : 180.0);
                return std::clamp(group.medianExtent / spanDiv, maxSize * 0.02, maxSize * 0.20);
            };

            switch (group.domainClass)
            {
            case MeshDomainClass::MappedHex:
            {
                if (tf == 0)
                {
                    const double rawMax = std::min(group.medianExtent / 10.0,
                                                   std::max(medianMinDim * 3.0, group.medianExtent / 20.0));
                    group.recommendedMaxSize =
                        std::clamp(rawMax, group.medianExtent / 20.0, group.medianExtent / 4.0);
                }
                else if (tf == 2)
                {
                    const double rawMax = std::min(group.medianExtent / 16.0,
                                                   std::max(medianMinDim * 3.0, group.medianExtent / 30.0));
                    group.recommendedMaxSize =
                        std::clamp(rawMax, group.medianExtent / 30.0, group.medianExtent / 6.0);
                }
                else
                {
                    const double rawMax = std::min(group.medianExtent / 12.0,
                                                   std::max(medianMinDim * 3.0, group.medianExtent / 25.0));
                    group.recommendedMaxSize =
                        std::clamp(rawMax, group.medianExtent / 25.0, group.medianExtent / 4.0);
                }
                group.recommendedMinMode = 0;
                group.recommendedMinSize = 0.0;
                group.recommendedFineness = (tf == 0 || group.solidUiIds.size() >= 30) ? 0 : tf;
                group.recommendedSurfaceCurvature = 1;
                break;
            }
            case MeshDomainClass::SimpleSweep:
            {
                group.recommendedMaxSize = MeshAutoSizingFormula::maximumFromSpan(group.medianExtent, tf);
                group.recommendedMinMode = 0;
                group.recommendedMinSize = 0.0;
                group.recommendedFineness = tf;
                group.recommendedSurfaceCurvature = 1;
                break;
            }
            case MeshDomainClass::PerforatedPlate:
            {
                const double plateMax = MeshAutoSizingFormula::maximumFromSpan(group.medianExtent, tf);
                group.recommendedMaxSize = plateMax;
                group.recommendedMinMode = 1;
                group.recommendedMinSize = safeMinSizeFloor(plateMax);
                group.recommendedFineness = (tf <= 1) ? 0 : 1;
                const bool safeToDisableCurvature =
                    (groupMinCylRadius <= 0.0) ||
                    (group.recommendedMaxSize <= 0.85 * groupMinCylRadius);
                group.recommendedSurfaceCurvature = safeToDisableCurvature ? 0 : 1;
                const bool highComplexity = (maxCylFaces >= 24 || maxTotalFaces >= 200);
                group.recommendedOptimize = (tf == 0 && highComplexity) ? 0 : 1;
                break;
            }
            case MeshDomainClass::ComplexCurved:
            {
                const bool highComplexity = (maxCylFaces >= 24 || maxTotalFaces >= 200);
                const double curvedMax = MeshAutoSizingFormula::maximumFromSpan(group.medianExtent, tf);
                group.recommendedMaxSize = curvedMax;
                group.recommendedFineness = highComplexity ? std::max(0, tf - 1) : tf;
                if (highComplexity || tf == 0)
                {
                    group.recommendedMinMode = 1;
                    group.recommendedMinSize = safeMinSizeFloor(curvedMax);
                }
                else
                {
                    group.recommendedMinMode = 0;
                    group.recommendedMinSize = 0.0;
                }
                const bool safeToDisableCurvature =
                    (maxCylFaces >= 24) && (maxFreeformFaces == 0) &&
                    (groupMinCylRadius <= 0.0 || group.recommendedMaxSize <= 0.85 * groupMinCylRadius);
                group.recommendedSurfaceCurvature = safeToDisableCurvature ? 0 : 1;
                group.recommendedOptimize = 1;
                break;
            }
            }
            group.recommendedAlgorithmMode =
                (group.domainClass == MeshDomainClass::ComplexCurved && maxFreeformFaces > 0)
                    ? SmeshMeshOptions::ForceTet
                    : SmeshMeshOptions::Inherit;

            qint64 estSum = 0;
            for (const auto& m : c.members)
            {
                estSum += estimateSolidCells(m, group.recommendedMaxSize, group.recommendedSurfaceCurvature != 0);
            }
            group.estimatedCells = estSum;
            result.totalEstimatedCells += estSum;

            const int classKey = static_cast<int>(group.domainClass);
            const int nth = ++classIndex[classKey];
            QString baseName;
            switch (group.domainClass)
            {
            case MeshDomainClass::MappedHex:
                baseName = QStringLiteral("规则六面体域");
                break;
            case MeshDomainClass::SimpleSweep:
                baseName = QStringLiteral("简单扫掠域");
                break;
            case MeshDomainClass::PerforatedPlate:
                baseName = QStringLiteral("多孔扫掠板域");
                break;
            case MeshDomainClass::ComplexCurved:
                baseName = QStringLiteral("复杂曲面域");
                break;
            }
            if (classCounts.value(classKey) > 1)
                group.name = QStringLiteral("%1-%2").arg(baseName).arg(nth);
            else
                group.name = baseName;

            QStringList notes;
            notes << QStringLiteral("%1 体").arg(group.solidUiIds.size());
            notes << QStringLiteral("尺度 %1~%2")
                         .arg(group.minExtent, 0, 'g', 4)
                         .arg(group.maxExtent, 0, 'g', 4);
            if (maxCylFaces >= 12)
                notes << QStringLiteral("最多 %1 柱面 / %2 面").arg(maxCylFaces).arg(maxTotalFaces);
            if (groupMinCylRadius > 0.0)
                notes << QStringLiteral("最小孔半径 %1").arg(groupMinCylRadius, 0, 'g', 4);
            if (group.recommendedSurfaceCurvature == 0)
                notes << QStringLiteral("孔径与网格尺寸匹配，已关闭曲率细化");
            else if (group.recommendedMinMode == 1)
                notes << QStringLiteral("最小尺寸下限 %1（避免细小倒角/窄面加密爆炸）")
                             .arg(group.recommendedMinSize, 0, 'g', 4);
            else if (group.recommendedFineness == 0)
                notes << QStringLiteral("采用很粗档位与自动最小尺寸，兼顾小孔特征与单元规模");
            if (group.recommendedOptimize == 0)
                notes << QStringLiteral("很粗快速模式关闭3轮优化以大幅提速");
            group.summary = notes.join(QStringLiteral("；"));
            result.groups.push_back(std::move(group));
        }

        return result;
    }

    static MeshDomainClassificationResult classify(const NativeCadSnapshot& cad,
                                                   const QVector<int>& scopeUiIds = {},
                                                   const QSet<int>& excludedUiIds = {},
                                                   int targetFineness = 0)
    {
        if (cad.shape.IsNull())
            return {};
        return classify(cad.entities[3], scopeUiIds, excludedUiIds, targetFineness);
    }
};

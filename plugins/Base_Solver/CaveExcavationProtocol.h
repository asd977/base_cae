#pragma once

#include <QDir>
#include <QFile>
#include <QHash>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QTextStream>
#include <QVarLengthArray>
#include <QVector>
#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace CaveExcavationProtocol
{
struct BoundaryFace
{
    int element = 0;
    QVector<qint64> pointIds;
};

// Topological index of solid-element faces (3D) or edges (2D) for excavation IIJX
// export. Mirrors native FAEXCA (IDELBOUND=1): deduplicates collapsed-vertex faces,
// drops zero-area/zero-length degenerate faces, excludes faces shared with same-stage
// or earlier-excavated elements, and requires an actual retained solid neighbor on
// the opposite side so unshared exterior or non-conforming slit faces are never
// written into IIJX_E*/IIJX_T*.
struct BoundaryTopology
{
    struct CompactFace
    {
        std::array<qint64, 4> pointIds{{0, 0, 0, 0}};
        int count = 0;
    };

    struct FaceKey
    {
        std::array<qint64, 4> sortedIds{{
            std::numeric_limits<qint64>::min(),
            std::numeric_limits<qint64>::min(),
            std::numeric_limits<qint64>::min(),
            std::numeric_limits<qint64>::min()
        }};
        int count = 0;

        bool operator==(const FaceKey& other) const
        {
            return count == other.count && sortedIds == other.sortedIds;
        }
    };

    struct FaceKeyHash
    {
        size_t operator()(const FaceKey& key) const noexcept
        {
            size_t h = static_cast<size_t>(key.count);
            for (int i = 0; i < key.count; ++i)
            {
                h ^= std::hash<qint64>{}(key.sortedIds[i])
                     + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            }
            return h;
        }
    };

    int dimension = 3;
    std::unordered_map<FaceKey, QVarLengthArray<int, 2>, FaceKeyHash> ownersByKey;
    QHash<int, QVarLengthArray<CompactFace, 6>> facesByElement;

    explicit BoundaryTopology(int dim = 3)
        : dimension(dim)
    {
    }

    static bool canonicalizeFace(const qint64* rawPoints, int rawCount, int dimension,
                                 CompactFace& uniqueOut, FaceKey& keyOut)
    {
        if (!rawPoints || rawCount <= 0)
            return false;
        const int minNodes = (dimension == 2 ? 2 : 3);
        const int maxNodes = (dimension == 2 ? 2 : 4);
        if (rawCount < minNodes || rawCount > maxNodes)
            return false;

        uniqueOut = CompactFace{};
        for (int i = 0; i < rawCount; ++i)
        {
            const qint64 pid = rawPoints[i];
            bool duplicate = false;
            for (int j = 0; j < uniqueOut.count; ++j)
            {
                if (uniqueOut.pointIds[j] == pid)
                {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
            {
                if (uniqueOut.count >= maxNodes)
                    return false;
                uniqueOut.pointIds[uniqueOut.count++] = pid;
            }
        }
        if (uniqueOut.count < minNodes || uniqueOut.count > maxNodes)
            return false;

        keyOut = FaceKey{};
        keyOut.count = uniqueOut.count;
        for (int i = 0; i < uniqueOut.count; ++i)
            keyOut.sortedIds[i] = uniqueOut.pointIds[i];
        std::sort(keyOut.sortedIds.begin(), keyOut.sortedIds.begin() + keyOut.count);
        return true;
    }

    void addElementFace(int elementId, const qint64* rawPoints, int rawCount)
    {
        if (elementId <= 0)
            return;
        CompactFace uniqueFace;
        FaceKey key;
        if (!canonicalizeFace(rawPoints, rawCount, dimension, uniqueFace, key))
            return;

        auto& owners = ownersByKey[key];
        if (!owners.contains(elementId))
            owners.push_back(elementId);
        facesByElement[elementId].push_back(uniqueFace);
    }

    void addElementFace(int elementId, const QVector<qint64>& rawPoints)
    {
        addElementFace(elementId, rawPoints.constData(), int(rawPoints.size()));
    }

    QVector<BoundaryFace> extractInterfaceFaces(const QVector<int>& selectedElements,
                                                const QSet<int>& excludedElements) const
    {
        QSet<int> effectiveExcluded = excludedElements;
        effectiveExcluded.reserve(effectiveExcluded.size() + selectedElements.size());
        for (int ke : selectedElements)
            effectiveExcluded.insert(ke);

        QVector<BoundaryFace> result;
        std::unordered_set<FaceKey, FaceKeyHash> writtenKeys;

        for (int ke : selectedElements)
        {
            const auto elemIt = facesByElement.constFind(ke);
            if (elemIt == facesByElement.constEnd())
                continue;

            for (const CompactFace& face : elemIt.value())
            {
                FaceKey key;
                key.count = face.count;
                for (int i = 0; i < face.count; ++i)
                    key.sortedIds[i] = face.pointIds[i];
                std::sort(key.sortedIds.begin(), key.sortedIds.begin() + key.count);

                if (writtenKeys.find(key) != writtenKeys.end())
                    continue;

                const auto ownerIt = ownersByKey.find(key);
                if (ownerIt == ownersByKey.end())
                    continue;

                bool hasOtherExcludedOwner = false;
                bool hasRetainedNeighbor = false;
                for (int ownerKe : ownerIt->second)
                {
                    if (ownerKe == ke)
                        continue;
                    if (effectiveExcluded.contains(ownerKe))
                    {
                        hasOtherExcludedOwner = true;
                        break;
                    }
                    hasRetainedNeighbor = true;
                }

                if (hasOtherExcludedOwner || !hasRetainedNeighbor)
                    continue;

                writtenKeys.insert(key);
                BoundaryFace out;
                out.element = ke;
                out.pointIds.reserve(face.count);
                for (int i = 0; i < face.count; ++i)
                    out.pointIds.push_back(face.pointIds[i]);
                result.push_back(std::move(out));
            }
        }
        return result;
    }
};

// Match the last static task actually requested by ICAVE. CASE01 itself is
// never a static result directory in AUTOCAVE.
inline QString dynamicStateSubdirectory(bool lining, bool incrementalSupport,
    bool incrementalExcavation, bool wholeSupport, int levels, bool crane)
{
    Q_UNUSED(crane);
    // In AUTOCAVE, {E|J}{NN}PART is only the intermediate release step for the crane
    // installation stage; the completed state of stage NN is always {E|J}{NN}.
    const QString code=QStringLiteral("%1").arg(qMax(1,levels),2,10,QLatin1Char('0'));
    if(lining)return QStringLiteral("CASE01LINE");
    if(incrementalSupport)return QStringLiteral("CASE01JACA/J%1").arg(code);
    if(incrementalExcavation)return QStringLiteral("CASE01EXCA/E%1").arg(code);
    return wholeSupport?QStringLiteral("CASE01JALL"):QStringLiteral("CASE01EALL");
}
// EXCAIIWL interprets the second association as ILAY, not the adjacent KE.
// Keep this contract local to excavation; other IIJX consumers use KE2.
inline void writeFace(QTextStream& out, int ordinal, int element, int layer,
                      const QVector<int>& nodes, int reinforcement)
{
    out << QString("%1%2%3").arg(ordinal, 9).arg(element, 9).arg(layer, 9);
    for (int node : nodes)
        out << QString("%1").arg(node, 9);
    out << QString("%1\n").arg(reinforcement, 10);
}

// The deployed legacy CPU solver appends .DAT twice in the EALL branch, then
// reads the canonical name. Supply both names in the analysis workspace only.
// NEWDIR also requires FLAG_DIR.DAT when a directory already exists.
inline bool prepareElementInputs(const QDir& input, const QDir& workspace,
                                 int levelCount, QString* error)
{
    auto fail = [&](const QString& path) {
        if (error)
            *error = QStringLiteral("无法准备开挖单元计算文件：%1").arg(path);
        return false;
    };
    auto write = [&](const QString& path, const QByteArray& bytes) {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()
               && file.commit();
    };
    if (levelCount < 1)
        return fail(input.absolutePath());
    const QString name = QStringLiteral("IIKE_T01-%1.DAT")
                             .arg(levelCount, 2, 10, QLatin1Char('0'));
    QFile source(input.filePath(name));
    if (!source.open(QIODevice::ReadOnly))
        return fail(source.fileName());
    const QByteArray bytes = source.readAll();
    if (bytes.isEmpty())
        return fail(source.fileName());
    const QString alias = input.filePath(name + QStringLiteral(".DAT"));
    if (!write(alias, bytes))
        return fail(alias);

    // The UI currently exports a single case (ICASE=1). These are input-only
    // directories until the solver creates results; refresh them on every run.
    for (const QString& task : {QStringLiteral("CASE01EALL"), QStringLiteral("CASE01JALL")})
    {
        const QDir target(workspace.filePath(task));
        if (!QDir().mkpath(target.absolutePath()))
            return fail(target.absolutePath());
        const QString flag = target.filePath(QStringLiteral("FLAG_DIR.DAT"));
        if (!write(flag, QByteArrayLiteral("   1 IFLAG\n")) ||
            !write(target.filePath(name), bytes))
            return fail(target.absolutePath());
    }
    return true;
}
}

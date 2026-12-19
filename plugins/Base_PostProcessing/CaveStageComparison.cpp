#include "CaveStageComparison.h"

#include "PostResultAutoPrepare.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace CaveStageComparison
{
namespace
{
QList<QByteArray> fields(QFile& file)
{
    return file.readLine().simplified().split(' ');
}

std::optional<double> number(QByteArray field)
{
    bool ok = false;
    const double value = field.replace('D', 'E').replace('d', 'e').toDouble(&ok);
    return ok && std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
}

struct MeshHeader
{
    int nodes = 0;
    int dimension = 0;
    int cells = 0;
    int width = 0;
};

MeshHeader readHeader(QFile& file)
{
    const auto row = fields(file);
    file.readLine();
    return {row.value(0).toInt(), row.value(1).toInt(), row.value(2).toInt(),
            row.value(3).toInt()};
}

bool valid(const MeshHeader& header)
{
    return (header.dimension == 2 || header.dimension == 3) &&
        header.nodes > 0 && header.cells > 0 && header.width > 0 && header.width <= 64;
}

std::optional<Position> coordinates(const QList<QByteArray>& row, int dimension)
{
    Position result{};
    for (int axis = 0; axis < dimension; ++axis)
    {
        const auto value = number(row.value(axis));
        if (!value)
            return std::nullopt;
        result[axis] = *value;
    }
    return result;
}

std::optional<Position> locateNode(const Case& baseline, int node)
{
    for (const QString& directory : baseline.stages)
    {
        QFile file(QDir(directory).filePath(QStringLiteral("IIIN.TXT")));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const MeshHeader header = readHeader(file);
        if (!valid(header))
            continue;
        for (int i = 0; i < header.nodes && !file.atEnd(); ++i)
        {
            const auto row = fields(file);
            if (row.value(header.dimension).toInt() == node)
                return coordinates(row, header.dimension);
        }
    }
    return std::nullopt;
}

bool matches(const Position& a, const Position& b)
{
    for (int axis = 0; axis < 3; ++axis)
    {
        // The solver prints mesh coordinates to a finite number of digits.
        const double tolerance = 1.e-7 * std::max({1.0, std::abs(a[axis]), std::abs(b[axis])});
        if (std::abs(a[axis] - b[axis]) > tolerance)
            return false;
    }
    return true;
}

bool isContinuum(int kind, int dimension)
{
    if (dimension == 2)
        return kind == 3 || kind == 4 || kind == 11 || kind == 12 ||
               (kind >= 29 && kind <= 34) || kind == 38;
    return kind == 5 || kind == 6 || kind == 13 || (kind >= 35 && kind <= 37);
}

std::optional<Position> displacement(const QDir& directory, int node, int dimension)
{
    if (node <= 0)
        return std::nullopt;
    QFile file(directory.filePath(QStringLiteral("IIDISP.TXT")));
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    for (int i = 0; i < 3; ++i)
        file.readLine();
    while (!file.atEnd())
    {
        const auto row = fields(file);
        if (row.value(0).toInt() != node)
            continue;
        auto value = coordinates(row.mid(1), dimension);
        if (value)
        {
            for (double& component : *value)
                component *= 1000.0;
        }
        return value;
    }
    return std::nullopt;
}

QMap<int, double> barAreas(const QDir& directory)
{
    QFile file(directory.filePath(QStringLiteral("IMAT.DAT")));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto header = fields(file);
    const int materialCount = header.value(0).toInt();
    const int parameterCount = header.value(1).toInt();
    if (materialCount < 1 || materialCount > 300 || parameterCount < 8)
        return {};
    QMap<int, double> result;
    for (int first = 1; first <= materialCount && !file.atEnd(); first += 10)
    {
        QList<QByteArray> line;
        do { line = fields(file); } while (line.value(0).isEmpty() && !file.atEnd());
        file.readLine();
        for (int row = 1; row <= parameterCount && !file.atEnd(); ++row)
        {
            const auto values = fields(file);
            if (row != 8)
                continue;
            const int columns = std::min(10, materialCount - first + 1);
            if (values.value(columns).toInt() != 8)
                continue;
            for (int column = 0; column < columns; ++column)
            {
                const auto area = number(values.value(column));
                if (area && *area > 0.0)
                    result.insert(first + column, *area);
            }
        }
    }
    return result;
}

void readForces(const QDir& directory, const QHash<int, int>& materials, Stage& stage)
{
    QFile stress(directory.filePath(QStringLiteral("ISGMAR.TXT")));
    if (materials.isEmpty() || !stress.open(QIODevice::ReadOnly))
        return;
    const auto header = fields(stress);
    if (header.value(0).toInt() != 1 || header.value(2).toInt() < 2)
        return;
    stress.readLine();
    const auto areas = barAreas(directory);
    if (areas.isEmpty())
        return;

    struct Samples
    {
        std::optional<double> first;
        std::optional<double> second;
    };
    QHash<int, Samples> samples;
    while (!stress.atEnd())
    {
        const auto row = fields(stress);
        const int id = row.value(0).toInt();
        const auto mat = materials.constFind(id);
        if (mat == materials.cend())
            continue;
        const int point = row.value(1).toInt();
        if (point == 1)
            samples[id].first = number(row.value(2));
        else if (point == 2)
            samples[id].second = number(row.value(2));
    }
    for (auto it = samples.cbegin(); it != samples.cend(); ++it)
    {
        const auto area = areas.constFind(materials.value(it.key()));
        if (!it->first || !it->second || area == areas.cend())
            continue;
        // KETYPE=1 has two Gauss points. The output component is local
        // axial stress in Pa. Retain the signed force with larger magnitude.
        const double sigma = std::abs(*it->first) >= std::abs(*it->second)
            ? *it->first : *it->second;
        const double force = sigma * area.value() / 1000.0;
        if (std::isfinite(force))
            stage.bolts[it.key()].force = force;
    }
}

Stage readStage(const QString& path, const Position& point, int preferredNode, int level, bool supported)
{
    Stage result;
    if (path.isEmpty())
        return result;
    const QDir directory(path);
    QFile mesh(directory.filePath(QStringLiteral("IIIN.TXT")));
    if (!mesh.open(QIODevice::ReadOnly))
        return result;
    const MeshHeader header = readHeader(mesh);
    if (!valid(header))
        return result;

    QSet<int> candidates;
    for (int i = 0; i < header.nodes; ++i)
    {
        const auto row = fields(mesh);
        const auto xyz = coordinates(row, header.dimension);
        const int id = row.value(header.dimension).toInt();
        if (!xyz || id <= 0)
            return {};
        if (matches(*xyz, point))
            candidates.insert(id);
    }
    QSet<int> activeNodes;
    QHash<int, int> barMaterials;
    for (int i = 0; i < header.cells; ++i)
    {
        const auto row = fields(mesh);
        if (row.size() < header.width + 3)
            return {};
        const int id = row.at(0).toInt();
        const int kind = row.at(header.width + 1).toInt();
        const int material = row.at(header.width + 2).toInt();
        if (kind == 1 && id > 0)
        {
            const int layer = row.value(header.width + 3).toInt();
            const bool active = supported && material > 1 && layer >= -level;
            result.bolts[id].active = active;
            if (active)
                barMaterials.insert(id, material);
        }
        else if (material > 1 && !candidates.isEmpty() && isContinuum(kind, header.dimension))
        {
            for (int j = 1; j <= header.width; ++j)
            {
                const int node = row.at(j).toInt();
                if (candidates.contains(node))
                    activeNodes.insert(node);
            }
        }
    }
    result.available = true;
    // Coincident nodes can represent opposite sides of a discontinuity.
    // Use the monitored ID when available and only remap an unambiguous point.
    const int node = candidates.contains(preferredNode)
        ? (activeNodes.contains(preferredNode) ? preferredNode : 0)
        : (candidates.size() == 1 && activeNodes.size() == 1 ? *activeNodes.cbegin() : 0);
    result.displacement = displacement(directory, node, header.dimension);
    readForces(directory, barMaterials, result);
    return result;
}
}

QVector<Case> cases(const QString& projectDir)
{
    if (projectDir.isEmpty())
        return {};
    const QDir project(projectDir);
    static const QRegularExpression branch(QStringLiteral("^CASE(\\d+)(EXCA|JACA)$"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression level(QStringLiteral("^([EJ])(\\d+)$"),
                                           QRegularExpression::CaseInsensitiveOption);
    QVector<Case> result;
    QHash<QString, int> indexByKey;
    for (const auto& group : PostResultAutoPrepare::resultGroups(projectDir))
    {
        QDir dir(group.sourcePath);
        const auto stage = level.match(dir.dirName());
        if (!stage.hasMatch() || !QFileInfo::exists(dir.filePath(QStringLiteral("IIDISP.TXT"))) ||
            !QFileInfo::exists(dir.filePath(QStringLiteral("IIIN.TXT"))) || !dir.cdUp())
            continue;
        const auto task = branch.match(dir.dirName());
        if (!task.hasMatch())
            continue;
        const bool supported = task.captured(2).startsWith(QLatin1Char('J'), Qt::CaseInsensitive);
        if (supported != stage.captured(1).startsWith(QLatin1Char('J'), Qt::CaseInsensitive))
            continue;
        const int number = stage.captured(2).toInt();
        if (number <= 0)
            continue;
        const QString key = QUuid(group.analysisKey).isNull()
            ? project.relativeFilePath(dir.absolutePath())
            : group.analysisKey + QLatin1Char('|') + dir.dirName().toUpper();
        if (!indexByKey.contains(key))
        {
            indexByKey.insert(key, result.size());
            const QString name = group.analysisName.isEmpty() ? dir.dirName() : group.analysisName;
            const QString type = supported ? QStringLiteral("有支护") : QStringLiteral("无支护");
            result.push_back({key, QStringLiteral("%1 · %2 · 工况 %3")
                                   .arg(name, type, task.captured(1)), supported, {}});
        }
        result[indexByKey.value(key)].stages.insert(number, group.sourcePath);
    }
    return result;
}

Result compare(const Case& baseline, const Case& comparison, const Monitor& monitor)
{
    Result result;
    const auto point = monitor.position ? monitor.position : locateNode(baseline, monitor.node);
    if (!point)
    {
        result.error = QStringLiteral("基准工况中没有这个节点。请重新选择或输入节点编号。");
        return result;
    }
    result.position = *point;
    auto levels = baseline.stages.keys();
    for (int level : comparison.stages.keys())
    {
        if (!baseline.stages.contains(level))
            levels.push_back(level);
    }
    std::sort(levels.begin(), levels.end());
    for (int level : levels)
    {
        result.rows.push_back({level, readStage(baseline.stages.value(level), *point, monitor.node, level, baseline.supported),
            readStage(comparison.stages.value(level), *point, monitor.node, level, comparison.supported)});
    }
    if (std::none_of(result.rows.cbegin(), result.rows.cend(),
                     [](const Row& row) { return row.baseline.available || row.comparison.available; }))
        result.error = QStringLiteral("无法读取所选工况的逐级网格。请刷新工况并检查计算结果。");
    return result;
}
}

#pragma once

#include <QMap>
#include <QString>
#include <QVector>

#include <array>
#include <optional>

namespace CaveStageComparison
{
using Position = std::array<double, 3>;

struct Case
{
    QString key;
    QString label;
    bool supported = false;
    QMap<int, QString> stages;
};

struct Monitor
{
    int node = 0;
    std::optional<Position> position;
};

struct Bolt
{
    bool active = false;
    std::optional<double> force;
};

struct Stage
{
    bool available = false;
    std::optional<Position> displacement;
    QMap<int, Bolt> bolts;
};

struct Row
{
    int level = 0;
    Stage baseline;
    Stage comparison;
};

struct Result
{
    QString error;
    Position position{};
    QVector<Row> rows;
};

QVector<Case> cases(const QString& projectDir);
Result compare(const Case& baseline, const Case& comparison, const Monitor& monitor);
}

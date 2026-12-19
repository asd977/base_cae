#ifndef MATERIALLIBRARYDATA_H
#define MATERIALLIBRARYDATA_H

#include <QHash>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <services/MeshModuleControllerService.h>

struct MaterialEntry
{
    QString id;
    QString name;
    QMap<QString, QString> properties;
    QSet<int> appliedMatypes;
    QVector<DomainKey> appliedGroups;
    QHash<DomainKey, qint64> appliedGroupOrder;
    bool transitionOnly = false;
    int transitionMatype = -1;
    QString seepageModelKey;
    QString permeabilityUnit = QStringLiteral("Lu"); // display only, persisted K values are in Lu
    QString creepModelKey;
    QMap<QString, QString> seepageProperties;
};

struct MaterialModel
{
    QString key;
    QString displayName;

    int ib = 0; // IB 固定属性：默认 0

    QStringList columns;           // 列 key（用于 properties / 导出 / 存档）
    QStringList displayColumns;    // 列展示名（用于 UI 表头）
    QVector<int> columnOutputRows; // 输出行号映射（1-based 行号；<=0 表示不输出）

    QVector<MaterialEntry> materials;
};

QVector<MaterialModel> createDefaultMaterialModels();
QVector<MaterialModel> createSeepageSubModels();

// 新建材料/切换模型时使用的默认值。
// 仅用于缺失字段初始化，不覆盖用户已有值。
QString defaultMaterialPropertyValue(const QString& modelKey, const QString& column);

#endif // MATERIALLIBRARYDATA_H

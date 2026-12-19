#ifndef MATERIALMANAGERSERVICE_H
#define MATERIALMANAGERSERVICE_H

#include <QString>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QVector>
#include <QPair>
#include <services/MeshModuleControllerService.h>
class BasePage;

struct RockMaterialInfo
{
    int matype = 0;
    QString entryId;
    QString name;
    QString modelKey;
    int excavationState = 0; // CONMAT(:,100): 0 原岩, -1 开挖, 1 再生
    bool hasExcavationState = false;
    int motherMatype = 0;    // CONMAT(:,84)
    double modulusGpa = 0.0;
    double densityKgPerM3 = 0.0;
};

struct BarMaterialOption
{
    QString entryId;
    QString name;
    int canonicalMatype = 0; // 0 表示尚未绑定到任何 MATYPE
};

struct MaterialManagerService
{
    virtual ~MaterialManagerService()
    {
    }

    virtual BasePage* getMaterialManagerWidget() = 0;

    virtual void newProject() = 0;
    virtual bool saveProject() = 0;
    virtual bool loadProject() = 0;
    virtual void addMaterialFromMenu(const QString& modelKey) = 0;
    virtual void showBuiltinMaterialListDialog() = 0;
    virtual void showBuiltinSeepageListDialog() = 0;
    virtual void showMaterialTransitionDialog() = 0;
    virtual QVector<QPair<int, int>> materialTransitions() const = 0;
    virtual void setMaterialTransitions(const QVector<QPair<int, int>>& transitions) = 0;
    // 工况级静力->动力材料关系只作为本次 IMAT.DAT 生成参数传入，
    // 不写回材料库，也不随工程保存。key=动力材料编号，value=静力材料编号。
    virtual bool generateIMATFile(const QMap<int, int>& damDynamicSourceMappings = {}, bool seepageOnly = false) = 0;
    virtual bool hasConfiguredMaterials() const = 0;
    virtual QMap<int, QString> assignedMaterialLabels() const = 0;
    virtual QMap<int, QString> calculationMaterialLabels() const = 0;
    virtual QMap<int, QString> damStaticMaterialLabels() const = 0;
    virtual QMap<int, QString> damWetMaterialLabels(int sourceMatype) const = 0;
    virtual QMap<int, QString> damDynamicMaterialLabels() const = 0;
    virtual QVector<QPair<QString, QString>> assignableMaterialEntries() const { return {}; }
    virtual bool assignMatypesToMaterial(const QString& entryId, const QSet<int>& matypes,
                                         QString* message = nullptr)
    {
        Q_UNUSED(entryId);
        Q_UNUSED(matypes);
        Q_UNUSED(message);
        return false;
    }
    virtual bool assignGroupToMaterial(const QString& entryId, const DomainKey& groupKey,
                                       QString* message = nullptr)
    {
        Q_UNUSED(entryId);
        Q_UNUSED(groupKey);
        Q_UNUSED(message);
        return false;
    }
    virtual QString assignedMaterialLabelForGroup(const DomainKey& groupKey) const
    {
        Q_UNUSED(groupKey);
        return QString();
    }
    virtual QMap<int, RockMaterialInfo> rockMaterialInfos() const { return {}; }
    virtual QVector<BarMaterialOption> barMaterialOptions() const { return {}; }
    virtual QHash<int, int> consolidatedSolverMatypeMap() const { return {}; }
    virtual void focusMaterialEntry(const QString& entryId) { Q_UNUSED(entryId); }
};

#endif // MATERIALMANAGERSERVICE_H

#ifndef MATERIALMANAGER_H
#define MATERIALMANAGER_H

#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <services/ProjectManagerService.h>

#include <QHash>
#include <QMap>
#include <QSet>
#include <QSqlDatabase>
#include <QStringList>

#include "MaterialLibraryData.h"
#include "MaterialManagerWidget.h"

struct MaterialGroupCoverageInfo
{
    int totalCells = 0;
    int effectiveCells = 0;
    QStringList overriddenByNames;
};

class MaterialManagerWidget;
class MaterialEntryWidget;
class MaterialModelWidget;
class MaterialTransitionPage;
class ProjectNode;

class MaterialManager : public QObject, public MaterialManagerService
{
    Q_OBJECT
  public:
    MaterialManager();

    BasePage* getMaterialManagerWidget() override;
    void newProject() override;
    bool saveProject() override;
    bool loadProject() override;
    void addMaterialFromMenu(const QString& modelKey) override;
    void showBuiltinMaterialListDialog() override;
    void showBuiltinSeepageListDialog() override;
    void showMaterialTransitionDialog() override;
    QVector<QPair<int, int>> materialTransitions() const override;
    void setMaterialTransitions(const QVector<QPair<int, int>>& transitions) override;
    QMap<int, QString> assignedMaterialLabels() const override;
    QMap<int, QString> calculationMaterialLabels() const override;
    QMap<int, QString> damStaticMaterialLabels() const override;
    QMap<int, QString> damWetMaterialLabels(int sourceMatype) const override;
    QMap<int, QString> damDynamicMaterialLabels() const override;
    QVector<QPair<QString, QString>> assignableMaterialEntries() const override;
    bool assignMatypesToMaterial(const QString& entryId, const QSet<int>& matypes,
                                 QString* message = nullptr) override;
    bool assignGroupToMaterial(const QString& entryId, const DomainKey& groupKey,
                               QString* message = nullptr) override;
    QString assignedMaterialLabelForGroup(const DomainKey& groupKey) const override;
    QMap<int, RockMaterialInfo> rockMaterialInfos() const override;
    QVector<BarMaterialOption> barMaterialOptions() const override;
    QHash<int, int> consolidatedSolverMatypeMap() const override;
    void focusMaterialEntry(const QString& entryId) override;
    QVector<QPair<int, QString>> motherRockOptions(const QString& excludeEntryId = QString()) const;
    QVector<const MaterialEntry*> projectEntriesForModel(const QString& modelKey) const;
    QString deriveRockMaterial(const QString& sourceEntryId, int excavationState);
    QStringList dependentMaterialNamesForMother(const QString& motherEntryId) const;
    void syncUndergroundRockHierarchy();
    bool compileMaterialGroupsToMesh(QString* conflictSummary = nullptr);
    bool promoteGroupPriority(const QString& entryId, const DomainKey& groupKey,
                              QString* message = nullptr);
    MaterialGroupCoverageInfo groupCoverageForEntry(const QString& entryId,
                                                    const DomainKey& groupKey) const;
    QString formatGroupCoverageSuffix(const QString& entryId, const DomainKey& groupKey) const;
    bool removeGroupFromEntry(const QString& entryId, const DomainKey& groupKey);
    void setSelectedGroupForEntry(const QString& entryId, const DomainKey& key);
    void setPreviewGroupForEntry(const QString& entryId, const DomainKey& key);
    void setPreDeleteGroupForEntry(const QString& entryId, const DomainKey& key);
    DomainKey selectedGroupForEntry(const QString& entryId) const;
    DomainKey previewGroupForEntry(const QString& entryId) const;
    DomainKey preDeleteGroupForEntry(const QString& entryId) const;
    bool generateIMATFile(const QMap<int, int>& damDynamicSourceMappings = {}, bool seepageOnly = false) override;
    bool hasConfiguredMaterials() const override;

    QString addMaterialToModel(const QString& modelKey, bool addToProjectTree = true);

    const QVector<MaterialModel>& models() const;
    QVector<MaterialModel>& models();

    MaterialModel* findModel(const QString& key);
    MaterialEntry* findEntry(const QString& id, MaterialModel** outModel = nullptr);
    QString makeUniqueMaterialName(const QString& requestedName,
                                   const QString& excludeEntryId = QString()) const;
    bool changeEntryModel(const QString& entryId, const QString& targetModelKey,
                          QString* error = nullptr);

    void notifyLibraryChanged(bool refreshProjectTree = true);
    void notifyEntryUpdated(const QString& entryId, bool nameChanged);

    void focusOnMaterial(const QString& entryId);
    void focusOnModel(const QString& modelKey);

    void addEntryToProjectTree(const QString& entryId);
    void removeEntryFromProjectTree(const QString& entryId);

    QSet<int> availableMatypes() const;

    // ===== MATYPE 高亮核心接口 =====
    void refreshMatypeHighlight(const QString& entryId); // 按当前 entry 状态刷新网格
    void
    clearMatypeHighlight(const QString& entryId); // 清空该 entry 的所有高亮（含 preview/predelete）
    void clearAllMatypeHighlight();               // 清空全局高亮（推荐在离开模块时用）

    int selectedMatypeForEntry(const QString& entryId) const;
    void setSelectedMatypeForEntry(const QString& entryId, int matype);
    QSet<int> selectedMatypesForEntry(const QString& entryId) const;
    void setSelectedMatypesForEntry(const QString& entryId, const QSet<int>& matypes);

    int previewMatypeForEntry(const QString& entryId) const;
    void setPreviewMatypeForEntry(const QString& entryId, int matype);

    int preDeleteMatypeForEntry(const QString& entryId) const;
    void setPreDeleteMatypeForEntry(const QString& entryId, int matype);

    void applyMatypeToEntry(const QString& entryId, int matype);
    bool applyMatypesToEntry(const QString& entryId, const QSet<int>& matypes,
                             QString* message = nullptr);
    bool mergeEntryIntoEntry(const QString& sourceEntryId, const QString& targetEntryId);
    void onMeshGroupsChanged();
    void removeMatypeFromEntry(const QString& entryId, int matype);

    void refreshEntryWidgetMatypes(const QString& entryId, const QSet<int>& applied,
                                   int selectedMatype);

    bool generateCaculateFile(const QMap<int, int>& damDynamicSourceMappings = {}, bool seepageOnly = false);
    bool importIMATFile(const QString& filePath, int* importedCount = nullptr, QString* error = nullptr);

    QVector<QStringList> getValueStrings();
    void setValueStrings(QVector<QStringList> values);
    static bool isAutoNumberColumn(const QString& columnName);
    bool isSeepageModelKey(const QString& modelKey) const;
    const QVector<MaterialModel>& seepageModels() const;
    bool validateTransitionMatype(const QString& entryId, int matype, QString* error) const;
    QMap<int, QString> transitionSourceLabels() const;
    QMap<int, QString> transitionTargetLabels() const;
    void setPickContext(const QString& domain, const QString& uuid);
    void clearPickContext();

  private:
    void ensureTransitionNode();
    void newProjectForPath(const QString& workPath);
    void setupTreeWidget();
    void renameEntryFromProjectTree(const QString& entryId);
    void loadDefaultLibrary();
    void ensureEntryIds();
    bool consolidateRedundantMaterials();
    void normalizeMaterialNames();
    void rebuildProjectTree();
    void reparentUndergroundRockTreeItems();
    QString formatEntryTreeLabel(const MaterialModel* model, const MaterialEntry* entry) const;
    void clearProjectTree();
    void clearEntryProjectState(const QString& entryId);
    // 原 highlightMatypes 扩展为 3 态输入（Selected / Preview / PreDelete）
    void highlightMatypes(const QString& entryId, const QSet<int>& matypes, int selectedMatype,
                          int previewMatype, int preDeleteMatype);
    void refreshAllGroupEntryWidgets();

  private:
    MaterialManagerWidget* m_materialManagerWidget;

    // project tree
    ProjectNode* m_rootItem;
    QString m_rootItemUuid;
    QHash<QString, ProjectNode*> m_modelItems;
    QHash<QString, ProjectNode*> m_entryItems;

    QHash<QString, MaterialModelWidget*> m_modelWidgets;
    QHash<QString, MaterialEntryWidget*> m_entryWidgets;
    MaterialTransitionPage* m_transitionPage = nullptr;
    ProjectNode* m_transitionNode = nullptr;

    QVector<MaterialModel> m_models;
    QSet<QString> m_addedEntryIds;
    QVector<MaterialModel> m_seepageModels;
    QVector<QPair<int, int>> m_materialTransitions;

    // ===== 3态：Selected / Preview / PreDelete =====
    QHash<QString, int> m_selectedMatypes;
    QHash<QString, QSet<int>> m_selectedMatypeSets;
    QHash<QString, int> m_previewMatypes;
    QHash<QString, int> m_preDeleteMatypes;
    QHash<int, QString> m_matypeOwnerById;
    QHash<QString, DomainKey> m_selectedGroups;
    QHash<QString, DomainKey> m_previewGroups;
    QHash<QString, DomainKey> m_preDeleteGroups;
    bool m_compilingMaterialGroups = false;
    qint64 m_nextGroupOrder = 0;
    QHash<QString, QHash<DomainKey, MaterialGroupCoverageInfo>> m_groupCoverageCache;

    // services
    ProjectManagerService* m_projectManagerService = nullptr;
    QString m_workPath;
    QString m_pickDomain;
    QString m_pickUuid;
};

#endif // MATERIALMANAGER_H

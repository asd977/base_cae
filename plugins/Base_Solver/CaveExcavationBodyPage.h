#pragma once

#include <BasePage.h>
#include <PickManager.h>

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <vtkType.h>

class QComboBox;
class QPushButton;
class QListWidget;
class QTimer;
class QCheckBox;
namespace Ui
{
class CaveExcavationBodyPage;
}

class CaveExcavationBodyPage : public BasePage
{
    Q_OBJECT
  public:
    explicit CaveExcavationBodyPage(QWidget* parent = nullptr);
    ~CaveExcavationBodyPage() override;

    void beforeLoad() override;
    void beforeUnload() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

    int excavationLayer() const;
    void setExcavationLayer(int layer);
    void setSelectedDomainKeys(const QSet<DomainKey>& keys);
    QVector<int> selectedElementIds();
    QStringList staleSelectedGroupNames() const;
    void setEarlierStageElementOwners(const QHash<int, QString>& earlierStageByElem);
    void setCraneBeamElementIds(const QSet<int>& craneBeamElemIds);

  signals:
    void excavationLayerChanged(int layer);
    void selectionChanged();

  private slots:
    void onClearClicked();
    void onAddGroupClicked();
    void onRemoveSelectedGroupsClicked();
    void onGroupChanged(int index);
    void onGroupHovered(int index);
    void onGroupDropdownClosed();
    void onDomainPicked(const QString& domain, const QString& uuid, const DomainKey& key);

  private:
    QString pickDomain() const;
    void setupGroupCombo();
    QVector<int> availableGroupIds() const;
    QVector<DomainKey> availableDomainKeys() const;
    QString groupDisplayText(int groupId) const;
    QString domainKeyDisplayText(const DomainKey& key) const;
    QVector<vtkIdType> groupCellIds(int groupId) const;
    QVector<vtkIdType> domainKeyCellIds(const DomainKey& key) const;
    QVector<vtkIdType> visibleBoundaryFaceKeys(const QVector<vtkIdType>& cellIds) const;
    QVector<int> elementIdsFromCells(const QVector<vtkIdType>& cellIds) const;
    void refreshSelectedGroupList();
    void refreshGroupComboMarks();
    void updatePersistentSelectionFaces();
    void updateGroupDomainHighlight(const DomainKey& previewKey = DomainKey{});
    QSet<int> selectedLayerGroups();
    QSet<DomainKey> selectedDomainKeys() const;
    QString selectionGroupCategory() const;
    void onMeshGroupsChanged();
    PickMode currentPickMode() const;
    int layerDomainDim() const;

  private:
    Ui::CaveExcavationBodyPage* ui = nullptr;

    int m_lastHoveredIndex = -1;
    DomainKey m_pendingPreviewKey;

    QComboBox* m_groupCombo = nullptr;
    QPushButton* m_addGroupBtn = nullptr;
    QPushButton* m_removeGroupBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    QListWidget* m_groupList = nullptr;
    QTimer* m_groupPreviewTimer = nullptr;
    QCheckBox* m_viewPickCheck = nullptr;
    QHash<int, QString> m_earlierStageByElem;
    QSet<int> m_craneBeamElementIds;
    QSet<DomainKey> m_savedDomains;
    bool m_viewPickEnabled = false;
    bool m_pageActive = false;
    bool m_updatingGroupHighlight = false;
};

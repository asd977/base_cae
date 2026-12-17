#include "CaveExcavationBodyPage.h"

#include <CustomComboBox.h>
#include <EventManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <PickManager.h>
#include <ServiceRegistry.h>
#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkUnstructuredGrid.h>

#include <QColor>
#include <QHash>
#include <QComboBox>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QJsonArray>
#include <QJsonObject>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>

#include "ui_CaveExcavationBodyPage.h"

#include <QSet>
#include <QVariant>

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "SolverUiLayoutHelper.h"

namespace
{
QString encodeCavernDomainKey(const DomainKey& key)
{
    if (!key.isValid())
        return QString();
    return QStringLiteral("%1|%2|%3").arg(key.category).arg(key.dim).arg(key.id);
}

DomainKey decodeCavernDomainKey(const QVariant& data)
{
    if (data.typeId() != QMetaType::QString)
        return DomainKey{};
    const QStringList parts = data.toString().split(QLatin1Char('|'));
    if (parts.size() != 3)
        return DomainKey{};
    bool okDim = false;
    bool okId = false;
    const int dim = parts[1].toInt(&okDim);
    const int id = parts[2].toInt(&okId);
    if (!okDim || !okId)
        return DomainKey{};
    DomainKey key{parts[0], dim, id};
    return key.isValid() ? key : DomainKey{};
}
} // namespace

CaveExcavationBodyPage::CaveExcavationBodyPage(QWidget* parent)
    : BasePage("CaveExcavationBody"), ui(new Ui::CaveExcavationBodyPage)
{
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);
    Q_UNUSED(parent);

    m_groupCombo = ui->groupCombo;
    m_addGroupBtn = ui->addGroupButton;
    m_clearBtn = ui->clearButton;
    m_groupList = ui->groupList;
    m_viewPickCheck = new QCheckBox(QStringLiteral("启用视图点选"), ui->pickGroupBox);
    m_viewPickCheck->setChecked(m_viewPickEnabled);
    m_viewPickCheck->setToolTip(QStringLiteral("勾选后点击视图中的开挖区域可定位对应分组；"
        "点击“添加到当前”后才正式加入开挖范围，按 Esc 暂停点选。"));
    ui->gridLayout->addWidget(m_viewPickCheck, 2, 0, 1, 3);
    connect(m_viewPickCheck, &QCheckBox::toggled, this, [this](bool enabled)
    {
        m_viewPickEnabled = enabled;
        if (m_pageActive)
            PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, enabled);
    });
    connect(&PickManager::instance(), &PickManager::clickPickEnabledChanged, this,
            [this](const QString& domain, const QString& uuid, bool enabled)
            {
                if (domain != pickDomain() || uuid != m_uuid)
                    return;
                m_viewPickEnabled = enabled;
                if (m_viewPickCheck && m_viewPickCheck->isChecked() != enabled)
                {
                    const QSignalBlocker block(m_viewPickCheck);
                    m_viewPickCheck->setChecked(enabled);
                }
            });
    connect(&PickManager::instance(), &PickManager::domainSelected, this,
            &CaveExcavationBodyPage::onDomainPicked, Qt::UniqueConnection);
    m_removeGroupBtn = ui->removeGroupButton;
    m_groupPreviewTimer = new QTimer(this);
    m_groupPreviewTimer->setSingleShot(true);
    m_groupPreviewTimer->setInterval(45);

    connect(ui->excavationLayerSpinBox, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &CaveExcavationBodyPage::excavationLayerChanged);

    connect(m_groupPreviewTimer, &QTimer::timeout, this, [this]()
    {
        updateGroupDomainHighlight(m_pendingPreviewKey);
    });

    connect(m_addGroupBtn, &QPushButton::clicked,
            this, &CaveExcavationBodyPage::onAddGroupClicked);

    connect(m_removeGroupBtn, &QPushButton::clicked,
            this, &CaveExcavationBodyPage::onRemoveSelectedGroupsClicked);

    connect(m_clearBtn, &QPushButton::clicked,
            this, &CaveExcavationBodyPage::onClearClicked);

    connect(m_groupCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CaveExcavationBodyPage::onGroupChanged);

    if (auto* combo = qobject_cast<CustomComboBox*>(m_groupCombo))
    {
        connect(combo, &CustomComboBox::itemHovered,
                this, &CaveExcavationBodyPage::onGroupHovered);

        connect(combo, &CustomComboBox::dropdownClosed,
                this, &CaveExcavationBodyPage::onGroupDropdownClosed);
    }

    setupGroupCombo();
    refreshSelectedGroupList();

    EventManager::instance().registerHandler(
        QStringLiteral("mesh.groups.changed"), this,
        [this](const QVariantMap&) { onMeshGroupsChanged(); });
}

CaveExcavationBodyPage::~CaveExcavationBodyPage()
{
    delete ui;
}

QString CaveExcavationBodyPage::pickDomain() const
{
    return QStringLiteral("CaveExcavationBody/%1").arg(m_uuid);
}


void CaveExcavationBodyPage::beforeLoad()
{
    m_pageActive = true;
    setupGroupCombo();

    const PickMode mode = currentPickMode();

    PickManager::instance().activate(pickDomain(), m_uuid, mode);

    // View click selects a group candidate, not the excavation operation itself.
    // Use the same preferred category as the available excavation group list.
    const QString category = selectionGroupCategory();
    PickManager::instance().setPreferredDomainCategory(
        pickDomain(), m_uuid, QStringLiteral("Selection,") + category +
            (category == QLatin1String(kOriginalMatypeCategory) ? QStringLiteral(",MATYPE") : QString()));
    m_viewPickEnabled = false;
    if (m_viewPickCheck)
    {
        const QSignalBlocker block(m_viewPickCheck);
        m_viewPickCheck->setChecked(false);
    }
    PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, false);
    PickManager::instance().setBoxSelectEnabled(pickDomain(), m_uuid, false);
    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, PickMode::Face);
    PickManager::instance().clearSelection(pickDomain(), m_uuid, PickMode::Face);

    refreshSelectedGroupList();
    refreshGroupComboMarks();
    updateGroupDomainHighlight();
}

void CaveExcavationBodyPage::beforeUnload()
{
    m_pageActive = false;
    m_groupPreviewTimer->stop();
    m_pendingPreviewKey = DomainKey{};
    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, PickMode::Face);
    PickManager::instance().setPreviewDomain(pickDomain(), m_uuid, DomainKey{});
    PickManager::instance().setPreDeleteDomain(pickDomain(), m_uuid, DomainKey{});
    PickManager::instance().setSelectedDomain(pickDomain(), m_uuid, DomainKey{});
    PickManager::instance().clearSelection(pickDomain(), m_uuid, PickMode::Face);
    PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, false);

    PickManager::instance().deactivate(pickDomain(), m_uuid, currentPickMode());
}

QJsonObject CaveExcavationBodyPage::saveJson()
{
    QJsonObject obj;

    const QString category = selectionGroupCategory();
    const int dim = layerDomainDim();
    const QString savedCategory = category == QLatin1String(kOriginalMatypeCategory)
        ? QStringLiteral("MATYPE") : category;

    QList<DomainKey> applied = selectedDomainKeys().values();
    std::sort(applied.begin(), applied.end(), [](const DomainKey& a, const DomainKey& b)
    {
        if (a.category != b.category)
            return a.category < b.category;
        if (a.dim != b.dim)
            return a.dim < b.dim;
        return a.id < b.id;
    });

    QJsonArray selectedGroupsArr;
    QJsonArray selectedDomainsArr;
    for (const DomainKey& dk : applied)
    {
        if (dk.category.compare(category, Qt::CaseInsensitive) == 0)
            selectedGroupsArr.append(dk.id);
        QJsonObject domainObj;
        domainObj["category"] = dk.category == category ? savedCategory : dk.category;
        domainObj["dim"] = dk.dim;
        domainObj["id"] = dk.id;
        selectedDomainsArr.append(domainObj);
    }

    obj["selected_groups"] = selectedGroupsArr;
    obj["selected_group_category"] = savedCategory;
    obj["selected_group_dim"] = dim;
    obj["excavation_layer"] = excavationLayer();
    obj["enable_view_pick"] = m_viewPickEnabled;
    obj["selected_domains"] = selectedDomainsArr;

    // selected_domains 保存完整分组键；selected_groups 继续保留，兼容旧工程。
    // face_solid / edge_solid 保留为空数组，避免旧逻辑误把高亮面当成业务数据。
    obj["face_solid"] = QJsonArray();
    obj["edge_solid"] = QJsonArray();

    return obj;
}

void CaveExcavationBodyPage::loadJson(const QJsonObject& obj)
{
    setupGroupCombo();
    m_viewPickEnabled = false;
    if (m_viewPickCheck)
    {
        const QSignalBlocker block(m_viewPickCheck);
        m_viewPickCheck->setChecked(m_viewPickEnabled);
    }
    const QString categoryForPick = selectionGroupCategory();
    PickManager::instance().setPreferredDomainCategory(
        pickDomain(), m_uuid, QStringLiteral("Selection,") + categoryForPick +
            (categoryForPick == QLatin1String(kOriginalMatypeCategory) ? QStringLiteral(",MATYPE") : QString()));
    PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, false);

    if (obj.contains(QStringLiteral("excavation_layer")))
        setExcavationLayer(obj.value(QStringLiteral("excavation_layer")).toInt(-1));

    QSet<DomainKey> domains;

    const QString currentCategory = selectionGroupCategory();
    const int currentDim = layerDomainDim();

    QSet<int> availableGroups;
    for (int gid : availableGroupIds())
        availableGroups.insert(gid);

    QSet<int> availableSelectionIds;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        for (const MeshTagSet& set : meshSvc->selectionTagSets(true))
            availableSelectionIds.insert(set.key.id);
    }

    const QJsonArray selectedDomainsArr = obj.value("selected_domains").toArray();
    for (const QJsonValue& value : selectedDomainsArr)
    {
        const QJsonObject domainObj = value.toObject();
        const QString category = domainObj.value("category").toString().trimmed();
        const int dim = domainObj.value("dim").toInt(-1);
        const int gid = domainObj.value("id").toInt(std::numeric_limits<int>::min());
        if (gid == std::numeric_limits<int>::min() || gid == 0 || dim != currentDim)
            continue;

        if (category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0)
        {
            if (availableSelectionIds.isEmpty() || availableSelectionIds.contains(gid))
                domains.insert(DomainKey{QStringLiteral("Selection"), currentDim, gid});
            continue;
        }
        if (category.compare(currentCategory, Qt::CaseInsensitive) == 0 ||
            (currentCategory == QLatin1String(kOriginalMatypeCategory) &&
             category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0))
        {
            if (availableGroups.isEmpty() || availableGroups.contains(gid))
                domains.insert(DomainKey{currentCategory, currentDim, gid});
        }
    }

    // 兼容旧工程：旧数据只有 selected_groups，类别由当前网格明确的开挖分组用途决定。
    if (domains.isEmpty())
    {
        const auto selectedGroupsArr = obj.value("selected_groups").toArray();
        for (const auto& v : selectedGroupsArr)
        {
            const int gid = v.toInt(std::numeric_limits<int>::min());
            if (gid != std::numeric_limits<int>::min() && gid != 0 &&
                (availableGroups.isEmpty() || availableGroups.contains(gid)))
            {
                domains.insert(DomainKey{currentCategory, currentDim, gid});
            }
        }
    }

    m_savedDomains = domains;
    PickManager::instance().setAppliedDomains(pickDomain(), m_uuid, domains);

    PickManager::instance().setSelectedFaceKeys(
        pickDomain(), m_uuid, GridKind::Solid, QVector<vtkIdType>{}, true);
    PickManager::instance().setSelectedEdgeKeys(
        pickDomain(), m_uuid, GridKind::Solid, QVector<vtkIdType>{}, true);

    refreshSelectedGroupList();
    refreshGroupComboMarks();
    updateGroupDomainHighlight();
    emit selectionChanged();
}

QStringList CaveExcavationBodyPage::staleSelectedGroupNames() const
{
    QStringList names;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return names;

    QHash<int, QString> staleById;
    for (const MeshTagSet& set : meshSvc->selectionTagSets(true))
    {
        if (set.stale)
            staleById.insert(set.key.id, set.name.trimmed().isEmpty()
                                             ? QStringLiteral("网格组 %1").arg(set.key.id)
                                             : set.name.trimmed());
    }
    if (staleById.isEmpty())
        return names;

    for (const DomainKey& dk : selectedDomainKeys())
    {
        if (dk.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0 &&
            staleById.contains(dk.id))
        {
            const QString n = staleById.value(dk.id);
            if (!names.contains(n))
                names.push_back(n);
        }
    }
    return names;
}

void CaveExcavationBodyPage::setEarlierStageElementOwners(
    const QHash<int, QString>& earlierStageByElem)
{
    if (m_earlierStageByElem == earlierStageByElem)
        return;
    m_earlierStageByElem = earlierStageByElem;
    refreshSelectedGroupList();
}

void CaveExcavationBodyPage::setCraneBeamElementIds(const QSet<int>& craneBeamElemIds)
{
    if (m_craneBeamElementIds == craneBeamElemIds)
        return;
    m_craneBeamElementIds = craneBeamElemIds;
    refreshSelectedGroupList();
}

void CaveExcavationBodyPage::onMeshGroupsChanged()
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (meshSvc)
    {
        QSet<int> validSelectionIds;
        for (const MeshTagSet& set : meshSvc->selectionTagSets(true))
            validSelectionIds.insert(set.key.id);

        QSet<DomainKey> current = PickManager::instance().appliedDomains(pickDomain(), m_uuid);
        bool changed = false;
        if (current.isEmpty() && !m_savedDomains.isEmpty())
        {
            for (const DomainKey& savedKey : std::as_const(m_savedDomains))
            {
                if (savedKey.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0 &&
                    validSelectionIds.contains(savedKey.id))
                {
                    current.insert(savedKey);
                    changed = true;
                }
            }
        }
        for (auto it = current.begin(); it != current.end();)
        {
            if (it->category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0 &&
                !validSelectionIds.contains(it->id))
            {
                it = current.erase(it);
                changed = true;
            }
            else
            {
                ++it;
            }
        }
        m_savedDomains = current;
        if (changed)
            PickManager::instance().setAppliedDomains(pickDomain(), m_uuid, current);
    }

    setupGroupCombo();
    refreshSelectedGroupList();
    refreshGroupComboMarks();
    if (m_pageActive)
        updateGroupDomainHighlight();
    emit selectionChanged();
}

int CaveExcavationBodyPage::excavationLayer() const
{
    return ui->excavationLayerSpinBox->value();
}

void CaveExcavationBodyPage::setExcavationLayer(int layer)
{
    if (layer >= 0)
        layer = -1;
    ui->excavationLayerSpinBox->setValue(
        qBound(ui->excavationLayerSpinBox->minimum(), layer,
               ui->excavationLayerSpinBox->maximum()));
}

void CaveExcavationBodyPage::setSelectedDomainKeys(const QSet<DomainKey>& keys)
{
    setupGroupCombo();
    m_savedDomains = keys;
    PickManager::instance().setAppliedDomains(pickDomain(), m_uuid, keys);
    refreshSelectedGroupList();
    refreshGroupComboMarks();
    if (m_pageActive)
        updateGroupDomainHighlight();
    emit selectionChanged();
}

QVector<int> CaveExcavationBodyPage::selectedElementIds()
{
    std::set<int> uniq;

    const QSet<DomainKey> keys = selectedDomainKeys();
    for (const DomainKey& key : keys)
    {
        const QVector<int> elemIds = elementIdsFromCells(domainKeyCellIds(key));
        for (int ke : elemIds)
            uniq.insert(ke);
    }

    QVector<int> out;
    out.reserve(int(uniq.size()));

    for (int ke : uniq)
        out.push_back(ke);

    return out;
}

void CaveExcavationBodyPage::onDomainPicked(const QString& domain, const QString& uuid,
                                              const DomainKey& key)
{
    if (!m_viewPickEnabled || m_updatingGroupHighlight || !m_groupCombo ||
        domain != pickDomain() || uuid != m_uuid || key.dim != layerDomainDim())
        return;

    const bool isSelection = key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0;
    const QString category = selectionGroupCategory();
    const bool isSource = key.category.compare(category, Qt::CaseInsensitive) == 0 ||
        (category == QLatin1String(kOriginalMatypeCategory) && key.category == QStringLiteral("MATYPE"));
    if (!isSelection && !isSource)
        return;

    const DomainKey normalizedKey{
        isSelection ? QStringLiteral("Selection") : selectionGroupCategory(),
        layerDomainDim(),
        key.id
    };
    const int index = m_groupCombo->findData(encodeCavernDomainKey(normalizedKey));
    if (index < 0)
        return;
    m_groupPreviewTimer->stop();
    m_pendingPreviewKey = DomainKey{};
    {
        const QSignalBlocker blocker(m_groupCombo);
        m_groupCombo->setCurrentIndex(index);
    }
    updateGroupDomainHighlight();
}

void CaveExcavationBodyPage::onClearClicked()
{
    m_savedDomains.clear();
    PickManager::instance().setAppliedDomains(pickDomain(), m_uuid, {});
    PickManager::instance().setSelectedDomain(pickDomain(), m_uuid, DomainKey{});
    PickManager::instance().setPreviewDomain(pickDomain(), m_uuid, DomainKey{});
    PickManager::instance().setPreDeleteDomain(pickDomain(), m_uuid, DomainKey{});

    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, PickMode::Face);
    PickManager::instance().clearSelection(pickDomain(), m_uuid, PickMode::Face);

    refreshSelectedGroupList();
    refreshGroupComboMarks();
    updateGroupDomainHighlight();
    emit selectionChanged();
}

void CaveExcavationBodyPage::onAddGroupClicked()
{
    if (!m_groupCombo || m_groupCombo->currentIndex() < 0)
        return;

    const DomainKey key = decodeCavernDomainKey(m_groupCombo->currentData());
    if (!key.isValid())
        return;

    QSet<DomainKey> domains =
        PickManager::instance().appliedDomains(pickDomain(), m_uuid);

    domains.insert(key);

    m_savedDomains = domains;
    PickManager::instance().setAppliedDomains(pickDomain(), m_uuid, domains);

    refreshSelectedGroupList();
    refreshGroupComboMarks();
    updateGroupDomainHighlight();
    emit selectionChanged();
}

void CaveExcavationBodyPage::onRemoveSelectedGroupsClicked()
{
    if (!m_groupList)
        return;

    QSet<DomainKey> domains =
        PickManager::instance().appliedDomains(pickDomain(), m_uuid);

    const auto items = m_groupList->selectedItems();
    for (QListWidgetItem* item : items)
    {
        const DomainKey key = decodeCavernDomainKey(item->data(Qt::UserRole));
        if (key.isValid())
            domains.remove(key);
    }

    m_savedDomains = domains;
    PickManager::instance().setAppliedDomains(pickDomain(), m_uuid, domains);

    refreshSelectedGroupList();
    refreshGroupComboMarks();
    updateGroupDomainHighlight();
    emit selectionChanged();
}

void CaveExcavationBodyPage::onGroupChanged(int index)
{
    if (!m_groupCombo || index < 0 || index >= m_groupCombo->count())
        return;

    if (m_groupCombo->itemData(index).toString() == QStringLiteral("__new_group__"))
    {
        const QSignalBlocker blocker(m_groupCombo);
        m_groupCombo->setCurrentIndex(0);
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            meshSvc->openMeshGroupingForNewGroup();
        return;
    }

    m_groupPreviewTimer->stop();
    m_pendingPreviewKey = DomainKey{};
    updateGroupDomainHighlight();
}

void CaveExcavationBodyPage::onGroupHovered(int index)
{
    if (!m_groupCombo || index < 0 || index >= m_groupCombo->count())
        return;

    if (m_lastHoveredIndex >= 0 && m_lastHoveredIndex < m_groupCombo->count())
    {
        m_groupCombo->setItemData(m_lastHoveredIndex, QVariant(), Qt::BackgroundRole);
        m_groupCombo->setItemData(m_lastHoveredIndex, QVariant(), Qt::ForegroundRole);
    }

    m_groupCombo->setItemData(index, QColor(230, 247, 255), Qt::BackgroundRole);
    m_groupCombo->setItemData(index, QColor(20, 70, 160), Qt::ForegroundRole);
    m_lastHoveredIndex = index;

    m_pendingPreviewKey = decodeCavernDomainKey(m_groupCombo->itemData(index));
    m_groupPreviewTimer->start();
}

void CaveExcavationBodyPage::onGroupDropdownClosed()
{
    if (m_groupCombo && m_lastHoveredIndex >= 0 && m_lastHoveredIndex < m_groupCombo->count())
    {
        m_groupCombo->setItemData(m_lastHoveredIndex, QVariant(), Qt::BackgroundRole);
        m_groupCombo->setItemData(m_lastHoveredIndex, QVariant(), Qt::ForegroundRole);
    }

    m_lastHoveredIndex = -1;
    m_groupPreviewTimer->stop();
    m_pendingPreviewKey = DomainKey{};

    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, PickMode::Face);

    refreshGroupComboMarks();
    updateGroupDomainHighlight();
}

void CaveExcavationBodyPage::setupGroupCombo()
{
    if (!m_groupCombo)
        return;

    m_groupPreviewTimer->stop();
    m_pendingPreviewKey = DomainKey{};

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;

    const QVector<DomainKey> keys = availableDomainKeys();
    const QVariant currentGroup = m_groupCombo->currentData();

    m_groupCombo->blockSignals(true);
    m_groupCombo->clear();

    for (const DomainKey& key : keys)
    {
        QString text = domainKeyDisplayText(key).trimmed();
        if (text.isEmpty())
            text = QStringLiteral("ID %1").arg(key.id);
        m_groupCombo->addItem(text, encodeCavernDomainKey(key));
        m_groupCombo->setItemData(m_groupCombo->count() - 1, text, Qt::ToolTipRole);
    }
    m_groupCombo->addItem(QStringLiteral("+ 去圈选新建网格组..."), QStringLiteral("__new_group__"));

    const int restoredIndex = currentGroup.isValid() ? m_groupCombo->findData(currentGroup) : -1;
    if (restoredIndex >= 0)
        m_groupCombo->setCurrentIndex(restoredIndex);

    m_groupCombo->blockSignals(false);

    if (m_addGroupBtn)
        m_addGroupBtn->setEnabled(!keys.isEmpty());

    if (m_removeGroupBtn)
        m_removeGroupBtn->setEnabled(true);

    if (m_groupList)
        m_groupList->setEnabled(true);

    refreshGroupComboMarks();
}

QVector<DomainKey> CaveExcavationBodyPage::availableDomainKeys() const
{
    QVector<DomainKey> out;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return out;

    const int dim = layerDomainDim();
    for (const MeshTagSet& set : meshSvc->selectionTagSets(false))
    {
        if (set.key.dim == dim && !set.cellIds.isEmpty())
            out.push_back(DomainKey{QStringLiteral("Selection"), dim, set.key.id});
    }

    const QString category = selectionGroupCategory();
    for (int gid : availableGroupIds())
        out.push_back(DomainKey{category, dim, gid});

    return out;
}

QVector<int> CaveExcavationBodyPage::availableGroupIds() const
{
    QVector<int> out;

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return out;

    const QVector<MeshTagSet> sets = meshSvc->domainTagSets();
    QString category = selectionGroupCategory();
    if (category == QLatin1String(kOriginalMatypeCategory) &&
        std::none_of(sets.cbegin(), sets.cend(), [](const MeshTagSet& set) {
            return set.key.category == QLatin1String(kOriginalMatypeCategory);
        }))
        category = QStringLiteral("MATYPE");

    for (const MeshTagSet& set : sets)
    {
        if (set.key.category.compare(category, Qt::CaseInsensitive) != 0)
            continue;

        if (set.key.id == 0)
            continue;

        if (!meshSvc->cellIdsOfTag(set.key).isEmpty())
            out.push_back(set.key.id);
    }

    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());

    return out;
}

QString CaveExcavationBodyPage::domainKeyDisplayText(const DomainKey& key) const
{
    if (!key.isValid())
        return QString();
    if (key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0)
    {
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
        {
            const QString name = meshSvc->domainDisplayText(key).trimmed();
            return name.isEmpty()
                ? QStringLiteral("[网格组] 网格组 %1").arg(key.id)
                : QStringLiteral("[网格组] %1").arg(name);
        }
        return QStringLiteral("[网格组] 网格组 %1").arg(key.id);
    }
    return groupDisplayText(key.id);
}

QString CaveExcavationBodyPage::groupDisplayText(int groupId) const
{
    if (groupId == 0)
        return QString();

    const QString category = selectionGroupCategory();
    if (category == QLatin1String(kOriginalMatypeCategory))
    {
        if (auto* materialSvc =
                ServiceRegistry::instance().getService<MaterialManagerService>())
        {
            QMap<int, QString> labels = materialSvc->assignedMaterialLabels();
            if (!labels.contains(groupId))
                labels = materialSvc->calculationMaterialLabels();
            const QString label = labels.value(groupId).trimmed();
            if (!label.isEmpty())
            {
                const int slash = label.lastIndexOf(QLatin1Char('/'));
                return slash >= 0 ? label.mid(slash + 1).trimmed() : label;
            }
        }
        return QStringLiteral("编号 %1").arg(groupId);
    }

    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        const QString text =
            meshSvc->domainDisplayText(DomainKey{category, layerDomainDim(), groupId}).trimmed();
        if (!text.isEmpty())
            return text;
    }

    return QStringLiteral("%1=%2").arg(category).arg(groupId);
}

QVector<vtkIdType> CaveExcavationBodyPage::domainKeyCellIds(const DomainKey& domainKey) const
{
    QVector<vtkIdType> out;

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc || !domainKey.isValid())
        return out;

    MeshTagKey key;
    key.category = domainKey.category;
    key.dim = domainKey.dim;
    key.id = domainKey.id;

    const QVector<MeshIdType> src = meshSvc->cellIdsOfTag(key);
    if (src.isEmpty())
        return out;

    vtkUnstructuredGrid* grid = meshSvc->getVtkUnstructuredGrid();
    if (!grid)
        grid = meshSvc->getVtkUnstructuredGridSolid();
    if (!grid)
        grid = PickManager::instance().solidGrid();

    const int targetDim = layerDomainDim();

    out.reserve(src.size());

    for (MeshIdType mid : src)
    {
        const vtkIdType cid = static_cast<vtkIdType>(mid);

        if (grid)
        {
            if (cid < 0 || cid >= grid->GetNumberOfCells())
                continue;

            vtkCell* cell = grid->GetCell(cid);
            if (!cell)
                continue;

            if (cell->GetCellDimension() != targetDim)
                continue;
        }

        out.push_back(cid);
    }

    return out;
}

QVector<vtkIdType> CaveExcavationBodyPage::groupCellIds(int groupId) const
{
    return domainKeyCellIds(DomainKey{selectionGroupCategory(), layerDomainDim(), groupId});
}

QVector<vtkIdType> CaveExcavationBodyPage::visibleBoundaryFaceKeys(
    const QVector<vtkIdType>& cellIds) const
{
    QVector<vtkIdType> out;

    if (cellIds.isEmpty())
        return out;

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();

    vtkUnstructuredGrid* grid = meshSvc ? meshSvc->getVtkUnstructuredGrid() : nullptr;
    if (!grid && meshSvc)
        grid = meshSvc->getVtkUnstructuredGridSolid();
    if (!grid)
        grid = PickManager::instance().solidGrid();

    if (!grid)
        return out;

    const int meshDim =
        PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();

    // 2D：二维开挖区域本身就是要显示的单元区域。
    // 这里把每个二维 cell 打包成 face key，用已有的面高亮通道显示。
    if (meshDim == 2)
    {
        out.reserve(cellIds.size());

        for (vtkIdType cid : cellIds)
        {
            if (cid < 0 || cid >= grid->GetNumberOfCells())
                continue;

            vtkCell* cell = grid->GetCell(cid);
            if (!cell || cell->GetCellDimension() != 2)
                continue;

            out.push_back(PickManager::instance().packFaceKey(cid, 0));
        }

        return out;
    }

    // 3D：对选中的体单元提取外表面。
    // 同一分组内部两个单元共享的面不显示，只显示该开挖体的外轮廓面。
    std::map<std::vector<vtkIdType>, std::pair<vtkIdType, int>> firstFace;
    std::set<std::vector<vtkIdType>> sharedFace;

    for (vtkIdType cid : cellIds)
    {
        if (cid < 0 || cid >= grid->GetNumberOfCells())
            continue;

        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != 3)
            continue;

        const int faceCount = cell->GetNumberOfFaces();

        for (int faceId = 0; faceId < faceCount; ++faceId)
        {
            vtkCell* face = cell->GetFace(faceId);
            if (!face || !face->GetPointIds())
                continue;

            std::vector<vtkIdType> key;
            key.reserve(face->GetNumberOfPoints());

            for (vtkIdType i = 0; i < face->GetNumberOfPoints(); ++i)
                key.push_back(face->GetPointId(i));

            std::sort(key.begin(), key.end());

            auto it = firstFace.find(key);
            if (it == firstFace.end())
            {
                firstFace[key] = std::make_pair(cid, faceId);
            }
            else
            {
                sharedFace.insert(key);
            }
        }
    }

    out.reserve(int(firstFace.size()));

    for (const auto& item : firstFace)
    {
        if (sharedFace.find(item.first) != sharedFace.end())
            continue;

        const vtkIdType cid = item.second.first;
        const int faceId = item.second.second;

        out.push_back(PickManager::instance().packFaceKey(cid, faceId));
    }

    return out;
}

QVector<int> CaveExcavationBodyPage::elementIdsFromCells(
    const QVector<vtkIdType>& cellIds) const
{
    QVector<int> out;

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();

    vtkUnstructuredGrid* grid = meshSvc ? meshSvc->getVtkUnstructuredGrid() : nullptr;
    if (!grid && meshSvc)
        grid = meshSvc->getVtkUnstructuredGridSolid();
    if (!grid)
        grid = PickManager::instance().solidGrid();

    if (!grid)
        return out;

    vtkDataArray* elemIdArr =
        vtkDataArray::SafeDownCast(grid->GetCellData()->GetArray("elem_id"));

    const int targetDim = layerDomainDim();

    out.reserve(cellIds.size());

    for (vtkIdType cid : cellIds)
    {
        if (cid < 0 || cid >= grid->GetNumberOfCells())
            continue;

        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != targetDim)
            continue;

        out.push_back(elemIdArr ? int(elemIdArr->GetTuple1(cid)) : int(cid + 1));
    }

    return out;
}

void CaveExcavationBodyPage::refreshSelectedGroupList()
{
    if (!m_groupList)
        return;

    m_groupList->clear();

    QSet<int> staleSelectionIds;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        for (const MeshTagSet& set : meshSvc->selectionTagSets(true))
        {
            if (set.stale)
                staleSelectionIds.insert(set.key.id);
        }
    }

    QList<DomainKey> keys = selectedDomainKeys().values();
    std::sort(keys.begin(), keys.end(), [](const DomainKey& a, const DomainKey& b)
    {
        if (a.category != b.category)
            return a.category < b.category;
        return a.id < b.id;
    });

    QMap<int, RockMaterialInfo> rockInfos;
    if (auto* materialService =
            ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        rockInfos = materialService->rockMaterialInfos();
    }
    vtkUnstructuredGrid* matGrid = nullptr;
    vtkDataArray* matArr = nullptr;
    vtkDataArray* elemIdArr = nullptr;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        matGrid = meshSvc->getVtkUnstructuredGrid();
        if (!matGrid)
            matGrid = meshSvc->getVtkUnstructuredGridSolid();
    }
    if (!matGrid)
        matGrid = PickManager::instance().solidGrid();
    if (matGrid && matGrid->GetCellData())
    {
        matArr = matGrid->GetCellData()->GetArray("MATYPE");
        elemIdArr = matGrid->GetCellData()->GetArray("elem_id");
    }

    for (const DomainKey& key : keys)
    {
        QString text = domainKeyDisplayText(key).trimmed();
        if (text.isEmpty())
            text = QStringLiteral("ID %1").arg(key.id);
        const QString enc = encodeCavernDomainKey(key);
        if (m_groupCombo)
        {
            const int index = m_groupCombo->findData(enc);
            if (index >= 0)
                text = m_groupCombo->itemText(index);
        }

        bool materialWarning = false;
        if (key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0 &&
            staleSelectionIds.contains(key.id))
        {
            text += QStringLiteral("（⚠️ 网格重划后已失效，请重新圈选）");
            materialWarning = true;
        }
        else
        {
            const QVector<vtkIdType> cells = domainKeyCellIds(key);
            QVector<int> allElemIds = elementIdsFromCells(cells);
            std::sort(allElemIds.begin(), allElemIds.end());
            allElemIds.erase(std::unique(allElemIds.begin(), allElemIds.end()), allElemIds.end());

            QVector<int> elemIds;
            elemIds.reserve(allElemIds.size());
            int craneOverlapCount = 0;
            for (int eid : allElemIds)
            {
                if (m_craneBeamElementIds.contains(eid))
                    ++craneOverlapCount;
                else
                    elemIds.push_back(eid);
            }

            if (!allElemIds.isEmpty())
            {
                int earlierCount = 0;
                QSet<QString> earlierStages;
                for (int eid : elemIds)
                {
                    const QString owner = m_earlierStageByElem.value(eid);
                    if (!owner.isEmpty())
                    {
                        ++earlierCount;
                        earlierStages.insert(owner);
                    }
                }
                if (elemIds.isEmpty() && craneOverlapCount > 0)
                {
                    text += QStringLiteral("（%1 单元，全部属于吊车梁区域，本级无有效开挖单元）")
                                .arg(allElemIds.size());
                    materialWarning = true;
                }
                else if (earlierCount > 0)
                {
                    QStringList owners = earlierStages.values();
                    std::sort(owners.begin(), owners.end());
                    text += QStringLiteral("（新增 %1/%2 单元，%3 单元已在%4开挖）")
                                .arg(elemIds.size() - earlierCount)
                                .arg(elemIds.size())
                                .arg(earlierCount)
                                .arg(owners.join(QStringLiteral("、")));
                }
                else if (craneOverlapCount > 0)
                {
                    text += QStringLiteral("（有效开挖 %1 单元，另含吊车梁 %2 单元计算时自动排除）")
                                .arg(elemIds.size())
                                .arg(craneOverlapCount);
                }
                else
                {
                    text += QStringLiteral("（%1 单元）").arg(elemIds.size());
                }
            }

            // 仅检查实际参与开挖的单元（自动跳过已划入吊车梁区域的单元），避免对吊车梁再生材料误报“不可开挖”
            if (!rockInfos.isEmpty() && (!elemIds.isEmpty() || allElemIds.isEmpty()))
            {
                QSet<int> matIds;
                if (matArr && matGrid && !cells.isEmpty())
                {
                    for (vtkIdType cid : cells)
                    {
                        if (cid < 0 || cid >= matGrid->GetNumberOfCells())
                            continue;
                        const int eid = elemIdArr
                            ? static_cast<int>(elemIdArr->GetTuple1(cid))
                            : static_cast<int>(cid + 1);
                        if (m_craneBeamElementIds.contains(eid))
                            continue;
                        matIds.insert(static_cast<int>(matArr->GetTuple1(cid)));
                    }
                }
                else if (key.category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0 ||
                         key.category.compare(QLatin1String(kOriginalMatypeCategory), Qt::CaseInsensitive) == 0)
                {
                    matIds.insert(key.id);
                }
                QStringList rebornIds;
                QStringList origIds;
                QStringList legacyIds;
                for (int mid : matIds)
                {
                    if (!rockInfos.contains(mid))
                        continue;
                    const RockMaterialInfo& info = rockInfos[mid];
                    if (!info.hasExcavationState)
                        continue;
                    if (info.excavationState == 1)
                        rebornIds << QString::number(mid);
                    else if (info.excavationState == 0)
                        origIds << QString::number(mid);
                    else if (info.excavationState != -1)
                        legacyIds << QString::number(mid);
                }
                rebornIds.sort();
                origIds.sort();
                legacyIds.sort();
                if (!rebornIds.isEmpty())
                {
                    text += QStringLiteral(" [含再生材料 %1，不可开挖]")
                                .arg(rebornIds.join(QStringLiteral("、")));
                    materialWarning = true;
                }
                else if (!legacyIds.isEmpty())
                {
                    text += QStringLiteral(" [材料 %1 状态异常，需设为开挖岩类]")
                                .arg(legacyIds.join(QStringLiteral("、")));
                    materialWarning = true;
                }
                else if (!origIds.isEmpty())
                {
                    text += QStringLiteral(" [当前为普通围岩，加固计算需改为开挖岩类]");
                    materialWarning = true;
                }
            }
        }

        auto* item = new QListWidgetItem(text, m_groupList);
        item->setData(Qt::UserRole, enc);
        item->setToolTip(text);
        if (materialWarning)
            item->setForeground(QColor(QStringLiteral("#c26400")));
    }
}

void CaveExcavationBodyPage::refreshGroupComboMarks()
{
    if (!m_groupCombo)
        return;

    for (int i = 0; i < m_groupCombo->count(); ++i)
    {
        m_groupCombo->setItemData(i, QVariant(), Qt::BackgroundRole);
        m_groupCombo->setItemData(i, QVariant(), Qt::ForegroundRole);
    }
}

void CaveExcavationBodyPage::updatePersistentSelectionFaces()
{
    QVector<vtkIdType> allFaceKeys;

    const QSet<DomainKey> keys = selectedDomainKeys();

    for (const DomainKey& dk : keys)
    {
        const QVector<vtkIdType> faceKeys =
            visibleBoundaryFaceKeys(domainKeyCellIds(dk));

        for (vtkIdType key : faceKeys)
            allFaceKeys.push_back(key);
    }

    PickManager::instance().setSelectedFaceKeys(
        pickDomain(), m_uuid, GridKind::Solid, allFaceKeys, true);
}

void CaveExcavationBodyPage::updateGroupDomainHighlight(const DomainKey& previewKey)
{
    const DomainKey selectedKey = m_groupCombo
        ? decodeCavernDomainKey(m_groupCombo->currentData())
        : DomainKey{};

    auto& pickManager = PickManager::instance();
    m_updatingGroupHighlight = true;
    pickManager.setSelectedDomain(pickDomain(), m_uuid, selectedKey);
    m_updatingGroupHighlight = false;
    pickManager.setPreviewDomain(pickDomain(), m_uuid, previewKey);
    pickManager.setPreDeleteDomain(pickDomain(), m_uuid, DomainKey{});
}

int CaveExcavationBodyPage::layerDomainDim() const
{
    const int meshDim =
        PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();

    return (meshDim == 2) ? 2 : 3;
}

PickMode CaveExcavationBodyPage::currentPickMode() const
{
    // 洞室开挖体选择本质是“分组选择”。
    // 业务数据保存区域分组编号；优先使用 Physical/SMESH REGION 分组，
    // 并过滤杆/线单元。
    return PickMode::Domain;
}

QSet<DomainKey> CaveExcavationBodyPage::selectedDomainKeys() const
{
    QSet<DomainKey> out;
    const QSet<DomainKey> owned =
        PickManager::instance().appliedDomains(pickDomain(), m_uuid);

    const QString category = selectionGroupCategory();
    const int dim = layerDomainDim();
    QSet<int> availableGroups;
    for (int gid : availableGroupIds())
        availableGroups.insert(gid);

    QSet<int> availableSelectionIds;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        for (const MeshTagSet& set : meshSvc->selectionTagSets(true))
            availableSelectionIds.insert(set.key.id);
    }

    for (const DomainKey& key : owned)
    {
        if (key.id == 0 || key.dim != dim)
            continue;
        if (key.category.compare(QStringLiteral("Selection"), Qt::CaseInsensitive) == 0)
        {
            if (availableSelectionIds.isEmpty() || availableSelectionIds.contains(key.id))
                out.insert(DomainKey{QStringLiteral("Selection"), dim, key.id});
            continue;
        }
        if (key.category.compare(category, Qt::CaseInsensitive) == 0 &&
            (availableGroups.isEmpty() || availableGroups.contains(key.id)))
        {
            out.insert(DomainKey{category, dim, key.id});
        }
    }
    return out;
}

QSet<int> CaveExcavationBodyPage::selectedLayerGroups()
{
    QSet<int> out;
    const QString category = selectionGroupCategory();
    for (const DomainKey& key : selectedDomainKeys())
    {
        if (key.category.compare(category, Qt::CaseInsensitive) == 0)
            out.insert(key.id);
    }
    return out;
}

QString CaveExcavationBodyPage::selectionGroupCategory() const
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return QStringLiteral("LAYER");
    // The same purpose map is used by excavation picking, the crane-beam page,
    // and imported source-domain grouping. Never derive it from MATYPE values.
    const QString category = meshSvc->domainCategoryForUse(MeshDomainUse::ExcavationRegion);
    if (category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0)
        return QLatin1String(kOriginalMatypeCategory);
    return category.isEmpty() ? QStringLiteral("LAYER") : category;
}

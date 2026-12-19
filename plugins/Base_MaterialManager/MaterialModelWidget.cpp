#include "MaterialModelWidget.h"

#include <QAbstractItemView>
#include <QColor>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QTableWidgetItem>
#include <algorithm>
#include <cmath>

#include "MaterialManager.h"

namespace
{
QString formatAppliedMatypes(const QSet<int>& matypes)
{
    if (matypes.isEmpty())
        return QStringLiteral("—");
    QList<int> sorted = matypes.values();
    std::sort(sorted.begin(), sorted.end());
    QStringList parts;
    for (int id : sorted)
        parts << QString::number(id);
    return parts.join(QStringLiteral(", "));
}
} // namespace

MaterialModelWidget::MaterialModelWidget(MaterialManager* manager, QWidget* parent)
    : BasePage("MaterialModelWidget"), m_materialManager(manager), m_titleLabel(new QLabel(this)),
      m_summaryLabel(new QLabel(this)), m_table(new QTableWidget(this))
{
    setObjectName(QStringLiteral("materialModelPage"));
    setAttribute(Qt::WA_StyledBackground, true);

    m_titleLabel->setObjectName("pageHeaderLabel");

    m_table->setObjectName(QStringLiteral("materialModelSummaryTable"));
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(26);
    m_table->setWordWrap(false);
    m_table->setMinimumWidth(10);
    m_table->setMinimumHeight(180);
    connect(m_table, &QTableWidget::cellDoubleClicked, this,
            &MaterialModelWidget::onTableRowActivated);

    auto* openButton = new QPushButton(QString("新增材料"), this);
    connect(openButton, &QPushButton::clicked, this, &MaterialModelWidget::onOpenLibrary);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_titleLabel);

    auto* contentLayout = new QVBoxLayout();
    contentLayout->setContentsMargins(12, 12, 12, 12);
    contentLayout->setSpacing(10);
    layout->addLayout(contentLayout);

    auto* card = new QGroupBox(QStringLiteral("材料清单"), this);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setSpacing(8);
    cardLayout->addWidget(m_summaryLabel);
    cardLayout->addWidget(m_table, 1);

    contentLayout->addWidget(card, 1);
    contentLayout->addWidget(openButton);
}

void MaterialModelWidget::setModel(const MaterialModel& model)
{
    m_modelKey = model.key;
    m_titleLabel->setText(model.displayName);
    refreshTable();
}

void MaterialModelWidget::beforeLoad()
{
    if (!m_materialManager)
    {
        return;
    }
    m_materialManager->clearAllMatypeHighlight();
    refreshTable();
}

void MaterialModelWidget::beforeUnload()
{
    if (!m_materialManager)
    {
        return;
    }
    m_materialManager->clearAllMatypeHighlight();
}

void MaterialModelWidget::onOpenLibrary()
{
    if (m_modelKey.isEmpty())
    {
        return;
    }
    const QString entryId = m_materialManager->addMaterialToModel(m_modelKey, true);
    if (!entryId.isEmpty())
    {
        m_materialManager->focusOnMaterial(entryId);
    }
}

void MaterialModelWidget::onTableRowActivated(int row, int column)
{
    Q_UNUSED(column);
    if (!m_materialManager || !m_table || row < 0 || row >= m_table->rowCount())
        return;
    QTableWidgetItem* first = m_table->item(row, 0);
    if (!first)
        return;
    const QString entryId = first->data(Qt::UserRole).toString();
    if (!entryId.isEmpty())
        m_materialManager->focusOnMaterial(entryId);
}

void MaterialModelWidget::refreshTable()
{
    if (!m_materialManager || !m_table)
        return;

    const QVector<const MaterialEntry*> entries =
        m_materialManager->projectEntriesForModel(m_modelKey);
    const bool isRockExcavation =
        (m_modelKey == QStringLiteral("huangjinping_underground_plant"));

    m_table->clear();
    if (!isRockExcavation)
    {
        m_summaryLabel->setText(QStringLiteral("材料数：%1（双击行可跳转编辑）").arg(entries.size()));
        m_table->setColumnCount(2);
        m_table->setHorizontalHeaderLabels({QStringLiteral("材料名称"), QStringLiteral("已施加区域")});
        m_table->setRowCount(entries.size());
        for (int i = 0; i < entries.size(); ++i)
        {
            const MaterialEntry* e = entries.at(i);
            auto* nameItem = new QTableWidgetItem(e->name);
            nameItem->setData(Qt::UserRole, e->id);
            auto* areaItem = new QTableWidgetItem(formatAppliedMatypes(e->appliedMatypes));
            m_table->setItem(i, 0, nameItem);
            m_table->setItem(i, 1, areaItem);
        }
        m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        return;
    }

    // 围岩开挖模型：按“原岩 -> 派生（开挖/再生）”分组排序展示，一眼看清归属。
    int countOrig = 0, countExc = 0, countReborn = 0;
    QHash<int, QString> motherNameByMatype;
    QVector<const MaterialEntry*> origEntries;
    QVector<const MaterialEntry*> derivedEntries;
    for (const MaterialEntry* e : entries)
    {
        const QString st = e->properties.value(QStringLiteral("岩类分区"), QStringLiteral("0")).trimmed();
        if (st == QStringLiteral("0"))
        {
            ++countOrig;
            origEntries.append(e);
            for (int m : e->appliedMatypes)
                motherNameByMatype.insert(m, e->name);
        }
        else
        {
            if (st == QStringLiteral("-1"))
                ++countExc;
            else if (st == QStringLiteral("1"))
                ++countReborn;
            derivedEntries.append(e);
        }
    }

    QVector<const MaterialEntry*> ordered;
    ordered.reserve(entries.size());
    QSet<QString> placed;
    for (const MaterialEntry* orig : origEntries)
    {
        ordered.append(orig);
        placed.insert(orig->id);
        for (const MaterialEntry* d : derivedEntries)
        {
            if (placed.contains(d->id))
                continue;
            bool ok = false;
            const int ori = static_cast<int>(
                std::llround(d->properties.value(QStringLiteral("母岩材料编号")).toDouble(&ok)));
            if (ok && orig->appliedMatypes.contains(ori))
            {
                ordered.append(d);
                placed.insert(d->id);
            }
        }
    }
    for (const MaterialEntry* d : derivedEntries)
    {
        if (!placed.contains(d->id))
            ordered.append(d);
    }

    if (countExc > 0)
    {
        m_summaryLabel->setText(
            QStringLiteral("共 %1 项（原岩 %2｜半开挖 %3｜再生 %4，双击行可跳转）")
                .arg(entries.size())
                .arg(countOrig)
                .arg(countExc)
                .arg(countReborn));
    }
    else
    {
        m_summaryLabel->setText(
            QStringLiteral("共 %1 项（原岩 %2｜再生 %3，双击行可跳转）")
                .arg(entries.size())
                .arg(countOrig)
                .arg(countReborn));
    }

    m_table->setColumnCount(5);
    m_table->setHorizontalHeaderLabels({QStringLiteral("材料"), QStringLiteral("区域"),
                                        QStringLiteral("状态"), QStringLiteral("母岩"),
                                        QStringLiteral("E (GPa)")});
    m_table->setRowCount(ordered.size());

    for (int row = 0; row < ordered.size(); ++row)
    {
        const MaterialEntry* e = ordered.at(row);
        const QString st = e->properties.value(QStringLiteral("岩类分区"), QStringLiteral("0")).trimmed();
        const bool isOrig = (st == QStringLiteral("0"));
        QString stateText = QStringLiteral("原岩");
        if (st == QStringLiteral("-1"))
            stateText = QStringLiteral("半开挖");
        else if (st == QStringLiteral("1"))
            stateText = QStringLiteral("再生");
        else if (!isOrig)
            stateText = QStringLiteral("异常(%1)").arg(st);

        QString motherText = QStringLiteral("—");
        if (!isOrig)
        {
            bool ok = false;
            const int ori = static_cast<int>(
                std::llround(e->properties.value(QStringLiteral("母岩材料编号")).toDouble(&ok)));
            if (ok && ori >= 2)
            {
                const QString mName = motherNameByMatype.value(ori);
                motherText = mName.isEmpty() ? QString::number(ori) : mName;
            }
        }

        const QString displayName = isOrig ? e->name : (QStringLiteral("  └ ") + e->name);
        auto* nameItem = new QTableWidgetItem(displayName);
        nameItem->setData(Qt::UserRole, e->id);
        if (isOrig)
        {
            QFont f = nameItem->font();
            f.setBold(true);
            nameItem->setFont(f);
        }
        auto* areaItem = new QTableWidgetItem(formatAppliedMatypes(e->appliedMatypes));
        auto* stateItem = new QTableWidgetItem(stateText);
        if (!isOrig && st != QStringLiteral("-1") && st != QStringLiteral("1"))
            stateItem->setForeground(QColor(QStringLiteral("#c26400")));
        auto* motherItem = new QTableWidgetItem(motherText);
        auto* modItem = new QTableWidgetItem(
            e->properties.value(QStringLiteral("变形模量E（GPa）"), QStringLiteral("—")));

        m_table->setItem(row, 0, nameItem);
        m_table->setItem(row, 1, areaItem);
        m_table->setItem(row, 2, stateItem);
        m_table->setItem(row, 3, motherItem);
        m_table->setItem(row, 4, modItem);
    }

    auto* header = m_table->horizontalHeader();
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(4, QHeaderView::ResizeToContents);
}

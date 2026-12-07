#include "MeshAutomaticPlanWidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QVBoxLayout>

MeshAutomaticPlanWidget::MeshAutomaticPlanWidget(QWidget* parent)
    : QGroupBox(tr("网格方案"), parent)
{
    setObjectName(QStringLiteral("automaticMeshPlanResult"));
    setMinimumWidth(0);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 10, 8, 8);
    layout->setSpacing(6);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    layout->addWidget(m_status);
    m_simplifiedNotice = new QLabel(this);
    m_simplifiedNotice->setObjectName(QStringLiteral("automaticPlanSimplifiedNotice"));
    m_simplifiedNotice->setWordWrap(true);
    m_simplifiedNotice->setTextFormat(Qt::PlainText);
    m_simplifiedNotice->setStyleSheet(QStringLiteral(
        "background: #fff7e6; color: #8c5200; border: 1px solid #ffd591; "
        "border-radius: 4px; padding: 6px 8px;"));
    m_simplifiedNotice->hide();
    layout->addWidget(m_simplifiedNotice);
    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::PlainText);
    layout->addWidget(m_summary);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(5);
    layout->addWidget(m_progress);

    m_filters = new QWidget(this);
    auto* filters = new QHBoxLayout(m_filters);
    filters->setContentsMargins(0, 0, 0, 0);
    m_onlyBlocked = new QCheckBox(tr("仅看需处理"), m_filters);
    m_onlyBlocked->setObjectName(QStringLiteral("automaticPlanOnlyBlocked"));
    m_showFaces = new QCheckBox(tr("切分面"), m_filters);
    m_showEdges = new QCheckBox(tr("边界线"), m_filters);
    filters->addWidget(m_onlyBlocked);
    filters->addWidget(m_showFaces);
    filters->addWidget(m_showEdges);
    filters->addStretch();
    layout->addWidget(m_filters);

    m_table = new QTableWidget(0, 4, this);
    m_table->setObjectName(QStringLiteral("automaticMeshPlanTable"));
    m_table->setHorizontalHeaderLabels({tr("几何体"), tr("子域"), tr("网格方法"), tr("状态")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_table->setColumnWidth(0, 62);
    m_table->setColumnWidth(1, 48);
    m_table->setColumnWidth(3, 72);
    m_table->setMinimumHeight(96);
    m_table->setMaximumHeight(200);
    m_table->setMinimumWidth(0);
    layout->addWidget(m_table);
    m_empty = new QLabel(this);
    m_empty->setWordWrap(true);
    layout->addWidget(m_empty);
    m_details = new QPlainTextEdit(this);
    m_details->setReadOnly(true);
    m_details->setMinimumHeight(48);
    m_details->setMaximumHeight(80);
    layout->addWidget(m_details);

    m_regionActions = new QWidget(this);
    auto* actions = new QHBoxLayout(m_regionActions);
    actions->setContentsMargins(0, 0, 0, 0);
    auto* assign = new QPushButton(tr("指定算法"), m_regionActions);
    auto* partition = new QPushButton(tr("手动切分"), m_regionActions);
    auto* forceTet = new QPushButton(tr("使用四面体"), m_regionActions);
    for (auto* button : {assign, partition, forceTet}) actions->addWidget(button, 1);
    layout->addWidget(m_regionActions);

    auto* footer = new QHBoxLayout;
    m_adjust = new QPushButton(tr("调整所选区域"), this);
    m_adjust->setCheckable(true);
    m_copy = new QPushButton(tr("复制方案"), this);
    m_cancel = new QPushButton(tr("取消"), this);
    m_generate = new QPushButton(tr("生成网格"), this);
    m_generate->setObjectName(QStringLiteral("generateAutomaticPlanMesh"));
    m_generate->setMinimumHeight(30);
    footer->addWidget(m_adjust);
    footer->addWidget(m_copy);
    footer->addStretch();
    footer->addWidget(m_cancel);
    footer->addWidget(m_generate);
    layout->addLayout(footer);

    connect(m_onlyBlocked, &QCheckBox::toggled, this, &MeshAutomaticPlanWidget::applyFilter);
    connect(m_showEdges, &QCheckBox::toggled, this, &MeshAutomaticPlanWidget::edgesVisibilityChanged);
    connect(m_showFaces, &QCheckBox::toggled, this, &MeshAutomaticPlanWidget::facesVisibilityChanged);
    connect(m_table, &QTableWidget::currentCellChanged, this, [this] { updateSelection(); });
    connect(m_adjust, &QPushButton::toggled, this, [this] { updateActions(); });
    connect(assign, &QPushButton::clicked, this, [this] { if (selectedVolume() > 0) emit assignRequested(selectedVolume()); });
    connect(partition, &QPushButton::clicked, this, [this] { if (selectedVolume() > 0) emit partitionRequested(selectedVolume()); });
    connect(forceTet, &QPushButton::clicked, this, [this] { if (selectedVolume() > 0) emit forceTetRequested(selectedVolume()); });
    connect(m_generate, &QPushButton::clicked, this, &MeshAutomaticPlanWidget::generateRequested);
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        m_cancel->setEnabled(false);
        m_status->setText(tr("正在终止…"));
        emit cancelRequested();
    });
    connect(m_copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_report); });
    setMessage(QString());
}

void MeshAutomaticPlanWidget::setBusy(bool planning)
{
    setMessage(planning ? tr("正在生成分块方案…") : tr("正在生成网格…"));
    setTitle(planning ? tr("网格方案") : tr("网格生成"));
    m_busy = true;
    m_progress->show();
    m_cancel->setEnabled(true);
    m_cancel->show();
    updateActions();
}

void MeshAutomaticPlanWidget::setMessage(const QString& message, bool error)
{
    m_hasPlan = false;
    m_busy = false;
    m_executable = false;
    m_report = message;
    m_status->setText(message);
    m_status->setVisible(!message.isEmpty());
    m_status->setStyleSheet(error ? QStringLiteral("color: #a4262c;") : QString());
    m_simplifiedNotice->hide();
    m_summary->hide();
    m_progress->hide();
    m_filters->hide();
    m_table->hide();
    m_empty->hide();
    m_details->hide();
    m_cancel->hide();
    updateActions();
}

void MeshAutomaticPlanWidget::setPlan(const QString& summary, const QJsonArray& rows, bool executable,
                                    bool hasEdges, bool hasFaces, bool showEdges, bool showFaces,
                                    bool simplifiedTopologyPreview)
{
    m_hasPlan = true;
    m_busy = false;
    m_executable = executable && !rows.isEmpty();
    setTitle(tr("网格方案"));
    m_status->setStyleSheet({});
    const QString simplifiedText = tr("快速预览未含共享面切分，正式生成时部分区域可能回退四面体。");
    m_simplifiedNotice->setVisible(simplifiedTopologyPreview);
    if (simplifiedTopologyPreview)
        m_simplifiedNotice->setText(simplifiedText);
    m_summary->setText(summary);
    m_summary->show();
    m_progress->hide();
    m_cancel->hide();
    m_filters->show();
    m_table->setRowCount(rows.size());
    int blockedCount = 0;
    QStringList report;
    {
        const QSignalBlocker guard(m_table);
        for (int i = 0; i < rows.size(); ++i)
        {
            const auto row = rows[i].toObject();
            const bool blocked = row.value("blocked").toBool();
            blockedCount += blocked ? 1 : 0;
            auto* volume = new QTableWidgetItem(QString::number(row.value("region").toInt()));
            volume->setData(Qt::UserRole, row.value("region").toInt());
            volume->setData(Qt::UserRole + 1, blocked);
            volume->setData(Qt::UserRole + 2, row.value("reason").toString());
            m_table->setItem(i, 0, volume);
            m_table->setItem(i, 1, new QTableWidgetItem(QString::number(row.value("solid").toInt())));
            m_table->setItem(i, 2, new QTableWidgetItem(row.value("method").toString()));
            m_table->setItem(i, 3, new QTableWidgetItem(blocked ? tr("需处理") : tr("已就绪")));
            report << tr("几何体 %1 · 子域 %2 · %3 · %4").arg(volume->text(), m_table->item(i, 1)->text(),
                row.value("method").toString(), row.value("reason").toString());
        }
    }
    if (m_executable && !rows.isEmpty()) {
        m_status->clear();
        m_status->hide();
    } else {
        m_status->setText(rows.isEmpty() ? tr("未找到可规划区域")
                                         : tr("有 %1 个待处理区域").arg(blockedCount));
        m_status->show();
    }
    report.prepend(summary);
    if (simplifiedTopologyPreview)
        report.prepend(simplifiedText);
    if (!m_status->text().isEmpty())
        report.prepend(m_status->text());
    m_report = report.join(QLatin1Char('\n'));
    {
        const QSignalBlocker guard(m_onlyBlocked);
        m_onlyBlocked->setChecked(false); // Always show the complete plan first.
    }
    m_onlyBlocked->setText(tr("仅看需处理（%1）").arg(blockedCount));
    m_onlyBlocked->setEnabled(blockedCount > 0);
    {
        const QSignalBlocker edgeGuard(m_showEdges);
        m_showEdges->setEnabled(hasEdges);
        m_showEdges->setChecked(hasEdges && showEdges);
    }
    {
        const QSignalBlocker faceGuard(m_showFaces);
        m_showFaces->setEnabled(hasFaces);
        m_showFaces->setChecked(hasFaces && showFaces);
    }
    applyFilter();
}

int MeshAutomaticPlanWidget::selectedVolume() const
{
    const int row = m_table->currentRow();
    return m_hasPlan && row >= 0 && !m_table->isRowHidden(row) && m_table->item(row, 0)
        ? m_table->item(row, 0)->data(Qt::UserRole).toInt() : 0;
}

void MeshAutomaticPlanWidget::applyFilter()
{
    int first = -1;
    int firstBlocked = -1;
    for (int i = 0; i < m_table->rowCount(); ++i)
    {
        const bool blocked = m_table->item(i, 0)->data(Qt::UserRole + 1).toBool();
        const bool hidden = m_onlyBlocked->isChecked() && !blocked;
        m_table->setRowHidden(i, hidden);
        if (!hidden && first < 0) first = i;
        if (!hidden && blocked && firstBlocked < 0) firstBlocked = i;
    }
    const bool empty = first < 0;
    m_table->setVisible(!empty);
    m_empty->setText(m_onlyBlocked->isChecked() ? tr("无待处理区域") : tr("无可规划区域"));
    m_empty->setVisible(empty);
    m_table->setCurrentCell(firstBlocked >= 0 ? firstBlocked : first, first >= 0 ? 0 : -1);
    updateSelection();
}

void MeshAutomaticPlanWidget::updateSelection()
{
    const int volume = selectedVolume();
    m_details->setVisible(volume > 0);
    if (volume > 0)
    {
        const auto* item = m_table->item(m_table->currentRow(), 0);
        m_details->setPlainText(item->data(Qt::UserRole + 2).toString());
        m_adjust->setChecked(item->data(Qt::UserRole + 1).toBool());
        emit regionSelected(volume);
    }
    updateActions();
}

void MeshAutomaticPlanWidget::updateActions()
{
    const bool selected = !m_busy && selectedVolume() > 0;
    m_adjust->setVisible(selected);
    m_regionActions->setVisible(selected && m_adjust->isChecked());
    m_generate->setVisible(m_hasPlan);
    m_generate->setEnabled(!m_busy && m_executable);
    m_copy->setEnabled(!m_busy && !m_report.isEmpty());
}

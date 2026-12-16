#include "CaveExcavationWidget.h"

#include <ServiceRegistry.h>
#include <services/UiFrameService.h>

#include <QAbstractItemView>
#include <QColor>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "SolverUiLayoutHelper.h"
#include "ui_CaveExcavationWidget.h"

CaveExcavationWidget::CaveExcavationWidget(QWidget* parent)
    : BasePage("CaveExcavationAnalysis"), ui(new Ui::CaveExcavationWidget)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);

    connect(ui->geoStressButton, &QPushButton::clicked, this,
            &CaveExcavationWidget::openGeoStressRequested);
    connect(ui->caveSupportButton, &QPushButton::clicked, this,
            &CaveExcavationWidget::openCaveSupportRequested);
    connect(ui->openOverviewTabButton, &QPushButton::clicked, this,
            &CaveExcavationWidget::openOverviewTab);
}

CaveExcavationWidget::~CaveExcavationWidget()
{
    hideOverviewTab();
    emit clearStageHighlightRequested();
    if (m_overviewPanel)
    {
        QWidget* panel = m_overviewPanel.data();
        m_overviewPanel = nullptr;
        panel->deleteLater();
    }
    delete ui;
}

void CaveExcavationWidget::applyGeoStressStyle(QLabel* label, GeoStressState state) const
{
    if (!label)
        return;
    switch (state)
    {
    case GeoStressState::Ready:
        label->setStyleSheet(QStringLiteral("color: #1f7a3e;"));
        break;
    case GeoStressState::StaleMaterials:
        label->setStyleSheet(QStringLiteral("color: #c26400; font-weight: 600;"));
        break;
    case GeoStressState::Missing:
    default:
        label->setStyleSheet(QStringLiteral("color: #667085;"));
        break;
    }
}

void CaveExcavationWidget::ensureOverviewPanel()
{
    if (m_overviewPanel)
        return;

    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("caveStageOverviewPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    m_overviewPanel = panel;

    auto* rootLayout = new QVBoxLayout(panel);
    rootLayout->setContentsMargins(8, 6, 8, 6);
    rootLayout->setSpacing(6);

    auto* topBar = new QHBoxLayout;
    topBar->setContentsMargins(0, 0, 0, 0);
    topBar->setSpacing(10);

    auto* geoLabel = new QLabel(QStringLiteral("地应力：未计算"), panel);
    geoLabel->setObjectName(QStringLiteral("cavePanelGeoStressLabel"));
    geoLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    geoLabel->setMinimumWidth(0);
    m_panelGeoStressLabel = geoLabel;
    topBar->addWidget(geoLabel, 1);

    auto* legendLabel = new QLabel(
        QStringLiteral(
            "<span style='color:#d97706;'>■</span> 开挖体&nbsp;&nbsp;"
            "<span style='color:#2563eb;'>■</span> 锚杆&nbsp;&nbsp;"
            "<span style='color:#0d9488;'>■</span> 吊车梁"),
        panel);
    legendLabel->setTextFormat(Qt::RichText);
    legendLabel->setObjectName(QStringLiteral("cavePanelLegendLabel"));
    legendLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    legendLabel->setToolTip(QStringLiteral("单击行高亮三维模型，双击跳转编辑"));
    topBar->addWidget(legendLabel);

    auto* clearBtn = new QPushButton(QStringLiteral("清除高亮"), panel);
    clearBtn->setObjectName(QStringLiteral("btnClearCaveHighlight"));
    clearBtn->setEnabled(false);
    clearBtn->setMinimumHeight(24);
    m_btnClearHighlight = clearBtn;
    topBar->addWidget(clearBtn);

    auto* refreshBtn = new QPushButton(QStringLiteral("刷新"), panel);
    refreshBtn->setObjectName(QStringLiteral("btnRefreshCaveOverview"));
    refreshBtn->setMinimumHeight(24);
    m_btnRefreshOverview = refreshBtn;
    topBar->addWidget(refreshBtn);

    rootLayout->addLayout(topBar);

    auto* table = new QTableWidget(panel);
    table->setObjectName(QStringLiteral("caveStageOverviewTable"));
    table->setColumnCount(5);
    table->setHorizontalHeaderLabels(
        {QStringLiteral("施工级"), QStringLiteral("开挖区域"), QStringLiteral("激活锚杆"),
         QStringLiteral("吊车梁"), QStringLiteral("状态")});
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(26);
    table->setAlternatingRowColors(true);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setWordWrap(false);
    table->setToolTip(
        QStringLiteral("单击或上下键选择施工级可在三维视图中高亮对应开挖体、锚杆与吊车梁；双击跳转到对应编辑页。"));

    auto* header = table->horizontalHeader();
    header->setMinimumSectionSize(64);
    header->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(3, QHeaderView::Stretch);
    header->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    m_overviewTable = table;
    rootLayout->addWidget(table, 1);

    auto* footerLabel = new QLabel(panel);
    footerLabel->setObjectName(QStringLiteral("cavePanelFooterLabel"));
    footerLabel->setWordWrap(true);
    m_panelFooterLabel = footerLabel;
    rootLayout->addWidget(footerLabel);

    auto highlightRow = [this](int row)
    {
        if (m_updatingTable || !m_overviewTable
            || row < 0 || row >= m_overviewTable->rowCount())
            return;
        QTableWidgetItem* first = m_overviewTable->item(row, 0);
        const int stageIndex = first ? first->data(Qt::UserRole).toInt() : (row + 1);
        if (m_btnClearHighlight)
            m_btnClearHighlight->setEnabled(true);
        emit stageHighlightRequested(stageIndex);
    };

    connect(table, &QTableWidget::cellClicked, this,
            [highlightRow](int row, int) { highlightRow(row); });
    connect(table, &QTableWidget::currentCellChanged, this,
            [highlightRow](int currentRow, int, int previousRow, int)
            {
                if (currentRow != previousRow && currentRow >= 0)
                    highlightRow(currentRow);
            });
    connect(table, &QTableWidget::cellDoubleClicked, this,
            [this](int row, int col)
            {
                if (!m_overviewTable || row < 0 || row >= m_overviewTable->rowCount())
                    return;
                QTableWidgetItem* first = m_overviewTable->item(row, 0);
                const int stageIndex = first ? first->data(Qt::UserRole).toInt() : (row + 1);
                const bool hasCrane = first && first->data(Qt::UserRole + 1).toBool();
                emit stageNavigationRequested(stageIndex, col == 3 && hasCrane);
            });
    connect(clearBtn, &QPushButton::clicked, this,
            [this]()
            {
                clearStageSelection();
                emit clearStageHighlightRequested();
            });
    connect(refreshBtn, &QPushButton::clicked, this,
            [this]()
            {
                emit refreshRequested();
                if (m_overviewTable && m_overviewTable->currentRow() >= 0
                    && m_btnClearHighlight && m_btnClearHighlight->isEnabled())
                {
                    QTableWidgetItem* first =
                        m_overviewTable->item(m_overviewTable->currentRow(), 0);
                    const int stageIndex = first
                        ? first->data(Qt::UserRole).toInt()
                        : (m_overviewTable->currentRow() + 1);
                    emit stageHighlightRequested(stageIndex);
                }
            });
}

void CaveExcavationWidget::syncOverviewPanelFromData()
{
    if (!m_overviewPanel || !m_overviewTable)
        return;

    if (m_panelGeoStressLabel)
    {
        m_panelGeoStressLabel->setText(m_lastData.geoStressText);
        m_panelGeoStressLabel->setToolTip(m_lastData.geoStressTooltip);
        applyGeoStressStyle(m_panelGeoStressLabel, m_lastData.geoStressState);
    }

    const int previousRow = m_overviewTable->currentRow();
    const bool hadSelection = m_btnClearHighlight && m_btnClearHighlight->isEnabled();

    m_updatingTable = true;
    const QSignalBlocker blocker(m_overviewTable);
    m_overviewTable->setRowCount(m_lastData.stages.size());
    for (int row = 0; row < m_lastData.stages.size(); ++row)
    {
        const StageRow& s = m_lastData.stages.at(row);
        auto* stageItem = new QTableWidgetItem(QStringLiteral("第 %1 级").arg(s.stageIndex));
        stageItem->setData(Qt::UserRole, s.stageIndex);
        stageItem->setData(Qt::UserRole + 1, s.hasCraneBeam);
        stageItem->setTextAlignment(Qt::AlignCenter);

        auto* excaItem = new QTableWidgetItem(s.excavationText);
        excaItem->setToolTip(s.excavationTooltip.isEmpty() ? s.excavationText : s.excavationTooltip);

        auto* boltItem = new QTableWidgetItem(s.boltText);
        boltItem->setTextAlignment(Qt::AlignCenter);

        auto* craneItem = new QTableWidgetItem(s.craneBeamText);
        craneItem->setToolTip(s.craneBeamText);

        auto* statusItem = new QTableWidgetItem(s.statusText);
        statusItem->setTextAlignment(Qt::AlignCenter);
        statusItem->setToolTip(s.statusTooltip.isEmpty() ? s.statusText : s.statusTooltip);
        statusItem->setForeground(
            QColor(s.hasWarning ? QStringLiteral("#c26400") : QStringLiteral("#1f7a3e")));

        m_overviewTable->setItem(row, 0, stageItem);
        m_overviewTable->setItem(row, 1, excaItem);
        m_overviewTable->setItem(row, 2, boltItem);
        m_overviewTable->setItem(row, 3, craneItem);
        m_overviewTable->setItem(row, 4, statusItem);
    }
    if (hadSelection && previousRow >= 0 && previousRow < m_overviewTable->rowCount())
    {
        m_overviewTable->selectRow(previousRow);
    }
    else
    {
        m_overviewTable->clearSelection();
        m_overviewTable->setCurrentCell(-1, -1);
    }
    m_updatingTable = false;

    if (m_panelFooterLabel)
    {
        m_panelFooterLabel->setText(m_lastData.footerText);
        m_panelFooterLabel->setVisible(!m_lastData.footerText.trimmed().isEmpty());
        m_panelFooterLabel->setStyleSheet(
            m_lastData.footerWarning ? QStringLiteral("color: #c26400;")
                                     : QStringLiteral("color: #5c6672;"));
    }
}

void CaveExcavationWidget::setOverviewData(const OverviewData& data)
{
    m_lastData = data;

    ui->geoStressStatusLabel->setText(data.geoStressText);
    ui->geoStressStatusLabel->setToolTip(data.geoStressTooltip);
    applyGeoStressStyle(ui->geoStressStatusLabel, data.geoStressState);

    ui->stageSummaryLabel->setText(data.stageSummaryText);
    ui->stageSummaryLabel->setStyleSheet(
        data.stageSummaryWarning ? QStringLiteral("color: #c26400;") : QString());

    ui->caveOverviewFooterLabel->setText(data.footerText);
    ui->caveOverviewFooterLabel->setVisible(!data.footerText.trimmed().isEmpty());
    ui->caveOverviewFooterLabel->setStyleSheet(
        data.footerWarning ? QStringLiteral("color: #c26400;") : QStringLiteral("color: #5c6672;"));

    syncOverviewPanelFromData();
}

void CaveExcavationWidget::openOverviewTab()
{
    ensureOverviewPanel();
    emit refreshRequested();
    syncOverviewPanelFromData();
    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
    {
        uiFrame->showWidgetInLogArea(m_overviewPanel, QStringLiteral("施工阶段总览"));
    }
    emit overviewActivated();
}

void CaveExcavationWidget::hideOverviewTab()
{
    clearStageSelection();
    if (!isOverviewTabVisible())
        return;
    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
        uiFrame->setWidgetVisible(m_overviewPanel, false);
}

void CaveExcavationWidget::clearStageSelection()
{
    if (m_overviewTable)
    {
        m_updatingTable = true;
        const QSignalBlocker blocker(m_overviewTable);
        m_overviewTable->clearSelection();
        m_overviewTable->setCurrentCell(-1, -1);
        m_updatingTable = false;
    }
    if (m_btnClearHighlight)
        m_btnClearHighlight->setEnabled(false);
}

bool CaveExcavationWidget::isOverviewTabVisible() const
{
    if (!m_overviewPanel)
        return false;
    if (auto* stack = qobject_cast<QStackedWidget*>(m_overviewPanel->parentWidget()))
    {
        if (stack->currentWidget() != m_overviewPanel)
            return false;
    }
    if (auto* uiFrame = ServiceRegistry::instance().getService<UiFrameService>())
        return uiFrame->isWidgetVisible(m_overviewPanel);
    return m_overviewPanel->isVisible();
}

QTableWidget* CaveExcavationWidget::overviewTable() const
{
    return m_overviewTable;
}

void CaveExcavationWidget::beforeLoad()
{
    openOverviewTab();
}

void CaveExcavationWidget::beforeUnload()
{
    emit overviewDeactivated();
}

QJsonObject CaveExcavationWidget::saveJson()
{
    return {};
}

void CaveExcavationWidget::loadJson(const QJsonObject& obj)
{
    Q_UNUSED(obj);
}

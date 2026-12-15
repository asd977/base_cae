#include "CaveStageComparisonPage.h"
#include "PostVisualUtils.h"

#include <PickManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <services/VisualWidgetService.h>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextStream>
#include <QThread>
#include <QVBoxLayout>
#include <QtCharts/QChartView>
#include <QtCharts/QLegend>
#include <QtCharts/QLegendMarker>
#include <QtCharts/QLineSeries>
#include <QtCharts/QValueAxis>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

namespace
{
using namespace CaveStageComparison;
using Value = std::optional<double>;

struct Curve
{
    QString name;
    QColor color;
    QVector<Value> values;
};

QString display(Value value)
{
    return value ? QString::number(*value, 'g', 9) : QStringLiteral("—");
}

QString csvValue(Value value)
{
    return value ? QString::number(*value, 'g', 15) : QString();
}

QString csvText(QString text)
{
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}

Value component(const Stage& stage, int axis)
{
    if (!stage.displacement)
        return std::nullopt;
    const auto& d = *stage.displacement;
    return axis == 0 ? std::hypot(d[0], d[1], d[2]) : d[axis - 1];
}

QChart* stageChart(const QVector<Row>& rows, const QString& unit, const QVector<Curve>& curves)
{
    auto* chart = new QChart;
    auto* x = new QValueAxis(chart);
    auto* y = new QValueAxis(chart);
    x->setTitleText(QStringLiteral("开挖级次"));
    x->setLabelFormat(QStringLiteral("%d"));
    y->setTitleText(unit);
    y->setLabelFormat(QStringLiteral("%.5g"));
    chart->addAxis(x, Qt::AlignBottom);
    chart->addAxis(y, Qt::AlignLeft);

    const int first = rows.front().level;
    const int last = rows.back().level;
    x->setRange(first == last ? first - 0.5 : first, first == last ? last + 0.5 : last);
    x->setTickType(QValueAxis::TicksDynamic);
    x->setTickAnchor(first);
    x->setTickInterval(std::max(1, (last - first + 7) / 8));

    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    for (const Curve& curve : curves)
    {
        QLineSeries* segment = nullptr;
        bool firstSegment = true;
        for (int i = 0; i < rows.size(); ++i)
        {
            if (!curve.values[i])
            {
                segment = nullptr;
                continue;
            }
            if (!segment || (i > 0 && rows[i].level != rows[i - 1].level + 1))
            {
                segment = new QLineSeries;
                segment->setName(curve.name);
                segment->setPen(QPen(curve.color, 2.0));
                segment->setPointsVisible(true);
                chart->addSeries(segment);
                segment->attachAxis(x);
                segment->attachAxis(y);
                if (!firstSegment)
                {
                    for (auto* marker : chart->legend()->markers(segment))
                        marker->setVisible(false);
                }
                firstSegment = false;
            }
            const double value = *curve.values[i];
            segment->append(rows[i].level, value);
            low = std::min(low, value);
            high = std::max(high, value);
        }
    }
    if (std::isfinite(low))
    {
        const double padding = low == high ? std::max(0.001, std::abs(low) * 0.05)
                                          : (high - low) * 0.06;
        y->setRange(low - padding, high + padding);
    }
    else
        y->setRange(0.0, 1.0);
    chart->legend()->setAlignment(Qt::AlignBottom);
    return chart;
}

QTableWidget* stageTable(const QStringList& columns, QWidget* parent)
{
    auto* table = new QTableWidget(0, columns.size(), parent);
    table->setHorizontalHeaderLabels(columns);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    return table;
}

void setValues(QTableWidget* table, int row, const QStringList& values)
{
    for (int col = 0; col < values.size(); ++col)
    {
        auto* item = new QTableWidgetItem(values[col]);
        item->setTextAlignment(Qt::AlignCenter);
        table->setItem(row, col, item);
    }
}

QString boltStatus(const Stage& stage, const Bolt& bolt)
{
    if (!stage.available)
        return QStringLiteral("缺少阶段结果");
    if (!bolt.active)
        return QStringLiteral("未启用");
    return bolt.force ? QStringLiteral("已启用") : QStringLiteral("缺少轴力数据");
}

void openResult(QWidget* parent, const Case& baseline, const Case& comparison,
                std::shared_ptr<const Result> result, int axis, const QString& componentName)
{
    if (result->rows.isEmpty())
        return;
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("洞室工况对比"));
    dialog->resize(900, 660);
    auto* main = new QVBoxLayout(dialog);
    auto* location = new QLabel(QStringLiteral("监测点 (%1, %2, %3) m")
        .arg(result->position[0], 0, 'g', 12).arg(result->position[1], 0, 'g', 12)
        .arg(result->position[2], 0, 'g', 12), dialog);
    main->addWidget(location);

    auto* tabs = new QTabWidget(dialog);
    main->addWidget(tabs, 1);
    auto* displacementPage = new QWidget(tabs);
    tabs->addTab(displacementPage, QStringLiteral("位移对比"));
    auto* displacementLayout = new QVBoxLayout(displacementPage);
    auto* valuesTable = stageTable({QStringLiteral("级次"), QStringLiteral("基准 (mm)"),
        QStringLiteral("对比 (mm)"), QStringLiteral("对比 − 基准 (mm)")}, displacementPage);
    valuesTable->setObjectName(QStringLiteral("caveComparisonDisplacements"));
    valuesTable->setRowCount(result->rows.size());
    valuesTable->setMaximumHeight(175);
    QVector<Curve> curves{{baseline.label, QColor(32, 98, 166), {}},
                          {comparison.label, QColor(190, 91, 28), {}}};
    bool missingDisplacement = false;
    for (int i = 0; i < result->rows.size(); ++i)
    {
        const Row& row = result->rows[i];
        const Value ref = component(row.baseline, axis);
        const Value alt = component(row.comparison, axis);
        const Value delta = ref && alt ? Value(*alt - *ref) : std::nullopt;
        curves[0].values.push_back(ref);
        curves[1].values.push_back(alt);
        missingDisplacement |= !delta;
        setValues(valuesTable, i, {QString::number(row.level), display(ref), display(alt), display(delta)});
    }
    auto* displacementChart = new QChartView(stageChart(result->rows, componentName + QStringLiteral(" (mm)"), curves), displacementPage);
    displacementChart->setRenderHint(QPainter::Antialiasing);
    displacementLayout->addWidget(displacementChart, 1);
    displacementLayout->addWidget(valuesTable);
    if (missingDisplacement)
    {
        auto* note = new QLabel(QStringLiteral("空值表示该级缺少结果，或监测点没有可唯一对应的有效围岩节点。"), displacementPage);
        note->setWordWrap(true);
        displacementLayout->addWidget(note);
    }

    auto* forcePage = new QWidget(tabs);
    tabs->addTab(forcePage, QStringLiteral("锚杆轴力"));
    auto* forceLayout = new QVBoxLayout(forcePage);
    auto* forceForm = new QFormLayout;
    auto* forceCase = new QComboBox(forcePage);
    forceCase->addItems({baseline.label, comparison.label});
    forceCase->setCurrentIndex(comparison.supported ? 1 : 0);
    auto* boltId = new QComboBox(forcePage);
    boltId->setObjectName(QStringLiteral("caveComparisonBolt"));
    forceForm->addRow(QStringLiteral("工况"), forceCase);
    forceForm->addRow(QStringLiteral("锚杆单元"), boltId);
    forceLayout->addLayout(forceForm);
    auto* forceChart = new QChartView(forcePage);
    forceChart->setRenderHint(QPainter::Antialiasing);
    forceLayout->addWidget(forceChart, 1);
    auto* forceTable = stageTable({QStringLiteral("级次"), QStringLiteral("轴力 (kN)"),
                                   QStringLiteral("状态")}, forcePage);
    forceTable->setObjectName(QStringLiteral("caveComparisonForces"));
    forceTable->setRowCount(result->rows.size());
    forceTable->setMaximumHeight(175);
    forceLayout->addWidget(forceTable);
    auto* forceHelp = new QLabel(QStringLiteral("取两高斯点中绝对值较大的轴力，拉力为正，压力为负。"), forcePage);
    forceHelp->setWordWrap(true);
    forceLayout->addWidget(forceHelp);

    const auto refreshForce = [result, forceCase, boltId, forceChart, forceTable, forceHelp]()
    {
        const int id = boltId->currentData().toInt();
        Curve axial{QStringLiteral("轴力"), QColor(32, 98, 166), {}};
        for (int i = 0; i < result->rows.size(); ++i)
        {
            const Row& row = result->rows[i];
            const Stage& stage = forceCase->currentIndex() == 0 ? row.baseline : row.comparison;
            const Bolt bolt = stage.bolts.value(id);
            axial.values.push_back(bolt.force);
            setValues(forceTable, i, {QString::number(row.level), display(bolt.force),
                id > 0 ? boltStatus(stage, bolt) : QStringLiteral("—")});
        }
        auto* old = forceChart->chart();
        forceChart->setChart(stageChart(result->rows, QStringLiteral("轴力 (kN)"), {axial}));
        delete old;
        forceHelp->setText(id > 0 ? QStringLiteral("取两高斯点中绝对值较大的轴力，拉力为正，压力为负。")
                                  : QStringLiteral("所选工况没有锚杆结果。"));
    };
    const auto refreshBolts = [result, forceCase, boltId, refreshForce]()
    {
        const QSignalBlocker blocker(boltId);
        boltId->clear();
        QSet<int> ids;
        for (const Row& row : result->rows)
        {
            const Stage& stage = forceCase->currentIndex() == 0 ? row.baseline : row.comparison;
            for (int id : stage.bolts.keys())
                ids.insert(id);
        }
        auto sorted = ids.values();
        std::sort(sorted.begin(), sorted.end());
        for (int id : sorted)
            boltId->addItem(QString::number(id), id);
        refreshForce();
    };
    QObject::connect(forceCase, &QComboBox::currentIndexChanged, dialog, refreshBolts);
    QObject::connect(boltId, &QComboBox::currentIndexChanged, dialog, refreshForce);
    refreshBolts();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto* exportButton = buttons->addButton(QStringLiteral("导出 CSV"), QDialogButtonBox::ActionRole);
    exportButton->setObjectName(QStringLiteral("caveComparisonExport"));
    main->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    QObject::connect(exportButton, &QPushButton::clicked, dialog,
        [dialog, tabs, result, axis, componentName, baseline, comparison]()
        {
            const bool exportForces = tabs->currentIndex() == 1;
            const QString path = QFileDialog::getSaveFileName(dialog, QStringLiteral("导出工况对比"),
                exportForces ? QStringLiteral("洞室锚杆轴力.csv") : QStringLiteral("洞室位移对比.csv"),
                QStringLiteral("CSV 文件 (*.csv)"));
            if (path.isEmpty())
                return;
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
            {
                QMessageBox::warning(dialog, QStringLiteral("导出失败"), file.errorString());
                return;
            }
            QTextStream out(&file);
            out.setGenerateByteOrderMark(true);
            if (exportForces)
            {
                out << QStringLiteral("工况,级次,锚杆单元,轴力 (kN),状态\n");
                for (const Row& row : result->rows)
                {
                    for (const auto& source : {std::pair{&baseline, &row.baseline},
                                               std::pair{&comparison, &row.comparison}})
                    {
                        for (auto it = source.second->bolts.cbegin(); it != source.second->bolts.cend(); ++it)
                            out << csvText(source.first->label) << ',' << row.level << ',' << it.key()
                                << ',' << csvValue(it->force) << ',' << boltStatus(*source.second, *it) << '\n';
                    }
                }
            }
            else
            {
                out << QStringLiteral("级次,监测点 X(m),监测点 Y(m),监测点 Z(m),位移分量,")
                    << csvText(baseline.label + QStringLiteral(" (mm)")) << ','
                    << csvText(comparison.label + QStringLiteral(" (mm)")) << ','
                    << QStringLiteral("对比减基准 (mm)\n");
                for (const Row& row : result->rows)
                {
                    const auto ref = component(row.baseline, axis);
                    const auto alt = component(row.comparison, axis);
                    out << row.level << ',' << csvValue(result->position[0]) << ','
                        << csvValue(result->position[1]) << ',' << csvValue(result->position[2]) << ','
                        << csvText(componentName) << ',' << csvValue(ref) << ',' << csvValue(alt) << ','
                        << csvValue(ref && alt ? Value(*alt - *ref) : std::nullopt) << '\n';
                }
            }
            out.flush();
            if (out.status() != QTextStream::Ok || !file.commit())
                QMessageBox::warning(dialog, QStringLiteral("导出失败"), file.errorString());
        });
    dialog->open();
}
}

CaveStageComparisonPage::CaveStageComparisonPage(VisualWidgetService* visual)
    : BasePage(PublicConstants::kPagePostProcessComparison), m_visual(visual)
{
    auto* main = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    m_baseline = new QComboBox(this);
    m_comparison = new QComboBox(this);
    for (auto* box : {m_baseline, m_comparison})
    {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(15);
    }
    m_baseline->setObjectName(QStringLiteral("caveComparisonBaseline"));
    m_comparison->setObjectName(QStringLiteral("caveComparisonVariant"));
    form->addRow(QStringLiteral("基准工况"), m_baseline);
    form->addRow(QStringLiteral("对比工况"), m_comparison);
    m_node = new QSpinBox(this);
    m_node->setObjectName(QStringLiteral("caveComparisonNode"));
    m_node->setRange(0, std::numeric_limits<int>::max());
    m_node->setSpecialValueText(QStringLiteral("请选择"));
    m_pick = new QPushButton(QStringLiteral("从模型选点"), this);
    m_pick->setObjectName(QStringLiteral("caveComparisonPick"));
    auto* point = new QHBoxLayout;
    point->addWidget(m_node, 1);
    point->addWidget(m_pick);
    form->addRow(QStringLiteral("监测节点"), point);
    m_component = new QComboBox(this);
    m_component->addItems({QStringLiteral("总位移"), QStringLiteral("X 位移"),
                          QStringLiteral("Y 位移"), QStringLiteral("Z 位移")});
    form->addRow(QStringLiteral("位移分量"), m_component);
    main->addLayout(form);

    auto* actions = new QHBoxLayout;
    m_show = new QPushButton(QStringLiteral("查看对比"), this);
    m_show->setObjectName(QStringLiteral("caveComparisonShow"));
    auto* refresh = new QPushButton(QStringLiteral("刷新工况"), this);
    actions->addWidget(m_show, 1);
    actions->addWidget(refresh);
    main->addLayout(actions);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    main->addWidget(m_status);
    main->addStretch();

    connect(m_baseline, &QComboBox::currentIndexChanged, this, [this]()
    {
        m_baselineKey = m_baseline->currentData().toString();
        updateControls();
    });
    connect(m_comparison, &QComboBox::currentIndexChanged, this, [this]()
    {
        m_comparisonKey = m_comparison->currentData().toString();
        updateControls();
    });
    connect(m_node, &QSpinBox::valueChanged, this, [this](int node)
    {
        m_monitor = {node, std::nullopt};
        updateControls();
    });
    connect(refresh, &QPushButton::clicked, this, &CaveStageComparisonPage::refreshCases);
    connect(m_show, &QPushButton::clicked, this, &CaveStageComparisonPage::showComparison);
    connect(m_pick, &QPushButton::clicked, this, [this]() { setPicking(!m_picking); });
    connect(&PickManager::instance(), &PickManager::nodePicked, this,
        [this](const QString& domain, const QString& uuid, GridKind kind, vtkIdType, int node,
               double x, double y, double z, const QString&)
        {
            if (!m_picking || domain != getPageType() || uuid != m_uuid ||
                kind != GridKind::Solid || node <= 0)
                return;
            const QSignalBlocker blocker(m_node);
            m_node->setValue(node);
            m_monitor = {node, Position{x, y, z}};
            setPicking(false);
        });
    updateControls();
}

void CaveStageComparisonPage::beforeLoad()
{
    m_active = true;
    clearPostDisplayContext();
    setPostViewActive(false);
    if (m_visual)
        m_visual->showVisualizationView();
    refreshCases();
}

void CaveStageComparisonPage::beforeUnload()
{
    m_active = false;
    if (m_picking)
        setPicking(false);
}

QJsonObject CaveStageComparisonPage::saveJson()
{
    QJsonObject state{{QStringLiteral("baseline"), m_baselineKey},
                      {QStringLiteral("comparison"), m_comparisonKey},
                      {QStringLiteral("node"), m_monitor.node},
                      {QStringLiteral("component"), m_component->currentIndex()}};
    if (m_monitor.position)
    {
        const auto& p = *m_monitor.position;
        state.insert(QStringLiteral("position"), QJsonArray{p[0], p[1], p[2]});
    }
    return state;
}

void CaveStageComparisonPage::loadJson(const QJsonObject& state)
{
    const QSignalBlocker blocker(m_node);
    m_baselineKey = state.value(QStringLiteral("baseline")).toString();
    m_comparisonKey = state.value(QStringLiteral("comparison")).toString();
    m_node->setValue(state.value(QStringLiteral("node")).toInt());
    m_monitor = {m_node->value(), std::nullopt};
    const auto coordinates = state.value(QStringLiteral("position")).toArray();
    if (coordinates.size() == 3 && coordinates[0].isDouble() && coordinates[1].isDouble() &&
        coordinates[2].isDouble())
        m_monitor.position = Position{coordinates[0].toDouble(), coordinates[1].toDouble(),
                                      coordinates[2].toDouble()};
    m_component->setCurrentIndex(qBound(0, state.value(QStringLiteral("component")).toInt(), 3));
}

void CaveStageComparisonPage::refreshCases()
{
    if (m_loading)
        return;
    const QString project = PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    m_cases = CaveStageComparison::cases(project);
    const QSignalBlocker baseBlock(m_baseline);
    const QSignalBlocker compareBlock(m_comparison);
    m_baseline->clear();
    m_comparison->clear();
    for (const Case& item : std::as_const(m_cases))
    {
        m_baseline->addItem(item.label, item.key);
        m_comparison->addItem(item.label, item.key);
    }
    int reference = m_baseline->findData(m_baselineKey);
    if (reference < 0 && !m_cases.isEmpty())
    {
        const auto it = std::find_if(m_cases.cbegin(), m_cases.cend(),
                                     [](const Case& c) { return !c.supported; });
        reference = it == m_cases.cend() ? 0 : int(it - m_cases.cbegin());
    }
    int alternative = m_comparison->findData(m_comparisonKey);
    if (alternative < 0 && reference >= 0)
    {
        const QString branch = m_cases[reference].key;
        const QString paired = branch.chopped(4) + (m_cases[reference].supported ? QStringLiteral("EXCA") : QStringLiteral("JACA"));
        alternative = m_comparison->findData(paired);
        if (alternative < 0 && m_cases.size() > 1)
            alternative = reference == 0 ? 1 : 0;
    }
    m_baseline->setCurrentIndex(reference);
    m_comparison->setCurrentIndex(alternative);
    if (reference >= 0)
        m_baselineKey = m_baseline->currentData().toString();
    if (alternative >= 0)
        m_comparisonKey = m_comparison->currentData().toString();
    updateControls();
}

void CaveStageComparisonPage::setPicking(bool enabled)
{
    if (m_picking == enabled)
        return;
    auto& picker = PickManager::instance();
    m_picking = enabled;
    if (enabled)
    {
        if (m_visual)
            m_visual->showVisualizationView();
        picker.activate(getPageType(), m_uuid, PickMode::Node);
        picker.setBoxSelectEnabled(getPageType(), m_uuid, false);
        picker.setClickPickEnabled(getPageType(), m_uuid, true);
    }
    else
    {
        picker.clearSelection(getPageType(), m_uuid, PickMode::Node);
        picker.deactivate(getPageType(), m_uuid, PickMode::Node);
    }
    m_pick->setText(enabled ? QStringLiteral("取消选点") : QStringLiteral("从模型选点"));
    updateControls();
}

void CaveStageComparisonPage::updateControls()
{
    const bool comparable = m_baseline->currentIndex() >= 0 && m_comparison->currentIndex() >= 0 &&
                            m_baseline->currentIndex() != m_comparison->currentIndex();
    for (QWidget* field : std::array<QWidget*, 4>{m_baseline, m_comparison, m_node, m_component})
        field->setEnabled(!m_loading);
    m_pick->setEnabled(!m_loading && m_visual);
    m_show->setEnabled(comparable && m_monitor.node > 0 && !m_picking && !m_loading);
    if (m_loading)
        m_status->setText(QStringLiteral("正在读取分级结果…"));
    else if (m_picking)
        m_status->setText(QStringLiteral("请在模型中点击监测节点。"));
    else if (m_cases.size() < 2)
        m_status->setText(QStringLiteral("至少需要两套逐级洞室结果。可在同一分析中同时启用无支护和有支护的逐级开挖。"));
    else if (comparable && m_monitor.node == 0)
        m_status->setText(QStringLiteral("请选择或输入一个监测节点。"));
    else
        m_status->clear();
}

void CaveStageComparisonPage::showComparison()
{
    if (!m_show->isEnabled())
        return;
    const Case baseline = m_cases[m_baseline->currentIndex()];
    const Case comparison = m_cases[m_comparison->currentIndex()];
    const Monitor monitor = m_monitor;
    const int axis = m_component->currentIndex();
    const QString componentName = m_component->currentText();
    auto result = std::make_shared<Result>();
    m_loading = true;
    updateControls();
    auto* worker = QThread::create([baseline, comparison, monitor, result]()
    {
        *result = CaveStageComparison::compare(baseline, comparison, monitor);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this,
        [this, baseline, comparison, result, axis, componentName]()
        {
            m_loading = false;
            updateControls();
            if (!m_active)
                return;
            if (!result->error.isEmpty())
                m_status->setText(result->error);
            else
            {
                m_monitor.position = result->position;
                openResult(this, baseline, comparison, result, axis, componentName);
            }
        });
    worker->start();
}

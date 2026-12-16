#include "CurveSettingsWidget.h"

#include <PublicConstants.h>
#include <PublicVariables.h>

#include <services/VisualWidgetService.h>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSize>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

#include "PostResultAutoPrepare.h"
#include "PostVisualUtils.h"
#include "ui_CurveSettingsWidget.h"

namespace
{
QIcon curveLegendIcon(const QColor& color)
{
    QPixmap pixmap(24, 12);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 3.0, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(pen);
    painter.drawLine(QPointF(2.0, 6.0), QPointF(22.0, 6.0));
    return QIcon(pixmap);
}

void applyCurveLegend(QCheckBox* checkBox, const QColor& color)
{
    if (!checkBox)
        return;
    checkBox->setIcon(curveLegendIcon(color));
    checkBox->setIconSize(QSize(24, 12));
}

struct TrialRow
{
    double istep = 0.0;
    double fos = 0.0;
    double ptot = 0.0;
    double maxUr = 0.0;
    double loop = 0.0;
    bool hasIstep = false;
    bool hasFos = false;
    bool hasPtot = false;
    bool hasMaxUr = false;
    bool hasLoop = false;
};

QString canonicalTraceField(QString field)
{
    field = field.trimmed().toUpper();
    field.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    if (field == QStringLiteral("SRF"))
        return QStringLiteral("FOS");
    if (field == QStringLiteral("MAXUR") || field == QStringLiteral("MAX_UR") ||
        field == QStringLiteral("MAXVAL_UR"))
        return QStringLiteral("MAX UR");
    return field;
}

QVector<TrialRow> parseTraceRowsForTable(const QString& filePath)
{
    QVector<TrialRow> rows;
    QFile file(filePath);
    if (filePath.isEmpty() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return rows;

    static const QRegularExpression pairPattern(
        QStringLiteral("(ISTEP|FOS|SRF|PTOT|MAX\\s*UR|MAX_UR|MAXVAL_UR|LOOP)\\s*=\\s*"
                       "([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+)(?:[Ee][+-]?\\d+)?)"),
        QRegularExpression::CaseInsensitiveOption);

    QHash<QString, int> cols;
    int headerTokenCount = 0;

    auto assignField = [](TrialRow& r, const QString& key, double value)
    {
        if (key == QStringLiteral("ISTEP"))
        {
            r.istep = value;
            r.hasIstep = true;
        }
        else if (key == QStringLiteral("FOS"))
        {
            r.fos = value;
            r.hasFos = true;
        }
        else if (key == QStringLiteral("PTOT"))
        {
            r.ptot = value;
            r.hasPtot = true;
        }
        else if (key == QStringLiteral("MAX UR"))
        {
            r.maxUr = value;
            r.hasMaxUr = true;
        }
        else if (key == QStringLiteral("LOOP"))
        {
            r.loop = value;
            r.hasLoop = true;
        }
    };

    while (!file.atEnd())
    {
        const QString line = QString::fromLocal8Bit(file.readLine()).trimmed();
        if (line.isEmpty())
            continue;

        if (!line.contains(QLatin1Char('=')))
        {
            const QStringList tokens =
                line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            if (tokens.size() >= 2)
            {
                QHash<QString, int> detected;
                for (int i = 0; i < tokens.size(); ++i)
                {
                    const QString k = canonicalTraceField(tokens.at(i));
                    if (k == QStringLiteral("ISTEP") || k == QStringLiteral("FOS") ||
                        k == QStringLiteral("PTOT") || k == QStringLiteral("MAX UR") ||
                        k == QStringLiteral("LOOP"))
                    {
                        detected.insert(k, i);
                    }
                }
                if (detected.size() >= 2)
                {
                    cols = detected;
                    headerTokenCount = tokens.size();
                    continue;
                }
            }
        }

        TrialRow row;
        bool matchedPair = false;
        auto it = pairPattern.globalMatch(line);
        while (it.hasNext())
        {
            const auto m = it.next();
            bool ok = false;
            const double val = m.captured(2).toDouble(&ok);
            if (!ok)
                continue;
            matchedPair = true;
            assignField(row, canonicalTraceField(m.captured(1)), val);
        }
        if (matchedPair)
        {
            rows.push_back(row);
            continue;
        }

        if (!cols.isEmpty() && !line.contains(QLatin1Char('=')))
        {
            const QStringList tokens =
                line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            bool validRow = true;
            for (auto cIt = cols.constBegin(); cIt != cols.constEnd(); ++cIt)
            {
                int idx = cIt.value();
                if (cIt.key() == QStringLiteral("MAX UR") && headerTokenCount > 0 &&
                    tokens.size() > headerTokenCount)
                    idx = tokens.size() - 1;
                if (idx < 0 || idx >= tokens.size())
                {
                    validRow = false;
                    break;
                }
                bool ok = false;
                const double val = tokens.at(idx).toDouble(&ok);
                if (!ok)
                {
                    validRow = false;
                    break;
                }
                assignField(row, cIt.key(), val);
            }
            if (validRow)
                rows.push_back(row);
        }
    }

    return rows;
}

QString formatTrialNumber(double v, int fixedDecimals = -1)
{
    if (!std::isfinite(v))
        return QStringLiteral("—");
    if (fixedDecimals >= 0)
        return QString::number(v, 'f', fixedDecimals);
    const double absV = std::abs(v);
    if (absV > 0.0 && (absV < 1.0e-3 || absV >= 1.0e5))
        return QString::number(v, 'e', 3);
    return QString::number(v, 'g', 6);
}
} // namespace

CurveSettingsWidget::CurveSettingsWidget(VisualWidgetService* visualService, QWidget* parent)
    : BasePage(PublicConstants::kPagePostProcessCurve), ui(new Ui::CurveSettingsWidget),
      m_visualService(visualService)
{
    ui->setupUi(this);
    if (parent)
        setParent(parent);

    ui->xFieldComboBox->addItem(QStringLiteral("计算步"), QStringLiteral("ISTEP"));
    ui->xFieldComboBox->addItem(QStringLiteral("迭代次数"), QStringLiteral("LOOP"));
    ui->xFieldComboBox->addItem(QStringLiteral("折减系数"), QStringLiteral("FOS"));

    // 强度折减计算默认查看 FOS-LOOP 收敛趋势。
    const int defaultXIndex = ui->xFieldComboBox->findData(QStringLiteral("FOS"));
    if (defaultXIndex >= 0)
        ui->xFieldComboBox->setCurrentIndex(defaultXIndex);
    ui->fosCheckBox->setChecked(false);
    ui->ptotCheckBox->setChecked(false);
    ui->maxUrCheckBox->setChecked(false);
    ui->loopCheckBox->setChecked(true);

    // 图例开关统一放到图表工具栏，左侧设置框不再与纵轴指标混排（保留隐藏控件用于工程状态兼容）。
    ui->showLegendCheckBox->setVisible(false);

    applyCurveLegend(ui->fosCheckBox, QColor(31, 119, 180));
    applyCurveLegend(ui->ptotCheckBox, QColor(217, 119, 6));
    applyCurveLegend(ui->maxUrCheckBox, QColor(22, 163, 74));
    applyCurveLegend(ui->loopCheckBox, QColor(204, 51, 51));

    // 在设置区下方增加试算数据表，点击行可在曲线上高亮定位对应试算点。
    m_tableGroup = new QGroupBox(QStringLiteral("试算数据"), this);
    auto* tableLayout = new QVBoxLayout(m_tableGroup);
    tableLayout->setContentsMargins(8, 8, 8, 8);
    tableLayout->setSpacing(4);

    m_trialTable = new QTableWidget(m_tableGroup);
    m_trialTable->setObjectName(QStringLiteral("curveTrialTable"));
    m_trialTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_trialTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_trialTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_trialTable->setAlternatingRowColors(true);
    m_trialTable->verticalHeader()->setVisible(false);
    m_trialTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_trialTable->setMinimumHeight(180);
    m_trialTable->setToolTip(QStringLiteral("点击任意一行可在右侧曲线中定位对应试算点"));
    tableLayout->addWidget(m_trialTable);

    // 替换底部空白 spacer，让数据表自然利用剩余高度
    if (ui->verticalSpacer)
        ui->contentLayout->removeItem(ui->verticalSpacer);
    ui->contentLayout->addWidget(m_tableGroup, 1);

    connect(m_trialTable, &QTableWidget::currentCellChanged, this,
            [this](int currentRow, int, int, int)
            {
                if (m_visualService)
                    m_visualService->setCurveHighlightRow(currentRow);
            });

    auto markAxesCustomized = [this]()
    {
        if (!m_loadingState)
            m_userCustomizedAxes = true;
    };

    connect(ui->resultDirComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &CurveSettingsWidget::onResultDirChanged);
    connect(ui->fileComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &CurveSettingsWidget::reloadAndShowCurve);
    connect(ui->xFieldComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, markAxesCustomized]
            {
                markAxesCustomized();
                updateLoopAvailability();
                reloadAndShowCurve();
            });
    connect(ui->fosCheckBox, &QCheckBox::toggled, this,
            [this, markAxesCustomized]()
            {
                markAxesCustomized();
                reloadAndShowCurve();
            });
    connect(ui->ptotCheckBox, &QCheckBox::toggled, this,
            [this, markAxesCustomized]()
            {
                markAxesCustomized();
                reloadAndShowCurve();
            });
    connect(ui->maxUrCheckBox, &QCheckBox::toggled, this,
            [this, markAxesCustomized]()
            {
                markAxesCustomized();
                reloadAndShowCurve();
            });
    connect(ui->loopCheckBox, &QCheckBox::toggled, this,
            [this, markAxesCustomized]()
            {
                markAxesCustomized();
                reloadAndShowCurve();
            });
    connect(ui->showLegendCheckBox, &QCheckBox::toggled, this,
            &CurveSettingsWidget::reloadAndShowCurve);

    updateLoopAvailability();
    setStatus(QStringLiteral("选择结果阶段后自动显示曲线。"));
}

CurveSettingsWidget::~CurveSettingsWidget()
{
    delete ui;
}

void CurveSettingsWidget::beforeLoad()
{
    setProperty("postDisplayActive", true);
    clearPostDisplayContext();
    setPostViewActive(false);

    if (!m_visualService)
        return;

    m_visualService->setViewToolbarVisible(false);

    initResultDirectoryOptions();
    m_initialized = true;

    reloadAndShowCurve();
}

void CurveSettingsWidget::beforeUnload()
{
    setProperty("postDisplayActive", false);
    if (!m_visualService)
        return;

    m_visualService->setCurveHighlightRow(-1);
    m_visualService->showVisualizationView();
    m_visualService->setViewToolbarVisible(true);
}

QJsonObject CurveSettingsWidget::saveJson()
{
    QJsonObject obj;
    obj["resultDir"] = ui->resultDirComboBox->currentData().toString();
    obj["fileName"] = ui->fileComboBox->currentData().toString();
    obj["xField"] = ui->xFieldComboBox->currentData().toString();
    obj["showFos"] = ui->fosCheckBox->isChecked();
    obj["showPtot"] = ui->ptotCheckBox->isChecked();
    obj["showMaxUr"] = ui->maxUrCheckBox->isChecked();
    obj["showLoop"] = ui->loopCheckBox->isChecked();
    obj["showLegend"] = ui->showLegendCheckBox->isChecked();
    return obj;
}

void CurveSettingsWidget::loadJson(const QJsonObject& obj)
{
    QScopedValueRollback<bool> loadingGuard(m_loadingState, true);

    if (!m_initialized)
    {
        initResultDirectoryOptions();
        m_initialized = true;
    }

    const QString resultDir = obj.value("resultDir").toString();
    const QString fileName = obj.value("fileName").toString();
    const QString xField = obj.value("xField").toString("FOS");

    if (!resultDir.isEmpty())
    {
        int idx = ui->resultDirComboBox->findData(resultDir);
        if (idx < 0)
            idx = ui->resultDirComboBox->findText(resultDir);
        if (idx >= 0)
            ui->resultDirComboBox->setCurrentIndex(idx);
    }

    refreshFilesForCurrentDir();

    if (!fileName.isEmpty())
    {
        int fileIdx = ui->fileComboBox->findData(fileName);
        if (fileIdx < 0)
            fileIdx = ui->fileComboBox->findText(fileName);
        if (fileIdx >= 0)
            ui->fileComboBox->setCurrentIndex(fileIdx);
    }

    int xIdx = ui->xFieldComboBox->findData(xField);
    if (xIdx < 0)
        xIdx = ui->xFieldComboBox->findText(xField);
    if (xIdx >= 0)
        ui->xFieldComboBox->setCurrentIndex(xIdx);

    ui->fosCheckBox->setChecked(obj.value("showFos").toBool(false));
    ui->ptotCheckBox->setChecked(obj.value("showPtot").toBool(false));
    ui->maxUrCheckBox->setChecked(obj.value("showMaxUr").toBool(false));
    ui->loopCheckBox->setChecked(obj.value("showLoop").toBool(true));
    ui->showLegendCheckBox->setChecked(obj.value("showLegend").toBool(false));
    m_userCustomizedAxes = obj.contains(QStringLiteral("xField"));
    m_lastAutoAxisTraceFile.clear();
    updateLoopAvailability();
}

bool CurveSettingsWidget::exportCurveCsv(QWidget* parent) const
{
    return m_visualService && m_visualService->exportCurrentCurveCsv(parent);
}

void CurveSettingsWidget::reloadAndShowCurve()
{
    if (m_loadingState)
        return;

    const QString traceFile = selectedTraceFilePath();
    applyDefaultAxesForTrace(traceFile);
    populateTrialTable(traceFile);

    if (traceFile.isEmpty())
    {
        if (m_visualService)
            m_visualService->showCurveFromTraceFile(QString(), QStringLiteral("ISTEP"), {}, nullptr);
        setStatus(QStringLiteral("当前结果阶段没有可用的计算曲线数据。"), true);
        return;
    }

    if (!m_visualService)
    {
        setStatus(QStringLiteral("结果视图暂不可用，请重新打开结果页面。"), true);
        return;
    }

    const QString xField = ui->xFieldComboBox->currentData().toString().isEmpty()
                               ? QStringLiteral("ISTEP")
                               : ui->xFieldComboBox->currentData().toString();
    const QStringList yFields = selectedYFields();
    const bool hasCurveField = std::any_of(yFields.cbegin(), yFields.cend(), [](const QString& field)
    {
        return field != QStringLiteral("__SHOW_LEGEND__") &&
               field != QStringLiteral("__HIDE_LEGEND__");
    });
    if (!hasCurveField)
    {
        setStatus(QStringLiteral("至少选择一条纵轴曲线。"), true);
        return;
    }

    QString curveErr;
    if (!m_visualService->showCurveFromTraceFile(traceFile, xField, yFields, &curveErr))
    {
        setStatus(curveErr.isEmpty() ? QStringLiteral("曲线显示失败。") : curveErr, true);
        return;
    }

    setStatus(QString());
}

void CurveSettingsWidget::onResultDirChanged()
{
    refreshFilesForCurrentDir();
    reloadAndShowCurve();
}

void CurveSettingsWidget::initResultDirectoryOptions()
{
    const QString previousPath = ui->resultDirComboBox->currentData().toString();
    ui->resultDirComboBox->blockSignals(true);
    ui->resultDirComboBox->clear();

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    const QDir root(projectDir.isEmpty() ? QDir::currentPath() : projectDir);
    const QVector<PostResultAutoPrepare::ResultGroup> groups =
        PostResultAutoPrepare::resultGroups(root.absolutePath());
    for (const PostResultAutoPrepare::ResultGroup& group : groups)
    {
        QFileInfo trace(QDir(group.sourcePath).filePath(QStringLiteral("TRACE.TXT")));
        if (!trace.exists())
            trace = QFileInfo(QDir(group.sourcePath).filePath(QStringLiteral("trace.txt")));
        if (!trace.exists() || !trace.isFile() || trace.size() == 0)
            continue;
        ui->resultDirComboBox->addItem(group.displayName, group.sourcePath);
        ui->resultDirComboBox->setItemData(ui->resultDirComboBox->count() - 1,
                                           QStringLiteral("求解过程记录"), Qt::ToolTipRole);
    }

    if (ui->resultDirComboBox->count() == 0)
    {
        QFileInfo trace(root.filePath(QStringLiteral("TRACE.TXT")));
        if (!trace.exists())
            trace = QFileInfo(root.filePath(QStringLiteral("trace.txt")));
        if (trace.exists() && trace.isFile() && trace.size() > 0)
            ui->resultDirComboBox->addItem(QStringLiteral("计算过程结果"), root.absolutePath());
    }

    int index = previousPath.isEmpty() ? -1 : ui->resultDirComboBox->findData(previousPath);
    if (index < 0 && ui->resultDirComboBox->count() > 0)
        index = 0;
    ui->resultDirComboBox->setCurrentIndex(index);
    ui->resultDirComboBox->blockSignals(false);
    refreshFilesForCurrentDir();
}

void CurveSettingsWidget::refreshFilesForCurrentDir()
{
    ui->fileComboBox->blockSignals(true);
    ui->fileComboBox->clear();

    const QString dirPath = selectedResultDirectoryPath();
    QFileInfo trace(QDir(dirPath).filePath(QStringLiteral("TRACE.TXT")));
    if (!trace.exists())
        trace = QFileInfo(QDir(dirPath).filePath(QStringLiteral("trace.txt")));
    if (trace.exists() && trace.isFile() && trace.size() > 0)
        ui->fileComboBox->addItem(QStringLiteral("计算过程曲线"), trace.absoluteFilePath());

    if (ui->fileComboBox->count() > 0)
        ui->fileComboBox->setCurrentIndex(0);

    ui->fileComboBox->blockSignals(false);

    // 当仅有一个曲线文件时隐藏冗余的“曲线类型”行，多文件时自动显示。
    const bool showFileRow = ui->fileComboBox->count() > 1;
    ui->formLayoutData->setRowVisible(ui->fileComboBox, showFileRow);
}

void CurveSettingsWidget::applyDefaultAxesForTrace(const QString& traceFilePath)
{
    if (m_userCustomizedAxes || traceFilePath.isEmpty() || traceFilePath == m_lastAutoAxisTraceFile)
        return;

    const QVector<TrialRow> rows = parseTraceRowsForTable(traceFilePath);
    if (rows.isEmpty())
        return;

    bool hasStep = false;
    bool hasFos = false;
    bool hasMaxUr = false;
    double minStep = std::numeric_limits<double>::max();
    double maxStep = std::numeric_limits<double>::lowest();
    double minFos = std::numeric_limits<double>::max();
    double maxFos = std::numeric_limits<double>::lowest();
    for (const TrialRow& r : rows)
    {
        if (r.hasIstep)
        {
            hasStep = true;
            minStep = std::min(minStep, r.istep);
            maxStep = std::max(maxStep, r.istep);
        }
        if (r.hasFos)
        {
            hasFos = true;
            minFos = std::min(minFos, r.fos);
            maxFos = std::max(maxFos, r.fos);
        }
        if (r.hasMaxUr)
            hasMaxUr = true;
    }

    const bool hasVaryingFos = hasFos && (maxFos - minFos) > 1.0e-6;
    const bool hasVaryingStep = hasStep && (maxStep - minStep) > 1.0e-6;
    const bool isUnitFosStatic =
        hasStep && (!hasFos || (!hasVaryingFos && std::abs(minFos - 1.0) <= 1.0e-6));
    const bool preferStepAxis = !hasVaryingFos && (hasVaryingStep || isUnitFosStatic);

    QScopedValueRollback<bool> loadingGuard(m_loadingState, true);
    const QSignalBlocker bX(ui->xFieldComboBox);
    const QSignalBlocker bFos(ui->fosCheckBox);
    const QSignalBlocker bPtot(ui->ptotCheckBox);
    const QSignalBlocker bMaxUr(ui->maxUrCheckBox);
    const QSignalBlocker bLoop(ui->loopCheckBox);

    if (preferStepAxis)
    {
        const int idx = ui->xFieldComboBox->findData(QStringLiteral("ISTEP"));
        if (idx >= 0)
            ui->xFieldComboBox->setCurrentIndex(idx);
        ui->fosCheckBox->setChecked(false);
        ui->ptotCheckBox->setChecked(false);
        ui->maxUrCheckBox->setChecked(hasMaxUr);
        ui->loopCheckBox->setChecked(!hasMaxUr);
    }
    else
    {
        const int idx = ui->xFieldComboBox->findData(QStringLiteral("FOS"));
        if (idx >= 0)
            ui->xFieldComboBox->setCurrentIndex(idx);
        ui->fosCheckBox->setChecked(false);
        ui->ptotCheckBox->setChecked(false);
        ui->maxUrCheckBox->setChecked(false);
        ui->loopCheckBox->setChecked(true);
    }

    m_lastAutoAxisTraceFile = traceFilePath;
    updateLoopAvailability();
}

void CurveSettingsWidget::populateTrialTable(const QString& traceFilePath)
{
    if (!m_trialTable || !m_tableGroup)
        return;

    const QSignalBlocker blocker(m_trialTable);
    m_trialTable->clearContents();
    m_trialTable->setRowCount(0);

    const QVector<TrialRow> rows = parseTraceRowsForTable(traceFilePath);
    if (rows.isEmpty())
    {
        m_tableGroup->setTitle(QStringLiteral("试算数据"));
        m_trialTable->setColumnCount(0);
        return;
    }

    bool hasStep = false, hasFos = false, hasMaxUr = false, hasLoop = false, hasPtot = false;
    double minFos = std::numeric_limits<double>::max();
    double maxFos = std::numeric_limits<double>::lowest();
    for (const TrialRow& r : rows)
    {
        hasStep |= r.hasIstep;
        if (r.hasFos)
        {
            hasFos = true;
            minFos = std::min(minFos, r.fos);
            maxFos = std::max(maxFos, r.fos);
        }
        hasMaxUr |= r.hasMaxUr;
        hasLoop |= r.hasLoop;
        hasPtot |= r.hasPtot;
    }

    const bool hasVaryingFos = hasFos && (maxFos - minFos) > 1.0e-6;
    const bool showFosColumn =
        hasFos && (hasVaryingFos || std::abs(minFos - 1.0) > 1.0e-6 || (!hasStep && !hasMaxUr));

    struct ColumnSpec
    {
        QString title;
        int kind; // 0=step, 1=fos, 2=maxUr, 3=loop, 4=ptot
    };
    QVector<ColumnSpec> columns;
    if (hasStep) columns.push_back({QStringLiteral("步"), 0});
    if (showFosColumn) columns.push_back({QStringLiteral("折减系数"), 1});
    if (hasMaxUr) columns.push_back({QStringLiteral("最大位移"), 2});
    if (hasLoop) columns.push_back({QStringLiteral("迭代"), 3});
    if (hasPtot && columns.size() < 4 && showFosColumn)
        columns.push_back({QStringLiteral("总荷载"), 4});

    m_tableGroup->setTitle(
        (showFosColumn ? QStringLiteral("试算数据（%1 点）") : QStringLiteral("计算步数据（%1 步）"))
            .arg(rows.size()));
    m_trialTable->setColumnCount(columns.size());
    QStringList headers;
    for (const auto& c : columns)
        headers << c.title;
    m_trialTable->setHorizontalHeaderLabels(headers);
    m_trialTable->setRowCount(rows.size());

    auto makeItem = [](const QString& text)
    {
        auto* item = new QTableWidgetItem(text);
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        return item;
    };

    for (int r = 0; r < rows.size(); ++r)
    {
        const TrialRow& tr = rows.at(r);
        for (int c = 0; c < columns.size(); ++c)
        {
            QString text = QStringLiteral("—");
            switch (columns.at(c).kind)
            {
            case 0:
                if (tr.hasIstep) text = formatTrialNumber(tr.istep, 0);
                break;
            case 1:
                if (tr.hasFos) text = formatTrialNumber(tr.fos, 3);
                break;
            case 2:
                if (tr.hasMaxUr) text = formatTrialNumber(tr.maxUr);
                break;
            case 3:
                if (tr.hasLoop) text = formatTrialNumber(tr.loop, 0);
                break;
            case 4:
                if (tr.hasPtot) text = formatTrialNumber(tr.ptot);
                break;
            }
            m_trialTable->setItem(r, c, makeItem(text));
        }
    }
    for (int c = 0; c < columns.size(); ++c)
    {
        if (columns.at(c).kind == 0 || columns.at(c).kind == 3)
        {
            m_trialTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Fixed);
            m_trialTable->setColumnWidth(c, columns.at(c).kind == 0 ? 34 : 44);
        }
        else
        {
            m_trialTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Stretch);
        }
    }
}

QString CurveSettingsWidget::selectedResultDirectoryPath() const
{
    return ui->resultDirComboBox->currentData().toString();
}

QString CurveSettingsWidget::selectedTraceFilePath() const
{
    return ui->fileComboBox->currentData().toString();
}

QStringList CurveSettingsWidget::selectedYFields() const
{
    QStringList ys;
    if (ui->fosCheckBox->isChecked())
        ys << "FOS";
    if (ui->ptotCheckBox->isChecked())
        ys << "PTOT";
    if (ui->maxUrCheckBox->isChecked())
        ys << "MAX UR";
    if (ui->loopCheckBox->isChecked())
        ys << "LOOP";
    if (ui->showLegendCheckBox->isChecked())
        ys << "__SHOW_LEGEND__";
    return ys;
}

void CurveSettingsWidget::updateLoopAvailability()
{
    const QString xField = ui->xFieldComboBox->currentData().toString();
    const bool loopIsXAxis = xField == QStringLiteral("LOOP");
    const bool fosIsXAxis = xField == QStringLiteral("FOS");

    if (loopIsXAxis && ui->loopCheckBox->isChecked())
    {
        const QSignalBlocker blocker(ui->loopCheckBox);
        ui->loopCheckBox->setChecked(false);
    }
    if (fosIsXAxis && ui->fosCheckBox->isChecked())
    {
        const QSignalBlocker blocker(ui->fosCheckBox);
        ui->fosCheckBox->setChecked(false);
    }

    ui->loopCheckBox->setEnabled(!loopIsXAxis);
    ui->loopCheckBox->setToolTip(loopIsXAxis
                                     ? QStringLiteral("横轴已选择迭代次数，不能同时作为纵轴")
                                     : QString());
    ui->fosCheckBox->setEnabled(!fosIsXAxis);
    ui->fosCheckBox->setToolTip(fosIsXAxis
                                    ? QStringLiteral("横轴已选择折减系数，不能同时作为纵轴")
                                    : QString());
}

void CurveSettingsWidget::setStatus(const QString& text, bool error)
{
    if (!ui->statusLabel)
        return;

    ui->statusLabel->setVisible(error && !text.trimmed().isEmpty());
    ui->statusLabel->setText(error ? text : QString());
    ui->statusLabel->setProperty("error", error);
    ui->statusLabel->style()->unpolish(ui->statusLabel);
    ui->statusLabel->style()->polish(ui->statusLabel);
}

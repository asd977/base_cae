#include "GeoStressMeasurePointPage.h"

#include <NumericText.h>
#include <PickManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <services/VisualWidgetService.h>

#include <vtkActor.h>
#include <vtkCellArray.h>
#include <vtkIdList.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkSmartPointer.h>
#include <vtkStaticCellLocator.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <cmath>
#include <functional>

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>

#include "SolverUiLayoutHelper.h"
#include "ui_GeoStressMeasurePointPage.h"

namespace
{
constexpr int kMaximumMeasurePoints = 100;
constexpr double kCoordMatchTolerance = 1.0e-9;

QString valueOrZero(const QString& text)
{
    const QString value = text.trimmed();
    return value.isEmpty() ? QStringLiteral("0") : value;
}

QString formatMeasureNumber(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return QStringLiteral("0");

    bool ok = false;
    const double value = trimmed.toDouble(&ok);
    if (!ok || !std::isfinite(value))
        return trimmed;
    if (value == 0.0)
        return QStringLiteral("0");

    const double absVal = std::abs(value);
    // 常规坐标/应力范围以紧凑十进制展示，避免 1.656000E+02 这类定宽科学计数法被单元格截断。
    if (absVal >= 1.0e-4 && absVal < 1.0e7)
    {
        const QString compact = QString::number(value, 'g', 10);
        if (!compact.contains(QLatin1Char('e'), Qt::CaseInsensitive))
            return compact;
        return NumericText::trimFixedZeros(QString::number(value, 'f', 6), QLocale::c());
    }
    return QString::number(value, 'g', 7);
}

QStringList splitDataLine(const QString& line)
{
    return line.trimmed().split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
}

bool isNumericRow(const QStringList& values, int count)
{
    if (values.size() < count)
        return false;
    for (int i = 0; i < count; ++i)
    {
        bool ok = false;
        values.value(i).toDouble(&ok);
        if (!ok)
            return false;
    }
    return true;
}
} // namespace

GeoStressMeasurePointPage::GeoStressMeasurePointPage(QWidget* parent)
    : BasePage("GeoStressRegressionMeasurePoint"), ui(new Ui::GeoStressMeasurePointPage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);

    // 表格作为页面主工作区，随设置栏高度自适应伸展，不再被 280px 硬截断。
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui->dataGroup->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui->unitInfoLabel->setProperty("role", QStringLiteral("secondary"));
    ui->unitInfoLabel->setMinimumWidth(0);
    ui->countLabel->setProperty("role", QStringLiteral("secondary"));
    ui->countLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    ui->countLabel->setWordWrap(false);
    ui->metaRowLayout->setStretch(0, 1);
    ui->metaRowLayout->setStretch(1, 0);

    configureTableAppearance();

    connect(ui->clearButton, &QPushButton::clicked, this, &GeoStressMeasurePointPage::onClearClicked);
    connect(ui->importButton, &QPushButton::clicked, this, &GeoStressMeasurePointPage::onImportClicked);
    connect(ui->addManualRowButton, &QPushButton::clicked, this,
            &GeoStressMeasurePointPage::onAddManualRowClicked);
    connect(ui->removeRowsButton, &QPushButton::clicked, this, &GeoStressMeasurePointPage::onRemoveRowsClicked);
    connect(ui->measureTable, &QTableWidget::itemSelectionChanged, this,
            &GeoStressMeasurePointPage::onTableSelectionChanged);
    connect(ui->measureTable, &QTableWidget::cellChanged, this,
            &GeoStressMeasurePointPage::onCellChanged);

    SolverUiLayoutHelper::installTableRowContextMenu(
        ui->measureTable,
        [this](int insertAt, int sourceRow, bool duplicate)
        {
            if (ui->measureTable->rowCount() >= kMaximumMeasurePoints)
            {
                QMessageBox::information(this, QStringLiteral("已达到数量上限"),
                                         QStringLiteral("实测地应力点最多允许 100 个。"));
                return;
            }

            QStringList values;
            for (int column = 0; column < ColCount; ++column)
                values.push_back(duplicate && sourceRow >= 0
                                     && sourceRow < ui->measureTable->rowCount()
                                     ? cellText(sourceRow, column)
                                     : QStringLiteral("0"));

            insertAt = qBound(0, insertAt, ui->measureTable->rowCount());
            m_suppressCellChanged = true;
            ui->measureTable->insertRow(insertAt);
            for (int col = 0; col < ColCount; ++col)
                setCellText(insertAt, col, values.value(col, QStringLiteral("0")));
            m_suppressCellChanged = false;

            applyDimensionUi();
            ui->measureTable->setCurrentCell(insertAt, ColX);
            refreshPointDomainStatus();
            updateSummaryAndButtons();
            updateViewportMarkers();
        },
        [this](int row)
        {
            if (row < 0 || row >= ui->measureTable->rowCount())
                return;
            ui->measureTable->removeRow(row);
            if (ui->measureTable->rowCount() > 0)
                ui->measureTable->setCurrentCell(
                    qMin(row, ui->measureTable->rowCount() - 1), ColX);
            refreshPointDomainStatus();
            updateSummaryAndButtons();
            updateViewportMarkers();
        });

    applyDimensionUi();
    updateSummaryAndButtons();
}

GeoStressMeasurePointPage::~GeoStressMeasurePointPage()
{
    clearViewportMarkers();
    delete ui;
}

void GeoStressMeasurePointPage::configureTableAppearance()
{
    ui->measureTable->setColumnCount(ColCount);
    const QStringList headers = {
        QStringLiteral("X (m)"), QStringLiteral("Y (m)"), QStringLiteral("Z (m)"),
        QStringLiteral("σx"),    QStringLiteral("σy"),    QStringLiteral("σz"),
        QStringLiteral("τxy"),   QStringLiteral("τyz"),   QStringLiteral("τzx")};
    const QStringList tooltips = {
        QStringLiteral("测点 X 坐标（m），无需与网格节点重合"),
        QStringLiteral("测点 Y 坐标（m），无需与网格节点重合"),
        QStringLiteral("测点 Z 坐标（m），无需与网格节点重合"),
        QStringLiteral("X 方向正应力 σx（MPa，压正拉负）"),
        QStringLiteral("Y 方向正应力 σy（MPa，压正拉负）"),
        QStringLiteral("Z 方向正应力 σz（MPa，压正拉负）"),
        QStringLiteral("XY 剪应力 τxy（MPa）"),
        QStringLiteral("YZ 剪应力 τyz（MPa）"),
        QStringLiteral("ZX 剪应力 τzx（MPa）")};
    ui->measureTable->setHorizontalHeaderLabels(headers);
    for (int col = 0; col < ColCount; ++col)
    {
        if (auto* item = ui->measureTable->horizontalHeaderItem(col))
            item->setToolTip(tooltips.value(col));
    }

    ui->measureTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    ui->measureTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui->measureTable->setEditTriggers(QAbstractItemView::DoubleClicked
                                      | QAbstractItemView::EditKeyPressed
                                      | QAbstractItemView::SelectedClicked);
    ui->measureTable->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui->measureTable->setMinimumWidth(0);
    ui->measureTable->setMinimumHeight(240);
    ui->measureTable->setMaximumHeight(QWIDGETSIZE_MAX);
    ui->measureTable->setWordWrap(false);
    ui->measureTable->setTextElideMode(Qt::ElideRight);
    ui->measureTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    ui->measureTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    ui->measureTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    auto* vHeader = ui->measureTable->verticalHeader();
    vHeader->setVisible(true);
    vHeader->setDefaultAlignment(Qt::AlignCenter);
    vHeader->setFixedWidth(44);
    vHeader->setDefaultSectionSize(28);

    auto* hHeader = ui->measureTable->horizontalHeader();
    hHeader->setStretchLastSection(false);
    hHeader->setSectionResizeMode(QHeaderView::Interactive);
    hHeader->setDefaultAlignment(Qt::AlignCenter);
    hHeader->setMinimumSectionSize(56);

    fitColumnWidths();
}

void GeoStressMeasurePointPage::resizeEvent(QResizeEvent* event)
{
    BasePage::resizeEvent(event);
    fitColumnWidths();
}

void GeoStressMeasurePointPage::fitColumnWidths()
{
    if (!ui->measureTable)
        return;

    const QFontMetrics cellFm(ui->measureTable->font());
    const QFontMetrics headerFm(ui->measureTable->horizontalHeader()->font());
    QVector<int> visibleCols;
    int naturalWidths[ColCount]{};
    int totalNatural = 0;

    for (int col = 0; col < ColCount; ++col)
    {
        if (ui->measureTable->isColumnHidden(col))
            continue;
        int width = (col <= ColZ) ? 76 : 68;
        if (const QTableWidgetItem* hItem = ui->measureTable->horizontalHeaderItem(col))
            width = qMax(width, headerFm.horizontalAdvance(hItem->text()) + 22);
        for (int row = 0; row < ui->measureTable->rowCount(); ++row)
        {
            if (const QTableWidgetItem* item = ui->measureTable->item(row, col))
                width = qMax(width, cellFm.horizontalAdvance(item->text()) + 22);
        }
        naturalWidths[col] = qBound(64, width, 140);
        visibleCols.push_back(col);
        totalNatural += naturalWidths[col];
    }

    if (visibleCols.isEmpty())
        return;

    // 窄设置栏按内容自然列宽 + 横向滚动；宽设置栏按比例铺满可用视口，不留右侧空白。
    const int viewportWidth = ui->measureTable->viewport()
                                  ? ui->measureTable->viewport()->width()
                                  : 0;
    if (viewportWidth > totalNatural && totalNatural > 0)
    {
        const int extra = viewportWidth - totalNatural;
        int distributed = 0;
        for (int i = 0; i < visibleCols.size(); ++i)
        {
            const int col = visibleCols.at(i);
            const int add = (i + 1 == visibleCols.size())
                                ? (extra - distributed)
                                : (extra * naturalWidths[col]) / totalNatural;
            distributed += add;
            ui->measureTable->setColumnWidth(col, naturalWidths[col] + add);
        }
    }
    else
    {
        for (int col : visibleCols)
            ui->measureTable->setColumnWidth(col, naturalWidths[col]);
    }
}

void GeoStressMeasurePointPage::refreshPointDomainStatus()
{
    m_outsideRows.clear();
    if (!ui->measureTable)
        return;

    const int rowCount = ui->measureTable->rowCount();
    vtkSmartPointer<vtkUnstructuredGrid> solidGrid;
    if (m_isActive && rowCount > 0)
    {
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            solidGrid = meshSvc->getVtkUnstructuredGridSolid();
    }

    const bool hasMesh = solidGrid && solidGrid->GetNumberOfCells() > 0;
    const bool is3D = currentDimension() == 3;
    double bounds[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    double bboxTol = 1.0e-3;
    if (hasMesh)
    {
        solidGrid->GetBounds(bounds);
        const double dx = bounds[1] - bounds[0];
        const double dy = bounds[3] - bounds[2];
        const double dz = is3D ? (bounds[5] - bounds[4]) : 0.0;
        const double diag = std::sqrt(dx * dx + dy * dy + dz * dz);
        bboxTol = qMax(1.0e-2, 1.0e-4 * diag);
    }

    auto ensureCellLocator = [&]() -> vtkStaticCellLocator*
    {
        if (!hasMesh)
            return nullptr;
        const vtkMTimeType curMTime = solidGrid->GetMTime();
        if (!m_solidCellLocator || m_locatorGridPtr != solidGrid.Get() ||
            m_locatorGridMTime != curMTime)
        {
            m_solidCellLocator = vtkSmartPointer<vtkStaticCellLocator>::New();
            m_solidCellLocator->SetDataSet(solidGrid);
            m_solidCellLocator->BuildLocator();
            m_locatorGridPtr = solidGrid.Get();
            m_locatorGridMTime = curMTime;
        }
        return m_solidCellLocator.Get();
    };

    const QBrush outsideBg(QColor(245, 158, 11, 42));
    const QBrush outsideHeaderFg(QColor(194, 100, 0));
    const QString outsideTip = QStringLiteral(
        "测点位于当前实体网格外部，参与地应力回归可能导致结果失真或超出搜索范围报错。");

    m_suppressCellChanged = true;
    for (int row = 0; row < rowCount; ++row)
    {
        bool outside = false;
        if (hasMesh)
        {
            bool okX = false, okY = false, okZ = false;
            const double x = cellText(row, ColX).toDouble(&okX);
            const double y = cellText(row, ColY).toDouble(&okY);
            const double z = is3D ? cellText(row, ColZ).toDouble(&okZ)
                                  : 0.5 * (bounds[4] + bounds[5]);
            if (okX && okY && (!is3D || okZ))
            {
                const bool outsideBbox =
                    x < bounds[0] - bboxTol || x > bounds[1] + bboxTol ||
                    y < bounds[2] - bboxTol || y > bounds[3] + bboxTol ||
                    (is3D && (z < bounds[4] - bboxTol || z > bounds[5] + bboxTol));
                if (outsideBbox)
                {
                    outside = true;
                }
                else if (auto* locator = ensureCellLocator())
                {
                    double pt[3] = {x, y, z};
                    if (locator->FindCell(pt) < 0)
                    {
                        constexpr double kSurfaceTol = 0.01;
                        double qbox[6] = {
                            x - kSurfaceTol, x + kSurfaceTol,
                            y - kSurfaceTol, y + kSurfaceTol,
                            is3D ? z - kSurfaceTol : bounds[4] - kSurfaceTol,
                            is3D ? z + kSurfaceTol : bounds[5] + kSurfaceTol};
                        vtkNew<vtkIdList> nearby;
                        locator->FindCellsWithinBounds(qbox, nearby);
                        outside = (nearby->GetNumberOfIds() == 0);
                    }
                }
            }
        }

        if (outside)
            m_outsideRows.insert(row);

        QTableWidgetItem* vhItem = ui->measureTable->verticalHeaderItem(row);
        if (!vhItem)
        {
            vhItem = new QTableWidgetItem();
            ui->measureTable->setVerticalHeaderItem(row, vhItem);
        }
        vhItem->setText(outside ? QStringLiteral("%1 外").arg(row + 1)
                                : QString::number(row + 1));
        vhItem->setForeground(outside ? outsideHeaderFg : QBrush());
        vhItem->setToolTip(outside ? outsideTip : QString());

        for (int col = 0; col < ColCount; ++col)
        {
            if (QTableWidgetItem* item = ui->measureTable->item(row, col))
            {
                item->setBackground(outside ? outsideBg : QBrush());
                const QString val = item->text().trimmed();
                item->setToolTip(outside ? QStringLiteral("%1（模型外）\n%2").arg(val, outsideTip)
                                         : val);
            }
        }
    }
    m_suppressCellChanged = false;
}

void GeoStressMeasurePointPage::beforeLoad()
{
    m_isActive = true;
    applyDimensionUi();
    refreshPointDomainStatus();
    updateSummaryAndButtons();
    updateViewportMarkers();
}

void GeoStressMeasurePointPage::beforeUnload()
{
    m_isActive = false;
    m_solidCellLocator = nullptr;
    m_locatorGridPtr = nullptr;
    m_locatorGridMTime = 0;
    clearViewportMarkers();
}

QJsonObject GeoStressMeasurePointPage::saveJson()
{
    QJsonObject obj;
    QJsonArray rows;
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        QJsonObject item;
        item["x"] = cellText(row, ColX);
        item["y"] = cellText(row, ColY);
        item["z"] = cellText(row, ColZ);
        item["sgx"] = cellText(row, ColSgx);
        item["sgy"] = cellText(row, ColSgy);
        item["sgz"] = cellText(row, ColSgz);
        item["txy"] = cellText(row, ColTxy);
        item["tyz"] = cellText(row, ColTyz);
        item["tzx"] = cellText(row, ColTzx);
        rows.append(item);
    }
    obj["measure_points"] = rows;
    return obj;
}

void GeoStressMeasurePointPage::loadJson(const QJsonObject& obj)
{
    m_suppressCellChanged = true;
    ui->measureTable->setRowCount(0);
    const QJsonArray rows = obj.value("measure_points").toArray();
    for (const auto& value : rows)
    {
        const QJsonObject item = value.toObject();
        appendRow(item.value("x").toString("0"), item.value("y").toString("0"),
                  item.value("z").toString("0"), item.value("sgx").toString("0"),
                  item.value("sgy").toString("0"), item.value("sgz").toString("0"),
                  item.value("txy").toString("0"), item.value("tyz").toString("0"),
                  item.value("tzx").toString("0"));
    }

    // 兼容旧工程：旧版本仅保存单个测点字段和 picked_points。
    if (rows.isEmpty() && (obj.contains("sgx") || obj.contains("picked_points")))
    {
        appendRow(obj.value("x").toString("0"), obj.value("y").toString("0"),
                  obj.value("z").toString("0"), obj.value("sgx").toString("0"),
                  obj.value("sgy").toString("0"), obj.value("sgz").toString("0"),
                  obj.value("txy").toString("0"), obj.value("tyz").toString("0"),
                  obj.value("tzx").toString("0"));
    }
    m_suppressCellChanged = false;

    applyDimensionUi();
    refreshPointDomainStatus();
    updateSummaryAndButtons();
    updateViewportMarkers();
}

GeoStressMeasurePointPage::MeasurePoint GeoStressMeasurePointPage::point() const
{
    const QVector<MeasurePoint> all = points();
    return all.isEmpty() ? MeasurePoint{} : all.first();
}

QVector<GeoStressMeasurePointPage::MeasurePoint> GeoStressMeasurePointPage::points() const
{
    QVector<MeasurePoint> out;
    out.reserve(ui->measureTable->rowCount());
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        MeasurePoint p;
        p.x = valueOrZero(cellText(row, ColX));
        p.y = valueOrZero(cellText(row, ColY));
        p.z = valueOrZero(cellText(row, ColZ));
        p.sgx = valueOrZero(cellText(row, ColSgx));
        p.sgy = valueOrZero(cellText(row, ColSgy));
        p.sgz = valueOrZero(cellText(row, ColSgz));
        p.txy = valueOrZero(cellText(row, ColTxy));
        p.tyz = valueOrZero(cellText(row, ColTyz));
        p.tzx = valueOrZero(cellText(row, ColTzx));
        out.push_back(p);
    }
    return out;
}

void GeoStressMeasurePointPage::onClearClicked()
{
    if (ui->measureTable->rowCount() > 0)
    {
        const auto reply = QMessageBox::question(
            this, QStringLiteral("清空实测地应力数据"),
            QStringLiteral("确定清空当前全部 %1 个实测地应力点吗？")
                .arg(ui->measureTable->rowCount()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes)
            return;
    }
    ui->measureTable->setRowCount(0);
    refreshPointDomainStatus();
    updateSummaryAndButtons();
    updateViewportMarkers();
}

void GeoStressMeasurePointPage::onImportClicked()
{
    const QString filePath = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入实测地应力数据"), QString(),
        QStringLiteral("数据文件 (*.txt *.dat *.csv);;所有文件 (*)"));
    if (filePath.trimmed().isEmpty())
        return;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        QMessageBox::warning(this, QStringLiteral("导入失败"),
                             QStringLiteral("无法打开文件：%1").arg(filePath));
        return;
    }

    const int beforeRows = ui->measureTable->rowCount();
    QTextStream in(&file);
    bool reachedLimit = false;
    m_suppressCellChanged = true;
    while (!in.atEnd())
    {
        if (ui->measureTable->rowCount() >= kMaximumMeasurePoints)
        {
            reachedLimit = true;
            break;
        }
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        appendImportedValues(splitDataLine(line));
    }
    m_suppressCellChanged = false;

    applyDimensionUi();
    refreshPointDomainStatus();
    updateSummaryAndButtons();
    updateViewportMarkers();

    const int importedRows = ui->measureTable->rowCount() - beforeRows;
    if (importedRows <= 0 && !reachedLimit)
    {
        QMessageBox::information(
            this, QStringLiteral("导入结果"),
            QStringLiteral("未读取到有效实测地应力数据，请检查文件列格式后重试。"));
        return;
    }
    if (reachedLimit)
        QMessageBox::information(this, QStringLiteral("已达到数量上限"),
                                 QStringLiteral("实测地应力点最多允许 100 个。"));
}

void GeoStressMeasurePointPage::onAddManualRowClicked()
{
    if (ui->measureTable->rowCount() >= kMaximumMeasurePoints)
    {
        QMessageBox::information(this, QStringLiteral("已达到数量上限"),
                                 QStringLiteral("实测地应力点最多允许 100 个。"));
        return;
    }
    m_suppressCellChanged = true;
    const int row = appendRow(QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"),
                              QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"),
                              QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"));
    m_suppressCellChanged = false;
    if (row >= 0)
    {
        ui->measureTable->setCurrentCell(row, ColX);
        ui->measureTable->scrollToBottom();
    }
    refreshPointDomainStatus();
    fitColumnWidths();
    updateSummaryAndButtons();
    updateViewportMarkers();
}

// 兼容自动化审计脚本按选定节点坐标追加测点；导入与手动录入绝不拟合到网格节点。
void GeoStressMeasurePointPage::onAppendSelectedPointsClicked()
{
    PickManager::instance().updateStructure();
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid)
        return;
    const auto ids = PickManager::instance().getSelectedPointIds(
        getPageType(), m_uuid, GridKind::Solid);
    bool reachedLimit = false;
    m_suppressCellChanged = true;
    for (vtkIdType pid : ids)
    {
        if (ui->measureTable->rowCount() >= kMaximumMeasurePoints)
        {
            reachedLimit = true;
            break;
        }
        if (pid < 0 || pid >= grid->GetNumberOfPoints())
            continue;
        double xyz[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(pid, xyz);
        const double zVal = currentDimension() == 3 ? xyz[2] : 0.0;
        if (hasCoordinate(xyz[0], xyz[1], zVal))
            continue;
        appendRow(QString::number(xyz[0], 'g', 12), QString::number(xyz[1], 'g', 12),
                  currentDimension() == 3 ? QString::number(xyz[2], 'g', 12) : QStringLiteral("0"),
                  QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"),
                  QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"));
    }
    m_suppressCellChanged = false;
    applyDimensionUi();
    refreshPointDomainStatus();
    updateSummaryAndButtons();
    updateViewportMarkers();
    if (reachedLimit)
        QMessageBox::information(this, QStringLiteral("已达到数量上限"),
                                 QStringLiteral("实测地应力点最多允许 100 个。"));
}

void GeoStressMeasurePointPage::onRemoveRowsClicked()
{
    QList<int> rows;
    const auto ranges = ui->measureTable->selectedRanges();
    for (const QTableWidgetSelectionRange& range : ranges)
        for (int row = range.topRow(); row <= range.bottomRow(); ++row)
            rows.push_back(row);
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    for (int row : rows)
        ui->measureTable->removeRow(row);
    refreshPointDomainStatus();
    updateSummaryAndButtons();
    updateViewportMarkers();
}

void GeoStressMeasurePointPage::onTableSelectionChanged()
{
    updateSummaryAndButtons();
}

void GeoStressMeasurePointPage::onCellChanged(int row, int col)
{
    if (m_suppressCellChanged)
        return;
    if (QTableWidgetItem* item = ui->measureTable ? ui->measureTable->item(row, col) : nullptr)
        item->setToolTip(item->text().trimmed());
    fitColumnWidths();
    if (col == ColX || col == ColY || col == ColZ)
    {
        refreshPointDomainStatus();
        updateSummaryAndButtons();
        updateViewportMarkers();
    }
}

int GeoStressMeasurePointPage::currentDimension() const
{
    return PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2 ? 2 : 3;
}

void GeoStressMeasurePointPage::applyDimensionUi()
{
    if (!ui->measureTable)
        return;
    const bool is3D = currentDimension() == 3;
    ui->measureTable->setColumnHidden(ColZ, !is3D);
    ui->measureTable->setColumnHidden(ColSgz, !is3D);
    ui->measureTable->setColumnHidden(ColTyz, !is3D);
    ui->measureTable->setColumnHidden(ColTzx, !is3D);
    fitColumnWidths();
}

void GeoStressMeasurePointPage::updateSummaryAndButtons()
{
    const int count = ui->measureTable ? ui->measureTable->rowCount() : 0;
    const int outsideCount = m_outsideRows.size();
    if (ui->countLabel)
    {
        if (outsideCount > 0)
        {
            ui->countLabel->setText(
                QStringLiteral("%1 / %2（模型外 %3）").arg(count).arg(kMaximumMeasurePoints).arg(outsideCount));
            ui->countLabel->setStyleSheet(QStringLiteral("color: #c26400;"));
            ui->countLabel->setToolTip(
                QStringLiteral("有 %1 个测点位于当前实体网格外部（行号已标“外”，视图中以红色显示）。")
                    .arg(outsideCount));
        }
        else
        {
            ui->countLabel->setText(QStringLiteral("%1 / %2").arg(count).arg(kMaximumMeasurePoints));
            ui->countLabel->setStyleSheet(QString());
            ui->countLabel->setToolTip(QString());
        }
    }
    if (ui->removeRowsButton)
        ui->removeRowsButton->setEnabled(ui->measureTable
                                         && !ui->measureTable->selectedRanges().isEmpty());
    if (ui->clearButton)
        ui->clearButton->setEnabled(count > 0);
    if (ui->addManualRowButton)
        ui->addManualRowButton->setEnabled(count < kMaximumMeasurePoints);
}

QString GeoStressMeasurePointPage::markerActorId() const
{
    return QStringLiteral("geostress_measure_points_%1")
        .arg(m_uuid.isEmpty() ? QStringLiteral("default") : m_uuid);
}

QString GeoStressMeasurePointPage::outsideMarkerActorId() const
{
    return QStringLiteral("geostress_measure_points_outside_%1")
        .arg(m_uuid.isEmpty() ? QStringLiteral("default") : m_uuid);
}

void GeoStressMeasurePointPage::updateViewportMarkers()
{
    if (!m_isActive)
        return;
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;

    const QString insideActorId = markerActorId();
    const QString outsideActorId = outsideMarkerActorId();
    visual->removeProp(insideActorId, false);
    visual->removeProp(outsideActorId, false);

    const bool is3D = currentDimension() == 3;
    vtkNew<vtkPoints> insidePts;
    vtkNew<vtkCellArray> insideVerts;
    vtkNew<vtkPoints> outsidePts;
    vtkNew<vtkCellArray> outsideVerts;
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        bool okX = false, okY = false, okZ = false;
        const double x = cellText(row, ColX).toDouble(&okX);
        const double y = cellText(row, ColY).toDouble(&okY);
        const double z = is3D ? cellText(row, ColZ).toDouble(&okZ) : 0.0;
        if (!okX || !okY || (is3D && !okZ))
            continue;
        if (m_outsideRows.contains(row))
        {
            const vtkIdType ptId = outsidePts->InsertNextPoint(x, y, z);
            outsideVerts->InsertNextCell(1, &ptId);
        }
        else
        {
            const vtkIdType ptId = insidePts->InsertNextPoint(x, y, z);
            insideVerts->InsertNextCell(1, &ptId);
        }
    }

    if (insidePts->GetNumberOfPoints() <= 0 && outsidePts->GetNumberOfPoints() <= 0)
    {
        visual->render();
        return;
    }

    auto addMarkerActor = [&](vtkPoints* pts, vtkCellArray* verts, const QString& id,
                              const QString& label, double r, double g, double b, float size,
                              bool renderNow)
    {
        vtkNew<vtkPolyData> poly;
        poly->SetPoints(pts);
        poly->SetVerts(verts);

        auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        mapper->SetInputData(poly);

        auto actor = vtkSmartPointer<vtkActor>::New();
        actor->SetMapper(mapper);
        actor->GetProperty()->SetColor(r, g, b);
        actor->GetProperty()->SetPointSize(size);
        actor->GetProperty()->RenderPointsAsSpheresOn();
        actor->PickableOff();

        visual->addProp(id, actor, QStringLiteral("GeoStressMeasurePoints"), label, false, renderNow);
    };

    const bool hasInside = insidePts->GetNumberOfPoints() > 0;
    const bool hasOutside = outsidePts->GetNumberOfPoints() > 0;
    if (hasInside)
    {
        addMarkerActor(insidePts, insideVerts, insideActorId, QStringLiteral("实测地应力点"),
                       0.91, 0.36, 0.02, 9.0f, !hasOutside);
    }
    if (hasOutside)
    {
        addMarkerActor(outsidePts, outsideVerts, outsideActorId,
                       QStringLiteral("实测地应力点（模型外）"), 0.86, 0.15, 0.15, 11.0f, true);
    }
}

void GeoStressMeasurePointPage::clearViewportMarkers()
{
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
    {
        visual->removeProp(markerActorId(), false);
        visual->removeProp(outsideMarkerActorId(), true);
    }
}

bool GeoStressMeasurePointPage::hasCoordinate(double x, double y, double z) const
{
    const bool is3D = currentDimension() == 3;
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        bool okX = false, okY = false, okZ = false;
        const double rx = cellText(row, ColX).toDouble(&okX);
        const double ry = cellText(row, ColY).toDouble(&okY);
        const double rz = is3D ? cellText(row, ColZ).toDouble(&okZ) : 0.0;
        if (!okX || !okY || (is3D && !okZ))
            continue;
        if (std::abs(rx - x) <= kCoordMatchTolerance
            && std::abs(ry - y) <= kCoordMatchTolerance
            && (!is3D || std::abs(rz - z) <= kCoordMatchTolerance))
            return true;
    }
    return false;
}

bool GeoStressMeasurePointPage::appendImportedValues(const QStringList& values)
{
    const int dim = currentDimension();
    const int minColumns = dim == 3 ? 9 : 5;
    if (!isNumericRow(values, minColumns))
        return false;

    int i = 0;
    const QString x = values.value(i++);
    const QString y = values.value(i++);
    const QString z = dim == 3 ? values.value(i++) : QStringLiteral("0");
    const QString sgx = values.value(i++);
    const QString sgy = values.value(i++);
    const QString sgz = dim == 3 ? values.value(i++) : QStringLiteral("0");
    const QString txy = values.value(i++);
    const QString tyz = dim == 3 ? values.value(i++) : QStringLiteral("0");
    const QString tzx = dim == 3 ? values.value(i++) : QStringLiteral("0");

    appendRow(x, y, z, sgx, sgy, sgz, txy, tyz, tzx);
    return true;
}

int GeoStressMeasurePointPage::appendRow(const QString& x, const QString& y, const QString& z,
                                         const QString& sgx, const QString& sgy, const QString& sgz,
                                         const QString& txy, const QString& tyz, const QString& tzx)
{
    if (!ui->measureTable || ui->measureTable->rowCount() >= kMaximumMeasurePoints)
        return -1;
    const int row = ui->measureTable->rowCount();
    ui->measureTable->insertRow(row);
    setCellText(row, ColX, x);
    setCellText(row, ColY, y);
    setCellText(row, ColZ, z);
    setCellText(row, ColSgx, sgx);
    setCellText(row, ColSgy, sgy);
    setCellText(row, ColSgz, sgz);
    setCellText(row, ColTxy, txy);
    setCellText(row, ColTyz, tyz);
    setCellText(row, ColTzx, tzx);
    return row;
}

QString GeoStressMeasurePointPage::cellText(int row, int col) const
{
    const QTableWidgetItem* item = ui->measureTable ? ui->measureTable->item(row, col) : nullptr;
    return item ? item->text().trimmed() : QString();
}

void GeoStressMeasurePointPage::setCellText(int row, int col, const QString& text)
{
    const QString display = formatMeasureNumber(text);
    auto* item = new QTableWidgetItem(display);
    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    item->setToolTip(display);
    ui->measureTable->setItem(row, col, item);
}

#include "GeoStressMeasurePointPage.h"

#include <PickManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <ServiceRegistry.h>
#include <services/VisualWidgetService.h>

#include <vtkActor.h>
#include <vtkCellArray.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkSmartPointer.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <cmath>
#include <functional>

#include <QAbstractItemView>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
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
    ui->countLabel->setProperty("role", QStringLiteral("secondary"));
    ui->countLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    ui->countLabel->setWordWrap(false);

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
    ui->measureTable->setMinimumHeight(240);
    ui->measureTable->setMaximumHeight(QWIDGETSIZE_MAX);
    ui->measureTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    ui->measureTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    auto* vHeader = ui->measureTable->verticalHeader();
    vHeader->setVisible(true);
    vHeader->setDefaultAlignment(Qt::AlignCenter);
    vHeader->setFixedWidth(34);
    vHeader->setDefaultSectionSize(28);

    auto* hHeader = ui->measureTable->horizontalHeader();
    hHeader->setStretchLastSection(false);
    hHeader->setSectionResizeMode(QHeaderView::Interactive);
    hHeader->setDefaultAlignment(Qt::AlignCenter);
    hHeader->setMinimumSectionSize(56);

    const int defaultWidths[ColCount] = {78, 78, 78, 66, 66, 66, 66, 66, 66};
    for (int col = 0; col < ColCount; ++col)
        ui->measureTable->setColumnWidth(col, defaultWidths[col]);
}

void GeoStressMeasurePointPage::beforeLoad()
{
    m_isActive = true;
    applyDimensionUi();
    updateSummaryAndButtons();
    updateViewportMarkers();
}

void GeoStressMeasurePointPage::beforeUnload()
{
    m_isActive = false;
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
    updateSummaryAndButtons();
    updateViewportMarkers();
}

void GeoStressMeasurePointPage::onTableSelectionChanged()
{
    updateSummaryAndButtons();
}

void GeoStressMeasurePointPage::onCellChanged(int row, int col)
{
    Q_UNUSED(row);
    if (m_suppressCellChanged)
        return;
    if (col == ColX || col == ColY || col == ColZ)
        updateViewportMarkers();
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
}

void GeoStressMeasurePointPage::updateSummaryAndButtons()
{
    const int count = ui->measureTable ? ui->measureTable->rowCount() : 0;
    if (ui->countLabel)
        ui->countLabel->setText(QStringLiteral("%1 / %2").arg(count).arg(kMaximumMeasurePoints));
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

void GeoStressMeasurePointPage::updateViewportMarkers()
{
    if (!m_isActive)
        return;
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;

    const QString actorId = markerActorId();
    visual->removeProp(actorId, false);

    const bool is3D = currentDimension() == 3;
    vtkNew<vtkPoints> vtkPts;
    vtkNew<vtkCellArray> verts;
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        bool okX = false, okY = false, okZ = false;
        const double x = cellText(row, ColX).toDouble(&okX);
        const double y = cellText(row, ColY).toDouble(&okY);
        const double z = is3D ? cellText(row, ColZ).toDouble(&okZ) : 0.0;
        if (!okX || !okY || (is3D && !okZ))
            continue;
        const vtkIdType ptId = vtkPts->InsertNextPoint(x, y, z);
        verts->InsertNextCell(1, &ptId);
    }

    if (vtkPts->GetNumberOfPoints() <= 0)
    {
        visual->render();
        return;
    }

    vtkNew<vtkPolyData> poly;
    poly->SetPoints(vtkPts);
    poly->SetVerts(verts);

    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputData(poly);

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->GetProperty()->SetColor(0.91, 0.36, 0.02);
    actor->GetProperty()->SetPointSize(9.0f);
    actor->GetProperty()->RenderPointsAsSpheresOn();
    actor->PickableOff();

    visual->addProp(actorId, actor, QStringLiteral("GeoStressMeasurePoints"),
                    QStringLiteral("实测地应力点"), false, true);
}

void GeoStressMeasurePointPage::clearViewportMarkers()
{
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
        visual->removeProp(markerActorId(), true);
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
    auto* item = new QTableWidgetItem(text);
    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui->measureTable->setItem(row, col, item);
}

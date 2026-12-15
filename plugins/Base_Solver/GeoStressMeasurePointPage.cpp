#include "GeoStressMeasurePointPage.h"

#include <PublicConstants.h>
#include <PublicVariables.h>
#include <vtkDataArray.h>
#include <vtkPointData.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <functional>
#include <limits>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>

#include "ui_GeoStressMeasurePointPage.h"

#include "SolverUiLayoutHelper.h"
namespace
{
constexpr int kMaximumMeasurePoints = 100;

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
}

GeoStressMeasurePointPage::GeoStressMeasurePointPage(QWidget* parent)
    : BasePage("GeoStressRegressionMeasurePoint"), ui(new Ui::GeoStressMeasurePointPage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);
    ui->dataGroup->setTitle(QStringLiteral("实测地应力数据（MPa，压正拉负，最多 100 个）"));

    ui->measureTable->setHorizontalHeaderLabels(QStringList() << "点号" << "XP" << "YP" << "ZP" << "SGX"
                                             << "SGY" << "SGZ" << "TXY" << "TYZ" << "TZX"
                                             << "pid");
    ui->measureTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    ui->measureTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui->measureTable->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                             QAbstractItemView::SelectedClicked);
    ui->measureTable->horizontalHeader()->setStretchLastSection(false);
    ui->measureTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ui->measureTable->horizontalHeader()->setSectionResizeMode(ColX, QHeaderView::Stretch);
    ui->measureTable->horizontalHeader()->setSectionResizeMode(ColY, QHeaderView::Stretch);
    ui->measureTable->setColumnHidden(ColPid, true);

    connect(ui->clearButton, &QPushButton::clicked, this, &GeoStressMeasurePointPage::onClearClicked);
    connect(ui->importButton, &QPushButton::clicked, this, &GeoStressMeasurePointPage::onImportClicked);
    connect(ui->addManualRowButton, &QPushButton::clicked, this,
            &GeoStressMeasurePointPage::onAddManualRowClicked);
    connect(ui->appendSelectedPointsButton, &QPushButton::clicked, this,
            &GeoStressMeasurePointPage::onAppendSelectedPointsClicked);
    connect(ui->removeRowsButton, &QPushButton::clicked, this, &GeoStressMeasurePointPage::onRemoveRowsClicked);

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
                                     : QString());

            insertAt = qBound(0, insertAt, ui->measureTable->rowCount());
            ui->measureTable->insertRow(insertAt);
            setCellText(insertAt, ColNodeId, values.value(ColNodeId), false);
            setCellText(insertAt, ColX, duplicate ? values.value(ColX) : QStringLiteral("0"));
            setCellText(insertAt, ColY, duplicate ? values.value(ColY) : QStringLiteral("0"));
            setCellText(insertAt, ColZ, duplicate ? values.value(ColZ) : QStringLiteral("0"));
            setCellText(insertAt, ColSgx, duplicate ? values.value(ColSgx) : QStringLiteral("0"));
            setCellText(insertAt, ColSgy, duplicate ? values.value(ColSgy) : QStringLiteral("0"));
            setCellText(insertAt, ColSgz, duplicate ? values.value(ColSgz) : QStringLiteral("0"));
            setCellText(insertAt, ColTxy, duplicate ? values.value(ColTxy) : QStringLiteral("0"));
            setCellText(insertAt, ColTyz, duplicate ? values.value(ColTyz) : QStringLiteral("0"));
            setCellText(insertAt, ColTzx, duplicate ? values.value(ColTzx) : QStringLiteral("0"));
            setCellText(insertAt, ColPid,
                        duplicate ? values.value(ColPid) : QStringLiteral("-1"), false);
            applyDimensionUi();
            ui->measureTable->setCurrentCell(insertAt, ColX);
            syncPickedPointIds();
        },
        [this](int row)
        {
            if (row < 0 || row >= ui->measureTable->rowCount())
                return;
            ui->measureTable->removeRow(row);
            if (ui->measureTable->rowCount() > 0)
                ui->measureTable->setCurrentCell(
                    qMin(row, ui->measureTable->rowCount() - 1), ColX);
            syncPickedPointIds();
        });

    connect(ui->pickEnableCheckBox, &QCheckBox::toggled, this,
            [this](bool on)
            {
                PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, on);
            });
    connect(&PickManager::instance(), &PickManager::clickPickEnabledChanged, this,
            [this](const QString& domain, const QString& uuid, bool enabled)
            {
                if (domain == getPageType() && uuid == m_uuid && ui->pickEnableCheckBox &&
                    ui->pickEnableCheckBox->isChecked() != enabled)
                {
                    const QSignalBlocker blocker(ui->pickEnableCheckBox);
                    ui->pickEnableCheckBox->setChecked(enabled);
                }
            });

    applyDimensionUi();
}

GeoStressMeasurePointPage::~GeoStressMeasurePointPage()
{
    delete ui;
}

void GeoStressMeasurePointPage::beforeLoad()
{
    PickManager::instance().updateStructure();
    PickManager::instance().activate(getPageType(), m_uuid, PickMode::Node);
    QObject::connect(&PickManager::instance(), &PickManager::nodePicked, this,
                     &GeoStressMeasurePointPage::onNodePicked, Qt::UniqueConnection);
    if (ui->pickEnableCheckBox)
        ui->pickEnableCheckBox->setChecked(false);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);
    applyDimensionUi();
    syncPickedPointIds();
}

void GeoStressMeasurePointPage::beforeUnload()
{
    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);
    PickManager::instance().deactivate(getPageType(), m_uuid, PickMode::Node);
    QObject::disconnect(&PickManager::instance(), &PickManager::nodePicked, this,
                        &GeoStressMeasurePointPage::onNodePicked);
}

QJsonObject GeoStressMeasurePointPage::saveJson()
{
    QJsonObject obj;
    QJsonArray rows;
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        QJsonObject item;
        item["node_id"] = cellText(row, ColNodeId);
        item["x"] = cellText(row, ColX);
        item["y"] = cellText(row, ColY);
        item["z"] = cellText(row, ColZ);
        item["sgx"] = cellText(row, ColSgx);
        item["sgy"] = cellText(row, ColSgy);
        item["sgz"] = cellText(row, ColSgz);
        item["txy"] = cellText(row, ColTxy);
        item["tyz"] = cellText(row, ColTyz);
        item["tzx"] = cellText(row, ColTzx);
        item["pid"] = cellText(row, ColPid);
        rows.append(item);
    }
    obj["measure_points"] = rows;
    return obj;
}

void GeoStressMeasurePointPage::loadJson(const QJsonObject& obj)
{
    ui->measureTable->setRowCount(0);
    const QJsonArray rows = obj.value("measure_points").toArray();
    for (const auto& value : rows)
    {
        const QJsonObject item = value.toObject();
        appendRow(item.value("node_id").toString(), item.value("x").toString("0"),
                  item.value("y").toString("0"), item.value("z").toString("0"),
                  item.value("sgx").toString("0"), item.value("sgy").toString("0"),
                  item.value("sgz").toString("0"), item.value("txy").toString("0"),
                  item.value("tyz").toString("0"), item.value("tzx").toString("0"),
                  item.value("pid").toString("-1").toLongLong());
    }

    // 兼容旧工程：旧版本仅保存单个测点字段和 picked_points。
    if (rows.isEmpty() && (obj.contains("sgx") || obj.contains("picked_points")))
    {
        QString nodeId;
        vtkIdType pid = -1;
        const QJsonArray picked = obj.value("picked_points").toArray();
        if (!picked.isEmpty())
        {
            pid = picked.first().toVariant().toLongLong();
            nodeId = QString::number(pid);
        }
        appendRow(nodeId, obj.value("x").toString("0"), obj.value("y").toString("0"),
                  obj.value("z").toString("0"), obj.value("sgx").toString("0"),
                  obj.value("sgy").toString("0"), obj.value("sgz").toString("0"),
                  obj.value("txy").toString("0"), obj.value("tyz").toString("0"),
                  obj.value("tzx").toString("0"), pid);
    }

    applyDimensionUi();
    syncPickedPointIds();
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
            QStringLiteral("确定清空当前全部 %1 条实测地应力记录及已选测点吗？")
                .arg(ui->measureTable->rowCount()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes)
            return;
    }
    ui->measureTable->setRowCount(0);
    PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Node);
    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
}

void GeoStressMeasurePointPage::onImportClicked()
{
    const QString filePath = QFileDialog::getOpenFileName(
        this, "导入实测地应力数据", QString(),
        "数据文件 (*.txt *.dat *.csv);;所有文件 (*)");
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
    syncPickedPointIds();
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
    appendRow(QString(), "0", "0", currentDimension() == 3 ? "0" : "0", "0", "0", "0", "0", "0", "0");
}

void GeoStressMeasurePointPage::onAppendSelectedPointsClicked()
{
    const auto ids = PickManager::instance().getSelectedPointIds(getPageType(), m_uuid, GridKind::Solid);
    bool reachedLimit = false;
    for (vtkIdType pid : ids)
    {
        if (ui->measureTable->rowCount() >= kMaximumMeasurePoints)
        {
            reachedLimit = true;
            break;
        }
        appendPointByPid(pid);
    }
    syncPickedPointIds();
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
    syncPickedPointIds();
}

void GeoStressMeasurePointPage::onNodePicked(const QString& domain, const QString& activeUuid,
                                             GridKind, vtkIdType pid, int nodeId, double x,
                                             double y, double z, const QString&)
{
    if (domain != getPageType() || activeUuid != m_uuid)
        return;

    if (ui->measureTable->rowCount() >= kMaximumMeasurePoints)
    {
        QMessageBox::information(this, QStringLiteral("已达到数量上限"),
                                 QStringLiteral("实测地应力点最多允许 100 个。"));
        return;
    }

    Q_UNUSED(nodeId);
    Q_UNUSED(x);
    Q_UNUSED(y);
    Q_UNUSED(z);

    appendPointByPid(pid);
    syncPickedPointIds();
}

int GeoStressMeasurePointPage::currentDimension() const
{
    return PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2 ? 2 : 3;
}

void GeoStressMeasurePointPage::applyDimensionUi()
{
    const bool is3D = currentDimension() == 3;

    if (!ui->measureTable)
        return;
    ui->pickGroup->setTitle(QStringLiteral("网格节点选择"));
    ui->pickHintLabel->setText(
        QStringLiteral("提示：Shift 框选，Ctrl 取消选择。"));
    ui->pickEnableCheckBox->setText(QStringLiteral("开启节点点选"));
    ui->measureTable->setColumnHidden(ColZ, !is3D);
    ui->measureTable->setColumnHidden(ColSgz, !is3D);
    ui->measureTable->setColumnHidden(ColTyz, !is3D);
    ui->measureTable->setColumnHidden(ColTzx, !is3D);
    ui->measureTable->setColumnHidden(ColPid, true);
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

    QString nodeId;
    const vtkIdType pid = resolvePointIdByCoordinates(x, y, z, &nodeId);
    appendRow(nodeId, x, y, z, sgx, sgy, sgz, txy, tyz, tzx, pid);
    return true;
}

bool GeoStressMeasurePointPage::appendPointByPid(vtkIdType pid)
{
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        bool ok = false;
        const qlonglong existingPid = cellText(row, ColPid).toLongLong(&ok);
        if (ok && existingPid == pid)
            return false;
    }

    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid || pid < 0 || pid >= grid->GetNumberOfPoints())
        return false;

    double xyz[3] = {0, 0, 0};
    grid->GetPoint(pid, xyz);

    QString nodeId = QString::number(pid);
    if (auto* nodeIdArr = vtkDataArray::SafeDownCast(grid->GetPointData()->GetArray("node_id")))
        nodeId = QString::number(int(nodeIdArr->GetTuple1(pid)));

    appendRow(nodeId, QString::number(xyz[0], 'g', 12), QString::number(xyz[1], 'g', 12),
              currentDimension() == 3 ? QString::number(xyz[2], 'g', 12) : QStringLiteral("0"),
              "0", "0", "0", "0", "0", "0", pid);
    return true;
}

vtkIdType GeoStressMeasurePointPage::resolvePointIdByCoordinates(const QString& xText,
                                                                  const QString& yText,
                                                                  const QString& zText,
                                                                  QString* nodeId) const
{
    if (nodeId)
        nodeId->clear();

    bool okX = false, okY = false, okZ = false;
    const double x = xText.toDouble(&okX);
    const double y = yText.toDouble(&okY);
    const double z = currentDimension() == 3 ? zText.toDouble(&okZ) : 0.0;
    if (!okX || !okY || (currentDimension() == 3 && !okZ))
        return -1;

    PickManager::instance().updateStructure();
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid || grid->GetNumberOfPoints() <= 0)
        return -1;

    vtkIdType bestPid = -1;
    double bestDist2 = std::numeric_limits<double>::max();
    for (vtkIdType pid = 0; pid < grid->GetNumberOfPoints(); ++pid)
    {
        double p[3] = {0, 0, 0};
        grid->GetPoint(pid, p);
        const double ddx = p[0] - x;
        const double ddy = p[1] - y;
        const double ddz = currentDimension() == 3 ? (p[2] - z) : 0.0;
        const double dist2 = ddx * ddx + ddy * ddy + ddz * ddz;
        if (dist2 < bestDist2)
        {
            bestDist2 = dist2;
            bestPid = pid;
        }
    }

    if (bestPid < 0)
        return -1;

    if (nodeId)
    {
        *nodeId = QString::number(bestPid);
        if (auto* nodeIdArr = vtkDataArray::SafeDownCast(grid->GetPointData()->GetArray("node_id")))
            *nodeId = QString::number(int(nodeIdArr->GetTuple1(bestPid)));
    }
    return bestPid;
}

int GeoStressMeasurePointPage::appendRow(const QString& nodeId, const QString& x, const QString& y,
                                         const QString& z, const QString& sgx, const QString& sgy,
                                         const QString& sgz, const QString& txy, const QString& tyz,
                                         const QString& tzx, vtkIdType pid)
{
    if (!ui->measureTable || ui->measureTable->rowCount() >= kMaximumMeasurePoints)
        return -1;
    const int row = ui->measureTable->rowCount();
    ui->measureTable->insertRow(row);
    setCellText(row, ColNodeId, nodeId, false);
    setCellText(row, ColX, x);
    setCellText(row, ColY, y);
    setCellText(row, ColZ, z);
    setCellText(row, ColSgx, sgx);
    setCellText(row, ColSgy, sgy);
    setCellText(row, ColSgz, sgz);
    setCellText(row, ColTxy, txy);
    setCellText(row, ColTyz, tyz);
    setCellText(row, ColTzx, tzx);
    setCellText(row, ColPid, QString::number(qint64(pid)), false);
    applyDimensionUi();
    return row;
}

QString GeoStressMeasurePointPage::cellText(int row, int col) const
{
    const QTableWidgetItem* item = ui->measureTable ? ui->measureTable->item(row, col) : nullptr;
    return item ? item->text().trimmed() : QString();
}

void GeoStressMeasurePointPage::setCellText(int row, int col, const QString& text, bool editable)
{
    auto* item = new QTableWidgetItem(text);
    Qt::ItemFlags flags = item->flags();
    if (!editable)
        flags &= ~Qt::ItemIsEditable;
    item->setFlags(flags);
    ui->measureTable->setItem(row, col, item);
}

void GeoStressMeasurePointPage::syncPickedPointIds()
{
    QVector<vtkIdType> ids;
    for (int row = 0; row < ui->measureTable->rowCount(); ++row)
    {
        bool ok = false;
        qlonglong pid = cellText(row, ColPid).toLongLong(&ok);
        if (!ok || pid < 0)
        {
            QString nodeId;
            pid = resolvePointIdByCoordinates(cellText(row, ColX), cellText(row, ColY),
                                              cellText(row, ColZ), &nodeId);
            if (pid >= 0)
            {
                setCellText(row, ColPid, QString::number(pid), false);
                setCellText(row, ColNodeId, nodeId, false);
            }
        }
        if (pid >= 0)
            ids.push_back(static_cast<vtkIdType>(pid));
    }
    PickManager::instance().setSelectedPointIds(getPageType(), m_uuid, GridKind::Solid, ids, true);
}

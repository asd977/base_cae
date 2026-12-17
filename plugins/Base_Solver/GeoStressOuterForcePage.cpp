#include "GeoStressOuterForcePage.h"

#include <CustomComboBox.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>
#include "ExteriorBoundaryHelper.h"
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkPointData.h>
#include <vtkCellType.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleValidator>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextStream>
#include <StyleManager.h>

#include "ui_GeoStressOuterForcePage.h"

#include "SolverUiLayoutHelper.h"
namespace
{
const QString kRoofFileName = "FAROOF.DAT";
const QString kForceFileName = "FTLOAD.DAT";

struct EdgeRow
{
    int ke1 = 0;
    int jd1 = 0;
    int jd2 = 0;
    int jd3 = 0;
    int jd4 = 0;
    int nodeCount = 0;
};

QVector<vtkIdType> toVtkKeys(const QVector<MeshIdType>& ids)
{
    QVector<vtkIdType> out;
    out.reserve(ids.size());
    for (MeshIdType id : ids)
        out.push_back(static_cast<vtkIdType>(id));
    return out;
}

MeshTagKey comboTagKey(QComboBox* combo, int row)
{
    if (!combo || row < 0)
        return {};
    return combo->itemData(row).value<MeshTagKey>();
}

QString boundaryDisplayText(MeshModuleControllerService* meshSvc, const MeshTagSet& set)
{
    QString text = meshSvc ? meshSvc->displayTextOfTag(set.key) : set.name.trimmed();
    if (text.trimmed().isEmpty())
        text = QStringLiteral("边界%1").arg(set.key.id);
    return text;
}

MeshTagSet findBoundarySet(MeshModuleControllerService* meshSvc, const MeshTagKey& key)
{
    if (!meshSvc || !key.isValid())
        return {};
    const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(key.dim);
    for (const MeshTagSet& set : sets)
        if (set.key == key)
            return set;
    return {};
}

bool readForceComponents(const Ui::GeoStressOuterForcePage* ui, double& fx, double& fy,
                         double& fz)
{
    if (!ui || !ui->fxEdit || !ui->fyEdit || !ui->fzEdit)
        return false;

    bool okX = false;
    bool okY = false;
    bool okZ = false;
    fx = QLocale::c().toDouble(ui->fxEdit->text().trimmed(), &okX);
    fy = QLocale::c().toDouble(ui->fyEdit->text().trimmed(), &okY);
    fz = QLocale::c().toDouble(ui->fzEdit->text().trimmed(), &okZ);
    return okX && okY && okZ;
}

bool hasNonZeroForce(double fx, double fy, double fz)
{
    constexpr double kForceTolerance = 1.0e-20;
    return std::abs(fx) > kForceTolerance || std::abs(fy) > kForceTolerance
           || std::abs(fz) > kForceTolerance;
}

QString formatScientific(double value)
{
    return QString::asprintf("%.6E", value);
}

QVector<EdgeRow> collectRows(vtkUnstructuredGrid* grid, const QString& domain, const QString& uuid,
                             PickMode mode)
{
    QVector<EdgeRow> rows;
    if (!grid)
        return rows;
    PickManager& pm = PickManager::instance();

    vtkDataArray* nodeIdArr = vtkDataArray::SafeDownCast(grid->GetPointData()->GetArray("node_id"));
    vtkDataArray* elemIdArr = vtkDataArray::SafeDownCast(grid->GetCellData()->GetArray("elem_id"));
    if (!nodeIdArr)
        return rows;

    const auto keys = pm.getIdList(domain, uuid, mode, GridKind::Solid);
    for (vtkIdType key : keys)
    {
        const vtkIdType cellId =
            (mode == PickMode::Face) ? pm.unpackFaceCellId(key) : pm.unpackEdgeCellId(key);
        const int localId =
            (mode == PickMode::Face) ? pm.unpackFaceLocalId(key) : pm.unpackEdgeLocalId(key);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            continue;
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell)
            continue;

        auto appendEdgeRow = [&](vtkIdType a, vtkIdType b)
        {
            ExteriorBoundaryHelper::ensureOutwardEdgeOrientation(grid, cell, a, b);
            EdgeRow r;
            r.ke1 = elemIdArr ? int(elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
            r.jd1 = int(nodeIdArr->GetTuple1(a));
            r.jd2 = int(nodeIdArr->GetTuple1(b));
            r.nodeCount = 2;
            rows.push_back(r);
        };

        auto appendFaceRow = [&](vtkIdList* ids)
        {
            EdgeRow r;
            r.ke1 = elemIdArr ? int(elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
            r.nodeCount = std::min<int>(ids ? ids->GetNumberOfIds() : 0, 4);
            vtkIdType cornerPids[4] = {-1, -1, -1, -1};
            for (int k = 0; k < r.nodeCount; ++k)
                cornerPids[k] = ids->GetId(k);
            // 校验三维单元面绕序，保证导出到 FAROOF.DAT / FTLOAD.DAT 的面外法向朝外。
            ExteriorBoundaryHelper::ensureOutwardFaceWinding(grid, cell, cornerPids, r.nodeCount);
            if (r.nodeCount >= 1)
                r.jd1 = int(nodeIdArr->GetTuple1(cornerPids[0]));
            if (r.nodeCount >= 2)
                r.jd2 = int(nodeIdArr->GetTuple1(cornerPids[1]));
            if (r.nodeCount >= 3)
                r.jd3 = int(nodeIdArr->GetTuple1(cornerPids[2]));
            if (r.nodeCount >= 4)
                r.jd4 = int(nodeIdArr->GetTuple1(cornerPids[3]));
            else if (r.nodeCount == 3)
            {
                // FAROOF.DAT 仍采用旧 Fortran 的四节点面格式。
                // 标准三角面按 A-B-C-C 回写；nodeCount 保持 3，
                // 因此 FTLOAD.DAT 仍会按真实三节点面输出，不受影响。
                r.jd4 = r.jd3;
            }
            rows.push_back(r);
        };

        if (mode == PickMode::Face)
        {
            vtkIdList* ids = nullptr;
            if (cell->GetCellDimension() == 2)
                ids = cell->GetPointIds();
            else
            {
                if (localId < 0 || localId >= cell->GetNumberOfFaces())
                    continue;
                auto* face = cell->GetFace(localId);
                ids = face ? face->GetPointIds() : nullptr;
            }
            if (!ids || ids->GetNumberOfIds() < 3)
                continue;
            appendFaceRow(ids);
        }
        else
        {
            vtkIdType a = -1, b = -1;
            if (cell->GetCellDimension() == 1 || localId == 15)
            {
                auto* ids = cell->GetPointIds();
                if (!ids || ids->GetNumberOfIds() < 2)
                    continue;
                a = ids->GetId(0);
                b = ids->GetId(ids->GetNumberOfIds() - 1);
            }
            else
            {
                if (localId < 0 || localId >= cell->GetNumberOfEdges())
                    continue;
                auto* edge = cell->GetEdge(localId);
                auto* ids = edge ? edge->GetPointIds() : nullptr;
                if (!ids || ids->GetNumberOfIds() < 2)
                    continue;
                a = ids->GetId(0);
                b = ids->GetId(ids->GetNumberOfIds() - 1);
            }
            appendEdgeRow(a, b);
        }
    }
    return rows;
}
} // namespace

GeoStressOuterForcePage::GeoStressOuterForcePage(QWidget* parent)
    : BasePage("GeoStressRegressionOuterForce"), ui(new Ui::GeoStressOuterForcePage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);
    ui->pickHintLabel->setWordWrap(true);
    ui->pickHintLabel->setProperty("secondary", true);
    ui->forceHintLabel->setWordWrap(true);
    ui->forceHintLabel->setProperty("secondary", true);

    m_selectionSummaryLabel = new QLabel(QStringLiteral("尚未选择边界"), this);
    m_selectionSummaryLabel->setWordWrap(true);
    m_selectionSummaryLabel->setProperty("secondary", true);
    if (ui->selectionLayout)
        ui->selectionLayout->insertWidget(0, m_selectionSummaryLabel);

    m_autoDetectButton = new QPushButton(QStringLiteral("自动识别地表"), ui->selectionGroup);
    m_autoDetectButton->setObjectName(QStringLiteral("btnAutoDetectRoof"));
    m_autoDetectButton->setToolTip(
        QStringLiteral("自动选中模型外表面中法向朝上的顶面/地表区域（支持手动框选微调）。"));
    m_autoDetectStatusLabel = new QLabel(ui->selectionGroup);
    m_autoDetectStatusLabel->setObjectName(QStringLiteral("labelAutoDetectRoofStatus"));
    m_autoDetectStatusLabel->setWordWrap(true);
    m_autoDetectStatusLabel->setProperty("secondary", true);
    m_autoDetectStatusLabel->hide();
    if (ui->selectionLayout)
    {
        ui->selectionLayout->addWidget(m_autoDetectButton);
        ui->selectionLayout->addWidget(m_autoDetectStatusLabel);
    }

    auto attachForceValidator = [](QLineEdit* edit)
    {
        if (!edit)
            return;
        auto* validator = new QDoubleValidator(edit);
        validator->setNotation(QDoubleValidator::ScientificNotation);
        QLocale cLocale = QLocale::c();
        cLocale.setNumberOptions(QLocale::RejectGroupSeparator);
        validator->setLocale(cLocale);
        edit->setValidator(validator);
        QObject::connect(edit, &QLineEdit::textChanged, edit,
                         [edit](const QString& text)
                         {
                             const QString trimmed = text.trimmed();
                             bool ok = true;
                             double v = 0.0;
                             if (!trimmed.isEmpty())
                                 v = QLocale::c().toDouble(trimmed, &ok);
                             const bool valid = ok && std::isfinite(v);
                             StyleManager::setStatusTone(
                                 edit, valid ? QString() : QStringLiteral("error"));
                             edit->setToolTip(
                                 valid ? QString()
                                       : QStringLiteral("请输入有效数值（支持科学计数法，如 1e5）。"));
                         });
    };
    attachForceValidator(ui->fxEdit);
    attachForceValidator(ui->fyEdit);
    attachForceValidator(ui->fzEdit);

    connect(ui->clearButton, &QPushButton::clicked, this, &GeoStressOuterForcePage::onClearClicked);
    connect(ui->batchAddButton, &QPushButton::clicked, this,
            &GeoStressOuterForcePage::onBatchAddClicked);
    connect(m_autoDetectButton, &QPushButton::clicked, this,
            &GeoStressOuterForcePage::onAutoDetectClicked);
    connect(ui->pickEnableCheckBox, &QCheckBox::toggled, this,
            [this](bool on)
            {
                PickManager& pm = PickManager::instance();
                if (on)
                {
                    pm.updateStructure();
                    pm.activate(pickDomain(), m_uuid, currentPickMode());
                }
                pm.setClickPickEnabled(pickDomain(), m_uuid, on);
            });
    connect(&PickManager::instance(), &PickManager::selectionChanged, this,
            [this](const QString& domain, const QString& uuid, PickMode mode, GridKind)
            {
                if (domain == pickDomain() && uuid == m_uuid && mode == currentPickMode())
                    refreshSelectionSummary();
            });
    connect(&PickManager::instance(), &PickManager::clickPickEnabledChanged, this,
            [this](const QString& domain, const QString& uuid, bool enabled)
            {
                if (domain == pickDomain() && uuid == m_uuid && ui->pickEnableCheckBox &&
                    ui->pickEnableCheckBox->isChecked() != enabled)
                {
                    const QSignalBlocker blocker(ui->pickEnableCheckBox);
                    ui->pickEnableCheckBox->setChecked(enabled);
                }
            });
    connect(ui->groupCombo, &CustomComboBox::itemHovered, this,
            &GeoStressOuterForcePage::onGroupHovered);
    connect(ui->groupCombo, &CustomComboBox::dropdownClosed, this,
            [this]()
            {
                PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid,
                                                              currentPickMode());
            });
}

GeoStressOuterForcePage::~GeoStressOuterForcePage()
{
    delete ui;
}

QString GeoStressOuterForcePage::pickDomain() const
{
    return QStringLiteral("GeoStressRegressionOuterForce/%1").arg(m_uuid);
}


void GeoStressOuterForcePage::beforeLoad()
{
    PickManager& pm = PickManager::instance();
    pm.updateStructure();
    pm.activate(pickDomain(), m_uuid, currentPickMode());
    if (ui->pickEnableCheckBox)
        ui->pickEnableCheckBox->setChecked(false);
    pm.setClickPickEnabled(pickDomain(), m_uuid, false);
    refreshGroupCombo();
    refreshSelectionSummary();
}

void GeoStressOuterForcePage::beforeUnload()
{
    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, currentPickMode());
    PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, false);
    PickManager::instance().deactivate(pickDomain(), m_uuid, currentPickMode());
}

int GeoStressOuterForcePage::selectionCount() const
{
    const PickMode mode = currentPickMode();
    PickManager& pm = PickManager::instance();
    return pm.getIdList(pickDomain(), m_uuid, mode, GridKind::Solid).size() +
           pm.getIdList(pickDomain(), m_uuid, mode, GridKind::Line).size();
}

void GeoStressOuterForcePage::refreshSelectionSummary()
{
    const PickMode mode = currentPickMode();
    const int count = selectionCount();
    const QString unit = (mode == PickMode::Face) ? QStringLiteral("个网格面")
                                                  : QStringLiteral("条网格边");
    const QString noun = (mode == PickMode::Face) ? QStringLiteral("网格面")
                                                  : QStringLiteral("网格边");
    if (m_selectionSummaryLabel)
    {
        m_selectionSummaryLabel->setText(
            count > 0 ? QStringLiteral("已选择 %1 %2").arg(count).arg(unit)
                      : QStringLiteral("尚未选择%1").arg(noun));
        m_selectionSummaryLabel->setProperty("secondary", count == 0);
        m_selectionSummaryLabel->style()->unpolish(m_selectionSummaryLabel);
        m_selectionSummaryLabel->style()->polish(m_selectionSummaryLabel);
    }
    if (ui->clearButton)
        ui->clearButton->setEnabled(count > 0);
    emit selectionCountChanged(count);
}

QJsonObject GeoStressOuterForcePage::saveJson()
{
    QJsonObject obj;
    obj["pick_mode"] = currentPickMode() == PickMode::Face ? "face" : "edge";
    obj["fx"] = ui->fxEdit->text().trimmed();
    obj["fy"] = ui->fyEdit->text().trimmed();
    obj["fz"] = ui->fzEdit->text().trimmed();

    auto toJson = [](const QVector<vtkIdType>& ids)
    {
        QJsonArray arr;
        for (vtkIdType id : ids)
            arr.append(qint64(id));
        return arr;
    };
    obj["picked_edges"] = toJson(
        PickManager::instance().getIdList(pickDomain(), m_uuid, PickMode::Edge, GridKind::Solid));
    obj["picked_faces"] = toJson(
        PickManager::instance().getIdList(pickDomain(), m_uuid, PickMode::Face, GridKind::Solid));

    return obj;
}

void GeoStressOuterForcePage::loadJson(const QJsonObject& obj)
{
    ui->fxEdit->setText(obj.value("fx").toString(ui->fxEdit->text()));
    ui->fyEdit->setText(obj.value("fy").toString(ui->fyEdit->text()));
    ui->fzEdit->setText(obj.value("fz").toString(ui->fzEdit->text()));

    auto fromJson = [](const QJsonArray& arr)
    {
        QVector<vtkIdType> ids;
        ids.reserve(arr.size());
        for (const auto& v : arr)
            ids.push_back(v.toVariant().toLongLong());
        return ids;
    };

    PickManager::instance().setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                fromJson(obj.value("picked_edges").toArray()),
                                                true);
    PickManager::instance().setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                fromJson(obj.value("picked_faces").toArray()),
                                                true);
}

QString GeoStressOuterForcePage::forceFile() const
{
    return kForceFileName;
}

void GeoStressOuterForcePage::setCalculationMode(int calcMode)
{
    const bool gravityMode = (calcMode == 0);
    const bool is3D = currentPickMode() == PickMode::Face;
    if (ui->forceGroup)
        ui->forceGroup->setVisible(gravityMode);
    if (ui->fxEdit) ui->fxEdit->setEnabled(gravityMode);
    if (ui->fyEdit) ui->fyEdit->setEnabled(gravityMode);
    if (ui->fzEdit) ui->fzEdit->setEnabled(gravityMode && is3D);
    if (ui->fxEdit)
        ui->fxEdit->setToolTip(gravityMode ? QString() : QStringLiteral("回归模式下仅导出地表边界 FAROOF.DAT，不施加附加外面力。"));
}

int GeoStressOuterForcePage::forceEnabled() const
{
    double fx = 0.0;
    double fy = 0.0;
    double fz = 0.0;
    if (!readForceComponents(ui, fx, fy, fz))
        return 0;
    if (currentPickMode() != PickMode::Face)
        fz = 0.0;
    if (!hasNonZeroForce(fx, fy, fz))
        return 0;

    PickManager::instance().updateStructure();
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid)
        return 0;

    const QVector<EdgeRow> rows =
        collectRows(grid, pickDomain(), m_uuid,
                    currentPickMode());
    return rows.isEmpty() ? 0 : 1;
}

bool GeoStressOuterForcePage::exportRoofFile() const
{
    PickManager::instance().updateStructure();
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid)
        return false;

    const QVector<EdgeRow> rows =
        collectRows(grid, pickDomain(), m_uuid,
                    currentPickMode());
    if (rows.isEmpty())
        return false;

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile roofFile(inputDir.filePath(kRoofFileName));
    if (!roofFile.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream roofOs(&roofFile);
    const bool isFaceMode = (currentPickMode() == PickMode::Face);

    // FAROOF.DAT 的三维面记录固定包含 JD1~JD4。
    // 禁止把 0 节点号交给旧 Fortran，避免后续数组越界/NaN。
    if (isFaceMode)
    {
        for (const EdgeRow& row : rows)
        {
            if (row.jd1 <= 0 || row.jd2 <= 0 || row.jd3 <= 0 || row.jd4 <= 0)
            {
                roofFile.close();
                QFile::remove(inputDir.filePath(kRoofFileName));
                return false;
            }
        }
    }

    if (isFaceMode)
    {
        roofOs << QString("%1        6     NJX   MAKOD\n").arg(rows.size());
        roofOs << "    KJX     KE1     KE2     JD1     JD2     JD3     JD4  JAT\n";
    }
    else
    {
        roofOs << QString("%1        4     NJX   MAKOD\n").arg(rows.size());
        roofOs << "    KJX     KE1     KE2     JD1     JD2  JAT\n";
    }

    for (int i = 0; i < rows.size(); ++i)
    {
        const EdgeRow& row = rows[i];
        if (isFaceMode)
        {
            roofOs << QString("%1 %2 %3 %4 %5 %6 %7 %8\n")
                          .arg(i + 1, 9)
                          .arg(row.ke1, 9)
                          .arg(-1, 9)
                          .arg(row.jd1, 9)
                          .arg(row.jd2, 9)
                          .arg(row.jd3, 9)
                          .arg(row.jd4, 9)
                          .arg(3, 9);
        }
        else
        {
            roofOs << QString("%1 %2 %3 %4 %5 %6\n")
                          .arg(i + 1, 9)
                          .arg(row.ke1, 9)
                          .arg(-1, 9)
                          .arg(row.jd1, 9)
                          .arg(row.jd2, 9)
                          .arg(3, 9);
        }
    }

    return true;
}

bool GeoStressOuterForcePage::exportForceFile() const
{
    double fx = 0.0;
    double fy = 0.0;
    double fz = 0.0;
    if (!readForceComponents(ui, fx, fy, fz) || !hasNonZeroForce(fx, fy, fz))
        return false;

    PickManager::instance().updateStructure();
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid)
        return false;

    const QVector<EdgeRow> rows =
        collectRows(grid, pickDomain(), m_uuid,
                    currentPickMode());
    if (rows.isEmpty())
        return false;

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    const bool isFaceMode = (currentPickMode() == PickMode::Face);

    const QString forceName = forceFile();
    QFile forceDat(inputDir.filePath(forceName));
    if (!forceDat.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream forceOs(&forceDat);
    // SOLVER GEOSIIWL skips line 1 and reads NFT from line 2.
    forceOs << "FTLOAD_GEOSTR_OUTER_FORCE\n";
    forceOs << QString("%1       0.000       0.000   0.000000E+00  %2\n")
                   .arg(rows.size())
                   .arg(forceName);

    const QString fxText = formatScientific(fx);
    const QString fyText = formatScientific(fy);
    const QString fzText = formatScientific(fz);
    const QString totalText = formatScientific(std::sqrt(fx * fx + fy * fy + fz * fz));

    for (int faceIndex = 0; faceIndex < rows.size(); ++faceIndex)
    {
        const EdgeRow& row = rows.at(faceIndex);
        int targetFaceNodes = isFaceMode ? row.nodeCount : 2;
        if (isFaceMode)
        {
            if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            {
                if (auto grid = meshSvc->getVtkUnstructuredGrid(); grid && grid->GetNumberOfCells() > 0)
                {
                    bool hasNonTet3D = false;
                    for (vtkIdType c = 0; c < grid->GetNumberOfCells(); ++c)
                    {
                        const int ct = grid->GetCellType(c);
                        if (ct == VTK_HEXAHEDRON || ct == VTK_WEDGE || ct == VTK_PYRAMID || ct == VTK_VOXEL)
                        {
                            hasNonTet3D = true;
                            break;
                        }
                    }
                    if (hasNonTet3D)
                        targetFaceNodes = 4;
                }
            }
        }
        const int nfaJd = targetFaceNodes;
        const int nft = faceIndex + 1;

        // READ_IIWL 实际读取前三个整数：KE、NFT+NSHI、NFAJD。
        // 第四个 NFT 与旧求解器自身输出格式保持一致，读取时会被忽略。
        forceOs << QString("%1 %2 %3 %4  KE  NFT+NSHI  NFAJD  NFT\n")
                       .arg(row.ke1, 9)
                       .arg(nft, 9)
                       .arg(nfaJd, 9)
                       .arg(nft, 9);

        const int paddedJd4 = (row.nodeCount >= 4 && row.jd4 > 0) ? row.jd4 : row.jd3;
        const int nodeIds[] = {row.jd1, row.jd2, row.jd3, paddedJd4};
        for (int nodeIndex = 0; nodeIndex < nfaJd; ++nodeIndex)
        {
            forceOs << QString("%1  %2  %3  %4  P=%5\n")
                           .arg(nodeIds[nodeIndex], 9)
                           .arg(fxText, 14)
                           .arg(fyText, 14)
                           .arg(fzText, 14)
                           .arg(totalText, 14);
        }
    }

    return true;
}

void GeoStressOuterForcePage::onClearClicked()
{
    PickManager::instance().clearSelection(pickDomain(), m_uuid, currentPickMode());
    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, currentPickMode());
    if (m_autoDetectStatusLabel)
        m_autoDetectStatusLabel->hide();
}

void GeoStressOuterForcePage::onAutoDetectClicked()
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!PickManager::instance().solidGrid())
        PickManager::instance().updateStructure();
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid && meshSvc)
        grid = meshSvc->getVtkUnstructuredGridSolid();
    if (!grid || grid->GetNumberOfCells() <= 0)
    {
        if (m_autoDetectStatusLabel)
        {
            m_autoDetectStatusLabel->setText(QStringLiteral("请先导入或生成网格后再自动识别。"));
            m_autoDetectStatusLabel->show();
        }
        return;
    }

    const bool faceMode = (currentPickMode() == PickMode::Face);
    int vAxis = meshSvc ? (meshSvc->verticalAxis() - 1) : 1;
    if (vAxis < 0 || vAxis > 2)
        vAxis = 1;

    const QVector<ExteriorBoundaryHelper::BoundaryElement> exterior =
        ExteriorBoundaryHelper::collectExteriorElements(grid, faceMode);
    QVector<vtkIdType> keys;
    for (const auto& elem : exterior)
    {
        if (elem.outwardNormal[vAxis] > 0.25)
            keys.push_back(elem.key);
    }

    if (keys.isEmpty())
    {
        if (m_autoDetectStatusLabel)
        {
            m_autoDetectStatusLabel->setText(
                QStringLiteral("未识别到法向朝上的外地表区域，请手动框选或点选。"));
            m_autoDetectStatusLabel->show();
        }
        return;
    }

    PickManager& picker = PickManager::instance();
    if (faceMode)
        picker.setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Solid, keys, true);
    else
        picker.setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Solid, keys, true);

    if (m_autoDetectStatusLabel)
    {
        m_autoDetectStatusLabel->setText(
            QStringLiteral("已自动识别地表（共 %1 %2）。")
                .arg(keys.size())
                .arg(faceMode ? QStringLiteral("个网格面") : QStringLiteral("条网格边")));
        m_autoDetectStatusLabel->show();
    }
}

void GeoStressOuterForcePage::onBatchAddClicked()
{
    if (!ui->groupCombo || ui->groupCombo->currentIndex() < 0)
        return;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;

    const MeshTagSet set =
        findBoundarySet(meshSvc, comboTagKey(ui->groupCombo, ui->groupCombo->currentIndex()));
    if (currentPickMode() == PickMode::Face)
        PickManager::instance().setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                    toVtkKeys(set.faceKeys), false);
    else
        PickManager::instance().setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                    toVtkKeys(set.edgeKeys), false);
}

void GeoStressOuterForcePage::onGroupHovered(int row)
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc || row < 0)
        return;
    const MeshTagSet set = findBoundarySet(meshSvc, comboTagKey(ui->groupCombo, row));
    if (currentPickMode() == PickMode::Face)
        PickManager::instance().setPreviewFaceKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                   toVtkKeys(set.faceKeys));
    else
        PickManager::instance().setPreviewEdgeKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                   toVtkKeys(set.edgeKeys));
}

PickMode GeoStressOuterForcePage::currentPickMode() const
{
    const int ndim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    return ndim == 2 ? PickMode::Edge : PickMode::Face;
}

void GeoStressOuterForcePage::refreshGroupCombo()
{
    const bool selectFaces = currentPickMode() == PickMode::Face;
    ui->selectionGroup->setTitle(selectFaces ? QStringLiteral("网格面选择")
                                              : QStringLiteral("网格边选择"));
    ui->pickHintLabel->setText(QStringLiteral("Shift 拖拽框选，Ctrl 拖拽取消选择"));
    ui->pickEnableCheckBox->setText(QStringLiteral("开启点选"));
    if (ui->fzEdit)
    {
        ui->fzEdit->setEnabled(selectFaces && ui->fxEdit && ui->fxEdit->isEnabled());
        ui->fzEdit->setToolTip(selectFaces ? QString() : QStringLiteral("二维模型不使用 Z 方向外力"));
    }

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc || !ui->groupCombo)
        return;

    const int wantDim = currentPickMode() == PickMode::Face ? 2 : 1;
    const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(wantDim);
    ui->groupCombo->blockSignals(true);
    ui->groupCombo->clear();
    for (const MeshTagSet& set : sets)
    {
        if (wantDim == 1 && set.edgeKeys.isEmpty())
            continue;
        if (wantDim == 2 && set.faceKeys.isEmpty())
            continue;
        ui->groupCombo->addItem(boundaryDisplayText(meshSvc, set), QVariant::fromValue(set.key));
    }
    ui->groupCombo->blockSignals(false);
    const bool hasGroups = ui->groupCombo->count() > 0;
    ui->groupCombo->setEnabled(hasGroups);
    if (ui->batchAddButton)
        ui->batchAddButton->setEnabled(hasGroups);
    ui->groupCombo->setToolTip(
        hasGroups ? QStringLiteral("选择边界分组后点击“添加分组”")
                  : QStringLiteral("当前维度没有可用边界分组"));
}

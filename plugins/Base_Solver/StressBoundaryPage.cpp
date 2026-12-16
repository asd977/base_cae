#include "StressBoundaryPage.h"

#include <PickManager.h>
#include <CustomComboBox.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkIdList.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkCellType.h>
#include <vtkUnstructuredGrid.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTextStream>
#include <algorithm>

#include "ui_StressBoundaryPage.h"

#include "SolverUiLayoutHelper.h"
namespace
{
struct EdgeRaw
{
    int ke1 = 0;
    int ke2 = 0;
    int jdA = 0;
    int jdB = 0;
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
};

bool lessRow(const StressBoundaryPage::EdgeRow& a, const StressBoundaryPage::EdgeRow& b)
{
    if (a.ke1 != b.ke1)
        return a.ke1 < b.ke1;
    if (a.ke2 != b.ke2)
        return a.ke2 < b.ke2;
    if (a.jd1 != b.jd1)
        return a.jd1 < b.jd1;
    if (a.jd2 != b.jd2)
        return a.jd2 < b.jd2;
    if (a.jd3 != b.jd3)
        return a.jd3 < b.jd3;
    return a.jd4 < b.jd4;
}

StressBoundaryPage::EdgeRow makeRow(vtkUnstructuredGrid* grid, vtkDataArray* elemIdArr,
                                    vtkDataArray* nodeIdArr, vtkIdType cellId, vtkIdType pidA,
                                    vtkIdType pidB)
{
    StressBoundaryPage::EdgeRow row;
    QSet<int> keSet;
    const int pickedKe = elemIdArr ? int(elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
    keSet.insert(pickedKe);

    vtkNew<vtkIdList> cellsA;
    vtkNew<vtkIdList> cellsB;
    grid->GetPointCells(pidA, cellsA);
    grid->GetPointCells(pidB, cellsB);

    QSet<vtkIdType> byA;
    for (vtkIdType i = 0; i < cellsA->GetNumberOfIds(); ++i)
        byA.insert(cellsA->GetId(i));

    for (vtkIdType i = 0; i < cellsB->GetNumberOfIds(); ++i)
    {
        const vtkIdType cid = cellsB->GetId(i);
        if (!byA.contains(cid))
            continue;
        const int ke = elemIdArr ? int(elemIdArr->GetTuple1(cid)) : int(cid + 1);
        keSet.insert(ke);
        if (keSet.size() >= 2)
            break;
    }

    QVector<int> kes = keSet.values().toVector();
    std::sort(kes.begin(), kes.end());
    row.ke1 = kes.isEmpty() ? 0 : kes[0];
    row.ke2 = (kes.size() >= 2) ? kes[1] : 0;
    row.jd1 = int(nodeIdArr->GetTuple1(pidA));
    row.jd2 = int(nodeIdArr->GetTuple1(pidB));
    return row;
}

QVector<StressBoundaryPage::EdgeRow> collectRowsFromEdges(GridKind kind, const QString& domain,
                                                          const QString& uuid)
{
    QVector<StressBoundaryPage::EdgeRow> rows;
    QVector<EdgeRaw> rawEdges;
    bool keepChainOrder = false;
    PickManager& pm = PickManager::instance();
    vtkUnstructuredGrid* grid = (kind == GridKind::Solid) ? pm.solidGrid() : pm.lineGrid();
    if (!grid)
        return rows;

    vtkDataArray* nodeIdArr = vtkDataArray::SafeDownCast(grid->GetPointData()->GetArray("node_id"));
    vtkDataArray* elemIdArr = vtkDataArray::SafeDownCast(grid->GetCellData()->GetArray("elem_id"));
    if (!nodeIdArr)
        return rows;

    const auto edgeKeys = pm.getIdList(domain, uuid, PickMode::Edge, kind);
    rows.reserve(edgeKeys.size());

    for (vtkIdType edgeKey : edgeKeys)
    {
        const vtkIdType cellId = pm.unpackEdgeCellId(edgeKey);
        const int edgeLocalId = pm.unpackEdgeLocalId(edgeKey);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            continue;

        vtkCell* cell = grid->GetCell(cellId);
        if (!cell)
            continue;

        vtkIdType pidA = -1;
        vtkIdType pidB = -1;
        if (cell->GetCellDimension() == 1 || edgeLocalId == 15)
        {
            vtkIdList* ids = cell->GetPointIds();
            if (!ids || ids->GetNumberOfIds() < 2)
                continue;
            pidA = ids->GetId(0);
            pidB = ids->GetId(ids->GetNumberOfIds() - 1);
        }
        else
        {
            if (edgeLocalId < 0 || edgeLocalId >= cell->GetNumberOfEdges())
                continue;
            vtkCell* edge = cell->GetEdge(edgeLocalId);
            if (!edge)
                continue;
            vtkIdList* ids = edge->GetPointIds();
            if (!ids || ids->GetNumberOfIds() < 2)
                continue;
            pidA = ids->GetId(0);
            pidB = ids->GetId(ids->GetNumberOfIds() - 1);
        }

        if (pidA < 0 || pidB < 0)
            continue;
        rows.push_back(makeRow(grid, elemIdArr, nodeIdArr, cellId, pidA, pidB));

        double pa[3] = {0.0, 0.0, 0.0};
        double pb[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(pidA, pa);
        grid->GetPoint(pidB, pb);
        EdgeRaw raw;
        raw.ke1 = rows.back().ke1;
        raw.ke2 = rows.back().ke2;
        raw.jdA = rows.back().jd1;
        raw.jdB = rows.back().jd2;
        raw.ax = pa[0];
        raw.ay = pa[1];
        raw.bx = pb[0];
        raw.by = pb[1];
        rawEdges.push_back(raw);
    }

    // 优先按“连通链+几何起点”恢复旧流程的边界定向（而非按编号大小）。
    if (rawEdges.size() >= 2)
    {
        QHash<int, QVector<int>> nodeToEdges;
        QHash<int, QPair<double, double>> nodeXY;
        for (int i = 0; i < rawEdges.size(); ++i)
        {
            const auto& e = rawEdges[i];
            nodeToEdges[e.jdA].push_back(i);
            nodeToEdges[e.jdB].push_back(i);
            if (!nodeXY.contains(e.jdA))
                nodeXY.insert(e.jdA, qMakePair(e.ax, e.ay));
            if (!nodeXY.contains(e.jdB))
                nodeXY.insert(e.jdB, qMakePair(e.bx, e.by));
        }

        QVector<int> endpoints;
        for (auto it = nodeToEdges.constBegin(); it != nodeToEdges.constEnd(); ++it)
            if (it.value().size() == 1)
                endpoints.push_back(it.key());

        if (!endpoints.isEmpty())
        {
            auto lessNodeByXY = [&](int lhs, int rhs)
            {
                const auto l = nodeXY.value(lhs);
                const auto r = nodeXY.value(rhs);
                if (l.second != r.second)
                    return l.second < r.second; // 先按Y
                if (l.first != r.first)
                    return l.first < r.first; // 再按X
                return lhs < rhs;
            };
            std::sort(endpoints.begin(), endpoints.end(), lessNodeByXY);
            const int startNode = endpoints.first();

            QVector<StressBoundaryPage::EdgeRow> chained;
            chained.reserve(rawEdges.size());
            QSet<int> usedEdges;
            int prevNode = -1;
            int currNode = startNode;

            while (chained.size() < rawEdges.size())
            {
                const auto candidates = nodeToEdges.value(currNode);
                int chosen = -1;
                for (int ei : candidates)
                {
                    if (usedEdges.contains(ei))
                        continue;
                    const auto& e = rawEdges[ei];
                    const int other = (e.jdA == currNode) ? e.jdB : e.jdA;
                    if (other == prevNode)
                        continue;
                    chosen = ei;
                    break;
                }
                if (chosen < 0)
                {
                    for (int ei : candidates)
                    {
                        if (!usedEdges.contains(ei))
                        {
                            chosen = ei;
                            break;
                        }
                    }
                }
                if (chosen < 0)
                    break;

                usedEdges.insert(chosen);
                const auto& e = rawEdges[chosen];
                const int nextNode = (e.jdA == currNode) ? e.jdB : e.jdA;
                StressBoundaryPage::EdgeRow row;
                row.ke1 = e.ke1;
                row.ke2 = e.ke2;
                // 与旧 AutoCAD 结果一致：每段输出 (next, curr)
                row.jd1 = nextNode;
                row.jd2 = currNode;
                chained.push_back(row);
                prevNode = currNode;
                currNode = nextNode;
            }

            if (chained.size() == rawEdges.size())
            {
                rows = chained;
                keepChainOrder = true;
            }
        }
    }

    if (!keepChainOrder)
    {
        std::sort(rows.begin(), rows.end(), lessRow);
        rows.erase(std::unique(rows.begin(), rows.end(),
                               [](const StressBoundaryPage::EdgeRow& a,
                                  const StressBoundaryPage::EdgeRow& b)
                               { return a.ke1 == b.ke1 && a.ke2 == b.ke2 && a.jd1 == b.jd1 && a.jd2 == b.jd2; }),
                   rows.end());
    }
    return rows;
}

QVector<StressBoundaryPage::EdgeRow> collectRowsFromFaces(GridKind kind, const QString& domain,
                                                          const QString& uuid)
{
    QVector<StressBoundaryPage::EdgeRow> rows;
    PickManager& pm = PickManager::instance();
    vtkUnstructuredGrid* grid = (kind == GridKind::Solid) ? pm.solidGrid() : pm.lineGrid();
    if (!grid)
        return rows;

    vtkDataArray* nodeIdArr = vtkDataArray::SafeDownCast(grid->GetPointData()->GetArray("node_id"));
    vtkDataArray* elemIdArr = vtkDataArray::SafeDownCast(grid->GetCellData()->GetArray("elem_id"));
    if (!nodeIdArr)
        return rows;

    const auto faceKeys = pm.getIdList(domain, uuid, PickMode::Face, kind);
    rows.reserve(faceKeys.size());

    for (vtkIdType faceKey : faceKeys)
    {
        const vtkIdType cellId = pm.unpackFaceCellId(faceKey);
        const int faceLocalId = pm.unpackFaceLocalId(faceKey);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            continue;

        vtkCell* cell = grid->GetCell(cellId);
        if (!cell)
            continue;

        vtkIdList* ids = nullptr;
        if (cell->GetCellDimension() == 2)
            ids = cell->GetPointIds();
        else
        {
            if (faceLocalId < 0 || faceLocalId >= cell->GetNumberOfFaces())
                continue;
            vtkCell* face = cell->GetFace(faceLocalId);
            if (!face)
                continue;
            ids = face->GetPointIds();
        }
        if (!ids || ids->GetNumberOfIds() < 3)
            continue;

        StressBoundaryPage::EdgeRow row;
        row.ke1 = elemIdArr ? int(elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
        row.ke2 = 0;
        const int cornerCount = std::min<int>(ids->GetNumberOfIds(), 4);
        vtkIdType cornerPids[4] = {-1, -1, -1, -1};
        for (int k = 0; k < cornerCount; ++k)
            cornerPids[k] = ids->GetId(k);

        // 保证三维实体面的节点绕序满足 (P2-P1)x(P3-P1) 指向单元外部，
        // 以便求解器 FREEFTVECT 施加 PL(1)=-PCON 时水压始终压向单元内部。
        if (cell->GetCellDimension() == 3 && cornerCount >= 3)
        {
            double cellCenter[3] = {0.0, 0.0, 0.0};
            const vtkIdType nCellPts = cell->GetNumberOfPoints();
            for (vtkIdType pi = 0; pi < nCellPts; ++pi)
            {
                double pt[3] = {0.0, 0.0, 0.0};
                grid->GetPoint(cell->GetPointId(pi), pt);
                cellCenter[0] += pt[0];
                cellCenter[1] += pt[1];
                cellCenter[2] += pt[2];
            }
            if (nCellPts > 0)
            {
                cellCenter[0] /= double(nCellPts);
                cellCenter[1] /= double(nCellPts);
                cellCenter[2] /= double(nCellPts);
            }

            double p0[3], p1[3], p2[3];
            grid->GetPoint(cornerPids[0], p0);
            grid->GetPoint(cornerPids[1], p1);
            grid->GetPoint(cornerPids[2], p2);
            double faceCenter[3] = {0.0, 0.0, 0.0};
            for (int k = 0; k < cornerCount; ++k)
            {
                double pt[3] = {0.0, 0.0, 0.0};
                grid->GetPoint(cornerPids[k], pt);
                faceCenter[0] += pt[0];
                faceCenter[1] += pt[1];
                faceCenter[2] += pt[2];
            }
            faceCenter[0] /= double(cornerCount);
            faceCenter[1] /= double(cornerCount);
            faceCenter[2] /= double(cornerCount);

            const double sx = p1[0] - p0[0], sy = p1[1] - p0[1], sz = p1[2] - p0[2];
            const double tx = p2[0] - p0[0], ty = p2[1] - p0[1], tz = p2[2] - p0[2];
            const double nx = sy * tz - sz * ty;
            const double ny = sz * tx - sx * tz;
            const double nz = sx * ty - sy * tx;
            const double dot = nx * (faceCenter[0] - cellCenter[0])
                             + ny * (faceCenter[1] - cellCenter[1])
                             + nz * (faceCenter[2] - cellCenter[2]);
            if (dot < 0.0)
            {
                if (cornerCount == 4)
                    std::swap(cornerPids[1], cornerPids[3]);
                else
                    std::swap(cornerPids[1], cornerPids[2]);
            }
        }

        if (cornerCount >= 1)
            row.jd1 = int(nodeIdArr->GetTuple1(cornerPids[0]));
        if (cornerCount >= 2)
            row.jd2 = int(nodeIdArr->GetTuple1(cornerPids[1]));
        if (cornerCount >= 3)
            row.jd3 = int(nodeIdArr->GetTuple1(cornerPids[2]));
        if (cornerCount >= 4)
            row.jd4 = int(nodeIdArr->GetTuple1(cornerPids[3]));
        else if (cornerCount == 3)
            row.jd4 = row.jd3;
        rows.push_back(row);
    }

    std::sort(rows.begin(), rows.end(), lessRow);
    rows.erase(std::unique(rows.begin(), rows.end(),
                           [](const StressBoundaryPage::EdgeRow& a,
                              const StressBoundaryPage::EdgeRow& b)
                           {
                               return a.ke1 == b.ke1 && a.ke2 == b.ke2 && a.jd1 == b.jd1 &&
                                      a.jd2 == b.jd2 && a.jd3 == b.jd3 && a.jd4 == b.jd4;
                           }),
               rows.end());
    return rows;
}

} // namespace

StressBoundaryPage::StressBoundaryPage(const QString& pageType, const QString& boundaryTitle,
                                       const QString& exportFileName, QWidget* parent)
    : BasePage(pageType), ui(new Ui::StressBoundaryPage), m_boundaryTitle(boundaryTitle),
      m_exportFileName(exportFileName)
{
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);
    ui->labelBoundaryTitle->setText(boundaryTitle);
    ui->label2->hide();
    ui->labelFileNameValue->hide();

    m_pickEnableCheckBox = new QCheckBox(QStringLiteral("开启点选"), this);
    m_pickEnableCheckBox->setChecked(false);
    m_pickEnableCheckBox->setToolTip(
        QStringLiteral("勾选后可在视图中左键单击选择；按 Esc 暂停点选，Shift 拖拽框选，Ctrl 拖拽取消。"));
    if (ui->contentLayout)
    {
        const int hintIdx = ui->contentLayout->indexOf(ui->labelPickHint);
        ui->contentLayout->insertWidget(hintIdx >= 0 ? hintIdx + 1 : 0, m_pickEnableCheckBox);
    }

    setupBatchGroupCombo();

    connect(m_pickEnableCheckBox, &QCheckBox::toggled, this,
            [this](bool on)
            {
                if (!m_pageActive)
                    return;
                PickManager& pm = PickManager::instance();
                if (on)
                {
                    pm.updateStructure();
                    pm.activate(pickDomain(), m_uuid, currentPickMode());
                }
                pm.setClickPickEnabled(pickDomain(), m_uuid, on);
            });
    connect(&PickManager::instance(), &PickManager::clickPickEnabledChanged, this,
            [this](const QString& domain, const QString& uuid, bool enabled)
            {
                if (domain != pickDomain() || uuid != m_uuid || !m_pickEnableCheckBox)
                    return;
                if (m_pickEnableCheckBox->isChecked() != enabled)
                {
                    const QSignalBlocker blocker(m_pickEnableCheckBox);
                    m_pickEnableCheckBox->setChecked(enabled);
                }
            });
    connect(ui->btnClear, &QPushButton::clicked, this, &StressBoundaryPage::onClearClicked);
    connect(&PickManager::instance(), &PickManager::selectionChanged, this,
            [this](const QString& domain, const QString& uuid, PickMode mode, GridKind)
            {
                if (domain == pickDomain() && uuid == m_uuid && mode == currentPickMode())
                    updateSelectionSummary();
            });
    updateSelectionSummary();
}

StressBoundaryPage::~StressBoundaryPage()
{
    delete ui;
}

QString StressBoundaryPage::pickDomain()
{
    // PickManager 在同一 domain 内会维护选择归属。多个土石坝工况使用相同
    // 边界类型和相同坝面时，必须为每个页面建立独立 domain，避免后加载
    // 的工况覆盖前一个工况的选择。
    return QStringLiteral("%1/%2").arg(getPageType(), m_uuid);
}

void StressBoundaryPage::beforeLoad()
{
    m_pageActive = true;
    PickManager::instance().updateStructure();
    setupBatchGroupCombo();
    updateSelectionSummary();
    if (m_pickEnableCheckBox)
    {
        const QSignalBlocker blocker(m_pickEnableCheckBox);
        m_pickEnableCheckBox->setChecked(false);
    }
    PickManager::instance().activate(pickDomain(), m_uuid, currentPickMode());
    PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, false);
}

void StressBoundaryPage::beforeUnload()
{
    m_pageActive = false;
    PickManager::instance().setClickPickEnabled(pickDomain(), m_uuid, false);
    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, currentPickMode());
    PickManager::instance().deactivate(pickDomain(), m_uuid, currentPickMode());
}

QVector<StressBoundaryPage::EdgeRow> StressBoundaryPage::selectedEdgeRows()
{
    PickManager::instance().updateStructure();

    if (currentPickMode() == PickMode::Face)
    {
        QVector<EdgeRow> rows = collectRowsFromFaces(GridKind::Solid, pickDomain(), m_uuid);
        if (rows.isEmpty())
            rows = collectRowsFromFaces(GridKind::Line, pickDomain(), m_uuid);
        return rows;
    }

    QVector<EdgeRow> rows = collectRowsFromEdges(GridKind::Line, pickDomain(), m_uuid);
    if (rows.isEmpty())
        rows = collectRowsFromEdges(GridKind::Solid, pickDomain(), m_uuid);
    return rows;
}

int StressBoundaryPage::selectionCount()
{
    const PickMode mode = currentPickMode();
    const QString domain = pickDomain();
    PickManager& pm = PickManager::instance();
    const GridKind primary = (mode == PickMode::Face) ? GridKind::Solid : GridKind::Line;
    const GridKind fallback = (mode == PickMode::Face) ? GridKind::Line : GridKind::Solid;
    const int count = pm.getIdList(domain, m_uuid, mode, primary).size();
    return count > 0 ? count : pm.getIdList(domain, m_uuid, mode, fallback).size();
}

bool StressBoundaryPage::isFacePickMode() const
{
    return currentPickMode() == PickMode::Face;
}

void StressBoundaryPage::setAutoDetectAction(const QString& buttonText,
                                             AutoDetectCallback callback)
{
    m_autoDetectCallback = std::move(callback);
    if (!m_autoDetectCallback)
    {
        if (m_btnAutoDetect)
            m_btnAutoDetect->hide();
        if (m_autoDetectStatusLabel)
            m_autoDetectStatusLabel->hide();
        return;
    }

    if (!m_btnAutoDetect)
    {
        m_btnAutoDetect = new QPushButton(buttonText, this);
        m_btnAutoDetect->setObjectName(QStringLiteral("btnAutoDetectBoundary"));
        m_btnAutoDetect->setToolTip(
            QStringLiteral("根据衬砌再生材料、开挖体与围岩的网格接触面自动提取受水边界，提取后可在三维视图中核对或局部微调。"));
        m_autoDetectStatusLabel = new QLabel(this);
        m_autoDetectStatusLabel->setObjectName(QStringLiteral("labelAutoDetectStatus"));
        m_autoDetectStatusLabel->setWordWrap(true);
        m_autoDetectStatusLabel->hide();

        if (ui && ui->contentLayout)
        {
            const int infoIdx = ui->contentLayout->indexOf(ui->groupBoxInfo);
            const int insertAt = infoIdx >= 0 ? infoIdx : ui->contentLayout->count();
            ui->contentLayout->insertWidget(insertAt, m_btnAutoDetect);
            ui->contentLayout->insertWidget(insertAt + 1, m_autoDetectStatusLabel);
        }
        connect(m_btnAutoDetect, &QPushButton::clicked, this,
                [this]()
                {
                    QString msg;
                    const bool ok = runAutoDetect(&msg);
                    if (m_autoDetectStatusLabel)
                    {
                        m_autoDetectStatusLabel->setText(msg);
                        m_autoDetectStatusLabel->setVisible(!msg.trimmed().isEmpty());
                        m_autoDetectStatusLabel->setStyleSheet(
                            ok ? QStringLiteral("color: #1f7a3e;")
                               : QStringLiteral("color: #c26400;"));
                    }
                });
    }
    else
    {
        m_btnAutoDetect->setText(buttonText);
        m_btnAutoDetect->show();
    }
}

void StressBoundaryPage::replaceSelectedKeys(const QVector<vtkIdType>& keys)
{
    PickManager& pm = PickManager::instance();
    pm.updateStructure();
    const PickMode mode = currentPickMode();
    pm.clearPreviewSelection(pickDomain(), m_uuid, mode);
    if (mode == PickMode::Face)
    {
        pm.setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Line, {}, true);
        pm.setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Solid, keys, true);
    }
    else
    {
        pm.setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Line, {}, true);
        pm.setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Solid, keys, true);
    }
    updateSelectionSummary();
}

bool StressBoundaryPage::runAutoDetect(QString* message)
{
    if (!m_autoDetectCallback)
    {
        if (message)
            *message = QStringLiteral("当前边界不支持自动识别。");
        return false;
    }

    QVector<vtkIdType> keys;
    QString msg;
    const bool ok = m_autoDetectCallback(keys, &msg);
    if (ok && !keys.isEmpty())
    {
        replaceSelectedKeys(keys);
        if (m_autoDetectStatusLabel)
        {
            m_autoDetectStatusLabel->setText(msg);
            m_autoDetectStatusLabel->setVisible(!msg.trimmed().isEmpty());
            m_autoDetectStatusLabel->setStyleSheet(QStringLiteral("color: #1f7a3e;"));
        }
        if (message)
            *message = msg;
        return true;
    }
    if (message)
        *message = msg;
    return false;
}

void StressBoundaryPage::updateSelectionSummary()
{
    const int count = selectionCount();
    const QString unit = currentPickMode() == PickMode::Face ? QStringLiteral("个面")
                                                             : QStringLiteral("条边");
    ui->labelBoundaryTitle->setText(
        count > 0 ? QStringLiteral("%1（已选择 %2 %3）").arg(m_boundaryTitle).arg(count).arg(unit)
                  : QStringLiteral("%1（未设置）").arg(m_boundaryTitle));
    if (ui->btnClear)
        ui->btnClear->setEnabled(count > 0);
    emit selectionCountChanged(count);
}

bool StressBoundaryPage::exportDatFile()
{
    const QVector<EdgeRow> rows = selectedEdgeRows();
    const bool isFaceMode = (currentPickMode() == PickMode::Face);

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(inputDir.filePath(m_exportFileName));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    bool pureTet3D = false;
    if (isFaceMode)
    {
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
        {
            if (auto grid = meshSvc->getVtkUnstructuredGrid(); grid && grid->GetNumberOfCells() > 0)
            {
                bool hasTet = false;
                bool hasNonTet3D = false;
                for (vtkIdType c = 0; c < grid->GetNumberOfCells(); ++c)
                {
                    const int ct = grid->GetCellType(c);
                    if (ct == VTK_TETRA)
                        hasTet = true;
                    else if (ct == VTK_HEXAHEDRON || ct == VTK_WEDGE || ct == VTK_PYRAMID ||
                             ct == VTK_VOXEL || ct == VTK_POLYHEDRON)
                    {
                        hasNonTet3D = true;
                        break;
                    }
                }
                pureTet3D = hasTet && !hasNonTet3D;
            }
        }
    }
    QTextStream os(&file);
    if (isFaceMode && pureTet3D)
    {
        os << QString("%1        5     NJX   MAKOD\n").arg(rows.size());
        os << "    KJX     KE1     KE2     JD1     JD2     JD3  JAT\n";
    }
    else if (isFaceMode)
    {
        os << QString("%1        6     NJX   MAKOD\n").arg(rows.size());
        os << "    KJX     KE1     KE2     JD1     JD2     JD3     JD4  JAT\n";
    }
    else
    {
        os << QString("%1        4     NJX   MAKOD\n").arg(rows.size());
        os << "    KJX     KE1     KE2     JD1     JD2  JAT\n";
    }

    for (int i = 0; i < rows.size(); ++i)
    {
        const EdgeRow& row = rows[i];
        if (isFaceMode && pureTet3D)
        {
            os << QString("%1 %2 %3 %4 %5 %6 %7\n")
                      .arg(i + 1, 9)
                      .arg(row.ke1, 9)
                      .arg(0, 9)
                      .arg(row.jd1, 9)
                      .arg(row.jd2, 9)
                      .arg(row.jd3, 9)
                      .arg(5, 9);
        }
        else if (isFaceMode)
        {
            const int safeJd4 = row.jd4 > 0 ? row.jd4 : row.jd3;
            os << QString("%1 %2 %3 %4 %5 %6 %7 %8\n")
                      .arg(i + 1, 9)
                      .arg(row.ke1, 9)
                      .arg(0, 9)
                      .arg(row.jd1, 9)
                      .arg(row.jd2, 9)
                      .arg(row.jd3, 9)
                      .arg(safeJd4, 9)
                      .arg(6, 9);
        }
        else
        {
            os << QString("%1 %2 %3 %4 %5 %6\n")
                      .arg(i + 1, 9)
                      .arg(row.ke1, 9)
                      .arg(row.ke2, 9)
                      .arg(row.jd1, 9)
                      .arg(row.jd2, 9)
                      .arg(10, 9);
        }
    }

    return true;
}

void StressBoundaryPage::onClearClicked()
{
    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, currentPickMode());
    PickManager::instance().clearSelection(pickDomain(), m_uuid, currentPickMode());
    if (m_autoDetectStatusLabel)
    {
        m_autoDetectStatusLabel->clear();
        m_autoDetectStatusLabel->hide();
    }
    updateSelectionSummary();
}

void StressBoundaryPage::setupBatchGroupCombo()
{
    if (!ui)
        return;

    const bool selectFaces = currentPickMode() == PickMode::Face;
    ui->labelPickHint->setText(
        selectFaces
            ? QStringLiteral("勾选“开启点选”后单击选面，或 Shift 拖拽框选、Ctrl 拖拽取消；也可按边界分组添加。")
            : QStringLiteral("勾选“开启点选”后单击选边，或 Shift 拖拽框选、Ctrl 拖拽取消；也可按边界分组添加。"));
    ui->labelPickHint->setWordWrap(true);
    ui->labelPickHint->setProperty("secondary", true);
    ui->btnClear->setText(QStringLiteral("清空选区"));

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;

    const int targetDim = (currentPickMode() == PickMode::Face) ? 2 : 1;

    ui->comboBoxGroup->blockSignals(true);
    ui->comboBoxGroup->clear();
    for (const MeshTagSet& set : meshSvc->boundaryTagSets(targetDim))
    {
        if ((targetDim == 2 && set.faceKeys.isEmpty())
            || (targetDim == 1 && set.edgeKeys.isEmpty())) continue;
        const QString text = set.name.trimmed().isEmpty()
            ? QStringLiteral("%1 %2").arg(set.key.category).arg(set.key.id) : set.name;
        ui->comboBoxGroup->addItem(text, set.key.id);
        const int row = ui->comboBoxGroup->count() - 1;
        ui->comboBoxGroup->setItemData(row, set.key.category, Qt::UserRole + 1);
        ui->comboBoxGroup->setItemData(row, set.key.dim, Qt::UserRole + 2);
    }

    ui->comboBoxGroup->blockSignals(false);
    const bool hasGroups = ui->comboBoxGroup->count() > 0;
    const QString groupTip = QStringLiteral("选择边界分组后点击“添加”");
    const QString emptyTip = QStringLiteral("当前维度没有可用边界分组");
    ui->comboBoxGroup->setEnabled(hasGroups);
    ui->comboBoxGroup->setToolTip(hasGroups ? groupTip : emptyTip);
    if (ui->btnBatchAdd)
    {
        ui->btnBatchAdd->setEnabled(hasGroups);
        ui->btnBatchAdd->setToolTip(hasGroups ? groupTip : emptyTip);
    }

    disconnect(ui->comboBoxGroup, nullptr, this, nullptr);
    disconnect(ui->btnBatchAdd, nullptr, this, nullptr);

    if (auto* groupCombo = qobject_cast<CustomComboBox*>(ui->comboBoxGroup))
    {
        connect(groupCombo, &CustomComboBox::itemHovered, this,
                [this](const int& row)
                {
                    if (row < 0 || !ui)
                        return;

                    auto* meshSvc =
                        ServiceRegistry::instance().getService<MeshModuleControllerService>();
                    if (!meshSvc)
                        return;

                    MshPickMap fallbackMap;
                    const MshPickMap* mapPtr = meshSvc->mshPickMapSolidPtr();
                    if (!mapPtr)
                    {
                        fallbackMap = meshSvc->mshPickMapSolid();
                        mapPtr = &fallbackMap;
                    }
                    const MeshTagKey key{
                        ui->comboBoxGroup->itemData(row, Qt::UserRole + 1).toString(),
                        ui->comboBoxGroup->itemData(row, Qt::UserRole + 2).toInt(),
                        ui->comboBoxGroup->itemData(row).toInt()};
                    const MeshTagSet set = mapPtr->tagSets.value(key);
                    if (currentPickMode() == PickMode::Face)
                    {
                        QVector<vtkIdType> faceKeys;
                        for (MeshIdType k : set.faceKeys)
                            faceKeys.push_back(vtkIdType(k));
                        PickManager::instance().setPreviewFaceKeys(pickDomain(), m_uuid,
                                                                   GridKind::Solid, faceKeys);
                    }
                    else
                    {
                        QVector<vtkIdType> edgeKeys;
                        for (MeshIdType k : set.edgeKeys)
                            edgeKeys.push_back(vtkIdType(k));
                        PickManager::instance().setPreviewEdgeKeys(pickDomain(), m_uuid,
                                                                   GridKind::Solid, edgeKeys);
                    }
                });

        connect(groupCombo, &CustomComboBox::dropdownClosed, this,
                [this]()
                {
                    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid,
                                                                  currentPickMode());
                });
    }

    connect(ui->btnBatchAdd, &QPushButton::clicked, this,
            [this]()
            {
                onGroupChanged(ui->comboBoxGroup->currentIndex());
            });
}

void StressBoundaryPage::onGroupChanged(int index)
{
    if (index < 0 || !ui)
        return;

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;

    MshPickMap fallbackMap;
    const MshPickMap* mapPtr = meshSvc->mshPickMapSolidPtr();
    if (!mapPtr)
    {
        fallbackMap = meshSvc->mshPickMapSolid();
        mapPtr = &fallbackMap;
    }
    const MeshTagKey key{
        ui->comboBoxGroup->itemData(index, Qt::UserRole + 1).toString(),
        ui->comboBoxGroup->itemData(index, Qt::UserRole + 2).toInt(),
        ui->comboBoxGroup->itemData(index).toInt()};
    const MeshTagSet set = mapPtr->tagSets.value(key);

    if (currentPickMode() == PickMode::Face)
    {
        QVector<vtkIdType> faceKeys;
        const auto& faceKeysInt = set.faceKeys;
        faceKeys.reserve(faceKeysInt.size());
        for (qint64 k : faceKeysInt)
            faceKeys.push_back(static_cast<vtkIdType>(k));

        PickManager::instance().setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                    faceKeys, false);
    }
    else
    {
        QVector<vtkIdType> edgeKeys;
        const auto& edgeKeysInt = set.edgeKeys;
        edgeKeys.reserve(edgeKeysInt.size());
        for (qint64 k : edgeKeysInt)
            edgeKeys.push_back(static_cast<vtkIdType>(k));

        PickManager::instance().setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                    edgeKeys, false);
    }

    PickManager::instance().clearPreviewSelection(pickDomain(), m_uuid, currentPickMode());
    updateSelectionSummary();
}

QJsonObject StressBoundaryPage::saveJson()
{
    QJsonObject obj;
    obj["group_phys_id"] = ui->comboBoxGroup->currentData().toInt(); // legacy key
    obj["group_tag_category"] = ui->comboBoxGroup->currentData(Qt::UserRole + 1).toString();
    obj["group_tag_dim"] = ui->comboBoxGroup->currentData(Qt::UserRole + 2).toInt();

    auto toJson = [](const QVector<vtkIdType>& ids)
    {
        QJsonArray arr;
        for (auto id : ids)
            arr.append(static_cast<qint64>(id));
        return arr;
    };
    obj["pick_mode"] = (currentPickMode() == PickMode::Face) ? "face" : "edge";
    obj["edge_solid"] = toJson(
        PickManager::instance().getIdList(pickDomain(), m_uuid, PickMode::Edge, GridKind::Solid));
    obj["edge_line"] = toJson(
        PickManager::instance().getIdList(pickDomain(), m_uuid, PickMode::Edge, GridKind::Line));
    obj["face_solid"] = toJson(
        PickManager::instance().getIdList(pickDomain(), m_uuid, PickMode::Face, GridKind::Solid));
    obj["face_line"] = toJson(
        PickManager::instance().getIdList(pickDomain(), m_uuid, PickMode::Face, GridKind::Line));
    return obj;
}

void StressBoundaryPage::loadJson(const QJsonObject& obj)
{
    const int physId = obj.value("group_phys_id").toInt(-1);
    for (int i = 0; i < ui->comboBoxGroup->count(); ++i)
    {
        if (ui->comboBoxGroup->itemData(i).toInt() == physId
            && (obj.value("group_tag_category").toString().isEmpty()
                || (ui->comboBoxGroup->itemData(i, Qt::UserRole + 1).toString()
                    == obj.value("group_tag_category").toString()
                    && ui->comboBoxGroup->itemData(i, Qt::UserRole + 2).toInt()
                    == obj.value("group_tag_dim").toInt())))
        {
            const QSignalBlocker blocker(ui->comboBoxGroup);
            ui->comboBoxGroup->setCurrentIndex(i);
            break;
        }
    }

    auto fromJson = [](const QJsonArray& arr)
    {
        QVector<vtkIdType> out;
        out.reserve(arr.size());
        for (const auto& v : arr)
            out.push_back(static_cast<vtkIdType>(v.toVariant().toLongLong()));
        return out;
    };

    PickManager::instance().setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                fromJson(obj.value("edge_solid").toArray()), true);
    PickManager::instance().setSelectedEdgeKeys(pickDomain(), m_uuid, GridKind::Line,
                                                fromJson(obj.value("edge_line").toArray()), true);
    PickManager::instance().setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Solid,
                                                fromJson(obj.value("face_solid").toArray()), true);
    PickManager::instance().setSelectedFaceKeys(pickDomain(), m_uuid, GridKind::Line,
                                                 fromJson(obj.value("face_line").toArray()), true);
    updateSelectionSummary();
}

PickMode StressBoundaryPage::currentPickMode() const
{
    const int dim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    return dim == 3 ? PickMode::Face : PickMode::Edge;
}

#include "BodyForcePage.h"
#include "BoundarySelectionFeedback.h"
#include "LoadArrowPreview.h"

#include <CustomComboBox.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QDebug>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QTimer>
#include <algorithm>

#include "PickManager.h"
#include "ui_BodyForcePage.h"


namespace
{
static QString boundaryDimText(int dim)
{
    switch (dim)
    {
    case 0: return QStringLiteral("点边界");
    case 1: return QStringLiteral("线边界");
    case 2: return QStringLiteral("面边界");
    default: return QStringLiteral("边界");
    }
}

static QVector<vtkIdType> toVtkIds(const QVector<MeshIdType>& ids)
{
    QVector<vtkIdType> out;
    out.reserve(ids.size());
    for (MeshIdType id : ids)
        out.push_back(static_cast<vtkIdType>(id));
    return out;
}

static MeshTagKey comboTagKey(QComboBox* combo, int row)
{
    if (!combo || row < 0)
        return {};
    return combo->itemData(row).value<MeshTagKey>();
}

static QString boundaryDisplayText(MeshModuleControllerService* meshSvc, const MeshTagSet& set, bool showDimPrefix)
{
    QString text = meshSvc ? meshSvc->displayTextOfTag(set.key) : set.name.trimmed();
    if (text.trimmed().isEmpty())
        text = QStringLiteral("%1%2").arg(boundaryDimText(set.key.dim)).arg(set.key.id);
    return showDimPrefix ? QStringLiteral("%1：%2").arg(boundaryDimText(set.key.dim), text) : text;
}
}

BodyForcePage::BodyForcePage(QWidget* parent) : BasePage("BodyForcePage")
{
    Q_UNUSED(parent);
    ui = new Ui::BodyForcePage;
    ui->setupUi(this);
    ui->boxSelectHintLabel->setWordWrap(true);
    ui->boxSelectHintLabel->setProperty("secondary", true);

    m_fbx = ui->spinFbx;
    m_fby = ui->spinFby;
    m_fbz = ui->spinFbz;

    // 兼容：若后续加入 spinII 自动读取，否则默认 1
    m_ii = this->findChild<QSpinBox*>("spinII");

    // 默认重力方向与当前网格竖向轴一致（2D 固定 -Y，3D 按 verticalAxis 选 -Y 或 -Z）
    int vAxis = 2;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
        vAxis = meshSvc->verticalAxis();
    const int ndim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const bool useZ = (ndim != 2 && vAxis == 3);
    m_fbx->setValue(0.0);
    m_fby->setValue(useZ ? 0.0 : -9.81);
    m_fbz->setValue(useZ ? -9.81 : 0.0);
    if (m_ii)
        m_ii->setValue(1);

    m_selectionBar = new PhysicalFieldUi::BoundarySelectionBar(this);
    auto* scopeNote = new QLabel(
        QStringLiteral("未选择节点时自动对全模型施加均布体力（如自重加速度 -9.81 m/s²）；选定节点则仅作用于所选区域。"),
        this);
    scopeNote->setWordWrap(true);
    scopeNote->setProperty("secondary", true);

    m_showPreviewCheckBox = new QCheckBox(QStringLiteral("显示体力方向预览"), this);
    m_showPreviewCheckBox->setChecked(true);
    m_showPreviewCheckBox->setToolTip(
        QStringLiteral("在三维视图中绘制加速度矢量方向箭头，便于核对竖向重力方向。"));

    if (ui->contentLayout)
    {
        ui->contentLayout->insertWidget(0, m_selectionBar);
        const int boxIdx = ui->contentLayout->indexOf(ui->groupBox);
        ui->contentLayout->insertWidget(boxIdx >= 0 ? boxIdx + 1 : ui->contentLayout->count(),
                                        scopeNote);
        ui->contentLayout->insertWidget(boxIdx >= 0 ? boxIdx + 2 : ui->contentLayout->count(),
                                        m_showPreviewCheckBox);
    }

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(60);
    connect(m_previewTimer, &QTimer::timeout, this, &BodyForcePage::updateArrowPreview);

    connect(m_selectionBar->clearButton(), &QPushButton::clicked, this,
            [this]()
            {
                PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Node);
                PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
                ui->labelNodeIdValue->clear();
                ui->labelXValue->clear();
                ui->labelYValue->clear();
                ui->labelZValue->clear();
                ui->labelPrevOwnerValue->clear();
                refreshSelectionSummary();
                updateArrowPreview();
            });
    connect(m_showPreviewCheckBox, &QCheckBox::toggled, this,
            [this](bool) { updateArrowPreview(); });

    const auto onValChanged = [this](double) { scheduleArrowPreview(); };
    connect(m_fbx, qOverload<double>(&QDoubleSpinBox::valueChanged), this, onValChanged);
    connect(m_fby, qOverload<double>(&QDoubleSpinBox::valueChanged), this, onValChanged);
    connect(m_fbz, qOverload<double>(&QDoubleSpinBox::valueChanged), this, onValChanged);

    setupBatchGroupCombo();
}

BodyForcePage::~BodyForcePage()
{
    m_pageActive = false;
    LoadArrowPreview::clear(previewPropId(), false);
    delete ui;
}

QString BodyForcePage::previewPropId() const
{
    return QStringLiteral("physical.load.preview.body.%1").arg(m_uuid);
}

void BodyForcePage::beforeLoad()
{
    m_pageActive = true;
    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;

    // Part3：体积力按 JD(node_id) -> 用 Node 拾取
    PickManager& pickManager = PickManager::instance();
    pickManager.updateStructure();
    pickManager.activate(getPageType(), m_uuid, PickMode::Node);
    setupBatchGroupCombo();

    QObject::disconnect(&PickManager::instance(), nullptr, this, nullptr);
    QObject::connect(&PickManager::instance(), &PickManager::nodePicked, this,
                     [this](const QString& domain, const QString& activeUuid, GridKind, vtkIdType,
                            int nodeId, double x, double y, double z, const QString& prevUuid)
                     {
                         if (domain != getPageType() || activeUuid != m_uuid)
                             return;
                         ui->labelNodeIdValue->setText(QString::number(nodeId));
                         ui->labelXValue->setText(QString::number(x, 'g', 12));
                         ui->labelYValue->setText(QString::number(y, 'g', 12));
                         ui->labelZValue->setText(QString::number(z, 'g', 12));
                         ui->labelPrevOwnerValue->setText(
                             PhysicalFieldUi::resolveOwnerPageTitle(prevUuid));
                     });
    QObject::connect(&PickManager::instance(), &PickManager::selectionChanged, this,
                     [this](const QString& domain, const QString& uuid, PickMode mode, GridKind)
                     {
                         if (domain == getPageType() && uuid == m_uuid && mode == PickMode::Node)
                         {
                             refreshSelectionSummary();
                             scheduleArrowPreview();
                         }
                     });
    PhysicalFieldUi::syncPickCheckboxWithEsc(this, ui->pickEnableCheckBox, getPageType(), m_uuid);

    QObject::disconnect(ui->pickEnableCheckBox, nullptr, this, nullptr);
    QObject::connect(ui->pickEnableCheckBox, &QCheckBox::toggled, this,
                     [this](bool on)
                     {
                         PickManager& pm = PickManager::instance();
                         if (on)
                         {
                             pm.updateStructure();
                             pm.activate(getPageType(), m_uuid, PickMode::Node);
                         }
                         pm.setClickPickEnabled(getPageType(), m_uuid, on);
                     });
    ui->pickEnableCheckBox->setChecked(false);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);

    ui->spinFbz->setEnabled(!is2D);
    ui->labelFbz->setEnabled(!is2D);
    ui->spinFbz->setToolTip(is2D ? QStringLiteral("二维模型不使用 Z 方向体力。") : QString());

    refreshSelectionSummary();
    updateArrowPreview();
}

void BodyForcePage::beforeUnload()
{
    m_pageActive = false;
    if (m_previewTimer)
        m_previewTimer->stop();
    LoadArrowPreview::clear(previewPropId(), false);

    QObject::disconnect(&PickManager::instance(), nullptr, this, nullptr);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);
    PickManager::instance().deactivate(getPageType(), m_uuid, PickMode::Node);
}

int BodyForcePage::ii() const
{
    return m_ii ? m_ii->value() : 1;
}

double BodyForcePage::fbxValue() const
{
    return m_fbx ? m_fbx->value() : 0.0;
}

double BodyForcePage::fbyValue() const
{
    return m_fby ? m_fby->value() : 0.0;
}

double BodyForcePage::fbzValue() const
{
    return m_fbz ? m_fbz->value() : 0.0;
}

void BodyForcePage::refreshSelectionSummary()
{
    if (!m_selectionBar)
        return;
    const int count = PickManager::instance().selectedNodeIds(getPageType(), m_uuid).size();
    m_selectionBar->updateCount(
        count, QStringLiteral("个节点（局部体力）"),
        QStringLiteral("未选节点（当前按全模型均布体力施加）"));
}

void BodyForcePage::scheduleArrowPreview()
{
    if (m_pageActive && m_previewTimer)
        m_previewTimer->start();
}

void BodyForcePage::updateArrowPreview()
{
    if (!m_pageActive || !m_showPreviewCheckBox || !m_showPreviewCheckBox->isChecked())
    {
        LoadArrowPreview::clear(previewPropId(), m_pageActive);
        return;
    }
    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;
    LoadArrowPreview::showNodeVectorPreview(
        previewPropId(), QStringLiteral("体积力方向预览"),
        getPageType(), m_uuid,
        fbxValue(), fbyValue(), is2D ? 0.0 : fbzValue(), {52, 114, 206}, true);
}

QVector<BodyForcePage::Part3Row> BodyForcePage::buildPart3Rows() const
{
    QVector<Part3Row> rows;

    const double fbx = m_fbx ? m_fbx->value() : 0.0;
    const double fby = m_fby ? m_fby->value() : 0.0;
    const double fbz = m_fbz ? m_fbz->value() : 0.0;

    // 取选中节点（PickManager::getIdList(Node) 目前返回的是 node_id），solid + line 去重合并
    const auto idsSolid =
        PickManager::instance().getIdList(m_type, m_uuid, PickMode::Node, GridKind::Solid);
    const auto idsLine =
        PickManager::instance().getIdList(m_type, m_uuid, PickMode::Node, GridKind::Line);

    QSet<int> jdSet;
    for (auto v : idsSolid)
        jdSet.insert(int(v));
    for (auto v : idsLine)
        jdSet.insert(int(v));

    // 没选任何节点：按“均布体力”输出 NFB=1, JD=0
    if (jdSet.isEmpty())
    {
        Part3Row r;
        r.jd = 0;
        r.fbx = fbx;
        r.fby = fby;
        r.fbz = fbz;
        rows.push_back(r);
        return rows;
    }

    // 有选择：每个 JD 一行（同一组分量）
    QVector<int> jds = QVector<int>::fromList(jdSet.values());
    std::sort(jds.begin(), jds.end());

    rows.reserve(jds.size());
    for (int jd : jds)
    {
        Part3Row r;
        r.jd = jd;
        r.fbx = fbx;
        r.fby = fby;
        r.fbz = fbz;
        rows.push_back(r);
    }
    return rows;
}

void BodyForcePage::setupBatchGroupCombo()
{
    if (!ui)
        return;

    ui->comboBoxDim->blockSignals(true);
    ui->comboBoxDim->clear();
    ui->comboBoxDim->addItem(QStringLiteral("全部边界"), -1);
    ui->comboBoxDim->addItem(QStringLiteral("点边界"), 0);
    ui->comboBoxDim->addItem(QStringLiteral("线边界"), 1);
    ui->comboBoxDim->addItem(QStringLiteral("面边界"), 2);
    ui->comboBoxDim->setCurrentIndex(0);
    ui->comboBoxDim->blockSignals(false);

    QObject::disconnect(ui->comboBoxDim, nullptr, this, nullptr);
    QObject::disconnect(ui->comboBoxGroup, nullptr, this, nullptr);

    connect(ui->comboBoxDim, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &BodyForcePage::onDimChanged, Qt::UniqueConnection);

    auto* batchAddBtn = ui->btnBatchAdd;
    QObject::disconnect(batchAddBtn, nullptr, this, nullptr);
    connect(batchAddBtn, &QPushButton::clicked, this,
            [this]()
            {
                onGroupChanged(ui->comboBoxGroup->currentIndex());
            });

    if (auto* groupCombo = qobject_cast<CustomComboBox*>(ui->comboBoxGroup))
    {
        QObject::disconnect(groupCombo, nullptr, this, nullptr);
        connect(groupCombo, &CustomComboBox::itemHovered, this,
                [this](const int& row)
                {
                    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
                    if (!meshSvc || row < 0)
                        return;
                    const MeshTagKey key = comboTagKey(ui->comboBoxGroup, row);
                    PickManager::instance().setPreviewPointIds(getPageType(), m_uuid, GridKind::Solid,
                                                               toVtkIds(meshSvc->pointIdsOfTag(key)));
                });
        connect(groupCombo, &CustomComboBox::dropdownClosed, this,
                [this]()
                {
                    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
                });
    }

    refreshGroupCombo();
}

void BodyForcePage::refreshGroupCombo()
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    ui->comboBoxGroup->blockSignals(true);
    ui->comboBoxGroup->clear();
    if (meshSvc)
    {
        const int dimFilter = ui->comboBoxDim->currentData().toInt();
        const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(dimFilter);
        const bool showDimPrefix = (dimFilter < 0);
        for (const MeshTagSet& set : sets)
            ui->comboBoxGroup->addItem(boundaryDisplayText(meshSvc, set, showDimPrefix), QVariant::fromValue(set.key));
    }
    ui->comboBoxGroup->blockSignals(false);
    PhysicalFieldUi::updateGroupControlsAvailability(ui->comboBoxGroup, ui->btnBatchAdd);
}

void BodyForcePage::onDimChanged(int)
{
    refreshGroupCombo();
}

void BodyForcePage::onGroupChanged(int index)
{
    if (index < 0)
        return;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;
    const MeshTagKey key = comboTagKey(ui->comboBoxGroup, index);
    PickManager::instance().setSelectedPointIds(getPageType(), m_uuid, GridKind::Solid,
                                                toVtkIds(meshSvc->pointIdsOfTag(key)), false);
    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
}



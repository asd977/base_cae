#include "BeamLoadPage.h"
#include "BoundarySelectionFeedback.h"
#include "LoadArrowPreview.h"

#include <PublicConstants.h>
#include <PublicVariables.h>
#include <CustomComboBox.h>
#include <ServiceRegistry.h>
#include <StyleManager.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QDebug>

#include <cmath>

#include "PickManager.h"
#include "ui_BeamLoadPage.h"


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

BeamLoadPage::BeamLoadPage(QWidget* parent) : BasePage("BeamLoadPage"), ui(new Ui::BeamLoadPage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    ui->boxSelectHintLabel->setWordWrap(true);
    ui->boxSelectHintLabel->setProperty("secondary", true);

    ui->doubleSpinBoxA->setDecimals(6);
    ui->doubleSpinBoxA->setRange(0.0, 1.e9);
    ui->doubleSpinBoxP->setDecimals(6);
    ui->doubleSpinBoxP->setRange(-1.e15, 1.e15);

    // 保留底层 spinBoxLDTYPE / spinBoxIDIR 以兼容历史工程 JSON 与自动化测试，界面展示语义化下拉框。
    ui->spinBoxLDTYPE->setRange(1, 9);
    ui->spinBoxIDIR->setRange(1, 3);
    ui->spinBoxLDTYPE->setValue(1);
    ui->doubleSpinBoxA->setValue(0.0);
    ui->doubleSpinBoxP->setValue(0.0);
    ui->spinBoxIDIR->setValue(1);
    ui->spinBoxLDTYPE->hide();
    ui->spinBoxIDIR->hide();

    m_ldTypeCombo = new QComboBox(this);
    m_ldTypeCombo->setMinimumWidth(10);
    m_ldTypeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_ldTypeCombo->setMinimumContentsLength(8);
    m_ldTypeCombo->addItem(QStringLiteral("1 - 跨内横向集中力 P"), 1);
    m_ldTypeCombo->addItem(QStringLiteral("2 - 跨内集中力偶 M"), 2);
    m_ldTypeCombo->addItem(QStringLiteral("3 - 跨内轴向集中力 P"), 3);
    m_ldTypeCombo->addItem(QStringLiteral("4 - 跨内集中扭矩（二维梁不支持）"), 4);
    m_ldTypeCombo->addItem(QStringLiteral("5 - 对称双集中力 P"), 5);
    m_ldTypeCombo->addItem(QStringLiteral("6 - 全跨均布荷载 q"), 6);
    m_ldTypeCombo->addItem(QStringLiteral("7 - 局部均布荷载 q（i 端起长 A）"), 7);
    m_ldTypeCombo->addItem(QStringLiteral("8 - 三角形分布荷载（i=0 → j=q）"), 8);
    m_ldTypeCombo->addItem(QStringLiteral("9 - 三角形分布荷载（i=q → j=0）"), 9);

    m_idirCombo = new QComboBox(this);
    m_idirCombo->setMinimumWidth(10);
    m_idirCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_idirCombo->setMinimumContentsLength(8);
    m_idirCombo->addItem(QStringLiteral("1 - 平面内主方向"), 1);
    m_idirCombo->addItem(QStringLiteral("2 - 局部/全局 Y 方向"), 2);
    m_idirCombo->addItem(QStringLiteral("3 - 局部/全局 Z 方向"), 3);

    m_ldTypeNote = new QLabel(this);
    m_ldTypeNote->setWordWrap(true);
    m_ldTypeNote->setProperty("secondary", true);

    ui->formLayout->replaceWidget(ui->spinBoxLDTYPE, m_ldTypeCombo);
    ui->formLayout->replaceWidget(ui->spinBoxIDIR, m_idirCombo);
    ui->spinBoxLDTYPE->setParent(this);
    ui->spinBoxLDTYPE->hide();
    ui->spinBoxIDIR->setParent(this);
    ui->spinBoxIDIR->hide();
    ui->formLayout->addRow(m_ldTypeNote);

    m_selectionBar = new PhysicalFieldUi::BoundarySelectionBar(this);
    m_showPreviewCheckBox = new QCheckBox(QStringLiteral("显示荷载方向预览"), this);
    m_showPreviewCheckBox->setChecked(true);
    m_showPreviewCheckBox->setToolTip(
        QStringLiteral("在视图中按参考方向示意非力矩类梁荷载（力偶与扭矩不绘制箭头）。"));
    if (ui->contentLayout)
    {
        ui->contentLayout->insertWidget(0, m_selectionBar);
        const int paramsIdx = ui->contentLayout->indexOf(ui->groupBoxParams);
        ui->contentLayout->insertWidget(paramsIdx >= 0 ? paramsIdx + 1 : ui->contentLayout->count(),
                                        m_showPreviewCheckBox);
    }

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(60);
    connect(m_previewTimer, &QTimer::timeout, this, &BeamLoadPage::updateArrowPreview);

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
    connect(ui->doubleSpinBoxP, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double) { scheduleArrowPreview(); });
    connect(ui->doubleSpinBoxA, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double) { scheduleArrowPreview(); });

    connect(m_ldTypeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx)
            {
                if (idx < 0)
                    return;
                const QSignalBlocker blocker(ui->spinBoxLDTYPE);
                ui->spinBoxLDTYPE->setValue(m_ldTypeCombo->itemData(idx).toInt());
                updateLoadTypeUi();
                scheduleArrowPreview();
            });
    connect(ui->spinBoxLDTYPE, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { syncCombosFromSpinBoxes(); });

    connect(m_idirCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx)
            {
                if (idx < 0)
                    return;
                const QSignalBlocker blocker(ui->spinBoxIDIR);
                ui->spinBoxIDIR->setValue(m_idirCombo->itemData(idx).toInt());
                scheduleArrowPreview();
            });
    connect(ui->spinBoxIDIR, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { syncCombosFromSpinBoxes(); });

    syncCombosFromSpinBoxes();
    setupBatchGroupCombo();
}

BeamLoadPage::~BeamLoadPage()
{
    m_pageActive = false;
    if (m_previewTimer)
        m_previewTimer->stop();
    LoadArrowPreview::clear(previewPropId(), false);
    delete ui;
}

QString BeamLoadPage::previewPropId() const
{
    return QStringLiteral("physical.load.preview.beam.%1").arg(m_uuid);
}

QJsonObject BeamLoadPage::saveJson()
{
    return saveLoadPageState(this, {"spinBoxLDTYPE", "doubleSpinBoxA", "doubleSpinBoxP", "spinBoxIDIR"});
}

void BeamLoadPage::loadJson(const QJsonObject& data)
{
    loadLoadPageState(this, data, {"spinBoxLDTYPE", "doubleSpinBoxA", "doubleSpinBoxP", "spinBoxIDIR"});
    syncCombosFromSpinBoxes();
}

void BeamLoadPage::syncCombosFromSpinBoxes()
{
    if (m_ldTypeCombo)
    {
        const QSignalBlocker blocker(m_ldTypeCombo);
        const int idx = m_ldTypeCombo->findData(ui->spinBoxLDTYPE->value());
        if (idx >= 0)
            m_ldTypeCombo->setCurrentIndex(idx);
    }
    if (m_idirCombo)
    {
        const QSignalBlocker blocker(m_idirCombo);
        const int idx = m_idirCombo->findData(ui->spinBoxIDIR->value());
        if (idx >= 0)
            m_idirCombo->setCurrentIndex(idx);
    }
    updateLoadTypeUi();
    scheduleArrowPreview();
}

void BeamLoadPage::updateLoadTypeUi()
{
    const int ldType = ui->spinBoxLDTYPE->value();
    const bool usesA = (ldType == 1 || ldType == 2 || ldType == 3 || ldType == 4 || ldType == 5 || ldType == 7);
    ui->doubleSpinBoxA->setEnabled(usesA);
    ui->labelA->setEnabled(usesA);
    ui->labelA->setText(ldType == 7 ? QStringLiteral("分布长度 A (m)")
                                    : QStringLiteral("特征位置 A (m)"));

    if (ldType == 2 || ldType == 4)
        ui->labelP->setText(QStringLiteral("力偶/扭矩 M (N·m)"));
    else if (ldType >= 6)
        ui->labelP->setText(QStringLiteral("分布荷载 q (N/m)"));
    else
        ui->labelP->setText(QStringLiteral("集中荷载 P (N)"));

    if (m_ldTypeNote)
    {
        if (ldType == 4)
        {
            m_ldTypeNote->setText(QStringLiteral("注意：原生二维平面梁（KETYPE=21）不支持类型 4（扭矩）。"));
            StyleManager::setStatusTone(m_ldTypeNote, QStringLiteral("warn"));
        }
        else if (ldType == 6)
        {
            m_ldTypeNote->setText(QStringLiteral("全跨均布荷载无需填写特征位置 A；正值沿梁局部负横向施加。"));
            StyleManager::setStatusTone(m_ldTypeNote, QString());
        }
        else if (ldType == 8 || ldType == 9)
        {
            m_ldTypeNote->setText(QStringLiteral("全跨三角形分布荷载无需填写特征位置 A。"));
            StyleManager::setStatusTone(m_ldTypeNote, QString());
        }
        else
        {
            m_ldTypeNote->setText(QStringLiteral("A 为荷载作用点距梁单元起点 i 的距离（0 ≤ A ≤ 梁长）。"));
            StyleManager::setStatusTone(m_ldTypeNote, QString());
        }
    }
}

void BeamLoadPage::beforeLoad()
{
    m_pageActive = true;
    PickManager& pickManager = PickManager::instance();
    pickManager.updateStructure();

    const int NDIM = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const bool is2D = (NDIM == 2);

    if (m_idirCombo)
    {
        if (is2D)
        {
            const QSignalBlocker b1(m_idirCombo);
            const QSignalBlocker b2(ui->spinBoxIDIR);
            m_idirCombo->setCurrentIndex(0);
            ui->spinBoxIDIR->setValue(1);
        }
        m_idirCombo->setEnabled(!is2D);
        ui->labelIDIR->setEnabled(!is2D);
        m_idirCombo->setToolTip(is2D ? QStringLiteral("二维平面梁固定采用方向 1。") : QString());
    }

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

    updateLoadTypeUi();
    refreshSelectionSummary();
    updateArrowPreview();
}

void BeamLoadPage::beforeUnload()
{
    m_pageActive = false;
    if (m_previewTimer)
        m_previewTimer->stop();
    LoadArrowPreview::clear(previewPropId(), false);
    QObject::disconnect(&PickManager::instance(), nullptr, this, nullptr);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);
    PickManager::instance().deactivate(getPageType(), m_uuid, PickMode::Node);
}

int BeamLoadPage::ldTypeValue() const
{
    return ui->spinBoxLDTYPE->value();
}
double BeamLoadPage::aValue() const
{
    return ui->doubleSpinBoxA->value();
}
double BeamLoadPage::pValue() const
{
    return ui->doubleSpinBoxP->value();
}
int BeamLoadPage::idirValue() const
{
    return ui->spinBoxIDIR->value();
}

void BeamLoadPage::refreshSelectionSummary()
{
    if (!m_selectionBar)
        return;
    const int count = PickManager::instance().selectedNodeIds(getPageType(), m_uuid).size();
    m_selectionBar->updateCount(count, QStringLiteral("个节点"));
}

void BeamLoadPage::scheduleArrowPreview()
{
    if (m_pageActive && m_previewTimer)
        m_previewTimer->start();
}

void BeamLoadPage::updateArrowPreview()
{
    if (!m_pageActive || !m_showPreviewCheckBox || !m_showPreviewCheckBox->isChecked())
    {
        LoadArrowPreview::clear(previewPropId(), m_pageActive);
        return;
    }

    const int ldType = ldTypeValue();
    const double p = pValue();
    if (ldType == 2 || ldType == 4 || !std::isfinite(p) || std::abs(p) <= 0.0)
    {
        LoadArrowPreview::clear(previewPropId(), true);
        return;
    }

    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;
    double fx = 0.0;
    double fy = 0.0;
    double fz = 0.0;
    if (is2D)
    {
        if (ldType == 3)
            fx = p;
        else if (ldType == 6)
            fy = -p;
        else
            fy = p;
    }
    else
    {
        const int idir = idirValue();
        if (idir == 1)
            fx = p;
        else if (idir == 2)
            fy = p;
        else
            fz = p;
    }

    LoadArrowPreview::showNodeVectorPreview(
        previewPropId(), QStringLiteral("梁荷载方向预览"),
        getPageType(), m_uuid, fx, fy, fz, {235, 112, 20}, false);
}

void BeamLoadPage::setupBatchGroupCombo()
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
            &BeamLoadPage::onDimChanged, Qt::UniqueConnection);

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
                    const QVector<vtkIdType> solidIds = toVtkIds(meshSvc->pointIdsOfTag(key));
                    PickManager& pm = PickManager::instance();
                    const QVector<vtkIdType> lineIds =
                        PhysicalFieldUi::mapSolidPointIdsToLinePointIds(pm.solidGrid(), pm.lineGrid(), solidIds);
                    if (!lineIds.isEmpty())
                    {
                        pm.setPreviewPointIds(getPageType(), m_uuid, GridKind::Line, lineIds);
                        pm.setPreviewPointIds(getPageType(), m_uuid, GridKind::Solid, {});
                    }
                    else
                    {
                        pm.setPreviewPointIds(getPageType(), m_uuid, GridKind::Solid, solidIds);
                        pm.setPreviewPointIds(getPageType(), m_uuid, GridKind::Line, {});
                    }
                });
        connect(groupCombo, &CustomComboBox::dropdownClosed, this,
                [this]()
                {
                    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
                });
    }

    refreshGroupCombo();
}

void BeamLoadPage::refreshGroupCombo()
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

void BeamLoadPage::onDimChanged(int)
{
    refreshGroupCombo();
}

void BeamLoadPage::onGroupChanged(int index)
{
    if (index < 0)
        return;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;
    const MeshTagKey key = comboTagKey(ui->comboBoxGroup, index);
    const QVector<vtkIdType> solidIds = toVtkIds(meshSvc->pointIdsOfTag(key));
    PickManager& pm = PickManager::instance();
    // 优先通过 node_id 映射到线网格点索引，避免将实体网格点序号直接传入 GridKind::Line 造成错位。
    const QVector<vtkIdType> lineIds =
        PhysicalFieldUi::mapSolidPointIdsToLinePointIds(pm.solidGrid(), pm.lineGrid(), solidIds);
    if (!lineIds.isEmpty())
        pm.setSelectedPointIds(getPageType(), m_uuid, GridKind::Line, lineIds, false);
    else
        pm.setSelectedPointIds(getPageType(), m_uuid, GridKind::Solid, solidIds, false);
    pm.clearPreviewSelection(getPageType(), m_uuid, PickMode::Node);
}



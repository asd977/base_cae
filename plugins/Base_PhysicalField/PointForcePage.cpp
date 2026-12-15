#include "PointForcePage.h"
#include "BoundarySelectionFeedback.h"
#include "LoadArrowPreview.h"

#include <PublicConstants.h>
#include <PublicVariables.h>
#include <CustomComboBox.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QComboBox>
#include <QCheckBox>
#include <QDebug>
#include <QDoubleSpinBox>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include "PickManager.h"
#include "ui_PointForcePage.h"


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

PointForcePage::PointForcePage(QWidget* parent)
    : BasePage("PointForcePage"), ui(new Ui::PointForcePage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    ui->boxSelectHintLabel->setWordWrap(true);
    ui->boxSelectHintLabel->setProperty("secondary", true);

    for(auto* field:{ui->spinFx,ui->spinFy,ui->spinFz,ui->spinMx,ui->spinMy,ui->spinMz})
    {
        field->setDecimals(6);field->setRange(-1.e15,1.e15);
    }

    m_selectionBar = new PhysicalFieldUi::BoundarySelectionBar(this);
    m_showPreviewCheckBox = new QCheckBox(QStringLiteral("显示荷载方向预览"), this);
    m_showPreviewCheckBox->setChecked(true);
    m_showPreviewCheckBox->setToolTip(
        QStringLiteral("在三维视图中按集中力分量绘制方向箭头。"));

    if (ui->contentLayout)
    {
        ui->contentLayout->insertWidget(0, m_selectionBar);
        const int forceIdx = ui->contentLayout->indexOf(ui->groupBoxForce);
        ui->contentLayout->insertWidget(forceIdx >= 0 ? forceIdx + 1 : ui->contentLayout->count(),
                                        m_showPreviewCheckBox);
    }

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(60);
    connect(m_previewTimer, &QTimer::timeout, this, &PointForcePage::updateArrowPreview);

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

    const auto onForceChanged = [this](double) { scheduleArrowPreview(); };
    connect(ui->spinFx, qOverload<double>(&QDoubleSpinBox::valueChanged), this, onForceChanged);
    connect(ui->spinFy, qOverload<double>(&QDoubleSpinBox::valueChanged), this, onForceChanged);
    connect(ui->spinFz, qOverload<double>(&QDoubleSpinBox::valueChanged), this, onForceChanged);

    setupBatchGroupCombo();
}

PointForcePage::~PointForcePage()
{
    m_pageActive = false;
    LoadArrowPreview::clear(previewPropId(), false);
    delete ui;
}

QString PointForcePage::previewPropId() const
{
    return QStringLiteral("physical.load.preview.point.%1").arg(m_uuid);
}

void PointForcePage::beforeLoad()
{
    m_pageActive = true;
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

    const int NDIM = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const bool is3D = (NDIM != 2);

    ui->spinFz->setEnabled(is3D);
    ui->spinMx->setEnabled(is3D);
    ui->spinMy->setEnabled(is3D);
    ui->labelFz->setEnabled(is3D);
    ui->labelMx->setEnabled(is3D);
    ui->labelMy->setEnabled(is3D);

    ui->spinMz->setEnabled(true);
    ui->labelMz->setText(is3D ? QStringLiteral("绕 Z 轴力矩 (N·m)")
                              : QStringLiteral("面内弯矩 M (N·m)"));

    refreshSelectionSummary();
    updateArrowPreview();
}

void PointForcePage::beforeUnload()
{
    m_pageActive = false;
    if (m_previewTimer)
        m_previewTimer->stop();
    LoadArrowPreview::clear(previewPropId(), false);

    QObject::disconnect(&PickManager::instance(), nullptr, this, nullptr);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);
    PickManager::instance().deactivate(getPageType(), m_uuid, PickMode::Node);
}

double PointForcePage::fxValue() const
{
    return ui->spinFx->value();
}
double PointForcePage::fyValue() const
{
    return ui->spinFy->value();
}
double PointForcePage::fzValue() const
{
    return ui->spinFz->value();
}

double PointForcePage::mxValue() const
{
    return ui->spinMx->value();
}
double PointForcePage::myValue() const
{
    return ui->spinMy->value();
}
double PointForcePage::mzValue() const
{
    return ui->spinMz->value();
}

void PointForcePage::refreshSelectionSummary()
{
    if (!m_selectionBar)
        return;
    PickManager& pm = PickManager::instance();
    const int count = pm.selectedNodeIds(getPageType(), m_uuid).size();
    m_selectionBar->updateCount(count, QStringLiteral("个节点"));
}

void PointForcePage::scheduleArrowPreview()
{
    if (m_pageActive && m_previewTimer)
        m_previewTimer->start();
}

void PointForcePage::updateArrowPreview()
{
    if (!m_pageActive || !m_showPreviewCheckBox || !m_showPreviewCheckBox->isChecked())
    {
        LoadArrowPreview::clear(previewPropId(), m_pageActive);
        return;
    }
    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;
    LoadArrowPreview::showNodeVectorPreview(
        previewPropId(), QStringLiteral("集中力荷载方向预览"),
        getPageType(), m_uuid,
        fxValue(), fyValue(), is2D ? 0.0 : fzValue(), {235, 112, 20}, false);
}

void PointForcePage::setupBatchGroupCombo()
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
            &PointForcePage::onDimChanged, Qt::UniqueConnection);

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

void PointForcePage::refreshGroupCombo()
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

void PointForcePage::onDimChanged(int)
{
    refreshGroupCombo();
}

void PointForcePage::onGroupChanged(int index)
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



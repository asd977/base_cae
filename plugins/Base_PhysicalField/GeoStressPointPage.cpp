#include "GeoStressPointPage.h"
#include "BoundarySelectionFeedback.h"

#include <PickManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <CustomComboBox.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QComboBox>
#include <QCheckBox>
#include <QDebug>
#include <QMessageBox>
#include <QPushButton>

#include "PhySicalField.h"
#include "ui_GeoStressPointPage.h"

// VTK
#include <vtkUnstructuredGrid.h>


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

GeoStressPointPage::GeoStressPointPage(QWidget* parent)
    : BasePage("GeoStressPointPage"), ui(new Ui::GeoStressPointPage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    ui->boxSelectHintLabel->setWordWrap(true);
    ui->boxSelectHintLabel->setProperty("secondary", true);

    // 默认值
    ui->spinSx->setValue(0.0);
    ui->spinSy->setValue(0.0);
    ui->spinSz->setValue(0.0);
    ui->spinSxy->setValue(0.0);
    ui->spinSxz->setValue(0.0);
    ui->spinSyz->setValue(0.0);

    m_selectionBar = new PhysicalFieldUi::BoundarySelectionBar(this);
    if (ui->contentLayout)
        ui->contentLayout->insertWidget(0, m_selectionBar);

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
            });

    setupBatchGroupCombo();
}

GeoStressPointPage::~GeoStressPointPage()
{
    delete ui;
}

void GeoStressPointPage::beforeLoad()
{
    PickManager& pickManager = PickManager::instance();
    pickManager.updateStructure();

    m_dim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    if (m_dim != 2)
        m_dim = 3;

    applyDimensionUi(m_dim);

    QObject::disconnect(&PickManager::instance(), nullptr, this, nullptr);
    QObject::connect(&PickManager::instance(), &PickManager::nodePicked, this,
                     &GeoStressPointPage::onNodePicked, Qt::UniqueConnection);
    QObject::connect(&PickManager::instance(), &PickManager::selectionChanged, this,
                     [this](const QString& domain, const QString& uuid, PickMode mode, GridKind)
                     {
                         if (domain == getPageType() && uuid == m_uuid && mode == PickMode::Node)
                             refreshSelectionSummary();
                     });
    PhysicalFieldUi::syncPickCheckboxWithEsc(this, ui->pickEnableCheckBox, getPageType(), m_uuid);
    pickManager.activate(getPageType(), m_uuid, PickMode::Node);
    setupBatchGroupCombo();

    QObject::disconnect(ui->pickEnableCheckBox, nullptr, this, nullptr);
    connect(ui->pickEnableCheckBox, &QCheckBox::toggled, this,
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
    refreshSelectionSummary();
}

void GeoStressPointPage::beforeUnload()
{
    QObject::disconnect(&PickManager::instance(), nullptr, this, nullptr);
    PickManager::instance().setClickPickEnabled(getPageType(), m_uuid, false);
    PickManager::instance().deactivate(getPageType(), m_uuid, PickMode::Node);
}

void GeoStressPointPage::refreshSelectionSummary()
{
    if (!m_selectionBar)
        return;
    const int count = PickManager::instance().selectedNodeIds(getPageType(), m_uuid).size();
    m_selectionBar->updateCount(count, QStringLiteral("个节点"));
}

void GeoStressPointPage::applyDimensionUi(int dim)
{
    const bool is2D = (dim == 2);

    auto disableWidget = [&](QWidget* w)
    {
        w->setEnabled(!is2D);
        w->setProperty("dimDisabled", is2D);
        w->style()->unpolish(w);
        w->style()->polish(w);
        w->update();
    };

    disableWidget(ui->spinSz);
    disableWidget(ui->spinSxz);
    disableWidget(ui->spinSyz);
    disableWidget(ui->labelSz);
    disableWidget(ui->labelSxz);
    disableWidget(ui->labelSyz);
    disableWidget(ui->labelZ);
    disableWidget(ui->labelZValue);

    if (is2D)
    {
        ui->spinSz->setValue(0.0);
        ui->spinSxz->setValue(0.0);
        ui->spinSyz->setValue(0.0);
        ui->labelZValue->setText("0");
    }
}


void GeoStressPointPage::setupBatchGroupCombo()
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
            &GeoStressPointPage::onDimChanged, Qt::UniqueConnection);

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



void GeoStressPointPage::refreshGroupCombo()
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;

    const int dimFilter = ui->comboBoxDim->currentData().toInt();
    const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(dimFilter);
    const bool showDimPrefix = (dimFilter < 0);

    ui->comboBoxGroup->blockSignals(true);
    ui->comboBoxGroup->clear();
    for (const MeshTagSet& set : sets)
        ui->comboBoxGroup->addItem(boundaryDisplayText(meshSvc, set, showDimPrefix), QVariant::fromValue(set.key));
    ui->comboBoxGroup->blockSignals(false);
    PhysicalFieldUi::updateGroupControlsAvailability(ui->comboBoxGroup, ui->btnBatchAdd);
}


void GeoStressPointPage::onDimChanged(int)
{
    refreshGroupCombo();
}


void GeoStressPointPage::onGroupChanged(int index)
{
    if (index < 0)
        return;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return;
    const MeshTagKey key = comboTagKey(ui->comboBoxGroup, index);
    PickManager::instance().setSelectedPointIds(getPageType(), m_uuid, GridKind::Solid,
                                                toVtkIds(meshSvc->pointIdsOfTag(key)), false);
}


double GeoStressPointPage::sxValue() const
{
    return ui->spinSx->value();
}
double GeoStressPointPage::syValue() const
{
    return ui->spinSy->value();
}
double GeoStressPointPage::szValue() const
{
    return ui->spinSz->value();
}
double GeoStressPointPage::sxyValue() const
{
    return ui->spinSxy->value();
}
double GeoStressPointPage::sxzValue() const
{
    return ui->spinSxz->value();
}
double GeoStressPointPage::syzValue() const
{
    return ui->spinSyz->value();
}

void GeoStressPointPage::refreshPrevOwnerTitle(const QString& prevUuid)
{
    // 你说 prevUuid 没有互斥就设为 -1（或空字符串），这里都兼容
    if (prevUuid.isEmpty() || prevUuid == "-1")
    {
        ui->labelPrevOwnerValue->clear();
        return;
    }

    auto* svc = ServiceRegistry::instance().getService<PhysicalFieldService>();
    if (!svc)
    {
        ui->labelPrevOwnerValue->setText(prevUuid); // 兜底：显示 uuid
        return;
    }

    const QString title = svc->pageTitleByUuid(prevUuid);
    ui->labelPrevOwnerValue->setText(title.isEmpty() ? prevUuid : title);
}

void GeoStressPointPage::onNodePicked(const QString& domain, const QString& activeUuid, GridKind,
                                      vtkIdType, int nodeId, double x, double y, double z,
                                      const QString& prevUuid)
{
    if (domain != getPageType())
        return;
    if (activeUuid != m_uuid)
        return;

    ui->labelNodeIdValue->setText(QString::number(nodeId));
    ui->labelXValue->setText(QString::number(x, 'g', 12));
    ui->labelYValue->setText(QString::number(y, 'g', 12));

    if (m_dim == 2)
        ui->labelZValue->setText("0");
    else
        ui->labelZValue->setText(QString::number(z, 'g', 12));

    refreshPrevOwnerTitle(prevUuid);
}

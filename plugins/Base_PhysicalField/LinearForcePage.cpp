#include "LinearForcePage.h"
#include "BoundarySelectionFeedback.h"
#include "LoadArrowPreview.h"

#include <PickManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <CustomComboBox.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QComboBox>
#include <QCheckBox>
#include <QPushButton>
#include <QGridLayout>
#include <QTimer>

#include "ui_LinearForcePage.h"


namespace
{
static QString boundaryDimText(int dim)
{
    switch (dim)
    {
    case 1: return QStringLiteral("线边界");
    case 2: return QStringLiteral("面边界");
    case 0: return QStringLiteral("点边界");
    default: return QStringLiteral("边界");
    }
}

static QVector<vtkIdType> toVtkKeys(const QVector<MeshIdType>& ids)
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

static MeshTagSet findBoundarySet(MeshModuleControllerService* meshSvc, const MeshTagKey& key)
{
    if (!meshSvc || !key.isValid())
        return {};
    const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(key.dim);
    for (const MeshTagSet& set : sets)
        if (set.key == key)
            return set;
    return {};
}
}

LinearForcePage::LinearForcePage(QWidget* parent)
    : BasePage("LinearForcePage"), ui(new Ui::LinearForcePage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    ui->boxSelectHintLabel->setWordWrap(true);
    ui->boxSelectHintLabel->setProperty("secondary", true);

    PhysicalFieldUi::installLoadNumericValidator(ui->lineEditX);
    PhysicalFieldUi::installLoadNumericValidator(ui->lineEditY);
    PhysicalFieldUi::installLoadNumericValidator(ui->lineEditZ);

    m_selectionBar = new PhysicalFieldUi::BoundarySelectionBar(this);
    m_showPreviewCheckBox = new QCheckBox(QStringLiteral("显示荷载方向预览"), this);
    m_showPreviewCheckBox->setChecked(true);
    m_showPreviewCheckBox->setToolTip(
        QStringLiteral("在三维视图中按输入分量绘制线力方向箭头。"));

    if (ui->contentLayout)
    {
        ui->contentLayout->insertWidget(0, m_selectionBar);
        const int spacerIdx = ui->contentLayout->count() - 1;
        ui->contentLayout->insertWidget(qMax(1, spacerIdx), m_showPreviewCheckBox);
    }

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(60);
    connect(m_previewTimer, &QTimer::timeout, this, &LinearForcePage::updateArrowPreview);

    connect(m_selectionBar->clearButton(), &QPushButton::clicked, this,
            [this]()
            {
                PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Edge);
                PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Edge);
                refreshSelectionSummary();
                updateArrowPreview();
            });
    connect(m_showPreviewCheckBox, &QCheckBox::toggled, this,
            [this](bool) { updateArrowPreview(); });

    const auto onForceTextChanged = [this](const QString&) { scheduleArrowPreview(); };
    connect(ui->lineEditX, &QLineEdit::textChanged, this, onForceTextChanged);
    connect(ui->lineEditY, &QLineEdit::textChanged, this, onForceTextChanged);
    connect(ui->lineEditZ, &QLineEdit::textChanged, this, onForceTextChanged);

    setupBatchGroupCombo();
}

LinearForcePage::~LinearForcePage()
{
    m_pageActive = false;
    LoadArrowPreview::clear(previewPropId(), false);
    delete ui;
}

QString LinearForcePage::previewPropId() const
{
    return QStringLiteral("physical.load.preview.linear.%1").arg(m_uuid);
}

void LinearForcePage::beforeLoad()
{
    m_pageActive = true;
    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;

    PickManager& pm = PickManager::instance();
    pm.updateStructure();
    pm.activate(getPageType(), m_uuid, PickMode::Edge);

    QObject::disconnect(&pm, nullptr, this, nullptr);
    connect(&pm, &PickManager::selectionChanged, this,
            [this](const QString& domain, const QString& uuid, PickMode mode, GridKind)
            {
                if (domain == getPageType() && uuid == m_uuid && mode == PickMode::Edge)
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
                         PickManager& picker = PickManager::instance();
                         if (on)
                         {
                             picker.updateStructure();
                             picker.activate(getPageType(), m_uuid, PickMode::Edge);
                         }
                         picker.setClickPickEnabled(getPageType(), m_uuid, on);
                     });
    ui->pickEnableCheckBox->setChecked(false);
    pm.setClickPickEnabled(getPageType(), m_uuid, false);

    ui->lineEditZ->setEnabled(!is2D);
    ui->label_3->setEnabled(!is2D);
    ui->lineEditZ->setToolTip(is2D ? QStringLiteral("二维模型不使用 Z 方向线力。") : QString());

    setupBatchGroupCombo();
    refreshSelectionSummary();
    updateArrowPreview();
}

void LinearForcePage::beforeUnload()
{
    m_pageActive = false;
    if (m_previewTimer)
        m_previewTimer->stop();
    LoadArrowPreview::clear(previewPropId(), false);

    PickManager& pm = PickManager::instance();
    QObject::disconnect(&pm, nullptr, this, nullptr);
    pm.setClickPickEnabled(getPageType(), m_uuid, false);
    pm.deactivate(getPageType(), m_uuid, PickMode::Edge);
}

double LinearForcePage::fxValue() const
{
    return PhysicalFieldUi::parseLoadLineEdit(ui->lineEditX);
}

double LinearForcePage::fyValue() const
{
    return PhysicalFieldUi::parseLoadLineEdit(ui->lineEditY);
}

double LinearForcePage::fzValue() const
{
    return PhysicalFieldUi::parseLoadLineEdit(ui->lineEditZ);
}

bool LinearForcePage::hasValidInputs(QString* errorField) const
{
    bool ok = true;
    PhysicalFieldUi::parseLoadLineEdit(ui->lineEditX, &ok);
    if (!ok) { if (errorField) *errorField = QStringLiteral("X 方向线力"); return false; }
    PhysicalFieldUi::parseLoadLineEdit(ui->lineEditY, &ok);
    if (!ok) { if (errorField) *errorField = QStringLiteral("Y 方向线力"); return false; }
    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;
    if (!is2D)
    {
        PhysicalFieldUi::parseLoadLineEdit(ui->lineEditZ, &ok);
        if (!ok) { if (errorField) *errorField = QStringLiteral("Z 方向线力"); return false; }
    }
    return true;
}

void LinearForcePage::refreshSelectionSummary()
{
    if (!m_selectionBar)
        return;
    PickManager& pm = PickManager::instance();
    const int count = pm.getIdList(getPageType(), m_uuid, PickMode::Edge, GridKind::Solid).size() +
                      pm.getIdList(getPageType(), m_uuid, PickMode::Edge, GridKind::Line).size();
    m_selectionBar->updateCount(count, QStringLiteral("条网格边"));
}

void LinearForcePage::scheduleArrowPreview()
{
    if (m_pageActive && m_previewTimer)
        m_previewTimer->start();
}

void LinearForcePage::updateArrowPreview()
{
    if (!m_pageActive || !m_showPreviewCheckBox || !m_showPreviewCheckBox->isChecked())
    {
        LoadArrowPreview::clear(previewPropId(), m_pageActive);
        return;
    }
    const bool is2D = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;
    LoadArrowPreview::showBoundaryVectorPreview(
        previewPropId(), QStringLiteral("线力荷载方向预览"),
        getPageType(), m_uuid, PickMode::Edge,
        fxValue(), fyValue(), is2D ? 0.0 : fzValue(), {235, 112, 20});
}

void LinearForcePage::setupBatchGroupCombo()
{
    ui->comboBoxDim->blockSignals(true);
    ui->comboBoxDim->clear();
    ui->comboBoxDim->addItem(QStringLiteral("线边界"), 1);
    ui->comboBoxDim->setCurrentIndex(0);
    ui->comboBoxDim->setEnabled(false);
    ui->comboBoxDim->blockSignals(false);
    QObject::disconnect(ui->comboBoxDim, nullptr, this, nullptr);
    QObject::disconnect(ui->comboBoxGroup, nullptr, this, nullptr);
    connect(ui->comboBoxDim, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &LinearForcePage::onDimChanged, Qt::UniqueConnection);
    auto* batchAddBtn = ui->btnBatchAdd;
    QObject::disconnect(batchAddBtn, nullptr, this, nullptr);
    connect(batchAddBtn, &QPushButton::clicked, this,
            [this]() { onGroupChanged(ui->comboBoxGroup->currentIndex()); });
    if (auto* groupCombo = qobject_cast<CustomComboBox*>(ui->comboBoxGroup))
    {
        QObject::disconnect(groupCombo, nullptr, this, nullptr);
        connect(groupCombo, &CustomComboBox::itemHovered, this,
                [this](const int& row)
                {
                    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
                    if (!meshSvc || row < 0) return;
                    const MeshTagSet set = findBoundarySet(meshSvc, comboTagKey(ui->comboBoxGroup, row));
                    if (set.key.dim == 1)
                        PickManager::instance().setPreviewEdgeKeys(getPageType(), m_uuid, GridKind::Solid, toVtkKeys(set.edgeKeys));
                });
        connect(groupCombo, &CustomComboBox::dropdownClosed, this,
                [this]()
                {
                    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Edge);
                });
    }
    refreshGroupCombo();
}

void LinearForcePage::refreshGroupCombo()
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    ui->comboBoxGroup->blockSignals(true);
    ui->comboBoxGroup->clear();
    if (meshSvc)
    {
        const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(1);
        for (const MeshTagSet& set : sets)
        {
            if (set.edgeKeys.isEmpty()) continue;
            ui->comboBoxGroup->addItem(boundaryDisplayText(meshSvc, set, false), QVariant::fromValue(set.key));
        }
    }
    ui->comboBoxGroup->blockSignals(false);
    PhysicalFieldUi::updateGroupControlsAvailability(ui->comboBoxGroup, ui->btnBatchAdd);
}

void LinearForcePage::onDimChanged(int)
{
    refreshGroupCombo();
}

void LinearForcePage::onGroupChanged(int index)
{
    if (index < 0) return;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc) return;
    const MeshTagSet set = findBoundarySet(meshSvc, comboTagKey(ui->comboBoxGroup, index));
    PickManager::instance().setSelectedEdgeKeys(getPageType(), m_uuid, GridKind::Solid, toVtkKeys(set.edgeKeys), false);
    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, PickMode::Edge);
}



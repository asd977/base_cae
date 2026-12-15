#include "FaceLoadPage.h"
#include "BoundarySelectionFeedback.h"
#include "LoadArrowPreview.h"

#include <CustomComboBox.h>
#include <ServiceRegistry.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QComboBox>
#include <QCheckBox>
#include <QDebug>
#include <QDoubleSpinBox>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

#include "PickManager.h"
#include "ui_FaceLoadPage.h"
#include "vtkPointData.h"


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

FaceLoadPage::FaceLoadPage(QWidget* parent) : BasePage("FaceLoadPage"), ui(new Ui::FaceLoadPage)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    ui->boxSelectHintLabel->setWordWrap(true);
    ui->boxSelectHintLabel->setProperty("secondary", true);

    PhysicalFieldUi::installLoadNumericValidator(ui->lineEditX);
    PhysicalFieldUi::installLoadNumericValidator(ui->lineEditY);
    PhysicalFieldUi::installLoadNumericValidator(ui->lineEditZ);

    m_selectionBar = new PhysicalFieldUi::BoundarySelectionBar(this);
    m_wholeFaceCheckBox = new QCheckBox(QStringLiteral("点选整面"), this);
    m_wholeFaceCheckBox->setChecked(true);
    m_wholeFaceCheckBox->setToolTip(
        QStringLiteral("开启点选后，单击一个小网格面会自动扩展选择连续共面的整片表面；框选不受影响。"));
    m_showPreviewCheckBox = new QCheckBox(QStringLiteral("显示荷载方向预览"), this);
    m_showPreviewCheckBox->setChecked(true);
    m_showPreviewCheckBox->setToolTip(
        QStringLiteral("在三维视图中按输入分量绘制面力方向箭头，便于核对正负方向。"));

    if (ui->contentLayout)
    {
        ui->contentLayout->insertWidget(0, m_selectionBar);
        const int pickIdx = ui->contentLayout->indexOf(ui->pickEnableCheckBox);
        ui->contentLayout->insertWidget(pickIdx >= 0 ? pickIdx + 1 : 3, m_wholeFaceCheckBox);
        ui->contentLayout->addWidget(m_showPreviewCheckBox);
    }

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(60);
    connect(m_previewTimer, &QTimer::timeout, this, &FaceLoadPage::updateArrowPreview);

    connect(m_selectionBar->clearButton(), &QPushButton::clicked, this,
            [this]()
            {
                const PickMode mode = currentPickMode();
                PickManager::instance().clearSelection(getPageType(), m_uuid, mode);
                PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, mode);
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

FaceLoadPage::~FaceLoadPage()
{
    m_pageActive = false;
    LoadArrowPreview::clear(previewPropId(), false);
    delete ui;
}

PickMode FaceLoadPage::currentPickMode() const
{
    return PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2
               ? PickMode::Edge
               : PickMode::Face;
}

QString FaceLoadPage::previewPropId() const
{
    return QStringLiteral("physical.load.preview.face.%1").arg(m_uuid);
}

void FaceLoadPage::beforeLoad()
{
    m_pageActive = true;
    const PickMode mode = currentPickMode();
    const bool is2D = (mode == PickMode::Edge);

    PickManager& pm = PickManager::instance();
    pm.updateStructure();
    pm.activate(getPageType(), m_uuid, mode);

    QObject::disconnect(&pm, nullptr, this, nullptr);
    connect(&pm, &PickManager::facePicked, this, &FaceLoadPage::onFacePicked, Qt::UniqueConnection);
    connect(&pm, &PickManager::selectionChanged, this,
            [this](const QString& domain, const QString& uuid, PickMode changedMode, GridKind)
            {
                if (domain == getPageType() && uuid == m_uuid && changedMode == currentPickMode())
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
                             picker.activate(getPageType(), m_uuid, currentPickMode());
                         }
                         picker.setClickPickEnabled(getPageType(), m_uuid, on);
                     });
    ui->pickEnableCheckBox->setChecked(false);
    pm.setClickPickEnabled(getPageType(), m_uuid, false);

    if (m_wholeFaceCheckBox)
        m_wholeFaceCheckBox->setVisible(!is2D);
    ui->lineEditZ->setEnabled(!is2D);
    ui->labelFz->setEnabled(!is2D);
    ui->lineEditZ->setToolTip(is2D ? QStringLiteral("二维模型不使用 Z 方向面力。") : QString());

    setupBatchGroupCombo();
    refreshSelectionSummary();
    updateArrowPreview();
}

void FaceLoadPage::beforeUnload()
{
    m_pageActive = false;
    if (m_previewTimer)
        m_previewTimer->stop();
    LoadArrowPreview::clear(previewPropId(), false);

    PickManager& pm = PickManager::instance();
    QObject::disconnect(&pm, nullptr, this, nullptr);
    pm.setClickPickEnabled(getPageType(), m_uuid, false);
    pm.deactivate(getPageType(), m_uuid, currentPickMode());
}

double FaceLoadPage::fxValue() const
{
    return PhysicalFieldUi::parseLoadLineEdit(ui->lineEditX);
}
double FaceLoadPage::fyValue() const
{
    return PhysicalFieldUi::parseLoadLineEdit(ui->lineEditY);
}
double FaceLoadPage::fzValue() const
{
    return PhysicalFieldUi::parseLoadLineEdit(ui->lineEditZ);
}

bool FaceLoadPage::hasValidInputs(QString* errorField) const
{
    bool ok = true;
    PhysicalFieldUi::parseLoadLineEdit(ui->lineEditX, &ok);
    if (!ok) { if (errorField) *errorField = QStringLiteral("X 方向面力"); return false; }
    PhysicalFieldUi::parseLoadLineEdit(ui->lineEditY, &ok);
    if (!ok) { if (errorField) *errorField = QStringLiteral("Y 方向面力"); return false; }
    if (currentPickMode() == PickMode::Face)
    {
        PhysicalFieldUi::parseLoadLineEdit(ui->lineEditZ, &ok);
        if (!ok) { if (errorField) *errorField = QStringLiteral("Z 方向面力"); return false; }
    }
    return true;
}

void FaceLoadPage::onFacePicked(const QString& domain, const QString& activeUuid, GridKind kind,
                                vtkIdType faceKey, bool selected)
{
    if (!m_pageActive || domain != getPageType() || activeUuid != m_uuid || kind != GridKind::Solid ||
        currentPickMode() != PickMode::Face || !m_wholeFaceCheckBox || !m_wholeFaceCheckBox->isChecked())
        return;

    PickManager& pm = PickManager::instance();
    const QVector<vtkIdType> patch = pm.connectedVisibleFacePatch(faceKey, 5.0);
    if (patch.size() <= 1)
    {
        refreshSelectionSummary();
        scheduleArrowPreview();
        return;
    }

    QSet<vtkIdType> selectedKeys;
    const QVector<vtkIdType> current = pm.getIdList(getPageType(), m_uuid, PickMode::Face, GridKind::Solid);
    for (vtkIdType key : current)
        selectedKeys.insert(key);
    for (vtkIdType key : patch)
    {
        if (selected)
            selectedKeys.insert(key);
        else
            selectedKeys.remove(key);
    }

    QVector<vtkIdType> keys = selectedKeys.values().toVector();
    std::sort(keys.begin(), keys.end());
    pm.setSelectedFaceKeys(getPageType(), m_uuid, GridKind::Solid, keys, true);
}

void FaceLoadPage::refreshSelectionSummary()
{
    if (!m_selectionBar)
        return;
    const PickMode mode = currentPickMode();
    PickManager& pm = PickManager::instance();
    const int count = pm.getIdList(getPageType(), m_uuid, mode, GridKind::Solid).size() +
                      pm.getIdList(getPageType(), m_uuid, mode, GridKind::Line).size();
    m_selectionBar->updateCount(
        count, mode == PickMode::Face ? QStringLiteral("个网格面") : QStringLiteral("条网格边"));
}

void FaceLoadPage::scheduleArrowPreview()
{
    if (m_pageActive && m_previewTimer)
        m_previewTimer->start();
}

void FaceLoadPage::updateArrowPreview()
{
    if (!m_pageActive || !m_showPreviewCheckBox || !m_showPreviewCheckBox->isChecked())
    {
        LoadArrowPreview::clear(previewPropId(), m_pageActive);
        return;
    }
    const PickMode mode = currentPickMode();
    const double fz = (mode == PickMode::Face) ? fzValue() : 0.0;
    LoadArrowPreview::showBoundaryVectorPreview(
        previewPropId(), QStringLiteral("面力荷载方向预览"),
        getPageType(), m_uuid, mode, fxValue(), fyValue(), fz, {235, 112, 20});
}

void FaceLoadPage::setupBatchGroupCombo()
{
    const bool is2D = (currentPickMode() == PickMode::Edge);
    ui->comboBoxDim->blockSignals(true);
    ui->comboBoxDim->clear();
    if (is2D)
        ui->comboBoxDim->addItem(QStringLiteral("线边界（二维）"), 1);
    else
        ui->comboBoxDim->addItem(QStringLiteral("面边界（三维）"), 2);
    ui->comboBoxDim->setCurrentIndex(0);
    ui->comboBoxDim->setEnabled(false);
    ui->comboBoxDim->blockSignals(false);

    QObject::disconnect(ui->comboBoxDim, nullptr, this, nullptr);
    QObject::disconnect(ui->comboBoxGroup, nullptr, this, nullptr);
    connect(ui->comboBoxDim, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &FaceLoadPage::onDimChanged, Qt::UniqueConnection);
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
                    if (currentPickMode() == PickMode::Edge)
                        PickManager::instance().setPreviewEdgeKeys(getPageType(), m_uuid, GridKind::Solid, toVtkKeys(set.edgeKeys));
                    else
                        PickManager::instance().setPreviewFaceKeys(getPageType(), m_uuid, GridKind::Solid, toVtkKeys(set.faceKeys));
                });
        connect(groupCombo, &CustomComboBox::dropdownClosed, this,
                [this]()
                {
                    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, currentPickMode());
                });
    }
    refreshGroupCombo();
}

void FaceLoadPage::refreshGroupCombo()
{
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    ui->comboBoxGroup->blockSignals(true);
    ui->comboBoxGroup->clear();
    if (meshSvc)
    {
        const int dimFilter = (currentPickMode() == PickMode::Edge) ? 1 : 2;
        const QVector<MeshTagSet> sets = meshSvc->boundaryTagSets(dimFilter);
        for (const MeshTagSet& set : sets)
        {
            if (dimFilter == 1 && set.edgeKeys.isEmpty()) continue;
            if (dimFilter == 2 && set.faceKeys.isEmpty()) continue;
            ui->comboBoxGroup->addItem(boundaryDisplayText(meshSvc, set, false), QVariant::fromValue(set.key));
        }
    }
    ui->comboBoxGroup->blockSignals(false);
    PhysicalFieldUi::updateGroupControlsAvailability(ui->comboBoxGroup, ui->btnBatchAdd);
}

void FaceLoadPage::onDimChanged(int)
{
    refreshGroupCombo();
}

void FaceLoadPage::onGroupChanged(int index)
{
    if (index < 0) return;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc) return;
    const MeshTagSet set = findBoundarySet(meshSvc, comboTagKey(ui->comboBoxGroup, index));
    if (currentPickMode() == PickMode::Edge)
        PickManager::instance().setSelectedEdgeKeys(getPageType(), m_uuid, GridKind::Solid, toVtkKeys(set.edgeKeys), false);
    else
        PickManager::instance().setSelectedFaceKeys(getPageType(), m_uuid, GridKind::Solid, toVtkKeys(set.faceKeys), false);
    PickManager::instance().clearPreviewSelection(getPageType(), m_uuid, currentPickMode());
}



#include "EarthRockfillDamDialog.h"
#include "TemplateDialogHelpers.h"

#include "../core/CadBody.h"
#include "../core/CadDocument.h"
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <PublicConstants.h>
#include <ServiceRegistry.h>
#include <services/VisualWidgetService.h>

#include <QDoubleValidator>
#include <QFrame>
#include <QIntValidator>
#include <QJsonObject>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace TemplateDialogHelpers;

EarthRockfillDamDialog::EarthRockfillDamDialog(QWidget* parent)
    : BasePage(PublicConstants::kPagePreprocessEarthRockfillDam)
{
    Q_UNUSED(parent);
    initUi();
}

void EarthRockfillDamDialog::initUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(4);

    auto* pageHeaderLabel = new QLabel(QStringLiteral("土石坝参数模板"), this);
    pageHeaderLabel->setObjectName(QStringLiteral("pageHeaderLabel"));
    mainLayout->addWidget(pageHeaderLabel);

    auto* contentLayout = new QVBoxLayout();
    contentLayout->setObjectName(QStringLiteral("contentLayout"));
    contentLayout->setContentsMargins(8, 6, 8, 8);
    contentLayout->setSpacing(8);
    mainLayout->addLayout(contentLayout);

    auto* positiveValidator = new QDoubleValidator(0.01, 1.0e9, 3, this);
    auto* nonNegativeValidator = new QDoubleValidator(0.0, 1.0e9, 3, this);
    auto* slopeRatioValidator = new QDoubleValidator(0.2, 10.0, 3, this);
    auto* drainRatioValidator = new QDoubleValidator(0.10, 0.45, 3, this);
    auto* coordValidator = new QDoubleValidator(-1.0e9, 1.0e9, 3, this);

    // 1. Live 2D schematic preview at top
    diagramLabel = new QLabel(this);
    diagramLabel->setAlignment(Qt::AlignCenter);
    diagramLabel->setMinimumHeight(148);
    diagramLabel->setMaximumHeight(168);
    diagramLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    diagramLabel->setFrameShape(QFrame::StyledPanel);

    // 2. Clean main card
    auto* mainGroup = new QGroupBox(QStringLiteral("快速配置"), this);
    m_mainForm = new QFormLayout(mainGroup);
    m_mainForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_mainForm->setContentsMargins(8, 8, 8, 8);
    m_mainForm->setSpacing(6);

    m_damTypeCombo = new QComboBox(mainGroup);
    m_damTypeCombo->setObjectName(QStringLiteral("earthDamTypeCombo"));
    m_damTypeCombo->addItem(QStringLiteral("心墙土石坝"), static_cast<int>(EarthDamType::CoreWall));
    m_damTypeCombo->addItem(QStringLiteral("混凝土面板堆石坝"), static_cast<int>(EarthDamType::ConcreteFace));
    m_damTypeCombo->addItem(QStringLiteral("均质土石坝（排水棱体）"), static_cast<int>(EarthDamType::Homogeneous));

    hEdit = makeLineEdit(QStringLiteral("90"), positiveValidator, mainGroup);
    crestEdit = makeLineEdit(QStringLiteral("14"), positiveValidator, mainGroup);
    upRatioEdit = makeLineEdit(QStringLiteral("2.0"), slopeRatioValidator, mainGroup);
    downRatioEdit = makeLineEdit(QStringLiteral("1.7"), slopeRatioValidator, mainGroup);
    lenEdit = makeLineEdit(QStringLiteral("220"), positiveValidator, mainGroup);
    layerEdit = makeLineEdit(QStringLiteral("6"), new QIntValidator(1, 200, this), mainGroup);
    m_enableFoundation = new QCheckBox(QStringLiteral("含坝基 / 覆盖层"), mainGroup);
    m_enableCutoffWall = new QCheckBox(QStringLiteral("含地基防渗墙"), mainGroup);

    m_mainForm->addRow(QStringLiteral("坝型"), m_damTypeCombo);
    m_mainForm->addRow(QStringLiteral("坝高 (m)"), hEdit);
    m_mainForm->addRow(QStringLiteral("坝顶宽度 (m)"), crestEdit);
    m_mainForm->addRow(QStringLiteral("上游坡比 (1:m)"), upRatioEdit);
    m_mainForm->addRow(QStringLiteral("下游坡比 (1:m)"), downRatioEdit);
    m_mainForm->addRow(QStringLiteral("坝轴长度 (m)"), lenEdit);
    m_mainForm->addRow(QStringLiteral("填筑层数"), layerEdit);
    m_mainForm->addRow(m_enableFoundation);
    m_mainForm->addRow(m_enableCutoffWall);

    // 3. Collapsed advanced & zone dimensions
    m_advancedGroup = createCollapsibleGroup(QStringLiteral("高级与分区尺寸"), this, m_advancedForm, false);
    m_advancedGroup->setObjectName(QStringLiteral("earthDamAdvancedGroup"));
    m_advancedGroup->setToolTip(QStringLiteral("勾选仅展开分区防渗与地基细部尺寸，不影响已有参数生效。"));

    m_autoFitCheck = new QCheckBox(QStringLiteral("随主尺寸自动匹配"), m_advancedGroup);
    m_autoFitCheck->setChecked(true);

    coreWidthEdit = makeLineEdit(QStringLiteral("5"), positiveValidator, m_advancedGroup);
    coreBottomEdit = makeLineEdit(QStringLiteral("24"), positiveValidator, m_advancedGroup);
    coreBottomEdit->setObjectName(QStringLiteral("coreBottomEdit"));
    filterWidthEdit = makeLineEdit(QStringLiteral("2.5"), positiveValidator, m_advancedGroup);
    filterWidthEdit->setObjectName(QStringLiteral("filterWidthEdit"));
    coreOffsetEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_advancedGroup);
    coreOffsetEdit->setObjectName(QStringLiteral("coreOffsetEdit"));
    faceSlabThickEdit = makeLineEdit(QStringLiteral("1.5"), positiveValidator, m_advancedGroup);
    cushionWidthEdit = makeLineEdit(QStringLiteral("5"), positiveValidator, m_advancedGroup);
    drainHeightRatioEdit = makeLineEdit(QStringLiteral("0.25"), drainRatioValidator, m_advancedGroup);
    m_foundDepthEdit = makeLineEdit(QStringLiteral("30"), positiveValidator, m_advancedGroup);
    m_foundExtendEdit = makeLineEdit(QStringLiteral("40"), nonNegativeValidator, m_advancedGroup);
    m_cutoffThickEdit = makeLineEdit(QStringLiteral("1.5"), positiveValidator, m_advancedGroup);
    m_cutoffDepthEdit = makeLineEdit(QStringLiteral("22"), positiveValidator, m_advancedGroup);

    m_advancedForm->addRow(m_autoFitCheck);
    m_advancedForm->addRow(QStringLiteral("心墙顶宽 (m)"), coreWidthEdit);
    m_advancedForm->addRow(QStringLiteral("心墙底宽 (m)"), coreBottomEdit);
    m_advancedForm->addRow(QStringLiteral("反滤层宽 (m)"), filterWidthEdit);
    m_advancedForm->addRow(QStringLiteral("心墙偏心 (m)"), coreOffsetEdit);
    m_advancedForm->addRow(QStringLiteral("面板厚度 (m)"), faceSlabThickEdit);
    m_advancedForm->addRow(QStringLiteral("垫层过渡宽 (m)"), cushionWidthEdit);
    m_advancedForm->addRow(QStringLiteral("排水棱体高比"), drainHeightRatioEdit);
    m_advancedForm->addRow(QStringLiteral("地基深度 (m)"), m_foundDepthEdit);
    m_advancedForm->addRow(QStringLiteral("地基外延 (m)"), m_foundExtendEdit);
    m_advancedForm->addRow(QStringLiteral("防渗墙厚 (m)"), m_cutoffThickEdit);
    m_advancedForm->addRow(QStringLiteral("防渗墙深 (m)"), m_cutoffDepthEdit);

    // 4. Collapsed valley linking (auto-hidden when no other geometry exists)
    m_geoGroup = createCollapsibleGroup(QStringLiteral("河谷地形贴合联动"), this, m_geoForm, false);
    m_geologyCombo = new QComboBox(m_geoGroup);
    m_posXEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_geoGroup);
    m_posYEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_geoGroup);
    m_posZEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_geoGroup);

    m_geoForm->addRow(QStringLiteral("目标地质体"), m_geologyCombo);
    m_geoForm->addRow(QStringLiteral("定位 X (m)"), m_posXEdit);
    m_geoForm->addRow(QStringLiteral("定位 Y (m)"), m_posYEdit);
    m_geoForm->addRow(QStringLiteral("定位 Z (m)"), m_posZEdit);

    // 5. Primary apply button
    auto* generateButton = new QPushButton(QStringLiteral("生成土石坝"), this);

    contentLayout->addWidget(diagramLabel);
    contentLayout->addWidget(mainGroup);
    contentLayout->addWidget(m_advancedGroup);
    contentLayout->addWidget(m_geoGroup);
    contentLayout->addWidget(generateButton);
    contentLayout->addStretch(1);

    connect(m_damTypeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &EarthRockfillDamDialog::updateConditionalFields);
    connect(m_enableFoundation, &QCheckBox::toggled, this, &EarthRockfillDamDialog::updateConditionalFields);
    connect(m_enableCutoffWall, &QCheckBox::toggled, this, &EarthRockfillDamDialog::updateConditionalFields);
    connect(m_geoGroup, &QGroupBox::toggled, this, &EarthRockfillDamDialog::onLinkGeologyToggled);
    connect(m_geologyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_geoGroup && m_geoGroup->isChecked())
            applyTargetGeologyDefaults();
    });
    connect(m_autoFitCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            syncAutoDerivedFields();
        updateDiagram();
    });
    connect(generateButton, &QPushButton::clicked, this, &EarthRockfillDamDialog::onGenerateClicked);

    for (auto* edit : {hEdit, crestEdit, upRatioEdit, downRatioEdit, lenEdit, layerEdit})
    {
        connect(edit, &QLineEdit::textEdited, this, [this]() {
            if (m_autoFitCheck && m_autoFitCheck->isChecked())
                syncAutoDerivedFields();
            updateDiagram();
        });
    }
    for (auto* edit : {coreWidthEdit, coreBottomEdit, filterWidthEdit, coreOffsetEdit,
                       faceSlabThickEdit, cushionWidthEdit, drainHeightRatioEdit,
                       m_foundDepthEdit, m_foundExtendEdit, m_cutoffThickEdit, m_cutoffDepthEdit})
    {
        connect(edit, &QLineEdit::textEdited, this, [this]() {
            if (m_autoFitCheck && m_autoFitCheck->isChecked())
            {
                const QSignalBlocker b(m_autoFitCheck);
                m_autoFitCheck->setChecked(false);
            }
            updateDiagram();
        });
    }

    refreshGeologyCombo();
    updateConditionalFields();
}

void EarthRockfillDamDialog::applyPreset(int index)
{
    EarthDamType type = EarthDamType::CoreWall;
    double H = 90.0, Bt = 14.0, upR = 2.0, dnR = 1.7, L = 220.0;
    int N = 6;
    bool found = false, cutoff = false;

    switch (index)
    {
    case 1: // 心墙坝 + 地基防渗墙
        type = EarthDamType::CoreWall;
        H = 90.0; Bt = 14.0; upR = 2.0; dnR = 1.7; L = 220.0; N = 6;
        found = true; cutoff = true;
        break;
    case 2: // 混凝土面板堆石坝（CFRD）
        type = EarthDamType::ConcreteFace;
        H = 100.0; Bt = 12.0; upR = 1.4; dnR = 1.4; L = 240.0; N = 6;
        found = true; cutoff = true;
        break;
    case 3: // 均质土坝（排水棱体）
        type = EarthDamType::Homogeneous;
        H = 40.0; Bt = 8.0; upR = 2.5; dnR = 2.2; L = 160.0; N = 4;
        found = false; cutoff = false;
        break;
    case 0:
    default: // 粘土心墙堆石坝
        type = EarthDamType::CoreWall;
        H = 90.0; Bt = 14.0; upR = 2.0; dnR = 1.7; L = 220.0; N = 6;
        found = false; cutoff = false;
        break;
    }

    {
        const QSignalBlocker b1(m_damTypeCombo);
        const QSignalBlocker b2(m_enableFoundation);
        const QSignalBlocker b3(m_enableCutoffWall);
        const QSignalBlocker b4(m_autoFitCheck);
        m_damTypeCombo->setCurrentIndex(m_damTypeCombo->findData(static_cast<int>(type)));
        m_enableFoundation->setChecked(found);
        m_enableCutoffWall->setChecked(cutoff);
        m_autoFitCheck->setChecked(true);
    }

    hEdit->setText(formatCleanNumber(H));
    crestEdit->setText(formatCleanNumber(Bt));
    upRatioEdit->setText(formatCleanNumber(upR));
    downRatioEdit->setText(formatCleanNumber(dnR));
    lenEdit->setText(formatCleanNumber(L));
    layerEdit->setText(QString::number(N));
    coreOffsetEdit->setText(QStringLiteral("0"));
    drainHeightRatioEdit->setText(QStringLiteral("0.25"));

    syncAutoDerivedFields();
    updateConditionalFields();
}

void EarthRockfillDamDialog::syncAutoDerivedFields()
{
    const double H = qMax(5.0, hEdit->text().toDouble());
    const double Bt = qMax(2.0, crestEdit->text().toDouble());
    const double upW = H * qMax(0.2, upRatioEdit->text().toDouble());
    const double dnW = H * qMax(0.2, downRatioEdit->text().toDouble());
    const double baseW = upW + Bt + dnW;

    // Guarantee coreTop + 2 * filter < Bt strictly with comfortable shell shoulders
    const double filter = std::clamp(Bt * 0.16, 0.5, 4.0);
    const double coreTop = std::clamp(Bt * 0.36, 1.0, qMax(1.0, Bt - 2.0 * filter - 1.0));
    const double coreBot = std::clamp(H * 0.28, coreTop + 1.0, qMax(coreTop + 1.0, baseW * 0.40));

    coreWidthEdit->setText(formatCleanNumber(coreTop, 1));
    coreBottomEdit->setText(formatCleanNumber(coreBot, 1));
    filterWidthEdit->setText(formatCleanNumber(filter, 1));
    faceSlabThickEdit->setText(formatCleanNumber(std::clamp(H * 0.015, 0.5, Bt * 0.25), 2));
    cushionWidthEdit->setText(formatCleanNumber(std::clamp(Bt * 0.35, 1.5, Bt * 0.45), 1));
    const double fDepth = std::round(qMax(10.0, H * 0.35));
    m_foundDepthEdit->setText(formatCleanNumber(fDepth, 1));
    m_foundExtendEdit->setText(formatCleanNumber(std::round(qMax(15.0, H * 0.45)), 1));
    m_cutoffThickEdit->setText(formatCleanNumber(std::clamp(H * 0.015, 0.8, 2.5), 2));
    m_cutoffDepthEdit->setText(formatCleanNumber(std::round(fDepth * 0.72), 1));
}

EarthRockfillDamParams EarthRockfillDamDialog::collectParams() const
{
    EarthRockfillDamParams p;
    p.damType = static_cast<EarthDamType>(m_damTypeCombo ? m_damTypeCombo->currentData().toInt() : 0);
    p.height = hEdit->text().toDouble();
    p.crestWidth = crestEdit->text().toDouble();
    p.upWidth = p.height * upRatioEdit->text().toDouble();
    p.downWidth = p.height * downRatioEdit->text().toDouble();
    p.length = lenEdit->text().toDouble();
    p.layerCount = qMax(1, layerEdit->text().toInt());
    p.coreTop = coreWidthEdit->text().toDouble();
    p.coreBottom = coreBottomEdit->text().toDouble();
    p.filterWidth = filterWidthEdit->text().toDouble();
    p.coreOffset = coreOffsetEdit->text().toDouble();
    p.faceSlabThick = faceSlabThickEdit->text().toDouble();
    p.cushionWidth = cushionWidthEdit->text().toDouble();
    p.drainHeightRatio = drainHeightRatioEdit->text().toDouble();
    p.enableFoundation = m_enableFoundation && m_enableFoundation->isChecked();
    p.foundationDepth = m_foundDepthEdit->text().toDouble();
    p.foundationExtend = m_foundExtendEdit->text().toDouble();
    p.enableCutoffWall = p.enableFoundation && m_enableCutoffWall && m_enableCutoffWall->isChecked();
    p.cutoffThickness = m_cutoffThickEdit->text().toDouble();
    p.cutoffDepth = m_cutoffDepthEdit->text().toDouble();
    return p;
}

void EarthRockfillDamDialog::updateConditionalFields()
{
    const auto damType = static_cast<EarthDamType>(m_damTypeCombo ? m_damTypeCombo->currentData().toInt() : 0);
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const bool hasFound = !linked && m_enableFoundation && m_enableFoundation->isChecked();
    const bool hasCutoff = hasFound && m_enableCutoffWall && m_enableCutoffWall->isChecked();

    if (m_mainForm)
    {
        m_mainForm->setRowVisible(m_damTypeCombo, !linked);
        m_mainForm->setRowVisible(layerEdit, !linked);
        m_mainForm->setRowVisible(m_enableFoundation, !linked);
        m_mainForm->setRowVisible(m_enableCutoffWall, hasFound);
    }
    if (m_advancedGroup)
        m_advancedGroup->setVisible(!linked);
    if (m_advancedForm)
    {
        const bool isCore = (damType == EarthDamType::CoreWall);
        const bool isFace = (damType == EarthDamType::ConcreteFace);
        const bool isHomo = (damType == EarthDamType::Homogeneous);
        m_advancedForm->setRowVisible(coreWidthEdit, isCore);
        m_advancedForm->setRowVisible(coreBottomEdit, isCore);
        m_advancedForm->setRowVisible(filterWidthEdit, isCore);
        m_advancedForm->setRowVisible(coreOffsetEdit, isCore);
        m_advancedForm->setRowVisible(faceSlabThickEdit, isFace);
        m_advancedForm->setRowVisible(cushionWidthEdit, isFace);
        m_advancedForm->setRowVisible(drainHeightRatioEdit, isHomo);
        m_advancedForm->setRowVisible(m_foundDepthEdit, hasFound);
        m_advancedForm->setRowVisible(m_foundExtendEdit, hasFound);
        m_advancedForm->setRowVisible(m_cutoffThickEdit, hasCutoff);
        m_advancedForm->setRowVisible(m_cutoffDepthEdit, hasCutoff);
    }
    updateDiagram();
}

QJsonObject EarthRockfillDamDialog::saveJson()
{
    QJsonObject object = collectParams().toJson();
    object[QStringLiteral("linkGeology")] = m_geoGroup ? m_geoGroup->isChecked() : false;
    object[QStringLiteral("targetGeology")] = m_geologyCombo ? m_geologyCombo->currentData().toString() : QString();
    object[QStringLiteral("posX")] = m_posXEdit ? m_posXEdit->text().toDouble() : 0.0;
    object[QStringLiteral("posY")] = m_posYEdit ? m_posYEdit->text().toDouble() : 0.0;
    object[QStringLiteral("posZ")] = m_posZEdit ? m_posZEdit->text().toDouble() : 0.0;
    return object;
}

void EarthRockfillDamDialog::loadJson(const QJsonObject& object)
{
    const EarthRockfillDamParams p = EarthRockfillDamParams::fromJson(object);
    const double safeH = qMax(0.01, p.height);
    {
        const QSignalBlocker b1(m_damTypeCombo);
        const QSignalBlocker b2(m_enableFoundation);
        const QSignalBlocker b3(m_enableCutoffWall);
        const QSignalBlocker b4(m_autoFitCheck);
        const int idx = m_damTypeCombo->findData(static_cast<int>(p.damType));
        if (idx >= 0)
            m_damTypeCombo->setCurrentIndex(idx);
        m_enableFoundation->setChecked(p.enableFoundation);
        m_enableCutoffWall->setChecked(p.enableCutoffWall);
        m_autoFitCheck->setChecked(false);
    }

    hEdit->setText(formatCleanNumber(p.height));
    crestEdit->setText(formatCleanNumber(p.crestWidth));
    upRatioEdit->setText(formatCleanNumber(p.upWidth / safeH, 2));
    downRatioEdit->setText(formatCleanNumber(p.downWidth / safeH, 2));
    lenEdit->setText(formatCleanNumber(p.length));
    layerEdit->setText(QString::number(p.layerCount));
    coreWidthEdit->setText(formatCleanNumber(p.coreTop));
    coreBottomEdit->setText(formatCleanNumber(p.coreBottom));
    filterWidthEdit->setText(formatCleanNumber(p.filterWidth));
    coreOffsetEdit->setText(formatCleanNumber(p.coreOffset));
    faceSlabThickEdit->setText(formatCleanNumber(p.faceSlabThick));
    cushionWidthEdit->setText(formatCleanNumber(p.cushionWidth));
    drainHeightRatioEdit->setText(formatCleanNumber(p.drainHeightRatio));
    m_foundDepthEdit->setText(formatCleanNumber(p.foundationDepth));
    m_foundExtendEdit->setText(formatCleanNumber(p.foundationExtend));
    m_cutoffThickEdit->setText(formatCleanNumber(p.cutoffThickness));
    m_cutoffDepthEdit->setText(formatCleanNumber(p.cutoffDepth));

    if (m_geoGroup && object.contains(QStringLiteral("linkGeology")))
        m_geoGroup->setChecked(object.value(QStringLiteral("linkGeology")).toBool());
    refreshGeologyCombo();
    if (m_geologyCombo && object.contains(QStringLiteral("targetGeology")))
    {
        const QSignalBlocker blocker(m_geologyCombo);
        const int idx = m_geologyCombo->findData(object.value(QStringLiteral("targetGeology")).toString());
        if (idx >= 0)
            m_geologyCombo->setCurrentIndex(idx);
    }
    if (m_posXEdit && object.contains(QStringLiteral("posX")))
        m_posXEdit->setText(formatCleanNumber(object.value(QStringLiteral("posX")).toDouble()));
    if (m_posYEdit && object.contains(QStringLiteral("posY")))
        m_posYEdit->setText(formatCleanNumber(object.value(QStringLiteral("posY")).toDouble()));
    if (m_posZEdit && object.contains(QStringLiteral("posZ")))
        m_posZEdit->setText(formatCleanNumber(object.value(QStringLiteral("posZ")).toDouble()));

    updateConditionalFields();
}

void EarthRockfillDamDialog::applyTargetGeologyDefaults()
{
    if (!m_geologyCombo)
        return;
    const QString uuid = m_geologyCombo->currentData().toString();
    if (uuid.isEmpty())
        return;
    auto* doc = GeomManager::CadDocument::getInstance();
    if (!doc)
        return;
    CadBody* b = doc->getGeomShapeObject(uuid);
    if (!b || !b->getShape() || b->getShape()->IsNull())
        return;
    Bnd_Box box;
    BRepBndLib::Add(*(b->getShape()), box);
    if (box.IsVoid())
        return;
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    box.Get(xmin, ymin, zmin, xmax, ymax, zmax);

    const double cx = (xmin + xmax) * 0.5;
    const double cy = (ymin + ymax) * 0.5;
    const double cz = zmin + 10.0;
    if (m_posXEdit)
        m_posXEdit->setText(QString::number(cx, 'f', 1));
    if (m_posYEdit)
        m_posYEdit->setText(QString::number(cy, 'f', 1));
    if (m_posZEdit)
        m_posZEdit->setText(QString::number(cz, 'f', 1));

    const double targetH = (zmax - cz) * 1.05;
    if (hEdit && hEdit->text().toDouble() < targetH * 0.5)
        hEdit->setText(QString::number(targetH, 'f', 1));
    const double targetL = (ymax - ymin) * 0.6;
    if (lenEdit && lenEdit->text().toDouble() < targetL * 0.5)
        lenEdit->setText(QString::number(targetL, 'f', 1));
}

void EarthRockfillDamDialog::refreshGeologyCombo()
{
    const int count = populateGeologyCombo(m_geologyCombo, m_uuid);
    if (m_geoGroup)
        m_geoGroup->setVisible(count > 0 || m_geoGroup->isChecked());
}

void EarthRockfillDamDialog::onLinkGeologyToggled(bool checked)
{
    if (checked)
    {
        refreshGeologyCombo();
        applyTargetGeologyDefaults();
    }
    updateConditionalFields();
}

void EarthRockfillDamDialog::showEvent(QShowEvent* event)
{
    BasePage::showEvent(event);
    refreshGeologyCombo();
    updateDiagram();
}

void EarthRockfillDamDialog::resizeEvent(QResizeEvent* event)
{
    BasePage::resizeEvent(event);
    updateDiagram();
}

void EarthRockfillDamDialog::updateDiagram()
{
    if (!diagramLabel)
        return;

    const int w = qMax(200, diagramLabel->width() - 4);
    const int h = qMax(140, diagramLabel->height() - 4);
    const qreal dpr = qMax<qreal>(1.0, diagramLabel->devicePixelRatioF());

    QPixmap pm(qRound(w * dpr), qRound(h * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(QColor(248, 250, 252));

    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const EarthRockfillDamParams p = collectParams();
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const double H = qMax(1.0, p.height);
    const double Bt = qMax(1.0, p.crestWidth);
    const double Wu = qMax(1.0, p.upWidth);
    const double Wd = qMax(1.0, p.downWidth);
    const double totalW = Wu + Bt + Wd;
    const bool hasFound = !linked && p.enableFoundation && p.foundationDepth > 0.1;
    const double fDepth = hasFound ? p.foundationDepth : 0.0;
    const double fExt = hasFound ? qMax(0.0, p.foundationExtend) : 0.0;

    const double minX = -fExt;
    const double maxX = totalW + fExt;
    const double minZ = -fDepth;
    const double maxZ = H;

    const double padL = 12.0, padR = 44.0, padT = 22.0, padB = 18.0;
    const double scale = qMin((w - padL - padR) / qMax(1.0, maxX - minX),
                              (h - padT - padB) / qMax(1.0, maxZ - minZ));
    const double ox = padL + 0.5 * ((w - padL - padR) - (maxX - minX) * scale) - minX * scale;
    const double oy = padT + 0.5 * ((h - padT - padB) - (maxZ - minZ) * scale) + maxZ * scale;

    auto toPx = [&](double x, double z) { return QPointF(ox + x * scale, oy - z * scale); };

    if (hasFound)
    {
        QRectF foundRect(toPx(-fExt, 0.0), toPx(totalW + fExt, -fDepth));
        painter.fillRect(foundRect, QColor(203, 213, 225));
        painter.setPen(QPen(QColor(100, 116, 139), 1.1));
        painter.drawRect(foundRect);
    }

    QPainterPath damPath;
    damPath.moveTo(toPx(0.0, 0.0));
    damPath.lineTo(toPx(totalW, 0.0));
    damPath.lineTo(toPx(Wu + Bt, H));
    damPath.lineTo(toPx(Wu, H));
    damPath.closeSubpath();

    painter.fillPath(damPath, QColor(217, 226, 236));

    double cutoffCx = Wu + Bt * 0.5 + p.coreOffset;
    if (!linked)
    {
        painter.save();
        painter.setClipPath(damPath);

        if (p.damType == EarthDamType::CoreWall)
        {
            const double cx = Wu + Bt * 0.5 + p.coreOffset;
            cutoffCx = cx;
            const double ct = qMax(0.5, p.coreTop);
            const double cb = qMax(0.5, p.coreBottom);
            const double flt = qMax(0.2, p.filterWidth);

            QPolygonF filterPoly;
            filterPoly << toPx(cx - cb * 0.5 - flt, 0.0) << toPx(cx + cb * 0.5 + flt, 0.0)
                       << toPx(cx + ct * 0.5 + flt, H) << toPx(cx - ct * 0.5 - flt, H);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(253, 230, 138));
            painter.drawPolygon(filterPoly);

            QPolygonF corePoly;
            corePoly << toPx(cx - cb * 0.5, 0.0) << toPx(cx + cb * 0.5, 0.0)
                     << toPx(cx + ct * 0.5, H) << toPx(cx - ct * 0.5, H);
            painter.setBrush(QColor(180, 118, 72));
            painter.drawPolygon(corePoly);
        }
        else if (p.damType == EarthDamType::ConcreteFace)
        {
            const double slabW = std::clamp(p.faceSlabThick, 0.3, Bt * 0.35);
            const double cushW = std::clamp(p.cushionWidth, 0.5, Bt * 0.55);
            cutoffCx = slabW * 0.5;
            const double splitX = Wu + Bt * 0.5;

            QPolygonF downstreamPoly;
            downstreamPoly << toPx(splitX, 0.0) << toPx(totalW, 0.0)
                           << toPx(Wu + Bt, H) << toPx(splitX, H);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(199, 210, 224));
            painter.drawPolygon(downstreamPoly);

            QPolygonF cushPoly;
            cushPoly << toPx(slabW, 0.0) << toPx(slabW + cushW, 0.0)
                     << toPx(Wu + slabW + cushW, H) << toPx(Wu + slabW, H);
            painter.setBrush(QColor(253, 230, 138));
            painter.drawPolygon(cushPoly);

            QPolygonF slabPoly;
            slabPoly << toPx(0.0, 0.0) << toPx(slabW, 0.0)
                     << toPx(Wu + slabW, H) << toPx(Wu, H);
            painter.setBrush(QColor(59, 130, 246));
            painter.drawPolygon(slabPoly);
        }
        else
        {
            const double drainH = H * std::clamp(p.drainHeightRatio, 0.10, 0.45);
            const double oRAtD = totalW - Wd * (drainH / H);
            const double dCrestX = oRAtD - qMax(4.0, Bt * 0.5);
            cutoffCx = Wu * 0.5;

            QPolygonF drainPoly;
            drainPoly << toPx(dCrestX - drainH, 0.0) << toPx(totalW, 0.0)
                      << toPx(oRAtD, drainH) << toPx(dCrestX, drainH);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(100, 116, 139, 190));
            painter.drawPolygon(drainPoly);
        }

        const int layers = qMax(1, p.layerCount);
        if (layers > 1)
        {
            painter.setPen(QPen(QColor(71, 85, 105, 125), 0.9, Qt::DashLine));
            for (int i = 1; i < layers; ++i)
            {
                const double z = H * static_cast<double>(i) / layers;
                painter.drawLine(toPx(0.0, z), toPx(totalW, z));
            }
        }
        painter.restore();

        if (hasFound && p.enableCutoffWall && p.cutoffDepth > 0.1)
        {
            const double cwDepth = std::min(p.cutoffDepth, fDepth);
            const double halfT = qMax(1.0 / qMax(0.1, scale), 0.5 * p.cutoffThickness);
            const double cx = std::clamp(cutoffCx, halfT, totalW - halfT);
            QRectF cwRect(toPx(cx - halfT, 0.0), toPx(cx + halfT, -cwDepth));
            painter.fillRect(cwRect, QColor(220, 38, 38, 220));
        }
    }

    painter.setPen(QPen(QColor(51, 65, 85), 1.5));
    painter.drawPath(damPath);

    // Direct dimension annotations
    drawDimV(painter, toPx(maxX, 0.0).x() + 4.0, toPx(0.0, H).y(), toPx(0.0, 0.0).y(),
             QStringLiteral("高%1m").arg(formatCleanNumber(H, 0)));
    drawDimH(painter, toPx(0.0, 0.0).x(), toPx(totalW, 0.0).x(),
             qMin(static_cast<double>(h - 8), toPx(0.0, -fDepth).y() + 10.0),
             QStringLiteral("底宽%1m").arg(formatCleanNumber(totalW, 0)));

    painter.setPen(QColor(51, 65, 85));
    QFont f = painter.font();
    f.setPointSize(8);
    painter.setFont(f);
    QStringList tags;
    tags << (m_damTypeCombo ? m_damTypeCombo->currentText().left(6) : QStringLiteral("土石坝"));
    tags << QStringLiteral("1:%1 / 1:%2")
                .arg(formatCleanNumber(upRatioEdit->text().toDouble(), 1),
                     formatCleanNumber(downRatioEdit->text().toDouble(), 1));
    if (hasFound)
        tags << (p.enableCutoffWall ? QStringLiteral("地基+防渗墙") : QStringLiteral("含地基"));
    painter.drawText(QRectF(6, 2, w - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, tags.join(QStringLiteral(" · ")));

    diagramPixmap = pm;
    diagramLabel->setPixmap(diagramPixmap);
}

void EarthRockfillDamDialog::onPreviewClicked()
{
    updateDiagram();
}

void EarthRockfillDamDialog::onGenerateClicked()
{
    updateDiagram();
    const EarthRockfillDamParams params = collectParams();

    if (m_geoGroup && m_geoGroup->isChecked())
    {
        const QString targetUuid = m_geologyCombo ? m_geologyCombo->currentData().toString() : QString();
        if (targetUuid.isEmpty())
        {
            QMessageBox::warning(this, tr("参数提示"), tr("请选择要关联的目标地质体。"));
            return;
        }

        double posX = m_posXEdit ? m_posXEdit->text().toDouble() : 0.0;
        double posY = m_posYEdit ? m_posYEdit->text().toDouble() : 0.0;
        double posZ = m_posZEdit ? m_posZEdit->text().toDouble() : 0.0;

        auto* doc = GeomManager::CadDocument::getInstance();
        CadBody* targetBody = doc ? doc->getGeomShapeObject(targetUuid) : nullptr;
        if (targetBody && targetBody->getShape())
        {
            Bnd_Box geoBox;
            BRepBndLib::Add(*(targetBody->getShape()), geoBox);
            if (!geoBox.IsVoid())
            {
                double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
                geoBox.Get(xmin, ymin, zmin, xmax, ymax, zmax);
                if (qAbs(posX) < 1.0 && qAbs(posY) < 1.0 && (xmin > 10.0 || xmax < -10.0))
                {
                    applyTargetGeologyDefaults();
                    posX = m_posXEdit ? m_posXEdit->text().toDouble() : posX;
                    posY = m_posYEdit ? m_posYEdit->text().toDouble() : posY;
                    posZ = m_posZEdit ? m_posZEdit->text().toDouble() : posZ;
                }
            }
        }

        EarthRockfillDamParams actualParams = collectParams();
        QString errorMsg;
        int contactCount = 0;
        if (!TemplateGeometryBuilder::recreateEarthRockfillDamLinked(
                m_uuid, getDisplayName(), targetUuid, actualParams, posX, posY, posZ, &errorMsg, &contactCount))
        {
            QMessageBox::warning(this, tr("贴合失败"),
                                 tr("大坝与河谷贴合布尔裁剪失败：%1").arg(errorMsg));
            return;
        }

        notifyTreeUpdated(m_uuid);
        notifyTreeUpdated(targetUuid);
        if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
            vis->render();

        QMessageBox::information(
            this, tr("贴合完成"),
            tr("大坝已成功贴合河谷地形，自动裁剪嵌入山体部分，提取河谷接触面 %1 个，已归入【土石坝基底接触面组】。")
                .arg(contactCount));
        return;
    }

    QString errorMsg;
    if (!TemplateGeometryBuilder::recreateEarthRockfillDam(m_uuid, getDisplayName(), params, &errorMsg))
    {
        QMessageBox::warning(this, tr("生成失败"),
                             errorMsg.isEmpty() ? tr("土石坝参数无效，无法生成三维实体。") : errorMsg);
        return;
    }

    notifyTreeUpdated(m_uuid);
    if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
        vis->render();
}

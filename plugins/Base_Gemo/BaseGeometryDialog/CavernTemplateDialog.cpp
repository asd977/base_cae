#include "CavernTemplateDialog.h"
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
#include <functional>

using namespace TemplateDialogHelpers;

namespace
{
constexpr double kPi = 3.14159265358979323846;

void appendArchArc(QPainterPath& path,
                   const std::function<QPointF(double, double)>& toPx,
                   double cx, double springZ, double halfB, double archH)
{
    const int segs = 28;
    if (archH <= halfB + 1.0e-6)
    {
        const double R = (halfB * halfB + archH * archH) / (2.0 * archH);
        const double cz = springZ + archH - R;
        const double aStart = std::atan2(springZ - cz, halfB);
        const double aEnd = std::atan2(springZ - cz, -halfB);
        for (int i = 1; i <= segs; ++i)
        {
            const double t = static_cast<double>(i) / segs;
            const double ang = aStart + (aEnd - aStart) * t;
            path.lineTo(toPx(cx + R * std::cos(ang), cz + R * std::sin(ang)));
        }
    }
    else
    {
        for (int i = 1; i <= segs; ++i)
        {
            const double t = static_cast<double>(i) / segs;
            const double ang = kPi * t;
            path.lineTo(toPx(cx + halfB * std::cos(ang), springZ + archH * std::sin(ang)));
        }
    }
}

QPainterPath buildCavernPath2D(const CavernTemplateParams& p,
                               const std::function<QPointF(double, double)>& toPx,
                               double centerX, double span, double wallH, double archH,
                               double craneW, double craneH)
{
    QPainterPath path;
    const double halfB = 0.5 * span;

    if (p.sectionType == CavernSectionType::Circular)
    {
        const int segs = 40;
        for (int i = 0; i <= segs; ++i)
        {
            const double ang = 2.0 * kPi * static_cast<double>(i) / segs;
            const QPointF pt = toPx(centerX + halfB * std::cos(ang), halfB + halfB * std::sin(ang));
            if (i == 0)
                path.moveTo(pt);
            else
                path.lineTo(pt);
        }
        path.closeSubpath();
        return path;
    }

    if (p.sectionType == CavernSectionType::ArchWall)
    {
        path.moveTo(toPx(centerX - halfB, 0.0));
        path.lineTo(toPx(centerX + halfB, 0.0));
        path.lineTo(toPx(centerX + halfB, wallH));
        appendArchArc(path, toPx, centerX, wallH, halfB, archH);
        path.closeSubpath();
        return path;
    }

    if (p.sectionType == CavernSectionType::Horseshoe)
    {
        const double invZ = std::min(wallH * 0.12, span * 0.08);
        path.moveTo(toPx(centerX - span * 0.44, invZ));
        path.quadTo(toPx(centerX, -invZ * 0.4), toPx(centerX + span * 0.44, invZ));
        path.quadTo(toPx(centerX + span * 0.54, 0.54 * wallH), toPx(centerX + halfB, wallH));
        appendArchArc(path, toPx, centerX, wallH, halfB, archH);
        path.quadTo(toPx(centerX - span * 0.54, 0.54 * wallH), toPx(centerX - span * 0.44, invZ));
        path.closeSubpath();
        return path;
    }

    const double benchW = std::clamp(craneW, 0.2, span * 0.20);
    const double benchH = std::clamp(craneH, 0.5, wallH * 0.65);
    const double zLedge = wallH - benchH;
    const double zBevel = std::min(zLedge - 0.1, std::max(0.25 * zLedge, zLedge - benchW));
    const double halfLow = halfB - benchW;

    path.moveTo(toPx(centerX - halfLow, 0.0));
    path.lineTo(toPx(centerX + halfLow, 0.0));
    path.lineTo(toPx(centerX + halfLow, zBevel));
    path.lineTo(toPx(centerX + halfB, zLedge));
    path.lineTo(toPx(centerX + halfB, wallH));
    appendArchArc(path, toPx, centerX, wallH, halfB, archH);
    path.lineTo(toPx(centerX - halfB, zLedge));
    path.lineTo(toPx(centerX - halfLow, zBevel));
    path.closeSubpath();
    return path;
}

} // namespace

CavernTemplateDialog::CavernTemplateDialog(QWidget* parent)
    : BasePage(PublicConstants::kPagePreprocessCavernTemplate)
{
    Q_UNUSED(parent);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(4);

    auto* pageHeaderLabel = new QLabel(QStringLiteral("洞室参数模板"), this);
    pageHeaderLabel->setObjectName(QStringLiteral("pageHeaderLabel"));
    mainLayout->addWidget(pageHeaderLabel);

    auto* contentLayout = new QVBoxLayout();
    contentLayout->setObjectName(QStringLiteral("contentLayout"));
    contentLayout->setContentsMargins(8, 6, 8, 8);
    contentLayout->setSpacing(8);
    mainLayout->addLayout(contentLayout);

    auto* positiveValidator = new QDoubleValidator(0.01, 1.0e9, 3, this);
    auto* scaleValidator = new QDoubleValidator(0.35, 1.0, 3, this);
    auto* coordValidator = new QDoubleValidator(-1.0e9, 1.0e9, 3, this);
    auto* stageValidator = new QIntValidator(1, 50, this);

    // 1. Live 2D schematic preview at top
    diagramLabel = new QLabel(this);
    diagramLabel->setAlignment(Qt::AlignCenter);
    diagramLabel->setMinimumHeight(148);
    diagramLabel->setMaximumHeight(168);
    diagramLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    diagramLabel->setFrameShape(QFrame::StyledPanel);

    // 2. Single clean main parameters group
    auto* mainGroup = new QGroupBox(QStringLiteral("快速配置"), this);
    m_mainForm = new QFormLayout(mainGroup);
    m_mainForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_mainForm->setContentsMargins(8, 8, 8, 8);
    m_mainForm->setSpacing(6);

    m_sectionCombo = new QComboBox(mainGroup);
    m_sectionCombo->setObjectName(QStringLiteral("cavernSectionCombo"));
    m_sectionCombo->addItem(QStringLiteral("圆拱直墙（城门洞）"), static_cast<int>(CavernSectionType::ArchWall));
    m_sectionCombo->addItem(QStringLiteral("马蹄形（曲墙仰拱底）"), static_cast<int>(CavernSectionType::Horseshoe));
    m_sectionCombo->addItem(QStringLiteral("圆形隧洞"), static_cast<int>(CavernSectionType::Circular));
    m_sectionCombo->addItem(QStringLiteral("岩锚吊车梁城门洞"), static_cast<int>(CavernSectionType::CraneBeamArchWall));

    m_layoutCombo = new QComboBox(mainGroup);
    m_layoutCombo->setObjectName(QStringLiteral("cavernLayoutCombo"));
    m_layoutCombo->addItem(QStringLiteral("单洞室"), static_cast<int>(CavernLayoutType::Single));
    m_layoutCombo->addItem(QStringLiteral("双洞并行（主/副洞）"), static_cast<int>(CavernLayoutType::TwinParallel));
    m_layoutCombo->addItem(QStringLiteral("T 型交叉洞室"), static_cast<int>(CavernLayoutType::CrossBranch));

    spanEdit = makeLineEdit(QStringLiteral("18"), positiveValidator, mainGroup);
    wallHEdit = makeLineEdit(QStringLiteral("12"), positiveValidator, mainGroup);
    archHEdit = makeLineEdit(QStringLiteral("4.5"), positiveValidator, mainGroup);
    lenEdit = makeLineEdit(QStringLiteral("80"), positiveValidator, mainGroup);
    stageEdit = makeLineEdit(QStringLiteral("4"), stageValidator, mainGroup);
    pillarWidthEdit = makeLineEdit(QStringLiteral("20"), positiveValidator, mainGroup);
    branchSpanEdit = makeLineEdit(QStringLiteral("10"), positiveValidator, mainGroup);
    branchLengthEdit = makeLineEdit(QStringLiteral("25"), positiveValidator, mainGroup);

    m_mainForm->addRow(QStringLiteral("断面形式"), m_sectionCombo);
    m_mainForm->addRow(QStringLiteral("洞室布置"), m_layoutCombo);
    m_mainForm->addRow(QStringLiteral("洞口宽度 (m)"), spanEdit);
    m_mainForm->addRow(QStringLiteral("直墙高度 (m)"), wallHEdit);
    m_mainForm->addRow(QStringLiteral("拱顶高度 (m)"), archHEdit);
    m_mainForm->addRow(QStringLiteral("洞室进深 (m)"), lenEdit);
    m_mainForm->addRow(QStringLiteral("开挖级数"), stageEdit);
    m_mainForm->addRow(QStringLiteral("洞间岩柱宽 (m)"), pillarWidthEdit);
    m_mainForm->addRow(QStringLiteral("支洞跨度 (m)"), branchSpanEdit);
    m_mainForm->addRow(QStringLiteral("支洞长度 (m)"), branchLengthEdit);

    // 3. Collapsed advanced & boundary dimensions
    m_advancedGroup = createCollapsibleGroup(QStringLiteral("高级与边界尺寸"), this, m_advancedForm, false);
    m_advancedGroup->setObjectName(QStringLiteral("cavernAdvancedGroup"));
    m_advancedGroup->setToolTip(QStringLiteral("勾选仅展开围岩范围与细部参数，不影响已有参数生效。"));

    m_autoFitCheck = new QCheckBox(QStringLiteral("随主尺寸自动匹配"), m_advancedGroup);
    m_autoFitCheck->setChecked(true);
    sideRockEdit = makeLineEdit(QStringLiteral("25"), positiveValidator, m_advancedGroup);
    sideRockEdit->setObjectName(QStringLiteral("sideRockEdit"));
    topRockEdit = makeLineEdit(QStringLiteral("25"), positiveValidator, m_advancedGroup);
    topRockEdit->setObjectName(QStringLiteral("topRockEdit"));
    bottomRockEdit = makeLineEdit(QStringLiteral("15"), positiveValidator, m_advancedGroup);
    bottomRockEdit->setObjectName(QStringLiteral("bottomRockEdit"));
    craneBenchWEdit = makeLineEdit(QStringLiteral("1.8"), positiveValidator, m_advancedGroup);
    craneBenchHEdit = makeLineEdit(QStringLiteral("3"), positiveValidator, m_advancedGroup);
    auxScaleEdit = makeLineEdit(QStringLiteral("0.75"), scaleValidator, m_advancedGroup);
    branchHeightEdit = makeLineEdit(QStringLiteral("10"), positiveValidator, m_advancedGroup);

    m_advancedForm->addRow(m_autoFitCheck);
    m_advancedForm->addRow(QStringLiteral("左右围岩 (m)"), sideRockEdit);
    m_advancedForm->addRow(QStringLiteral("顶部围岩 (m)"), topRockEdit);
    m_advancedForm->addRow(QStringLiteral("底部围岩 (m)"), bottomRockEdit);
    m_advancedForm->addRow(QStringLiteral("吊车梁岩台宽 (m)"), craneBenchWEdit);
    m_advancedForm->addRow(QStringLiteral("岩台距拱脚 (m)"), craneBenchHEdit);
    m_advancedForm->addRow(QStringLiteral("副洞比例"), auxScaleEdit);
    m_advancedForm->addRow(QStringLiteral("支洞高度 (m)"), branchHeightEdit);

    // 4. Collapsed linked geology excavation (auto-hidden when no other bodies exist)
    m_geoGroup = createCollapsibleGroup(QStringLiteral("地质体开挖联动"), this, m_geoForm, false);
    m_geologyCombo = new QComboBox(m_geoGroup);
    m_posXEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_geoGroup);
    m_posYEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_geoGroup);
    m_posZEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_geoGroup);

    m_geoForm->addRow(QStringLiteral("目标地质体"), m_geologyCombo);
    m_geoForm->addRow(QStringLiteral("定位 X (m)"), m_posXEdit);
    m_geoForm->addRow(QStringLiteral("定位 Y (m)"), m_posYEdit);
    m_geoForm->addRow(QStringLiteral("定位 Z (m)"), m_posZEdit);

    // 5. Primary apply button
    auto* generateButton = new QPushButton(QStringLiteral("生成洞室"), this);

    contentLayout->addWidget(diagramLabel);
    contentLayout->addWidget(mainGroup);
    contentLayout->addWidget(m_advancedGroup);
    contentLayout->addWidget(m_geoGroup);
    contentLayout->addWidget(generateButton);
    contentLayout->addStretch(1);

    // Signal wiring
    connect(m_sectionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CavernTemplateDialog::updateConditionalFields);
    connect(m_layoutCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CavernTemplateDialog::updateConditionalFields);
    connect(m_geoGroup, &QGroupBox::toggled, this, &CavernTemplateDialog::onLinkGeologyToggled);
    connect(m_geologyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_geoGroup && m_geoGroup->isChecked())
            applyTargetGeologyDefaults();
    });
    connect(m_autoFitCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            syncAutoDerivedFields();
        updateDiagram();
    });
    connect(generateButton, &QPushButton::clicked, this, &CavernTemplateDialog::onGenerateClicked);

    // Main edits: trigger auto-fit + live redraw
    for (auto* edit : {spanEdit, wallHEdit, archHEdit, lenEdit, stageEdit,
                       pillarWidthEdit, branchSpanEdit, branchLengthEdit})
    {
        connect(edit, &QLineEdit::textEdited, this, [this]() {
            if (m_autoFitCheck && m_autoFitCheck->isChecked())
                syncAutoDerivedFields();
            updateDiagram();
        });
    }
    // Advanced edits: manual override turns off auto-fit
    for (auto* edit : {sideRockEdit, topRockEdit, bottomRockEdit,
                       craneBenchWEdit, craneBenchHEdit, auxScaleEdit, branchHeightEdit})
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

void CavernTemplateDialog::applyPreset(int index)
{
    CavernTemplateParams p;
    switch (index)
    {
    case 1: // 大型地下厂房（吊车梁）
        p.sectionType = CavernSectionType::CraneBeamArchWall;
        p.layoutType = CavernLayoutType::Single;
        p.span = 26.0;
        p.wallHeight = 32.0;
        p.archHeight = 7.5;
        p.length = 120.0;
        p.stageCount = 6;
        p.craneBenchWidth = 2.2;
        p.craneBenchHeight = 4.0;
        break;
    case 2: // 马蹄形引水隧洞
        p.sectionType = CavernSectionType::Horseshoe;
        p.layoutType = CavernLayoutType::Single;
        p.span = 10.0;
        p.wallHeight = 7.0;
        p.archHeight = 3.0;
        p.length = 60.0;
        p.stageCount = 3;
        break;
    case 3: // 双洞并行洞室群
        p.sectionType = CavernSectionType::ArchWall;
        p.layoutType = CavernLayoutType::TwinParallel;
        p.span = 18.0;
        p.wallHeight = 14.0;
        p.archHeight = 4.5;
        p.length = 80.0;
        p.stageCount = 4;
        p.pillarWidth = 20.0;
        p.auxScale = 0.75;
        break;
    case 4: // T 型交叉洞室
        p.sectionType = CavernSectionType::ArchWall;
        p.layoutType = CavernLayoutType::CrossBranch;
        p.span = 18.0;
        p.wallHeight = 12.0;
        p.archHeight = 4.5;
        p.length = 80.0;
        p.stageCount = 3;
        p.branchSpan = 10.0;
        p.branchHeight = 10.0;
        p.branchLength = 25.0;
        break;
    case 5: // 圆形盾构 / TBM 隧洞
        p.sectionType = CavernSectionType::Circular;
        p.layoutType = CavernLayoutType::Single;
        p.span = 12.0;
        p.wallHeight = 8.0;
        p.archHeight = 4.0;
        p.length = 80.0;
        p.stageCount = 2;
        break;
    case 0:
    default: // 标准城门洞（单洞）
        p.sectionType = CavernSectionType::ArchWall;
        p.layoutType = CavernLayoutType::Single;
        p.span = 18.0;
        p.wallHeight = 12.0;
        p.archHeight = 4.5;
        p.length = 80.0;
        p.stageCount = 4;
        break;
    }

    {
        const QSignalBlocker b1(m_sectionCombo);
        const QSignalBlocker b2(m_layoutCombo);
        const QSignalBlocker b3(m_autoFitCheck);
        m_sectionCombo->setCurrentIndex(m_sectionCombo->findData(static_cast<int>(p.sectionType)));
        m_layoutCombo->setCurrentIndex(m_layoutCombo->findData(static_cast<int>(p.layoutType)));
        m_autoFitCheck->setChecked(true);
    }

    spanEdit->setText(formatCleanNumber(p.span));
    wallHEdit->setText(formatCleanNumber(p.wallHeight));
    archHEdit->setText(formatCleanNumber(p.archHeight));
    lenEdit->setText(formatCleanNumber(p.length));
    stageEdit->setText(QString::number(p.stageCount));
    pillarWidthEdit->setText(formatCleanNumber(p.pillarWidth));
    auxScaleEdit->setText(formatCleanNumber(p.auxScale));
    branchSpanEdit->setText(formatCleanNumber(p.branchSpan));
    branchHeightEdit->setText(formatCleanNumber(p.branchHeight));
    branchLengthEdit->setText(formatCleanNumber(p.branchLength));
    craneBenchWEdit->setText(formatCleanNumber(p.craneBenchWidth));
    craneBenchHEdit->setText(formatCleanNumber(p.craneBenchHeight));

    syncAutoDerivedFields();
    updateConditionalFields();
}

void CavernTemplateDialog::syncAutoDerivedFields()
{
    const double span = qMax(1.0, spanEdit->text().toDouble());
    const bool isCirc = static_cast<CavernSectionType>(m_sectionCombo->currentData().toInt()) ==
                        CavernSectionType::Circular;
    const double wallH = isCirc ? span : qMax(1.0, wallHEdit->text().toDouble());
    const double totalH = isCirc ? span : (wallH + qMax(0.5, archHEdit->text().toDouble()));

    sideRockEdit->setText(formatCleanNumber(std::round(qMax(10.0, span * 1.4)), 1));
    topRockEdit->setText(formatCleanNumber(std::round(qMax(10.0, totalH * 1.4)), 1));
    bottomRockEdit->setText(formatCleanNumber(std::round(qMax(8.0, span * 0.85)), 1));
    craneBenchWEdit->setText(formatCleanNumber(std::clamp(span * 0.09, 0.8, 3.0), 1));
    craneBenchHEdit->setText(formatCleanNumber(std::clamp(wallH * 0.16, 1.5, 5.0), 1));
    branchHeightEdit->setText(formatCleanNumber(std::clamp(totalH * 0.62, 3.0, totalH * 0.85), 1));
}

CavernTemplateParams CavernTemplateDialog::collectParams() const
{
    CavernTemplateParams p;
    p.sectionType = static_cast<CavernSectionType>(m_sectionCombo ? m_sectionCombo->currentData().toInt() : 0);
    p.layoutType = static_cast<CavernLayoutType>(m_layoutCombo ? m_layoutCombo->currentData().toInt() : 0);
    p.span = spanEdit->text().toDouble();
    p.wallHeight = wallHEdit->text().toDouble();
    p.archHeight = archHEdit->text().toDouble();
    p.length = lenEdit->text().toDouble();
    p.stageCount = qMax(1, stageEdit->text().toInt());
    p.sideRock = sideRockEdit->text().toDouble();
    p.topRock = topRockEdit->text().toDouble();
    p.bottomRock = bottomRockEdit->text().toDouble();
    p.craneBenchWidth = craneBenchWEdit->text().toDouble();
    p.craneBenchHeight = craneBenchHEdit->text().toDouble();
    p.pillarWidth = pillarWidthEdit->text().toDouble();
    p.auxScale = auxScaleEdit->text().toDouble();
    p.branchSpan = branchSpanEdit->text().toDouble();
    p.branchHeight = branchHeightEdit->text().toDouble();
    p.branchLength = branchLengthEdit->text().toDouble();
    return p;
}

void CavernTemplateDialog::updateConditionalFields()
{
    const auto section = static_cast<CavernSectionType>(m_sectionCombo ? m_sectionCombo->currentData().toInt() : 0);
    const auto layout = static_cast<CavernLayoutType>(m_layoutCombo ? m_layoutCombo->currentData().toInt() : 0);
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const bool isCircular = (section == CavernSectionType::Circular);

    if (m_mainForm)
    {
        if (auto* spanLabel = qobject_cast<QLabel*>(m_mainForm->labelForField(spanEdit)))
            spanLabel->setText(isCircular ? QStringLiteral("隧洞直径 (m)") : QStringLiteral("洞口宽度 (m)"));
        m_mainForm->setRowVisible(wallHEdit, !isCircular);
        m_mainForm->setRowVisible(archHEdit, !isCircular);
        m_mainForm->setRowVisible(stageEdit, !linked);
        m_mainForm->setRowVisible(pillarWidthEdit, layout == CavernLayoutType::TwinParallel);
        m_mainForm->setRowVisible(branchSpanEdit, layout == CavernLayoutType::CrossBranch);
        m_mainForm->setRowVisible(branchLengthEdit, layout == CavernLayoutType::CrossBranch);
    }

    if (m_advancedForm)
    {
        m_advancedForm->setRowVisible(sideRockEdit, !linked);
        m_advancedForm->setRowVisible(topRockEdit, !linked);
        m_advancedForm->setRowVisible(bottomRockEdit, !linked);
        m_advancedForm->setRowVisible(craneBenchWEdit, section == CavernSectionType::CraneBeamArchWall);
        m_advancedForm->setRowVisible(craneBenchHEdit, section == CavernSectionType::CraneBeamArchWall);
        m_advancedForm->setRowVisible(auxScaleEdit, layout == CavernLayoutType::TwinParallel);
        m_advancedForm->setRowVisible(branchHeightEdit, layout == CavernLayoutType::CrossBranch);
    }

    updateDiagram();
}

void CavernTemplateDialog::applyTargetGeologyDefaults()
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
    if (m_posXEdit)
        m_posXEdit->setText(QString::number((xmin + xmax) * 0.5, 'f', 1));
    if (m_posYEdit)
        m_posYEdit->setText(QString::number((ymin + ymax) * 0.5, 'f', 1));
    if (m_posZEdit)
        m_posZEdit->setText(QString::number(zmin + (zmax - zmin) * 0.35, 'f', 1));
}

void CavernTemplateDialog::refreshGeologyCombo()
{
    const int count = populateGeologyCombo(m_geologyCombo, m_uuid);
    if (m_geoGroup)
        m_geoGroup->setVisible(count > 0 || m_geoGroup->isChecked());
}

void CavernTemplateDialog::onLinkGeologyToggled(bool checked)
{
    if (checked)
    {
        refreshGeologyCombo();
        applyTargetGeologyDefaults();
    }
    updateConditionalFields();
}

void CavernTemplateDialog::showEvent(QShowEvent* event)
{
    BasePage::showEvent(event);
    refreshGeologyCombo();
    updateDiagram();
}

QJsonObject CavernTemplateDialog::saveJson()
{
    QJsonObject object = collectParams().toJson();
    object[QStringLiteral("linkGeology")] = m_geoGroup ? m_geoGroup->isChecked() : false;
    object[QStringLiteral("targetGeology")] = m_geologyCombo ? m_geologyCombo->currentData().toString() : QString();
    object[QStringLiteral("posX")] = m_posXEdit ? m_posXEdit->text().toDouble() : 0.0;
    object[QStringLiteral("posY")] = m_posYEdit ? m_posYEdit->text().toDouble() : 0.0;
    object[QStringLiteral("posZ")] = m_posZEdit ? m_posZEdit->text().toDouble() : 0.0;
    return object;
}

void CavernTemplateDialog::loadJson(const QJsonObject& object)
{
    const CavernTemplateParams p = CavernTemplateParams::fromJson(object);
    {
        const QSignalBlocker b1(m_sectionCombo);
        const QSignalBlocker b2(m_layoutCombo);
        const QSignalBlocker b3(m_autoFitCheck);
        const int sIdx = m_sectionCombo->findData(static_cast<int>(p.sectionType));
        if (sIdx >= 0)
            m_sectionCombo->setCurrentIndex(sIdx);
        const int lIdx = m_layoutCombo->findData(static_cast<int>(p.layoutType));
        if (lIdx >= 0)
            m_layoutCombo->setCurrentIndex(lIdx);
        m_autoFitCheck->setChecked(false);
    }

    spanEdit->setText(formatCleanNumber(p.span));
    wallHEdit->setText(formatCleanNumber(p.wallHeight));
    archHEdit->setText(formatCleanNumber(p.archHeight));
    lenEdit->setText(formatCleanNumber(p.length));
    stageEdit->setText(QString::number(p.stageCount));
    sideRockEdit->setText(formatCleanNumber(p.sideRock));
    topRockEdit->setText(formatCleanNumber(p.topRock));
    bottomRockEdit->setText(formatCleanNumber(p.bottomRock));
    craneBenchWEdit->setText(formatCleanNumber(p.craneBenchWidth));
    craneBenchHEdit->setText(formatCleanNumber(p.craneBenchHeight));
    pillarWidthEdit->setText(formatCleanNumber(p.pillarWidth));
    auxScaleEdit->setText(formatCleanNumber(p.auxScale));
    branchSpanEdit->setText(formatCleanNumber(p.branchSpan));
    branchHeightEdit->setText(formatCleanNumber(p.branchHeight));
    branchLengthEdit->setText(formatCleanNumber(p.branchLength));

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

void CavernTemplateDialog::resizeEvent(QResizeEvent* event)
{
    BasePage::resizeEvent(event);
    updateDiagram();
}

void CavernTemplateDialog::updateDiagram()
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

    const CavernTemplateParams p = collectParams();
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const double span = qMax(1.0, p.span);
    const bool isCirc = (p.sectionType == CavernSectionType::Circular);
    const double wallH = isCirc ? 0.0 : qMax(1.0, p.wallHeight);
    const double archH = isCirc ? span : qMax(0.5, p.archHeight);
    const double totalH = isCirc ? span : (wallH + archH);
    const double sRock = qMax(2.0, p.sideRock);
    const double tRock = qMax(2.0, p.topRock);
    const double bRock = qMax(2.0, p.bottomRock);

    double worldMaxX = span;
    if (p.layoutType == CavernLayoutType::TwinParallel)
        worldMaxX = span + qMax(1.0, p.pillarWidth) + span * std::clamp(p.auxScale, 0.35, 1.0);
    else if (p.layoutType == CavernLayoutType::CrossBranch)
        worldMaxX = span + qMax(2.0, p.branchLength);

    const double minX = -sRock;
    const double maxX = worldMaxX + sRock;
    const double minZ = -bRock;
    const double maxZ = totalH + tRock;

    const double padL = 14.0, padR = 46.0, padT = 22.0, padB = 22.0;
    const double scale = qMin((w - padL - padR) / qMax(1.0, maxX - minX),
                              (h - padT - padB) / qMax(1.0, maxZ - minZ));
    const double ox = padL + 0.5 * ((w - padL - padR) - (maxX - minX) * scale) - minX * scale;
    const double oy = padT + 0.5 * ((h - padT - padB) - (maxZ - minZ) * scale) + maxZ * scale;

    auto toPx = [&](double x, double z) { return QPointF(ox + x * scale, oy - z * scale); };

    // Rock domain
    QRectF rockRect(toPx(minX, maxZ), toPx(maxX, minZ));
    painter.fillRect(rockRect, QColor(226, 232, 240));
    painter.setPen(QPen(QColor(100, 116, 139), 1.1));
    painter.drawRect(rockRect);

    // Main cavern
    QPainterPath mainPath = buildCavernPath2D(p, toPx, 0.5 * span, span, wallH, archH,
                                              p.craneBenchWidth, p.craneBenchHeight);
    painter.fillPath(mainPath, QColor(254, 243, 199));
    painter.setPen(QPen(QColor(180, 83, 9), 1.6));
    painter.drawPath(mainPath);

    // Stage cut lines
    const int stages = qMax(1, p.stageCount);
    if (stages > 1 && !linked)
    {
        painter.save();
        painter.setClipPath(mainPath);
        painter.setPen(QPen(QColor(217, 119, 6), 0.9, Qt::DashLine));
        for (int i = 1; i < stages; ++i)
        {
            const double zCut = totalH * static_cast<double>(i) / stages;
            painter.drawLine(toPx(minX, zCut), toPx(maxX, zCut));
        }
        painter.restore();
    }

    if (p.layoutType == CavernLayoutType::TwinParallel)
    {
        const double sc = std::clamp(p.auxScale, 0.35, 1.0);
        const double auxSpan = span * sc;
        const double pillar = qMax(1.0, p.pillarWidth);
        const double auxCx = span + pillar + 0.5 * auxSpan;
        QPainterPath auxPath = buildCavernPath2D(p, toPx, auxCx, auxSpan, wallH * sc, archH * sc,
                                                 p.craneBenchWidth * sc, p.craneBenchHeight * sc);
        painter.fillPath(auxPath, QColor(253, 230, 138));
        painter.setPen(QPen(QColor(180, 83, 9), 1.4));
        painter.drawPath(auxPath);
        drawDimH(painter, toPx(span, 0.0).x(), toPx(span + pillar, 0.0).x(),
                 toPx(0.0, totalH * 0.5).y(), QStringLiteral("柱%1").arg(formatCleanNumber(pillar, 0)));
    }
    else if (p.layoutType == CavernLayoutType::CrossBranch)
    {
        const double bH = std::clamp(p.branchHeight, 1.0, totalH * 0.95);
        const double bLen = qMax(2.0, p.branchLength);
        QRectF brRect(toPx(span, bH), toPx(span + bLen, 0.0));
        painter.fillRect(brRect, QColor(254, 215, 170, 190));
        painter.setPen(QPen(QColor(194, 65, 12), 1.2, Qt::DashDotLine));
        painter.drawRect(brRect);
    }

    // Direct dimension annotations
    drawDimH(painter, toPx(0.0, 0.0).x(), toPx(span, 0.0).x(),
             qMin(static_cast<double>(h - 10), toPx(0.0, 0.0).y() + 11.0),
             (isCirc ? QStringLiteral("Ø%1m") : QStringLiteral("宽%1m")).arg(formatCleanNumber(span, 1)));
    drawDimV(painter, rockRect.right() + 5.0, toPx(0.0, totalH).y(), toPx(0.0, 0.0).y(),
             QStringLiteral("高%1m").arg(formatCleanNumber(totalH, 1)));

    // Header badge
    painter.setPen(QColor(51, 65, 85));
    QFont f = painter.font();
    f.setPointSize(8);
    painter.setFont(f);
    const QString title = QStringLiteral("%1 · %2 · %3级 · 进深%4m")
                              .arg(m_sectionCombo ? m_sectionCombo->currentText().left(4) : QString(),
                                   m_layoutCombo ? m_layoutCombo->currentText().left(4) : QString())
                              .arg(stages)
                              .arg(formatCleanNumber(qMax(0.0, p.length), 0));
    painter.drawText(QRectF(6, 2, w - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, title);

    diagramPixmap = pm;
    diagramLabel->setPixmap(diagramPixmap);
}

void CavernTemplateDialog::onPreviewClicked()
{
    updateDiagram();
}

void CavernTemplateDialog::onGenerateClicked()
{
    updateDiagram();
    const CavernTemplateParams params = collectParams();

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

        QString errorMsg;
        int newFaces = 0;
        if (!TemplateGeometryBuilder::recreateCavernLinked(
                m_uuid, getDisplayName(), targetUuid, params, posX, posY, posZ, &errorMsg, &newFaces))
        {
            QMessageBox::warning(this, tr("开挖失败"),
                                 tr("地下洞室开挖布尔裁剪失败：%1").arg(errorMsg));
            return;
        }

        notifyTreeUpdated(m_uuid);
        notifyTreeUpdated(targetUuid);
        if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
            vis->render();

        QMessageBox::information(
            this, tr("开挖完成"),
            tr("已在目标地质体中成功挖出地下洞室，新产生开挖内壁面 %1 个，已自动归入【洞室开挖面组】。")
                .arg(newFaces));
        return;
    }

    QString errorMsg;
    if (!TemplateGeometryBuilder::recreateCavern(m_uuid, getDisplayName(), params, &errorMsg))
    {
        QMessageBox::warning(this, tr("生成失败"),
                             errorMsg.isEmpty() ? tr("洞室参数无效，无法生成三维实体。") : errorMsg);
        return;
    }

    notifyTreeUpdated(m_uuid);
    if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
        vis->render();
}

#include "GravityDamDialog.h"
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

GravityDamDialog::GravityDamDialog(QWidget* parent)
    : BasePage(PublicConstants::kPagePreprocessGravityDam)
{
    Q_UNUSED(parent);
    initUI();
}

GravityDamDialog::~GravityDamDialog() = default;

void GravityDamDialog::initUI()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(4);

    auto* pageHeaderLabel = new QLabel(QStringLiteral("重力坝参数模板"), this);
    pageHeaderLabel->setObjectName(QStringLiteral("pageHeaderLabel"));
    mainLayout->addWidget(pageHeaderLabel);

    auto* contentLayout = new QVBoxLayout();
    contentLayout->setObjectName(QStringLiteral("contentLayout"));
    contentLayout->setContentsMargins(8, 6, 8, 8);
    contentLayout->setSpacing(8);
    mainLayout->addLayout(contentLayout);

    auto* posValidator = new QDoubleValidator(0.001, 1.0e9, 3, this);
    auto* nonNegValidator = new QDoubleValidator(0.0, 1.0e9, 4, this);
    auto* ratioValidator = new QDoubleValidator(0.15, 0.85, 3, this);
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

    heightEdit = makeLineEdit(QStringLiteral("80"), posValidator, mainGroup);
    crestWidthEdit = makeLineEdit(QStringLiteral("10"), posValidator, mainGroup);
    upstreamSlopeEdit = makeLineEdit(QStringLiteral("0.2"), nonNegValidator, mainGroup);
    downstreamSlopeEdit = makeLineEdit(QStringLiteral("0.75"), nonNegValidator, mainGroup);
    lengthEdit = makeLineEdit(QStringLiteral("180"), posValidator, mainGroup);
    layerCountEdit = makeLineEdit(QStringLiteral("6"), new QIntValidator(1, 200, this), mainGroup);

    m_enableUpstreamBreak = new QCheckBox(QStringLiteral("上游底部折坡"), mainGroup);
    m_enableGallery = new QCheckBox(QStringLiteral("排水灌浆廊道"), mainGroup);
    m_enableFoundation = new QCheckBox(QStringLiteral("含共形坝基岩体"), mainGroup);

    m_mainForm->addRow(QStringLiteral("坝高 (m)"), heightEdit);
    m_mainForm->addRow(QStringLiteral("坝顶宽度 (m)"), crestWidthEdit);
    m_mainForm->addRow(QStringLiteral("上游坡比 (1:m)"), upstreamSlopeEdit);
    m_mainForm->addRow(QStringLiteral("下游坡比 (1:m)"), downstreamSlopeEdit);
    m_mainForm->addRow(QStringLiteral("坝轴长度 (m)"), lengthEdit);
    m_mainForm->addRow(QStringLiteral("浇筑层数"), layerCountEdit);
    m_mainForm->addRow(m_enableUpstreamBreak);
    m_mainForm->addRow(m_enableGallery);
    m_mainForm->addRow(m_enableFoundation);

    // 3. Collapsed advanced & boundary dimensions
    m_advancedGroup = createCollapsibleGroup(QStringLiteral("高级与边界尺寸"), this, m_advancedForm, false);
    m_advancedGroup->setObjectName(QStringLiteral("gravityDamAdvancedGroup"));
    m_advancedGroup->setToolTip(QStringLiteral("勾选仅展开细部构造、坝基范围与基点坐标，不影响已有参数生效。"));

    m_autoFitCheck = new QCheckBox(QStringLiteral("随主尺寸自动匹配"), m_advancedGroup);
    m_autoFitCheck->setChecked(true);
    m_upstreamBreakRatioEdit = makeLineEdit(QStringLiteral("0.5"), ratioValidator, m_advancedGroup);
    m_galleryWidthEdit = makeLineEdit(QStringLiteral("3.5"), posValidator, m_advancedGroup);
    m_galleryHeightEdit = makeLineEdit(QStringLiteral("4.5"), posValidator, m_advancedGroup);
    m_foundDepthEdit = makeLineEdit(QStringLiteral("40"), posValidator, m_advancedGroup);
    m_foundUpExtEdit = makeLineEdit(QStringLiteral("50"), nonNegValidator, m_advancedGroup);
    m_foundDownExtEdit = makeLineEdit(QStringLiteral("60"), nonNegValidator, m_advancedGroup);
    xEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_advancedGroup);
    yEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_advancedGroup);
    zEdit = makeLineEdit(QStringLiteral("0"), coordValidator, m_advancedGroup);

    m_advancedForm->addRow(m_autoFitCheck);
    m_advancedForm->addRow(QStringLiteral("折坡高度比"), m_upstreamBreakRatioEdit);
    m_advancedForm->addRow(QStringLiteral("廊道宽度 (m)"), m_galleryWidthEdit);
    m_advancedForm->addRow(QStringLiteral("廊道高度 (m)"), m_galleryHeightEdit);
    m_advancedForm->addRow(QStringLiteral("坝基深度 (m)"), m_foundDepthEdit);
    m_advancedForm->addRow(QStringLiteral("上游外延 (m)"), m_foundUpExtEdit);
    m_advancedForm->addRow(QStringLiteral("下游外延 (m)"), m_foundDownExtEdit);
    m_advancedForm->addRow(QStringLiteral("基点 X (m)"), xEdit);
    m_advancedForm->addRow(QStringLiteral("基点 Y (m)"), yEdit);
    m_advancedForm->addRow(QStringLiteral("基点 Z (m)"), zEdit);

    // 4. Collapsed valley linking (auto-hidden when no other geometry exists)
    m_geoGroup = createCollapsibleGroup(QStringLiteral("河谷地形贴合联动"), this, m_geoForm, false);
    m_geologyCombo = new QComboBox(m_geoGroup);
    m_geoForm->addRow(QStringLiteral("目标地质体"), m_geologyCombo);

    // 5. Primary apply button
    auto* generateBtn = new QPushButton(QStringLiteral("生成3D坝体"), this);

    contentLayout->addWidget(diagramLabel);
    contentLayout->addWidget(mainGroup);
    contentLayout->addWidget(m_advancedGroup);
    contentLayout->addWidget(m_geoGroup);
    contentLayout->addWidget(generateBtn);
    contentLayout->addStretch(1);

    connect(m_enableUpstreamBreak, &QCheckBox::toggled, this, &GravityDamDialog::updateConditionalFields);
    connect(m_enableGallery, &QCheckBox::toggled, this, &GravityDamDialog::updateConditionalFields);
    connect(m_enableFoundation, &QCheckBox::toggled, this, &GravityDamDialog::updateConditionalFields);
    connect(m_geoGroup, &QGroupBox::toggled, this, &GravityDamDialog::onLinkGeologyToggled);
    connect(m_geologyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_geoGroup && m_geoGroup->isChecked())
            applyTargetGeologyDefaults();
    });
    connect(m_autoFitCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            syncAutoDerivedFields();
        updateDiagram();
    });
    connect(generateBtn, &QPushButton::clicked, this, &GravityDamDialog::onGenerate3DClicked);

    for (auto* edit : {heightEdit, crestWidthEdit, upstreamSlopeEdit, downstreamSlopeEdit,
                       lengthEdit, layerCountEdit})
    {
        connect(edit, &QLineEdit::textEdited, this, [this]() {
            if (m_autoFitCheck && m_autoFitCheck->isChecked())
                syncAutoDerivedFields();
            updateDiagram();
        });
    }
    for (auto* edit : {m_upstreamBreakRatioEdit, m_galleryWidthEdit, m_galleryHeightEdit,
                       m_foundDepthEdit, m_foundUpExtEdit, m_foundDownExtEdit, xEdit, yEdit, zEdit})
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

void GravityDamDialog::applyPreset(int index)
{
    double H = 80.0, Bt = 10.0, mu = 0.2, md = 0.75, L = 180.0;
    int N = 6;
    bool brk = false, gal = false, found = false;

    if (index == 1) // 折坡重力坝（含廊道与坝基）
    {
        H = 100.0; Bt = 12.0; mu = 0.2; md = 0.75; L = 200.0; N = 6;
        brk = true; gal = true; found = true;
    }

    {
        const QSignalBlocker b1(m_enableUpstreamBreak);
        const QSignalBlocker b2(m_enableGallery);
        const QSignalBlocker b3(m_enableFoundation);
        const QSignalBlocker b4(m_autoFitCheck);
        m_enableUpstreamBreak->setChecked(brk);
        m_enableGallery->setChecked(gal);
        m_enableFoundation->setChecked(found);
        m_autoFitCheck->setChecked(true);
    }

    heightEdit->setText(formatCleanNumber(H));
    crestWidthEdit->setText(formatCleanNumber(Bt));
    upstreamSlopeEdit->setText(formatCleanNumber(mu));
    downstreamSlopeEdit->setText(formatCleanNumber(md));
    lengthEdit->setText(formatCleanNumber(L));
    layerCountEdit->setText(QString::number(N));
    m_upstreamBreakRatioEdit->setText(QStringLiteral("0.5"));

    syncAutoDerivedFields();
    updateConditionalFields();
}

void GravityDamDialog::syncAutoDerivedFields()
{
    const double H = qMax(5.0, heightEdit->text().toDouble());
    m_galleryWidthEdit->setText(formatCleanNumber(std::clamp(H * 0.04, 2.0, 5.0), 1));
    m_galleryHeightEdit->setText(formatCleanNumber(std::clamp(H * 0.055, 2.5, 6.5), 1));
    m_foundDepthEdit->setText(formatCleanNumber(std::round(qMax(15.0, H * 0.50)), 1));
    m_foundUpExtEdit->setText(formatCleanNumber(std::round(qMax(20.0, H * 0.60)), 1));
    m_foundDownExtEdit->setText(formatCleanNumber(std::round(qMax(25.0, H * 0.75)), 1));
}

GravityDamParams GravityDamDialog::collectParams() const
{
    GravityDamParams p;
    p.height = heightEdit->text().toDouble();
    p.crestWidth = crestWidthEdit->text().toDouble();
    p.upstreamSlope = upstreamSlopeEdit->text().toDouble();
    p.downstreamSlope = downstreamSlopeEdit->text().toDouble();
    p.length = lengthEdit->text().toDouble();
    p.layerCount = qMax(1, layerCountEdit->text().toInt());
    p.x = xEdit->text().toDouble();
    p.y = yEdit->text().toDouble();
    p.z = zEdit->text().toDouble();
    p.enableUpstreamBreak = m_enableUpstreamBreak && m_enableUpstreamBreak->isChecked();
    p.upstreamBreakRatio = m_upstreamBreakRatioEdit->text().toDouble();
    p.enableGallery = m_enableGallery && m_enableGallery->isChecked();
    p.galleryWidth = m_galleryWidthEdit->text().toDouble();
    p.galleryHeight = m_galleryHeightEdit->text().toDouble();
    p.enableFoundation = m_enableFoundation && m_enableFoundation->isChecked();
    p.foundationDepth = m_foundDepthEdit->text().toDouble();
    p.foundationUpExtend = m_foundUpExtEdit->text().toDouble();
    p.foundationDownExtend = m_foundDownExtEdit->text().toDouble();
    return p;
}

void GravityDamDialog::updateConditionalFields()
{
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const bool hasBreak = m_enableUpstreamBreak && m_enableUpstreamBreak->isChecked();
    const bool hasGallery = m_enableGallery && m_enableGallery->isChecked();
    const bool hasFound = !linked && m_enableFoundation && m_enableFoundation->isChecked();

    if (m_mainForm)
    {
        m_mainForm->setRowVisible(layerCountEdit, !linked);
        m_mainForm->setRowVisible(m_enableFoundation, !linked);
    }

    if (m_advancedForm)
    {
        m_advancedForm->setRowVisible(m_upstreamBreakRatioEdit, hasBreak);
        m_advancedForm->setRowVisible(m_galleryWidthEdit, hasGallery);
        m_advancedForm->setRowVisible(m_galleryHeightEdit, hasGallery);
        m_advancedForm->setRowVisible(m_foundDepthEdit, hasFound);
        m_advancedForm->setRowVisible(m_foundUpExtEdit, hasFound);
        m_advancedForm->setRowVisible(m_foundDownExtEdit, hasFound);
    }

    updateDiagram();
}

QJsonObject GravityDamDialog::saveJson()
{
    QJsonObject state = collectParams().toJson();
    state[QStringLiteral("linkGeology")] = m_geoGroup ? m_geoGroup->isChecked() : false;
    state[QStringLiteral("targetGeology")] = m_geologyCombo ? m_geologyCombo->currentData().toString() : QString();
    return state;
}

void GravityDamDialog::loadJson(const QJsonObject& state)
{
    const GravityDamParams p = GravityDamParams::fromJson(state);
    {
        const QSignalBlocker b1(m_enableUpstreamBreak);
        const QSignalBlocker b2(m_enableGallery);
        const QSignalBlocker b3(m_enableFoundation);
        const QSignalBlocker b4(m_autoFitCheck);
        m_enableUpstreamBreak->setChecked(p.enableUpstreamBreak);
        m_enableGallery->setChecked(p.enableGallery);
        m_enableFoundation->setChecked(p.enableFoundation);
        m_autoFitCheck->setChecked(false);
    }

    heightEdit->setText(formatCleanNumber(p.height));
    crestWidthEdit->setText(formatCleanNumber(p.crestWidth));
    upstreamSlopeEdit->setText(formatCleanNumber(p.upstreamSlope));
    downstreamSlopeEdit->setText(formatCleanNumber(p.downstreamSlope));
    lengthEdit->setText(formatCleanNumber(p.length));
    layerCountEdit->setText(QString::number(p.layerCount));
    xEdit->setText(formatCleanNumber(p.x));
    yEdit->setText(formatCleanNumber(p.y));
    zEdit->setText(formatCleanNumber(p.z));
    m_upstreamBreakRatioEdit->setText(formatCleanNumber(p.upstreamBreakRatio));
    m_galleryWidthEdit->setText(formatCleanNumber(p.galleryWidth));
    m_galleryHeightEdit->setText(formatCleanNumber(p.galleryHeight));
    m_foundDepthEdit->setText(formatCleanNumber(p.foundationDepth));
    m_foundUpExtEdit->setText(formatCleanNumber(p.foundationUpExtend));
    m_foundDownExtEdit->setText(formatCleanNumber(p.foundationDownExtend));

    if (m_geoGroup && state.contains(QStringLiteral("linkGeology")))
        m_geoGroup->setChecked(state.value(QStringLiteral("linkGeology")).toBool());
    refreshGeologyCombo();
    if (m_geologyCombo && state.contains(QStringLiteral("targetGeology")))
    {
        const QSignalBlocker blocker(m_geologyCombo);
        const int idx = m_geologyCombo->findData(state.value(QStringLiteral("targetGeology")).toString());
        if (idx >= 0)
            m_geologyCombo->setCurrentIndex(idx);
    }

    updateConditionalFields();
}

void GravityDamDialog::applyTargetGeologyDefaults()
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
    if (xEdit)
        xEdit->setText(QString::number(cx, 'f', 1));
    if (yEdit)
        yEdit->setText(QString::number(cy, 'f', 1));
    if (zEdit)
        zEdit->setText(QString::number(cz, 'f', 1));

    const double targetH = (zmax - cz) * 1.05;
    if (heightEdit && heightEdit->text().toDouble() < targetH * 0.5)
        heightEdit->setText(QString::number(targetH, 'f', 1));
    const double targetL = (lengthEdit && lengthEdit->text().toDouble() < (ymax - ymin) * 0.3)
                               ? (ymax - ymin) * 0.6
                               : (lengthEdit ? lengthEdit->text().toDouble() : 400.0);
    if (lengthEdit)
        lengthEdit->setText(QString::number(targetL, 'f', 1));
}

void GravityDamDialog::refreshGeologyCombo()
{
    const int count = populateGeologyCombo(m_geologyCombo, m_uuid);
    if (m_geoGroup)
        m_geoGroup->setVisible(count > 0 || m_geoGroup->isChecked());
}

void GravityDamDialog::onLinkGeologyToggled(bool checked)
{
    if (checked)
    {
        refreshGeologyCombo();
        applyTargetGeologyDefaults();
    }
    updateConditionalFields();
}

void GravityDamDialog::showEvent(QShowEvent* event)
{
    BasePage::showEvent(event);
    refreshGeologyCombo();
    updateDiagram();
}

void GravityDamDialog::resizeEvent(QResizeEvent* event)
{
    BasePage::resizeEvent(event);
    updateDiagram();
}

void GravityDamDialog::updateDiagram()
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

    const GravityDamParams p = collectParams();
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const double H = qMax(1.0, p.height);
    const double Bt = qMax(1.0, p.crestWidth);
    const double mu = qMax(0.0, p.upstreamSlope);
    const double md = qMax(0.0, p.downstreamSlope);
    const double breakH = H * std::clamp(p.upstreamBreakRatio, 0.15, 0.85);
    const double upBaseW = (p.enableUpstreamBreak && mu > 1e-6) ? (breakH * mu) : (H * mu);
    const double downBaseW = H * md;
    const double baseW = upBaseW + Bt + downBaseW;

    const bool hasFound = !linked && p.enableFoundation && p.foundationDepth > 0.1;
    const double fDepth = hasFound ? p.foundationDepth : 0.0;
    const double fUp = hasFound ? qMax(0.0, p.foundationUpExtend) : 0.0;
    const double fDn = hasFound ? qMax(0.0, p.foundationDownExtend) : 0.0;

    const double minX = -fUp;
    const double maxX = baseW + fDn;
    const double minZ = -fDepth;
    const double maxZ = H;

    const double padL = 14.0, padR = 46.0, padT = 22.0, padB = 18.0;
    const double scale = qMin((w - padL - padR) / qMax(1.0, maxX - minX),
                              (h - padT - padB) / qMax(1.0, maxZ - minZ));
    const double ox = padL + 0.5 * ((w - padL - padR) - (maxX - minX) * scale) - minX * scale;
    const double oy = padT + 0.5 * ((h - padT - padB) - (maxZ - minZ) * scale) + maxZ * scale;

    auto toPx = [&](double x, double z) { return QPointF(ox + x * scale, oy - z * scale); };

    if (hasFound)
    {
        QRectF foundRect(toPx(-fUp, 0.0), toPx(baseW + fDn, -fDepth));
        painter.fillRect(foundRect, QColor(203, 213, 225));
        painter.setPen(QPen(QColor(100, 116, 139), 1.1));
        painter.drawRect(foundRect);
    }

    QPainterPath damPath;
    damPath.moveTo(toPx(0.0, 0.0));
    if (p.enableUpstreamBreak && mu > 1e-6)
        damPath.lineTo(toPx(upBaseW, breakH));
    damPath.lineTo(toPx(upBaseW, H));
    damPath.lineTo(toPx(upBaseW + Bt, H));
    damPath.lineTo(toPx(baseW, 0.0));
    damPath.closeSubpath();

    painter.fillPath(damPath, QColor(226, 232, 240));

    const int layers = qMax(1, p.layerCount);
    if (!linked && layers > 1)
    {
        painter.save();
        painter.setClipPath(damPath);
        painter.setPen(QPen(QColor(100, 116, 139, 140), 0.9, Qt::DashLine));
        for (int i = 1; i < layers; ++i)
        {
            const double z = H * static_cast<double>(i) / layers;
            painter.drawLine(toPx(0.0, z), toPx(baseW, z));
        }
        painter.restore();
    }

    painter.setPen(QPen(QColor(51, 65, 85), 1.5));
    painter.drawPath(damPath);

    if (p.enableGallery && p.galleryWidth > 0.1 && p.galleryHeight > 0.1)
    {
        const double gW = std::clamp(p.galleryWidth, 1.0, baseW * 0.25);
        const double gH = std::clamp(p.galleryHeight, 1.5, H * 0.25);
        const double gArch = std::min(gW * 0.35, gH * 0.35);
        const double gWall = std::max(gH - gArch, gH * 0.5);
        const double gCx = upBaseW + std::max(gW * 1.1, baseW * 0.14);
        const double gBaseZ = std::max(2.5, H * 0.08);

        QPainterPath gal;
        gal.moveTo(toPx(gCx - gW * 0.5, gBaseZ));
        gal.lineTo(toPx(gCx + gW * 0.5, gBaseZ));
        gal.lineTo(toPx(gCx + gW * 0.5, gBaseZ + gWall));
        gal.quadTo(toPx(gCx, gBaseZ + gWall + gArch * 1.5), toPx(gCx - gW * 0.5, gBaseZ + gWall));
        gal.closeSubpath();

        painter.fillPath(gal, QColor(248, 250, 252));
        painter.setPen(QPen(QColor(37, 99, 235), 1.2));
        painter.drawPath(gal);
    }

    // Direct dimension annotations
    drawDimV(painter, toPx(maxX, 0.0).x() + 5.0, toPx(0.0, H).y(), toPx(0.0, 0.0).y(),
             QStringLiteral("高%1m").arg(formatCleanNumber(H, 0)));
    drawDimH(painter, toPx(0.0, 0.0).x(), toPx(baseW, 0.0).x(),
             qMin(static_cast<double>(h - 8), toPx(0.0, -fDepth).y() + 10.0),
             QStringLiteral("底宽%1m").arg(formatCleanNumber(baseW, 0)));

    painter.setPen(QColor(51, 65, 85));
    QFont f = painter.font();
    f.setPointSize(8);
    painter.setFont(f);
    QStringList tags;
    tags << (p.enableUpstreamBreak ? QStringLiteral("折坡重力坝") : QStringLiteral("重力坝"));
    tags << QStringLiteral("1:%1").arg(formatCleanNumber(md, 2));
    if (p.enableGallery)
        tags << QStringLiteral("含廊道");
    if (hasFound)
        tags << QStringLiteral("含坝基");
    painter.drawText(QRectF(6, 2, w - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, tags.join(QStringLiteral(" · ")));

    diagramPixmap = pm;
    diagramLabel->setPixmap(diagramPixmap);
}

void GravityDamDialog::onPreview2DClicked()
{
    updateDiagram();
}

void GravityDamDialog::onGenerate3DClicked()
{
    updateDiagram();
    const GravityDamParams params = collectParams();

    if (m_geoGroup && m_geoGroup->isChecked())
    {
        const QString targetUuid = m_geologyCombo ? m_geologyCombo->currentData().toString() : QString();
        if (targetUuid.isEmpty())
        {
            QMessageBox::warning(this, tr("参数提示"), tr("请选择要关联的目标地质体。"));
            return;
        }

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
                if (qAbs(params.x) < 1.0 && qAbs(params.y) < 1.0 && (xmin > 10.0 || xmax < -10.0))
                    applyTargetGeologyDefaults();
            }
        }

        const GravityDamParams actualParams = collectParams();
        QString errorMsg;
        int contactCount = 0;
        if (!TemplateGeometryBuilder::recreateGravityDamLinked(
                m_uuid, getDisplayName(), targetUuid, actualParams,
                actualParams.x, actualParams.y, actualParams.z, &errorMsg, &contactCount))
        {
            QMessageBox::warning(this, tr("贴合失败"),
                                 tr("重力坝与河谷贴合布尔裁剪失败：%1").arg(errorMsg));
            return;
        }

        notifyTreeUpdated(m_uuid);
        notifyTreeUpdated(targetUuid);
        if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
            vis->render();

        QMessageBox::information(
            this, tr("贴合完成"),
            tr("重力坝已贴合起伏河谷地形，自动裁剪嵌入山体部分，生成基底贴合面 %1 个，已自动归入【重力坝基底接触面组】。")
                .arg(contactCount));
        return;
    }

    QString errorMsg;
    if (!TemplateGeometryBuilder::recreateGravityDam(m_uuid, getDisplayName(), params, &errorMsg))
    {
        QMessageBox::warning(this, tr("生成失败"),
                             errorMsg.isEmpty() ? tr("重力坝参数无效，无法生成三维实体。") : errorMsg);
        return;
    }

    notifyTreeUpdated(m_uuid);
    if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
        vis->render();
}

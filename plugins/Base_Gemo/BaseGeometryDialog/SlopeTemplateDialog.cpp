#include "SlopeTemplateDialog.h"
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

namespace
{
constexpr double kPi = 3.14159265358979323846;
}

SlopeTemplateDialog::SlopeTemplateDialog(QWidget* parent)
    : BasePage(PublicConstants::kPagePreprocessSlopeTemplate)
{
    Q_UNUSED(parent);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(4);

    auto* pageHeaderLabel = new QLabel(QStringLiteral("边坡参数模板"), this);
    pageHeaderLabel->setObjectName(QStringLiteral("pageHeaderLabel"));
    mainLayout->addWidget(pageHeaderLabel);

    auto* contentLayout = new QVBoxLayout();
    contentLayout->setObjectName(QStringLiteral("contentLayout"));
    contentLayout->setContentsMargins(8, 6, 8, 8);
    contentLayout->setSpacing(8);
    mainLayout->addLayout(contentLayout);

    auto* positiveValidator = new QDoubleValidator(0.01, 1.0e9, 3, this);
    auto* nonNegativeValidator = new QDoubleValidator(0.0, 1.0e9, 3, this);
    auto* ratioValidator = new QDoubleValidator(0.05, 10.0, 3, this);
    auto* coordValidator = new QDoubleValidator(-1.0e9, 1.0e9, 3, this);
    auto* angleValidator = new QDoubleValidator(3.0, 82.0, 2, this);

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

    hEdit = makeLineEdit(QStringLiteral("60"), positiveValidator, mainGroup);
    slopeRatioEdit = makeLineEdit(QStringLiteral("0.85"), ratioValidator, mainGroup);
    benchCountEdit = makeLineEdit(QStringLiteral("3"), new QIntValidator(1, 50, this), mainGroup);
    lenEdit = makeLineEdit(QStringLiteral("100"), positiveValidator, mainGroup);

    m_enableOverburden = new QCheckBox(QStringLiteral("含覆盖层 / 强风化层"), mainGroup);
    m_overburdenDepthEdit = makeLineEdit(QStringLiteral("9"), positiveValidator, mainGroup);
    m_enableWeakLayer = new QCheckBox(QStringLiteral("含倾斜软弱夹层"), mainGroup);
    m_weakDipAngleEdit = makeLineEdit(QStringLiteral("28"), angleValidator, mainGroup);

    m_mainForm->addRow(QStringLiteral("边坡高度 (m)"), hEdit);
    m_mainForm->addRow(QStringLiteral("单级坡比 (1:m)"), slopeRatioEdit);
    m_mainForm->addRow(QStringLiteral("台阶级数"), benchCountEdit);
    m_mainForm->addRow(QStringLiteral("模型厚度 (m)"), lenEdit);
    m_mainForm->addRow(m_enableOverburden);
    m_mainForm->addRow(QStringLiteral("覆盖层厚度 (m)"), m_overburdenDepthEdit);
    m_mainForm->addRow(m_enableWeakLayer);
    m_mainForm->addRow(QStringLiteral("夹层倾角 (°)"), m_weakDipAngleEdit);

    // 3. Collapsed advanced & boundary dimensions
    m_advancedGroup = createCollapsibleGroup(QStringLiteral("高级与边界尺寸"), this, m_advancedForm, false);
    m_advancedGroup->setObjectName(QStringLiteral("slopeAdvancedGroup"));
    m_advancedGroup->setToolTip(QStringLiteral("勾选仅展开平台外延与夹层细部尺寸，不影响已有参数生效。"));

    m_autoFitCheck = new QCheckBox(QStringLiteral("随主尺寸自动匹配"), m_advancedGroup);
    m_autoFitCheck->setChecked(true);
    topPlatformEdit = makeLineEdit(QStringLiteral("20"), nonNegativeValidator, m_advancedGroup);
    topPlatformEdit->setObjectName(QStringLiteral("topPlatformEdit"));
    benchWidthEdit = makeLineEdit(QStringLiteral("7"), nonNegativeValidator, m_advancedGroup);
    toeExtensionEdit = makeLineEdit(QStringLiteral("28"), nonNegativeValidator, m_advancedGroup);
    toeExtensionEdit->setObjectName(QStringLiteral("toeExtensionEdit"));
    baseHeightEdit = makeLineEdit(QStringLiteral("20"), positiveValidator, m_advancedGroup);
    baseHeightEdit->setObjectName(QStringLiteral("baseHeightEdit"));
    m_weakThicknessEdit = makeLineEdit(QStringLiteral("2"), positiveValidator, m_advancedGroup);
    m_weakToeElevEdit = makeLineEdit(QStringLiteral("5"), coordValidator, m_advancedGroup);

    m_advancedForm->addRow(m_autoFitCheck);
    m_advancedForm->addRow(QStringLiteral("坡顶平台宽 (m)"), topPlatformEdit);
    m_advancedForm->addRow(QStringLiteral("中间马道宽 (m)"), benchWidthEdit);
    m_advancedForm->addRow(QStringLiteral("坡脚外延 (m)"), toeExtensionEdit);
    m_advancedForm->addRow(QStringLiteral("基岩底厚 (m)"), baseHeightEdit);
    m_advancedForm->addRow(QStringLiteral("夹层厚度 (m)"), m_weakThicknessEdit);
    m_advancedForm->addRow(QStringLiteral("坡脚出露高程 (m)"), m_weakToeElevEdit);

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
    auto* generateButton = new QPushButton(QStringLiteral("生成边坡"), this);

    contentLayout->addWidget(diagramLabel);
    contentLayout->addWidget(mainGroup);
    contentLayout->addWidget(m_advancedGroup);
    contentLayout->addWidget(m_geoGroup);
    contentLayout->addWidget(generateButton);
    contentLayout->addStretch(1);

    // Signal wiring
    connect(m_enableOverburden, &QCheckBox::toggled, this, &SlopeTemplateDialog::updateConditionalFields);
    connect(m_enableWeakLayer, &QCheckBox::toggled, this, &SlopeTemplateDialog::updateConditionalFields);
    connect(m_geoGroup, &QGroupBox::toggled, this, &SlopeTemplateDialog::onLinkGeologyToggled);
    connect(m_geologyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_geoGroup && m_geoGroup->isChecked())
            applyTargetGeologyDefaults();
    });
    connect(m_autoFitCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            syncAutoDerivedFields();
        updateDiagram();
    });
    connect(generateButton, &QPushButton::clicked, this, &SlopeTemplateDialog::onGenerateClicked);

    for (auto* edit : {hEdit, slopeRatioEdit, benchCountEdit, lenEdit,
                       m_overburdenDepthEdit, m_weakDipAngleEdit})
    {
        connect(edit, &QLineEdit::textEdited, this, [this, edit]() {
            if ((edit == hEdit) && m_autoFitCheck && m_autoFitCheck->isChecked())
                syncAutoDerivedFields();
            updateDiagram();
        });
    }
    for (auto* edit : {topPlatformEdit, benchWidthEdit, toeExtensionEdit,
                       baseHeightEdit, m_weakThicknessEdit, m_weakToeElevEdit})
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

void SlopeTemplateDialog::applyPreset(int index)
{
    double H = 60.0, ratio = 0.85, L = 100.0;
    int N = 3;
    bool ob = false, wl = false;
    double obD = 9.0, dip = 28.0, wlT = 2.0, toeElev = 5.0;

    switch (index)
    {
    case 1: // 顺层软弱夹层边坡
        H = 60.0; ratio = 0.80; N = 3; L = 100.0;
        ob = false; wl = true; dip = 28.0; wlT = 2.0; toeElev = 5.0;
        break;
    case 2: // 上覆强风化层边坡
        H = 50.0; ratio = 1.00; N = 2; L = 100.0;
        ob = true; obD = 10.0; wl = false;
        break;
    case 3: // 复合地质边坡（覆盖+夹层）
        H = 65.0; ratio = 0.85; N = 3; L = 120.0;
        ob = true; obD = 8.0; wl = true; dip = 26.0; wlT = 2.2; toeElev = 5.0;
        break;
    case 0:
    default: // 多级均质岩质边坡
        H = 60.0; ratio = 0.75; N = 3; L = 100.0;
        ob = false; wl = false;
        break;
    }

    {
        const QSignalBlocker b1(m_enableOverburden);
        const QSignalBlocker b2(m_enableWeakLayer);
        const QSignalBlocker b3(m_autoFitCheck);
        m_enableOverburden->setChecked(ob);
        m_enableWeakLayer->setChecked(wl);
        m_autoFitCheck->setChecked(true);
    }

    hEdit->setText(formatCleanNumber(H));
    slopeRatioEdit->setText(formatCleanNumber(ratio));
    benchCountEdit->setText(QString::number(N));
    lenEdit->setText(formatCleanNumber(L));
    m_overburdenDepthEdit->setText(formatCleanNumber(obD));
    m_weakDipAngleEdit->setText(formatCleanNumber(dip));
    m_weakThicknessEdit->setText(formatCleanNumber(wlT));
    m_weakToeElevEdit->setText(formatCleanNumber(toeElev));

    syncAutoDerivedFields();
    updateConditionalFields();
}

void SlopeTemplateDialog::syncAutoDerivedFields()
{
    const double H = qMax(1.0, hEdit->text().toDouble());
    topPlatformEdit->setText(formatCleanNumber(std::round(qMax(6.0, H * 0.34)), 1));
    benchWidthEdit->setText(formatCleanNumber(std::round(qMax(2.0, H * 0.12)), 1));
    toeExtensionEdit->setText(formatCleanNumber(std::round(qMax(8.0, H * 0.45)), 1));
    baseHeightEdit->setText(formatCleanNumber(std::round(qMax(5.0, H * 0.34)), 1));
    m_weakThicknessEdit->setText(formatCleanNumber(std::clamp(H * 0.035, 0.8, 4.0), 1));
}

SlopeTemplateParams SlopeTemplateDialog::collectParams() const
{
    SlopeTemplateParams p;
    p.height = hEdit->text().toDouble();
    p.benchCount = qMax(1, benchCountEdit->text().toInt());
    const double slopeRatio = qMax(0.05, slopeRatioEdit->text().toDouble());
    p.stageWidth = (p.height / static_cast<double>(p.benchCount)) * slopeRatio;
    p.topPlatform = topPlatformEdit->text().toDouble();
    p.benchWidth = benchWidthEdit->text().toDouble();
    p.toeExtension = toeExtensionEdit->text().toDouble();
    p.baseHeight = baseHeightEdit->text().toDouble();
    p.length = lenEdit->text().toDouble();
    p.enableOverburden = m_enableOverburden && m_enableOverburden->isChecked();
    p.overburdenDepth = m_overburdenDepthEdit->text().toDouble();
    p.enableWeakLayer = m_enableWeakLayer && m_enableWeakLayer->isChecked();
    p.weakDipAngleDeg = m_weakDipAngleEdit->text().toDouble();
    p.weakThickness = m_weakThicknessEdit->text().toDouble();
    p.weakToeElevation = m_weakToeElevEdit->text().toDouble();
    return p;
}

void SlopeTemplateDialog::updateConditionalFields()
{
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const bool ob = !linked && m_enableOverburden && m_enableOverburden->isChecked();
    const bool wl = !linked && m_enableWeakLayer && m_enableWeakLayer->isChecked();

    if (m_mainForm)
    {
        m_mainForm->setRowVisible(m_enableOverburden, !linked);
        m_mainForm->setRowVisible(m_overburdenDepthEdit, ob);
        m_mainForm->setRowVisible(m_enableWeakLayer, !linked);
        m_mainForm->setRowVisible(m_weakDipAngleEdit, wl);
    }
    if (m_advancedForm)
    {
        m_advancedForm->setRowVisible(m_weakThicknessEdit, wl);
        m_advancedForm->setRowVisible(m_weakToeElevEdit, wl);
    }
    updateDiagram();
}

void SlopeTemplateDialog::applyTargetGeologyDefaults()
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
        m_posXEdit->setText(QString::number(xmin + (xmax - xmin) * 0.25, 'f', 1));
    if (m_posYEdit)
        m_posYEdit->setText(QString::number((ymin + ymax) * 0.5, 'f', 1));
    if (m_posZEdit)
        m_posZEdit->setText(QString::number(zmin + (zmax - zmin) * 0.4, 'f', 1));
    if (lenEdit && lenEdit->text().toDouble() < 100.0)
        lenEdit->setText(QString::number(qMax(100.0, (ymax - ymin) * 0.3), 'f', 1));
}

void SlopeTemplateDialog::refreshGeologyCombo()
{
    const int count = populateGeologyCombo(m_geologyCombo, m_uuid);
    if (m_geoGroup)
        m_geoGroup->setVisible(count > 0 || m_geoGroup->isChecked());
}

void SlopeTemplateDialog::onLinkGeologyToggled(bool checked)
{
    if (checked)
    {
        refreshGeologyCombo();
        applyTargetGeologyDefaults();
    }
    updateConditionalFields();
}

void SlopeTemplateDialog::showEvent(QShowEvent* event)
{
    BasePage::showEvent(event);
    refreshGeologyCombo();
    updateDiagram();
}

QJsonObject SlopeTemplateDialog::saveJson()
{
    QJsonObject object = collectParams().toJson();
    object[QStringLiteral("linkGeology")] = m_geoGroup ? m_geoGroup->isChecked() : false;
    object[QStringLiteral("targetGeology")] = m_geologyCombo ? m_geologyCombo->currentData().toString() : QString();
    object[QStringLiteral("posX")] = m_posXEdit ? m_posXEdit->text().toDouble() : 0.0;
    object[QStringLiteral("posY")] = m_posYEdit ? m_posYEdit->text().toDouble() : 0.0;
    object[QStringLiteral("posZ")] = m_posZEdit ? m_posZEdit->text().toDouble() : 0.0;
    return object;
}

void SlopeTemplateDialog::loadJson(const QJsonObject& object)
{
    const SlopeTemplateParams p = SlopeTemplateParams::fromJson(object);
    const double stageH = qMax(0.01, p.height / static_cast<double>(qMax(1, p.benchCount)));
    const double slopeRatio = p.stageWidth / stageH;

    {
        const QSignalBlocker b1(m_enableOverburden);
        const QSignalBlocker b2(m_enableWeakLayer);
        const QSignalBlocker b3(m_autoFitCheck);
        m_enableOverburden->setChecked(p.enableOverburden);
        m_enableWeakLayer->setChecked(p.enableWeakLayer);
        m_autoFitCheck->setChecked(false);
    }

    hEdit->setText(formatCleanNumber(p.height));
    slopeRatioEdit->setText(formatCleanNumber(slopeRatio, 2));
    benchCountEdit->setText(QString::number(p.benchCount));
    lenEdit->setText(formatCleanNumber(p.length));
    topPlatformEdit->setText(formatCleanNumber(p.topPlatform));
    benchWidthEdit->setText(formatCleanNumber(p.benchWidth));
    toeExtensionEdit->setText(formatCleanNumber(p.toeExtension));
    baseHeightEdit->setText(formatCleanNumber(p.baseHeight));
    m_overburdenDepthEdit->setText(formatCleanNumber(p.overburdenDepth));
    m_weakDipAngleEdit->setText(formatCleanNumber(p.weakDipAngleDeg));
    m_weakThicknessEdit->setText(formatCleanNumber(p.weakThickness));
    m_weakToeElevEdit->setText(formatCleanNumber(p.weakToeElevation));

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

void SlopeTemplateDialog::resizeEvent(QResizeEvent* event)
{
    BasePage::resizeEvent(event);
    updateDiagram();
}

void SlopeTemplateDialog::updateDiagram()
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

    const SlopeTemplateParams p = collectParams();
    const bool linked = m_geoGroup && m_geoGroup->isChecked();
    const double H = qMax(1.0, p.height);
    const double topW = qMax(0.0, p.topPlatform);
    const double bMid = qMax(0.0, p.benchWidth);
    const double ws = qMax(0.5, p.stageWidth);
    const double toe = qMax(0.0, p.toeExtension);
    const double baseH = qMax(1.0, p.baseHeight);
    const int N = qMax(1, p.benchCount);

    QVector<QPointF> pts;
    pts << QPointF(0.0, -baseH) << QPointF(0.0, H);
    double x = 0.0;
    double z = H;
    const double dz = H / N;
    if (topW > 1e-6) { x += topW; pts << QPointF(x, z); }
    for (int i = 0; i < N; ++i)
    {
        x += ws;
        z = qMax(0.0, H - (i + 1) * dz);
        pts << QPointF(x, z);
        if (i != N - 1 && bMid > 1e-6) { x += bMid; pts << QPointF(x, z); }
    }
    const double toeX = x;
    if (toe > 1e-6) { x += toe; pts << QPointF(x, 0.0); }
    pts << QPointF(x, -baseH);

    const double maxX = qMax(1.0, x);
    const double padL = 14.0, padR = 46.0, padT = 22.0, padB = 14.0;
    const double scale = qMin((w - padL - padR) / maxX, (h - padT - padB) / (H + baseH));
    const double ox = padL + 0.5 * ((w - padL - padR) - maxX * scale);
    const double oy = padT + 0.5 * ((h - padT - padB) - (H + baseH) * scale) + H * scale;

    auto toPx = [&](double px, double pz) { return QPointF(ox + px * scale, oy - pz * scale); };

    QPainterPath slopePath;
    for (int i = 0; i < pts.size(); ++i)
    {
        if (i == 0)
            slopePath.moveTo(toPx(pts[i].x(), pts[i].y()));
        else
            slopePath.lineTo(toPx(pts[i].x(), pts[i].y()));
    }
    slopePath.closeSubpath();

    painter.fillPath(slopePath, QColor(214, 224, 234));

    if (!linked)
    {
        painter.save();
        painter.setClipPath(slopePath);

        if (p.enableOverburden && p.overburdenDepth > 0.1)
        {
            const double zSplit = H - p.overburdenDepth;
            QRectF obRect(toPx(-10.0, H + 10.0), toPx(maxX + 10.0, zSplit));
            painter.fillRect(obRect, QColor(222, 184, 135, 165));
            painter.setPen(QPen(QColor(146, 64, 14), 1.1, Qt::DashLine));
            painter.drawLine(toPx(-10.0, zSplit), toPx(maxX + 10.0, zSplit));
        }

        if (p.enableWeakLayer && p.weakThickness > 0.05)
        {
            const double dipRad = std::clamp(p.weakDipAngleDeg, 3.0, 82.0) * kPi / 180.0;
            const double zRef = std::clamp(p.weakToeElevation, -baseH * 0.8, H * 0.85);
            const double nx = std::sin(dipRad);
            const double nz = std::cos(dipRad);
            const double tx = nz;
            const double tz = -nx;
            const double halfT = 0.5 * p.weakThickness;
            const double spanL = std::hypot(maxX, H + baseH) * 1.4;

            QPolygonF band;
            band << toPx(toeX + nx * halfT - tx * spanL, zRef + nz * halfT - tz * spanL)
                 << toPx(toeX + nx * halfT + tx * spanL, zRef + nz * halfT + tz * spanL)
                 << toPx(toeX - nx * halfT + tx * spanL, zRef - nz * halfT + tz * spanL)
                 << toPx(toeX - nx * halfT - tx * spanL, zRef - nz * halfT - tz * spanL);
            painter.setPen(QPen(QColor(194, 65, 12), 1.1));
            painter.setBrush(QColor(251, 146, 60, 210));
            painter.drawPolygon(band);
        }
        painter.restore();
    }

    painter.setPen(QPen(QColor(51, 65, 85), 1.5));
    painter.drawPath(slopePath);

    // Direct dimension annotations
    drawDimV(painter, toPx(maxX, 0.0).x() + 5.0, toPx(0.0, H).y(), toPx(0.0, 0.0).y(),
             QStringLiteral("高%1m").arg(formatCleanNumber(H, 0)));

    painter.setPen(QColor(51, 65, 85));
    QFont f = painter.font();
    f.setPointSize(8);
    painter.setFont(f);
    QStringList tags;
    tags << QStringLiteral("%1级 · 坡比1:%2").arg(N).arg(formatCleanNumber(slopeRatioEdit->text().toDouble(), 2));
    if (!linked && p.enableOverburden)
        tags << QStringLiteral("覆盖层");
    if (!linked && p.enableWeakLayer)
        tags << QStringLiteral("夹层%1°").arg(formatCleanNumber(p.weakDipAngleDeg, 0));
    painter.drawText(QRectF(6, 2, w - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, tags.join(QStringLiteral(" · ")));

    diagramPixmap = pm;
    diagramLabel->setPixmap(diagramPixmap);
}

void SlopeTemplateDialog::onPreviewClicked()
{
    updateDiagram();
}

void SlopeTemplateDialog::onGenerateClicked()
{
    updateDiagram();
    const SlopeTemplateParams params = collectParams();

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
        if (!TemplateGeometryBuilder::recreateSlopeLinked(
                m_uuid, getDisplayName(), targetUuid, params, posX, posY, posZ, &errorMsg, &newFaces))
        {
            QMessageBox::warning(this, tr("开挖失败"), tr("边坡开挖布尔裁剪失败：%1").arg(errorMsg));
            return;
        }

        notifyTreeUpdated(m_uuid);
        notifyTreeUpdated(targetUuid);
        if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
            vis->render();

        QMessageBox::information(
            this, tr("开挖完成"),
            tr("已在目标地质体中成功切出边坡，新产生边坡开挖面 %1 个，已自动归入【边坡开挖面组】。")
                .arg(newFaces));
        return;
    }

    QString errorMsg;
    if (!TemplateGeometryBuilder::recreateSlope(m_uuid, getDisplayName(), params, &errorMsg))
    {
        QMessageBox::warning(this, tr("生成失败"),
                             errorMsg.isEmpty() ? tr("边坡参数无效，无法生成三维实体。") : errorMsg);
        return;
    }

    notifyTreeUpdated(m_uuid);
    if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
        vis->render();
}

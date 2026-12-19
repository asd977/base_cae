#include "SeepageTemplateDialog.h"
#include "TemplateDialogHelpers.h"

#include <PublicConstants.h>
#include <ServiceRegistry.h>
#include <services/VisualWidgetService.h>

#include <QDoubleValidator>
#include <QFrame>
#include <QIntValidator>
#include <QJsonObject>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace TemplateDialogHelpers;

SeepageTemplateDialog::SeepageTemplateDialog(QWidget* parent)
    : BasePage(PublicConstants::kPagePreprocessSeepageTemplate)
{
    Q_UNUSED(parent);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(4);

    auto* pageHeaderLabel = new QLabel(QStringLiteral("渗流与防渗模板"), this);
    pageHeaderLabel->setObjectName(QStringLiteral("pageHeaderLabel"));
    mainLayout->addWidget(pageHeaderLabel);

    auto* contentLayout = new QVBoxLayout();
    contentLayout->setObjectName(QStringLiteral("contentLayout"));
    contentLayout->setContentsMargins(8, 6, 8, 8);
    contentLayout->setSpacing(8);
    mainLayout->addLayout(contentLayout);

    auto* posValidator = new QDoubleValidator(0.05, 1.0e9, 3, this);
    auto* ratioValidator = new QDoubleValidator(0.15, 0.85, 3, this);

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

    m_typeCombo = new QComboBox(mainGroup);
    m_typeCombo->setObjectName(QStringLiteral("seepageTypeCombo"));
    m_typeCombo->addItem(QStringLiteral("坝基防渗墙渗流"), static_cast<int>(SeepageTemplateType::CutoffFoundation));
    m_typeCombo->addItem(QStringLiteral("深基坑止水帷幕降水"), static_cast<int>(SeepageTemplateType::ExcavationPit));
    m_typeCombo->addItem(QStringLiteral("岩基灌浆帷幕 + 排水孔幕"), static_cast<int>(SeepageTemplateType::DrainageCurtain));

    m_lengthEdit = makeLineEdit(QStringLiteral("120"), posValidator, mainGroup);
    m_depthEdit = makeLineEdit(QStringLiteral("40"), posValidator, mainGroup);
    m_thicknessEdit = makeLineEdit(QStringLiteral("30"), posValidator, mainGroup);
    m_cutoffDepthEdit = makeLineEdit(QStringLiteral("24"), posValidator, mainGroup);
    m_pitWidthEdit = makeLineEdit(QStringLiteral("36"), posValidator, mainGroup);
    m_pitDepthEdit = makeLineEdit(QStringLiteral("12"), posValidator, mainGroup);
    m_drainHoleCountEdit = makeLineEdit(QStringLiteral("3"), new QIntValidator(1, 12, this), mainGroup);

    m_enableTwoLayer = new QCheckBox(QStringLiteral("双层渗透地基 / 土层"), mainGroup);
    m_enableTwoLayer->setChecked(true);
    m_enableDrainBlanket = new QCheckBox(QStringLiteral("含下游排水褥垫"), mainGroup);
    m_enableDrainBlanket->setChecked(true);

    m_mainForm->addRow(QStringLiteral("渗流模型类型"), m_typeCombo);
    m_mainForm->addRow(QStringLiteral("渗流区总长 (m)"), m_lengthEdit);
    m_mainForm->addRow(QStringLiteral("地基总深度 (m)"), m_depthEdit);
    m_mainForm->addRow(QStringLiteral("纵向厚度 (m)"), m_thicknessEdit);
    m_mainForm->addRow(QStringLiteral("防渗墙深 (m)"), m_cutoffDepthEdit);
    m_mainForm->addRow(QStringLiteral("基坑开挖宽 (m)"), m_pitWidthEdit);
    m_mainForm->addRow(QStringLiteral("基坑开挖深 (m)"), m_pitDepthEdit);
    m_mainForm->addRow(QStringLiteral("排水孔数量"), m_drainHoleCountEdit);
    m_mainForm->addRow(m_enableTwoLayer);
    m_mainForm->addRow(m_enableDrainBlanket);

    // 3. Collapsed advanced dimensions
    m_advancedGroup = createCollapsibleGroup(QStringLiteral("高级与防渗细部"), this, m_advancedForm, false);
    m_advancedGroup->setObjectName(QStringLiteral("seepageAdvancedGroup"));
    m_advancedGroup->setToolTip(QStringLiteral("勾选仅展开防渗墙厚度、排水孔半径与分层深度，不影响已有参数生效。"));

    m_autoFitCheck = new QCheckBox(QStringLiteral("随主尺寸自动匹配"), m_advancedGroup);
    m_autoFitCheck->setChecked(true);
    m_upperLayerDepthEdit = makeLineEdit(QStringLiteral("18"), posValidator, m_advancedGroup);
    m_cutoffThicknessEdit = makeLineEdit(QStringLiteral("1.5"), posValidator, m_advancedGroup);
    m_cutoffPosRatioEdit = makeLineEdit(QStringLiteral("0.4"), ratioValidator, m_advancedGroup);
    m_drainLengthEdit = makeLineEdit(QStringLiteral("25"), posValidator, m_advancedGroup);
    m_drainThicknessEdit = makeLineEdit(QStringLiteral("2"), posValidator, m_advancedGroup);
    m_drainHoleRadiusEdit = makeLineEdit(QStringLiteral("0.6"), posValidator, m_advancedGroup);
    m_drainHoleDepthEdit = makeLineEdit(QStringLiteral("20"), posValidator, m_advancedGroup);

    m_advancedForm->addRow(m_autoFitCheck);
    m_advancedForm->addRow(QStringLiteral("上层透水厚 (m)"), m_upperLayerDepthEdit);
    m_advancedForm->addRow(QStringLiteral("防渗墙厚 (m)"), m_cutoffThicknessEdit);
    m_advancedForm->addRow(QStringLiteral("防渗墙位置比"), m_cutoffPosRatioEdit);
    m_advancedForm->addRow(QStringLiteral("排水褥垫长 (m)"), m_drainLengthEdit);
    m_advancedForm->addRow(QStringLiteral("排水褥垫厚 (m)"), m_drainThicknessEdit);
    m_advancedForm->addRow(QStringLiteral("排水孔半径 (m)"), m_drainHoleRadiusEdit);
    m_advancedForm->addRow(QStringLiteral("排水孔深度 (m)"), m_drainHoleDepthEdit);

    // 4. Primary apply button
    auto* generateButton = new QPushButton(QStringLiteral("生成渗流模型"), this);

    contentLayout->addWidget(diagramLabel);
    contentLayout->addWidget(mainGroup);
    contentLayout->addWidget(m_advancedGroup);
    contentLayout->addWidget(generateButton);
    contentLayout->addStretch(1);

    connect(m_typeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SeepageTemplateDialog::updateConditionalFields);
    connect(m_enableTwoLayer, &QCheckBox::toggled, this, &SeepageTemplateDialog::updateConditionalFields);
    connect(m_enableDrainBlanket, &QCheckBox::toggled, this, &SeepageTemplateDialog::updateConditionalFields);
    connect(m_autoFitCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            syncAutoDerivedFields();
        updateDiagram();
    });
    connect(generateButton, &QPushButton::clicked, this, &SeepageTemplateDialog::onGenerateClicked);

    for (auto* edit : {m_lengthEdit, m_depthEdit, m_thicknessEdit, m_cutoffDepthEdit,
                       m_pitWidthEdit, m_pitDepthEdit, m_drainHoleCountEdit})
    {
        connect(edit, &QLineEdit::textEdited, this, [this]() {
            if (m_autoFitCheck && m_autoFitCheck->isChecked())
                syncAutoDerivedFields();
            updateDiagram();
        });
    }
    for (auto* edit : {m_upperLayerDepthEdit, m_cutoffThicknessEdit, m_cutoffPosRatioEdit,
                       m_drainLengthEdit, m_drainThicknessEdit, m_drainHoleRadiusEdit, m_drainHoleDepthEdit})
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

    updateConditionalFields();
}

void SeepageTemplateDialog::applyPreset(int presetIndex)
{
    SeepageTemplateParams p;
    switch (presetIndex)
    {
    case 1: // 深基坑止水帷幕降水
        p.seepageType = SeepageTemplateType::ExcavationPit;
        p.length = 120.0; p.depth = 42.0; p.thickness = 30.0;
        p.pitWidth = 36.0; p.pitDepth = 12.0;
        p.cutoffDepth = 24.0; p.cutoffThickness = 1.2;
        p.enableTwoLayer = true; p.upperLayerDepth = 20.0;
        break;
    case 2: // 岩基灌浆帷幕 + 排水孔幕
        p.seepageType = SeepageTemplateType::DrainageCurtain;
        p.length = 120.0; p.depth = 45.0; p.thickness = 36.0;
        p.cutoffDepth = 28.0; p.cutoffThickness = 2.0; p.cutoffPosRatio = 0.35;
        p.drainHoleCount = 3; p.drainHoleRadius = 0.6; p.drainHoleDepth = 22.0;
        p.enableTwoLayer = true; p.upperLayerDepth = 20.0;
        break;
    case 0:
    default: // 坝基防渗墙渗流
        p.seepageType = SeepageTemplateType::CutoffFoundation;
        p.length = 120.0; p.depth = 40.0; p.thickness = 30.0;
        p.cutoffDepth = 24.0; p.cutoffThickness = 1.5; p.cutoffPosRatio = 0.40;
        p.enableTwoLayer = true; p.upperLayerDepth = 18.0;
        p.enableDrainBlanket = true; p.drainLength = 25.0; p.drainThickness = 2.0;
        break;
    }

    {
        const QSignalBlocker b1(m_typeCombo);
        const QSignalBlocker b2(m_enableTwoLayer);
        const QSignalBlocker b3(m_enableDrainBlanket);
        const QSignalBlocker b4(m_autoFitCheck);
        m_typeCombo->setCurrentIndex(m_typeCombo->findData(static_cast<int>(p.seepageType)));
        m_enableTwoLayer->setChecked(p.enableTwoLayer);
        m_enableDrainBlanket->setChecked(p.enableDrainBlanket);
        m_autoFitCheck->setChecked(true);
    }

    m_lengthEdit->setText(formatCleanNumber(p.length));
    m_depthEdit->setText(formatCleanNumber(p.depth));
    m_thicknessEdit->setText(formatCleanNumber(p.thickness));
    m_cutoffDepthEdit->setText(formatCleanNumber(p.cutoffDepth));
    m_pitWidthEdit->setText(formatCleanNumber(p.pitWidth));
    m_pitDepthEdit->setText(formatCleanNumber(p.pitDepth));
    m_drainHoleCountEdit->setText(QString::number(p.drainHoleCount));
    m_upperLayerDepthEdit->setText(formatCleanNumber(p.upperLayerDepth));
    m_cutoffThicknessEdit->setText(formatCleanNumber(p.cutoffThickness));
    m_cutoffPosRatioEdit->setText(formatCleanNumber(p.cutoffPosRatio));
    m_drainLengthEdit->setText(formatCleanNumber(p.drainLength));
    m_drainThicknessEdit->setText(formatCleanNumber(p.drainThickness));
    m_drainHoleRadiusEdit->setText(formatCleanNumber(p.drainHoleRadius));
    m_drainHoleDepthEdit->setText(formatCleanNumber(p.drainHoleDepth));

    updateConditionalFields();
}

void SeepageTemplateDialog::syncAutoDerivedFields()
{
    const double L = qMax(10.0, m_lengthEdit->text().toDouble());
    const double D = qMax(5.0, m_depthEdit->text().toDouble());
    const double cwD = qMax(2.0, m_cutoffDepthEdit->text().toDouble());
    m_upperLayerDepthEdit->setText(formatCleanNumber(std::round(D * 0.45), 1));
    m_cutoffThicknessEdit->setText(formatCleanNumber(std::clamp(L * 0.015, 0.8, 3.0), 2));
    m_drainLengthEdit->setText(formatCleanNumber(std::round(L * 0.22), 1));
    m_drainThicknessEdit->setText(formatCleanNumber(std::clamp(D * 0.05, 1.0, 3.5), 1));
    m_drainHoleDepthEdit->setText(formatCleanNumber(std::round(std::min(D * 0.65, cwD * 0.85)), 1));
}

SeepageTemplateParams SeepageTemplateDialog::collectParams() const
{
    SeepageTemplateParams p;
    p.seepageType = static_cast<SeepageTemplateType>(m_typeCombo ? m_typeCombo->currentData().toInt() : 0);
    p.length = m_lengthEdit->text().toDouble();
    p.depth = m_depthEdit->text().toDouble();
    p.thickness = m_thicknessEdit->text().toDouble();
    p.enableTwoLayer = m_enableTwoLayer && m_enableTwoLayer->isChecked();
    p.upperLayerDepth = m_upperLayerDepthEdit->text().toDouble();
    p.cutoffThickness = m_cutoffThicknessEdit->text().toDouble();
    p.cutoffDepth = m_cutoffDepthEdit->text().toDouble();
    p.cutoffPosRatio = m_cutoffPosRatioEdit->text().toDouble();
    p.enableDrainBlanket = m_enableDrainBlanket && m_enableDrainBlanket->isChecked();
    p.drainLength = m_drainLengthEdit->text().toDouble();
    p.drainThickness = m_drainThicknessEdit->text().toDouble();
    p.pitWidth = m_pitWidthEdit->text().toDouble();
    p.pitDepth = m_pitDepthEdit->text().toDouble();
    p.drainHoleCount = qBound(1, m_drainHoleCountEdit->text().toInt(), 12);
    p.drainHoleRadius = m_drainHoleRadiusEdit->text().toDouble();
    p.drainHoleDepth = m_drainHoleDepthEdit->text().toDouble();
    return p;
}

void SeepageTemplateDialog::updateConditionalFields()
{
    const auto type = static_cast<SeepageTemplateType>(m_typeCombo ? m_typeCombo->currentData().toInt() : 0);
    const bool isCutoff = (type == SeepageTemplateType::CutoffFoundation);
    const bool isPit = (type == SeepageTemplateType::ExcavationPit);
    const bool isCurtain = (type == SeepageTemplateType::DrainageCurtain);
    const bool twoLayer = m_enableTwoLayer && m_enableTwoLayer->isChecked();
    const bool hasDrain = isCutoff && m_enableDrainBlanket && m_enableDrainBlanket->isChecked();

    if (m_mainForm)
    {
        if (auto* cwLbl = qobject_cast<QLabel*>(m_mainForm->labelForField(m_cutoffDepthEdit)))
            cwLbl->setText(isPit ? QStringLiteral("止水帷幕深 (m)")
                                 : (isCurtain ? QStringLiteral("灌浆帷幕深 (m)") : QStringLiteral("防渗墙深 (m)")));
        m_mainForm->setRowVisible(m_pitWidthEdit, isPit);
        m_mainForm->setRowVisible(m_pitDepthEdit, isPit);
        m_mainForm->setRowVisible(m_drainHoleCountEdit, isCurtain);
        m_mainForm->setRowVisible(m_enableDrainBlanket, isCutoff);
    }

    if (m_advancedForm)
    {
        m_advancedForm->setRowVisible(m_upperLayerDepthEdit, twoLayer);
        m_advancedForm->setRowVisible(m_cutoffPosRatioEdit, !isPit);
        m_advancedForm->setRowVisible(m_drainLengthEdit, hasDrain);
        m_advancedForm->setRowVisible(m_drainThicknessEdit, hasDrain);
        m_advancedForm->setRowVisible(m_drainHoleRadiusEdit, isCurtain);
        m_advancedForm->setRowVisible(m_drainHoleDepthEdit, isCurtain);
    }

    updateDiagram();
}

QJsonObject SeepageTemplateDialog::saveJson()
{
    return collectParams().toJson();
}

void SeepageTemplateDialog::loadJson(const QJsonObject& obj)
{
    const SeepageTemplateParams p = SeepageTemplateParams::fromJson(obj);
    {
        const QSignalBlocker b1(m_typeCombo);
        const QSignalBlocker b2(m_enableTwoLayer);
        const QSignalBlocker b3(m_enableDrainBlanket);
        const QSignalBlocker b4(m_autoFitCheck);
        const int idx = m_typeCombo->findData(static_cast<int>(p.seepageType));
        if (idx >= 0)
            m_typeCombo->setCurrentIndex(idx);
        m_enableTwoLayer->setChecked(p.enableTwoLayer);
        m_enableDrainBlanket->setChecked(p.enableDrainBlanket);
        m_autoFitCheck->setChecked(false);
    }

    m_lengthEdit->setText(formatCleanNumber(p.length));
    m_depthEdit->setText(formatCleanNumber(p.depth));
    m_thicknessEdit->setText(formatCleanNumber(p.thickness));
    m_cutoffDepthEdit->setText(formatCleanNumber(p.cutoffDepth));
    m_pitWidthEdit->setText(formatCleanNumber(p.pitWidth));
    m_pitDepthEdit->setText(formatCleanNumber(p.pitDepth));
    m_drainHoleCountEdit->setText(QString::number(p.drainHoleCount));
    m_upperLayerDepthEdit->setText(formatCleanNumber(p.upperLayerDepth));
    m_cutoffThicknessEdit->setText(formatCleanNumber(p.cutoffThickness));
    m_cutoffPosRatioEdit->setText(formatCleanNumber(p.cutoffPosRatio));
    m_drainLengthEdit->setText(formatCleanNumber(p.drainLength));
    m_drainThicknessEdit->setText(formatCleanNumber(p.drainThickness));
    m_drainHoleRadiusEdit->setText(formatCleanNumber(p.drainHoleRadius));
    m_drainHoleDepthEdit->setText(formatCleanNumber(p.drainHoleDepth));

    updateConditionalFields();
}

void SeepageTemplateDialog::showEvent(QShowEvent* event)
{
    BasePage::showEvent(event);
    updateDiagram();
}

void SeepageTemplateDialog::resizeEvent(QResizeEvent* event)
{
    BasePage::resizeEvent(event);
    updateDiagram();
}

void SeepageTemplateDialog::updateDiagram()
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

    const SeepageTemplateParams p = collectParams();
    const double L = qMax(10.0, p.length);
    const double D = qMax(5.0, p.depth);

    const double padL = 14.0, padR = 46.0, padT = 24.0, padB = 20.0;
    const double scale = qMin((w - padL - padR) / L, (h - padT - padB) / D);
    const double ox = padL + 0.5 * ((w - padL - padR) - L * scale);
    const double oy = padT + 0.5 * ((h - padT - padB) - D * scale);

    auto toPx = [&](double x, double z) { return QPointF(ox + x * scale, oy - z * scale); };

    // Base soil/rock domain
    QRectF domainRect(toPx(0.0, 0.0), toPx(L, -D));
    painter.fillRect(domainRect, QColor(199, 210, 224));

    if (p.enableTwoLayer && p.upperLayerDepth > 1.0 && p.upperLayerDepth < D - 1.0)
    {
        QRectF upperRect(toPx(0.0, 0.0), toPx(L, -p.upperLayerDepth));
        painter.fillRect(upperRect, QColor(226, 232, 240));
        painter.setPen(QPen(QColor(100, 116, 139), 1.0, Qt::DashLine));
        painter.drawLine(toPx(0.0, -p.upperLayerDepth), toPx(L, -p.upperLayerDepth));
    }

    if (p.seepageType == SeepageTemplateType::CutoffFoundation)
    {
        const double cwT = qMax(2.5 / qMax(0.1, scale), p.cutoffThickness);
        const double cwD = std::clamp(p.cutoffDepth, 1.0, D);
        const double cwX = std::clamp(L * p.cutoffPosRatio, cwT, L - cwT);
        QRectF wallRect(toPx(cwX - 0.5 * cwT, 0.0), toPx(cwX + 0.5 * cwT, -cwD));
        painter.fillRect(wallRect, QColor(220, 38, 38, 220));

        if (p.enableDrainBlanket)
        {
            const double dLen = std::clamp(p.drainLength, 2.0, L - cwX - cwT);
            const double dTh = std::clamp(p.drainThickness, 0.5, D * 0.25);
            QRectF drRect(toPx(L - dLen, 0.0), toPx(L, -dTh));
            painter.fillRect(drRect, QColor(59, 130, 246, 190));
        }

        // Upstream hydraulic head arrow hint
        painter.setPen(QPen(QColor(37, 99, 235), 1.6));
        painter.drawLine(toPx(0.0, 0.0) - QPointF(0, 4), toPx(cwX - 0.5 * cwT, 0.0) - QPointF(0, 4));
    }
    else if (p.seepageType == SeepageTemplateType::ExcavationPit)
    {
        const double pitW = std::clamp(p.pitWidth, 4.0, L * 0.65);
        const double pitD = std::clamp(p.pitDepth, 2.0, D * 0.65);
        const double sideM = 0.5 * (L - pitW);
        const double cwT = qMax(2.5 / qMax(0.1, scale), p.cutoffThickness);
        const double cwD = std::clamp(std::max(p.cutoffDepth, pitD + 3.0), pitD + 2.0, D);

        QRectF pitRect(toPx(sideM, 0.0), toPx(sideM + pitW, -pitD));
        painter.fillRect(pitRect, QColor(248, 250, 252));
        painter.setPen(QPen(QColor(51, 65, 85), 1.2));
        painter.drawRect(pitRect);

        painter.fillRect(QRectF(toPx(sideM - cwT, 0.0), toPx(sideM, -cwD)), QColor(220, 38, 38, 220));
        painter.fillRect(QRectF(toPx(sideM + pitW, 0.0), toPx(sideM + pitW + cwT, -cwD)), QColor(220, 38, 38, 220));
    }
    else
    {
        const double cwT = qMax(2.5 / qMax(0.1, scale), p.cutoffThickness);
        const double cwD = std::clamp(p.cutoffDepth, 2.0, D);
        const double cwX = std::clamp(L * p.cutoffPosRatio, cwT + 3.0, L * 0.60);
        painter.fillRect(QRectF(toPx(cwX - 0.5 * cwT, 0.0), toPx(cwX + 0.5 * cwT, -cwD)), QColor(220, 38, 38, 215));

        const double holeX = std::min(L - 4.0, cwX + 0.5 * cwT + std::max(5.0, L * 0.12));
        const double holeD = std::clamp(p.drainHoleDepth, 2.0, D - 1.5);
        painter.setPen(QPen(QColor(37, 99, 235), 2.2, Qt::DashLine));
        painter.drawLine(toPx(holeX, 0.0), toPx(holeX, -holeD));
    }

    painter.setPen(QPen(QColor(51, 65, 85), 1.4));
    painter.drawRect(domainRect);

    drawDimV(painter, domainRect.right() + 5.0, domainRect.top(), domainRect.bottom(),
             QStringLiteral("深%1m").arg(formatCleanNumber(D, 0)));
    drawDimH(painter, domainRect.left(), domainRect.right(),
             qMin(static_cast<double>(h - 8), domainRect.bottom() + 10.0),
             QStringLiteral("长%1m").arg(formatCleanNumber(L, 0)));

    painter.setPen(QColor(51, 65, 85));
    QFont f = painter.font();
    f.setPointSize(8);
    painter.setFont(f);
    QStringList tags;
    tags << (m_typeCombo ? m_typeCombo->currentText().left(7) : QStringLiteral("渗流模型"));
    if (p.enableTwoLayer)
        tags << QStringLiteral("双层");
    if (p.seepageType == SeepageTemplateType::DrainageCurtain)
        tags << QStringLiteral("%1排水孔").arg(qBound(1, p.drainHoleCount, 12));
    painter.drawText(QRectF(6, 2, w - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, tags.join(QStringLiteral(" · ")));

    diagramPixmap = pm;
    diagramLabel->setPixmap(diagramPixmap);
}

void SeepageTemplateDialog::onGenerateClicked()
{
    updateDiagram();
    const SeepageTemplateParams params = collectParams();

    QString errorMsg;
    if (!TemplateGeometryBuilder::recreateSeepage(m_uuid, getDisplayName(), params, &errorMsg))
    {
        QMessageBox::warning(this, tr("生成失败"),
                             errorMsg.isEmpty() ? tr("渗流模型参数无效，无法生成三维实体。") : errorMsg);
        return;
    }

    notifyTreeUpdated(m_uuid);
    if (auto* vis = ServiceRegistry::instance().getService<VisualWidgetService>())
        vis->render();
}

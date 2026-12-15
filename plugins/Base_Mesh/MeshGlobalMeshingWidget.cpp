#include "core/MeshAutoSizing.h"
#include "core/MeshDomainClassifier.h"
#include "core/MeshFaceSizePolicy.h"
#include "core/MeshSmeshWorkflowState.h"
#include "core/SmeshFailureExplanation.h"
#include "MeshGlobalMeshingWidget.h"
#include <StyleManager.h>
#include "MeshAutomaticPlanWidget.h"
#include <MeshWorkingPaths.h>

#include "SmeshMeshGenerator.h"
#include "MeshExporter.h"
#include "MeshGridIO.h"
#include "MeshModuleController.h"
#include "MeshSmeshSubmeshWidget.h"
#include "ui_MeshGlobalMeshingWidget.h"

#include <ProjectNode.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <ServiceRegistry.h>
#include <services/MeshModuleControllerService.h>
#include <services/PreProcessingService.h>
#include <services/ProjectManagerService.h>
#include <services/VisualWidgetService.h>
#include <vtkActor.h>
#include <vtkCellArray.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProp.h>
#include <vtkDataSetMapper.h>
#include <vtkProperty.h>
#include <vtkUnstructuredGrid.h>
#include <vtkUnstructuredGridReader.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QComboBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QListWidget>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QJsonArray>
#include <QJsonObject>
#include <QEvent>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include "CompactDoubleSpinBox.h"
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace
{
constexpr int kElemTypeHex8FromTet = 4;
constexpr int kAutomaticSweepAlgorithm = 2;
QPointer<QThread> activeMeshThread;

void revealInlineResult(QWidget* widget)
{
    QTimer::singleShot(0, widget, [widget = QPointer<QWidget>(widget)] {
        if (!widget || !widget->isVisible()) return;
        for (QWidget* parent = widget->parentWidget(); parent; parent = parent->parentWidget())
            if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
                scroll->ensureWidgetVisible(widget, 0, 8);
                break;
            }
    });
}

QString autoMethodName(SmeshAutoMethod method)
{
    switch (method) {
    case SmeshAutoMethod::MappedHex: return QStringLiteral("结构化映射");
    case SmeshAutoMethod::Sweep: return QStringLiteral("扫掠");
    case SmeshAutoMethod::RadialPrism: return QStringLiteral("径向扫掠");
    case SmeshAutoMethod::Tetrahedron: return QStringLiteral("四面体");
    case SmeshAutoMethod::ManualSweep: return QStringLiteral("指定扫掠");
    case SmeshAutoMethod::ManualTetrahedron: return QStringLiteral("指定四面体");
    case SmeshAutoMethod::NeedsInput: return QStringLiteral("需处理");
    }
    return QStringLiteral("未知");
}

QString automaticPlanText(const SmeshAutoPlan& plan, bool details)
{
    int mappedHexes = 0, sweeps = 0, radials = 0, tets = 0, manual = 0, blocked = 0;
    QStringList lines;
    for (const auto& row : plan.regions) {
        QString method;
        switch (row.method) {
        case SmeshAutoMethod::MappedHex: method = QStringLiteral("结构化六面体映射"); ++mappedHexes; break;
        case SmeshAutoMethod::Sweep: method = QStringLiteral("扫掠"); ++sweeps; break;
        case SmeshAutoMethod::RadialPrism: method = QStringLiteral("径向层扫掠"); ++radials; break;
        case SmeshAutoMethod::Tetrahedron: method = QStringLiteral("四面体"); ++tets; break;
        case SmeshAutoMethod::ManualSweep: method = QStringLiteral("手动扫掠"); ++manual; break;
        case SmeshAutoMethod::ManualTetrahedron: method = QStringLiteral("按现有体/面设置"); ++manual; break;
        case SmeshAutoMethod::NeedsInput: method = QStringLiteral("需处理"); ++blocked; break;
        }
        if (details) {
            QString estText;
            if (row.estimatedCells > 0)
                estText = QStringLiteral(" · 约%1单元%2")
                              .arg(row.estimatedCells)
                              .arg(row.highDensityRisk ? QStringLiteral("(高密度风险)") : QString());
            QString pyrText;
            if (row.pyramidRisk == SmeshPyramidRiskLevel::High)
                pyrText = QStringLiteral(" · (共面金字塔高风险:%1%/%2个)")
                              .arg(QString::number(row.sharedQuadAreaRatio * 100.0, 'f', 1))
                              .arg(row.estimatedPyramidCount);
            else if (row.pyramidRisk == SmeshPyramidRiskLevel::Warning)
                pyrText = QStringLiteral(" · (共面过渡提示:%1%)")
                              .arg(QString::number(row.sharedQuadAreaRatio * 100.0, 'f', 1));
            lines << QStringLiteral("几何体 %1 · %2 · %3%4%5").arg(row.regionId).arg(method, row.reason, estText, pyrText);
        }
    }
    lines.prepend(QStringLiteral("映射六面体 %1，扫掠 %2，径向层 %3，四面体 %4，沿用设置 %5，需处理 %6")
                      .arg(mappedHexes).arg(sweeps).arg(radials).arg(tets).arg(manual).arg(blocked));
    int insertIdx = 1;
    if (plan.totalEstimatedCells > 0) {
        QString riskNote;
        if (plan.highDensityRiskCount > 0)
            riskNote = QStringLiteral("（其中 %1 个高密度风险体，建议点击“按特征自动分域…”对多孔/复杂体关闭曲率细化并独立设置尺寸）")
                           .arg(plan.highDensityRiskCount);
        lines.insert(insertIdx++, QStringLiteral("预估总单元约 %1%2").arg(plan.totalEstimatedCells).arg(riskNote));
    }
    if (!plan.pyramidRiskSummary.isEmpty())
        lines.insert(insertIdx++, plan.pyramidRiskSummary);
    if (details)
        lines.insert(insertIdx,
                     QStringLiteral("规划耗时 %1 ms，复用 %2 项几何识别结果。")
                         .arg(plan.elapsedMs).arg(plan.reusedAnalyses));
    return lines.join(QLatin1Char('\n'));
}

std::set<int> parseEntityIdSet(const QString& text)
{
    std::set<int> ids;
    const QStringList parts = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (QString part : parts)
    {
        part = part.trimmed();
        if (part.isEmpty())
            continue;

        const int dash = part.indexOf(QLatin1Char('-'));
        if (dash > 0)
        {
            bool okBegin = false;
            bool okEnd = false;
            int begin = part.left(dash).trimmed().toInt(&okBegin);
            int end = part.mid(dash + 1).trimmed().toInt(&okEnd);
            if (!okBegin || !okEnd || begin <= 0 || end <= 0)
                continue;
            if (begin > end)
                std::swap(begin, end);
            for (int id = begin; id <= end; ++id)
                ids.insert(id);
        }
        else
        {
            bool ok = false;
            const int id = part.toInt(&ok);
            if (ok && id > 0)
                ids.insert(id);
        }
    }
    return ids;
}



}

MeshGlobalWorker::MeshGlobalWorker(Params p, QObject* parent)
    : QObject(parent), m_p(std::move(p))
{
}

void MeshGlobalWorker::run()
{
    SmeshMeshingRequest request;
    request.cancelled = cancelled;
    request.inputGeometryPath = m_p.inputGeometryPath;
    request.workflow = m_p.workflow;
    request.allGeometry = m_p.allGeometry;
    request.geometryScope = m_p.geometryScope;
    request.conformalizeRegions = m_p.autoPartition;
    request.automaticSweep = m_p.automaticSweep;
    request.autoDecomposeStrategies = m_p.autoDecomposeStrategies;
    request.autoDecomposeExcluded = m_p.autoDecomposeExcluded;
    request.allowTetFallback = m_p.allowTetFallback;
    request.previewAutomaticPlan = m_p.previewAutomaticPlan;
    if (!m_p.previewAutomaticPlan && m_p.automaticSweep && m_p.dimension == 3 && hostWidget) {
        request.pyramidRiskPolicy = SmeshPyramidRiskPolicy::AskUser;
        request.confirmPyramidRisk = [host = hostWidget, cancel = cancelled](const SmeshAutoPlan& plan) -> SmeshPyramidRiskDecision {
            if ((cancel && cancel->load()) || !host)
                return SmeshPyramidRiskDecision::CancelForManualBlock;
            SmeshPyramidRiskDecision decision = SmeshPyramidRiskDecision::CancelForManualBlock;
            QMetaObject::invokeMethod(host.data(), [host, summary = plan.pyramidRiskSummary, &decision]() {
                if (!host)
                    return;
                QMessageBox box(host.data());
                box.setIcon(QMessageBox::Warning);
                box.setWindowTitle(QObject::tr("扫掠-四面体共面风险提示"));
                box.setText(summary);
                box.setInformativeText(QObject::tr("请选择继续方式："));
                auto* tetBtn = box.addButton(QObject::tr("改用纯四面体生成（推荐）"), QMessageBox::AcceptRole);
                auto* pauseBtn = box.addButton(QObject::tr("暂停去手动分块"), QMessageBox::RejectRole);
                auto* contBtn = box.addButton(QObject::tr("仍然继续混合生成"), QMessageBox::DestructiveRole);
                box.setDefaultButton(tetBtn);
                box.exec();
                if (box.clickedButton() == tetBtn)
                    decision = SmeshPyramidRiskDecision::FallbackToTet;
                else if (box.clickedButton() == contBtn)
                    decision = SmeshPyramidRiskDecision::ProceedHybrid;
                else
                    decision = SmeshPyramidRiskDecision::CancelForManualBlock;
                (void)pauseBtn;
            }, Qt::BlockingQueuedConnection);
            return decision;
        };
    }
    request.vtkPath = m_tempVtkPath;
    request.nasPath = m_tempNasPath;
    request.dimension = m_p.dimension;
    request.elemType = m_p.elemType;
    request.lenMin = m_p.lenMin;
    request.lenMax = m_p.lenMax;
    request.fineness = m_p.fineness;
    request.nativeFineness = m_p.nativeFineness;
    request.growthRate = m_p.growthRate;
    request.segmentsPerEdge = m_p.segmentsPerEdge;
    request.segmentsPerRadius = m_p.segmentsPerRadius;
    request.elementOrder = m_p.elementOrder;
    request.optimize = m_p.optimize;
    request.localSizeControls = m_p.localSizeControls;
    request.surfaceCurvature = m_p.surfaceCurvature;
    if (!m_p.previewAutomaticPlan)
        request.progress = [this](const QString& message) { emit log(message); };
    request.tolerance = m_p.tolerance;
    request.exportVtk = m_p.exportVtk;
    request.exportNas = m_p.exportNas;

    if (m_p.skippedLocalControlCount > 0)
    {
        emit log(QStringLiteral("有 %1 个局部控制因实体信息无效或不会细化而跳过。")
                     .arg(m_p.skippedLocalControlCount));
    }
    if (m_p.clampedLocalControlCount > 0)
    {
        emit log(QStringLiteral(
                     "有 %1 个局部最大尺寸小于整体最小尺寸，实际按整体最小尺寸 %2 处理。")
                     .arg(m_p.clampedLocalControlCount)
                     .arg(m_p.lenMin, 0, 'g', 8));
    }

    QElapsedTimer runTimer;
    runTimer.start();
    if (!m_p.previewAutomaticPlan)
        emit log(QStringLiteral("开始生成网格…"));

    QString err;
    SmeshMeshingResult result;
    if (!SmeshMeshGenerator::generate(request, &result, &err))
    {
        emit finishedFail(err.isEmpty() ? QStringLiteral("网格生成失败") : err);
        return;
    }

    if (m_p.previewAutomaticPlan) {
        QJsonArray rows;
        for (const auto& region : result.automaticPlan.regions) {
            rows.append(QJsonObject{
                {QStringLiteral("region"), region.regionId},
                {QStringLiteral("solid"), region.solidIndex},
                {QStringLiteral("method"), autoMethodName(region.method)},
                {QStringLiteral("reason"), region.reason},
                {QStringLiteral("blocked"), region.method == SmeshAutoMethod::NeedsInput}
            });
        }
        emit planReady(automaticPlanText(result.automaticPlan, false), rows,
                       result.previewBlockEdges, result.previewBlockFaces,
                       result.automaticPlan.executable,
                       result.automaticPlan.simplifiedTopologyPreview);
        return;
    }

    const QString elapsedSec = QString::number(runTimer.elapsed() / 1000.0, 'f', 2);
    if (m_p.elemType == kElemTypeHex8FromTet)
    {
        emit log(QStringLiteral(
                     "网格生成完成：共 %1 个区域，%2 个节点，%3 个六面体单元，最小质量 %4，耗时 %5 秒。")
                     .arg(result.regionCount)
                     .arg(result.pointCount)
                     .arg(result.volumeElementCount)
                     .arg(result.minScaledJacobian, 0, 'g', 6)
                     .arg(elapsedSec));
    }
    else
    {
        QStringList parts;
        if (result.hexahedra > 0) parts << QStringLiteral("六面体 %1").arg(result.hexahedra);
        if (result.tetrahedra > 0) parts << QStringLiteral("四面体 %1").arg(result.tetrahedra);
        if (result.prisms > 0) parts << QStringLiteral("棱柱 %1").arg(result.prisms);
        if (result.pyramids > 0) parts << QStringLiteral("金字塔 %1").arg(result.pyramids);
        const QString detail = parts.isEmpty() ? QString() : QStringLiteral("（%1）").arg(parts.join(QStringLiteral("，")));
        emit log(QStringLiteral("网格生成完成：共 %1 个区域，%2 个节点，%3 个体单元%4，耗时 %5 秒。")
                     .arg(result.regionCount)
                     .arg(result.pointCount)
                     .arg(result.volumeElementCount)
                     .arg(detail)
                     .arg(elapsedSec));
    }
    emit finishedOK(m_tempVtkPath, m_tempNasPath, std::move(result.grid));
}

MeshGlobalMeshingWidget::MeshGlobalMeshingWidget(QWidget* parent)
    : BasePage("MeshGlobalMeshingWidget"), ui(new Ui::MeshGlobalMeshingWidget)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    ui->widget->hide();
    ui->contentLayout->setSpacing(8);

    if (auto* rootLayout = qobject_cast<QVBoxLayout*>(this->layout()))
        rootLayout->insertWidget(0, m_selectionPresentation.createViewSelector(this));

    setupGeometryScope();
    initCombos();

    // Keep legacy fields and internal auto-state checkboxes for backwards project
    // compatibility while presenting a clean 4-section layout.
    ui->dsFactor->hide();
    m_automaticMax = new QCheckBox(tr("按模型自动确定最大尺寸"), this);
    m_automaticMax->setObjectName(QStringLiteral("smeshAutomaticMaxSize"));
    m_automaticMax->setChecked(true);
    m_automaticMax->hide();
    m_automaticMin = new QCheckBox(tr("自动确定最小尺寸"), this);
    m_automaticMin->setObjectName(QStringLiteral("smeshAutomaticMinSize"));
    m_automaticMin->setChecked(true);
    m_automaticMin->hide();

    auto spin = [this](const char* name, double minimum, double maximum, int decimals, double step, double value) {
        auto* field = new CompactDoubleSpinBox(this);
        field->setObjectName(name);
        field->setDecimals(decimals);
        field->setRange(minimum, maximum);
        field->setSingleStep(step);
        field->setValue(value);
        return field;
    };
    m_growthRate = spin("smeshGrowthRate", 0.01, 1.0, 3, 0.05, 0.3);
    m_segmentsPerEdge = spin("smeshSegmentsPerEdge", 0.05, 20.0, 2, 0.25, 1.0);
    m_segmentsPerRadius = spin("smeshSegmentsPerRadius", 0.1, 50.0, 2, 0.5, 2.0);

    int insertIdx = 0;

    // 1. 快速划分（粗细档位 + 一键生成/取消）
    auto* quickGroup = new QGroupBox(tr("快速划分"), this);
    quickGroup->setObjectName(QStringLiteral("meshQuickGroup"));
    auto* quickLayout = new QVBoxLayout(quickGroup);
    quickLayout->setContentsMargins(9, 9, 9, 9);
    quickLayout->setSpacing(8);

    auto* finenessRow = new QHBoxLayout();
    finenessRow->setContentsMargins(0, 0, 0, 0);
    finenessRow->setSpacing(6);
    ui->labelFactor->setText(tr("网格粗细"));
    m_fineness = new QComboBox(quickGroup);
    m_fineness->setObjectName(QStringLiteral("smeshFineness"));
    const QStringList levels{tr("极粗"), tr("特粗"), tr("较粗"), tr("粗"), tr("标准"),
                             tr("较细"), tr("细"), tr("特细"), tr("极细"), tr("自定义")};
    for (int i = 0; i < levels.size(); ++i)
        m_fineness->addItem(levels[i], i);
    m_fineness->setCurrentIndex(MeshAutoSizingFormula::kDefaultDensityTier);
    finenessRow->addWidget(ui->labelFactor);
    finenessRow->addWidget(m_fineness, 1);
    quickLayout->addLayout(finenessRow);

    auto* actionRow = new QHBoxLayout();
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->setSpacing(6);
    m_createSchemeButton = new QPushButton(tr("生成方案"), quickGroup);
    m_createSchemeButton->setObjectName(QStringLiteral("createAutoMeshScheme"));
    m_createSchemeButton->setMinimumHeight(30);
    m_createSchemeButton->setToolTip(tr("按当前整体粗细与几何特征分析并生成「辅助分块」与分域节点（仅生成方案，不划分网格）；生成后各节点独立生效，可在左侧树自由修改或删除。"));
    ui->generateButton->setText(tr("生成网格"));
    ui->generateButton->setMinimumHeight(30);
    ui->generateButton->setToolTip(tr("严格按当前整体设置与左侧树已有节点执行网格划分，不会自动重新分析或修改树节点。"));
    m_cancelButton = new QPushButton(tr("取消"), quickGroup);
    m_cancelButton->setObjectName(QStringLiteral("cancelMeshGeneration"));
    m_cancelButton->setMinimumHeight(30);
    m_cancelButton->setEnabled(false);
    actionRow->addWidget(m_createSchemeButton, 1);
    actionRow->addWidget(ui->generateButton, 2);
    actionRow->addWidget(m_cancelButton, 1);
    quickLayout->addLayout(actionRow);

    m_taskProgressBar = new QProgressBar(quickGroup);
    m_taskProgressBar->setRange(0, 0);
    m_taskProgressBar->setTextVisible(false);
    m_taskProgressBar->setFixedHeight(4);
    m_taskProgressBar->hide();
    quickLayout->addWidget(m_taskProgressBar);

    m_taskStatusLabel = new QLabel(quickGroup);
    m_taskStatusLabel->setObjectName(QStringLiteral("meshGlobalTaskStatus"));
    m_taskStatusLabel->setWordWrap(true);
    m_taskStatusLabel->setTextFormat(Qt::PlainText);
    m_taskStatusLabel->hide();
    quickLayout->addWidget(m_taskStatusLabel);

    m_schemeHintLabel = new QLabel(quickGroup);
    m_schemeHintLabel->setObjectName(QStringLiteral("meshSchemeHintLabel"));
    m_schemeHintLabel->setWordWrap(true);
    m_schemeHintLabel->setTextFormat(Qt::PlainText);
    m_schemeHintLabel->setProperty("secondary", true);
    m_schemeHintLabel->hide();
    quickLayout->addWidget(m_schemeHintLabel);

    ui->contentLayout->insertWidget(insertIdx++, quickGroup);

    // 2. 尺寸控制（直接编辑 + 按尺度比例步进 + 恢复自动）
    auto* sizingGroup = new QGroupBox(tr("尺寸控制"), this);
    sizingGroup->setObjectName(QStringLiteral("meshSizingGroup"));
    auto* sizingForm = new QFormLayout(sizingGroup);
    sizingForm->setContentsMargins(9, 9, 9, 9);
    sizingForm->setSpacing(7);

    ui->dsMax->setAdaptiveScaleStepping(true);
    ui->dsMax->setKeyboardTracking(false);
    ui->dsMax->setMinimum(1.0e-6);
    ui->dsMax->setEnabled(true);
    ui->dsMin->setAdaptiveScaleStepping(true);
    ui->dsMin->setKeyboardTracking(false);
    ui->dsMin->setSpecialValueText(QString());
    ui->dsMin->setMinimum(1.0e-6);
    ui->dsMin->setEnabled(true);

    m_maxAutoState = new QLabel(tr("自动"), sizingGroup);
    m_maxAutoState->setProperty("secondary", true);
    m_minAutoState = new QLabel(tr("自动"), sizingGroup);
    m_minAutoState->setProperty("secondary", true);

    auto* maxRow = new QHBoxLayout();
    maxRow->setContentsMargins(0, 0, 0, 0);
    maxRow->setSpacing(6);
    maxRow->addWidget(ui->dsMax, 1);
    maxRow->addWidget(m_maxAutoState);
    ui->labelMax->setText(tr("最大尺寸"));
    sizingForm->addRow(ui->labelMax, maxRow);

    auto* minRow = new QHBoxLayout();
    minRow->setContentsMargins(0, 0, 0, 0);
    minRow->setSpacing(6);
    minRow->addWidget(ui->dsMin, 1);
    minRow->addWidget(m_minAutoState);
    ui->labelMin->setText(tr("最小尺寸"));
    sizingForm->addRow(ui->labelMin, minRow);

    m_resetAutoSize = new QPushButton(tr("恢复自动"), sizingGroup);
    m_resetAutoSize->setObjectName(QStringLiteral("smeshResetAutoSize"));
    m_resetAutoSize->setEnabled(false);
    auto* resetRow = new QHBoxLayout();
    resetRow->setContentsMargins(0, 0, 0, 0);
    resetRow->addStretch(1);
    resetRow->addWidget(m_resetAutoSize);
    sizingForm->addRow(QString(), resetRow);
    ui->contentLayout->insertWidget(insertIdx++, sizingGroup);

    // 3. 划分方式与范围
    auto* strategyGroup = new QGroupBox(tr("划分方式与范围"), this);
    strategyGroup->setObjectName(QStringLiteral("meshStrategyGroup"));
    auto* strategyForm = new QFormLayout(strategyGroup);
    strategyForm->setContentsMargins(9, 9, 9, 9);
    strategyForm->setSpacing(7);

    strategyForm->addRow(tr("几何范围"), m_scopeMode);
    strategyForm->addRow(QString(), m_geometryStatus);
    strategyForm->addRow(m_scopeDetailWidget);
    ui->labelDim->setText(tr("维度"));
    strategyForm->addRow(ui->labelDim, ui->cmbDim);
    ui->labelAlgo->setText(tr("划分策略"));
    strategyForm->addRow(ui->labelAlgo, ui->cmbAlgo);
    refreshDecomposeSummary();
    ui->contentLayout->insertWidget(insertIdx++, strategyGroup);

    // 4. 高级参数（默认折叠）
    m_advancedToggle = new QToolButton(this);
    m_advancedToggle->setObjectName(QStringLiteral("meshAdvancedToggle"));
    m_advancedToggle->setText(tr("高级参数"));
    m_advancedToggle->setCheckable(true);
    m_advancedToggle->setChecked(false);
    m_advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_advancedToggle->setArrowType(Qt::RightArrow);
    m_advancedToggle->setAutoRaise(true);
    m_advancedToggle->setCursor(Qt::PointingHandCursor);
    ui->contentLayout->insertWidget(insertIdx++, m_advancedToggle);

    m_advancedContainer = new QWidget(this);
    m_advancedContainer->setObjectName(QStringLiteral("meshAdvancedContainer"));
    m_advancedContainer->setVisible(false);
    auto* advOuter = new QVBoxLayout(m_advancedContainer);
    advOuter->setContentsMargins(0, 0, 0, 0);
    auto* advGroup = new QGroupBox(m_advancedContainer);
    advGroup->setObjectName(QStringLiteral("meshAdvancedGroup"));
    auto* advForm = new QFormLayout(advGroup);
    advForm->setContentsMargins(9, 9, 9, 9);
    advForm->setSpacing(7);
    advForm->addRow(m_autoPartition);

    m_allowTetFallback = new QCheckBox(tr("允许复杂域回退四面体"), advGroup);
    m_allowTetFallback->setObjectName(QStringLiteral("allowAutomaticTetFallback"));
    m_allowTetFallback->setChecked(true);
    m_allowTetFallback->setToolTip(tr("只对未指定算法的自动区域允许回退。关闭此项并不代表严格全六面体，扫掠仍可能生成棱柱。"));
    advForm->addRow(m_allowTetFallback);

    ui->labelCurvature->setText(tr("曲率细化"));
    advForm->addRow(ui->labelCurvature, ui->chkCurvature);
    ui->labelSmooth->setText(tr("网格优化"));
    advForm->addRow(ui->labelSmooth, ui->chkOptimize);
    advForm->addRow(tr("尺寸增长率"), m_growthRate);
    advForm->addRow(tr("每边分段密度"), m_segmentsPerEdge);
    advForm->addRow(tr("每曲率半径分段"), m_segmentsPerRadius);
    ui->labelElem->setText(tr("单元类型"));
    advForm->addRow(ui->labelElem, ui->cmbElemType);
    ui->labelOrder->setText(tr("单元阶次"));
    advForm->addRow(ui->labelOrder, ui->spOrder);
    ui->labelTol->setText(tr("容差"));
    advForm->addRow(ui->labelTol, ui->dsTol);
    advOuter->addWidget(advGroup);
    ui->contentLayout->insertWidget(insertIdx++, m_advancedContainer);

    connect(m_advancedToggle, &QToolButton::toggled, this, [this](bool expanded) {
        m_advancedToggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        m_advancedContainer->setVisible(expanded);
    });

    connect(m_createSchemeButton, &QPushButton::clicked, this, [this] {
        applyDeferredLoadJson();
        if (meshingDimension() != 3 || m_availableGeometryIds.isEmpty()) {
            setGlobalTaskStatus(tr("当前没有可用的三维几何实体。"), false, true);
            return;
        }
        bool hasAnySchemeNode = false;
        bool hasManualEdits = false;
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>()) {
            if (auto* selfNode = pm->findNodeByUuid(getUuid())) {
                for (auto* ch : selfNode->getChildren()) {
                    if (!ch) continue;
                    const QString k = ch->data(0, ProjectNode::RoleKind).toString();
                    if (k == QStringLiteral("SmeshSweep") || k == QStringLiteral("SmeshTet")) {
                        hasAnySchemeNode = true;
                        hasManualEdits = true;
                    } else if (k == QStringLiteral("SmeshVolumeSubmesh")) {
                        hasAnySchemeNode = true;
                        if (auto* subPage = dynamic_cast<MeshSmeshSubmeshWidget*>(ch->getPage())) {
                            if (!subPage->isAutoGenerated())
                                hasManualEdits = true;
                        } else {
                            hasManualEdits = true;
                        }
                    } else if (k == QStringLiteral("SmeshPartition")) {
                        hasAnySchemeNode = true;
                        const auto cfg = MeshSmeshWorkflowState::autoDecomposeConfigForPlan(getUuid());
                        if (!MeshSmeshWorkflowState::partitionRulesForPlan(getUuid()).isEmpty() ||
                            cfg.strategies != SmeshMeshOptions::All ||
                            !cfg.excludedVolumeUiIds.isEmpty()) {
                            hasManualEdits = true;
                        }
                    }
                }
            }
        }

        auto* controller = dynamic_cast<MeshModuleController*>(
            ServiceRegistry::instance().getService<MeshModuleControllerService>());
        if (!hasAnySchemeNode) {
            syncAutoDomainNodes(true, true);
            updateSchemeActionUi();
            setGlobalTaskStatus(tr("已生成方案，请在左侧树中调整或删除节点，确认后点击「生成网格」。"));
            return;
        }

        if (hasManualEdits) {
            QMessageBox box(this);
            box.setIcon(QMessageBox::Question);
            box.setWindowTitle(tr("重新生成方案"));
            box.setText(tr("左侧树中已有手动修改或新建的网格节点，请选择重新生成方式："));
            auto* keepManualBtn = box.addButton(tr("仅更新未修改的自动节点"), QMessageBox::AcceptRole);
            auto* resetAllBtn = box.addButton(tr("清空并全部重新生成"), QMessageBox::DestructiveRole);
            box.addButton(tr("取消"), QMessageBox::RejectRole);
            box.setDefaultButton(keepManualBtn);
            box.exec();
            if (box.clickedButton() == keepManualBtn) {
                syncAutoDomainNodes(true, true);
                updateSchemeActionUi();
                setGlobalTaskStatus(tr("已保留手动修改节点，并更新其余自动方案节点。"));
            } else if (box.clickedButton() == resetAllBtn) {
                if (controller)
                    controller->clearMeshSchemeNodes(getUuid());
                syncAutoDomainNodes(true, true);
                updateSchemeActionUi();
                setGlobalTaskStatus(tr("已清空旧节点并按当前设置重新生成方案。"));
            }
            return;
        }

        syncAutoDomainNodes(true, true);
        updateSchemeActionUi();
        setGlobalTaskStatus(tr("已按当前整体设置重新生成方案，可在左侧树修改后点击「生成网格」。"));
    });

    connect(m_cancelButton, &QPushButton::clicked, this, [this] {
        SmeshMeshGenerator::requestCancellation(m_cancelled);
        m_cancelButton->setEnabled(false);
        if (m_planPanel)
            m_planPanel->setMessage(tr("正在终止…"));
        else
            setGlobalTaskStatus(tr("正在终止…"), true);
        appendLog(tr("正在终止网格生成…"));
    });

    connect(m_fineness, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MeshGlobalMeshingWidget::updateFinenessControls);
    connect(ui->dsMax, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
        if (m_updatingSizes) return;
        {
            QScopedValueRollback<bool> guard(m_updatingSizes, true);
            if (m_automaticMax) m_automaticMax->setChecked(false);
            if (m_automaticMin && m_automaticMin->isChecked()) {
                updateAutomaticSize();
            } else if (ui->dsMin->value() > val) {
                ui->dsMin->setValue(val);
            }
            updateSizeModeIndicators();
        }
    });
    connect(ui->dsMin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
        if (m_updatingSizes) return;
        {
            QScopedValueRollback<bool> guard(m_updatingSizes, true);
            if (m_automaticMin) m_automaticMin->setChecked(false);
            if (val > ui->dsMax->value())
                ui->dsMin->setValue(ui->dsMax->value());
            updateSizeModeIndicators();
        }
    });
    connect(m_resetAutoSize, &QPushButton::clicked, this, [this] {
        if (m_automaticMax) m_automaticMax->setChecked(true);
        if (m_automaticMin) m_automaticMin->setChecked(true);
        updateAutomaticSize();
    });

    for (auto* field : {m_growthRate, m_segmentsPerEdge, m_segmentsPerRadius})
        connect(field, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this] {
            m_fineness->setCurrentIndex(MeshAutoSizingFormula::kCustomDensityTier);
        });

    updateFinenessControls();
    updateSizeModeIndicators();

    connect(ui->cmbDim, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
        if (!m_loadingJson && !m_autoDetectingDimension)
            m_userSelectedDimension = true;
        onDimChanged(idx);
    });
    connect(ui->cmbDim, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        m_userSelectedDimension = true;
    });
    connect(ui->cmbElemType, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MeshGlobalMeshingWidget::onElemTypeChanged);
    connect(ui->cmbAlgo, &QComboBox::currentIndexChanged, this,
            &MeshGlobalMeshingWidget::updateAlgorithmControls);

    connect(m_allowTetFallback, &QCheckBox::toggled, this, [this] {
        clearAutomaticPreview(true, true);
    });
    connect(m_autoPartition, &QCheckBox::toggled, this, [this] {
        clearAutomaticPreview(true, true);
    });
    connect(m_scopeMode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
        clearAutomaticPreview(true, true);
    });

    onDimChanged(ui->cmbDim->currentIndex());
}

MeshGlobalMeshingWidget::~MeshGlobalMeshingWidget()
{
    clearAutomaticPreview(false, true);
    stopGeometryPick();
    m_selectionPresentation.leave();
    SmeshMeshGenerator::requestCancellation(m_cancelled);
    delete ui;
}

void MeshGlobalMeshingWidget::beforeLoad()
{
    m_selectionPresentation.enter();
    refreshDecomposeSummary();
    refreshGeometryScope();
}

void MeshGlobalMeshingWidget::beforeUnload()
{
    clearAutomaticPreview(false, false);
    stopGeometryPick();
    m_selectionPresentation.leave();
}

void MeshGlobalMeshingWidget::setupGeometryScope()
{
    m_scopeMode = new QComboBox(this);
    m_scopeMode->setObjectName("globalGeometryScopeMode");
    m_scopeMode->addItems({tr("全部几何"), tr("指定几何")});

    m_scopeDetailWidget = new QWidget(this);
    m_scopeDetailWidget->setObjectName(QStringLiteral("globalGeometryScopeDetail"));
    auto* detailLayout = new QVBoxLayout(m_scopeDetailWidget);
    detailLayout->setContentsMargins(0, 0, 0, 0);
    detailLayout->setSpacing(6);

    m_geometryList = new QListWidget(m_scopeDetailWidget);
    m_geometryList->setObjectName("globalGeometryList");
    m_geometryList->setMaximumHeight(150);
    detailLayout->addWidget(m_geometryList);
    auto* actions = new QHBoxLayout();
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(4);
    m_pickGeometry = new QPushButton(tr("选取几何"), m_scopeDetailWidget);
    m_pickGeometry->setObjectName("pickGlobalGeometry");
    auto* refresh = new QPushButton(tr("刷新"), m_scopeDetailWidget);
    auto* all = new QPushButton(tr("全选"), m_scopeDetailWidget);
    auto* clear = new QPushButton(tr("清空"), m_scopeDetailWidget);
    for (auto* button : {m_pickGeometry, refresh, all, clear}) actions->addWidget(button);
    detailLayout->addLayout(actions);
    m_scopeDetailWidget->setVisible(false);

    m_geometryStatus = new QLabel(this);
    m_geometryStatus->setWordWrap(true);
    m_geometryStatus->hide();
    m_autoPartition = new QCheckBox(tr("统一共享拓扑"), this);
    m_autoPartition->setObjectName("globalAutoPartition");
    m_autoPartition->setChecked(true);
    m_autoPartition->setToolTip(tr("剖分前对本次所选几何建立共享边界，使相邻区域共用网格节点；关闭时使用源几何已有拓扑。"));
    connect(refresh, &QPushButton::clicked, this, &MeshGlobalMeshingWidget::refreshGeometryScope);
    connect(m_scopeMode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { updateGeometryScope(); });
    connect(m_geometryList, &QListWidget::itemChanged, this, [this] {
        if (m_refreshingGeometry) return;
        clearAutomaticPreview(true, true);
        const int dimension = meshingDimension();
        m_geometryIds[dimension].clear();
        for (int i = 0; i < m_geometryList->count(); ++i) {
            const auto* item = m_geometryList->item(i);
            if (item->checkState() == Qt::Checked) m_geometryIds[dimension].append(item->data(Qt::UserRole).toInt());
        }
        updateGeometryScope();
    });
    auto setAll = [this](Qt::CheckState state) {
        clearAutomaticPreview(true, true);
        m_scopeMode->setCurrentIndex(1);
        const QSignalBlocker block(m_geometryList);
        auto& ids = m_geometryIds[meshingDimension()];
        ids.clear();
        for (int i = 0; i < m_geometryList->count(); ++i) {
            auto* item = m_geometryList->item(i);
            const int id = item->data(Qt::UserRole).toInt();
            const bool selected = state == Qt::Checked && m_availableGeometryIds.contains(id);
            item->setCheckState(selected ? Qt::Checked : Qt::Unchecked);
            if (selected) ids.append(id);
        }
        updateGeometryScope();
    };
    connect(all, &QPushButton::clicked, this, [setAll] { setAll(Qt::Checked); });
    connect(clear, &QPushButton::clicked, this, [setAll] { setAll(Qt::Unchecked); });
    connect(m_pickGeometry, &QPushButton::clicked, this, [this] {
        if (m_pickingGeometry) { stopGeometryPick(); return; }
        m_scopeMode->setCurrentIndex(1);
        auto* bridge = dynamic_cast<QObject*>(ServiceRegistry::instance().getService<PreProcessingService>());
        bool ok = false;
        if (bridge) QMetaObject::invokeMethod(bridge, "beginExternalEntityPick", Qt::DirectConnection,
            Q_RETURN_ARG(bool, ok), Q_ARG(QObject*, this), Q_ARG(int, meshingDimension()));
        m_pickingGeometry = ok;
        if (ok) m_pickGeometry->setText(tr("取消选取"));
        else {
            m_geometryStatus->setText(tr("请先创建或导入几何，再选取。"));
            if (auto* strategyGroup = findChild<QGroupBox*>(QStringLiteral("meshStrategyGroup"))) {
                if (auto* strategyForm = qobject_cast<QFormLayout*>(strategyGroup->layout()))
                    strategyForm->setRowVisible(m_geometryStatus, true);
            }
            m_geometryStatus->show();
        }
    });
}

void MeshGlobalMeshingWidget::refreshGeometryScope()
{
    if (!m_geometryList) return;
    if (!m_loadingJson && !m_autoDetectingDimension)
    {
        if (auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>())
        {
            const bool hasSolids = !geometry->listEntityIds(3).isEmpty();
            const bool hasFaces = !geometry->listEntityIds(2).isEmpty() || geometry->hasSurfaceMeshingFallback();
            const int curDim = meshingDimension();
            int desiredDim = curDim;
            if (!hasSolids && hasFaces)
            {
                desiredDim = 2;
                m_userSelectedDimension = false;
            }
            else if (hasSolids && curDim == 2 && !m_userSelectedDimension)
            {
                desiredDim = 3;
            }
            if (desiredDim != curDim)
            {
                const int idx = ui->cmbDim->findData(desiredDim);
                if (idx >= 0)
                {
                    QScopedValueRollback<bool> dimGuard(m_autoDetectingDimension, true);
                    ui->cmbDim->setCurrentIndex(idx);
                    return;
                }
            }
        }
    }
    m_refreshingGeometry = true;
    m_geometryList->clear();
    const int dimension = meshingDimension();
    m_availableGeometryIds.clear();
    m_hasSurfaceMeshingFallback = false;
    if (auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>())
    {
        for (const auto& text : geometry->listEntityIds(dimension)) {
            bool ok = false; const int id = text.toInt(&ok);
            if (ok && id > 0) m_availableGeometryIds.insert(id);
        }
        if (dimension == 2 && m_availableGeometryIds.isEmpty())
            m_hasSurfaceMeshingFallback = geometry->hasSurfaceMeshingFallback();
    }
    QList<int> ids = m_availableGeometryIds.values();
    for (int id : m_geometryIds[dimension]) if (!ids.contains(id)) ids.append(id);
    std::sort(ids.begin(), ids.end());
    for (int id : ids) {
        QString name = dimension == 3 ? tr("体 %1").arg(id) : tr("面 %1").arg(id);
        if (!m_availableGeometryIds.contains(id))
            name = tr("%1（已失效）").arg(name);
        auto* item = new QListWidgetItem(name, m_geometryList);
        item->setData(Qt::UserRole, id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(m_geometryIds[dimension].contains(id) ? Qt::Checked : Qt::Unchecked);
    }
    m_refreshingGeometry = false;
    m_geometryList->setVisible(!ids.isEmpty());
    updateGeometryScope();
}

QString MeshGlobalMeshingWidget::geometryScopeError() const
{
    if (usesAllGeometry() && m_hasSurfaceMeshingFallback)
        return {};
    if (m_availableGeometryIds.isEmpty())
    {
        if (meshingDimension() == 3)
        {
            if (auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>())
            {
                const int faceCount = geometry->listEntityIds(2).size();
                if (faceCount > 0)
                {
                    return tr("当前仅有曲面（%1 个面），没有可划分的三维实体。如需体网格，请先在几何模块执行「缝合」生成实体。")
                        .arg(faceCount);
                }
            }
            return tr("当前没有可划分的实体。请先创建或导入实体几何。");
        }
        return tr("当前没有可划分的面。请先创建、导入或构建面几何。");
    }
    if (usesAllGeometry())
        return {};
    const auto& selected = m_geometryIds[meshingDimension()];
    if (selected.isEmpty())
        return tr("请至少选择一个几何对象。");
    for (int id : selected)
        if (!m_availableGeometryIds.contains(id))
            return tr("选取的几何有变化，请取消勾选已失效项或重新选取。");
    return {};
}

void MeshGlobalMeshingWidget::updateGeometryScope()
{
    if (!m_scopeMode) return;
    const bool all = m_scopeMode->currentIndex() == 0;
    if (m_scopeDetailWidget) m_scopeDetailWidget->setVisible(!all);
    m_geometryList->setEnabled(!all);
    m_pickGeometry->setEnabled(!m_availableGeometryIds.isEmpty());
    const QString error = geometryScopeError();
    const bool showStatus = !error.isEmpty() || !all;
    if (!error.isEmpty())
        m_geometryStatus->setText(error);
    else if (!all)
        m_geometryStatus->setText(tr("已选 %1 / %2").arg(m_geometryIds[meshingDimension()].size()).arg(m_availableGeometryIds.size()));
    else
        m_geometryStatus->clear();
    if (auto* strategyGroup = findChild<QGroupBox*>(QStringLiteral("meshStrategyGroup"))) {
        if (auto* strategyForm = qobject_cast<QFormLayout*>(strategyGroup->layout()))
            strategyForm->setRowVisible(m_geometryStatus, showStatus);
    }
    m_geometryStatus->setVisible(showStatus);
    ui->generateButton->setToolTip(error.isEmpty()
        ? tr("严格按当前整体设置与左侧树已有节点执行网格划分，不会自动重新分析或修改树节点。")
        : error);
    ui->generateButton->setEnabled((!m_thread || m_threadIsPreview) && error.isEmpty());
    updateSchemeActionUi();
    QList<int> ids = all ? m_availableGeometryIds.values() : m_geometryIds[meshingDimension()];
    ids.removeIf([this](int id) { return !m_availableGeometryIds.contains(id); });
    std::sort(ids.begin(), ids.end());
    m_selectionPresentation.setSelectedEntities(meshingDimension(), ids);
    updateAutomaticSize();
}

void MeshGlobalMeshingWidget::stopGeometryPick()
{
    if (m_pickingGeometry)
        if (auto* bridge = dynamic_cast<QObject*>(ServiceRegistry::instance().getService<PreProcessingService>()))
            QMetaObject::invokeMethod(bridge, "stopExternalEntityPick", Qt::DirectConnection, Q_ARG(QObject*, this));
    m_pickingGeometry = false;
    if (m_pickGeometry) m_pickGeometry->setText(tr("选取几何"));
}

bool MeshGlobalMeshingWidget::event(QEvent* event)
{
    if (event->type() == static_cast<QEvent::Type>(QEvent::User + 421) && m_pickingGeometry) {
        const int dimension = property("_geometryExternalPickDim").toInt();
        const int id = property("_geometryExternalPickId").toInt();
        if (dimension == meshingDimension() && id > 0) {
            if (!m_geometryIds[dimension].contains(id)) m_geometryIds[dimension].append(id);
            refreshGeometryScope();
        }
        stopGeometryPick();
        return true;
    }
    return BasePage::event(event);
}

bool MeshGlobalMeshingWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Hide &&
        (watched == m_previewOrigin.data() ||
         (m_previewOrigin && m_planPanel && watched == m_planPanel->parentWidget())))
        clearAutomaticPreview(false, false);
    return BasePage::eventFilter(watched, event);
}

void MeshGlobalMeshingWidget::appendLog(const QString& s)
{
    QString message = s.trimmed();
    if (message.isEmpty())
        return;
    message.replace(QStringLiteral("CAE_SMESHBridge"), QStringLiteral("网格计算模块"), Qt::CaseInsensitive);
    message.replace(QStringLiteral("SMESH_NETGEN"), QStringLiteral("四面体剖分"), Qt::CaseInsensitive);
    message.replace(QStringLiteral("SMESH"), QStringLiteral("网格"), Qt::CaseInsensitive);
    message.replace(QStringLiteral("NETGEN"), QStringLiteral("网格划分"), Qt::CaseInsensitive);
    message.replace(QStringLiteral("SubMesh"), QStringLiteral("局部网格"), Qt::CaseInsensitive);
    emit logMessage(message);
}

void MeshGlobalMeshingWidget::initCombos()
{
    ui->cmbDim->clear();
    ui->cmbDim->addItem(QStringLiteral("二维表面网格"), 2);
    ui->cmbDim->addItem(QStringLiteral("三维体网格"), 3);
    ui->cmbDim->setCurrentIndex(1);

    ui->dsMin->setValue(0.5);
    ui->dsMax->setValue(5.0);
    ui->dsFactor->setValue(0.5);
    ui->spOrder->setValue(1);
    ui->chkOptimize->setChecked(true);
    ui->chkCurvature->setChecked(true);
    ui->dsTol->setValue(1e-6);
}

void MeshGlobalMeshingWidget::refreshElemCombo(int dim)
{
    const int previousType = ui->cmbElemType->currentData().toInt();
    const QSignalBlocker blocker(ui->cmbElemType);
    ui->cmbElemType->clear();
    if (dim == 2)
    {
        ui->cmbElemType->addItem(QStringLiteral("四边形为主的面网格"), 2);
        ui->cmbElemType->addItem(QStringLiteral("三角形单元"), 1);
        const int target = (previousType == 1) ? 1 : 2;
        ui->cmbElemType->setCurrentIndex(qMax(0, ui->cmbElemType->findData(target)));
    }
    else
    {
        ui->cmbElemType->addItem(QStringLiteral("四节点四面体单元"), 3);
        ui->cmbElemType->addItem(QStringLiteral("八节点六面体单元（由四面体转换）"),
                                 kElemTypeHex8FromTet);
        const int target = m_autoDetectingDimension
            ? 3
            : SmeshMeshGenerator::elementTypeForDimension(dim, previousType);
        const int index = ui->cmbElemType->findData(target);
        ui->cmbElemType->setCurrentIndex(index >= 0 ? index : 0);
    }
    onElemTypeChanged(ui->cmbElemType->currentIndex());
}

void MeshGlobalMeshingWidget::refreshAlgoCombo(int dim)
{
    const int previous = ui->cmbAlgo->currentData().toInt();
    const QSignalBlocker blocker(ui->cmbAlgo);
    ui->cmbAlgo->clear();
    if (dim == 2)
        ui->cmbAlgo->addItem(QStringLiteral("自动表面网格"), 1);
    else {
        ui->cmbAlgo->addItem(QStringLiteral("自动四面体网格"), 1);
        ui->cmbAlgo->addItem(tr("自动（六面体优先）"), kAutomaticSweepAlgorithm);
    }
    const int preferred = (dim == 3 && previous <= 0) ? kAutomaticSweepAlgorithm : previous;
    ui->cmbAlgo->setCurrentIndex(qMax(0, ui->cmbAlgo->findData(preferred)));
}

void MeshGlobalMeshingWidget::updateAlgorithmControls()
{
    clearAutomaticPreview(true, true);
    const bool autoAvailable = meshingDimension() == 3;
    const bool automatic = autoAvailable && ui->cmbAlgo->currentData().toInt() == kAutomaticSweepAlgorithm;
    ui->labelAlgo->setVisible(autoAvailable);
    ui->cmbAlgo->setVisible(autoAvailable);
    if (m_createSchemeButton)
        m_createSchemeButton->setVisible(autoAvailable);
    if (auto* advGroup = m_advancedContainer ? m_advancedContainer->findChild<QGroupBox*>(QStringLiteral("meshAdvancedGroup")) : nullptr) {
        if (auto* advForm = qobject_cast<QFormLayout*>(advGroup->layout())) {
            advForm->setRowVisible(m_allowTetFallback, automatic);
            advForm->setRowVisible(ui->cmbElemType, !automatic);
            advForm->setRowVisible(ui->spOrder, !automatic);
        }
    }
    ui->cmbElemType->setVisible(!automatic);
    ui->labelElem->setVisible(!automatic);
    ui->spOrder->setVisible(!automatic);
    ui->labelOrder->setVisible(!automatic);
    m_allowTetFallback->setVisible(automatic);
}

void MeshGlobalMeshingWidget::onDimChanged(int)
{
    const int dim = ui->cmbDim->currentData().toInt();
    refreshElemCombo(dim);
    refreshAlgoCombo(dim);
    updateAlgorithmControls();
    stopGeometryPick();
    refreshGeometryScope();
}

void MeshGlobalMeshingWidget::onElemTypeChanged(int)
{
    const bool hexFromTet = ui->cmbElemType->currentData().toInt() == kElemTypeHex8FromTet;
    if (hexFromTet)
        ui->spOrder->setValue(1);
    ui->spOrder->setMaximum(hexFromTet ? 1 : 2);
}

Params MeshGlobalMeshingWidget::collectParams() const
{
    Params p;
    p.dimension = ui->cmbDim->currentData().toInt();
    p.automaticSweep = p.dimension == 3 && ui->cmbAlgo->currentData().toInt() == kAutomaticSweepAlgorithm;
    const auto cfg = getUuid().isEmpty()
        ? MeshSmeshWorkflowState::AutoDecomposeConfig{m_decomposeStrategies, m_decomposeExcluded}
        : MeshSmeshWorkflowState::autoDecomposeConfigForPlan(getUuid());
    p.autoDecomposeStrategies = cfg.strategies;
    for (int id : cfg.excludedVolumeUiIds)
        if (id > 0) p.autoDecomposeExcluded.push_back({3, id, 0});
    p.allowTetFallback = p.automaticSweep && m_allowTetFallback->isChecked();
    p.elemType = p.automaticSweep ? 3 : ui->cmbElemType->currentData().toInt();
    p.lenMin = m_automaticMin->isChecked()?0.0:ui->dsMin->value();
    p.lenMax = ui->dsMax->value();
    const int densityTier = std::clamp(m_fineness->currentData().toInt(), 0, MeshAutoSizingFormula::kCustomDensityTier);
    p.nativeFineness = MeshAutoSizingFormula::nativeFinenessFromDensityTier(densityTier);
    p.fineness = p.nativeFineness<=4?p.nativeFineness/4.0:0.5;
    p.growthRate=m_growthRate->value();p.segmentsPerEdge=m_segmentsPerEdge->value();p.segmentsPerRadius=m_segmentsPerRadius->value();
    p.elementOrder = p.automaticSweep ? 1 : ui->spOrder->value();
    p.optimize = ui->chkOptimize->isChecked();
    p.surfaceCurvature = ui->chkCurvature->isChecked();
    p.tolerance = ui->dsTol->value();
    return p;
}

void MeshGlobalMeshingWidget::updateFinenessControls()
{
    const int tier = std::clamp(m_fineness->currentData().toInt(), 0, MeshAutoSizingFormula::kCustomDensityTier);
    if (tier >= 0 && tier < MeshAutoSizingFormula::kDensityTierCount) {
        static const double growth[]{0.70, 0.60, 0.50, 0.40, 0.30, 0.25, 0.20, 0.15, 0.10};
        static const double edge[]{0.30, 0.40, 0.50, 0.75, 1.00, 1.50, 2.00, 2.50, 3.00};
        static const double radius[]{1.00, 1.25, 1.50, 1.75, 2.00, 2.50, 3.00, 4.00, 5.00};
        const QSignalBlocker a(m_growthRate), b(m_segmentsPerEdge), c(m_segmentsPerRadius);
        m_growthRate->setValue(growth[tier]);
        m_segmentsPerEdge->setValue(edge[tier]);
        m_segmentsPerRadius->setValue(radius[tier]);
    }
    const bool isCustom = (tier == MeshAutoSizingFormula::kCustomDensityTier);
    m_growthRate->setEnabled(isCustom);
    m_segmentsPerEdge->setEnabled(isCustom);
    // Radius can be adjusted directly and promotes the preset to Custom.
    m_segmentsPerRadius->setEnabled(true);
    if (isCustom && m_advancedToggle && !m_advancedToggle->isChecked())
        m_advancedToggle->setChecked(true);
    updateAutomaticSize();
}

void MeshGlobalMeshingWidget::updateSchemeActionUi()
{
    bool hasScheme = false;
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>()) {
        if (auto* selfNode = pm->findNodeByUuid(getUuid())) {
            for (auto* ch : selfNode->getChildren()) {
                if (!ch) continue;
                const QString k = ch->data(0, ProjectNode::RoleKind).toString();
                if (k == QStringLiteral("SmeshPartition") ||
                    k == QStringLiteral("SmeshVolumeSubmesh") ||
                    k == QStringLiteral("SmeshSweep") ||
                    k == QStringLiteral("SmeshTet")) {
                    hasScheme = true;
                    break;
                }
            }
        }
    }
    const bool dim3 = (meshingDimension() == 3);
    const QString error = geometryScopeError();
    if (m_createSchemeButton) {
        m_createSchemeButton->setVisible(dim3);
        m_createSchemeButton->setText(hasScheme ? tr("重新生成方案") : tr("生成方案"));
        m_createSchemeButton->setEnabled(!m_thread && dim3 && !m_availableGeometryIds.isEmpty() && error.isEmpty());
    }
    if (m_schemeHintLabel) {
        const bool showHint = dim3 && m_availableGeometryIds.size() >= 2 && !hasScheme && error.isEmpty();
        if (showHint) {
            m_schemeHintLabel->setText(
                tr("提示：当前包含 %1 个几何体，如需按特征自动分域或调整局部尺寸，请先点击「生成方案」，修改后再点击「生成网格」。")
                    .arg(m_availableGeometryIds.size()));
            m_schemeHintLabel->show();
        } else {
            m_schemeHintLabel->clear();
            m_schemeHintLabel->hide();
        }
    }
}

double MeshGlobalMeshingWidget::currentGlobalSizeScale() const
{
    if (!m_automaticMax || m_automaticMax->isChecked() || !m_fineness)
        return 1.0;
    auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>();
    QVariantList ids;
    if (m_scopeMode && m_scopeMode->currentIndex() != 0)
    {
        for (int id : m_geometryIds[meshingDimension()])
            ids.append(id);
        if (ids.isEmpty())
            return 1.0;
    }
    const double span = MeshAutoSizing::geometrySpan(geometry, meshingDimension(), ids);
    if (span <= 0.0)
        return 1.0;
    const int tier = std::clamp(m_fineness->currentData().toInt(), 0, MeshAutoSizingFormula::kCustomDensityTier);
    const double autoMax = MeshAutoSizingFormula::maximumFromDensityTier(span, tier);
    if (!(autoMax > 1.0e-12))
        return 1.0;
    return std::clamp(ui->dsMax->value() / autoMax, 0.05, 20.0);
}

void MeshGlobalMeshingWidget::syncAutoDomainNodes(bool refreshUntouched, bool createNodes,
                                                  const QString& onlyNodeUuid)
{
    if (m_loadingJson || meshingDimension() != 3 || !m_fineness)
        return;
    auto* controller = dynamic_cast<MeshModuleController*>(
        ServiceRegistry::instance().getService<MeshModuleControllerService>());
    if (!controller)
        return;
    const int tier = std::clamp(m_fineness->currentData().toInt(), 0, MeshAutoSizingFormula::kCustomDensityTier);
    const int nativeLevel = std::clamp(MeshAutoSizingFormula::nativeFinenessFromDensityTier(tier), 0, 4);
    const double totalScale = std::clamp(
        MeshAutoSizingFormula::tierScaleRelativeToNative(tier) * currentGlobalSizeScale(), 0.05, 20.0);
    const double manualMin = (m_automaticMin && !m_automaticMin->isChecked()) ? ui->dsMin->value() : 0.0;
    controller->ensureAutoMeshNodes(nativeLevel, refreshUntouched, totalScale, manualMin, createNodes, onlyNodeUuid);
}

void MeshGlobalMeshingWidget::updateSizeModeIndicators()
{
    const bool autoMax = !m_automaticMax || m_automaticMax->isChecked();
    const bool autoMin = !m_automaticMin || m_automaticMin->isChecked();
    if (m_maxAutoState) {
        m_maxAutoState->setText(autoMax ? tr("自动") : tr("手动"));
        m_maxAutoState->setStyleSheet(autoMax ? QString() : QStringLiteral("color: palette(highlight); font-weight: 600;"));
    }
    if (m_minAutoState) {
        m_minAutoState->setText(autoMin ? tr("自动参考（无下限）") : tr("手动下限"));
        m_minAutoState->setStyleSheet(autoMin ? QString() : QStringLiteral("color: palette(highlight); font-weight: 600;"));
    }
    ui->dsMin->setToolTip(autoMin
        ? tr("当前仅显示按模型推算的参考值，实际不强制限制最小尺寸，以避免薄壁或狭缝区域产生表面重叠；"
             "手动输入数值后，将作为实际最小下限生效。")
        : tr("当前为手动最小尺寸下限：网格尺寸不会小于该值；点击「恢复自动」可取消硬下限并由系统自适应。"));
    if (m_resetAutoSize)
        m_resetAutoSize->setEnabled(!autoMax || !autoMin);
}

void MeshGlobalMeshingWidget::updateAutomaticSize()
{
    if (!m_automaticMax || !m_automaticMin || !m_fineness)
        return;
    const bool autoMaxEnabled = m_automaticMax->isChecked();
    const bool autoMinEnabled = m_automaticMin->isChecked();
    if (!autoMaxEnabled && !autoMinEnabled)
    {
        updateSizeModeIndicators();
        return;
    }
    auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>();
    QVariantList ids;
    if (m_scopeMode && m_scopeMode->currentIndex() != 0)
    {
        for (int id : m_geometryIds[meshingDimension()])
            ids.append(id);
        if (ids.isEmpty())
        {
            updateSizeModeIndicators();
            return;
        }
    }
    const double span = MeshAutoSizing::geometrySpan(geometry, meshingDimension(), ids);
    if (span <= 0.0)
    {
        updateSizeModeIndicators();
        return;
    }

    QScopedValueRollback<bool> guard(m_updatingSizes, true);
    const int tier = std::clamp(m_fineness->currentData().toInt(), 0, MeshAutoSizingFormula::kCustomDensityTier);
    const double autoMax = MeshAutoSizingFormula::maximumFromDensityTier(span, tier);
    double autoMin = 0.0;
    if (geometry)
    {
        if (auto snap = geometry->nativeCadSnapshot())
        {
            QVector<int> scopeSolids;
            if (m_scopeMode && m_scopeMode->currentIndex() != 0 && meshingDimension() == 3)
                for (int id : m_geometryIds[3])
                    scopeSolids.push_back(id);
            if (m_cachedScaleSnap != snap.get() || m_cachedScaleSolids != scopeSolids)
            {
                const auto measured = MeshAutoSizing::measure(*snap, scopeSolids);
                m_cachedScaleSnap = snap.get();
                m_cachedScaleSolids = scopeSolids;
                m_cachedScaleValid = measured.valid;
                m_cachedScaleExtent = measured.extent;
                m_cachedScaleFeature = measured.feature;
            }
            if (m_cachedScaleValid)
            {
                MeshAutoSizing::Scale scale;
                scale.valid = true;
                scale.extent = m_cachedScaleExtent;
                scale.feature = m_cachedScaleFeature;
                const QString density = (tier <= 2) ? QStringLiteral("few") : (tier >= 6 ? QStringLiteral("fine") : QStringLiteral("normal"));
                const auto sizing = MeshAutoSizing::infer(scale, density);
                if (sizing.minSize > 0.0)
                    autoMin = sizing.minSize;
            }
        }
    }
    const double minimum = !autoMinEnabled ? ui->dsMin->value() : 0.0;
    if (autoMaxEnabled)
        ui->dsMax->setValue(std::max({autoMax, minimum, 1.0e-6}));
    if (autoMinEnabled)
    {
        double targetMin = (autoMin > 0.0) ? autoMin : (autoMax * 0.1);
        if (!autoMaxEnabled && autoMax > 1.0e-12)
            targetMin *= (ui->dsMax->value() / autoMax);
        targetMin = std::clamp(targetMin, 1.0e-6, std::max(1.0e-6, ui->dsMax->value() * 0.5));
        ui->dsMin->setValue(targetMin);
    }
    updateSizeModeIndicators();
}

QString MeshGlobalMeshingWidget::tempDirPath() const
{
    return MeshWorkingPaths::tempGridDir();
}

QString MeshGlobalMeshingWidget::tempVtkPath() const
{
    return QDir(m_completedOutput ? m_completedOutput->path() : tempDirPath())
        .filePath(QStringLiteral("mesh.vtk"));
}

QString MeshGlobalMeshingWidget::tempNasPath() const
{
    return QDir(m_completedOutput ? m_completedOutput->path() : tempDirPath())
        .filePath(QStringLiteral("mesh.nas"));
}

void MeshGlobalMeshingWidget::onGenerate()
{
    runMeshing();
}

void MeshGlobalMeshingWidget::runMeshing(QWidget* previewOrigin, MeshControlSelectionPresentation* presentation,
                                          QWidget* feedbackOrigin)
{
    auto totalTimer = std::make_shared<QElapsedTimer>();
    totalTimer->start();
    const QString targetIncrementalUuid = m_incrementalDomainUuid;
    m_incrementalDomainUuid.clear();
    const bool preview = previewOrigin != nullptr;
    if (m_thread) {
        if (m_threadIsPreview && !preview) {
            m_pendingGenerate = true;
            m_pendingIncrementalUuid = targetIncrementalUuid;
            m_pendingFeedbackOrigin = feedbackOrigin;
            SmeshMeshGenerator::requestCancellation(m_cancelled);
            appendLog(tr("正在停止方案预览并启动网格划分…"));
            return;
        }
        if (previewOrigin) appendLog(tr("网格任务仍在运行，请稍候。"));
        return;
    }
    clearAutomaticPreview(true, !preview);
    QWidget* origin = previewOrigin ? previewOrigin : feedbackOrigin ? feedbackOrigin : this;
    const auto fail = [this, origin](const QString& message) { showPlanMessage(origin, message); };
    if (activeMeshThread && !activeMeshThread->isFinished())
    {
        fail(tr("上一项网格任务仍在结束，请稍候。"));
        return;
    }
    auto* preService = ServiceRegistry::instance().getService<PreProcessingService>();
    if (!preService)
    {
        fail(tr("前处理功能尚未就绪，请稍后重试。"));
        return;
    }

    refreshGeometryScope();
    if (const QString error = geometryScopeError(); !error.isEmpty())
    {
        fail(error);
        return;
    }
    Params p = collectParams();
    if (preview && !p.automaticSweep)
        return;
    p.previewAutomaticPlan = preview;
    // A local settings button must not silently disable the global auto planner.
    // Automatic mode always rebuilds the conforming parent mesh.
    p.allGeometry = m_scopeMode->currentIndex() == 0;
    p.autoPartition = m_autoPartition->isChecked();
    if (!p.allGeometry) {
        for (int id : m_geometryIds[p.dimension]) {
            SmeshEntityReference ref; ref.dimension = p.dimension; ref.entityId = id;
            p.geometryScope.append(ref);
        }
    }
    stopGeometryPick();
    QString geometryPath;
    QString geometryDiagnostic;
    if (!preService->prepareMeshingGeometry(p.dimension, geometryPath, geometryDiagnostic))
    {
        fail(tr("网格几何准备失败：%1").arg(geometryDiagnostic));
        return;
    }
    if (!QFileInfo::exists(geometryPath) || QFileInfo(geometryPath).size() <= 0)
    {
        fail(tr("网格几何导出文件不存在或为空。"));
        return;
    }
    if (!preview)
        PublicVariables::instance().set(PublicConstants::kMeshDimension, p.dimension, "mesh");
    p.inputGeometryPath = geometryPath;

    if (auto* meshService = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        const QVector<EdgeControlRule> edgeRules = meshService->edgeControlRules();
        const QVector<FaceControlRule> faceRules = meshService->faceControlRules();
        const QVector<VolumeControlRule> volumeRules = meshService->volumeControlRules();

        auto appendControl = [&](int dimension, int entityId, double targetSize)
        {
            if (!preService->listEntityIds(dimension).contains(QString::number(entityId)) ||
                !std::isfinite(targetSize) || targetSize <= 0.0)
            {
                ++p.skippedLocalControlCount;
                return;
            }

            // A restriction larger than the global maximum cannot refine anything.
            if (targetSize >= p.lenMax * 0.999999)
            {
                ++p.skippedLocalControlCount;
                return;
            }

            SmeshLocalSizeControl control;
            control.dimension = dimension;
            control.entityId = entityId;
            if (targetSize < p.lenMin)
                ++p.clampedLocalControlCount;
            control.targetSize = std::max(p.lenMin, targetSize);
            p.localSizeControls.push_back(control);
        };

        for (const EdgeControlRule& rule : edgeRules)
        {
            for (int entityId : parseEntityIdSet(rule.edgeIds))
            {
                double target = rule.maxSize;
                appendControl(1, entityId, target);
            }
        }

        for (const FaceControlRule& rule : faceRules)
        {
            const double target = rule.maxSize > 0.0
                                      ? rule.maxSize
                                      : MeshFaceSizePolicy::target(rule.localSizeFactor, p.lenMax);
            for (int entityId : parseEntityIdSet(rule.faceIds))
                appendControl(2, entityId, target);
        }

        for (const VolumeControlRule& rule : volumeRules)
        {
            const double target = rule.maxSize > 0.0
                                      ? rule.maxSize
                                      : (rule.localSizeFactor > 0.0 ? rule.localSizeFactor * p.lenMax : 0.0);
            for (int entityId : parseEntityIdSet(rule.volumeIds))
                appendControl(3, entityId, target);
        }

        const int configuredRules = edgeRules.size() + faceRules.size() + volumeRules.size();
        if (configuredRules > 0)
        {
            appendLog(QStringLiteral("局部尺寸：边 %1，面 %2，体 %3；有效实体 %4")
                          .arg(edgeRules.size())
                          .arg(faceRules.size())
                          .arg(volumeRules.size())
                          .arg(p.localSizeControls.size()));
        }
    }

    if (p.lenMin > p.lenMax)
    {
        fail(tr("最小尺寸不能大于最大尺寸。"));
        return;
    }

    if (p.elemType == kElemTypeHex8FromTet && p.dimension != 3)
    {
        fail(tr("八节点六面体转换仅适用于三维体网格。"));
        return;
    }

    if (p.inputGeometryPath.isEmpty() || !QFileInfo::exists(p.inputGeometryPath))
    {
        fail(tr("几何模型文件不存在，请先完成几何建模。"));
        return;
    }


    bool incrementalMerge = false;
    bool conformalIncremental = false;
    QSet<int> incrementalSolidIds;
    QString incrementalDomainName;
    if(auto* controller=dynamic_cast<MeshModuleController*>(ServiceRegistry::instance().getService<MeshModuleControllerService>())) {
        if (!preview && p.dimension == 3 && targetIncrementalUuid.isEmpty()) {
            const auto freshCfg = MeshSmeshWorkflowState::autoDecomposeConfigForPlan(getUuid());
            p.autoDecomposeStrategies = freshCfg.strategies;
            p.autoDecomposeExcluded.clear();
            for (int id : freshCfg.excludedVolumeUiIds)
                if (id > 0) p.autoDecomposeExcluded.push_back({3, id, 0});
        }
        QString error;
        if(!controller->collectSmeshWorkflow(getUuid(),p.workflow,error)) {
            fail(error);return;
        }
        const bool requiresAuto = !p.workflow.regionalMethods.isEmpty() ||
            std::any_of(p.workflow.submeshes.cbegin(), p.workflow.submeshes.cend(),
                [](const auto& sub) { return sub.dimension == 3 && sub.algorithmMode >= SmeshMeshOptions::MappedHex; });
        if (requiresAuto && !p.automaticSweep) {
            if (p.dimension != 3) {
                fail(tr("指定结构化或扫掠算法需要三维体网格，请检查整体剖分设置。"));
                return;
            }
            fail(tr("已有区域指定结构化或扫掠算法。请先将整体算法改为“自动（六面体优先）”，再生成网格。"));
            return;
        }
        if (!targetIncrementalUuid.isEmpty() && !preview) {
            if (p.dimension != 3) {
                fail(tr("单域增量划分仅支持三维体网格。"));
                return;
            }
            SmeshSubmeshSettings targetSub;
            bool foundSub = false;
            for (const auto& sub : p.workflow.submeshes) {
                if (sub.uuid == targetIncrementalUuid && sub.dimension == 3) {
                    targetSub = sub;
                    foundSub = true;
                    break;
                }
            }
            if (!foundSub || targetSub.entityIds.isEmpty()) {
                fail(tr("该体网格设置未选择任何几何体，请先勾选几何范围。"));
                return;
            }
            incrementalDomainName = targetSub.name;
            const int totalModelSolids = preService ? preService->listEntityIds(3).size() : 0;
            conformalIncremental =
                (p.autoPartition || p.automaticSweep || !p.workflow.sweeps.isEmpty()) &&
                totalModelSolids > targetSub.entityIds.size();
            p.workflow.computeSubmeshUuid.clear();

            if (conformalIncremental) {
                // Unify conformal incremental remeshing onto the full persistent native SMESH_Mesh
                // session so modified/adjacent domains stay node-conformal and untouched domains
                // are retained without destructive VTK replacement.
                for (int sid : targetSub.entityIds)
                    incrementalSolidIds.insert(sid);
                appendLog(tr("开始增量更新域「%1」（%2 个几何体）…")
                              .arg(incrementalDomainName).arg(targetSub.entityIds.size()));
            } else {
                incrementalMerge = true;
                p.allGeometry = false;
                p.geometryScope.clear();
                for (int sid : targetSub.entityIds) {
                    incrementalSolidIds.insert(sid);
                    p.geometryScope.push_back({3, sid, 0});
                }

                // Keep only the target submesh and its descendant child submeshes.
                QSet<QString> keptUuids{targetSub.uuid};
                bool added = true;
                while (added) {
                    added = false;
                    for (const auto& sub : p.workflow.submeshes) {
                        if (!keptUuids.contains(sub.uuid) && keptUuids.contains(sub.parentUuid)) {
                            keptUuids.insert(sub.uuid);
                            added = true;
                        }
                    }
                }
                QVector<SmeshSubmeshSettings> filteredSubs;
                for (auto sub : p.workflow.submeshes) {
                    if (!keptUuids.contains(sub.uuid)) continue;
                    if (sub.uuid == targetSub.uuid) sub.parentUuid = p.workflow.meshUuid;
                    filteredSubs.push_back(std::move(sub));
                }
                p.workflow.submeshes = std::move(filteredSubs);

                QVector<SmeshRegionalMethodSettings> filteredMethods;
                for (const auto& rm : p.workflow.regionalMethods)
                    if (incrementalSolidIds.contains(rm.volume.entityId)) filteredMethods.push_back(rm);
                p.workflow.regionalMethods = std::move(filteredMethods);

                QVector<SmeshSweepSettings> filteredSweeps;
                for (const auto& sw : p.workflow.sweeps)
                    if (!sw.partitionRegion && incrementalSolidIds.contains(sw.volume.entityId))
                        filteredSweeps.push_back(sw);
                p.workflow.sweeps = std::move(filteredSweeps);

                QVector<SmeshPartitionSettings> filteredParts;
                for (const auto& pt : p.workflow.partitions)
                    if (pt.targetVolumeUiId <= 0 || incrementalSolidIds.contains(pt.targetVolumeUiId))
                        filteredParts.push_back(pt);
                p.workflow.partitions = std::move(filteredParts);

                QVector<SmeshEntityReference> filteredExcl;
                for (const auto& ex : p.autoDecomposeExcluded)
                    if (ex.dimension != 3 || incrementalSolidIds.contains(ex.entityId))
                        filteredExcl.push_back(ex);
                p.autoDecomposeExcluded = std::move(filteredExcl);

                if (!p.localSizeControls.isEmpty()) {
                    QSet<int> ownedEdges, ownedFaces;
                    for (int sid : incrementalSolidIds) {
                        for (const auto& s : preService->entitySubshapeIds(3, sid, 2))
                            ownedFaces.insert(s.toInt());
                        for (const auto& s : preService->entitySubshapeIds(3, sid, 1))
                            ownedEdges.insert(s.toInt());
                    }
                    QVector<SmeshLocalSizeControl> filteredCtrls;
                    for (const auto& c : p.localSizeControls) {
                        if ((c.dimension == 3 && incrementalSolidIds.contains(c.entityId)) ||
                            (c.dimension == 2 && ownedFaces.contains(c.entityId)) ||
                            (c.dimension == 1 && ownedEdges.contains(c.entityId)))
                            filteredCtrls.push_back(c);
                    }
                    p.localSizeControls = std::move(filteredCtrls);
                }
                appendLog(tr("开始单域增量划分：「%1」（%2 个几何体）…")
                              .arg(incrementalDomainName).arg(incrementalSolidIds.size()));
            }
        } else if (!m_computeSubmeshUuid.isEmpty() && (p.automaticSweep || !p.workflow.sweeps.isEmpty()))
            appendLog(tr("已应用区域网格设置，将重新生成整体网格以保持共享界面连接。"));
        else p.workflow.computeSubmeshUuid = m_computeSubmeshUuid;
    }

    QDir dir(tempDirPath());
    if (!MeshWorkingPaths::prepare() || !dir.mkpath(tempDirPath())) {
        fail(tr("无法创建当前工程的网格临时目录。"));return;
    }
    auto output = std::make_shared<QTemporaryDir>(dir.filePath(QStringLiteral("job-XXXXXX")));
    if (!output->isValid())
    {
        fail(tr("无法创建网格任务的输出目录。"));
        return;
    }

    const QFileInfo sourceGeometry(geometryPath);
    const auto sourceModified = sourceGeometry.lastModified();
    const qint64 sourceBytes = sourceGeometry.size();
    QString geometryStamp;
    if (!preview && p.dimension == 3) {
        QFile brep(geometryPath);
        QFile index(geometryPath + QStringLiteral(".shape-index.json"));
        QCryptographicHash brepHash(QCryptographicHash::Sha256);
        if (brep.open(QIODevice::ReadOnly) && brepHash.addData(&brep)) {
            QCryptographicHash indexHash(QCryptographicHash::Sha256);
            if (!index.exists() || (index.open(QIODevice::ReadOnly) && indexHash.addData(&index))) {
                geometryStamp = QStringLiteral("brep-v1:%1:%2")
                    .arg(QString::fromLatin1(brepHash.result().toHex()),
                         QString::fromLatin1(indexHash.result().toHex()));
            }
        }
    }
    if (p.automaticSweep) {
        const QString snapshot = QDir(output->path()).filePath(QStringLiteral("geometry.brep"));
        const QString indexSuffix = QStringLiteral(".shape-index.json");
        if (!QFile::copy(geometryPath, snapshot) ||
            (QFileInfo::exists(geometryPath + indexSuffix) &&
             !QFile::copy(geometryPath + indexSuffix, snapshot + indexSuffix))) {
            fail(tr("无法创建用于本次划分的几何快照。"));
            return;
        }
        p.inputGeometryPath = snapshot;
    }

    const QString requestFingerprint = preview ? autoPreviewFingerprint() : QString{};
    QPointer<MeshAutomaticPlanWidget> taskPanel = (preview || (feedbackOrigin && feedbackOrigin != this))
        ? ensurePlanPanel(origin)
        : nullptr;
    if (taskPanel) taskPanel->setBusy(preview);
    else if (!preview) setGlobalTaskStatus(tr("正在生成网格…"), true);
    m_cancelButton->setText(preview ? tr("取消预览") : tr("取消"));
    m_threadIsPreview = preview;
    m_thread = new QThread;
    activeMeshThread = m_thread;
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    const auto cancelled = m_cancelled;
    if (preview) {
        m_previewOrigin = previewOrigin;
        m_previewPresentation = presentation;
        previewOrigin->installEventFilter(this);
        if (taskPanel) taskPanel->parentWidget()->installEventFilter(this);
        if (auto* view = previewOrigin->findChild<QComboBox*>(QStringLiteral("meshSettingsViewSelector"))) {
            m_previewViewChanged = connect(view, qOverload<int>(&QComboBox::currentIndexChanged),
                                           this, [this, originPtr = QPointer<QWidget>(previewOrigin), presentation] {
                if (!originPtr || !originPtr->isVisible() || !presentation) return;
                if (presentation->showingGeometry())
                    QMetaObject::invokeMethod(this, [this, originPtr, presentation] {
                        restoreAutomaticPreview(originPtr.data(), presentation);
                    }, Qt::QueuedConnection);
                else
                    clearAutomaticPreview(false, false, false);
            });
        }
    }
    auto* worker = new MeshGlobalWorker(p);
    worker->hostWidget = this;
    worker->cancelled = cancelled;
    worker->output = output;
    worker->m_tempVtkPath = QDir(output->path()).filePath(QStringLiteral("mesh.vtk"));
    worker->m_tempNasPath = QDir(output->path()).filePath(QStringLiteral("mesh.nas"));
    worker->moveToThread(m_thread);

    connect(m_thread, &QThread::started, worker, &MeshGlobalWorker::run);
    connect(worker, &MeshGlobalWorker::finishedOK, m_thread, &QThread::quit, Qt::DirectConnection);
    connect(worker, &MeshGlobalWorker::finishedFail, m_thread, &QThread::quit, Qt::DirectConnection);
    connect(worker, &MeshGlobalWorker::planReady, m_thread, &QThread::quit, Qt::DirectConnection);
    connect(worker, &MeshGlobalWorker::planReady, this,
            [this, cancelled, geometryPath, sourceModified, sourceBytes, requestFingerprint](const QString& text,
                const QJsonArray& rows, const QJsonArray& blockEdges, const QJsonArray& blockFaces,
                bool executable, bool simplifiedTopologyPreview) {
        if (cancelled->load()) return;
        const QFileInfo current(geometryPath);
        if (!current.exists() || current.lastModified() != sourceModified || current.size() != sourceBytes) {
            if (m_previewOrigin && m_previewOrigin->isVisible())
                showPlanMessage(m_previewOrigin, tr("几何已变化，请重新预览网格方案。"));
            return;
        }
        if (autoPreviewFingerprint() == requestFingerprint) {
            m_cachedPreview.valid = true;
            m_cachedPreview.fingerprint = requestFingerprint;
            m_cachedPreview.sourceGeometryPath = geometryPath;
            m_cachedPreview.sourceModified = sourceModified;
            m_cachedPreview.sourceBytes = sourceBytes;
            m_cachedPreview.text = text;
            m_cachedPreview.rows = rows;
            m_cachedPreview.blockEdges = blockEdges;
            m_cachedPreview.blockFaces = blockFaces;
            m_cachedPreview.executable = executable;
            m_cachedPreview.simplifiedTopologyPreview = simplifiedTopologyPreview;
            m_cachedPreview.showEdges = !blockEdges.isEmpty();
            m_cachedPreview.showFaces = !blockFaces.isEmpty();
        }
        if (!m_previewOrigin || !m_previewOrigin->isVisible() ||
            !m_previewPresentation || !m_previewPresentation->showingGeometry() ||
            ui->cmbAlgo->currentData().toInt() != kAutomaticSweepAlgorithm) return;
        showAutomaticPlan(text, rows, blockEdges, blockFaces, executable,
                          m_cachedPreview.showEdges, m_cachedPreview.showFaces,
                          simplifiedTopologyPreview);
    });
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, m_thread,
            [thread = m_thread, cancelled] {
                SmeshMeshGenerator::requestCancellation(cancelled);
                thread->wait();
            });
    connect(worker, &MeshGlobalWorker::log, this,
            [this](const QString& s)
            {
                appendLog(s);
            });

    auto workerTimer = std::make_shared<QElapsedTimer>();
    connect(worker, &MeshGlobalWorker::finishedOK, this,
            [this, cancelled, output, taskPanel, automatic = p.automaticSweep, geometryPath, sourceModified, sourceBytes,
             incrementalMerge, conformalIncremental, incrementalSolidIds, incrementalDomainName, geometryStamp, totalTimer]
            (const QString& vtk, const QString& nas, vtkSmartPointer<vtkUnstructuredGrid> grid)
            {
                if (cancelled->load())
                    return;
                if (automatic || !geometryStamp.isEmpty()) {
                    auto* pre = ServiceRegistry::instance().getService<PreProcessingService>();
                    QString current, diagnostic;
                    if (!pre || !pre->prepareMeshingGeometry(3, current, diagnostic) ||
                        current != geometryPath || QFileInfo(current).lastModified() != sourceModified ||
                        QFileInfo(current).size() != sourceBytes) {
                        const QString message = tr("划分期间几何已变化，已保留原网格。请重新生成。");
                        appendLog(message);
                        if (taskPanel) taskPanel->setMessage(message, true);
                        return;
                    }
                }
                if (incrementalMerge)
                    appendLog(tr("域「%1」增量划分完成，正在合并显示。").arg(incrementalDomainName));
                else if (conformalIncremental)
                    appendLog(tr("域「%1」增量更新完成，正在刷新显示。").arg(incrementalDomainName));
                if (taskPanel) taskPanel->setMessage(tr("网格生成完成，正在更新显示。"));
                else setGlobalTaskStatus(tr("网格生成完成，正在更新显示…"), true);

                auto* service =
                    ServiceRegistry::instance().getService<MeshModuleControllerService>();
                if (service)
                {
                    QString err;
                    auto* controller = dynamic_cast<MeshModuleController*>(service);
                    bool imported = false;
                    if (conformalIncremental && controller && controller->hasMeshGrid() &&
                        (geometryStamp.isEmpty() || controller->meshGeometryStamp() != geometryStamp)) {
                        err = tr("无法确认现有网格与当前几何的域对应关系，原网格已保留。请先重新生成整体网格。");
                        imported = false;
                    } else {
                        imported = (controller && incrementalMerge)
                            ? controller->mergeGeneratedSmeshGrid(std::move(grid), vtk, incrementalSolidIds, geometryStamp, &err)
                            : controller
                                ? controller->importGeneratedSmeshGrid(std::move(grid), vtk, &err, geometryStamp)
                                : service->importGeneratedSmeshMesh(vtk, &err);
                    }
                    if (!imported)
                    {
                        appendLog(QStringLiteral("生成的网格导入失败：%1").arg(err));
                        if (taskPanel) taskPanel->setMessage(tr("网格已生成，但导入失败：%1").arg(err), true);
                        else setGlobalTaskStatus(tr("网格导入失败：%1").arg(err), false, true);
                    }
                    else
                    {
                        m_completedOutput = output;
                        emit meshGenerated(vtk, nas);
                        const QString doneMsg = (incrementalMerge || conformalIncremental)
                            ? tr("域「%1」已增量更新到当前网格").arg(incrementalDomainName)
                            : tr("网格生成完成");
                        if (taskPanel) taskPanel->setMessage(doneMsg);
                        else setGlobalTaskStatus(QString());
                    }
                }
                else if (!incrementalMerge) {
                    m_completedOutput = output;
                    emit meshGenerated(vtk, nas);
                }
            });

    connect(worker, &MeshGlobalWorker::finishedFail, this,
            [this, cancelled, preview, taskPanel](const QString& err)
            {
                if (cancelled->load() || (preview && (!m_previewOrigin || !m_previewOrigin->isVisible())))
                    return;
                QString message = SmeshFailureExplanation::summarizeForUser(err);
                const QString title = preview ? tr("自动网格规划失败") : tr("网格生成失败");
                if (message.startsWith(QStringLiteral("网格划分失败")) ||
                    message.startsWith(QStringLiteral("网格生成失败")))
                    appendLog(message);
                else
                    appendLog(QStringLiteral("%1：%2").arg(title, message));
                if (taskPanel) taskPanel->setMessage(message, true);
                else setGlobalTaskStatus(message, false, true);
            });

    connect(m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, this, [this, cancelled, preview, taskPanel] {
        const bool wasPending = m_pendingGenerate;
        const QString pendingIncr = m_pendingIncrementalUuid;
        const QPointer<QWidget> pendingOrigin = m_pendingFeedbackOrigin;
        m_pendingGenerate = false;
        m_pendingIncrementalUuid.clear();
        m_pendingFeedbackOrigin.clear();
        m_thread = nullptr;
        m_threadIsPreview = false;
        m_cancelled.reset();
        updateGeometryScope();
        m_cancelButton->setEnabled(false);
        if (cancelled->load()) {
            const QString message = preview ? tr("预览已取消，可修改设置后重新预览。") : tr("网格生成已取消，原网格保持不变。");
            appendLog(message);
            if (taskPanel) taskPanel->setMessage(message);
            else if (!preview) setGlobalTaskStatus(message);
        }
        if (wasPending) {
            QMetaObject::invokeMethod(this, [this, pendingIncr, pendingOrigin] {
                m_incrementalDomainUuid = pendingIncr;
                runMeshing(nullptr, nullptr, pendingOrigin.data());
            }, Qt::QueuedConnection);
        }
    });
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    ui->generateButton->setEnabled(preview);
    if (m_createSchemeButton) m_createSchemeButton->setEnabled(false);
    m_cancelButton->setEnabled(true);
    workerTimer->start();
    m_thread->start();
}

void MeshGlobalMeshingWidget::refreshDecomposeSummary()
{
    bool changed = false;
    if (!getUuid().isEmpty()) {
        const auto cfg = MeshSmeshWorkflowState::autoDecomposeConfigForPlan(getUuid());
        changed = (cfg.strategies != m_decomposeStrategies || cfg.excludedVolumeUiIds != m_decomposeExcluded);
        m_decomposeStrategies = cfg.strategies;
        m_decomposeExcluded = cfg.excludedVolumeUiIds;
    }
    if (changed)
        clearAutomaticPreview(true, true);
}

QString MeshGlobalMeshingWidget::autoPreviewFingerprint() const
{
    QStringList parts;
    parts << QString::number(meshingDimension())
          << QString::number(ui->cmbAlgo->currentData().toInt())
          << QString::number(m_scopeMode ? m_scopeMode->currentIndex() : 0)
          << QString::number(m_autoPartition ? int(m_autoPartition->isChecked()) : 1)
          << QString::number(m_allowTetFallback ? int(m_allowTetFallback->isChecked()) : 0)
          << QString::number(m_decomposeStrategies);
    auto appendSorted = [&parts](const QString& prefix, QList<int> ids) {
        std::sort(ids.begin(), ids.end());
        QStringList strIds;
        for (int id : ids) strIds << QString::number(id);
        parts << QStringLiteral("%1=%2").arg(prefix, strIds.join(QLatin1Char(',')));
    };
    appendSorted(QStringLiteral("sel"), m_geometryIds[meshingDimension()]);
    appendSorted(QStringLiteral("avail"), m_availableGeometryIds.values());
    QList<int> exclIds;
    for (int id : m_decomposeExcluded) exclIds << id;
    appendSorted(QStringLiteral("excl"), exclIds);
    if (!getUuid().isEmpty()) {
        const auto rules = MeshSmeshWorkflowState::partitionRulesForPlan(getUuid());
        for (const auto& r : rules) {
            parts << QStringLiteral("p:%1:%2:%3:%4")
                         .arg(int(r.enabled)).arg(r.axis)
                         .arg(r.coordinate, 0, 'g', 12).arg(r.targetVolumeUiId);
        }
        const auto sweeps = MeshSmeshWorkflowState::sweepTasksForPlan(getUuid());
        for (const auto& t : sweeps) {
            parts << QStringLiteral("s:%1:%2:%3:%4")
                         .arg(int(t.partitionRegion)).arg(t.objectId).arg(t.sourceFaceId).arg(t.targetFaceId);
        }
    }
    return parts.join(QLatin1Char('|'));
}

void MeshGlobalMeshingWidget::invalidateAutomaticPreviewCache()
{
    if (m_planPanel || m_previewOrigin || m_cachedPreview.valid)
        clearAutomaticPreview(true, true);
}

void MeshGlobalMeshingWidget::restoreAutomaticPreview(QWidget* origin, MeshControlSelectionPresentation* presentation)
{
    if (m_thread) return;
    if (meshingDimension() != 3 || ui->cmbAlgo->currentData().toInt() != kAutomaticSweepAlgorithm) return;
    if (!origin || origin == this || !origin->isVisible() || !presentation || !presentation->showingGeometry())
        return;
    if (!geometryScopeError().isEmpty()) return;

    bool cacheValid = m_cachedPreview.valid;
    if (cacheValid) {
        const QFileInfo cur(m_cachedPreview.sourceGeometryPath);
        if (!cur.exists() || cur.lastModified() != m_cachedPreview.sourceModified ||
            cur.size() != m_cachedPreview.sourceBytes ||
            autoPreviewFingerprint() != m_cachedPreview.fingerprint) {
            m_cachedPreview.valid = false;
            cacheValid = false;
        }
    }
    // Strictly on-demand: never start background computation on node entry when no valid cache exists.
    if (!cacheValid)
        return;
    clearAutomaticPreview(false, false);
    m_previewOrigin = origin;
    m_previewPresentation = presentation;
    origin->installEventFilter(this);
    if (auto* host = ensurePlanPanel(origin))
        if (host->parentWidget()) host->parentWidget()->installEventFilter(this);
    if (auto* view = origin->findChild<QComboBox*>(QStringLiteral("meshSettingsViewSelector"))) {
        m_previewViewChanged = connect(view, qOverload<int>(&QComboBox::currentIndexChanged),
                                       this, [this, originPtr = QPointer<QWidget>(origin), presentation] {
            if (!originPtr || !originPtr->isVisible() || !presentation) return;
            if (presentation->showingGeometry())
                QMetaObject::invokeMethod(this, [this, originPtr, presentation] {
                    restoreAutomaticPreview(originPtr.data(), presentation);
                }, Qt::QueuedConnection);
            else
                clearAutomaticPreview(false, false, false);
        });
    }
    showAutomaticPlan(m_cachedPreview.text, m_cachedPreview.rows,
                      m_cachedPreview.blockEdges, m_cachedPreview.blockFaces,
                      m_cachedPreview.executable, m_cachedPreview.showEdges,
                      m_cachedPreview.showFaces, m_cachedPreview.simplifiedTopologyPreview);
}

void MeshGlobalMeshingWidget::previewAutomaticPlan(QWidget* origin, MeshControlSelectionPresentation* presentation)
{
    if (!origin || origin == this) {
        emit configureDecomposeRequested();
        return;
    }
    if (!origin->isVisible() || !presentation) return;
    applyDeferredLoadJson();
    if (meshingDimension() != 3) {
        showPlanMessage(origin, tr("当前为二维网格。请在整体剖分中选择“三维体网格”后再预览。"));
        return;
    }
    if (ui->cmbAlgo->currentData().toInt() != kAutomaticSweepAlgorithm) {
        const int idx = ui->cmbAlgo->findData(kAutomaticSweepAlgorithm);
        if (idx >= 0) ui->cmbAlgo->setCurrentIndex(idx);
    }
    if (auto* view = origin->findChild<QComboBox*>(QStringLiteral("meshSettingsViewSelector")))
        view->setCurrentIndex(0);
    runMeshing(origin, presentation);
}

MeshAutomaticPlanWidget* MeshGlobalMeshingWidget::ensurePlanPanel(QWidget* origin)
{
    if (!origin) origin = this;
    auto* host = origin->findChild<QWidget*>(QStringLiteral("meshAutomaticPlanHost"));
    if (!host) return nullptr;
    if (m_planPanel && m_planPanel->parentWidget() == host) {
        revealInlineResult(m_planPanel);
        return m_planPanel;
    }
    if (m_planPanel) { m_planPanel->hide(); m_planPanel->deleteLater(); }
    auto* panel = new MeshAutomaticPlanWidget(host);
    m_planPanel = panel;
    host->layout()->addWidget(panel);
    connect(panel, &MeshAutomaticPlanWidget::regionSelected, this, [this](int id) {
        if (m_cuttingFacesVisible) return;
        if (m_availableGeometryIds.contains(id) && m_previewPresentation && m_previewPresentation->showingGeometry())
            if (auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>())
                geometry->highlightEntities(3, QList<int>{id}, false);
    });
    connect(panel, &MeshAutomaticPlanWidget::assignRequested, this, [this](int id) {
        clearAutomaticPreview();
        emit assignRegionalMethodRequested(id);
    });
    connect(panel, &MeshAutomaticPlanWidget::partitionRequested, this, [this](int id) {
        clearAutomaticPreview();
        emit configurePartitionForVolumeRequested(id);
    });
    connect(panel, &MeshAutomaticPlanWidget::forceTetRequested, this, [this](int id) {
        clearAutomaticPreview();
        emit markVolumeForceTetRequested(id);
    });
    connect(panel, &MeshAutomaticPlanWidget::generateRequested, this, [this, origin = QPointer<QWidget>(origin)] {
        if (origin) runMeshing(nullptr, nullptr, origin.data());
    });
    connect(panel, &MeshAutomaticPlanWidget::cancelRequested, this, [this] {
        SmeshMeshGenerator::requestCancellation(m_cancelled);
        m_cancelButton->setEnabled(false);
        if (m_planPanel)
            m_planPanel->setMessage(tr("正在终止…"));
        appendLog(tr("正在终止网格生成…"));
    });
    connect(panel, &MeshAutomaticPlanWidget::edgesVisibilityChanged, this, [this](bool visible) {
        if (m_cachedPreview.valid) m_cachedPreview.showEdges = visible;
        if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
            visual->setVisible(QStringLiteral("mesh.auto.preview.") + getUuid(), visible, true);
    });
    connect(panel, &MeshAutomaticPlanWidget::facesVisibilityChanged, this, [this](bool visible) {
        if (m_cachedPreview.valid) m_cachedPreview.showFaces = visible;
        setCuttingFacesVisible(visible);
    });
    panel->show();
    revealInlineResult(panel);
    return panel;
}

void MeshGlobalMeshingWidget::setGlobalTaskStatus(const QString& text, bool busy, bool error)
{
    if (m_taskProgressBar)
        m_taskProgressBar->setVisible(busy);
    if (m_taskStatusLabel) {
        m_taskStatusLabel->setText(text);
        StyleManager::setStatusTone(m_taskStatusLabel,
            error ? QStringLiteral("error") : QStringLiteral("muted"));
        m_taskStatusLabel->setVisible(!text.isEmpty());
    }
}

void MeshGlobalMeshingWidget::showPlanMessage(QWidget* origin, const QString& message, bool error)
{
    if (auto* panel = (origin && origin != this) ? ensurePlanPanel(origin) : nullptr)
        panel->setMessage(message, error);
    else
        setGlobalTaskStatus(message, false, error);
    appendLog(message);
}

void MeshGlobalMeshingWidget::clearAutomaticPreview(bool restoreSelection, bool invalidateCache, bool disconnectViewWatch)
{
    setCuttingFacesVisible(false);
    if (invalidateCache)
        m_cachedPreview = {};
    const auto origin = m_previewOrigin;
    auto* presentation = m_previewPresentation;
    m_previewOrigin = nullptr;
    m_previewPresentation = nullptr;
    if (origin) origin->removeEventFilter(this);
    if (m_planPanel && m_planPanel->parentWidget()) m_planPanel->parentWidget()->removeEventFilter(this);
    if (disconnectViewWatch) {
        disconnect(m_previewViewChanged);
        m_previewViewChanged = {};
    }
    if (origin && m_thread) SmeshMeshGenerator::requestCancellation(m_cancelled);
    if (m_planPanel) {
        m_planPanel->hide();
        m_planPanel->deleteLater();
        m_planPanel = nullptr;
    }
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>()) {
        const QString id = QStringLiteral("mesh.auto.preview.") + getUuid();
        if (visual->getProp(id)) visual->removeProp(id, false);
        if (visual->getProp(id + QStringLiteral(".faces")))
            visual->removeProp(id + QStringLiteral(".faces"), false);
        visual->render();
    }
    if (restoreSelection && origin && origin->isVisible() && presentation) {
        if (auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>())
            geometry->clearEntityHighlight();
        presentation->refresh();
    }
}

void MeshGlobalMeshingWidget::setCuttingFacesVisible(bool visible)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual) return;
    const QString id = QStringLiteral("mesh.auto.preview.") + getUuid() + QStringLiteral(".faces");
    if (visible && (!visual->getProp(id) || !m_previewOrigin || !m_previewPresentation)) return;
    if (visible && !m_cuttingFacesVisible) {
        m_cuttingFacesVisible = true;
        m_previewPresentation->setSelectionHighlightEnabled(false);
        // Fade only live CAD faces. Keep edge actors and the saved geometry intact.
        for (const auto& propId : visual->allIds()) {
            if (!propId.endsWith(QStringLiteral("_face"))) continue;
            auto* actor = vtkActor::SafeDownCast(visual->getProp(propId));
            if (!actor || !actor->GetVisibility() || !actor->GetProperty()) continue;
            PreviewCadStyle state;
            state.id = propId;
            state.actor = actor;
            state.opacity = actor->GetProperty()->GetOpacity();
            state.previewOpacity = state.opacity * 0.20;
            actor->GetProperty()->SetOpacity(state.previewOpacity);
            m_previewCadStyles.append(state);
        }
    } else if (!visible) {
        for (const auto& state : m_previewCadStyles) {
            auto* actor = vtkActor::SafeDownCast(visual->getProp(state.id));
            // Preserve later user opacity changes and replacement actors.
            if (actor && actor == state.actor && actor->GetProperty() &&
                std::abs(actor->GetProperty()->GetOpacity() - state.previewOpacity) < 1.0e-6)
                actor->GetProperty()->SetOpacity(state.opacity);
        }
        m_previewCadStyles.clear();
        if (m_cuttingFacesVisible && m_previewOrigin && m_previewPresentation)
            m_previewPresentation->setSelectionHighlightEnabled(true);
        m_cuttingFacesVisible = false;
    }
    visual->setVisible(id, visible, false);
    visual->render();
}

void MeshGlobalMeshingWidget::showAutomaticPlan(const QString& text, const QJsonArray& rows,
                                                const QJsonArray& blockEdges, const QJsonArray& blockFaces,
                                                bool executable, bool showEdges, bool showFaces,
                                                bool simplifiedTopologyPreview)
{
    auto* panel = ensurePlanPanel(m_previewOrigin);
    if (!panel) return;
    panel->setPlan(text, rows, executable, !blockEdges.isEmpty(), !blockFaces.isEmpty(),
                   showEdges, showFaces, simplifiedTopologyPreview);
    const QString previewId = QStringLiteral("mesh.auto.preview.") + getUuid();
    if (!blockFaces.isEmpty()) {
        auto points = vtkSmartPointer<vtkPoints>::New();
        auto triangles = vtkSmartPointer<vtkCellArray>::New();
        points->SetDataTypeToDouble();
        for (const auto& value : blockFaces) {
            const auto face = value.toObject();
            const auto xyz = face.value("points").toArray();
            const vtkIdType offset = points->GetNumberOfPoints();
            for (const auto& point : xyz) {
                const auto p = point.toArray();
                points->InsertNextPoint(p[0].toDouble(), p[1].toDouble(), p[2].toDouble());
            }
            for (const auto& value : face.value("triangles").toArray()) {
                const auto triangle = value.toArray();
                if (triangle.size() != 3) continue;
                const int a = triangle[0].toInt(-1), b = triangle[1].toInt(-1), c = triangle[2].toInt(-1);
                if (a < 0 || b < 0 || c < 0 || a >= xyz.size() || b >= xyz.size() || c >= xyz.size()) continue;
                const vtkIdType ids[] = {offset + a, offset + b, offset + c};
                triangles->InsertNextCell(3, ids);
            }
        }
        auto poly = vtkSmartPointer<vtkPolyData>::New();
        poly->SetPoints(points);
        poly->SetPolys(triangles);
        auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        mapper->SetInputData(poly);
        mapper->ScalarVisibilityOff();
        auto actor = vtkSmartPointer<vtkActor>::New();
        actor->SetMapper(mapper);
        actor->PickableOff();
        actor->GetProperty()->SetColor(0.16, 0.65, 0.74);
        actor->GetProperty()->SetOpacity(0.36);
        actor->GetProperty()->SetAmbient(0.5);
        actor->GetProperty()->SetDiffuse(0.5);
        actor->GetProperty()->EdgeVisibilityOff();
        actor->GetProperty()->BackfaceCullingOff();
        actor->GetProperty()->FrontfaceCullingOff();
        if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
            visual->addProp(previewId + QStringLiteral(".faces"), actor, QStringLiteral("mesh.auto.preview"),
                            tr("半透明切分面"), false, false);
        setCuttingFacesVisible(showFaces);
    }
    if (!blockEdges.isEmpty()) {
        auto points = vtkSmartPointer<vtkPoints>::New();
        auto lines = vtkSmartPointer<vtkCellArray>::New();
        points->SetDataTypeToDouble();
        for (const auto& value : blockEdges) {
            const auto line = value.toArray();
            if (line.size() < 2) continue;
            lines->InsertNextCell(static_cast<vtkIdType>(line.size()));
            for (const auto& node : line) {
                const auto xyz = node.toArray();
                lines->InsertCellPoint(points->InsertNextPoint(xyz[0].toDouble(), xyz[1].toDouble(), xyz[2].toDouble()));
            }
        }
        auto poly = vtkSmartPointer<vtkPolyData>::New();
        poly->SetPoints(points);
        poly->SetLines(lines);
        auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        mapper->SetInputData(poly);
        mapper->ScalarVisibilityOff();
        mapper->SetResolveCoincidentTopologyToPolygonOffset();
        mapper->SetRelativeCoincidentTopologyLineOffsetParameters(-2.0, -2.0);
        auto actor = vtkSmartPointer<vtkActor>::New();
        actor->SetMapper(mapper);
        actor->PickableOff();
        actor->GetProperty()->SetColor(0.72, 0.10, 0.48);
        actor->GetProperty()->SetLineWidth(3.0);
        actor->GetProperty()->SetRenderLinesAsTubes(true);
        actor->GetProperty()->LightingOff();
        if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>()) {
            visual->addProp(previewId, actor, QStringLiteral("mesh.auto.preview"), tr("辅助分块线"), false, true);
            if (!showEdges)
                visual->setVisible(previewId, false, true);
        }

    }
}

void MeshGlobalMeshingWidget::onExportAs()
{
    QString selectedFilter;
    const QString rawPath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("网格另存为"),
        QStringLiteral("mesh"),
        MeshExporter::fileDialogFilters(),
        &selectedFilter);
    if (rawPath.isEmpty())
        return;

    QString savePath;
    MeshExportFormat format = MeshExportFormat::Auto;
    QString resolveErr;
    if (!MeshExporter::resolveSavePathAndFormat(
            rawPath, selectedFilter, savePath, format, &resolveErr))
    {
        showPlanMessage(this, resolveErr.isEmpty() ? tr("不支持的网格导出格式。") : resolveErr);
        return;
    }

    if (format == MeshExportFormat::VtkLegacy && QFileInfo::exists(tempVtkPath()))
    {
        QFile::remove(savePath);
        if (QFile::copy(tempVtkPath(), savePath))
        {
            appendLog(QStringLiteral("网格已保存至：%1（%2）")
                          .arg(savePath, MeshExporter::formatDisplayName(format)));
            return;
        }
    }

    vtkSmartPointer<vtkUnstructuredGrid> exportGrid;
    const MshPickMap* pickMapPtr = nullptr;
    int verticalAxis = 2;

    if (auto* controller = dynamic_cast<MeshModuleController*>(
            ServiceRegistry::instance().getService<MeshModuleControllerService>()))
    {
        if (controller->hasMeshGrid())
        {
            exportGrid = controller->getVtkUnstructuredGrid();
            pickMapPtr = &MeshGridIO::instance().getMeshMapRef();
            verticalAxis = controller->verticalAxis();
        }
    }

    if (!exportGrid || exportGrid->GetNumberOfCells() == 0)
    {
        const QString vtkSrc = tempVtkPath();
        if (!QFileInfo::exists(vtkSrc))
        {
            showPlanMessage(this, tr("临时网格文件不存在，请先生成网格。"));
            return;
        }
        auto reader = vtkSmartPointer<vtkUnstructuredGridReader>::New();
        reader->SetFileName(QFile::encodeName(vtkSrc).constData());
        reader->ReadAllScalarsOn();
        reader->ReadAllVectorsOn();
        reader->ReadAllFieldsOn();
        reader->ReadAllTensorsOn();
        reader->ReadAllNormalsOn();
        reader->ReadAllColorScalarsOn();
        reader->Update();
        exportGrid = reader->GetOutput();
    }

    if (!exportGrid || exportGrid->GetNumberOfCells() == 0)
    {
        showPlanMessage(this, tr("无可导出的网格数据，请先生成网格。"));
        return;
    }

    QString errMsg;
    if (!MeshExporter::exportMesh(savePath, format, exportGrid, pickMapPtr, verticalAxis, &errMsg))
    {
        showPlanMessage(this, errMsg.isEmpty() ? tr("导出网格失败。") : errMsg);
        return;
    }

    appendLog(QStringLiteral("网格已保存至：%1（%2）")
                  .arg(savePath, MeshExporter::formatDisplayName(format)));
}

void MeshGlobalMeshingWidget::onOpenTempDir()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_completedOutput
        ? m_completedOutput->path() : tempDirPath()));
}

void MeshGlobalMeshingWidget::on_generateButton_clicked()
{
    onGenerate();
}

void MeshGlobalMeshingWidget::showMeshVtk(const QString& vtkPath)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;

    auto reader = vtkSmartPointer<vtkUnstructuredGridReader>::New();
    reader->SetFileName(vtkPath.toLocal8Bit().constData());
    reader->Update();

    auto grid = reader->GetOutput();
    if (!grid || grid->GetNumberOfCells() == 0)
        return;

    auto mapper = vtkSmartPointer<vtkDataSetMapper>::New();
    mapper->SetInputData(grid);
    mapper->ScalarVisibilityOff();

    auto actorSurf = vtkSmartPointer<vtkActor>::New();
    actorSurf->SetMapper(mapper);
    actorSurf->GetProperty()->SetColor(0.7, 0.7, 0.7);
    actorSurf->GetProperty()->SetOpacity(0.35);
    actorSurf->GetProperty()->SetRepresentationToSurface();

    auto actorWire = vtkSmartPointer<vtkActor>::New();
    actorWire->SetMapper(mapper);
    actorWire->GetProperty()->SetColor(0.35, 0.35, 0.35);
    actorWire->GetProperty()->SetOpacity(1.0);
    actorWire->GetProperty()->SetRepresentationToWireframe();
    actorWire->GetProperty()->SetLineWidth(1.0);
    actorWire->GetProperty()->SetRenderLinesAsTubes(false);

    visual->removeProp("mesh.global.surf", false);
    visual->removeProp("mesh.global.wire", false);
    visual->removeProp("mesh.imported.surface", false);
    visual->removeProp("mesh.imported.line", false);

    visual->addProp("mesh.global.surf", actorSurf, QStringLiteral("{mesh} 表面网格"));
    visual->addProp("mesh.global.wire", actorWire, QStringLiteral("{mesh} 网格线"));
    visual->setGroupVisible("Geometry", false, false);
    visual->resetCamera();
    visual->render();
}

int MeshGlobalMeshingWidget::meshingDimension() const { return ui->cmbDim->currentData().toInt(); }
bool MeshGlobalMeshingWidget::usesAllGeometry() const { return m_scopeMode->currentIndex()==0; }
QList<int> MeshGlobalMeshingWidget::selectedGeometryIds() const { return m_geometryIds[meshingDimension()]; }
void MeshGlobalMeshingWidget::generateSubmesh(const QString& uuid)
{
    if(m_thread&&m_thread->isRunning())return;
    applyDeferredLoadJson();
    m_incrementalDomainUuid.clear();
    m_computeSubmeshUuid=uuid;onGenerate();m_computeSubmeshUuid.clear();
}
void MeshGlobalMeshingWidget::generateDomainSubmesh(const QString& submeshUuid, QWidget* feedbackOrigin)
{
    if(m_thread&&m_thread->isRunning())return;
    applyDeferredLoadJson();
    m_computeSubmeshUuid.clear();
    m_incrementalDomainUuid = submeshUuid;
    runMeshing(nullptr, nullptr, feedbackOrigin);
    m_incrementalDomainUuid.clear();
}
void MeshGlobalMeshingWidget::setAllowTetFallback(bool enabled)
{
    if (m_allowTetFallback)
        m_allowTetFallback->setChecked(enabled);
}
bool MeshGlobalMeshingWidget::allowTetFallback() const
{
    return m_allowTetFallback && m_allowTetFallback->isChecked();
}
void MeshGlobalMeshingWidget::setAutoPartition(bool enabled)
{
    if (m_autoPartition)
        m_autoPartition->setChecked(enabled);
}
bool MeshGlobalMeshingWidget::autoPartition() const
{
    return m_autoPartition && m_autoPartition->isChecked();
}
QJsonObject MeshGlobalMeshingWidget::saveJson()
{
    const auto p=collectParams();
    QJsonArray faces, solids, excl;
    for (int id : m_geometryIds[2]) faces.append(id);
    for (int id : m_geometryIds[3]) solids.append(id);
    for (const auto& ref : p.autoDecomposeExcluded) excl.append(ref.entityId);
    return {{"dimension",p.dimension},{"element_type",ui->cmbElemType->currentData().toInt()},{"min_size",p.lenMin},{"max_size",p.lenMax},
        {"all_geometry",m_scopeMode->currentIndex()==0},{"geometry_faces",faces},{"geometry_solids",solids},
        {"auto_partition",m_autoPartition->isChecked()},
        {"automatic_sweep",p.automaticSweep},{"allow_tet_fallback",m_allowTetFallback->isChecked()},
        {"auto_decompose_strategies",p.autoDecomposeStrategies},
        {"auto_decompose_excluded",excl},
        {"fineness",p.fineness},{"element_order",ui->spOrder->value()},{"optimize",p.optimize},
        {"curvature",p.surfaceCurvature},{"tolerance",p.tolerance},
        {"automatic_min_size",m_automaticMin->isChecked()},{"manual_min_size",ui->dsMin->value()},
        {"automatic_max_size",m_automaticMax->isChecked()},
        {"smesh_fineness",p.nativeFineness},
        {"mesh_density_tier",std::clamp(m_fineness->currentData().toInt(),0,MeshAutoSizingFormula::kCustomDensityTier)},
        {"growth_rate",p.growthRate},
        {"segments_per_edge",p.segmentsPerEdge},{"segments_per_radius",p.segmentsPerRadius}};
}
void MeshGlobalMeshingWidget::loadJson(const QJsonObject& o)
{
    if(o.isEmpty())return;
    QScopedValueRollback<bool> loadGuard(m_loadingJson, true);
    QScopedValueRollback<bool> guard(m_updatingSizes, true);
    // Older saved sizes are manual choices. Do not silently replace them.
    m_automaticMax->setChecked(false);
    for (int dimension : {2,3}) {
        m_geometryIds[dimension].clear();
        for (const auto& value : o.value(dimension==3?"geometry_solids":"geometry_faces").toArray())
            if (value.toInt()>0 && !m_geometryIds[dimension].contains(value.toInt())) m_geometryIds[dimension].append(value.toInt());
    }
    m_scopeMode->setCurrentIndex(o.value("all_geometry").toBool(true)?0:1);
    m_autoPartition->setChecked(o.value("auto_partition").toBool(true));
    m_userSelectedDimension = o.contains(QStringLiteral("dimension"));
    ui->cmbDim->setCurrentIndex(qMax(0,ui->cmbDim->findData(o.value("dimension").toInt(3))));
    const bool autoSweepSaved = o.value("automatic_sweep").toBool(false);
    ui->cmbAlgo->setCurrentIndex(qMax(0, ui->cmbAlgo->findData(autoSweepSaved ? kAutomaticSweepAlgorithm : 1)));
    m_allowTetFallback->setChecked(autoSweepSaved ? o.value("allow_tet_fallback").toBool(true) : true);
    m_decomposeStrategies = o.value("auto_decompose_strategies").toInt(SmeshMeshOptions::All) & SmeshMeshOptions::All;
    m_decomposeExcluded.clear();
    for (const auto& v : o.value("auto_decompose_excluded").toArray()) {
        const int id = v.toInt();
        if (id > 0 && !m_decomposeExcluded.contains(id)) m_decomposeExcluded.push_back(id);
    }
    if (!getUuid().isEmpty()) {
        const auto existing = MeshSmeshWorkflowState::autoDecomposeConfigForPlan(getUuid());
        if (existing.excludedVolumeUiIds.isEmpty() || !m_decomposeExcluded.isEmpty())
            MeshSmeshWorkflowState::setAutoDecomposeConfigForPlan(
                getUuid(), {m_decomposeStrategies, m_decomposeExcluded});
    }
    refreshDecomposeSummary();
    updateAlgorithmControls();
    const int loadedDim = ui->cmbDim->currentData().toInt();
    const int defaultElem = (loadedDim == 2) ? 2 : 3;
    const int elementType = SmeshMeshGenerator::elementTypeForDimension(
        loadedDim, o.value("element_type").toInt(defaultElem));
    ui->cmbElemType->setCurrentIndex(qMax(0,ui->cmbElemType->findData(elementType)));
    ui->dsMin->setValue(o.value("min_size").toDouble(.5));ui->dsMax->setValue(o.value("max_size").toDouble(5));
    ui->dsFactor->setValue(o.value("fineness").toDouble(.5));ui->spOrder->setValue(o.value("element_order").toInt(1));
    ui->chkOptimize->setChecked(o.value("optimize").toBool(true));ui->chkCurvature->setChecked(o.value("curvature").toBool(true));
    ui->dsTol->setValue(o.value("tolerance").toDouble(1.e-6));
    const double legacyMin=o.value("min_size").toDouble(.5);
    ui->dsMin->setValue(o.value("manual_min_size").toDouble(legacyMin>0?legacyMin:.5));
    m_automaticMin->setChecked(o.value("automatic_min_size").toBool(legacyMin==0));
    const int legacyFineness=std::clamp(int(std::lround(o.value("fineness").toDouble(.5)*4)),0,4);
    const int nativeLevel=std::clamp(o.value("smesh_fineness").toInt(legacyFineness),0,5);
    const int savedTier = o.contains(QStringLiteral("mesh_density_tier"))
        ? std::clamp(o.value(QStringLiteral("mesh_density_tier")).toInt(MeshAutoSizingFormula::kDefaultDensityTier),
                     0, MeshAutoSizingFormula::kCustomDensityTier)
        : -1;
    const int tier = (savedTier >= 0 && MeshAutoSizingFormula::nativeFinenessFromDensityTier(savedTier) == nativeLevel)
        ? savedTier
        : MeshAutoSizingFormula::densityTierFromNativeFineness(nativeLevel);
    {
        const QSignalBlocker a(m_fineness),b(m_growthRate),c(m_segmentsPerEdge),d(m_segmentsPerRadius);
        m_fineness->setCurrentIndex(tier);
        m_growthRate->setValue(o.value("growth_rate").toDouble(.3));
        m_segmentsPerEdge->setValue(o.value("segments_per_edge").toDouble(1.));
        m_segmentsPerRadius->setValue(o.value("segments_per_radius").toDouble(2.));
    }
    m_automaticMax->setChecked(o.value("automatic_max_size").toBool(!o.contains("max_size")));
    updateFinenessControls();
    refreshGeometryScope();
    updateSizeModeIndicators();
}

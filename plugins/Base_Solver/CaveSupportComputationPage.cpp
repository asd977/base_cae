#include <CompactDoubleSpinBox.h>
#include "CaveSupportComputationPage.h"
#include "CaveExcavationProtocol.h"

#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>
#include <ServiceRegistry.h>
#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringConverter>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QVariantMap>
#include <QMap>
#include <QWidget>

#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkPointData.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "CaveReinforcementFieldPage.h"
#include "SolverUiLayoutHelper.h"
#include "SolverQuietBoundary.h"
#include "QuietBoundarySelector.h"
#include "ui_CaveSupportComputationPage.h"

CaveSupportComputationPage::CaveSupportComputationPage(QWidget* parent)
    : BasePage("CaveSupportComputation"), ui(new Ui::CaveSupportComputationPage)
{
    ui->setupUi(this);
    Q_UNUSED(parent);

    m_ifSeepCombo = ui->comboIfSeep;
    m_dampingModeCombo = ui->comboDampingMode;
    m_calculationTypeCombo = ui->comboCalculationType;
    m_excavationLoadMethodCombo = ui->comboExcavationLoadMethod;
    m_iterationMethodCombo = ui->comboIterationMethod;
    m_iterationCountSpin = ui->spinIterationCount;
    m_iexcaMaxSpin = ui->spinIexcaMax;
    m_excavationDaysTable = ui->tableExcavationDays;
    m_iexcaStaEdit = ui->editIexcaSta;
    m_iexcaEndEdit = ui->editIexcaEnd;
    m_ifEallCombo = ui->comboIfEall;
    m_ifJallCombo = ui->comboIfJall;
    m_ifE1toaCombo = ui->comboIfE1toa;
    m_ifJ1toaCombo = ui->comboIfJ1toa;
    m_jaMethodCombo = ui->comboJaMethod;
    m_ifChenCombo = ui->comboIfChen;
    m_idayCaseEdit = ui->editIdayCase;
    m_modalCountSpin = ui->spinModalCount;
    m_ifWaveCombo = ui->comboIfWave;
    m_dtSpin = ui->spinDt;
    m_tstaSpin = ui->spinTsta;
    m_tendSpin = ui->spinTend;
    m_accXEdit = ui->editAccX;
    m_accYEdit = ui->editAccY;
    m_accZEdit = ui->editAccZ;

    m_reinforcementFieldPage = new CaveReinforcementFieldPage(this);
    ui->contentLayout->insertWidget(2, m_reinforcementFieldPage);
    setupBusinessUi();
    hideInternalControls();

    SolverUiLayoutHelper::polishPage(this);
    SolverUiLayoutHelper::setupComputeControls(this);
    if (m_btnLiningInner)
        m_btnLiningInner->setMinimumWidth(116);
    if (m_btnLiningOuter)
        m_btnLiningOuter->setMinimumWidth(116);
    if (m_btnCraneBeamArea)
        m_btnCraneBeamArea->setMinimumWidth(116);
    if (m_btnQuietBoundary)
        m_btnQuietBoundary->setMinimumWidth(116);

    auto installDoubleValidator = [](QLineEdit* edit, double minVal, double maxVal)
    {
        if (!edit)
            return;
        auto* validator = new QDoubleValidator(minVal, maxVal, 10, edit);
        validator->setNotation(QDoubleValidator::ScientificNotation);
        QLocale cLocale = QLocale::c();
        cLocale.setNumberOptions(QLocale::RejectGroupSeparator);
        validator->setLocale(cLocale);
        edit->setValidator(validator);
    };
    auto installIntValidator = [](QLineEdit* edit, int minVal, int maxVal)
    {
        if (!edit)
            return;
        auto* validator = new QIntValidator(minVal, maxVal, edit);
        validator->setLocale(QLocale::c());
        edit->setValidator(validator);
    };
    installIntValidator(ui->line25Edit, 1, 1000);
    installIntValidator(m_idayCaseEdit, 0, 100000);
    installIntValidator(ui->line19Edit, 0, 10);
    installDoubleValidator(ui->line20Edit, 0.0, 1.0e6);
    installDoubleValidator(ui->line21Edit, 0.0, 1.0e6);

    m_accXEdit->setText(QStringLiteral("WAVE-AX.DAT"));
    m_accYEdit->setText(QStringLiteral("WAVE-AY.DAT"));
    m_accZEdit->setText(QStringLiteral("WAVE-AZ.DAT"));

    m_excavationDaysTable->setColumnCount(2);
    m_excavationDaysTable->setHorizontalHeaderLabels(
        {QStringLiteral("开挖级"), QStringLiteral("用时（天）")});
    m_excavationDaysTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    auto setupBoolCombo = [](QComboBox* combo, const QString& enableText,
                             const QString& disableText)
    {
        if (!combo)
            return;
        combo->clear();
        combo->addItem(disableText, QStringLiteral("0"));
        combo->addItem(enableText, QStringLiteral("1"));
    };

    setupBoolCombo(m_ifEallCombo, QStringLiteral("计算不加固条件下一次开挖成洞"),
                   QStringLiteral("不进行不加固条件下一次开挖成洞计算"));
    setupBoolCombo(m_ifJallCombo, QStringLiteral("计算加固条件下一次开挖成洞"),
                   QStringLiteral("不进行加固条件下一次开挖成洞计算"));
    setupBoolCombo(m_ifE1toaCombo, QStringLiteral("计算不加固条件下逐级开挖成洞"),
                   QStringLiteral("不进行不加固条件下逐级开挖成洞计算"));
    setupBoolCombo(m_ifJ1toaCombo, QStringLiteral("计算加固条件下逐级开挖成洞"),
                   QStringLiteral("不进行加固条件下逐级开挖成洞计算"));
    setupBoolCombo(m_ifChenCombo, QStringLiteral("计算"), QStringLiteral("不计算"));

    // 以下下拉框只负责生成求解器控制码，实际业务入口由本页的新设置区承载。
    m_ifSeepCombo->clear();
    m_ifSeepCombo->addItem(QStringLiteral("不考虑"), QStringLiteral("0"));
    m_ifSeepCombo->addItem(QStringLiteral("恒定外水位"), QStringLiteral("2"));
    m_ifSeepCombo->addItem(QStringLiteral("渗流节点孔压"), QStringLiteral("3"));

    m_dampingModeCombo->clear();
    m_dampingModeCombo->addItem(QStringLiteral("使用系统统一阻尼"), QStringLiteral("0"));
    m_dampingModeCombo->addItem(QStringLiteral("使用分材料阻尼"), QStringLiteral("1"));

    m_calculationTypeCombo->clear();
    m_calculationTypeCombo->addItem(QStringLiteral("仅进行静力开挖计算"), QStringLiteral("1"));
    m_calculationTypeCombo->addItem(QStringLiteral("仅进行动力计算"), QStringLiteral("2"));
    m_calculationTypeCombo->addItem(QStringLiteral("静力开挖后继续动力计算"), QStringLiteral("3"));

    m_excavationLoadMethodCombo->clear();
    m_excavationLoadMethodCombo->addItem(QStringLiteral("边界面应力释放法"), QStringLiteral("1"));
    m_excavationLoadMethodCombo->addItem(QStringLiteral("单元应力释放法"), QStringLiteral("2"));
    m_excavationLoadMethodCombo->setCurrentIndex(1);

    m_iterationMethodCombo->clear();
    m_iterationMethodCombo->addItem(QStringLiteral("线弹性分析"), QStringLiteral("0"));
    m_iterationMethodCombo->addItem(QStringLiteral("初应变法"), QStringLiteral("1"));
    m_iterationMethodCombo->addItem(QStringLiteral("初应力法"), QStringLiteral("2"));
    m_iterationMethodCombo->addItem(QStringLiteral("变刚度法（切线刚度法）"), QStringLiteral("3"));
    m_iterationMethodCombo->setCurrentIndex(2);
    m_iterationCountSpin->setValue(100);

    m_jaMethodCombo->clear();
    m_jaMethodCombo->addItem(QStringLiteral("普通加固"), QStringLiteral("1"));
    m_jaMethodCombo->addItem(QStringLiteral("考虑再生区"), QStringLiteral("2"));
    m_idayCaseEdit->setText(QStringLiteral("0"));

    m_modalCountSpin->setToolTip(QStringLiteral("0 表示不进行模态分析；正整数表示计算的模态阶数。"));
    m_ifWaveCombo->clear();
    m_ifWaveCombo->addItem(QStringLiteral("不启用"), QStringLiteral("0"));
    m_ifWaveCombo->addItem(QStringLiteral("启用地震时程分析"), QStringLiteral("1"));

    auto onTaskUiChanged = [this]()
    {
        if (m_isUpdatingUi)
            return;
        applyExcavationTaskControlsToCombos();
    };
    connect(ui->radioExcavationStaged, &QRadioButton::toggled, this,
            [onTaskUiChanged](bool checked)
            {
                if (checked)
                    onTaskUiChanged();
            });
    connect(ui->radioExcavationOnce, &QRadioButton::toggled, this,
            [onTaskUiChanged](bool checked)
            {
                if (checked)
                    onTaskUiChanged();
            });
    connect(ui->chkTaskUnreinforced, &QCheckBox::toggled, this,
            [onTaskUiChanged](bool) { onTaskUiChanged(); });
    connect(ui->chkTaskReinforced, &QCheckBox::toggled, this,
            [onTaskUiChanged](bool) { onTaskUiChanged(); });
    connect(ui->checkCreepSchedule, &QCheckBox::toggled, this,
            [this](bool)
            {
                if (!m_isUpdatingUi)
                    updateStaticDependenciesUi();
            });

    connect(m_iexcaMaxSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            &CaveSupportComputationPage::onExcavationLevelCountChanged);
    connect(m_calculationTypeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int)
            {
                updateAnalysisModeUi();
                if (!m_isUpdatingUi)
                    emit liningEnabledChanged(liningEnabled());
            });
    connect(m_ifWaveCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &CaveSupportComputationPage::updateDynamicDetailsUi);
    for (QComboBox* combo : {m_ifEallCombo, m_ifJallCombo, m_ifE1toaCombo,
                             m_ifJ1toaCombo})
    {
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                &CaveSupportComputationPage::updateStaticDependenciesUi);
    }
    connect(m_ifJallCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &CaveSupportComputationPage::onReinforcedTaskSelectionChanged);
    connect(m_ifJ1toaCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &CaveSupportComputationPage::onReinforcedTaskSelectionChanged);
    connect(ui->btnCompute, &QPushButton::clicked, this,
            &CaveSupportComputationPage::onComputeClicked);

    SolverUiLayoutHelper::installTableRowContextMenu(
        m_excavationDaysTable,
        [this](int insertAt, int sourceRow, bool duplicate)
        {
            if (!m_excavationDaysTable || !m_iexcaMaxSpin)
                return;
            QStringList days;
            for (int row = 0; row < m_excavationDaysTable->rowCount(); ++row)
            {
                const auto* item = m_excavationDaysTable->item(row, 1);
                days.push_back(item ? item->text().trimmed() : QStringLiteral("0"));
            }
            insertAt = qBound(0, insertAt, int(days.size()));
            QString newValue = QStringLiteral("0");
            if (duplicate && sourceRow >= 0 && sourceRow < int(days.size()))
                newValue = days.at(sourceRow);
            days.insert(insertAt, newValue);
            m_iexcaMaxSpin->setValue(int(days.size()));
            for (int row = 0; row < int(days.size()); ++row)
            {
                if (!m_excavationDaysTable->item(row, 1))
                    m_excavationDaysTable->setItem(row, 1, new QTableWidgetItem(days.at(row)));
                else
                    m_excavationDaysTable->item(row, 1)->setText(days.at(row));
            }
            m_excavationDaysTable->setCurrentCell(insertAt, 1);
        },
        [this](int row)
        {
            if (!m_excavationDaysTable || !m_iexcaMaxSpin
                || m_excavationDaysTable->rowCount() <= 1
                || row < 0 || row >= m_excavationDaysTable->rowCount())
                return;
            QStringList days;
            for (int i = 0; i < m_excavationDaysTable->rowCount(); ++i)
            {
                if (i == row)
                    continue;
                const auto* item = m_excavationDaysTable->item(i, 1);
                days.push_back(item ? item->text().trimmed() : QStringLiteral("0"));
            }
            m_iexcaMaxSpin->setValue(int(days.size()));
            for (int i = 0; i < int(days.size()); ++i)
            {
                if (!m_excavationDaysTable->item(i, 1))
                    m_excavationDaysTable->setItem(i, 1, new QTableWidgetItem(days.at(i)));
                else
                    m_excavationDaysTable->item(i, 1)->setText(days.at(i));
            }
            m_excavationDaysTable->setCurrentCell(qMin(row, int(days.size()) - 1), 1);
        },
        1);

    m_caseData = CaseData();
    onExcavationLevelCountChanged(m_iexcaMaxSpin->value());
    loadCaseToUi();
    refreshSeepageSources();
    refreshGroundwaterStatus();
    updateAnalysisModeUi();
}


void CaveSupportComputationPage::setupBusinessUi()
{
    m_excavationEndCombo = new QComboBox(ui->groupAnalysisType);
    m_excavationEndCombo->setObjectName(QStringLiteral("comboExcavationEndStage"));
    m_excavationEndCombo->setToolTip(
        QStringLiteral("指定本次计算的终止开挖级（IEXCA_END）；默认全部开挖至末级。"));
    if (ui->formLayoutAnalysisType)
        ui->formLayoutAnalysisType->addRow(QStringLiteral("计算开挖范围"), m_excavationEndCombo);
    connect(m_excavationEndCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int)
            {
                if (m_isUpdatingUi || !m_excavationEndCombo)
                    return;
                m_excavationEndStage = qMax(0, m_excavationEndCombo->currentData().toInt());
                m_caseData.iexcaSta = QStringLiteral("-1");
                m_caseData.iexcaEnd = QString::number(-excavationEndStage());
                if (m_iexcaStaEdit)
                    m_iexcaStaEdit->setText(m_caseData.iexcaSta);
                if (m_iexcaEndEdit)
                    m_iexcaEndEdit->setText(m_caseData.iexcaEnd);
            });

    m_btnAutoStageFromLayer = new QPushButton(QStringLiteral("按网格分层生成开挖级"), ui->groupAnalysisType);
    m_btnAutoStageFromLayer->setObjectName(QStringLiteral("btnAutoStageFromLayer"));
    m_btnAutoStageFromLayer->setToolTip(
        QStringLiteral("扫描网格中已有的负 LAYER 分层（-1、-2、…），一键创建并分配各开挖级选区。"));
    if (ui->formLayoutAnalysisType)
        ui->formLayoutAnalysisType->addRow(m_btnAutoStageFromLayer);
    connect(m_btnAutoStageFromLayer, &QPushButton::clicked, this,
            &CaveSupportComputationPage::autoCreateStagesFromLayerRequested);

    m_quietBoundaryCheck = new QCheckBox(QStringLiteral("考虑粘弹性边界"), ui->groupDyna);
    m_quietBoundaryCheck->setObjectName(QStringLiteral("quietBoundaryCheck"));
    m_quietBoundaryCheck->setToolTip(QStringLiteral("用于吸收人工截断边界的波动；启用后在模型中选择边界区域。"));
    m_quietBoundarySelection = new QuietBoundarySelector(ui->groupDyna);
    m_quietBoundaryStatus = m_quietBoundarySelection->statusLabel();
    ui->formLayoutDyna->addRow(QString(),m_quietBoundaryCheck);
    ui->formLayoutDyna->addRow(m_quietBoundarySelection);
    m_btnQuietBoundary = new QPushButton(QStringLiteral("选择粘弹性边界 →"), ui->groupDyna);
    m_btnQuietBoundary->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->formLayoutDyna->addRow(QString(), m_btnQuietBoundary);
    ui->formLayoutDyna->setRowVisible(m_btnQuietBoundary, false);
    connect(m_btnQuietBoundary, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("QuietBoundary")); });
    m_quietBoundarySelection->setEnabled(false);
    connect(m_quietBoundaryCheck,&QCheckBox::toggled,this,[this](bool enabled){
        if(!m_quietBoundarySelection)return;
        m_quietBoundarySelection->setEnabled(enabled);
        if(!enabled)m_quietBoundarySelection->stop();
        if (m_btnQuietBoundary)
            ui->formLayoutDyna->setRowVisible(
                m_btnQuietBoundary,
                enabled && (calculationTypeCode() == 2 || calculationTypeCode() == 3));
    });

    // ===== 锚杆加固分组（位于静力计算之后、围岩等效加固之前）=====
    m_boltSupportGroup = new QGroupBox(QStringLiteral("锚杆加固"), this);
    m_boltSupportGroup->setObjectName(QStringLiteral("groupBoltSupport"));
    auto* boltForm = new QFormLayout(m_boltSupportGroup);
    boltForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    boltForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    boltForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    boltForm->setHorizontalSpacing(14);
    boltForm->setVerticalSpacing(8);

    m_boltReleaseCombo = new QComboBox(m_boltSupportGroup);
    m_boltReleaseCombo->setObjectName(QStringLiteral("comboBoltReleaseRatio"));
    m_boltReleaseCombo->addItem(QStringLiteral("20%"), 1);
    m_boltReleaseCombo->addItem(QStringLiteral("40%"), 2);
    m_boltReleaseCombo->addItem(QStringLiteral("60%"), 3);
    m_boltReleaseCombo->addItem(QStringLiteral("80%"), 4);
    m_boltReleaseCombo->setCurrentIndex(1); // 默认 40%（LOAD_JA = 2）
    m_boltReleaseCombo->setToolTip(
        QStringLiteral("普通逐级开挖加固固定为 5 个荷载步；选择锚杆激活前先释放的荷载比例（对应 LOAD_JA = 1～4）。"));
    boltForm->addRow(QStringLiteral("锚杆安装前荷载释放比例"), m_boltReleaseCombo);
    ui->contentLayout->insertWidget(2, m_boltSupportGroup);

    connect(m_boltReleaseCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int)
            {
                if (ui->line25Edit && m_boltReleaseCombo)
                    ui->line25Edit->setText(QString::number(m_boltReleaseCombo->currentData().toInt()));
                if (!m_isUpdatingUi)
                    refreshBoltSupportUi();
            });

    // ===== 吊车梁施工分组 =====
    m_craneBeamGroup = new QGroupBox(QStringLiteral("吊车梁施工"), this);
    m_craneBeamGroup->setObjectName(QStringLiteral("groupCraneBeam"));
    auto* craneForm = new QFormLayout(m_craneBeamGroup);
    craneForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    craneForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    craneForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    craneForm->setHorizontalSpacing(14);
    craneForm->setVerticalSpacing(8);

    m_craneBeamEnabledCheck = new QCheckBox(QStringLiteral("考虑吊车梁施工"), m_craneBeamGroup);
    craneForm->addRow(m_craneBeamEnabledCheck);

    m_craneBeamInstallStageCombo = new QComboBox(m_craneBeamGroup);
    m_craneBeamInstallStageCombo->setObjectName(QStringLiteral("comboCraneBeamInstallStage"));
    m_craneBeamInstallStageCombo->setToolTip(
        QStringLiteral("先完成前 N-1 级开挖，在第 N 级开挖过程中按释放比例浇筑吊车梁。"));
    craneForm->addRow(QStringLiteral("吊车梁安装开挖级"), m_craneBeamInstallStageCombo);

    m_craneBeamReleaseSpin = new CompactDoubleSpinBox(m_craneBeamGroup);
    m_craneBeamReleaseSpin->setObjectName(QStringLiteral("spinCraneBeamReleasePercent"));
    m_craneBeamReleaseSpin->setRange(0.0, 100.0);
    m_craneBeamReleaseSpin->setDecimals(1);
    m_craneBeamReleaseSpin->setSingleStep(5.0);
    m_craneBeamReleaseSpin->setValue(60.0);
    m_craneBeamReleaseSpin->setSuffix(QStringLiteral(" %"));
    m_craneBeamReleaseSpin->setToolTip(
        QStringLiteral("吊车梁安装前先释放的围岩荷载比例（剩余部分由安装后的吊车梁与围岩共同承担），范围 0%～100%。"));
    craneForm->addRow(QStringLiteral("吊车梁安装前荷载释放比例"), m_craneBeamReleaseSpin);

    m_craneBeamBoltTimingLabel = new QLabel(
        QStringLiteral("注：吊车梁安装级的锚杆不支持延迟，立即生效。"),
        m_craneBeamGroup);
    m_craneBeamBoltTimingLabel->setObjectName(QStringLiteral("labelCraneBeamBoltTiming"));
    m_craneBeamBoltTimingLabel->setWordWrap(true);
    m_craneBeamBoltTimingLabel->setStyleSheet(QStringLiteral("color: #c26400;"));
    m_craneBeamBoltTimingLabel->setToolTip(
        QStringLiteral(
            "当前求解器在吊车梁安装所在的开挖级不支持锚杆延迟安装，"
            "本级锚杆将从荷载释放开始即参与计算，其他普通开挖级仍按锚杆安装前荷载释放比例计算。"));
    craneForm->addRow(m_craneBeamBoltTimingLabel);

    m_craneBeamStatusLabel = new QLabel(m_craneBeamGroup);
    m_craneBeamStatusLabel->setWordWrap(true);
    craneForm->addRow(m_craneBeamStatusLabel);

    m_btnCraneBeamArea = new QPushButton(QStringLiteral("选择吊车梁区域 →"), m_craneBeamGroup);
    craneForm->addRow(m_btnCraneBeamArea);
    connect(m_btnCraneBeamArea, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("CaveCraneBeamArea")); });

    ui->contentLayout->insertWidget(4, m_craneBeamGroup);

    // ===== 衬砌专项分组 =====
    m_optionalFeaturesGroup = new QGroupBox(QStringLiteral("衬砌专项"), this);
    auto* form = new QFormLayout(m_optionalFeaturesGroup);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_liningEnabledCheck = new QCheckBox(QStringLiteral("计算衬砌内力"),
                                         m_optionalFeaturesGroup);
    form->addRow(m_liningEnabledCheck);

    m_liningStatusLabel = new QLabel(m_optionalFeaturesGroup);
    m_liningStatusLabel->setObjectName(QStringLiteral("liningStatusLabel"));
    m_liningStatusLabel->setWordWrap(true);
    form->addRow(m_liningStatusLabel);

    m_outerWaterModeCombo = new QComboBox(m_optionalFeaturesGroup);
    m_outerWaterModeCombo->setObjectName(QStringLiteral("comboLiningOuterWaterMode"));
    m_outerWaterModeCombo->addItem(QStringLiteral("不考虑外水压"), 0);
    m_outerWaterModeCombo->addItem(QStringLiteral("渗流节点孔压"), 3);
    m_outerWaterModeCombo->addItem(QStringLiteral("恒定外水位"), 2);
    m_outerWaterModeCombo->setToolTip(
        QStringLiteral("仅在需要考虑衬砌外水压力时启用；启用后需在“衬砌外边界”选择受力面。"));
    form->addRow(QStringLiteral("外水压力"), m_outerWaterModeCombo);

    m_seepageSourceCombo = new QComboBox(m_optionalFeaturesGroup);
    m_seepageSourceCombo->setObjectName(QStringLiteral("comboLiningSeepageSource"));
    m_seepageSourceCombo->setToolTip(
        QStringLiteral("选择用于提供节点水头与孔压的已完成渗流工况。"));
    form->addRow(QStringLiteral("渗流工况"), m_seepageSourceCombo);

    m_outerWaterHeadSpin = new CompactDoubleSpinBox(m_optionalFeaturesGroup);
    m_outerWaterHeadSpin->setObjectName(QStringLiteral("spinLiningOuterWaterHead"));
    m_outerWaterHeadSpin->setRange(-100000.0, 100000.0);
    m_outerWaterHeadSpin->setDecimals(3);
    m_outerWaterHeadSpin->setSingleStep(1.0);
    m_outerWaterHeadSpin->setValue(0.0);
    m_outerWaterHeadSpin->setSuffix(QStringLiteral(" m"));
    m_outerWaterHeadSpin->setToolTip(
        QStringLiteral("恒定外水位高程（对应求解器 HW_WAI），低于该高程的外边界将承受静水压力。"));
    form->addRow(QStringLiteral("外水位高程"), m_outerWaterHeadSpin);

    m_outerWaterFactorSpin = new CompactDoubleSpinBox(m_optionalFeaturesGroup);
    m_outerWaterFactorSpin->setObjectName(QStringLiteral("spinLiningOuterWaterFactor"));
    m_outerWaterFactorSpin->setRange(0.0, 1.0);
    m_outerWaterFactorSpin->setDecimals(3);
    m_outerWaterFactorSpin->setSingleStep(0.05);
    m_outerWaterFactorSpin->setValue(1.0);
    m_outerWaterFactorSpin->setToolTip(
        QStringLiteral("外水压力折减系数 α（对应求解器 ALFA_SEEP），范围 0～1。"));
    form->addRow(QStringLiteral("外水折减系数"), m_outerWaterFactorSpin);

    m_groundwaterStatusLabel = new QLabel(m_optionalFeaturesGroup);
    m_groundwaterStatusLabel->setObjectName(QStringLiteral("groundwaterStatusLabel"));
    m_groundwaterStatusLabel->setWordWrap(true);
    form->addRow(m_groundwaterStatusLabel);

    m_waterElevationRangeLabel = new QLabel(m_optionalFeaturesGroup);
    m_waterElevationRangeLabel->setObjectName(QStringLiteral("waterElevationRangeLabel"));
    m_waterElevationRangeLabel->setWordWrap(true);
    m_waterElevationRangeLabel->setProperty("secondary", true);
    form->addRow(m_waterElevationRangeLabel);

    m_btnLiningOuter = new QPushButton(QStringLiteral("选择衬砌外边界 →"), m_optionalFeaturesGroup);
    m_btnLiningOuter->setObjectName(QStringLiteral("btnLiningOuterBoundary"));
    form->addRow(m_btnLiningOuter);
    connect(m_btnLiningOuter, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("CaveLiningOuterBoundary")); });

    m_innerWaterCheck = new QCheckBox(QStringLiteral("考虑洞内水压"),
                                      m_optionalFeaturesGroup);
    m_innerWaterCheck->setObjectName(QStringLiteral("checkLiningInnerWater"));
    m_innerWaterCheck->setToolTip(
        QStringLiteral("仅在需要考虑洞内运行水压时启用；启用后需在“衬砌内边界”选择受力面。"));
    form->addRow(m_innerWaterCheck);

    m_innerWaterHeadSpin = new CompactDoubleSpinBox(m_optionalFeaturesGroup);
    m_innerWaterHeadSpin->setObjectName(QStringLiteral("spinLiningInnerWaterHead"));
    m_innerWaterHeadSpin->setRange(-100000.0, 100000.0);
    m_innerWaterHeadSpin->setDecimals(3);
    m_innerWaterHeadSpin->setSingleStep(1.0);
    m_innerWaterHeadSpin->setValue(100.0);
    m_innerWaterHeadSpin->setSuffix(QStringLiteral(" m"));
    m_innerWaterHeadSpin->setToolTip(
        QStringLiteral("洞内水位高程（对应求解器 HW_NEI，须非零；为 0 时求解器忽略洞内水压）。"));
    form->addRow(QStringLiteral("洞内水位高程"), m_innerWaterHeadSpin);

    m_btnLiningInner = new QPushButton(QStringLiteral("选择衬砌内边界 →"), m_optionalFeaturesGroup);
    m_btnLiningInner->setObjectName(QStringLiteral("btnLiningInnerBoundary"));
    form->addRow(m_btnLiningInner);
    connect(m_btnLiningInner, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("CaveLiningInnerBoundary")); });

    ui->contentLayout->insertWidget(5, m_optionalFeaturesGroup);

    connect(m_liningEnabledCheck, &QCheckBox::toggled, this,
            [this](bool enabled)
            {
                if (m_isUpdatingUi)
                    return;
                if (!enabled)
                {
                    if (m_outerWaterModeCombo)
                    {
                        const QSignalBlocker blocker(m_outerWaterModeCombo);
                        m_outerWaterModeCombo->setCurrentIndex(0);
                    }
                    if (m_innerWaterCheck)
                    {
                        const QSignalBlocker blocker(m_innerWaterCheck);
                        m_innerWaterCheck->setChecked(false);
                    }
                }
                else
                {
                    refreshSeepageSources();
                }
                refreshLiningStatus();
                refreshGroundwaterStatus();
                updateStaticDependenciesUi();
                emit liningEnabledChanged(enabled);
            });
    connect(m_outerWaterModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int)
            {
                if (m_isUpdatingUi)
                    return;
                if (outerWaterModeCode() == 3)
                    refreshSeepageSources();
                refreshWaterElevationHints(outerWaterModeCode() == 2, false);
                refreshLiningStatus();
                refreshGroundwaterStatus();
                updateStaticDependenciesUi();
                emit liningEnabledChanged(liningEnabled());
            });
    connect(m_outerWaterHeadSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double)
            {
                if (!m_isUpdatingUi && !m_autoUpdatingWaterHead)
                    m_userEditedOuterHead = true;
            });
    connect(m_seepageSourceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int)
            {
                if (m_isUpdatingUi)
                    return;
                m_selectedSeepageUuid =
                    m_seepageSourceCombo->currentData().toString().trimmed();
                refreshGroundwaterStatus();
            });
    connect(m_innerWaterCheck, &QCheckBox::toggled, this,
            [this](bool checked)
            {
                if (m_isUpdatingUi)
                    return;
                refreshWaterElevationHints(false, checked);
                refreshLiningStatus();
                updateStaticDependenciesUi();
                emit liningEnabledChanged(liningEnabled());
            });
    connect(m_innerWaterHeadSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double)
            {
                if (!m_isUpdatingUi && !m_autoUpdatingWaterHead)
                    m_userEditedInnerHead = true;
            });
    connect(m_craneBeamEnabledCheck, &QCheckBox::toggled, this,
            [this](bool enabled)
            {
                if (m_isUpdatingUi)
                    return;
                refreshLiningStatus();
                refreshCraneBeamUi();
                emit craneBeamEnabledChanged(enabled);
            });
    connect(m_craneBeamInstallStageCombo,
            qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int)
            {
                if (!m_isUpdatingUi)
                    refreshCraneBeamUi();
            });
    connect(m_craneBeamReleaseSpin,
            qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double)
            {
                if (!m_isUpdatingUi)
                    refreshCraneBeamUi();
            });

    updateCraneBeamInstallStages();
    refreshCraneBeamUi();
}

void CaveSupportComputationPage::hideInternalControls()
{
    if (ui->internalControlsHost)
        ui->internalControlsHost->hide();

    // 吊车梁业务设置会在计算前自动映射到内部控制字段。
    ui->line10Edit->setText(QStringLiteral("0"));
    ui->line11Edit->setText(QStringLiteral("0.6"));
    // 旧整数输入框 line25Edit 改由「锚杆加固」分组中的百分比下拉框驱动，这里保持隐藏同步。
    if (ui->formLayoutStaticControl && ui->line25Edit)
        ui->formLayoutStaticControl->setRowVisible(ui->line25Edit, false);
    // 当前地下水采用渗流节点场；洞内默认无水，外侧压力来自节点孔压。
    ui->line5Edit->setText(QStringLiteral("0.0"));
    ui->line7Edit->setText(QStringLiteral("0.0"));
}

bool CaveSupportComputationPage::isStagedExcavationMode() const
{
    return !ui->radioExcavationOnce || !ui->radioExcavationOnce->isChecked();
}

void CaveSupportComputationPage::applyExcavationTaskControlsToCombos()
{
    const bool staged = isStagedExcavationMode();
    const bool unreinf = ui->chkTaskUnreinforced && ui->chkTaskUnreinforced->isChecked();
    const bool reinf = ui->chkTaskReinforced && ui->chkTaskReinforced->isChecked();

    auto setFlag = [](QComboBox* combo, bool on)
    {
        if (!combo)
            return;
        const QSignalBlocker blocker(combo);
        const int idx = combo->findData(on ? QStringLiteral("1") : QStringLiteral("0"));
        if (idx >= 0)
            combo->setCurrentIndex(idx);
    };

    // 开挖方式（逐级开挖 / 一次成洞）互斥，彻底避免同轮求解中 TASK 2 覆写 TASK 4 的 LOAD_JA1。
    setFlag(m_ifEallCombo, !staged && unreinf);
    setFlag(m_ifJallCombo, !staged && reinf);
    setFlag(m_ifE1toaCombo, staged && unreinf);
    setFlag(m_ifJ1toaCombo, staged && reinf);

    updateStaticDependenciesUi();
    if (m_craneBeamEnabledCheck && m_craneBeamEnabledCheck->isChecked())
        emit craneBeamEnabledChanged(craneBeamEnabled());
}

void CaveSupportComputationPage::syncTaskCheckboxesFromCombos()
{
    const bool eAll = m_ifEallCombo && m_ifEallCombo->currentData().toString() == QStringLiteral("1");
    const bool jAll = m_ifJallCombo && m_ifJallCombo->currentData().toString() == QStringLiteral("1");
    const bool e1toa = m_ifE1toaCombo && m_ifE1toaCombo->currentData().toString() == QStringLiteral("1");
    const bool j1toa = m_ifJ1toaCombo && m_ifJ1toaCombo->currentData().toString() == QStringLiteral("1");

    // 兼容旧工程：若同时勾选了一次成洞与逐级开挖，优先保留逐级开挖并清空一次成洞标志，防止 LOAD_JA 串改。
    const bool staged = (e1toa || j1toa) || !(eAll || jAll);
    const bool unreinf = staged ? e1toa : eAll;
    const bool reinf = staged ? j1toa : jAll;

    if (staged && (eAll || jAll))
    {
        auto clearFlag = [](QComboBox* combo)
        {
            if (!combo)
                return;
            const QSignalBlocker blocker(combo);
            const int idx = combo->findData(QStringLiteral("0"));
            if (idx >= 0)
                combo->setCurrentIndex(idx);
        };
        clearFlag(m_ifEallCombo);
        clearFlag(m_ifJallCombo);
    }

    if (ui->radioExcavationStaged && ui->radioExcavationOnce)
    {
        const QSignalBlocker b1(ui->radioExcavationStaged);
        const QSignalBlocker b2(ui->radioExcavationOnce);
        ui->radioExcavationStaged->setChecked(staged);
        ui->radioExcavationOnce->setChecked(!staged);
    }
    if (ui->chkTaskUnreinforced)
    {
        const QSignalBlocker blocker(ui->chkTaskUnreinforced);
        ui->chkTaskUnreinforced->setChecked(unreinf);
    }
    if (ui->chkTaskReinforced)
    {
        const QSignalBlocker blocker(ui->chkTaskReinforced);
        ui->chkTaskReinforced->setChecked(reinf);
    }
}

bool CaveSupportComputationPage::creepScheduleEnabled() const
{
    return ui->checkCreepSchedule && ui->checkCreepSchedule->isChecked();
}

CaveSupportComputationPage::~CaveSupportComputationPage()
{
    delete ui;
}

void CaveSupportComputationPage::beforeLoad()
{
    updateExcavationEndOptions();
    updateCraneBeamInstallStages();
    refreshSeepageSources();
    refreshWaterElevationHints(false, false);
    refreshLiningStatus();
    refreshGroundwaterStatus();
    refreshCraneBeamUi();
    updateAnalysisModeUi();
}


void CaveSupportComputationPage::beforeUnload() {
    if(m_quietBoundarySelection)m_quietBoundarySelection->stop();}

void CaveSupportComputationPage::updateExcavationEndOptions()
{
    if (!m_excavationEndCombo)
        return;

    const int stageCount = excavationLevelCount();
    if (m_excavationEndStage >= stageCount || m_excavationEndStage < 0)
        m_excavationEndStage = 0;

    const QSignalBlocker blocker(m_excavationEndCombo);
    m_excavationEndCombo->clear();
    m_excavationEndCombo->addItem(
        stageCount > 1 ? QStringLiteral("全部开挖（1～%1 级）").arg(stageCount)
                       : QStringLiteral("全部开挖（共 1 级）"),
        0);
    for (int stage = 1; stage < stageCount; ++stage)
        m_excavationEndCombo->addItem(QStringLiteral("至第 %1 级").arg(stage), stage);

    const int idx = m_excavationEndCombo->findData(m_excavationEndStage);
    m_excavationEndCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void CaveSupportComputationPage::updateCraneBeamInstallStages()
{
    if (!m_craneBeamInstallStageCombo)
        return;

    const int stageCount = excavationLevelCount();
    const int minStage = stageCount >= 2 ? 2 : 1;
    const int previousStage = m_craneBeamInstallStageCombo->currentData().toInt();
    const int targetStage = qBound(minStage, previousStage >= minStage ? previousStage : minStage, stageCount);

    const QSignalBlocker blocker(m_craneBeamInstallStageCombo);
    m_craneBeamInstallStageCombo->clear();
    for (int stage = minStage; stage <= stageCount; ++stage)
    {
        m_craneBeamInstallStageCombo->addItem(
            QStringLiteral("第 %1 级").arg(stage), stage);
    }

    const int targetIndex = m_craneBeamInstallStageCombo->findData(targetStage);
    m_craneBeamInstallStageCombo->setCurrentIndex(targetIndex >= 0 ? targetIndex : 0);
}

void CaveSupportComputationPage::setExcavationLevelCount(int count)
{
    const int target = qMax(1, count);

    if (m_iexcaMaxSpin)
    {
        const QSignalBlocker blocker(m_iexcaMaxSpin);
        m_iexcaMaxSpin->setValue(target);
    }

    onExcavationLevelCountChanged(target);

    // Fortran 中开挖层号使用 -1、-2、...、-N；保留用户选择的自定义终止级。
    m_caseData.iexcaSta = QStringLiteral("-1");
    m_caseData.iexcaEnd = QString::number(-excavationEndStage());

    if (m_iexcaStaEdit)
        m_iexcaStaEdit->setText(m_caseData.iexcaSta);
    if (m_iexcaEndEdit)
        m_iexcaEndEdit->setText(m_caseData.iexcaEnd);
}

int CaveSupportComputationPage::excavationLevelCount() const
{
    return m_iexcaMaxSpin ? qMax(1, m_iexcaMaxSpin->value()) : 1;
}

int CaveSupportComputationPage::excavationEndStage() const
{
    const int stageCount = excavationLevelCount();
    if (m_excavationEndStage <= 0 || m_excavationEndStage >= stageCount)
        return stageCount;
    return m_excavationEndStage;
}

int CaveSupportComputationPage::calculationTypeCode() const
{
    if (!m_calculationTypeCombo)
        return 1;

    bool ok = false;
    const int code = m_calculationTypeCombo->currentData().toString().toInt(&ok);
    return ok ? code : 1;
}

int CaveSupportComputationPage::excavationLoadMethodCode() const
{
    if (!m_excavationLoadMethodCombo)
        return 2;

    bool ok = false;
    const int code = m_excavationLoadMethodCombo->currentData().toString().toInt(&ok);
    return ok ? code : 2;
}

bool CaveSupportComputationPage::modalAnalysisEnabled() const
{
    return modalCount() > 0;
}

int CaveSupportComputationPage::modalCount() const
{
    return m_modalCountSpin ? m_modalCountSpin->value() : 0;
}

bool CaveSupportComputationPage::timeHistoryEnabled() const
{
    return m_ifWaveCombo &&
           m_ifWaveCombo->currentData().toString() == QStringLiteral("1");
}

bool CaveSupportComputationPage::reinforcedTaskEnabled() const
{
    return onceReinforcedTaskEnabled() || stagedReinforcedTaskEnabled();
}

bool CaveSupportComputationPage::stagedReinforcedTaskEnabled() const
{
    return m_ifJ1toaCombo &&
           m_ifJ1toaCombo->currentData().toString() == QStringLiteral("1");
}

bool CaveSupportComputationPage::onceReinforcedTaskEnabled() const
{
    return m_ifJallCombo &&
           m_ifJallCombo->currentData().toString() == QStringLiteral("1");
}

int CaveSupportComputationPage::boltDelayStep() const
{
    if (m_boltReleaseCombo)
        return qBound(1, m_boltReleaseCombo->currentData().toInt(), 4);
    bool ok = false;
    const int step = controlFieldValue(25).trimmed().toInt(&ok);
    return ok ? qBound(1, step, 4) : 2;
}

int CaveSupportComputationPage::boltPreInstallReleasePercent() const
{
    return boltDelayStep() * 20;
}

int CaveSupportComputationPage::groundwaterModeCode() const
{
    return outerWaterModeCode();
}

int CaveSupportComputationPage::outerWaterModeCode() const
{
    if (!liningEnabled() || !m_outerWaterModeCombo)
        return 0;
    const int mode = m_outerWaterModeCombo->currentData().toInt();
    return (mode == 2 || mode == 3) ? mode : 0;
}

double CaveSupportComputationPage::outerWaterHead() const
{
    return m_outerWaterHeadSpin ? m_outerWaterHeadSpin->value() : 0.0;
}

double CaveSupportComputationPage::outerWaterFactor() const
{
    return m_outerWaterFactorSpin ? m_outerWaterFactorSpin->value() : 1.0;
}

bool CaveSupportComputationPage::innerWaterEnabled() const
{
    return liningEnabled() && m_innerWaterCheck && m_innerWaterCheck->isChecked();
}

double CaveSupportComputationPage::innerWaterHead() const
{
    return m_innerWaterHeadSpin ? m_innerWaterHeadSpin->value() : 0.0;
}

bool CaveSupportComputationPage::liningEnabled() const
{
    return m_liningEnabledCheck && m_liningEnabledCheck->isChecked();
}

bool CaveSupportComputationPage::liningOuterBoundaryRequired() const
{
    return liningEnabled() && outerWaterModeCode() != 0;
}

bool CaveSupportComputationPage::liningInnerBoundaryRequired() const
{
    return liningEnabled() && innerWaterEnabled();
}

bool CaveSupportComputationPage::craneBeamEnabled() const
{
    return isStagedExcavationMode() && m_craneBeamEnabledCheck &&
           m_craneBeamEnabledCheck->isChecked();
}

int CaveSupportComputationPage::craneBeamInstallStage() const
{
    return m_craneBeamInstallStageCombo
        ? qMax(1, m_craneBeamInstallStageCombo->currentData().toInt()) : 1;
}

double CaveSupportComputationPage::craneBeamReleaseFactor() const
{
    return m_craneBeamReleaseSpin
        ? qBound(0.0, m_craneBeamReleaseSpin->value() / 100.0, 1.0)
        : 0.6;
}

CaveReinforcementFieldPage* CaveSupportComputationPage::reinforcementFieldPage() const
{
    return m_reinforcementFieldPage;
}

void CaveSupportComputationPage::loadLegacyReinforcementFieldJson(const QJsonObject& obj)
{
    if (!m_reinforcementFieldPage || obj.isEmpty())
        return;
    m_reinforcementFieldPage->loadJson(obj);
    updateStaticDependenciesUi();
}



QJsonObject CaveSupportComputationPage::legacyCraneBeamAreaState() const
{
    return m_legacyCraneBeamAreaState;
}



bool CaveSupportComputationPage::stageHasActiveBolts(int stageIndex) const
{
    if (stageIndex < 1)
        return false;
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return false;
    vtkUnstructuredGrid* grid = meshSvc->getVtkUnstructuredGrid();
    if (!grid || grid->GetNumberOfCells() <= 0)
        return false;

    vtkDataArray* matArr = grid->GetCellData() ? grid->GetCellData()->GetArray("MATYPE") : nullptr;
    vtkDataArray* layerArr = grid->GetCellData() ? grid->GetCellData()->GetArray("LAYER") : nullptr;
    vtkDataArray* keArr = grid->GetCellData() ? grid->GetCellData()->GetArray("KETYPE") : nullptr;
    const vtkIdType nCells = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != 1)
            continue;
        if (matArr && static_cast<int>(matArr->GetTuple1(cid)) == 1)
            continue;
        if (keArr && static_cast<int>(keArr->GetTuple1(cid)) == 21)
            continue;
        const int install = layerArr ? qMax(1, -static_cast<int>(layerArr->GetTuple1(cid))) : 1;
        if (install == stageIndex)
            return true;
    }
    return false;
}

void CaveSupportComputationPage::refreshBoltSupportUi()
{
    const bool showStatic = calculationTypeCode() == 1 || calculationTypeCode() == 3;
    const bool stagedReinf = showStatic && stagedReinforcedTaskEnabled();

    if (m_boltSupportGroup)
    {
        m_boltSupportGroup->setVisible(stagedReinf);
        m_boltSupportGroup->setEnabled(stagedReinf);
    }
    if (m_boltReleaseCombo)
        m_boltReleaseCombo->setEnabled(stagedReinf);
}

void CaveSupportComputationPage::refreshCraneBeamUi()
{
    const bool staticEnabled = calculationTypeCode() == 1 || calculationTypeCode() == 3;
    const bool showGroup = staticEnabled && isStagedExcavationMode();
    const bool enabled = showGroup && craneBeamEnabled();
    if (m_craneBeamGroup)
        m_craneBeamGroup->setVisible(showGroup);
    if (m_craneBeamInstallStageCombo)
        m_craneBeamInstallStageCombo->setEnabled(enabled);
    if (m_craneBeamReleaseSpin)
        m_craneBeamReleaseSpin->setEnabled(enabled);

    const bool showBoltTimingNotice =
        enabled && reinforcedTaskEnabled() && stageHasActiveBolts(craneBeamInstallStage());

    if (auto* form = m_craneBeamGroup
                         ? qobject_cast<QFormLayout*>(m_craneBeamGroup->layout())
                         : nullptr)
    {
        if (m_craneBeamInstallStageCombo)
            form->setRowVisible(m_craneBeamInstallStageCombo, enabled);
        if (m_craneBeamReleaseSpin)
            form->setRowVisible(m_craneBeamReleaseSpin, enabled);
        if (m_craneBeamBoltTimingLabel)
            form->setRowVisible(m_craneBeamBoltTimingLabel, showBoltTimingNotice);
        if (m_craneBeamStatusLabel)
            form->setRowVisible(m_craneBeamStatusLabel, enabled);
        if (m_btnCraneBeamArea)
            form->setRowVisible(m_btnCraneBeamArea, enabled);
    }

    if (m_craneBeamStatusLabel)
    {
        m_craneBeamStatusLabel->setText(
            enabled
                ? (m_craneBeamCount > 0
                       ? QStringLiteral("吊车梁区域：已选 %1 个实体区域。").arg(m_craneBeamCount)
                       : QStringLiteral("吊车梁区域：未选择，请点击下方按钮进入拾取。"))
                : QStringLiteral("未启用。"));
    }
    if (m_btnCraneBeamArea)
    {
        m_btnCraneBeamArea->setText(m_craneBeamCount > 0 ? QStringLiteral("编辑吊车梁区域 →")
                                                         : QStringLiteral("选择吊车梁区域 →"));
    }
}

void CaveSupportComputationPage::setLiningSelectionCounts(int innerCount, int outerCount)
{
    m_liningInnerCount = innerCount;
    m_liningOuterCount = outerCount;
    refreshLiningStatus();
}

void CaveSupportComputationPage::setCraneBeamSelectionCount(int count)
{
    m_craneBeamCount = count;
    refreshCraneBeamUi();
}

void CaveSupportComputationPage::setCraneBeamMaterials(const QVector<int>& materials)
{
    m_craneBeamMaterials = materials;
    refreshLiningStatus();
}

QVector<QVariantMap> CaveSupportComputationPage::availableSeepageResults() const
{
    QVector<QVariantMap> results;
    const QString projectDirectory =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    if (projectDirectory.trimmed().isEmpty() || !QDir(projectDirectory).exists())
        return results;

    QHash<QString, QVariantMap> newestByAnalysis;
    const QStringList manifestNames = {
        QString::fromUtf8(PublicConstants::kSolverAnalysisManifestFileName),
        QStringLiteral("analysis.json")};

    for (const QString& manifestName : manifestNames)
    {
        QDirIterator manifests(projectDirectory, QStringList{manifestName}, QDir::Files,
                               QDirIterator::Subdirectories);
        while (manifests.hasNext())
        {
            const QFileInfo manifestInfo(manifests.next());
            QFile manifestFile(manifestInfo.absoluteFilePath());
            if (!manifestFile.open(QIODevice::ReadOnly | QIODevice::Text))
                continue;
            const QJsonDocument document = QJsonDocument::fromJson(manifestFile.readAll());
            if (!document.isObject())
                continue;

            const QJsonObject object = document.object();
            const QString state = object.value(QStringLiteral("state")).toString();
            const QString kind = object.value(QStringLiteral("analysisKind")).toString();
            const QString lastType = object.value(QStringLiteral("lastAnalysisType")).toString();
            if (state.compare(QStringLiteral("completed"), Qt::CaseInsensitive) != 0)
                continue;
            if (kind != QStringLiteral("SeepageAnalysis")
                && !lastType.contains(QStringLiteral("渗流"), Qt::CaseInsensitive)
                && !lastType.contains(QStringLiteral("seepage"), Qt::CaseInsensitive))
                continue;

            const QString uuid = object.value(QStringLiteral("analysisUuid")).toString().trimmed();
            const QString key = uuid.isEmpty()
                ? QDir::fromNativeSeparators(manifestInfo.absolutePath()).toCaseFolded()
                : uuid;
            const QString name = object.value(QStringLiteral("analysisName"))
                                     .toString(QStringLiteral("渗流分析"));

            QVariantMap newest;
            QDirIterator files(manifestInfo.absolutePath(), QDir::Files,
                               QDirIterator::Subdirectories);
            while (files.hasNext())
            {
                const QFileInfo info(files.next());
                static const QRegularExpression resultName(
                    QStringLiteral("^IIDISP(?:[-_].*)?\\.TXT$"),
                    QRegularExpression::CaseInsensitiveOption);
                if (!resultName.match(info.fileName()).hasMatch())
                    continue;
                const QString normalized = QDir::fromNativeSeparators(info.absoluteFilePath());
                if (normalized.contains(QStringLiteral("/计算结果/"), Qt::CaseInsensitive)
                    || normalized.contains(QStringLiteral("/post/"), Qt::CaseInsensitive))
                    continue;

                QString validationError;
                if (!validateSeepageResult(info.absoluteFilePath(), &validationError))
                    continue;

                if (newest.isEmpty()
                    || info.lastModified().toMSecsSinceEpoch()
                           > newest.value(QStringLiteral("modified")).toLongLong())
                {
                    newest.insert(QStringLiteral("uuid"), key);
                    newest.insert(QStringLiteral("name"), name);
                    newest.insert(QStringLiteral("path"), info.absoluteFilePath());
                    newest.insert(QStringLiteral("modified"),
                                  info.lastModified().toMSecsSinceEpoch());
                }
            }

            if (!newest.isEmpty())
            {
                const QVariantMap existing = newestByAnalysis.value(key);
                if (existing.isEmpty()
                    || newest.value(QStringLiteral("modified")).toLongLong()
                           > existing.value(QStringLiteral("modified")).toLongLong())
                    newestByAnalysis.insert(key, newest);
            }
        }
    }

    results.reserve(newestByAnalysis.size());
    for (auto it = newestByAnalysis.cbegin(); it != newestByAnalysis.cend(); ++it)
        results.push_back(it.value());
    std::sort(results.begin(), results.end(), [](const QVariantMap& left,
                                                 const QVariantMap& right)
    {
        return left.value(QStringLiteral("modified")).toLongLong()
               > right.value(QStringLiteral("modified")).toLongLong();
    });
    return results;
}

void CaveSupportComputationPage::refreshSeepageSources()
{
    if (!m_seepageSourceCombo)
        return;

    const QVector<QVariantMap> results = availableSeepageResults();
    const QSignalBlocker blocker(m_seepageSourceCombo);
    m_seepageSourceCombo->clear();

    if (results.isEmpty())
    {
        m_seepageSourceCombo->addItem(QStringLiteral("暂无可用渗流工况"), QString());
        m_seepageSourceCombo->setEnabled(false);
        return;
    }

    m_seepageSourceCombo->setEnabled(true);
    int targetIndex = 0;
    for (int i = 0; i < results.size(); ++i)
    {
        const QVariantMap& entry = results.at(i);
        const QString uuid = entry.value(QStringLiteral("uuid")).toString().trimmed();
        const QString rawName = entry.value(QStringLiteral("name")).toString().trimmed();
        const QString name = rawName.isEmpty() ? QStringLiteral("渗流分析") : rawName;
        m_seepageSourceCombo->addItem(name, uuid);
        if (!m_selectedSeepageUuid.isEmpty() && uuid == m_selectedSeepageUuid)
            targetIndex = i;
    }
    m_seepageSourceCombo->setCurrentIndex(targetIndex);
    m_selectedSeepageUuid = m_seepageSourceCombo->currentData().toString().trimmed();
}

QString CaveSupportComputationPage::selectedSeepageResult(QString* analysisName) const
{
    const QVector<QVariantMap> results = availableSeepageResults();
    if (results.isEmpty())
    {
        if (analysisName)
            analysisName->clear();
        return {};
    }

    const QString desiredUuid = m_seepageSourceCombo && m_seepageSourceCombo->isEnabled()
        ? m_seepageSourceCombo->currentData().toString().trimmed()
        : m_selectedSeepageUuid.trimmed();
    QVariantMap chosen = results.first();
    if (!desiredUuid.isEmpty())
    {
        for (const QVariantMap& entry : results)
        {
            if (entry.value(QStringLiteral("uuid")).toString().trimmed() == desiredUuid)
            {
                chosen = entry;
                break;
            }
        }
    }
    if (analysisName)
        *analysisName = chosen.value(QStringLiteral("name")).toString();
    return chosen.value(QStringLiteral("path")).toString();
}

bool CaveSupportComputationPage::validateSeepageResult(
    const QString& path, QString* errorMessage) const
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("无法读取工程中的渗流分析结果。"));
    QTextStream input(&file);
    if (input.atEnd())
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));

    const QString firstLine = input.readLine();
    QVector<int> headerValues;
    auto matches = QRegularExpression(QStringLiteral("[-+]?\\d+")).globalMatch(firstLine);
    while (matches.hasNext())
        headerValues.push_back(matches.next().captured().toInt());
    if (headerValues.size() < 3)
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));

    if (input.atEnd())
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));
    input.readLine();
    if (input.atEnd())
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));
    input.readLine();

    QSet<int> expectedNodeIds;
    if (auto* meshService =
            ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        vtkUnstructuredGrid* grid = meshService->getVtkUnstructuredGrid();
        if (grid)
        {
            vtkDataArray* nodeIds = grid->GetPointData()
                ? grid->GetPointData()->GetArray("node_id") : nullptr;
            if (!nodeIds && grid->GetPointData())
                nodeIds = grid->GetPointData()->GetArray("nodeId");
            if (!nodeIds && grid->GetPointData())
                nodeIds = grid->GetPointData()->GetArray("point_id");
            if (!nodeIds && grid->GetPointData())
                nodeIds = grid->GetPointData()->GetArray("global_node_id");
            for (vtkIdType pointId = 0; pointId < grid->GetNumberOfPoints(); ++pointId)
            {
                expectedNodeIds.insert(nodeIds
                    ? static_cast<int>(nodeIds->GetTuple1(pointId))
                    : static_cast<int>(pointId + 1));
            }
        }
    }

    QSet<int> resultNodeIds;
    while (!input.atEnd())
    {
        const QStringList values = input.readLine().simplified().split(
            QLatin1Char(' '), Qt::SkipEmptyParts);
        if (values.size() < 3)
            continue;
        bool idOk = false;
        bool headOk = false;
        bool pressureOk = false;
        const int nodeId = values.at(0).toInt(&idOk);
        values.at(1).toDouble(&headOk);
        values.at(2).toDouble(&pressureOk);
        if (idOk && headOk && pressureOk)
            resultNodeIds.insert(nodeId);
    }

    if (resultNodeIds.isEmpty())
        return fail(QStringLiteral("渗流分析结果中没有可用的水头和孔压数据。请重新计算对应的渗流工况。"));
    for (int nodeId : std::as_const(expectedNodeIds))
    {
        if (!resultNodeIds.contains(nodeId))
            return fail(QStringLiteral("最近完成的渗流分析与当前洞室网格不一致。"));
    }
    return true;
}

void CaveSupportComputationPage::refreshLiningStatus()
{
    if (!m_liningStatusLabel)
        return;
    if (!liningEnabled())
    {
        m_liningStatusLabel->setText(QStringLiteral("未启用。"));
        m_liningStatusLabel->setToolTip(QString());
        m_liningStatusLabel->setStyleSheet(QString());
        return;
    }

    QStringList lines;
    QStringList fullRebornList;
    bool hasWarning = false;

    // 1) 识别参与衬砌再生的材料（开挖状态=1 且非当前吊车梁材料）
    QSet<int> craneSet;
    if (craneBeamEnabled())
    {
        for (int mid : m_craneBeamMaterials)
            craneSet.insert(mid);
    }
    if (auto* materialSvc =
            ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        const QMap<int, RockMaterialInfo> infos = materialSvc->rockMaterialInfos();
        for (auto it = infos.constBegin(); it != infos.constEnd(); ++it)
        {
            const RockMaterialInfo& info = it.value();
            if (!info.hasExcavationState || info.excavationState != 1)
                continue;
            if (craneSet.contains(info.matype))
                continue;
            fullRebornList << (info.name.trimmed().isEmpty()
                                   ? QStringLiteral("MAT %1").arg(info.matype)
                                   : QStringLiteral("MAT %1（%2）").arg(info.matype).arg(info.name));
        }
        if (fullRebornList.isEmpty())
        {
            lines << QStringLiteral("参与再生材料：未检测到（请将衬砌材料设为“再生材料”并指定母岩）。");
            hasWarning = true;
        }
        else
        {
            const QString preview = fullRebornList.size() <= 3
                ? fullRebornList.join(QStringLiteral("、"))
                : QStringLiteral("%1 等 %2 种")
                      .arg(fullRebornList.mid(0, 3).join(QStringLiteral("、")))
                      .arg(fullRebornList.size());
            lines << QStringLiteral("参与再生材料：%1。").arg(preview);
        }
    }

    // 2) 检查不加固基准开挖任务，不再静默篡改用户勾选项
    const bool hasLiningBase =
        (m_ifEallCombo && m_ifEallCombo->currentData().toString() == QStringLiteral("1"))
        || (m_ifE1toaCombo && m_ifE1toaCombo->currentData().toString() == QStringLiteral("1"));
    if (!hasLiningBase)
    {
        lines << QStringLiteral("提示：衬砌计算需至少勾选“一次成洞”或“逐级开挖”（不加固）作为基准工况。");
        hasWarning = true;
    }

    // 3) 按水压需求说明边界选面状态
    const bool needOuter = liningOuterBoundaryRequired();
    const bool needInner = liningInnerBoundaryRequired();
    if (!needOuter && !needInner)
    {
        lines << QStringLiteral("当前未启用内外水压，无需选择衬砌边界。");
    }
    else
    {
        QStringList boundaryParts;
        bool hasAutoPending = false;
        if (needOuter)
        {
            boundaryParts << (m_liningOuterCount > 0
                                  ? QStringLiteral("外边界已选 %1 个").arg(m_liningOuterCount)
                                  : QStringLiteral("外边界待自动识别"));
            if (m_liningOuterCount <= 0)
                hasAutoPending = true;
        }
        if (needInner)
        {
            boundaryParts << (m_liningInnerCount > 0
                                  ? QStringLiteral("内边界已选 %1 个").arg(m_liningInnerCount)
                                  : QStringLiteral("内边界待自动识别"));
            if (m_liningInnerCount <= 0)
                hasAutoPending = true;
        }
        lines << (hasAutoPending
                      ? QStringLiteral("水压边界：%1（计算前自动按拓扑识别，也可手动微调）。")
                            .arg(boundaryParts.join(QStringLiteral("；")))
                      : QStringLiteral("水压边界：%1。").arg(boundaryParts.join(QStringLiteral("；"))));
    }

    m_liningStatusLabel->setText(lines.join(QLatin1Char('\n')));
    m_liningStatusLabel->setToolTip(
        fullRebornList.isEmpty()
            ? QString()
            : QStringLiteral("参与衬砌再生的材料：\n%1").arg(fullRebornList.join(QLatin1Char('\n'))));
    m_liningStatusLabel->setStyleSheet(
        hasWarning ? QStringLiteral("color: #c26400;") : QString());

    if (m_btnLiningInner)
        m_btnLiningInner->setText(m_liningInnerCount > 0 ? QStringLiteral("编辑衬砌内边界 →")
                                                         : QStringLiteral("选择衬砌内边界 →"));
    if (m_btnLiningOuter)
        m_btnLiningOuter->setText(m_liningOuterCount > 0 ? QStringLiteral("编辑衬砌外边界 →")
                                                         : QStringLiteral("选择衬砌外边界 →"));
}

void CaveSupportComputationPage::refreshGroundwaterStatus()
{
    if (!m_groundwaterStatusLabel)
        return;
    if (outerWaterModeCode() != 3)
    {
        m_groundwaterStatusLabel->setText(QString());
        m_groundwaterStatusLabel->setStyleSheet(QString());
        return;
    }

    QString analysisName;
    const QString path = selectedSeepageResult(&analysisName);
    QString error;
    if (path.isEmpty())
    {
        m_groundwaterStatusLabel->setText(
            QStringLiteral("当前工程没有已完成且与当前网格一致的渗流分析。"));
        m_groundwaterStatusLabel->setStyleSheet(QStringLiteral("color: #c26400;"));
        return;
    }
    if (!validateSeepageResult(path, &error))
    {
        m_groundwaterStatusLabel->setText(error);
        m_groundwaterStatusLabel->setStyleSheet(QStringLiteral("color: #c26400;"));
        return;
    }
    m_groundwaterStatusLabel->setText(
        QStringLiteral("将使用“%1”的节点水头与孔压结果（网格一致）。")
            .arg(analysisName.isEmpty() ? QStringLiteral("渗流分析") : analysisName));
    m_groundwaterStatusLabel->setStyleSheet(QString());
}

bool CaveSupportComputationPage::modelVerticalBounds(double& zMin, double& zMax) const
{
    auto* meshService =
        ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshService)
        return false;
    vtkUnstructuredGrid* grid = meshService->getVtkUnstructuredGridSolid();
    if (!grid)
        grid = meshService->getVtkUnstructuredGrid();
    if (!grid || grid->GetNumberOfPoints() <= 0)
        return false;

    int vAxis = meshService->verticalAxis() - 1;
    if (vAxis < 0 || vAxis > 2)
        vAxis = 1;
    double bounds[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    grid->GetBounds(bounds);
    zMin = bounds[2 * vAxis];
    zMax = bounds[2 * vAxis + 1];
    return std::isfinite(zMin) && std::isfinite(zMax) && zMax >= zMin;
}

void CaveSupportComputationPage::refreshWaterElevationHints(bool initOuterIfUnedited,
                                                            bool initInnerIfUnedited)
{
    double zMin = 0.0;
    double zMax = 0.0;
    const bool hasBounds = modelVerticalBounds(zMin, zMax);
    if (m_waterElevationRangeLabel)
    {
        if (hasBounds)
        {
            m_waterElevationRangeLabel->setText(
                QStringLiteral("模型高程范围：%1 ～ %2 m（高于边界高程的静水压才起作用）。")
                    .arg(zMin, 0, 'g', 10)
                    .arg(zMax, 0, 'g', 10));
        }
        else
        {
            m_waterElevationRangeLabel->setText(QString());
        }
    }

    if (!hasBounds)
        return;

    const double span = zMax - zMin;
    if (initOuterIfUnedited && !m_userEditedOuterHead && m_outerWaterHeadSpin)
    {
        const double current = m_outerWaterHeadSpin->value();
        if (current < zMin - 1.0e-6 || current > zMax + 1.0e-6 || std::abs(current) <= 1.0e-6)
        {
            const double suggested = std::round((zMin + 0.7 * span) * 10.0) / 10.0;
            m_autoUpdatingWaterHead = true;
            m_outerWaterHeadSpin->setValue(suggested);
            m_autoUpdatingWaterHead = false;
        }
    }
    if (initInnerIfUnedited && !m_userEditedInnerHead && m_innerWaterHeadSpin)
    {
        const double current = m_innerWaterHeadSpin->value();
        if (current < zMin - 1.0e-6 || current > zMax + 1.0e-6 || std::abs(current - 100.0) <= 1.0e-6)
        {
            double suggested = std::round((zMin + 0.5 * span) * 10.0) / 10.0;
            if (std::abs(suggested) <= 1.0e-3)
                suggested = (std::abs(zMax) > 1.0e-3) ? std::round(zMax * 10.0) / 10.0 : 1.0;
            m_autoUpdatingWaterHead = true;
            m_innerWaterHeadSpin->setValue(suggested);
            m_autoUpdatingWaterHead = false;
        }
    }
}

bool CaveSupportComputationPage::prepareAuxiliaryInputFiles(
    const QString& inputDirectory, QString* errorMessage) const
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    QDir directory(inputDirectory);
    if (!directory.exists() && !QDir().mkpath(directory.absolutePath()))
        return fail(QStringLiteral("无法准备洞室计算数据。"));

    // 清除旧计算可能遗留的数据。求解器内部文件由业务设置自动生成。
    QFile::remove(directory.filePath(QStringLiteral("SHUIMX.DAT")));
    QFile::remove(directory.filePath(QStringLiteral("IISEEP.DAT")));
    // 吊车梁材料集合由独立的“吊车梁区域”页面生成。

    if (!liningEnabled() || outerWaterModeCode() != 3)
        return true;

    const QString sourcePath = selectedSeepageResult();
    if (sourcePath.isEmpty())
        return fail(QStringLiteral("当前工程没有可用的渗流结果，请先完成渗流分析。"));
    if (!validateSeepageResult(sourcePath, errorMessage))
        return false;

    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("无法读取工程中的渗流分析结果。"));

    QTextStream input(&source);
    if (input.atEnd())
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));
    input.readLine(); // 结果文件头
    if (input.atEnd())
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));
    input.readLine(); // 标题
    if (input.atEnd())
        return fail(QStringLiteral("渗流分析结果不完整。请重新计算对应的渗流工况。"));
    input.readLine(); // 变量说明

    // 节点编号 -> (水头, 孔压)。使用有序映射保证导出稳定，且自动去除重复行。
    QMap<int, QPair<double, double>> nodeValues;
    while (!input.atEnd())
    {
        const QStringList values = input.readLine().simplified().split(
            QLatin1Char(' '), Qt::SkipEmptyParts);
        if (values.size() < 3)
            continue;
        bool idOk = false;
        bool headOk = false;
        bool pressureOk = false;
        const int nodeId = values.at(0).toInt(&idOk);
        const double head = values.at(1).toDouble(&headOk);
        const double pressure = values.at(2).toDouble(&pressureOk);
        if (idOk && headOk && pressureOk && nodeId > 0)
            nodeValues.insert(nodeId, qMakePair(head, pressure));
    }
    if (nodeValues.isEmpty())
        return fail(QStringLiteral("渗流分析没有可用于洞室计算的节点水头和孔压。"));

    QVector<int> outputNodeIds;
    if (auto* meshService =
            ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        vtkUnstructuredGrid* grid = meshService->getVtkUnstructuredGrid();
        if (grid)
        {
            vtkDataArray* nodeIds = grid->GetPointData()
                ? grid->GetPointData()->GetArray("node_id") : nullptr;
            if (!nodeIds && grid->GetPointData())
                nodeIds = grid->GetPointData()->GetArray("nodeId");
            if (!nodeIds && grid->GetPointData())
                nodeIds = grid->GetPointData()->GetArray("point_id");
            if (!nodeIds && grid->GetPointData())
                nodeIds = grid->GetPointData()->GetArray("global_node_id");
            outputNodeIds.reserve(static_cast<int>(grid->GetNumberOfPoints()));
            for (vtkIdType pointId = 0; pointId < grid->GetNumberOfPoints(); ++pointId)
            {
                const int nodeId = nodeIds
                    ? static_cast<int>(nodeIds->GetTuple1(pointId))
                    : static_cast<int>(pointId + 1);
                if (!nodeValues.contains(nodeId))
                    return fail(QStringLiteral("渗流分析与当前洞室网格不一致。"));
                outputNodeIds.push_back(nodeId);
            }
        }
    }
    if (outputNodeIds.isEmpty())
        outputNodeIds = nodeValues.keys().toVector();

    QSaveFile output(directory.filePath(QStringLiteral("IISEEP.DAT")));
    if (!output.open(QIODevice::WriteOnly | QIODevice::Text))
        return fail(QStringLiteral("无法准备洞室地下水计算数据。"));
    QTextStream stream(&output);
    // SOLVER FREEFTVECT (IFSEEP==3) skips 3 header lines before reading NUMNP node rows.
    stream << "IISEEP_NODE_PORE_PRESSURE\n";
    stream << outputNodeIds.size() << "     NUMNP\n";
    stream << "     JD              HEAD              PCON\n";
    for (int nodeId : std::as_const(outputNodeIds))
    {
        const QPair<double, double> value = nodeValues.value(nodeId);
        stream << QStringLiteral("%1 %2 %3\n")
                      .arg(nodeId, 10)
                      .arg(value.first, 20, 'g', 15)
                      .arg(value.second, 20, 'g', 15);
    }
    stream.flush();
    if (stream.status() != QTextStream::Ok || !output.commit())
        return fail(QStringLiteral("无法保存洞室地下水计算数据。"));
    return true;
}


void CaveSupportComputationPage::onReinforcedTaskSelectionChanged()
{
    if (!m_isUpdatingUi)
        updateStaticDependenciesUi();
}

void CaveSupportComputationPage::updateAnalysisModeUi()
{
    SolverUiLayoutHelper::StableLayoutUpdate stableLayout(this);

    const int typeCode = calculationTypeCode();
    const bool showStatic = (typeCode == 1 || typeCode == 3);
    const bool showDynamic = (typeCode == 2 || typeCode == 3);

    if (ui->formLayoutAnalysisType && ui->widgetExcavationMode)
        ui->formLayoutAnalysisType->setRowVisible(ui->widgetExcavationMode, showStatic);
    if (ui->formLayoutAnalysisType && ui->widgetSupportTasks)
        ui->formLayoutAnalysisType->setRowVisible(ui->widgetSupportTasks, showStatic);
    if (ui->formLayoutAnalysisType && m_excavationEndCombo)
        ui->formLayoutAnalysisType->setRowVisible(m_excavationEndCombo, showStatic);
    if (ui->formLayoutAnalysisType && m_btnAutoStageFromLayer)
        ui->formLayoutAnalysisType->setRowVisible(m_btnAutoStageFromLayer, showStatic);
    if (ui->groupStaticControl)
    {
        ui->groupStaticControl->setVisible(showStatic);
        ui->groupStaticControl->setEnabled(showStatic);
    }
    if (m_craneBeamGroup)
        m_craneBeamGroup->setVisible(showStatic && isStagedExcavationMode());
    if (m_optionalFeaturesGroup)
        m_optionalFeaturesGroup->setVisible(showStatic);

    if (ui->groupDyna)
        ui->groupDyna->setVisible(showDynamic);
    if (m_quietBoundaryStatus)
        m_quietBoundaryStatus->setText(m_quietBoundarySelection->summary());
    if (m_btnQuietBoundary)
        ui->formLayoutDyna->setRowVisible(
            m_btnQuietBoundary, showDynamic && m_quietBoundaryCheck && m_quietBoundaryCheck->isChecked());

    updateDynamicDetailsUi();
    updateStaticDependenciesUi();
}


void CaveSupportComputationPage::updateDynamicDetailsUi()
{
    SolverUiLayoutHelper::StableLayoutUpdate stableLayout(this);

    const int typeCode = calculationTypeCode();
    const bool dynamicVisible = (typeCode == 2 || typeCode == 3);
    const bool showTimeHistory = dynamicVisible && timeHistoryEnabled();

    if (ui->formLayoutDyna)
    {
        ui->formLayoutDyna->setRowVisible(ui->spinDt, showTimeHistory);
        ui->formLayoutDyna->setRowVisible(ui->spinTsta, showTimeHistory);
        ui->formLayoutDyna->setRowVisible(ui->spinTend, showTimeHistory);
        ui->formLayoutDyna->setRowVisible(ui->comboDampingMode, showTimeHistory);
        ui->formLayoutDyna->setRowVisible(ui->line19Edit, showTimeHistory);
        ui->formLayoutDyna->setRowVisible(ui->line20Edit, showTimeHistory);
        ui->formLayoutDyna->setRowVisible(ui->line21Edit, showTimeHistory);
    }
}

void CaveSupportComputationPage::updateStaticDependenciesUi()
{
    SolverUiLayoutHelper::StableLayoutUpdate stableLayout(this);

    const bool showStatic = calculationTypeCode() == 1 || calculationTypeCode() == 3;
    const bool support = showStatic && reinforcedTaskEnabled();
    if (ui->formLayoutStaticControl)
    {
        // line25Edit 已由独立的「锚杆加固」百分比下拉框替代，原行永久隐藏。
        ui->formLayoutStaticControl->setRowVisible(ui->line25Edit, false);
        // 洞室求解器 Z05_AUTOCAVE 未消费 MDATE/IDAY_CASE，隐藏界面入口避免误导，保留旧工程读写兼容。
        ui->formLayoutStaticControl->setRowVisible(ui->checkCreepSchedule, false);
        ui->formLayoutStaticControl->setRowVisible(ui->widgetCreepSchedule, false);
    }
    refreshBoltSupportUi();
    if (m_reinforcementFieldPage)
    {
        m_reinforcementFieldPage->setVisible(support);
        m_reinforcementFieldPage->setEnabled(support);
    }

    const bool lining = showStatic && liningEnabled();
    const int outerMode = lining ? outerWaterModeCode() : 0;
    const bool innerWater = lining && innerWaterEnabled();
    if (m_liningEnabledCheck)
        m_liningEnabledCheck->setEnabled(showStatic);
    if (auto* form = m_optionalFeaturesGroup
                         ? qobject_cast<QFormLayout*>(m_optionalFeaturesGroup->layout())
                         : nullptr)
    {
        if (m_liningStatusLabel)
            form->setRowVisible(m_liningStatusLabel, lining);
        if (m_outerWaterModeCombo)
            form->setRowVisible(m_outerWaterModeCombo, lining);
        if (m_seepageSourceCombo)
            form->setRowVisible(m_seepageSourceCombo, lining && outerMode == 3);
        if (m_outerWaterHeadSpin)
            form->setRowVisible(m_outerWaterHeadSpin, lining && outerMode == 2);
        // 求解器 FREEFTVECT 仅在 IFSEEP=2（恒定外水位）下乘以 ALFA_SEEP；IFSEEP=3 直接使用渗流孔压 R(JD)。
        if (m_outerWaterFactorSpin)
            form->setRowVisible(m_outerWaterFactorSpin, lining && outerMode == 2);
        if (m_groundwaterStatusLabel)
            form->setRowVisible(m_groundwaterStatusLabel, lining && outerMode == 3);
        if (m_waterElevationRangeLabel)
        {
            const bool showRange = lining && (outerMode == 2 || innerWater)
                                   && !m_waterElevationRangeLabel->text().isEmpty();
            form->setRowVisible(m_waterElevationRangeLabel, showRange);
        }
        if (m_btnLiningOuter)
            form->setRowVisible(m_btnLiningOuter, lining && outerMode != 0);
        if (m_innerWaterCheck)
            form->setRowVisible(m_innerWaterCheck, lining);
        if (m_innerWaterHeadSpin)
            form->setRowVisible(m_innerWaterHeadSpin, innerWater);
        if (m_btnLiningInner)
            form->setRowVisible(m_btnLiningInner, innerWater);
    }
    if (m_outerWaterModeCombo)
        m_outerWaterModeCombo->setEnabled(lining);
    if (m_innerWaterCheck)
        m_innerWaterCheck->setEnabled(lining);

    // 业务设置自动映射为求解器控制码（不再将衬砌与普通加固 JA_METHOD 强绑定）。
    if (m_ifSeepCombo)
    {
        const QSignalBlocker blocker(m_ifSeepCombo);
        const int index = m_ifSeepCombo->findData(QString::number(outerMode));
        if (index >= 0)
            m_ifSeepCombo->setCurrentIndex(index);
    }
    if (m_ifChenCombo)
    {
        const QSignalBlocker blocker(m_ifChenCombo);
        const int index = m_ifChenCombo->findData(lining ? QStringLiteral("1")
                                                         : QStringLiteral("0"));
        if (index >= 0)
            m_ifChenCombo->setCurrentIndex(index);
    }

    refreshLiningStatus();
    refreshGroundwaterStatus();
    refreshCraneBeamUi();
}


bool CaveSupportComputationPage::validateInputs(QString* errorMessage) const
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    const int type = calculationTypeCode();
    if (m_quietBoundaryCheck && m_quietBoundaryCheck->isChecked()
        && (type == 2 || type == 3)
        && (!m_quietBoundarySelection || !m_quietBoundarySelection->generate()))
        return fail(QStringLiteral("请在模型中选择粘弹性边界区域；当前支持线性边界面（二维选择边）。"));
    if (type == 1 || type == 3)
    {
        const bool hasTask =
            m_ifEallCombo->currentData().toString() == QStringLiteral("1")
            || m_ifJallCombo->currentData().toString() == QStringLiteral("1")
            || m_ifE1toaCombo->currentData().toString() == QStringLiteral("1")
            || m_ifJ1toaCombo->currentData().toString() == QStringLiteral("1");
        if (!hasTask)
            return fail(QStringLiteral("至少需要选择一种支护选项（无加固或加固）。"));

        // Hidden reinforcement field is ignored when no reinforced excavation task is enabled.

        if (liningEnabled())
        {
            const bool hasLiningBase =
                m_ifEallCombo->currentData().toString() == QStringLiteral("1")
                || m_ifE1toaCombo->currentData().toString() == QStringLiteral("1");
            if (!hasLiningBase)
                return fail(QStringLiteral("衬砌计算缺少基准开挖工况，请启用一种不加固开挖任务。"));

            const int outerMode = outerWaterModeCode();
            if (outerMode == 3)
            {
                const QString path = selectedSeepageResult();
                if (path.isEmpty())
                    return fail(QStringLiteral("当前工程没有可用的渗流结果，请先完成渗流分析。"));
                QString seepageError;
                if (!validateSeepageResult(path, &seepageError))
                    return fail(seepageError);
            }
            if (outerMode != 0)
            {
                const double factor = outerWaterFactor();
                if (factor < 0.0 || factor > 1.0)
                    return fail(QStringLiteral("外水折减系数必须在 0～1 之间。"));
            }
            if (innerWaterEnabled() && std::abs(innerWaterHead()) <= 1e-6)
            {
                return fail(QStringLiteral("启用洞内水压时，洞内水位高程不能为 0（求解器约定 0 表示不考虑洞内水压）。"));
            }
        }

        if (craneBeamEnabled())
        {
            const bool hasIncremental =
                m_ifE1toaCombo->currentData().toString() == QStringLiteral("1") ||
                m_ifJ1toaCombo->currentData().toString() == QStringLiteral("1");
            if (!hasIncremental)
                return fail(QStringLiteral("启用吊车梁施工时必须同时启用逐级开挖（不加固或加固逐级开挖）。"));
            if (excavationLevelCount() < 2)
                return fail(QStringLiteral("启用吊车梁施工时至少需要 2 级开挖体（求解器要求安装阶段不早于第 2 级）。"));
            const int stage = craneBeamInstallStage();
            if (stage < 2 || stage > excavationLevelCount())
                return fail(QStringLiteral("吊车梁安装阶段必须位于第 2 级至末级开挖范围内（第 1 级会触发求解器 EXNAME 断言）。"));
            const double release = craneBeamReleaseFactor();
            if (release < 0.0 || release > 1.0)
                return fail(QStringLiteral("吊车梁安装前荷载释放比例必须在 0%～100% 之间。"));
        }

        if (creepScheduleEnabled())
        {
            for (int row = 0; row < m_excavationDaysTable->rowCount(); ++row)
            {
                const auto* item = m_excavationDaysTable->item(row, 1);
                bool ok = false;
                const int days = item ? item->text().trimmed().toInt(&ok) : -1;
                if (!ok || days < 0)
                    return fail(QStringLiteral("第 %1 级开挖用时必须为非负整数。")
                                    .arg(row + 1));
            }
        }
    }

    if (type == 2 && !modalAnalysisEnabled() && !timeHistoryEnabled())
        return fail(QStringLiteral("仅动力计算模式下至少需要启用振动模态或时程分析之一。"));
    if ((type == 2 || type == 3) && timeHistoryEnabled())
    {
        if (m_dtSpin->value() <= 0.0)
            return fail(QStringLiteral("时程分析的时间步长必须为正数。"));
        if (m_tendSpin->value() <= m_tstaSpin->value())
            return fail(QStringLiteral("时程分析的终止时刻必须大于起始时刻。"));
    }
    return true;
}


QString CaveSupportComputationPage::sectionText()
{
    saveCurrentCase();
    QString text;
    const int iexcaMax = m_iexcaMaxSpin ? m_iexcaMaxSpin->value() : 1;
    const bool useCreep = creepScheduleEnabled();
    text += QString("%1     IEXCA_MAX\n").arg(iexcaMax, 4);
    for (int i = 0; i < iexcaMax; ++i)
    {
        const QString dayValue =
            useCreep && m_excavationDaysTable && m_excavationDaysTable->item(i, 1)
                ? m_excavationDaysTable->item(i, 1)->text().trimmed()
                : QStringLiteral("0");
        text += QString("%1    %2    EXCA DATE  II \n").arg(dayValue.isEmpty() ? "0" : dayValue, 8).arg(i + 1, 8);
    }
    text += "0     NCHANGE\n";
    text += "1    MCASE\n";
    text += "1        1   JISUAN CASE  II\n";
    text += "1    NCASE\n";
    text += "--------------------------------------------------------------------\n";

    const CaseData& c = m_caseData;
    text += QString("%1    ICASE\n").arg(c.icase);
    text += "0    NCHANGE\n";
    text += QString("%1    %2    IEXCA_STA    IEXCA_END\n").arg(c.iexcaSta, c.iexcaEnd);
    text += QString("%1    %2    IF_EALL    IF_JALL\n").arg(c.ifEall, c.ifJall);
    text += QString("%1    %2    %3    IF_E1TOA    IF_J1TOA    JA_METHOD\n")
                .arg(c.ifE1toa, c.ifJ1toa, c.jaMethod);
    text += QString("%1    %2    IF_CHEN    IDAY_CASE\n").arg(c.ifChen, c.idayCase);
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    const int endStage = excavationEndStage();
    const bool craneInstalledInRange =
        craneBeamEnabled() && craneBeamInstallStage() <= endStage;
    const QString stateSubdirectory=CaveExcavationProtocol::dynamicStateSubdirectory(
        liningEnabled(),c.ifJ1toa==QStringLiteral("1"),c.ifE1toa==QStringLiteral("1"),
        c.ifJall==QStringLiteral("1"),endStage,craneInstalledInRange);
    QString caseDir = QDir(SolverFilePaths::outputRoot(projectDir)).filePath(stateSubdirectory);
    caseDir = QDir::toNativeSeparators(caseDir) + QDir::separator();
    text += QString("'%1'     DIRDYNA\n").arg(caseDir);
    text += QString("%1     %2   IFMODE   IFWAVE\n")
                .arg(QString::number(modalCount()),
                     m_ifWaveCombo ? m_ifWaveCombo->currentData().toString() : "0");
    text += QString("%1    %2   %3    DT TSTA TEND\n")
                .arg(m_dtSpin ? m_dtSpin->value() : 0.005, 0, 'f', 6)
                .arg(m_tstaSpin ? m_tstaSpin->value() : 0.0, 0, 'f', 6)
                .arg(m_tendSpin ? m_tendSpin->value() : 30.0, 0, 'f', 6);
    text += "'WAVE-AX.DAT'  'WAVE-AY.DAT'  'WAVE-AZ.DAT'   AX  AY  AZ\n";
    return text;
}

bool CaveSupportComputationPage::exportICaveDatFile(
    const QString& supportCaseSection) const
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir wd(SolverFilePaths::outputRoot(projectDir));
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(wd.absolutePath()) || !QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(wd.filePath(QStringLiteral("ICAVE.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream os(&file);
    os.setEncoding(QStringConverter::System);
    const QHash<int, QString> fixedValues = {
        {1, QDir::toNativeSeparators(inputDir.absolutePath()) + QDir::separator()},
        {2, QStringLiteral("MAFACTOR.DAT")},
        {4, QStringLiteral("SHUIMX.DAT")},
        {6, QStringLiteral("IIJX_CHEN.DAT")},
        {8, QStringLiteral("IIJX_WAI.DAT")},
        {9, QStringLiteral("MASET_DCL.DAT")},
        {13, QStringLiteral("IISEEP.DAT")},
        {14, QDir::toNativeSeparators(wd.filePath(QStringLiteral("GEOSTR")))
                 + QDir::separator()},
        {15, QStringLiteral("JDTRACE.DAT")},
        {16, QStringLiteral("KETRACE.DAT")},
        {17, QStringLiteral("TDTRACE.DAT")},
        {27, QStringLiteral("FA_DYNA.DAT")},
        {28, QStringLiteral("---")},
        {29, QStringLiteral("---")},
        {30, QStringLiteral("---")}};

    const QSet<int> quotedFields = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12,
                                    13, 14, 15, 16, 17, 18, 19, 20, 21, 22,
                                    23, 24, 25, 26, 27, 28, 29, 30};
    for (int fieldNo = 1; fieldNo <= 30; ++fieldNo)
    {
        const QString value = fixedValues.contains(fieldNo)
            ? fixedValues.value(fieldNo) : controlFieldValue(fieldNo);
        if (quotedFields.contains(fieldNo))
            os << "'" << value << "'      " << fieldNo << "\n";
        else
            os << " " << value << "      " << fieldNo << "\n";
    }

    if (!supportCaseSection.trimmed().isEmpty())
        os << supportCaseSection.trimmed() << "\n";
    return true;
}


QJsonObject CaveSupportComputationPage::saveJson()
{
    saveCurrentCase();
    QJsonObject obj;
    obj["quiet_boundary_selection"]=m_quietBoundarySelection?m_quietBoundarySelection->save():QJsonObject();
    obj[QStringLiteral("quiet_boundary_enabled")] =
        m_quietBoundaryCheck && m_quietBoundaryCheck->isChecked();
    obj[QStringLiteral("ncase")] = 1;
    obj[QStringLiteral("current_case")] = 0;
    obj[QStringLiteral("iexca_max")] = excavationLevelCount();
    obj[QStringLiteral("excavation_end_stage")] = m_excavationEndStage;

    QJsonArray excavationDays;
    const bool useCreep = creepScheduleEnabled();
    for (int i = 0; i < excavationLevelCount(); ++i)
    {
        const QString dayValue =
            useCreep && m_excavationDaysTable && m_excavationDaysTable->item(i, 1)
                ? m_excavationDaysTable->item(i, 1)->text().trimmed()
                : QStringLiteral("0");
        excavationDays.append(dayValue.isEmpty() ? QStringLiteral("0") : dayValue);
    }
    obj[QStringLiteral("excavation_days")] = excavationDays;
    obj[QStringLiteral("ifmode")] = QString::number(modalCount());
    obj[QStringLiteral("ifwave")] =
        m_ifWaveCombo ? m_ifWaveCombo->currentData().toString() : QStringLiteral("0");
    obj[QStringLiteral("dt")] = m_dtSpin ? m_dtSpin->value() : 0.005;
    obj[QStringLiteral("tsta")] = m_tstaSpin ? m_tstaSpin->value() : 0.0;
    obj[QStringLiteral("tend")] = m_tendSpin ? m_tendSpin->value() : 30.0;

    QJsonObject one;
    one[QStringLiteral("icase")] = m_caseData.icase;
    one[QStringLiteral("iexca_sta")] = m_caseData.iexcaSta;
    one[QStringLiteral("iexca_end")] = m_caseData.iexcaEnd;
    one[QStringLiteral("if_eall")] = m_caseData.ifEall;
    one[QStringLiteral("if_jall")] = m_caseData.ifJall;
    one[QStringLiteral("if_e1toa")] = m_caseData.ifE1toa;
    one[QStringLiteral("if_j1toa")] = m_caseData.ifJ1toa;
    one[QStringLiteral("ja_method")] = m_caseData.jaMethod;
    one[QStringLiteral("if_chen")] = m_caseData.ifChen;
    one[QStringLiteral("iday_case")] = m_caseData.idayCase;
    QJsonArray cases;
    cases.append(one);
    obj[QStringLiteral("cases")] = cases;

    const QStringList fixed = {QStringLiteral("1"), QStringLiteral("2"),
        QStringLiteral("4"), QStringLiteral("6"), QStringLiteral("8"),
        QStringLiteral("9"), QStringLiteral("13"),
        QStringLiteral("14"), QStringLiteral("15"), QStringLiteral("16"),
        QStringLiteral("17")};
    for (int i = 1; i <= 30; ++i)
    {
        if (!fixed.contains(QString::number(i)))
            obj[QStringLiteral("line_%1").arg(i)] = controlFieldValue(i);
    }

    obj[QStringLiteral("lining_enabled")] = liningEnabled();
    obj[QStringLiteral("outer_water_mode")] = outerWaterModeCode();
    obj[QStringLiteral("groundwater_enabled")] = outerWaterModeCode() == 3;
    obj[QStringLiteral("seepage_analysis_uuid")] = m_selectedSeepageUuid;
    obj[QStringLiteral("outer_water_head")] = outerWaterHead();
    obj[QStringLiteral("outer_water_factor")] = outerWaterFactor();
    obj[QStringLiteral("inner_water_enabled")] = innerWaterEnabled();
    obj[QStringLiteral("inner_water_head")] = innerWaterHead();
    obj[QStringLiteral("crane_beam_enabled")] = craneBeamEnabled();
    obj[QStringLiteral("crane_beam_install_stage")] = craneBeamInstallStage();
    obj[QStringLiteral("crane_beam_release_factor")] = craneBeamReleaseFactor();
    if (m_reinforcementFieldPage)
        obj[QStringLiteral("reinforcement_field")] =
            m_reinforcementFieldPage->saveJson();
    return obj;
}


void CaveSupportComputationPage::loadJson(const QJsonObject& obj)
{
    if(m_quietBoundarySelection)
        m_quietBoundarySelection->load(obj.value("quiet_boundary_selection").toObject(),obj.value("quiet_boundary_enabled").toBool(false));
    m_isUpdatingUi = true;
    m_caseData = CaseData();
    if (m_excavationDaysTable)
        m_excavationDaysTable->setUpdatesEnabled(false);

    const int iexcaMax = qMax(1, obj.value(QStringLiteral("iexca_max")).toInt(1));
    {
        const QSignalBlocker blocker(m_iexcaMaxSpin);
        m_iexcaMaxSpin->setValue(iexcaMax);
    }
    onExcavationLevelCountChanged(iexcaMax);
    const QJsonArray excavationDays =
        obj.value(QStringLiteral("excavation_days")).toArray();
    bool hasNonZeroCreep = false;
    for (int i = 0; i < excavationDays.size() && i < iexcaMax; ++i)
    {
        const QString text = excavationDays.at(i).toString(QStringLiteral("0")).trimmed();
        if (!m_excavationDaysTable->item(i, 1))
            m_excavationDaysTable->setItem(i, 1, new QTableWidgetItem(QStringLiteral("0")));
        m_excavationDaysTable->item(i, 1)->setText(text.isEmpty() ? QStringLiteral("0") : text);
        if (text.toInt() > 0)
            hasNonZeroCreep = true;
    }

    auto setCombo = [](QComboBox* combo, const QJsonObject& source,
                       const QString& key, const QString& fallback)
    {
        if (!combo)
            return;
        const int index = combo->findData(source.value(key).toString(fallback));
        combo->setCurrentIndex(index >= 0 ? index : 0);
    };
    m_modalCountSpin->setValue(obj.value(QStringLiteral("ifmode")).toVariant().toInt());
    setCombo(m_ifWaveCombo, obj, QStringLiteral("ifwave"), QStringLiteral("0"));
    m_dtSpin->setValue(obj.value(QStringLiteral("dt")).toDouble(0.005));
    m_tstaSpin->setValue(obj.value(QStringLiteral("tsta")).toDouble(0.0));
    m_tendSpin->setValue(obj.value(QStringLiteral("tend")).toDouble(30.0));
    m_accXEdit->setText(QStringLiteral("WAVE-AX.DAT"));
    m_accYEdit->setText(QStringLiteral("WAVE-AY.DAT"));
    m_accZEdit->setText(QStringLiteral("WAVE-AZ.DAT"));

    const QJsonArray cases = obj.value(QStringLiteral("cases")).toArray();
    if (!cases.isEmpty())
    {
        const QJsonObject one = cases.at(0).toObject();
        m_caseData.icase = 1;
        m_caseData.iexcaSta = one.value(QStringLiteral("iexca_sta"))
                                  .toString(m_caseData.iexcaSta);
        m_caseData.iexcaEnd = one.value(QStringLiteral("iexca_end"))
                                  .toString(m_caseData.iexcaEnd);
        m_caseData.ifEall = one.value(QStringLiteral("if_eall"))
                                .toString(m_caseData.ifEall);
        m_caseData.ifJall = one.value(QStringLiteral("if_jall"))
                                .toString(m_caseData.ifJall);
        m_caseData.ifE1toa = one.value(QStringLiteral("if_e1toa"))
                                 .toString(m_caseData.ifE1toa);
        m_caseData.ifJ1toa = one.value(QStringLiteral("if_j1toa"))
                                 .toString(m_caseData.ifJ1toa);
        m_caseData.jaMethod = one.value(QStringLiteral("ja_method"))
                                  .toString(m_caseData.jaMethod);
        m_caseData.ifChen = one.value(QStringLiteral("if_chen"))
                                .toString(m_caseData.ifChen);
        m_caseData.idayCase = one.value(QStringLiteral("iday_case"))
                                 .toString(m_caseData.idayCase);
    }

    loadLegacyCaveJson(obj);
    if (obj.contains(QStringLiteral("quiet_boundary_enabled")) && m_quietBoundaryCheck)
        m_quietBoundaryCheck->setChecked(
            obj.value(QStringLiteral("quiet_boundary_enabled")).toBool(false));

    const bool legacyLining = m_caseData.ifChen == QStringLiteral("1");
    const QString legacySeepCode =
        obj.value(QStringLiteral("line_3")).toString(controlFieldValue(3)).trimmed();
    int outerMode = 0;
    if (obj.contains(QStringLiteral("outer_water_mode")))
    {
        const int parsed = obj.value(QStringLiteral("outer_water_mode")).toInt(0);
        outerMode = (parsed == 2 || parsed == 3) ? parsed : 0;
    }
    else if (obj.contains(QStringLiteral("groundwater_enabled")))
    {
        outerMode = obj.value(QStringLiteral("groundwater_enabled")).toBool(false) ? 3 : 0;
    }
    else if (legacySeepCode == QStringLiteral("2"))
    {
        outerMode = 2;
    }
    else if (!legacySeepCode.isEmpty() && legacySeepCode != QStringLiteral("0"))
    {
        outerMode = 3;
    }

    bool legacyHwNeiOk = false;
    const double legacyHwNei =
        obj.value(QStringLiteral("line_5")).toString(QStringLiteral("0.0")).trimmed().toDouble(&legacyHwNeiOk);
    bool legacyHwWaiOk = false;
    const double legacyHwWai =
        obj.value(QStringLiteral("line_7")).toString(QStringLiteral("0.0")).trimmed().toDouble(&legacyHwWaiOk);
    bool legacyFactorOk = false;
    const double legacyFactor =
        obj.value(QStringLiteral("line_12")).toString(QStringLiteral("1.0")).trimmed().toDouble(&legacyFactorOk);

    const bool innerWater = obj.contains(QStringLiteral("inner_water_enabled"))
        ? obj.value(QStringLiteral("inner_water_enabled")).toBool(false)
        : (legacyHwNeiOk && std::abs(legacyHwNei) > 1e-6);
    const double innerHead = obj.contains(QStringLiteral("inner_water_head"))
        ? obj.value(QStringLiteral("inner_water_head")).toDouble(100.0)
        : (legacyHwNeiOk && std::abs(legacyHwNei) > 1e-6 ? legacyHwNei : 100.0);
    const double outerHead = obj.contains(QStringLiteral("outer_water_head"))
        ? obj.value(QStringLiteral("outer_water_head")).toDouble(0.0)
        : (legacyHwWaiOk ? legacyHwWai : 0.0);
    const double outerFactor = obj.contains(QStringLiteral("outer_water_factor"))
        ? obj.value(QStringLiteral("outer_water_factor")).toDouble(1.0)
        : (legacyFactorOk ? legacyFactor : 1.0);
    m_selectedSeepageUuid = obj.value(QStringLiteral("seepage_analysis_uuid")).toString().trimmed();

    const bool lining = obj.value(QStringLiteral("lining_enabled")).toBool(legacyLining)
        || (outerMode != 0) || innerWater;
    {
        const QSignalBlocker blocker(m_liningEnabledCheck);
        m_liningEnabledCheck->setChecked(lining);
    }
    if (m_outerWaterModeCombo)
    {
        const QSignalBlocker blocker(m_outerWaterModeCombo);
        const int idx = m_outerWaterModeCombo->findData(lining ? outerMode : 0);
        m_outerWaterModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_outerWaterHeadSpin)
    {
        const QSignalBlocker blocker(m_outerWaterHeadSpin);
        m_outerWaterHeadSpin->setValue(outerHead);
    }
    if (obj.contains(QStringLiteral("outer_water_head")) || legacyHwWaiOk)
        m_userEditedOuterHead = true;
    if (m_outerWaterFactorSpin)
    {
        const QSignalBlocker blocker(m_outerWaterFactorSpin);
        m_outerWaterFactorSpin->setValue(qBound(0.0, outerFactor, 1.0));
    }
    if (m_innerWaterCheck)
    {
        const QSignalBlocker blocker(m_innerWaterCheck);
        m_innerWaterCheck->setChecked(lining && innerWater);
    }
    if (m_innerWaterHeadSpin)
    {
        const QSignalBlocker blocker(m_innerWaterHeadSpin);
        m_innerWaterHeadSpin->setValue(innerHead);
    }
    if (obj.contains(QStringLiteral("inner_water_head")) || (legacyHwNeiOk && std::abs(legacyHwNei) > 1e-6))
        m_userEditedInnerHead = true;

    m_legacyCraneBeamAreaState = QJsonObject();
    const QJsonArray legacyCraneGroups =
        obj.value(QStringLiteral("crane_beam_groups")).toArray();
    if (!legacyCraneGroups.isEmpty())
        m_legacyCraneBeamAreaState[QStringLiteral("crane_beam_groups")] = legacyCraneGroups;

    bool legacyInstallOk = false;
    const int legacyInstall =
        obj.value(QStringLiteral("line_10"))
            .toString(controlFieldValue(10)).trimmed().toInt(&legacyInstallOk);
    bool legacyReleaseOk = false;
    const double legacyRelease =
        obj.value(QStringLiteral("line_11"))
            .toString(controlFieldValue(11)).trimmed().toDouble(&legacyReleaseOk);
    const bool craneEnabled = obj.value(QStringLiteral("crane_beam_enabled"))
                                  .toBool(legacyInstallOk && legacyInstall < 0);
    {
        const QSignalBlocker blocker(m_craneBeamEnabledCheck);
        m_craneBeamEnabledCheck->setChecked(craneEnabled);
    }

    m_excavationEndStage = 0;
    if (obj.contains(QStringLiteral("excavation_end_stage")))
    {
        const int savedEnd = obj.value(QStringLiteral("excavation_end_stage")).toInt(0);
        m_excavationEndStage = (savedEnd > 0 && savedEnd < iexcaMax) ? savedEnd : 0;
    }
    else
    {
        bool endOk = false;
        const int legacyEnd = qAbs(m_caseData.iexcaEnd.trimmed().toInt(&endOk));
        if (endOk && legacyEnd >= 1 && legacyEnd < iexcaMax)
            m_excavationEndStage = legacyEnd;
    }
    updateExcavationEndOptions();

    updateCraneBeamInstallStages();
    const int savedStage = obj.value(QStringLiteral("crane_beam_install_stage"))
                               .toInt(legacyInstallOk && legacyInstall < 0
                                          ? qAbs(legacyInstall) : 1);
    if (m_craneBeamInstallStageCombo)
    {
        const int stageIndex = m_craneBeamInstallStageCombo->findData(
            qBound(1, savedStage, excavationLevelCount()));
        m_craneBeamInstallStageCombo->setCurrentIndex(stageIndex >= 0 ? stageIndex : 0);
    }
    if (m_craneBeamReleaseSpin)
    {
        const double savedFactor = obj.value(QStringLiteral("crane_beam_release_factor"))
                                       .toDouble(legacyReleaseOk ? legacyRelease : 0.6);
        m_craneBeamReleaseSpin->setValue(qBound(0.0, savedFactor * 100.0, 100.0));
    }

    if (m_reinforcementFieldPage)
    {
        const QJsonObject field =
            obj.value(QStringLiteral("reinforcement_field")).toObject();
        if (!field.isEmpty())
            m_reinforcementFieldPage->loadJson(field);
    }

    if (m_caseData.idayCase.trimmed().toInt() > 0)
        hasNonZeroCreep = true;
    if (ui->checkCreepSchedule)
    {
        const QSignalBlocker blocker(ui->checkCreepSchedule);
        ui->checkCreepSchedule->setChecked(hasNonZeroCreep);
    }

    if (m_excavationDaysTable)
        m_excavationDaysTable->setUpdatesEnabled(true);
    m_isUpdatingUi = false;

    loadCaseToUi();
    refreshSeepageSources();
    refreshLiningStatus();
    refreshGroundwaterStatus();
    refreshCraneBeamUi();
    updateAnalysisModeUi();
}


void CaveSupportComputationPage::loadLegacyCaveJson(const QJsonObject& obj)
{
    const QStringList fixed = {"1", "2", "4", "6", "8", "9", "13", "14", "15", "16", "17"};
    for (int i = 1; i <= 30; ++i)
    {
        if (fixed.contains(QString::number(i)))
            continue;
        const QString key = QString("line_%1").arg(i);
        if (obj.contains(key))
            setControlFieldValue(i, obj.value(key).toString(controlFieldValue(i)));
    }
}

void CaveSupportComputationPage::onExcavationLevelCountChanged(int count)
{
    if (!m_excavationDaysTable)
        return;

    const int target = qMax(1, count);
    const int oldRows = m_excavationDaysTable->rowCount();
    m_excavationDaysTable->setRowCount(target);
    for (int row = 0; row < target; ++row)
    {
        if (!m_excavationDaysTable->item(row, 0))
            m_excavationDaysTable->setItem(
                row, 0, new QTableWidgetItem(QString::number(row + 1)));
        else
            m_excavationDaysTable->item(row, 0)->setText(QString::number(row + 1));
        m_excavationDaysTable->item(row, 0)->setFlags(
            m_excavationDaysTable->item(row, 0)->flags() & ~Qt::ItemIsEditable);

        if (!m_excavationDaysTable->item(row, 1))
            m_excavationDaysTable->setItem(
                row, 1, new QTableWidgetItem(row < oldRows
                                                ? QStringLiteral("0")
                                                : QStringLiteral("0")));
    }
    SolverUiLayoutHelper::fitTableToRows(m_excavationDaysTable, target, 2, 6);

    updateExcavationEndOptions();
    if (!m_isUpdatingUi)
    {
        m_caseData.iexcaSta = QStringLiteral("-1");
        m_caseData.iexcaEnd = QString::number(-excavationEndStage());
        m_iexcaStaEdit->setText(m_caseData.iexcaSta);
        m_iexcaEndEdit->setText(m_caseData.iexcaEnd);
    }
    updateCraneBeamInstallStages();
    refreshLiningStatus();
    refreshCraneBeamUi();
}


QString CaveSupportComputationPage::controlFieldValue(int fieldNo) const
{
    auto comboValue = [](QComboBox* combo, const QString& fallback)
    {
        if (!combo)
            return fallback;
        const QString value = combo->currentData().toString().trimmed();
        return value.isEmpty() ? fallback : value;
    };

    switch (fieldNo)
    {
    case 3:
    {
        const bool staticActive = (calculationTypeCode() != 2);
        return (staticActive && liningEnabled())
            ? QString::number(outerWaterModeCode())
            : QStringLiteral("0");
    }
    case 5:
    {
        const bool staticActive = (calculationTypeCode() != 2);
        return (staticActive && liningInnerBoundaryRequired())
            ? QString::number(innerWaterHead(), 'g', 12)
            : QStringLiteral("0.0");
    }
    case 7:
    {
        const bool staticActive = (calculationTypeCode() != 2);
        return (staticActive && liningEnabled() && outerWaterModeCode() == 2)
            ? QString::number(outerWaterHead(), 'g', 12)
            : QStringLiteral("0.0");
    }
    case 12:
    {
        const bool staticActive = (calculationTypeCode() != 2);
        return (staticActive && liningEnabled() && outerWaterModeCode() == 2)
            ? QString::number(outerWaterFactor(), 'g', 12)
            : QStringLiteral("1");
    }
    case 18:
        return comboValue(m_dampingModeCombo, QStringLiteral("0"));
    case 22:
        return comboValue(m_calculationTypeCombo, QStringLiteral("1"));
    case 23:
        return comboValue(m_excavationLoadMethodCombo, QStringLiteral("2"));
    case 26:
        return m_quietBoundaryCheck && m_quietBoundaryCheck->isChecked()
            && (calculationTypeCode() == 2 || calculationTypeCode() == 3)
            ? QStringLiteral("1") : QStringLiteral("0");
    case 24:
        return QStringLiteral("%1 %2")
            .arg(comboValue(m_iterationMethodCombo, QStringLiteral("2")))
            .arg(m_iterationCountSpin ? m_iterationCountSpin->value() : 100);
    case 25:
        return QString::number(boltDelayStep());
    default:
        break;
    }

    if (auto* edit = findChild<QLineEdit*>(QStringLiteral("line%1Edit").arg(fieldNo)))
        return edit->text().trimmed();
    return QString();
}

void CaveSupportComputationPage::setControlFieldValue(int fieldNo, const QString& value)
{
    auto setCombo = [](QComboBox* combo, const QString& code)
    {
        if (!combo)
            return;
        const int index = combo->findData(code.trimmed());
        if (index >= 0)
            combo->setCurrentIndex(index);
    };

    switch (fieldNo)
    {
    case 3:
    {
        const QString code = value.trimmed();
        const QString mapped = (code == QStringLiteral("0") || code.isEmpty())
            ? QStringLiteral("0")
            : (code == QStringLiteral("2") ? QStringLiteral("2") : QStringLiteral("3"));
        setCombo(m_ifSeepCombo, mapped);
        return;
    }
    case 12:
    {
        bool ok = false;
        const double factor = value.trimmed().toDouble(&ok);
        if (ok && m_outerWaterFactorSpin)
            m_outerWaterFactorSpin->setValue(qBound(0.0, factor, 1.0));
        return;
    }
    case 18:
        setCombo(m_dampingModeCombo, value);
        return;
    case 22:
        setCombo(m_calculationTypeCombo, value);
        return;
    case 23:
        setCombo(m_excavationLoadMethodCombo, value);
        return;
    case 26:
        if (m_quietBoundaryCheck)
            m_quietBoundaryCheck->setChecked(value.trimmed() == QStringLiteral("1"));
        return;
    case 24:
    {
        const QStringList parts = value.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        setCombo(m_iterationMethodCombo, parts.value(0, QStringLiteral("2")));
        bool ok = false;
        const int count = parts.value(1, QStringLiteral("100")).toInt(&ok);
        if (m_iterationCountSpin)
            m_iterationCountSpin->setValue(ok ? qMax(1, count) : 100);
        return;
    }
    case 25:
    {
        bool ok = false;
        const int raw = value.trimmed().toInt(&ok);
        const int clamped = ok ? qBound(1, raw, 4) : 2;
        if (m_boltReleaseCombo)
        {
            const QSignalBlocker blocker(m_boltReleaseCombo);
            const int idx = m_boltReleaseCombo->findData(clamped);
            if (idx >= 0)
                m_boltReleaseCombo->setCurrentIndex(idx);
        }
        if (ui->line25Edit)
            ui->line25Edit->setText(QString::number(clamped));
        refreshBoltSupportUi();
        return;
    }
    default:
        break;
    }

    if (auto* edit = findChild<QLineEdit*>(QStringLiteral("line%1Edit").arg(fieldNo)))
        edit->setText(value);
}

void CaveSupportComputationPage::saveCurrentCase()
{
    CaseData& c = m_caseData;
    c.icase = 1;
    c.iexcaSta = QStringLiteral("-1");
    c.iexcaEnd = QString::number(-excavationEndStage());
    c.ifEall = m_ifEallCombo->currentData().toString().trimmed();
    c.ifJall = m_ifJallCombo->currentData().toString().trimmed();
    c.ifE1toa = m_ifE1toaCombo->currentData().toString().trimmed();
    c.ifJ1toa = m_ifJ1toaCombo->currentData().toString().trimmed();
    const bool staticActive = (calculationTypeCode() != 2);
    const QString jaMethod = m_jaMethodCombo
        ? m_jaMethodCombo->currentData().toString().trimmed()
        : c.jaMethod.trimmed();
    c.jaMethod = jaMethod.isEmpty() ? QStringLiteral("1") : jaMethod;
    c.ifChen = (staticActive && liningEnabled()) ? QStringLiteral("1") : QStringLiteral("0");
    c.idayCase = creepScheduleEnabled() ? m_idayCaseEdit->text().trimmed() : QStringLiteral("0");
    if (c.idayCase.isEmpty())
        c.idayCase = QStringLiteral("0");

    m_iexcaStaEdit->setText(c.iexcaSta);
    m_iexcaEndEdit->setText(c.iexcaEnd);
    ui->line10Edit->setText(
        (staticActive && craneBeamEnabled()) ? QString::number(-craneBeamInstallStage())
                                             : QStringLiteral("0"));
    ui->line11Edit->setText(QString::number(craneBeamReleaseFactor(), 'g', 12));
    ui->line5Edit->setText(controlFieldValue(5));
    ui->line7Edit->setText(controlFieldValue(7));
}


void CaveSupportComputationPage::loadCaseToUi()
{
    m_isUpdatingUi = true;
    const CaseData& c = m_caseData;
    updateExcavationEndOptions();
    m_iexcaStaEdit->setText(QStringLiteral("-1"));
    m_iexcaEndEdit->setText(QString::number(-excavationEndStage()));

    auto select = [](QComboBox* combo, const QString& value)
    {
        const int index = combo->findData(value);
        combo->setCurrentIndex(index >= 0 ? index : 0);
    };
    select(m_ifEallCombo, c.ifEall);
    select(m_ifJallCombo, c.ifJall);
    select(m_ifE1toaCombo, c.ifE1toa);
    select(m_ifJ1toaCombo, c.ifJ1toa);
    syncTaskCheckboxesFromCombos();
    select(m_ifChenCombo, liningEnabled() ? QStringLiteral("1") : QStringLiteral("0"));
    select(m_jaMethodCombo, c.jaMethod.isEmpty() ? QStringLiteral("1") : c.jaMethod);
    m_idayCaseEdit->setText(c.idayCase);

    m_isUpdatingUi = false;
    updateStaticDependenciesUi();
}


void CaveSupportComputationPage::onComputeClicked()
{
    if (ui->btnCompute->property("computing").toBool())
    {
        emit stopRequested();
        return;
    }

    QString error;
    if (!validateInputs(&error))
    {
        QMessageBox::warning(this, QStringLiteral("请完善开挖与加固设置"), error);
        return;
    }
    emit computeRequested();
}

void CaveSupportComputationPage::setComputing(bool computing)
{
    ui->btnCompute->setProperty("computing", computing);
    ui->btnCompute->setText(computing ? QStringLiteral("停止计算")
                                      : QStringLiteral("开始计算"));
}

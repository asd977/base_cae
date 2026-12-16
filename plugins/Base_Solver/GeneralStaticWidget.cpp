#include "GeneralStaticWidget.h"

#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>
#include <ThemedIcon.h>

#include "SolverUiLayoutHelper.h"

#include <QComboBox>
#include <QDir>
#include <QDoubleValidator>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStringConverter>
#include <QTextStream>
#include <QVBoxLayout>

#include <cmath>

namespace
{
QString quoteIslopValue(const QString& value)
{
    QString trimmed = value.trimmed();
    if (trimmed.startsWith(QLatin1Char('\'')) && trimmed.endsWith(QLatin1Char('\'')))
        return trimmed;
    return QStringLiteral("'%1'").arg(trimmed);
}

QString ensureTrailingSeparator(const QString& path)
{
    QString p = QDir::toNativeSeparators(path);
    if (!p.endsWith(QDir::separator()))
        p += QDir::separator();
    return p;
}
} // namespace

GeneralStaticWidget::GeneralStaticWidget(QWidget* parent)
    : BasePage(QStringLiteral("GeneralStaticAnalysis"))
{
    Q_UNUSED(parent);
    setWindowTitle(QStringLiteral("通用静力分析"));

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* contentWidget = new QWidget(this);
    auto* contentLayout = new QVBoxLayout(contentWidget);
    contentLayout->setContentsMargins(9, 9, 9, 9);
    contentLayout->setSpacing(10);
    rootLayout->addWidget(contentWidget);

    // 1. 求解参数
    auto* solverGroup = new QGroupBox(QStringLiteral("静力求解参数"), contentWidget);
    auto* form = new QFormLayout(solverGroup);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setContentsMargins(9, 9, 9, 9);
    form->setSpacing(8);

    m_methodCombo = new QComboBox(solverGroup);
    m_methodCombo->addItem(QStringLiteral("线弹性分析"), QStringLiteral("0"));
    m_methodCombo->addItem(QStringLiteral("初应变法（弹塑性）"), QStringLiteral("1"));
    m_methodCombo->addItem(QStringLiteral("初应力法（弹塑性）"), QStringLiteral("2"));
    m_methodCombo->addItem(QStringLiteral("变刚度法（弹塑性）"), QStringLiteral("3"));
    m_methodCombo->setCurrentIndex(1);
    form->addRow(QStringLiteral("力学分析方法"), m_methodCombo);

    m_loadStepsSpin = new QSpinBox(solverGroup);
    m_loadStepsSpin->setRange(1, 100);
    m_loadStepsSpin->setValue(1);
    m_loadStepsSpin->setToolTip(
        QStringLiteral("将总荷载均分为若干增量步施加；线弹性分析通常取 1 步，弹塑性非线性分析可适当增加步数。"));
    form->addRow(QStringLiteral("加载步数"), m_loadStepsSpin);

    m_maxIterLabel = new QLabel(QStringLiteral("最大迭代次数"), solverGroup);
    m_maxIterSpin = new QSpinBox(solverGroup);
    m_maxIterSpin->setRange(1, 100000);
    m_maxIterSpin->setValue(500);
    form->addRow(m_maxIterLabel, m_maxIterSpin);

    m_toleranceLabel = new QLabel(QStringLiteral("收敛容差"), solverGroup);
    m_toleranceEdit = new QLineEdit(QStringLiteral("0.0001"), solverGroup);
    auto* tolValidator = new QDoubleValidator(1.0e-12, 1.0, 12, m_toleranceEdit);
    tolValidator->setNotation(QDoubleValidator::ScientificNotation);
    tolValidator->setLocale(QLocale::c());
    m_toleranceEdit->setValidator(tolValidator);
    form->addRow(m_toleranceLabel, m_toleranceEdit);

    contentLayout->addWidget(solverGroup);

    // 2. 荷载组成（节点绑定）
    auto* loadGroup = new QGroupBox(QStringLiteral("本工况荷载"), contentWidget);
    auto* loadLayout = new QVBoxLayout(loadGroup);
    loadLayout->setContentsMargins(9, 9, 9, 9);
    loadLayout->setSpacing(8);

    m_loadSummaryLabel = new QLabel(loadGroup);
    m_loadSummaryLabel->setWordWrap(true);
    m_loadSummaryLabel->setProperty("secondary", true);
    loadLayout->addWidget(m_loadSummaryLabel);

    auto* btnGrid = new QGridLayout();
    btnGrid->setHorizontalSpacing(8);
    btnGrid->setVerticalSpacing(8);
    struct LoadActionDef
    {
        const char* label;
        const char* kind;
        const char* iconPath;
    };
    static const LoadActionDef kLoadActions[] = {
        {"体积力", "BodyForcePage", ":/resources/menu/minimal/load-body-force.svg"},
        {"集中力", "PointForcePage", ":/resources/menu/minimal/load-concentrated.svg"},
        {"线力", "LinearForcePage", ":/resources/menu/minimal/load-linear.svg"},
        {"面力", "FaceLoadPage", ":/resources/menu/minimal/load-surface.svg"},
        {"变温", "TemperatureLoadPage", ":/resources/menu/minimal/load-temperature.svg"},
        {"梁单元", "BeamLoadPage", ":/resources/menu/minimal/load-beam.svg"},
    };
    for (int i = 0; i < 6; ++i)
    {
        auto* btn = new QPushButton(QString::fromUtf8(kLoadActions[i].label), loadGroup);
        btn->setIcon(ThemedIcon::icon(QString::fromLatin1(kLoadActions[i].iconPath)));
        btn->setIconSize(QSize(16, 16));
        const QString kind = QString::fromLatin1(kLoadActions[i].kind);
        connect(btn, &QPushButton::clicked, this, [this, kind]() { emit addLoadRequested(kind); });
        btnGrid->addWidget(btn, i / 3, i % 3);
    }
    loadLayout->addLayout(btnGrid);
    contentLayout->addWidget(loadGroup);

    // 3. 计算按钮
    auto* actionRow = new QHBoxLayout();
    actionRow->setContentsMargins(0, 4, 0, 0);
    m_computeBtn = new QPushButton(QStringLiteral("开始计算"), contentWidget);
    m_computeBtn->setObjectName(QStringLiteral("btnCompute"));
    m_computeBtn->setProperty("primary", true);
    m_computeBtn->setIcon(ThemedIcon::icon(QStringLiteral(":/resources/actions/act-play.svg")));
    m_computeBtn->setIconSize(QSize(15, 15));
    actionRow->addWidget(m_computeBtn);
    contentLayout->addLayout(actionRow);

    contentLayout->addStretch();

    SolverUiLayoutHelper::polishPage(this);

    connect(m_methodCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { updateMethodUi(); });
    connect(m_computeBtn, &QPushButton::clicked, this, &GeneralStaticWidget::onComputeClicked);

    setLoadSummary({});
    updateMethodUi();
}

void GeneralStaticWidget::beforeLoad()
{
    updateMethodUi();
}

void GeneralStaticWidget::beforeUnload() {}

void GeneralStaticWidget::updateMethodUi()
{
    const bool isElastic = m_methodCombo && m_methodCombo->currentData().toString() == QStringLiteral("0");
    if (m_maxIterLabel)
        m_maxIterLabel->setEnabled(!isElastic);
    if (m_maxIterSpin)
        m_maxIterSpin->setEnabled(!isElastic);
    if (m_toleranceLabel)
        m_toleranceLabel->setEnabled(!isElastic);
    if (m_toleranceEdit)
        m_toleranceEdit->setEnabled(!isElastic);
}

void GeneralStaticWidget::setLoadSummary(const QStringList& loadTitles)
{
    if (!m_loadSummaryLabel)
        return;
    if (loadTitles.isEmpty())
    {
        m_loadSummaryLabel->setText(
            QStringLiteral("当前工况尚未添加荷载；位移约束与模型树顶层共用，外部荷载请从下方或右键本节点添加。"));
        return;
    }
    QStringList preview = loadTitles.mid(0, 6);
    QString suffix;
    if (loadTitles.size() > preview.size())
        suffix = QStringLiteral(" 等 %1 项").arg(loadTitles.size());
    m_loadSummaryLabel->setText(
        QStringLiteral("已绑定 %1 项荷载：%2%3")
            .arg(loadTitles.size())
            .arg(preview.join(QStringLiteral("、")), suffix));
}

QJsonObject GeneralStaticWidget::saveJson()
{
    QJsonObject obj;
    obj[QStringLiteral("method_iter")] =
        m_methodCombo ? m_methodCombo->currentData().toString() : QStringLiteral("1");
    obj[QStringLiteral("load_steps")] = m_loadStepsSpin ? m_loadStepsSpin->value() : 1;
    obj[QStringLiteral("max_iter")] = m_maxIterSpin ? m_maxIterSpin->value() : 500;
    obj[QStringLiteral("tolerance")] =
        m_toleranceEdit ? m_toleranceEdit->text().trimmed() : QStringLiteral("0.0001");
    return obj;
}

void GeneralStaticWidget::loadJson(const QJsonObject& obj)
{
    if (m_methodCombo)
    {
        const QString code = obj.value(QStringLiteral("method_iter")).toString(QStringLiteral("1"));
        const int idx = m_methodCombo->findData(code);
        m_methodCombo->setCurrentIndex(idx >= 0 ? idx : 1);
    }
    if (m_loadStepsSpin)
        m_loadStepsSpin->setValue(qBound(1, obj.value(QStringLiteral("load_steps")).toInt(1), 100));
    if (m_maxIterSpin)
        m_maxIterSpin->setValue(qBound(1, obj.value(QStringLiteral("max_iter")).toInt(500), 100000));
    if (m_toleranceEdit)
    {
        const QString tol = obj.value(QStringLiteral("tolerance")).toString(QStringLiteral("0.0001")).trimmed();
        m_toleranceEdit->setText(tol.isEmpty() ? QStringLiteral("0.0001") : tol);
    }
    updateMethodUi();
}

bool GeneralStaticWidget::validateInputs(QString* errorMessage) const
{
    auto fail = [errorMessage](const QString& msg)
    {
        if (errorMessage)
            *errorMessage = msg;
        return false;
    };

    const bool isElastic = m_methodCombo && m_methodCombo->currentData().toString() == QStringLiteral("0");
    if (!isElastic)
    {
        bool ok = false;
        const double tol = QLocale::c().toDouble(
            m_toleranceEdit ? m_toleranceEdit->text().trimmed() : QString(), &ok);
        if (!ok || !std::isfinite(tol) || tol <= 0.0 || tol > 1.0)
            return fail(QStringLiteral("收敛容差必须为 (0, 1] 之间的正数。"));
    }
    return true;
}

bool GeneralStaticWidget::exportIslopDatFile() const
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir wd(SolverFilePaths::outputRoot(projectDir));
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(wd.absolutePath()) || !QDir().mkpath(inputDir.absolutePath()))
        return false;

    for (const QString& folder : {QStringLiteral("CASE01"), QStringLiteral("CASE02"),
                                  QStringLiteral("CASE01EXCA"), QStringLiteral("CASE01JACA"),
                                  QStringLiteral("CASE01MODE"), QStringLiteral("CASE01WAVE"),
                                  QStringLiteral("CASE02MODE"), QStringLiteral("CASE02WAVE")})
    {
        QDir previous(wd.filePath(folder));
        if (previous.exists() && !previous.removeRecursively())
            return false;
    }

    QDir previousPostDir(wd.filePath(
        QString::fromUtf8(PublicConstants::kPostResultDirectoryName)));
    if (previousPostDir.exists() && !previousPostDir.removeRecursively())
        return false;

    QFile file(wd.filePath(QStringLiteral("ISLOP.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream os(&file);
    os.setEncoding(QStringConverter::System);

    const QString inputDirAbs = ensureTrailingSeparator(inputDir.absolutePath());
    const QString caseDirAbs = ensureTrailingSeparator(wd.filePath(QStringLiteral("CASE01")));
    const QString methodIter =
        m_methodCombo ? m_methodCombo->currentData().toString() : QStringLiteral("1");
    const QString maxIter = QString::number(m_maxIterSpin ? m_maxIterSpin->value() : 500);
    const QString tol = (m_toleranceEdit && !m_toleranceEdit->text().trimmed().isEmpty())
                            ? m_toleranceEdit->text().trimmed()
                            : QStringLiteral("0.0001");

    // 固定使用 LX_CUBEI=0（荷载增量法，不折减）、LX_IIWL=2（读取 IIWL.DAT）、ITYPE_JISUAN=1（单工况静力）。
    const QStringList lines = {
        inputDirAbs,            // 1: DIR_DEFAULT
        QStringLiteral("MACB.DAT"), // 2
        QStringLiteral("0"),    // 3: LX_CUBEI_A = 0 (荷载增量法)
        QStringLiteral("0.0   -9.81   0.0"), // 4: GRAV (LX_IIWL=2 时不采用)
        methodIter,             // 5: METHOD_ITER_A
        maxIter,                // 6: ITER_A
        tol,                    // 7: TOL_A
        QStringLiteral("2"),    // 8: LX_IIWL = 2 (读取 IIWL.DAT)
        QStringLiteral("IIWL.DAT"), // 9
        QStringLiteral("1"),    // 10
        QStringLiteral("---"),  // 11
        QStringLiteral("JDTRACE.DAT"), // 12
        QStringLiteral("KETRACE.DAT"), // 13
        QStringLiteral("TDTRACE.DAT"), // 14
        QStringLiteral("0"),    // 15
        QStringLiteral("0"),    // 16
        QStringLiteral("0.05"), // 17
        QStringLiteral("0.0"),  // 18
        QStringLiteral("1"),    // 19: ITYPE_JISUAN = 1
        QStringLiteral("MACHAN.DAT"), // 20
        QStringLiteral("-1"),   // 21
        QStringLiteral("-1"),   // 22
        QStringLiteral("0"),    // 23: IF_E1TOA = 0
        QStringLiteral("0"),    // 24: IF_J1TOA = 0
        QStringLiteral("4"),    // 25
        QStringLiteral("0"),    // 26: ITYPE_EXSRF = 0
        QStringLiteral("0"),    // 27: IFUSHE = 0
        QStringLiteral("FA_DYNA.DAT"), // 28
        QStringLiteral("---"),  // 29
        QStringLiteral("---")   // 30
    };
    for (int i = 0; i < lines.size(); ++i)
        os << quoteIslopValue(lines.at(i)) << "      " << (i + 1) << "\n";

    const int steps = qBound(1, m_loadStepsSpin ? m_loadStepsSpin->value() : 1, 100);
    os << steps << "    NSRF\n";
    const double baseDelta = 1.0 / double(steps);
    double accum = 0.0;
    for (int s = 1; s <= steps; ++s)
    {
        const double delta = (s == steps) ? std::max(0.0, 1.0 - accum) : baseDelta;
        accum += delta;
        os << QString::asprintf("%11.6f %11.4f %d SRF    IFPR   II\n", delta, 1.0, s);
    }

    os << quoteIslopValue(caseDirAbs) << "\n";
    os << "0.01 0.0 1.0 0 0    DT TSTA TEND IFMODE IFWAVE\n";
    os << "'WAVE-AX.DAT'  'WAVE-AY.DAT'  'WAVE-AZ.DAT'    ACCEX ACCEY ACCEZ\n";

    return exportTdtraceDatFile() && exportMaterialMappingsFile();
}

bool GeneralStaticWidget::exportMaterialMappingsFile() const
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(inputDir.filePath(QStringLiteral("MACHAN.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    QTextStream os(&file);
    os << "           0   NUM\n";
    return true;
}

bool GeneralStaticWidget::exportTdtraceDatFile() const
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(inputDir.filePath(QStringLiteral("TDTRACE.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    QTextStream os(&file);
    os << "           0   NUM\n";
    return true;
}

void GeneralStaticWidget::onComputeClicked()
{
    if (m_computeBtn && m_computeBtn->property("computing").toBool())
    {
        emit stopRequested();
        return;
    }

    QString error;
    if (!validateInputs(&error))
    {
        QMessageBox::warning(this, QStringLiteral("请完善静力分析设置"), error);
        return;
    }
    emit computeRequested();
}

void GeneralStaticWidget::setComputing(bool computing)
{
    if (!m_computeBtn)
        return;
    m_computeBtn->setProperty("computing", computing);
    m_computeBtn->setText(computing ? QStringLiteral("停止计算")
                                    : QStringLiteral("开始计算"));
    m_computeBtn->setIcon(ThemedIcon::icon(
        computing ? QStringLiteral(":/resources/actions/act-stop.svg")
                  : QStringLiteral(":/resources/actions/act-play.svg")));
}

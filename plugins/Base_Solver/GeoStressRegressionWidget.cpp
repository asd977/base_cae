#include "GeoStressRegressionWidget.h"
#include <cmath>

#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>

#include <QDir>
#include <QDoubleValidator>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QStringConverter>
#include <QTextStream>

#include "ui_GeoStressRegressionWidget.h"

#include "SolverUiLayoutHelper.h"
namespace
{
const QString kRoofFileName = "FAROOF.DAT";
const QString kForceFileName = "FTLOAD.DAT";

QString ensureTrailingSep(const QString& path)
{
    QString p = QDir::toNativeSeparators(path);
    if (!p.endsWith(QDir::separator()))
        p += QDir::separator();
    return p;
}
}

GeoStressRegressionWidget::GeoStressRegressionWidget(QWidget* parent)
    : BasePage("GeoStressRegressionAnalysis"), ui(new Ui::GeoStressRegressionWidget)
{
    Q_UNUSED(parent);
    ui->setupUi(this);
    SolverUiLayoutHelper::polishPage(this);
    SolverUiLayoutHelper::setupComputeControls(this);

    ui->reservedEdit->setText("0");
    ui->reservedEdit->hide();
    ui->label8->hide();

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
    installDoubleValidator(ui->factorEdit, -1.0e6, 1.0e6);
    installDoubleValidator(ui->lambdaEdit, 0.0, 1.0e6);
    m_modeHint = new QLabel(this);
    m_modeHint->setObjectName(QStringLiteral("geoStressModeHint"));
    m_modeHint->setWordWrap(true);
    ui->contentLayout->insertWidget(1, m_modeHint);

    auto* navRow = new QWidget(this);
    auto* navLayout = new QHBoxLayout(navRow);
    navLayout->setContentsMargins(0, 0, 0, 0);
    navLayout->setSpacing(6);
    m_btnSideFace = new QPushButton(QStringLiteral("选择侧立面 →"), navRow);
    m_btnMeasurePoint = new QPushButton(QStringLiteral("编辑实测点 →"), navRow);
    m_btnOuterForce = new QPushButton(QStringLiteral("设置外面力 →"), navRow);
    m_btnSideFace->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_btnMeasurePoint->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_btnOuterForce->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    navLayout->addWidget(m_btnSideFace);
    navLayout->addWidget(m_btnMeasurePoint);
    navLayout->addWidget(m_btnOuterForce);
    navLayout->addStretch();
    ui->contentLayout->insertWidget(2, navRow);
    connect(m_btnSideFace, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("GeoStressRegressionSideFace")); });
    connect(m_btnMeasurePoint, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("GeoStressRegressionMeasurePoint")); });
    connect(m_btnOuterForce, &QPushButton::clicked, this,
            [this]() { emit navigateToChildRequested(QStringLiteral("GeoStressRegressionOuterForce")); });

    connect(ui->calcModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this]{updateModeUi();emit calculationModeChanged();});
    updateModeUi();

    connect(ui->btnCompute, &QPushButton::clicked, this, &GeoStressRegressionWidget::onComputeClicked);
}

GeoStressRegressionWidget::~GeoStressRegressionWidget()
{
    delete ui;
}

void GeoStressRegressionWidget::beforeLoad()
{
    updateModeUi();
}

void GeoStressRegressionWidget::updateModeUi()
{
    const bool gravity = calculationModeCode() == 0;
    ui->factorEdit->setEnabled(!gravity);
    ui->label6->setEnabled(!gravity);
    ui->lambdaEdit->setEnabled(gravity);
    ui->label11->setEnabled(gravity);
    m_modeHint->setText(gravity
        ? QStringLiteral("侧立面和实测地应力点在此模式下不参与计算；可使用侧压力系数与“外面力”修正自重应力场。")
        : QStringLiteral("使用侧立面、地表边界（FAROOF）和实测地应力点建立回归应力场；附加外面力（FTLOAD）在回归模式下不生效。"));
    if (m_btnSideFace)
        m_btnSideFace->setVisible(!gravity);
    if (m_btnMeasurePoint)
        m_btnMeasurePoint->setVisible(!gravity);
    if (m_btnOuterForce)
    {
        m_btnOuterForce->setVisible(true);
        m_btnOuterForce->setText(gravity ? QStringLiteral("设置外面力 →")
                                         : QStringLiteral("设置地表边界 →"));
    }
}

void GeoStressRegressionWidget::beforeUnload()
{
}

bool GeoStressRegressionWidget::validateInputs(QString* errorMessage) const
{
    auto fail = [errorMessage](const QString& msg) {
        if (errorMessage)
            *errorMessage = msg;
        return false;
    };
    if (calculationModeCode() != 0)
    {
        bool ok = false;
        const double factor = ui->factorEdit->text().trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(factor))
            return fail(QStringLiteral("回归系数/比例因子必须为有效有限数值。"));
    }
    else
    {
        bool ok = false;
        const double lambda = ui->lambdaEdit->text().trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(lambda))
            return fail(QStringLiteral("侧压力系数必须为有效有限数值。"));
    }
    return true;
}

int GeoStressRegressionWidget::calculationModeCode() const
{
    return ui->calcModeCombo->currentIndex();
}

bool GeoStressRegressionWidget::exportIGEOSDatFile(const ExportPayload& payload) const
{
    if (!payload.roofFileReady)
        return false;

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir wd(SolverFilePaths::outputRoot(projectDir));
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(wd.absolutePath()) || !QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(wd.filePath("IGEOS.DAT"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream os(&file);
    os.setEncoding(QStringConverter::System);
    const QString inputPath = ensureTrailingSep(inputDir.absolutePath());
    const int ndim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const bool is2D = (ndim == 2);

    QFile imidFile(wd.filePath("IMID_GEOS.DAT"));
    if (!imidFile.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    QTextStream imidOs(&imidFile);
    imidOs.setEncoding(QStringConverter::System);
    imidOs << (is2D ? "  2\n" : "  3\n");
    imidOs << (is2D ? "  2\n" : "  3\n");
    imidOs << (is2D ? "  0\n" : "  1\n");
    imidOs << (is2D ? "   2.00000\n" : "   0.00000\n");
    imidOs << "'" << inputPath << "'\n";

    os << "'" << inputPath << "'       1\n";
    os << "'" << kRoofFileName << "'       2\n";
    os << "'" << payload.sideFaceFiles.value(0, "FA_SIDE1.DAT") << "'       3\n";
    os << "'" << payload.sideFaceFiles.value(1, "FA_SIDE2.DAT") << "'       4\n";
    os << "'" << payload.sideFaceFiles.value(2, "FA_SIDE3.DAT") << "'       5\n";
    os << "'" << payload.sideFaceFiles.value(3, "FA_SIDE4.DAT") << "'       6\n";
    os << "'" << (calculationModeCode() == 0 ? QStringLiteral("1") : ui->factorEdit->text().trimmed()) << "'       7\n";
    os << "'" << QString::number(ui->calcModeCombo->currentIndex()) << "'       8\n";
    os << "'" << ui->reservedEdit->text().trimmed() << "'       9\n";
    os << "'" << (payload.forceFile.isEmpty() ? kForceFileName : payload.forceFile) << "'      10\n";

    // SOLVER GEOSIIWL (CAE07.f90:7372-7384) reads FTLOAD.DAT exclusively when
    // ICHOICE == 0 && ITAG_FT == 1 (for ICHOICE > 0 it unconditionally forces NFT = 0).
    const int calcMode = ui->calcModeCombo->currentIndex();
    const int forceEnabled =
        (calcMode == 0 && payload.forceEnabled != 0) ? 1 : 0;
    os << "'" << QString::number(forceEnabled) << "'      11\n";
    os << "'" << (calcMode == 0 ? ui->lambdaEdit->text().trimmed() : QStringLiteral("0.00000")) << "'      12\n";

    os << "   0     NCHANGE\n";
    os << QString("%1    NUM_GEO\n").arg(payload.measureRows.size());
    if (is2D)
    {
        os << "XP          YP          SGX         SGY         TXY         II\n";
        for (const auto& row : payload.measureRows)
        {
            os << row.x << "   " << row.y << "   " << row.sgx << "   " << row.sgy << "   "
               << row.txy << "   " << row.ii << "\n";
        }
    }
    else
    {
        os << "XP          YP          ZP          SGX         SGY         SGZ         TXY         TYZ         TZX         II\n";
        for (const auto& row : payload.measureRows)
        {
            os << row.x << "   " << row.y << "   " << row.z << "   " << row.sgx << "   "
               << row.sgy << "   " << row.sgz << "   " << row.txy << "   " << row.tyz
               << "   " << row.tzx << "   " << row.ii << "\n";
        }
    }

    os << QString("%1    NFA_GEO\n").arg(payload.faceRows.size());
    os << "IDIR       HEIGHT      GAMA          PGROUT  II\n";
    for (const auto& row : payload.faceRows)
    {
        os << row.idir << "   " << row.height << "   " << row.gama << "   " << row.pgrout << "   " << row.ii << "\n";
    }

    return true;
}

QJsonObject GeoStressRegressionWidget::saveJson()
{
    QJsonObject obj;
    obj["roof"] = kRoofFileName;
    obj["factor"] = ui->factorEdit->text().trimmed();
    obj["calc_mode"] = ui->calcModeCombo->currentIndex();
    obj["reserved"] = ui->reservedEdit->text().trimmed();
    obj["lambda"] = ui->lambdaEdit->text().trimmed();

    return obj;
}

void GeoStressRegressionWidget::loadJson(const QJsonObject& obj)
{
    ui->factorEdit->setText(obj.value("factor").toString(ui->factorEdit->text()));
    ui->calcModeCombo->setCurrentIndex(obj.value("calc_mode").toInt(ui->calcModeCombo->currentIndex()));
    ui->reservedEdit->setText(obj.value("reserved").toString(ui->reservedEdit->text()));
    ui->lambdaEdit->setText(obj.value("lambda").toString(ui->lambdaEdit->text()));
    updateModeUi();

    // 兼容旧工程：measure_rows/face_rows 由子节点替代，因此不再在主页面恢复。
}

void GeoStressRegressionWidget::onComputeClicked()
{
    if (ui->btnCompute->property("computing").toBool())
    {
        emit stopRequested();
        return;
    }

    emit computeRequested();
}

void GeoStressRegressionWidget::setComputing(bool computing)
{
    ui->btnCompute->setProperty("computing", computing);
    ui->btnCompute->setText(computing ? QStringLiteral("停止计算")
                                      : QStringLiteral("开始计算"));
}

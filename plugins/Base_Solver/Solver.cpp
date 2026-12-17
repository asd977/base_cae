#include "Solver.h"

#include <ContextMenuHub.h>
#include <EventManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <SolverFilePaths.h>
#include <ServiceRegistry.h>
#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <services/OutputService.h>
#include <services/PhysicalFieldService.h>
#include <services/ProjectManagerService.h>
#include <services/VisualWidgetService.h>

#include <QDir>
#include <QDirIterator>
#include <QBrush>
#include <QColor>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QInputDialog>
#include <QLineEdit>
#include <QLoggingCategory>
#include <QMap>
#include <QMessageBox>
#include <QMenu>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QStringConverter>
#include <QTextStream>
#include <QTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QUuid>
#include <QVariant>
#include <QWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

#include <vtkActor.h>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkExtractCells.h>
#include <vtkGeometryFilter.h>
#include <vtkIdList.h>
#include <vtkMapper.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkSmartPointer.h>
#include <vtkStaticCellLocator.h>
#include <vtkUnstructuredGrid.h>

#include "FillStorageCyclePage.h"
#include "CaveExcavationBodyPage.h"
#include "CaveCraneBeamAreaPage.h"
#include "CaveBlockPlanePage.h"
#include "CaveBlockStabilityWidget.h"
#include "CaveExcavationWidget.h"
#include "CaveSupportComputationPage.h"
#include "CaveExcavationProtocol.h"
#include "ExteriorBoundaryHelper.h"
#include "ThermalLoadProtocol.h"
#include "CaveReinforcementFieldPage.h"
#include "SeepageBoundaryPage.h"
#include "SeepageWidget.h"
#include "StressBoundaryPage.h"
#include "DamAnalysisWidget.h"
#include "DamDynamicAnalysisPage.h"
#include "GeneralStaticWidget.h"
#include "GeoStressRegressionWidget.h"
#include "GeoStressMeasurePointPage.h"
#include "GeoStressOuterForcePage.h"
#include "GeoStressSideFacePage.h"
#include "SlopeExcavationSettings.h"
#include "SlopeStabilityWidget.h"
#include "SlopeStandardMethodDialog.h"
#include "SolverSettingWidget.h"
#include "SolverDirectoryProtocol.h"
#include "SolverLogFormatter.h"
#include "SolverMeshProtocol.h"
#include "QuietBoundaryPage.h"
#include "../../solver/SolverErrorLog.h"

Q_LOGGING_CATEGORY(caeSolverLog, "cae.solver")

namespace
{
QJsonObject restoreQuietBoundaryState(QJsonObject object)
{
    QJsonArray children;auto state=object["state"].toObject();
    for(const auto& entry:object["children"].toArray())
    {
        const auto child=entry.toObject();
        if(child["type"].toString()=="QuietBoundary")
        {
            const auto boundary=child["state"].toObject();
            if(!state.contains("quiet_boundary_enabled")&&boundary.contains("enabled"))
                state["quiet_boundary_enabled"]=boundary["enabled"];
            state["quiet_boundary_selection"]=boundary["selection"];
        }
        else children.append(restoreQuietBoundaryState(child));
    }
    object["state"]=state;object["children"]=children;return object;
}

bool g_solverBatchSuppressModal = false;

QMessageBox::StandardButton solverWarning(QWidget* parent, const QString& title, const QString& text,
    QMessageBox::StandardButtons buttons=QMessageBox::Ok, QMessageBox::StandardButton defaultButton=QMessageBox::NoButton)
{
    qCWarning(caeSolverLog).noquote()<<title+QStringLiteral(": ")+text;
    if (g_solverBatchSuppressModal)
        return defaultButton != QMessageBox::NoButton ? defaultButton : QMessageBox::Ok;
    return QMessageBox::warning(parent,title,text,buttons,defaultButton);
}

QMessageBox::StandardButton solverInfo(QWidget* parent, const QString& title, const QString& text,
    QMessageBox::StandardButtons buttons=QMessageBox::Ok, QMessageBox::StandardButton defaultButton=QMessageBox::NoButton)
{
    qCInfo(caeSolverLog).noquote()<<title+QStringLiteral(": ")+text;
    if (g_solverBatchSuppressModal)
        return defaultButton != QMessageBox::NoButton ? defaultButton : QMessageBox::Ok;
    return QMessageBox::information(parent,title,text,buttons,defaultButton);
}

void appendSolverRawDiskLog(const QString& workspace, const QString& text,
                            bool ensureTrailingNewline = false)
{
    if (workspace.isEmpty() || text.isEmpty())
        return;
    QFile log(QDir(workspace).filePath(QStringLiteral("求解日志.txt")));
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append))
    {
        qCWarning(caeSolverLog).noquote()
            << QStringLiteral("无法保存求解日志：%1；%2").arg(log.fileName(), log.errorString());
        return;
    }
    log.write(text.toUtf8());
    if (ensureTrailingNewline && !text.endsWith(QLatin1Char('\n')))
        log.write("\n");
}

void printSolverOutput(const QString& workspace, const QString& text)
{
    qInfo().noquote() << (QStringLiteral("__RAW__") + text);
    appendSolverRawDiskLog(workspace, text, true);
}
constexpr int kSolverCustomTitleRole = Qt::UserRole + 104;
constexpr int kSlopeExcavationStageIndexRole = Qt::UserRole + 105;

class SlopeExcavationProxyPage : public BasePage
{
  public:
    SlopeExcavationProxyPage(const QString& pageType, BasePage* target, QWidget* storageHost,
                             const QString& hintText, QWidget* parent = nullptr)
        : BasePage(pageType), m_target(target), m_storageHost(storageHost)
    {
        Q_UNUSED(parent);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        if (!hintText.isEmpty())
        {
            m_hintLabel = new QLabel(hintText, this);
            m_hintLabel->setWordWrap(true);
            m_hintLabel->setProperty("infoBanner", true);
            layout->addWidget(m_hintLabel);
        }
        if (m_target)
        {
            if (auto* parentLayout =
                    m_target->parentWidget() ? m_target->parentWidget()->layout() : nullptr)
                parentLayout->removeWidget(m_target);
            m_target->setParent(this);
            layout->addWidget(m_target, 1);
            m_target->show();
        }
    }

    ~SlopeExcavationProxyPage() override
    {
        detachTarget();
    }

    BasePage* target() const { return m_target; }

    void setHintText(const QString& text)
    {
        if (m_hintLabel)
            m_hintLabel->setText(text);
    }

    void detachTarget()
    {
        if (!m_target)
            return;
        if (m_active)
        {
            m_target->beforeUnload();
            m_active = false;
        }
        if (auto* l = layout())
            l->removeWidget(m_target);
        if (m_storageHost)
        {
            m_target->setParent(m_storageHost);
            m_target->hide();
        }
        else
        {
            m_target->setParent(nullptr);
        }
        m_target = nullptr;
    }

    void beforeLoad() override
    {
        m_active = true;
        if (m_target)
            m_target->beforeLoad();
    }

    void beforeUnload() override
    {
        if (m_target)
            m_target->beforeUnload();
        m_active = false;
    }

    QJsonObject saveJson() override
    {
        return m_target ? m_target->saveJson() : QJsonObject{};
    }

    void loadJson(const QJsonObject& obj) override
    {
        if (m_target)
            m_target->loadJson(obj);
    }

  private:
    QPointer<BasePage> m_target;
    QPointer<QWidget> m_storageHost;
    QLabel* m_hintLabel = nullptr;
    bool m_active = false;
};
constexpr char kLegacyNamedAnalysisWorkspaceRoot[] = u8"计算结果";
constexpr char kLegacyAnalysisWorkspaceRoot[] = ".analysis_runs";
constexpr char kLegacyAnalysisManifestFileName[] = "analysis.json";

void connectSlopeLimitResultForwarder(SlopeStandardAnalysisWidget* page, ProjectNode* analysisNode)
{
    if (!page || !analysisNode)
        return;
    QObject::connect(page, &SlopeStandardAnalysisWidget::resultReady, page,
                     [analysisNode](const QString& jobDirectory, double requiredFactor,
                                    bool horizontalReversed, double horizontalMinimum,
                                    double horizontalMaximum)
                     {
                         QVariantMap data;
                         data.insert(QStringLiteral("analysisUuid"), analysisNode->getUuid());
                         data.insert(QStringLiteral("analysisName"), analysisNode->text(0));
                         data.insert(QStringLiteral("analysisKind"),
                                     QStringLiteral("SlopeLimitEquilibriumAnalysis"));
                         data.insert(QStringLiteral("resultRoot"),
                                     QDir(jobDirectory).absolutePath());
                         data.insert(QStringLiteral("requiredFactor"), requiredFactor);
                         data.insert(QStringLiteral("horizontalReversed"), horizontalReversed);
                         data.insert(QStringLiteral("horizontalMinimum"), horizontalMinimum);
                         data.insert(QStringLiteral("horizontalMaximum"), horizontalMaximum);
                         EventManager::instance().sendEvent(
                             QStringLiteral("slope.limit.equilibrium.result.ready"), data);
                     });
}

void connectSlopeLimitNavigation(SlopeStandardAnalysisWidget* page, ProjectNode* analysisNode)
{
    if (!page || !analysisNode)
        return;

    QObject::connect(page, &SlopeStandardAnalysisWidget::openSectionRequested, page,
                     [analysisNode]()
                     {
                         auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                         if (!pm)
                             return;
                         for (ProjectNode* child : analysisNode->getChildren())
                         {
                             if (child && child->getPage()
                                 && child->getPage()->getPageType()
                                        == QStringLiteral("SlopeLimitEquilibriumSection"))
                             {
                                 analysisNode->setExpanded(true);
                                 pm->setCurrentItem(child);
                                 return;
                             }
                         }
                     });
    QObject::connect(page, &SlopeStandardAnalysisWidget::openAnalysisRequested, page,
                     [analysisNode]()
                     {
                         if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                             pm->setCurrentItem(analysisNode);
                     });
}

int readFirstLineInteger(const QString& filePath, int preferredIndex)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return -1;

    const QString line = QString::fromLocal8Bit(file.readLine()).trimmed();
    const QStringList tokens =
        line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tokens.isEmpty())
        return -1;

    const int index = qBound(0, preferredIndex, int(tokens.size()) - 1);
    bool ok = false;
    const int value = tokens.at(index).toInt(&ok);
    return ok ? value : -1;
}

int seepageFieldNodeCount(const QString& filePath)
{
    const QString name = QFileInfo(filePath).fileName();
    return name.contains(QStringLiteral("IIDISP"), Qt::CaseInsensitive)
               ? readFirstLineInteger(filePath, 1)
               : readFirstLineInteger(filePath, 0);
}

bool waveInputHasSamples(const QString& filePath, QString* detail = nullptr)
{
    QFileInfo info(filePath);
    if (!info.isFile() || info.size() <= 0)
    {
        if (detail)
            *detail = QStringLiteral("文件不存在或为空");
        return false;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        if (detail)
            *detail = QStringLiteral("文件无法读取");
        return false;
    }

    const QString firstLine = QString::fromLocal8Bit(file.readLine()).trimmed();
    const QStringList headerTokens =
        firstLine.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    bool countOk = false;
    const int sampleCount = headerTokens.isEmpty() ? -1 : headerTokens.first().toInt(&countOk);
    if (!countOk || sampleCount <= 0)
    {
        if (detail)
            *detail = countOk ? QStringLiteral("数据点数量为 0")
                              : QStringLiteral("首行缺少有效的数据点数量");
        return false;
    }

    // 求解器示例格式第二行为列标题，随后应恰有 sampleCount 组“时间 + 加速度 + 序号”。
    if (file.atEnd())
    {
        if (detail)
            *detail = QStringLiteral("缺少地震波数据行");
        return false;
    }
    file.readLine();

    double previousTime = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < sampleCount; ++i)
    {
        if (file.atEnd())
        {
            if (detail)
                *detail = QStringLiteral("声明 %1 个数据点，但文件仅包含 %2 个")
                              .arg(sampleCount).arg(i);
            return false;
        }
        const QString line = QString::fromLocal8Bit(file.readLine()).trimmed();
        const QStringList tokens =
            line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (tokens.size() < 2)
        {
            if (detail)
                *detail = QStringLiteral("第 %1 个数据点格式错误").arg(i + 1);
            return false;
        }
        bool timeOk = false;
        bool accelerationOk = false;
        const double time = tokens.at(0).toDouble(&timeOk);
        const double acceleration = tokens.at(1).toDouble(&accelerationOk);
        if (!timeOk || !accelerationOk || !std::isfinite(time)
            || !std::isfinite(acceleration) || time < previousTime)
        {
            if (detail)
                *detail = QStringLiteral("第 %1 个数据点的时间或加速度无效").arg(i + 1);
            return false;
        }
        previousTime = time;
    }
    return true;
}

QString seepageResultDirectory(const QString& workspace, const QString& resultName)
{
    const QString direct = QDir(workspace).filePath(resultName);
    if (QDir(direct).exists())
        return QDir(direct).absolutePath();

    const QString nested =
        QDir(workspace).filePath(QStringLiteral("计算结果/%1").arg(resultName));
    if (QDir(nested).exists())
        return QDir(nested).absolutePath();

    return {};
}

QVector<int> transientResultSteps(const QString& resultDir, bool needHead, bool needBody)
{
    QSet<int> headSteps;
    QSet<int> bodySteps;
    const QRegularExpression headPattern(
        QStringLiteral("^STEP(\\d+)_IIDISP\\.TXT$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression bodyPattern(
        QStringLiteral("^STEP(\\d+)_INBODY\\.TXT$"),
        QRegularExpression::CaseInsensitiveOption);

    const QStringList files = QDir(resultDir).entryList(QDir::Files, QDir::Name);
    for (const QString& name : files)
    {
        QRegularExpressionMatch match = headPattern.match(name);
        if (match.hasMatch())
            headSteps.insert(match.captured(1).toInt());

        match = bodyPattern.match(name);
        if (match.hasMatch())
            bodySteps.insert(match.captured(1).toInt());
    }

    QSet<int> usable;
    if (needHead && needBody)
    {
        usable = headSteps;
        usable.intersect(bodySteps);
    }
    else if (needHead)
    {
        usable = headSteps;
    }
    else if (needBody)
    {
        usable = bodySteps;
    }

    QVector<int> steps;
    steps.reserve(usable.size());
    for (int step : std::as_const(usable))
        steps.push_back(step);
    std::sort(steps.begin(), steps.end());
    return steps;
}

struct TransientTimeInfo
{
    bool valid = false;
    double start = 0.0;
    double increment = 0.0;
    QString unit = QStringLiteral("s");
};

struct WaterLevelCurve
{
    QVector<QPair<double, double>> samples;
};

QString resultDisplayNumber(double value)
{
    const double rounded = std::round(value);
    return std::abs(value - rounded) < 1.0e-9
               ? QString::number(static_cast<qint64>(rounded))
               : QString::number(value, 'g', 12);
}

TransientTimeInfo transientTimeInfo(const QString& resultDir)
{
    QString keyPath;
    for (const QString& name : {QStringLiteral("IKEY.DAT"), QStringLiteral("IKEY.TXT")})
    {
        const QString candidate = QDir(resultDir).filePath(name);
        if (QFileInfo(candidate).isFile())
        {
            keyPath = candidate;
            break;
        }
    }
    QFile file(keyPath);
    if (keyPath.isEmpty() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};

    QTextStream in(&file);
    while (!in.atEnd())
    {
        const QString header = in.readLine().simplified();
        if (!header.contains(QStringLiteral("TSTA"), Qt::CaseInsensitive) ||
            !header.contains(QStringLiteral("DT"), Qt::CaseInsensitive))
            continue;
        const QStringList names = header.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        int startIndex = -1;
        int incrementIndex = -1;
        for (int i = 0; i < names.size(); ++i)
        {
            if (names.at(i).compare(QStringLiteral("TSTA"), Qt::CaseInsensitive) == 0)
                startIndex = i;
            else if (names.at(i).compare(QStringLiteral("DT"), Qt::CaseInsensitive) == 0)
                incrementIndex = i;
        }
        if (startIndex < 0 || incrementIndex < 0)
            continue;
        while (!in.atEnd())
        {
            const QString valuesLine = in.readLine().simplified();
            if (valuesLine.isEmpty())
                continue;
            const QStringList values =
                valuesLine.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (values.size() <= qMax(startIndex, incrementIndex))
                break;
            bool startOk = false;
            bool incrementOk = false;
            const double start = values.at(startIndex).toDouble(&startOk);
            const double increment = values.at(incrementIndex).toDouble(&incrementOk);
            if (!startOk || !incrementOk || !std::isfinite(start) ||
                !std::isfinite(increment) || increment <= 0.0)
                break;
            return {true, start, increment, QStringLiteral("s")};
        }
    }
    return {};
}

QString workspaceInputFile(const QString& workspace, const QString& fileName)
{
    const QStringList inputDirectories = {
        QDir(workspace).filePath(QString::fromUtf8(PublicConstants::kAnalysisInputDirectoryName)),
        QDir(workspace).filePath(QString::fromUtf8(PublicConstants::kProjectInputDirectoryName)),
        QDir(workspace).filePath(QString::fromLatin1(PublicConstants::kLegacyInputDirectoryName))};
    for (const QString& inputDirectory : inputDirectories)
    {
        const QDir dir(inputDirectory);
        const QFileInfoList files = dir.entryInfoList(QDir::Files);
        for (const QFileInfo& info : files)
        {
            if (info.fileName().compare(fileName, Qt::CaseInsensitive) == 0)
                return info.absoluteFilePath();
        }
    }
    return {};
}

WaterLevelCurve waterLevelCurve(const QString& workspace, const QString& fileName)
{
    QFile file(workspaceInputFile(workspace, fileName));
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};

    WaterLevelCurve curve;
    QTextStream in(&file);
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    while (!in.atEnd())
    {
        const QStringList values =
            in.readLine().trimmed().split(whitespace, Qt::SkipEmptyParts);
        if (values.size() < 2)
            continue;
        bool timeOk = false;
        bool levelOk = false;
        const double time = values.at(0).toDouble(&timeOk);
        const double level = values.at(1).toDouble(&levelOk);
        if (timeOk && levelOk && std::isfinite(time) && std::isfinite(level))
            curve.samples.push_back(qMakePair(time, level));
    }
    std::sort(curve.samples.begin(), curve.samples.end(),
              [](const auto& left, const auto& right) { return left.first < right.first; });
    return curve;
}

bool waterLevelAtTime(const WaterLevelCurve& curve, double time, double* level)
{
    if (!level || curve.samples.isEmpty() || !std::isfinite(time))
        return false;
    constexpr double tolerance = 1.0e-9;
    if (time < curve.samples.first().first - tolerance ||
        time > curve.samples.last().first + tolerance)
        return false;
    if (time <= curve.samples.first().first + tolerance)
    {
        *level = curve.samples.first().second;
        return true;
    }
    for (int i = 1; i < curve.samples.size(); ++i)
    {
        const auto& right = curve.samples.at(i);
        if (time > right.first + tolerance)
            continue;
        const auto& left = curve.samples.at(i - 1);
        const double duration = right.first - left.first;
        *level = duration <= tolerance
                     ? right.second
                     : left.second + (right.second - left.second) *
                                           ((time - left.first) / duration);
        return std::isfinite(*level);
    }
    return false;
}

QMap<int, QString> transientResultLabels(const QString& workspace,
                                         const QString& resultDir,
                                         const QVector<int>& steps)
{
    QMap<int, QString> labels;
    const TransientTimeInfo timeInfo = transientTimeInfo(resultDir);
    const WaterLevelCurve upstream =
        waterLevelCurve(workspace, QStringLiteral("HWDROP_UP.DAT"));
    const WaterLevelCurve downstream =
        waterLevelCurve(workspace, QStringLiteral("HWDROP_DW.DAT"));
    for (int step : steps)
    {
        if (step < 0)
            continue;
        if (!timeInfo.valid)
        {
            labels.insert(step, QStringLiteral("计算时刻索引 %1").arg(step));
            continue;
        }
        // SOLVER step index JD = INT(TDT / DT) already represents physical time JD * DT.
        const double time = timeInfo.increment * step;
        QString label = QStringLiteral("计算时刻 %1 %2")
                            .arg(resultDisplayNumber(time), timeInfo.unit);
        QStringList levels;
        double level = 0.0;
        if (waterLevelAtTime(upstream, time, &level))
            levels.push_back(QStringLiteral("上游水位 %1 m").arg(resultDisplayNumber(level)));
        if (waterLevelAtTime(downstream, time, &level))
            levels.push_back(QStringLiteral("下游水位 %1 m").arg(resultDisplayNumber(level)));
        if (!levels.isEmpty())
            label += QStringLiteral("（%1）").arg(levels.join(QStringLiteral("，")));
        labels.insert(step, label);
    }
    return labels;
}

struct SolverRuntimeOptions
{
    bool useGpu = false;
    int deviceCode = 0;
    QString executableRelativePath;
};

SolverRuntimeOptions solverRuntimeOptions()
{
    QSettings settings;
    SolverRuntimeOptions options;
    options.useGpu = settings.value(QStringLiteral("Solver/ComputeDevice"),
                                    QStringLiteral("cpu")).toString().trimmed().toLower()
                     == QStringLiteral("gpu");
    // SOLVER IKEY builders only branch on IDEVICE == 1 (METHOD=8) for GPU;
    // IDEVICE == 2 falls through all branches. Normalize GPU mode to 1.
    Q_UNUSED(settings.value(QStringLiteral("Solver/GpuDeviceMode")));
    const int gpuDeviceMode = 1;
    options.deviceCode = options.useGpu ? gpuDeviceMode : 0;
    options.executableRelativePath = options.useGpu
        ? QStringLiteral("solver/PCCAE_GPU/PCCAE_GPU.exe")
        : QStringLiteral("solver/PCCAE_CPU/PCCAE_CPU.exe");
    return options;
}

QString deployedSolverExecutable(const SolverRuntimeOptions& options)
{
    return QDir::toNativeSeparators(
        QDir(QCoreApplication::applicationDirPath())
            .filePath(options.executableRelativePath));
}

QString deployedCaveBlockExecutable()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    // A0_FEMANALYSIS 是第三方的通用“计算分析”程序，并非块体专用 EXE。
    // 正式部署统一放在 solver/FEMAnalysis 下；保留旧目录作为兼容查找。
    const QStringList candidates = {
        QDir(appDir).filePath(QStringLiteral("solver/FEMAnalysis/A0_FEMANALYSIS.exe")),
        QDir(appDir).filePath(QStringLiteral("solver/BlockStability/A0_FEMANALYSIS.exe")),
        QDir(appDir).filePath(QStringLiteral("solver/A0_FEMANALYSIS/A0_FEMANALYSIS.exe"))
    };
    for (const QString& candidate : candidates)
    {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile())
            return QDir::toNativeSeparators(info.absoluteFilePath());
    }
    return {};
}

QString solverErrorContextFromRunLogs(const QString& workspace,qint64 started)
{
    QString result;qint64 newest=0;
    QDirIterator files(workspace,{"III110.DAT","fort.110"},QDir::Files,QDirIterator::Subdirectories);
    while(files.hasNext())
    {
        QFile file(files.next());const QFileInfo info(file);
        if(info.lastModified().toMSecsSinceEpoch()<started||info.lastModified().toMSecsSinceEpoch()<newest||!file.open(QIODevice::ReadOnly))continue;
        if(file.size()>256*1024)file.seek(file.size()-256*1024);
        const auto error=nativeSolverErrorTail(file.readAll().toStdString());
        if(!error.empty()){result=QString::fromLocal8Bit(error.data(),qsizetype(error.size()));newest=info.lastModified().toMSecsSinceEpoch();}
    }
    return result;
}

bool copyFileReplacing(const QString& sourcePath, const QString& targetPath)
{
    const QFileInfo targetInfo(targetPath);
    if (!QDir().mkpath(targetInfo.absolutePath()))
        return false;
    if (QFileInfo::exists(targetPath) && !QFile::remove(targetPath))
        return false;
    return QFile::copy(sourcePath, targetPath);
}

bool copyDirectoryTree(const QString& sourcePath, const QString& targetPath)
{
    const QDir source(sourcePath);
    if (!source.exists() || !QDir().mkpath(targetPath))
        return false;

    const QFileInfoList entries = source.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& entry : entries)
    {
        const QString target = QDir(targetPath).filePath(entry.fileName());
        if (entry.isDir())
        {
            if (!copyDirectoryTree(entry.absoluteFilePath(), target))
                return false;
        }
        else if (!copyFileReplacing(entry.absoluteFilePath(), target))
        {
            return false;
        }
    }
    return true;
}

bool replaceDirectoryTree(const QString& sourcePath, const QString& targetPath)
{
    QDir target(targetPath);
    if (target.exists() && !target.removeRecursively())
        return false;
    return copyDirectoryTree(sourcePath, targetPath);
}

struct AsciiIntToken
{
    int start = 0;
    int length = 0;
    int value = 0;
};

void scanAsciiIntTokens(const QString& line, QVector<AsciiIntToken>& out, int maxCount = 0)
{
    out.clear();
    const QChar* data = line.constData();
    const int n = line.size();
    int i = 0;
    while (i < n)
    {
        const ushort ch = data[i].unicode();
        if ((ch >= '0' && ch <= '9') ||
            ((ch == '-' || ch == '+') && i + 1 < n && data[i + 1].unicode() >= '0' &&
             data[i + 1].unicode() <= '9'))
        {
            const int start = i;
            bool neg = false;
            if (ch == '-')
            {
                neg = true;
                ++i;
            }
            else if (ch == '+')
            {
                ++i;
            }
            long long val = 0;
            while (i < n && data[i].unicode() >= '0' && data[i].unicode() <= '9')
            {
                val = val * 10 + (data[i].unicode() - '0');
                ++i;
            }
            out.push_back(AsciiIntToken{start, i - start, static_cast<int>(neg ? -val : val)});
            if (maxCount > 0 && out.size() >= maxCount)
                return;
        }
        else
        {
            ++i;
        }
    }
}

QStringList splitLinesFast(const QByteArray& bytes)
{
    QStringList lines = QString::fromLocal8Bit(bytes).split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    for (QString& line : lines)
    {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
    }
    return lines;
}

bool patchIiinElementLayers(const QString& filePath,
                            const QHash<int, int>& layerByElementId,
                            int forcedObjectType = 0,
                            const QHash<int, int>& materialByElementId = {})
{
    if (layerByElementId.isEmpty())
        return false;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    QStringList lines = splitLinesFast(file.readAll());
    file.close();

    if (lines.size() < 2)
        return false;

    QVector<AsciiIntToken> tokens;
    tokens.reserve(32);
    scanAsciiIntTokens(lines.at(0), tokens, 8);
    if (tokens.size() < 4)
        return false;

    const int numnp = tokens.at(0).value;
    const int nelem = tokens.at(2).value;
    const int manod = tokens.at(3).value;

    if (forcedObjectType > 0)
    {
        scanAsciiIntTokens(lines.at(1), tokens, 2);
        if (!tokens.isEmpty())
        {
            QString objLine = lines.at(1);
            const AsciiIntToken& m = tokens.at(0);
            const QString replacement =
                QString::number(forcedObjectType).rightJustified(m.length, QLatin1Char(' '));
            objLine.replace(m.start, m.length, replacement);
            lines[1] = objLine;
        }
    }

    const int firstElemLine = 2 + numnp;
    const int layerTokenIndex = manod + 3;
    if (numnp < 0 || nelem <= 0 || manod <= 0 ||
        lines.size() < firstElemLine + nelem)
        return false;

    int changed = 0;
    for (int i = 0; i < nelem; ++i)
    {
        if ((i & 16383) == 0 && i > 0)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QString& line = lines[firstElemLine + i];
        scanAsciiIntTokens(line, tokens, layerTokenIndex + 1);
        if (tokens.size() <= layerTokenIndex)
            return false;

        const int elementId = tokens.at(0).value;
        const auto layerIt = layerByElementId.constFind(elementId);
        if (layerIt == layerByElementId.constEnd())
            continue;

        // 从后往前替换（先 layer 再 material），避免前段替换改变后续字符偏移。
        auto replaceValue = [&](int index, int value) {
            const AsciiIntToken& match = tokens.at(index);
            if (match.value == value)
                return;
            const QString replacement =
                QString::number(value).rightJustified(match.length, QLatin1Char(' '));
            line.replace(match.start, match.length, replacement);
        };
        replaceValue(layerTokenIndex, layerIt.value());
        if (const auto material = materialByElementId.constFind(elementId);
            material != materialByElementId.constEnd())
            replaceValue(layerTokenIndex - 1, material.value());
        ++changed;
    }

    if (changed != layerByElementId.size())
        return false;
    QSaveFile output(filePath);
    const QByteArray bytes = lines.join(QLatin1Char('\n')).toLocal8Bit();
    return output.open(QIODevice::WriteOnly | QIODevice::Text) &&
           output.write(bytes) == bytes.size() && output.commit();
}

struct DamLayerSummary
{
    int minimumDamLayer = std::numeric_limits<int>::max();
    int maximumDamLayer = std::numeric_limits<int>::min();
    QSet<int> foundationMaterials;
    QSet<int> damMaterials;
    QSet<int> damLayers;
};

bool readDamLayerSummary(const QString& filePath, DamLayerSummary* summary,
                         QString* errorMessage)
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    if (!summary)
        return fail(QStringLiteral("无法检查当前网格的施工分层。"));

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("无法读取当前网格。请重新导入或重新生成网格后重试。"));

    const QStringList lines = splitLinesFast(file.readAll());
    if (lines.size() < 2)
        return fail(QStringLiteral("当前网格数据不完整。请重新导入或重新生成网格后重试。"));

    QVector<AsciiIntToken> tokens;
    tokens.reserve(32);
    scanAsciiIntTokens(lines.at(0), tokens, 8);
    if (tokens.size() < 4)
        return fail(QStringLiteral("当前网格数据无法识别。请重新导入或重新生成网格后重试。"));

    const int nodeCount = tokens.at(0).value;
    const int elementCount = tokens.at(2).value;
    const int maximumNodeCount = tokens.at(3).value;
    const int firstElementLine = 2 + nodeCount;
    const int materialTokenIndex = maximumNodeCount + 2;
    const int layerTokenIndex = maximumNodeCount + 3;
    if (nodeCount < 0 || elementCount <= 0 || maximumNodeCount <= 0 ||
        lines.size() < firstElementLine + elementCount)
    {
        return fail(QStringLiteral("当前网格数据不完整。请重新导入或重新生成网格后重试。"));
    }

    DamLayerSummary parsed;
    for (int i = 0; i < elementCount; ++i)
    {
        scanAsciiIntTokens(lines.at(firstElementLine + i), tokens, layerTokenIndex + 1);
        if (tokens.size() <= layerTokenIndex)
        {
            return fail(QStringLiteral("部分网格区域缺少材料或施工层信息。请重新设置网格分区和施工分层。"));
        }

        const int material = tokens.at(materialTokenIndex).value;
        const int layer = tokens.at(layerTokenIndex).value;
        if (layer <= 0)
        {
            return fail(QStringLiteral("部分网格区域没有有效的施工层。土石坝施工层必须使用正整数。"));
        }

        // 求解器保留材料号 1 作为内部材料，不用它派生坝基和坝体材料集合。
        if (material == 1)
            continue;
        if (layer == 1)
            parsed.foundationMaterials.insert(material);
        else
        {
            parsed.damMaterials.insert(material);
            parsed.damLayers.insert(layer);
            parsed.minimumDamLayer = qMin(parsed.minimumDamLayer, layer);
            parsed.maximumDamLayer = qMax(parsed.maximumDamLayer, layer);
        }
    }

    if (parsed.foundationMaterials.isEmpty())
        return fail(QStringLiteral("网格中没有第 1 层坝基单元。"));
    if (parsed.damMaterials.isEmpty())
        return fail(QStringLiteral("网格中没有层号大于 1 的坝体单元。"));
    if (parsed.minimumDamLayer != 2)
    {
        return fail(QStringLiteral("坝体填筑层必须从第 2 层开始，当前最小坝体层为 %1。")
                        .arg(parsed.minimumDamLayer));
    }
    for (int layer = 2; layer <= parsed.maximumDamLayer; ++layer)
    {
        if (!parsed.damLayers.contains(layer))
        {
            return fail(QStringLiteral("坝体填筑层缺少第 %1 层，请重新设置连续的施工分层。")
                            .arg(layer));
        }
    }

    QList<int> conflictingMaterials;
    for (int material : std::as_const(parsed.foundationMaterials))
    {
        if (parsed.damMaterials.contains(material))
            conflictingMaterials.push_back(material);
    }
    if (!conflictingMaterials.isEmpty())
    {
        std::sort(conflictingMaterials.begin(), conflictingMaterials.end());
        QStringList values;
        for (int material : std::as_const(conflictingMaterials))
            values << QString::number(material);
        return fail(QStringLiteral("材料分区 %1 同时用于坝基和坝体。请为坝基与坝体设置不同的材料分区。")
                        .arg(values.join(QStringLiteral("、"))));
    }

    *summary = parsed;
    return true;
}

bool validateDamFillRanges(const QString& filePath,
                           const QVector<QPair<int, int>>& ranges,
                           QString* errorMessage)
{
    DamLayerSummary summary;
    if (!readDamLayerSummary(filePath, &summary, errorMessage))
        return false;

    for (int i = 0; i < ranges.size(); ++i)
    {
        const int startLayer = ranges.at(i).first;
        const int endLayer = ranges.at(i).second;
        if (startLayer > summary.maximumDamLayer || endLayer > summary.maximumDamLayer)
        {
            if (errorMessage)
            {
                *errorMessage =
                    QStringLiteral("第 %1 个计算工况的施工阶段设置为第 %2 至 %3 层，但网格坝体最大层号为 %4。")
                        .arg(i + 1)
                        .arg(startLayer)
                        .arg(endLayer)
                        .arg(summary.maximumDamLayer);
            }
            return false;
        }
    }
    return true;
}

bool readIiinMaterialNumbers(const QString& filePath, QSet<int>* materials,
                             QString* errorMessage)
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    if (!materials)
        return fail(QStringLiteral("无法检查当前网格的材料分区。"));

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("无法读取当前网格。请重新导入或重新生成网格后重试。"));

    const QStringList lines = splitLinesFast(file.readAll());
    if (lines.size() < 2)
        return fail(QStringLiteral("当前网格数据不完整。请重新导入或重新生成网格后重试。"));

    QVector<AsciiIntToken> tokens;
    tokens.reserve(32);
    scanAsciiIntTokens(lines.at(0), tokens, 8);
    if (tokens.size() < 4)
        return fail(QStringLiteral("当前网格数据无法识别。请重新导入或重新生成网格后重试。"));

    const int nodeCount = tokens.at(0).value;
    const int elementCount = tokens.at(2).value;
    const int maximumNodeCount = tokens.at(3).value;
    const int firstElementLine = 2 + nodeCount;
    const int materialTokenIndex = maximumNodeCount + 2;
    if (nodeCount < 0 || elementCount <= 0 || maximumNodeCount <= 0 ||
        lines.size() < firstElementLine + elementCount)
    {
        return fail(QStringLiteral("当前网格数据不完整。请重新导入或重新生成网格后重试。"));
    }

    QSet<int> parsed;
    for (int i = 0; i < elementCount; ++i)
    {
        scanAsciiIntTokens(lines.at(firstElementLine + i), tokens, materialTokenIndex + 1);
        if (tokens.size() <= materialTokenIndex)
        {
            return fail(QStringLiteral("部分网格区域缺少材料分区信息。请重新设置网格材料分区。"));
        }

        const int material = tokens.at(materialTokenIndex).value;
        if (material < 1 || material > 300)
        {
            return fail(QStringLiteral("部分网格区域使用了无效的材料分区。请重新设置材料分区。"));
        }
        parsed.insert(material);
    }

    *materials = parsed;
    return true;
}

bool readImatValues(const QString& filePath, QVector<QVector<double>>* values,
                    QString* errorMessage)
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    if (!values)
        return fail(QStringLiteral("无法检查当前材料参数。"));

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("无法读取当前材料参数。请检查材料设置后重试。"));

    QTextStream stream(&file);
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    const QStringList header = stream.readLine().split(whitespace, Qt::SkipEmptyParts);
    bool nmatOk = false;
    bool nconOk = false;
    const int materialCount = header.value(0).toInt(&nmatOk);
    const int parameterCount = header.value(1).toInt(&nconOk);
    if (!nmatOk || !nconOk || materialCount <= 0 || materialCount > 300 ||
        materialCount % 10 != 0 || parameterCount <= 0)
    {
        return fail(QStringLiteral("当前材料参数不完整。请检查材料设置后重试。"));
    }

    QVector<QVector<double>> parsed(materialCount,
                                    QVector<double>(parameterCount, 0.0));
    auto nextNonEmptyLine = [&stream]()
    {
        QString line;
        while (!stream.atEnd())
        {
            line = stream.readLine();
            if (!line.trimmed().isEmpty())
                return line;
        }
        return QString();
    };

    const int groupCount = materialCount / 10;
    for (int group = 0; group < groupCount; ++group)
    {
        const QString groupLine = nextNonEmptyLine();
        const QString materialHeaderLine = nextNonEmptyLine();
        if (!groupLine.contains(QStringLiteral("CONMAT"), Qt::CaseInsensitive) ||
            materialHeaderLine.isEmpty())
        {
            return fail(QStringLiteral("当前材料参数不完整。请检查材料设置后重试。"));
        }

        for (int parameter = 0; parameter < parameterCount; ++parameter)
        {
            const QString dataLine = nextNonEmptyLine();
            const QStringList tokens = dataLine.split(whitespace, Qt::SkipEmptyParts);
            if (tokens.size() < 11)
            {
                return fail(QStringLiteral("当前材料参数不完整。请检查材料设置后重试。"));
            }

            bool rowOk = false;
            const int rowNumber = tokens.at(10).toInt(&rowOk);
            if (!rowOk || rowNumber != parameter + 1)
            {
                return fail(QStringLiteral("当前材料参数无法识别。请检查材料设置后重试。"));
            }

            for (int column = 0; column < 10; ++column)
            {
                bool valueOk = false;
                const double value = tokens.at(column).toDouble(&valueOk);
                if (!valueOk)
                {
                    return fail(QStringLiteral("当前材料参数包含无效数值。请检查材料设置后重试。"));
                }
                parsed[group * 10 + column][parameter] = value;
            }
        }
    }

    *values = parsed;
    return true;
}

bool validateSolverMaterials(const QString& iiinPath, const QString& imatPath,
                             QString* errorMessage)
{
    QSet<int> usedMaterials;
    if (!readIiinMaterialNumbers(iiinPath, &usedMaterials, errorMessage))
        return false;

    QVector<QVector<double>> materialValues;
    if (!readImatValues(imatPath, &materialValues, errorMessage))
        return false;

    constexpr double tolerance = 1.0e-4;
    QList<int> sortedMaterials = usedMaterials.values();
    std::sort(sortedMaterials.begin(), sortedMaterials.end());
    QStringList issues;
    for (int material : std::as_const(sortedMaterials))
    {
        if (material > materialValues.size())
        {
            issues << QStringLiteral("材料分区 %1 尚未设置材料参数。")
                          .arg(material);
            continue;
        }

        const QVector<double>& parameters = materialValues.at(material - 1);
        const int configuredModel = qRound(parameters.value(0));
        if (material == 2 && configuredModel != 0)
        {
            issues << QStringLiteral(
                          "材料分区 2 为系统保留分区，不能用于当前材料模型。请将相关单元调整到其他材料分区后重试。");
            continue;
        }

        const int solverModel = material <= 2 ? 0 : configuredModel;
        QString missingParameter;
        if (solverModel == -4 && parameters.value(79) <= tolerance)
            missingParameter = QStringLiteral("动力模型参数 K1");
        else if ((solverModel == -6 || solverModel == -5 || solverModel == -3 ||
                  solverModel == -2 || solverModel == -1) &&
                 parameters.value(68) <= tolerance)
            missingParameter = QStringLiteral("非线性模型参数 K");
        else if (solverModel >= 0 && parameters.value(1) <= tolerance)
            missingParameter = QStringLiteral("弹性模量");

        if (missingParameter.isEmpty())
            continue;

        issues << QStringLiteral("材料分区 %1 缺少%2。")
                      .arg(material)
                      .arg(missingParameter);
    }

    if (issues.isEmpty())
        return true;

    if (errorMessage)
        *errorMessage = issues.join(QLatin1Char('\n')).trimmed();
    return false;
}

QString caveExcavationMaterialError(const QDir& inputDir, vtkUnstructuredGrid* grid,
                                    const QVector<QVector<int>>& elementsByLevel,
                                    const QHash<int, vtkIdType>& cellsByElement,
                                    bool reinforced)
{
    QVector<QVector<double>> materials;
    QString error;
    if (!readImatValues(inputDir.filePath(QStringLiteral("IMAT.DAT")), &materials, &error))
        return error;

    auto* materialIds = grid->GetCellData()->GetArray("MATYPE");
    for (int level = 0; level < elementsByLevel.size(); ++level)
    {
        QSet<int> conflicts;
        for (int elementId : elementsByLevel.at(level))
        {
            const vtkIdType cellId = cellsByElement.value(elementId);
            const int material = materialIds ? int(materialIds->GetTuple1(cellId)) : 2;
            const int rockClass = material > 0 && material <= materials.size()
                ? int(materials.at(material - 1).value(99)) : 0;
            // Staged support removes cells by both layer and excavation material.
            // Ordinary excavation accepts ordinary rock, but handles reborn rock separately.
            if (material == 1 || rockClass == 1 || (reinforced && rockClass != -1))
                conflicts.insert(material);
        }
        if (!conflicts.isEmpty())
        {
            auto sorted = conflicts.values();
            std::sort(sorted.begin(), sorted.end());
            QStringList ids;
            for (int material : sorted)
                ids << QString::number(material);
            return QStringLiteral("第 %1 级开挖的材料分区 %2 与开挖设置冲突。"
                                  "请在材料设置中将待开挖单元设为开挖岩类，"
                                  "或重新选择该级的开挖区域。")
                .arg(level + 1).arg(ids.join(QStringLiteral("、")));
        }
    }
    return {};
}

QString caveCraneBeamMaterialError(const QDir& inputDir,
                                   const QVector<int>& craneMaterials)
{
    if (craneMaterials.isEmpty())
        return {};

    QVector<QVector<double>> materials;
    QString error;
    if (!readImatValues(inputDir.filePath(QStringLiteral("IMAT.DAT")), &materials, &error))
        return error;

    QSet<int> invalid;
    for (int material : craneMaterials)
    {
        const int rockClass = material > 0 && material <= materials.size()
            ? int(materials.at(material - 1).value(99)) : 0;
        // 求解器 DCLIKEY/CAVEIKEY 会将吊车梁材料从 MASET_ZA(1) 中摘出单独控制，
        // 既让初始地应力按母岩计算，又在浇筑阶段保留混凝土自重（避免落入 JMC 容重清零）。
        if (material == 1 || rockClass != 1)
            invalid.insert(material);
    }
    if (invalid.isEmpty())
        return {};

    auto sorted = invalid.values();
    std::sort(sorted.begin(), sorted.end());
    QStringList ids;
    for (int material : sorted)
        ids << QString::number(material);
    return QStringLiteral("吊车梁材料分区 %1 的开挖状态需设为「再生材料（1）」（并指定母岩材料编号），"
                          "否则求解器无法正确处理初始地应力与吊车梁自重。请在材料设置中修改后重试。")
        .arg(ids.join(QStringLiteral("、")));
}

QString caveBoltSupportError(const QDir& inputDir, vtkUnstructuredGrid* grid,
                             const QVector<vtkIdType>& exportedCells,
                             const QHash<vtkIdType, int>& removalLevelByCell,
                             int levelCount)
{
    const QString invalidMapping = QStringLiteral("无法读取本次计算的锚杆与围岩连接。请检查锚杆布置后重试。");
    QFile file(inputDir.filePath(QStringLiteral("INOUSE.DAT")));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return invalidMapping;
    QTextStream in(&file);
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    const auto readFields = [&]() { return in.readLine().split(whitespace, Qt::SkipEmptyParts); };
    // The three lists preceding NEBAR store unused nodes, unused elements and embedded nodes.
    for (int section = 0; section < 3; ++section)
    {
        bool ok = false;
        const int count = readFields().value(0).toInt(&ok);
        if (!ok || count < 0)
            return invalidMapping;
        for (int row = 0; row < count; ++row)
        {
            if (in.readLine().isNull())
                return invalidMapping;
        }
    }

    bool ok = false;
    const int count = readFields().value(0).toInt(&ok);
    if (!ok || count < 0)
        return invalidMapping;
    struct Bolt
    {
        vtkIdType cellId;
        int installLevel;
        int lx;
        std::array<vtkIdType, 2> endpoints;
        std::array<vtkIdType, 2> embeddedHosts;
    };
    QVector<Bolt> bolts;
    QHash<vtkIdType, int> endpointLoss;
    auto* layers = grid->GetCellData()->GetArray("LAYER");
    auto* materialIds = grid->GetCellData()->GetArray("MATYPE");
    auto* elementIds = grid->GetCellData()->GetArray("elem_id");
    const int survives = levelCount + 1;
    const auto lossLevel = [&](vtkIdType cellId) {
        if (cellId < 0 || (materialIds && int(materialIds->GetTuple1(cellId)) == 1))
            return 0;
        return removalLevelByCell.value(cellId, survives);
    };
    for (int row = 0; row < count; ++row)
    {
        const auto fields = readFields();
        const int number = fields.value(0).toInt();
        const vtkIdType cellId = exportedCells.value(number - 1, -1);
        auto* cell = cellId >= 0 ? grid->GetCell(cellId) : nullptr;
        if (fields.size() < 4 || !cell || cell->GetNumberOfPoints() < 2)
            return invalidMapping;
        const int install = layers ? qMax(1, -int(layers->GetTuple1(cellId))) : 1;
        if (install > levelCount || lossLevel(cellId) == 0)
            continue;
        const int lx = fields.at(3).toInt();
        const std::array<vtkIdType, 2> points{cell->GetPointId(0), cell->GetPointId(1)};
        const std::array<vtkIdType, 2> hosts{
            exportedCells.value(fields.at(1).toInt() - 1, -1),
            exportedCells.value(fields.at(2).toInt() - 1, -1)};
        bolts.push_back({cellId, install, lx, points, hosts});
        for (vtkIdType pointId : points)
            endpointLoss.insert(pointId, 0);
    }
    if (bolts.isEmpty())
        return {};

    // Shared rod nodes can use any adjacent solid. An embedded endpoint uses
    // the host already assigned in INOUSE, so no second spatial search is needed.
    for (vtkIdType cellId : exportedCells)
    {
        auto* cell = grid->GetCell(cellId);
        if (!cell || cell->GetCellDimension() == 1)
            continue;
        const int loss = lossLevel(cellId);
        for (vtkIdType i = 0; i < cell->GetNumberOfPoints(); ++i)
        {
            const auto it = endpointLoss.find(cell->GetPointId(i));
            if (it != endpointLoss.end())
                it.value() = qMax(it.value(), loss);
        }
    }
    for (const Bolt& bolt : std::as_const(bolts))
    {
        for (int end = 0; end < 2; ++end)
        {
            const bool isEmbedded =
                (bolt.lx == 4) || (bolt.lx == 2 && end == 0) || (bolt.lx == 3 && end == 1);
            int loss = isEmbedded ? lossLevel(bolt.embeddedHosts[end])
                                  : endpointLoss.value(bolt.endpoints[end]);
            if (loss == 0 && !isEmbedded)
                loss = lossLevel(bolt.embeddedHosts[end]);
            if (loss > levelCount)
                continue;
            const int elementId = elementIds ? int(elementIds->GetTuple1(bolt.cellId))
                                             : int(bolt.cellId + 1);
            return QStringLiteral("第 %1 级计算时，锚杆单元 %2 的第 %3 个端点没有与保留的围岩连接。"
                                  "请检查锚杆端点与开挖范围。")
                .arg(qMax(loss, bolt.installLevel)).arg(elementId).arg(end + 1);
        }
    }
    return {};
}

QString workspaceKey(const QString& uuid)
{
    const QUuid parsed(uuid);
    if (!parsed.isNull())
        return parsed.toString(QUuid::WithoutBraces);

    QString key = uuid.trimmed();
    key.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")), QStringLiteral("_"));
    return key;
}

QString safeWorkspaceName(QString name)
{
    name = name.trimmed();
    name.replace(QRegularExpression(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1F]")),
                 QStringLiteral("_"));
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        name.chop(1);
    if (name.isEmpty())
        name = QStringLiteral("分析");
    if (name.size() > 80)
        name = name.left(80).trimmed();

    static const QRegularExpression reservedName(
        QStringLiteral("^(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\..*)?$"),
        QRegularExpression::CaseInsensitiveOption);
    if (reservedName.match(name).hasMatch())
        name.prepend(QLatin1Char('_'));
    return name;
}

QString workspaceManifestUuid(const QString& workspacePath)
{
    const QDir workspace(workspacePath);
    const QStringList manifestNames = {
        QString::fromUtf8(PublicConstants::kSolverAnalysisManifestFileName),
        QString::fromLatin1(kLegacyAnalysisManifestFileName)};
    for (const QString& manifestName : manifestNames)
    {
        QFile file(workspace.filePath(manifestName));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        if (document.isObject())
            return document.object().value(QStringLiteral("analysisUuid")).toString().trimmed();
    }
    return {};
}

void migrateWorkspaceManifestName(const QString& workspacePath)
{
    const QDir workspace(workspacePath);
    const QString currentPath = workspace.filePath(
        QString::fromUtf8(PublicConstants::kSolverAnalysisManifestFileName));
    const QString legacyPath = workspace.filePath(
        QString::fromLatin1(kLegacyAnalysisManifestFileName));
    if (!QFileInfo::exists(currentPath) && QFileInfo::exists(legacyPath))
        QFile::rename(legacyPath, currentPath);
}

void removeCopiedProjectMetadata(const QString& workspacePath)
{
    const QString manifestName = QString::fromUtf8(
        PublicConstants::kSolverAnalysisManifestFileName);
    const QString legacyManifestName = QString::fromLatin1(
        kLegacyAnalysisManifestFileName);
    const QStringList projectDataPaths = {
        QString::fromUtf8(PublicConstants::kPostProcessingProjectFileName),
        QString::fromUtf8(PublicConstants::kPreProcessingProjectFileName),
        QString::fromUtf8(PublicConstants::kMeshProjectFileName),
        QString::fromUtf8(PublicConstants::kMaterialProjectFileName),
        QString::fromUtf8(PublicConstants::kPhysicalFieldProjectFileName),
        QString::fromUtf8(PublicConstants::kMeshSnapshotFileName),
        QString::fromUtf8(PublicConstants::kMeshMapFileName),
        QString::fromUtf8(PublicConstants::kSolverProjectFileName),
        QString::fromUtf8(PublicConstants::kSurrogateProjectFileName)};
    QSet<QString> projectDataNames;
    for (const QString& path : projectDataPaths)
        projectDataNames.insert(QFileInfo(path).fileName().toCaseFolded());

    const QFileInfoList files = QDir(workspacePath).entryInfoList(QDir::Files);
    for (const QFileInfo& file : files)
    {
        if (file.fileName().compare(manifestName, Qt::CaseInsensitive) == 0 ||
            file.fileName().compare(legacyManifestName, Qt::CaseInsensitive) == 0)
            continue;
        if (file.suffix().compare(QStringLiteral("xml"), Qt::CaseInsensitive) == 0 ||
            projectDataNames.contains(file.fileName().toCaseFolded()))
            QFile::remove(file.absoluteFilePath());
    }
}

QString solverNodeBaseTitle(const QString& kind)
{
    static const QHash<QString, QString> titles = {
        {QStringLiteral("GeneralStaticAnalysis"), QStringLiteral("通用静力分析")},
        {QStringLiteral("BodyForcePage"), QStringLiteral("体积力荷载")},
        {QStringLiteral("PointForcePage"), QStringLiteral("集中力荷载")},
        {QStringLiteral("LinearForcePage"), QStringLiteral("线力荷载")},
        {QStringLiteral("FaceLoadPage"), QStringLiteral("面力荷载")},
        {QStringLiteral("TemperatureLoadPage"), QStringLiteral("变温荷载")},
        {QStringLiteral("BeamLoadPage"), QStringLiteral("梁单元荷载")},
        {QStringLiteral("SeepageAnalysis"), QStringLiteral("渗流分析")},
        {QStringLiteral("DamAnalysis"), QStringLiteral("土石坝分析")},
        {QStringLiteral("SlopeStabilityAnalysis"), QStringLiteral("边坡分析")},
        {QStringLiteral("SlopeExcavationStage"), QStringLiteral("开挖级")},
        {QStringLiteral("SlopeReinforcementField"), QStringLiteral("开挖面加固")},
        {QStringLiteral("SlopeLimitEquilibriumAnalysis"), QStringLiteral("极限平衡")},
        {QStringLiteral("SlopeLimitEquilibriumSection"), QStringLiteral("断面")},
        {QStringLiteral("CaveExcavationAnalysis"), QStringLiteral("洞室开挖工程")},
        {QStringLiteral("CaveBlockStabilityAnalysis"), QStringLiteral("块体稳定分析")},
        {QStringLiteral("FillStorageCycle"), QStringLiteral("填筑蓄水")},
        {QStringLiteral("DamDynamicAnalysis"), QStringLiteral("动力分析")},
        {QStringLiteral("QuietBoundary"), QStringLiteral("粘弹性边界")},
        {QStringLiteral("GeoStressRegression"), QStringLiteral("地应力回归分析")},
        {QStringLiteral("GeoStressRegressionSideFace"), QStringLiteral("侧立面")},
        {QStringLiteral("GeoStressRegressionMeasurePoint"), QStringLiteral("实测地应力点")},
        {QStringLiteral("GeoStressRegressionOuterForce"), QStringLiteral("外面力")},
        {QStringLiteral("CaveSupportComputation"), QStringLiteral("开挖与加固分析")},
        {QStringLiteral("CaveLiningInnerBoundary"), QStringLiteral("衬砌内边界")},
        {QStringLiteral("CaveLiningOuterBoundary"), QStringLiteral("衬砌外边界")},
        {QStringLiteral("CaveCraneBeamArea"), QStringLiteral("吊车梁区域")},
        {QStringLiteral("CaveExcavationBody"), QStringLiteral("开挖体")},
        {QStringLiteral("CaveBlockPlane"), QStringLiteral("滑块面")},
        {QStringLiteral("SeepageNaturalBoundary"), QStringLiteral("天然渗流初始面")}};
    return titles.value(kind);
}

QString solverNodeRelationshipHint(ProjectNode* node)
{
    if (!node)
        return {};

    const QString kind = node->data(0, ProjectNode::RoleKind).toString();
    // 只保留对客户真正有帮助、且仅凭节点名称不容易判断的说明。
    static const QHash<QString, QString> hints = {
        {QStringLiteral("FillStorageCycle"), QStringLiteral("设置本工况的填筑、蓄水、渗流关联、湿化和水位骤降")},
        {QStringLiteral("DamDynamicAnalysis"), QStringLiteral("设置本工况的模态、地震时程、永久沉降及静动材料转换")},
        {QStringLiteral("CaveLiningInnerBoundary"),
         QStringLiteral("衬砌与洞腔接触的内表面")},
        {QStringLiteral("CaveLiningOuterBoundary"),
         QStringLiteral("衬砌与围岩接触的外表面")},
        {QStringLiteral("CaveCraneBeamArea"), QStringLiteral("吊车梁所在实体区域")},
        {QStringLiteral("SeepageNaturalBoundary"), QStringLiteral("初始地下水自由面")},
        {QStringLiteral("DamIceRegion"), QStringLiteral("结冰作用节点")},
        {QStringLiteral("SlopeLimitEquilibriumSection"),
         QStringLiteral("设置计算断面")},
        {QStringLiteral("SlopeExcavationStage"),
         QStringLiteral("拾取本级开挖移除的边坡实体区域")},
        {QStringLiteral("SlopeReinforcementField"),
         QStringLiteral("设置边坡开挖面加固与支护参数")}};
    return hints.value(kind);
}

bool isStaticLoadNodeKind(const QString& kind)
{
    static const QSet<QString> kinds = {
        QStringLiteral("BodyForcePage"),
        QStringLiteral("PointForcePage"),
        QStringLiteral("LinearForcePage"),
        QStringLiteral("FaceLoadPage"),
        QStringLiteral("TemperatureLoadPage"),
        QStringLiteral("BeamLoadPage")};
    return kinds.contains(kind);
}

bool solverNodeUsesAutomaticIndex(const QString& kind)
{
    static const QSet<QString> repeatableKinds = {
        QStringLiteral("GeneralStaticAnalysis"),
        QStringLiteral("BodyForcePage"), QStringLiteral("PointForcePage"),
        QStringLiteral("LinearForcePage"), QStringLiteral("FaceLoadPage"),
        QStringLiteral("TemperatureLoadPage"), QStringLiteral("BeamLoadPage"),
        QStringLiteral("SeepageAnalysis"), QStringLiteral("DamAnalysis"),
        QStringLiteral("SlopeStabilityAnalysis"), QStringLiteral("SlopeLimitEquilibriumAnalysis"),
        QStringLiteral("CaveExcavationAnalysis"),
        QStringLiteral("CaveBlockStabilityAnalysis"),
        QStringLiteral("GeoStressRegressionSideFace"), QStringLiteral("CaveExcavationBody"),
        QStringLiteral("CaveBlockPlane"), QStringLiteral("SeepageNaturalBoundary")};
    return repeatableKinds.contains(kind);
}

bool solverNodeCanRename(const QString& kind)
{
    static const QSet<QString> renamableKinds = {
        QStringLiteral("GeneralStaticAnalysis"),
        QStringLiteral("BodyForcePage"), QStringLiteral("PointForcePage"),
        QStringLiteral("LinearForcePage"), QStringLiteral("FaceLoadPage"),
        QStringLiteral("TemperatureLoadPage"), QStringLiteral("BeamLoadPage"),
        QStringLiteral("SeepageAnalysis"), QStringLiteral("DamAnalysis"),
        QStringLiteral("SlopeStabilityAnalysis"), QStringLiteral("SlopeLimitEquilibriumAnalysis"),
        QStringLiteral("CaveExcavationAnalysis"),
        QStringLiteral("CaveBlockStabilityAnalysis"),
        QStringLiteral("GeoStressRegressionSideFace"), QStringLiteral("CaveExcavationBody"),
        QStringLiteral("CaveBlockPlane"), QStringLiteral("SeepageNaturalBoundary")};
    return renamableKinds.contains(kind);
}

bool solverNodeCanMove(const QString& kind)
{
    static const QSet<QString> movableKinds = {
        QStringLiteral("GeoStressRegressionSideFace"),
        QStringLiteral("SlopeExcavationStage"),
        QStringLiteral("CaveBlockPlane"), QStringLiteral("SeepageNaturalBoundary")};
    return movableKinds.contains(kind);
}

int solverChildOrderRank(ProjectNode* parent, ProjectNode* child)
{
    if (!parent || !child)
        return 1000;

    const QString parentKind = parent->data(0, ProjectNode::RoleKind).toString();
    const QString childKind = child->data(0, ProjectNode::RoleKind).toString();
    const QString pageType = child->getPage() ? child->getPage()->getPageType() : QString();

    if (parentKind == QStringLiteral("GeneralStaticAnalysis"))
    {
        if (childKind == QStringLiteral("BodyForcePage")) return 0;
        if (childKind == QStringLiteral("PointForcePage")) return 10;
        if (childKind == QStringLiteral("LinearForcePage")) return 20;
        if (childKind == QStringLiteral("FaceLoadPage")) return 30;
        if (childKind == QStringLiteral("TemperatureLoadPage")) return 40;
        if (childKind == QStringLiteral("BeamLoadPage")) return 50;
    }

    if (parentKind == QStringLiteral("SlopeStabilityAnalysis"))
    {
        if (childKind == QStringLiteral("GeoStressRegression")) return 0;
        if (childKind == QStringLiteral("SlopeExcavationStage"))
            return 100 + qMax(0, child->data(0, kSlopeExcavationStageIndexRole).toInt());
        if (childKind == QStringLiteral("SlopeReinforcementField")) return 500;
        if (childKind == QStringLiteral("QuietBoundary")) return 600;
    }

    if (childKind == QStringLiteral("QuietBoundary")) return 12;

    if (parentKind == QStringLiteral("SlopeLimitEquilibriumAnalysis"))
    {
        if (childKind == QStringLiteral("SlopeLimitEquilibriumSection")) return 0;
    }
    else if (parentKind == QStringLiteral("DamAnalysis"))
    {
        if (childKind == QStringLiteral("FillStorageCycle")) return 0;
        if (childKind == QStringLiteral("DamDynamicAnalysis")) return 1;
        if (pageType == QStringLiteral("StressBoundaryDamUpstream")) return 9;
        if (pageType == QStringLiteral("StressBoundaryDamBase")) return 10;
        if (childKind == QStringLiteral("DamIceRegion")) return 11;
    }
    else if (parentKind == QStringLiteral("SeepageAnalysis"))
    {
        if (pageType == QStringLiteral("SeepageBoundaryUpstreamWater")) return 0;
        if (pageType == QStringLiteral("SeepageBoundaryDownstreamWater")) return 1;
        if (pageType == QStringLiteral("SeepageBoundaryNaturalSeepage")) return 2;
        if (pageType == QStringLiteral("SeepageBoundaryDrainWell")) return 3;
    }
    else if (parentKind == QStringLiteral("CaveExcavationAnalysis"))
    {
        if (childKind == QStringLiteral("GeoStressRegression")) return 0;
        if (childKind == QStringLiteral("CaveSupportComputation")) return 1;
        if (childKind == QStringLiteral("CaveBlockStabilityAnalysis")) return 2; // 旧工程兼容
    }
    else if (parentKind == QStringLiteral("GeoStressRegression"))
    {
        if (childKind == QStringLiteral("GeoStressRegressionSideFace")) return 0;
        if (childKind == QStringLiteral("GeoStressRegressionMeasurePoint")) return 10;
        if (childKind == QStringLiteral("GeoStressRegressionOuterForce")) return 11;
    }
    else if (parentKind == QStringLiteral("CaveSupportComputation"))
    {
        if (childKind == QStringLiteral("CaveLiningInnerBoundary")) return 0;
        if (childKind == QStringLiteral("CaveLiningOuterBoundary")) return 1;
        if (childKind == QStringLiteral("CaveCraneBeamArea")) return 2;
        if (childKind == QStringLiteral("CaveExcavationBody")) return 10;
    }
    return 100;
}

bool solverNodeHasCustomTitle(ProjectNode* node)
{
    return node && !node->data(0, kSolverCustomTitleRole).toString().trimmed().isEmpty();
}

QString solverNodeConfiguredTitle(ProjectNode* node, const QString& kind)
{
    if (!node)
        return {};
    const QString customTitle = node->data(0, kSolverCustomTitleRole).toString().trimmed();
    return customTitle.isEmpty() ? solverNodeBaseTitle(kind) : customTitle;
}

QString solverNodeDisplayTitle(const QString& title, const QString& kind, int defaultIndex,
                               bool customTitle)
{
    if (customTitle || !solverNodeUsesAutomaticIndex(kind) || defaultIndex <= 1)
        return title;
    return QStringLiteral("%1(%2)").arg(title).arg(defaultIndex);
}

void restoreSolverCustomTitle(ProjectNode* node, const QJsonObject& obj)
{
    if (!node)
        return;
    const QString customTitle = obj.value(QStringLiteral("custom_title")).toString().trimmed();
    if (!customTitle.isEmpty())
        node->setData(0, kSolverCustomTitleRole, customTitle);
}

void saveSolverCustomTitle(QJsonObject& obj, ProjectNode* node)
{
    if (!node)
        return;
    const QString customTitle = node->data(0, kSolverCustomTitleRole).toString().trimmed();
    if (!customTitle.isEmpty())
        obj[QStringLiteral("custom_title")] = customTitle;
}

void setSolverNodeTitle(ProjectNode* node, const QString& title)
{
    if (!node || title.isEmpty())
        return;
    node->setName(title);
    node->setText(0, title);
    if (node->getPage())
    {
        node->getPage()->setDisplayName(title);
        // 计算页需要用工程树节点名称作为用户可见的结果目录名。
        // 用 QObject 动态属性传递，避免把 ProjectNode 依赖扩散进页面数据模型。
        node->getPage()->setProperty("solverNodeTitle", title);
    }
}

QStringList caveIcaveLineKeys()
{
    return {"line_3", "line_5", "line_7", "line_10", "line_11", "line_18", "line_19",
            "line_20", "line_21", "line_22", "line_23", "line_24", "line_25"};
}

bool hasAnyIcaveLineValue(const QJsonObject& obj)
{
    for (const QString& key : caveIcaveLineKeys())
    {
        if (!obj.value(key).toString().trimmed().isEmpty())
            return true;
    }
    return false;
}

bool hasAnyIcaveLineKey(const QJsonObject& obj)
{
    for (const QString& key : caveIcaveLineKeys())
    {
        if (obj.contains(key))
            return true;
    }
    return false;
}
}

Solver::Solver()
{
    ServiceRegistry::instance().registerService<SolverService>(this);
    initAction();
    initTreeMenu();
}

Solver::~Solver()
{
    if (m_solverProcess)
        finishSolverProcess(true);
}

bool Solver::isComputing() const
{
    return m_batchActive || (m_solverProcess && m_solverProcess->state() != QProcess::NotRunning);
}

void Solver::stopActiveComputation()
{
    stopSolverExecutable();
}

void Solver::newProject()
{
    if (m_root)
        closeProject();
    auto* rootPage = new SolverSettingWidget;
    connect(rootPage, &SolverSettingWidget::createGeneralStaticRequested,
            this, &Solver::onGeneralStaticAction);
    connect(rootPage, &SolverSettingWidget::createSeepageRequested,
            this, &Solver::onSeepageAction);
    connect(rootPage, &SolverSettingWidget::createDamRequested,
            this, &Solver::onStressStrainAction);
    connect(rootPage, &SolverSettingWidget::createSlopeRequested,
            this, &Solver::onSlopeStabilityAction);
    connect(rootPage, &SolverSettingWidget::createCaveRequested,
            this, &Solver::onCaveExcavationAction);
    connect(rootPage, &SolverSettingWidget::createBlockRequested,
            this, &Solver::onCaveBlockStabilityAction);
    connect(rootPage, &SolverSettingWidget::batchComputeRequested,
            this, &Solver::onBatchComputeRequested);
    connect(rootPage, &SolverSettingWidget::batchStopRequested,
            this, &Solver::onBatchStopRequested);
    connect(rootPage, &SolverSettingWidget::rootActivated, this,
            [this]()
            {
                if (!m_root)
                    return;
                m_root->setExpanded(true);
                std::function<void(ProjectNode*)> collapseTree =
                    [&collapseTree](ProjectNode* node)
                    {
                        if (!node)
                            return;
                        node->setExpanded(false);
                        for (ProjectNode* child : node->getChildren())
                            collapseTree(child);
                    };
                for (ProjectNode* analysisNode : m_root->getChildren())
                    collapseTree(analysisNode);
            });
    m_root = new ProjectNode("计算分析", QUuid::createUuid().toString(), rootPage);
    setupNodeRole(m_root, "SolverRoot");
    ProjectManagerService* projectManagerService =
        ServiceRegistry::instance().getService<ProjectManagerService>();
    projectManagerService->addTreeItem(m_root);
    refreshRootOverview();
}

bool Solver::saveProject()
{
    if (!m_root)
        return true;

    QJsonObject root;
    root["module"] = "Solver";
    root["root_title"] = "计算分析";
    if (auto* rootPage = m_root->getPage())
        root["state"] = rootPage->saveJson();

    QJsonArray analysisItems;
    for (ProjectNode* analysisNode : m_root->getChildren())
    {
        if (!analysisNode)
            continue;

        QJsonObject analysisObj;
        analysisObj["uuid"] = analysisNode->getUuid();
        analysisObj["title"] = analysisNode->text(0);
        saveSolverCustomTitle(analysisObj, analysisNode);

        if (auto* analysisPage = analysisNode->getPage())
        {
            analysisObj["type"] = analysisPage->getPageType();
            analysisObj["state"] = analysisPage->saveJson();
        }

        QJsonArray boundaryItems;
        for (ProjectNode* child : analysisNode->getChildren())
        {
            if (!child || !child->getPage())
                continue;
            const QString childPageType = child->getPage()->getPageType();
            if (childPageType == QStringLiteral("SlopeExcavationStage")
                || childPageType == QStringLiteral("SlopeReinforcementField"))
                continue;

            // 保存工程只序列化设置；求解器输入文件统一在点击计算后生成，
            // 避免普通保存操作改写或残留计算输入文件。
            QJsonObject childObj;
            childObj["uuid"] = child->getUuid();
            childObj["title"] = child->text(0);
            saveSolverCustomTitle(childObj, child);
            childObj["type"] = child->getPage()->getPageType();
            const QString childKind = child->data(0, ProjectNode::RoleKind).toString();
            if (isStaticLoadNodeKind(childKind))
            {
                if (auto* pf = ServiceRegistry::instance().getService<PhysicalFieldService>())
                    childObj["state"] = pf->serializeLoadNode(child);
            }
            else
            {
                childObj["state"] = child->getPage()->saveJson();
            }
            QJsonArray childItems;
            for (ProjectNode* gc : child->getChildren())
            {
                if (!gc || !gc->getPage())
                    continue;
                QJsonObject gcObj;
                gcObj["uuid"] = gc->getUuid();
                gcObj["title"] = gc->text(0);
                saveSolverCustomTitle(gcObj, gc);
                gcObj["type"] = gc->getPage()->getPageType();
                gcObj["state"] = gc->getPage()->saveJson();
                childItems.append(gcObj);
            }
            childObj["children"] = childItems;
            boundaryItems.append(childObj);
        }
        analysisObj["children"] = boundaryItems;
        analysisItems.append(analysisObj);
    }
    root["items"] = analysisItems;

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QFile file(QDir(projectDir).filePath(PublicConstants::kSolverProjectFileName));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));

    return true;
}

bool Solver::loadProject()
{
    newProject();
    if (!m_root)
        return false;

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QFile file(QDir(projectDir).filePath(PublicConstants::kSolverProjectFileName));
    if (!file.open(QIODevice::ReadOnly))
        return true;

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject rootState = root.value(QStringLiteral("state")).toObject();
    auto* rootSettingsPage = dynamic_cast<SolverSettingWidget*>(m_root->getPage());
    if (rootSettingsPage)
        rootSettingsPage->loadJson(rootState);
    for (const auto& item : root.value("items").toArray())
    {
        const QJsonObject analysisObj = restoreQuietBoundaryState(item.toObject());
        const QJsonObject analysisState = analysisObj.value("state").toObject();
        const QString analysisType = analysisObj.value("type").toString();

        BasePage* analysisPage = nullptr;
        ProjectNode* analysisNode = nullptr;

        if (analysisType == "GeneralStaticAnalysis")
        {
            auto* staticPage = new GeneralStaticWidget();
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("通用静力分析"),
                analysisObj.value("uuid").toString(QUuid::createUuid().toString()), staticPage);
            staticPage->loadJson(analysisState);
            connect(staticPage, &GeneralStaticWidget::computeRequested, this,
                    [this, analysisNode]() { onComputeGeneralStatic(analysisNode); });
            connect(staticPage, &GeneralStaticWidget::addLoadRequested, this,
                    [this, analysisNode](const QString& kind)
                    {
                        addStaticLoadNode(analysisNode, kind, true);
                    });
            connectStopRequest(staticPage);
            analysisPage = staticPage;
        }
        else if (analysisType == "SeepageAnalysis")
        {
            auto* seepagePage = new SeepageWidget();
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("渗流分析"),
                analysisObj.value("uuid").toString(QUuid::createUuid().toString()), seepagePage);
            seepagePage->loadJson(analysisState);
            connect(seepagePage, &SeepageWidget::computeRequested, this,
                    [this, analysisNode]()
                    {
                        onComputeSeepage(analysisNode);
                    });
            connect(seepagePage, &SeepageWidget::requirementsChanged, this,
                    [this, analysisNode]() { syncSeepageConditionalNodes(analysisNode); });
            connect(seepagePage, &SeepageWidget::navigateToBoundaryRequested, this,
                    [this, analysisNode](const QString& pageType)
                    {
                        navigateToChildByPageType(analysisNode, pageType);
                    });
            connectStopRequest(seepagePage);
            analysisPage = seepagePage;
        }
        else if (analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis")
        {
            auto* stressPage = new DamAnalysisWidget();
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("土石坝分析"),
                analysisObj.value("uuid").toString(QUuid::createUuid().toString()), stressPage);
            stressPage->loadJson(analysisState);
            connect(stressPage, &DamAnalysisWidget::computeRequested, this,
                    [this, analysisNode]()
                    {
                        onComputeStressStrain(analysisNode);
                    });
            connect(stressPage, &DamAnalysisWidget::requirementsChanged, this,
                    [this, analysisNode]() { syncDamConditionalNodes(analysisNode); });
            connect(stressPage, &DamAnalysisWidget::navigateToNodeRequested, this,
                    [this, analysisNode](const QString& pageType)
                    {
                        navigateToChildByPageType(analysisNode, pageType);
                    });
            connectDamLayerUpdates(stressPage, analysisNode);
            connectStopRequest(stressPage);
            analysisPage = stressPage;
        }
        else if (analysisType == "SlopeStabilityAnalysis")
        {
            auto* slopePage = new SlopeStabilityWidget();
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("边坡分析"),
                analysisObj.value("uuid").toString(QUuid::createUuid().toString()), slopePage);
            slopePage->loadJson(analysisState);
            connect(slopePage, &SlopeStabilityWidget::computeRequested, this,
                    [this, analysisNode]()
                    {
                        onComputeSlopeStability(analysisNode);
                    });
            connectSlopeExcavationSignals(slopePage, analysisNode);
            connect(slopePage, &SlopeStabilityWidget::navigateToChildRequested, this,
                    [this, analysisNode](const QString& pageType)
                    {
                        navigateToChildByPageType(analysisNode, pageType);
                    });
            connect(slopePage, &SlopeStabilityWidget::limitEquilibriumRequested, this,
                    &Solver::onSpecificationCheckAction);
            connectStopRequest(slopePage);
            analysisPage = slopePage;
        }
        else if (analysisType == "SlopeLimitEquilibriumAnalysis")
        {
            const QString uuid = analysisObj.value("uuid").toString(QUuid::createUuid().toString());
            auto sharedState = std::make_shared<QJsonObject>();
            auto* page = new SlopeStandardAnalysisWidget(
                uuid, QJsonArray(), QString(), QString(), QString(), nullptr, true,
                SlopeStandardAnalysisWidget::PageRole::AnalysisSettings, sharedState);
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("极限平衡"), uuid, page);
            page->loadJson(analysisState);
            connectSlopeLimitResultForwarder(page, analysisNode);
            connectSlopeLimitNavigation(page, analysisNode);
            analysisPage = page;
        }
        else if (analysisType == "CaveExcavationAnalysis")
        {
            auto* cavePage = new CaveExcavationWidget();
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("洞室开挖工程"),
                analysisObj.value("uuid").toString(QUuid::createUuid().toString()), cavePage);
            cavePage->loadJson(analysisState);
            connectCaveOverview(cavePage, analysisNode);
            analysisPage = cavePage;
        }
        else if (analysisType == "CaveBlockStabilityAnalysis")
        {
            auto* blockPage = new CaveBlockStabilityWidget();
            analysisNode = new ProjectNode(
                analysisObj.value("title").toString("块体稳定分析"),
                analysisObj.value("uuid").toString(QUuid::createUuid().toString()), blockPage);
            blockPage->setBlockGroupId(analysisNode->getUuid());
            blockPage->loadJson(analysisState);
            connect(blockPage, &CaveBlockStabilityWidget::computeRequested, this,
                    [this, analysisNode]()
                    {
                        onComputeCaveBlockStability(analysisNode);
                    });
            connectStopRequest(blockPage);
            analysisPage = blockPage;
        }

        if (!analysisNode || !analysisPage)
            continue;

        bool hasFillStorageCycleNode = false;
        bool hasDamDynamicAnalysisNode = false;
        QJsonObject legacyDamDynamicState;
        bool hasSeepageUpstreamBoundaryNode = false;
        bool hasSeepageDownstreamBoundaryNode = false;
        bool hasSeepageNaturalBoundaryNode = false;
        bool hasSeepageDrainWellNode = false;
        bool hasDamUpstreamBoundaryNode = false;
        bool hasDamBaseBoundaryNode = false;
        bool hasDamIceRegionNode = false;
        bool hasGeoStressRegressionNode = false;
        bool hasCaveSupportComputationNode = false;
        QJsonObject legacyCaveReinforcementState;
        QVector<QJsonObject> legacySlopeCaseStates;
        QStringList legacySlopeCaseTitles;
        for (const auto& childV : analysisObj.value("children").toArray())
        {
            const QJsonObject childObj = childV.toObject();
            const QString type = childObj.value("type").toString();

            // 旧工程可能把“围岩等效加固”保存为独立树节点。新版将它并入
            // “开挖与加固分析”页面，只迁移状态，不再恢复独立节点。
            if (type == QStringLiteral("CaveReinforcementField"))
            {
                legacyCaveReinforcementState = childObj.value("state").toObject();
                continue;
            }

            if (isStaticLoadNodeKind(type))
            {
                if (auto* pf = ServiceRegistry::instance().getService<PhysicalFieldService>())
                {
                    const QString childUuid =
                        childObj.value("uuid").toString(QUuid::createUuid().toString());
                    const QString childTitle =
                        childObj.value("title").toString(solverNodeBaseTitle(type));
                    if (ProjectNode* loadNode = pf->createStaticLoadNode(type, childTitle, childUuid))
                    {
                        setupNodeRole(loadNode, type);
                        restoreSolverCustomTitle(loadNode, childObj);
                        pf->deserializeLoadNode(loadNode, childObj.value("state").toObject());
                        analysisNode->addChild(loadNode);
                    }
                }
                continue;
            }

            BasePage* page = nullptr;
            if (type == "SeepageBoundaryUpstreamWater")
            {
                page = new SeepageBoundaryPage(type, "上游渗流边界", "JD_UPSEEP.DAT");
                hasSeepageUpstreamBoundaryNode = true;
            }
            else if (type == "SeepageBoundaryDownstreamWater")
            {
                page = new SeepageBoundaryPage(type, "下游渗流边界", "JD_DWSEEP.DAT");
                hasSeepageDownstreamBoundaryNode = true;
            }
            else if (type == "SeepageBoundaryNaturalSeepage")
            {
                page = new SeepageBoundaryPage(type, "天然渗流初始面", "JDFREE.DAT");
                hasSeepageNaturalBoundaryNode = true;
            }
            else if (type == "SeepageBoundaryDrainWell")
            {
                page = new SeepageBoundaryPage(type, "排水井区域", "JDJING.DAT", nullptr, true);
                hasSeepageDrainWellNode = true;
            }
            else if (type == "StressBoundaryDamUpstream")
            {
                page = new StressBoundaryPage(type, "上游水压力作用面", "FA_DAMUP.DAT");
                hasDamUpstreamBoundaryNode = true;
            }
            else if (type == "StressBoundaryDamBase")
            {
                page = new StressBoundaryPage(type, "坝基扬压力作用面", "FA_DAMBASE.DAT");
                hasDamBaseBoundaryNode = true;
            }
            else if (type == "DamIceRegion")
            {
                page = new SeepageBoundaryPage(type, "结冰区域", "JMFW.DAT", nullptr, true);
                hasDamIceRegionNode = true;
            }
            else if (type == "FillStorageCycle")
            {
                page = new FillStorageCyclePage();
                hasFillStorageCycleNode = true;
            }
            else if (type == "DamDynamicAnalysis")
            {
                page = new DamDynamicAnalysisPage();
                hasDamDynamicAnalysisNode = true;
            }
            else if (type == "GeoStressRegressionAnalysis")
            {
                page = new GeoStressRegressionWidget();
                hasGeoStressRegressionNode = true;
            }
            else if (type == "GeoStressRegressionSideFace")
            {
                page = new GeoStressSideFacePage();
            }
            else if (type == "GeoStressRegressionMeasurePoint")
            {
                page = new GeoStressMeasurePointPage();
            }
            else if (type == "GeoStressRegressionOuterForce")
            {
                page = new GeoStressOuterForcePage();
            }
            else if (type == "SlopeLimitEquilibriumSection")
            {
                auto* settingsPage = dynamic_cast<SlopeStandardAnalysisWidget*>(analysisNode->getPage());
                if (settingsPage)
                {
                    page = new SlopeStandardAnalysisWidget(
                        analysisNode->getUuid(), QJsonArray(), QString(), QString(), QString(), nullptr, true,
                        SlopeStandardAnalysisWidget::PageRole::SectionEditor, settingsPage->sharedState());
                }
            }
            else if (type == "SlopeLimitEquilibriumCase")
            {
                // v2 兼容：旧版把多个工况放在一个极限平衡父节点下。
                // 新版一个分析节点就是一个工况，因此先收集，循环结束后迁移。
                legacySlopeCaseStates.append(childObj.value("state").toObject());
                legacySlopeCaseTitles.append(childObj.value("title").toString());
                continue;
            }
            else if (type == "CaveSupportComputation")
            {
                page = new CaveSupportComputationPage();
                hasCaveSupportComputationNode = true;
            }
            else if (type == "CaveCraneBeamArea")
            {
                page = new CaveCraneBeamAreaPage();
            }
            else if (type == "CaveExcavationBody")
            {
                auto* bodyPage = new CaveExcavationBodyPage();
                bodyPage->setExcavationLayer(
                    -(countGeoStressChildren(analysisNode, QStringLiteral("CaveExcavationBody"))
                      + 1));
                page = bodyPage;
            }
            else if (type == "CaveBlockStabilityAnalysis")
            {
                page = new CaveBlockStabilityWidget();
            }
            else if (type == "CaveBlockPlane" || type == "CaveBlockPlanePage")
            {
                page = new CaveBlockPlanePage();
            }

            if (!page)
                continue;

            // 边界节点名称描述的是长期稳定的业务对象，而不是当前边界类型。
            // 旧工程中可能保存为“上游水头边界”或“上游定通量边界”，
            // 加载时统一迁移，切换水位/通量后树节点名称不再变化。
            QString childTitle = childObj.value("title").toString("边界");
            if (type == QStringLiteral("SeepageBoundaryUpstreamWater"))
                childTitle = QStringLiteral("上游渗流边界");
            else if (type == QStringLiteral("SeepageBoundaryDownstreamWater"))
                childTitle = QStringLiteral("下游渗流边界");
            else if (type == QStringLiteral("SeepageBoundaryNaturalSeepage"))
                childTitle = QStringLiteral("天然渗流初始面");
            else if (type == QStringLiteral("StressBoundaryDamUpstream"))
                childTitle = QStringLiteral("上游水压力作用面");
            else if (type == QStringLiteral("StressBoundaryDamBase"))
                childTitle = QStringLiteral("坝基扬压力作用面");
            else if (type == QStringLiteral("FillStorageCycle"))
                childTitle = QStringLiteral("填筑蓄水");
            else if (type == QStringLiteral("DamDynamicAnalysis"))
                childTitle = QStringLiteral("动力分析");

            auto* node = new ProjectNode(
                childTitle,
                childObj.value("uuid").toString(QUuid::createUuid().toString()), page);
            if (auto* blockPlanePage = dynamic_cast<CaveBlockPlanePage*>(page))
                blockPlanePage->setBlockGroupId(analysisNode->getUuid());
            if (auto* blockSettingsPage = dynamic_cast<CaveBlockStabilityWidget*>(page))
                blockSettingsPage->setBlockGroupId(node->getUuid());
            if (type == "FillStorageCycle")
                setupNodeRole(node, "FillStorageCycle");
            else if (type == "DamDynamicAnalysis")
                setupNodeRole(node, "DamDynamicAnalysis");
            else if (type == "GeoStressRegressionAnalysis")
                setupNodeRole(node, "GeoStressRegression");
            else if (type == "GeoStressRegressionSideFace")
                setupNodeRole(node, "GeoStressRegressionSideFace");
            else if (type == "GeoStressRegressionMeasurePoint")
                setupNodeRole(node, "GeoStressRegressionMeasurePoint");
            else if (type == "GeoStressRegressionOuterForce")
                setupNodeRole(node, "GeoStressRegressionOuterForce");
            else if (type == "SlopeLimitEquilibriumSection")
                setupNodeRole(node, "SlopeLimitEquilibriumSection");
            else if (type == "CaveSupportComputation")
                setupNodeRole(node, "CaveSupportComputation");
            else if (type == "CaveCraneBeamArea")
                setupNodeRole(node, "CaveCraneBeamArea");
            else if (type == "CaveExcavationBody")
                setupNodeRole(node, "CaveExcavationBody");
            else if (type == "CaveBlockStabilityAnalysis")
                setupNodeRole(node, "CaveBlockStabilityAnalysis");
            else if (type == "CaveBlockPlane" || type == "CaveBlockPlanePage")
                setupNodeRole(node, "CaveBlockPlane");
            else if (type.startsWith("StressBoundary"))
                setupNodeRole(node, "StressBoundary");
            else if (type == QStringLiteral("SeepageBoundaryNaturalSeepage"))
                setupNodeRole(node, "SeepageNaturalBoundary");
            else if (type.startsWith("SeepageBoundary"))
                setupNodeRole(node, "SeepageBoundary");
            else if (type == "DamIceRegion")
                setupNodeRole(node, "DamIceRegion");
            restoreSolverCustomTitle(node, childObj);

            if (auto* geoPage = dynamic_cast<GeoStressRegressionWidget*>(page))
            {
                connect(geoPage, &GeoStressRegressionWidget::calculationModeChanged, this,
                        [this, node]{syncGeoStressConditionalNodes(node);});
                connect(geoPage, &GeoStressRegressionWidget::navigateToChildRequested, this,
                        [this, node](const QString& pageType)
                        {
                            navigateToChildByPageType(node, pageType);
                        });
                connect(geoPage, &GeoStressRegressionWidget::computeRequested, this,
                        [this, node]()
                        {
                            onComputeGeoStressRegression(node);
                        });
            connectStopRequest(geoPage);
            }
            else if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(page))
            {
                connect(supportPage, &CaveSupportComputationPage::computeRequested, this,
                        [this, analysisNode]()
                        {
                            onComputeCaveExcavation(analysisNode);
                        });
                connect(supportPage, &CaveSupportComputationPage::liningEnabledChanged, this,
                        [this, node](bool)
                        {
                            autoDetectEmptyLiningBoundaries(node);
                            syncCaveSupportConditionalNodes(node);
                        });
                connect(supportPage, &CaveSupportComputationPage::craneBeamEnabledChanged, this,
                        [this, node](bool)
                        {
                            syncCaveSupportConditionalNodes(node);
                        });
                connect(supportPage, &CaveSupportComputationPage::navigateToChildRequested, this,
                        [this, node](const QString& pageType)
                        {
                            navigateToChildByPageType(node, pageType);
                        });
                connect(supportPage, &CaveSupportComputationPage::autoCreateStagesFromLayerRequested,
                        this,
                        [this, node]()
                        {
                            autoCreateCaveExcavationStagesFromLayers(node);
                        });
                connectStopRequest(supportPage);
            }
            else if (auto* blockPage = dynamic_cast<CaveBlockStabilityWidget*>(page))
            {
                connect(blockPage, &CaveBlockStabilityWidget::computeRequested, this,
                        [this, node]()
                        {
                            onComputeCaveBlockStability(node);
                        });
            connectStopRequest(blockPage);
            }
            else if (auto* cyclePage = dynamic_cast<FillStorageCyclePage*>(page))
            {
                connect(cyclePage, &FillStorageCyclePage::requirementsChanged, this,
                        [this, analysisNode]() { syncDamConditionalNodes(analysisNode); });
                connect(cyclePage, &FillStorageCyclePage::navigateToBoundaryRequested, this,
                        [this, analysisNode](const QString& pageType)
                        {
                            navigateToChildByPageType(analysisNode, pageType);
                        });
            }
            else if (auto* dynamicPage = dynamic_cast<DamDynamicAnalysisPage*>(page))
            {
                connect(dynamicPage, &DamDynamicAnalysisPage::requirementsChanged, this,
                        [this, analysisNode]() { syncDamConditionalNodes(analysisNode); });
                connect(dynamicPage, &DamDynamicAnalysisPage::modalExtractionOrderChanged, this,
                        [this, analysisNode](int order)
                        {
                            if (auto* damPage =
                                    dynamic_cast<DamAnalysisWidget*>(analysisNode->getPage()))
                                damPage->setModalExtractionOrder(order);
                        });
            }
            QJsonObject childState = childObj.value("state").toObject();
            if (dynamic_cast<FillStorageCyclePage*>(page))
            {
                // 旧版把动力任务和静动材料转换存放在“填筑蓄水/计算工况”页面。
                // 先记录下来，加载结束后迁移到新的“动力分析”兄弟节点。
                QJsonObject legacyState = childState;
                const QJsonArray rootMappings =
                    analysisState.value(QStringLiteral("dynamic_material_table")).toArray();
                if (legacyState.value(QStringLiteral("dynamic_material_table")).toArray().isEmpty()
                    && !rootMappings.isEmpty())
                    legacyState[QStringLiteral("dynamic_material_table")] = rootMappings;
                if (legacyDamDynamicState.isEmpty())
                    legacyDamDynamicState = legacyState;
            }
            page->loadJson(childState);
            if (type == QStringLiteral("SlopeLimitEquilibriumSection"))
            {
                if (auto* sectionPage = dynamic_cast<SlopeStandardAnalysisWidget*>(page))
                    connectSlopeLimitNavigation(sectionPage, analysisNode);
            }
            if (analysisType == "CaveExcavationAnalysis" && type == "CaveSupportComputation"
                && !hasAnyIcaveLineKey(childState) && hasAnyIcaveLineValue(analysisState))
            {
                if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(page))
                    supportPage->loadLegacyCaveJson(analysisState);
            }
            analysisNode->addChild(node);
            if (dynamic_cast<SeepageBoundaryPage*>(page)
                || dynamic_cast<StressBoundaryPage*>(page))
            {
                connectBoundaryStatus(node);
            }
            if (auto* bodyPage = dynamic_cast<CaveExcavationBodyPage*>(page))
            {
                connect(bodyPage, &CaveExcavationBodyPage::excavationLayerChanged, this,
                        [this, analysisNode](int)
                        {
                            syncChildNodeNames(analysisNode);
                            syncCavernExcavationCoverageHints(analysisNode);
                        });
                connect(bodyPage, &CaveExcavationBodyPage::selectionChanged, this,
                        [this, analysisNode]() { syncCavernExcavationCoverageHints(analysisNode); });
            }

            if (type == "GeoStressRegressionAnalysis" || type == "CaveSupportComputation"
                || type == "CaveBlockStabilityAnalysis")
            {
                for (const auto& gcV : childObj.value("children").toArray())
                {
                    const QJsonObject gcObj = gcV.toObject();
                    const QString gcType = gcObj.value("type").toString();
                    if (gcType == QStringLiteral("CaveReinforcementField"))
                    {
                        if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(page))
                            supportPage->loadLegacyReinforcementFieldJson(
                                gcObj.value("state").toObject());
                        continue;
                    }
                    BasePage* gcPage = nullptr;
                    if (gcType == "GeoStressRegressionSideFace")
                        gcPage = new GeoStressSideFacePage();
                    else if (gcType == "GeoStressRegressionMeasurePoint")
                        gcPage = new GeoStressMeasurePointPage();
                    else if (gcType == "GeoStressRegressionOuterForce")
                        gcPage = new GeoStressOuterForcePage();
                    else if (gcType == "CaveLiningInnerBoundary")
                    {
                        auto* liningPage = new StressBoundaryPage(
                            gcType, QStringLiteral("衬砌内边界"),
                            QStringLiteral("IIJX_CHEN.DAT"));
                        bindCaveLiningAutoDetect(node, liningPage, true);
                        gcPage = liningPage;
                    }
                    else if (gcType == "CaveLiningOuterBoundary")
                    {
                        auto* liningPage = new StressBoundaryPage(
                            gcType, QStringLiteral("衬砌外边界"),
                            QStringLiteral("IIJX_WAI.DAT"));
                        bindCaveLiningAutoDetect(node, liningPage, false);
                        gcPage = liningPage;
                    }
                    else if (gcType == "CaveCraneBeamArea")
                    {
                        gcPage = new CaveCraneBeamAreaPage();
                    }
                    else if (gcType == "CaveExcavationBody")
                    {
                        auto* bodyPage = new CaveExcavationBodyPage();
                        // 旧工程没有显式层号时，沿用原有的树顺序生成 -1、-2……；
                        // 新工程的 loadJson 会用保存的 excavation_layer 覆盖该兼容值。
                        bodyPage->setExcavationLayer(
                            -(countGeoStressChildren(node, QStringLiteral("CaveExcavationBody"))
                              + 1));
                        gcPage = bodyPage;
                    }
                    else if (gcType == "CaveBlockPlane" || gcType == "CaveBlockPlanePage")
                        gcPage = new CaveBlockPlanePage();
                    if (!gcPage)
                        continue;

                    auto* gcNode = new ProjectNode(
                        gcObj.value("title").toString("子项"),
                        gcObj.value("uuid").toString(QUuid::createUuid().toString()), gcPage);
                    if (auto* blockPlanePage = dynamic_cast<CaveBlockPlanePage*>(gcPage))
                        blockPlanePage->setBlockGroupId(node->getUuid());
                    if (gcType == "GeoStressRegressionSideFace")
                        setupNodeRole(gcNode, "GeoStressRegressionSideFace");
                    else if (gcType == "GeoStressRegressionMeasurePoint")
                        setupNodeRole(gcNode, "GeoStressRegressionMeasurePoint");
                    else if (gcType == "GeoStressRegressionOuterForce")
                        setupNodeRole(gcNode, "GeoStressRegressionOuterForce");
                    else if (gcType == "CaveLiningInnerBoundary")
                        setupNodeRole(gcNode, "CaveLiningInnerBoundary");
                    else if (gcType == "CaveLiningOuterBoundary")
                        setupNodeRole(gcNode, "CaveLiningOuterBoundary");
                    else if (gcType == "CaveCraneBeamArea")
                        setupNodeRole(gcNode, "CaveCraneBeamArea");
                    else if (gcType == "CaveExcavationBody")
                        setupNodeRole(gcNode, "CaveExcavationBody");
                    else if (gcType == "CaveBlockPlane" || gcType == "CaveBlockPlanePage")
                        setupNodeRole(gcNode, "CaveBlockPlane");
                    restoreSolverCustomTitle(gcNode, gcObj);

                    gcPage->loadJson(gcObj.value("state").toObject());
                    node->addChild(gcNode);
                    if (dynamic_cast<StressBoundaryPage*>(gcPage))
                        connectBoundaryStatus(gcNode);
                    if (auto* bodyPage = dynamic_cast<CaveExcavationBodyPage*>(gcPage))
                    {
                        connect(bodyPage, &CaveExcavationBodyPage::excavationLayerChanged,
                                this, [this, node](int)
                                {
                                    syncChildNodeNames(node);
                                    syncCavernExcavationCoverageHints(node);
                                });
                        connect(bodyPage, &CaveExcavationBodyPage::selectionChanged, this,
                                [this, node]() { syncCavernExcavationCoverageHints(node); });
                    }
                    syncCavernExcavationCoverageHints(node);
                    if (auto* cranePage = dynamic_cast<CaveCraneBeamAreaPage*>(gcPage))
                    {
                        connect(cranePage, &CaveCraneBeamAreaPage::selectionChanged, this,
                                [this, node](int) { syncCaveSupportConditionalNodes(node); });
                    }
                }
            }
        }

        if (analysisType == QStringLiteral("SlopeLimitEquilibriumAnalysis"))
        {
            // v2 -> v3：旧版第一个“工况”提升为当前分析本身，其余工况在
            // 当前分析加入根节点后再迁移成同级的独立分析节点。
            if (!legacySlopeCaseStates.isEmpty())
            {
                if (auto* settingsPage =
                        dynamic_cast<SlopeStandardAnalysisWidget*>(analysisNode->getPage()))
                    settingsPage->loadJson(legacySlopeCaseStates.first());
                const QString firstTitle = legacySlopeCaseTitles.value(0).trimmed();
                if (!firstTitle.isEmpty())
                {
                    analysisNode->setData(0, kSolverCustomTitleRole, firstTitle);
                    setSolverNodeTitle(analysisNode, firstTitle);
                }
            }
            if (!findChildByPageType(analysisNode, QStringLiteral("SlopeLimitEquilibriumSection")))
                addSlopeLimitSectionNode(analysisNode, false);
        }

        if (analysisType == QStringLiteral("CaveExcavationAnalysis")
            && !legacyCaveReinforcementState.isEmpty())
        {
            for (ProjectNode* child : analysisNode->getChildren())
            {
                if (auto* supportPage = child
                        ? dynamic_cast<CaveSupportComputationPage*>(child->getPage()) : nullptr)
                {
                    supportPage->loadLegacyReinforcementFieldJson(
                        legacyCaveReinforcementState);
                    break;
                }
            }
        }

        if (analysisType == QStringLiteral("CaveExcavationAnalysis"))
        {
            if (auto* caveOverview = dynamic_cast<CaveExcavationWidget*>(analysisPage))
                refreshCaveOverview(caveOverview, analysisNode);
        }

        if (analysisType == "SeepageAnalysis")
        {
            auto addMissingBoundary = [this, analysisNode](const QString& title,
                                                           const QString& type,
                                                           const QString& fileName,
                                                           bool removeWhenEmpty)
            {
                auto* page = new SeepageBoundaryPage(type, title, fileName, nullptr,
                                                     removeWhenEmpty);
                auto* node = new ProjectNode(title, QUuid::createUuid().toString(), page);
                setupNodeRole(node,
                              type == QStringLiteral("SeepageBoundaryNaturalSeepage")
                                  ? QStringLiteral("SeepageNaturalBoundary")
                                  : QStringLiteral("SeepageBoundary"));
                analysisNode->addChild(node);
                connectBoundaryStatus(node);
            };
            if (!hasSeepageUpstreamBoundaryNode)
                addMissingBoundary(QStringLiteral("上游渗流边界"),
                                   QStringLiteral("SeepageBoundaryUpstreamWater"),
                                   QStringLiteral("JD_UPSEEP.DAT"), false);
            if (!hasSeepageDownstreamBoundaryNode)
                addMissingBoundary(QStringLiteral("下游渗流边界"),
                                   QStringLiteral("SeepageBoundaryDownstreamWater"),
                                   QStringLiteral("JD_DWSEEP.DAT"), false);
            if (!hasSeepageNaturalBoundaryNode)
                addMissingBoundary(QStringLiteral("天然渗流初始面"),
                                   QStringLiteral("SeepageBoundaryNaturalSeepage"),
                                   QStringLiteral("JDFREE.DAT"), false);
            if (!hasSeepageDrainWellNode)
                addMissingBoundary(QStringLiteral("排水井区域"),
                                   QStringLiteral("SeepageBoundaryDrainWell"),
                                   QStringLiteral("JDJING.DAT"), true);

            auto* seepagePage = dynamic_cast<SeepageWidget*>(analysisNode->getPage());
            SeepageBoundaryPage* upstreamPage = nullptr;
            SeepageBoundaryPage* downstreamPage = nullptr;
            for (ProjectNode* child : analysisNode->getChildren())
            {
                auto* boundary = child
                    ? dynamic_cast<SeepageBoundaryPage*>(child->getPage()) : nullptr;
                if (!boundary)
                    continue;
                if (boundary->getPageType()
                    == QStringLiteral("SeepageBoundaryUpstreamWater"))
                    upstreamPage = boundary;
                else if (boundary->getPageType()
                         == QStringLiteral("SeepageBoundaryDownstreamWater"))
                    downstreamPage = boundary;
            }
            if (seepagePage)
                seepagePage->setBoundaryPages(upstreamPage, downstreamPage);
        }

        if ((analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis") && !hasFillStorageCycleNode)
        {
            addFillStorageCycleNode(analysisNode, false);
        }
        if ((analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis")
            && !hasDamDynamicAnalysisNode)
        {
            addDamDynamicAnalysisNode(analysisNode, false, legacyDamDynamicState);
        }
        if ((analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis")
            && !hasDamUpstreamBoundaryNode)
        {
            auto* page = new StressBoundaryPage("StressBoundaryDamUpstream", "上游水压力作用面",
                                                "FA_DAMUP.DAT");
            auto* node = new ProjectNode("上游水压力作用面", QUuid::createUuid().toString(), page);
            setupNodeRole(node, "StressBoundary");
            analysisNode->addChild(node);
            connectBoundaryStatus(node);
        }
        if ((analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis")
            && !hasDamBaseBoundaryNode)
        {
            auto* page = new StressBoundaryPage("StressBoundaryDamBase", "坝基扬压力作用面",
                                                "FA_DAMBASE.DAT");
            auto* node = new ProjectNode("坝基扬压力作用面", QUuid::createUuid().toString(), page);
            setupNodeRole(node, "StressBoundary");
            analysisNode->addChild(node);
            connectBoundaryStatus(node);
        }
        if ((analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis")
            && !hasDamIceRegionNode)
        {
            auto* page =
                new SeepageBoundaryPage("DamIceRegion", "结冰区域", "JMFW.DAT", nullptr, true);
            auto* node = new ProjectNode("结冰区域", QUuid::createUuid().toString(), page);
            setupNodeRole(node, "DamIceRegion");
            analysisNode->addChild(node);
            connectBoundaryStatus(node);
        }
        if ((analysisType == "CaveExcavationAnalysis")
            && !hasGeoStressRegressionNode)
        {
            addGeoStressRegressionNode(analysisNode, false);
        }
        else if (analysisType == "CaveExcavationAnalysis")
        {
            for (ProjectNode* child : analysisNode->getChildren())
            {
                if (!child || !child->getPage()
                    || child->getPage()->getPageType() != "GeoStressRegressionAnalysis")
                    continue;
                while (countGeoStressChildren(child, "GeoStressRegressionSideFace")
                       < minimumGeoStressSideFaceCount())
                    addGeoStressSideFaceNode(child, false);
                if (countGeoStressChildren(child, "GeoStressRegressionMeasurePoint") == 0)
                    addGeoStressMeasurePointNode(child, false);
                if (countGeoStressChildren(child, "GeoStressRegressionOuterForce") == 0)
                    addGeoStressOuterForceNode(child, false);
                syncGeoStressConditionalNodes(child);
            }
        }


        if (analysisType == "CaveExcavationAnalysis" && !hasCaveSupportComputationNode)
        {
            addCaveSupportComputationNode(analysisNode, false);
        }
        else if (analysisType == "CaveExcavationAnalysis")
        {
            for (ProjectNode* child : analysisNode->getChildren())
            {
                if (!child || !child->getPage()
                    || child->getPage()->getPageType() != "CaveSupportComputation")
                    continue;
                if (countGeoStressChildren(child, "CaveLiningInnerBoundary") == 0)
                    addCaveLiningBoundaryNode(child, true, false);
                if (countGeoStressChildren(child, "CaveLiningOuterBoundary") == 0)
                    addCaveLiningBoundaryNode(child, false, false);
                if (countGeoStressChildren(child, "CaveCraneBeamArea") == 0)
                    addCaveCraneBeamAreaNode(child, false);
                if (countGeoStressChildren(child, "CaveExcavationBody") == 0)
                    addCaveExcavationBodyNode(child, false);

                auto* supportPage =
                    dynamic_cast<CaveSupportComputationPage*>(child->getPage());
                auto* craneNode = findChildByPageType(child, QStringLiteral("CaveCraneBeamArea"));
                auto* cranePage = craneNode
                    ? dynamic_cast<CaveCraneBeamAreaPage*>(craneNode->getPage()) : nullptr;
                if (supportPage && cranePage && cranePage->selectionCount() == 0)
                {
                    const QJsonObject legacyState = supportPage->legacyCraneBeamAreaState();
                    if (!legacyState.isEmpty())
                        cranePage->loadJson(legacyState);
                }
                syncCaveSupportConditionalNodes(child);
            }
        }
        if (analysisType == "CaveBlockStabilityAnalysis"
            && countGeoStressChildren(analysisNode, "CaveBlockPlane") == 0)
            addCaveBlockPlaneNode(analysisNode, false);

        if (analysisType == "GeneralStaticAnalysis")
            setupNodeRole(analysisNode, "GeneralStaticAnalysis");
        else if (analysisType == "StressStrainAnalysis" || analysisType == "DamAnalysis")
            setupNodeRole(analysisNode, "DamAnalysis");
        else if (analysisType == "SeepageAnalysis")
            setupNodeRole(analysisNode, "SeepageAnalysis");
        else if (analysisType == "SlopeStabilityAnalysis")
            setupNodeRole(analysisNode, "SlopeStabilityAnalysis");
        else if (analysisType == "SlopeLimitEquilibriumAnalysis")
            setupNodeRole(analysisNode, "SlopeLimitEquilibriumAnalysis");
        else if (analysisType == "CaveExcavationAnalysis")
            setupNodeRole(analysisNode, "CaveExcavationAnalysis");
        else if (analysisType == "CaveBlockStabilityAnalysis")
            setupNodeRole(analysisNode, "CaveBlockStabilityAnalysis");
        restoreSolverCustomTitle(analysisNode, analysisObj);

        normalizeChildNodeOrder(analysisNode);
        syncDamAnalysisMCase(analysisNode);
        syncChildNodeNames(analysisNode);
        for (ProjectNode* child : analysisNode->getChildren())
            syncChildNodeNames(child);
        m_root->addChild(analysisNode);

        if (analysisType == QStringLiteral("SlopeLimitEquilibriumAnalysis")
            && legacySlopeCaseStates.size() > 1)
        {
            for (int i = 1; i < legacySlopeCaseStates.size(); ++i)
            {
                const QString migratedUuid = QUuid::createUuid().toString();
                auto migratedShared = std::make_shared<QJsonObject>();
                auto* migratedPage = new SlopeStandardAnalysisWidget(
                    migratedUuid, QJsonArray(), QString(), QString(), QString(), nullptr, true,
                    SlopeStandardAnalysisWidget::PageRole::AnalysisSettings, migratedShared);
                migratedPage->loadJson(legacySlopeCaseStates.at(i));
                QString migratedTitle = legacySlopeCaseTitles.value(i).trimmed();
                if (migratedTitle.isEmpty())
                    migratedTitle = QStringLiteral("极限平衡");
                auto* migratedNode = new ProjectNode(migratedTitle, migratedUuid, migratedPage);
                setupNodeRole(migratedNode, QStringLiteral("SlopeLimitEquilibriumAnalysis"));
                if (!legacySlopeCaseTitles.value(i).trimmed().isEmpty())
                    migratedNode->setData(0, kSolverCustomTitleRole, migratedTitle);
                connectSlopeLimitResultForwarder(migratedPage, migratedNode);
                connectSlopeLimitNavigation(migratedPage, migratedNode);
                m_root->addChild(migratedNode);
                addSlopeLimitSectionNode(migratedNode, false);
                migratedNode->setExpanded(false);
            }
        }

        // 迁移旧版本：规范/极限平衡数据曾经寄存在“边坡分析”节点中。
        // v3 不再创建“工况”子节点；每个旧工况直接迁移成一个独立分析节点。
        if (analysisType == QStringLiteral("SlopeStabilityAnalysis")
            && (analysisState.contains(QStringLiteral("standard_method_cases"))
                || !analysisState.value(QStringLiteral("standard_method_dat")).toString().trimmed().isEmpty()))
        {
            QVector<QJsonObject> migratedStates;
            QStringList migratedTitles;
            const QJsonArray legacyCases =
                analysisState.value(QStringLiteral("standard_method_cases")).toArray();
            if (!legacyCases.isEmpty())
            {
                for (const QJsonValue& value : legacyCases)
                {
                    if (!value.isObject())
                        continue;
                    const QJsonObject caseObject = value.toObject();
                    QJsonObject state;
                    state[QStringLiteral("cases")] = QJsonArray{caseObject};
                    state[QStringLiteral("current_case")] =
                        caseObject.value(QStringLiteral("id"));
                    migratedStates.append(state);
                    migratedTitles.append(
                        caseObject.value(QStringLiteral("name")).toString());
                }
            }
            else
            {
                QJsonObject state;
                state[QStringLiteral("legacy_dat")] =
                    analysisState.value(QStringLiteral("standard_method_dat"));
                state[QStringLiteral("last_job")] =
                    analysisState.value(QStringLiteral("standard_method_last_job"));
                migratedStates.append(state);
                migratedTitles.append(QString());
            }

            for (int i = 0; i < migratedStates.size(); ++i)
            {
                const QString leUuid = QUuid::createUuid().toString();
                auto shared = std::make_shared<QJsonObject>();
                auto* lePage = new SlopeStandardAnalysisWidget(
                    leUuid, QJsonArray(), QString(), QString(), QString(), nullptr, true,
                    SlopeStandardAnalysisWidget::PageRole::AnalysisSettings, shared);
                lePage->loadJson(migratedStates.at(i));
                QString title = migratedTitles.value(i).trimmed();
                if (title.isEmpty())
                    title = QStringLiteral("极限平衡");
                auto* leNode = new ProjectNode(title, leUuid, lePage);
                setupNodeRole(leNode, QStringLiteral("SlopeLimitEquilibriumAnalysis"));
                if (!migratedTitles.value(i).trimmed().isEmpty())
                    leNode->setData(0, kSolverCustomTitleRole, title);
                connectSlopeLimitResultForwarder(lePage, leNode);
                connectSlopeLimitNavigation(lePage, leNode);
                m_root->addChild(leNode);
                addSlopeLimitSectionNode(leNode, false);
                leNode->setExpanded(false);
            }
        }

        // 工程打开时只展示计算分析的直接子节点，不递归展开每个分析。
        analysisNode->setExpanded(false);
        syncGeneralStaticLoadSummary(analysisNode);
        syncSeepageConditionalNodes(analysisNode);
        syncDamConditionalNodes(analysisNode);
        syncQuietBoundaryNode(analysisNode);
        syncSlopeExcavationNodes(analysisNode, false);
    }

    // 向后兼容迁移：旧工程保存在顶层“约束与荷载”里的 6 类通用静力荷载，
    // 自动归并到“通用静力分析”节点下，避免旧工程丢失荷载设置。
    if (auto* pf = ServiceRegistry::instance().getService<PhysicalFieldService>())
    {
        const QList<ProjectNode*> legacyLoads = pf->takeLegacyStaticLoadNodes();
        if (!legacyLoads.isEmpty())
        {
            ProjectNode* targetStatic = nullptr;
            for (ProjectNode* child : m_root->getChildren())
            {
                if (child &&
                    child->data(0, ProjectNode::RoleKind).toString() ==
                        QStringLiteral("GeneralStaticAnalysis"))
                {
                    targetStatic = child;
                    break;
                }
            }
            if (!targetStatic)
            {
                auto* staticPage = new GeneralStaticWidget();
                targetStatic = new ProjectNode(
                    QStringLiteral("通用静力分析"), QUuid::createUuid().toString(), staticPage);
                setupNodeRole(targetStatic, QStringLiteral("GeneralStaticAnalysis"));
                connect(staticPage, &GeneralStaticWidget::computeRequested, this,
                        [this, targetStatic]() { onComputeGeneralStatic(targetStatic); });
                connect(staticPage, &GeneralStaticWidget::addLoadRequested, this,
                        [this, targetStatic](const QString& kind)
                        {
                            addStaticLoadNode(targetStatic, kind, true);
                        });
                connectStopRequest(staticPage);
                m_root->addChild(targetStatic);
                targetStatic->setExpanded(false);
            }
            for (ProjectNode* loadNode : legacyLoads)
            {
                if (!loadNode)
                    continue;
                const QString loadKind = loadNode->data(0, ProjectNode::RoleKind).toString();
                setupNodeRole(loadNode, loadKind);
                targetStatic->addChild(loadNode);
            }
            normalizeChildNodeOrder(targetStatic);
            syncChildNodeNames(targetStatic);
            syncGeneralStaticLoadSummary(targetStatic);
        }
    }

    syncAnalysisNodeNames();

    return true;
}

void Solver::closeProject()
{
    clearCaveStageHighlight(false);
    if (m_activeCaveOverviewPage)
        m_activeCaveOverviewPage->hideOverviewTab();
    m_activeCaveOverviewPage = nullptr;
    m_activeCaveOverviewUuid.clear();

    m_batchActive = false;
    g_solverBatchSuppressModal = false;
    m_batchDispatching = false;
    m_batchQueue.clear();
    m_batchCurrentUuid.clear();
    if (m_solverProcess)
        finishSolverProcess(true);
    clearSolverRunDirectory();
    if (!m_root)
        return;

    ProjectNode* root = m_root;
    m_root = nullptr;

    if (auto* parent = dynamic_cast<ProjectNode*>(root->parent()))
        parent->removeChild(root);
    else if (QTreeWidget* tree = root->treeWidget())
    {
        const int index = tree->indexOfTopLevelItem(root);
        if (index >= 0)
            tree->takeTopLevelItem(index);
    }

    deleteNodeRecursively(root);
}

void Solver::initAction()
{
    auto& em = EventManager::instance();

    em.registerHandler(PublicConstants::kActionGeneralStaticKey,
                       [this](const QVariantMap&)
                       {
                           onGeneralStaticAction();
                       });
    em.registerHandler(PublicConstants::kActionPhysicalBodyForce,
                       [this](const QVariantMap&)
                       {
                           addStaticLoadNode(nullptr, QStringLiteral("BodyForcePage"), true);
                       });
    em.registerHandler(PublicConstants::kActionPhysicalConcentratedForce,
                       [this](const QVariantMap&)
                       {
                           addStaticLoadNode(nullptr, QStringLiteral("PointForcePage"), true);
                       });
    em.registerHandler(PublicConstants::kActionPhysicalLinearForce,
                       [this](const QVariantMap&)
                       {
                           addStaticLoadNode(nullptr, QStringLiteral("LinearForcePage"), true);
                       });
    em.registerHandler(PublicConstants::kActionPhysicalSurfaceForce,
                       [this](const QVariantMap&)
                       {
                           addStaticLoadNode(nullptr, QStringLiteral("FaceLoadPage"), true);
                       });
    em.registerHandler(PublicConstants::kActionPhysicalTemperatureLoad,
                       [this](const QVariantMap&)
                       {
                           addStaticLoadNode(nullptr, QStringLiteral("TemperatureLoadPage"), true);
                       });
    em.registerHandler(PublicConstants::kActionPhysicalBeamLoad,
                       [this](const QVariantMap&)
                       {
                           addStaticLoadNode(nullptr, QStringLiteral("BeamLoadPage"), true);
                       });

    em.registerHandler(PublicConstants::kActionSeepageKey,
                       [this](const QVariantMap&)
                       {
                           onSeepageAction();
                       });
    em.registerHandler(PublicConstants::kActionStressStrainKey,
                       [this](const QVariantMap&)
                       {
                           onStressStrainAction();
                       });
    em.registerHandler(PublicConstants::kActionCaveExcavationKey,
                       [this](const QVariantMap&)
                       {
                           onCaveExcavationAction();
                       });
    em.registerHandler(PublicConstants::kActionCaveBlockStabilityKey,
                       [this](const QVariantMap&)
                       {
                           onCaveBlockStabilityAction();
                       });
    em.registerHandler(PublicConstants::kActionSlopeStabilityKey,
                       [this](const QVariantMap&)
                       {
                           onSlopeStabilityAction();
                       });
    em.registerHandler(QStringLiteral("solver.process.stop_request"), this,
                       [this](const QVariantMap&) { stopSolverExecutable(); });
    em.registerHandler(PublicConstants::kActionSpecificationCheckKey,
                       [this](const QVariantMap&)
                       {
                           onSpecificationCheckAction();
                       });
}

void Solver::initTreeMenu()
{
    ContextMenuHub::instance().registerProvider(
        "project_tree.node", this,
        [this](QMenu* menu, const QVariantMap& ctx)
        {
            const QString uuid = ctx.value("uuid").toString();
            const QString kind = ctx.value("kind").toString();
            if (uuid.isEmpty())
                return;

            auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
            auto* menuNode = pm ? pm->findNodeByUuid(uuid) : nullptr;
            if (!menuNode)
                return;

            if (kind == QStringLiteral("SolverRoot"))
            {
                ContextMenuHub::addSeparator(menu);
                ContextMenuHub::addAction(menu, this, "新增通用静力分析",
                                          [this]() { onGeneralStaticAction(); });
                ContextMenuHub::addAction(menu, this, "新增渗流分析",
                                          [this]() { onSeepageAction(); });
                ContextMenuHub::addAction(menu, this, "新增土石坝分析",
                                          [this]() { onStressStrainAction(); });
                ContextMenuHub::addAction(menu, this, "新增边坡分析",
                                          [this]() { onSlopeStabilityAction(); });
                ContextMenuHub::addAction(menu, this, "新增极限平衡",
                                          [this]() { onSpecificationCheckAction(); });
                ContextMenuHub::addAction(menu, this, "新增洞室开挖工程",
                                          [this]() { onCaveExcavationAction(); });
                ContextMenuHub::addAction(menu, this, "新增块体稳定分析",
                                          [this]() { onCaveBlockStabilityAction(); });
                return;
            }

            if (kind == QStringLiteral("GeneralStaticAnalysis"))
            {
                ContextMenuHub::addSeparator(menu);
                const auto addLoadAction = [&](const char* label, const char* loadKind)
                {
                    const QString kindStr = QString::fromLatin1(loadKind);
                    ContextMenuHub::addAction(
                        menu, this, label,
                        [this, uuid, kindStr]()
                        {
                            auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                            auto* analysisNode = pm ? pm->findNodeByUuid(uuid) : nullptr;
                            if (analysisNode)
                                addStaticLoadNode(analysisNode, kindStr, true);
                        });
                };
                addLoadAction("新建体积力荷载", "BodyForcePage");
                addLoadAction("新建集中力荷载", "PointForcePage");
                addLoadAction("新建线力荷载", "LinearForcePage");
                addLoadAction("新建面力荷载", "FaceLoadPage");
                addLoadAction("新建变温荷载", "TemperatureLoadPage");
                addLoadAction("新建梁单元荷载", "BeamLoadPage");
            }
            else if (kind == QStringLiteral("SeepageAnalysis"))
            {
                auto* sp = dynamic_cast<SeepageWidget*>(menuNode->getPage());
                if (sp && sp->effectiveNaturalFreeSurfaceEnabled())
                {
                    ContextMenuHub::addSeparator(menu);
                    ContextMenuHub::addAction(
                        menu, this, "添加天然渗流初始面",
                    [this, uuid]()
                    {
                        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* analysisNode = pm ? pm->findNodeByUuid(uuid) : nullptr;
                        if (analysisNode)
                            addSeepageNaturalBoundaryNode(analysisNode, true);
                    });
                }
            }
            else if (kind == QStringLiteral("SlopeStabilityAnalysis"))
            {
                auto* slopePage = dynamic_cast<SlopeStabilityWidget*>(menuNode->getPage());
                auto* excavation = slopePage ? slopePage->excavationSettings() : nullptr;
                if (excavation && excavation->enabled())
                {
                    ContextMenuHub::addSeparator(menu);
                    ContextMenuHub::addAction(
                        menu, this, "新增开挖级",
                        [this, uuid]()
                        {
                            auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                            auto* analysisNode = pm ? pm->findNodeByUuid(uuid) : nullptr;
                            auto* sp = analysisNode
                                           ? dynamic_cast<SlopeStabilityWidget*>(analysisNode->getPage())
                                           : nullptr;
                            if (sp && sp->excavationSettings())
                            {
                                const int idx = sp->excavationSettings()->addStage();
                                navigateToSlopeExcavationStage(analysisNode, idx);
                            }
                        });
                }
            }
            else if (kind == QStringLiteral("SlopeExcavationStage"))
            {
                ContextMenuHub::addSeparator(menu);
                ContextMenuHub::addAction(
                    menu, this, "新增开挖级",
                    [this, uuid]()
                    {
                        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* stageNode = pm ? pm->findNodeByUuid(uuid) : nullptr;
                        auto* analysisNode =
                            stageNode ? dynamic_cast<ProjectNode*>(stageNode->parent()) : nullptr;
                        auto* sp = analysisNode
                                       ? dynamic_cast<SlopeStabilityWidget*>(analysisNode->getPage())
                                       : nullptr;
                        if (sp && sp->excavationSettings())
                        {
                            const int idx = sp->excavationSettings()->addStage();
                            navigateToSlopeExcavationStage(analysisNode, idx);
                        }
                    });
            }
            else if (kind == QStringLiteral("SlopeLimitEquilibriumAnalysis"))
            {
                ContextMenuHub::addSeparator(menu);
                ContextMenuHub::addAction(
                    menu, this, "复制分析",
                    [this, uuid]()
                    {
                        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* analysisNode = pm ? pm->findNodeByUuid(uuid) : nullptr;
                        if (analysisNode)
                            duplicateSlopeLimitAnalysisNode(analysisNode);
                    });
            }
            else if (kind == QStringLiteral("CaveSupportComputation"))
            {
                ContextMenuHub::addSeparator(menu);
                ContextMenuHub::addAction(
                    menu, this, "新增开挖体",
                    [this, uuid]()
                    {
                        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
                        if (node)
                            addCaveExcavationBodyNode(node, true);
                    });
            }
            else if (kind == QStringLiteral("CaveBlockStabilityAnalysis"))
            {
                ContextMenuHub::addSeparator(menu);
                ContextMenuHub::addAction(
                    menu, this, "新增滑块面",
                    [this, uuid]()
                    {
                        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
                        if (node)
                            addCaveBlockPlaneNode(node, true);
                    });
            }
            else if (kind == QStringLiteral("GeoStressRegression"))
            {
                auto* gp = dynamic_cast<GeoStressRegressionWidget*>(menuNode->getPage());
                if (gp && gp->calculationModeCode() != 0)
                {
                    ContextMenuHub::addSeparator(menu);
                    ContextMenuHub::addAction(
                        menu, this, "新增侧立面",
                    [this, uuid]()
                    {
                        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                        auto* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
                        if (node)
                            addGeoStressSideFaceNode(node, true);
                    });
                }
            }

            if (solverNodeCanMove(kind))
            {
                auto* parent = dynamic_cast<ProjectNode*>(menuNode->parent());
                bool hasPrevious = false;
                bool hasNext = false;
                if (parent)
                {
                    const auto siblings = parent->getChildren();
                    int current = -1;
                    for (int i = 0; i < siblings.size(); ++i)
                    {
                        if (siblings.at(i) == menuNode)
                        {
                            current = i;
                            break;
                        }
                    }
                    for (int i = current - 1; i >= 0; --i)
                    {
                        if (siblings.at(i)->data(0, ProjectNode::RoleKind).toString() == kind)
                        {
                            hasPrevious = true;
                            break;
                        }
                    }
                    for (int i = current + 1; i < siblings.size(); ++i)
                    {
                        if (siblings.at(i)->data(0, ProjectNode::RoleKind).toString() == kind)
                        {
                            hasNext = true;
                            break;
                        }
                    }
                }
                if (hasPrevious || hasNext)
                    ContextMenuHub::addSeparator(menu);
                if (hasPrevious)
                    ContextMenuHub::addAction(menu, this, "上移",
                                              [this, uuid]() { moveNodeByUuid(uuid, -1); });
                if (hasNext)
                    ContextMenuHub::addAction(menu, this, "下移",
                                              [this, uuid]() { moveNodeByUuid(uuid, 1); });
            }

            if (solverNodeCanRename(kind))
            {
                ContextMenuHub::addSeparator(menu);
                ContextMenuHub::addAction(menu, this, "重命名",
                                          [this, uuid]() { renameNodeByUuid(uuid); },
                                          QStringLiteral("rename"));
            }
            if (canDeleteNode(menuNode))
            {
                ContextMenuHub::addAction(menu, this, "删除",
                                          [this, uuid]() { removeNodeByUuid(uuid); },
                                          QStringLiteral("delete"));
            }
        },
        0,
        [](const QVariantMap& ctx) -> bool
        {
            return ctx.value("module").toString() == "Solver";
        });
}

void Solver::deleteNodeRecursively(ProjectNode* node) const
{
    if (!node)
        return;

    const auto children = node->getChildren();
    for (ProjectNode* child : children)
    {
        // QTreeWidgetItem owns its attached children.  Detach each child
        // before deleting it recursively; otherwise deleting the parent below
        // asks Qt to delete the same child a second time and corrupts the heap
        // during project switching.
        node->removeChild(child);
        deleteNodeRecursively(child);
    }

    if (BasePage* page = node->getPage())
    {
        const QString kind = node->data(0, ProjectNode::RoleKind).toString();
        if (isStaticLoadNodeKind(kind))
        {
            const QString domain = page->getPageType();
            const QString nodeUuid = node->getUuid();
            if (!domain.isEmpty() && !nodeUuid.isEmpty())
            {
                PickManager::instance().clearPreviewSelection(domain, nodeUuid, PickMode::Node);
                PickManager::instance().clearPreviewSelection(domain, nodeUuid, PickMode::Edge);
                PickManager::instance().clearPreviewSelection(domain, nodeUuid, PickMode::Face);
                PickManager::instance().clearSelection(domain, nodeUuid, PickMode::Node);
                PickManager::instance().clearSelection(domain, nodeUuid, PickMode::Edge);
                PickManager::instance().clearSelection(domain, nodeUuid, PickMode::Face);
            }
        }
        page->beforeUnload();
        node->setPage(nullptr);
        delete page;
    }

    delete node;
}

void Solver::removeNodeByUuid(const QString& uuid)
{
    if (!m_root || uuid.isEmpty())
        return;
    if (m_batchActive)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止批量计算，再删除计算节点。"));
        return;
    }

    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    ProjectNode* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
    if (!node || node == m_root)
        return;

    if (node->data(0, ProjectNode::RoleModule).toString() != "Solver")
        return;
    if (!canDeleteNode(node))
        return;

    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
    if (!parent)
        return;

    const bool parentWasExpanded = parent->isExpanded();
    const int removedIndex = parent->indexOfChild(node);
    ProjectNode* fallbackSelection = nullptr;
    if (removedIndex >= 0 && removedIndex + 1 < parent->childCount())
        fallbackSelection = dynamic_cast<ProjectNode*>(parent->child(removedIndex + 1));
    else if (removedIndex > 0)
        fallbackSelection = dynamic_cast<ProjectNode*>(parent->child(removedIndex - 1));
    if (!fallbackSelection)
        fallbackSelection = parent;

    const QString removedKind =
        node->data(0, ProjectNode::RoleKind).toString();
    const bool removesAnalysis = parent == m_root;
    const QString workspaceToRemove = removesAnalysis ? analysisWorkspace(node) : QString();

    if (QMessageBox::question(nullptr, QStringLiteral("删除计算项"),
                              removesAnalysis
                                  ? QStringLiteral("确定删除“%1”及其计算结果吗？")
                                        .arg(node->getName())
                                  : QStringLiteral("确定删除“%1”吗？").arg(node->getName()),
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
        return;

    if (removesAnalysis && m_activeAnalysisUuid == node->getUuid())
        finishSolverProcess(true);

    if (removedKind == QStringLiteral("SlopeExcavationStage"))
    {
        auto* slopePage = dynamic_cast<SlopeStabilityWidget*>(parent->getPage());
        if (slopePage && slopePage->excavationSettings())
        {
            const int stageIndex = node->data(0, kSlopeExcavationStageIndexRole).toInt();
            const int targetAfter = qMax(0, stageIndex - 1);
            slopePage->excavationSettings()->removeStage(stageIndex);
            parent->setExpanded(parentWasExpanded);
            navigateToSlopeExcavationStage(parent, targetAfter);
            return;
        }
    }

    parent->removeChild(node);
    deleteNodeRecursively(node);
    if (!workspaceToRemove.isEmpty())
        QDir(workspaceToRemove).removeRecursively();
    syncChildNodeNames(parent);

    if (parent->data(0, ProjectNode::RoleKind).toString() == "DamAnalysis")
    {
        syncDamAnalysisMCase(parent);
        syncDamConditionalNodes(parent);
    }
    if (parent->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("GeneralStaticAnalysis"))
    {
        syncGeneralStaticLoadSummary(parent);
    }
    if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(parent->getPage()))
    {
        int bodyCount = 0;
        for (ProjectNode* c : parent->getChildren())
        {
            if (auto* bodyPage = c ? dynamic_cast<CaveExcavationBodyPage*>(c->getPage()) : nullptr)
            {
                ++bodyCount;
                bodyPage->setExcavationLayer(-bodyCount);
            }
        }
        supportPage->setExcavationLevelCount(qMax(1, bodyCount));
        syncChildNodeNames(parent);
        syncCavernExcavationCoverageHints(parent);
    }
    if (parent == m_root)
        syncAnalysisNodeNames();

    parent->setExpanded(parentWasExpanded);
    if (pm && fallbackSelection)
        pm->setCurrentItem(fallbackSelection);

    // 删除渗流工况后，立即刷新土石坝页面中的关联状态。
    if (removesAnalysis && removedKind == QStringLiteral("SeepageAnalysis"))
    {
        for (ProjectNode* analysis : m_root->getChildren())
        {
            if (analysis &&
                analysis->data(0, ProjectNode::RoleKind).toString()
                    == QStringLiteral("DamAnalysis"))
                syncDamConditionalNodes(analysis);
        }
    }
}

void Solver::renameNodeByUuid(const QString& uuid)
{
    if (!m_root || uuid.isEmpty())
        return;

    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    ProjectNode* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
    if (!node || node == m_root
        || node->data(0, ProjectNode::RoleModule).toString() != QStringLiteral("Solver"))
        return;

    ProjectNode* analysisOwner = topLevelAnalysisNode(node);
    if (m_solverProcess && analysisOwner == node &&
        m_activeAnalysisUuid == analysisOwner->getUuid())
    {
        QMessageBox::information(nullptr, QStringLiteral("计算正在进行"),
                                 QStringLiteral("请在当前计算结束后重命名该分析。"));
        return;
    }

    const QString kind = node->data(0, ProjectNode::RoleKind).toString();
    if (!solverNodeCanRename(kind))
        return;
    const bool automaticIndex = solverNodeUsesAutomaticIndex(kind);
    QString currentTitle = node->data(0, kSolverCustomTitleRole).toString().trimmed();
    if (currentTitle.isEmpty())
        currentTitle = automaticIndex ? solverNodeBaseTitle(kind) : node->text(0);

    bool ok = false;
    QString newTitle = QInputDialog::getText(
        nullptr, QStringLiteral("重命名计算项"), QStringLiteral("请输入新名称："),
        QLineEdit::Normal, currentTitle, &ok);
    if (!ok)
        return;

    newTitle = newTitle.trimmed();
    if (automaticIndex)
    {
        static const QRegularExpression suffixPattern(QStringLiteral("\\s*\\(\\d+\\)\\s*$"));
        newTitle.remove(suffixPattern);
        newTitle = newTitle.trimmed();
    }
    if (newTitle.isEmpty())
    {
        solverWarning(nullptr, QStringLiteral("名称无效"),
                             QStringLiteral("名称不能为空。"));
        return;
    }

    // 极限平衡分析的节点名称会直接作为结果目录名，因此名称本身必须是合法
    // 的文件夹名称。节点名称同时要求在同一级中唯一（下方统一重复检查）。
    if (kind == QStringLiteral("SlopeLimitEquilibriumAnalysis"))
    {
#ifdef Q_OS_WIN
        static const QRegularExpression invalidPathChars(QStringLiteral(R"([<>:"/\\|?*])"));
        if (newTitle.contains(invalidPathChars) || newTitle.endsWith(QLatin1Char('.'))
            || newTitle.endsWith(QLatin1Char(' ')))
        {
            solverWarning(
                nullptr, QStringLiteral("名称无效"),
                QStringLiteral("名称不能包含 \\ / : * ? \" < > |，也不能以空格或句点结尾。"));
            return;
        }
#endif
    }
    if (newTitle == currentTitle && solverNodeHasCustomTitle(node))
        return;

    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
    const QString displayTitle = newTitle;
    if (parent)
    {
        for (ProjectNode* sibling : parent->getChildren())
        {
            if (sibling != node
                && sibling->text(0).compare(displayTitle, Qt::CaseInsensitive) == 0)
            {
                solverWarning(nullptr, QStringLiteral("名称重复"),
                                     QStringLiteral("已存在“%1”，请使用其他名称。")
                                         .arg(displayTitle));
                return;
            }
        }
    }

    node->setData(0, kSolverCustomTitleRole, newTitle);
    if (automaticIndex && parent == m_root)
        syncAnalysisNodeNames();
    else if (automaticIndex && parent)
        syncChildNodeNames(parent);
    else
        setSolverNodeTitle(node, newTitle);

    if (parent == m_root)
        updateAnalysisManifestName(node);
    else if (parent &&
             parent->data(0, ProjectNode::RoleKind).toString() ==
                 QStringLiteral("GeneralStaticAnalysis"))
        syncGeneralStaticLoadSummary(parent);
}

void Solver::moveNodeByUuid(const QString& uuid, int direction)
{
    if (!m_root || uuid.isEmpty() || (direction != -1 && direction != 1))
        return;

    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    auto* node = pm ? pm->findNodeByUuid(uuid) : nullptr;
    if (!node || !solverNodeCanMove(node->data(0, ProjectNode::RoleKind).toString()))
        return;

    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
    if (!parent)
        return;

    const QString kind = node->data(0, ProjectNode::RoleKind).toString();
    if (kind == QStringLiteral("SlopeExcavationStage"))
    {
        auto* slopePage = dynamic_cast<SlopeStabilityWidget*>(parent->getPage());
        if (slopePage && slopePage->excavationSettings())
        {
            const int stageIndex = node->data(0, kSlopeExcavationStageIndexRole).toInt();
            if (slopePage->excavationSettings()->moveStage(stageIndex, direction))
            {
                parent->setExpanded(true);
                navigateToSlopeExcavationStage(parent, stageIndex + direction);
            }
        }
        return;
    }

    QList<QTreeWidgetItem*> items = parent->takeChildren();
    int current = -1;
    for (int i = 0; i < items.size(); ++i)
    {
        if (items.at(i) == node)
        {
            current = i;
            break;
        }
    }

    if (current < 0)
    {
        parent->addChildren(items);
        return;
    }

    int target = -1;
    for (int i = current + direction; i >= 0 && i < items.size(); i += direction)
    {
        auto* sibling = dynamic_cast<ProjectNode*>(items.at(i));
        if (sibling && sibling->data(0, ProjectNode::RoleKind).toString() == kind)
        {
            target = i;
            break;
        }
    }

    if (current >= 0 && target >= 0)
        items.swapItemsAt(current, target);
    parent->addChildren(items);

    if (target < 0)
        return;

    syncChildNodeNames(parent);
    if (parent->data(0, ProjectNode::RoleKind).toString() == QStringLiteral("DamAnalysis"))
    {
        syncDamAnalysisMCase(parent);
        syncDamConditionalNodes(parent);
    }
    parent->setExpanded(true);
    if (pm)
        pm->setCurrentItem(node);
}

void Solver::normalizeChildNodeOrder(ProjectNode* parent) const
{
    if (!parent || parent->childCount() < 2)
        return;

    QList<QTreeWidgetItem*> originalItems;
    originalItems.reserve(parent->childCount());
    for (int i = 0; i < parent->childCount(); ++i)
        originalItems.push_back(parent->child(i));

    QList<QTreeWidgetItem*> sortedItems = originalItems;
    std::stable_sort(sortedItems.begin(), sortedItems.end(),
                     [parent](QTreeWidgetItem* lhs, QTreeWidgetItem* rhs)
                     {
                         return solverChildOrderRank(parent, dynamic_cast<ProjectNode*>(lhs))
                                < solverChildOrderRank(parent, dynamic_cast<ProjectNode*>(rhs));
                     });

    // 顺序没有变化时不要重新挂接节点，否则 Qt 会重置整棵子树的展开状态。
    if (sortedItems == originalItems)
        return;

    QHash<QTreeWidgetItem*, bool> expandedStates;
    auto captureExpandedState = [&](auto&& self, QTreeWidgetItem* item) -> void
    {
        if (!item)
            return;
        expandedStates.insert(item, item->isExpanded());
        for (int i = 0; i < item->childCount(); ++i)
            self(self, item->child(i));
    };
    for (QTreeWidgetItem* item : std::as_const(originalItems))
        captureExpandedState(captureExpandedState, item);

    QTreeWidget* tree = parent->treeWidget();
    QTreeWidgetItem* currentItem = tree ? tree->currentItem() : nullptr;

    parent->takeChildren();
    parent->addChildren(sortedItems);
    parent->syncSubtreeHiddenState();

    for (auto it = expandedStates.cbegin(); it != expandedStates.cend(); ++it)
        it.key()->setExpanded(it.value());

    if (tree && currentItem && currentItem->treeWidget() == tree)
        tree->setCurrentItem(currentItem);
}

void Solver::refreshRootOverview() const
{
    if (!m_root)
        return;
    auto* page = dynamic_cast<SolverSettingWidget*>(m_root->getPage());
    if (!page)
        return;

    int seepage = 0;
    int dam = 0;
    int slope = 0;
    int cave = 0;
    int block = 0;
    int generalStatic = 0;
    for (ProjectNode* child : m_root->getChildren())
    {
        const QString kind = child ? child->data(0, ProjectNode::RoleKind).toString() : QString();
        if (kind == QStringLiteral("SeepageAnalysis")) ++seepage;
        else if (kind == QStringLiteral("DamAnalysis")) ++dam;
        else if (kind == QStringLiteral("SlopeStabilityAnalysis")
                 || kind == QStringLiteral("SlopeLimitEquilibriumAnalysis")) ++slope;
        else if (kind == QStringLiteral("CaveExcavationAnalysis")) ++cave;
        else if (kind == QStringLiteral("CaveBlockStabilityAnalysis")) ++block;
        else if (kind == QStringLiteral("GeneralStaticAnalysis")) ++generalStatic;
    }
    page->setAnalysisCounts(seepage, dam, slope, cave, block, generalStatic);

    QVector<QPair<QString, QString>> batchItems;
    for (ProjectNode* node : batchComputableNodes())
    {
        if (!node)
            continue;
        batchItems.push_back(qMakePair(node->getUuid(), batchNodeDisplayName(node)));
    }
    page->setBatchAnalyses(batchItems);
}

QVector<ProjectNode*> Solver::batchComputableNodes() const
{
    QVector<ProjectNode*> nodes;
    if (!m_root)
        return nodes;

    static const QSet<QString> computableKinds = {
        QStringLiteral("GeneralStaticAnalysis"),
        QStringLiteral("SeepageAnalysis"),
        QStringLiteral("DamAnalysis"),
        QStringLiteral("SlopeStabilityAnalysis"),
        QStringLiteral("CaveBlockStabilityAnalysis"),
        QStringLiteral("GeoStressRegression"),
        QStringLiteral("CaveSupportComputation")};

    std::function<void(ProjectNode*)> collect = [&](ProjectNode* node)
    {
        if (!node)
            return;
        const QString kind = node->data(0, ProjectNode::RoleKind).toString();
        if (computableKinds.contains(kind))
            nodes.push_back(node);
        for (ProjectNode* child : node->getChildren())
            collect(child);
    };

    for (ProjectNode* child : m_root->getChildren())
        collect(child);
    return nodes;
}

QString Solver::batchNodeDisplayName(ProjectNode* node) const
{
    if (!node)
        return {};

    QStringList names;
    QTreeWidgetItem* item = node;
    while (item && item != m_root)
    {
        const QString name = item->text(0).trimmed();
        if (!name.isEmpty())
            names.prepend(name);
        item = item->parent();
    }
    return names.join(QStringLiteral(" / "));
}

bool Solver::dispatchBatchCompute(ProjectNode* node)
{
    if (!node)
        return false;

    const QString kind = node->data(0, ProjectNode::RoleKind).toString();
    m_batchDispatching = true;
    if (kind == QStringLiteral("GeneralStaticAnalysis"))
        onComputeGeneralStatic(node);
    else if (kind == QStringLiteral("SeepageAnalysis"))
        onComputeSeepage(node);
    else if (kind == QStringLiteral("DamAnalysis"))
        onComputeStressStrain(node);
    else if (kind == QStringLiteral("SlopeStabilityAnalysis"))
        onComputeSlopeStability(node);
    else if (kind == QStringLiteral("CaveBlockStabilityAnalysis"))
        onComputeCaveBlockStability(node);
    else if (kind == QStringLiteral("GeoStressRegression"))
        onComputeGeoStressRegression(node);
    else if (kind == QStringLiteral("CaveSupportComputation"))
    {
        ProjectNode* owner = topLevelAnalysisNode(node);
        if (!owner)
        {
            m_batchDispatching = false;
            return false;
        }
        onComputeCaveExcavation(owner);
    }
    else
    {
        m_batchDispatching = false;
        return false;
    }
    m_batchDispatching = false;
    return true;
}

void Solver::onBatchComputeRequested(const QStringList& analysisUuids)
{
    if (!m_root || analysisUuids.isEmpty())
        return;

    if (m_batchActive)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算"),
                                 QStringLiteral("当前已有一组批量计算正在执行。"));
        return;
    }

    if (m_solverProcess)
    {
        if (QMessageBox::question(nullptr, QStringLiteral("已有计算正在进行"),
                                  QStringLiteral("是否停止当前计算并开始批量计算？"),
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes)
            return;
        finishSolverProcess(true);
    }

    QSet<QString> requested;
    for (const QString& uuid : analysisUuids)
        requested.insert(uuid);
    QStringList ordered;
    for (ProjectNode* node : batchComputableNodes())
    {
        if (node && requested.contains(node->getUuid()))
            ordered.push_back(node->getUuid());
    }
    if (ordered.isEmpty())
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算"),
                                 QStringLiteral("所选节点已经不存在或不能直接计算。"));
        refreshRootOverview();
        return;
    }

    m_batchQueue = ordered;
    m_batchCurrentUuid.clear();
    m_batchTotal = ordered.size();
    m_batchFinished = 0;
    m_batchFailed = 0;
    m_batchActive = true;
    g_solverBatchSuppressModal = true;

    if (auto* page = dynamic_cast<SolverSettingWidget*>(m_root->getPage()))
    {
        page->setBatchRunning(true, m_batchTotal);
        page->setBatchProgress(0, m_batchTotal, 0);
        for (const QString& uuid : std::as_const(m_batchQueue))
            page->setBatchItemStatus(uuid, QStringLiteral("等待"));
    }

    QTimer::singleShot(0, this, &Solver::startNextBatchCompute);
}

void Solver::onBatchStopRequested()
{
    if (!m_batchActive)
        return;
    stopSolverExecutable();
}

void Solver::startNextBatchCompute()
{
    if (!m_batchActive || !m_root || !m_batchCurrentUuid.isEmpty())
        return;

    if (m_batchQueue.isEmpty())
    {
        finishBatchCompute(false);
        return;
    }

    m_batchCurrentUuid = m_batchQueue.takeFirst();
    auto* page = dynamic_cast<SolverSettingWidget*>(m_root->getPage());
    if (page)
        page->setBatchItemStatus(m_batchCurrentUuid, QStringLiteral("准备中"));

    ProjectNode* node = nullptr;
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        node = pm->findNodeByUuid(m_batchCurrentUuid);
    if (!node || node->data(0, ProjectNode::RoleModule).toString() != QStringLiteral("Solver"))
    {
        completeBatchItem(false, QStringLiteral("节点不存在"));
        QTimer::singleShot(0, this, &Solver::startNextBatchCompute);
        return;
    }

    if (!dispatchBatchCompute(node))
    {
        completeBatchItem(false, QStringLiteral("该节点不能直接计算"));
        QTimer::singleShot(0, this, &Solver::startNextBatchCompute);
        return;
    }

    // 所有现有求解流程在准备成功后都会启动 QProcess。若没有进程，说明该节点在
    // 参数校验、输入文件生成或程序启动阶段已经失败；批量测试继续执行下一个节点。
    if (!m_solverProcess)
    {
        completeBatchItem(false, QStringLiteral("计算未启动"));
        QTimer::singleShot(0, this, &Solver::startNextBatchCompute);
        return;
    }

    if (page)
        page->setBatchItemStatus(m_batchCurrentUuid, QStringLiteral("计算中"));
}

void Solver::completeBatchItem(bool succeeded, const QString& detail)
{
    if (!m_batchActive || m_batchCurrentUuid.isEmpty())
        return;

    if (auto* page = m_root ? dynamic_cast<SolverSettingWidget*>(m_root->getPage()) : nullptr)
    {
        QString status = succeeded ? QStringLiteral("完成") : QStringLiteral("失败");
        if (!detail.trimmed().isEmpty())
            status += QStringLiteral("（%1）").arg(detail.trimmed());
        page->setBatchItemStatus(m_batchCurrentUuid, status);
    }

    ++m_batchFinished;
    if (!succeeded)
        ++m_batchFailed;
    m_batchCurrentUuid.clear();

    if (auto* page = m_root ? dynamic_cast<SolverSettingWidget*>(m_root->getPage()) : nullptr)
        page->setBatchProgress(m_batchFinished, m_batchTotal, m_batchFailed);
}

void Solver::finishBatchCompute(bool cancelled)
{
    if (!m_batchActive)
        return;

    const int total = m_batchTotal;
    const int finished = m_batchFinished;
    const int failed = m_batchFailed;
    const int succeeded = qMax(0, finished - failed);

    m_batchActive = false;
    g_solverBatchSuppressModal = false;
    m_batchDispatching = false;
    m_batchQueue.clear();
    m_batchCurrentUuid.clear();

    if (auto* page = m_root ? dynamic_cast<SolverSettingWidget*>(m_root->getPage()) : nullptr)
    {
        page->setBatchRunning(false, total);
        if (cancelled)
        {
            page->setBatchStatusText(
                QStringLiteral("批量计算已停止：已执行 %1 / %2（成功 %3，失败 %4）")
                    .arg(finished)
                    .arg(total)
                    .arg(succeeded)
                    .arg(failed));
        }
        else
        {
            page->setBatchProgress(total, total, failed);
        }
    }

    if (!cancelled)
    {
        QMessageBox::information(
            nullptr, QStringLiteral("批量计算完成"),
            QStringLiteral("共执行 %1 个计算节点：成功 %2，失败 %3。")
                .arg(total)
                .arg(qMax(0, total - failed))
                .arg(failed));
    }
}

void Solver::setupNodeRole(ProjectNode* node, const QString& kind) const
{
    if (!node)
        return;
    node->setData(0, ProjectNode::RoleUuid, node->getUuid());
    node->setData(0, ProjectNode::RoleModule, "Solver");
    node->setData(0, ProjectNode::RoleKind, kind);
    node->setData(0, ProjectNode::RoleDimmed, false);
    node->updateDefaultIcon();
    QStringList tooltip;
    const QString relationship = solverNodeRelationshipHint(node);
    if (!relationship.isEmpty())
        tooltip.push_back(relationship);
    node->setToolTip(0, tooltip.join(QLatin1Char('\n')));
}

void Solver::connectCaveOverview(CaveExcavationWidget* page,
                                 ProjectNode* analysisNode) const
{
    if (!page || !analysisNode)
        return;

    auto openChild = [this, analysisNode](const QString& pageType)
    {
        ProjectNode* child = findChildByPageType(analysisNode, pageType);
        auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
        if (!child || !pm)
            return;
        analysisNode->setExpanded(true);
        child->setExpanded(true);
        pm->setCurrentItem(child);
    };
    connect(page, &CaveExcavationWidget::openGeoStressRequested, this,
            [openChild]() { openChild(QStringLiteral("GeoStressRegressionAnalysis")); });
    connect(page, &CaveExcavationWidget::openCaveSupportRequested, this,
            [openChild]() { openChild(QStringLiteral("CaveSupportComputation")); });
    connect(page, &CaveExcavationWidget::refreshRequested, this,
            [this, page, analysisNode]() { refreshCaveOverview(page, analysisNode); });
    connect(page, &CaveExcavationWidget::overviewActivated, this,
            [this, page, analysisNode]()
            {
                m_activeCaveOverviewPage = page;
                m_activeCaveOverviewUuid = analysisNode ? analysisNode->getUuid() : QString();
                ensureTreeSelectionObserver();
            });
    connect(page, &CaveExcavationWidget::overviewDeactivated, this,
            [this, page]()
            {
                clearCaveStageHighlight(true);
                if (page)
                {
                    page->resetHideSurroundingRock();
                    page->clearStageSelection();
                }
            });
    connect(page, &CaveExcavationWidget::stageHighlightRequested, this,
            [this, analysisNode](int stageIndex)
            {
                highlightCaveStageIn3D(analysisNode, stageIndex);
            });
    connect(page, &CaveExcavationWidget::stageFocusRequested, this,
            [this, analysisNode](int stageIndex)
            {
                focusCaveStageIn3D(analysisNode, stageIndex);
            });
    connect(page, &CaveExcavationWidget::hideRockToggled, this,
            [this, analysisNode](bool hideRock)
            {
                setCaveOverviewHideSurroundingRock(analysisNode, hideRock);
            });
    connect(page, &CaveExcavationWidget::clearStageHighlightRequested, this,
            [this]() { clearCaveStageHighlight(true); });
    connect(page, &CaveExcavationWidget::stageNavigationRequested, this,
            [this, analysisNode](int stageIndex, bool focusCraneBeam)
            {
                auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
                ProjectNode* supportNode =
                    findChildByPageType(analysisNode, QStringLiteral("CaveSupportComputation"));
                if (!pm || !supportNode)
                    return;
                analysisNode->setExpanded(true);
                supportNode->setExpanded(true);
                if (focusCraneBeam)
                {
                    if (ProjectNode* craneNode = findChildByPageType(
                            supportNode, QStringLiteral("CaveCraneBeamArea")))
                    {
                        pm->setCurrentItem(craneNode);
                        return;
                    }
                    pm->setCurrentItem(supportNode);
                    return;
                }
                int idx = 0;
                for (ProjectNode* child : supportNode->getChildren())
                {
                    if (child && dynamic_cast<CaveExcavationBodyPage*>(child->getPage()))
                    {
                        ++idx;
                        if (idx == stageIndex)
                        {
                            pm->setCurrentItem(child);
                            return;
                        }
                    }
                }
                pm->setCurrentItem(supportNode);
            });
}

void Solver::refreshCaveOverview(CaveExcavationWidget* page, ProjectNode* analysisNode) const
{
    if (!page || !analysisNode)
        return;

    CaveExcavationWidget::OverviewData data;

    auto* materialSvc = ServiceRegistry::instance().getService<MaterialManagerService>();
    const QMap<int, RockMaterialInfo> rockInfos =
        materialSvc ? materialSvc->rockMaterialInfos() : QMap<int, RockMaterialInfo>{};

    // 1) 前置地应力状态及材料一致性检查（对比 GEOSTR/IMAT.DAT 与当前围岩材料状态/母岩/模量）
    const QString ws = analysisWorkspace(analysisNode);
    const QDir geostrDir(QDir(ws).filePath(QStringLiteral("GEOSTR")));
    const bool hasGeostr =
        !ws.isEmpty() && QFileInfo::exists(geostrDir.filePath(QStringLiteral("IGEOSTRS.TXT")));
    if (!hasGeostr)
    {
        data.geoStressState = CaveExcavationWidget::GeoStressState::Missing;
        data.geoStressText = QStringLiteral("地应力：尚未计算初始地应力（请先完成步骤 1）");
    }
    else
    {
        QVector<QVector<double>> geostrMats;
        QStringList changedIds;
        if (readImatValues(geostrDir.filePath(QStringLiteral("IMAT.DAT")), &geostrMats, nullptr))
        {
            for (auto it = rockInfos.constBegin(); it != rockInfos.constEnd(); ++it)
            {
                const RockMaterialInfo& info = it.value();
                if (!info.hasExcavationState || info.matype <= 0 ||
                    info.matype > geostrMats.size())
                {
                    continue;
                }
                const QVector<double>& row = geostrMats.at(info.matype - 1);
                const int oldItag = static_cast<int>(std::llround(row.value(99)));
                const int oldOri = static_cast<int>(std::llround(row.value(83)));
                const double oldE = row.value(1);
                const double curE = info.modulusGpa * 1.0e9;
                const bool stateChanged = (oldItag != info.excavationState);
                const bool oriChanged =
                    (info.excavationState != 0 && info.motherMatype >= 2 && oldOri != info.motherMatype);
                const bool modChanged =
                    (curE > 0.0 && std::abs(oldE - curE) > qMax(1.0e6, 0.01 * curE));
                if (stateChanged || oriChanged || modChanged)
                    changedIds << QString::number(info.matype);
            }
        }
        if (!changedIds.isEmpty())
        {
            data.geoStressState = CaveExcavationWidget::GeoStressState::StaleMaterials;
            const QStringList preview = changedIds.mid(0, 5);
            const QString suffix = changedIds.size() > 5
                ? QStringLiteral(" 等 %1 项").arg(changedIds.size())
                : QString();
            data.geoStressText =
                QStringLiteral("地应力：材料 %1%2 已变更，建议重算初始地应力")
                    .arg(preview.join(QStringLiteral("、")), suffix);
            data.geoStressTooltip =
                QStringLiteral("当前围岩材料的开挖状态、母岩归属或模量与上次 GEOSTR 计算时不一致：\n%1")
                    .arg(changedIds.join(QStringLiteral("、")));
        }
        else
        {
            data.geoStressState = CaveExcavationWidget::GeoStressState::Ready;
            data.geoStressText = QStringLiteral("地应力：已完成初始地应力回归");
        }
    }

    // 2) 收集开挖级、吊车梁与网格锚杆统计
    ProjectNode* supportNode =
        findChildByPageType(analysisNode, QStringLiteral("CaveSupportComputation"));
    auto* supportPage = supportNode
        ? dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage())
        : nullptr;
    if (!supportNode || !supportPage)
    {
        page->setOverviewData(data);
        return;
    }

    QVector<CaveExcavationBodyPage*> bodyPages;
    CaveCraneBeamAreaPage* cranePage = nullptr;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (!child)
            continue;
        if (auto* body = dynamic_cast<CaveExcavationBodyPage*>(child->getPage()))
            bodyPages.push_back(body);
        else if (auto* crane = dynamic_cast<CaveCraneBeamAreaPage*>(child->getPage()))
            cranePage = crane;
    }

    const int stageCount = qMax(bodyPages.size(), supportPage->excavationLevelCount());
    const bool reinforced = supportPage->reinforcedTaskEnabled();
    const bool craneEnabled = supportPage->craneBeamEnabled();
    const int craneStage = supportPage->craneBeamInstallStage();
    const double craneAlpha = supportPage->craneBeamReleaseFactor();

    QSet<int> craneElementIds;
    QVector<int> craneMaterialIds;
    QString craneMatError;
    if (craneEnabled && cranePage)
    {
        for (int eid : cranePage->selectedElementIds())
            craneElementIds.insert(eid);
        craneMaterialIds = cranePage->selectedMaterialIds(&craneMatError);
    }

    // 一次性扫描网格构建 elem_id -> MATYPE 映射，以及各级激活锚杆统计
    QHash<int, int> matByElemId;
    QMap<int, int> boltsByStage;
    int orphanBolts = 0;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        vtkUnstructuredGrid* grid = meshSvc->getVtkUnstructuredGrid();
        if (!grid)
            grid = meshSvc->getVtkUnstructuredGridSolid();
        if (grid && grid->GetCellData())
        {
            vtkDataArray* matArr = grid->GetCellData()->GetArray("MATYPE");
            vtkDataArray* elemArr = grid->GetCellData()->GetArray("elem_id");
            vtkDataArray* layerArr = grid->GetCellData()->GetArray("LAYER");
            vtkDataArray* keArr = grid->GetCellData()->GetArray("KETYPE");
            const vtkIdType nCells = grid->GetNumberOfCells();
            matByElemId.reserve(static_cast<int>(nCells));
            for (vtkIdType cid = 0; cid < nCells; ++cid)
            {
                vtkCell* cell = grid->GetCell(cid);
                if (!cell)
                    continue;
                const int mat = matArr ? static_cast<int>(matArr->GetTuple1(cid)) : 0;
                if (cell->GetCellDimension() == 1)
                {
                    if (mat == 1)
                        continue;
                    if (keArr && static_cast<int>(keArr->GetTuple1(cid)) == 21)
                        continue;
                    const int install =
                        layerArr ? qMax(1, -static_cast<int>(layerArr->GetTuple1(cid))) : 1;
                    if (install <= stageCount)
                        boltsByStage[install] += 1;
                    else
                        ++orphanBolts;
                }
                else
                {
                    const int eid = elemArr ? static_cast<int>(elemArr->GetTuple1(cid))
                                            : static_cast<int>(cid + 1);
                    matByElemId.insert(eid, mat);
                }
            }
        }
    }

    data.stages.reserve(stageCount);
    for (int stage = 1; stage <= stageCount; ++stage)
    {
        CaveExcavationWidget::StageRow row;
        row.stageIndex = stage;

        QStringList issues;
        CaveExcavationBodyPage* body =
            (stage - 1 < bodyPages.size()) ? bodyPages.at(stage - 1) : nullptr;
        QVector<int> elemIds = body ? body->selectedElementIds() : QVector<int>{};
        if (craneEnabled && !craneElementIds.isEmpty())
        {
            elemIds.erase(std::remove_if(elemIds.begin(), elemIds.end(),
                                         [&craneElementIds](int eid) {
                                             return craneElementIds.contains(eid);
                                         }),
                          elemIds.end());
        }

        if (elemIds.isEmpty())
        {
            row.excavationText = QStringLiteral("未选择");
            issues << QStringLiteral("未选开挖区");
        }
        else
        {
            QSet<int> stageMats;
            for (int eid : elemIds)
            {
                const int mat = matByElemId.value(eid, 0);
                if (mat > 0)
                    stageMats.insert(mat);
            }
            QList<int> sortedMats = stageMats.values();
            std::sort(sortedMats.begin(), sortedMats.end());
            QStringList matParts;
            QStringList conflictMats;
            for (int mid : sortedMats)
            {
                matParts << QString::number(mid);
                if (mid == 1)
                {
                    conflictMats << QString::number(mid);
                }
                else if (rockInfos.contains(mid) && rockInfos[mid].hasExcavationState)
                {
                    const int st = rockInfos[mid].excavationState;
                    if (st == 1 || (reinforced && st != -1))
                        conflictMats << QString::number(mid);
                }
            }
            const QString matSummary = sortedMats.size() <= 3
                ? matParts.join(QStringLiteral("、"))
                : QStringLiteral("%1 等 %2 区")
                      .arg(matParts.mid(0, 3).join(QStringLiteral("、")))
                      .arg(sortedMats.size());
            row.excavationText = matParts.isEmpty()
                ? QStringLiteral("%1 单元").arg(elemIds.size())
                : QStringLiteral("MAT %1（%2 单元）").arg(matSummary).arg(elemIds.size());
            row.excavationTooltip = matParts.isEmpty()
                ? row.excavationText
                : QStringLiteral("材料分区：%1\n单元数：%2")
                      .arg(matParts.join(QStringLiteral("、")))
                      .arg(elemIds.size());
            if (!conflictMats.isEmpty())
            {
                issues << QStringLiteral("材料 %1 非开挖岩类")
                              .arg(conflictMats.join(QStringLiteral("、")));
            }
        }

        const int boltCount = boltsByStage.value(stage, 0);
        if (!reinforced)
            row.boltText = QStringLiteral("—");
        else if (boltCount > 0)
            row.boltText = QStringLiteral("%1 根").arg(boltCount);
        else
            row.boltText = QStringLiteral("0 根");

        if (craneEnabled && stage == craneStage)
        {
            row.hasCraneBeam = true;
            if (craneMaterialIds.isEmpty())
            {
                row.craneBeamText = QStringLiteral("未选区域");
                issues << QStringLiteral("吊车梁区域未选");
            }
            else
            {
                QStringList cParts;
                QStringList badCrane;
                for (int cid : craneMaterialIds)
                {
                    cParts << QString::number(cid);
                    if (rockInfos.contains(cid) && rockInfos[cid].hasExcavationState &&
                        rockInfos[cid].excavationState != 1)
                    {
                        badCrane << QString::number(cid);
                    }
                }
                row.craneBeamText = QStringLiteral("浇筑 MAT %1（安装前释放 %2%）")
                                        .arg(cParts.join(QStringLiteral("/")))
                                        .arg(QString::number(qBound(0.0, craneAlpha * 100.0, 100.0), 'g', 4));
                if (!badCrane.isEmpty())
                {
                    issues << QStringLiteral("吊车梁材料 %1 需设为再生材料（1）")
                                  .arg(badCrane.join(QStringLiteral("、")));
                }
            }
        }
        else
        {
            row.craneBeamText = QStringLiteral("—");
        }

        if (issues.isEmpty())
        {
            row.statusText = QStringLiteral("正常");
            row.hasWarning = false;
        }
        else
        {
            row.statusText = issues.size() == 1 ? issues.first()
                                                : QStringLiteral("%1 项待检查").arg(issues.size());
            row.statusTooltip = issues.join(QLatin1Char('\n'));
            row.hasWarning = true;
        }
        data.stages.push_back(row);
    }

    // 3) 概览摘要与底部全局项（只列求解器真实生效的设置）
    int totalActivatedBolts = 0;
    for (int stage = 1; stage <= stageCount; ++stage)
        totalActivatedBolts += boltsByStage.value(stage, 0);
    int warningStageCount = 0;
    for (const CaveExcavationWidget::StageRow& row : data.stages)
    {
        if (row.hasWarning)
            ++warningStageCount;
    }

    QStringList summaryParts;
    summaryParts << QStringLiteral("共 %1 级开挖").arg(stageCount);
    if (reinforced)
        summaryParts << QStringLiteral("激活锚杆 %1 根").arg(totalActivatedBolts);
    if (craneEnabled)
        summaryParts << QStringLiteral("第 %1 级浇筑吊车梁").arg(craneStage);
    if (warningStageCount > 0)
    {
        summaryParts << QStringLiteral("%1 级待检查").arg(warningStageCount);
        data.stageSummaryWarning = true;
    }
    else
    {
        summaryParts << QStringLiteral("各阶段配置正常");
    }
    data.stageSummaryText = QStringLiteral("施工阶段：%1").arg(summaryParts.join(QStringLiteral("，")));

    QStringList footerParts;
    if (reinforced)
    {
        if (supportPage->stagedReinforcedTaskEnabled())
        {
            footerParts << QStringLiteral("锚杆安装前释放：%1%（LOAD_JA = %2）")
                               .arg(supportPage->boltPreInstallReleasePercent())
                               .arg(supportPage->boltDelayStep());
        }
        else if (supportPage->onceReinforcedTaskEnabled())
        {
            footerParts << QStringLiteral("一次成洞加固：求解器固定 3 步加载");
        }
    }
    if (supportPage->liningEnabled())
    {
        const int outerMode = supportPage->outerWaterModeCode();
        const bool innerOn = supportPage->innerWaterEnabled();
        QString waterDesc;
        if (outerMode == 0 && !innerOn)
            waterDesc = QStringLiteral("无水压");
        else if (outerMode != 0 && innerOn)
            waterDesc = QStringLiteral("内外水压");
        else if (outerMode == 3)
            waterDesc = QStringLiteral("渗流外水压");
        else if (outerMode == 2)
            waterDesc = QStringLiteral("恒定外水位");
        else
            waterDesc = QStringLiteral("洞内水压");
        footerParts << QStringLiteral("衬砌专项：已启用（%1）").arg(waterDesc);
    }
    else
    {
        footerParts << QStringLiteral("衬砌专项：未启用");
    }
    const int calcType = supportPage->calculationTypeCode();
    if (calcType == 1)
    {
        footerParts << QStringLiteral("动力分析：未启用");
    }
    else
    {
        QStringList dynParts;
        if (supportPage->modalAnalysisEnabled())
            dynParts << QStringLiteral("模态 %1 阶").arg(supportPage->modalCount());
        if (supportPage->timeHistoryEnabled())
            dynParts << QStringLiteral("地震时程");
        footerParts << QStringLiteral("动力分析：%1")
                           .arg(dynParts.isEmpty() ? QStringLiteral("未启用")
                                                   : dynParts.join(QStringLiteral("+")));
    }
    if (orphanBolts > 0)
    {
        footerParts << QStringLiteral("注意：另有 %1 根锚杆层号超过第 %2 级，不会参与计算")
                           .arg(orphanBolts)
                           .arg(stageCount);
        data.footerWarning = true;
    }
    data.footerText = footerParts.join(QStringLiteral(" ｜ "));

    page->setOverviewData(data);
}

void Solver::ensureTreeSelectionObserver() const
{
    QTreeWidget* tree = m_root ? m_root->treeWidget() : nullptr;
    if (!tree || tree == m_observedTree)
        return;
    m_observedTree = tree;
    connect(tree, &QTreeWidget::currentItemChanged, const_cast<Solver*>(this),
            &Solver::onTreeCurrentItemChanged, Qt::UniqueConnection);
}

void Solver::onTreeCurrentItemChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous)
{
    Q_UNUSED(previous);
    if (!m_activeCaveOverviewPage || m_activeCaveOverviewUuid.isEmpty())
        return;

    bool insideActiveCave = false;
    bool isCaveRoot = false;
    if (auto* curNode = dynamic_cast<ProjectNode*>(current))
    {
        if (curNode->getUuid() == m_activeCaveOverviewUuid)
        {
            insideActiveCave = true;
            isCaveRoot = true;
        }
    }
    if (!insideActiveCave)
    {
        for (QTreeWidgetItem* item = current; item; item = item->parent())
        {
            if (auto* node = dynamic_cast<ProjectNode*>(item);
                node && node->getUuid() == m_activeCaveOverviewUuid)
            {
                insideActiveCave = true;
                break;
            }
        }
    }

    if (!insideActiveCave)
    {
        clearCaveStageHighlight(true);
        m_activeCaveOverviewPage->hideOverviewTab();
        m_activeCaveOverviewPage = nullptr;
        m_activeCaveOverviewUuid.clear();
    }
    else if (!isCaveRoot)
    {
        // 切换至同工程下的开挖级/吊车梁等子节点时清除总览临时高亮，避免与子节点拾取高亮重叠，但保留下方总览标签页。
        clearCaveStageHighlight(true);
        m_activeCaveOverviewPage->resetHideSurroundingRock();
        m_activeCaveOverviewPage->clearStageSelection();
    }
}

void Solver::clearCaveStageHighlight(bool renderNow) const
{
    m_caveHideSurroundingRock = false;
    m_caveHighlightedStage = 0;
    m_hasCaveHighlightBounds = false;

    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
    {
        m_caveOverviewContext = {};
        return;
    }

    visual->removeProp(QStringLiteral("cave.stage.overview.context"), false);
    visual->removeProp(QStringLiteral("cave.stage.overview.excavation"), false);
    visual->removeProp(QStringLiteral("cave.stage.overview.bolts"), false);
    visual->removeProp(QStringLiteral("cave.stage.overview.cranebeam"), false);

    if (m_caveOverviewContext.active)
    {
        const bool restoreStyleProps = !m_caveOverviewContext.savedWhilePickDomainActive;
        if (m_caveOverviewContext.hasSurf)
        {
            if (auto* surfActor = vtkActor::SafeDownCast(
                    visual->getProp(QStringLiteral("mesh.imported.surface"))))
            {
                if (restoreStyleProps)
                {
                    if (vtkProperty* prop = surfActor->GetProperty())
                    {
                        prop->SetOpacity(m_caveOverviewContext.surfOpacity);
                        prop->SetColor(m_caveOverviewContext.surfColor);
                        prop->SetEdgeVisibility(m_caveOverviewContext.surfEdgeVis);
                    }
                    if (vtkMapper* mapper = surfActor->GetMapper())
                        mapper->SetScalarVisibility(m_caveOverviewContext.surfScalarVis);
                }
                surfActor->SetVisibility(m_caveOverviewContext.surfVisibility);
            }
        }
        if (m_caveOverviewContext.hasLine)
        {
            if (auto* lineActor = vtkActor::SafeDownCast(
                    visual->getProp(QStringLiteral("mesh.imported.line"))))
            {
                if (restoreStyleProps)
                {
                    if (vtkProperty* prop = lineActor->GetProperty())
                        prop->SetOpacity(m_caveOverviewContext.lineOpacity);
                }
                lineActor->SetVisibility(m_caveOverviewContext.lineVisibility);
            }
        }
        m_caveOverviewContext = {};
    }

    visual->refreshTransparencyRendering();
    if (renderNow)
        visual->render();
}

void Solver::setCaveOverviewHideSurroundingRock(ProjectNode* analysisNode, bool hide) const
{
    m_caveHideSurroundingRock = hide;
    if (!hide && m_caveHighlightedStage < 1)
    {
        clearCaveStageHighlight(true);
        return;
    }
    highlightCaveStageIn3D(analysisNode, m_caveHighlightedStage);
}

void Solver::focusCaveStageIn3D(ProjectNode* analysisNode, int stageIndex) const
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual || !analysisNode)
        return;
    if (stageIndex != m_caveHighlightedStage || !m_hasCaveHighlightBounds)
        highlightCaveStageIn3D(analysisNode, stageIndex);
    if (m_hasCaveHighlightBounds)
        visual->focusBounds(m_caveHighlightBounds, 1.45, true);
}

void Solver::highlightCaveStageIn3D(ProjectNode* analysisNode, int stageIndex) const
{
    if (stageIndex < 1 && !m_caveHideSurroundingRock)
    {
        clearCaveStageHighlight(true);
        return;
    }

    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!visual || !meshSvc || !analysisNode)
        return;

    visual->removeProp(QStringLiteral("cave.stage.overview.context"), false);
    visual->removeProp(QStringLiteral("cave.stage.overview.excavation"), false);
    visual->removeProp(QStringLiteral("cave.stage.overview.bolts"), false);
    visual->removeProp(QStringLiteral("cave.stage.overview.cranebeam"), false);

    m_caveHighlightedStage = (stageIndex >= 1) ? stageIndex : 0;
    m_hasCaveHighlightBounds = false;

    vtkUnstructuredGrid* grid = meshSvc->getVtkUnstructuredGrid();
    if (!grid || grid->GetNumberOfCells() <= 0)
        grid = meshSvc->getVtkUnstructuredGridSolid();
    if (!grid || grid->GetNumberOfCells() <= 0)
    {
        visual->refreshTransparencyRendering();
        visual->render();
        return;
    }

    ProjectNode* supportNode =
        findChildByPageType(analysisNode, QStringLiteral("CaveSupportComputation"));
    auto* supportPage = supportNode
        ? dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage())
        : nullptr;
    if (!supportNode || !supportPage)
    {
        visual->refreshTransparencyRendering();
        visual->render();
        return;
    }

    QVector<CaveExcavationBodyPage*> bodyPages;
    CaveCraneBeamAreaPage* cranePage = nullptr;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (!child)
            continue;
        if (auto* body = dynamic_cast<CaveExcavationBodyPage*>(child->getPage()))
            bodyPages.push_back(body);
        else if (auto* crane = dynamic_cast<CaveCraneBeamAreaPage*>(child->getPage()))
            cranePage = crane;
    }

    const bool reinforced = supportPage->reinforcedTaskEnabled();
    const bool craneEnabled = supportPage->craneBeamEnabled();
    const int craneStage = supportPage->craneBeamInstallStage();

    QSet<int> craneElemIds;
    if (craneEnabled && cranePage)
    {
        for (int eid : cranePage->selectedElementIds())
            craneElemIds.insert(eid);
    }

    QSet<int> allExcavationElemIds;
    if (m_caveHideSurroundingRock)
    {
        for (CaveExcavationBodyPage* body : bodyPages)
        {
            if (!body)
                continue;
            for (int eid : body->selectedElementIds())
                allExcavationElemIds.insert(eid);
        }
    }

    QSet<int> stageExcaElemIds;
    if (stageIndex >= 1 && stageIndex - 1 < bodyPages.size() && bodyPages.at(stageIndex - 1))
    {
        for (int eid : bodyPages.at(stageIndex - 1)->selectedElementIds())
        {
            if (!craneElemIds.contains(eid))
                stageExcaElemIds.insert(eid);
        }
    }
    const bool showCraneThisStage =
        stageIndex >= 1 && craneEnabled && stageIndex == craneStage && !craneElemIds.isEmpty();

    vtkDataArray* matArr = grid->GetCellData() ? grid->GetCellData()->GetArray("MATYPE") : nullptr;
    vtkDataArray* elemArr = grid->GetCellData() ? grid->GetCellData()->GetArray("elem_id") : nullptr;
    vtkDataArray* layerArr = grid->GetCellData() ? grid->GetCellData()->GetArray("LAYER") : nullptr;
    vtkDataArray* keArr = grid->GetCellData() ? grid->GetCellData()->GetArray("KETYPE") : nullptr;

    auto excaCellIds = vtkSmartPointer<vtkIdList>::New();
    auto craneCellIds = vtkSmartPointer<vtkIdList>::New();
    auto boltCellIds = vtkSmartPointer<vtkIdList>::New();
    auto contextCellIds = vtkSmartPointer<vtkIdList>::New();

    const vtkIdType nCells = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        const int mat = matArr ? static_cast<int>(matArr->GetTuple1(cid)) : 0;
        if (cell->GetCellDimension() == 1)
        {
            if (stageIndex < 1 || !reinforced || mat == 1)
                continue;
            if (keArr && static_cast<int>(keArr->GetTuple1(cid)) == 21)
                continue;
            const int install = layerArr ? qMax(1, -static_cast<int>(layerArr->GetTuple1(cid))) : 1;
            if (install == stageIndex)
                boltCellIds->InsertNextId(cid);
        }
        else
        {
            const int eid = elemArr ? static_cast<int>(elemArr->GetTuple1(cid))
                                    : static_cast<int>(cid + 1);
            if (showCraneThisStage && craneElemIds.contains(eid))
                craneCellIds->InsertNextId(cid);
            else if (stageIndex >= 1 && stageExcaElemIds.contains(eid))
                excaCellIds->InsertNextId(cid);
            else if (m_caveHideSurroundingRock &&
                     (allExcavationElemIds.contains(eid) || craneElemIds.contains(eid)))
                contextCellIds->InsertNextId(cid);
        }
    }

    auto* surfActor = vtkActor::SafeDownCast(visual->getProp(QStringLiteral("mesh.imported.surface")));
    auto* lineActor = vtkActor::SafeDownCast(visual->getProp(QStringLiteral("mesh.imported.line")));
    if (!m_caveOverviewContext.active)
    {
        m_caveOverviewContext = {};
        m_caveOverviewContext.active = true;
        m_caveOverviewContext.savedWhilePickDomainActive =
            PickManager::instance().isDomainContextStyleActive();
        if (surfActor)
        {
            m_caveOverviewContext.hasSurf = true;
            m_caveOverviewContext.surfVisibility = surfActor->GetVisibility();
            if (vtkProperty* prop = surfActor->GetProperty())
            {
                m_caveOverviewContext.surfOpacity = prop->GetOpacity();
                prop->GetColor(m_caveOverviewContext.surfColor);
                m_caveOverviewContext.surfEdgeVis = prop->GetEdgeVisibility();
            }
            if (vtkMapper* mapper = surfActor->GetMapper())
                m_caveOverviewContext.surfScalarVis = mapper->GetScalarVisibility();
        }
        if (lineActor)
        {
            m_caveOverviewContext.hasLine = true;
            m_caveOverviewContext.lineVisibility = lineActor->GetVisibility();
            if (vtkProperty* prop = lineActor->GetProperty())
                m_caveOverviewContext.lineOpacity = prop->GetOpacity();
        }
    }

    const bool hasStageGeometry = excaCellIds->GetNumberOfIds() > 0 ||
                                  craneCellIds->GetNumberOfIds() > 0 ||
                                  boltCellIds->GetNumberOfIds() > 0;
    const bool hasContextGeometry = contextCellIds->GetNumberOfIds() > 0;
    const bool hideRockEffective = m_caveHideSurroundingRock && (hasStageGeometry || hasContextGeometry);

    // 围岩透明幽灵上下文：关闭致密黑色网格线、淡化外壳透明度，或按需完全隐藏围岩。
    if (surfActor)
    {
        if (hideRockEffective)
        {
            surfActor->SetVisibility(0);
        }
        else
        {
            surfActor->SetVisibility(m_caveOverviewContext.surfVisibility);
            if (vtkProperty* prop = surfActor->GetProperty())
            {
                prop->SetColor(0.74, 0.78, 0.82);
                prop->SetOpacity(0.10);
                prop->EdgeVisibilityOff();
            }
            if (vtkMapper* mapper = surfActor->GetMapper())
                mapper->ScalarVisibilityOff();
        }
    }
    // 隐藏非当前级的海量灰线锚杆，避免遮挡洞室与当前激活锚杆。
    if (lineActor)
        lineActor->SetVisibility(0);

    double stageBounds[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    bool hasStageBounds = false;
    double contextBounds[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    bool hasContextBounds = false;

    auto mergeBounds = [](double target[6], bool& hasTarget, vtkPolyData* pd)
    {
        if (!pd || pd->GetNumberOfPoints() <= 0)
            return;
        pd->ComputeBounds();
        double b[6] = {1.0, -1.0, 1.0, -1.0, 1.0, -1.0};
        pd->GetBounds(b);
        if (b[1] < b[0] || b[3] < b[2] || b[5] < b[4])
            return;
        if (!hasTarget)
        {
            for (int i = 0; i < 6; ++i)
                target[i] = b[i];
            hasTarget = true;
            return;
        }
        target[0] = qMin(target[0], b[0]);
        target[1] = qMax(target[1], b[1]);
        target[2] = qMin(target[2], b[2]);
        target[3] = qMax(target[3], b[3]);
        target[4] = qMin(target[4], b[4]);
        target[5] = qMax(target[5], b[5]);
    };

    auto addSurfaceActor = [&](const QString& id, const QString& name, vtkIdList* cellIds,
                               double r, double g, double b, double opacity,
                               bool showEdges, double edgeR, double edgeG, double edgeB,
                               double polyOffset, double outBounds[6], bool& outHasBounds)
    {
        if (!cellIds || cellIds->GetNumberOfIds() <= 0)
            return;
        auto extract = vtkSmartPointer<vtkExtractCells>::New();
        extract->SetInputData(grid);
        extract->SetCellList(cellIds);
        auto surface = vtkSmartPointer<vtkGeometryFilter>::New();
        surface->SetInputConnection(extract->GetOutputPort());
        surface->Update();

        mergeBounds(outBounds, outHasBounds, surface->GetOutput());

        auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        mapper->SetInputConnection(surface->GetOutputPort());
        mapper->ScalarVisibilityOff();
        mapper->SetResolveCoincidentTopologyToPolygonOffset();
        mapper->SetRelativeCoincidentTopologyPolygonOffsetParameters(polyOffset, polyOffset);

        auto actor = vtkSmartPointer<vtkActor>::New();
        actor->SetMapper(mapper);
        actor->PickableOff();
        actor->GetProperty()->SetColor(r, g, b);
        actor->GetProperty()->SetOpacity(opacity);
        actor->GetProperty()->SetEdgeVisibility(showEdges ? 1 : 0);
        if (showEdges)
        {
            actor->GetProperty()->SetEdgeColor(edgeR, edgeG, edgeB);
            actor->GetProperty()->SetLineWidth(1.0);
        }
        visual->addProp(id, actor, QStringLiteral("cave.stage.overview"), name, false, false);
    };

    // 隐藏围岩模式下，保留全部洞室群的干净半透明轮廓作空间参照。
    if (hideRockEffective && hasContextGeometry)
    {
        const double ctxR = (stageIndex >= 1) ? 0.74 : 0.64;
        const double ctxG = (stageIndex >= 1) ? 0.79 : 0.72;
        const double ctxB = (stageIndex >= 1) ? 0.86 : 0.82;
        const double ctxOpacity = (stageIndex >= 1) ? 0.16 : 0.50;
        addSurfaceActor(QStringLiteral("cave.stage.overview.context"),
                        QStringLiteral("洞室群轮廓"),
                        contextCellIds, ctxR, ctxG, ctxB, ctxOpacity,
                        false, 0.0, 0.0, 0.0, -0.5, contextBounds, hasContextBounds);
    }

    // 开挖体：100% 不透明暖琥珀色实体高亮
    addSurfaceActor(QStringLiteral("cave.stage.overview.excavation"),
                    QStringLiteral("第 %1 级开挖体").arg(stageIndex),
                    excaCellIds, 0.93, 0.48, 0.10, 1.0,
                    true, 0.58, 0.28, 0.04, -2.0, stageBounds, hasStageBounds);
    // 吊车梁：100% 不透明青绿色高亮
    addSurfaceActor(QStringLiteral("cave.stage.overview.cranebeam"),
                    QStringLiteral("第 %1 级吊车梁").arg(stageIndex),
                    craneCellIds, 0.06, 0.66, 0.46, 1.0,
                    true, 0.03, 0.40, 0.28, -2.5, stageBounds, hasStageBounds);

    // 激活锚杆：100% 不透明钴蓝色加粗线段
    if (boltCellIds->GetNumberOfIds() > 0)
    {
        auto extract = vtkSmartPointer<vtkExtractCells>::New();
        extract->SetInputData(grid);
        extract->SetCellList(boltCellIds);
        auto geom = vtkSmartPointer<vtkGeometryFilter>::New();
        geom->SetInputConnection(extract->GetOutputPort());
        geom->Update();

        mergeBounds(stageBounds, hasStageBounds, geom->GetOutput());

        auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        mapper->SetInputConnection(geom->GetOutputPort());
        mapper->ScalarVisibilityOff();
        mapper->SetResolveCoincidentTopologyToPolygonOffset();
        mapper->SetRelativeCoincidentTopologyLineOffsetParameters(-3.0, -3.0);

        auto actor = vtkSmartPointer<vtkActor>::New();
        actor->SetMapper(mapper);
        actor->PickableOff();
        actor->GetProperty()->LightingOff();
        actor->GetProperty()->SetColor(0.08, 0.44, 0.92);
        actor->GetProperty()->SetOpacity(1.0);
        actor->GetProperty()->SetLineWidth(3.0);
        visual->addProp(QStringLiteral("cave.stage.overview.bolts"),
                        actor, QStringLiteral("cave.stage.overview"),
                        QStringLiteral("第 %1 级激活锚杆").arg(stageIndex), false, false);
    }

    if (hasStageBounds)
    {
        for (int i = 0; i < 6; ++i)
            m_caveHighlightBounds[i] = stageBounds[i];
        m_hasCaveHighlightBounds = true;
    }
    else if (hasContextBounds)
    {
        for (int i = 0; i < 6; ++i)
            m_caveHighlightBounds[i] = contextBounds[i];
        m_hasCaveHighlightBounds = true;
    }

    visual->refreshTransparencyRendering();
    visual->render();
}

int Solver::countFillStorageCycles(ProjectNode* analysisNode) const
{
    if (!analysisNode)
        return 0;

    int count = 0;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (dynamic_cast<FillStorageCyclePage*>(child->getPage()))
            ++count;
    }
    return count;
}

void Solver::syncDamAnalysisMCase(ProjectNode* analysisNode) const
{
    if (!analysisNode)
        return;

    auto* page = dynamic_cast<DamAnalysisWidget*>(analysisNode->getPage());
    if (!page)
        return;

    int index = 0;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (!child || !dynamic_cast<FillStorageCyclePage*>(child->getPage()))
            continue;
        ++index;
    }
    syncChildNodeNames(analysisNode);
    page->setMCaseCount(index);
}

void Solver::connectDamLayerUpdates(DamAnalysisWidget* page, ProjectNode* analysisNode) const
{
    if (!page || !analysisNode)
        return;
    connect(page, &DamAnalysisWidget::constructionLayersChanged, this,
            [analysisNode](int firstLayer, int lastLayer)
            {
                QVector<FillStorageCyclePage*> cycles;
                for (ProjectNode* child : analysisNode->getChildren())
                {
                    if (auto* cycle = child
                                          ? dynamic_cast<FillStorageCyclePage*>(child->getPage())
                                          : nullptr)
                        cycles.push_back(cycle);
                }
                if (cycles.size() == 1)
                    cycles.first()->setFillLayerRange(firstLayer, lastLayer);
            });
}

int Solver::countGeoStressChildren(ProjectNode* geostressNode, const QString& pageType) const
{
    if (!geostressNode)
        return 0;
    int count = 0;
    for (ProjectNode* child : geostressNode->getChildren())
    {
        if (child && child->getPage() && child->getPage()->getPageType() == pageType)
            ++count;
    }
    return count;
}

int Solver::minimumGeoStressSideFaceCount() const
{
    const int dimension =
        PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    return dimension == 2 ? 1 : 2;
}

void Solver::syncAnalysisNodeNames() const
{
    if (!m_root)
        return;

    QSet<QString> usedTitles;
    for (ProjectNode* node : m_root->getChildren())
    {
        if (solverNodeHasCustomTitle(node))
            usedTitles.insert(node->data(0, kSolverCustomTitleRole).toString().trimmed().toCaseFolded());
    }

    QHash<QString, int> defaultIndexes;
    for (ProjectNode* node : m_root->getChildren())
    {
        const QString kind = node ? node->data(0, ProjectNode::RoleKind).toString() : QString();
        const QString configuredTitle = solverNodeConfiguredTitle(node, kind);
        if (configuredTitle.isEmpty())
            continue;
        const bool customTitle = solverNodeHasCustomTitle(node);
        QString displayTitle = configuredTitle;
        if (!customTitle && solverNodeUsesAutomaticIndex(kind))
        {
            do
            {
                const int defaultIndex = ++defaultIndexes[kind];
                displayTitle = solverNodeDisplayTitle(configuredTitle, kind, defaultIndex, false);
            } while (usedTitles.contains(displayTitle.toCaseFolded()));
        }
        setSolverNodeTitle(node, displayTitle);
        updateAnalysisManifestName(node);
        usedTitles.insert(displayTitle.toCaseFolded());
    }
    refreshRootOverview();
}

void Solver::syncChildNodeNames(ProjectNode* parent) const
{
    if (!parent)
        return;

    normalizeChildNodeOrder(parent);

    QSet<QString> usedTitles;
    for (ProjectNode* node : parent->getChildren())
    {
        if (solverNodeHasCustomTitle(node))
            usedTitles.insert(node->data(0, kSolverCustomTitleRole).toString().trimmed().toCaseFolded());
    }

    QHash<QString, int> indexes;
    QHash<QString, int> defaultIndexes;
    for (ProjectNode* node : parent->getChildren())
    {
        const QString kind = node ? node->data(0, ProjectNode::RoleKind).toString() : QString();
        const QString configuredTitle = solverNodeConfiguredTitle(node, kind);
        if (configuredTitle.isEmpty())
            continue;
        const int index = ++indexes[kind];
        const bool customTitle = solverNodeHasCustomTitle(node);
        QString displayTitle = configuredTitle;
        if (kind == QStringLiteral("SlopeExcavationStage"))
        {
            displayTitle = QStringLiteral("开挖级 %1").arg(index);
        }
        else if (auto* bodyPage = dynamic_cast<CaveExcavationBodyPage*>(node->getPage()))
        {
            // 层号决定实际施工顺序，直接显示在树上，避免节点序号被误认为开挖级次。
            displayTitle = QStringLiteral("%1（层号 %2）")
                               .arg(configuredTitle)
                               .arg(bodyPage->excavationLayer());
        }
        else if (!customTitle && solverNodeUsesAutomaticIndex(kind))
        {
            do
            {
                const int defaultIndex = ++defaultIndexes[kind];
                displayTitle = solverNodeDisplayTitle(configuredTitle, kind, defaultIndex, false);
            } while (usedTitles.contains(displayTitle.toCaseFolded()));
        }
        setSolverNodeTitle(node, displayTitle);
        usedTitles.insert(displayTitle.toCaseFolded());
        if (auto* sidePage = dynamic_cast<GeoStressSideFacePage*>(node->getPage()))
            sidePage->setFaceIndex(index);
    }

    refreshRootOverview();
    syncCavernExcavationCoverageHints(parent);
}

void Solver::syncCavernExcavationCoverageHints(ProjectNode* supportNode) const
{
    if (!supportNode)
        return;

    struct StageItem
    {
        ProjectNode* node = nullptr;
        CaveExcavationBodyPage* page = nullptr;
        int layer = -1;
    };
    QVector<StageItem> stages;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (auto* bodyPage = child ? dynamic_cast<CaveExcavationBodyPage*>(child->getPage()) : nullptr)
            stages.push_back(StageItem{child, bodyPage, bodyPage->excavationLayer()});
    }
    if (stages.isEmpty())
        return;

    std::stable_sort(stages.begin(), stages.end(), [](const StageItem& a, const StageItem& b)
    {
        return a.layer > b.layer; // -1, -2, -3...
    });

    QSet<int> craneBeamElemIds;
    if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage());
        supportPage && supportPage->craneBeamEnabled())
    {
        for (ProjectNode* child : supportNode->getChildren())
        {
            if (auto* cranePage = child
                    ? dynamic_cast<CaveCraneBeamAreaPage*>(child->getPage())
                    : nullptr)
            {
                for (int eid : cranePage->selectedElementIds())
                    craneBeamElemIds.insert(eid);
                break;
            }
        }
    }

    QHash<int, QString> cumulativeOwners;
    for (const StageItem& s : stages)
    {
        s.page->setCraneBeamElementIds(craneBeamElemIds);
        s.page->setEarlierStageElementOwners(cumulativeOwners);
        const QString title = QStringLiteral("「层号 %1」").arg(s.layer);
        for (int eid : s.page->selectedElementIds())
        {
            if (craneBeamElemIds.contains(eid))
                continue;
            if (!cumulativeOwners.contains(eid))
                cumulativeOwners.insert(eid, title);
        }
    }

    if (m_activeCaveOverviewPage && m_activeCaveOverviewPage->isOverviewTabVisible()
        && !m_activeCaveOverviewUuid.isEmpty())
    {
        if (ProjectNode* owner = topLevelAnalysisNode(supportNode);
            owner && owner->getUuid() == m_activeCaveOverviewUuid)
        {
            refreshCaveOverview(m_activeCaveOverviewPage, owner);
        }
    }
}

void Solver::addFillStorageCycleNode(ProjectNode* analysisNode, bool setCurrent) const
{
    if (!analysisNode)
        return;

    if (ProjectNode* existing = findChildByPageType(analysisNode, QStringLiteral("FillStorageCycle")))
    {
        if (setCurrent)
        {
            if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                pm->setCurrentItem(existing);
        }
        return;
    }

    auto* fillStorageCyclePage = new FillStorageCyclePage();
    if (auto* damPage = dynamic_cast<DamAnalysisWidget*>(analysisNode->getPage()))
    {
        const QPair<int, int> range = damPage->constructionLayerRange();
        if (range.first == 2)
            fillStorageCyclePage->setFillLayerRange(range.first, range.second);
    }
    auto* fillStorageCycleNode = new ProjectNode(
        QStringLiteral("填筑蓄水"), QUuid::createUuid().toString(), fillStorageCyclePage);
    setupNodeRole(fillStorageCycleNode, "FillStorageCycle");
    analysisNode->addChild(fillStorageCycleNode);
    analysisNode->setExpanded(true);
    connect(fillStorageCyclePage, &FillStorageCyclePage::requirementsChanged, this,
            [this, analysisNode]() { syncDamConditionalNodes(analysisNode); });
    connect(fillStorageCyclePage, &FillStorageCyclePage::navigateToBoundaryRequested, this,
            [this, analysisNode](const QString& pageType)
            {
                navigateToChildByPageType(analysisNode, pageType);
            });
    normalizeChildNodeOrder(analysisNode);
    syncDamAnalysisMCase(analysisNode);
    syncDamConditionalNodes(analysisNode);

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(fillStorageCycleNode);
    }
}

void Solver::addDamDynamicAnalysisNode(ProjectNode* analysisNode, bool setCurrent,
                                       const QJsonObject& initialState) const
{
    if (!analysisNode)
        return;

    if (ProjectNode* existing = findChildByPageType(analysisNode, QStringLiteral("DamDynamicAnalysis")))
    {
        if (setCurrent)
        {
            if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                pm->setCurrentItem(existing);
        }
        return;
    }

    auto* dynamicPage = new DamDynamicAnalysisPage();
    if (!initialState.isEmpty())
        dynamicPage->loadLegacyFillStorageState(initialState);
    if (auto* damPage = dynamic_cast<DamAnalysisWidget*>(analysisNode->getPage()))
        dynamicPage->setModalExtractionOrder(damPage->modalExtractionOrder());

    auto* node = new ProjectNode(QStringLiteral("动力分析"),
                                 QUuid::createUuid().toString(), dynamicPage);
    setupNodeRole(node, QStringLiteral("DamDynamicAnalysis"));
    analysisNode->addChild(node);
    analysisNode->setExpanded(true);

    connect(dynamicPage, &DamDynamicAnalysisPage::requirementsChanged, this,
            [this, analysisNode]() { syncDamConditionalNodes(analysisNode); });
    connect(dynamicPage, &DamDynamicAnalysisPage::modalExtractionOrderChanged, this,
            [this, analysisNode](int order)
            {
                if (auto* damPage = dynamic_cast<DamAnalysisWidget*>(analysisNode->getPage()))
                    damPage->setModalExtractionOrder(order);
            });

    normalizeChildNodeOrder(analysisNode);
    syncChildNodeNames(analysisNode);
    syncDamConditionalNodes(analysisNode);
    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addSeepageNaturalBoundaryNode(ProjectNode* analysisNode, bool setCurrent) const
{
    if (!analysisNode)
        return;

    auto* page = new SeepageBoundaryPage(
        QStringLiteral("SeepageBoundaryNaturalSeepage"),
        QStringLiteral("天然渗流初始面"), QStringLiteral("JDFREE.DAT"));
    auto* node = new ProjectNode(QStringLiteral("天然渗流初始面"),
                                 QUuid::createUuid().toString(), page);
    setupNodeRole(node, QStringLiteral("SeepageNaturalBoundary"));
    analysisNode->addChild(node);
    analysisNode->setExpanded(true);
    connectBoundaryStatus(node);
    syncChildNodeNames(analysisNode);
    syncSeepageConditionalNodes(analysisNode);

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addGeoStressRegressionNode(ProjectNode* analysisNode, bool setCurrent,
                                       bool notifyExisting)
{
    if (!analysisNode)
        return;

    if (ProjectNode* existing =
            findChildByPageType(analysisNode, QStringLiteral("GeoStressRegressionAnalysis")))
    {
        if (setCurrent)
        {
            if (notifyExisting)
                QMessageBox::information(
                    nullptr, QStringLiteral("数量限制"),
                    QStringLiteral("每个分析工况只能设置一个地应力回归分析。"));
            if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                pm->setCurrentItem(existing);
        }
        return;
    }

    auto* page = new GeoStressRegressionWidget();
    auto* node = new ProjectNode("地应力回归分析", QUuid::createUuid().toString(), page);
    setupNodeRole(node, "GeoStressRegression");
    analysisNode->addChild(node);
    analysisNode->setExpanded(true);

    connect(page, &GeoStressRegressionWidget::computeRequested, this,
            [this, node]()
            {
                onComputeGeoStressRegression(node);
            });
    connect(page, &GeoStressRegressionWidget::calculationModeChanged, this,
            [this, node]{syncGeoStressConditionalNodes(node);});
    connect(page, &GeoStressRegressionWidget::navigateToChildRequested, this,
            [this, node](const QString& pageType)
            {
                navigateToChildByPageType(node, pageType);
            });
            connectStopRequest(page);

    for (int i = 0; i < minimumGeoStressSideFaceCount(); ++i)
        addGeoStressSideFaceNode(node, false);
    addGeoStressMeasurePointNode(node, false);
    addGeoStressOuterForceNode(node, false);
    syncGeoStressConditionalNodes(node);
    node->setExpanded(true);
    syncChildNodeNames(analysisNode);

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addGeoStressSideFaceNode(ProjectNode* geostressNode, bool setCurrent) const
{
    if (!geostressNode)
        return;
    const int idx = countGeoStressChildren(geostressNode, "GeoStressRegressionSideFace") + 1;
    if (idx > 4)
    {
        if (setCurrent)
        {
            QMessageBox::information(nullptr, QStringLiteral("数量限制"),
                                     QStringLiteral("侧立面最多允许设置 4 个。"));
        }
        return;
    }
    auto* page = new GeoStressSideFacePage();
    page->setFaceIndex(idx);
    auto* node = new ProjectNode(QStringLiteral("侧立面"), QUuid::createUuid().toString(), page);
    setupNodeRole(node, "GeoStressRegressionSideFace");
    geostressNode->addChild(node);
    geostressNode->setExpanded(true);
    syncChildNodeNames(geostressNode);
    syncGeoStressConditionalNodes(geostressNode);
    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addGeoStressMeasurePointNode(ProjectNode* geostressNode, bool setCurrent) const
{
    if (!geostressNode)
        return;
    if (ProjectNode* existing = findChildByPageType(
            geostressNode, QStringLiteral("GeoStressRegressionMeasurePoint")))
    {
        if (setCurrent)
        {
            QMessageBox::information(
                nullptr, QStringLiteral("数量限制"),
                QStringLiteral("每个地应力回归分析只能设置一个实测地应力数据项。"));
            if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                pm->setCurrentItem(existing);
        }
        return;
    }
    auto* page = new GeoStressMeasurePointPage();
    auto* node = new ProjectNode(QStringLiteral("实测地应力点"), QUuid::createUuid().toString(), page);
    setupNodeRole(node, "GeoStressRegressionMeasurePoint");
    geostressNode->addChild(node);
    geostressNode->setExpanded(true);
    syncChildNodeNames(geostressNode);
    syncGeoStressConditionalNodes(geostressNode);
    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addGeoStressOuterForceNode(ProjectNode* geostressNode, bool setCurrent) const
{
    if (!geostressNode)
        return;
    if (ProjectNode* existing = findChildByPageType(
            geostressNode, QStringLiteral("GeoStressRegressionOuterForce")))
    {
        if (setCurrent)
        {
            QMessageBox::information(
                nullptr, QStringLiteral("数量限制"),
                QStringLiteral("每个地应力回归分析只能设置一个外面力数据项。"));
            if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                pm->setCurrentItem(existing);
        }
        return;
    }
    auto* page = new GeoStressOuterForcePage();
    auto* node = new ProjectNode(QStringLiteral("外面力"), QUuid::createUuid().toString(), page);
    setupNodeRole(node, "GeoStressRegressionOuterForce");
    geostressNode->addChild(node);
    connectBoundaryStatus(node);
    geostressNode->setExpanded(true);
    syncChildNodeNames(geostressNode);
    syncGeoStressConditionalNodes(geostressNode);
    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

GeoStressRegressionWidget::ExportPayload Solver::buildGeoStressPayload(ProjectNode* geostressNode) const
{
    GeoStressRegressionWidget::ExportPayload payload;
    if (!geostressNode)
        return payload;

    auto* settings = dynamic_cast<GeoStressRegressionWidget*>(geostressNode->getPage());
    if (settings && settings->calculationModeCode() == 0)
    {
        // Legacy GEOSTR requires side metadata and copies face files even in
        // gravity-only mode, before it skips all side/roof loading branches.
        // Supply empty inactive records without consuming disabled UI inputs.
        const QString project = PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
        const QDir inputs(SolverFilePaths::outputInputDirectory(project));
        if (!QDir().mkpath(inputs.absolutePath())) return payload;
        const bool twoDimensional = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt() == 2;
        const QByteArray empty = twoDimensional
            ? QByteArray("0 4 NJX MAKOD\nKJX KE1 KE2 JD1 JD2 JAT\n")
            : QByteArray("0 6 NJX MAKOD\nKJX KE1 KE2 JD1 JD2 JD3 JD4 JAT\n");
        QStringList files{QStringLiteral("FAROOF.DAT")};
        for (int i = 1; i <= minimumGeoStressSideFaceCount(); ++i)
        {
            const auto name = QStringLiteral("FA_SIDE%1.DAT").arg(i);
            files.append(name);payload.sideFaceFiles.append(name);
            payload.faceRows.append({twoDimensional ? QStringLiteral("2") : QStringLiteral("3"),
                                     QStringLiteral("0"),QStringLiteral("0"),QStringLiteral("0"),QString::number(i)});
        }
        for (const auto& name : files)
        {
            QSaveFile file(inputs.filePath(name));
            if (!file.open(QIODevice::WriteOnly) || file.write(empty) != empty.size() || !file.commit()) return {};
        }
        payload.roofFileReady = true;
        // SOLVER GEOSIIWL reads FTLOAD.DAT exclusively when ICHOICE==0 && ITAG_FT==1.
        for (ProjectNode* child : geostressNode->getChildren())
        {
            if (!child || !child->getPage())
                continue;
            if (auto* f = dynamic_cast<GeoStressOuterForcePage*>(child->getPage()))
            {
                if (f->forceEnabled() != 0 && f->exportForceFile())
                {
                    if (payload.forceFile.isEmpty())
                        payload.forceFile = f->forceFile();
                    payload.forceEnabled = 1;
                }
            }
        }
        return payload;
    }

    int measureIndex = 0;
    for (ProjectNode* child : geostressNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        if (auto* side = dynamic_cast<GeoStressSideFacePage*>(child->getPage()))
        {
            if (!side->exportDatFile())
                continue;
            payload.sideFaceFiles.push_back(side->faceFile());
            const auto attr = side->attr();
            payload.faceRows.push_back({attr.idir, attr.height, attr.gama, attr.pgrout, attr.ii});
        }
        else if (auto* p = dynamic_cast<GeoStressMeasurePointPage*>(child->getPage()))
        {
            for (const auto& point : p->points())
            {
                ++measureIndex;
                payload.measureRows.push_back({point.x, point.y, point.z, point.sgx, point.sgy, point.sgz,
                                               point.txy, point.tyz, point.tzx, QString::number(measureIndex)});
            }
        }
        else if (auto* f = dynamic_cast<GeoStressOuterForcePage*>(child->getPage()))
        {
            // FAROOF.DAT 描述地表面，与是否施加外力无关，必须始终导出。
            payload.roofFileReady = f->exportRoofFile();
            if (!payload.roofFileReady)
                continue;

            // 不再无条件生成 FTLOAD.DAT。零外力或未选择作用边/面时，
            // IGEOS 的 ITAG_FT 必须保持 0，避免求解器读取无效或旧的 FTLOAD.DAT。
            const int enabled = f->forceEnabled();
            if (enabled == 0)
                continue;

            // 只有文件成功生成后才允许启用 FTLOAD。
            if (!f->exportForceFile())
                continue;

            if (payload.forceFile.isEmpty())
                payload.forceFile = f->forceFile();
            payload.forceEnabled = 1;
        }
    }
    return payload;
}


void Solver::addCaveSupportComputationNode(ProjectNode* analysisNode, bool setCurrent)
{
    if (!analysisNode)
        return;

    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (child && child->getPage()
            && child->getPage()->getPageType() == "CaveSupportComputation")
        {
            if (setCurrent)
            {
                QMessageBox::information(
                    nullptr, QStringLiteral("数量限制"),
                    QStringLiteral("每个洞室开挖分析只能设置一个开挖与加固分析。"));
                if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                    pm->setCurrentItem(child);
            }
            return;
        }
    }

    auto* page = new CaveSupportComputationPage();
    auto* node = new ProjectNode("开挖与加固分析", QUuid::createUuid().toString(), page);
    setupNodeRole(node, "CaveSupportComputation");
    analysisNode->addChild(node);
    analysisNode->setExpanded(true);
    syncChildNodeNames(analysisNode);
    connect(page, &CaveSupportComputationPage::computeRequested, this,
            [this, analysisNode]()
            {
                onComputeCaveExcavation(analysisNode);
            });
    connect(page, &CaveSupportComputationPage::liningEnabledChanged, this,
            [this, node](bool)
            {
                autoDetectEmptyLiningBoundaries(node);
                syncCaveSupportConditionalNodes(node);
            });
    connect(page, &CaveSupportComputationPage::craneBeamEnabledChanged, this,
            [this, node](bool)
            {
                syncCaveSupportConditionalNodes(node);
            });
    connect(page, &CaveSupportComputationPage::navigateToChildRequested, this,
            [this, node](const QString& pageType)
            {
                navigateToChildByPageType(node, pageType);
            });
    connect(page, &CaveSupportComputationPage::autoCreateStagesFromLayerRequested, this,
            [this, node]()
            {
                autoCreateCaveExcavationStagesFromLayers(node);
            });
    connectStopRequest(page);
    addCaveLiningBoundaryNode(node, true, false);
    addCaveLiningBoundaryNode(node, false, false);
    addCaveCraneBeamAreaNode(node, false);
    addCaveExcavationBodyNode(node, false);
    syncCaveSupportConditionalNodes(node);
    node->setExpanded(true);

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addCaveLiningBoundaryNode(ProjectNode* supportNode, bool innerBoundary,
                                               bool setCurrent) const
{
    if (!supportNode)
        return;

    const QString pageType = innerBoundary
        ? QStringLiteral("CaveLiningInnerBoundary")
        : QStringLiteral("CaveLiningOuterBoundary");
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (child && child->getPage() && child->getPage()->getPageType() == pageType)
        {
            if (setCurrent)
            {
                if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
                    pm->setCurrentItem(child);
            }
            return;
        }
    }

    const QString title = innerBoundary ? QStringLiteral("衬砌内边界")
                                        : QStringLiteral("衬砌外边界");
    const QString fileName = innerBoundary ? QStringLiteral("IIJX_CHEN.DAT")
                                           : QStringLiteral("IIJX_WAI.DAT");
    auto* page = new StressBoundaryPage(pageType, title, fileName);
    bindCaveLiningAutoDetect(supportNode, page, innerBoundary);
    auto* node = new ProjectNode(title, QUuid::createUuid().toString(), page);
    setupNodeRole(node, innerBoundary ? QStringLiteral("CaveLiningInnerBoundary")
                                      : QStringLiteral("CaveLiningOuterBoundary"));
    supportNode->addChild(node);
    connectBoundaryStatus(node);
    supportNode->setExpanded(true);
    syncChildNodeNames(supportNode);

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::addCaveCraneBeamAreaNode(ProjectNode* supportNode, bool setCurrent) const
{
    if (!supportNode)
        return;

    for (ProjectNode* child : supportNode->getChildren())
    {
        if (child && child->getPage()
            && child->getPage()->getPageType() == QStringLiteral("CaveCraneBeamArea"))
        {
            if (setCurrent)
            {
                if (auto* projectManager =
                        ServiceRegistry::instance().getService<ProjectManagerService>())
                    projectManager->setCurrentItem(child);
            }
            return;
        }
    }

    auto* page = new CaveCraneBeamAreaPage();
    auto* node = new ProjectNode(QStringLiteral("吊车梁区域"),
                                 QUuid::createUuid().toString(), page);
    setupNodeRole(node, QStringLiteral("CaveCraneBeamArea"));
    supportNode->addChild(node);
    connect(page, &CaveCraneBeamAreaPage::selectionChanged, this,
            [this, supportNode](int) { syncCaveSupportConditionalNodes(supportNode); });
    supportNode->setExpanded(true);
    syncChildNodeNames(supportNode);

    if (setCurrent)
    {
        if (auto* projectManager =
                ServiceRegistry::instance().getService<ProjectManagerService>())
            projectManager->setCurrentItem(node);
    }
}

void Solver::addCaveExcavationBodyNode(ProjectNode* supportNode, bool setCurrent) const
{
    if (!supportNode)
        return;

    QSet<int> usedLayers;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (auto* bodyPage = dynamic_cast<CaveExcavationBodyPage*>(child->getPage()))
            usedLayers.insert(bodyPage->excavationLayer());
    }

    int newLayer = -1;
    while (newLayer >= -999 && usedLayers.contains(newLayer))
        --newLayer;
    if (newLayer < -999)
    {
        solverWarning(
            nullptr, QStringLiteral("无法新增开挖体"),
            QStringLiteral("开挖阶段数量已达到上限。"));
        return;
    }

    auto* page = new CaveExcavationBodyPage();
    page->setExcavationLayer(newLayer);
    auto* node =
        new ProjectNode(QStringLiteral("开挖体"), QUuid::createUuid().toString(), page);
    setupNodeRole(node, "CaveExcavationBody");
    supportNode->addChild(node);
    connect(page, &CaveExcavationBodyPage::excavationLayerChanged, this,
            [this, supportNode](int)
            {
                syncChildNodeNames(supportNode);
                syncCavernExcavationCoverageHints(supportNode);
            });
    connect(page, &CaveExcavationBodyPage::selectionChanged, this,
            [this, supportNode]() { syncCavernExcavationCoverageHints(supportNode); });
    supportNode->setExpanded(true);
    syncChildNodeNames(supportNode);
    if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage()))
    {
        int bodyCount = 0;
        for (ProjectNode* c : supportNode->getChildren())
            if (c && c->getPage() && c->getPage()->getPageType() == QStringLiteral("CaveExcavationBody"))
                ++bodyCount;
        supportPage->setExcavationLevelCount(qMax(1, bodyCount));
    }

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::autoCreateCaveExcavationStagesFromLayers(ProjectNode* supportNode) const
{
    if (!supportNode)
        return;

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    vtkUnstructuredGrid* grid = meshSvc ? meshSvc->getVtkUnstructuredGridSolid() : nullptr;
    if (!grid && meshSvc)
        grid = meshSvc->getVtkUnstructuredGrid();
    if (!meshSvc || !grid || grid->GetNumberOfCells() <= 0)
    {
        solverInfo(nullptr, QStringLiteral("按网格分层生成开挖级"),
                   QStringLiteral("请先导入或生成网格。"));
        return;
    }

    const QString excCategory = meshSvc->domainCategoryForUse(MeshDomainUse::ExcavationRegion);
    if (excCategory.compare(QStringLiteral("LAYER"), Qt::CaseInsensitive) != 0)
    {
        solverInfo(nullptr, QStringLiteral("按网格分层生成开挖级"),
                   QStringLiteral("当前网格未按 LAYER 分层组织开挖区域（当前开挖分组：%1），"
                                  "请手动添加开挖体并选择对应分组。")
                       .arg(excCategory.isEmpty() ? QStringLiteral("无") : excCategory));
        return;
    }

    vtkDataArray* layerArr = grid->GetCellData() ? grid->GetCellData()->GetArray("LAYER") : nullptr;
    if (!layerArr)
    {
        solverInfo(nullptr, QStringLiteral("按网格分层生成开挖级"),
                   QStringLiteral("当前网格不包含 LAYER 分层字段。"));
        return;
    }

    const int meshDim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const int targetDim = (meshDim == 2) ? 2 : 3;
    QSet<int> negativeLayers;
    const vtkIdType numCells = grid->GetNumberOfCells();
    for (vtkIdType c = 0; c < numCells; ++c)
    {
        vtkCell* cell = grid->GetCell(c);
        if (!cell || cell->GetCellDimension() != targetDim)
            continue;
        const int layer = static_cast<int>(std::llround(layerArr->GetTuple1(c)));
        if (layer < 0)
            negativeLayers.insert(layer);
    }

    if (negativeLayers.isEmpty())
    {
        solverInfo(nullptr, QStringLiteral("按网格分层生成开挖级"),
                   QStringLiteral("当前网格未包含负值开挖分层（LAYER < 0），"
                                  "请手动添加开挖体并选择开挖区域。"));
        return;
    }

    QList<int> sortedLayers = negativeLayers.values();
    std::sort(sortedLayers.begin(), sortedLayers.end(), std::greater<int>()); // -1, -2, -3...

    QHash<int, CaveExcavationBodyPage*> existingByLayer;
    QVector<CaveExcavationBodyPage*> reusableEmptyPages;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (auto* bodyPage = child ? dynamic_cast<CaveExcavationBodyPage*>(child->getPage()) : nullptr)
        {
            if (bodyPage->selectedElementIds().isEmpty())
                reusableEmptyPages.push_back(bodyPage);
            else
                existingByLayer.insert(bodyPage->excavationLayer(), bodyPage);
        }
    }

    int configuredCount = 0;
    for (int layer : sortedLayers)
    {
        CaveExcavationBodyPage* targetPage = existingByLayer.value(layer, nullptr);
        if (!targetPage && !reusableEmptyPages.isEmpty())
        {
            targetPage = reusableEmptyPages.takeFirst();
            targetPage->setExcavationLayer(layer);
        }
        if (!targetPage)
        {
            addCaveExcavationBodyNode(supportNode, false);
            for (ProjectNode* child : supportNode->getChildren())
            {
                if (auto* bodyPage = child
                        ? dynamic_cast<CaveExcavationBodyPage*>(child->getPage())
                        : nullptr)
                {
                    if (!existingByLayer.values().contains(bodyPage)
                        && bodyPage->selectedElementIds().isEmpty())
                    {
                        targetPage = bodyPage;
                        break;
                    }
                }
            }
            if (targetPage)
                targetPage->setExcavationLayer(layer);
        }
        if (!targetPage)
            continue;

        existingByLayer.insert(layer, targetPage);
        QSet<DomainKey> domains;
        domains.insert(DomainKey{QStringLiteral("LAYER"), targetDim, layer});
        targetPage->setSelectedDomainKeys(domains);
        ++configuredCount;
    }

    normalizeChildNodeOrder(supportNode);
    syncChildNodeNames(supportNode);
    if (auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage()))
    {
        int bodyCount = 0;
        for (ProjectNode* c : supportNode->getChildren())
            if (c && c->getPage()
                && c->getPage()->getPageType() == QStringLiteral("CaveExcavationBody"))
                ++bodyCount;
        supportPage->setExcavationLevelCount(qMax(1, bodyCount));
    }
    syncCavernExcavationCoverageHints(supportNode);
    supportNode->setExpanded(true);

    if (auto* out = ServiceRegistry::instance().getService<OutputService>())
    {
        out->outputLog(QStringLiteral("[洞室开挖] 已按网格 LAYER 分层自动生成/配置 %1 级开挖体（层号 %2 ～ %3）。")
                           .arg(configuredCount)
                           .arg(sortedLayers.first())
                           .arg(sortedLayers.last()));
    }
}

void Solver::addCaveBlockPlaneNode(ProjectNode* blockNode, bool setCurrent) const
{
    if (!blockNode)
        return;

    auto* page = new CaveBlockPlanePage();
    page->setBlockGroupId(blockNode->getUuid());
    auto* node = new ProjectNode(QStringLiteral("滑块面"), QUuid::createUuid().toString(), page);
    setupNodeRole(node, "CaveBlockPlane");
    blockNode->addChild(node);
    blockNode->setExpanded(true);
    syncChildNodeNames(blockNode);

    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
    }
}

void Solver::onGeneralStaticAction()
{
    if (!m_root)
        return;
    auto* staticPage = new GeneralStaticWidget();
    const QString analysisName = QStringLiteral("通用静力分析");
    auto* analysisNode = new ProjectNode(analysisName, QUuid::createUuid().toString(), staticPage);
    setupNodeRole(analysisNode, QStringLiteral("GeneralStaticAnalysis"));

    connect(staticPage, &GeneralStaticWidget::computeRequested, this,
            [this, analysisNode]() { onComputeGeneralStatic(analysisNode); });
    connect(staticPage, &GeneralStaticWidget::addLoadRequested, this,
            [this, analysisNode](const QString& kind)
            {
                addStaticLoadNode(analysisNode, kind, true);
            });
    connectStopRequest(staticPage);

    m_root->addChild(analysisNode);
    analysisNode->setExpanded(true);
    syncAnalysisNodeNames();
    syncGeneralStaticLoadSummary(analysisNode);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

ProjectNode* Solver::resolveOrCreateAnalysisNode(const QString& kind,
                                                 const std::function<void()>& createAction)
{
    if (!m_root)
        return nullptr;

    if (QTreeWidget* tree = m_root->treeWidget())
    {
        if (auto* current = dynamic_cast<ProjectNode*>(tree->currentItem()))
        {
            if (ProjectNode* owner = topLevelAnalysisNode(current))
            {
                if (owner->data(0, ProjectNode::RoleKind).toString() == kind)
                    return owner;
            }
        }
    }

    for (ProjectNode* child : m_root->getChildren())
    {
        if (child && child->data(0, ProjectNode::RoleKind).toString() == kind)
            return child;
    }

    if (createAction)
        createAction();

    ProjectNode* lastCreated = nullptr;
    for (ProjectNode* child : m_root->getChildren())
    {
        if (child && child->data(0, ProjectNode::RoleKind).toString() == kind)
            lastCreated = child;
    }
    return lastCreated;
}

void Solver::addStaticLoadNode(ProjectNode* analysisNode, const QString& kind, bool setCurrent)
{
    if (!isStaticLoadNodeKind(kind))
        return;
    auto* pf = ServiceRegistry::instance().getService<PhysicalFieldService>();
    if (!pf)
        return;

    if (!analysisNode)
    {
        analysisNode = resolveOrCreateAnalysisNode(
            QStringLiteral("GeneralStaticAnalysis"), [this]() { onGeneralStaticAction(); });
    }
    if (!analysisNode)
        return;

    ProjectNode* loadNode = pf->createStaticLoadNode(kind, solverNodeBaseTitle(kind));
    if (!loadNode)
        return;
    setupNodeRole(loadNode, kind);
    analysisNode->addChild(loadNode);
    normalizeChildNodeOrder(analysisNode);
    syncChildNodeNames(analysisNode);
    syncGeneralStaticLoadSummary(analysisNode);
    analysisNode->setExpanded(true);
    if (setCurrent)
    {
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(loadNode);
    }
}

void Solver::syncGeneralStaticLoadSummary(ProjectNode* analysisNode) const
{
    if (!analysisNode)
        return;
    auto* staticPage = dynamic_cast<GeneralStaticWidget*>(analysisNode->getPage());
    if (!staticPage)
        return;

    QStringList titles;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (!child)
            continue;
        if (isStaticLoadNodeKind(child->data(0, ProjectNode::RoleKind).toString()))
            titles.push_back(child->text(0));
    }
    staticPage->setLoadSummary(titles);
}

void Solver::onSeepageAction()
{
    if (!m_root)
        return;
    auto* seepagePage = new SeepageWidget();
    const QString analysisName = QStringLiteral("渗流分析");
    auto* analysisNode = new ProjectNode(analysisName, QUuid::createUuid().toString(), seepagePage);
    setupNodeRole(analysisNode, "SeepageAnalysis");

    connect(seepagePage, &SeepageWidget::computeRequested, this,
            [this, analysisNode]()
            {
                onComputeSeepage(analysisNode);
             });
    connect(seepagePage, &SeepageWidget::requirementsChanged, this,
            [this, analysisNode]() { syncSeepageConditionalNodes(analysisNode); });
    connect(seepagePage, &SeepageWidget::navigateToBoundaryRequested, this,
            [this, analysisNode](const QString& pageType)
            {
                navigateToChildByPageType(analysisNode, pageType);
            });
    connectStopRequest(seepagePage);

    auto addBoundary = [&](const QString& name, const QString& pageType,
                           const QString& fileName) -> SeepageBoundaryPage*
    {
        auto* page = new SeepageBoundaryPage(pageType, name, fileName);
        auto* node = new ProjectNode(name, QUuid::createUuid().toString(), page);
        setupNodeRole(node,
                      pageType == QStringLiteral("SeepageBoundaryNaturalSeepage")
                          ? QStringLiteral("SeepageNaturalBoundary")
                          : QStringLiteral("SeepageBoundary"));
        analysisNode->addChild(node);
        connectBoundaryStatus(node);
        return page;
    };

    SeepageBoundaryPage* upstreamPage =
        addBoundary("上游渗流边界", "SeepageBoundaryUpstreamWater", "JD_UPSEEP.DAT");
    SeepageBoundaryPage* downstreamPage =
        addBoundary("下游渗流边界", "SeepageBoundaryDownstreamWater", "JD_DWSEEP.DAT");
    addBoundary("天然渗流初始面", "SeepageBoundaryNaturalSeepage", "JDFREE.DAT");
    {
        auto* page = new SeepageBoundaryPage("SeepageBoundaryDrainWell", "排水井区域",
                                             "JDJING.DAT", nullptr, true);
        auto* node = new ProjectNode("排水井区域", QUuid::createUuid().toString(), page);
        setupNodeRole(node, "SeepageBoundary");
        analysisNode->addChild(node);
        connectBoundaryStatus(node);
    }

    seepagePage->setBoundaryPages(upstreamPage, downstreamPage);

    m_root->addChild(analysisNode);
    analysisNode->setExpanded(true);
    syncChildNodeNames(analysisNode);
    syncAnalysisNodeNames();
    syncSeepageConditionalNodes(analysisNode);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

void Solver::onStressStrainAction()
{
    if (!m_root)
        return;
    auto* stressPage = new DamAnalysisWidget();
    const QString analysisName = QStringLiteral("土石坝分析");
    auto* analysisNode = new ProjectNode(analysisName, QUuid::createUuid().toString(), stressPage);
    setupNodeRole(analysisNode, "DamAnalysis");

    connect(stressPage, &DamAnalysisWidget::computeRequested, this,
            [this, analysisNode]()
            {
                onComputeStressStrain(analysisNode);
             });
    connect(stressPage, &DamAnalysisWidget::requirementsChanged, this,
            [this, analysisNode]() { syncDamConditionalNodes(analysisNode); });
    connect(stressPage, &DamAnalysisWidget::navigateToNodeRequested, this,
            [this, analysisNode](const QString& pageType)
            {
                navigateToChildByPageType(analysisNode, pageType);
            });
    connectDamLayerUpdates(stressPage, analysisNode);
    connectStopRequest(stressPage);

    auto addBoundary = [&](const QString& name, const QString& pageType, const QString& fileName)
    {
        auto* page = new StressBoundaryPage(pageType, name, fileName);
        auto* node = new ProjectNode(name, QUuid::createUuid().toString(), page);
        setupNodeRole(node, "StressBoundary");
        analysisNode->addChild(node);
        connectBoundaryStatus(node);
    };

    addBoundary("上游水压力作用面", "StressBoundaryDamUpstream", "FA_DAMUP.DAT");
    addBoundary("坝基扬压力作用面", "StressBoundaryDamBase", "FA_DAMBASE.DAT");

    auto* iceRegionPage =
        new SeepageBoundaryPage("DamIceRegion", "结冰区域", "JMFW.DAT", nullptr, true);
    auto* iceRegionNode =
        new ProjectNode("结冰区域", QUuid::createUuid().toString(), iceRegionPage);
    setupNodeRole(iceRegionNode, "DamIceRegion");
    analysisNode->addChild(iceRegionNode);
    connectBoundaryStatus(iceRegionNode);

    addFillStorageCycleNode(analysisNode, false);
    addDamDynamicAnalysisNode(analysisNode, false);
    syncDamAnalysisMCase(analysisNode);

    m_root->addChild(analysisNode);
    analysisNode->setExpanded(true);
    syncAnalysisNodeNames();
    syncDamConditionalNodes(analysisNode);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

void Solver::onCaveExcavationAction()
{
    if (!m_root)
        return;
    auto* cavePage = new CaveExcavationWidget();
    const QString analysisName = QStringLiteral("洞室开挖工程");
    auto* analysisNode = new ProjectNode(analysisName, QUuid::createUuid().toString(), cavePage);
    setupNodeRole(analysisNode, "CaveExcavationAnalysis");
    connectCaveOverview(cavePage, analysisNode);

    addGeoStressRegressionNode(analysisNode, false);
    addCaveSupportComputationNode(analysisNode, false);
    refreshCaveOverview(cavePage, analysisNode);

    m_root->addChild(analysisNode);
    analysisNode->setExpanded(true);
    syncAnalysisNodeNames();
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

void Solver::onCaveBlockStabilityAction()
{
    if (!m_root)
        return;
    auto* blockPage = new CaveBlockStabilityWidget();
    const QString analysisName = QStringLiteral("块体稳定分析");
    auto* analysisNode = new ProjectNode(analysisName, QUuid::createUuid().toString(), blockPage);
    blockPage->setBlockGroupId(analysisNode->getUuid());
    setupNodeRole(analysisNode, "CaveBlockStabilityAnalysis");

    connect(blockPage, &CaveBlockStabilityWidget::computeRequested, this,
            [this, analysisNode]()
            {
                onComputeCaveBlockStability(analysisNode);
            });
            connectStopRequest(blockPage);

    addCaveBlockPlaneNode(analysisNode, false);

    m_root->addChild(analysisNode);
    analysisNode->setExpanded(true);
    syncAnalysisNodeNames();
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

void Solver::onSlopeStabilityAction()
{
    if (!m_root)
        return;
    auto* slopePage = new SlopeStabilityWidget();
    const QString analysisName = QStringLiteral("边坡分析");
    auto* analysisNode = new ProjectNode(analysisName, QUuid::createUuid().toString(), slopePage);
    setupNodeRole(analysisNode, "SlopeStabilityAnalysis");

    connect(slopePage, &SlopeStabilityWidget::computeRequested, this,
            [this, analysisNode]()
            {
                onComputeSlopeStability(analysisNode);
            });
    connectSlopeExcavationSignals(slopePage, analysisNode);
    connect(slopePage, &SlopeStabilityWidget::navigateToChildRequested, this,
            [this, analysisNode](const QString& pageType)
            {
                navigateToChildByPageType(analysisNode, pageType);
            });
    connect(slopePage, &SlopeStabilityWidget::limitEquilibriumRequested, this,
            &Solver::onSpecificationCheckAction);
    connectStopRequest(slopePage);

    syncQuietBoundaryNode(analysisNode);
    syncSlopeExcavationNodes(analysisNode, false);
    m_root->addChild(analysisNode);
    analysisNode->setExpanded(true);
    syncAnalysisNodeNames();
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

void Solver::addSlopeLimitSectionNode(ProjectNode* analysisNode, bool setCurrent) const
{
    if (!analysisNode)
        return;

    if (findChildByPageType(analysisNode, QStringLiteral("SlopeLimitEquilibriumSection")))
        return;

    auto* settingsPage = dynamic_cast<SlopeStandardAnalysisWidget*>(analysisNode->getPage());
    if (!settingsPage)
        return;

    const QString uuid = QUuid::createUuid().toString();
    auto* page = new SlopeStandardAnalysisWidget(
        analysisNode->getUuid(), QJsonArray(), QString(), QString(), QString(), nullptr, true,
        SlopeStandardAnalysisWidget::PageRole::SectionEditor, settingsPage->sharedState());
    auto* node = new ProjectNode(QStringLiteral("断面"), uuid, page);
    setupNodeRole(node, QStringLiteral("SlopeLimitEquilibriumSection"));
    connectSlopeLimitNavigation(page, analysisNode);
    analysisNode->addChild(node);
    analysisNode->setExpanded(true);
    if (setCurrent)
        if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
            pm->setCurrentItem(node);
}

void Solver::duplicateSlopeLimitAnalysisNode(ProjectNode* analysisNode)
{
    if (!m_root || !analysisNode)
        return;
    auto* sourcePage = dynamic_cast<SlopeStandardAnalysisWidget*>(analysisNode->getPage());
    if (!sourcePage)
        return;

    QJsonObject state = sourcePage->saveJson();
    state[QStringLiteral("last_job")] = QString();
    QJsonArray cases = state.value(QStringLiteral("cases")).toArray();
    for (int i = 0; i < cases.size(); ++i)
    {
        QJsonObject one = cases.at(i).toObject();
        one[QStringLiteral("last_job")] = QString();
        cases[i] = one;
    }
    state[QStringLiteral("cases")] = cases;

    const QString uuid = QUuid::createUuid().toString();
    auto sharedState = std::make_shared<QJsonObject>();
    auto* page = new SlopeStandardAnalysisWidget(
        uuid, QJsonArray(), QString(), QString(), QString(), nullptr, true,
        SlopeStandardAnalysisWidget::PageRole::AnalysisSettings, sharedState);
    page->loadJson(state);
    auto* node = new ProjectNode(QStringLiteral("极限平衡"), uuid, page);
    setupNodeRole(node, QStringLiteral("SlopeLimitEquilibriumAnalysis"));
    connectSlopeLimitResultForwarder(page, node);
    connectSlopeLimitNavigation(page, node);
    m_root->addChild(node);
    addSlopeLimitSectionNode(node, false);
    node->setExpanded(true);
    syncAnalysisNodeNames();
    refreshRootOverview();
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(node);
}

void Solver::onSpecificationCheckAction()
{
    if (!m_root)
        return;

    const QString uuid = QUuid::createUuid().toString();
    auto sharedState = std::make_shared<QJsonObject>();
    auto* page = new SlopeStandardAnalysisWidget(
        uuid, QJsonArray(), QString(), QString(), QString(), nullptr, true,
        SlopeStandardAnalysisWidget::PageRole::AnalysisSettings, sharedState);
    auto* analysisNode = new ProjectNode(QStringLiteral("极限平衡"), uuid, page);
    setupNodeRole(analysisNode, QStringLiteral("SlopeLimitEquilibriumAnalysis"));

    connectSlopeLimitResultForwarder(page, analysisNode);
    connectSlopeLimitNavigation(page, analysisNode);

    m_root->addChild(analysisNode);
    addSlopeLimitSectionNode(analysisNode, false);
    analysisNode->setExpanded(true);
    syncAnalysisNodeNames();
    refreshRootOverview();
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(analysisNode);
}

void Solver::onComputeSeepage(ProjectNode* analysisNode)
{
    try
    {
    if (m_batchActive && !m_batchDispatching)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止当前批量计算。"));
        return;
    }
    m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    auto* seepagePage = dynamic_cast<SeepageWidget*>(analysisNode ? analysisNode->getPage() : nullptr);
    QString parameterError;
    if (!seepagePage || !seepagePage->validateInputs(&parameterError))
    {
        solverWarning(
            nullptr, QStringLiteral("请完善渗流设置"),
            parameterError.isEmpty()
                ? QStringLiteral("当前渗流设置未正确加载。请重新打开工程后再试。")
                : parameterError);
        return;
    }
    syncSeepageConditionalNodes(analysisNode);

    QStringList missingBoundaries;
    auto requireBoundary = [&](const QString& type, const QString& title, bool required)
    {
        if (!required)
            return;
        ProjectNode* node = findChildByPageType(analysisNode, type);
        auto* page = node ? dynamic_cast<SeepageBoundaryPage*>(node->getPage()) : nullptr;
        if (!page || page->selectionCount() <= 0)
            missingBoundaries << title;
    };
    requireBoundary(QStringLiteral("SeepageBoundaryUpstreamWater"),
                    QStringLiteral("上游渗流边界"), true);
    requireBoundary(QStringLiteral("SeepageBoundaryDownstreamWater"),
                    QStringLiteral("下游渗流边界"), true);
    requireBoundary(QStringLiteral("SeepageBoundaryDrainWell"),
                    QStringLiteral("排水井区域"), seepagePage->drainWellEnabled());
    if (!missingBoundaries.isEmpty())
    {
        solverWarning(
            nullptr, QStringLiteral("请完善边界设置"),
            QStringLiteral("以下边界尚未选择：\n%1")
                .arg(missingBoundaries.join(QLatin1Char('\n'))));
        return;
    }

    QMap<int, SeepageBoundaryPage::NaturalFreeEntry> mergedNaturalEntries;
    if (seepagePage->effectiveNaturalFreeSurfaceEnabled())
    {
        QStringList naturalErrors;
        int naturalBoundaryCount = 0;
        for (ProjectNode* child : analysisNode->getChildren())
        {
            auto* naturalPage = child
                ? dynamic_cast<SeepageBoundaryPage*>(child->getPage()) : nullptr;
            if (!naturalPage || naturalPage->getPageType()
                                    != QStringLiteral("SeepageBoundaryNaturalSeepage"))
                continue;

            ++naturalBoundaryCount;
            QString naturalError;
            if (!naturalPage->validateSpecialInputs(&naturalError))
            {
                naturalErrors << QStringLiteral("%1：%2")
                                     .arg(child->text(0), naturalError);
                continue;
            }

            const auto entries = naturalPage->naturalFreeEntries(&naturalError);
            if (!naturalError.isEmpty())
            {
                naturalErrors << QStringLiteral("%1：%2")
                                     .arg(child->text(0), naturalError);
                continue;
            }

            for (const auto& entry : entries)
            {
                auto it = mergedNaturalEntries.find(entry.nodeId);
                if (it == mergedNaturalEntries.end())
                {
                    mergedNaturalEntries.insert(entry.nodeId, entry);
                    continue;
                }

                const bool sameHead = std::abs(it.value().head - entry.head) <= 1.0e-8;
                const bool sameCorrection = it.value().correction == entry.correction;
                if (!sameHead || !sameCorrection)
                {
                    naturalErrors << QStringLiteral(
                        "节点 %1 同时属于多个天然渗流初始面，但水头处理方式不同。")
                                         .arg(entry.nodeId);
                }
            }
        }

        if (naturalBoundaryCount <= 0 || mergedNaturalEntries.isEmpty())
            naturalErrors << QStringLiteral("至少需要设置一个天然渗流初始面。");

        naturalErrors.removeDuplicates();
        if (!naturalErrors.isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("请完善天然渗流初始面"),
                naturalErrors.join(QLatin1Char('\n')));
            return;
        }
    }

    // 纯非稳态计算必须复用当前分析工况自己的初始水头场。
    // 此处不能使用 SolverFilePaths::outputRoot(projectDir)：beginCommonCompute() 尚未
    // 设置本次运行目录，提前调用会落到工程根目录，可能误判或读取其他工况的旧结果。
    if (seepagePage->computeType() == 2)
    {
        const QString workspaceDir = analysisWorkspace(analysisNode);
        if (workspaceDir.isEmpty()
            || seepagePage->transientInitialStateDirectory(workspaceDir).isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("缺少初始状态"),
                QStringLiteral(
                    "当前工况还没有可用于非稳态计算的初始水头场。\n"
                    "请先选择“稳定渗流”完成一次计算，再切换为“非稳定渗流”；"
                    "也可以直接选择“稳定 + 非稳定”。"));
            return;
        }
    }

    if (!beginCommonCompute(analysisNode, "渗流分析"))
        return;

    const QString runDir = SolverFilePaths::outputRoot(projectDir);
    if (!forceIiinLayersToOne(runDir))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("当前网格不满足渗流计算要求。请检查网格设置后重试。"));
        clearSolverRunDirectory();
        return;
    }

    QFile iautoFile(QDir(SolverFilePaths::outputRoot(projectDir))
                        .absoluteFilePath("MESG_IAUTO.DAT"));
    if (!iautoFile.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("渗流计算数据准备失败。请保存工程后重试。"));
        clearSolverRunDirectory();
        return;
    }
    {
        QTextStream os(&iautoFile);
        os << "4\n";
    }

    bool ok = true;
    QStringList failedFiles;

    // Run the two stages in separate native processes. AUTOSEEP's combined
    // branch reuses global state/file names left by its steady solver.
    if (!seepagePage || !seepagePage->exportIseepDatFile(
            seepagePage->computeType() == 3 ? 1 : 0))
    {
        ok = false;
        failedFiles << QStringLiteral("渗流计算参数");
    }

    // 多个天然渗流初始面在前端独立设置，求解器仍只读取一个 JDFREE.DAT。
    // 这里统一合并，避免各页面依次导出时互相覆盖。
    const QString naturalPath = QDir(SolverFilePaths::outputInputDirectory(projectDir))
                                    .filePath(QStringLiteral("JDFREE.DAT"));
    if (seepagePage->effectiveNaturalFreeSurfaceEnabled())
    {
        QFile naturalFile(naturalPath);
        if (!naturalFile.open(QIODevice::WriteOnly | QIODevice::Text))
        {
            ok = false;
            failedFiles << QStringLiteral("天然渗流初始面");
        }
        else
        {
            QTextStream os(&naturalFile);
            os.setRealNumberNotation(QTextStream::FixedNotation);
            os.setRealNumberPrecision(8);
            os << mergedNaturalEntries.size() << "\n";
            for (auto it = mergedNaturalEntries.constBegin();
                 it != mergedNaturalEntries.constEnd(); ++it)
            {
                const auto& entry = it.value();
                os << entry.nodeId << " " << entry.head << " "
                   << entry.correction << "\n";
            }
        }
    }
    else if (QFile::exists(naturalPath) && !QFile::remove(naturalPath))
    {
        ok = false;
        failedFiles << QStringLiteral("天然渗流初始面数据");
    }

    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* boundaryPage = dynamic_cast<SeepageBoundaryPage*>(child->getPage());
        if (!boundaryPage)
            continue;

        const QString type = boundaryPage->getPageType();
        if (type == QStringLiteral("SeepageBoundaryNaturalSeepage"))
            continue; // 已在上方统一合并导出
        if (type == QStringLiteral("SeepageBoundaryDrainWell") && !seepagePage->drainWellEnabled())
            continue;

        const bool oneOk = boundaryPage->exportDatFile();
        ok = ok && oneOk;
        if (!oneOk)
            failedFiles << child->getName();
    }

    if (ok)
    {
        if (launchSolverExecutable(analysisNode, "渗流分析"))
        {
            if (seepagePage->computeType() == 3)
                m_seepageContinuationUuid = analysisNode->getUuid();
        }
    }
    else
    {
        clearSolverRunDirectory();
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("以下设置未能用于计算：\n%1\n请检查后重试。")
                .arg(failedFiles.join(QLatin1Char('\n'))));
    }
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "渗流分析计算失败:" << e.what();
    }
}

void Solver::onComputeStressStrain(ProjectNode* analysisNode)
{
    try
    {
    if (m_batchActive && !m_batchDispatching)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止当前批量计算。"));
        return;
    }
    m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    auto* stressPage = dynamic_cast<DamAnalysisWidget*>(analysisNode ? analysisNode->getPage() : nullptr);
    if (!stressPage)
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("当前土石坝设置未正确加载。请重新打开工程后再试。"));
        return;
    }
    syncDamConditionalNodes(analysisNode);
    auto* dynamicNode = findChildByPageType(analysisNode, QStringLiteral("DamDynamicAnalysis"));
    auto* dynamicPage = dynamicNode
        ? dynamic_cast<DamDynamicAnalysisPage*>(dynamicNode->getPage()) : nullptr;
    if (stressPage->dynamicAnalysisEnabled())
    {
        if (!dynamicPage)
        {
            solverWarning(nullptr, QStringLiteral("请完善动力分析"),
                                 QStringLiteral("当前工况缺少“动力分析”子节点，请重新打开工程。"));
            return;
        }
        QString dynamicError;
        if (!dynamicPage->validateInputs(&dynamicError))
        {
            solverWarning(nullptr, QStringLiteral("请完善动力分析"), dynamicError);
            return;
        }
    }
    QString parameterError;
    if (!stressPage->prepareConstructionLayers(&parameterError) || !stressPage->validateInputs(&parameterError))
    {
        solverWarning(nullptr, QStringLiteral("请完善土石坝设置"), parameterError);
        return;
    }

    bool needsFaceBoundary = false;
    bool needsBaseBoundary = false;
    int cycleIndex = 0;
    QVector<FillStorageCyclePage*> cyclePages;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* cycle = child ? dynamic_cast<FillStorageCyclePage*>(child->getPage()) : nullptr;
        if (!cycle)
            continue;
        cyclePages.push_back(cycle);
        ++cycleIndex;
        QString error;
        if (!cycle->validateInputs(&error))
        {
            solverWarning(
                nullptr, QStringLiteral("请完善填筑蓄水"),
                error);
            return;
        }
        needsFaceBoundary = needsFaceBoundary || (!stressPage->dynamicOnlyEnabled() && cycle->usesDamFacePressure());
        needsBaseBoundary = needsBaseBoundary || (!stressPage->dynamicOnlyEnabled() && stressPage->damType() != 4 && cycle->usesDamBaseUplift());
    }
    if (cycleIndex == 0)
    {
        solverWarning(
            nullptr, QStringLiteral("缺少填筑蓄水设置"),
            QStringLiteral("当前土石坝工况缺少“填筑蓄水”子节点。"));
        return;
    }
    if (cyclePages.size() > 99)
    {
        solverWarning(
            nullptr, QStringLiteral("工况数量超限"),
            QStringLiteral("单个土石坝分析最多支持 99 个工况。"));
        return;
    }

    // 求解器的无浸润骤降分支把初始状态固定指向 CASE##FILL##，
    // 且 FILL 后缀错误地使用 ICASE。只有“循环数 = 工况号”且对应 FILL 实际存在时才安全。
    for (int i = 0; i < cyclePages.size(); ++i)
    {
        FillStorageCyclePage* cycle = cyclePages.at(i);
        const int caseIndex = i + 1;
        if (cycle && cycle->usesWaterDrop() && !cycle->usesWetting()
            && (cycle->cycleCount() != caseIndex
                || !cycle->hasEffectiveWaterFill(caseIndex)
                || cycle->lastCycleHasReservoirCreep()))
        {
            solverWarning(
                nullptr, QStringLiteral("水位骤降计算限制"),
                QStringLiteral("第 %1 个工况的水位骤降与当前施工阶段冲突。"
                               "请检查蓄水、浸润和流变设置。")
                    .arg(caseIndex));
            return;
        }
    }

    const bool hasModal = dynamicPage && dynamicPage->usesModalAnalysis();
    const bool hasWave = dynamicPage && dynamicPage->usesWaveAnalysis();
    if (stressPage->dynamicOnlyEnabled() && !hasModal && !hasWave)
    {
        solverWarning(
            nullptr, QStringLiteral("请设置动力分析"),
            QStringLiteral("当前选择了“仅动力计算”，但“动力分析”中没有启用模态分析或地震波时程分析。"));
        return;
    }
    stressPage->setModalAnalysisRequired(hasModal);

    // 地震加速度表由“约束与荷载”统一维护；动力工况只通过 IFWAVE 决定是否使用。
    // 在生成求解文件前直接校验页面数据，避免没有/重复/空表时直到 Fortran 阶段才报错。
    if (hasWave)
    {
        auto* physicalFieldService =
            ServiceRegistry::instance().getService<PhysicalFieldService>();
        QString waveError;
        if (!physicalFieldService
            || !physicalFieldService->validateSeismicAcceleration(&waveError))
        {
            if (waveError.isEmpty())
                waveError = QStringLiteral("无法读取“约束与荷载”中的地震加速度设置。");
            solverWarning(
                nullptr, QStringLiteral("请设置地震加速度"),
                QStringLiteral("%1\n\n请在“约束与荷载 → 地震加速度”中检查后重试。")
                    .arg(waveError));
            return;
        }
    }

    // 结冰分支同样把初始状态固定指向 CASE(ICASE)FILL(ICASE)，并且不会继承
    // 后续 WETT / DROP / 最后一循环 FLIU。只允许求解器能够明确闭环的组合。
    if (stressPage->freezeThawEnabled())
    {
        for (int i = 0; i < cyclePages.size(); ++i)
        {
            const FillStorageCyclePage* cycle = cyclePages.at(i);
            const int caseIndex = i + 1;
            const int lastCycle = cycle ? cycle->cycleCount() : 0;
            const bool supported =
                cycle && lastCycle >= 1
                && cycle->hasEffectiveWaterFill(lastCycle)
                && !cycle->usesWetting()
                && !cycle->usesWaterDrop()
                && !cycle->lastCycleHasReservoirCreep();
            if (!supported)
            {
                solverWarning(
                    nullptr, QStringLiteral("结冰区域计算限制"),
                    QStringLiteral("第 %1 个工况的结冰变形与当前施工阶段冲突。"
                                   "请确保结冰前已完成蓄水，并关闭浸润变形、水位骤降和蓄水期流变。")
                        .arg(caseIndex));
                return;
            }
        }
    }

    const bool hasCreep = std::any_of(
        cyclePages.cbegin(), cyclePages.cend(),
        [](const FillStorageCyclePage* cycle)
        {
            return cycle && cycle->hasCreepCalculation();
        });
    if (hasCreep)
    {
        bool creepDtOk = false;
        const double creepDt = stressPage->creepTimeStep(&creepDtOk);
        if (!creepDtOk || !std::isfinite(creepDt) || creepDt <= 0.0)
        {
            solverWarning(
                nullptr, QStringLiteral("请完善流变设置"),
                QStringLiteral("已启用填筑期或蓄水期流变，蠕变计算时间步长必须大于 0。"));
            return;
        }
    }

    QStringList missingNodes;
    auto requireStressBoundary = [&](const QString& type, const QString& title, bool required)
    {
        if (!required)
            return;
        ProjectNode* node = findChildByPageType(analysisNode, type);
        auto* page = node ? dynamic_cast<StressBoundaryPage*>(node->getPage()) : nullptr;
        if (!page || page->selectionCount() <= 0)
            missingNodes << title;
    };
    requireStressBoundary(QStringLiteral("StressBoundaryDamUpstream"),
                          QStringLiteral("上游水压力作用面"), needsFaceBoundary);
    requireStressBoundary(QStringLiteral("StressBoundaryDamBase"),
                          QStringLiteral("坝基扬压力作用面"), needsBaseBoundary);
    if (stressPage->freezeThawEnabled())
    {
        ProjectNode* node = findChildByPageType(analysisNode, QStringLiteral("DamIceRegion"));
        auto* page = node ? dynamic_cast<SeepageBoundaryPage*>(node->getPage()) : nullptr;
        if (!page || page->selectionCount() <= 0)
            missingNodes << QStringLiteral("结冰区域");
    }
    if (!missingNodes.isEmpty())
    {
        solverWarning(
            nullptr, QStringLiteral("请完善区域设置"),
            QStringLiteral("以下区域尚未选择：\n%1")
                .arg(missingNodes.join(QLatin1Char('\n'))));
        return;
    }
    // 静力->动力材料关系属于当前土石坝工况的“动力分析”子节点。
    QMap<int, int> dynamicSourceByMaterial; // key=动力材料，value=静力材料
    if (dynamicPage)
    {
        for (const auto& mapping : dynamicPage->activeDynamicMaterialMappings())
            dynamicSourceByMaterial.insert(mapping.second, mapping.first);
    }

    if (!beginCommonCompute(analysisNode, "土石坝分析", dynamicSourceByMaterial))
        return;

    if (hasWave)
    {
        const QString inputDir = SolverFilePaths::outputInputDirectory(projectDir);
        QStringList invalidWaveFiles;
        for (const QString& name : {QStringLiteral("WAVE-AX.DAT"),
                                    QStringLiteral("WAVE-AY.DAT"),
                                    QStringLiteral("WAVE-AZ.DAT")})
        {
            QString detail;
            if (!waveInputHasSamples(QDir(inputDir).filePath(name), &detail))
                invalidWaveFiles << QStringLiteral("%1：%2").arg(name, detail);
        }
        if (!invalidWaveFiles.isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("地震波数据生成失败"),
                QStringLiteral("地震加速度已通过页面校验，但生成的求解输入仍存在问题：\n%1\n\n"
                               "请返回“约束与荷载 → 地震加速度”检查数据。")
                    .arg(invalidWaveFiles.join(QLatin1Char('\n'))));
            clearSolverRunDirectory();
            return;
        }
    }

    for (int i = 0; i < cyclePages.size(); ++i)
    {
        QString associationError;
        if (!prepareDamSeepageFiles(
                cyclePages.at(i), i + 1, projectDir, &associationError))
        {
            solverWarning(
                nullptr, QStringLiteral("渗流结果关联失败"),
                associationError);
            clearSolverRunDirectory();
            return;
        }
    }

    QVector<QPair<int, int>> fillLayerRanges;
    for (FillStorageCyclePage* cycle : std::as_const(cyclePages))
        fillLayerRanges += cycle->fillLayerRanges();

    QString damLayerError;
    const QString damIiinPath =
        QDir(SolverFilePaths::outputInputDirectory(projectDir))
            .filePath(QStringLiteral("IIIN.DAT"));
    if (!validateDamFillRanges(damIiinPath, fillLayerRanges, &damLayerError))
    {
        solverWarning(
            nullptr, QStringLiteral("请检查施工分层"), damLayerError);
        clearSolverRunDirectory();
        return;
    }

    DamLayerSummary damLayerSummary;
    if (stressPage->freezeThawEnabled() && readDamLayerSummary(damIiinPath, &damLayerSummary, nullptr))
    {
        for (int i = 0; i < cyclePages.size(); ++i)
        {
            const auto ranges = cyclePages.at(i)->fillLayerRanges();
            if (!ranges.isEmpty() && ranges.last().second < damLayerSummary.maximumDamLayer)
            {
                solverWarning(
                    nullptr, QStringLiteral("结冰区域计算限制"),
                    QStringLiteral("第 %1 个工况启用了结冰变形，求解器要求末循环必须填筑至最高层（第 %2 层），"
                                   "当前仅填筑至第 %3 层。")
                        .arg(i + 1)
                        .arg(damLayerSummary.maximumDamLayer)
                        .arg(ranges.last().second));
                clearSolverRunDirectory();
                return;
            }
        }
    }
    if (!readDamLayerSummary(damIiinPath, &damLayerSummary, &damLayerError))
    {
        solverWarning(
            nullptr, QStringLiteral("请检查施工分层"), damLayerError);
        clearSolverRunDirectory();
        return;
    }

    auto withTrailingNativeSeparator = [](QString path)
    {
        path = QDir::toNativeSeparators(path);
        const QChar separator = QDir::separator();
        if (!path.endsWith(separator))
            path.append(separator);
        return path;
    };
    const QDir damRunRoot(SolverFilePaths::outputRoot(projectDir));
    for (int i = 0; i < cyclePages.size(); ++i)
    {
        FillStorageCyclePage* cycle = cyclePages.at(i);
        cycle->clearPreparedDynamicStateDirectory();
        QString stateDirectoryName =
            cycle->finalStaticStateDirectoryName(i + 1, damLayerSummary.maximumDamLayer);
        // 求解器先执行结冰变形，再进入模态/地震波分支。结冰启用时，动力初始状态
        // 应继承本工况 DICE 的结果，而不是回退到结冰前的 FILL 状态。
        auto twoDigits = [](int value)
        {
            return value > 0 && value < 10
                       ? QStringLiteral("0%1").arg(value)
                       : QString::number(value);
        };
        if (stressPage->freezeThawEnabled())
        {
            const QString caseCode = twoDigits(i + 1);
            const QString circleCode = twoDigits(qMax(1, cycle->cycleCount()));
            stateDirectoryName =
                QStringLiteral("CASE%1DICE%2").arg(caseCode, circleCode);
        }
        if (stateDirectoryName.isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("无法确定动力初始状态"),
                QStringLiteral("第 %1 个工况没有形成可用于动力计算的静力状态，请检查施工阶段设置。")
                    .arg(i + 1));
            clearSolverRunDirectory();
            return;
        }
        if ((hasModal || hasWave)
            && stateDirectoryName == QStringLiteral("DISK00"))
        {
            solverWarning(
                nullptr, QStringLiteral("缺少动力初始状态"),
                QStringLiteral("第 %1 个工况启用了动力分析，但施工序列没有形成坝体静力结果。")
                    .arg(i + 1));
            clearSolverRunDirectory();
            return;
        }

        const QString dynamicStatePath = damRunRoot.filePath(stateDirectoryName);
        if (stressPage->dynamicOnlyEnabled()
            && (hasModal || hasWave))
        {
            QString sourcePath = dynamicStatePath;
            QString sourceDescription = stateDirectoryName;

            // 仅动力 + 结冰时，求解器会在进入动力分支前从固定 FILL 入口
            // 重新形成 DICE；若已有 DICE 可直接使用，否则检查它所依赖的 FILL。
            if (stressPage->freezeThawEnabled() && !QDir(sourcePath).exists())
            {
                const QString caseCode = twoDigits(i + 1);
                const QString circleCode = twoDigits(qMax(1, cycle->cycleCount()));
                sourceDescription = QStringLiteral("CASE%1FILL%2").arg(caseCode, circleCode);
                sourcePath = damRunRoot.filePath(sourceDescription);
            }

            const QDir sourceDir(sourcePath);
            QStringList missingStateFiles;
            const QStringList requiredStateFiles =
                stressPage->freezeThawEnabled() && sourceDescription.contains(QStringLiteral("FILL"))
                    ? QStringList{QStringLiteral("IIDISP.TXT"),
                                  QStringLiteral("ISGMAR.TXT"),
                                  QStringLiteral("IIICMM.TXT")}
                    : QStringList{QStringLiteral("ISGMAR.TXT"),
                                  QStringLiteral("IIICMM.TXT")};
            if (!sourceDir.exists())
            {
                missingStateFiles << QStringLiteral("结果目录不存在");
            }
            else
            {
                for (const QString& fileName : requiredStateFiles)
                {
                    const QFileInfo info(sourceDir.filePath(fileName));
                    if (!info.isFile() || info.size() <= 0)
                        missingStateFiles << fileName;
                }
            }

            if (!missingStateFiles.isEmpty())
            {
                solverWarning(
                    nullptr, QStringLiteral("缺少已有静力结果"),
                    QStringLiteral("第 %1 个工况没有可用的前序静力结果。请先用相同工况完成一次静力计算，再运行“仅动力计算”。")
                        .arg(i + 1));
                clearSolverRunDirectory();
                return;
            }
        }

        cycle->setPreparedDynamicStateDirectory(
            withTrailingNativeSeparator(dynamicStatePath));
    }

    QFile iautoFile(QDir(SolverFilePaths::outputRoot(projectDir))
                        .absoluteFilePath("MESG_IAUTO.DAT"));
    if (!iautoFile.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("土石坝计算数据准备失败。请保存工程后重试。"));
        clearSolverRunDirectory();
        return;
    }
    {
        QTextStream os(&iautoFile);
        os << "3\n";
    }

    bool ok = true;
    QStringList failedFiles;

    QString cycleSectionText;
    int mcase = 0;
    QStringList cycleSections;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* fillStorageCyclePage = dynamic_cast<FillStorageCyclePage*>(child->getPage());
        if (!fillStorageCyclePage)
            continue;
        ++mcase;
        cycleSections << fillStorageCyclePage->sectionText(mcase);
    }
    cycleSectionText =
        QStringLiteral("%1    NCASE\n"
                       " ----------------------------------------------\n")
            .arg(mcase)
        + cycleSections.join(QStringLiteral("\n"));
    stressPage->setMCaseCount(mcase);

    if (!stressPage->exportIfillDatFile(mcase, cycleSectionText))
    {
        ok = false;
        failedFiles << "土石坝主控数据";
    }

    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* boundaryPage = dynamic_cast<StressBoundaryPage*>(child->getPage());
        if (!boundaryPage)
            continue;
        if (boundaryPage->getPageType() == QStringLiteral("StressBoundaryDamBase") && !needsBaseBoundary)
        {
            QFile::remove(QDir(SolverFilePaths::outputInputDirectory(projectDir))
                              .filePath(QStringLiteral("FA_DAMBASE.DAT")));
            continue;
        }

        const bool oneOk = boundaryPage->exportDatFile();
        ok = ok && oneOk;
        if (!oneOk)
            failedFiles << child->getName();
    }

    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* iceRegionPage = dynamic_cast<SeepageBoundaryPage*>(child->getPage());
        if (!iceRegionPage || iceRegionPage->getPageType() != QStringLiteral("DamIceRegion"))
            continue;

        if (!stressPage->freezeThawEnabled())
        {
            QFile::remove(QDir(SolverFilePaths::outputInputDirectory(projectDir))
                              .filePath(QStringLiteral("JMFW.DAT")));
            continue;
        }

        const bool oneOk = iceRegionPage->exportDatFile();
        ok = ok && oneOk;
        if (!oneOk)
            failedFiles << child->getName();
    }

    if (ok)
    {
        launchSolverExecutable(analysisNode, "土石坝分析");
    }
    else
    {
        clearSolverRunDirectory();
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("以下设置未能用于计算：\n%1\n请检查后重试。")
                .arg(failedFiles.join(QLatin1Char('\n'))));
    }
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "土石坝分析失败:" << e.what();
    }
}

void Solver::onComputeCaveExcavation(ProjectNode* analysisNode)
{
    try
    {
    if (m_batchActive && !m_batchDispatching)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止当前批量计算。"));
        return;
    }
    clearCaveStageHighlight(true);
    if (m_activeCaveOverviewPage)
        m_activeCaveOverviewPage->clearStageSelection();
    m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();

    // 先收集开挖级，再生成 IIIN/ICAVE。旧代码先导出 IIIN，导致开挖层号来不及写入。
    struct ExcavationBodyItem
    {
        ProjectNode* node = nullptr;
        CaveExcavationBodyPage* page = nullptr;
        int layer = -1;
    };

    CaveSupportComputationPage* supportPage = nullptr;
    CaveCraneBeamAreaPage* craneBeamAreaPage = nullptr;
    StressBoundaryPage* liningInnerBoundaryPage = nullptr;
    StressBoundaryPage* liningOuterBoundaryPage = nullptr;
    QVector<ExcavationBodyItem> excavationBodies;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* candidate = dynamic_cast<CaveSupportComputationPage*>(child->getPage());
        if (!candidate)
            continue;

        supportPage = candidate;
        for (ProjectNode* bodyNode : child->getChildren())
        {
            if (!bodyNode || !bodyNode->getPage())
                continue;
            const QString pageType = bodyNode->getPage()->getPageType();
            if (pageType == QStringLiteral("CaveLiningInnerBoundary"))
                liningInnerBoundaryPage =
                    dynamic_cast<StressBoundaryPage*>(bodyNode->getPage());
            else if (pageType == QStringLiteral("CaveLiningOuterBoundary"))
                liningOuterBoundaryPage =
                    dynamic_cast<StressBoundaryPage*>(bodyNode->getPage());
            else if (pageType == QStringLiteral("CaveCraneBeamArea"))
                craneBeamAreaPage = dynamic_cast<CaveCraneBeamAreaPage*>(bodyNode->getPage());
            else if (auto* bodyPage =
                         dynamic_cast<CaveExcavationBodyPage*>(bodyNode->getPage()))
                excavationBodies.push_back(
                    ExcavationBodyItem{bodyNode, bodyPage, bodyPage->excavationLayer()});
        }
        break;
    }

    if (!supportPage)
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("当前洞室开挖设置未正确加载。请重新打开工程后再试。"));
        return;
    }
    supportPage->setExcavationLevelCount(qMax(1, static_cast<int>(excavationBodies.size())));
    CaveReinforcementFieldPage* reinforcementPage =
        supportPage->reinforcementFieldPage();
    QString caveParameterError;
    if (!supportPage->validateInputs(&caveParameterError))
    {
        solverWarning(nullptr, QStringLiteral("请完善洞室开挖设置"),
                             caveParameterError);
        return;
    }
    const bool caveStaticActive = (supportPage->calculationTypeCode() != 2);
    if (caveStaticActive && supportPage->craneBeamEnabled())
    {
        if (!craneBeamAreaPage)
        {
            solverWarning(
                nullptr, QStringLiteral("请完善吊车梁设置"),
                QStringLiteral("吊车梁区域设置未正确加载。请重新打开工程后再试。"));
            return;
        }
        QString craneError;
        if (craneBeamAreaPage->selectedMaterialIds(&craneError).isEmpty())
        {
            solverWarning(nullptr, QStringLiteral("请完善吊车梁设置"), craneError);
            return;
        }
    }
    if (caveStaticActive && supportPage->liningInnerBoundaryRequired())
    {
        if (!liningInnerBoundaryPage)
        {
            solverWarning(
                nullptr, QStringLiteral("请完善衬砌设置"),
                QStringLiteral("衬砌内边界设置未正确加载。请重新打开工程后再试。"));
            return;
        }
        if (liningInnerBoundaryPage->selectionCount() <= 0)
        {
            QString autoMsg;
            if (liningInnerBoundaryPage->runAutoDetect(&autoMsg))
            {
                qCInfo(caeSolverLog) << autoMsg;
            }
            if (liningInnerBoundaryPage->selectionCount() <= 0)
            {
                solverWarning(
                    nullptr, QStringLiteral("请完善衬砌设置"),
                    autoMsg.isEmpty()
                        ? QStringLiteral("已启用洞内水压，未能自动识别衬砌内边界，请在“衬砌内边界”中手动选择。")
                        : QStringLiteral("已启用洞内水压，未能自动识别衬砌内边界：%1").arg(autoMsg));
                return;
            }
        }
    }
    if (caveStaticActive && supportPage->liningOuterBoundaryRequired())
    {
        if (!liningOuterBoundaryPage)
        {
            solverWarning(
                nullptr, QStringLiteral("请完善衬砌设置"),
                QStringLiteral("衬砌外边界设置未正确加载。请重新打开工程后再试。"));
            return;
        }
        if (liningOuterBoundaryPage->selectionCount() <= 0)
        {
            QString autoMsg;
            if (liningOuterBoundaryPage->runAutoDetect(&autoMsg))
            {
                qCInfo(caeSolverLog) << autoMsg;
            }
            if (liningOuterBoundaryPage->selectionCount() <= 0)
            {
                solverWarning(
                    nullptr, QStringLiteral("请完善衬砌设置"),
                    autoMsg.isEmpty()
                        ? QStringLiteral("已启用衬砌外水压，未能自动识别衬砌外边界，请在“衬砌外边界”中手动选择。")
                        : QStringLiteral("已启用衬砌外水压，未能自动识别衬砌外边界：%1").arg(autoMsg));
                return;
            }
        }
    }
    if (excavationBodies.isEmpty())
    {
        solverWarning(
            nullptr, QStringLiteral("请添加开挖体"),
            QStringLiteral("请至少添加一个开挖体，并选择对应区域。"));
        return;
    }

    QHash<int, QString> ownerByLayer;
    for (const ExcavationBodyItem& body : std::as_const(excavationBodies))
    {
        if (body.layer >= 0)
        {
            solverWarning(
                nullptr, QStringLiteral("请检查开挖顺序"),
                QStringLiteral("“%1”的开挖顺序无效，请从第 1 级开始连续设置。")
                    .arg(body.node ? body.node->text(0) : QStringLiteral("开挖体")));
            return;
        }
        if (ownerByLayer.contains(body.layer))
        {
            solverWarning(
                nullptr, QStringLiteral("请检查开挖顺序"),
                QStringLiteral("“%1”和“%2”使用了同一开挖阶段。每个阶段只保留一个开挖体；"
                               "同一阶段的多个区域请合并到同一个节点。")
                    .arg(ownerByLayer.value(body.layer),
                         body.node ? body.node->text(0) : QStringLiteral("开挖体")));
            return;
        }
        ownerByLayer.insert(
            body.layer, body.node ? body.node->text(0) : QStringLiteral("开挖体"));
    }

    std::stable_sort(excavationBodies.begin(), excavationBodies.end(),
                     [](const ExcavationBodyItem& lhs, const ExcavationBodyItem& rhs)
                     {
                         return lhs.layer > rhs.layer; // -1、-2、-3……
                     });
    for (int index = 0; index < excavationBodies.size(); ++index)
    {
        const int expectedLayer = -(index + 1);
        if (excavationBodies[index].layer != expectedLayer)
        {
            solverWarning(
                nullptr, QStringLiteral("请检查开挖顺序"),
                QStringLiteral("开挖阶段必须从第 1 级开始连续设置，不能跳级。"));
            return;
        }
    }

    const int caveCalculationType = supportPage->calculationTypeCode();
    const int caveLoadMethod = supportPage->excavationLoadMethodCode();
    if (caveCalculationType < 1 || caveCalculationType > 3)
    {
        solverWarning(
            nullptr, QStringLiteral("请检查计算类型"),
            QStringLiteral("请选择静力、动力或静力与动力组合计算。"));
        return;
    }
    if (caveLoadMethod < 1 || caveLoadMethod > 2)
    {
        solverWarning(
            nullptr, QStringLiteral("请检查开挖荷载"),
            QStringLiteral("请选择按开挖面或按开挖单元施加开挖荷载。"));
        return;
    }

    auto* caveMeshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    vtkSmartPointer<vtkUnstructuredGrid> caveGrid =
        caveMeshSvc ? caveMeshSvc->getVtkUnstructuredGridSolid() : nullptr;
    if (!caveGrid || caveGrid->GetNumberOfCells() <= 0)
        caveGrid = caveMeshSvc ? caveMeshSvc->getVtkUnstructuredGrid() : nullptr;

    bool hasTetrahedron = false;
    if (caveGrid)
    {
        for (vtkIdType cid = 0; cid < caveGrid->GetNumberOfCells(); ++cid)
        {
            vtkCell* cell = caveGrid->GetCell(cid);
            if (cell && cell->GetCellDimension() == 3 && cell->GetCellType() == VTK_TETRA)
            {
                hasTetrahedron = true;
                break;
            }
        }
    }
    if (hasTetrahedron)
    {
        qCWarning(caeSolverLog) << "cave excavation continues with four-node tetrahedral cells";
    }

    const QDir projectRoot(QDir(projectDir).absolutePath());
    const QDir workspaceDir(analysisWorkspace(analysisNode));
    // SOLVER AUTOCAVE unconditionally copies both ISGMAR.TXT and MODSTR.TXT from GEOSTR.
    for (const QString& reqStress : {QStringLiteral("GEOSTR/MODSTR.TXT"),
                                     QStringLiteral("GEOSTR/ISGMAR.TXT")})
    {
        const QFileInfo wsInfo(workspaceDir.filePath(reqStress));
        const QFileInfo rootInfo(projectRoot.filePath(reqStress));
        const bool wsOk = wsInfo.isFile() && wsInfo.size() > 0;
        const bool rootOk = rootInfo.isFile() && rootInfo.size() > 0;
        if (!wsOk && !rootOk)
        {
            solverWarning(
                nullptr, QStringLiteral("缺少初始地应力"),
                QStringLiteral("当前工程缺少完整的初始地应力结果（需同时具备 MODSTR.TXT 与 ISGMAR.TXT）。"
                               "请先完成地应力回归分析。"));
            return;
        }
    }

    const bool needsDynamicFiles = (caveCalculationType != 1);

    QSet<int> craneBeamSourceElements;
    if (caveStaticActive && supportPage->craneBeamEnabled() && craneBeamAreaPage)
    {
        const QVector<int> craneIds = craneBeamAreaPage->selectedElementIds();
        for (int elemId : craneIds)
            craneBeamSourceElements.insert(elemId);
    }

    QVector<QVector<int>> selectedSourceElements;
    selectedSourceElements.reserve(excavationBodies.size());
    QSet<int> assignedSourceElements;
    for (int level = 0; level < excavationBodies.size(); ++level)
    {
        const QString bodyTitle = excavationBodies[level].node
            ? excavationBodies[level].node->text(0)
            : QStringLiteral("开挖体");
        const QStringList staleGroups = excavationBodies[level].page->staleSelectedGroupNames();
        if (!staleGroups.isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("网格组待重新确认"),
                QStringLiteral("“%1”引用的网格组（%2）在重新划分网格后已失效，请先在「网格分组」重新圈选保存后再计算。")
                    .arg(bodyTitle, staleGroups.join(QStringLiteral("、"))));
            return;
        }

        QVector<int> elemIds = excavationBodies[level].page->selectedElementIds();
        std::sort(elemIds.begin(), elemIds.end());
        elemIds.erase(std::unique(elemIds.begin(), elemIds.end()), elemIds.end());

        if (elemIds.isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("请检查开挖区域"),
                QStringLiteral("“%1”尚未选择有效的实体区域。").arg(bodyTitle));
            return;
        }

        QVector<int> effectiveIds;
        effectiveIds.reserve(elemIds.size());
        bool skippedCraneOnly = false;
        for (int elemId : elemIds)
        {
            if (craneBeamSourceElements.contains(elemId))
            {
                skippedCraneOnly = true;
                continue;
            }
            if (assignedSourceElements.contains(elemId))
                continue;
            assignedSourceElements.insert(elemId);
            effectiveIds.push_back(elemId);
        }
        if (effectiveIds.isEmpty())
        {
            solverWarning(
                nullptr, QStringLiteral("请检查开挖区域"),
                skippedCraneOnly
                    ? QStringLiteral("“%1”所选单元全部位于吊车梁区域内，当前级次无有效开挖岩体单元，请检查设置。")
                          .arg(bodyTitle)
                    : QStringLiteral("“%1”所选单元已全部在更早开挖级中被移除，当前级次无有效新增开挖单元，请检查设置。")
                          .arg(bodyTitle));
            return;
        }
        selectedSourceElements.push_back(effectiveIds);
    }

    // ICAVE 中的 IEXCA_MAX、IEXCA_STA、IEXCA_END 与实际开挖体数量保持一致。
    supportPage->setExcavationLevelCount(excavationBodies.size());
    const bool deferInouseToCaveCheck =
        caveStaticActive && supportPage->reinforcedTaskEnabled();
    if (!beginCommonCompute(analysisNode, "洞室开挖", {}, deferInouseToCaveCheck))
        return;
    if (needsDynamicFiles)
    {
        const QDir caveInputDir(SolverFilePaths::outputInputDirectory(projectDir));
        const QString tdtracePath = caveInputDir.filePath(QStringLiteral("TDTRACE.DAT"));
        if (!QFileInfo::exists(tdtracePath))
        {
            QSaveFile tdFile(tdtracePath);
            if (tdFile.open(QIODevice::WriteOnly | QIODevice::Text))
            {
                QTextStream tdOut(&tdFile);
                tdOut << "           0   NUM\n";
                tdFile.commit();
            }
        }
        const bool caveHasWave = supportPage->timeHistoryEnabled();
        const bool caveHasMode = supportPage->modalAnalysisEnabled();
        if (caveHasWave)
        {
            QStringList invalidWaveFiles;
            for (const QString& name : {QStringLiteral("WAVE-AX.DAT"),
                                        QStringLiteral("WAVE-AY.DAT"),
                                        QStringLiteral("WAVE-AZ.DAT")})
            {
                QString detail;
                if (!waveInputHasSamples(caveInputDir.filePath(name), &detail))
                    invalidWaveFiles << QStringLiteral("%1：%2").arg(name, detail);
            }
            if (!invalidWaveFiles.isEmpty())
            {
                clearSolverRunDirectory();
                solverWarning(
                    nullptr, QStringLiteral("请完善地震波设置"),
                    QStringLiteral("洞室时程分析缺少有效的地震波文件，请先在物理场中配置地震波：\n%1")
                        .arg(invalidWaveFiles.join(QLatin1Char('\n'))));
                return;
            }
        }
        else if (caveHasMode)
        {
            for (const QString& name : {QStringLiteral("WAVE-AX.DAT"),
                                        QStringLiteral("WAVE-AY.DAT"),
                                        QStringLiteral("WAVE-AZ.DAT")})
            {
                const QString wp = caveInputDir.filePath(name);
                if (!QFileInfo::exists(wp))
                {
                    QSaveFile wf(wp);
                    if (wf.open(QIODevice::WriteOnly | QIODevice::Text))
                    {
                        QTextStream wo(&wf);
                        // SOLVER skips line 2 as header before reading NTBX samples.
                        wo << "2 1.0\nT(S) ACC(m/s^2)\n0.0 0.0\n1.0 0.0\n";
                        wf.commit();
                    }
                }
            }
        }
    }

    const QString supportCaseSection = supportPage->sectionText();
    QFile iautoFile(QDir(SolverFilePaths::outputRoot(projectDir))
                        .absoluteFilePath("MESG_IAUTO.DAT"));
    if (!iautoFile.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("洞室开挖计算数据准备失败。请保存工程后重试。"));
        clearSolverRunDirectory();
        return;
    }
    {
        QTextStream os(&iautoFile);
        os << "5\n";
    }

    bool ok = true;
    QStringList failedFiles;

    if (!supportPage->exportICaveDatFile(supportCaseSection))
    {
        ok = false;
        failedFiles << "ICAVE.DAT";
    }

    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* geoPage = dynamic_cast<GeoStressRegressionWidget*>(child->getPage());
        if (!geoPage)
            continue;

        const bool oneOk = geoPage->exportIGEOSDatFile(buildGeoStressPayload(child));
        ok = ok && oneOk;
        if (!oneOk)
            failedFiles << "IGEOS.DAT";
    }

    QDir wd(SolverFilePaths::outputRoot(projectDir));
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
    {
        ok = false;
        failedFiles << QStringLiteral("计算输入");
    }
    else
    {
        if (caveStaticActive && supportPage->liningEnabled())
        {
            if (supportPage->liningInnerBoundaryRequired())
            {
                if (!liningInnerBoundaryPage || !liningInnerBoundaryPage->exportDatFile())
                {
                    ok = false;
                    failedFiles << QStringLiteral("衬砌内边界");
                }
            }
            else
            {
                QFile::remove(inputDir.filePath(QStringLiteral("IIJX_CHEN.DAT")));
            }

            if (supportPage->liningOuterBoundaryRequired())
            {
                if (!liningOuterBoundaryPage || !liningOuterBoundaryPage->exportDatFile())
                {
                    ok = false;
                    failedFiles << QStringLiteral("衬砌外边界");
                }
            }
            else
            {
                // 求解器 CHENIIWL 无条件读取 IIJX_WAI.DAT；未启用外水压时自动写出合法的 0 面空文件。
                const int meshDim =
                    PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
                QSaveFile emptyOuter(inputDir.filePath(QStringLiteral("IIJX_WAI.DAT")));
                if (emptyOuter.open(QIODevice::WriteOnly | QIODevice::Text))
                {
                    QTextStream os(&emptyOuter);
                    if (meshDim == 2)
                    {
                        os << "0        4     NJX   MAKOD\n";
                        os << "    KJX     KE1     KE2     JD1     JD2  JAT\n";
                    }
                    else
                    {
                        os << "0        6     NJX   MAKOD\n";
                        os << "    KJX     KE1     KE2     JD1     JD2     JD3     JD4  JAT\n";
                    }
                    if (!emptyOuter.commit())
                    {
                        ok = false;
                        failedFiles << QStringLiteral("IIJX_WAI.DAT");
                    }
                }
                else
                {
                    ok = false;
                    failedFiles << QStringLiteral("IIJX_WAI.DAT");
                }
            }
        }
        else
        {
            QFile::remove(inputDir.filePath(QStringLiteral("IIJX_CHEN.DAT")));
            QFile::remove(inputDir.filePath(QStringLiteral("IIJX_WAI.DAT")));
        }

        if (supportPage->craneBeamEnabled())
        {
            QString craneError;
            if (!craneBeamAreaPage
                || !craneBeamAreaPage->exportMaterialSet(inputDir.absolutePath(), &craneError))
            {
                ok = false;
                failedFiles << (craneError.isEmpty()
                                    ? QStringLiteral("吊车梁区域") : craneError);
            }
        }
        else
        {
            QFile::remove(inputDir.filePath(QStringLiteral("MASET_DCL.DAT")));
        }

        QString caveAuxiliaryError;
        if (!supportPage->prepareAuxiliaryInputFiles(inputDir.absolutePath(),
                                                      &caveAuxiliaryError))
        {
            ok = false;
            failedFiles << (caveAuxiliaryError.isEmpty()
                                ? QStringLiteral("洞室地下水数据")
                                : caveAuxiliaryError);
        }

        auto writeReleKetoke = [&]() -> bool
        {
            auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
            if (!meshSvc)
                return false;

            vtkSmartPointer<vtkUnstructuredGrid> grid = meshSvc->getVtkUnstructuredGrid();
            if (!grid || grid->GetNumberOfCells() <= 0)
                return false;

            vtkDataArray* elemIdArr =
                vtkDataArray::SafeDownCast(grid->GetCellData()->GetArray("elem_id"));

            struct ElemCellPair
            {
                int elemId = 0;
                vtkIdType cellId = -1;
            };

            const int targetDim =
                PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
            const QFileInfo sourceInfo(meshSvc->sourceMeshFilePath());
            const bool keepSourceElementIds =
                sourceInfo.exists() &&
                sourceInfo.suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0;

            QVector<ElemCellPair> elemCells;
            elemCells.reserve(int(grid->GetNumberOfCells()));
            int exportedElementIndex = 0;
            for (vtkIdType cellId = 0; cellId < grid->GetNumberOfCells(); ++cellId)
            {
                vtkCell* cell = grid->GetCell(cellId);
                if (!cell)
                    continue;
                const int cellDim = cell->GetCellDimension();
                if (cellDim != targetDim && cellDim != 1)
                    continue;

                ++exportedElementIndex;
                const int sourceElemId =
                    elemIdArr ? int(elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
                const int calculationElemId =
                    keepSourceElementIds ? sourceElemId : exportedElementIndex;
                elemCells.push_back({calculationElemId, cellId});
            }
            std::sort(elemCells.begin(), elemCells.end(),
                      [](const ElemCellPair& a, const ElemCellPair& b)
                      { return a.elemId < b.elemId; });

            QHash<vtkIdType, QVector<int>> pointToElemIds;
            pointToElemIds.reserve(int(grid->GetNumberOfPoints() * 1.3));
            for (const ElemCellPair& ec : elemCells)
            {
                vtkCell* cell = grid->GetCell(ec.cellId);
                vtkIdList* pids = cell ? cell->GetPointIds() : nullptr;
                if (!pids)
                    continue;
                for (vtkIdType i = 0; i < pids->GetNumberOfIds(); ++i)
                    pointToElemIds[pids->GetId(i)].push_back(ec.elemId);
            }

            QVector<QVector<int>> neighborsByElem(elemCells.size());
            int maxRelated = 0;
            for (int i = 0; i < elemCells.size(); ++i)
            {
                const int selfElemId = elemCells[i].elemId;
                vtkCell* cell = grid->GetCell(elemCells[i].cellId);
                vtkIdList* pids = cell ? cell->GetPointIds() : nullptr;
                if (!pids)
                    continue;

                QSet<int> related;
                for (vtkIdType j = 0; j < pids->GetNumberOfIds(); ++j)
                {
                    const auto list = pointToElemIds.value(pids->GetId(j));
                    for (int elemId : list)
                    {
                        if (elemId != selfElemId)
                            related.insert(elemId);
                    }
                }

                QVector<int> rel = related.values().toVector();
                std::sort(rel.begin(), rel.end());
                maxRelated = qMax(maxRelated, rel.size());
                neighborsByElem[i] = std::move(rel);
            }

            QFile file(inputDir.filePath(QStringLiteral("RELE_KETOKE.DAT")));
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
                return false;

            QTextStream os(&file);
            const int nelem = elemCells.size();
            os << QString("%1%2%3%4   NUMNP   MALIA  NLIA_MAX   IP\n")
                      .arg(nelem, 12)
                      .arg(maxRelated, 10)
                      .arg(maxRelated, 10)
                      .arg(nelem, 10);
            os << "NJM   LJM(1)    LJM(2)   LJM(3)  .........LJM(N)\n";

            for (int i = 0; i < elemCells.size(); ++i)
            {
                const QVector<int>& rel = neighborsByElem[i];
                os << QString("%1").arg(rel.size(), 4);
                for (int j = 0; j < maxRelated; ++j)
                {
                    const int v = (j < rel.size()) ? rel[j] : 0;
                    os << QString("%1").arg(v, 8);
                }
                os << QString("%1\n").arg(elemCells[i].elemId, 9);
            }
            return true;
        };

        if (!writeReleKetoke())
        {
            ok = false;
            failedFiles << QStringLiteral("RELE_KETOKE.DAT");
        }

        const QString inputPath =
            QDir::toNativeSeparators(inputDir.absolutePath()) + QDir::separator();

        struct CaveElemContext
        {
            vtkSmartPointer<vtkUnstructuredGrid> grid;
            vtkDataArray* elemIdArr = nullptr;
            vtkDataArray* nodeIdArr = nullptr;
            QHash<int, vtkIdType> sourceElemToCellId;
            QHash<int, int> sourceElemToCalculationElemId;
            QHash<int, vtkIdType> calculationElemToCellId;
            QVector<vtkIdType> exportedCells;
            int targetDim = 3;
            bool keepSourceElementIds = false;
        };

        auto buildCaveElemContext = [&]() -> CaveElemContext
        {
            CaveElemContext ctx;
            ctx.targetDim =
                PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();

            auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
            if (!meshSvc)
                return ctx;

            const QFileInfo sourceInfo(meshSvc->sourceMeshFilePath());
            ctx.keepSourceElementIds =
                sourceInfo.exists() &&
                sourceInfo.suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0;

            ctx.grid = meshSvc->getVtkUnstructuredGrid();

            if (!ctx.grid || ctx.grid->GetNumberOfCells() <= 0)
                return ctx;

            ctx.elemIdArr =
                vtkDataArray::SafeDownCast(ctx.grid->GetCellData()->GetArray("elem_id"));

            if (ctx.grid->GetPointData())
            {
                ctx.nodeIdArr =
                    vtkDataArray::SafeDownCast(ctx.grid->GetPointData()->GetArray("node_id"));
                if (!ctx.nodeIdArr)
                    ctx.nodeIdArr =
                        vtkDataArray::SafeDownCast(ctx.grid->GetPointData()->GetArray("nodeId"));
                if (!ctx.nodeIdArr)
                    ctx.nodeIdArr =
                        vtkDataArray::SafeDownCast(ctx.grid->GetPointData()->GetArray("point_id"));
                if (!ctx.nodeIdArr)
                    ctx.nodeIdArr =
                        vtkDataArray::SafeDownCast(ctx.grid->GetPointData()->GetArray("global_node_id"));
            }

            ctx.sourceElemToCellId.reserve(int(ctx.grid->GetNumberOfCells()));
            ctx.sourceElemToCalculationElemId.reserve(int(ctx.grid->GetNumberOfCells()));
            ctx.calculationElemToCellId.reserve(int(ctx.grid->GetNumberOfCells()));

            int exportedElementIndex = 0;
            for (vtkIdType cellId = 0; cellId < ctx.grid->GetNumberOfCells(); ++cellId)
            {
                vtkCell* cell = ctx.grid->GetCell(cellId);
                if (!cell)
                    continue;

                const int cellDim = cell->GetCellDimension();
                if (cellDim != ctx.targetDim && cellDim != 1)
                    continue;

                ++exportedElementIndex;
                ctx.exportedCells.push_back(cellId);

                // 杆/线单元会导出，但不能作为开挖单元。
                if (cellDim != ctx.targetDim)
                    continue;

                const int sourceElemId =
                    ctx.elemIdArr ? int(ctx.elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
                if (sourceElemId <= 0)
                    continue;

                // 直接导入 IIIN.DAT 时保留原单元号；其他网格导出 IIIN 时按导出顺序重新编号。
                const int calculationElemId =
                    ctx.keepSourceElementIds ? sourceElemId : exportedElementIndex;

                if (!ctx.sourceElemToCellId.contains(sourceElemId))
                    ctx.sourceElemToCellId.insert(sourceElemId, cellId);
                if (!ctx.sourceElemToCalculationElemId.contains(sourceElemId))
                    ctx.sourceElemToCalculationElemId.insert(sourceElemId, calculationElemId);
                if (!ctx.calculationElemToCellId.contains(calculationElemId))
                    ctx.calculationElemToCellId.insert(calculationElemId, cellId);
            }

            return ctx;
        };

        CaveElemContext caveCtx = buildCaveElemContext();

        auto normalizeExcavationElems = [&](const QVector<int>& rawSourceElemIds) -> QVector<int>
        {
            QSet<int> uniq;
            for (int sourceElemId : rawSourceElemIds)
            {
                // 将界面保存的原始 elem_id 转成 IIIN/IIKE 实际使用的计算单元号。
                const auto it = caveCtx.sourceElemToCalculationElemId.constFind(sourceElemId);
                if (it != caveCtx.sourceElemToCalculationElemId.constEnd())
                    uniq.insert(it.value());
            }

            QVector<int> out = uniq.values().toVector();
            std::sort(out.begin(), out.end());
            return out;
        };

        if (!caveCtx.grid || caveCtx.calculationElemToCellId.isEmpty())
        {
            clearSolverRunDirectory();
            solverWarning(
                nullptr, QStringLiteral("请检查开挖区域"),
                QStringLiteral("部分开挖区域与当前网格不一致。请重新选择开挖区域后重试。"));
            return;
        }

        QVector<QVector<int>> calculationElementsByLevel;
        calculationElementsByLevel.reserve(selectedSourceElements.size());
        for (int level = 0; level < selectedSourceElements.size(); ++level)
        {
            const QVector<int> calculationIds =
                normalizeExcavationElems(selectedSourceElements[level]);
            if (calculationIds.size() != selectedSourceElements[level].size())
            {
                clearSolverRunDirectory();
                solverWarning(
                    nullptr, QStringLiteral("请检查开挖区域"),
                    QStringLiteral("第 %1 级开挖体与当前网格不一致。请重新选择该区域后重试。")
                        .arg(level + 1));
                return;
            }
            calculationElementsByLevel.push_back(calculationIds);
        }

        QHash<int, int> caveLayerByElementId;
        caveLayerByElementId.reserve(caveCtx.calculationElemToCellId.size());
        QHash<vtkIdType, int> removalLevelByCell;
        for (auto it = caveCtx.calculationElemToCellId.constBegin();
             it != caveCtx.calculationElemToCellId.constEnd(); ++it)
        {
            caveLayerByElementId.insert(it.key(), 1);
        }
        for (int level = 0; level < calculationElementsByLevel.size(); ++level)
        {
            for (int calculationElemId : calculationElementsByLevel[level])
            {
                caveLayerByElementId[calculationElemId] = excavationBodies[level].layer;
                removalLevelByCell.insert(caveCtx.calculationElemToCellId.value(calculationElemId),
                                          level + 1);
            }
        }

        if (caveStaticActive)
        {
            const bool reinforced = supportPage->reinforcedTaskEnabled();
            QString error = caveExcavationMaterialError(inputDir, caveCtx.grid,
                calculationElementsByLevel, caveCtx.calculationElemToCellId, reinforced);
            if (error.isEmpty() && supportPage->craneBeamEnabled() && craneBeamAreaPage)
            {
                QString craneMatErr;
                const QVector<int> craneMaterials =
                    craneBeamAreaPage->selectedMaterialIds(&craneMatErr);
                error = !craneMatErr.isEmpty()
                    ? craneMatErr
                    : caveCraneBeamMaterialError(inputDir, craneMaterials);
            }
            const bool materialConflict = !error.isEmpty();
            if (!materialConflict && reinforced)
            {
                // 按实际开挖移除集合生成一次 INOUSE 宿主，既避免重复全量构树与定位，
                // 也避免杆端绑定到即将挖除的单元。
                QSet<qint64> excludedCells;
                excludedCells.reserve(removalLevelByCell.size());
                for (auto it = removalLevelByCell.constBegin(); it != removalLevelByCell.constEnd(); ++it)
                    excludedCells.insert(static_cast<qint64>(it.key()));
                if (!exportInouseDatFile(excludedCells))
                {
                    clearSolverRunDirectory();
                    solverWarning(nullptr, QStringLiteral("无法开始计算"),
                                  QStringLiteral("模型区域与杆单元关联文件 INOUSE.DAT 生成失败，请检查网格后重试。"));
                    return;
                }
                error = caveBoltSupportError(inputDir, caveCtx.grid, caveCtx.exportedCells,
                                             removalLevelByCell, excavationBodies.size());
            }
            if (!error.isEmpty())
            {
                printSolverOutput(workspaceDir.absolutePath(), error);
                writeAnalysisManifest(workspaceDir.absolutePath(), analysisNode->getUuid(),
                    analysisNode->text(0).trimmed(),
                    analysisNode->data(0, ProjectNode::RoleKind).toString(),
                    QStringLiteral("洞室开挖"), QStringLiteral("failed"));
                clearSolverRunDirectory();
                solverWarning(nullptr, materialConflict ? QStringLiteral("请检查开挖材料")
                                                        : QStringLiteral("请检查锚杆连接"), error);
                return;
            }
        }

        if (!patchIiinElementLayers(inputDir.filePath(QStringLiteral("IIIN.DAT")),
                                    caveLayerByElementId, 6))
        {
            solverWarning(
                nullptr, QStringLiteral("请检查开挖顺序"),
                QStringLiteral("开挖层级设置无效。请确认各级开挖从第 1 级开始连续设置。"));
            clearSolverRunDirectory();
            return;
        }

        // 删除上一轮遗留的开挖文件，避免旧级数文件干扰本次计算。
        QDir inputDirectory(inputDir.absolutePath());
        const QStringList staleFilters = {
            QStringLiteral("IIKE_E*.DAT"), QStringLiteral("IIKE_T*.DAT"),
            QStringLiteral("IIJX_E*.DAT"), QStringLiteral("IIJX_T*.DAT")};
        for (const QString& staleName :
             inputDirectory.entryList(staleFilters, QDir::Files | QDir::NoSymLinks))
        {
            inputDirectory.remove(staleName);
        }

        auto nodeIdOfPoint = [&](vtkIdType pointId) -> int
        {
            if (caveCtx.nodeIdArr && pointId >= 0 &&
                pointId < caveCtx.nodeIdArr->GetNumberOfTuples())
            {
                const int nodeId = int(caveCtx.nodeIdArr->GetTuple1(pointId));
                if (nodeId > 0)
                    return nodeId;
            }
            return int(pointId + 1);
        };

        auto writeIike = [&](const QString& fileName, const QVector<int>& kes, int iex1,
                             int iex2) -> bool
        {
            QFile f(inputDir.filePath(fileName));
            if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
                return false;

            QTextStream os(&f);
            os.setEncoding(QStringConverter::System);
            os << QString("%1  NUMKE\n").arg(kes.size(), 12);
            for (int i = 0; i < kes.size(); ++i)
                os << QString("%1%2\n").arg(kes[i], 8).arg(i + 1, 10);
            os << QString("    DIR=%1                                                    \n").arg(inputPath);
            os << " ISHIFT=       1\n";
            os << "   NJX=       0\n";
            os << QString(" IEX1=%1  IEX2=%2  \n").arg(iex1, 4).arg(iex2, 4);
            return true;
        };

        struct IijxRow
        {
            int ke1 = 0;
            int excavationLayer = -1;
            QVector<int> nodeIds;
            int jat = 0;
            std::array<double, 3> center{{0.0, 0.0, 0.0}};
        };

        QVector<ReinforcementFaceSample> reinforcementFaces;

        auto writeIijx = [&](const QString& fileName, const QVector<int>& kes, int iex1,
                             int iex2) -> bool
        {
            QFile f(inputDir.filePath(fileName));
            if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
                return false;

            QVector<IijxRow> rows;

            if (caveCtx.grid)
            {
                QHash<vtkIdType, int> cellToCalculationElemId;
                cellToCalculationElemId.reserve(caveCtx.calculationElemToCellId.size());
                for (auto it = caveCtx.calculationElemToCellId.constBegin();
                     it != caveCtx.calculationElemToCellId.constEnd(); ++it)
                {
                    cellToCalculationElemId.insert(it.value(), it.key());
                }

                if (caveCtx.targetDim == 2)
                {
                    struct EdgeOwner
                    {
                        int ke = 0;
                        QVector<vtkIdType> pointIds;
                    };

                    std::map<std::vector<vtkIdType>, std::vector<EdgeOwner>> edgeOwners;

                    for (vtkIdType cellId = 0; cellId < caveCtx.grid->GetNumberOfCells();
                         ++cellId)
                    {
                        vtkCell* cell = caveCtx.grid->GetCell(cellId);
                        if (!cell || cell->GetCellDimension() != caveCtx.targetDim)
                            continue;

                        const int ownerKe = cellToCalculationElemId.value(cellId, 0);
                        if (ownerKe <= 0)
                            continue;

                        const int edgeCount = cell->GetNumberOfEdges();
                        for (int edgeId = 0; edgeId < edgeCount; ++edgeId)
                        {
                            vtkCell* edge = cell->GetEdge(edgeId);
                            if (!edge || !edge->GetPointIds() ||
                                edge->GetPointIds()->GetNumberOfIds() < 2)
                                continue;

                            EdgeOwner owner;
                            owner.ke = ownerKe;
                            owner.pointIds = {edge->GetPointId(0), edge->GetPointId(1)};

                            std::vector<vtkIdType> key{
                                owner.pointIds[0], owner.pointIds[1]};
                            std::sort(key.begin(), key.end());
                            edgeOwners[key].push_back(owner);
                        }
                    }

                    QSet<int> selectedKes;
                    for (int ke : kes)
                        selectedKes.insert(ke);

                    std::set<std::vector<vtkIdType>> writtenEdges;
                    for (int ke : kes)
                    {
                        const vtkIdType cellId =
                            caveCtx.calculationElemToCellId.value(ke, -1);
                        if (cellId < 0)
                            continue;

                        vtkCell* cell = caveCtx.grid->GetCell(cellId);
                        if (!cell || cell->GetCellDimension() != caveCtx.targetDim)
                            continue;

                        const int edgeCount = cell->GetNumberOfEdges();
                        for (int edgeId = 0; edgeId < edgeCount; ++edgeId)
                        {
                            vtkCell* edge = cell->GetEdge(edgeId);
                            if (!edge || !edge->GetPointIds() ||
                                edge->GetPointIds()->GetNumberOfIds() < 2)
                                continue;

                            const vtkIdType p1 = edge->GetPointId(0);
                            const vtkIdType p2 = edge->GetPointId(1);
                            std::vector<vtkIdType> key{p1, p2};
                            std::sort(key.begin(), key.end());

                            if (writtenEdges.find(key) != writtenEdges.end())
                                continue;

                            const auto ownerIt = edgeOwners.find(key);
                            if (ownerIt == edgeOwners.end())
                                continue;

                            bool hasOtherSelectedOwner = false;
                            for (const EdgeOwner& owner : ownerIt->second)
                            {
                                if (owner.ke == ke)
                                    continue;

                                if (selectedKes.contains(owner.ke))
                                {
                                    hasOtherSelectedOwner = true;
                                    break;
                                }
                            }

                            if (hasOtherSelectedOwner)
                                continue;

                            writtenEdges.insert(key);

                            IijxRow row;
                            row.ke1 = ke;
                            row.excavationLayer = caveLayerByElementId.value(ke, iex2);
                            row.nodeIds = {nodeIdOfPoint(p1), nodeIdOfPoint(p2)};
                            double xyz[3]{};
                            caveCtx.grid->GetPoint(p1, xyz);
                            for (int axis = 0; axis < 3; ++axis)
                                row.center[axis] += xyz[axis] * 0.5;
                            caveCtx.grid->GetPoint(p2, xyz);
                            for (int axis = 0; axis < 3; ++axis)
                                row.center[axis] += xyz[axis] * 0.5;
                            rows.push_back(row);
                        }
                    }
                }
                else
                {
                    struct FaceOwner
                    {
                        int ke = 0;
                        QVector<vtkIdType> pointIds;
                    };

                    std::map<std::vector<vtkIdType>, std::vector<FaceOwner>> faceOwners;

                    for (vtkIdType cellId = 0; cellId < caveCtx.grid->GetNumberOfCells();
                         ++cellId)
                    {
                        vtkCell* cell = caveCtx.grid->GetCell(cellId);
                        if (!cell || cell->GetCellDimension() != caveCtx.targetDim)
                            continue;

                        const int ownerKe = cellToCalculationElemId.value(cellId, 0);
                        if (ownerKe <= 0)
                            continue;

                        const int faceCount = cell->GetNumberOfFaces();
                        for (int faceId = 0; faceId < faceCount; ++faceId)
                        {
                            vtkCell* face = cell->GetFace(faceId);
                            if (!face || !face->GetPointIds())
                                continue;

                            const vtkIdType faceNodeCount =
                                face->GetPointIds()->GetNumberOfIds();
                            if (faceNodeCount < 3 || faceNodeCount > 4)
                                continue;

                            FaceOwner owner;
                            owner.ke = ownerKe;
                            owner.pointIds.reserve(int(faceNodeCount));

                            std::vector<vtkIdType> key;
                            key.reserve(size_t(faceNodeCount));
                            for (vtkIdType i = 0; i < faceNodeCount; ++i)
                            {
                                const vtkIdType pid = face->GetPointId(i);
                                owner.pointIds.push_back(pid);
                                key.push_back(pid);
                            }
                            std::sort(key.begin(), key.end());
                            faceOwners[key].push_back(owner);
                        }
                    }

                    QSet<int> selectedKes;
                    for (int ke : kes)
                        selectedKes.insert(ke);

                    std::set<std::vector<vtkIdType>> writtenFaces;
                    for (int ke : kes)
                    {
                        const vtkIdType cellId =
                            caveCtx.calculationElemToCellId.value(ke, -1);
                        if (cellId < 0)
                            continue;

                        vtkCell* cell = caveCtx.grid->GetCell(cellId);
                        if (!cell || cell->GetCellDimension() != caveCtx.targetDim)
                            continue;

                        const int faceCount = cell->GetNumberOfFaces();
                        for (int faceId = 0; faceId < faceCount; ++faceId)
                        {
                            vtkCell* face = cell->GetFace(faceId);
                            if (!face || !face->GetPointIds())
                                continue;

                            const vtkIdType faceNodeCount =
                                face->GetPointIds()->GetNumberOfIds();
                            if (faceNodeCount < 3 || faceNodeCount > 4)
                                continue;

                            QVector<vtkIdType> orientedPointIds;
                            orientedPointIds.reserve(int(faceNodeCount));
                            std::vector<vtkIdType> key;
                            key.reserve(size_t(faceNodeCount));

                            for (vtkIdType i = 0; i < faceNodeCount; ++i)
                            {
                                const vtkIdType pid = face->GetPointId(i);
                                orientedPointIds.push_back(pid);
                                key.push_back(pid);
                            }
                            std::sort(key.begin(), key.end());

                            if (writtenFaces.find(key) != writtenFaces.end())
                                continue;

                            const auto ownerIt = faceOwners.find(key);
                            if (ownerIt == faceOwners.end())
                                continue;

                            bool hasOtherSelectedOwner = false;
                            for (const FaceOwner& owner : ownerIt->second)
                            {
                                if (owner.ke == ke)
                                    continue;

                                if (selectedKes.contains(owner.ke))
                                {
                                    hasOtherSelectedOwner = true;
                                    break;
                                }
                            }

                            // 两侧都属于开挖体的是内部面，不应写入 IIJX。
                            if (hasOtherSelectedOwner)
                                continue;

                            writtenFaces.insert(key);

                            IijxRow row;
                            row.ke1 = ke;
                            row.excavationLayer = caveLayerByElementId.value(ke, iex2);
                            row.nodeIds.reserve(int(faceNodeCount));
                            for (vtkIdType pid : orientedPointIds)
                                row.nodeIds.push_back(nodeIdOfPoint(pid));

                            for (vtkIdType pid : orientedPointIds)
                            {
                                double xyz[3]{};
                                caveCtx.grid->GetPoint(pid, xyz);
                                for (int axis = 0; axis < 3; ++axis)
                                    row.center[axis] += xyz[axis] / orientedPointIds.size();
                            }

                            // 四面体边界面保留 3 个节点；六面体边界面保留 4 个节点。
                            // MAKOD 必须等于 2 + 实际面节点数，否则 EXCAIIWL 会在 IIWL 中
                            // 生成错误的 NFAJD。
                            if (row.nodeIds.size() < 3 || row.nodeIds.size() > 4)
                                continue;

                            rows.push_back(row);
                        }
                    }
                }
            }

            int faceNodeCount = (caveCtx.targetDim == 2 ? 2 : 0);
            for (const IijxRow& row : rows)
                faceNodeCount = qMax(faceNodeCount, row.nodeIds.size());

            if (caveCtx.targetDim == 3 && faceNodeCount == 0)
                faceNodeCount = 3;

            // 洞室 EXCAIIWL 的 MAKOD = KE1、ILAY 两列 + 实际面节点数。
            // 四面体：3 节点面 -> MAKOD=5 -> 后续 IIWL 中 NFAJD=3。
            // 六面体：4 节点面 -> MAKOD=6 -> 后续 IIWL 中 NFAJD=4。
            const int makod = faceNodeCount + 2;

            // 若同一文件同时存在三角面和四边形面，统一按最大节点数输出；
            // 只有这种混合情况才补重复节点。
            if (caveCtx.targetDim == 3 && faceNodeCount == 4)
            {
                for (IijxRow& row : rows)
                {
                    while (row.nodeIds.size() < 4 && !row.nodeIds.isEmpty())
                        row.nodeIds.push_back(row.nodeIds.last());
                }
            }

            if (fileName.startsWith(QStringLiteral("IIJX_T")))
            {
                // 始终保留当前累计开挖体的外表面；循环结束后即为最终开挖边界，
                // 不会把相邻开挖体之间已经消失的内部交界面当作加固面。
                reinforcementFaces.clear();
                for (const IijxRow& row : std::as_const(rows))
                {
                    reinforcementFaces.push_back(
                        {row.center, caveLayerByElementId.value(row.ke1, iex2)});
                }
            }

            QTextStream os(&f);
            os.setEncoding(QStringConverter::System);
            os << QString("%1%2     NJX   MAKOD\n")
                      .arg(rows.size(), 9)
                      .arg(makod, 9);

            if (caveCtx.targetDim == 2)
                os << "    KJX     KE1    ILAY     JD1     JD2  JAT\n";
            else if (faceNodeCount == 3)
                os << "    KJX     KE1    ILAY     JD1     JD2     JD3  JAT\n";
            else
                os << "    KJX     KE1    ILAY     JD1     JD2     JD3     JD4  JAT\n";

            for (int i = 0; i < rows.size(); ++i)
            {
                const IijxRow& row = rows[i];

                CaveExcavationProtocol::writeFace(os, i + 1, row.ke1,
                                                  row.excavationLayer, row.nodeIds, row.jat);
            }

            os << QString("    DIR=%1                                                    \n").arg(inputPath);
            os << " ISHIFT=       2\n";
            os << QString("   NJX=%1\n").arg(rows.size(), 8);
            os << QString(" IEX1=%1  IEX2=%2  \n").arg(iex1, 4).arg(iex2, 4);
            return !rows.isEmpty();
        };

        QSet<int> cumulative;
        for (int i = 0; i < excavationBodies.size(); ++i)
        {
            const QVector<int>& e = calculationElementsByLevel[i];
            const int excavationLayer = excavationBodies[i].layer;

            const QString idx =
                QString("%1").arg(qAbs(excavationLayer), 2, 10, QLatin1Char('0'));
            const QString eFile = QString("IIKE_E%1-%1.DAT").arg(idx);
            if (!writeIike(eFile, e, excavationLayer, excavationLayer))
            {
                ok = false;
                failedFiles << eFile;
            }

            const QString ejxFile = QString("IIJX_E%1-%1.DAT").arg(idx);
            if (!writeIijx(ejxFile, e, excavationLayer, excavationLayer))
            {
                ok = false;
                failedFiles << ejxFile;
            }

            for (int ke : e)
                cumulative.insert(ke);

            QVector<int> t = cumulative.values().toVector();
            std::sort(t.begin(), t.end());

            const QString tFile = QString("IIKE_T01-%1.DAT").arg(idx);
            if (!writeIike(tFile, t, -1, excavationLayer))
            {
                ok = false;
                failedFiles << tFile;
            }

            const QString tjxFile = QString("IIJX_T01-%1.DAT").arg(idx);
            if (!writeIijx(tjxFile, t, -1, excavationLayer))
            {
                ok = false;
                failedFiles << tjxFile;
            }
        }


        QHash<vtkIdType, int> effectiveCellLayers;
        QHash<vtkIdType, int> calculationElementByCell;
        calculationElementByCell.reserve(caveCtx.calculationElemToCellId.size());
        for (auto it = caveCtx.calculationElemToCellId.constBegin();
             it != caveCtx.calculationElemToCellId.constEnd(); ++it)
            calculationElementByCell.insert(it.value(), it.key());
        vtkDataArray* gridLayers = caveCtx.grid->GetCellData()->GetArray("LAYER");
        for (vtkIdType cellId = 0; cellId < caveCtx.grid->GetNumberOfCells(); ++cellId)
        {
            vtkCell* cell = caveCtx.grid->GetCell(cellId);
            if (!cell || (cell->GetCellDimension() != caveCtx.targetDim &&
                          cell->GetCellDimension() != 1))
                continue;
            int layer = gridLayers ? static_cast<int>(gridLayers->GetTuple1(cellId)) : 1;
            if (cell->GetCellDimension() == caveCtx.targetDim)
            {
                const int calculationElement = calculationElementByCell.value(cellId, 0);
                if (calculationElement > 0)
                    layer = caveLayerByElementId.value(calculationElement, layer);
            }
            effectiveCellLayers.insert(cellId, layer);
        }

        QString reinforcementError;
        if (reinforcementPage && supportPage->reinforcedTaskEnabled())
        {
            if (!reinforcementPage->exportFieldFiles(
                    inputDir.absolutePath(), caveCtx.grid, caveCtx.targetDim,
                    effectiveCellLayers, reinforcementFaces, &reinforcementError))
            {
                ok = false;
                failedFiles << (reinforcementError.isEmpty()
                                    ? QStringLiteral("ALFAIE.DAT/ALFAJD.DAT")
                                    : reinforcementError);
            }
        }
        else
        {
            QFile::remove(inputDir.filePath(QStringLiteral("ALFAIE.DAT")));
            QFile::remove(inputDir.filePath(QStringLiteral("ALFAJD.DAT")));
        }


        auto hasPositiveRecordCount = [&](const QString& fileName) -> bool
        {
            QFile file(inputDir.filePath(fileName));
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
                return false;
            const QString firstLine = QString::fromLocal8Bit(file.readLine());
            const QRegularExpressionMatch match =
                QRegularExpression(QStringLiteral("[-+]?\\d+")).match(firstLine);
            return match.hasMatch() && match.captured().toInt() > 0;
        };

        const QString lastIndex =
            QString("%1").arg(excavationBodies.size(), 2, 10, QLatin1Char('0'));
        const QString expectedTotalIike = QString("IIKE_T01-%1.DAT").arg(lastIndex);
        const QString expectedTotalIijx = QString("IIJX_T01-%1.DAT").arg(lastIndex);
        if (!hasPositiveRecordCount(expectedTotalIike))
        {
            ok = false;
            failedFiles << expectedTotalIike + QStringLiteral("（不存在或无开挖单元）");
        }
        if (!QFileInfo::exists(inputDir.filePath(expectedTotalIijx)))
        {
            ok = false;
            failedFiles << expectedTotalIijx;
        }
        if (ok && caveLoadMethod == 2)
        {
            QString error;
            if (!CaveExcavationProtocol::prepareElementInputs(
                    inputDir, wd, excavationBodies.size(), &error))
            {
                ok = false;
                failedFiles << error;
            }
        }
    }

    if (ok)
    {
        launchSolverExecutable(analysisNode, "洞室开挖");
    }
    else
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "洞室开挖数据准备失败:" << failedFiles;
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("洞室开挖数据准备失败。请检查开挖步骤和区域选择后重试。"));
    }
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "洞室开挖计算失败:" << e.what();
    }
}

void Solver::onComputeGeneralStatic(ProjectNode* analysisNode)
{
    try
    {
        if (m_batchActive && !m_batchDispatching)
        {
            QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                     QStringLiteral("请先完成或停止当前批量计算。"));
            return;
        }
        m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
        const QString projectDir =
            PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
        if (!beginCommonCompute(analysisNode, QStringLiteral("通用静力分析")))
            return;

        const QString runDir = SolverFilePaths::outputRoot(projectDir);
        QFile iautoFile(QDir(runDir).absoluteFilePath(QStringLiteral("MESG_IAUTO.DAT")));
        if (!iautoFile.open(QIODevice::WriteOnly | QIODevice::Text))
        {
            solverWarning(nullptr, QStringLiteral("无法开始计算"),
                          QStringLiteral("通用静力计算数据准备失败。请保存工程后重试。"));
            clearSolverRunDirectory();
            return;
        }
        {
            QTextStream os(&iautoFile);
            os << "8\n";
        }

        auto* staticPage = dynamic_cast<GeneralStaticWidget*>(analysisNode->getPage());
        if (!staticPage)
        {
            clearSolverRunDirectory();
            return;
        }

        QString validationError;
        if (!staticPage->validateInputs(&validationError))
        {
            clearSolverRunDirectory();
            solverWarning(nullptr, QStringLiteral("请完善静力分析设置"), validationError);
            return;
        }

        if (!forceIiinLayersToOne(runDir))
        {
            solverWarning(nullptr, QStringLiteral("请检查网格"),
                          QStringLiteral("当前网格不满足通用静力计算要求。请检查网格设置后重试。"));
            clearSolverRunDirectory();
            return;
        }

        if (!staticPage->exportIslopDatFile())
        {
            clearSolverRunDirectory();
            solverWarning(nullptr, QStringLiteral("无法开始计算"),
                          QStringLiteral("通用静力计算数据准备失败。请检查设置后重试。"));
            return;
        }

        // READ_IIWL 在维度回退时会读取 DIR/IIIN.DAT，需同步当前网格副本到运行根目录。
        QFile source(QDir(SolverFilePaths::outputInputDirectory(projectDir))
                         .filePath(QStringLiteral("IIIN.DAT")));
        QSaveFile target(QDir(runDir).filePath(QStringLiteral("IIIN.DAT")));
        const bool opened = source.open(QIODevice::ReadOnly);
        const QByteArray bytes = opened ? source.readAll() : QByteArray();
        if (!opened || bytes.isEmpty() || !target.open(QIODevice::WriteOnly) ||
            target.write(bytes) != bytes.size() || !target.commit())
        {
            clearSolverRunDirectory();
            solverWarning(nullptr, QStringLiteral("无法开始计算"),
                          QStringLiteral("无法准备通用静力计算网格。"));
            return;
        }

        launchSolverExecutable(analysisNode, QStringLiteral("通用静力分析"));
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "通用静力分析计算失败:" << e.what();
    }
}

void Solver::onComputeSlopeStability(ProjectNode* analysisNode)
{
    try
    {
    if (m_batchActive && !m_batchDispatching)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止当前批量计算。"));
        return;
    }
    m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    if (!beginCommonCompute(analysisNode, "边坡分析"))
        return;

    const QString runDir = SolverFilePaths::outputRoot(projectDir);
    QFile iautoFile(QDir(runDir).absoluteFilePath("MESG_IAUTO.DAT"));
    if (!iautoFile.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("边坡计算数据准备失败。请保存工程后重试。"));
        clearSolverRunDirectory();
        return;
    }
    {
        QTextStream os(&iautoFile);
        os << "8\n";
    }

    auto* slopePage = dynamic_cast<SlopeStabilityWidget*>(analysisNode->getPage());
    if (!slopePage)
    {
        clearSolverRunDirectory();
        return;
    }
    {
        QString slopeValidationError;
        if (!slopePage->validateInputs(&slopeValidationError))
        {
            clearSolverRunDirectory();
            solverWarning(nullptr, QStringLiteral("请完善边坡分析设置"), slopeValidationError);
            return;
        }
        const QJsonObject slopeState = slopePage->saveJson();
        const QJsonArray baseVals = slopeState.value(QStringLiteral("base_values")).toArray();
        const int calcMode = baseVals.size() >= 19 ? baseVals.at(18).toString().toInt() : 1;
        const bool slopeDynamic = (calcMode == 2 || calcMode == 3);
        const bool slopeHasWave = slopeDynamic && slopeState.value(QStringLiteral("ifwave")).toString().toInt() > 0;
        const bool slopeHasMode = slopeDynamic && slopeState.value(QStringLiteral("ifmode")).toString().toInt() > 0;
        const QDir slopeInputDir(SolverFilePaths::outputInputDirectory(projectDir));
        if (slopeHasWave)
        {
            QStringList invalidWaveFiles;
            for (const QString& name : {QStringLiteral("WAVE-AX.DAT"),
                                        QStringLiteral("WAVE-AY.DAT"),
                                        QStringLiteral("WAVE-AZ.DAT")})
            {
                QString detail;
                if (!waveInputHasSamples(slopeInputDir.filePath(name), &detail))
                    invalidWaveFiles << QStringLiteral("%1：%2").arg(name, detail);
            }
            if (!invalidWaveFiles.isEmpty())
            {
                clearSolverRunDirectory();
                solverWarning(
                    nullptr, QStringLiteral("请完善地震波设置"),
                    QStringLiteral("边坡时程分析缺少有效的地震波文件，请先在物理场中配置地震波：\n%1")
                        .arg(invalidWaveFiles.join(QLatin1Char('\n'))));
                return;
            }
        }
        else if (slopeHasMode)
        {
            for (const QString& name : {QStringLiteral("WAVE-AX.DAT"),
                                        QStringLiteral("WAVE-AY.DAT"),
                                        QStringLiteral("WAVE-AZ.DAT")})
            {
                const QString wp = slopeInputDir.filePath(name);
                if (!QFileInfo::exists(wp))
                {
                    QSaveFile wf(wp);
                    if (wf.open(QIODevice::WriteOnly | QIODevice::Text))
                    {
                        QTextStream wo(&wf);
                        // SOLVER skips line 2 as header before reading NTBX samples.
                        wo << "2 1.0\nT(S) ACC(m/s^2)\n0.0 0.0\n1.0 0.0\n";
                        wf.commit();
                    }
                }
            }
        }
    }
    if (!slopePage->excavationEnabled() && !forceIiinLayersToOne(runDir))
    {
        solverWarning(
            nullptr, QStringLiteral("请检查网格"),
            QStringLiteral("当前网格不满足边坡计算要求。请检查网格设置后重试。"));
        clearSolverRunDirectory();
        return;
    }

    if(slopePage->excavationEnabled())
    {
        QString error;
        if(!slopePage->prepareExcavationFiles(SolverFilePaths::outputInputDirectory(projectDir),QDir(analysisWorkspace(analysisNode)).filePath("GEOSTR"),&error))
        { clearSolverRunDirectory();solverWarning(nullptr,QStringLiteral("请完善边坡开挖设置"),error);return; }
    }
    if (slopePage && slopePage->exportIslopDatFile())
    {
        const auto values=slopePage->saveJson().value(QStringLiteral("base_values")).toArray();
        if(values.size()>7 && values[7].toString()==QStringLiteral("2"))
        {
            // READ_IIWL's dimension fallback reads DIR/IIIN.DAT even when
            // its load directory is DIR_DEFAULT. Stage the current mesh in
            // this analysis workspace; never use another case's old copy.
            QFile source(QDir(SolverFilePaths::outputInputDirectory(projectDir)).filePath(QStringLiteral("IIIN.DAT")));
            QSaveFile target(QDir(runDir).filePath(QStringLiteral("IIIN.DAT")));
            const bool opened=source.open(QIODevice::ReadOnly);
            const auto bytes=opened?source.readAll():QByteArray();
            if(!opened||bytes.isEmpty()||!target.open(QIODevice::WriteOnly)
                ||target.write(bytes)!=bytes.size()||!target.commit())
            {
                clearSolverRunDirectory();
                solverWarning(nullptr,QStringLiteral("无法开始计算"),QStringLiteral("无法准备自定义荷载网格。"));
                return;
            }
        }
        launchSolverExecutable(analysisNode, "边坡分析");
    }
    else
    {
        clearSolverRunDirectory();
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("边坡计算数据准备失败。请检查设置后重试。"));
    }
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "边坡分析计算失败:" << e.what();
    }
}

bool Solver::normalizeGeoStressSolidLayers(QString* errorMessage) const
{
    const auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshSvc)
        return fail(QStringLiteral("无法读取当前网格。请重新打开工程后重试。"));

    vtkSmartPointer<vtkUnstructuredGrid> grid = meshSvc->getVtkUnstructuredGridSolid();
    if (!grid || grid->GetNumberOfCells() <= 0)
        grid = meshSvc->getVtkUnstructuredGrid();
    if (!grid || grid->GetNumberOfCells() <= 0)
        return fail(QStringLiteral("当前工程没有可计算的实体网格。"));

    const int targetDim =
        PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const QFileInfo sourceInfo(meshSvc->sourceMeshFilePath());
    const bool keepSourceElementIds =
        sourceInfo.exists() &&
        sourceInfo.suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0;
    vtkDataArray* elemIdArr =
        vtkDataArray::SafeDownCast(grid->GetCellData()->GetArray("elem_id"));

    QHash<int, int> layerByCalculationElement;
    layerByCalculationElement.reserve(int(grid->GetNumberOfCells()));
    int compatibilityElementId = std::numeric_limits<int>::max();

    int exportedElementIndex = 0;
    for (vtkIdType cellId = 0; cellId < grid->GetNumberOfCells(); ++cellId)
    {
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell)
            continue;

        const int cellDim = cell->GetCellDimension();
        if (cellDim != targetDim && cellDim != 1)
            continue;

        ++exportedElementIndex;
        if (cellDim != targetDim)
            continue;

        const int sourceElementId =
            elemIdArr ? int(elemIdArr->GetTuple1(cellId)) : int(cellId + 1);
        if (sourceElementId <= 0)
            continue;

        const int calculationElementId =
            keepSourceElementIds ? sourceElementId : exportedElementIndex;
        layerByCalculationElement.insert(calculationElementId, 1);
        compatibilityElementId = qMin(compatibilityElementId, calculationElementId);
    }
    if (layerByCalculationElement.isEmpty() ||
        compatibilityElementId == std::numeric_limits<int>::max())
        return fail(QStringLiteral("当前实体网格无法用于地应力回归。请检查网格后重试。"));

    // 旧求解器要求地应力输入至少包含一个待还原层；计算第 1 步会把 -1 还原为 1。
    // 这里只修改本次分析的临时输入，不改变项目网格及其分层设置。
    layerByCalculationElement[compatibilityElementId] = -1;

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    const QString iiinPath =
        QDir(SolverFilePaths::outputInputDirectory(projectDir))
            .filePath(QStringLiteral("IIIN.DAT"));
    if (!patchIiinElementLayers(iiinPath, layerByCalculationElement))
        return fail(QStringLiteral("当前网格的初始地层设置无法用于计算。请检查网格分层后重试。"));

    return true;
}

void Solver::onComputeGeoStressRegression(ProjectNode* analysisNode)
{
    try
    {
    if (m_batchActive && !m_batchDispatching)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止当前批量计算。"));
        return;
    }
    m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
    auto* page = analysisNode
                     ? dynamic_cast<GeoStressRegressionWidget*>(analysisNode->getPage())
                     : nullptr;
    if (!page)
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("当前地应力回归设置未正确加载。请重新打开工程后再试。"));
        return;
    }

    int sideFaceCount = 0;
    int measurePointCount = 0;
    QStringList unsetSideFaces;
    QVector<GeoStressSideFacePage*> sidePages;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        if (auto* side = dynamic_cast<GeoStressSideFacePage*>(child->getPage()))
        {
            ++sideFaceCount;
            sidePages.push_back(side);
            if (side->selectionCount() <= 0)
                unsetSideFaces << child->getName();
        }
        else if (auto* points = dynamic_cast<GeoStressMeasurePointPage*>(child->getPage()))
        {
            measurePointCount += points->points().size();
        }
    }

    QString geoParamError;
    if (!page->validateInputs(&geoParamError))
    {
        solverWarning(nullptr, QStringLiteral("请检查地应力回归参数"), geoParamError);
        return;
    }

    const int minimumSideFaces = minimumGeoStressSideFaceCount();
    const bool regression = page->calculationModeCode() != 0;
    if (regression && (sideFaceCount < minimumSideFaces || sideFaceCount > 4))
    {
        const int dimension =
            PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
        solverWarning(
            nullptr, QStringLiteral("请检查侧立面"),
            QStringLiteral("%1维地应力回归需要至少 %2 个侧立面，且最多允许 4 个。")
                .arg(dimension == 2 ? 2 : 3)
                .arg(minimumSideFaces));
        return;
    }
    if (regression && !unsetSideFaces.isEmpty())
    {
        const QString objectName = minimumSideFaces == 1 ? QStringLiteral("网格边")
                                                          : QStringLiteral("网格面");
        solverWarning(nullptr, QStringLiteral("请完善侧立面"),
                             QStringLiteral("请为以下节点选择%1：\n%2")
                                 .arg(objectName, unsetSideFaces.join(QLatin1Char('\n'))));
        return;
    }
    if (page->calculationModeCode() != 0)
    {
        int verticalAxis = 2;
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            verticalAxis = meshSvc->verticalAxis();

        QStringList pressureErrors;
        for (GeoStressSideFacePage* side : std::as_const(sidePages))
        {
            QString error;
            if (side && !side->validatePressure(verticalAxis, &error))
                pressureErrors << error;
        }
        if (!pressureErrors.isEmpty())
        {
            solverWarning(nullptr, QStringLiteral("请检查侧立面参数"),
                                 pressureErrors.join(QLatin1Char('\n')));
            return;
        }
    }
    if (regression && measurePointCount > 100)
    {
        solverWarning(nullptr, QStringLiteral("实测点数量已达上限"),
                             QStringLiteral("实测地应力点最多允许 100 个。"));
        return;
    }

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    if (!beginCommonCompute(analysisNode, "地应力回归分析"))
        return;

    QString initialLayerError;
    if (!normalizeGeoStressSolidLayers(&initialLayerError))
    {
        solverWarning(nullptr, QStringLiteral("请检查初始地层"),
                             initialLayerError);
        clearSolverRunDirectory();
        return;
    }

    QFile iautoFile(QDir(SolverFilePaths::outputRoot(projectDir))
                        .absoluteFilePath("MESG_IAUTO.DAT"));
    if (!iautoFile.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("地应力回归计算数据准备失败。请保存工程后重试。"));
        clearSolverRunDirectory();
        return;
    }
    {
        QTextStream os(&iautoFile);
        os << "6\n";
    }

    const GeoStressRegressionWidget::ExportPayload payload = buildGeoStressPayload(analysisNode);
    if (!payload.roofFileReady)
    {
        solverWarning(
            nullptr, QStringLiteral("请检查地表边界"),
            QStringLiteral("地表边界设置无法用于计算，请重新检查所选网格边界。"));
        clearSolverRunDirectory();
        return;
    }
    if (regression && payload.faceRows.size() != sideFaceCount)
    {
        solverWarning(
            nullptr, QStringLiteral("请检查侧立面"),
            QStringLiteral("侧立面设置无法用于计算，请重新检查所选网格边界。"));
        clearSolverRunDirectory();
        return;
    }
    if (page && page->calculationModeCode() == 1 && payload.measureRows.isEmpty())
    {
        solverWarning(
            nullptr, QStringLiteral("请添加实测点"),
            QStringLiteral("已启用实测地应力回归，请至少添加一个实测点。"));
        clearSolverRunDirectory();
        return;
    }

    if (page && page->exportIGEOSDatFile(payload))
    {
        QDir previousGeoStressDir(
            QDir(SolverFilePaths::outputRoot(projectDir)).filePath(QStringLiteral("GEOSTR")));
        if (previousGeoStressDir.exists() && !previousGeoStressDir.removeRecursively())
        {
            solverWarning(
                nullptr, QStringLiteral("无法开始计算"),
                QStringLiteral("上一轮计算结果正在被其他程序使用。请关闭相关程序后重试。"));
            clearSolverRunDirectory();
            return;
        }
        launchSolverExecutable(analysisNode, "地应力回归分析");
    }
    else
    {
        clearSolverRunDirectory();
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("地应力回归数据准备失败。请检查设置后重试。"));
    }
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "地应力回归分析失败:" << e.what();
    }
}

void Solver::onComputeCaveBlockStability(ProjectNode* analysisNode)
{
    try
    {
    if (m_batchActive && !m_batchDispatching)
    {
        QMessageBox::information(nullptr, QStringLiteral("批量计算进行中"),
                                 QStringLiteral("请先完成或停止当前批量计算。"));
        return;
    }
    m_pendingComputeWidget = qobject_cast<QWidget*>(sender());
    if (!analysisNode || !analysisNode->getPage())
        return;

    auto* blockPage = dynamic_cast<CaveBlockStabilityWidget*>(analysisNode->getPage());
    if (!blockPage)
        return;
    QString blockError;
    if (!blockPage->validateInputs(&blockError))
    {
        solverWarning(nullptr, QStringLiteral("请完善块体稳定设置"), blockError);
        return;
    }

    QVector<CaveBlockPlanePage*> planePages;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (auto* planePage = dynamic_cast<CaveBlockPlanePage*>(child->getPage()))
            planePages.push_back(planePage);
    }

    if (planePages.isEmpty())
    {
        solverWarning(
            nullptr, QStringLiteral("请添加滑块面"),
            QStringLiteral("请至少添加一个滑块面后再计算。"));
        return;
    }
    for (int i = 0; i < planePages.size(); ++i)
    {
        QString planeError;
        if (!planePages[i]->validateInputs(&planeError))
        {
            solverWarning(
                nullptr, QStringLiteral("请完善滑块面设置"),
                QStringLiteral("第 %1 个滑块面：%2").arg(i + 1).arg(planeError));
            return;
        }
    }

    // A0_FEMANALYSIS 的块体流程会直接读取当前数据目录下的 IIIN.DAT。
    // 每次计算前都从当前网格刷新，避免沿用旧 SliderCase 的网格。
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir sliderDir(QDir(projectDir).filePath(QStringLiteral("SliderCase")));
    if (!QDir().mkpath(sliderDir.absolutePath()))
    {
        solverWarning(nullptr, QStringLiteral("无法开始计算"),
                             QStringLiteral("无法准备块体稳定计算数据。"));
        return;
    }

    const QString targetIiin = sliderDir.filePath(QStringLiteral("IIIN.DAT"));
    bool iiinReady = false;
    if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        const QString sourceMeshPath = meshSvc->sourceMeshFilePath();
        const QFileInfo sourceInfo(sourceMeshPath);
        const bool sourceIsDat =
            sourceInfo.exists() &&
            sourceInfo.suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0;
        if (sourceIsDat)
        {
            const QString sourceAbs = QFileInfo(sourceMeshPath).absoluteFilePath();
            const QString targetAbs = QFileInfo(targetIiin).absoluteFilePath();
            if (QDir::cleanPath(sourceAbs).compare(QDir::cleanPath(targetAbs), Qt::CaseInsensitive) == 0)
                iiinReady = QFileInfo(targetIiin).exists() && QFileInfo(targetIiin).size() > 0;
            else
            {
                QFile::remove(targetIiin);
                iiinReady = QFile::copy(sourceMeshPath, targetIiin);
            }
        }
        else
        {
            QString iiinError;
            iiinReady = meshSvc->exportIiinDatFile(targetIiin, &iiinError);
            if (!iiinReady)
                qCWarning(caeSolverLog).noquote() << "块体稳定网格数据生成失败:" << iiinError;
        }
    }
    if (!iiinReady)
    {
        const QString stagedIiin =
            QDir(SolverFilePaths::outputInputDirectory(projectDir))
                .filePath(QStringLiteral("IIIN.DAT"));
        if (QFileInfo::exists(stagedIiin))
        {
            QFile::remove(targetIiin);
            iiinReady = QFile::copy(stagedIiin, targetIiin);
        }
    }
    if (!iiinReady || !QFileInfo::exists(targetIiin))
    {
        solverWarning(nullptr, QStringLiteral("请检查网格"),
                             QStringLiteral("当前网格无法用于块体稳定计算。"));
        return;
    }

    if (blockPage->exportDatFiles(planePages))
    {
        launchCaveBlockSolverExecutable(analysisNode);
    }
    else
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("块体稳定计算数据准备失败。请检查滑块面和参数设置后重试。"));
    }
    catch (const std::exception& e)
    {
        qCWarning(caeSolverLog) << "洞室块体稳定性计算失败:" << e.what();
    }
}


void Solver::connectStopRequest(QObject* page) const
{
    if (!page || page->metaObject()->indexOfSignal("stopRequested()") < 0)
        return;

    connect(page, SIGNAL(stopRequested()), this, SLOT(stopSolverExecutable()), Qt::UniqueConnection);
}

void Solver::setComputeWidgetRunning(QWidget* widget, bool computing) const
{
    if (!widget)
        return;

    QMetaObject::invokeMethod(widget, "setComputing", Qt::DirectConnection, Q_ARG(bool, computing));
}

void Solver::consumeSolverOutput()
{
    if (!m_solverProcess) return;
    const QString rawOutput = QString::fromLocal8Bit(m_solverProcess->readAllStandardOutput());
    if (rawOutput.isEmpty()) return;
    // 磁盘求解日志保留 Fortran 原始输出，便于故障追溯与错误尾部提取；
    // 前端界面日志按行做字段映射显示，避免半行截断和空行刷屏。
    appendSolverRawDiskLog(m_activeAnalysisWorkspace, rawOutput);
    const SolverLogFormatter::AnalysisMode logMode =
        SolverLogFormatter::modeFromAnalysis(m_activeAnalysisKind, m_activeAnalysisType);
    m_solverStdoutBuffer += rawOutput;
    int newlinePos = -1;
    while ((newlinePos = m_solverStdoutBuffer.indexOf(QLatin1Char('\n'))) >= 0)
    {
        const QString oneLine = m_solverStdoutBuffer.left(newlinePos);
        m_solverStdoutBuffer.remove(0, newlinePos + 1);
        const QString formatted = SolverLogFormatter::formatLine(oneLine, logMode);
        if (!formatted.isEmpty())
            qInfo().noquote() << (QStringLiteral("__RAW__") + formatted);
    }
    if (!nativeSolverErrorTail(rawOutput.toLocal8Bit().toStdString()).empty())
        m_solverErrorOutputSeen = true;

    // Acknowledge the console solver's final key prompt, then wait for its
    // actual finished signal. Output text never completes or kills a run.
    // Note: Fortran list-directed READ(*,*) ignores bare newlines ("\n") and
    // blocks until a non-whitespace token is received.
    if (rawOutput.contains(QStringLiteral("输入任意键"))
        || rawOutput.contains(QStringLiteral("输入0，退出"))
        || rawOutput.contains(QStringLiteral("是否继续"))
        || rawOutput.contains(QStringLiteral("PRESS ANY LETTER"), Qt::CaseInsensitive)
        || rawOutput.contains(QStringLiteral("PRESS ANY KEY"), Qt::CaseInsensitive)
        || rawOutput.contains(QStringLiteral("INPUT ANY KEY"), Qt::CaseInsensitive)
        || rawOutput.contains(QStringLiteral("INPUT ANY CHAR"), Qt::CaseInsensitive)
        || rawOutput.contains(QStringLiteral("ENTER ANY NUM"), Qt::CaseInsensitive))
        m_solverProcess->write("0\n");
}

void Solver::handleSolverProcessFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    EventManager::instance().sendEvent(QStringLiteral("solver.process.finished"));
    if (!m_solverProcess) return;
    m_solverProcess->disconnect(this);
    for (auto* timer : m_solverProcess->findChildren<QTimer*>()) timer->stop();
    const QString remaining = QString::fromLocal8Bit(m_solverProcess->readAllStandardOutput());
    if (!remaining.isEmpty())
    {
        appendSolverRawDiskLog(m_activeAnalysisWorkspace, remaining);
        m_solverStdoutBuffer += remaining;
        if (!nativeSolverErrorTail(remaining.toLocal8Bit().toStdString()).empty())
            m_solverErrorOutputSeen = true;
    }
    if (!m_solverStdoutBuffer.isEmpty())
    {
        const SolverLogFormatter::AnalysisMode logMode =
            SolverLogFormatter::modeFromAnalysis(m_activeAnalysisKind, m_activeAnalysisType);
        const QStringList tailLines = m_solverStdoutBuffer.split(QLatin1Char('\n'));
        m_solverStdoutBuffer.clear();
        for (const QString& line : tailLines)
        {
            const QString formatted = SolverLogFormatter::formatLine(line, logMode);
            if (!formatted.isEmpty())
                qInfo().noquote() << (QStringLiteral("__RAW__") + formatted);
        }
    }
    // Replay native diagnostics that were written only to unit 110. They are
    // displayed as logs and never used to override the process exit status.
    if (!m_solverErrorOutputSeen)
    {
        const QString error = solverErrorContextFromRunLogs(m_activeAnalysisWorkspace, m_solverStartedAtMs);
        if (!error.isEmpty())
        {
            printSolverOutput(m_activeAnalysisWorkspace, error);
            m_solverErrorOutputSeen = true;
        }
    }
    if (m_solverErrorOutputSeen && m_solverFailureDetail.isEmpty())
        m_solverFailureDetail = QStringLiteral("求解器输出了中止错误信息，请查看日志。");
    if (m_solverFailureDetail.isEmpty() && exitCode == 0
        && exitStatus == QProcess::NormalExit
        && m_activeAnalysisKind == QStringLiteral("SeepageAnalysis"))
    {
        if (m_solverFailureDetail.isEmpty() && !m_seepageContinuationUuid.isEmpty())
        {
            ProjectNode* node = findAnalysisNodeByUuid(m_seepageContinuationUuid);
            auto* page = node ? dynamic_cast<SeepageWidget*>(node->getPage()) : nullptr;
            const QString workspace = m_activeAnalysisWorkspace;
            auto& variables = PublicVariables::instance();
            bool prepared = page && variables.set(PublicConstants::kSolverRunDirectoryKey,
                                                  workspace, QStringLiteral("solver_runtime"));
            for (const QString name : {QStringLiteral("ISEEP.DAT"), QStringLiteral("III110.DAT")})
            {
                if (!prepared) break;
                const QString source = QDir(workspace).filePath(name);
                const QString target = QDir(workspace).filePath(QStringLiteral("STEADY_") + name);
                if (QFileInfo::exists(target)) prepared = QFile::remove(target);
                if (prepared) prepared = QFile::copy(source, target);
            }
            prepared = prepared && page->exportIseepDatFile(2);
            if (!prepared)
                m_solverFailureDetail = QStringLiteral("稳态已完成，但无法准备非稳态计算输入。");
            else
            {
                const auto widget = m_activeComputeWidget;
                qInfo().noquote() << QStringLiteral("稳态渗流已完成，继续当前工况的非稳态计算。");
                // Do not publish an intermediate completed/stopped event or
                // advance the batch queue between the two stages.
                m_solverFinishedNotified = true;
                finishSolverProcess(false);
                m_pendingComputeWidget = widget;
                variables.set(PublicConstants::kSolverRunDirectoryKey, workspace,
                              QStringLiteral("solver_runtime"));
                if (!launchSolverExecutable(node, QStringLiteral("渗流分析")))
                {
                    writeAnalysisManifest(workspace, node->getUuid(), node->text(0),
                        QStringLiteral("SeepageAnalysis"), QStringLiteral("渗流分析"), QStringLiteral("failed"));
                    if (m_batchActive && !m_batchCurrentUuid.isEmpty())
                    {
                        completeBatchItem(false, QStringLiteral("非稳态计算未启动"));
                        QTimer::singleShot(0, this, &Solver::startNextBatchCompute);
                    }
                }
                return;
            }
        }
    }

    const bool succeeded = exitStatus == QProcess::NormalExit && exitCode == 0
                           && m_solverFailureDetail.isEmpty();
    if (succeeded)
    {
        notifySolverFinished();

        if (m_activeAnalysisKind == QStringLiteral("SeepageAnalysis") && m_root)
        {
            for (ProjectNode* analysis : m_root->getChildren())
            {
                if (analysis &&
                    analysis->data(0, ProjectNode::RoleKind).toString()
                        == QStringLiteral("DamAnalysis"))
                    syncDamConditionalNodes(analysis);
            }
        }
    }
    else
    {
        writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                              m_activeAnalysisName, m_activeAnalysisKind,
                              m_activeAnalysisType, QStringLiteral("failed"));

        printSolverOutput(m_activeAnalysisWorkspace, QStringLiteral("计算失败，请查看求解器日志。"));
        if (!m_batchActive)
        {
            QMessageBox::warning(nullptr, QStringLiteral("计算失败"),
                QStringLiteral("%1失败，请查看求解器日志。").arg(m_activeAnalysisType));
        }
    }

    const bool batchItemFinished = m_batchActive && !m_batchCurrentUuid.isEmpty();
    finishSolverProcess(false);
    if (batchItemFinished)
    {
        completeBatchItem(succeeded, succeeded ? QString() : QStringLiteral("求解失败"));
        QTimer::singleShot(0, this, &Solver::startNextBatchCompute);
    }
}

void Solver::finishSolverProcess(bool terminateProcess)
{
    clearSolverRunDirectory();
    if (terminateProcess && !m_solverFinishedNotified && m_solverFailureDetail.isEmpty()
        && !m_activeAnalysisWorkspace.isEmpty())
        writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                              m_activeAnalysisName, m_activeAnalysisKind,
                              m_activeAnalysisType, QStringLiteral("stopped"));

    if (m_solverProcess)
    {
        m_solverProcess->disconnect(this);
        if (terminateProcess && m_solverProcess->state() != QProcess::NotRunning)
        {
#ifdef Q_OS_WIN
            // ErrShow is a child process and otherwise survives its parent,
            // leaving a modal legacy error dialog after a stopped calculation.
            QProcess::execute(QStringLiteral("taskkill"),
                {QStringLiteral("/PID"), QString::number(m_solverProcess->processId()),
                 QStringLiteral("/T"), QStringLiteral("/F")});
#endif
            m_solverProcess->kill();
            m_solverProcess->waitForFinished(3000);
        }
        m_solverProcess->deleteLater();
        m_solverProcess = nullptr;
    }

    setComputeWidgetRunning(m_activeComputeWidget, false);
    m_activeComputeWidget = nullptr;
    m_activeProjectDir.clear();
    m_activeAnalysisWorkspace.clear();
    m_activeAnalysisUuid.clear();
    m_activeAnalysisName.clear();
    m_activeAnalysisKind.clear();
    m_activeAnalysisType.clear();
    m_solverFailureDetail.clear();
    m_solverStdoutBuffer.clear();
    m_solverErrorOutputSeen=false;
    m_solverStartedAtMs = 0;
    m_seepageContinuationUuid.clear();
}

void Solver::clearSolverRunDirectory() const
{
    auto& variables = PublicVariables::instance();
    const QString key = QString::fromLatin1(PublicConstants::kSolverRunDirectoryKey);
    if (variables.ownerOf(key) == QStringLiteral("solver_runtime"))
        variables.remove(key, QStringLiteral("solver_runtime"));
}

ProjectNode* Solver::findChildByPageType(ProjectNode* parent, const QString& pageType) const
{
    if (!parent)
        return nullptr;
    for (ProjectNode* child : parent->getChildren())
    {
        if (child && child->getPage() && child->getPage()->getPageType() == pageType)
            return child;
    }
    return nullptr;
}

bool Solver::canDeleteNode(ProjectNode* node) const
{
    if (!node || node == m_root)
        return false;
    const QString kind = node->data(0, ProjectNode::RoleKind).toString();
    static const QSet<QString> fixedKinds = {
        QStringLiteral("SeepageBoundary"), QStringLiteral("StressBoundary"),
        QStringLiteral("CaveLiningInnerBoundary"),
        QStringLiteral("CaveLiningOuterBoundary"),
        QStringLiteral("CaveCraneBeamArea"),
        QStringLiteral("DamIceRegion"),
        QStringLiteral("DamDynamicAnalysis"),
        QStringLiteral("QuietBoundary"),
        QStringLiteral("SlopeReinforcementField"),
        QStringLiteral("SlopeLimitEquilibriumSection")};
    if (fixedKinds.contains(kind))
        return false;

    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
    if (!parent)
        return false;
    if (kind == QStringLiteral("SlopeExcavationStage"))
    {
        auto* slopePage = dynamic_cast<SlopeStabilityWidget*>(parent->getPage());
        return slopePage && slopePage->excavationSettings()
               && slopePage->excavationSettings()->stageCount() > 1;
    }
    if (kind == QStringLiteral("FillStorageCycle"))
        return countFillStorageCycles(parent) > 1;
    if (kind == QStringLiteral("SeepageNaturalBoundary"))
        return countGeoStressChildren(
                   parent, QStringLiteral("SeepageBoundaryNaturalSeepage")) > 1;
    if (kind == QStringLiteral("CaveExcavationBody"))
        return countGeoStressChildren(parent, QStringLiteral("CaveExcavationBody")) > 1;
    if (kind == QStringLiteral("CaveBlockPlane"))
        return countGeoStressChildren(parent, QStringLiteral("CaveBlockPlane")) > 1;
    if (kind == QStringLiteral("GeoStressRegressionSideFace"))
        return countGeoStressChildren(parent, QStringLiteral("GeoStressRegressionSideFace"))
               > minimumGeoStressSideFaceCount();
    if (kind == QStringLiteral("GeoStressRegression"))
    {
        if (auto* slope = dynamic_cast<SlopeStabilityWidget*>(parent->getPage()))
            if (!slope->excavationEnabled())
                return true;
        return countGeoStressChildren(parent, QStringLiteral("GeoStressRegressionAnalysis")) > 1;
    }
    if (kind == QStringLiteral("CaveSupportComputation"))
        return countGeoStressChildren(parent, QStringLiteral("CaveSupportComputation")) > 1;
    if (kind == QStringLiteral("GeoStressRegressionMeasurePoint"))
        return countGeoStressChildren(parent,
                                      QStringLiteral("GeoStressRegressionMeasurePoint")) > 1;
    if (kind == QStringLiteral("GeoStressRegressionOuterForce"))
        return countGeoStressChildren(parent,
                                      QStringLiteral("GeoStressRegressionOuterForce")) > 1;
    return true;
}

void Solver::syncGeoStressConditionalNodes(ProjectNode* geostressNode) const
{
    auto* page = geostressNode
        ? dynamic_cast<GeoStressRegressionWidget*>(geostressNode->getPage()) : nullptr;
    if (!page) return;
    const bool active = page->calculationModeCode() != 0;
    for (auto* child : geostressNode->getChildren())
    {
        if (!child || !child->getPage()) continue;
        const auto type = child->getPage()->getPageType();
        if (type != QStringLiteral("GeoStressRegressionSideFace")
            && type != QStringLiteral("GeoStressRegressionMeasurePoint")
            && type != QStringLiteral("GeoStressRegressionOuterForce")) continue;
        int count = 0;
        bool childActive = active;
        if (auto* side = dynamic_cast<GeoStressSideFacePage*>(child->getPage()))count = side->selectionCount();
        else if (auto* points = dynamic_cast<GeoStressMeasurePointPage*>(child->getPage()))count = points->points().size();
        else if (auto* force = dynamic_cast<GeoStressOuterForcePage*>(child->getPage()))
        {
            force->setCalculationMode(page->calculationModeCode());
            count = force->selectionCount();
            childActive = true;
        }
        updateBoundaryNodeStatus(child, count, childActive,
            QStringLiteral("仅计算自重应力时不参与计算；切换至实测地应力回归后启用。"));
    }
}

void Solver::navigateToChildByPageType(ProjectNode* owner, const QString& pageType) const
{
    if (!owner || pageType.isEmpty())
        return;
    ProjectNode* target = findChildByPageType(owner, pageType);
    if (!target)
        return;
    if (target->isHidden())
        target->setHidden(false);
    owner->setExpanded(true);
    if (auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>())
        pm->setCurrentItem(target);
}

void Solver::setConditionalNodeVisibility(ProjectNode* node, bool enabled) const
{
    if (!node)
        return;
    if (!enabled)
    {
        if (QTreeWidget* tree = node->treeWidget())
        {
            QTreeWidgetItem* current = tree->currentItem();
            bool insideNode = false;
            for (QTreeWidgetItem* p = current; p; p = p->parent())
            {
                if (p == node)
                {
                    insideNode = true;
                    break;
                }
            }
            if (insideNode && node->parent())
                tree->setCurrentItem(node->parent());
        }
    }
    const bool wasHidden = node->isHidden();
    node->setData(0, ProjectNode::RoleConditionallyHidden, !enabled);
    if (node->treeWidget() != nullptr)
        node->setHidden(!enabled);
    if (enabled && wasHidden && node->parent())
        node->parent()->setExpanded(true);
}

void Solver::updateBoundaryNodeStatus(ProjectNode* node, int selectionCount, bool enabled,
                                      const QString& disabledReason) const
{
    if (!node)
        return;
    node->setData(0, ProjectNode::RoleDimmed, !enabled);
    node->setForeground(0, enabled ? QBrush() : QBrush(QColor(QStringLiteral("#8a95a5"))));
    if (node->icon(0).isNull())
        node->updateDefaultIcon();

    Qt::ItemFlags flags = node->flags();
    flags.setFlag(Qt::ItemIsEnabled, enabled);
    flags.setFlag(Qt::ItemIsSelectable, enabled);
    node->setFlags(flags);
    if (node->getPage() && node->getPage()->getWidget())
        node->getPage()->getWidget()->setEnabled(enabled);

    // 条件未启用时隐藏节点但保留后台对象与选区数据，消灭树上“点不动的灰节点”。
    setConditionalNodeVisibility(node, enabled);

    QString objectName = QStringLiteral("网格节点");
    if (dynamic_cast<StressBoundaryPage*>(node->getPage()))
    {
        const int dimension =
            PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
        objectName = dimension == 2 ? QStringLiteral("网格边") : QStringLiteral("网格面");
    }
    else if (dynamic_cast<CaveCraneBeamAreaPage*>(node->getPage()))
    {
        objectName = QStringLiteral("实体区域");
    }
    QStringList tooltip;
    const QString relationship = solverNodeRelationshipHint(node);
    if (!relationship.isEmpty())
        tooltip.push_back(relationship);
    if (!enabled)
        tooltip.push_back(disabledReason.isEmpty() ? QStringLiteral("未启用") : disabledReason);
    tooltip.push_back(QStringLiteral("选择对象：%1").arg(objectName));
    tooltip.push_back(selectionCount > 0 ? QStringLiteral("已选择 %1 个").arg(selectionCount)
                                         : QStringLiteral("未选择"));
    if (auto* seepageBoundary = dynamic_cast<SeepageBoundaryPage*>(node->getPage()))
    {
        if (seepageBoundary->hasHydraulicParameters())
        {
            if (seepageBoundary->usesWaterLevel())
                tooltip.push_back(QStringLiteral("水位：%1 m")
                                      .arg(seepageBoundary->waterLevel(), 0, 'g', 10));
            else if (seepageBoundary->usesFlux())
                tooltip.push_back(QStringLiteral("通量：%1 m/s")
                                      .arg(seepageBoundary->flux(), 0, 'g', 10));
        }
        if (seepageBoundary->getPageType()
            == QStringLiteral("SeepageBoundaryNaturalSeepage"))
        {
            const int correction = seepageBoundary->naturalHeadCorrection();
            tooltip.push_back(
                correction == 1 ? QStringLiteral("水头处理：低于上游水头时改为上游水头")
              : correction == 2 ? QStringLiteral("水头处理：低于下游水头时改为下游水头")
                                : QStringLiteral("水头处理：保持天然水头"));
        }
    }
    node->setToolTip(0, tooltip.join(QLatin1Char('\n')));
}

void Solver::connectBoundaryStatus(ProjectNode* node) const
{
    if (!node || !node->getPage())
        return;
    if (auto* page = dynamic_cast<SeepageBoundaryPage*>(node->getPage()))
    {
        connect(page, &SeepageBoundaryPage::selectionCountChanged, this,
                [this, node](int count)
                {
                    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
                    if (parent && parent->data(0, ProjectNode::RoleKind).toString() ==
                                      QStringLiteral("SeepageAnalysis"))
                        syncSeepageConditionalNodes(parent);
                    else if (parent && parent->data(0, ProjectNode::RoleKind).toString() ==
                                               QStringLiteral("DamAnalysis"))
                        syncDamConditionalNodes(parent);
                    else
                        updateBoundaryNodeStatus(node, count);
                });
        connect(page, &SeepageBoundaryPage::hydraulicParametersChanged, this,
                [this, node, page]()
                {
                    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
                    if (parent && parent->data(0, ProjectNode::RoleKind).toString() ==
                                      QStringLiteral("SeepageAnalysis"))
                        syncSeepageConditionalNodes(parent);
                    else
                        updateBoundaryNodeStatus(node, page->selectionCount());
                });
        updateBoundaryNodeStatus(node, page->selectionCount());
    }
    else if (auto* page = dynamic_cast<StressBoundaryPage*>(node->getPage()))
    {
        connect(page, &StressBoundaryPage::selectionCountChanged, this,
                [this, node](int count)
                {
                    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
                    if (parent && parent->data(0, ProjectNode::RoleKind).toString() ==
                                      QStringLiteral("DamAnalysis"))
                        syncDamConditionalNodes(parent);
                    else if (parent && parent->data(0, ProjectNode::RoleKind).toString() ==
                                           QStringLiteral("CaveSupportComputation"))
                        syncCaveSupportConditionalNodes(parent);
                    else
                        updateBoundaryNodeStatus(node, count);
                });
        updateBoundaryNodeStatus(node, page->selectionCount());
    }
    else if (auto* page = dynamic_cast<GeoStressOuterForcePage*>(node->getPage()))
    {
        connect(page, &GeoStressOuterForcePage::selectionCountChanged, this,
                [this, node](int count)
                {
                    auto* parent = dynamic_cast<ProjectNode*>(node->parent());
                    if (parent && parent->data(0, ProjectNode::RoleKind).toString() ==
                                      QStringLiteral("GeoStressRegression"))
                        syncGeoStressConditionalNodes(parent);
                    else
                        updateBoundaryNodeStatus(node, count);
                });
        updateBoundaryNodeStatus(node, page->selectionCount());
    }
}

void Solver::syncSeepageConditionalNodes(ProjectNode* analysisNode) const
{
    auto* page = analysisNode ? dynamic_cast<SeepageWidget*>(analysisNode->getPage()) : nullptr;
    if (!page)
        return;

    bool upstreamAvailable = false;
    bool downstreamAvailable = false;
    double upstreamLevel = 0.0;
    double downstreamLevel = 0.0;

    // 天然渗流初始面的水头处理直接引用同一分析工况中的上下游水位。
    // 只有真正的水位边界且已经选择节点时，才作为可用参考值。
    for (ProjectNode* child : analysisNode->getChildren())
    {
        auto* boundary = child ? dynamic_cast<SeepageBoundaryPage*>(child->getPage()) : nullptr;
        if (!boundary || !boundary->usesWaterLevel() || boundary->selectionCount() <= 0)
            continue;
        if (boundary->getPageType() == QStringLiteral("SeepageBoundaryUpstreamWater"))
        {
            upstreamAvailable = true;
            upstreamLevel = boundary->waterLevel();
        }
        else if (boundary->getPageType() == QStringLiteral("SeepageBoundaryDownstreamWater"))
        {
            downstreamAvailable = true;
            downstreamLevel = boundary->waterLevel();
        }
    }

    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (auto* boundary = child ? dynamic_cast<SeepageBoundaryPage*>(child->getPage()) : nullptr)
        {
            bool enabled = true;
            QString reason;
            if (boundary->getPageType() == QStringLiteral("SeepageBoundaryNaturalSeepage"))
            {
                enabled = page->effectiveNaturalFreeSurfaceEnabled();
                reason = page->computeType() == 2
                    ? QStringLiteral("纯非稳定渗流不使用天然渗流场")
                    : QStringLiteral("天然渗流未启用");
                boundary->setNaturalReferenceWaterLevels(
                    upstreamAvailable, upstreamLevel,
                    downstreamAvailable, downstreamLevel);
            }
            else if (boundary->getPageType() == QStringLiteral("SeepageBoundaryDrainWell"))
            {
                enabled = page->drainWellEnabled();
                reason = QStringLiteral("排水井未启用");
            }
            updateBoundaryNodeStatus(child, boundary->selectionCount(), enabled, reason);
        }
    }
}

QVector<QPair<QString, QString>> Solver::seepageAnalysisSources() const
{
    QVector<QPair<QString, QString>> sources;
    if (!m_root)
        return sources;

    for (ProjectNode* node : m_root->getChildren())
    {
        if (!node ||
            node->data(0, ProjectNode::RoleKind).toString()
                != QStringLiteral("SeepageAnalysis"))
            continue;
        sources.push_back(qMakePair(node->getUuid(), node->text(0).trimmed()));
    }
    return sources;
}

ProjectNode* Solver::findAnalysisNodeByUuid(const QString& uuid) const
{
    if (!m_root || uuid.trimmed().isEmpty())
        return nullptr;

    for (ProjectNode* node : m_root->getChildren())
    {
        if (node && node->getUuid() == uuid)
            return node;
    }
    return nullptr;
}

bool Solver::prepareDamSeepageFiles(FillStorageCyclePage* cyclePage,
                                    int cycleIndex,
                                    const QString& projectDir,
                                    QString* errorMessage) const
{
    if (errorMessage)
        errorMessage->clear();
    if (!cyclePage)
        return false;

    cyclePage->clearPreparedSeepageFiles();
    if (!cyclePage->needsSeepageAssociation())
        return true;

    auto fail = [errorMessage](const QString& message)
    {
        if (errorMessage)
            *errorMessage = message;
        return false;
    };

    ProjectNode* sourceNode =
        findAnalysisNodeByUuid(cyclePage->seepageSourceUuid());
    if (!sourceNode ||
        sourceNode->data(0, ProjectNode::RoleKind).toString()
            != QStringLiteral("SeepageAnalysis"))
        return fail(QStringLiteral("关联的渗流工况不存在，请重新选择。"));

    const QString sourceWorkspace = analysisWorkspace(sourceNode);
    const QString steadyDir =
        seepageResultDirectory(sourceWorkspace, QStringLiteral("SEEPCASE01"));
    const QString transientDir =
        seepageResultDirectory(sourceWorkspace, QStringLiteral("SEEPDYNA01"));
    const bool needBody = cyclePage->usesImportedSeepageBody();
    const bool needHead = cyclePage->usesImportedSeepageHead();

    QString headPath;
    QString bodyPath;
    QString description;

    if (cyclePage->seepageResultType() == QStringLiteral("steady"))
    {
        description = QStringLiteral("稳态结果");
        if (!steadyDir.isEmpty())
        {
            headPath = QDir(steadyDir).filePath(QStringLiteral("IIDISP.TXT"));
            bodyPath = QDir(steadyDir).filePath(QStringLiteral("INBODY.TXT"));
        }
    }
    else
    {
        const QString selectedStep = cyclePage->seepageTransientStep();
        if (selectedStep.isEmpty())
            return fail(QStringLiteral("请选择一个明确的非稳态计算时刻。"));

        description = cyclePage->seepageTransientResultLabel();
        if (description.isEmpty())
            description = QStringLiteral("所选非稳态计算时刻");

        if (selectedStep == QStringLiteral("final"))
        {
            if (!transientDir.isEmpty())
            {
                headPath =
                    QDir(transientDir).filePath(QStringLiteral("IIDISP.TXT"));
                bodyPath =
                    QDir(transientDir).filePath(QStringLiteral("INBODY.TXT"));
            }
        }
        else
        {
            bool stepOk = false;
            const int step = selectedStep.toInt(&stepOk);
            if (!stepOk || step < 0)
                return fail(QStringLiteral("所选非稳态计算时刻无效。"));

            if (!transientDir.isEmpty())
            {
                headPath = QDir(transientDir).filePath(
                    QStringLiteral("STEP%1_IIDISP.TXT").arg(step));
                bodyPath = QDir(transientDir).filePath(
                    QStringLiteral("STEP%1_INBODY.TXT").arg(step));
            }
        }
    }

    if (needHead && !QFileInfo::exists(headPath))
        return fail(QStringLiteral("%1缺少节点水头文件。").arg(description));
    if (needBody && !QFileInfo::exists(bodyPath))
        return fail(QStringLiteral("%1缺少节点体力文件。").arg(description));

    const QString currentIiin =
        QDir(SolverFilePaths::outputInputDirectory(projectDir))
            .filePath(QStringLiteral("IIIN.DAT"));
    const int currentNodeCount = readFirstLineInteger(currentIiin, 0);
    if (currentNodeCount <= 0)
        return fail(QStringLiteral("无法读取当前土石坝网格节点数。"));

    // IFILL.DAT 第一行的 DIR_DEFAULT 指向“计算输入”目录；
    // PACKIIWL/FILLFTSEEP2/FILLFBLOAD2 都从该目录读取 CAHEAD/CABODY。
    const QString inputDirectory =
        SolverFilePaths::outputInputDirectory(projectDir);
    if (!QDir().mkpath(inputDirectory))
        return fail(QStringLiteral("无法写入土石坝计算输入目录。"));

    QString preparedHeadFile;
    QString preparedBodyFile;
    if (needHead)
    {
        const int sourceNodeCount = seepageFieldNodeCount(headPath);
        if (sourceNodeCount != currentNodeCount)
        {
            return fail(
                QStringLiteral("关联工况“%1”的节点水头与当前网格不一致（%2 / %3 个节点）。")
                    .arg(sourceNode->text(0).trimmed())
                    .arg(sourceNodeCount)
                    .arg(currentNodeCount));
        }

        preparedHeadFile =
            QStringLiteral("SEEP_C%1_HEAD.TXT")
                .arg(cycleIndex, 2, 10, QLatin1Char('0'));
        if (!copyFileReplacing(
                headPath, QDir(inputDirectory).filePath(preparedHeadFile)))
            return fail(QStringLiteral("复制%1节点水头失败。").arg(description));
    }

    if (needBody)
    {
        const int sourceNodeCount = seepageFieldNodeCount(bodyPath);
        if (sourceNodeCount != currentNodeCount)
        {
            return fail(
                QStringLiteral("关联工况“%1”的节点体力与当前网格不一致（%2 / %3 个节点）。")
                    .arg(sourceNode->text(0).trimmed())
                    .arg(sourceNodeCount)
                    .arg(currentNodeCount));
        }

        preparedBodyFile =
            QStringLiteral("SEEP_C%1_BODY.TXT")
                .arg(cycleIndex, 2, 10, QLatin1Char('0'));
        if (!copyFileReplacing(
                bodyPath, QDir(inputDirectory).filePath(preparedBodyFile)))
            return fail(QStringLiteral("复制%1节点体力失败。").arg(description));
    }

    cyclePage->setPreparedSeepageFiles(
        preparedHeadFile, preparedBodyFile);
    return true;
}

void Solver::syncQuietBoundaryNode(ProjectNode* owner) const
{
    if (!owner || !owner->getPage()) return;
    auto* page = owner->getPage();
    ProjectNode* node = findChildByPageType(owner, QStringLiteral("QuietBoundary"));
    auto* check = page->findChild<QCheckBox*>("quietBoundaryCheck");
    auto* selection = page->findChild<QuietBoundarySelector*>("quietBoundarySelector");
    if (!node)
    {
        if (!check || !selection) return;
        auto* boundary = new QuietBoundaryPage(check, selection);
        const QUuid id = QUuid::createUuidV5(QUuid(owner->getUuid()), QByteArrayLiteral("QuietBoundary"));
        node = new ProjectNode(QStringLiteral("粘弹性边界"), id.toString(), boundary);
        setupNodeRole(node, QStringLiteral("QuietBoundary"));
        owner->addChild(node);
        connect(check, &QCheckBox::toggled, this, [this, owner](bool) { syncQuietBoundaryNode(owner); });
    }
    bool dynamicEnabled = true;
    if (auto* dam = dynamic_cast<DamAnalysisWidget*>(page))
    {
        const auto arr = dam->saveJson().value(QStringLiteral("base_values")).toArray();
        const int m = arr.size() >= 19 ? arr.at(18).toString().toInt() : 1;
        dynamicEnabled = (m == 2 || m == 3);
    }
    else if (auto* cave = dynamic_cast<CaveSupportComputationPage*>(page))
        dynamicEnabled = (cave->calculationTypeCode() == 2 || cave->calculationTypeCode() == 3);
    else if (auto* slope = dynamic_cast<SlopeStabilityWidget*>(page))
    {
        const auto arr = slope->saveJson().value(QStringLiteral("base_values")).toArray();
        const int m = arr.size() >= 19 ? arr.at(18).toString().toInt() : 1;
        dynamicEnabled = (m == 2 || m == 3);
    }
    const bool active = dynamicEnabled && check && check->isChecked();
    if (auto* boundaryPage = node->getPage())
    {
        if (auto* sel = boundaryPage->findChild<QuietBoundarySelector*>())
        {
            sel->setEnabled(active);
            if (!active) sel->stop();
        }
    }
    updateBoundaryNodeStatus(
        node, 0, active,
        dynamicEnabled ? QStringLiteral("粘弹性边界未勾选启用")
                       : QStringLiteral("仅静力计算模式下不使用粘弹性边界"));
}

void Solver::connectSlopeExcavationSignals(SlopeStabilityWidget* page, ProjectNode* analysisNode)
{
    if (!page || !analysisNode)
        return;
    connect(page, &SlopeStabilityWidget::initialStressRequested, this,
            [this, analysisNode]() { addGeoStressRegressionNode(analysisNode, true, false); });
    connect(page, &SlopeStabilityWidget::excavationStructureChanged, this,
            [this, analysisNode]() { syncSlopeExcavationNodes(analysisNode, true); });
    connect(page, &SlopeStabilityWidget::navigateToExcavationStageRequested, this,
            [this, analysisNode](int index) { navigateToSlopeExcavationStage(analysisNode, index); });
    connect(page, &SlopeStabilityWidget::navigateToReinforcementRequested, this,
            [this, analysisNode]() { navigateToSlopeReinforcement(analysisNode); });
}

void Solver::syncSlopeExcavationNodes(ProjectNode* analysisNode, bool expandOnEnable)
{
    auto* slopePage =
        analysisNode ? dynamic_cast<SlopeStabilityWidget*>(analysisNode->getPage()) : nullptr;
    auto* excavation = slopePage ? slopePage->excavationSettings() : nullptr;
    if (!excavation)
        return;

    QHash<BasePage*, ProjectNode*> existingStageNodes;
    ProjectNode* existingReinforcementNode = nullptr;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        const QString kind = child->data(0, ProjectNode::RoleKind).toString();
        if (kind == QStringLiteral("SlopeExcavationStage"))
        {
            if (auto* proxy = dynamic_cast<SlopeExcavationProxyPage*>(child->getPage()))
                existingStageNodes.insert(proxy->target(), child);
        }
        else if (kind == QStringLiteral("SlopeReinforcementField"))
        {
            existingReinforcementNode = child;
        }
    }

    if (!excavation->enabled())
    {
        for (ProjectNode* node : existingStageNodes)
        {
            analysisNode->removeChild(node);
            deleteNodeRecursively(node);
        }
        if (existingReinforcementNode)
        {
            analysisNode->removeChild(existingReinforcementNode);
            deleteNodeRecursively(existingReinforcementNode);
        }
        if (ProjectNode* geoNode = findChildByPageType(analysisNode, QStringLiteral("GeoStressRegressionAnalysis")))
        {
            updateBoundaryNodeStatus(geoNode, 0, false, QStringLiteral("未启用边坡分级开挖，可右键删除或重新启用分级开挖。"));
            syncGeoStressConditionalNodes(geoNode);
        }
        normalizeChildNodeOrder(analysisNode);
        return;
    }

    // 启用分级开挖时自动准备地应力回归分析子节点，避免用户遗漏初始地应力步骤。
    ProjectNode* geoNode = findChildByPageType(analysisNode, QStringLiteral("GeoStressRegressionAnalysis"));
    if (!geoNode)
    {
        addGeoStressRegressionNode(analysisNode, false, false);
        geoNode = findChildByPageType(analysisNode, QStringLiteral("GeoStressRegressionAnalysis"));
    }
    if (geoNode)
    {
        updateBoundaryNodeStatus(geoNode, 0, true, QString());
        syncGeoStressConditionalNodes(geoNode);
    }

    QSet<ProjectNode*> keptStageNodes;
    const int count = excavation->stageCount();
    for (int i = 0; i < count; ++i)
    {
        CaveExcavationBodyPage* stage = excavation->stagePage(i);
        if (!stage)
            continue;
        const QString title = QStringLiteral("开挖级 %1").arg(i + 1);
        const QString hint = QStringLiteral(
            "当前为第 %1 级开挖：请在下方或三维视图中拾取本级移除的边坡实体区域；"
            "可在左侧工程树右键新增、删除或调整开挖级顺序。").arg(i + 1);

        ProjectNode* node = existingStageNodes.value(stage, nullptr);
        if (node)
        {
            keptStageNodes.insert(node);
            if (auto* proxy = dynamic_cast<SlopeExcavationProxyPage*>(node->getPage()))
                proxy->setHintText(hint);
        }
        else
        {
            auto* proxy = new SlopeExcavationProxyPage(
                QStringLiteral("SlopeExcavationStage"), stage, excavation->storageHost(), hint);
            const QUuid id = QUuid::createUuid();
            node = new ProjectNode(title, id.toString(), proxy);
            setupNodeRole(node, QStringLiteral("SlopeExcavationStage"));
            analysisNode->addChild(node);
            keptStageNodes.insert(node);
        }
        node->setData(0, kSlopeExcavationStageIndexRole, i);
        setSolverNodeTitle(node, title);
    }

    for (ProjectNode* node : existingStageNodes)
    {
        if (!keptStageNodes.contains(node))
        {
            analysisNode->removeChild(node);
            deleteNodeRecursively(node);
        }
    }

    if (excavation->reinforced() && excavation->reinforcement())
    {
        if (!existingReinforcementNode)
        {
            const QString hint = QStringLiteral(
                "设置边坡开挖面的加固锚杆/喷护等效参数；仅在“开挖与加固”模式下生效。");
            auto* proxy = new SlopeExcavationProxyPage(
                QStringLiteral("SlopeReinforcementField"), excavation->reinforcement(),
                excavation->storageHost(), hint);
            const QUuid id = QUuid::createUuidV5(
                QUuid(analysisNode->getUuid()), QByteArrayLiteral("SlopeReinforcementField"));
            auto* node = new ProjectNode(QStringLiteral("开挖面加固"), id.toString(), proxy);
            setupNodeRole(node, QStringLiteral("SlopeReinforcementField"));
            analysisNode->addChild(node);
        }
    }
    else if (existingReinforcementNode)
    {
        analysisNode->removeChild(existingReinforcementNode);
        deleteNodeRecursively(existingReinforcementNode);
    }

    normalizeChildNodeOrder(analysisNode);
    syncChildNodeNames(analysisNode);
    if (expandOnEnable)
        analysisNode->setExpanded(true);
}

void Solver::navigateToSlopeExcavationStage(ProjectNode* analysisNode, int stageIndex)
{
    if (!analysisNode)
        return;
    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    if (!pm)
        return;
    analysisNode->setExpanded(true);
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (child && child->data(0, ProjectNode::RoleKind).toString()
                         == QStringLiteral("SlopeExcavationStage")
            && child->data(0, kSlopeExcavationStageIndexRole).toInt() == stageIndex)
        {
            pm->setCurrentItem(child);
            return;
        }
    }
    pm->setCurrentItem(analysisNode);
}

void Solver::navigateToSlopeReinforcement(ProjectNode* analysisNode)
{
    if (!analysisNode)
        return;
    auto* pm = ServiceRegistry::instance().getService<ProjectManagerService>();
    if (!pm)
        return;
    analysisNode->setExpanded(true);
    if (ProjectNode* node =
            findChildByPageType(analysisNode, QStringLiteral("SlopeReinforcementField")))
    {
        pm->setCurrentItem(node);
        return;
    }
    pm->setCurrentItem(analysisNode);
}

void Solver::syncDamConditionalNodes(ProjectNode* analysisNode) const
{
    syncQuietBoundaryNode(analysisNode);
    auto* page = analysisNode ? dynamic_cast<DamAnalysisWidget*>(analysisNode->getPage()) : nullptr;
    if (!page)
        return;

    const int calculationType = page->dynamicOnlyEnabled()
                                    ? 2
                                    : (page->dynamicAnalysisEnabled() ? 3 : 1);
    const bool staticEnabled = calculationType == 1 || calculationType == 3;
    const bool dynamicEnabled = calculationType == 2 || calculationType == 3;

    QVector<FillStorageCyclePage*> fillPages;
    ProjectNode* dynamicNode = nullptr;
    DamDynamicAnalysisPage* dynamicPage = nullptr;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        if (auto* candidate = dynamic_cast<FillStorageCyclePage*>(child->getPage()))
        {
            fillPages.append(candidate);
            continue;
        }
        if (!dynamicPage)
        {
            if (auto* candidate = dynamic_cast<DamDynamicAnalysisPage*>(child->getPage()))
            {
                dynamicPage = candidate;
                dynamicNode = child;
            }
        }
    }

    // 一个土石坝分析节点本身就是一个工况；动力分析子节点随模式按需显隐（保留配置不丢数据）。
    if (dynamicNode)
    {
        dynamicNode->setData(0, ProjectNode::RoleDimmed, !dynamicEnabled);
        dynamicNode->setForeground(
            0, dynamicEnabled ? QBrush() : QBrush(QColor(QStringLiteral("#8a95a5"))));
        if (dynamicNode->icon(0).isNull())
            dynamicNode->updateDefaultIcon();

        Qt::ItemFlags flags = dynamicNode->flags();
        flags.setFlag(Qt::ItemIsEnabled, dynamicEnabled);
        flags.setFlag(Qt::ItemIsSelectable, dynamicEnabled);
        dynamicNode->setFlags(flags);
        if (dynamicNode->getPage() && dynamicNode->getPage()->getWidget())
            dynamicNode->getPage()->getWidget()->setEnabled(dynamicEnabled);

        setConditionalNodeVisibility(dynamicNode, dynamicEnabled);

        QStringList tooltip;
        const QString relationship = solverNodeRelationshipHint(dynamicNode);
        if (!relationship.isEmpty())
            tooltip.push_back(relationship);
        if (!dynamicEnabled)
            tooltip.push_back(QStringLiteral("当前为仅静力计算，动力分析不参与本次计算"));
        dynamicNode->setToolTip(0, tooltip.join(QLatin1Char('\n')));
    }

    if (dynamicPage)
    {
        dynamicPage->setAnalysisEnabled(dynamicEnabled);
        dynamicPage->setModalExtractionOrder(page->modalExtractionOrder());
    }

    const QVector<QPair<QString, QString>> seepageSources = seepageAnalysisSources();
    const bool faceDam = page->damType() != 4;
    bool usesFace = false;
    bool usesBaseUplift = false;
    bool usesLinearUplift = false;
    for (FillStorageCyclePage* fillPage : fillPages)
    {
        fillPage->setDamType(page->damType());
        fillPage->setAnalysisMode(calculationType);
        fillPage->setAvailableSeepageSources(seepageSources);
        if (dynamicPage)
            fillPage->applyDynamicAnalysisState(dynamicPage->solverState(), dynamicEnabled);
        else
            fillPage->applyDynamicAnalysisState(QJsonObject(), false);

        QVector<int> transientSteps;
        QMap<int, QString> transientLabels;
        bool hasTransientFinal = false;
        ProjectNode* sourceNode = findAnalysisNodeByUuid(fillPage->seepageSourceUuid());
        if (sourceNode && fillPage->needsSeepageAssociation())
        {
            const QString transientDir =
                seepageResultDirectory(analysisWorkspace(sourceNode), QStringLiteral("SEEPDYNA01"));
            const bool needHead = fillPage->usesImportedSeepageHead();
            const bool needBody = fillPage->usesImportedSeepageBody();
            if (!transientDir.isEmpty())
            {
                transientSteps = transientResultSteps(transientDir, needHead, needBody);
                transientLabels = transientResultLabels(
                    analysisWorkspace(sourceNode), transientDir, transientSteps);
                const QFileInfo finalHead(QDir(transientDir).filePath(QStringLiteral("IIDISP.TXT")));
                const QFileInfo finalBody(QDir(transientDir).filePath(QStringLiteral("INBODY.TXT")));
                hasTransientFinal =
                    (!needHead || (finalHead.isFile() && finalHead.size() > 0))
                    && (!needBody || (finalBody.isFile() && finalBody.size() > 0));
            }
        }
        if (fillPage->needsSeepageAssociation())
            fillPage->setAvailableTransientResults(
                transientSteps, hasTransientFinal, transientLabels);
        usesFace = usesFace || (staticEnabled && fillPage->usesDamFacePressure());
        usesBaseUplift = usesBaseUplift || (staticEnabled && faceDam && fillPage->usesDamBaseUplift());
        usesLinearUplift = usesLinearUplift || (staticEnabled && faceDam && fillPage->usesLinearDamBaseUplift());
    }

    const bool usesModal = dynamicPage && dynamicPage->usesModalAnalysis();
    page->setModalAnalysisRequired(dynamicEnabled && usesModal);
    const bool coreDam = page->damType() == 2 || page->damType() == 3;
    page->setUpliftReductionRequired(usesLinearUplift || (staticEnabled && coreDam));
    int suggestedUpstreamAxis = 0;
    for (ProjectNode* child : analysisNode->getChildren())
    {
        if (auto* boundary = child ? dynamic_cast<StressBoundaryPage*>(child->getPage()) : nullptr)
        {
            const QString pageType = boundary->getPageType();
            const bool upstreamBoundary =
                pageType == QStringLiteral("StressBoundaryDamUpstream");
            const bool baseBoundary =
                pageType == QStringLiteral("StressBoundaryDamBase");
            const bool enabled = upstreamBoundary ? usesFace
                                                  : (baseBoundary ? usesBaseUplift : false);
            if (upstreamBoundary && boundary->selectionCount() > 0)
            {
                auto* meshSvc =
                    ServiceRegistry::instance().getService<MeshModuleControllerService>();
                vtkUnstructuredGrid* grid = meshSvc ? meshSvc->getVtkUnstructuredGridSolid() : nullptr;
                if (grid)
                {
                    const QJsonObject st = boundary->saveJson();
                    const bool faceMode = boundary->isFacePickMode();
                    const QJsonArray arr = st.value(faceMode ? QStringLiteral("face_solid")
                                                             : QStringLiteral("edge_solid")).toArray();
                    QVector<vtkIdType> keys;
                    keys.reserve(arr.size());
                    for (const QJsonValue& v : arr)
                        keys.push_back(v.toVariant().toLongLong());
                    const int inferred =
                        ExteriorBoundaryHelper::inferDominantNormalAxis(grid, keys, faceMode);
                    if (inferred == 1 || inferred == 2)
                        suggestedUpstreamAxis = inferred;
                }
            }

            QString reason;
            if (upstreamBoundary)
            {
                reason = !staticEnabled
                             ? QStringLiteral("当前为仅动力计算，坝体水面压力边界不参与本次计算")
                             : QStringLiteral("坝体水面压力未启用");
            }
            else if (baseBoundary)
            {
                if (!faceDam)
                    reason = QStringLiteral("均质坝不使用坝基扬压力边界");
                else if (!staticEnabled)
                    reason = QStringLiteral("当前为仅动力计算，坝基扬压力边界不参与本次计算");
                else
                    reason = QStringLiteral("坝基扬压力未启用");
            }
            else
            {
                reason = QStringLiteral("当前工况不启用此边界");
            }

            // 土石坝工况的固定子节点始终保留在树中。
            // 条件不满足时仅置灰并禁用，不再通过隐藏/显示改变树结构。
            updateBoundaryNodeStatus(child, boundary->selectionCount(), enabled, reason);
        }
        else if (auto* region = child ? dynamic_cast<SeepageBoundaryPage*>(child->getPage()) : nullptr)
        {
            const bool enabled = region->getPageType() != QStringLiteral("DamIceRegion")
                                 || page->freezeThawEnabled();
            if (region->getPageType() == QStringLiteral("DamIceRegion"))
                page->setIceRegionSelectionCount(region->selectionCount());
            updateBoundaryNodeStatus(child, region->selectionCount(), enabled,
                                     QStringLiteral("结冰区域变形未启用"));
        }
    }
    page->syncUpstreamAxisWithModel(suggestedUpstreamAxis);
}

void Solver::syncCaveSupportConditionalNodes(ProjectNode* supportNode) const
{
    syncQuietBoundaryNode(supportNode);
    auto* page = supportNode
        ? dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage()) : nullptr;
    if (!page)
        return;

    const bool showStatic = (page->calculationTypeCode() != 2);
    const bool liningInnerRequired = showStatic && page->liningInnerBoundaryRequired();
    const bool liningOuterRequired = showStatic && page->liningOuterBoundaryRequired();
    const bool craneEnabled = showStatic && page->craneBeamEnabled();
    int innerCount = 0;
    int outerCount = 0;
    int craneCount = 0;
    QVector<int> craneMaterials;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        const QString type = child->getPage()->getPageType();
        if (auto* boundary = dynamic_cast<StressBoundaryPage*>(child->getPage()))
        {
            if (type == QStringLiteral("CaveLiningInnerBoundary"))
            {
                innerCount = boundary->selectionCount();
                updateBoundaryNodeStatus(
                    child, boundary->selectionCount(), liningInnerRequired,
                    QStringLiteral("未启用衬砌洞内水压"));
            }
            else if (type == QStringLiteral("CaveLiningOuterBoundary"))
            {
                outerCount = boundary->selectionCount();
                updateBoundaryNodeStatus(
                    child, boundary->selectionCount(), liningOuterRequired,
                    QStringLiteral("未启用衬砌外水压"));
            }
        }
        else if (auto* cranePage = dynamic_cast<CaveCraneBeamAreaPage*>(child->getPage()))
        {
            craneCount = cranePage->selectionCount();
            if (craneEnabled)
            {
                QString ignoredErr;
                craneMaterials = cranePage->selectedMaterialIds(&ignoredErr);
            }
            updateBoundaryNodeStatus(
                child, cranePage->selectionCount(), craneEnabled,
                QStringLiteral("吊车梁施工未启用"));
        }
    }
    page->setCraneBeamMaterials(craneMaterials);
    page->setLiningSelectionCounts(innerCount, outerCount);
    page->setCraneBeamSelectionCount(craneCount);
    syncCavernExcavationCoverageHints(supportNode);

    if (m_activeCaveOverviewPage && m_activeCaveOverviewPage->isOverviewTabVisible()
        && !m_activeCaveOverviewUuid.isEmpty())
    {
        if (ProjectNode* owner = topLevelAnalysisNode(supportNode);
            owner && owner->getUuid() == m_activeCaveOverviewUuid)
        {
            refreshCaveOverview(m_activeCaveOverviewPage, owner);
        }
    }
}

void Solver::bindCaveLiningAutoDetect(ProjectNode* supportNode, StressBoundaryPage* page,
                                      bool innerBoundary) const
{
    if (!supportNode || !page)
        return;

    const QString btnText = innerBoundary ? QStringLiteral("自动识别衬砌内边界")
                                          : QStringLiteral("自动识别衬砌外边界");
    page->setAutoDetectAction(
        btnText,
        [this, supportNode, innerBoundary](QVector<vtkIdType>& outKeys, QString* message) -> bool
        {
            return detectCaveLiningBoundaryKeys(supportNode, innerBoundary, outKeys, message);
        });
}

void Solver::autoDetectEmptyLiningBoundaries(ProjectNode* supportNode) const
{
    auto* page = supportNode
        ? dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage())
        : nullptr;
    if (!page || page->calculationTypeCode() == 2)
        return;

    const bool needInner = page->liningInnerBoundaryRequired();
    const bool needOuter = page->liningOuterBoundaryRequired();
    if (!needInner && !needOuter)
        return;

    for (ProjectNode* child : supportNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        auto* boundary = dynamic_cast<StressBoundaryPage*>(child->getPage());
        if (!boundary || boundary->selectionCount() > 0)
            continue;
        const QString type = child->getPage()->getPageType();
        if (needInner && type == QStringLiteral("CaveLiningInnerBoundary"))
            boundary->runAutoDetect();
        else if (needOuter && type == QStringLiteral("CaveLiningOuterBoundary"))
            boundary->runAutoDetect();
    }
}

bool Solver::detectCaveLiningBoundaryKeys(ProjectNode* supportNode, bool innerBoundary,
                                          QVector<vtkIdType>& outKeys, QString* message) const
{
    outKeys.clear();
    auto fail = [message](const QString& text)
    {
        if (message)
            *message = text;
        return false;
    };

    if (!supportNode)
        return fail(QStringLiteral("未找到洞室开挖与加固节点。"));

    PickManager& pm = PickManager::instance();
    pm.updateStructure();

    vtkUnstructuredGrid* grid = pm.solidGrid();
    if (!grid || grid->GetNumberOfCells() <= 0)
    {
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
        {
            grid = meshSvc->getVtkUnstructuredGridSolid();
            if (!grid || grid->GetNumberOfCells() <= 0)
                grid = meshSvc->getVtkUnstructuredGrid();
        }
    }
    if (!grid || grid->GetNumberOfCells() <= 0)
        return fail(QStringLiteral("当前工程尚未加载可用网格。"));

    auto* materialSvc = ServiceRegistry::instance().getService<MaterialManagerService>();
    const QMap<int, RockMaterialInfo> rockInfos =
        materialSvc ? materialSvc->rockMaterialInfos() : QMap<int, RockMaterialInfo>{};
    if (rockInfos.isEmpty())
        return fail(QStringLiteral("未检测到围岩开挖材料，请先在材料中将衬砌材料设为“再生材料”。"));

    auto* supportPage = dynamic_cast<CaveSupportComputationPage*>(supportNode->getPage());
    const bool craneEnabled = supportPage && supportPage->craneBeamEnabled();

    QSet<int> craneElemIds;
    QSet<int> craneMatIds;
    QSet<int> excavatedElemIds;
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (!child || !child->getPage())
            continue;
        if (auto* cranePage = dynamic_cast<CaveCraneBeamAreaPage*>(child->getPage());
            cranePage && craneEnabled)
        {
            for (int eid : cranePage->selectedElementIds())
                craneElemIds.insert(eid);
            QString ignored;
            for (int mid : cranePage->selectedMaterialIds(&ignored))
                craneMatIds.insert(mid);
        }
    }
    for (ProjectNode* child : supportNode->getChildren())
    {
        if (auto* bodyPage = child ? dynamic_cast<CaveExcavationBodyPage*>(child->getPage()) : nullptr)
        {
            for (int eid : bodyPage->selectedElementIds())
            {
                if (!craneElemIds.contains(eid))
                    excavatedElemIds.insert(eid);
            }
        }
    }

    const int meshDim = PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
    const int targetDim = (meshDim == 2) ? 2 : 3;

    vtkDataArray* matArr = grid->GetCellData() ? grid->GetCellData()->GetArray("MATYPE") : nullptr;
    vtkDataArray* elemArr = grid->GetCellData() ? grid->GetCellData()->GetArray("elem_id") : nullptr;
    if (!matArr)
        return fail(QStringLiteral("网格缺少材料分区属性（MATYPE），无法自动识别衬砌边界。"));

    QSet<vtkIdType> liningCells;
    QSet<vtkIdType> excavatedCells;
    QSet<vtkIdType> rockCells;

    const vtkIdType nCells = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != targetDim)
            continue;
        const int mat = static_cast<int>(matArr->GetTuple1(cid));
        if (mat <= 1)
            continue;
        const int eid = elemArr ? static_cast<int>(elemArr->GetTuple1(cid))
                                : static_cast<int>(cid + 1);

        const bool isLiningMat = rockInfos.contains(mat)
            && rockInfos[mat].hasExcavationState
            && rockInfos[mat].excavationState == 1
            && !craneElemIds.contains(eid)
            && !craneMatIds.contains(mat);
        if (isLiningMat)
        {
            liningCells.insert(cid);
        }
        else if (excavatedElemIds.contains(eid))
        {
            excavatedCells.insert(cid);
        }
        else
        {
            rockCells.insert(cid);
        }
    }

    if (liningCells.isEmpty())
    {
        return fail(QStringLiteral("未检测到衬砌再生材料单元（请先在材料中将衬砌材料设为“再生材料”，且不要与吊车梁区域重叠）。"));
    }
    if (innerBoundary && excavatedCells.isEmpty())
    {
        return fail(QStringLiteral("尚未设置开挖体单元，无法识别衬砌与洞腔接触的内边界。"));
    }

    grid->BuildLinks();
    const QSet<vtkIdType>& targetNeighbors = innerBoundary ? excavatedCells : rockCells;
    auto neighbors = vtkSmartPointer<vtkIdList>::New();

    for (vtkIdType cid : std::as_const(liningCells))
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        if (targetDim == 3)
        {
            const int nFaces = cell->GetNumberOfFaces();
            for (int f = 0; f < nFaces; ++f)
            {
                vtkCell* face = cell->GetFace(f);
                if (!face || face->GetNumberOfPoints() < 3)
                    continue;
                neighbors->Reset();
                grid->GetCellNeighbors(cid, face->GetPointIds(), neighbors);
                bool matches = false;
                for (vtkIdType ni = 0; ni < neighbors->GetNumberOfIds(); ++ni)
                {
                    if (targetNeighbors.contains(neighbors->GetId(ni)))
                    {
                        matches = true;
                        break;
                    }
                }
                if (matches)
                    outKeys.push_back(pm.packFaceKey(cid, f));
            }
        }
        else
        {
            const int nEdges = cell->GetNumberOfEdges();
            for (int e = 0; e < nEdges; ++e)
            {
                vtkCell* edge = cell->GetEdge(e);
                if (!edge || edge->GetNumberOfPoints() < 2)
                    continue;
                neighbors->Reset();
                grid->GetCellNeighbors(cid, edge->GetPointIds(), neighbors);
                bool matches = false;
                for (vtkIdType ni = 0; ni < neighbors->GetNumberOfIds(); ++ni)
                {
                    if (targetNeighbors.contains(neighbors->GetId(ni)))
                    {
                        matches = true;
                        break;
                    }
                }
                if (matches)
                    outKeys.push_back(pm.packEdgeKey(cid, e));
            }
        }
    }

    std::sort(outKeys.begin(), outKeys.end());
    outKeys.erase(std::unique(outKeys.begin(), outKeys.end()), outKeys.end());

    if (outKeys.isEmpty())
    {
        return fail(innerBoundary
                        ? QStringLiteral("未找到衬砌再生材料与开挖体之间的接触面，请检查衬砌材料与开挖区域划分。")
                        : QStringLiteral("未找到衬砌再生材料与保留围岩之间的接触面，请检查衬砌材料与围岩网格划分。"));
    }

    if (message)
    {
        const QString unit = (targetDim == 3) ? QStringLiteral("个面") : QStringLiteral("条边");
        *message = innerBoundary
            ? QStringLiteral("已自动识别衬砌内边界：%1 %2（衬砌与洞腔接触面）。").arg(outKeys.size()).arg(unit)
            : QStringLiteral("已自动识别衬砌外边界：%1 %2（衬砌与围岩接触面）。").arg(outKeys.size()).arg(unit);
    }
    return true;
}

ProjectNode* Solver::topLevelAnalysisNode(ProjectNode* node) const
{
    ProjectNode* current = node;
    while (current && current != m_root)
    {
        auto* parent = dynamic_cast<ProjectNode*>(current->parent());
        if (parent == m_root)
            return current;
        current = parent;
    }
    return nullptr;
}

QString Solver::analysisWorkspace(ProjectNode* node) const
{
    ProjectNode* owner = topLevelAnalysisNode(node);
    if (!owner)
        return {};

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString().trimmed();
    const QString analysisUuid = owner->getUuid().trimmed();
    const QString key = workspaceKey(analysisUuid);
    if (projectDir.isEmpty() || analysisUuid.isEmpty() || key.isEmpty())
        return {};

    const QDir project(QDir(projectDir).absolutePath());
    const QString rootPath = project.absolutePath();
    const QString baseName = safeWorkspaceName(owner->text(0));
    QString desiredPath = QDir(rootPath).filePath(baseName);

    if (QDir(desiredPath).exists())
    {
        const QString existingUuid = workspaceManifestUuid(desiredPath);
        if (existingUuid.isEmpty() || existingUuid == analysisUuid)
        {
            migrateWorkspaceManifestName(desiredPath);
            removeCopiedProjectMetadata(desiredPath);
            return QDir(desiredPath).absolutePath();
        }
        int suffix = 2;
        do
        {
            desiredPath = QDir(rootPath).filePath(
                QStringLiteral("%1(%2)").arg(baseName).arg(suffix++));
        } while (QDir(desiredPath).exists() &&
                 workspaceManifestUuid(desiredPath) != analysisUuid);
    }

    QString existingPath;
    const QDir currentRoot(rootPath);
    if (currentRoot.exists())
    {
        const QFileInfoList candidates = currentRoot.entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& candidate : candidates)
        {
            if (workspaceManifestUuid(candidate.absoluteFilePath()) == analysisUuid)
            {
                existingPath = candidate.absoluteFilePath();
                break;
            }
        }
    }

    const QStringList legacyRootNames = {
        QString::fromUtf8(kLegacyNamedAnalysisWorkspaceRoot),
        QString::fromLatin1(kLegacyAnalysisWorkspaceRoot)};
    for (const QString& legacyRootName : legacyRootNames)
    {
        if (!existingPath.isEmpty())
            break;
        const QString legacyRootPath = project.filePath(legacyRootName);
        const QDir legacyRoot(legacyRootPath);
        const QStringList directNames = {key, baseName};
        for (const QString& directName : directNames)
        {
            const QString directLegacyPath = legacyRoot.filePath(directName);
            if (QDir(directLegacyPath).exists() &&
                workspaceManifestUuid(directLegacyPath) == analysisUuid)
            {
                existingPath = directLegacyPath;
                break;
            }
        }
        if (!existingPath.isEmpty())
            break;

        const QFileInfoList candidates = legacyRoot.entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& candidate : candidates)
        {
            if (workspaceManifestUuid(candidate.absoluteFilePath()) == analysisUuid)
            {
                existingPath = candidate.absoluteFilePath();
                break;
            }
        }
    }

    if (!existingPath.isEmpty())
    {
        if (QDir().mkpath(rootPath) &&
            QDir::cleanPath(existingPath).compare(QDir::cleanPath(desiredPath),
                                                  Qt::CaseInsensitive) != 0 &&
            QDir().rename(existingPath, desiredPath))
            existingPath = desiredPath;

        migrateWorkspaceManifestName(existingPath);
        removeCopiedProjectMetadata(existingPath);
        for (const QString& legacyRootName : legacyRootNames)
        {
            QDir legacyRoot(project.filePath(legacyRootName));
            if (legacyRoot.exists() &&
                legacyRoot.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty())
                project.rmdir(legacyRootName);
        }
        return QDir(existingPath).absolutePath();
    }

    return QDir(desiredPath).absolutePath();
}

bool Solver::prepareAnalysisWorkspace(ProjectNode* node, bool caveBlock, QString* workspaceDir,
                                      QString* runDir) const
{
    ProjectNode* owner = topLevelAnalysisNode(node);
    const QString workspacePath = analysisWorkspace(owner);
    const QString projectPath =
        QDir(PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString())
            .absolutePath();
    if (!owner || workspacePath.isEmpty() || !QDir(projectPath).exists() ||
        !QDir().mkpath(workspacePath))
        return false;

    if (caveBlock)
    {
        const QString source = QDir(projectPath).filePath(QStringLiteral("SliderCase"));
        const QString target = QDir(workspacePath).filePath(QStringLiteral("SliderCase"));
        if (!QDir(source).exists() || !replaceDirectoryTree(source, target))
            return false;
        if (runDir)
            *runDir = QDir(target).absolutePath();
    }
    else
    {
        // Refresh staged inputs while preserving this analysis node's existing result directories.
        QDir workspace(workspacePath);
        const QString manifestName =
            QString::fromUtf8(PublicConstants::kSolverAnalysisManifestFileName);
        const QString legacyManifestName =
            QString::fromLatin1(kLegacyAnalysisManifestFileName);
        const QFileInfoList staleRootFiles = workspace.entryInfoList(QDir::Files);
        for (const QFileInfo& file : staleRootFiles)
        {
            if (file.fileName().compare(manifestName, Qt::CaseInsensitive) != 0 &&
                file.fileName().compare(legacyManifestName, Qt::CaseInsensitive) != 0 &&
                !QFile::remove(file.absoluteFilePath()))
                return false;
        }

        const QDir project(projectPath);
        const QString sourceInput = SolverFilePaths::projectInputDirectory(projectPath);
        const QString targetInput = SolverFilePaths::analysisInputDirectory(workspacePath);
        if (!QDir(sourceInput).exists() || !replaceDirectoryTree(sourceInput, targetInput))
            return false;

        const QString ownerKind = owner->data(0, ProjectNode::RoleKind).toString();
        const QString sourceGeoStress = project.filePath(QStringLiteral("GEOSTR"));
        const QString targetGeoStress = workspace.filePath(QStringLiteral("GEOSTR"));
        if (ownerKind == QStringLiteral("CaveExcavationAnalysis") && QDir(sourceGeoStress).exists())
        {
            const QDir targetGeoDir(targetGeoStress);
            const QFileInfo tMod(targetGeoDir.filePath(QStringLiteral("MODSTR.TXT")));
            const QFileInfo tIsg(targetGeoDir.filePath(QStringLiteral("ISGMAR.TXT")));
            const bool targetComplete =
                tMod.isFile() && tMod.size() > 0 && tIsg.isFile() && tIsg.size() > 0;
            if (!targetComplete && !copyDirectoryTree(sourceGeoStress, targetGeoStress))
                return false;
        }

        if (runDir)
            *runDir = workspace.absolutePath();
    }

    if (workspaceDir)
        *workspaceDir = QDir(workspacePath).absolutePath();
    return true;
}

bool Solver::writeAnalysisManifest(const QString& workspaceDir, const QString& analysisUuid,
                                   const QString& analysisName, const QString& analysisKind,
                                   const QString& analysisType, const QString& state) const
{
    if (workspaceDir.isEmpty() || !QDir().mkpath(workspaceDir))
        return false;

    const QString manifestPath = QDir(workspaceDir).filePath(
        QString::fromUtf8(PublicConstants::kSolverAnalysisManifestFileName));
    const QString legacyManifestPath = QDir(workspaceDir).filePath(
        QString::fromLatin1(kLegacyAnalysisManifestFileName));
    QJsonObject root;
    QFile existing(QFileInfo::exists(manifestPath) ? manifestPath : legacyManifestPath);
    if (existing.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        const QJsonDocument document = QJsonDocument::fromJson(existing.readAll());
        if (document.isObject())
            root = document.object();
        existing.close();
    }

    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("analysisUuid"), analysisUuid);
    root.insert(QStringLiteral("analysisName"), analysisName);
    root.insert(QStringLiteral("analysisKind"), analysisKind);
    root.insert(QStringLiteral("lastAnalysisType"), analysisType);
    root.insert(QStringLiteral("state"), state);
    root.remove(QStringLiteral("convergenceWarnings"));
    root.remove(QStringLiteral("resultQuality"));
    root.insert(QStringLiteral("updatedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));

    if (state == QStringLiteral("completed"))
    {
        QJsonArray completedTypes = root.value(QStringLiteral("completedTypes")).toArray();
        bool found = false;
        for (const QJsonValue& value : completedTypes)
            found = found || value.toString() == analysisType;
        if (!found)
            completedTypes.append(analysisType);
        root.insert(QStringLiteral("completedTypes"), completedTypes);
        root.insert(QStringLiteral("completedAt"),
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    }

    QSaveFile file(manifestPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    const bool committed = file.commit();
    if (committed && QFileInfo::exists(legacyManifestPath))
        QFile::remove(legacyManifestPath);
    return committed;
}

void Solver::updateAnalysisManifestName(ProjectNode* node) const
{
    ProjectNode* owner = topLevelAnalysisNode(node);
    if (!owner || owner != node)
        return;

    const QString workspacePath = analysisWorkspace(owner);
    if (workspacePath.isEmpty())
        return;
    const QString manifestPath = QDir(workspacePath).filePath(
        QString::fromUtf8(PublicConstants::kSolverAnalysisManifestFileName));
    const QString legacyManifestPath = QDir(workspacePath).filePath(
        QString::fromLatin1(kLegacyAnalysisManifestFileName));
    QFile existing(QFileInfo::exists(manifestPath) ? manifestPath : legacyManifestPath);
    if (!existing.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    const QJsonDocument document = QJsonDocument::fromJson(existing.readAll());
    existing.close();
    if (!document.isObject())
        return;
    QJsonObject root = document.object();
    root.insert(QStringLiteral("analysisName"), owner->text(0).trimmed());
    root.insert(QStringLiteral("analysisKind"),
                owner->data(0, ProjectNode::RoleKind).toString());
    root.insert(QStringLiteral("updatedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));

    QSaveFile file(manifestPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (file.commit() && QFileInfo::exists(legacyManifestPath))
        QFile::remove(legacyManifestPath);
}

void Solver::notifySolverFinished()
{
    if (m_solverFinishedNotified)
        return;

    m_solverFinishedNotified = true;

    if (!writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                               m_activeAnalysisName, m_activeAnalysisKind,
                               m_activeAnalysisType, QStringLiteral("completed")))
        qCWarning(caeSolverLog) << "failed to update analysis result manifest";

    QVariantMap data;
    data.insert(QStringLiteral("analysisType"), m_activeAnalysisType);
    data.insert(QStringLiteral("analysisUuid"), m_activeAnalysisUuid);
    data.insert(QStringLiteral("analysisName"), m_activeAnalysisName);
    data.insert(QStringLiteral("analysisKind"), m_activeAnalysisKind);
    data.insert(QStringLiteral("projectDir"), QDir(m_activeProjectDir).absolutePath());
    data.insert(QStringLiteral("resultRoot"), QDir(m_activeAnalysisWorkspace).absolutePath());
    EventManager::instance().sendEvent(PublicConstants::kEventSolverFinished, data);
}

void Solver::stopSolverExecutable()
{
    EventManager::instance().sendEvent(QStringLiteral("solver.process.finished"));
    if (m_batchActive)
    {
        if (m_root && !m_batchCurrentUuid.isEmpty())
        {
            if (auto* page = dynamic_cast<SolverSettingWidget*>(m_root->getPage()))
                page->setBatchItemStatus(m_batchCurrentUuid, QStringLiteral("已停止"));
        }
        m_batchQueue.clear();
        finishSolverProcess(true);
        finishBatchCompute(true);
        return;
    }
    finishSolverProcess(true);
}

bool Solver::beginCommonCompute(
    ProjectNode* analysisNode, const QString& analysisType,
    const QMap<int, int>& damDynamicSourceMappings,
    bool deferInouseExport)
{
    struct WaitCursorGuard
    {
        bool active = false;
        WaitCursorGuard()
        {
            if (QApplication::instance())
            {
                QApplication::setOverrideCursor(Qt::WaitCursor);
                active = true;
            }
        }
        ~WaitCursorGuard()
        {
            if (active && QApplication::instance())
                QApplication::restoreOverrideCursor();
        }
    } waitCursor;
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    try
    {
    clearSolverRunDirectory();
    if (!analysisNode)
        return false;

    if (!analysisNode->getPage())
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("%1设置未正确加载。请重新打开工程后再试。").arg(analysisType));
        return false;
    }

    if (m_solverProcess)
    {
        if (QMessageBox::question(nullptr, QStringLiteral("已有计算正在进行"),
                                  QStringLiteral("是否停止当前计算并开始“%1”？")
                                      .arg(analysisType),
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes)
            return false;
        finishSolverProcess(true);
    }

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    ProjectNode* owner = topLevelAnalysisNode(analysisNode);
    QString workspaceDir;
    QString runDir;
    if (!owner || !prepareAnalysisWorkspace(analysisNode, false, &workspaceDir, &runDir) ||
        !writeAnalysisManifest(workspaceDir, owner->getUuid(), owner->text(0).trimmed(),
                               owner->data(0, ProjectNode::RoleKind).toString(), analysisType,
                               QStringLiteral("preparing")) ||
        !PublicVariables::instance().set(PublicConstants::kSolverRunDirectoryKey, runDir,
                                         QStringLiteral("solver_runtime")))
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("无法准备%1数据。请先保存工程，并确认工程所在位置可以正常写入。")
                .arg(analysisType));
        return false;
    }
    const auto fail = [this, owner, workspaceDir, analysisType]() -> bool
    {
        printSolverOutput(workspaceDir,QStringLiteral("%1数据准备失败；工作目录：%2。请查看上方具体错误。").arg(analysisType,workspaceDir));
        writeAnalysisManifest(workspaceDir, owner->getUuid(), owner->text(0).trimmed(),
                              owner->data(0, ProjectNode::RoleKind).toString(), analysisType,
                              QStringLiteral("failed"));
        clearSolverRunDirectory();
        return false;
    };

    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    printSolverOutput(workspaceDir,QStringLiteral("\n[%1] 准备%2：%3\n计算目录：%4\n输入目录：%5")
        .arg(QDateTime::currentDateTime().toString(Qt::ISODate),analysisType,owner->text(0),workspaceDir,inputDir.absolutePath()));
    if (!QDir().mkpath(inputDir.absolutePath()))
    {
        qCWarning(caeSolverLog).noquote()<<QStringLiteral("无法创建计算输入目录：%1").arg(inputDir.absolutePath());
        return fail();
    }

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    bool sourceIsDat = false;
    if (meshSvc)
    {
        const QString targetIiin = inputDir.filePath(QStringLiteral("IIIN.DAT"));
        const QString sourceMeshPath = meshSvc->sourceMeshFilePath();
        const QFileInfo sourceInfo(sourceMeshPath);
        sourceIsDat = sourceInfo.exists() && sourceInfo.suffix().compare("dat", Qt::CaseInsensitive) == 0;

        if (sourceIsDat)
        {
            // 未经编辑的原始 DAT 允许复用原文件；若目标位置不是同一文件则覆盖更新，避免残留旧工况副本。
            const QString sourceAbs = QFileInfo(sourceMeshPath).absoluteFilePath();
            const QString targetAbs = QFileInfo(targetIiin).absoluteFilePath();
            const bool sameFile =
                QDir::cleanPath(sourceAbs).compare(QDir::cleanPath(targetAbs), Qt::CaseInsensitive) == 0;
            bool copied = sameFile && QFileInfo::exists(targetIiin);
            if (!sameFile)
            {
                if (QFile::exists(targetIiin))
                    QFile::remove(targetIiin);
                copied = QFile::copy(sourceMeshPath, targetIiin);
            }
            if (!copied)
            {
                solverWarning(
                    nullptr, QStringLiteral("请检查网格"),
                    QStringLiteral("%1缺少可用网格。请重新导入或重新生成网格后重试。")
                        .arg(analysisType));
                return fail();
            }
        }
        else
        {
            QString iiinErr;
            if (!meshSvc->exportIiinDatFile(targetIiin, &iiinErr))
            {
                qCWarning(caeSolverLog).noquote() << analysisType << "网格计算数据生成失败:" << iiinErr;
                solverWarning(
                    nullptr, QStringLiteral("请检查网格"),
                    QStringLiteral("%1无法使用当前网格。请检查网格后重试。")
                        .arg(analysisType));
                return fail();
            }
        }
    }

    auto* physicalFieldService = ServiceRegistry::instance().getService<PhysicalFieldService>();
    if (physicalFieldService)
    {
        const bool isGeneralStatic =
            owner && dynamic_cast<GeneralStaticWidget*>(owner->getPage()) != nullptr;
        auto* slope = owner ? dynamic_cast<SlopeStabilityWidget*>(owner->getPage()) : nullptr;
        const auto slopeState = slope ? slope->saveJson() : QJsonObject();
        const auto slopeValues = slopeState.value(QStringLiteral("base_values")).toArray();
        const bool isLegacySlopeCustomLoad =
            slope != nullptr && slopeValues.size() >= 19 &&
            slopeValues[7].toString() == QStringLiteral("2") &&
            slopeValues[18].toString() == QStringLiteral("1");

        if (physicalFieldService->hasPrescribedDisplacements() &&
            !isGeneralStatic && !isLegacySlopeCustomLoad)
        {
            solverWarning(
                nullptr, QStringLiteral("请检查指定位移"),
                QStringLiteral("当前自动施工、动力或渗流流程不会采用独立指定位移。请使用“通用静力分析”工况。"));
            return fail();
        }
        if (!physicalFieldService->generateIIIDFile())
        {
            qCWarning(caeSolverLog).noquote()
                << QStringLiteral("位移约束文件 IIID.DAT 生成失败：%1").arg(inputDir.absolutePath());
            return fail();
        }

        // 严格按节点作用域导出 IIWL.DAT：
        // - 通用静力分析：仅导出本分析节点下绑定的荷载子节点；
        // - 兼容旧版边坡自定义外部荷载：优先本节点，其次回退到迁移后的首个通用静力节点；
        // - 其他专有分析（土石坝/洞室/渗流/默认边坡）：传空作用域，避免误导性检查或串味。
        ProjectNode* loadScopeRoot = nullptr;
        if (isGeneralStatic)
        {
            loadScopeRoot = owner;
        }
        else if (isLegacySlopeCustomLoad)
        {
            bool ownerHasLoads = false;
            for (ProjectNode* child : owner->getChildren())
            {
                if (child && isStaticLoadNodeKind(child->data(0, ProjectNode::RoleKind).toString()))
                {
                    ownerHasLoads = true;
                    break;
                }
            }
            if (ownerHasLoads)
            {
                loadScopeRoot = owner;
            }
            else if (m_root)
            {
                for (ProjectNode* analysis : m_root->getChildren())
                {
                    if (analysis &&
                        analysis->data(0, ProjectNode::RoleKind).toString() ==
                            QStringLiteral("GeneralStaticAnalysis"))
                    {
                        loadScopeRoot = analysis;
                        break;
                    }
                }
            }
        }

        if (!physicalFieldService->generateIIWLFileForScope(loadScopeRoot))
        {
            solverWarning(nullptr, QStringLiteral("请检查荷载设置"),
                          QStringLiteral("无法生成当前荷载，请修正荷载设置后重试。"));
            return fail();
        }
    }

    auto* materialManagerService = ServiceRegistry::instance().getService<MaterialManagerService>();
    if (materialManagerService &&
        !materialManagerService->generateIMATFile(damDynamicSourceMappings))
    {
        if (materialManagerService->hasConfiguredMaterials())
        {
            solverWarning(
                nullptr, QStringLiteral("请检查材料设置"),
                QStringLiteral("当前材料设置无法用于计算。请根据材料页面中的提示修正后重试。"));
            return fail();
        }
        const QFileInfo existingImat(inputDir.filePath(QStringLiteral("IMAT.DAT")));
        if (!existingImat.exists() || existingImat.size() <= 0)
        {
            solverWarning(
                nullptr, QStringLiteral("请完善材料设置"),
                QStringLiteral("当前工程还没有可用于计算的材料参数。"));
            return fail();
        }
        solverWarning(
            nullptr, QStringLiteral("材料设置未更新"),
            QStringLiteral("部分材料设置暂未更新，本次计算将使用上次保存的材料参数。"));
    }

    if (sourceIsDat)
    {
        auto grid = meshSvc->getVtkUnstructuredGrid();
        auto* cellData = grid ? grid->GetCellData() : nullptr;
        auto* ids = cellData ? cellData->GetArray("elem_id") : nullptr;
        auto* materials = cellData ? cellData->GetArray("MATYPE") : nullptr;
        auto* layers = cellData ? cellData->GetArray("LAYER") : nullptr;
        const vtkIdType count = grid ? grid->GetNumberOfCells() : 0;
        if (count > 0 && ids && ids->GetNumberOfTuples() == count &&
            materials && materials->GetNumberOfTuples() == count && layers && layers->GetNumberOfTuples() == count)
        {
            // Keep the imported DAT's element IDs and connectivity, while
            // applying the current material and construction layer attributes.
            QHash<int, int> layerById;
            QHash<int, int> materialById;
            for (vtkIdType cid = 0; cid < count; ++cid)
            {
                const int id = static_cast<int>(ids->GetTuple1(cid));
                layerById.insert(id, static_cast<int>(layers->GetTuple1(cid)));
                materialById.insert(id, static_cast<int>(materials->GetTuple1(cid)));
            }
            if (!patchIiinElementLayers(inputDir.filePath(QStringLiteral("IIIN.DAT")), layerById, 0, materialById))
            {
                solverWarning(nullptr, QStringLiteral("请检查网格"),
                    QStringLiteral("当前网格的材料和施工层无法写入导入的 DAT，请重新导出网格后重试。"));
                return fail();
            }
        }
    }

    QString materialError;
    if (!ThermalLoadProtocol::apply(inputDir, &materialError))
    {
        solverWarning(nullptr, QStringLiteral("请检查变温荷载"), materialError);
        return fail();
    }
    if (!validateSolverMaterials(inputDir.filePath(QStringLiteral("IIIN.DAT")),
                                 inputDir.filePath(QStringLiteral("IMAT.DAT")),
                                 &materialError))
    {
        solverWarning(nullptr, QStringLiteral("请检查材料设置"), materialError);
        return fail();
    }

    QStringList failedInputs;
    if (!deferInouseExport && !exportInouseDatFile())
        failedInputs << QStringLiteral("模型区域设置");
    if (!exportMaMaskDatFile())
        failedInputs << QStringLiteral("材料分区设置");
    if (!exportKetraceDatFile() || !exportJdtraceDatFile())
        failedInputs << QStringLiteral("结果跟踪设置");
    {
        const QString tdtracePath = QDir(SolverFilePaths::outputInputDirectory(projectDir))
                                        .filePath(QStringLiteral("TDTRACE.DAT"));
        if (!QFileInfo::exists(tdtracePath))
        {
            QSaveFile tdFile(tdtracePath);
            if (tdFile.open(QIODevice::WriteOnly | QIODevice::Text))
            {
                QTextStream tdOut(&tdFile);
                tdOut << "           0   NUM\n";
                tdFile.commit();
            }
        }
    }
    if (!failedInputs.isEmpty())
    {
        solverWarning(
            nullptr, QStringLiteral("无法开始计算"),
            QStringLiteral("以下设置未能用于计算：\n%1\n请检查后重试。")
                .arg(failedInputs.join(QLatin1Char('\n'))));
        return fail();
    }
    return true;
    }
    catch (const std::exception& e)
    {
        clearSolverRunDirectory();
        qCWarning(caeSolverLog) << "beginCommonCompute 失败:" << e.what();
        return false;
    }
}


bool Solver::launchCaveBlockSolverExecutable(ProjectNode* analysisNode)
{
    const QString exePath = deployedCaveBlockExecutable();
    if (!QFileInfo::exists(exePath))
    {
        qCWarning(caeSolverLog) << "A0_FEMANALYSIS.exe missing from solver/FEMAnalysis";
        solverWarning(
            nullptr, QStringLiteral("计算程序未安装"),
            QStringLiteral("未找到块体稳定计算程序。请检查软件安装后重试。"));
        return false;
    }

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();

    if (m_solverProcess)
    {
        if (QMessageBox::question(nullptr, QStringLiteral("已有计算正在进行"),
                                  QStringLiteral("是否停止当前计算并开始“%1”？")
                                      .arg(QStringLiteral("块体稳定分析")),
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes)
            return false;
        finishSolverProcess(true);
    }

    ProjectNode* owner = topLevelAnalysisNode(analysisNode);
    QString workspaceDir;
    QString sliderDir;
    if (!owner || !prepareAnalysisWorkspace(analysisNode, true, &workspaceDir, &sliderDir))
    {
        solverWarning(
            nullptr, QStringLiteral("计算程序未启动"),
            QStringLiteral("当前分析的数据准备失败。请保存工程后重试。"));
        return false;
    }

    // MESG227.DAT 是从工程临时 SliderCase 复制到分析工作区的。
    // 将其中可能保存的旧数据目录同步为本次工作目录，避免原程序把中间文件
    // 又写回工程根目录的 SliderCase。
    {
        const QString mesgPath = QDir(sliderDir).filePath(QStringLiteral("MESG227.DAT"));
        QFile mesgFile(mesgPath);
        if (mesgFile.open(QIODevice::ReadOnly | QIODevice::Text))
        {
            QString text = QString::fromUtf8(mesgFile.readAll());
            mesgFile.close();
            QString oldDir = QDir::toNativeSeparators(
                QDir(projectDir).filePath(QStringLiteral("SliderCase")));
            QString newDir = QDir::toNativeSeparators(QDir(sliderDir).absolutePath());
            if (!oldDir.endsWith(QLatin1Char('\\'))) oldDir += QLatin1Char('\\');
            if (!newDir.endsWith(QLatin1Char('\\'))) newDir += QLatin1Char('\\');
            if (text.contains(oldDir, Qt::CaseInsensitive))
            {
                text.replace(oldDir, newDir, Qt::CaseInsensitive);
                if (mesgFile.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
                    mesgFile.write(text.toUtf8());
            }
        }
    }

    // A0_FEMANALYSIS 通过固定的 D:/IIIDIR.DAT 判断“研究对象”。
    // 块体稳定入口只出现在 IOBJECT=6（地下洞室）菜单中。
    // 启动第三方程序前暂时切到 6，程序退出后恢复用户原来的 IIIDIR，
    // 这里只改变入口类型，不代替用户点击任何按钮。
    QString originalIiiDirContent;
    {
        QFile iiiDirFile(QStringLiteral("D:/IIIDIR.DAT"));
        if (iiiDirFile.open(QIODevice::ReadOnly | QIODevice::Text))
            originalIiiDirContent = QString::fromLocal8Bit(iiiDirFile.readAll());
    }

    auto restoreOriginalIiiDir = [originalIiiDirContent]() {
        if (originalIiiDirContent.isEmpty())
            return;
        QFile iiiDirFile(QStringLiteral("D:/IIIDIR.DAT"));
        if (iiiDirFile.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
            iiiDirFile.write(originalIiiDirContent.toLocal8Bit());
    };

    if (!updateCaveBlockIiiDirDat(sliderDir))
    {
        restoreOriginalIiiDir();
        solverWarning(
            nullptr, QStringLiteral("计算程序未启动"),
            QStringLiteral("块体稳定计算准备失败。请保存工程后重试。"));
        return false;
    }

    m_activeComputeWidget = m_pendingComputeWidget;
    m_pendingComputeWidget = nullptr;
    m_solverFinishedNotified = false;
    m_activeProjectDir = QDir(projectDir).absolutePath();
    m_activeAnalysisWorkspace = workspaceDir;
    m_activeAnalysisUuid = owner->getUuid();
    m_activeAnalysisName = owner->text(0).trimmed();
    m_activeAnalysisKind = owner->data(0, ProjectNode::RoleKind).toString();
    m_activeAnalysisType = QStringLiteral("块体稳定分析");
    m_solverFailureDetail.clear();
    m_solverStdoutBuffer.clear();
    m_solverErrorOutputSeen=false;
    m_solverStartedAtMs = QDateTime::currentMSecsSinceEpoch();
    writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                          m_activeAnalysisName, m_activeAnalysisKind,
                          m_activeAnalysisType, QStringLiteral("running"));

    m_solverProcess = new QProcess(this);
    // 原始块体稳定功能实际位于 A0_FEMANALYSIS.exe 内部的 CAVEBLK 流程。
    // IIIDIR 指向当前计算目录，并临时把 IOBJECT 设为地下洞室入口。
    // 工作目录使用 EXE 所在目录，保证旧程序旁边的运行时 DLL/资源可被正常找到。
    m_solverProcess->setWorkingDirectory(QFileInfo(exePath).absolutePath());
    m_solverProcess->setProgram(exePath);
    m_solverProcess->setArguments(QStringList());
    m_solverProcess->setProcessChannelMode(QProcess::MergedChannels);
    // Intel Fortran runtime: deliver stdout writes immediately to the pipe.
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("FORT_BUFFER_STDOUT"),QStringLiteral("FALSE"));
    environment.insert(QStringLiteral("FORT_BUFFERED"),QStringLiteral("FALSE"));
    m_solverProcess->setProcessEnvironment(environment);

    connect(m_solverProcess, &QProcess::readyReadStandardOutput,
            this, &Solver::consumeSolverOutput);

    connect(m_solverProcess, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
                if ((error == QProcess::FailedToStart || error == QProcess::Crashed) && m_solverProcess
                    && m_solverFailureDetail.isEmpty())
                    m_solverFailureDetail = m_solverProcess->errorString();
            });

    connect(m_solverProcess,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, restoreOriginalIiiDir](int exitCode, QProcess::ExitStatus exitStatus) {
                restoreOriginalIiiDir();
                handleSolverProcessFinished(exitCode, exitStatus);
            });

    m_solverProcess->start();
    if (!m_solverProcess->waitForStarted(5000))
    {
        qCWarning(caeSolverLog) << "块体稳定计算程序启动失败:" << m_solverProcess->errorString();
        solverWarning(
            nullptr, QStringLiteral("计算程序未启动"),
            QStringLiteral("块体稳定计算程序无法启动。请检查软件安装后重试。"));

        restoreOriginalIiiDir();
        writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                              m_activeAnalysisName, m_activeAnalysisKind,
                              m_activeAnalysisType, QStringLiteral("failed"));
        finishSolverProcess(false);
        return false;
    }

    // 这里只负责启动第三方计算程序。
    // 不扫描窗口、不发送按钮消息，也不代替用户操作旧程序界面。

    setComputeWidgetRunning(m_activeComputeWidget, true);
    return true;
}


bool Solver::launchSolverExecutable(ProjectNode* analysisNode, const QString& analysisType)
{
    const SolverRuntimeOptions runtimeOptions = solverRuntimeOptions();
    const QString exePath = deployedSolverExecutable(runtimeOptions);
    if (!QFileInfo::exists(exePath))
    {
        qCWarning(caeSolverLog) << "solver executable missing:" << exePath;
        solverWarning(
            nullptr, QStringLiteral("计算程序未启动"),
            QStringLiteral("%1所需的%2计算程序未安装完整。请修复或重新安装软件。")
                .arg(analysisType,
                     runtimeOptions.useGpu ? QStringLiteral("GPU")
                                           : QStringLiteral("CPU")));
        clearSolverRunDirectory();
        return false;
    }

    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    if (m_solverProcess)
    {
        if (QMessageBox::question(nullptr, QStringLiteral("已有计算正在进行"),
                                  QStringLiteral("是否停止当前计算并开始“%1”？")
                                      .arg(analysisType),
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes)
            return false;
        finishSolverProcess(true);
    }

    ProjectNode* owner = topLevelAnalysisNode(analysisNode);
    const QString runDir = SolverFilePaths::runDirectory();
    const QString workspaceDir = runDir;
    if (!owner || runDir.isEmpty() || !QDir(runDir).exists() ||
        workspaceManifestUuid(runDir) != owner->getUuid())
    {
        qCWarning(caeSolverLog).noquote()<<QStringLiteral("计算目录校验失败：目录=%1；当前分析=%2；目录记录=%3")
            .arg(runDir,owner?owner->getUuid():QStringLiteral("无分析节点"),workspaceManifestUuid(runDir));
        solverWarning(
            nullptr, QStringLiteral("计算程序未启动"),
            QStringLiteral("当前分析的数据准备失败。请保存工程后重试。"));
        clearSolverRunDirectory();
        return false;
    }

    const int solverMode = solverModeFromAnalysisType(analysisType);
    if (solverMode > 0)
    {
        QString preparationError;
        if (!updateIiiDirDat(runDir, solverMode, runtimeOptions.deviceCode, &preparationError))
        {
            solverWarning(
                nullptr, QStringLiteral("计算程序未启动"),
                QStringLiteral("计算未启动，请查看日志。"));
            clearSolverRunDirectory();
            return false;
        }

        int verticalAxis = 2;
        if (auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            verticalAxis = meshSvc->verticalAxis();

        if (!updatePrepDatFiles(runDir, solverMode, verticalAxis))
        {
            solverWarning(
                nullptr, QStringLiteral("计算程序未启动"),
                QStringLiteral("%1无法使用当前网格。请检查网格后重试。").arg(analysisType));
            clearSolverRunDirectory();
            return false;
        }
    }

    m_activeComputeWidget = m_pendingComputeWidget;
    m_pendingComputeWidget = nullptr;
    m_solverFinishedNotified = false;
    m_activeProjectDir = QDir(projectDir).absolutePath();
    m_activeAnalysisWorkspace = workspaceDir;
    m_activeAnalysisUuid = owner->getUuid();
    m_activeAnalysisName = owner->text(0).trimmed();
    m_activeAnalysisKind = owner->data(0, ProjectNode::RoleKind).toString();
    m_activeAnalysisType = analysisType;
    m_solverFailureDetail.clear();
    m_solverStdoutBuffer.clear();
    m_solverErrorOutputSeen=false;
    m_solverStartedAtMs = QDateTime::currentMSecsSinceEpoch();
    writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                          m_activeAnalysisName, m_activeAnalysisKind,
                          m_activeAnalysisType, QStringLiteral("running"));

    m_solverProcess = new QProcess(this);
    qInfo().noquote()
        << QStringLiteral("__RAW__启动%1求解器：%2；IDEVICE=%3")
               .arg(runtimeOptions.useGpu ? QStringLiteral("GPU") : QStringLiteral("CPU"),
                    exePath)
               .arg(runtimeOptions.deviceCode);
    m_solverProcess->setWorkingDirectory(QDir(runDir).absolutePath());
    m_solverProcess->setProgram(exePath);
    m_solverProcess->setArguments(QStringList());
    m_solverProcess->setProcessChannelMode(QProcess::MergedChannels);
    // Intel Fortran runtime: deliver stdout writes immediately to the pipe.
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("FORT_BUFFER_STDOUT"),QStringLiteral("FALSE"));
    environment.insert(QStringLiteral("FORT_BUFFERED"),QStringLiteral("FALSE"));
    m_solverProcess->setProcessEnvironment(environment);

    connect(m_solverProcess, &QProcess::readyReadStandardOutput,
            this, &Solver::consumeSolverOutput);

    connect(m_solverProcess, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
                if ((error == QProcess::FailedToStart || error == QProcess::Crashed) && m_solverProcess
                    && m_solverFailureDetail.isEmpty())
                    m_solverFailureDetail = m_solverProcess->errorString();
            });

    connect(m_solverProcess,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                handleSolverProcessFinished(exitCode, exitStatus);
            });

    m_solverProcess->start();
    {
        QVariantMap evData;
        evData.insert(QStringLiteral("name"), m_activeAnalysisName.isEmpty() ? QStringLiteral("有限元计算") : m_activeAnalysisName);
        EventManager::instance().sendEvent(QStringLiteral("solver.process.started"), evData);
    }
    if (!m_solverProcess->waitForStarted(5000))
    {
        qCWarning(caeSolverLog) << analysisType << "计算程序启动失败:" << m_solverProcess->errorString();
        solverWarning(
            nullptr, QStringLiteral("计算程序未启动"),
            QStringLiteral("%1计算程序无法启动。请检查软件安装后重试。")
                .arg(analysisType));

        writeAnalysisManifest(m_activeAnalysisWorkspace, m_activeAnalysisUuid,
                              m_activeAnalysisName, m_activeAnalysisKind,
                              m_activeAnalysisType, QStringLiteral("failed"));
        finishSolverProcess(false);
        return false;
    }

    setComputeWidgetRunning(m_activeComputeWidget, true);
    clearSolverRunDirectory();
    return true;
}

int Solver::solverModeFromAnalysisType(const QString& analysisType) const
{
    if (analysisType.contains("渗流") || analysisType.contains("土石坝"))
        return 8;
    if (analysisType.contains("洞室") ||
        analysisType.contains("地应力") ||
        analysisType.contains("开挖")) {
        return 6;
    }
    if (analysisType.contains("边坡") || analysisType.contains("通用静力"))
        return 7;
    return 0;
}


bool Solver::updateCaveBlockIiiDirDat(const QString& sliderDir) const
{
    QFile file(QStringLiteral("D:/IIIDIR.DAT"));
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    const QString content = QString::fromLocal8Bit(file.readAll());
    file.close();
    QStringList lines = content.split(QRegularExpression(QStringLiteral("\\r?\\n")),
                                      Qt::KeepEmptyParts);
    if (lines.isEmpty())
        return false;

    QString nativeSliderDir = QDir::toNativeSeparators(QDir(sliderDir).absolutePath());
    if (!nativeSliderDir.endsWith(QLatin1Char('\\')))
        nativeSliderDir += QLatin1Char('\\');

    // A0_FEMANALYSIS 通过 IIIDIR 首行取得当前数据目录，
    // 并通过第 9 行 IOBJECT 决定“对不同研究对象开展计算”后显示哪组菜单。
    // 块体稳定入口位于地下洞室菜单，因此本次外部程序会话临时使用 IOBJECT=6。
    // 注意：这不是 PCCAE_CPU 的 IAUTO，也不会自动点击第三方程序。
    if (lines.size() < 9)
        return false;
    if (nativeSliderDir.toLocal8Bit().size() > 120)
    {
        qCWarning(caeSolverLog) << "块体稳定目录超过 Fortran CHARACTER*120 字节上限:" << nativeSliderDir;
        return false;
    }
    const QDir runtime(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("solver/Runtime")));
    QString runtimeError;
    if (SolverDirectoryProtocol::validateRuntime(runtime, &runtimeError))
    {
        QString runtimePath = QDir::toNativeSeparators(runtime.absolutePath());
        if (!runtimePath.endsWith(QDir::separator())) runtimePath += QDir::separator();
        if (runtimePath.toLocal8Bit().size() <= 120)
            lines[3] = QStringLiteral("'%1'").arg(runtimePath);
    }
    lines[0] = QStringLiteral("'%1'").arg(nativeSliderDir);
    lines[8] = QStringLiteral("        6  IOBJECT");

    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return false;
    file.write(lines.join(QLatin1Char('\n')).toLocal8Bit());
    return true;
}


bool Solver::updateIiiDirDat(const QString& projectDir, int solverMode, int deviceCode, QString* error) const
{
    const auto fail = [error](const QString& detail) {
        if (error) *error=detail;
        qCWarning(caeSolverLog).noquote()<<detail;
        return false;
    };
    const QDir runtime(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("solver/Runtime")));
    QString runtimeError;
    if (!SolverDirectoryProtocol::validateRuntime(runtime, &runtimeError)) return fail(runtimeError);
    QFile file("D:/IIIDIR.DAT");
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(QStringLiteral("无法读取求解器目录文件 %1：%2（原生求解器要求此文件位于 D 盘）")
            .arg(file.fileName(),file.exists()?file.errorString():QStringLiteral("文件不存在")));

    QString content = QString::fromLocal8Bit(file.readAll());
    file.close();
    QStringList lines = content.split(QRegularExpression("\\r?\\n"), Qt::KeepEmptyParts);
    if (lines.size() < 2)
        return fail(QStringLiteral("求解器目录文件 %1 内容不完整：只有 %2 行，至少需要9行。").arg(file.fileName()).arg(lines.size()));

    QString projectWithSlash = QDir::toNativeSeparators(QDir(projectDir).absolutePath());
    if (!projectWithSlash.endsWith(QDir::separator()))
        projectWithSlash += QDir::separator();
    QString inputDir = QDir::toNativeSeparators(
        SolverFilePaths::analysisInputDirectory(projectDir));
    if (!inputDir.endsWith(QDir::separator()))
        inputDir += QDir::separator();

    // SOLVER Fortran path buffers are CHARACTER*120 (GBK bytes), and subdirs append up to 20 bytes.
    if (projectWithSlash.toLocal8Bit().size() > 100)
        return fail(QStringLiteral("工程工作目录路径过长（超过求解器 100 字节安全上限），请移至更短路径：%1").arg(projectWithSlash));
    if (inputDir.toLocal8Bit().size() > 120)
        return fail(QStringLiteral("求解器输入目录路径超过 120 字节上限，请移至更短路径：%1").arg(inputDir));
    lines[0] = QString("'%1'").arg(projectWithSlash);
    if (lines.size() < 9)
        return fail(QStringLiteral("求解器目录文件 %1 内容不完整：只有 %2 行，至少需要9行。").arg(file.fileName()).arg(lines.size()));
    // Ensure line 3 ('GRAVITY BULK_F NPRI') stays quoted with 3 tokens and GRAVITY in [9.0, 10.1].
    {
        QString gLine = lines[2].trimmed();
        if (gLine.size() >= 2 && gLine.startsWith(QLatin1Char('\'')) && gLine.endsWith(QLatin1Char('\'')))
            gLine = gLine.mid(1, gLine.size() - 2).trimmed();
        const QStringList gParts = gLine.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        bool gOk = false, bOk = false, nOk = false;
        const double gVal = gParts.size() >= 1 ? gParts.at(0).toDouble(&gOk) : 0.0;
        const double bVal = gParts.size() >= 2 ? gParts.at(1).toDouble(&bOk) : 0.0;
        if (gParts.size() >= 3)
            gParts.at(2).toInt(&nOk);
        if (gParts.size() < 3 || !gOk || !std::isfinite(gVal) || !bOk || !std::isfinite(bVal) || !nOk ||
            std::abs(gVal) < 9.0 || std::abs(gVal) > 10.1)
        {
            lines[2] = QStringLiteral("'9.81 0.0 1'");
        }
        else if (!lines[2].trimmed().startsWith(QLatin1Char('\'')))
        {
            lines[2] = QStringLiteral("'%1'").arg(gLine);
        }
    }
    lines[4] = QString("%1  IDEVICE").arg(qBound(0, deviceCode, 2), 9);
    lines[5] = QString("%1  ILOG_GZKZR").arg(0, 9);
    lines[6] = QString("%1  ILOG_SOLVE").arg(0, 9);
    lines[7] = QString("'%1'").arg(inputDir);
    lines[8] = QString("%1   ").arg(solverMode, 12);

    // The bundled error receiver shares the native D-drive protocol. Do not
    // fall back to the obsolete C-drive mirror when deployment is incomplete.
    QString runtimePath = QDir::toNativeSeparators(runtime.absolutePath());
    if (!runtimePath.endsWith(QDir::separator())) runtimePath += QDir::separator();
    if (runtimePath.toLocal8Bit().size() > 120)
        return fail(QStringLiteral("求解器运行时目录路径超过 120 字节上限，请将软件安装至更短路径：%1").arg(runtimePath));
    lines[3] = QStringLiteral("'%1'").arg(runtimePath);
    QSaveFile primary(QStringLiteral("D:/IIIDIR.DAT"));
    const QByteArray updated = lines.join("\n").toLocal8Bit();
    if (!primary.open(QIODevice::WriteOnly) || primary.write(updated) != updated.size() || !primary.commit())
        return fail(QStringLiteral("无法更新求解器目录文件 %1：%2；本次工作目录：%3")
            .arg(primary.fileName(),primary.errorString(),projectDir));
    return true;
}

bool Solver::updatePrepDatFiles(const QString& projectDir, int solverMode, int verticalAxis) const
{
    QFile file(QDir(SolverFilePaths::analysisInputDirectory(projectDir))
                   .filePath(QStringLiteral("IIIN.DAT")));
    const auto fail = [&file](const QString& detail) {
        qCWarning(caeSolverLog).noquote()<<QStringLiteral("网格计算文件准备失败：%1；%2").arg(file.fileName(),detail);
        return false;
    };
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return fail(file.exists()?file.errorString():QStringLiteral("文件不存在"));

    QStringList lines = splitLinesFast(file.readAll());
    file.close();
    if (lines.size() < 2)
        return fail(QStringLiteral("网格头缺失"));

    if (!SolverMeshProtocol::completeFaceDimensions(
            lines,
            QDir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("solver/Runtime")))))
        return fail(QStringLiteral("单元面维数无效，或 solver/Runtime 单元定义表缺失"));

    QVector<AsciiIntToken> tokens;
    tokens.reserve(32);
    scanAsciiIntTokens(lines.at(0), tokens, 8);
    if (tokens.size() < 4)
        return fail(QStringLiteral("网格头应包含节点数、维数、单元数及节点宽度"));
    const int numnp = tokens.at(0).value;
    const int madim = tokens.at(1).value;
    const int nelem = tokens.at(2).value;
    const int manod = tokens.at(3).value;
    const int firstElemLine = 2 + numnp;
    if (numnp < 0 || nelem < 0 || manod <= 0 || firstElemLine < 0 ||
        lines.size() < firstElemLine + nelem)
        return fail(QStringLiteral("节点或单元记录数量与网格头不符"));

    // The legacy reinforcement interpolation always reads four nodes in 2D.
    // Older project snapshots padded three-node triangles with node 0, which
    // becomes a negative displacement index in MODDIS. Use a degenerate fourth
    // node, matching the solver's original sample files.
    const int ketypeTokenIndex = manod + 1;
    const int layerTokenIndex = manod + 3;
    if (madim == 2 && manod > 3)
    {
        for (int i = 0; i < nelem; ++i)
        {
            QString& line = lines[firstElemLine + i];
            scanAsciiIntTokens(line, tokens, ketypeTokenIndex + 1);
            if (tokens.size() <= ketypeTokenIndex)
                return false;
            if (tokens.at(ketypeTokenIndex).value != 31)
                continue;

            const QString repeatedNode = line.mid(tokens.at(3).start, tokens.at(3).length);
            for (int tokenIndex = manod; tokenIndex >= 4; --tokenIndex)
            {
                const AsciiIntToken& nodeMatch = tokens.at(tokenIndex);
                if (nodeMatch.value != 0)
                    continue;
                QString replacement = repeatedNode;
                if (nodeMatch.length > replacement.size())
                    replacement = replacement.rightJustified(nodeMatch.length, QLatin1Char(' '));
                line.replace(nodeMatch.start, nodeMatch.length, replacement);
            }
        }
    }

    // 杆单元安装级次在求解器协议中必须写成负 LAYER。旧工程和直接导入的
    // IIIN.DAT 可能仍保存正数，这里只修正本次计算副本，不改用户源文件。
    for (int i = 0; i < nelem; ++i)
    {
        if ((i & 16383) == 0 && i > 0)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QString& line = lines[firstElemLine + i];
        scanAsciiIntTokens(line, tokens, layerTokenIndex + 1);
        if (tokens.size() <= layerTokenIndex)
            return false;
        if (tokens.at(ketypeTokenIndex).value != 1)
            continue;

        const AsciiIntToken& layerMatch = tokens.at(layerTokenIndex);
        const int targetLayer = -qMax(1, qAbs(layerMatch.value));
        if (layerMatch.value == targetLayer)
            continue;
        QString replacement = QString::number(targetLayer);
        if (layerMatch.length > replacement.size())
            replacement = replacement.rightJustified(layerMatch.length, QLatin1Char(' '));
        line.replace(layerMatch.start, layerMatch.length, replacement);
    }

    const int safeVerticalAxis = (verticalAxis == 2 || verticalAxis == 3) ? verticalAxis : 2;
    const QRegularExpression headerRe(R"(^\s*\d+\s+\d+)");
    const QRegularExpressionMatch match = headerRe.match(lines[1]);
    if (match.hasMatch())
    {
        const QString replacement = QString("%1%2").arg(solverMode, 8).arg(safeVerticalAxis, 8);
        lines[1].replace(0, match.capturedLength(0), replacement);
    }
    else
    {
        lines[1].replace(QRegularExpression(R"(^\s*\d+)"), QString("%1").arg(solverMode, 8));
    }
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return false;
    file.write(lines.join("\n").toLocal8Bit());
    return true;
}

bool Solver::forceIiinLayersToOne(const QString& analysisDir) const
{
    QFile file(QDir(SolverFilePaths::analysisInputDirectory(analysisDir))
                   .filePath(QStringLiteral("IIIN.DAT")));
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    QStringList lines = splitLinesFast(file.readAll());
    file.close();
    if (lines.size() < 2)
        return false;

    QVector<AsciiIntToken> tokens;
    tokens.reserve(32);
    scanAsciiIntTokens(lines.at(0), tokens, 8);
    if (tokens.size() < 4)
        return false;

    const int numnp = tokens.at(0).value;
    const int nelem = tokens.at(2).value;
    const int manod = tokens.at(3).value;
    if (numnp < 0 || nelem < 0 || manod <= 0)
        return false;

    const int firstElemLine = 2 + numnp;
    if (firstElemLine < 0 || lines.size() < firstElemLine + nelem)
        return false;

    const int layerTokenIndex = manod + 3; // elem id + manod nodes + KETYPE + MATYPE + LAYER
    for (int i = 0; i < nelem; ++i)
    {
        if ((i & 16383) == 0 && i > 0)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QString& line = lines[firstElemLine + i];
        scanAsciiIntTokens(line, tokens, layerTokenIndex + 1);
        if (tokens.size() <= layerTokenIndex)
            return false;

        const AsciiIntToken& layerMatch = tokens.at(layerTokenIndex);
        if (layerMatch.value == 1)
            continue;
        QString replacement = QStringLiteral("1");
        if (layerMatch.length > replacement.size())
            replacement = replacement.rightJustified(layerMatch.length, QLatin1Char(' '));
        line.replace(layerMatch.start, layerMatch.length, replacement);
    }

    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return false;
    file.write(lines.join("\n").toLocal8Bit());
    return true;
}

bool Solver::exportInouseDatFile(const QSet<qint64>& excludedExcavatedCells)
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(inputDir.filePath(QStringLiteral("INOUSE.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream os(&file);
    const int configuredNdim =
        qMax(2, PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt());

    auto* meshSvc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    auto grid = meshSvc ? meshSvc->getVtkUnstructuredGrid() : vtkSmartPointer<vtkUnstructuredGrid>{};
    if (!grid || grid->GetNumberOfPoints() <= 0)
    {
        os << "           0    NUM OF NO USE NODE\n";
        os << "           0    NUM OF NO USE ELEMENT\n";
        os << "       0    rod-num\n";
        os << QString("%1%2    NEBAR  NDIM\n").arg(0, 12).arg(configuredNdim, 12);
        return true;
    }

    const vtkIdType nPts = grid->GetNumberOfPoints();
    const vtkIdType nCells = grid->GetNumberOfCells();
    int meshMaxDim = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell)
            continue;
        meshMaxDim = qMax(meshMaxDim, cell->GetCellDimension());
    }
    const int ndim = qMax(2, qMin(configuredNdim, meshMaxDim > 0 ? meshMaxDim : configuredNdim));

    // 与 Fortran A14_PINOUSE / ELETYPE_BAR (CAE03.f90:10144) 一致：
    // 为锚杆/杆单元寻找嵌入宿主实体单元时，排除空单元（MATYPE=1）、开挖岩类（ITAG_EX<0）
    // 及已标记开挖移除的实体单元，仅绑定到保留围岩及再生/吊车梁实体（ITAG_EX>=0）。
    QVector<QVector<double>> imatValues;
    readImatValues(inputDir.filePath(QStringLiteral("IMAT.DAT")), &imatValues, nullptr);
    vtkDataArray* matypeArr =
        grid->GetCellData() ? grid->GetCellData()->GetArray("MATYPE") : nullptr;
    auto isExcludedSolid = [&](vtkIdType cid) -> bool
    {
        if (excludedExcavatedCells.contains(static_cast<qint64>(cid)))
            return true;
        if (!matypeArr)
            return false;
        const int mat = static_cast<int>(matypeArr->GetTuple1(cid));
        if (mat == 1)
            return true;
        if (mat > 0 && mat <= imatValues.size() && int(imatValues.at(mat - 1).value(99)) < 0)
            return true;
        return false;
    };

    // IIIN 只导出当前研究维度的实体单元和一维杆单元。INOUSE 中所有单元号
    // 必须使用同一导出顺序，不能直接使用包含边界面单元的 VTK cellId + 1。
    QHash<vtkIdType, int> calculationElementByCell;
    QVector<vtkIdType> cellByCalculationElement(1, -1);
    calculationElementByCell.reserve(static_cast<int>(nCells));
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || (cell->GetCellDimension() != ndim && cell->GetCellDimension() != 1))
            continue;
        const int calculationElement = cellByCalculationElement.size();
        calculationElementByCell.insert(cid, calculationElement);
        cellByCalculationElement.push_back(cid);
    }

    const auto cellOfCalculationElement = [&](int calculationElement) -> vtkCell*
    {
        if (calculationElement <= 0 || calculationElement >= cellByCalculationElement.size())
            return nullptr;
        return grid->GetCell(cellByCalculationElement.at(calculationElement));
    };

    QSet<vtkIdType> usedPointIds;
    usedPointIds.reserve(static_cast<int>(nPts));
    QVector<int> noUseElems;
    noUseElems.reserve(static_cast<int>(nCells / 10 + 1));

    QVector<QVector<int>> pointToAllSolidElems(static_cast<int>(nPts));
    QVector<QVector<int>> pointToRetainedSolidElems(static_cast<int>(nPts));
    QVector<vtkIdType> allSolidCellIds;
    QVector<vtkIdType> retainedSolidCellIds;
    allSolidCellIds.reserve(static_cast<int>(nCells));
    retainedSolidCellIds.reserve(static_cast<int>(nCells));

    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || !calculationElementByCell.contains(cid))
            continue;
        const int calculationElement = calculationElementByCell.value(cid);
        vtkIdList* ptIds = cell->GetPointIds();
        const vtkIdType np = ptIds ? ptIds->GetNumberOfIds() : 0;
        if (np <= 0)
        {
            noUseElems.push_back(calculationElement);
            continue;
        }

        const bool isSolid = (cell->GetCellDimension() >= ndim);
        const bool isRetainedSolid = isSolid && !isExcludedSolid(cid);
        if (isSolid)
        {
            allSolidCellIds.push_back(cid);
            if (isRetainedSolid)
                retainedSolidCellIds.push_back(cid);
        }
        for (vtkIdType i = 0; i < np; ++i)
        {
            const vtkIdType pid = ptIds->GetId(i);
            usedPointIds.insert(pid);
            if (isSolid && pid >= 0 && pid < nPts)
            {
                pointToAllSolidElems[static_cast<int>(pid)].push_back(calculationElement);
                if (isRetainedSolid)
                    pointToRetainedSolidElems[static_cast<int>(pid)].push_back(calculationElement);
            }
        }
    }

    auto buildSolidLocator = [&](const QVector<vtkIdType>& sourceCells,
                                 vtkSmartPointer<vtkUnstructuredGrid>& outGrid,
                                 QVector<int>& outLocalToGlobal,
                                 vtkSmartPointer<vtkStaticCellLocator>& outLocator)
    {
        outGrid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        outGrid->SetPoints(grid->GetPoints());
        outGrid->Allocate(static_cast<vtkIdType>(sourceCells.size()));
        outLocalToGlobal.clear();
        outLocalToGlobal.reserve(sourceCells.size());
        for (vtkIdType sourceCellId : sourceCells)
        {
            vtkCell* solid = grid->GetCell(sourceCellId);
            vtkIdList* pointIds = solid ? solid->GetPointIds() : nullptr;
            const vtkIdType pointCount = pointIds ? pointIds->GetNumberOfIds() : 0;
            if (!solid || !pointIds || pointCount <= 0)
                continue;

            vtkIdType insertedCellId = -1;
            if (solid->GetCellType() == VTK_POLYHEDRON)
            {
                // vtkPolyhedron 不能只复制 GetPointIds()：多面体的拓扑还依赖独立的 face stream。
                // 若使用普通 InsertNextCell(type, pointIds) 重建，会丢失面连接信息，并可能在
                // VTK 9.2 内部访问无效的多面体面数据。这里完整复制“点 + 面流”。
                vtkIdType faceCount = 0;
                const vtkIdType* faceStream = nullptr;
                grid->GetFaceStream(sourceCellId, faceCount, faceStream);
                if (faceCount > 0 && faceStream)
                {
                    insertedCellId = outGrid->InsertNextCell(
                        VTK_POLYHEDRON,
                        pointCount,
                        pointIds->GetPointer(0),
                        faceCount,
                        faceStream);
                }
                else
                {
                    qCWarning(caeSolverLog) << "INOUSE: polyhedron cell has no valid face stream, source cell id ="
                               << sourceCellId;
                }
            }
            else
            {
                insertedCellId = outGrid->InsertNextCell(solid->GetCellType(), pointIds);
            }

            // localToGlobal 必须和 outGrid 的本地 cellId 严格一一对应。
            if (insertedCellId >= 0)
                outLocalToGlobal.push_back(calculationElementByCell.value(sourceCellId));
        }
        outLocator = vtkSmartPointer<vtkStaticCellLocator>::New();
        if (outGrid->GetNumberOfCells() > 0)
        {
            outLocator->SetDataSet(outGrid);
            outLocator->BuildLocator();
        }
    };

    vtkSmartPointer<vtkUnstructuredGrid> retainedSolidGrid;
    QVector<int> retainedLocalToGlobal;
    vtkSmartPointer<vtkStaticCellLocator> retainedLocator;
    bool retainedLocatorBuilt = false;
    auto ensureRetainedLocator = [&]()
    {
        if (retainedLocatorBuilt)
            return;
        retainedLocatorBuilt = true;
        buildSolidLocator(retainedSolidCellIds, retainedSolidGrid, retainedLocalToGlobal, retainedLocator);
    };

    const bool hasExcludedSolids = (retainedSolidCellIds.size() != allSolidCellIds.size());
    vtkSmartPointer<vtkUnstructuredGrid> allSolidGrid;
    QVector<int> allLocalToGlobal;
    vtkSmartPointer<vtkStaticCellLocator> allLocator;
    bool allLocatorBuilt = false;
    auto ensureAllLocator = [&]()
    {
        if (allLocatorBuilt || !hasExcludedSolids)
            return;
        allLocatorBuilt = true;
        buildSolidLocator(allSolidCellIds, allSolidGrid, allLocalToGlobal, allLocator);
    };

    QVector<int> noUseNodes;
    noUseNodes.reserve(static_cast<int>(nPts / 10 + 1));
    for (vtkIdType pid = 0; pid < nPts; ++pid)
    {
        if (!usedPointIds.contains(pid))
            noUseNodes.push_back(static_cast<int>(pid + 1));
    }

    struct BarRow
    {
        int ke = 0;
        int ke1 = 0;
        int ke2 = 0;
        int lx = 4;
        QVector<double> rst1;
        QVector<double> rst2;
    };
    QVector<BarRow> barRows;
    QVector<int> suspendNodeIds;

    auto findContainingSolid = [&](const QVector<int>& candidates, const double xyz[3]) -> QVector<int>
    {
        QVector<int> inside;
        inside.reserve(candidates.size());
        for (int ke : candidates)
        {
            vtkCell* solid = cellOfCalculationElement(ke);
            if (!solid)
                continue;
            std::array<double, 3> closestPt{0.0, 0.0, 0.0};
            std::array<double, 3> pcoords{0.0, 0.0, 0.0};
            int subId = 0;
            double dist2 = 0.0;
            const vtkIdType wn = (solid->GetNumberOfPoints() > 0) ? solid->GetNumberOfPoints() : 1;
            std::vector<double> weights(static_cast<size_t>(wn), 0.0);
            const int evalOk = solid->EvaluatePosition(const_cast<double*>(xyz), closestPt.data(), subId,
                                                       pcoords.data(), dist2, weights.data());
            constexpr double kInsideTol2 = 1.0e-14;
            if (evalOk == 1 || dist2 <= kInsideTol2)
                inside.push_back(ke);
        }
        return inside;
    };

    auto pickRelatedSolid = [&](vtkIdType pid, const double xyzSelf[3], const double xyzOther[3],
                                bool* boundToRetained = nullptr,
                                double outEvalXyz[3] = nullptr) -> int
    {
        if (boundToRetained)
            *boundToRetained = false;
        if (outEvalXyz)
        {
            outEvalXyz[0] = xyzSelf[0];
            outEvalXyz[1] = xyzSelf[1];
            outEvalXyz[2] = xyzSelf[2];
        }

        auto pointToSegmentDist2 = [](const double p[3], const double a[3], const double b[3],
                                      double closest[3]) -> double
        {
            const double ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const double ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
            const double ab2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
            double t = (ab2 > 1.0e-30) ? ((ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / ab2) : 0.0;
            t = qBound(0.0, t, 1.0);
            closest[0] = a[0] + t * ab[0];
            closest[1] = a[1] + t * ab[1];
            closest[2] = a[2] + t * ab[2];
            const double dx = p[0] - closest[0];
            const double dy = p[1] - closest[1];
            const double dz = p[2] - closest[2];
            return dx * dx + dy * dy + dz * dz;
        };

        auto pointToTriangleDist2 = [&](const double p[3], const double a[3], const double b[3],
                                        const double c[3], double closest[3]) -> double
        {
            const double ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const double ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const double ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
            const double d1 = ab[0] * ap[0] + ab[1] * ap[1] + ab[2] * ap[2];
            const double d2 = ac[0] * ap[0] + ac[1] * ap[1] + ac[2] * ap[2];
            if (d1 <= 0.0 && d2 <= 0.0)
            {
                std::copy(a, a + 3, closest);
            }
            else
            {
                const double bp[3] = {p[0] - b[0], p[1] - b[1], p[2] - b[2]};
                const double d3 = ab[0] * bp[0] + ab[1] * bp[1] + ab[2] * bp[2];
                const double d4 = ac[0] * bp[0] + ac[1] * bp[1] + ac[2] * bp[2];
                if (d3 >= 0.0 && d4 <= d3)
                {
                    std::copy(b, b + 3, closest);
                }
                else
                {
                    const double vc = d1 * d4 - d3 * d2;
                    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0)
                    {
                        const double denom = d1 - d3;
                        const double v = (denom > 1.0e-30) ? (d1 / denom) : 0.0;
                        closest[0] = a[0] + v * ab[0];
                        closest[1] = a[1] + v * ab[1];
                        closest[2] = a[2] + v * ab[2];
                    }
                    else
                    {
                        const double cp[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]};
                        const double d5 = ab[0] * cp[0] + ab[1] * cp[1] + ab[2] * cp[2];
                        const double d6 = ac[0] * cp[0] + ac[1] * cp[1] + ac[2] * cp[2];
                        if (d6 >= 0.0 && d5 <= d6)
                        {
                            std::copy(c, c + 3, closest);
                        }
                        else
                        {
                            const double vb = d5 * d2 - d1 * d6;
                            if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0)
                            {
                                const double denom = d2 - d6;
                                const double w = (denom > 1.0e-30) ? (d2 / denom) : 0.0;
                                closest[0] = a[0] + w * ac[0];
                                closest[1] = a[1] + w * ac[1];
                                closest[2] = a[2] + w * ac[2];
                            }
                            else
                            {
                                const double va = d3 * d6 - d5 * d4;
                                if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
                                {
                                    const double denom = (d4 - d3) + (d5 - d6);
                                    const double w = (denom > 1.0e-30) ? ((d4 - d3) / denom) : 0.0;
                                    closest[0] = b[0] + w * (c[0] - b[0]);
                                    closest[1] = b[1] + w * (c[1] - b[1]);
                                    closest[2] = b[2] + w * (c[2] - b[2]);
                                }
                                else
                                {
                                    const double sum = va + vb + vc;
                                    if (sum > 1.0e-30)
                                    {
                                        const double inv = 1.0 / sum;
                                        const double v = vb * inv;
                                        const double w = vc * inv;
                                        closest[0] = a[0] + v * ab[0] + w * ac[0];
                                        closest[1] = a[1] + v * ab[1] + w * ac[1];
                                        closest[2] = a[2] + v * ab[2] + w * ac[2];
                                    }
                                    else
                                    {
                                        return pointToSegmentDist2(p, a, b, closest);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            const double dx = p[0] - closest[0];
            const double dy = p[1] - closest[1];
            const double dz = p[2] - closest[2];
            return dx * dx + dy * dy + dz * dz;
        };

        auto distanceToCell = [&](int ke, const double xyz[3], double outClosest[3] = nullptr) -> double
        {
            vtkCell* solid = cellOfCalculationElement(ke);
            if (!solid)
                return std::numeric_limits<double>::max();
            std::array<double, 3> closestPt{xyz[0], xyz[1], xyz[2]};
            std::array<double, 3> pcoords{0.0, 0.0, 0.0};
            int subId = 0;
            double dist2 = std::numeric_limits<double>::max();
            const vtkIdType wn = (solid->GetNumberOfPoints() > 0) ? solid->GetNumberOfPoints() : 1;
            std::vector<double> weights(static_cast<size_t>(wn), 0.0);
            const int evalOk = solid->EvaluatePosition(
                const_cast<double*>(xyz), closestPt.data(), subId, pcoords.data(), dist2, weights.data());
            if (evalOk == 1)
            {
                if (outClosest)
                    std::copy(xyz, xyz + 3, outClosest);
                return 0.0;
            }

            // VTK 对斜棱锥/斜六面体在单元外使用参数截断估算 dist2（或返回 -1），会产生明显偏斜误差；
            // 对所有边界面（3D 三角片）或边界边（2D 线段）做解析正交投影，得到精确欧氏距离。
            double bestDist2 = (evalOk == 0) ? dist2 : std::numeric_limits<double>::max();
            std::array<double, 3> bestPt = closestPt;
            if (solid->GetCellDimension() >= 3)
            {
                const int nFaces = solid->GetNumberOfFaces();
                for (int f = 0; f < nFaces; ++f)
                {
                    vtkCell* face = solid->GetFace(f);
                    vtkPoints* fPts = face ? face->GetPoints() : nullptr;
                    const vtkIdType fn = fPts ? fPts->GetNumberOfPoints() : 0;
                    if (fn < 3)
                        continue;
                    double p0[3], pi[3], pj[3], cand[3];
                    fPts->GetPoint(0, p0);
                    for (vtkIdType i = 1; i + 1 < fn; ++i)
                    {
                        fPts->GetPoint(i, pi);
                        fPts->GetPoint(i + 1, pj);
                        const double d2 = pointToTriangleDist2(xyz, p0, pi, pj, cand);
                        if (d2 < bestDist2)
                        {
                            bestDist2 = d2;
                            std::copy(cand, cand + 3, bestPt.begin());
                        }
                    }
                }
            }
            else if (solid->GetCellDimension() == 2)
            {
                const int nEdges = solid->GetNumberOfEdges();
                for (int e = 0; e < nEdges; ++e)
                {
                    vtkCell* edge = solid->GetEdge(e);
                    vtkPoints* ePts = edge ? edge->GetPoints() : nullptr;
                    if (!ePts || ePts->GetNumberOfPoints() < 2)
                        continue;
                    double a[3], b[3], cand[3];
                    ePts->GetPoint(0, a);
                    ePts->GetPoint(1, b);
                    const double d2 = pointToSegmentDist2(xyz, a, b, cand);
                    if (d2 < bestDist2)
                    {
                        bestDist2 = d2;
                        std::copy(cand, cand + 3, bestPt.begin());
                    }
                }
            }
            if (outClosest)
                std::copy(bestPt.begin(), bestPt.end(), outClosest);
            return bestDist2;
        };

        auto selectFromList = [&](const QVector<int>& related) -> int
        {
            if (related.isEmpty())
                return 0;
            QVector<int> selfInside = findContainingSolid(related, xyzSelf);
            if (selfInside.isEmpty())
                selfInside = related;
            if (selfInside.size() == 1)
                return selfInside.front();

            double bestDist2 = std::numeric_limits<double>::max();
            int bestKe = selfInside.front();
            for (int ke : selfInside)
            {
                const double dist2 = distanceToCell(ke, xyzOther);
                if (dist2 < bestDist2)
                {
                    bestDist2 = dist2;
                    bestKe = ke;
                }
            }
            return bestKe;
        };

        // 1) 若端点直接与保留围岩/再生实体共享节点，优先直接绑定到保留实体。
        if (pid >= 0 && pid < nPts && !pointToRetainedSolidElems[static_cast<int>(pid)].isEmpty())
        {
            const int ke = selectFromList(pointToRetainedSolidElems[static_cast<int>(pid)]);
            if (ke > 0)
            {
                if (boundToRetained)
                    *boundToRetained = true;
                return ke;
            }
        }

        // 2) 在保留实体网格中查找嵌入宿主：按需懒构建 retainedLocator，先严格命中，再采用与 Fortran INNER_3D
        //    完全一致的单元包围盒容差 TOLIN = 0.01 m 筛选候选保留单元，并在候选中按精确欧氏面距离择优。
        ensureRetainedLocator();
        if (retainedLocator && retainedSolidGrid && retainedSolidGrid->GetNumberOfCells() > 0)
        {
            const vtkIdType localCell = retainedLocator->FindCell(const_cast<double*>(xyzSelf));
            if (localCell >= 0 && localCell < retainedLocalToGlobal.size())
            {
                if (boundToRetained)
                    *boundToRetained = true;
                return retainedLocalToGlobal[static_cast<int>(localCell)];
            }

            constexpr double kTolin = 0.01;
            double bbox[6] = {
                xyzSelf[0] - kTolin, xyzSelf[0] + kTolin,
                xyzSelf[1] - kTolin, xyzSelf[1] + kTolin,
                ndim >= 3 ? xyzSelf[2] - kTolin : -1.0e30,
                ndim >= 3 ? xyzSelf[2] + kTolin : 1.0e30};
            vtkNew<vtkIdList> nearby;
            retainedLocator->FindCellsWithinBounds(bbox, nearby);

            int bestKe = 0;
            double bestSelfDist2 = std::numeric_limits<double>::max();
            double bestOtherDist2 = std::numeric_limits<double>::max();
            double bestSnap[3] = {xyzSelf[0], xyzSelf[1], xyzSelf[2]};
            for (vtkIdType idx = 0; idx < nearby->GetNumberOfIds(); ++idx)
            {
                const vtkIdType candLocal = nearby->GetId(idx);
                if (candLocal < 0 || candLocal >= retainedLocalToGlobal.size())
                    continue;
                const int ke = retainedLocalToGlobal[static_cast<int>(candLocal)];
                vtkCell* candCell = cellOfCalculationElement(ke);
                if (!candCell)
                    continue;
                double cb[6] = {};
                candCell->GetBounds(cb);
                if (xyzSelf[0] < cb[0] - kTolin || xyzSelf[0] > cb[1] + kTolin ||
                    xyzSelf[1] < cb[2] - kTolin || xyzSelf[1] > cb[3] + kTolin ||
                    (ndim >= 3 && (xyzSelf[2] < cb[4] - kTolin || xyzSelf[2] > cb[5] + kTolin)))
                    continue;
                double candSnap[3] = {xyzSelf[0], xyzSelf[1], xyzSelf[2]};
                const double selfDist2 = distanceToCell(ke, xyzSelf, candSnap);
                const double otherDist2 = distanceToCell(ke, xyzOther);
                if (selfDist2 + 1.0e-12 < bestSelfDist2 ||
                    (std::abs(selfDist2 - bestSelfDist2) <= 1.0e-12 && otherDist2 < bestOtherDist2))
                {
                    bestSelfDist2 = selfDist2;
                    bestOtherDist2 = otherDist2;
                    bestKe = ke;
                    std::copy(candSnap, candSnap + 3, bestSnap);
                }
            }
            if (bestKe > 0)
            {
                if (boundToRetained)
                    *boundToRetained = true;
                if (outEvalXyz)
                    std::copy(bestSnap, bestSnap + 3, outEvalXyz);
                return bestKe;
            }
        }

        // 3) 若超出容差未找到保留实体（例如真正悬空在开挖体内部的锚杆），回退到全实体查找，
        //    交由后续 caveBoltSupportError 正常拦截提示。
        if (pid >= 0 && pid < nPts && !pointToAllSolidElems[static_cast<int>(pid)].isEmpty())
            return selectFromList(pointToAllSolidElems[static_cast<int>(pid)]);
        if (hasExcludedSolids)
        {
            ensureAllLocator();
            if (allLocator && allSolidGrid && allSolidGrid->GetNumberOfCells() > 0)
            {
                const vtkIdType localCell = allLocator->FindCell(const_cast<double*>(xyzSelf));
                if (localCell >= 0 && localCell < allLocalToGlobal.size())
                    return allLocalToGlobal[static_cast<int>(localCell)];
            }
        }
        return 0;
    };

    auto evaluateRst = [&](int ke, const double xyz[3], QVector<double>& rst)
    {
        rst.fill(0.0, ndim);
        if (ke <= 0)
            return;
        vtkCell* solid = cellOfCalculationElement(ke);
        if (!solid)
            return;

        // Map physical point to SOLVER KETYPE=3 (2D 4-node) or KETYPE=6 (3D 8-node) local coordinates.
        const int ctype = solid->GetCellType();
        vtkPoints* pts = solid->GetPoints();
        if (!pts || pts->GetNumberOfPoints() <= 0)
            return;
        auto getPt = [&](int idx, double out[3]) {
            const int clamped = qBound(0, idx, static_cast<int>(pts->GetNumberOfPoints()) - 1);
            pts->GetPoint(clamped, out);
        };
        if (ndim == 2)
        {
            const int nodeSlots[4] = {0, 1, 2, (ctype == VTK_TRIANGLE ? 2 : 3)};
            double X[4][3] = {};
            for (int i = 0; i < 4; ++i)
                getPt(nodeSlots[i], X[i]);
            double xi = 0.0, eta = 0.0;
            if (ctype == VTK_QUAD)
            {
                std::array<double, 3> closestPt{0.0, 0.0, 0.0}, pcoords{0.0, 0.0, 0.0};
                int subId = 0; double dist2 = 0.0;
                std::vector<double> weights(static_cast<size_t>(pts->GetNumberOfPoints()), 0.0);
                solid->EvaluatePosition(const_cast<double*>(xyz), closestPt.data(), subId, pcoords.data(), dist2, weights.data());
                xi = 2.0 * pcoords[1] - 1.0;
                eta = 2.0 * pcoords[0] - 1.0;
            }
            for (int iter = 0; iter < 15; ++iter)
            {
                const double xim = 1.0 - xi, xip = 1.0 + xi, etam = 1.0 - eta, etap = 1.0 + eta;
                const double N[4] = {0.25*xim*etam, 0.25*xim*etap, 0.25*xip*etap, 0.25*xip*etam};
                const double dNdXi[4] = {-0.25*etam, -0.25*etap, 0.25*etap, 0.25*etam};
                const double dNdEta[4] = {-0.25*xim, 0.25*xim, 0.25*xip, -0.25*xip};
                double fx = -xyz[0], fy = -xyz[1], j00 = 0.0, j01 = 0.0, j10 = 0.0, j11 = 0.0;
                for (int i = 0; i < 4; ++i)
                {
                    fx += N[i] * X[i][0]; fy += N[i] * X[i][1];
                    j00 += dNdXi[i] * X[i][0]; j01 += dNdEta[i] * X[i][0];
                    j10 += dNdXi[i] * X[i][1]; j11 += dNdEta[i] * X[i][1];
                }
                const double det = j00 * j11 - j01 * j10;
                if (std::abs(det) < 1.0e-18) break;
                const double dxi = -(j11 * fx - j01 * fy) / det;
                const double deta = -(-j10 * fx + j00 * fy) / det;
                xi = qBound(-1.0, xi + dxi, 1.0);
                eta = qBound(-1.0, eta + deta, 1.0);
                if (std::abs(dxi) + std::abs(deta) < 1.0e-9) break;
            }
            rst[0] = xi; rst[1] = eta;
        }
        else
        {
            int nodeSlots[8] = {0, 1, 2, 3, 4, 5, 6, 7};
            if (ctype == VTK_TETRA) { const int s[8] = {0, 1, 2, 2, 3, 3, 3, 3}; std::copy(s, s + 8, nodeSlots); }
            else if (ctype == VTK_PYRAMID) { const int s[8] = {0, 1, 2, 3, 4, 4, 4, 4}; std::copy(s, s + 8, nodeSlots); }
            else if (ctype == VTK_WEDGE) { const int s[8] = {0, 1, 2, 2, 3, 4, 5, 5}; std::copy(s, s + 8, nodeSlots); }
            double X[8][3] = {};
            for (int i = 0; i < 8; ++i)
                getPt(nodeSlots[i], X[i]);
            double xi = 0.0, eta = 0.0, zeta = 0.0;
            if (ctype == VTK_HEXAHEDRON)
            {
                std::array<double, 3> closestPt{0.0, 0.0, 0.0}, pcoords{0.0, 0.0, 0.0};
                int subId = 0; double dist2 = 0.0;
                std::vector<double> weights(static_cast<size_t>(pts->GetNumberOfPoints()), 0.0);
                solid->EvaluatePosition(const_cast<double*>(xyz), closestPt.data(), subId, pcoords.data(), dist2, weights.data());
                xi = 2.0 * pcoords[1] - 1.0;
                eta = 2.0 * pcoords[2] - 1.0;
                zeta = 2.0 * pcoords[0] - 1.0;
            }
            for (int iter = 0; iter < 15; ++iter)
            {
                const double xim = 1.0 - xi, xip = 1.0 + xi;
                const double etam = 1.0 - eta, etap = 1.0 + eta;
                const double zm = 1.0 - zeta, zp = 1.0 + zeta;
                const double N[8] = {
                    0.125*xim*etam*zm, 0.125*xim*etam*zp, 0.125*xip*etam*zp, 0.125*xip*etam*zm,
                    0.125*xim*etap*zm, 0.125*xim*etap*zp, 0.125*xip*etap*zp, 0.125*xip*etap*zm
                };
                const double dXi[8] = {
                    -0.125*etam*zm, -0.125*etam*zp, 0.125*etam*zp, 0.125*etam*zm,
                    -0.125*etap*zm, -0.125*etap*zp, 0.125*etap*zp, 0.125*etap*zm
                };
                const double dEta[8] = {
                    -0.125*xim*zm, -0.125*xim*zp, -0.125*xip*zp, -0.125*xip*zm,
                     0.125*xim*zm,  0.125*xim*zp,  0.125*xip*zp,  0.125*xip*zm
                };
                const double dZeta[8] = {
                    -0.125*xim*etam, 0.125*xim*etam, 0.125*xip*etam, -0.125*xip*etam,
                    -0.125*xim*etap, 0.125*xim*etap, 0.125*xip*etap, -0.125*xip*etap
                };
                double f[3] = {-xyz[0], -xyz[1], -xyz[2]};
                double J[3][3] = {};
                for (int i = 0; i < 8; ++i)
                {
                    for (int c = 0; c < 3; ++c)
                    {
                        f[c] += N[i] * X[i][c];
                        J[c][0] += dXi[i] * X[i][c];
                        J[c][1] += dEta[i] * X[i][c];
                        J[c][2] += dZeta[i] * X[i][c];
                    }
                }
                const double c00 = J[1][1]*J[2][2] - J[1][2]*J[2][1];
                const double c01 = -(J[1][0]*J[2][2] - J[1][2]*J[2][0]);
                const double c02 = J[1][0]*J[2][1] - J[1][1]*J[2][0];
                const double det = J[0][0]*c00 + J[0][1]*c01 + J[0][2]*c02;
                if (std::abs(det) < 1.0e-18) break;
                const double c10 = -(J[0][1]*J[2][2] - J[0][2]*J[2][1]);
                const double c11 = J[0][0]*J[2][2] - J[0][2]*J[2][0];
                const double c12 = -(J[0][0]*J[2][1] - J[0][1]*J[2][0]);
                const double c20 = J[0][1]*J[1][2] - J[0][2]*J[1][1];
                const double c21 = -(J[0][0]*J[1][2] - J[0][2]*J[1][0]);
                const double c22 = J[0][0]*J[1][1] - J[0][1]*J[1][0];
                const double dxi   = -(c00*f[0] + c10*f[1] + c20*f[2]) / det;
                const double deta  = -(c01*f[0] + c11*f[1] + c21*f[2]) / det;
                const double dzeta = -(c02*f[0] + c12*f[1] + c22*f[2]) / det;
                xi   = qBound(-1.0, xi + dxi, 1.0);
                eta  = qBound(-1.0, eta + deta, 1.0);
                zeta = qBound(-1.0, zeta + dzeta, 1.0);
                if (std::abs(dxi) + std::abs(deta) + std::abs(dzeta) < 1.0e-9) break;
            }
            rst[0] = xi; rst[1] = eta; rst[2] = zeta;
        }
    };

    vtkDataArray* nativeTypes =
        grid->GetCellData() ? grid->GetCellData()->GetArray("KETYPE") : nullptr;
    int barLoopCount = 0;
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
        if ((cid & 16383) == 0 && cid > 0)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != 1 ||
            !calculationElementByCell.contains(cid))
            continue;
        // Native INOUSE counts embedded rods (KETYPE=1), not beams.
        if (nativeTypes && int(nativeTypes->GetTuple1(cid)) == 21)
            continue;
        if ((++barLoopCount & 2047) == 0)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        vtkIdList* ptIds = cell->GetPointIds();
        if (!ptIds || ptIds->GetNumberOfIds() < 2)
            continue;

        const vtkIdType p0 = ptIds->GetId(0);
        const vtkIdType p1 = ptIds->GetId(1);
        if (p0 < 0 || p0 >= nPts || p1 < 0 || p1 >= nPts)
            continue;

        const auto& rel0 = pointToRetainedSolidElems[static_cast<int>(p0)];
        const auto& rel1 = pointToRetainedSolidElems[static_cast<int>(p1)];
        bool s0 = rel0.isEmpty();
        bool s1 = rel1.isEmpty();

        double xyz0[3] = {0.0, 0.0, 0.0};
        double xyz1[3] = {0.0, 0.0, 0.0};
        grid->GetPoint(p0, xyz0);
        grid->GetPoint(p1, xyz1);

        BarRow row;
        row.ke = calculationElementByCell.value(cid);
        bool retained0 = false;
        bool retained1 = false;
        double evalXyz0[3] = {xyz0[0], xyz0[1], xyz0[2]};
        double evalXyz1[3] = {xyz1[0], xyz1[1], xyz1[2]};
        row.ke1 = pickRelatedSolid(p0, xyz0, xyz1, &retained0, evalXyz0);
        row.ke2 = pickRelatedSolid(p1, xyz1, xyz0, &retained1, evalXyz1);
        if (!retained0 && !pointToAllSolidElems[static_cast<int>(p0)].isEmpty())
            s0 = false;
        if (!retained1 && !pointToAllSolidElems[static_cast<int>(p1)].isEmpty())
            s1 = false;
        // Never emit LXBAR=2/3/4 with KE1==0 or KE2==0 (causes JM(0,:) out-of-bounds in SOLVER).
        if ((s0 && row.ke1 <= 0) || (s1 && row.ke2 <= 0))
        {
            qCWarning(caeSolverLog) << "Bar element" << row.ke << "has floating endpoint outside solid mesh; clamping to LXBAR=1.";
            row.lx = 1;
            s0 = false;
            s1 = false;
        }
        else if (!s0 && !s1)
            row.lx = 1;
        else if (s0 && !s1)
            row.lx = 2;
        else if (!s0 && s1)
            row.lx = 3;
        else
            row.lx = 4;
        evaluateRst(row.ke1, evalXyz0, row.rst1);
        evaluateRst(row.ke2, evalXyz1, row.rst2);
        barRows.push_back(row);

        if (s0)
            suspendNodeIds.push_back(static_cast<int>(p0 + 1));
        if (s1)
            suspendNodeIds.push_back(static_cast<int>(p1 + 1));
    }

    std::sort(noUseNodes.begin(), noUseNodes.end());
    std::sort(noUseElems.begin(), noUseElems.end());
    std::sort(suspendNodeIds.begin(), suspendNodeIds.end());
    suspendNodeIds.erase(std::unique(suspendNodeIds.begin(), suspendNodeIds.end()), suspendNodeIds.end());

    os << QString("%1    NUM OF NO USE NODE\n").arg(noUseNodes.size(), 12);
    for (int i = 0; i < noUseNodes.size(); ++i)
    {
        os << QString("%1%2\n").arg(noUseNodes.at(i), 9).arg(i + 1, 10);
    }

    os << QString("%1    NUM OF NO USE ELEMENT\n").arg(noUseElems.size(), 12);
    for (int i = 0; i < noUseElems.size(); ++i)
    {
        os << QString("%1%2\n").arg(noUseElems.at(i), 9).arg(i + 1, 10);
    }

    os << QString("%1    杆单元悬浮节点数\n").arg(suspendNodeIds.size(), 8);
    for (int i = 0; i < suspendNodeIds.size(); ++i)
    {
        os << QString("%1%2\n").arg(suspendNodeIds.at(i), 9).arg(i + 1, 10);
    }

    os << QString("%1%2    NEBAR  NDIM\n").arg(barRows.size(), 12).arg(ndim, 12);
    for (int i = 0; i < barRows.size(); ++i)
    {
        const auto& r = barRows.at(i);
        os << QString("%1%2%3%4").arg(r.ke, 7).arg(r.ke1, 8).arg(r.ke2, 8).arg(r.lx, 8);
        for (double v : r.rst1)
            os << QString("%1").arg(v, 16, 'E', 6);
        for (double v : r.rst2)
            os << QString("%1").arg(v, 16, 'E', 6);
        os << QString("%1\n").arg(i + 1, 8);
    }
    return true;
}

bool Solver::exportMaMaskDatFile()
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

           // 共同的文件内容
    const QString fileContent = "   0   NUM\n";

           // 1. 生成 MA_MASK.DAT
    QFile file(inputDir.filePath(QStringLiteral("MA_MASK.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    QTextStream os(&file);
    os << fileContent;
    file.close(); // 显式关闭文件是个好习惯

           // 2. 生成 MA_MASK_CMM.DAT
    QFile fileCmm(inputDir.filePath(QStringLiteral("MA_MASK_CMM.DAT")));
    if (!fileCmm.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    QTextStream osCmm(&fileCmm);
    osCmm << fileContent;
    fileCmm.close();

    return true;
}
bool Solver::exportKetraceDatFile()
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(inputDir.filePath(QStringLiteral("KETRACE.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream os(&file);
    os << "           0   NUM\n";
    return true;
}

bool Solver::exportJdtraceDatFile()
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString();
    QDir inputDir(SolverFilePaths::outputInputDirectory(projectDir));
    if (!QDir().mkpath(inputDir.absolutePath()))
        return false;

    QFile file(inputDir.filePath(QStringLiteral("JDTRACE.DAT")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream os(&file);
    os << "           0   NUM\n";
    return true;
}

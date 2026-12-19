#include "PostContourReaderWidget.h"

#include <EventManager.h>
#include <PublicConstants.h>
#include <PublicVariables.h>
#include <ServiceRegistry.h>
#include <services/VisualWidgetService.h>

#include <vtkActor.h>
#include <vtkActor2D.h>
#include <vtkCamera.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkLabeledDataMapper.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkStringArray.h>
#include <vtkTextProperty.h>
#include <vtkUnsignedCharArray.h>
#include <vtkUnstructuredGrid.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTextStream>

#include <algorithm>
#include <cmath>

#include "PostResultAutoPrepare.h"
#include "PostResultSelectionUtils.h"
#include "PostTecplotUtils.h"
#include "PostVisualUtils.h"
#include "ui_PostContourReaderWidget.h"

namespace
{

QString simplifiedUpper(QString text)
{
    return text.trimmed().simplified().toUpper();
}

bool isDisplacementResultFile(const PostResultAutoPrepare::ResultFile& file)
{
    const QString base = QFileInfo(file.filePath).completeBaseName().toLower();
    const QString name = file.displayName.trimmed().toLower();
    return base.contains(QStringLiteral("displacement")) ||
           base.contains(QStringLiteral("tec_disp")) ||
           base.startsWith(QStringLiteral("disp")) ||
           name.contains(QStringLiteral("位移"));
}

bool isWithExcavatedFile(const QString& filePath)
{
    return QFileInfo(filePath).completeBaseName().toLower().contains(
        QStringLiteral("_with_excavated"));
}

bool isGeostressStage(const PostResultAutoPrepare::ResultGroup& group)
{
    const QString leaf = QFileInfo(group.sourcePath).fileName().toUpper();
    const QString name = group.stageName.trimmed();
    return leaf == QStringLiteral("GEOSTR") ||
           name.contains(QStringLiteral("地应力"));
}

QString axisDisplayName(int axis)
{
    if (axis == 0)
        return QStringLiteral("X");
    if (axis == 1)
        return QStringLiteral("Y");
    return QStringLiteral("Z");
}

} // namespace

PostContourReaderWidget::PostContourReaderWidget(QWidget* parent)
    : BasePage(PublicConstants::kPagePostProcessContourReader), ui(new Ui::PostContourReaderWidget)
{
    ui->setupUi(this);
    if (parent)
        setParent(parent);

    if (ui->sourceFormLayout)
        ui->sourceFormLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    if (ui->profileFormLayout)
        ui->profileFormLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    if (ui->displayFormLayout)
        ui->displayFormLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    ui->sourceModeComboBox->addItem(QStringLiteral("工程计算结果"), ModeProjectResult);
    ui->sourceModeComboBox->addItem(QStringLiteral("外部 SCR 文件"), ModeExternalScr);
    ui->sourceModeComboBox->setCurrentIndex(0);

    ui->planeComboBox->addItem(QStringLiteral("X 剖面（YZ 平面）"), 0);
    ui->planeComboBox->addItem(QStringLiteral("Y 剖面（XZ 平面）"), 1);
    ui->planeComboBox->addItem(QStringLiteral("Z 剖面（XY 平面）"), 2);
    ui->planeComboBox->setCurrentIndex(0);

    ui->positionSpinBox->setKeyboardTracking(false);
    ui->scaleFactorSpinBox->setKeyboardTracking(false);
    ui->lineWidthDoubleSpinBox->setKeyboardTracking(false);
    ui->textFontSizeSpinBox->setKeyboardTracking(false);

    m_linePolyData = vtkSmartPointer<vtkPolyData>::New();
    m_lineMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    m_lineActor = vtkSmartPointer<vtkActor>::New();

    connect(ui->sourceModeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PostContourReaderWidget::onSourceModeChanged);
    connect(ui->analysisComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PostContourReaderWidget::onAnalysisChanged);
    connect(ui->resultDirComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PostContourReaderWidget::onResultDirChanged);
    connect(ui->resultTimeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PostContourReaderWidget::onResultTimeChanged);
    connect(ui->stepComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PostContourReaderWidget::onStepChanged);

    connect(ui->planeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PostContourReaderWidget::onPlaneChanged);
    connect(ui->positionSlider, &QSlider::valueChanged,
            this, &PostContourReaderWidget::onPositionSliderChanged);
    connect(ui->positionSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &PostContourReaderWidget::onPositionSpinChanged);
    connect(ui->scaleFactorSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &PostContourReaderWidget::onScaleFactorChanged);
    connect(ui->autoScaleCheckBox, &QCheckBox::toggled,
            this, &PostContourReaderWidget::onAutoScaleToggled);
    connect(ui->onlyCavernWallCheckBox, &QCheckBox::toggled, this, [this](bool) {
        if (currentSourceMode() != ModeProjectResult || !m_boundaryCache.valid)
            return;
        syncSectionRangeForCurrentPlane(false);
        rebuildAndDisplayProfile(true);
    });
    connect(ui->showDispLinksCheckBox, &QCheckBox::toggled, this, [this](bool) {
        if (currentSourceMode() == ModeProjectResult && m_boundaryCache.valid && !m_resultCleared)
            rebuildAndDisplayProfile(false);
    });
    connect(ui->showContextOutlineCheckBox, &QCheckBox::toggled, this, [this](bool) {
        if (currentSourceMode() == ModeProjectResult && m_boundaryCache.valid && !m_resultCleared)
            rebuildAndDisplayProfile(false);
    });
    connect(ui->alignViewButton, &QPushButton::clicked,
            this, &PostContourReaderWidget::onAlignViewClicked);
    connect(ui->refreshButton, &QPushButton::clicked,
            this, &PostContourReaderWidget::onRefreshClicked);
    connect(ui->clearResultButton, &QPushButton::clicked,
            this, &PostContourReaderWidget::onClearClicked);

    connect(ui->browseButton, &QPushButton::clicked, this, &PostContourReaderWidget::onBrowseClicked);
    connect(ui->loadButton, &QPushButton::clicked, this, &PostContourReaderWidget::onLoadClicked);
    connect(ui->clearButton, &QPushButton::clicked, this, &PostContourReaderWidget::onClearClicked);
    connect(ui->showTextCheckBox, &QCheckBox::toggled,
            this, &PostContourReaderWidget::onTextVisibleChanged);

    connect(ui->lineWidthDoubleSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double value) {
                if (currentSourceMode() == ModeProjectResult)
                {
                    if (m_origLineActor)
                        m_origLineActor->GetProperty()->SetLineWidth(std::max(1.0, value * 0.9));
                    if (m_deformedLineActor)
                        m_deformedLineActor->GetProperty()->SetLineWidth(std::max(1.2, value * 1.15));
                    if (m_linkLineActor)
                        m_linkLineActor->GetProperty()->SetLineWidth(std::max(1.0, value * 0.65));
                }
                else if (m_lineActor)
                {
                    m_lineActor->GetProperty()->SetLineWidth(value);
                }
                if (auto* rw = m_visualService ? m_visualService->renderWindow() : nullptr)
                    rw->Render();
            });

    connect(ui->textFontSizeSpinBox, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) {
                if (!ui->showTextCheckBox->isChecked())
                    return;
                if (currentSourceMode() == ModeProjectResult)
                {
                    if (m_boundaryCache.valid && !m_resultCleared)
                        rebuildAndDisplayProfile(false);
                }
                else if (!m_model.texts.isEmpty())
                {
                    displayModel(false);
                }
            });

    ui->showTextCheckBox->setChecked(true);
    ui->textFontSizeSpinBox->setEnabled(true);

    EventManager::instance().registerHandler(
        postDisplaySettingsChangedEvent(), this,
        [this](const QVariantMap& data)
        {
            if (!property("postDisplayActive").toBool() ||
                data.value(QStringLiteral("reason")).toString() != QStringLiteral("visibility"))
                return;
            if (postSceneStyle().visible)
            {
                if (currentSourceMode() == ModeProjectResult)
                {
                    if (m_boundaryCache.valid && !m_resultCleared)
                        rebuildAndDisplayProfile(false);
                }
                else if (!m_model.lines.isEmpty())
                {
                    displayModel(false);
                }
            }
            else
            {
                removeActorsFromRenderer(true);
            }
        });

    EventManager::instance().registerHandler(
        QStringLiteral("post.results.prepared"), this,
        [this](const QVariantMap&)
        {
            if (!property("postDisplayActive").toBool() ||
                currentSourceMode() != ModeProjectResult)
                return;
            m_resultCleared = false;
            refreshResultGroups(true);
        });

    updateModeVisibility();
    setStatusMessage(QStringLiteral("将自动加载当前工程的位移结果生成洞室变形轮廓图。"));
}

PostContourReaderWidget::~PostContourReaderWidget()
{
    beforeUnload();
    delete ui;
}

PostContourReaderWidget::SourceMode PostContourReaderWidget::currentSourceMode() const
{
    if (!ui || !ui->sourceModeComboBox)
        return ModeProjectResult;
    return static_cast<SourceMode>(ui->sourceModeComboBox->currentData().toInt());
}

void PostContourReaderWidget::updateModeVisibility()
{
    if (!ui)
        return;

    const bool isResultMode = (currentSourceMode() == ModeProjectResult);
    const bool showAnalysis = isResultMode && ui->analysisComboBox->count() > 1;
    const bool showTime = isResultMode && ui->resultTimeComboBox->isEnabled() &&
                          ui->resultTimeComboBox->count() > 1;
    const bool showStep = isResultMode && ui->stepComboBox->count() > 1;

    if (ui->sourceFormLayout)
    {
        ui->sourceFormLayout->setRowVisible(ui->analysisComboBox, showAnalysis);
        ui->sourceFormLayout->setRowVisible(ui->resultDirComboBox, isResultMode);
        ui->sourceFormLayout->setRowVisible(ui->resultTimeComboBox, showTime);
        ui->sourceFormLayout->setRowVisible(ui->stepComboBox, showStep);
    }
    if (ui->scrFileContainer)
        ui->scrFileContainer->setVisible(!isResultMode);
    if (ui->profileGroupBox)
        ui->profileGroupBox->setVisible(isResultMode);

    if (isResultMode && ui->profileFormLayout)
    {
        const bool is3D = !m_boundaryCache.valid || !m_boundaryCache.is2D;
        ui->profileFormLayout->setRowVisible(ui->planeComboBox, is3D);
        ui->profileFormLayout->setRowVisible(ui->positionControlWidget, is3D);
        if (ui->alignViewButton)
            ui->alignViewButton->setEnabled(m_lastProfile.valid && m_lastProfile.hasBounds);
        if (ui->onlyCavernWallCheckBox)
        {
            const bool hasCavern = m_boundaryCache.valid && m_boundaryCache.hasCavernWall;
            ui->onlyCavernWallCheckBox->setEnabled(hasCavern);
            ui->onlyCavernWallCheckBox->setToolTip(
                hasCavern ? QStringLiteral("仅截取开挖形成的洞室内部边界，屏蔽外部山体轮廓")
                          : QStringLiteral("当前阶段无独立封闭洞室空腔，自动显示模型整体轮廓"));
        }
    }

    if (ui->showTextCheckBox)
    {
        ui->showTextCheckBox->setText(
            isResultMode ? QStringLiteral("显示位移数值标注") : QStringLiteral("显示文字标注"));
    }
}

void PostContourReaderWidget::beforeLoad()
{
    setProperty("postDisplayActive", true);
    clearPostDisplayContext();
    ensureVisualService();

    if (m_visualService)
        showPostProcessingOnly(m_visualService, false);

    updateModeVisibility();

    if (currentSourceMode() == ModeProjectResult)
    {
        m_resultCleared = false;
        refreshResultGroups(false);
    }
    else if (!m_model.lines.isEmpty())
    {
        displayModel(false);
    }
}

void PostContourReaderWidget::beforeUnload()
{
    setPostViewActive(false);
    setProperty("postDisplayActive", false);
    clearPostDisplayContext();
    removeActorsFromRenderer(true);
}

QJsonObject PostContourReaderWidget::saveJson()
{
    QJsonObject obj;
    obj[QStringLiteral("sourceMode")] = static_cast<int>(currentSourceMode());
    obj[QStringLiteral("analysisKey")] = m_selectedAnalysisKey;
    obj[QStringLiteral("resultDir")] = m_selectedResultDir;
    obj[QStringLiteral("timeKey")] = m_selectedTimeKey;
    obj[QStringLiteral("resultFile")] = m_selectedFilePath;
    obj[QStringLiteral("planeAxis")] = ui->planeComboBox->currentData().toInt();
    obj[QStringLiteral("sectionCoord")] = ui->positionSpinBox->value();
    obj[QStringLiteral("onlyCavernWall")] = ui->onlyCavernWallCheckBox->isChecked();
    obj[QStringLiteral("useAutoScale")] = m_useAutoScale;
    obj[QStringLiteral("scaleFactor")] = ui->scaleFactorSpinBox->value();
    obj[QStringLiteral("showDispLinks")] = ui->showDispLinksCheckBox->isChecked();
    obj[QStringLiteral("showContextOutline")] = ui->showContextOutlineCheckBox->isChecked();
    obj[QStringLiteral("lineWidth")] = ui->lineWidthDoubleSpinBox->value();
    obj[QStringLiteral("showText")] = ui->showTextCheckBox->isChecked();
    obj[QStringLiteral("textFontSize")] = ui->textFontSizeSpinBox->value();
    obj[QStringLiteral("scrFilePath")] =
        QDir::fromNativeSeparators(ui->filePathLineEdit->text().trimmed());
    return obj;
}

void PostContourReaderWidget::loadJson(const QJsonObject& obj)
{
    if (obj.isEmpty())
        return;

    const int mode = obj.value(QStringLiteral("sourceMode")).toInt(ModeProjectResult);
    {
        const QSignalBlocker bMode(ui->sourceModeComboBox);
        const int idx = ui->sourceModeComboBox->findData(mode);
        ui->sourceModeComboBox->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    m_selectedAnalysisKey = obj.value(QStringLiteral("analysisKey")).toString();
    m_selectedResultDir = obj.value(QStringLiteral("resultDir")).toString();
    m_selectedTimeKey = obj.value(QStringLiteral("timeKey")).toString();
    m_selectedFilePath = obj.value(QStringLiteral("resultFile")).toString();

    {
        const QSignalBlocker bPlane(ui->planeComboBox);
        const int axis = qBound(0, obj.value(QStringLiteral("planeAxis")).toInt(0), 2);
        const int idx = ui->planeComboBox->findData(axis);
        ui->planeComboBox->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (obj.contains(QStringLiteral("sectionCoord")))
    {
        m_hasRestoredSectionCoord = true;
        m_restoredSectionCoord = obj.value(QStringLiteral("sectionCoord")).toDouble(0.0);
    }
    {
        const QSignalBlocker b1(ui->onlyCavernWallCheckBox);
        const QSignalBlocker b2(ui->showDispLinksCheckBox);
        const QSignalBlocker b3(ui->showContextOutlineCheckBox);
        const QSignalBlocker b4(ui->scaleFactorSpinBox);
        const QSignalBlocker bAuto(ui->autoScaleCheckBox);
        const QSignalBlocker b5(ui->lineWidthDoubleSpinBox);
        const QSignalBlocker b6(ui->showTextCheckBox);
        const QSignalBlocker b7(ui->textFontSizeSpinBox);
        ui->onlyCavernWallCheckBox->setChecked(
            obj.value(QStringLiteral("onlyCavernWall")).toBool(true));
        ui->showDispLinksCheckBox->setChecked(
            obj.value(QStringLiteral("showDispLinks")).toBool(true));
        ui->showContextOutlineCheckBox->setChecked(
            obj.value(QStringLiteral("showContextOutline")).toBool(true));
        m_useAutoScale = obj.value(QStringLiteral("useAutoScale")).toBool(true);
        ui->autoScaleCheckBox->setChecked(m_useAutoScale);
        ui->scaleFactorSpinBox->setValue(
            obj.value(QStringLiteral("scaleFactor")).toDouble(100.0));
        ui->lineWidthDoubleSpinBox->setValue(
            obj.value(QStringLiteral("lineWidth")).toDouble(2.0));
        const bool showText = obj.value(QStringLiteral("showText")).toBool(true);
        ui->showTextCheckBox->setChecked(showText);
        ui->textFontSizeSpinBox->setEnabled(showText);
        ui->textFontSizeSpinBox->setValue(
            obj.value(QStringLiteral("textFontSize")).toInt(11));
    }

    const QString scrPath = obj.value(QStringLiteral("scrFilePath")).toString().trimmed();
    if (!scrPath.isEmpty())
    {
        ui->filePathLineEdit->setText(QDir::toNativeSeparators(scrPath));
        if (currentSourceMode() == ModeExternalScr && QFileInfo::exists(scrPath))
        {
            ScrModel parsed;
            if (parseScrFile(scrPath, parsed, nullptr))
                m_model = parsed;
        }
    }

    updateModeVisibility();
    if (property("postDisplayActive").toBool())
    {
        if (currentSourceMode() == ModeProjectResult)
            refreshResultGroups(false);
        else if (!m_model.lines.isEmpty())
            displayModel(false);
    }
}

bool PostContourReaderWidget::ensureVisualService()
{
    if (!m_visualService)
        m_visualService = ServiceRegistry::instance().getService<VisualWidgetService>();

    if (!m_visualService)
    {
        setStatusMessage(QStringLiteral("未找到后处理显示服务，无法显示洞室变形轮廓图。"));
        return false;
    }

    return true;
}

void PostContourReaderWidget::onSourceModeChanged(int)
{
    removeActorsFromRenderer(true);
    updateModeVisibility();

    if (currentSourceMode() == ModeProjectResult)
    {
        m_resultCleared = false;
        refreshResultGroups(false);
    }
    else
    {
        if (!m_model.lines.isEmpty())
        {
            displayModel(true);
            setStatusMessage(QStringLiteral("已显示外部 SCR 轮廓图：%1")
                                 .arg(QFileInfo(m_model.filePath).fileName()));
        }
        else
        {
            setStatusMessage(QStringLiteral("请选择外部 AutoCAD 轮廓脚本文件（.scr）。"));
        }
    }
}

void PostContourReaderWidget::refreshResultGroups(bool forceReloadGrid)
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString().trimmed();
    if (projectDir.isEmpty())
    {
        removeActorsFromRenderer(true);
        setStatusMessage(QStringLiteral("尚未打开工程。"));
        updateModeVisibility();
        return;
    }

    const QVector<PostResultAutoPrepare::ResultGroup> groups =
        PostResultAutoPrepare::resultGroups(projectDir);
    if (groups.isEmpty())
    {
        ui->analysisComboBox->clear();
        ui->resultDirComboBox->clear();
        ui->resultTimeComboBox->clear();
        ui->stepComboBox->clear();
        m_grid = nullptr;
        m_boundaryCache = {};
        m_lastProfile = {};
        m_loadedFilePath.clear();
        removeActorsFromRenderer(true);
        updateModeVisibility();
        setStatusMessage(QStringLiteral("当前工程尚无可用的计算结果，请先运行求解后再查看，或切换“外部 SCR 文件”导入。"));
        return;
    }

    // Prefer saved selection -> shared selection -> latest non-GEOSTR excavation stage.
    QString preferredDir = m_selectedResultDir;
    if (preferredDir.isEmpty())
        preferredDir = PostResultSelectionUtils::sharedResultSelection().resultDir;
    if (preferredDir.isEmpty())
    {
        for (int i = groups.size() - 1; i >= 0; --i)
        {
            if (!isGeostressStage(groups[i]))
            {
                preferredDir = groups[i].sourcePath;
                break;
            }
        }
        if (preferredDir.isEmpty())
            preferredDir = groups.constFirst().sourcePath;
    }

    QString preferredAnalysis = m_selectedAnalysisKey;
    if (preferredAnalysis.isEmpty())
        preferredAnalysis = PostResultSelectionUtils::analysisKeyForSource(groups, preferredDir);

    PostResultSelectionUtils::populateAnalysisCombo(
        ui->analysisComboBox, groups, preferredAnalysis);
    m_selectedAnalysisKey = PostResultSelectionUtils::selectedAnalysisKey(ui->analysisComboBox);

    {
        const QSignalBlocker bStage(ui->resultDirComboBox);
        ui->resultDirComboBox->clear();
        for (const auto& group : groups)
        {
            if (!m_selectedAnalysisKey.isEmpty() && group.analysisKey != m_selectedAnalysisKey)
                continue;
            const QString name = group.stageName.trimmed().isEmpty()
                                     ? group.displayName
                                     : group.stageName;
            ui->resultDirComboBox->addItem(name, group.sourcePath);
        }
        int idx = preferredDir.isEmpty()
                      ? -1
                      : PostResultSelectionUtils::sourceComboIndex(
                            ui->resultDirComboBox, projectDir, preferredDir);
        if (idx < 0 && ui->resultDirComboBox->count() > 0)
        {
            idx = 0;
            for (int i = ui->resultDirComboBox->count() - 1; i >= 0; --i)
            {
                const QString leaf =
                    QFileInfo(ui->resultDirComboBox->itemData(i).toString()).fileName().toUpper();
                if (leaf != QStringLiteral("GEOSTR"))
                {
                    idx = i;
                    break;
                }
            }
        }
        ui->resultDirComboBox->setCurrentIndex(idx);
    }

    m_selectedResultDir = ui->resultDirComboBox->currentData().toString();
    PostResultSelectionUtils::populateTimeCombo(
        ui->resultTimeComboBox, projectDir, m_selectedResultDir, m_selectedTimeKey, false);
    m_selectedTimeKey = PostResultSelectionUtils::selectedFrameKey(ui->resultTimeComboBox);

    populateDisplacementFiles(projectDir, m_selectedResultDir, m_selectedTimeKey, m_selectedFilePath);
    updateModeVisibility();

    const QString targetFile = ui->stepComboBox->currentData().toString();
    if (targetFile.isEmpty())
    {
        m_grid = nullptr;
        m_boundaryCache = {};
        m_lastProfile = {};
        m_loadedFilePath.clear();
        removeActorsFromRenderer(true);
        setStatusMessage(QStringLiteral("当前阶段未找到位移结果文件，请切换其他计算阶段。"));
        return;
    }

    const QFileInfo fi(targetFile);
    const bool fileChanged = forceReloadGrid || !m_grid || !m_boundaryCache.valid ||
                             m_loadedFilePath != fi.absoluteFilePath() ||
                             m_loadedFileSize != fi.size() ||
                             m_loadedFileModified != fi.lastModified().toMSecsSinceEpoch();
    if (fileChanged)
        loadSelectedGrid(true);
    else if (!m_resultCleared)
        rebuildAndDisplayProfile(false);
}

void PostContourReaderWidget::populateDisplacementFiles(const QString& projectDir,
                                                        const QString& sourceDir,
                                                        const QString& frameKey,
                                                        const QString& preferredFile)
{
    const QVector<PostResultAutoPrepare::ResultFile> allFiles =
        PostResultAutoPrepare::resultFilesForFrame(projectDir, sourceDir, frameKey, false);

    QVector<PostResultAutoPrepare::ResultFile> primaryDisp;
    QVector<PostResultAutoPrepare::ResultFile> fallbackDisp;
    for (const auto& f : allFiles)
    {
        if (!isDisplacementResultFile(f))
            continue;
        if (isWithExcavatedFile(f.filePath))
            fallbackDisp.push_back(f);
        else
            primaryDisp.push_back(f);
    }

    const QVector<PostResultAutoPrepare::ResultFile>& chosen =
        !primaryDisp.isEmpty() ? primaryDisp : fallbackDisp;

    const QSignalBlocker blocker(ui->stepComboBox);
    ui->stepComboBox->clear();
    for (const auto& f : chosen)
    {
        const QString name = f.displayName.trimmed().isEmpty()
                                 ? QFileInfo(f.filePath).fileName()
                                 : f.displayName.trimmed();
        ui->stepComboBox->addItem(name, f.filePath);
    }

    int index = -1;
    if (!preferredFile.isEmpty())
        index = ui->stepComboBox->findData(
            PostResultSelectionUtils::absoluteSourcePath(projectDir, preferredFile));
    if (index < 0 && ui->stepComboBox->count() > 0)
        index = 0;
    ui->stepComboBox->setCurrentIndex(index);
    m_selectedFilePath = ui->stepComboBox->currentData().toString();
}

void PostContourReaderWidget::onAnalysisChanged(int)
{
    m_selectedAnalysisKey = PostResultSelectionUtils::selectedAnalysisKey(ui->analysisComboBox);
    m_selectedResultDir.clear();
    m_selectedTimeKey.clear();
    m_selectedFilePath.clear();
    m_resultCleared = false;
    refreshResultGroups(false);
}

void PostContourReaderWidget::onResultDirChanged(int)
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString().trimmed();
    m_selectedResultDir = ui->resultDirComboBox->currentData().toString();
    m_selectedTimeKey.clear();
    m_selectedFilePath.clear();
    m_resultCleared = false;

    PostResultSelectionUtils::populateTimeCombo(
        ui->resultTimeComboBox, projectDir, m_selectedResultDir, QString(), false);
    m_selectedTimeKey = PostResultSelectionUtils::selectedFrameKey(ui->resultTimeComboBox);
    populateDisplacementFiles(projectDir, m_selectedResultDir, m_selectedTimeKey, QString());
    PostResultSelectionUtils::rememberBasicSelection(
        ui->analysisComboBox, ui->resultDirComboBox, ui->resultTimeComboBox, nullptr);
    updateModeVisibility();
    loadSelectedGrid(true);
}

void PostContourReaderWidget::onResultTimeChanged(int)
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString().trimmed();
    m_selectedTimeKey = PostResultSelectionUtils::selectedFrameKey(ui->resultTimeComboBox);
    m_selectedFilePath.clear();
    m_resultCleared = false;
    populateDisplacementFiles(projectDir, m_selectedResultDir, m_selectedTimeKey, QString());
    updateModeVisibility();
    loadSelectedGrid(false);
}

void PostContourReaderWidget::onStepChanged(int)
{
    m_selectedFilePath = ui->stepComboBox->currentData().toString();
    m_resultCleared = false;
    loadSelectedGrid(false);
}

bool PostContourReaderWidget::loadSelectedGrid(bool resetCamera)
{
    const QString filePath = ui->stepComboBox->currentData().toString();
    if (filePath.isEmpty())
    {
        removeActorsFromRenderer(true);
        setStatusMessage(QStringLiteral("当前阶段没有可读取的位移结果文件。"));
        return false;
    }

    QString errMsg;
    auto grid = PostTecplotUtils::readGrid(filePath, &errMsg);
    if (!grid || grid->GetNumberOfPoints() <= 0 || grid->GetNumberOfCells() <= 0)
    {
        removeActorsFromRenderer(true);
        setStatusMessage(QStringLiteral("读取位移结果失败：%1").arg(errMsg));
        return false;
    }

    const PostDeformationProfile::BoundaryCache cache =
        PostDeformationProfile::prepareBoundaryCache(grid);
    if (!cache.valid)
    {
        removeActorsFromRenderer(true);
        setStatusMessage(QStringLiteral("当前结果文件不包含三维/二维位移矢量数据，无法生成变形轮廓图。"));
        return false;
    }

    const QFileInfo fi(filePath);
    m_grid = grid;
    m_boundaryCache = cache;
    m_loadedFilePath = fi.absoluteFilePath();
    m_loadedFileSize = fi.size();
    m_loadedFileModified = fi.lastModified().toMSecsSinceEpoch();
    m_contextOutlineActor = nullptr;
    m_contextOutlineKey.clear();

    updateModeVisibility();
    syncSectionRangeForCurrentPlane(m_hasRestoredSectionCoord);
    m_hasRestoredSectionCoord = false;
    rebuildAndDisplayProfile(resetCamera);
    return true;
}

void PostContourReaderWidget::syncSectionRangeForCurrentPlane(bool preserveCoord)
{
    if (!m_boundaryCache.valid || m_boundaryCache.is2D)
        return;

    const int axis = qBound(0, ui->planeComboBox->currentData().toInt(), 2);
    const bool useCavern =
        ui->onlyCavernWallCheckBox->isChecked() && m_boundaryCache.hasCavernWall;
    const auto& b = useCavern ? m_boundaryCache.cavernBounds : m_boundaryCache.fullBounds;
    const double minV = b[axis * 2];
    const double maxV = b[axis * 2 + 1];
    const double span = std::max(maxV - minV, 1.0e-6);

    // Avoid landing on exact boundary endpoints where a plane barely grazes a wall.
    const double margin = span * 0.01;
    const double lo = (span > 1.0e-3) ? (minV + margin) : minV;
    const double hi = (span > 1.0e-3) ? (maxV - margin) : maxV;

    double target = 0.5 * (minV + maxV);
    if (preserveCoord)
    {
        const double candidate =
            m_hasRestoredSectionCoord ? m_restoredSectionCoord : ui->positionSpinBox->value();
        target = std::clamp(candidate, lo, hi);
    }

    const QSignalBlocker bSpin(ui->positionSpinBox);
    const QSignalBlocker bSlider(ui->positionSlider);
    ui->positionSpinBox->setRange(minV, maxV);
    ui->positionSpinBox->setSingleStep(std::max(span * 0.02, 0.1));
    ui->positionSpinBox->setValue(target);
    const int sliderVal =
        static_cast<int>(std::llround(std::clamp((target - minV) / span, 0.0, 1.0) * 1000.0));
    ui->positionSlider->setValue(sliderVal);
}

void PostContourReaderWidget::onPlaneChanged(int)
{
    if (currentSourceMode() != ModeProjectResult || !m_boundaryCache.valid)
        return;
    syncSectionRangeForCurrentPlane(false);
    rebuildAndDisplayProfile(true);
}

void PostContourReaderWidget::onPositionSliderChanged(int value)
{
    if (currentSourceMode() != ModeProjectResult || !m_boundaryCache.valid || m_boundaryCache.is2D)
        return;
    const double minV = ui->positionSpinBox->minimum();
    const double maxV = ui->positionSpinBox->maximum();
    const double coord = minV + (maxV - minV) * (std::clamp(value, 0, 1000) / 1000.0);
    {
        const QSignalBlocker bSpin(ui->positionSpinBox);
        ui->positionSpinBox->setValue(coord);
    }
    rebuildAndDisplayProfile(false);
}

void PostContourReaderWidget::onPositionSpinChanged(double value)
{
    if (currentSourceMode() != ModeProjectResult || !m_boundaryCache.valid || m_boundaryCache.is2D)
        return;
    const double minV = ui->positionSpinBox->minimum();
    const double maxV = ui->positionSpinBox->maximum();
    const double span = std::max(maxV - minV, 1.0e-6);
    {
        const QSignalBlocker bSlider(ui->positionSlider);
        const int sliderVal =
            static_cast<int>(std::llround(std::clamp((value - minV) / span, 0.0, 1.0) * 1000.0));
        ui->positionSlider->setValue(sliderVal);
    }
    rebuildAndDisplayProfile(false);
}

void PostContourReaderWidget::onScaleFactorChanged(double)
{
    m_useAutoScale = false;
    if (ui->autoScaleCheckBox)
    {
        const QSignalBlocker blocker(ui->autoScaleCheckBox);
        ui->autoScaleCheckBox->setChecked(false);
    }
    if (currentSourceMode() == ModeProjectResult && m_boundaryCache.valid && !m_resultCleared)
        rebuildAndDisplayProfile(false);
}

void PostContourReaderWidget::onAutoScaleToggled(bool checked)
{
    m_useAutoScale = checked;
    if (checked && currentSourceMode() == ModeProjectResult && m_boundaryCache.valid && !m_resultCleared)
        rebuildAndDisplayProfile(false);
}

void PostContourReaderWidget::onAlignViewClicked()
{
    if (currentSourceMode() == ModeProjectResult && m_lastProfile.valid)
        alignCameraToSection();
}

void PostContourReaderWidget::onRefreshClicked()
{
    m_resultCleared = false;
    refreshResultGroups(true);
}

void PostContourReaderWidget::rebuildAndDisplayProfile(bool resetCamera)
{
    if (!ensureVisualService())
        return;
    if (!m_boundaryCache.valid)
    {
        removeActorsFromRenderer(true);
        return;
    }

    const int axis = qBound(0, ui->planeComboBox->currentData().toInt(), 2);
    const double sectionCoord = ui->positionSpinBox->value();
    const bool onlyCavern = ui->onlyCavernWallCheckBox->isChecked();
    const double requestedScale = m_useAutoScale ? 0.0 : ui->scaleFactorSpinBox->value();
    const bool showLinks = ui->showDispLinksCheckBox->isChecked();

    m_lastProfile = PostDeformationProfile::buildProfile(
        m_boundaryCache, axis, sectionCoord, onlyCavern, requestedScale, showLinks);

    if (m_useAutoScale && m_lastProfile.valid)
    {
        const QSignalBlocker bScale(ui->scaleFactorSpinBox);
        ui->scaleFactorSpinBox->setValue(m_lastProfile.autoScaleFactor);
    }

    removeActorsFromRenderer(false);
    updateModeVisibility();

    if (!m_lastProfile.valid)
    {
        if (auto* rw = m_visualService->renderWindow())
            rw->Render();
        setStatusMessage(
            QStringLiteral("当前剖面（%1 = %2 m）未切到轮廓线，请拖动剖面位置或取消勾选“仅显示洞室轮廓”。")
                .arg(axisDisplayName(axis))
                .arg(sectionCoord, 0, 'f', 2));
        return;
    }

    const double baseLineWidth = ui->lineWidthDoubleSpinBox->value();

    // 1. Original profile (steel blue)
    auto origMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    origMapper->SetInputData(m_lastProfile.originalLines);
    origMapper->ScalarVisibilityOff();
    m_origLineActor = vtkSmartPointer<vtkActor>::New();
    m_origLineActor->SetMapper(origMapper);
    m_origLineActor->GetProperty()->SetColor(0.12, 0.37, 0.68);
    m_origLineActor->GetProperty()->SetLineWidth(std::max(1.0, baseLineWidth * 0.9));
    m_origLineActor->GetProperty()->LightingOff();
    m_origLineActor->PickableOff();

    // 2. Deformed profile (vivid red)
    auto defMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    defMapper->SetInputData(m_lastProfile.deformedLines);
    defMapper->ScalarVisibilityOff();
    m_deformedLineActor = vtkSmartPointer<vtkActor>::New();
    m_deformedLineActor->SetMapper(defMapper);
    m_deformedLineActor->GetProperty()->SetColor(0.86, 0.14, 0.14);
    m_deformedLineActor->GetProperty()->SetLineWidth(std::max(1.2, baseLineWidth * 1.15));
    m_deformedLineActor->GetProperty()->LightingOff();
    m_deformedLineActor->PickableOff();

    // 3. Displacement connector ticks (teal green)
    m_linkLineActor = nullptr;
    if (showLinks && m_lastProfile.linkLines && m_lastProfile.linkLines->GetNumberOfLines() > 0)
    {
        auto linkMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        linkMapper->SetInputData(m_lastProfile.linkLines);
        linkMapper->ScalarVisibilityOff();
        m_linkLineActor = vtkSmartPointer<vtkActor>::New();
        m_linkLineActor->SetMapper(linkMapper);
        m_linkLineActor->GetProperty()->SetColor(0.10, 0.62, 0.42);
        m_linkLineActor->GetProperty()->SetLineWidth(std::max(1.0, baseLineWidth * 0.65));
        m_linkLineActor->GetProperty()->LightingOff();
        m_linkLineActor->PickableOff();
    }

    // 4. Optional subtle 3D context outline
    if (ui->showContextOutlineCheckBox->isChecked() && !m_boundaryCache.is2D)
        updateContextOutlineActor();

    // 5. Optional numeric displacement labels (mm)
    m_profileLabelActor = nullptr;
    if (ui->showTextCheckBox->isChecked())
        buildProfileLabelActor();

    if (postSceneStyle().visible)
    {
        if (ui->showContextOutlineCheckBox->isChecked() && !m_boundaryCache.is2D &&
            m_contextOutlineActor)
        {
            addActorByService(m_visualService,
                              postActorId(getUuid(), QStringLiteral("context-outline")),
                              m_contextOutlineActor, QStringLiteral("模型参考轮廓"), false);
        }
        addActorByService(m_visualService,
                          postActorId(getUuid(), QStringLiteral("profile-orig")),
                          m_origLineActor, QStringLiteral("原轮廓"), false);
        addActorByService(m_visualService,
                          postActorId(getUuid(), QStringLiteral("profile-deformed")),
                          m_deformedLineActor, QStringLiteral("变形后轮廓"), false);
        if (m_linkLineActor)
        {
            addActorByService(m_visualService,
                              postActorId(getUuid(), QStringLiteral("profile-links")),
                              m_linkLineActor, QStringLiteral("位移连线"), false);
        }
        if (m_profileLabelActor)
        {
            addPostPropByService(m_visualService,
                                 postActorId(getUuid(), QStringLiteral("profile-labels")),
                                 m_profileLabelActor, QStringLiteral("位移标注"), false);
        }
    }

    if (resetCamera && m_lastProfile.hasBounds)
        alignCameraToSection();
    else if (auto* rw = m_visualService->renderWindow())
        rw->Render();

    const QString stageName = ui->resultDirComboBox->currentText().trimmed();
    const QString scopeLabel =
        m_lastProfile.usedCavernOnly ? QStringLiteral("洞室轮廓") : QStringLiteral("整体轮廓");
    const QString planeInfo =
        m_boundaryCache.is2D
            ? QStringLiteral("二维边界")
            : QStringLiteral("%1 = %2 m 剖面")
                  .arg(axisDisplayName(axis))
                  .arg(sectionCoord, 0, 'f', 2);

    setStatusMessage(
        QStringLiteral("%1 ｜ %2（%3）\n最大面内位移：%4 mm（最大总位移 %5 mm）｜ 放大 %6 倍\n图例：蓝色=原轮廓，红色=变形后轮廓，绿色=位移连线")
            .arg(stageName.isEmpty() ? QStringLiteral("当前结果") : stageName,
                 planeInfo, scopeLabel)
            .arg(m_lastProfile.maxInPlaneDispMm, 0, 'f', 2)
            .arg(m_lastProfile.maxTotalDispMm, 0, 'f', 2)
            .arg(m_lastProfile.appliedScaleFactor, 0, 'g', 5));
}

void PostContourReaderWidget::updateContextOutlineActor()
{
    if (!m_grid)
        return;
    const QString key = QStringLiteral("%1|%2|%3")
                            .arg(m_loadedFilePath)
                            .arg(m_loadedFileSize)
                            .arg(m_loadedFileModified);
    if (m_contextOutlineActor && m_contextOutlineKey == key)
        return;

    m_contextOutlineActor = createPostContextOutlineActor(m_grid);
    if (m_contextOutlineActor)
    {
        m_contextOutlineActor->GetProperty()->SetColor(0.55, 0.60, 0.66);
        m_contextOutlineActor->GetProperty()->SetOpacity(0.32);
        m_contextOutlineActor->GetProperty()->SetLineWidth(1.0);
    }
    m_contextOutlineKey = key;
}

void PostContourReaderWidget::buildProfileLabelActor()
{
    m_profileLabelActor = nullptr;
    if (m_lastProfile.labels.isEmpty())
        return;

    auto points = vtkSmartPointer<vtkPoints>::New();
    auto labels = vtkSmartPointer<vtkStringArray>::New();
    labels->SetName("ProfileDispText");

    const QString fontPath = postContourYaHeiFontPath();
    const bool hasChineseFont = !fontPath.isEmpty();

    for (const auto& s : m_lastProfile.labels)
    {
        points->InsertNextPoint(s.x, s.y, s.z);
        QString txt = s.text;
        if (!hasChineseFont && s.isPeak)
        {
            const int decimals = (s.inPlaneDispMm >= 100.0) ? 0 : (s.inPlaneDispMm >= 10.0 ? 1 : 2);
            txt = QStringLiteral("MAX %1 mm").arg(s.inPlaneDispMm, 0, 'f', decimals);
        }
        labels->InsertNextValue(txt.toUtf8().constData());
    }

    auto polyData = vtkSmartPointer<vtkPolyData>::New();
    polyData->SetPoints(points);
    polyData->GetPointData()->AddArray(labels);

    auto mapper = vtkSmartPointer<vtkLabeledDataMapper>::New();
    mapper->SetInputData(polyData);
    mapper->SetLabelModeToLabelFieldData();
    mapper->SetFieldDataName("ProfileDispText");

    auto* tp = mapper->GetLabelTextProperty();
    tp->SetFontSize(ui->textFontSizeSpinBox->value());
    tp->SetColor(0.72, 0.08, 0.08);
    tp->BoldOn();
    tp->ShadowOff();
    if (hasChineseFont)
    {
        tp->SetFontFamily(VTK_FONT_FILE);
        tp->SetFontFile(fontPath.toUtf8().constData());
    }

    auto actor = vtkSmartPointer<vtkActor2D>::New();
    actor->SetMapper(mapper);
    m_profileLabelActor = actor;
}

void PostContourReaderWidget::alignCameraToSection()
{
    if (!ensureVisualService() || !m_lastProfile.hasBounds)
        return;
    auto* ren = m_visualService->renderer();
    if (!ren)
        return;

    auto* cam = ren->GetActiveCamera();
    if (!cam)
        return;

    const auto& b = m_lastProfile.bounds;
    const double cx = 0.5 * (b[0] + b[1]);
    const double cy = 0.5 * (b[2] + b[3]);
    const double cz = 0.5 * (b[4] + b[5]);
    const double dx = b[1] - b[0];
    const double dy = b[3] - b[2];
    const double dz = b[5] - b[4];
    const double span = std::max({dx, dy, dz, 1.0});
    const double dist = span * 2.2;

    const int axis = m_boundaryCache.is2D ? 2 : qBound(0, ui->planeComboBox->currentData().toInt(), 2);
    cam->SetFocalPoint(cx, cy, cz);
    if (axis == 0)
    {
        cam->SetPosition(cx + dist, cy, cz);
        cam->SetViewUp(0.0, 0.0, 1.0);
    }
    else if (axis == 1)
    {
        cam->SetPosition(cx, cy - dist, cz);
        cam->SetViewUp(0.0, 0.0, 1.0);
    }
    else
    {
        cam->SetPosition(cx, cy, cz + dist);
        cam->SetViewUp(0.0, 1.0, 0.0);
    }
    ren->ResetCameraClippingRange();
    m_visualService->focusBounds(b.data(), 1.45, true);
}

void PostContourReaderWidget::onBrowseClicked()
{
    const QString projectDir =
        PublicVariables::instance().get(PublicConstants::kProjectDirectoryKey).toString().trimmed();
    QString startDir = ui->filePathLineEdit->text().trimmed();
    if (!startDir.isEmpty())
        startDir = QFileInfo(startDir).absolutePath();
    else if (!projectDir.isEmpty() && QDir(projectDir).exists())
        startDir = projectDir;
    else
        startDir = QDir::homePath();

    const QString filePath = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("选择洞室变形轮廓图数据文件"),
        startDir,
        QStringLiteral("AutoCAD Script (*.scr *.SCR);;所有文件 (*.*)"));

    if (filePath.isEmpty())
        return;

    ui->filePathLineEdit->setText(QDir::toNativeSeparators(filePath));
}

void PostContourReaderWidget::onLoadClicked()
{
    const QString filePath = QDir::fromNativeSeparators(ui->filePathLineEdit->text().trimmed());

    if (filePath.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("轮廓图"), QStringLiteral("请先选择轮廓图数据文件。"));
        return;
    }

    ScrModel parsed;
    QString error;

    if (!parseScrFile(filePath, parsed, &error))
    {
        QMessageBox::warning(this, QStringLiteral("显示失败"), error);
        setStatusMessage(error);
        return;
    }

    m_model = parsed;
    displayModel(true);

    setStatusMessage(QStringLiteral("已显示外部 SCR 轮廓图：%1（%2 条线段）")
                         .arg(QFileInfo(filePath).fileName())
                         .arg(m_model.lines.size()));
}

void PostContourReaderWidget::onClearClicked()
{
    removeActorsFromRenderer(true);
    if (currentSourceMode() == ModeProjectResult)
    {
        m_resultCleared = true;
        m_lastProfile = {};
        updateModeVisibility();
        setStatusMessage(QStringLiteral("已清空轮廓图显示，点击“刷新”可重新显示。"));
    }
    else
    {
        m_model = ScrModel();
        m_linePolyData = vtkSmartPointer<vtkPolyData>::New();
        setStatusMessage(QStringLiteral("已清空洞室变形轮廓图。"));
    }
}

void PostContourReaderWidget::onTextVisibleChanged(bool checked)
{
    ui->textFontSizeSpinBox->setEnabled(checked);

    if (currentSourceMode() == ModeProjectResult)
    {
        if (m_boundaryCache.valid && !m_resultCleared)
            rebuildAndDisplayProfile(false);
        return;
    }

    if (m_model.lines.isEmpty() && m_model.texts.isEmpty())
        return;

    displayModel(false);
}

bool PostContourReaderWidget::parseScrFile(const QString& filePath,
                                           ScrModel& model,
                                           QString* errorMessage) const
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法打开轮廓图数据文件：%1").arg(filePath);
        return false;
    }

    QTextStream in(&file);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    in.setCodec("UTF-8");
#endif

    QStringList lines;
    while (!in.atEnd())
        lines << in.readLine();

    model = ScrModel();
    model.filePath = QFileInfo(filePath).absoluteFilePath();
    model.totalLines = lines.size();

    QMap<QString, ScrPoint> points;
    QString currentLayer = QStringLiteral("0");
    int currentColor = 7;

    const QRegularExpression pointRegex(
        QStringLiteral(R"(^\s*\(\s*setq\s+(\w+)\s+'\(\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:[Ee][+-]?\d+)?)\s+([+-]?(?:\d+\.?\d*|\.\d+)(?:[Ee][+-]?\d+)?)\s+([+-]?(?:\d+\.?\d*|\.\d+)(?:[Ee][+-]?\d+)?)\s*\)\s*\)\s*$)"),
        QRegularExpression::CaseInsensitiveOption);

    const QRegularExpression lineRegex(
        QStringLiteral(R"(^\s*LINE\s+!(\w+)\s+!(\w+).*$)"),
        QRegularExpression::CaseInsensitiveOption);

    const QRegularExpression textRegex(
        QStringLiteral(R"(^\s*TEXT\s+!(\w+).*$)"),
        QRegularExpression::CaseInsensitiveOption);

    const QRegularExpression layerSetRegex(
        QStringLiteral(R"(^\s*LAYER\s+S\s+([^\s]+).*$)"),
        QRegularExpression::CaseInsensitiveOption);

    const QRegularExpression colorRegex(
        QStringLiteral(R"(^\s*COLOR\s+([+-]?\d+).*$)"),
        QRegularExpression::CaseInsensitiveOption);

    for (int i = 0; i < lines.size(); ++i)
    {
        const QString raw = lines.at(i);
        const QString compactUpper = simplifiedUpper(raw);

        if (compactUpper.isEmpty())
            continue;

        QRegularExpressionMatch match = layerSetRegex.match(raw);
        if (match.hasMatch())
        {
            currentLayer = match.captured(1).trimmed();
            continue;
        }

        match = colorRegex.match(raw);
        if (match.hasMatch())
        {
            bool ok = false;
            const int value = match.captured(1).toInt(&ok);
            if (ok)
                currentColor = value;
            continue;
        }

        match = pointRegex.match(raw);
        if (match.hasMatch())
        {
            ScrPoint p;
            p.x = match.captured(2).toDouble();
            p.y = match.captured(3).toDouble();
            p.z = match.captured(4).toDouble();
            points.insert(match.captured(1).trimmed().toUpper(), p);
            ++model.pointDefinitionCount;
            includePointInBounds(model, p);
            continue;
        }

        match = lineRegex.match(raw);
        if (match.hasMatch())
        {
            const QString p1Name = match.captured(1).trimmed().toUpper();
            const QString p2Name = match.captured(2).trimmed().toUpper();

            if (!points.contains(p1Name) || !points.contains(p2Name))
            {
                ++model.skippedLineCount;
                continue;
            }

            ScrLine item;
            item.p1 = points.value(p1Name);
            item.p2 = points.value(p2Name);
            item.layer = currentLayer;
            item.colorIndex = currentColor;
            item.sourceLine = i + 1;

            model.lines.push_back(item);
            model.layerLineCounts[currentLayer] += 1;
            includePointInBounds(model, item.p1);
            includePointInBounds(model, item.p2);
            continue;
        }

        match = textRegex.match(raw);
        if (match.hasMatch())
        {
            const QString pName = match.captured(1).trimmed().toUpper();
            if (!points.contains(pName))
            {
                ++model.skippedLineCount;
                continue;
            }

            const QStringList tokens =
                raw.trimmed().split(QRegularExpression(QStringLiteral(R"(\s+)")), Qt::SkipEmptyParts);
            if (tokens.size() < 2)
                continue;

            ScrText item;
            item.p = points.value(pName);
            item.layer = currentLayer;
            item.colorIndex = currentColor;
            item.sourceLine = i + 1;

            if (tokens.size() >= 3)
                item.height = tokens.at(2).toDouble();
            if (tokens.size() >= 4)
                item.angle = tokens.at(3).toDouble();

            if (tokens.size() >= 5)
            {
                item.text = tokens.mid(4).join(QStringLiteral(" "));
            }
            else if (i + 1 < lines.size())
            {
                const QString nextLine = lines.at(i + 1).trimmed();
                if (!nextLine.isEmpty())
                {
                    item.text = nextLine;
                    ++i;
                }
            }

            if (!item.text.isEmpty())
            {
                model.texts.push_back(item);
                model.layerTextCounts[currentLayer] += 1;
                includePointInBounds(model, item.p);
            }
            continue;
        }
    }

    if (model.lines.isEmpty() && model.texts.isEmpty())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("未在文件中解析到可显示的轮廓线或文字标注。");
        return false;
    }

    return true;
}

void PostContourReaderWidget::displayModel(bool resetCamera)
{
    if (!ensureVisualService())
        return;

    removeActorsFromRenderer(false);
    buildLineActor();

    if (ui->showTextCheckBox->isChecked())
        buildTextActors();
    else
        m_textActors.clear();

    auto* ren = m_visualService->renderer();
    if (!ren)
    {
        setStatusMessage(QStringLiteral("后处理绘图功能尚未就绪，无法显示洞室变形轮廓图。"));
        return;
    }

    if (postSceneStyle().visible)
    {
        if (m_lineActor && m_model.lines.size() > 0)
        {
            m_lineActorAttached = addActorByService(
                m_visualService, postActorId(getUuid(), QStringLiteral("outline")),
                m_lineActor, QStringLiteral("轮廓线"), false);
        }

        for (int i = 0; i < m_textActors.size(); ++i)
        {
            if (!m_textActors[i])
                continue;
            addPostPropByService(
                m_visualService, postActorId(getUuid(), QStringLiteral("label-%1").arg(i)),
                m_textActors[i], QStringLiteral("轮廓标注 %1").arg(i + 1), false);
        }
    }

    if (resetCamera)
        ren->ResetCamera();

    if (auto* rw = m_visualService->renderWindow())
        rw->Render();
}

void PostContourReaderWidget::buildLineActor()
{
    auto points = vtkSmartPointer<vtkPoints>::New();
    auto cells = vtkSmartPointer<vtkCellArray>::New();
    auto colors = vtkSmartPointer<vtkUnsignedCharArray>::New();
    colors->SetName("ScrAciColor");
    colors->SetNumberOfComponents(3);

    for (const ScrLine& line : m_model.lines)
    {
        const vtkIdType id1 = points->InsertNextPoint(line.p1.x, line.p1.y, line.p1.z);
        const vtkIdType id2 = points->InsertNextPoint(line.p2.x, line.p2.y, line.p2.z);

        vtkIdType ids[2] = {id1, id2};
        cells->InsertNextCell(2, ids);

        const QColor c = aciColor(line.colorIndex);
        unsigned char rgb[3] = {static_cast<unsigned char>(c.red()),
                                static_cast<unsigned char>(c.green()),
                                static_cast<unsigned char>(c.blue())};
        colors->InsertNextTypedTuple(rgb);
    }

    m_linePolyData = vtkSmartPointer<vtkPolyData>::New();
    m_linePolyData->SetPoints(points);
    m_linePolyData->SetLines(cells);
    m_linePolyData->GetCellData()->SetScalars(colors);

    m_lineMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    m_lineMapper->SetInputData(m_linePolyData);
    m_lineMapper->SetScalarModeToUseCellData();
    m_lineMapper->ScalarVisibilityOn();

    m_lineActor = vtkSmartPointer<vtkActor>::New();
    m_lineActor->SetMapper(m_lineMapper);
    m_lineActor->GetProperty()->SetLineWidth(ui->lineWidthDoubleSpinBox->value());
    m_lineActor->GetProperty()->SetOpacity(1.0);
}

void PostContourReaderWidget::buildTextActors()
{
    m_textActors.clear();

    if (m_model.texts.isEmpty())
        return;

    QMap<int, QVector<ScrText>> grouped;
    for (const ScrText& text : m_model.texts)
        grouped[text.colorIndex].push_back(text);

    for (auto it = grouped.constBegin(); it != grouped.constEnd(); ++it)
    {
        auto points = vtkSmartPointer<vtkPoints>::New();
        auto labels = vtkSmartPointer<vtkStringArray>::New();
        labels->SetName("ScrText");

        for (const ScrText& text : it.value())
        {
            points->InsertNextPoint(text.p.x, text.p.y, text.p.z);
            labels->InsertNextValue(text.text.toUtf8().constData());
        }

        auto polyData = vtkSmartPointer<vtkPolyData>::New();
        polyData->SetPoints(points);
        polyData->GetPointData()->AddArray(labels);

        auto mapper = vtkSmartPointer<vtkLabeledDataMapper>::New();
        mapper->SetInputData(polyData);
        mapper->SetLabelModeToLabelFieldData();
        mapper->SetFieldDataName("ScrText");
        mapper->GetLabelTextProperty()->SetFontSize(ui->textFontSizeSpinBox->value());

        const QColor c = aciColor(it.key());
        mapper->GetLabelTextProperty()->SetColor(c.redF(), c.greenF(), c.blueF());

        auto actor = vtkSmartPointer<vtkActor2D>::New();
        actor->SetMapper(mapper);
        m_textActors.push_back(actor);
    }
}

void PostContourReaderWidget::removeActorsFromRenderer(bool renderNow)
{
    if (!m_visualService)
        return;

    removeActorByService(m_visualService,
                         postActorId(getUuid(), QStringLiteral("profile-orig")), false);
    removeActorByService(m_visualService,
                         postActorId(getUuid(), QStringLiteral("profile-deformed")), false);
    removeActorByService(m_visualService,
                         postActorId(getUuid(), QStringLiteral("profile-links")), false);
    removeActorByService(m_visualService,
                         postActorId(getUuid(), QStringLiteral("context-outline")), false);
    if (m_profileLabelActor)
    {
        removePostPropByService(m_visualService,
                                postActorId(getUuid(), QStringLiteral("profile-labels")),
                                m_profileLabelActor, false);
    }

    if (m_lineActor)
        removeActorByService(m_visualService,
                             postActorId(getUuid(), QStringLiteral("outline")), false);

    for (int i = 0; i < m_textActors.size(); ++i)
    {
        if (!m_textActors[i])
            continue;
        removePostPropByService(
            m_visualService, postActorId(getUuid(), QStringLiteral("label-%1").arg(i)),
            m_textActors[i], false);
    }

    m_lineActorAttached = false;

    if (renderNow)
    {
        if (auto* rw = m_visualService->renderWindow())
            rw->Render();
    }
}

void PostContourReaderWidget::setStatusMessage(const QString& message)
{
    if (!ui)
        return;
    if (ui->statusLabel)
        ui->statusLabel->setText(message);
    qInfo() << "PostContourReaderWidget:" << message;
}

QColor PostContourReaderWidget::aciColor(int colorIndex)
{
    switch (colorIndex)
    {
    case 1:
        return QColor(220, 40, 40);
    case 2:
        return QColor(210, 160, 0);
    case 3:
        return QColor(40, 160, 40);
    case 4:
        return QColor(0, 150, 170);
    case 5:
        return QColor(40, 80, 220);
    case 6:
        return QColor(190, 60, 190);
    case 7:
        return QColor(30, 30, 30);
    case 8:
        return QColor(130, 130, 130);
    case 9:
        return QColor(180, 180, 180);
    default:
        return QColor(45, 45, 45);
    }
}

void PostContourReaderWidget::includePointInBounds(ScrModel& model, const ScrPoint& p)
{
    if (!model.hasBounds)
    {
        model.minX = model.maxX = p.x;
        model.minY = model.maxY = p.y;
        model.minZ = model.maxZ = p.z;
        model.hasBounds = true;
        return;
    }

    model.minX = std::min(model.minX, p.x);
    model.maxX = std::max(model.maxX, p.x);
    model.minY = std::min(model.minY, p.y);
    model.maxY = std::max(model.maxY, p.y);
    model.minZ = std::min(model.minZ, p.z);
    model.maxZ = std::max(model.maxZ, p.z);
}

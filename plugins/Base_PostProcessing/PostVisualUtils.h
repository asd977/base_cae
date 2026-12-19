#pragma once

#include <services/VisualWidgetService.h>
#include "PostMeshEdges.h"
#include <EventManager.h>
#include <PublicVariables.h>
#include <PublicConstants.h>
#include <ServiceRegistry.h>
#include <StyleManager.h>
#include <vtkActor.h>
#include <vtkActor2D.h>
#include <vtkAlgorithmOutput.h>
#include <vtkContourFilter.h>
#include <vtkCoordinate.h>
#include <vtkDataObject.h>
#include <vtkDataSet.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkCellData.h>
#include <vtkCellArray.h>
#include <vtkDataArray.h>
#include <vtkDoubleArray.h>
#include <vtkExtractCells.h>
#include <vtkFeatureEdges.h>
#include <vtkGeometryFilter.h>
#include <vtkIdList.h>
#include <vtkLabelPlacementMapper.h>
#include <vtkPointSetToLabelHierarchy.h>
#include <vtkSelectVisiblePoints.h>
#include <vtkStaticCleanUnstructuredGrid.h>
#include <vtkStringArray.h>
#include <vtkLookupTable.h>
#include <vtkLight.h>
#include <vtkLightCollection.h>
#include <vtkLightKit.h>
#include <vtkMapper.h>
#include <vtkUnstructuredGrid.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkProp.h>
#include <vtkRenderer.h>
#include <vtkStripper.h>
#include <vtkScalarBarActor.h>
#include <vtkSmartPointer.h>
#include <vtkCell.h>
#include <vtkCellType.h>
#include <vtkTextActor.h>
#include <vtkTextProperty.h>
#include <vtkWeakPointer.h>

#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDebug>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include "CompactDoubleSpinBox.h"
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QVector>
#include <QStringList>
#include <QVariantMap>
#include <QSpinBox>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>
#include <vtkPointData.h>
#include <algorithm>
#include <cmath>
#include <limits>

struct PostScalarBarStyle
{
    bool visible{true};
    bool reverseColors{false};
    // 0=经典彩虹, 1=蓝白红(发散), 2=蓝绿暖黄, 3=灰度
    int colorMapPreset{0};
    QString customTitle;
    int titleFont{14};
    int labelFont{11};
    int precision{4};
    int tickCount{7};
    // 0=VTK auto; 1=exact equal-interval count; 2=specified nice step.
    int tickMode{0};
    double tickStep{1.0};
    int widthPercent{8};
    int heightPercent{62};
    bool hasCustomPosition{false};
    double positionX{0.0};
    double positionY{0.0};
};

struct PostContourStyle
{
    bool enabled{false};
    // 0=连续云图 + 等值线, 1=离散色带 + 等值线, 2=黑白等值线
    int displayMode{0};
    // 与 displayMode == 2 保持同步，兼容既有调用与旧工程文件。
    bool monochrome{false};
    int levels{10};
    bool labels{false};
    int labelFont{10};
    double lineWidth{1.5};
};

struct PostFieldDisplayStyle
{
    int zeroDisplayMode{0}; // 2 hides only cells whose selected velocity component is zero throughout.
    bool velocityOverlay{false};
    bool thresholdEnabled{false};
    double threshold{0.0};
    int belowTransparency{80};
};

struct PostFieldRangeStyle
{
    bool automatic{true};
    bool initialized{false};
    double minimum{0.0};
    double maximum{1.0};
};

struct PostSceneStyle
{
    bool visible{true};
    bool followMeshFilter{true};
    // 0=表面，1=表面+单元边线，2=线框。
    int representationMode{0};
    static constexpr bool showSurfaceOutline=false; // Temporarily unavailable, including saved projects.
    bool showContextOutline{true};
    bool showContextLines{false};
    bool showExtrema{false};
    bool hoverReadout{true};
    int surfaceInterpolation{1}; // 0=Flat, 1=Gouraud (ParaView default).
    bool interpolateScalarsBeforeMapping{true};
    bool computePointNormals{false}; // ParaView Surface Normals defaults.
    bool splitSharpEdges{true};
    double normalsFeatureAngle{30.0};
    double meshEdgeWidth{1.0};
    double meshEdgeOpacity{1.0};
};

struct PostDisplayFieldContext
{
    QString fieldName;
    double dataMinimum{0.0};
    double dataMaximum{1.0};
    bool valid{false};
    bool supportsScalarBar{true};
    bool supportsContours{false};
    bool supportsContourLabels{false};
    bool supportsThreshold{false};
};

struct PostMeshFilterReport
{
    bool requested{false};
    bool customFilter{false};
    bool applied{false};
    bool fullyResolved{true};
    vtkIdType inputCells{0};
    vtkIdType outputCells{0};
    QString message;
};

inline PostScalarBarStyle& postScalarBarStyle()
{
    static PostScalarBarStyle style;
    return style;
}

inline PostContourStyle& postContourStyle()
{
    static PostContourStyle style;
    return style;
}

inline void setPostContourDisplayMode(int mode)
{
    PostContourStyle& contour = postContourStyle();
    contour.displayMode = qBound(0, mode, 2);
    contour.monochrome = (contour.displayMode == 2);
}

inline bool postContourIsMonochrome()
{
    const PostContourStyle& contour = postContourStyle();
    return contour.enabled && (contour.displayMode == 2 || contour.monochrome);
}

inline bool postContourIsBanded()
{
    const PostContourStyle& contour = postContourStyle();
    return contour.enabled && contour.displayMode == 1 && !contour.monochrome;
}

inline QString postNormalizedFieldKey(const QString& fieldName)
{
    QString key = fieldName.trimmed().toUpper();
    key.remove(QRegularExpression(QStringLiteral("(?:\\([^()]*\\)|\\[[^\\[\\]]*\\])\\s*$")));
    key.remove(QRegularExpression(QStringLiteral("\\s+")));
    return key;
}

inline bool postIsVelocityField(const QString& fieldName)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(^\s*(?:[UV]_?[XYZ]|VMAG)\s*[\(\[]\s*(?:mm|cm|m)/s\s*[\)\]]\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(fieldName).hasMatch();
}

inline bool postIsFailureTypeField(const QString& fieldName)
{
    const QString key = postNormalizedFieldKey(fieldName);
    return key == QStringLiteral("FAILURE_ZONE") ||
           key == QStringLiteral("FAILURE_TYPE");
}

inline bool postIsPlasticZoneStressField(const QString& fieldName)
{
    const QString key = postNormalizedFieldKey(fieldName);
    return key == QStringLiteral("PLASTIC_ZONE_PRS1") ||
           key == QStringLiteral("MAX_PLASTIC_STRESS");
}

inline QHash<QString, PostFieldDisplayStyle>& postFieldDisplayStyles()
{
    static QHash<QString, PostFieldDisplayStyle> styles;
    return styles;
}

inline PostFieldDisplayStyle& postFieldDisplayStyle(const QString& fieldName)
{
    const QString key = fieldName.trimmed();
    auto& styles = postFieldDisplayStyles();
    if (!styles.contains(key))
    {
        PostFieldDisplayStyle style;
        // 结果范围只控制颜色映射，不自动裁剪几何。
        // 破坏类型也完整显示 0/1/2 三类区域。
        style.zeroDisplayMode = 0;
        styles.insert(key, style);
    }
    return styles[key];
}

inline PostSceneStyle& postSceneStyle()
{
    static PostSceneStyle style;
    return style;
}

inline PostMeshFilterReport& postMeshFilterReport()
{
    static PostMeshFilterReport report;
    return report;
}

inline PostDisplayFieldContext& postDisplayFieldContext()
{
    static PostDisplayFieldContext context;
    return context;
}

inline bool postScalarBarShouldBeVisible()
{
    const PostDisplayFieldContext& context = postDisplayFieldContext();
    return postSceneStyle().visible && postScalarBarStyle().visible &&
           context.valid && context.supportsScalarBar &&
           !postContourIsMonochrome();
}

inline bool& postDisplaySettingsAuthoritative()
{
    static bool authoritative{true};
    return authoritative;
}

inline QString postDisplaySettingsChangedEvent()
{
    return QStringLiteral("post.display.settings.changed");
}

inline QString postDisplayContextChangedEvent()
{
    return QStringLiteral("post.display.context.changed");
}

inline QString meshDisplayFilterChangedEvent()
{
    return QStringLiteral("mesh.display.filter.changed");
}

inline QString postResultFilterChangedEvent()
{
    return QStringLiteral("post.result.filter.changed");
}

inline QString postResultFilterSourceChangedEvent()
{
    return QStringLiteral("post.result.filter.source.changed");
}

inline QString postViewActiveKey()
{
    return QStringLiteral("post.display.view.active");
}

inline QString postViewActiveChangedEvent()
{
    return QStringLiteral("post.display.view.active.changed");
}

inline bool isPostViewActive()
{
    return PublicVariables::instance().get(postViewActiveKey()).toBool();
}

struct PostCoincidentTopologyState
{
    bool applied{false};
    int previousMode{0};
    int previousOffsetFaces{1};
    double previousFactor{0.0};
    double previousUnits{0.0};
    double previousLineFactor{0.0};
    double previousLineUnits{0.0};
    double previousPointUnits{0.0};
};

inline PostCoincidentTopologyState& postCoincidentTopologyState()
{
    static PostCoincidentTopologyState state;
    return state;
}

// ParaView 将“面与线/点共面”的处理作为 RenderView 级策略，而不是让每个
// Contour/Edge Actor 自己写 shader 或反复调局部 depth 参数。
// 使用 ParaView 6.0 RenderViewSettings 默认的全局原生偏移；退出后处理时
// 恢复进入前的 VTK 全局状态，避免影响几何、网格等其他工作台。
inline void setPostCoincidentTopologyActive(bool active)
{
    PostCoincidentTopologyState& state = postCoincidentTopologyState();

    if (active)
    {
        if (state.applied)
            return;

        state.previousMode = vtkMapper::GetResolveCoincidentTopology();
        state.previousOffsetFaces =
            vtkMapper::GetResolveCoincidentTopologyPolygonOffsetFaces();
        vtkMapper::GetResolveCoincidentTopologyPolygonOffsetParameters(
            state.previousFactor, state.previousUnits);
        vtkMapper::GetResolveCoincidentTopologyLineOffsetParameters(state.previousLineFactor,state.previousLineUnits);
        vtkMapper::GetResolveCoincidentTopologyPointOffsetParameter(state.previousPointUnits);

        vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
        vtkMapper::SetResolveCoincidentTopologyPolygonOffsetFaces(1);
        vtkMapper::SetResolveCoincidentTopologyPolygonOffsetParameters(0.0, 0.0);
        vtkMapper::SetResolveCoincidentTopologyLineOffsetParameters(0.0, -4.0);
        vtkMapper::SetResolveCoincidentTopologyPointOffsetParameter(-8.0);
        state.applied = true;
        return;
    }

    if (!state.applied)
        return;

    vtkMapper::SetResolveCoincidentTopology(state.previousMode);
    vtkMapper::SetResolveCoincidentTopologyPolygonOffsetFaces(
        state.previousOffsetFaces);
    vtkMapper::SetResolveCoincidentTopologyPolygonOffsetParameters(
        state.previousFactor, state.previousUnits);
    vtkMapper::SetResolveCoincidentTopologyLineOffsetParameters(state.previousLineFactor,state.previousLineUnits);
    vtkMapper::SetResolveCoincidentTopologyPointOffsetParameter(state.previousPointUnits);
    state.applied = false;
}

struct PostLightingState
{
    vtkWeakPointer<vtkRenderer> renderer;
    vtkSmartPointer<vtkLightKit> kit;
    QVector<vtkSmartPointer<vtkLight>> previousLights;
    bool previousAutomaticLightCreation{true};
};

inline PostLightingState& postLightingState()
{
    static PostLightingState state;
    return state;
}

inline void setPostLightingActive(bool active)
{
    auto& state=postLightingState();
    auto* service=ServiceRegistry::instance().getService<VisualWidgetService>();
    vtkRenderer* renderer=service?service->renderer():nullptr;
    if(active && state.kit && state.renderer==renderer)return;
    if(state.kit) {
        if(state.renderer) {
            state.kit->RemoveLightsFromRenderer(state.renderer);
            for(const auto& light:state.previousLights)state.renderer->AddLight(light);
            state.renderer->SetAutomaticLightCreation(state.previousAutomaticLightCreation);
        }
        state.kit=nullptr;state.renderer=nullptr;state.previousLights.clear();
    }
    if(!active || !renderer)return;
    state.renderer=renderer;
    state.previousAutomaticLightCreation=renderer->GetAutomaticLightCreation();
    auto* lights=renderer->GetLights();lights->InitTraversal();
    while(auto* light=lights->GetNextItem())state.previousLights.append(light);
    renderer->RemoveAllLights();renderer->AutomaticLightCreationOff();
    state.kit=vtkSmartPointer<vtkLightKit>::New();
    // ParaView 6.0 views_remotingviews.xml: native key/fill/back/head lights.
    state.kit->SetKeyLightWarmth(.60);state.kit->SetKeyLightIntensity(.75);
    state.kit->SetKeyLightElevation(50);state.kit->SetKeyLightAzimuth(10);
    state.kit->SetFillLightWarmth(.40);state.kit->SetKeyToFillRatio(3);
    state.kit->SetFillLightElevation(-75);state.kit->SetFillLightAzimuth(-10);
    state.kit->SetBackLightWarmth(.50);state.kit->SetKeyToBackRatio(3.5);
    state.kit->SetBackLightElevation(0);state.kit->SetBackLightAzimuth(110);
    state.kit->SetHeadLightWarmth(.50);state.kit->SetKeyToHeadRatio(3);
    state.kit->SetMaintainLuminance(0);
    state.kit->AddLightsToRenderer(renderer);
}

inline void applyPostSurfaceLighting(vtkActor* actor)
{
    if(!actor)return;
    auto* property=actor->GetProperty();
    property->LightingOn();
    property->SetInterpolation(postSceneStyle().surfaceInterpolation==0?VTK_FLAT:VTK_GOURAUD);
    property->SetAmbient(0.0);property->SetDiffuse(1.0);
    property->SetSpecular(0.0);property->SetSpecularPower(100.0);
}

inline QString postContourYaHeiFontPath()
{
#ifdef Q_OS_WIN
    const QString fontDir =
        QDir(qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows"))).filePath("Fonts");
    for (const QString& name :
         {QStringLiteral("msyh.ttc"), QStringLiteral("msyh.ttf"), QStringLiteral("msyhui.ttf")})
    {
        const QString path = QDir(fontDir).filePath(name);
        if (QFileInfo::exists(path))
            return path;
    }
#endif
    return QString();
}

inline void applyPostMonochromeSurfaceStyle(vtkActor* actor, bool monochrome)
{
    if (!actor || !actor->GetProperty())
        return;
    auto* mapper = actor->GetMapper();
    auto* prop = actor->GetProperty();
    if (monochrome)
    {
        if (mapper)
            mapper->ScalarVisibilityOff();
        const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
        // 黑白等值线模式下抬高环境光并压低暖光阴影反差，避免浅底三维模型在定向光下发灰发暗。
        prop->SetColor(dark ? 0.24 : 0.965, dark ? 0.27 : 0.975, dark ? 0.31 : 0.99);
        prop->LightingOn();
        prop->SetInterpolation(postSceneStyle().surfaceInterpolation == 0 ? VTK_FLAT : VTK_GOURAUD);
        prop->SetAmbient(dark ? 0.48 : 0.52);
        prop->SetDiffuse(dark ? 0.55 : 0.52);
        prop->SetSpecular(0.0);
        prop->SetSpecularPower(100.0);
    }
    else
    {
        if (mapper)
            mapper->ScalarVisibilityOn();
        prop->SetColor(1.0, 1.0, 1.0);
        applyPostSurfaceLighting(actor);
    }
}

inline void applyPostContourLineStyle(vtkActor* actor)
{
    if (!actor || !actor->GetProperty())
        return;
    const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
    const bool lightLine = dark && postContourStyle().monochrome;
    auto* prop = actor->GetProperty();
    prop->LightingOff();
    prop->SetColor(lightLine ? 0.91 : 0.10, lightLine ? 0.94 : 0.11, lightLine ? 0.97 : 0.14);
    prop->SetOpacity(1.0);
    prop->SetLineWidth(static_cast<float>(qBound(0.5, postContourStyle().lineWidth, 4.0)));
}

inline QString formatPostContourValue(double value, double stepHint, int precision)
{
    if (!std::isfinite(value))
        return QStringLiteral("—");
    const double zeroTol = std::max(std::abs(stepHint) * 1.0e-7, 1.0e-15);
    if (std::abs(value) <= zeroTol)
        return QStringLiteral("0");

    const double absV = std::abs(value);
    const int sig = qBound(2, precision, 7);
    if (absV >= 1.0e-4 && absV < 1.0e6)
    {
        int decimals = 0;
        if (stepHint > 0.0 && std::isfinite(stepHint))
        {
            const int stepDec =
                std::max(0, static_cast<int>(std::ceil(-std::log10(stepHint) - 1.0e-9)) + 1);
            const int magDigits =
                std::max(1, static_cast<int>(std::floor(std::log10(absV))) + 1);
            decimals = qBound(0, std::max(sig - magDigits, stepDec), 8);
        }
        else
        {
            const int magDigits =
                std::max(1, static_cast<int>(std::floor(std::log10(absV))) + 1);
            decimals = qBound(0, sig - magDigits, 8);
        }
        QString text = QString::number(value, 'f', decimals);
        if (text.contains(QLatin1Char('.')))
        {
            while (text.endsWith(QLatin1Char('0')))
                text.chop(1);
            if (text.endsWith(QLatin1Char('.')))
                text.chop(1);
        }
        if (text == QStringLiteral("-0"))
            return QStringLiteral("0");
        return text;
    }

    QString sci = QString::number(value, 'e', qBound(1, sig - 1, 5));
    const int ePos = sci.indexOf(QLatin1Char('e'));
    if (ePos > 0)
    {
        QString mantissa = sci.left(ePos);
        QString expPart = sci.mid(ePos + 1);
        if (mantissa.contains(QLatin1Char('.')))
        {
            while (mantissa.endsWith(QLatin1Char('0')))
                mantissa.chop(1);
            if (mantissa.endsWith(QLatin1Char('.')))
                mantissa.chop(1);
        }
        bool ok = false;
        const int expVal = expPart.toInt(&ok);
        if (ok)
            return QStringLiteral("%1e%2").arg(mantissa).arg(expVal);
    }
    return sci;
}

inline QVector<double> computePostContourLevels(double minV, double maxV, int requestedLevels)
{
    QVector<double> out;
    if (!std::isfinite(minV) || !std::isfinite(maxV) || !(maxV > minV))
        return out;

    const double span = maxV - minV;
    const double margin = span * 1.0e-5;
    const PostScalarBarStyle& bar = postScalarBarStyle();

    // 1) 固定步长模式：等值线严格复用色标刻度步长
    if (bar.tickMode == 2 && bar.tickStep > 0.0 && std::isfinite(bar.tickStep))
    {
        const double rawCount = span / bar.tickStep;
        const double stride = std::max(1.0, std::ceil(rawCount / 58.0));
        const double step = bar.tickStep * stride;
        const double first = std::ceil((minV + margin) / step) * step;
        for (int i = 0; i < 60; ++i)
        {
            const double v = first + step * i;
            if (!std::isfinite(v) || v >= maxV - margin)
                break;
            if (v > minV + margin)
                out.push_back(std::abs(v) < step * 1.0e-9 ? 0.0 : v);
        }
        if (!out.isEmpty())
            return out;
    }

    // 2) 自动/常规模式：优先选取整洁工程步长（1 / 2 / 2.5 / 5 × 10^k），告别零碎小数
    const int target = qBound(1, requestedLevels, 30);
    if (target == 1)
    {
        const double mid = 0.5 * (minV + maxV);
        out.push_back(std::abs(mid) < span * 1.0e-9 ? 0.0 : mid);
        return out;
    }

    const double rawStep = span / double(target + 1);
    if (rawStep > 0.0 && std::isfinite(rawStep))
    {
        const double maxAbs = std::max(std::abs(minV), std::abs(maxV));
        if (rawStep > maxAbs * 1.0e-11)
        {
            const double decade = std::pow(10.0, std::floor(std::log10(rawStep)));
            struct StepSpec
            {
                double mantissa;
                bool primary;
            };
            static constexpr StepSpec kSpecs[] = {
                {1.0, true},  {1.5, false}, {2.0, true}, {2.5, true},
                {3.0, false}, {4.0, false}, {5.0, true}, {7.5, false}};

            double bestStep = 0.0;
            long long bestKMin = 0;
            long long bestKMax = -1;
            double bestScore = std::numeric_limits<double>::infinity();

            for (double mult : {0.1, 1.0, 10.0})
            {
                const double base = decade * mult;
                for (const StepSpec& spec : kSpecs)
                {
                    const double step = base * spec.mantissa;
                    if (!(step > 0.0) || !std::isfinite(step))
                        continue;
                    const double kMinD = std::ceil((minV + margin) / step);
                    const double kMaxD = std::floor((maxV - margin) / step);
                    if (!std::isfinite(kMinD) || !std::isfinite(kMaxD) ||
                        std::abs(kMinD) > 1.0e14 || std::abs(kMaxD) > 1.0e14)
                        continue;
                    const long long kMin = static_cast<long long>(kMinD);
                    const long long kMax = static_cast<long long>(kMaxD);
                    const long long count = kMax - kMin + 1;
                    if (count < 2 || count > 45)
                        continue;
                    const double score =
                        std::abs(double(count - target)) +
                        (spec.primary ? 0.0 : 0.35) +
                        0.15 * std::abs(std::log10(step / rawStep));
                    if (score < bestScore)
                    {
                        bestScore = score;
                        bestStep = step;
                        bestKMin = kMin;
                        bestKMax = kMax;
                    }
                }
            }

            if (bestStep > 0.0 && bestKMax >= bestKMin)
            {
                out.reserve(static_cast<int>(bestKMax - bestKMin + 1));
                for (long long k = bestKMin; k <= bestKMax; ++k)
                {
                    const double v = double(k) * bestStep;
                    if (v > minV + margin && v < maxV - margin)
                        out.push_back(std::abs(v) < bestStep * 1.0e-9 ? 0.0 : v);
                }
                if (out.size() >= 2)
                    return out;
                out.clear();
            }
        }
    }

    // 兜底：极端窄偏移量域退回均匀内分
    out.reserve(target);
    for (int i = 0; i < target; ++i)
    {
        const double t = double(i + 1) / double(target + 1);
        const double v = minV + span * t;
        out.push_back(std::abs(v) < span * 1.0e-9 ? 0.0 : v);
    }
    return out;
}

inline QString postMonochromeTitlePropId()
{
    return QStringLiteral("post.contour.monochrome.title");
}

inline void clearPostMonochromeTitleBadge(VisualWidgetService* service)
{
    if (!service)
        return;
    service->removeProp(postMonochromeTitlePropId(), false);
}

inline void updatePostMonochromeTitleBadge(VisualWidgetService* service,
                                           const QString& displayTitle,
                                           double minV, double maxV)
{
    if (!service)
        return;
    const bool show = postSceneStyle().visible &&
                      postContourStyle().enabled &&
                      postContourStyle().monochrome &&
                      postDisplayFieldContext().valid &&
                      !displayTitle.trimmed().isEmpty() &&
                      std::isfinite(minV) && std::isfinite(maxV) && maxV >= minV;
    if (!show)
    {
        clearPostMonochromeTitleBadge(service);
        return;
    }

    const double stepHint = (maxV > minV) ? (maxV - minV) / double(std::max(2, postContourStyle().levels + 1)) : 0.0;
    const int prec = postScalarBarStyle().precision;
    QString cleanTitle = displayTitle.trimmed();
    static const QRegularExpression sciSubRe(
        QStringLiteral("((?:[εγ]p|[uUvVσεγτ]))_([A-Za-z0-9]+)"));
    cleanTitle.replace(sciSubRe, QStringLiteral("\\1\\2"));
    const QString text = QStringLiteral(" %1（黑白等值线）  范围 [%2, %3] ")
                             .arg(cleanTitle,
                                  formatPostContourValue(minV, stepHint, prec),
                                  formatPostContourValue(maxV, stepHint, prec));

    auto actor = vtkSmartPointer<vtkTextActor>::New();
    const QByteArray utf8 = text.toUtf8();
    actor->SetInput(utf8.constData());
    actor->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
    actor->SetPosition(0.014, 0.962);
    actor->PickableOff();

    const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
    vtkTextProperty* tp = actor->GetTextProperty();
    tp->SetFontSize(13);
    tp->SetBold(1);
    tp->SetShadow(0);
    tp->SetJustificationToLeft();
    tp->SetVerticalJustificationToTop();
    tp->SetColor(dark ? 0.92 : 0.10, dark ? 0.94 : 0.16, dark ? 0.97 : 0.24);
    tp->SetBackgroundColor(dark ? 0.16 : 1.0, dark ? 0.19 : 1.0, dark ? 0.23 : 1.0);
    tp->SetBackgroundOpacity(dark ? 0.84 : 0.88);
    tp->SetFrame(1);
    tp->SetFrameColor(dark ? 0.34 : 0.72, dark ? 0.39 : 0.79, dark ? 0.45 : 0.87);
    tp->SetFrameWidth(1);
    const QString fontPath = postContourYaHeiFontPath();
    if (!fontPath.isEmpty())
    {
        const QByteArray fontBytes = fontPath.toLocal8Bit();
        tp->SetFontFamily(VTK_FONT_FILE);
        tp->SetFontFile(fontBytes.constData());
    }

    service->removeProp(postMonochromeTitlePropId(), false);
    service->addProp(postMonochromeTitlePropId(), actor, QStringLiteral("post"),
                     QStringLiteral("黑白等值线图题"), false, false);
}

inline void clearPostExtremaMarkers(VisualWidgetService* service)
{
    if (!service)
        return;
    service->removeProp(QStringLiteral("post.extrema.max.pin"), false);
    service->removeProp(QStringLiteral("post.extrema.max.label"), false);
    service->removeProp(QStringLiteral("post.extrema.min.pin"), false);
    service->removeProp(QStringLiteral("post.extrema.min.label"), false);
}

inline void updatePostExtremaMarkers(VisualWidgetService* service,
                                     const QVector<vtkDataSet*>& datasets,
                                     const QString& fieldName,
                                     bool usePointData)
{
    if (!service)
        return;
    clearPostExtremaMarkers(service);
    if (!postSceneStyle().visible || !postSceneStyle().showExtrema || fieldName.isEmpty() ||
        datasets.isEmpty())
        return;

    const QByteArray nameUtf8 = fieldName.toUtf8();
    bool found = false;
    double minVal = std::numeric_limits<double>::infinity();
    double maxVal = -std::numeric_limits<double>::infinity();
    double minPos[3]{0.0, 0.0, 0.0};
    double maxPos[3]{0.0, 0.0, 0.0};

    auto evalTuple = [](vtkDataArray* arr, vtkIdType idx, double& outVal) -> bool {
        const int comps = arr->GetNumberOfComponents();
        if (comps <= 0)
            return false;
        if (comps == 1)
        {
            outVal = arr->GetComponent(idx, 0);
        }
        else
        {
            double sq = 0.0;
            for (int c = 0; c < comps; ++c)
            {
                const double v = arr->GetComponent(idx, c);
                sq += v * v;
            }
            outVal = std::sqrt(sq);
        }
        return std::isfinite(outVal);
    };

    for (vtkDataSet* ds : datasets)
    {
        if (!ds)
            continue;
        vtkDataArray* arr = nullptr;
        bool samplePoints = usePointData;
        if (usePointData && ds->GetPointData())
            arr = ds->GetPointData()->GetArray(nameUtf8.constData());
        if (!arr && !usePointData && ds->GetCellData())
            arr = ds->GetCellData()->GetArray(nameUtf8.constData());
        if (!arr && ds->GetPointData())
        {
            arr = ds->GetPointData()->GetArray(nameUtf8.constData());
            samplePoints = true;
        }
        if (!arr && ds->GetCellData())
        {
            arr = ds->GetCellData()->GetArray(nameUtf8.constData());
            samplePoints = false;
        }
        if (!arr)
            continue;

        if (samplePoints)
        {
            const vtkIdType n = std::min(ds->GetNumberOfPoints(), arr->GetNumberOfTuples());
            for (vtkIdType i = 0; i < n; ++i)
            {
                double v = 0.0;
                if (!evalTuple(arr, i, v))
                    continue;
                if (!found || v < minVal)
                {
                    minVal = v;
                    ds->GetPoint(i, minPos);
                }
                if (!found || v > maxVal)
                {
                    maxVal = v;
                    ds->GetPoint(i, maxPos);
                }
                found = true;
            }
        }
        else
        {
            const vtkIdType n = std::min(ds->GetNumberOfCells(), arr->GetNumberOfTuples());
            vtkIdType minCell = -1;
            vtkIdType maxCell = -1;
            for (vtkIdType i = 0; i < n; ++i)
            {
                double v = 0.0;
                if (!evalTuple(arr, i, v))
                    continue;
                if (!found || v < minVal)
                {
                    minVal = v;
                    minCell = i;
                }
                if (!found || v > maxVal)
                {
                    maxVal = v;
                    maxCell = i;
                }
                found = true;
            }
            auto cellCenter = [ds](vtkIdType cid, double out[3]) {
                vtkCell* cell = ds->GetCell(cid);
                vtkIdList* ids = cell ? cell->GetPointIds() : nullptr;
                if (!ids || ids->GetNumberOfIds() <= 0)
                    return;
                out[0] = out[1] = out[2] = 0.0;
                for (vtkIdType k = 0; k < ids->GetNumberOfIds(); ++k)
                {
                    double p[3]{0.0, 0.0, 0.0};
                    ds->GetPoint(ids->GetId(k), p);
                    out[0] += p[0];
                    out[1] += p[1];
                    out[2] += p[2];
                }
                const double inv = 1.0 / double(ids->GetNumberOfIds());
                out[0] *= inv;
                out[1] *= inv;
                out[2] *= inv;
            };
            if (minCell >= 0)
                cellCenter(minCell, minPos);
            if (maxCell >= 0)
                cellCenter(maxCell, maxPos);
        }
    }

    if (!found)
        return;

    const double span = std::max(std::abs(maxVal - minVal), 1.0e-12);
    const double stepHint = span / 10.0;
    const int prec = postScalarBarStyle().precision;
    const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
    const QString fontPath = postContourYaHeiFontPath();

    auto addMarker = [&](const QString& pinId, const QString& labelId,
                         const QString& caption, const double pos[3],
                         double r, double g, double b, bool placeAbove)
    {
        auto pts = vtkSmartPointer<vtkPoints>::New();
        const vtkIdType pid = pts->InsertNextPoint(pos[0], pos[1], pos[2]);
        auto verts = vtkSmartPointer<vtkCellArray>::New();
        verts->InsertNextCell(1, &pid);
        auto poly = vtkSmartPointer<vtkPolyData>::New();
        poly->SetPoints(pts);
        poly->SetVerts(verts);

        auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        mapper->SetInputData(poly);
        mapper->ScalarVisibilityOff();

        auto pin = vtkSmartPointer<vtkActor>::New();
        pin->SetMapper(mapper);
        pin->PickableOff();
        pin->GetProperty()->LightingOff();
        pin->GetProperty()->SetColor(r, g, b);
        pin->GetProperty()->SetPointSize(11.5);
        pin->GetProperty()->RenderPointsAsSpheresOn();

        auto label = vtkSmartPointer<vtkTextActor>::New();
        const QByteArray utf8 = caption.toUtf8();
        label->SetInput(utf8.constData());
        auto worldCoord = vtkSmartPointer<vtkCoordinate>::New();
        worldCoord->SetCoordinateSystemToWorld();
        worldCoord->SetValue(pos[0], pos[1], pos[2]);
        label->GetPositionCoordinate()->SetCoordinateSystemToDisplay();
        label->GetPositionCoordinate()->SetReferenceCoordinate(worldCoord);
        label->GetPositionCoordinate()->SetValue(0.0, placeAbove ? 11.0 : -11.0, 0.0);
        label->PickableOff();

        vtkTextProperty* tp = label->GetTextProperty();
        tp->SetFontSize(12);
        tp->SetBold(1);
        tp->SetShadow(0);
        tp->SetJustificationToCentered();
        if (placeAbove)
            tp->SetVerticalJustificationToBottom();
        else
            tp->SetVerticalJustificationToTop();
        tp->SetColor(dark ? std::min(1.0, r + 0.25) : r * 0.85,
                     dark ? std::min(1.0, g + 0.25) : g * 0.85,
                     dark ? std::min(1.0, b + 0.25) : b * 0.85);
        tp->SetBackgroundColor(dark ? 0.15 : 1.0, dark ? 0.18 : 1.0, dark ? 0.22 : 1.0);
        tp->SetBackgroundOpacity(dark ? 0.86 : 0.90);
        tp->SetFrame(1);
        tp->SetFrameColor(r, g, b);
        tp->SetFrameWidth(1);
        if (!fontPath.isEmpty())
        {
            const QByteArray fontBytes = fontPath.toLocal8Bit();
            tp->SetFontFamily(VTK_FONT_FILE);
            tp->SetFontFile(fontBytes.constData());
        }

        service->addProp(pinId, pin, QStringLiteral("post"), QStringLiteral("极值点"), false, false);
        service->addProp(labelId, label, QStringLiteral("post"), QStringLiteral("极值标注"), false, false);
    };

    const QString maxText = QStringLiteral(" Max: %1 ").arg(formatPostContourValue(maxVal, stepHint, prec));
    const QString minText = QStringLiteral(" Min: %1 ").arg(formatPostContourValue(minVal, stepHint, prec));
    addMarker(QStringLiteral("post.extrema.max.pin"), QStringLiteral("post.extrema.max.label"),
              maxText, maxPos, 0.84, 0.16, 0.16, true);
    if (std::abs(maxVal - minVal) > 1.0e-14)
    {
        addMarker(QStringLiteral("post.extrema.min.pin"), QStringLiteral("post.extrema.min.label"),
                  minText, minPos, 0.10, 0.38, 0.82, false);
    }
}

inline void updatePostExtremaMarkers(VisualWidgetService* service, vtkDataSet* dataset,
                                     const QString& fieldName, bool usePointData)
{
    QVector<vtkDataSet*> list;
    if (dataset)
        list.push_back(dataset);
    updatePostExtremaMarkers(service, list, fieldName, usePointData);
}

struct PostSceneVisibilitySnapshot
{
    bool captured{false};
    QHash<QString, bool> visibility;
};

inline PostSceneVisibilitySnapshot& postSceneVisibilitySnapshot()
{
    static PostSceneVisibilitySnapshot state;
    return state;
}

inline bool isPostRegistryPropId(const QString& id)
{
    return id.startsWith(QStringLiteral("post."), Qt::CaseInsensitive);
}

inline void isolatePostProcessingScene(VisualWidgetService* service)
{
    if (!service)
        return;

    PostSceneVisibilitySnapshot& state = postSceneVisibilitySnapshot();
    const QList<QString> ids = service->allIds();

    if (!state.captured)
    {
        state.visibility.clear();
        state.captured = true;
    }

    // 不依赖 Geometry/网格组名或若干固定 Actor ID。网格筛选、边界条件、
    // 选中高亮等模块后续新增的 Prop 也必须在后处理视图中被压住。
    // 后处理期间新注册的非 post Prop 也补记进入前/刚创建时的可见状态，
    // 这样离开后处理后仍能正确恢复。
    for (const QString& id : ids)
    {
        if (isPostRegistryPropId(id))
            continue;
        if (!state.visibility.contains(id))
        {
            if (vtkProp* prop = service->getProp(id))
                state.visibility.insert(id, prop->GetVisibility() != 0);
        }
        // A module mask may already hide this prop. Do not turn that effective
        // hidden state into a persistent object choice when isolating results.
        service->setTemporaryVisible(id, false, false);
    }
}

inline void restoreSceneAfterPostProcessing()
{
    PostSceneVisibilitySnapshot& state = postSceneVisibilitySnapshot();
    if (!state.captured)
        return;

    auto* service = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (service)
    {
        for (auto it = state.visibility.cbegin(); it != state.visibility.cend(); ++it)
        {
            if (service->getProp(it.key()))
                service->setTemporaryVisible(it.key(), it.value(), false);
        }
    }

    state.visibility.clear();
    state.captured = false;
}

inline void setPostViewActive(bool active)
{
    // 必须先切换渲染策略，再广播“后处理视图状态变化”，这样事件处理器如果立即
    // Render，也会使用正确的 RenderView 级共面策略。
    setPostCoincidentTopologyActive(active);
    setPostLightingActive(active);

    const bool previous = PublicVariables::instance().get(postViewActiveKey()).toBool();
    PublicVariables::instance().set(postViewActiveKey(), active,
                                    QStringLiteral("post_processing_view"));
    if (previous != active)
    {
        QVariantMap data;
        data.insert(QStringLiteral("active"), active);
        EventManager::instance().sendEvent(postViewActiveChangedEvent(), data);
    }

    if (!active)
    {
        auto* service = ServiceRegistry::instance().getService<VisualWidgetService>();
        clearPostMonochromeTitleBadge(service);
        clearPostExtremaMarkers(service);
        restoreSceneAfterPostProcessing();
    }
}

inline void publishPostDisplayContext(const QString& fieldName, double dataMin, double dataMax,
                                      bool supportsContours, bool supportsContourLabels,
                                      bool supportsScalarBar = true, bool supportsThreshold = false)
{
    PostDisplayFieldContext& context = postDisplayFieldContext();
    context.fieldName = fieldName;
    context.dataMinimum = dataMin;
    context.dataMaximum = dataMax;
    context.valid = !fieldName.isEmpty() && std::isfinite(dataMin) && std::isfinite(dataMax) &&
                    dataMax >= dataMin;
    context.supportsScalarBar = supportsScalarBar;
    context.supportsContours = supportsContours;
    context.supportsContourLabels = supportsContourLabels;
    context.supportsThreshold = supportsThreshold;

    QVariantMap data;
    data.insert(QStringLiteral("fieldName"), fieldName);
    EventManager::instance().sendEvent(postDisplayContextChangedEvent(), data);
}

inline void clearPostDisplayContext()
{
    postDisplayFieldContext() = PostDisplayFieldContext{};
    auto* service = ServiceRegistry::instance().getService<VisualWidgetService>();
    clearPostMonochromeTitleBadge(service);
    clearPostExtremaMarkers(service);
    EventManager::instance().sendEvent(postDisplayContextChangedEvent());
}

inline void notifyPostDisplaySettingsChanged(const QString& reason = QString())
{
    QVariantMap data;
    if (!reason.isEmpty())
        data.insert(QStringLiteral("reason"), reason);
    EventManager::instance().sendEvent(postDisplaySettingsChangedEvent(), data);
}

inline QHash<QString, PostFieldRangeStyle>& postFieldRangeStyles()
{
    static QHash<QString, PostFieldRangeStyle> styles;
    return styles;
}

inline PostFieldRangeStyle& postFieldRangeStyle(const QString& fieldName,
                                                 double dataMin = 0.0,
                                                 double dataMax = 1.0)
{
    PostFieldRangeStyle& style = postFieldRangeStyles()[fieldName];
    if (!style.initialized && dataMax > dataMin)
    {
        style.minimum = dataMin;
        style.maximum = dataMax;
        style.initialized = true;
    }
    return style;
}

inline void resolvePostDisplayRange(const QString& fieldName, double dataMin, double dataMax,
                                    double& minV, double& maxV)
{
    minV = dataMin;
    maxV = dataMax;
    if (fieldName.isEmpty() || !(dataMax > dataMin))
        return;
    PostFieldRangeStyle& style = postFieldRangeStyle(fieldName, dataMin, dataMax);
    if (!style.automatic && style.initialized && style.maximum > style.minimum)
    {
        minV = style.minimum;
        maxV = style.maximum;
    }
}

inline QJsonObject savePostDisplaySettings()
{
    const PostScalarBarStyle& bar = postScalarBarStyle();
    const PostContourStyle& contour = postContourStyle();
    const PostSceneStyle& scene = postSceneStyle();
    QJsonObject obj;
    obj[QStringLiteral("postVisible")] = scene.visible;
    obj[QStringLiteral("followMeshFilter")] = scene.followMeshFilter;
    obj[QStringLiteral("representationMode")] = scene.representationMode;
    obj[QStringLiteral("meshEdgeWidth")] = scene.meshEdgeWidth;
    obj[QStringLiteral("meshEdgeOpacity")] = scene.meshEdgeOpacity;
    obj[QStringLiteral("showSurfaceOutline")] = scene.showSurfaceOutline;
    obj[QStringLiteral("showContextOutline")] = scene.showContextOutline;
    obj[QStringLiteral("showContextLines")] = scene.showContextLines;
    obj[QStringLiteral("postShowExtrema")] = scene.showExtrema;
    obj[QStringLiteral("postHoverReadout")] = scene.hoverReadout;
    obj[QStringLiteral("surfaceInterpolation")] = PostSceneStyle{}.surfaceInterpolation;
    obj[QStringLiteral("interpolateScalarsBeforeMapping")] = PostSceneStyle{}.interpolateScalarsBeforeMapping;
    obj[QStringLiteral("computePointNormals")] = PostSceneStyle{}.computePointNormals;
    obj[QStringLiteral("splitSharpEdges")] = PostSceneStyle{}.splitSharpEdges;
    obj[QStringLiteral("normalsFeatureAngle")] = PostSceneStyle{}.normalsFeatureAngle;
    obj[QStringLiteral("scalarBarVisible")] = bar.visible;
    obj[QStringLiteral("scalarBarReverseColors")] = bar.reverseColors;
    obj[QStringLiteral("scalarBarColorMapPreset")] = bar.colorMapPreset;
    obj[QStringLiteral("scalarBarCustomTitle")] = bar.customTitle;
    obj[QStringLiteral("scalarBarTitleFont")] = bar.titleFont;
    obj[QStringLiteral("scalarBarLabelFont")] = bar.labelFont;
    obj[QStringLiteral("scalarBarPrecision")] = bar.precision;
    obj[QStringLiteral("scalarBarTickCount")] = bar.tickCount;
    obj[QStringLiteral("scalarBarTickMode")] = bar.tickMode;
    obj[QStringLiteral("scalarBarTickStep")] = bar.tickStep;
    obj[QStringLiteral("scalarBarWidth")] = bar.widthPercent;
    obj[QStringLiteral("scalarBarHeight")] = bar.heightPercent;
    obj[QStringLiteral("scalarBarHasPosition")] = bar.hasCustomPosition;
    obj[QStringLiteral("scalarBarPositionX")] = bar.positionX;
    obj[QStringLiteral("scalarBarPositionY")] = bar.positionY;
    obj[QStringLiteral("contourEnabled")] = contour.enabled;
    obj[QStringLiteral("contourDisplayMode")] = contour.displayMode;
    obj[QStringLiteral("contourMonochrome")] = (contour.displayMode == 2 || contour.monochrome);
    obj[QStringLiteral("contourLevels")] = contour.levels;
    obj[QStringLiteral("contourLabels")] = contour.labels;
    obj[QStringLiteral("contourLabelFont")] = contour.labelFont;
    obj[QStringLiteral("contourLineWidth")] = contour.lineWidth;
    QJsonObject fieldDisplay;
    const auto& displayStyles = postFieldDisplayStyles();
    for (auto it = displayStyles.constBegin(); it != displayStyles.constEnd(); ++it)
    {
        QJsonObject display;
        display[QStringLiteral("zeroDisplayMode")] = it.value().zeroDisplayMode;
        display[QStringLiteral("velocityOverlay")] = it.value().velocityOverlay;
        display[QStringLiteral("thresholdEnabled")] = it.value().thresholdEnabled;
        display[QStringLiteral("threshold")] = it.value().threshold;
        display[QStringLiteral("belowTransparency")] = it.value().belowTransparency;
        fieldDisplay[it.key()] = display;
    }
    obj[QStringLiteral("fieldDisplay")] = fieldDisplay;

    QJsonObject ranges;
    const auto& rangeStyles = postFieldRangeStyles();
    for (auto it = rangeStyles.constBegin(); it != rangeStyles.constEnd(); ++it)
    {
        QJsonObject range;
        range[QStringLiteral("automatic")] = it.value().automatic;
        range[QStringLiteral("initialized")] = it.value().initialized;
        range[QStringLiteral("minimum")] = it.value().minimum;
        range[QStringLiteral("maximum")] = it.value().maximum;
        ranges[it.key()] = range;
    }
    obj[QStringLiteral("fieldRanges")] = ranges;
    return obj;
}

inline void loadPostDisplaySettings(const QJsonObject& obj)
{
    PostScalarBarStyle& bar = postScalarBarStyle();
    PostContourStyle& contour = postContourStyle();
    PostSceneStyle& scene = postSceneStyle();
    scene.visible = obj.value(QStringLiteral("postVisible")).toBool(scene.visible);
    scene.followMeshFilter = obj.value(QStringLiteral("followMeshFilter")).toBool(scene.followMeshFilter);
    scene.showContextOutline = obj.value(QStringLiteral("showContextOutline")).toBool(scene.showContextOutline);
    scene.showContextLines = obj.value(QStringLiteral("showContextLines")).toBool(false);
    scene.showExtrema = obj.value(QStringLiteral("postShowExtrema")).toBool(false);
    scene.hoverReadout = obj.value(QStringLiteral("postHoverReadout")).toBool(true);
    scene.representationMode = qBound(0, obj.value(QStringLiteral("representationMode")).toInt(scene.representationMode), 2);
    // These are application defaults, not project/user settings. Ignore older
    // projects that persisted the advanced controls while they were available.
    const PostSceneStyle defaults;
    scene.surfaceInterpolation=defaults.surfaceInterpolation;
    scene.interpolateScalarsBeforeMapping=defaults.interpolateScalarsBeforeMapping;
    scene.computePointNormals=defaults.computePointNormals;
    scene.splitSharpEdges=defaults.splitSharpEdges;
    scene.normalsFeatureAngle=defaults.normalsFeatureAngle;
    const double edgeWidth=obj.value(QStringLiteral("meshEdgeWidth")).toDouble(1.0);
    const double edgeOpacity=obj.value(QStringLiteral("meshEdgeOpacity")).toDouble(1.0);
    scene.meshEdgeWidth=std::isfinite(edgeWidth)?qBound(1.0,edgeWidth,5.0):1.0;
    scene.meshEdgeOpacity=std::isfinite(edgeOpacity)?qBound(0.0,edgeOpacity,1.0):1.0;
    bar.visible = obj.value(QStringLiteral("scalarBarVisible")).toBool(bar.visible);
    bar.reverseColors = obj.value(QStringLiteral("scalarBarReverseColors")).toBool(bar.reverseColors);
    bar.colorMapPreset = qBound(0, obj.value(QStringLiteral("scalarBarColorMapPreset")).toInt(0), 3);
    bar.customTitle = obj.value(QStringLiteral("scalarBarCustomTitle")).toString(bar.customTitle);
    bar.titleFont = qBound(8, obj.value(QStringLiteral("scalarBarTitleFont")).toInt(bar.titleFont), 36);
    bar.labelFont = qBound(8, obj.value(QStringLiteral("scalarBarLabelFont")).toInt(bar.labelFont), 32);
    bar.precision = qBound(1, obj.value(QStringLiteral("scalarBarPrecision")).toInt(bar.precision), 10);
    bar.tickCount = qBound(2, obj.value(QStringLiteral("scalarBarTickCount")).toInt(bar.tickCount), 64);
    bar.tickMode = qBound(0, obj.value(QStringLiteral("scalarBarTickMode")).toInt(bar.tickMode), 2);
    const double savedTickStep = obj.value(QStringLiteral("scalarBarTickStep")).toDouble(bar.tickStep);
    bar.tickStep = std::isfinite(savedTickStep) && savedTickStep > 0.0 ? savedTickStep : 1.0;
    bar.widthPercent = qBound(5, obj.value(QStringLiteral("scalarBarWidth")).toInt(bar.widthPercent), 25);
    bar.heightPercent = qBound(25, obj.value(QStringLiteral("scalarBarHeight")).toInt(bar.heightPercent), 90);
    bar.hasCustomPosition = obj.value(QStringLiteral("scalarBarHasPosition")).toBool(bar.hasCustomPosition);
    bar.positionX = obj.value(QStringLiteral("scalarBarPositionX")).toDouble(bar.positionX);
    bar.positionY = obj.value(QStringLiteral("scalarBarPositionY")).toDouble(bar.positionY);
    contour.enabled = obj.value(QStringLiteral("contourEnabled")).toBool(contour.enabled);
    const bool legacyMono = obj.value(QStringLiteral("contourMonochrome")).toBool(contour.monochrome);
    const int savedMode = obj.contains(QStringLiteral("contourDisplayMode"))
                              ? obj.value(QStringLiteral("contourDisplayMode")).toInt(legacyMono ? 2 : 0)
                              : (legacyMono ? 2 : 0);
    setPostContourDisplayMode(savedMode);
    contour.levels = qBound(2, obj.value(QStringLiteral("contourLevels")).toInt(contour.levels), 30);
    contour.labels = obj.value(QStringLiteral("contourLabels")).toBool(contour.labels);
    contour.labelFont = qBound(8, obj.value(QStringLiteral("contourLabelFont")).toInt(contour.labelFont), 28);
    const double savedContourWidth = obj.value(QStringLiteral("contourLineWidth")).toDouble(1.5);
    contour.lineWidth = std::isfinite(savedContourWidth) ? qBound(0.5, savedContourWidth, 4.0) : 1.5;
    postFieldDisplayStyles().clear();
    const QJsonObject fieldDisplay = obj.value(QStringLiteral("fieldDisplay")).toObject();
    for (auto it = fieldDisplay.constBegin(); it != fieldDisplay.constEnd(); ++it)
    {
        PostFieldDisplayStyle style;
        const auto display = it.value().toObject();
        if (postIsVelocityField(it.key()))
        {
            style.zeroDisplayMode = display.value(QStringLiteral("zeroDisplayMode")).toInt() == 2 ? 2 : 0;
            style.velocityOverlay = display.value(QStringLiteral("velocityOverlay")).toBool();
        }
        style.thresholdEnabled = display.value(QStringLiteral("thresholdEnabled")).toBool(false);
        style.threshold = display.value(QStringLiteral("threshold")).toDouble(0.0);
        if (!std::isfinite(style.threshold)) style.thresholdEnabled = false;
        style.belowTransparency = qBound(0, display.value(QStringLiteral("belowTransparency")).toInt(80), 100);
        postFieldDisplayStyles().insert(it.key(), style);
    }

    postFieldRangeStyles().clear();
    const QJsonObject ranges = obj.value(QStringLiteral("fieldRanges")).toObject();
    for (auto it = ranges.constBegin(); it != ranges.constEnd(); ++it)
    {
        const QJsonObject range = it.value().toObject();
        PostFieldRangeStyle style;
        style.automatic = range.value(QStringLiteral("automatic")).toBool(true);
        style.initialized = range.value(QStringLiteral("initialized")).toBool(false);
        style.minimum = range.value(QStringLiteral("minimum")).toDouble(0.0);
        style.maximum = range.value(QStringLiteral("maximum")).toDouble(1.0);
        if (style.maximum <= style.minimum)
            style.automatic = true;
        postFieldRangeStyles().insert(it.key(), style);
    }
}

inline QSet<int> postIntSetFromString(const QString& text)
{
    QSet<int> values;
    const QStringList parts = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& part : parts)
    {
        bool ok = false;
        const int value = part.trimmed().toInt(&ok);
        if (ok)
            values.insert(value);
    }
    return values;
}

inline QString postResultFilterKey(const QString& category)
{
    if (category == QStringLiteral("MATYPE"))
        return QStringLiteral("post.result.filter.matype.checked");
    if (category == QStringLiteral("LAYER"))
        return QStringLiteral("post.result.filter.layer.checked");
    return QString();
}

inline QSet<int> postMeshCheckedValues(const QString& category)
{
    const QString key = postResultFilterKey(category);
    return key.isEmpty() ? QSet<int>{}
                         : postIntSetFromString(PublicVariables::instance().get(key).toString());
}

inline bool postMeshFilterIsCustom()
{
    if (!PublicVariables::instance()
             .get(QStringLiteral("post.result.filter.custom"))
             .toBool())
        return false;

    const QString storedProject = PublicVariables::instance()
                                      .get(QStringLiteral("post.result.filter.project"))
                                      .toString()
                                      .trimmed();
    const QString currentProject = PublicVariables::instance()
                                       .get(PublicConstants::kProjectDirectoryKey)
                                       .toString()
                                       .trimmed();
    if (storedProject.isEmpty() || currentProject.isEmpty())
        return false;
    return storedProject == currentProject;
}

inline QVariantMap postCellValueCounts(vtkDataArray* array)
{
    QMap<int, int> counts;
    if (array)
    {
        for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i)
        {
            const int value = static_cast<int>(std::llround(array->GetTuple1(i)));
            counts[value] = counts.value(value) + 1;
        }
    }

    QVariantMap values;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
        values.insert(QString::number(it.key()), it.value());
    return values;
}

inline QSet<int> postIntSetFromCountMap(const QVariantMap& counts)
{
    QSet<int> values;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
    {
        bool ok = false;
        const int value = it.key().toInt(&ok);
        if (ok)
            values.insert(value);
    }
    return values;
}

inline QString postResultFilterIntSetText(const QSet<int>& values)
{
    QList<int> ordered = values.values();
    std::sort(ordered.begin(), ordered.end());
    QStringList parts;
    parts.reserve(ordered.size());
    for (int value : ordered)
        parts.push_back(QString::number(value));
    return parts.join(QLatin1Char(','));
}

inline void postPublishResultFilterSource(vtkUnstructuredGrid* source)
{
    if (!source || !source->GetCellData())
        return;

    vtkDataArray* matype = source->GetCellData()->GetArray("MATYPE");
    vtkDataArray* layer = source->GetCellData()->GetArray("LAYER");
    if (!matype && !layer)
        return;

    const QString project = PublicVariables::instance()
                                .get(PublicConstants::kProjectDirectoryKey)
                                .toString()
                                .trimmed();
    const QString storedProject = PublicVariables::instance()
                                      .get(QStringLiteral("post.result.filter.project"))
                                      .toString()
                                      .trimmed();
    const bool sameProject = !project.isEmpty() && project == storedProject;
    const bool custom = sameProject &&
                        PublicVariables::instance()
                            .get(QStringLiteral("post.result.filter.custom"))
                            .toBool();

    struct PublishedFilterSourceCache
    {
        vtkWeakPointer<vtkUnstructuredGrid> grid;
        vtkMTimeType mtime{0};
        QString project;
        bool custom{false};
    };
    static PublishedFilterSourceCache lastPublished;
    if (lastPublished.grid.GetPointer() == source &&
        lastPublished.mtime == source->GetMTime() &&
        lastPublished.project == project &&
        lastPublished.custom == custom)
    {
        return;
    }

    const QVariantMap matypeCounts = postCellValueCounts(matype);
    const QVariantMap layerCounts = postCellValueCounts(layer);
    const QSet<int> allMatypes = postIntSetFromCountMap(matypeCounts);
    const QSet<int> allLayers = postIntSetFromCountMap(layerCounts);

    QSet<int> checkedMatypes =
        postIntSetFromString(PublicVariables::instance()
                                 .get(QStringLiteral("post.result.filter.matype.checked"))
                                 .toString());
    QSet<int> checkedLayers =
        postIntSetFromString(PublicVariables::instance()
                                 .get(QStringLiteral("post.result.filter.layer.checked"))
                                 .toString());

    if (!custom)
    {
        checkedMatypes = allMatypes;
        checkedLayers = allLayers;
    }
    else
    {
        checkedMatypes.intersect(allMatypes);
        checkedLayers.intersect(allLayers);
    }

    const QString sourceSignature =
        QStringLiteral("%1|C=%2|M=%3|L=%4")
            .arg(project)
            .arg(source->GetNumberOfCells())
            .arg(postResultFilterIntSetText(allMatypes))
            .arg(postResultFilterIntSetText(allLayers));
    const QString previousSignature =
        PublicVariables::instance()
            .get(QStringLiteral("post.result.filter.source.signature"))
            .toString();

    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.matype.counts"), matypeCounts,
        QStringLiteral("project_dir"));
    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.layer.counts"), layerCounts,
        QStringLiteral("project_dir"));
    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.matype.checked"),
        postResultFilterIntSetText(checkedMatypes), QStringLiteral("project_dir"));
    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.layer.checked"),
        postResultFilterIntSetText(checkedLayers), QStringLiteral("project_dir"));
    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.custom"), custom,
        QStringLiteral("project_dir"));
    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.project"), project,
        QStringLiteral("project_dir"));
    PublicVariables::instance().set(
        QStringLiteral("post.result.filter.source.signature"), sourceSignature,
        QStringLiteral("project_dir"));

    lastPublished.grid = source;
    lastPublished.mtime = source->GetMTime();
    lastPublished.project = project;
    lastPublished.custom = custom;

    if (previousSignature != sourceSignature)
    {
        QVariantMap event;
        event.insert(QStringLiteral("matypeCounts"), matypeCounts);
        event.insert(QStringLiteral("layerCounts"), layerCounts);
        EventManager::instance().sendEvent(postResultFilterSourceChangedEvent(), event);
    }
}

inline QSet<int> postUniqueCellValues(vtkDataArray* array)
{
    QSet<int> values;
    if (!array)
        return values;
    for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i)
        values.insert(static_cast<int>(array->GetTuple1(i)));
    return values;
}

inline vtkSmartPointer<vtkUnstructuredGrid> postShallowGrid(vtkUnstructuredGrid* source)
{
    auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
    if (source)
        result->ShallowCopy(source);
    return result;
}

inline QString postSortedIntSetText(const QSet<int>& values)
{
    QList<int> ordered = values.values();
    std::sort(ordered.begin(), ordered.end());
    QStringList parts;
    parts.reserve(ordered.size());
    for (int value : ordered)
        parts.push_back(QString::number(value));
    return parts.join(QLatin1Char(','));
}

inline QString postMeshFilterSignature()
{
    // 后处理只跟随工程域筛选：材料 + 分层。
    // KETYPE/TOPOLOGY_TYPE 属于网格检查维度，不参与结果显示联动。
    const QString project = PublicVariables::instance()
                                .get(PublicConstants::kProjectDirectoryKey)
                                .toString()
                                .trimmed();
    return QStringLiteral("%1|M=%2|L=%3")
        .arg(project)
        .arg(postSortedIntSetText(postMeshCheckedValues(QStringLiteral("MATYPE"))))
        .arg(postSortedIntSetText(postMeshCheckedValues(QStringLiteral("LAYER"))));
}

struct PostFilteredResultCacheEntry
{
    vtkWeakPointer<vtkUnstructuredGrid> sourceGrid;
    vtkMTimeType sourceMTime{0};
    QString filterSignature;
    vtkSmartPointer<vtkUnstructuredGrid> output;
    PostMeshFilterReport report;
    quint64 accessSerial{0};
};

inline QVector<PostFilteredResultCacheEntry>& postFilteredResultCache()
{
    static QVector<PostFilteredResultCacheEntry> cache;
    return cache;
}

inline quint64& postFilteredResultCacheSerial()
{
    static quint64 serial = 0;
    return serial;
}

inline vtkSmartPointer<vtkUnstructuredGrid> postCachedFilteredResult(
    vtkUnstructuredGrid* source, const QString& signature,
    PostMeshFilterReport& report, bool readOnly = false)
{
    auto& cache = postFilteredResultCache();
    for (int i = cache.size() - 1; i >= 0; --i)
    {
        if (!cache[i].sourceGrid.GetPointer())
            cache.removeAt(i);
    }

    const vtkMTimeType sourceMTime = source ? source->GetMTime() : 0;
    for (PostFilteredResultCacheEntry& entry : cache)
    {
        if (entry.sourceGrid.GetPointer() == source &&
            entry.sourceMTime == sourceMTime &&
            entry.filterSignature == signature && entry.output)
        {
            entry.accessSerial = ++postFilteredResultCacheSerial();
            report = entry.report;
            return readOnly ? entry.output : postShallowGrid(entry.output);
        }
    }
    return {};
}

inline void postStoreFilteredResult(vtkUnstructuredGrid* source,
                                    const QString& signature,
                                    vtkUnstructuredGrid* output,
                                    const PostMeshFilterReport& report)
{
    if (!source || !output || signature.isEmpty())
        return;

    PostFilteredResultCacheEntry entry;
    entry.sourceGrid = source;
    entry.sourceMTime = source->GetMTime();
    entry.filterSignature = signature;
    entry.output = vtkSmartPointer<vtkUnstructuredGrid>::New();
    entry.output->ShallowCopy(output);
    entry.report = report;
    entry.accessSerial = ++postFilteredResultCacheSerial();

    auto& cache = postFilteredResultCache();
    cache.push_back(entry);
    constexpr int maxCacheEntries = 6;
    while (cache.size() > maxCacheEntries)
    {
        int oldestIndex = 0;
        for (int i = 1; i < cache.size(); ++i)
            if (cache[i].accessSerial < cache[oldestIndex].accessSerial)
                oldestIndex = i;
        cache.removeAt(oldestIndex);
    }
}

inline vtkSmartPointer<vtkUnstructuredGrid> postFilteredResultGrid(
    vtkUnstructuredGrid* source, bool readOnly = false)
{
    PostMeshFilterReport report;
    report.requested = postSceneStyle().followMeshFilter;
    report.customFilter = false;
    report.inputCells = source ? source->GetNumberOfCells() : 0;
    report.outputCells = report.inputCells;

    if (!source)
    {
        postMeshFilterReport() = report;
        return {};
    }

    // 结果文件本身就是后处理筛选的权威数据源。
    // PostResultGenerator 在生成 VTU 时已经把 MATYPE/LAYER/elem_id 写入 CellData，
    // 退化单元拆分/规范化也会同步复制 CellData，因此不需要、也不应该再映射回 Mesh。
    postPublishResultFilterSource(source);

    auto passthrough = [source, readOnly]() -> vtkSmartPointer<vtkUnstructuredGrid>
    {
        return readOnly ? vtkSmartPointer<vtkUnstructuredGrid>(source)
                        : postShallowGrid(source);
    };

    if (!report.requested || !postMeshFilterIsCustom())
    {
        postMeshFilterReport() = report;
        return passthrough();
    }

    vtkDataArray* matype =
        source->GetCellData() ? source->GetCellData()->GetArray("MATYPE") : nullptr;
    vtkDataArray* layer =
        source->GetCellData() ? source->GetCellData()->GetArray("LAYER") : nullptr;

    const bool hasMatype =
        matype && matype->GetNumberOfTuples() >= source->GetNumberOfCells();
    const bool hasLayer =
        layer && layer->GetNumberOfTuples() >= source->GetNumberOfCells();

    if (!hasMatype && !hasLayer)
    {
        report.applied = false;
        report.fullyResolved = false;
        report.message = QStringLiteral("当前结果文件没有材料/分层分组信息");
        postMeshFilterReport() = report;
        return passthrough();
    }

    const QSet<int> allMatypes = hasMatype ? postUniqueCellValues(matype) : QSet<int>{};
    const QSet<int> allLayers = hasLayer ? postUniqueCellValues(layer) : QSet<int>{};
    const QSet<int> checkedMatypes =
        hasMatype ? postMeshCheckedValues(QStringLiteral("MATYPE")) : allMatypes;
    const QSet<int> checkedLayers =
        hasLayer ? postMeshCheckedValues(QStringLiteral("LAYER")) : allLayers;

    const bool matypeRestricted = hasMatype && checkedMatypes != allMatypes;
    const bool layerRestricted = hasLayer && checkedLayers != allLayers;
    report.customFilter = matypeRestricted || layerRestricted;

    if (!report.customFilter)
    {
        report.applied = true;
        postMeshFilterReport() = report;
        return passthrough();
    }

    const QString filterSignature = postMeshFilterSignature();
    PostMeshFilterReport cachedReport;
    if (auto cached =
            postCachedFilteredResult(source, filterSignature, cachedReport, readOnly))
    {
        postMeshFilterReport() = cachedReport;
        return cached;
    }

    auto ids = vtkSmartPointer<vtkIdList>::New();
    ids->Allocate(source->GetNumberOfCells());

    for (vtkIdType cellId = 0; cellId < source->GetNumberOfCells(); ++cellId)
    {
        if (matypeRestricted)
        {
            const int value =
                static_cast<int>(std::llround(matype->GetTuple1(cellId)));
            if (!checkedMatypes.contains(value))
                continue;
        }

        if (layerRestricted)
        {
            const int value =
                static_cast<int>(std::llround(layer->GetTuple1(cellId)));
            if (!checkedLayers.contains(value))
                continue;
        }

        ids->InsertNextId(cellId);
    }

    auto extractor = vtkSmartPointer<vtkExtractCells>::New();
    extractor->SetInputData(source);
    extractor->SetCellList(ids);
    extractor->Update();

    auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
    if (extractor->GetOutput())
        result->ShallowCopy(extractor->GetOutput());

    report.applied = true;
    report.fullyResolved = true;
    report.outputCells = result->GetNumberOfCells();
    if (report.outputCells <= 0)
        report.message = QStringLiteral("当前材料/分层筛选下没有可显示的结果");

    qInfo() << "[PostFilter] result MATYPE/LAYER"
            << "input=" << report.inputCells
            << "output=" << report.outputCells
            << "matype=" << postSortedIntSetText(checkedMatypes)
            << "layer=" << postSortedIntSetText(checkedLayers);

    postStoreFilteredResult(source, filterSignature, result, report);
    postMeshFilterReport() = report;
    return result;
}

inline vtkSmartPointer<vtkUnstructuredGrid> postApplyZeroHideFilter(
    vtkUnstructuredGrid* source, const QString& fieldName, bool readOnly = false)
{
    auto passthrough = [source, readOnly]() -> vtkSmartPointer<vtkUnstructuredGrid>
    {
        return readOnly ? vtkSmartPointer<vtkUnstructuredGrid>(source)
                        : postShallowGrid(source);
    };
    if (!source || fieldName.isEmpty() ||
        postFieldDisplayStyle(fieldName).zeroDisplayMode != 2)
        return passthrough();

    const QByteArray encoded = fieldName.toUtf8();
    vtkDataArray* cellArray = source->GetCellData()
                                  ? source->GetCellData()->GetArray(encoded.constData())
                                  : nullptr;
    vtkDataArray* pointArray = source->GetPointData()
                                   ? source->GetPointData()->GetArray(encoded.constData())
                                   : nullptr;
    if ((!cellArray || cellArray->GetNumberOfTuples() < source->GetNumberOfCells()) &&
        (!pointArray || pointArray->GetNumberOfTuples() < source->GetNumberOfPoints()))
        return passthrough();

    double range[2]{0.0, 0.0};
    if (cellArray)
        cellArray->GetRange(range);
    else
        pointArray->GetRange(range);
    const double tolerance = postIsVelocityField(fieldName) ? 0.0 :
        std::max({std::abs(range[0]), std::abs(range[1]), 1.0}) * 1.0e-12;

    auto ids = vtkSmartPointer<vtkIdList>::New();
    ids->Allocate(source->GetNumberOfCells());
    for (vtkIdType cellId = 0; cellId < source->GetNumberOfCells(); ++cellId)
    {
        bool keep = false;
        if (cellArray && cellId < cellArray->GetNumberOfTuples())
        {
            keep = std::abs(cellArray->GetTuple1(cellId)) > tolerance;
        }
        else if (pointArray)
        {
            vtkIdType npts = 0;
            const vtkIdType* pointIds = nullptr;
            source->GetCellPoints(cellId, npts, pointIds);
            if (pointIds && npts > 0)
            {
                for (vtkIdType i = 0; i < npts; ++i)
                {
                    const vtkIdType pointId = pointIds[i];
                    if (pointId >= 0 && pointId < pointArray->GetNumberOfTuples() &&
                        std::abs(pointArray->GetTuple1(pointId)) > tolerance)
                    {
                        keep = true;
                        break;
                    }
                }
            }
        }
        if (keep)
            ids->InsertNextId(cellId);
    }

    auto extractor = vtkSmartPointer<vtkExtractCells>::New();
    extractor->SetInputData(source);
    extractor->SetCellList(ids);
    extractor->Update();

    auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
    if (extractor->GetOutput())
        result->ShallowCopy(extractor->GetOutput());
    return result;
}

inline void applyStandardPostLookupTable(vtkLookupTable* lut, double minV, double maxV)
{
    if (!lut)
        return;

    if (!std::isfinite(minV) || !std::isfinite(maxV))
    {
        minV = 0.0;
        maxV = 1.0;
    }
    if (maxV < minV)
        std::swap(minV, maxV);
    if (std::abs(maxV - minV) < 1.0e-14)
    {
        const double delta = std::max(std::abs(minV) * 1.0e-6, 1.0e-9);
        minV -= delta;
        maxV += delta;
    }

    struct ColorStop
    {
        double t;
        double r;
        double g;
        double b;
    };
    static constexpr ColorStop kRainbowStops[] = {
        {0.00, 0.10, 0.20, 0.72},
        {0.16, 0.05, 0.43, 0.92},
        {0.32, 0.00, 0.72, 0.88},
        {0.48, 0.13, 0.78, 0.55},
        {0.64, 0.72, 0.84, 0.22},
        {0.80, 0.98, 0.65, 0.12},
        {0.92, 0.94, 0.28, 0.10},
        {1.00, 0.72, 0.04, 0.08},
    };
    static constexpr ColorStop kCoolWarmStops[] = {
        {0.00, 0.23, 0.30, 0.75},
        {0.25, 0.48, 0.62, 0.94},
        {0.50, 0.92, 0.93, 0.94},
        {0.75, 0.93, 0.52, 0.40},
        {1.00, 0.71, 0.02, 0.15},
    };
    static constexpr ColorStop kViridisStops[] = {
        {0.00, 0.27, 0.01, 0.33},
        {0.25, 0.23, 0.32, 0.55},
        {0.50, 0.13, 0.57, 0.55},
        {0.75, 0.37, 0.79, 0.38},
        {1.00, 0.99, 0.91, 0.15},
    };
    static constexpr ColorStop kGrayscaleStops[] = {
        {0.00, 0.12, 0.13, 0.15},
        {0.50, 0.54, 0.56, 0.58},
        {1.00, 0.95, 0.96, 0.97},
    };

    const ColorStop* stops = kRainbowStops;
    int stopCount = int(sizeof(kRainbowStops) / sizeof(kRainbowStops[0]));
    switch (qBound(0, postScalarBarStyle().colorMapPreset, 3))
    {
    case 1:
        stops = kCoolWarmStops;
        stopCount = int(sizeof(kCoolWarmStops) / sizeof(kCoolWarmStops[0]));
        break;
    case 2:
        stops = kViridisStops;
        stopCount = int(sizeof(kViridisStops) / sizeof(kViridisStops[0]));
        break;
    case 3:
        stops = kGrayscaleStops;
        stopCount = int(sizeof(kGrayscaleStops) / sizeof(kGrayscaleStops[0]));
        break;
    default:
        break;
    }

    constexpr int tableSize = 512;
    lut->SetNumberOfTableValues(tableSize);
    lut->SetTableRange(minV, maxV);
    const bool banded = postContourIsBanded();
    const QVector<double> bandEdges =
        banded ? computePostContourLevels(minV, maxV, postContourStyle().levels) : QVector<double>{};
    const int bandCount = bandEdges.size() + 1;
    for (int i = 0; i < tableSize; ++i)
    {
        double tableT = double(i) / double(tableSize - 1);
        if (banded && !bandEdges.isEmpty())
        {
            const double val = minV + (maxV - minV) * (double(i) + 0.5) / double(tableSize);
            int band = 0;
            while (band < bandEdges.size() && val >= bandEdges.at(band))
                ++band;
            tableT = bandCount > 1 ? double(band) / double(bandCount - 1) : 0.5;
        }
        const double t = postScalarBarStyle().reverseColors ? 1.0 - tableT : tableT;
        int hi = 1;
        while (hi < stopCount && t > stops[hi].t)
            ++hi;
        hi = std::min(hi, stopCount - 1);
        const int lo = std::max(0, hi - 1);
        const double span = std::max(stops[hi].t - stops[lo].t, 1.0e-12);
        const double u = std::clamp((t - stops[lo].t) / span, 0.0, 1.0);
        lut->SetTableValue(
            i,
            stops[lo].r + (stops[hi].r - stops[lo].r) * u,
            stops[lo].g + (stops[hi].g - stops[lo].g) * u,
            stops[lo].b + (stops[hi].b - stops[lo].b) * u,
            1.0);
    }
    lut->SetNanColor(0.55, 0.55, 0.55, 1.0);
    lut->Build();
}

inline void applyPostZeroDisplayToLookupTable(vtkLookupTable* lut,
                                              const QString& fieldName,
                                              double minV, double maxV)
{
    if (!lut || fieldName.isEmpty())
        return;
    const int zeroMode = postFieldDisplayStyle(fieldName).zeroDisplayMode;
    if (zeroMode <= 0 || minV > 0.0 || maxV < 0.0)
        return;

    const vtkIdType count = lut->GetNumberOfTableValues();
    if (count <= 0)
        return;
    if (!(maxV > minV))
    {
        if (std::abs(minV) <= 1.0e-14 && std::abs(maxV) <= 1.0e-14)
        {
            for (vtkIdType i = 0; i < count; ++i)
            {
                double rgba[4]{0.0, 0.0, 0.0, 1.0};
                lut->GetTableValue(i, rgba);
                lut->SetTableValue(i, rgba[0], rgba[1], rgba[2], 0.0);
            }
            lut->Build();
        }
        return;
    }
    const double t = std::clamp((0.0 - minV) / (maxV - minV), 0.0, 1.0);
    const vtkIdType index = static_cast<vtkIdType>(std::llround(t * double(count - 1)));
    double rgba[4]{0.0, 0.0, 0.0, 1.0};
    lut->GetTableValue(index, rgba);
    lut->SetTableValue(index, rgba[0], rgba[1], rgba[2], 0.0);
    lut->Build();
}

inline void applyPostFieldLookupTable(vtkLookupTable* lut, const QString& fieldName,
                                      double minV, double maxV)
{
    if (!lut)
        return;

    if (postIsFailureTypeField(fieldName))
    {
        // 破坏类型属于离散结果，只允许三种颜色：0未破坏、1剪切破坏、2拉伸破坏。
        lut->SetNumberOfTableValues(3);
        lut->SetTableRange(-0.5, 2.5);
        lut->SetTableValue(0, 0.78, 0.78, 0.78, 1.0);
        lut->SetTableValue(1, 0.96, 0.58, 0.10, 1.0);
        lut->SetTableValue(2, 0.86, 0.12, 0.12, 1.0);
        lut->SetNanColor(0.55, 0.55, 0.55, 1.0);
        if (postFieldDisplayStyle(fieldName).zeroDisplayMode == 2)
            lut->SetTableValue(0, 0.78, 0.78, 0.78, 0.0);
        lut->Build();
        return;
    }

    applyStandardPostLookupTable(lut, minV, maxV);
}

inline QString resolvedPostScalarBarTitle(const QString& automaticTitle)
{
    const QString custom = postScalarBarStyle().customTitle.trimmed();
    return custom.isEmpty() ? automaticTitle : custom;
}

inline bool postActorSupportsRepresentationControl(const QString& id)
{
    const QString lower = id.toLower();
    // 线/文字/矢量符号本身不是结果实体，不跟随“表面/线框”切换。
    return !lower.contains(QStringLiteral("contour")) &&
           !lower.contains(QStringLiteral("label")) &&
           !lower.contains(QStringLiteral("vector")) &&
           !lower.contains(QStringLiteral("glyph")) &&
           !lower.contains(QStringLiteral("probe")) &&
           !lower.contains(QStringLiteral("extrema")) &&
           !lower.contains(QStringLiteral("mesh-edges")) &&
           !lower.contains(QStringLiteral("context-model")) &&
           !lower.contains(QStringLiteral("outline"));
}

inline void applyPostActorRepresentation(vtkActor* actor)
{
    if (!actor || !actor->GetProperty())
        return;

    vtkProperty* property = actor->GetProperty();
    switch (qBound(0, postSceneStyle().representationMode, 2))
    {
    case 1:
        property->SetRepresentationToSurface();
        property->SetEdgeVisibility(postSceneStyle().meshEdgeOpacity>=1.0);
        property->SetEdgeColor(0.0,0.0,0.0);
        property->SetLineWidth(postSceneStyle().meshEdgeWidth);
        break;
    case 2:
        property->SetRepresentationToWireframe();
        property->EdgeVisibilityOff();
        property->SetLineWidth(postSceneStyle().meshEdgeWidth);
        break;
    default:
        property->SetRepresentationToSurface();
        property->EdgeVisibilityOff();
        break;
    }
}

inline void applyPostSceneRepresentation(VisualWidgetService* service, bool renderNow = true)
{
    if (!service)
        return;
    PostMeshEdges::prune(service);
    for (const QString& id : service->allIds())
    {
        if (!isPostRegistryPropId(id) || !postActorSupportsRepresentationControl(id))
            continue;
        if (auto* actor = vtkActor::SafeDownCast(service->getProp(id))) {
            applyPostActorRepresentation(actor);
            const auto& style=postSceneStyle();
            PostMeshEdges::update(service,id,actor,style.representationMode==1 && style.meshEdgeOpacity>0 && style.meshEdgeOpacity<1,
                                  style.meshEdgeOpacity,style.meshEdgeWidth);
        }
    }
    if (renderNow)
        service->render();
}

// A readable initial step for "fixed step" when a new field is many orders
// of magnitude smaller than the previous one (e.g. velocity in mm/s).
inline double suggestedPostScalarTickStep(double lo, double hi, int desiredTicks)
{
    if (!std::isfinite(lo) || !std::isfinite(hi) || hi <= lo)
        return 1.0;
    const double raw = (hi - lo) / double(std::max(1, desiredTicks - 1));
    if (!(raw > 0.0) || !std::isfinite(raw))
        return 1.0;
    const double decade = std::pow(10.0, std::floor(std::log10(raw)));
    const double ratio = raw / decade;
    const double unit = ratio <= 1.0 ? 1.0 : (ratio <= 2.0 ? 2.0 : (ratio <= 5.0 ? 5.0 : 10.0));
    return unit * decade;
}

inline void applyStandardPostScalarBar(vtkScalarBarActor* scalarBar)
{
    if (!scalarBar)
        return;

    const PostScalarBarStyle& style = postScalarBarStyle();
    const double width = style.widthPercent / 100.0;
    const double height = style.heightPercent / 100.0;
    const double defaultX = qBound(0.0, 0.965 - width, 1.0 - width);
    const double defaultY = qBound(0.0, 0.5 - height * 0.5, 1.0 - height);
    const double x = style.hasCustomPosition
                         ? qBound(0.0, style.positionX, 1.0 - width)
                         : defaultX;
    const double y = style.hasCustomPosition
                         ? qBound(0.0, style.positionY, 1.0 - height)
                         : defaultY;

    scalarBar->SetOrientationToVertical();
    scalarBar->UnconstrainedFontSizeOn();
    scalarBar->SetWidth(width);
    scalarBar->SetHeight(height);
    scalarBar->SetPosition(x, y);
    scalarBar->SetMaximumWidthInPixels(1000);
    scalarBar->SetMaximumHeightInPixels(2000);
    scalarBar->UseCustomLabelsOff();
    scalarBar->SetCustomLabels(nullptr);
    scalarBar->SetMaximumNumberOfColors(postContourIsBanded() ? 512 : 256);
    const bool failureType = postDisplayFieldContext().valid &&
                             postIsFailureTypeField(postDisplayFieldContext().fieldName);
    scalarBar->SetNumberOfLabels(failureType ? 3 : style.tickCount);
    // Failure types are discrete categories 0/1/2 and always keep exact labels.
    // For continuous fields, vtkScalarBarActor supports explicit tick positions.
    if (failureType)
    {
        auto labels = vtkSmartPointer<vtkDoubleArray>::New();
        for (int i = 0; i <= 2; ++i)
            labels->InsertNextValue(static_cast<double>(i));
        scalarBar->SetCustomLabels(labels);
        scalarBar->UseCustomLabelsOn();
    }
    else if (postContourIsBanded() && style.tickMode == 0 && scalarBar->GetLookupTable())
    {
        // 离散色带模式下，自动刻度直接对齐每一条等值线分界值，实现“看色带即可精准读值”。
        const double* range = scalarBar->GetLookupTable()->GetRange();
        const double lo = range[0];
        const double hi = range[1];
        if (std::isfinite(lo) && std::isfinite(hi) && hi > lo)
        {
            const QVector<double> bandEdges =
                computePostContourLevels(lo, hi, postContourStyle().levels);
            if (!bandEdges.isEmpty() && bandEdges.size() <= 18)
            {
                const double step = bandEdges.size() >= 2
                                        ? std::abs(bandEdges[1] - bandEdges[0])
                                        : (hi - lo) * 0.5;
                auto labels = vtkSmartPointer<vtkDoubleArray>::New();
                if ((bandEdges.first() - lo) > step * 0.45)
                    labels->InsertNextValue(lo);
                for (double v : bandEdges)
                    labels->InsertNextValue(v);
                if ((hi - bandEdges.last()) > step * 0.45)
                    labels->InsertNextValue(hi);
                scalarBar->SetCustomLabels(labels);
                scalarBar->UseCustomLabelsOn();
            }
        }
    }
    else if (style.tickMode != 0 && scalarBar->GetLookupTable())
    {
        const double* range = scalarBar->GetLookupTable()->GetRange();
        const double lo = range[0];
        const double hi = range[1];
        if (std::isfinite(lo) && std::isfinite(hi) && hi > lo)
        {
            auto labels = vtkSmartPointer<vtkDoubleArray>::New();
            if (style.tickMode == 1)
            {
                const int count = qBound(2, style.tickCount, 64);
                for (int i = 0; i < count; ++i)
                    labels->InsertNextValue(i == count - 1 ? hi :
                                            lo + (hi - lo) * double(i) / double(count - 1));
            }
            else if (style.tickMode == 2 && style.tickStep > 0.0 &&
                     std::isfinite(style.tickStep))
            {
                // ScalarBar allows 64 labels. If there are more, use a whole
                // multiple of the user's step so the displayed labels stay regular.
                const double n = (hi - lo) / style.tickStep;
                const double stride = std::max(1.0, std::ceil(n / 62.0));
                const double effectiveStep = style.tickStep * stride;
                const double first = std::ceil((lo - effectiveStep * 1e-10) /
                                               effectiveStep) * effectiveStep;
                for (int i = 0; i < 64; ++i)
                {
                    const double v = first + effectiveStep * i;
                    if (!std::isfinite(v) || v > hi + effectiveStep * 1e-9)
                        break;
                    if (v >= lo - effectiveStep * 1e-9)
                        labels->InsertNextValue(std::abs(v) < effectiveStep * 1e-12 ? 0.0 : v);
                }
            }
            if (labels->GetNumberOfTuples() > 0)
            {
                scalarBar->SetCustomLabels(labels);
                scalarBar->UseCustomLabelsOn();
            }
        }
    }
    QByteArray labelFormat("%.0f");
    if (!failureType)
    {
        const int significantDigits = qBound(1, style.precision, 10);
        const double* limits = scalarBar->GetLookupTable() ? scalarBar->GetLookupTable()->GetRange() : nullptr;
        double labelStep = limits ? (limits[1]-limits[0]) / std::max(1, style.tickCount-1) : 1.0;
        if (scalarBar->GetUseCustomLabels() && scalarBar->GetCustomLabels())
        {
            auto* values = scalarBar->GetCustomLabels();
            for (vtkIdType i = 1; i < values->GetNumberOfTuples(); ++i)
            {
                const double gap = values->GetValue(i)-values->GetValue(i-1);
                if (gap > 0.0) labelStep = std::min(labelStep, gap);
            }
        }
        const int stepDecimals = std::isfinite(labelStep) && labelStep > 0.0
                                     ? std::max(0, int(std::ceil(-std::log10(labelStep)))) : 0;
        const double* range = scalarBar->GetLookupTable()
                                  ? scalarBar->GetLookupTable()->GetRange() : nullptr;
        const double magnitude = range ? std::max(std::abs(range[0]), std::abs(range[1])) : 0.0;
        // %g switches from fixed to e-notation at different powers for each tick.
        // Choose once per legend, so upper/lower/inner labels all look consistent.
        if (std::isfinite(magnitude) && magnitude > 0.0 &&
            (magnitude < 1.0e-3 || magnitude >= 1.0e5))
        {
            const int distinguishDigits = std::isfinite(labelStep) && labelStep > 0.0
                                              ? int(std::ceil(std::log10(magnitude / labelStep))) : 0;
            labelFormat = QStringLiteral("%.%1e").arg(qBound(0, std::max(significantDigits-1, distinguishDigits), 16)).toLatin1();
        }
        else if (std::isfinite(magnitude) && magnitude > 0.0)
        {
            const int integerDigits = std::max(1, static_cast<int>(std::floor(std::log10(magnitude))) + 1);
            const int decimalDigits = qBound(0, std::max(significantDigits - integerDigits, stepDecimals), 16);
            labelFormat = QStringLiteral("%.%1f").arg(decimalDigits).toLatin1();
        }
        else
        {
            labelFormat = QStringLiteral("%.%1f").arg(significantDigits).toLatin1();
        }
    }
    scalarBar->SetLabelFormat(labelFormat.constData());
    scalarBar->DrawBackgroundOff();
    scalarBar->DrawFrameOff();

    if (vtkTextProperty* title = scalarBar->GetTitleTextProperty())
    {
        title->SetFontSize(style.titleFont);
        title->SetColor(0.08, 0.08, 0.08);
        title->SetBold(1);
    }
    if (vtkTextProperty* label = scalarBar->GetLabelTextProperty())
    {
        label->SetFontSize(style.labelFont);
        label->SetColor(0.08, 0.08, 0.08);
        label->SetBold(0);
    }
    scalarBar->Modified();
}

inline void applyStandardPostScalarBar(VisualWidgetService* service, const QString& title)
{
    if (!service)
        return;
    vtkScalarBarActor* scalarBar = service->scalarBarActor();
    if (!scalarBar)
        return;
    applyStandardPostScalarBar(scalarBar);
    const QString resolvedTitle = resolvedPostScalarBarTitle(title);
    service->setScalarBarTitle(resolvedTitle, false);
    if (auto* lut = scalarBar->GetLookupTable())
    {
        const double* r = lut->GetRange();
        updatePostMonochromeTitleBadge(service, resolvedTitle, r[0], r[1]);
    }
    scalarBar->Modified();
}

inline bool editPostDisplaySettings(QWidget* parent, VisualWidgetService* service,
                                    bool supportsContours, bool supportsContourLabels = false,
                                    const QString& fieldName = QString(),
                                    double dataMin = 0.0, double dataMax = 1.0)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("显示设置"));
    dialog.setModal(true);

    auto* rootLayout = new QVBoxLayout(&dialog);

    QCheckBox* automaticRange = nullptr;
    QDoubleSpinBox* rangeMinSpin = nullptr;
    QDoubleSpinBox* rangeMaxSpin = nullptr;
    if (!fieldName.isEmpty() && dataMax > dataMin)
    {
        PostFieldRangeStyle& rangeStyle = postFieldRangeStyle(fieldName, dataMin, dataMax);
        auto* rangeGroup = new QGroupBox(QStringLiteral("显示范围"), &dialog);
        auto* rangeForm = new QFormLayout(rangeGroup);
        automaticRange = new QCheckBox(QStringLiteral("自动使用数据范围"), rangeGroup);
        automaticRange->setChecked(rangeStyle.automatic);
        rangeMinSpin = new CompactDoubleSpinBox(rangeGroup);
        rangeMaxSpin = new CompactDoubleSpinBox(rangeGroup);
        rangeMinSpin->setRange(-1.0e100, 1.0e100);
        rangeMaxSpin->setRange(-1.0e100, 1.0e100);
        rangeMinSpin->setDecimals(8);
        rangeMaxSpin->setDecimals(8);
        rangeMinSpin->setKeyboardTracking(false);
        rangeMaxSpin->setKeyboardTracking(false);
        rangeMinSpin->setValue(rangeStyle.initialized ? rangeStyle.minimum : dataMin);
        rangeMaxSpin->setValue(rangeStyle.initialized ? rangeStyle.maximum : dataMax);
        rangeMinSpin->setEnabled(!rangeStyle.automatic);
        rangeMaxSpin->setEnabled(!rangeStyle.automatic);
        QObject::connect(automaticRange, &QCheckBox::toggled, rangeMinSpin, &QWidget::setDisabled);
        QObject::connect(automaticRange, &QCheckBox::toggled, rangeMaxSpin, &QWidget::setDisabled);
        rangeForm->addRow(automaticRange);
        rangeForm->addRow(QStringLiteral("范围下限"), rangeMinSpin);
        rangeForm->addRow(QStringLiteral("范围上限"), rangeMaxSpin);
        rootLayout->addWidget(rangeGroup);
    }

    auto* scalarBarGroup = new QGroupBox(QStringLiteral("色标"), &dialog);
    auto* scalarBarForm = new QFormLayout(scalarBarGroup);
    PostScalarBarStyle& bar = postScalarBarStyle();

    auto makeSpin = [&dialog](int min, int max, int value) {
        auto* spin = new QSpinBox(&dialog);
        spin->setRange(min, max);
        spin->setValue(value);
        spin->setKeyboardTracking(false);
        return spin;
    };

    auto* reverseColors = new QCheckBox(QStringLiteral("反转颜色"), scalarBarGroup);
    reverseColors->setChecked(bar.reverseColors);
    scalarBarForm->addRow(reverseColors);

    QSpinBox* titleFont = makeSpin(8, 36, bar.titleFont);
    QSpinBox* labelFont = makeSpin(8, 32, bar.labelFont);
    QSpinBox* precision = makeSpin(1, 10, bar.precision);
    QSpinBox* ticks = makeSpin(2, 64, bar.tickCount);
    auto* tickMode = new QComboBox(scalarBarGroup);
    tickMode->addItem(QStringLiteral("自动刻度"), 0);
    tickMode->addItem(QStringLiteral("等分数量"), 1);
    tickMode->addItem(QStringLiteral("固定步长"), 2);
    tickMode->setCurrentIndex(bar.tickMode);
    auto* tickStep = new CompactDoubleSpinBox(scalarBarGroup);
    tickStep->setRange(1.0e-12, 1.0e100);
    tickStep->setDecimals(12);
    tickStep->setValue(bar.tickStep);
    tickStep->setKeyboardTracking(false);
    QObject::connect(tickMode, QOverload<int>::of(&QComboBox::currentIndexChanged),
                     tickStep, [tickStep, ticks, service](int index)
    {
        tickStep->setEnabled(index == 2);
        if (index != 2 || !service || !service->scalarBarActor())
            return;
        auto* lut = service->scalarBarActor()->GetLookupTable();
        if (!lut)
            return;
        const double* limits = lut->GetRange();
        const double span = limits[1] - limits[0];
        if (std::isfinite(span) && span > 0.0 && tickStep->value() > span)
            tickStep->setValue(suggestedPostScalarTickStep(limits[0], limits[1], ticks->value()));
    });
    tickStep->setEnabled(bar.tickMode == 2);
    QSpinBox* width = makeSpin(5, 25, bar.widthPercent);
    QSpinBox* height = makeSpin(25, 90, bar.heightPercent);
    width->setSuffix(QStringLiteral(" %"));
    height->setSuffix(QStringLiteral(" %"));

    scalarBarForm->addRow(QStringLiteral("标题字号"), titleFont);
    scalarBarForm->addRow(QStringLiteral("刻度字号"), labelFont);
    scalarBarForm->addRow(QStringLiteral("数值位数"), precision);
    scalarBarForm->addRow(QStringLiteral("刻度模式"), tickMode);
    scalarBarForm->addRow(QStringLiteral("刻度数量"), ticks);
    scalarBarForm->addRow(QStringLiteral("刻度步长"), tickStep);
    scalarBarForm->addRow(QStringLiteral("色标宽度"), width);
    scalarBarForm->addRow(QStringLiteral("色标高度"), height);
    rootLayout->addWidget(scalarBarGroup);

    QCheckBox* contourEnabled = nullptr;
    QSpinBox* contourLevels = nullptr;
    QDoubleSpinBox* contourLineWidth = nullptr;
    QCheckBox* contourLabels = nullptr;
    QSpinBox* contourLabelFont = nullptr;
    if (supportsContours)
    {
        auto* contourGroup = new QGroupBox(QStringLiteral("等值线"), &dialog);
        auto* contourForm = new QFormLayout(contourGroup);
        PostContourStyle& contour = postContourStyle();
        contourEnabled = new QCheckBox(QStringLiteral("显示等值线"), contourGroup);
        contourEnabled->setChecked(contour.enabled);
        auto* contourMode = new QComboBox(contourGroup);
        contourMode->addItem(QStringLiteral("连续云图 + 等值线"), 0);
        contourMode->addItem(QStringLiteral("离散色带 + 等值线"), 1);
        contourMode->addItem(QStringLiteral("黑白等值线"), 2);
        contourMode->setCurrentIndex(
            contourMode->findData(qBound(0, contour.displayMode, 2)));
        contourMode->setObjectName(QStringLiteral("postContourModeCombo"));
        contourLevels = makeSpin(2, 30, contour.levels);
        contourLineWidth = new CompactDoubleSpinBox(contourGroup);
        contourLineWidth->setRange(0.5, 4.0);
        contourLineWidth->setDecimals(1);
        contourLineWidth->setSingleStep(0.5);
        contourLineWidth->setSuffix(QStringLiteral(" px"));
        contourLineWidth->setValue(qBound(0.5, contour.lineWidth, 4.0));
        contourForm->addRow(contourEnabled);
        contourForm->addRow(QStringLiteral("显示方式"), contourMode);
        contourForm->addRow(QStringLiteral("等值线数量"), contourLevels);
        contourForm->addRow(QStringLiteral("线宽"), contourLineWidth);
        if (supportsContourLabels)
        {
            contourLabels = new QCheckBox(QStringLiteral("显示数值"), contourGroup);
            contourLabels->setChecked(contour.labels);
            contourLabelFont = makeSpin(8, 28, contour.labelFont);
            contourForm->addRow(contourLabels, contourLabelFont);
        }
        auto syncContourDialogEnabled = [=]() {
            const bool on = contourEnabled->isChecked();
            contourMode->setEnabled(on);
            contourLevels->setEnabled(on);
            contourLineWidth->setEnabled(on);
            if (contourLabels)
                contourLabels->setEnabled(on);
            if (contourLabelFont)
                contourLabelFont->setEnabled(on && contourLabels && contourLabels->isChecked());
        };
        syncContourDialogEnabled();
        QObject::connect(contourEnabled, &QCheckBox::toggled, contourGroup,
                         [syncContourDialogEnabled](bool) { syncContourDialogEnabled(); });
        if (contourLabels)
            QObject::connect(contourLabels, &QCheckBox::toggled, contourGroup,
                             [syncContourDialogEnabled](bool) { syncContourDialogEnabled(); });
        rootLayout->addWidget(contourGroup);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         Qt::Horizontal, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    rootLayout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return false;

    if (automaticRange && rangeMinSpin && rangeMaxSpin)
    {
        PostFieldRangeStyle& rangeStyle = postFieldRangeStyle(fieldName, dataMin, dataMax);
        rangeStyle.automatic = automaticRange->isChecked();
        rangeStyle.initialized = true;
        if (rangeMaxSpin->value() > rangeMinSpin->value())
        {
            rangeStyle.minimum = rangeMinSpin->value();
            rangeStyle.maximum = rangeMaxSpin->value();
        }
        else
        {
            rangeStyle.minimum = dataMin;
            rangeStyle.maximum = dataMax;
            rangeStyle.automatic = true;
        }
    }

    bar.reverseColors = reverseColors->isChecked();
    bar.titleFont = titleFont->value();
    bar.labelFont = labelFont->value();
    bar.precision = precision->value();
    bar.tickCount = ticks->value();
    bar.tickMode = tickMode->currentData().toInt();
    bar.tickStep = tickStep->value();
    bar.widthPercent = width->value();
    bar.heightPercent = height->value();

    if (supportsContours)
    {
        PostContourStyle& contour = postContourStyle();
        contour.enabled = contourEnabled && contourEnabled->isChecked();
        if (auto* contourMode = dialog.findChild<QComboBox*>(QStringLiteral("postContourModeCombo")))
            setPostContourDisplayMode(contourMode->currentData().toInt());
        contour.levels = contourLevels ? contourLevels->value() : contour.levels;
        if (contourLineWidth)
            contour.lineWidth = qBound(0.5, contourLineWidth->value(), 4.0);
        if (supportsContourLabels)
        {
            contour.labels = contourLabels && contourLabels->isChecked();
            contour.labelFont = contourLabelFont ? contourLabelFont->value() : contour.labelFont;
        }
    }

    if (service && service->scalarBarActor())
    {
        applyStandardPostScalarBar(service->scalarBarActor());
        service->showScalarBar(postScalarBarShouldBeVisible(), false);
        service->render();
    }
    return true;
}


inline vtkSmartPointer<vtkActor> createPostContourActor(vtkAlgorithmOutput* inputPort,
                                                        const QString& scalarName,
                                                        double minV, double maxV)
{
    if (!inputPort || scalarName.isEmpty() || !postContourStyle().enabled ||
        !(maxV > minV))
        return nullptr;

    const QByteArray name = scalarName.toUtf8();

    // 通用等值线只针对“当前可见表面/切面”生成二维等值线。
    // 不允许 vtkContourFilter 直接处理完整三维体单元，尤其是 VTK_POLYHEDRON：
    // 退化/兼容单元可能存在非流形内部三角化，直接 Contour 会产生
    // "A cell with a non-manifold triangulation ... cannot be contoured" 警告。
    // vtkDataSetSurfaceFilter 对已经是 vtkPolyData 的 Slice 输入开销很小，
    // 对 vtkUnstructuredGrid/Clip 输出则统一抽取外表面，因此所有页面共用一条安全管线。
    auto surface = vtkSmartPointer<vtkDataSetSurfaceFilter>::New();
    surface->SetInputConnection(inputPort);
    // 先真正执行上游，确认当前可见表面及节点标量有效。后续不能在一条尚未
    // 执行的管线上直接把 Mapper 设为 Static，否则 Mapper 不会再向上游请求更新。
    surface->Update();
    vtkPolyData* surfaceOutput = surface->GetOutput();
    vtkPointData* pointData = surfaceOutput ? surfaceOutput->GetPointData() : nullptr;
    vtkDataArray* scalarArray = pointData ? pointData->GetArray(name.constData()) : nullptr;
    if (!surfaceOutput || surfaceOutput->GetNumberOfPoints() <= 0 ||
        surfaceOutput->GetNumberOfCells() <= 0 || !scalarArray ||
        scalarArray->GetNumberOfComponents() != 1 ||
        scalarArray->GetNumberOfTuples() < surfaceOutput->GetNumberOfPoints())
        return nullptr;
    pointData->SetActiveScalars(name.constData());

    auto contour = vtkSmartPointer<vtkContourFilter>::New();
    contour->SetInputConnection(surface->GetOutputPort());
    contour->SetInputArrayToProcess(0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_POINTS,
                                    name.constData());
    contour->ComputeNormalsOff();
    contour->ComputeGradientsOff();
    contour->ComputeScalarsOn();
    contour->UseScalarTreeOn();
    const QVector<double> contourValues =
        computePostContourLevels(minV, maxV, postContourStyle().levels);
    if (contourValues.isEmpty())
        return nullptr;
    contour->SetNumberOfContours(contourValues.size());
    for (int i = 0; i < contourValues.size(); ++i)
        contour->SetValue(i, contourValues.at(i));

    auto stripper = vtkSmartPointer<vtkStripper>::New();
    stripper->SetInputConnection(contour->GetOutputPort());
    stripper->JoinContiguousSegmentsOn();
    stripper->Update();

    vtkPolyData* contourOutput = stripper->GetOutput();
    if (!contourOutput || contourOutput->GetNumberOfPoints() <= 0 ||
        contourOutput->GetNumberOfLines() <= 0)
        return nullptr;

    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputConnection(stripper->GetOutputPort());
    mapper->ScalarVisibilityOff();
    // 这里接的是算法端口而不是一份独立静态 PolyData。保持默认的动态管线，
    // 切块平面等上游发生变化后才能按 VTK 的 MTime 机制更新；未修改时不会重算。
    mapper->StaticOff();

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    applyPostContourLineStyle(actor);
    // 不在 Actor 层做 Tube、Shader 或局部 depth hack。
    // 共面关系由 setPostCoincidentTopologyActive() 在视图层统一处理。
    return actor;
}

inline vtkSmartPointer<vtkActor2D> createPostContourLabelActor(vtkPolyData* contourData,
                                                               const QString& scalarName,
                                                               double minV, double maxV,
                                                               vtkRenderer* renderer = nullptr,
                                                               bool cullOccluded3D = true)
{
    if (!contourData || scalarName.isEmpty() || !postContourStyle().enabled ||
        !postContourStyle().labels || !(maxV > minV))
        return nullptr;

    const QByteArray scalarNameUtf8 = scalarName.toUtf8();
    vtkDataArray* contourScalars =
        contourData->GetPointData()
            ? contourData->GetPointData()->GetArray(scalarNameUtf8.constData())
            : nullptr;
    if (!contourScalars || contourData->GetNumberOfCells() <= 0 ||
        contourScalars->GetNumberOfTuples() < contourData->GetNumberOfPoints())
        return nullptr;

    struct LabelAnchor
    {
        double value{0.0};
        double pos[3]{0.0, 0.0, 0.0};
        double length{0.0};
    };

    const double span = std::max(std::abs(maxV - minV), 1.0e-12);
    const double levelTol = span * 1.0e-5;
    double bounds[6]{0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    contourData->GetBounds(bounds);
    const double diag = std::sqrt(
        (bounds[1] - bounds[0]) * (bounds[1] - bounds[0]) +
        (bounds[3] - bounds[2]) * (bounds[3] - bounds[2]) +
        (bounds[5] - bounds[4]) * (bounds[5] - bounds[4]));
    // 3D 实体保留足够候选（薄板顶/底面均需有候选，由深度剔除与屏幕防碰撞筛选）；
    // 2D 切面每级保留 1 个最长主线标注，避免小切面上紧挨着重复标出两个相同数字。
    const double minWorldSep = std::max(diag * (cullOccluded3D ? 0.10 : 0.38), 1.0e-9);
    const double minPolyLen = diag * 0.045;
    const int maxPerLevel = cullOccluded3D ? 4 : 1;

    QVector<double> levelKeys;
    QVector<QVector<LabelAnchor>> levelBuckets;

    const vtkIdType cellCount = contourData->GetNumberOfCells();
    for (vtkIdType ci = 0; ci < cellCount; ++ci)
    {
        vtkCell* cell = contourData->GetCell(ci);
        vtkIdList* ids = cell ? cell->GetPointIds() : nullptr;
        if (!ids || ids->GetNumberOfIds() < 2)
            continue;

        const vtkIdType count = ids->GetNumberOfIds();
        const double value = contourScalars->GetComponent(ids->GetId(count / 2), 0);
        if (!std::isfinite(value))
            continue;

        // 按弧长求真正中点，避免加密网格区锚点偏挤到一侧
        QVector<double> cumLen;
        cumLen.reserve(static_cast<int>(count));
        cumLen.push_back(0.0);
        double prev[3]{0.0, 0.0, 0.0};
        contourData->GetPoint(ids->GetId(0), prev);
        for (vtkIdType pi = 1; pi < count; ++pi)
        {
            double cur[3]{0.0, 0.0, 0.0};
            contourData->GetPoint(ids->GetId(pi), cur);
            const double dx = cur[0] - prev[0];
            const double dy = cur[1] - prev[1];
            const double dz = cur[2] - prev[2];
            cumLen.push_back(cumLen.last() + std::sqrt(dx * dx + dy * dy + dz * dz));
            prev[0] = cur[0];
            prev[1] = cur[1];
            prev[2] = cur[2];
        }
        const double totalLen = cumLen.last();
        if (!(totalLen > 0.0))
            continue;

        const double halfLen = 0.5 * totalLen;
        double midPos[3]{0.0, 0.0, 0.0};
        contourData->GetPoint(ids->GetId(count / 2), midPos);
        for (int pi = 1; pi < cumLen.size(); ++pi)
        {
            if (cumLen[pi] >= halfLen)
            {
                const double segLen = std::max(cumLen[pi] - cumLen[pi - 1], 1.0e-12);
                const double frac = qBound(0.0, (halfLen - cumLen[pi - 1]) / segLen, 1.0);
                double a[3]{0.0, 0.0, 0.0}, b[3]{0.0, 0.0, 0.0};
                contourData->GetPoint(ids->GetId(pi - 1), a);
                contourData->GetPoint(ids->GetId(pi), b);
                for (int k = 0; k < 3; ++k)
                    midPos[k] = a[k] + (b[k] - a[k]) * frac;
                break;
            }
        }

        int bucketIdx = -1;
        for (int i = 0; i < levelKeys.size(); ++i)
        {
            if (std::abs(levelKeys[i] - value) <= levelTol)
            {
                bucketIdx = i;
                break;
            }
        }
        if (bucketIdx < 0)
        {
            bucketIdx = levelKeys.size();
            levelKeys.push_back(value);
            levelBuckets.push_back({});
        }
        LabelAnchor anchor;
        anchor.value = value;
        anchor.pos[0] = midPos[0];
        anchor.pos[1] = midPos[1];
        anchor.pos[2] = midPos[2];
        anchor.length = totalLen;
        levelBuckets[bucketIdx].push_back(anchor);
    }

    if (levelBuckets.isEmpty())
        return nullptr;

    const QVector<double> plannedLevels =
        computePostContourLevels(minV, maxV, postContourStyle().levels);
    double stepHint = span / double(std::max(2, postContourStyle().levels + 1));
    if (plannedLevels.size() >= 2)
    {
        const double d = std::abs(plannedLevels[1] - plannedLevels[0]);
        if (d > 0.0 && std::isfinite(d))
            stepHint = d;
    }

    auto labelPoints = vtkSmartPointer<vtkPoints>::New();
    auto labelStrings = vtkSmartPointer<vtkStringArray>::New();
    labelStrings->SetName("ContourLabelText");
    auto labelPriorities = vtkSmartPointer<vtkDoubleArray>::New();
    labelPriorities->SetName("ContourLabelPriority");

    const int precision = postScalarBarStyle().precision;
    for (auto& bucket : levelBuckets)
    {
        std::sort(bucket.begin(), bucket.end(),
                  [](const LabelAnchor& a, const LabelAnchor& b) { return a.length > b.length; });
        QVector<LabelAnchor> chosen;
        chosen.reserve(maxPerLevel);
        for (const LabelAnchor& cand : bucket)
        {
            if (chosen.size() >= maxPerLevel)
                break;
            // 已有较长主线时跳过极短碎片线，减少角落噪点标注
            if (!chosen.isEmpty() && cand.length < minPolyLen)
                continue;
            bool tooClose = false;
            for (const LabelAnchor& prev : chosen)
            {
                const double dx = cand.pos[0] - prev.pos[0];
                const double dy = cand.pos[1] - prev.pos[1];
                const double dz = cand.pos[2] - prev.pos[2];
                if (std::sqrt(dx * dx + dy * dy + dz * dz) < minWorldSep)
                {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose)
                continue;
            chosen.push_back(cand);
        }
        for (const LabelAnchor& c : chosen)
        {
            labelPoints->InsertNextPoint(c.pos);
            const QByteArray textUtf8 =
                formatPostContourValue(c.value, stepHint, precision).toUtf8();
            labelStrings->InsertNextValue(textUtf8.constData());
            labelPriorities->InsertNextValue(c.length);
        }
    }

    if (labelPoints->GetNumberOfPoints() <= 0)
        return nullptr;

    auto labelPoly = vtkSmartPointer<vtkPolyData>::New();
    labelPoly->SetPoints(labelPoints);
    labelPoly->GetPointData()->AddArray(labelStrings);
    labelPoly->GetPointData()->AddArray(labelPriorities);

    auto textProp = vtkSmartPointer<vtkTextProperty>::New();
    const bool dark = StyleManager::currentThemeName() == QStringLiteral("dark");
    textProp->SetFontSize(qBound(8, postContourStyle().labelFont, 28));
    textProp->SetColor(dark ? 0.94 : 0.08, dark ? 0.96 : 0.10, dark ? 0.98 : 0.14);
    textProp->SetBold(0);
    textProp->SetShadow(0);
    // vtkLabelPlacementMapper 按左下角原点计算圆角底框，需保持 Left + Bottom 对齐才能精确居中。
    textProp->SetJustificationToLeft();
    textProp->SetVerticalJustificationToBottom();
    const QString fontPath = postContourYaHeiFontPath();
    if (!fontPath.isEmpty())
    {
        const QByteArray fontBytes = fontPath.toLocal8Bit();
        textProp->SetFontFamily(VTK_FONT_FILE);
        textProp->SetFontFile(fontBytes.constData());
    }

    auto hierarchy = vtkSmartPointer<vtkPointSetToLabelHierarchy>::New();
    if (cullOccluded3D && renderer)
    {
        // 三维实体按当前视角深度缓冲剔除背面被遮挡的标注，避免背面文字穿透前景
        auto visible = vtkSmartPointer<vtkSelectVisiblePoints>::New();
        visible->SetInputData(labelPoly);
        visible->SetRenderer(renderer);
        visible->SetTolerance(0.015);
        hierarchy->SetInputConnection(visible->GetOutputPort());
    }
    else
    {
        hierarchy->SetInputData(labelPoly);
    }
    hierarchy->SetLabelArrayName("ContourLabelText");
    hierarchy->SetPriorityArrayName("ContourLabelPriority");
    hierarchy->SetTextProperty(textProp);
    hierarchy->SetTargetLabelCount(64);
    hierarchy->SetMaximumDepth(4);

    // vtkLabelPlacementMapper 自动做屏幕空间碰撞去重；
    // 黑白模式下用与底色一致的紧贴衬底近似“断线嵌字”，云图模式下收紧边距去除厚重白贴纸感。
    auto placementMapper = vtkSmartPointer<vtkLabelPlacementMapper>::New();
    placementMapper->SetInputConnection(hierarchy->GetOutputPort());
    const bool mono = postContourIsMonochrome();
    if (mono)
    {
        placementMapper->SetShapeToRect();
        placementMapper->SetStyleToFilled();
        placementMapper->SetBackgroundColor(dark ? 0.24 : 0.965, dark ? 0.27 : 0.975,
                                            dark ? 0.31 : 0.99);
        placementMapper->SetBackgroundOpacity(0.95);
        placementMapper->SetMargin(1.5);
    }
    else
    {
        placementMapper->SetShapeToRoundedRect();
        placementMapper->SetStyleToFilled();
        placementMapper->SetBackgroundColor(dark ? 0.14 : 1.0, dark ? 0.17 : 1.0,
                                            dark ? 0.21 : 1.0);
        placementMapper->SetBackgroundOpacity(dark ? 0.78 : 0.74);
        placementMapper->SetMargin(1.5);
    }
    placementMapper->SetMaximumLabelFraction(0.20);
    placementMapper->PlaceAllLabelsOff();
    placementMapper->UseDepthBufferOff();

    auto labelActor = vtkSmartPointer<vtkActor2D>::New();
    labelActor->SetMapper(placementMapper);
    labelActor->PickableOff();
    return labelActor;
}

inline vtkSmartPointer<vtkActor2D> createPostContourLabelActor(vtkActor* contourActor,
                                                               const QString& scalarName,
                                                               double minV, double maxV,
                                                               vtkRenderer* renderer = nullptr,
                                                               bool cullOccluded3D = true)
{
    if (!contourActor)
        return nullptr;
    auto* contourMapper = vtkPolyDataMapper::SafeDownCast(contourActor->GetMapper());
    if (!contourMapper)
        return nullptr;
    contourMapper->Update();
    return createPostContourLabelActor(contourMapper->GetInput(), scalarName, minV, maxV,
                                       renderer, cullOccluded3D);
}

inline vtkSmartPointer<vtkActor> createPostContextModelActor(vtkUnstructuredGrid* displayGrid)
{
    if (!displayGrid || displayGrid->GetNumberOfCells() <= 0)
        return nullptr;
    // Strip scalar arrays and extract outer surface with VTK 9 multithreaded vtkGeometryFilter
    // instead of feeding the full 3D unstructured grid into single-threaded vtkDataSetMapper.
    auto geometryOnly = vtkSmartPointer<vtkUnstructuredGrid>::New();
    geometryOnly->ShallowCopy(displayGrid);
    geometryOnly->GetPointData()->Initialize();
    geometryOnly->GetCellData()->Initialize();
    geometryOnly->GetFieldData()->Initialize();

    auto surface = vtkSmartPointer<vtkGeometryFilter>::New();
    surface->SetInputData(geometryOnly);
    surface->Update();

    auto poly = vtkSmartPointer<vtkPolyData>::New();
    if (surface->GetOutput())
        poly->ShallowCopy(surface->GetOutput());
    if (poly->GetNumberOfCells() <= 0)
        return nullptr;

    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputData(poly);
    mapper->ScalarVisibilityOff();
    mapper->StaticOn();
    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    actor->GetProperty()->SetRepresentationToSurface();
    actor->GetProperty()->EdgeVisibilityOff();
    actor->GetProperty()->SetColor(0.76, 0.80, 0.86);
    actor->GetProperty()->SetOpacity(0.14);
    actor->GetProperty()->LightingOff();
    return actor;
}

inline vtkSmartPointer<vtkActor> createPostContextOutlineActor(vtkUnstructuredGrid* displayGrid)
{
    if (!displayGrid || displayGrid->GetNumberOfCells() <= 0 || displayGrid->GetNumberOfPoints() <= 0)
        return nullptr;

    auto geometryOnly = vtkSmartPointer<vtkUnstructuredGrid>::New();
    geometryOnly->ShallowCopy(displayGrid);
    geometryOnly->GetPointData()->Initialize();
    geometryOnly->GetCellData()->Initialize();
    geometryOnly->GetFieldData()->Initialize();

    auto weld = vtkSmartPointer<vtkStaticCleanUnstructuredGrid>::New();
    weld->SetInputData(geometryOnly);
    weld->SetTolerance(0.0);
    weld->Update();

    auto surface = vtkSmartPointer<vtkGeometryFilter>::New();
    surface->SetInputConnection(weld->GetOutputPort());
    surface->Update();

    auto edges = vtkSmartPointer<vtkFeatureEdges>::New();
    edges->SetInputConnection(surface->GetOutputPort());
    edges->BoundaryEdgesOn();
    edges->FeatureEdgesOn();
    edges->SetFeatureAngle(42.0);
    edges->ManifoldEdgesOff();
    edges->NonManifoldEdgesOff();
    edges->ColoringOff();
    edges->Update();

    auto lines = vtkSmartPointer<vtkPolyData>::New();
    if (edges->GetOutput())
        lines->ShallowCopy(edges->GetOutput());
    if (lines->GetNumberOfLines() <= 0 && lines->GetNumberOfCells() <= 0)
        return nullptr;

    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputData(lines);
    mapper->ScalarVisibilityOff();
    mapper->StaticOn();

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    actor->GetProperty()->LightingOff();
    actor->GetProperty()->SetColor(0.20, 0.25, 0.32);
    actor->GetProperty()->SetOpacity(0.68);
    actor->GetProperty()->SetLineWidth(1.2);
    return actor;
}

inline QString postActorId(const QString& ownerUuid, const QString& actorRole)
{
    const QString owner = ownerUuid.trimmed();
    const QString role = actorRole.trimmed();
    if (owner.isEmpty() || role.isEmpty())
        return QString();
    return QString("post.%1.%2").arg(owner, role);
}

template <typename T>
inline bool addPostPropByService(VisualWidgetService* service, const QString& id,
                                 const vtkSmartPointer<T>& prop,
                                 const QString& displayName = QString(),
                                 bool renderNow = true)
{
    if (!service || id.isEmpty() || !prop)
        return false;

    vtkProp* existing = service->getProp(id);
    if (existing && existing != prop.GetPointer()) {
        PostMeshEdges::remove(service,id);
        service->removeProp(id, false);
    }

    const bool ok = service->addProp(id, prop, QStringLiteral("post"), displayName,
                                     false, false);
    const bool attached = ok || service->getProp(id) == prop.GetPointer();
    if (attached && postActorSupportsRepresentationControl(id))
    {
        if (auto* actor = vtkActor::SafeDownCast(service->getProp(id))) {
            applyPostActorRepresentation(actor);
            const auto& style=postSceneStyle();
            PostMeshEdges::update(service,id,actor,style.representationMode==1 && style.meshEdgeOpacity>0 && style.meshEdgeOpacity<1,
                                  style.meshEdgeOpacity,style.meshEdgeWidth);
        }
    }
    if (attached && !postSceneStyle().visible)
        service->setTemporaryVisible(id, false, false);
    if (renderNow)
        service->render();
    return attached;
}

template <typename T>
inline bool removePostPropByService(VisualWidgetService* service, const QString& id,
                                    const vtkSmartPointer<T>& prop,
                                    bool renderNow = true)
{
    if (!service || id.isEmpty())
        return false;
    vtkProp* existing = service->getProp(id);
    if(existing && (!prop.GetPointer() || existing==prop.GetPointer()))PostMeshEdges::remove(service,id);
    const bool ok = existing && (!prop.GetPointer() || existing == prop.GetPointer())
                        ? service->removeProp(id, false)
                        : false;
    if (renderNow)
        service->render();
    return ok;
}

inline bool addActorByService(VisualWidgetService* service, const QString& id,
                              const vtkSmartPointer<vtkActor>& actor, bool renderNow = true)
{
    return addPostPropByService(service, id, actor, QString(), renderNow);
}

inline bool addActorByService(VisualWidgetService* service, const QString& id,
                              const vtkSmartPointer<vtkActor>& actor,
                              const QString& displayName, bool renderNow = true)
{
    return addPostPropByService(service, id, actor, displayName, renderNow);
}

inline bool removeActorByService(VisualWidgetService* service, const QString& id,
                                 bool renderNow = true)
{
    if (!service || id.isEmpty())
        return false;
    PostMeshEdges::remove(service,id);
    const bool ok = service->removeProp(id, false);
    if (renderNow)
        service->render();
    return ok;
}

inline void showPostProcessingOnly(VisualWidgetService* service, bool renderNow = true)
{
    // 先记录进入前的显隐，再广播后处理状态；显示控制面板的事件处理器
    // 会临时压住网格，不能把事件处理后的隐藏状态当作原始状态保存。
    isolatePostProcessingScene(service);
    setPostViewActive(true);
    if (!service)
        return;

    // 后处理是独占结果视图。以前只隐藏 Geometry + 4 个固定 mesh Actor，
    // 网格筛选/高亮/边界条件等其它 Prop 仍可能共面覆盖云图。现在按注册表
    // 快照并隐藏全部非 post Prop，退出后处理时再恢复进入前的可见状态。
    isolatePostProcessingScene(service);
    service->setGroupVisible(QStringLiteral("post"), postSceneStyle().visible, false);

    if (auto* renderer = service->renderer())
        renderer->UseFXAAOn();
    if (renderNow)
        service->render();
}

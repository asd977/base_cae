#include <CompactDoubleSpinBox.h>
#include "BarElementPlacementWidget.h"

#include <PickManager.h>
#include <ServiceRegistry.h>
#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <services/VisualWidgetService.h>

#include <vtkActor.h>
#include <vtkBillboardTextActor3D.h>
#include <vtkCallbackCommand.h>
#include <vtkCell.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkIdList.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkStaticCellLocator.h>
#include <vtkTextProperty.h>
#include <vtkUnstructuredGrid.h>

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include <QStringList>

namespace
{
constexpr int kLegacyDirectionData = 3;
constexpr double kDirectionEpsilon = 1.0e-12;
constexpr int kPreviewBarLimit = 300;
constexpr int kMaxSemiAutoBars = 5000;

QColor barDisplayColor()
{
    // 锚杆统一使用一种显示颜色；MATYPE 是计算属性，不承担显示分类。
    return QColor(248, 112, 24);
}

QString friendlyBarError(const QString& message)
{
    const QString text = message.trimmed();
    if (text.isEmpty())
        return QStringLiteral("当前操作没有完成，请检查布置参数后重试。");

    if (text.contains(QStringLiteral("INOUSE"), Qt::CaseInsensitive) ||
        text.contains(QStringLiteral("分段节点")) ||
        text.contains(QStringLiteral("宿主")) ||
        text.contains(QStringLiteral("可耦合")))
    {
        return QStringLiteral("有锚杆伸出了实体网格，请调整锚杆方向或长度后重试。");
    }
    if (text.contains(QStringLiteral("8 节点")) ||
        text.contains(QStringLiteral("8节点")) ||
        text.contains(QStringLiteral("六面体")))
    {
        return QStringLiteral("所选区域的表面单元类型暂不支持锚杆布置，请选择有效的实体表面。");
    }
    if (text.contains(QStringLiteral("零长度")) ||
        text.contains(QStringLiteral("长度过小")))
    {
        return QStringLiteral("锚杆长度太小，请重新设置锚头和锚固端。");
    }
    if (text.contains(QStringLiteral("重合")))
        return QStringLiteral("该位置已有锚杆，请调整位置或间隔后重试。");

    return text;
}

double pointDistance(const double a[3], const double b[3])
{
    const double dx = a[0] - b[0];
    const double dy = a[1] - b[1];
    const double dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::array<double, 3> normalized(const std::array<double, 3>& v)
{
    const double n = std::hypot(v[0], v[1], v[2]);
    if (!std::isfinite(n) || n <= kDirectionEpsilon)
        return {{0.0, 0.0, 0.0}};
    return {{v[0] / n, v[1] / n, v[2] / n}};
}

using BarPoint = std::array<double, 3>;

BarPoint perpendicular(const BarPoint& a, const BarPoint& b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

bool readBarEndpoints(const QVector<double>& values, BarPoint& start, BarPoint& end, BarPoint& direction)
{
    if ((values.size() != 6 && values.size() != 7) ||
        std::any_of(values.cbegin(), values.cend(), [](double v) { return !std::isfinite(v); }))
        return false;
    std::copy_n(values.cbegin(), 3, start.begin());
    if (values.size() == 7)
    {
        const auto unit = normalized({values[3], values[4], values[5]});
        if (values[6] <= kDirectionEpsilon || unit == BarPoint{})
            return false;
        for (int axis = 0; axis < 3; ++axis)
            end[axis] = start[axis] + values[6] * unit[axis];
    }
    else
        std::copy_n(values.cbegin() + 3, 3, end.begin());
    direction = normalized({end[0] - start[0], end[1] - start[1], end[2] - start[2]});
    return direction != BarPoint{};
}

bool pointOnPolygon(const QPointF& uv, const std::array<QPointF, 4>& corners, int vertexCount,
                    const double (&world)[4][3], BarPoint& anchor)
{
    if (vertexCount < 3 || vertexCount > 4)
        return false;
    const auto cross = [](const QPointF& a, const QPointF& b) { return a.x() * b.y() - a.y() * b.x(); };
    const QPointF d = uv - corners[0];
    const int triCount = vertexCount - 2;
    for (int t = 0; t < triCount; ++t)
    {
        const int i = t + 1;
        const QPointF e = corners[i] - corners[0];
        const QPointF f = corners[i + 1] - corners[0];
        const double determinant = cross(e, f);
        if (std::abs(determinant) <= 1.0e-18)
            continue;
        const double beta = cross(d, f) / determinant;
        const double gamma = cross(e, d) / determinant;
        const double alpha = 1.0 - beta - gamma;
        constexpr double tolerance = 1.0e-9;
        if (alpha < -tolerance || beta < -tolerance || gamma < -tolerance)
            continue;
        for (int axis = 0; axis < 3; ++axis)
            anchor[axis] = world[0][axis] + beta * (world[i][axis] - world[0][axis]) +
                           gamma * (world[i + 1][axis] - world[0][axis]);
        return true;
    }
    return false;
}

}

BarElementPlacementWidget::BarElementPlacementWidget(QWidget* parent)
    : BasePage(QStringLiteral("BarElementPlacement"))
{
    Q_UNUSED(parent);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(10);

    auto* geometryBox = new QGroupBox(QStringLiteral("布置"), this);
    auto* geometryLayout = new QVBoxLayout(geometryBox);
    geometryLayout->setContentsMargins(10, 10, 10, 10);
    geometryLayout->setSpacing(10);

    auto* placementForm = new QFormLayout();
    placementForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    placementForm->setHorizontalSpacing(10);
    placementForm->setVerticalSpacing(7);
    m_placementMode = new QComboBox(geometryBox);
    m_placementMode->addItem(QStringLiteral("手动布置"),
                             static_cast<int>(PlacementMode::Manual));
    m_placementMode->addItem(QStringLiteral("区域布置"),
                             static_cast<int>(PlacementMode::SurfaceSemiAuto));
    m_placementMode->addItem(tr("TXT 导入"), static_cast<int>(PlacementMode::TextFile));
    placementForm->addRow(QStringLiteral("方式"), m_placementMode);
    geometryLayout->addLayout(placementForm);

    // ---------------- 手动布置 ----------------
    // 手动布置以“两个端点”为最直接的工作流；所有坐标输入改为纵向紧凑布局，
    // 避免 X/Y/Z + 按钮横向铺开把整个属性面板撑得过宽。
    m_manualPanel = new QWidget(geometryBox);
    auto* manualLayout = new QVBoxLayout(m_manualPanel);
    manualLayout->setContentsMargins(0, 0, 0, 0);
    manualLayout->setSpacing(8);

    auto* definitionForm = new QFormLayout();
    definitionForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    definitionForm->setHorizontalSpacing(10);
    definitionForm->setVerticalSpacing(7);
    m_definitionMode = new QComboBox(m_manualPanel);
    // 新建节点默认“按长度和方向”（符合打钻直觉）；旧工程仍按保存的 data 恢复。
    m_definitionMode->addItem(QStringLiteral("按长度和方向"),
                              static_cast<int>(DefinitionMode::HeadLengthDirection));
    m_definitionMode->addItem(QStringLiteral("按两个端点"),
                              static_cast<int>(DefinitionMode::TwoPoints));
    definitionForm->addRow(QStringLiteral("定位"), m_definitionMode);
    manualLayout->addLayout(definitionForm);

    auto* endpointBox = new QGroupBox(QStringLiteral("端点坐标"), m_manualPanel);
    auto* coordinateGrid = new QGridLayout(endpointBox);
    coordinateGrid->setContentsMargins(10, 10, 10, 10);
    coordinateGrid->setHorizontalSpacing(8);
    coordinateGrid->setVerticalSpacing(6);
    coordinateGrid->setColumnStretch(1, 1);

    auto* startTitle = new QLabel(QStringLiteral("锚头"), endpointBox);
    m_pickStartButton = new QPushButton(QStringLiteral("从模型选择"), endpointBox);
    m_pickStartButton->setMaximumWidth(104);
    m_pickStartButton->setToolTip(QStringLiteral("从模型中读取一个实体网格节点作为锚头。"));
    coordinateGrid->addWidget(startTitle, 0, 0);
    coordinateGrid->addWidget(m_pickStartButton, 0, 1, 1, 1, Qt::AlignRight);

    const QStringList axisNames = {QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("Z")};
    for (int axis = 0; axis < 3; ++axis)
    {
        m_start[axis] = coordinateSpin();
        coordinateGrid->addWidget(new QLabel(axisNames.at(axis), endpointBox), axis + 1, 0);
        coordinateGrid->addWidget(m_start[axis], axis + 1, 1);

        connect(m_start[axis], qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, [this](double)
                {
                    if (definitionMode() == DefinitionMode::HeadLengthDirection)
                        updateEndFromLengthDirection(false);
                    updateLengthLabel();
                });
    }

    m_endRowLabel = new QLabel(QStringLiteral("锚固端"), endpointBox);
    m_pickEndButton = new QPushButton(QStringLiteral("从模型选择"), endpointBox);
    m_pickEndButton->setMaximumWidth(104);
    m_pickEndButton->setToolTip(QStringLiteral("从模型中读取一个实体网格节点作为锚固端。"));
    coordinateGrid->addWidget(m_endRowLabel, 4, 0);
    coordinateGrid->addWidget(m_pickEndButton, 4, 1, 1, 1, Qt::AlignRight);

    for (int axis = 0; axis < 3; ++axis)
    {
        m_end[axis] = coordinateSpin(axis == 0 ? 1.0 : 0.0);
        coordinateGrid->addWidget(new QLabel(axisNames.at(axis), endpointBox), axis + 5, 0);
        coordinateGrid->addWidget(m_end[axis], axis + 5, 1);
        connect(m_end[axis], qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, [this](double) { updateLengthLabel(); });
    }
    manualLayout->addWidget(endpointBox);

    m_lengthDirectionPanel = new QGroupBox(QStringLiteral("长度与方向"), m_manualPanel);
    auto* directionForm = new QFormLayout(m_lengthDirectionPanel);
    directionForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    directionForm->setContentsMargins(10, 10, 10, 10);
    directionForm->setHorizontalSpacing(8);
    directionForm->setVerticalSpacing(6);

    m_length = new CompactDoubleSpinBox(m_lengthDirectionPanel);
    m_length->setRange(0.0, 1.0e12);
    m_length->setDecimals(8);
    m_length->setValue(1.0);
    m_length->setToolTip(QStringLiteral("锚头到锚固端的实际长度。"));
    directionForm->addRow(QStringLiteral("锚杆长度"), m_length);

    auto* directionRow = new QWidget(m_lengthDirectionPanel);
    auto* directionGrid = new QGridLayout(directionRow);
    directionGrid->setContentsMargins(0, 0, 0, 0);
    directionGrid->setHorizontalSpacing(8);
    directionGrid->setVerticalSpacing(6);
    directionGrid->setColumnStretch(1, 1);
    for (int axis = 0; axis < 3; ++axis)
    {
        directionGrid->addWidget(new QLabel(axisNames.at(axis), directionRow), axis, 0);
        m_direction[axis] = directionSpin(axis == 0 ? 1.0 : 0.0);
        directionGrid->addWidget(m_direction[axis], axis, 1);
        connect(m_direction[axis], qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, [this](double)
                {
                    if (definitionMode() == DefinitionMode::HeadLengthDirection)
                        updateEndFromLengthDirection(false);
                });
    }
    auto* dirActionRow = new QWidget(directionRow);
    auto* dirActionLayout = new QHBoxLayout(dirActionRow);
    dirActionLayout->setContentsMargins(0, 0, 0, 0);
    dirActionLayout->setSpacing(6);
    m_pickDirectionButton = new QPushButton(QStringLiteral("从模型选择方向"), dirActionRow);
    m_pickDirectionButton->setMaximumWidth(132);
    m_pickDirectionButton->setToolTip(QStringLiteral("在模型中点击一点，用锚头到该点的方向作为锚杆方向。"));
    m_reverseDirectionButton = new QPushButton(QStringLiteral("反向"), dirActionRow);
    m_reverseDirectionButton->setMaximumWidth(64);
    m_reverseDirectionButton->setToolTip(QStringLiteral("将当前锚杆方向反向。"));
    dirActionLayout->addWidget(m_pickDirectionButton);
    dirActionLayout->addWidget(m_reverseDirectionButton);
    dirActionLayout->addStretch(1);
    directionGrid->addWidget(dirActionRow, 3, 0, 1, 2);
    directionForm->addRow(QStringLiteral("方向向量"), directionRow);
    manualLayout->addWidget(m_lengthDirectionPanel);

    m_lengthLabel = new QLabel(m_manualPanel);
    m_lengthLabel->setProperty("secondary", true);
    m_pickStatus = new QLabel(m_manualPanel);
    m_pickStatus->setProperty("secondary", true);
    m_pickStatus->setWordWrap(true);
    m_pickStatus->setVisible(false);
    manualLayout->addWidget(m_lengthLabel);
    manualLayout->addWidget(m_pickStatus);
    geometryLayout->addWidget(m_manualPanel);

    // ---------------- 区域布置 ----------------
    m_surfacePanel = new QWidget(geometryBox);
    auto* surfaceLayout = new QVBoxLayout(m_surfacePanel);
    surfaceLayout->setContentsMargins(0, 0, 0, 0);
    surfaceLayout->setSpacing(10);

    auto* surfaceSelectBox = new QGroupBox(QStringLiteral("施工面"), m_surfacePanel);
    auto* surfaceSelectLayout = new QVBoxLayout(surfaceSelectBox);
    surfaceSelectLayout->setContentsMargins(10, 10, 10, 10);
    surfaceSelectLayout->setSpacing(8);

    m_surfaceWholeFace = new QCheckBox(QStringLiteral("扩展到连续平面"), surfaceSelectBox);
    m_surfaceWholeFace->setChecked(true);
    m_surfaceWholeFace->setToolTip(QStringLiteral("选择一个网格面后，自动扩展到同一连续平面。"));
    surfaceSelectLayout->addWidget(m_surfaceWholeFace);

    auto* surfaceStatusRow = new QHBoxLayout();
    surfaceStatusRow->setContentsMargins(0, 0, 0, 0);
    surfaceStatusRow->setSpacing(8);
    m_surfaceStatus = new QLabel(QStringLiteral("勾选“启用点选”后，在模型中选择施工面"), surfaceSelectBox);
    m_surfaceStatus->setProperty("secondary", true);
    m_surfaceStatus->setWordWrap(true);
    m_surfacePickCheckBox = new QCheckBox(QStringLiteral("启用点选"), surfaceSelectBox);
    m_surfacePickCheckBox->setToolTip(QStringLiteral("勾选后，可在模型中点选或取消施工面。"));
    m_clearSurfaceButton = new QPushButton(QStringLiteral("清除"), surfaceSelectBox);
    m_clearSurfaceButton->setMaximumWidth(56);
    m_clearSurfaceButton->setEnabled(false);
    m_clearSurfaceButton->setToolTip(QStringLiteral("清除已选择的施工面。"));
    surfaceStatusRow->addWidget(m_surfaceStatus, 1);
    surfaceStatusRow->addWidget(m_surfacePickCheckBox);
    surfaceStatusRow->addWidget(m_clearSurfaceButton);
    surfaceSelectLayout->addLayout(surfaceStatusRow);
    surfaceLayout->addWidget(surfaceSelectBox);

    // U/V 参数直接对应模型中显示的两条面内方向指示线。
    auto* surfaceParamBox = new QGroupBox(QStringLiteral("布置参数"), m_surfacePanel);
    auto* surfaceForm = new QFormLayout(surfaceParamBox);
    surfaceForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    surfaceForm->setContentsMargins(10, 10, 10, 10);
    surfaceForm->setHorizontalSpacing(10);
    surfaceForm->setVerticalSpacing(8);

    m_surfaceLength = new CompactDoubleSpinBox(surfaceParamBox);
    m_surfaceLength->setRange(1.0e-8, 1.0e12);
    m_surfaceLength->setDecimals(4);
    m_surfaceLength->setSingleStep(0.1);
    m_surfaceLength->setValue(1.0);
    m_surfaceLength->setToolTip(QStringLiteral("锚头到锚固端的实际长度。"));
    surfaceForm->addRow(QStringLiteral("锚杆长度"), m_surfaceLength);

    m_surfaceSpacingMode = new QComboBox(surfaceParamBox);
    m_surfaceSpacingMode->addItems({tr("按网格间隔"), tr("按实际间排距")});
    surfaceForm->addRow(tr("间排距方式"), m_surfaceSpacingMode);
    m_surfaceGridIntervalU = new QSpinBox(surfaceParamBox);
    m_surfaceGridIntervalU->setRange(1, 1000);
    m_surfaceGridIntervalU->setValue(1);
    m_surfaceGridIntervalU->setSuffix(QStringLiteral(" 个网格"));
    m_surfaceGridIntervalU->setToolTip(QStringLiteral("沿模型中 U 向指示线布置；1 表示每个网格均布置。"));
    surfaceForm->addRow(QStringLiteral("U 向间隔"), m_surfaceGridIntervalU);

    m_surfaceGridIntervalV = new QSpinBox(surfaceParamBox);
    m_surfaceGridIntervalV->setRange(1, 1000);
    m_surfaceGridIntervalV->setValue(1);
    m_surfaceGridIntervalV->setSuffix(QStringLiteral(" 个网格"));
    m_surfaceGridIntervalV->setToolTip(QStringLiteral("沿模型中 V 向指示线布置；1 表示每个网格均布置。"));
    surfaceForm->addRow(QStringLiteral("V 向间隔"), m_surfaceGridIntervalV);

    m_surfaceSpacingU = coordinateSpin(1.0);
    m_surfaceSpacingV = coordinateSpin(1.0);
    for (auto* spacing : {m_surfaceSpacingU, m_surfaceSpacingV})
    {
        spacing->setRange(1.0e-6, 1.0e12);
        connect(spacing, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [this] { scheduleSurfacePreview(); });
    }
    surfaceForm->addRow(tr("U 向间距（模型单位）"), m_surfaceSpacingU);
    surfaceForm->addRow(tr("V 向排距（模型单位）"), m_surfaceSpacingV);
    const auto showSpacing = [this, surfaceForm](int mode) {
        surfaceForm->setRowVisible(m_surfaceGridIntervalU, mode == 0);
        surfaceForm->setRowVisible(m_surfaceGridIntervalV, mode == 0);
        surfaceForm->setRowVisible(m_surfaceSpacingU, mode == 1);
        surfaceForm->setRowVisible(m_surfaceSpacingV, mode == 1);
        scheduleSurfacePreview();
    };
    connect(m_surfaceSpacingMode, qOverload<int>(&QComboBox::currentIndexChanged), this, showSpacing);
    // 默认采用工程常用的“按实际间排距”（同时兼容四面体与混合网格表面）。
    m_surfaceSpacingMode->setCurrentIndex(1);
    showSpacing(1);

    m_surfaceDirectionMode = new QComboBox(surfaceParamBox);
    m_surfaceDirectionMode->addItem(QStringLiteral("朝围岩侧"), 0);
    m_surfaceDirectionMode->addItem(QStringLiteral("朝开挖侧"), 1);
    m_surfaceDirectionMode->setToolTip(tr("默认沿施工面法向。可在单根参数中设置偏离角和方位角。"));
    surfaceForm->addRow(QStringLiteral("锚杆方向"), m_surfaceDirectionMode);
    auto* parameterRow = new QWidget(surfaceParamBox);
    auto* parameterLayout = new QHBoxLayout(parameterRow);
    parameterLayout->setContentsMargins(0, 0, 0, 0);
    m_editSurfaceBarsButton = new QPushButton(tr("单根参数…"), parameterRow);
    m_pickPreviewBarButton = new QPushButton(tr("从模型选锚杆"), parameterRow);
    m_pickPreviewBarButton->setCheckable(true);
    m_pickPreviewBarButton->setToolTip(tr("点击视图中预览的锚杆，定位到该锚杆的参数。"));
    m_editSurfaceBarsButton->setEnabled(false);
    m_pickPreviewBarButton->setEnabled(false);
    parameterLayout->addWidget(m_editSurfaceBarsButton);
    parameterLayout->addWidget(m_pickPreviewBarButton);
    surfaceForm->addRow(parameterRow);
    connect(m_editSurfaceBarsButton, &QPushButton::clicked, this, [this] { editSurfaceBars(); });
    connect(m_pickPreviewBarButton, &QPushButton::toggled, this, [this](bool picking) {
        if (picking)
            beginPreviewBarPick();
        else
            stopPreviewBarPick();
    });

    surfaceLayout->addWidget(surfaceParamBox);

    geometryLayout->addWidget(m_surfacePanel);
    m_textPanel = new QWidget(geometryBox);
    auto* textLayout = new QVBoxLayout(m_textPanel);
    textLayout->setContentsMargins(0, 0, 0, 0);
    auto* importText = new QPushButton(tr("读取 TXT…"), m_textPanel);
    importText->setToolTip(tr("每行填写 x1 y1 z1 x2 y2 z2，或 x y z dx dy dz 长度。支持空格、制表符与逗号。"));
    m_textStatus = new QLabel(m_textPanel);
    m_textStatus->setWordWrap(true);
    textLayout->addWidget(importText);
    textLayout->addWidget(m_textStatus);
    geometryLayout->addWidget(m_textPanel);
    connect(importText, &QPushButton::clicked, this, &BarElementPlacementWidget::importTextBars);

    connect(m_placementMode, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { handlePlacementModeChanged(); });
    connect(m_definitionMode, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { updateDefinitionUi(); });
    connect(m_length, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, [this](double)
            {
                if (definitionMode() == DefinitionMode::HeadLengthDirection)
                    updateEndFromLengthDirection(false);
            });
    connect(m_pickStartButton, &QPushButton::clicked, this,
            [this]() { beginCoordinatePick(PickTarget::Start); });
    connect(m_pickEndButton, &QPushButton::clicked, this,
            [this]() { beginCoordinatePick(PickTarget::End); });
    connect(m_pickDirectionButton, &QPushButton::clicked, this,
            [this]() { beginCoordinatePick(PickTarget::DirectionPoint); });
    connect(m_reverseDirectionButton, &QPushButton::clicked, this,
            &BarElementPlacementWidget::reverseManualDirection);
    m_surfacePreviewTimer = new QTimer(this);
    m_surfacePreviewTimer->setSingleShot(true);
    m_surfacePreviewTimer->setInterval(80);
    connect(m_surfacePreviewTimer, &QTimer::timeout, this, [this]()
    {
        if (m_pageActive && isSurfaceSemiAuto())
            updatePreview();
    });

    connect(m_surfaceLength, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, [this](double) { scheduleSurfacePreview(); });
    connect(m_surfaceGridIntervalU, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) { scheduleSurfacePreview(); });
    connect(m_surfaceGridIntervalV, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) { scheduleSurfacePreview(); });
    connect(m_surfaceDirectionMode, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int)
            {
                m_surfaceDirectionUserSet = true;
                scheduleSurfacePreview();
            });
    connect(m_surfaceWholeFace, &QCheckBox::toggled, this, [this](bool)
    {
        updateSurfacePickStatus();
        scheduleSurfacePreview();
    });
    connect(m_clearSurfaceButton, &QPushButton::clicked,
            this, &BarElementPlacementWidget::clearSurfaceSelection);
    connect(m_surfacePickCheckBox, &QCheckBox::toggled, this, [this](bool checked)
    {
        if (checked)
            activateSurfacePick();
        else
            deactivateSurfacePick();
        updateSurfacePickStatus();
    });
    connect(&PickManager::instance(), &PickManager::clickPickEnabledChanged, this,
            [this](const QString& domain, const QString& activeUuid, bool enabled)
            {
                if (domain != getPageType() || activeUuid != m_uuid)
                    return;
                if (!enabled && m_surfacePickActive)
                {
                    deactivateSurfacePick();
                    updateSurfacePickStatus();
                }
            });
    connect(&PickManager::instance(), &PickManager::nodePicked, this,
            [this](const QString& domain, const QString& activeUuid, GridKind kind,
                   vtkIdType, int nodeId, double x, double y, double z,
                   const QString&)
            {
                if (!isSurfaceSemiAuto() && m_pickTarget != PickTarget::None &&
                    domain == getPageType() && activeUuid == m_uuid &&
                    kind == GridKind::Solid)
                {
                    applyPickedCoordinate(nodeId, x, y, z);
                }
            });
    connect(&PickManager::instance(), &PickManager::selectionChanged, this,
            [this](const QString& domain, const QString& activeUuid,
                   PickMode mode, GridKind kind)
            {
                if (!m_pageActive || !isSurfaceSemiAuto() || !m_surfacePickActive ||
                    mode != PickMode::Face || kind != GridKind::Solid ||
                    domain != getPageType() || activeUuid != m_uuid)
                    return;

                // 面高亮立即反馈；连续点选时只合并刷新一次区域预览。
                updateSurfacePickStatus();
                scheduleSurfacePreview();
            });
    connect(&PickManager::instance(), &PickManager::facePicked, this,
            [this](const QString& domain, const QString& activeUuid, GridKind kind,
                   vtkIdType faceKey, bool selected)
            {
                if (!m_pageActive || !isSurfaceSemiAuto() || !m_surfacePickActive ||
                    kind != GridKind::Solid ||
                    domain != getPageType() || activeUuid != m_uuid)
                    return;

                // 每次点击的 faceKey 都是本次布置的基准格。整片模式下再由这个 seed 扩展整片。
                QTimer::singleShot(0, this, [this, faceKey, selected]()
                {
                    if (!m_pageActive || !m_surfacePickActive || !isSurfaceSemiAuto())
                        return;
                    if (m_surfaceWholeFace && m_surfaceWholeFace->isChecked())
                    {
                        applyWholeSurfacePick(faceKey, selected);
                        return;
                    }

                    if (selected)
                    {
                        if (!m_surfaceLayoutSeedFaces.contains(faceKey))
                            m_surfaceLayoutSeedFaces.push_back(faceKey);
                    }
                    else
                    {
                        m_surfaceLayoutSeedFaces.removeAll(faceKey);
                    }
                    scheduleSurfacePreview();
                });
            });

    root->addWidget(geometryBox);

    auto* propertyBox = new QGroupBox(QStringLiteral("生成设置"), this);
    auto* form = new QFormLayout(propertyBox);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setContentsMargins(10, 10, 10, 10);
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(6);

    // 界面以正数施工级展示（第 1 级、第 2 级…），导出至网格与求解器 IIIN.DAT 时自动写入负层号（-1, -2…）。
    m_installationLayer = new QSpinBox(propertyBox);
    m_installationLayer->setRange(1, 999);
    m_installationLayer->setPrefix(QStringLiteral("第 "));
    m_installationLayer->setSuffix(QStringLiteral(" 级"));
    m_installationLayer->setValue(1);
    m_installationLayer->setToolTip(
        QStringLiteral("锚杆对应的开挖安装级；写入网格与求解器时自动转为负层号（如第 1 级 → -1）。"));
    form->addRow(QStringLiteral("安装施工级"), m_installationLayer);

    m_materialCombo = new QComboBox(propertyBox);
    m_materialCombo->setToolTip(
        QStringLiteral("选择已有锚杆材料，或由系统自动分配独立材料编号（不同布置可共用同一锚杆材料）。"));
    form->addRow(QStringLiteral("锚杆材料"), m_materialCombo);
    connect(m_materialCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int idx)
            {
                if (!m_materialCombo || idx < 0)
                    return;
                m_selectedMaterialEntryId = m_materialCombo->itemData(idx, Qt::UserRole).toString();
                const int matype = m_materialCombo->itemData(idx, Qt::UserRole + 1).toInt();
                if (matype >= 3 && matype <= 300)
                    m_assignedMatype = matype;
            });

    m_anchoringMode = new QComboBox(propertyBox);
    m_anchoringMode->addItem(QStringLiteral("端锚（1 段）"), 0);
    m_anchoringMode->addItem(QStringLiteral("全长粘结（分段）"), 1);
    m_anchoringMode->setToolTip(
        QStringLiteral("端锚仅在两端点耦合围岩（适合预应力锚索/端锚）；全长粘结沿杆长分段并依次耦合沿途围岩。"));
    form->addRow(QStringLiteral("锚固方式"), m_anchoringMode);

    m_segmentCount = new QSpinBox(propertyBox);
    m_segmentCount->setRange(2, 50);
    m_segmentCount->setValue(4);
    m_segmentCount->setSuffix(QStringLiteral(" 段"));
    m_segmentCount->setToolTip(QStringLiteral("将每根锚杆沿轴向均分为多段 2 节点杆单元。"));
    form->addRow(QStringLiteral("分段数"), m_segmentCount);
    connect(m_anchoringMode, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { updateAnchoringUi(); });

    m_boundaryPolicy = new QComboBox(propertyBox);
    m_boundaryPolicy->addItem(QStringLiteral("原样生成"),
                              static_cast<int>(BoundaryPolicy::KeepRaw));
    m_boundaryPolicy->addItem(QStringLiteral("自动截断至边界"),
                              static_cast<int>(BoundaryPolicy::ClipToBoundary));
    m_boundaryPolicy->addItem(QStringLiteral("跳过越界锚杆"),
                              static_cast<int>(BoundaryPolicy::SkipInvalid));
    m_boundaryPolicy->setCurrentIndex(
        m_boundaryPolicy->findData(static_cast<int>(BoundaryPolicy::ClipToBoundary)));
    m_boundaryPolicy->setToolTip(
        QStringLiteral("求解器要求锚杆两端位于实体网格内；锚固端伸出模型外时可自动截断或跳过。"));
    form->addRow(QStringLiteral("越界处理"), m_boundaryPolicy);
    connect(m_boundaryPolicy, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { updatePreview(); });

    m_manualArrayPanel = new QWidget(propertyBox);
    auto* manualArrayForm = new QFormLayout(m_manualArrayPanel);
    manualArrayForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    manualArrayForm->setContentsMargins(0, 0, 0, 0);
    manualArrayForm->setHorizontalSpacing(8);
    manualArrayForm->setVerticalSpacing(6);
    m_arrayMode = new QComboBox(m_manualArrayPanel);
    m_arrayMode->addItem(QStringLiteral("单根"), 0);
    m_arrayMode->addItem(QStringLiteral("阵列"), 1);
    manualArrayForm->addRow(QStringLiteral("排列方式"), m_arrayMode);

    m_arrayRow = new QWidget(m_manualArrayPanel);
    auto* arrayLayout = new QFormLayout(m_arrayRow);
    arrayLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    arrayLayout->setContentsMargins(0, 0, 0, 0);
    arrayLayout->setHorizontalSpacing(8);
    arrayLayout->setVerticalSpacing(6);
    m_arrayCount = new QSpinBox(m_arrayRow);
    m_arrayCount->setRange(2, 10000);
    m_arrayCount->setValue(2);
    m_arraySpacing = new CompactDoubleSpinBox(m_arrayRow);
    m_arraySpacing->setRange(0.0, 1.0e12);
    m_arraySpacing->setDecimals(8);
    m_arraySpacing->setValue(1.0);
    m_arrayAxis = new QComboBox(m_arrayRow);
    m_arrayAxis->addItem(QStringLiteral("X 方向"), 0);
    m_arrayAxis->addItem(QStringLiteral("Y 方向"), 1);
    m_arrayAxis->addItem(QStringLiteral("Z 方向"), 2);
    arrayLayout->addRow(QStringLiteral("数量"), m_arrayCount);
    arrayLayout->addRow(QStringLiteral("间距"), m_arraySpacing);
    arrayLayout->addRow(QStringLiteral("偏移方向"), m_arrayAxis);
    manualArrayForm->addRow(m_arrayRow);
    form->addRow(m_manualArrayPanel);

    connect(m_arrayMode, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { updateArrayUi(); });
    connect(m_arrayAxis, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int)
            {
                if (m_arrayAxis->currentData().toInt() != kLegacyDirectionData)
                    m_legacyArrayDirection = {{0.0, 0.0, 0.0}};
            });
    connect(m_arrayCount, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) { updatePreview(); });
    connect(m_arraySpacing, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, [this](double) { updatePreview(); });
    connect(m_arrayAxis, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { updatePreview(); });

    m_createButton = new QPushButton(QStringLiteral("生成锚杆"), propertyBox);
    m_createButton->setMaximumWidth(118);
    auto* createRow = new QWidget(propertyBox);
    auto* createLayout = new QHBoxLayout(createRow);
    createLayout->setContentsMargins(0, 0, 0, 0);
    createLayout->addStretch(1);
    createLayout->addWidget(m_createButton);
    form->addRow(createRow);
    m_actionStatus = new QLabel(propertyBox);
    m_actionStatus->setProperty("secondary", true);
    m_actionStatus->setWordWrap(true);
    m_actionStatus->setVisible(false);
    form->addRow(QString(), m_actionStatus);
    connect(m_createButton, &QPushButton::clicked, this, &BarElementPlacementWidget::createBars);
    root->addWidget(propertyBox);

    auto* recordBox = new QGroupBox(QStringLiteral("锚杆记录"), this);
    recordBox->setMinimumHeight(164);
    auto* recordLayout = new QVBoxLayout(recordBox);
    recordLayout->setContentsMargins(10, 10, 10, 10);
    recordLayout->setSpacing(6);
    m_recordEmptyLabel = new QLabel(QStringLiteral("暂无已生成锚杆"), recordBox);
    m_recordEmptyLabel->setProperty("secondary", true);
    m_recordEmptyLabel->setAlignment(Qt::AlignCenter);
    m_recordEmptyLabel->setMinimumHeight(104);
    recordLayout->addWidget(m_recordEmptyLabel);
    m_records = new QTableWidget(0, 2, recordBox);
    m_records->horizontalHeader()->setVisible(false);
    m_records->verticalHeader()->setVisible(false);
    m_records->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_records->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_records->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_records->setSelectionMode(QAbstractItemView::SingleSelection);
    m_records->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_records->setShowGrid(false);
    m_records->setAlternatingRowColors(true);
    m_records->verticalHeader()->setDefaultSectionSize(30);
    m_records->setMinimumHeight(120);
    m_records->setMaximumHeight(260);
    m_records->setVisible(false);
    m_records->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    recordLayout->addWidget(m_records);
    connect(m_records, &QTableWidget::itemSelectionChanged, this,
            [this]()
            {
                const QList<QTableWidgetItem*> selectedItems = m_records->selectedItems();
                const int currentRow = selectedItems.isEmpty()
                                           ? -1
                                           : selectedItems.first()->row();
                if (m_editRecordButton)
                    m_editRecordButton->setEnabled(currentRow >= 0);
                if (currentRow < 0 || !m_records->item(currentRow, 0))
                {
                    clearRecordHighlight();
                    return;
                }
                showRecordHighlight(
                    m_records->item(currentRow, 0)->data(Qt::UserRole).toInt());
            });
    auto* recordActionRow = new QWidget(recordBox);
    auto* recordActionLayout = new QHBoxLayout(recordActionRow);
    recordActionLayout->setContentsMargins(0, 0, 0, 0);
    recordActionLayout->addStretch(1);
    m_editRecordButton = new QPushButton(QStringLiteral("修改级次/材料…"), recordActionRow);
    m_editRecordButton->setEnabled(false);
    m_editRecordButton->setToolTip(QStringLiteral("修改当前选中锚杆记录的安装施工级与所属材料，无需删除重布。"));
    recordActionLayout->addWidget(m_editRecordButton);
    recordLayout->addWidget(recordActionRow);
    connect(m_editRecordButton, &QPushButton::clicked, this,
            &BarElementPlacementWidget::editSelectedRecord);
    root->addWidget(recordBox);
    root->addStretch(1);

    updateDefinitionUi();
    updateArrayUi();
    updateAnchoringUi();
    updateMaterialStatus();
    updatePlacementUi();
    refreshData();
}

BarElementPlacementWidget::~BarElementPlacementWidget()
{
    stopPreviewBarPick(false);
    resetSolidLocator();
}

QDoubleSpinBox* BarElementPlacementWidget::coordinateSpin(double value)
{
    auto* spin = new CompactDoubleSpinBox(this);
    spin->setRange(-1.0e12, 1.0e12);
    spin->setDecimals(6);
    spin->setValue(value);
    spin->setKeyboardTracking(false);
    return spin;
}

QDoubleSpinBox* BarElementPlacementWidget::directionSpin(double value)
{
    auto* spin = new CompactDoubleSpinBox(this);
    spin->setRange(-1.0e9, 1.0e9);
    spin->setDecimals(6);
    spin->setValue(value);
    spin->setKeyboardTracking(false);
    return spin;
}

BarElementPlacementWidget::PlacementMode BarElementPlacementWidget::placementMode() const
{
    return static_cast<PlacementMode>(m_placementMode->currentData().toInt());
}

BarElementPlacementWidget::DefinitionMode BarElementPlacementWidget::definitionMode() const
{
    return static_cast<DefinitionMode>(m_definitionMode->currentData().toInt());
}

bool BarElementPlacementWidget::isSurfaceSemiAuto() const
{
    return placementMode() == PlacementMode::SurfaceSemiAuto;
}

BarElementPlacementWidget::BoundaryPolicy BarElementPlacementWidget::boundaryPolicy() const
{
    if (!m_boundaryPolicy)
        return BoundaryPolicy::KeepRaw;
    return static_cast<BoundaryPolicy>(m_boundaryPolicy->currentData().toInt());
}

int BarElementPlacementWidget::installationLayerValue() const
{
    const int stage = m_installationLayer ? qMax(1, qAbs(m_installationLayer->value())) : 1;
    return -stage;
}

int BarElementPlacementWidget::segmentCountForCreate() const
{
    if (!m_anchoringMode || m_anchoringMode->currentData().toInt() != 1)
        return 1;
    return m_segmentCount ? qBound(2, m_segmentCount->value(), 50) : 4;
}

void BarElementPlacementWidget::updateAnchoringUi()
{
    if (!m_anchoringMode || !m_segmentCount)
        return;
    const bool segmented = m_anchoringMode->currentData().toInt() == 1;
    if (auto* form = qobject_cast<QFormLayout*>(m_segmentCount->parentWidget()
                                                    ? m_segmentCount->parentWidget()->layout()
                                                    : nullptr))
    {
        form->setRowVisible(m_segmentCount, segmented);
    }
    else
    {
        m_segmentCount->setVisible(segmented);
    }
}

void BarElementPlacementWidget::resetSolidLocator()
{
    m_locatorSourceGrid = nullptr;
    m_locatorSourceMTime = 0;
    m_solidOnlyGrid = nullptr;
    m_solidLocator = nullptr;
    m_solidBounds = {{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
}

void BarElementPlacementWidget::ensureSolidLocator() const
{
    vtkUnstructuredGrid* grid = PickManager::instance().solidGrid();
    if (!grid || !grid->GetPoints() || grid->GetNumberOfCells() <= 0)
    {
        m_locatorSourceGrid = nullptr;
        m_locatorSourceMTime = 0;
        m_solidOnlyGrid = nullptr;
        m_solidLocator = nullptr;
        return;
    }

    const vtkMTimeType mtime = grid->GetMTime();
    if (m_solidLocator && m_solidOnlyGrid &&
        m_locatorSourceGrid.GetPointer() == grid && m_locatorSourceMTime == mtime)
    {
        return;
    }

    int maxDim = 0;
    const vtkIdType cellCount = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < cellCount; ++cid)
    {
        if (vtkCell* cell = grid->GetCell(cid))
        {
            maxDim = qMax(maxDim, cell->GetCellDimension());
            if (maxDim >= 3)
                break;
        }
    }
    if (maxDim < 2)
    {
        m_solidOnlyGrid = nullptr;
        m_solidLocator = nullptr;
        return;
    }

    auto solidOnly = vtkSmartPointer<vtkUnstructuredGrid>::New();
    solidOnly->SetPoints(grid->GetPoints());
    solidOnly->Allocate(cellCount);
    for (vtkIdType cid = 0; cid < cellCount; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != maxDim)
            continue;
        solidOnly->InsertNextCell(cell->GetCellType(), cell->GetPointIds());
    }
    if (solidOnly->GetNumberOfCells() <= 0)
    {
        m_solidOnlyGrid = nullptr;
        m_solidLocator = nullptr;
        return;
    }

    double b[6]{};
    solidOnly->GetBounds(b);
    std::copy(b, b + 6, m_solidBounds.begin());

    auto locator = vtkSmartPointer<vtkStaticCellLocator>::New();
    locator->SetDataSet(solidOnly);
    locator->BuildLocator();

    m_solidOnlyGrid = solidOnly;
    m_solidLocator = locator;
    m_locatorSourceGrid = grid;
    m_locatorSourceMTime = mtime;
}

bool BarElementPlacementWidget::isPointInsideSolid(const double xyz[3], double tolerance) const
{
    ensureSolidLocator();
    if (!m_solidLocator || !m_solidOnlyGrid)
        return true;

    const double tol = qMax(1.0e-6, tolerance);
    if (xyz[0] < m_solidBounds[0] - tol || xyz[0] > m_solidBounds[1] + tol ||
        xyz[1] < m_solidBounds[2] - tol || xyz[1] > m_solidBounds[3] + tol ||
        xyz[2] < m_solidBounds[4] - tol || xyz[2] > m_solidBounds[5] + tol)
    {
        return false;
    }

    double pt[3] = {xyz[0], xyz[1], xyz[2]};
    if (m_solidLocator->FindCell(pt) >= 0)
        return true;

    double qbox[6] = {
        pt[0] - tol, pt[0] + tol,
        pt[1] - tol, pt[1] + tol,
        pt[2] - tol, pt[2] + tol};
    vtkNew<vtkIdList> nearby;
    m_solidLocator->FindCellsWithinBounds(qbox, nearby);
    const double tol2 = tol * tol;
    for (vtkIdType i = 0; i < nearby->GetNumberOfIds(); ++i)
    {
        vtkCell* cell = m_solidOnlyGrid->GetCell(nearby->GetId(i));
        if (!cell)
            continue;
        double closest[3]{};
        double pcoords[3]{};
        int subId = 0;
        double dist2 = 0.0;
        std::vector<double> weights(static_cast<size_t>(qMax<vtkIdType>(1, cell->GetNumberOfPoints())), 0.0);
        const int inside = cell->EvaluatePosition(pt, closest, subId, pcoords, dist2, weights.data());
        if (inside > 0 || (inside == 0 && dist2 <= tol2))
            return true;
    }
    return false;
}

bool BarElementPlacementWidget::clipSegmentToSolid(const std::array<double, 3>& start,
                                                   const std::array<double, 3>& end,
                                                   std::array<double, 3>& outEnd) const
{
    ensureSolidLocator();
    if (!m_solidLocator || !m_solidOnlyGrid)
        return false;

    // 确认沿线至少有有效进入段；对凹边界逐段扫描找到从锚头出发连续在实体内的最远点。
    constexpr int kProbeSteps = 16;
    double lastInT = 0.0;
    double firstOutT = 1.0;
    bool foundOut = false;
    for (int s = 1; s <= kProbeSteps; ++s)
    {
        const double t = static_cast<double>(s) / kProbeSteps;
        const double p[3] = {
            start[0] + t * (end[0] - start[0]),
            start[1] + t * (end[1] - start[1]),
            start[2] + t * (end[2] - start[2])};
        if (isPointInsideSolid(p, 0.005))
        {
            lastInT = t;
        }
        else
        {
            firstOutT = t;
            foundOut = true;
            break;
        }
    }
    if (!foundOut)
    {
        outEnd = end;
        return true;
    }
    if (lastInT <= 1.0e-6)
    {
        // 紧贴起点处试探微小步长，排除方向完全指向实体外部的情况。
        const double tiny[3] = {
            start[0] + 0.005 * (end[0] - start[0]),
            start[1] + 0.005 * (end[1] - start[1]),
            start[2] + 0.005 * (end[2] - start[2])};
        if (!isPointInsideSolid(tiny, 0.002))
            return false;
        lastInT = 0.005;
    }

    double lo = lastInT;
    double hi = firstOutT;
    for (int iter = 0; iter < 18; ++iter)
    {
        const double mid = 0.5 * (lo + hi);
        const double p[3] = {
            start[0] + mid * (end[0] - start[0]),
            start[1] + mid * (end[1] - start[1]),
            start[2] + mid * (end[2] - start[2])};
        if (isPointInsideSolid(p, 0.002))
            lo = mid;
        else
            hi = mid;
    }

    const double totalLen = pointDistance(start.data(), end.data());
    if (totalLen * lo <= 1.0e-4)
        return false;
    const double safeT = qMax(0.0, lo * 0.998);
    for (int axis = 0; axis < 3; ++axis)
        outEnd[axis] = start[axis] + safeT * (end[axis] - start[axis]);
    return pointDistance(start.data(), outEnd.data()) > 1.0e-4;
}

BarElementPlacementWidget::BarValidationResult BarElementPlacementWidget::validateBarSegment(
    const std::array<double, 3>& start, const std::array<double, 3>& end,
    BoundaryPolicy policy) const
{
    BarValidationResult res;
    res.effectiveEnd = end;
    ensureSolidLocator();
    if (!m_solidLocator || !m_solidOnlyGrid)
        return res;

    res.startValid = isPointInsideSolid(start.data(), 0.01);
    res.endValid = isPointInsideSolid(end.data(), 0.01);
    if (res.startValid && !res.endValid && policy == BoundaryPolicy::ClipToBoundary)
    {
        std::array<double, 3> clipped{};
        if (clipSegmentToSolid(start, end, clipped))
        {
            res.effectiveEnd = clipped;
            res.endValid = true;
            res.clipped = true;
        }
    }
    return res;
}

bool BarElementPlacementWidget::tryInferInwardDirection(const double startXyz[3],
                                                        std::array<double, 3>& outDir) const
{
    ensureSolidLocator();
    if (!m_solidLocator || !m_solidOnlyGrid)
        return false;

    const double diag = std::hypot(
        std::hypot(m_solidBounds[1] - m_solidBounds[0], m_solidBounds[3] - m_solidBounds[2]),
        m_solidBounds[5] - m_solidBounds[4]);
    const double r = qMax(0.05, diag * 0.002);
    double qbox[6] = {
        startXyz[0] - r, startXyz[0] + r,
        startXyz[1] - r, startXyz[1] + r,
        startXyz[2] - r, startXyz[2] + r};
    vtkNew<vtkIdList> nearby;
    m_solidLocator->FindCellsWithinBounds(qbox, nearby);
    if (nearby->GetNumberOfIds() <= 0)
        return false;

    std::array<double, 3> accum{{0.0, 0.0, 0.0}};
    int count = 0;
    for (vtkIdType i = 0; i < nearby->GetNumberOfIds(); ++i)
    {
        vtkCell* cell = m_solidOnlyGrid->GetCell(nearby->GetId(i));
        if (!cell || cell->GetNumberOfPoints() <= 0)
            continue;
        double center[3]{};
        for (vtkIdType p = 0; p < cell->GetNumberOfPoints(); ++p)
        {
            double xyz[3]{};
            m_solidOnlyGrid->GetPoint(cell->GetPointId(p), xyz);
            for (int axis = 0; axis < 3; ++axis)
                center[axis] += xyz[axis] / cell->GetNumberOfPoints();
        }
        const std::array<double, 3> v = normalized({
            center[0] - startXyz[0], center[1] - startXyz[1], center[2] - startXyz[2]});
        if (v == BarPoint{})
            continue;
        for (int axis = 0; axis < 3; ++axis)
            accum[axis] += v[axis];
        ++count;
    }
    if (count <= 0)
        return false;
    const std::array<double, 3> avg = normalized(accum);
    if (avg == BarPoint{})
        return false;
    outDir = avg;
    return true;
}

void BarElementPlacementWidget::reverseManualDirection()
{
    if (!m_direction[0])
        return;
    for (int axis = 0; axis < 3; ++axis)
    {
        const QSignalBlocker blocker(m_direction[axis]);
        m_direction[axis]->setValue(-m_direction[axis]->value());
    }
    if (definitionMode() == DefinitionMode::HeadLengthDirection)
        updateEndFromLengthDirection(false);
    else
        updatePreview();
}

void BarElementPlacementWidget::beforeLoad()
{
    m_pageActive = true;
    emit placementOpened();
    m_pickTarget = PickTarget::None;
    auto& picker = PickManager::instance();
    if (!picker.solidGrid())
        picker.updateStructure();
    if (isSurfaceSemiAuto())
        restoreSurfaceDraft();

    initializeMaterialNumber();
    refreshData();
    updateDefinitionUi();
    ensurePreviewActors();
    updatePlacementUi();
    deactivateSurfacePick();
}

void BarElementPlacementWidget::beforeUnload()
{
    stopPreviewBarPick(false);
    if (m_manualPickActive)
        finishCoordinatePick();

    if (m_surfacePreviewTimer)
        m_surfacePreviewTimer->stop();

    if (m_pageActive && isSurfaceSemiAuto())
        rememberSurfaceDraft();

    // The picker belongs to the active view. The draft belongs to this page.
    m_pageActive = false;
    PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Face);
    deactivateSurfacePick();

    m_pickTarget = PickTarget::None;
    removePreviewActors();
    resetSolidLocator();
}

void BarElementPlacementWidget::activateSurfacePick()
{
    if (!m_pageActive || !isSurfaceSemiAuto())
    {
        if (m_surfacePickCheckBox)
        {
            const QSignalBlocker blocker(m_surfacePickCheckBox);
            m_surfacePickCheckBox->setChecked(false);
        }
        return;
    }

    if (!m_surfacePickActive)
    {
        if (m_previewPickInteractor)
            stopPreviewBarPick(false);
        if (m_records)
            m_records->clearSelection();
        clearRecordHighlight();
        PickManager& picker = PickManager::instance();
        ensureSurfaceDraftTopology(picker.solidGrid());
        picker.activate(getPageType(), m_uuid, PickMode::Face);
        picker.setClickPickEnabled(getPageType(), m_uuid, true);
        picker.setBoxSelectEnabled(getPageType(), m_uuid, false);
        m_surfacePickActive = true;
    }
    if (m_surfacePickCheckBox)
    {
        const QSignalBlocker blocker(m_surfacePickCheckBox);
        m_surfacePickCheckBox->setChecked(true);
    }
}

void BarElementPlacementWidget::deactivateSurfacePick()
{
    if (m_surfacePickActive)
    {
        PickManager::instance().deactivate(getPageType(), m_uuid, PickMode::Face);
        m_surfacePickActive = false;
    }
    if (m_surfacePickCheckBox)
    {
        const QSignalBlocker blocker(m_surfacePickCheckBox);
        m_surfacePickCheckBox->setChecked(false);
    }
}

void BarElementPlacementWidget::handlePlacementModeChanged()
{
    stopPreviewBarPick(false);
    if (m_manualPickActive)
        finishCoordinatePick();

    if (m_pageActive)
    {
        if (isSurfaceSemiAuto())
        {
            deactivateSurfacePick();
            restoreSurfaceDraft();
        }
        else
        {
            if (m_surfacePreviewTimer)
                m_surfacePreviewTimer->stop();
            deactivateSurfacePick();
            if (!m_surfaceLayoutSeedFaces.isEmpty())
                rememberSurfaceDraft();
            PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Face);
        }
    }

    updatePlacementUi();
}

void BarElementPlacementWidget::updatePlacementUi()
{
    const bool semi = isSurfaceSemiAuto();
    const bool text = placementMode() == PlacementMode::TextFile;
    if (m_manualPanel)
        m_manualPanel->setVisible(!semi && !text);
    if (m_surfacePanel)
        m_surfacePanel->setVisible(semi);
    if (m_manualArrayPanel)
        m_manualArrayPanel->setVisible(!semi && !text);
    m_textPanel->setVisible(text);
    m_textStatus->setText(m_textBars.isEmpty() ? tr("尚未读取锚杆坐标")
        : tr("已读取 %1 根锚杆").arg(m_textBars.size()));
    if (m_createButton)
    {
        m_createButton->setEnabled(!text || !m_textBars.isEmpty());
        m_createButton->setText(semi || text ? QStringLiteral("生成锚杆")
                                     : QStringLiteral("添加锚杆"));
    }
    setActionStatus(QString());

    updateSurfacePickStatus();
    if (semi)
        scheduleSurfacePreview();
    else
        updatePreview();
}

void BarElementPlacementWidget::updateSurfacePickStatus()
{
    if (!m_surfaceStatus)
        return;

    const int selectedCount =
        (m_pageActive && isSurfaceSemiAuto())
            ? PickManager::instance()
                  .getIdList(getPageType(), m_uuid, PickMode::Face, GridKind::Solid)
                  .size()
            : 0;

    if (m_clearSurfaceButton)
        m_clearSurfaceButton->setEnabled(selectedCount > 0);

    if (selectedCount > 0)
    {
        m_surfaceStatus->setText(
            QStringLiteral("已选择 %1 个网格面")
                .arg(selectedCount));
    }
    else if (m_surfacePickActive)
    {
        m_surfaceStatus->setText(QStringLiteral("请在模型中点击施工面"));
    }
    else
    {
        m_surfaceStatus->setText(QStringLiteral("勾选“启用点选”后，在模型中选择施工面"));
    }
}

void BarElementPlacementWidget::applyWholeSurfacePick(vtkIdType seedFaceKey, bool selected)
{
    if (!m_pageActive || !isSurfaceSemiAuto() || !m_surfacePickActive ||
        !m_surfaceWholeFace || !m_surfaceWholeFace->isChecked())
        return;

    PickManager& picker = PickManager::instance();
    const QVector<vtkIdType> candidates = picker.connectedVisibleFacePatch(seedFaceKey, 8.0);
    if (candidates.size() <= 1)
        return;

    // “整片”只表示同一个连续平面，不能越过块体的棱边跑到相邻侧面。
    // PickManager 仍只负责给出候选面；Bar 页面在这里按 seed 面的真实几何平面再严格过滤一次。
    vtkUnstructuredGrid* grid = picker.solidGrid();
    if (!grid || !grid->GetPoints())
        return;

    auto faceGeometry = [&](vtkIdType faceKey,
                            std::array<double, 3>& center,
                            std::array<double, 3>& normal) -> bool
    {
        const vtkIdType cellId = picker.unpackFaceCellId(faceKey);
        const int localFaceId = picker.unpackFaceLocalId(faceKey);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            return false;
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell || cell->GetCellDimension() != 3 ||
            localFaceId < 0 || localFaceId >= cell->GetNumberOfFaces())
            return false;
        vtkCell* face = cell->GetFace(localFaceId);
        if (!face || face->GetNumberOfPoints() < 3)
            return false;

        center = {{0.0, 0.0, 0.0}};
        const vtkIdType npts = face->GetNumberOfPoints();
        QVector<std::array<double, 3>> pts;
        pts.reserve(int(npts));
        for (vtkIdType i = 0; i < npts; ++i)
        {
            double q[3]{};
            grid->GetPoint(face->GetPointId(i), q);
            pts.push_back({{q[0], q[1], q[2]}});
            center[0] += q[0] / double(npts);
            center[1] += q[1] / double(npts);
            center[2] += q[2] / double(npts);
        }

        normal = {{0.0, 0.0, 0.0}};
        for (int i = 0; i < pts.size(); ++i)
        {
            const auto& a = pts[i];
            const auto& b = pts[(i + 1) % pts.size()];
            normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
            normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
            normal[2] += (a[0] - b[0]) * (a[1] + b[1]);
        }
        const double n = std::sqrt(normal[0] * normal[0]
                                   + normal[1] * normal[1]
                                   + normal[2] * normal[2]);
        if (n <= kDirectionEpsilon)
            return false;
        normal[0] /= n;
        normal[1] /= n;
        normal[2] /= n;
        return true;
    };

    std::array<double, 3> seedCenter{};
    std::array<double, 3> seedNormal{};
    if (!faceGeometry(seedFaceKey, seedCenter, seedNormal))
        return;

    double bounds[6]{};
    grid->GetBounds(bounds);
    const double diagonal = std::sqrt(
        (bounds[1] - bounds[0]) * (bounds[1] - bounds[0])
        + (bounds[3] - bounds[2]) * (bounds[3] - bounds[2])
        + (bounds[5] - bounds[4]) * (bounds[5] - bounds[4]));
    const double planeTolerance = qMax(1.0e-8, diagonal * 1.0e-7);
    const double cosTolerance = std::cos(3.0 * 3.14159265358979323846 / 180.0);

    QVector<vtkIdType> patch;
    patch.reserve(candidates.size());
    for (vtkIdType key : candidates)
    {
        std::array<double, 3> center{};
        std::array<double, 3> normal{};
        if (!faceGeometry(key, center, normal))
            continue;

        const double ndot = std::abs(seedNormal[0] * normal[0]
                                     + seedNormal[1] * normal[1]
                                     + seedNormal[2] * normal[2]);
        if (ndot < cosTolerance)
            continue;

        const double dx = center[0] - seedCenter[0];
        const double dy = center[1] - seedCenter[1];
        const double dz = center[2] - seedCenter[2];
        const double planeDistance = std::abs(seedNormal[0] * dx
                                              + seedNormal[1] * dy
                                              + seedNormal[2] * dz);
        if (planeDistance > planeTolerance)
            continue;
        patch.push_back(key);
    }

    if (patch.size() <= 1)
        return;

    if (selected)
    {
        // 这次点击的面就是该区域的布置基准格。若同一区域已有旧 seed，先替换掉。
        QSet<vtkIdType> patchKeys;
        for (vtkIdType key : patch)
            patchKeys.insert(key);
        for (int i = m_surfaceLayoutSeedFaces.size() - 1; i >= 0; --i)
        {
            if (patchKeys.contains(m_surfaceLayoutSeedFaces[i]))
                m_surfaceLayoutSeedFaces.removeAt(i);
        }
        m_surfaceLayoutSeedFaces.push_back(seedFaceKey);

        // 保留之前已经选好的其它区域，把当前同一平面整片追加进去。
        picker.setSelectedFaceKeys(getPageType(), m_uuid, GridKind::Solid, patch, false);
    }
    else
    {
        // 用户在已选区域上再次单击：取消这一整片，同时删除该区域的基准格。
        QSet<vtkIdType> removeKeys;
        for (vtkIdType key : patch)
            removeKeys.insert(key);
        for (int i = m_surfaceLayoutSeedFaces.size() - 1; i >= 0; --i)
        {
            if (removeKeys.contains(m_surfaceLayoutSeedFaces[i]))
                m_surfaceLayoutSeedFaces.removeAt(i);
        }

        const QVector<vtkIdType> current = picker.getIdList(
            getPageType(), m_uuid, PickMode::Face, GridKind::Solid);
        QVector<vtkIdType> remaining;
        remaining.reserve(current.size());
        for (vtkIdType key : current)
        {
            if (!removeKeys.contains(key))
                remaining.push_back(key);
        }
        picker.setSelectedFaceKeys(getPageType(), m_uuid, GridKind::Solid, remaining, true);
    }
}

void BarElementPlacementWidget::scheduleSurfacePreview()
{
    if (!m_pageActive || !isSurfaceSemiAuto() || !m_surfacePreviewTimer)
        return;
    m_surfacePreviewTimer->start();
}

void BarElementPlacementWidget::clearSurfaceSelection()
{
    stopPreviewBarPick(false);
    m_surfaceLayoutSeedFaces.clear();
    m_surfaceDraftFaces.clear();
    m_surfaceDraftInvalidated = false;
    m_surfaceDirectionUserSet = false;
    PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Face);
    if (m_surfacePreviewTimer)
        m_surfacePreviewTimer->stop();
    updateSurfacePickStatus();
    updatePreview();
}

void BarElementPlacementWidget::rememberSurfaceDraft()
{
    auto* mesh = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (ensureSurfaceDraftTopology(mesh ? mesh->getVtkUnstructuredGridSolid().GetPointer() : nullptr))
        m_surfaceDraftFaces = PickManager::instance().getIdList(getPageType(), m_uuid, PickMode::Face, GridKind::Solid);
}

void BarElementPlacementWidget::restoreSurfaceDraft()
{
    auto& picker = PickManager::instance();
    if (ensureSurfaceDraftTopology(picker.solidGrid()) && !m_surfaceDraftFaces.isEmpty())
    {
        picker.setSelectedFaceKeys(getPageType(), m_uuid, GridKind::Solid, m_surfaceDraftFaces, true);
        m_surfaceDraftFaces.clear();
    }
}

bool BarElementPlacementWidget::ensureSurfaceDraftTopology(vtkUnstructuredGrid* grid)
{
    if (m_surfaceDraftTopology.matches(grid))
        return true;
    m_surfaceDraftTopology.capture(grid);
    if (m_surfaceDraftFaces.isEmpty() && m_surfaceLayoutSeedFaces.isEmpty())
        return grid != nullptr;

    m_surfaceDraftFaces.clear();
    m_surfaceLayoutSeedFaces.clear();
    m_surfaceOverrides.clear();
    m_surfaceDraftInvalidated = true;
    PickManager::instance().clearSelection(getPageType(), m_uuid, PickMode::Face);
    return false;
}

void BarElementPlacementWidget::importTextBars()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("读取锚杆坐标"), {}, tr("文本文件 (*.txt);;所有文件 (*)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        QMessageBox::warning(this, tr("读取锚杆坐标"), file.errorString());
        return;
    }

    QVector<PreviewBar> parsed;
    QTextStream stream(&file);
    static const QRegularExpression separator(QStringLiteral("[\\s,]+"));
    int lineNumber = 0;
    while (!stream.atEnd())
    {
        ++lineNumber;
        const QString line = stream.readLine().section(QLatin1Char('#'), 0, 0).trimmed();
        if (line.isEmpty())
            continue;
        QVector<double> values;
        for (const auto& token : line.split(separator, Qt::SkipEmptyParts))
        {
            bool ok = false;
            const double value = token.toDouble(&ok);
            values.push_back(ok ? value : std::numeric_limits<double>::quiet_NaN());
        }
        PreviewBar bar;
        if (!readBarEndpoints(values, bar.start, bar.end, bar.direction))
        {
            QMessageBox::warning(this, tr("读取锚杆坐标"),
                tr("第 %1 行无效。每行应填写两个端点的坐标，或填写起点、方向向量和长度。").arg(lineNumber));
            return;
        }
        parsed.push_back(std::move(bar));
    }
    if (parsed.isEmpty() || stream.status() != QTextStream::Ok)
    {
        QMessageBox::warning(this, tr("读取锚杆坐标"), tr("文件中没有可读取的锚杆坐标。"));
        return;
    }
    m_textBars = std::move(parsed);
    updatePlacementUi();
}

void BarElementPlacementWidget::beginPreviewBarPick()
{
    auto* interactor = m_visual ? m_visual->interactor() : nullptr;
    const bool hasAnyPreview =
        (m_previewPolyData && m_previewPolyData->GetNumberOfLines() > 0) ||
        (m_invalidPreviewPolyData && m_invalidPreviewPolyData->GetNumberOfLines() > 0);
    if (!m_pageActive || !isSurfaceSemiAuto() || !interactor || !m_visual->renderer() || !hasAnyPreview)
    {
        stopPreviewBarPick(false);
        return;
    }

    m_resumeSurfacePick = m_surfacePickActive;
    deactivateSurfacePick();
    m_previewPickInteractor = interactor;
    m_pickPreviewBarButton->setText(tr("取消定位"));

    vtkNew<vtkCallbackCommand> callback;
    callback->SetClientData(this);
    callback->SetCallback([](vtkObject* sender, unsigned long, void* data, void*) {
        auto* page = static_cast<BarElementPlacementWidget*>(data);
        auto* interactor = vtkRenderWindowInteractor::SafeDownCast(sender);
        if (interactor->GetAltKey() || interactor->GetControlKey() || interactor->GetShiftKey())
            return;
        const int* xy = interactor->GetEventPosition();
        const int row = page->previewBarAt(xy[0], xy[1]);
        if (row < 0)
            return;
        // Consume the press before the camera style grabs focus for a drag.
        interactor->GetCommand(page->m_previewPickObserver)->AbortFlagOn();
        QTimer::singleShot(0, page, [page, row] {
            if (page->m_pageActive && page->m_previewPickInteractor)
                page->editSurfaceBars(row);
        });
    });
    m_previewPickObserver = interactor->AddObserver(vtkCommand::LeftButtonPressEvent, callback, 1.1f);
}

void BarElementPlacementWidget::stopPreviewBarPick(bool resumeSurfacePick)
{
    if (m_previewPickInteractor)
    {
        m_previewPickInteractor->RemoveObserver(m_previewPickObserver);
        m_previewPickInteractor = nullptr;
    }
    const QSignalBlocker block(m_pickPreviewBarButton);
    m_pickPreviewBarButton->setChecked(false);
    m_pickPreviewBarButton->setText(tr("从模型选锚杆"));
    const bool resume = m_resumeSurfacePick;
    m_resumeSurfacePick = false;
    if (resume && resumeSurfacePick)
        activateSurfacePick();
}

int BarElementPlacementWidget::previewBarAt(int x, int y) const
{
    auto* renderer = m_visual ? m_visual->renderer() : nullptr;
    if (!renderer)
        return -1;

    int bestRow = -1;
    double bestDistanceSquared = 7.0 * 7.0;
    double bestDepth = std::numeric_limits<double>::infinity();

    auto scanPoly = [&](vtkPolyData* poly, vtkActor* actor, const QVector<int>& rowMap)
    {
        if (!poly || !actor || !actor->GetVisibility())
            return;
        auto* points = poly->GetPoints();
        if (!points)
            return;
        const auto project = [&](vtkIdType id, BarPoint& position) {
            double world[3];
            points->GetPoint(id, world);
            renderer->SetWorldPoint(world[0], world[1], world[2], 1.0);
            renderer->WorldToDisplay();
            renderer->GetDisplayPoint(position.data());
        };
        const int count = qMin(static_cast<int>(poly->GetNumberOfLines()), rowMap.size());
        for (int i = 0; i < count; ++i)
        {
            if (static_cast<vtkIdType>(i * 2 + 1) >= points->GetNumberOfPoints())
                break;
            BarPoint start{}, end{};
            project(static_cast<vtkIdType>(i) * 2, start);
            project(static_cast<vtkIdType>(i) * 2 + 1, end);
            const double dx = end[0] - start[0], dy = end[1] - start[1];
            const double lengthSquared = dx * dx + dy * dy;
            const double t = lengthSquared > 1.e-10
                ? std::clamp(((x - start[0]) * dx + (y - start[1]) * dy) / lengthSquared, 0.0, 1.0) : 0.0;
            const double depth = start[2] + (end[2] - start[2]) * t;
            const double px = x - (start[0] + dx * t), py = y - (start[1] + dy * t);
            const double distanceSquared = px * px + py * py;
            if (depth >= 0.0 && depth <= 1.0 &&
                (distanceSquared < bestDistanceSquared ||
                 (distanceSquared == bestDistanceSquared && depth < bestDepth)))
            {
                bestRow = rowMap.at(i);
                bestDistanceSquared = distanceSquared;
                bestDepth = depth;
            }
        }
    };

    scanPoly(m_previewPolyData, m_previewActor, m_validPreviewRows);
    scanPoly(m_invalidPreviewPolyData, m_invalidPreviewActor, m_invalidPreviewRows);
    return bestRow;
}

void BarElementPlacementWidget::editSurfaceBars(int initialRow)
{
    stopPreviewBarPick();
    if (m_surfacePreviewTimer)
        m_surfacePreviewTimer->stop();
    QString error;
    const auto bars = buildSurfaceBars(&error);
    if (bars.isEmpty())
    {
        QMessageBox::information(this, tr("单根参数"),
            error.isEmpty() ? tr("请先点选施工面。") : friendlyBarError(error));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("单根锚杆参数"));
    dialog.resize(700, 440);
    dialog.move(mapToGlobal(QPoint(0, 0)));
    auto* layout = new QVBoxLayout(&dialog);
    auto* table = new QTableWidget(bars.size(), 4, &dialog);
    table->setHorizontalHeaderLabels({tr("锚头坐标"), tr("长度"), tr("偏离法向 (°)"), tr("方位角 (°)")});
    table->horizontalHeaderItem(3)->setToolTip(tr("从 U 方向转向 V 方向的角度"));
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int i = 1; i <= 3; ++i)
        table->horizontalHeader()->setSectionResizeMode(i, QHeaderView::ResizeToContents);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    const BarPoint defaults{m_surfaceLength->value(), 0.0, 0.0};
    const auto format = [](double value) { return QString::number(value, 'g', 17); };
    for (int row = 0; row < bars.size(); ++row)
    {
        const auto& bar = bars.at(row);
        const auto& p = bar.start;
        auto* coordinate = new QTableWidgetItem(QStringLiteral("%1, %2, %3")
            .arg(p[0], 0, 'g', 10).arg(p[1], 0, 'g', 10).arg(p[2], 0, 'g', 10));
        coordinate->setToolTip(QStringLiteral("%1, %2, %3").arg(format(p[0]), format(p[1]), format(p[2])));
        coordinate->setFlags(coordinate->flags() & ~Qt::ItemIsEditable);
        table->setItem(row, 0, coordinate);
        const auto params = m_surfaceOverrides.value(bar.surfaceKey, defaults);
        for (int i = 0; i < 3; ++i)
            table->setItem(row, i + 1, new QTableWidgetItem(format(params[i])));
    }
    layout->addWidget(table);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* copy = buttons->addButton(tr("复制参数"), QDialogButtonBox::ActionRole);
    auto* apply = buttons->addButton(tr("统一赋给选中行"), QDialogButtonBox::ActionRole);
    auto* reset = buttons->addButton(tr("恢复所选默认值"), QDialogButtonBox::ActionRole);
    apply->setEnabled(false);
    layout->addWidget(buttons);
    QStringList copied;
    connect(copy, &QPushButton::clicked, &dialog, [&] {
        if (table->currentRow() < 0)
            return;
        copied.clear();
        for (int col = 1; col <= 3; ++col)
            copied.push_back(table->item(table->currentRow(), col)->text());
        apply->setEnabled(true);
    });
    const auto fillSelected = [&](const QStringList& values) {
        for (const auto& index : table->selectionModel()->selectedRows())
            for (int col = 1; col <= 3; ++col)
                table->item(index.row(), col)->setText(values[col - 1]);
    };
    connect(apply, &QPushButton::clicked, &dialog, [&] { fillSelected(copied); });
    connect(reset, &QPushButton::clicked, &dialog,
            [&] { fillSelected({format(defaults[0]), QStringLiteral("0"), QStringLiteral("0")}); });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        auto overrides = m_surfaceOverrides;
        for (int row = 0; row < bars.size(); ++row)
        {
            BarPoint params{};
            for (int i = 0; i < 3; ++i)
            {
                bool ok = false;
                params[i] = table->item(row, i + 1)->text().trimmed().toDouble(&ok);
                if (!ok)
                    params[i] = std::numeric_limits<double>::quiet_NaN();
            }
            if (!(params[0] > kDirectionEpsilon && params[0] <= 1.0e12 &&
                  params[1] >= 0.0 && params[1] <= 90.0 && std::isfinite(params[2])))
            {
                QMessageBox::warning(&dialog, tr("单根锚杆参数"),
                    tr("第 %1 行参数无效。长度必须大于零，偏离角须在 0–90° 之间，方位角须为数字。").arg(row + 1));
                return;
            }
            if (params == defaults)
                overrides.remove(bars[row].surfaceKey);
            else
                overrides.insert(bars[row].surfaceKey, params);
        }
        m_surfaceOverrides = std::move(overrides);
        dialog.accept();
    });
    if (m_records)
        m_records->clearSelection();
    connect(table, &QTableWidget::currentCellChanged, &dialog, [this, &bars](int row) {
        if (row >= 0 && row < bars.size())
            showPreviewBarHighlight(bars.at(row));
    });
    const int currentRow = qBound(0, initialRow, static_cast<int>(bars.size()) - 1);
    table->setCurrentCell(currentRow, 0);
    table->scrollToItem(table->item(currentRow, 0));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    clearRecordHighlight();
    if (accepted)
        updatePreview();
}

QVector<BarElementPlacementWidget::PreviewBar>
BarElementPlacementWidget::buildSurfaceBars(QString* errMsg, int* selectedFaceCount,
                                             int* selectedRegionCount)
{
    if (errMsg)
        errMsg->clear();
    if (selectedFaceCount)
        *selectedFaceCount = 0;
    if (selectedRegionCount)
        *selectedRegionCount = 0;

    QVector<PreviewBar> bars;
    m_surfaceGuideValid = false;
    PickManager& picker = PickManager::instance();
    vtkUnstructuredGrid* grid = picker.solidGrid();
    if (!grid || !grid->GetPoints())
    {
        if (errMsg)
            *errMsg = QStringLiteral("当前没有可用于区域布置的实体网格。");
        return bars;
    }
    if (!ensureSurfaceDraftTopology(grid))
        return bars;

    QVector<vtkIdType> faceKeys = picker.getIdList(
        getPageType(), m_uuid, PickMode::Face, GridKind::Solid);
    std::sort(faceKeys.begin(), faceKeys.end());
    if (selectedFaceCount)
        *selectedFaceCount = faceKeys.size();
    if (faceKeys.isEmpty())
        return bars;

    const double length = m_surfaceLength ? m_surfaceLength->value() : 0.0;
    const int intervalU = m_surfaceGridIntervalU ? m_surfaceGridIntervalU->value() : 1;
    const int intervalV = m_surfaceGridIntervalV ? m_surfaceGridIntervalV->value() : 1;
    const bool useSpacing = m_surfaceSpacingMode->currentIndex() == 1;
    const bool reverseDirection = m_surfaceDirectionMode->currentData().toInt() == 1;
    if (length <= kDirectionEpsilon)
    {
        if (errMsg)
            *errMsg = QStringLiteral("锚杆长度必须大于 0。");
        return bars;
    }

    struct FaceInfo
    {
        vtkIdType faceKey = -1;
        vtkIdType cellId = -1;
        int faceLocalId = -1;
        int vertexCount = 0;
        double p[4][3]{};
        std::array<double, 3> center{{0.0, 0.0, 0.0}};
        std::array<double, 3> inward{{0.0, 0.0, 0.0}};
        double areaWeight = 1.0;
    };

    QVector<FaceInfo> faces;
    faces.reserve(faceKeys.size());
    bool hasTriangleFace = false;

    for (vtkIdType faceKey : faceKeys)
    {
        const vtkIdType cellId = picker.unpackFaceCellId(faceKey);
        const int faceLocalId = picker.unpackFaceLocalId(faceKey);
        if (cellId < 0 || cellId >= grid->GetNumberOfCells())
            continue;

        vtkCell* cell = grid->GetCell(cellId);
        if (!cell || cell->GetCellDimension() != 3)
            continue;

        if (faceLocalId < 0 || faceLocalId >= cell->GetNumberOfFaces())
            continue;
        vtkCell* face = cell->GetFace(faceLocalId);
        const int nVerts = face ? static_cast<int>(face->GetNumberOfPoints()) : 0;
        if (!face || (nVerts != 3 && nVerts != 4))
            continue;
        if (nVerts == 3)
            hasTriangleFace = true;

        FaceInfo info;
        info.faceKey = faceKey;
        info.cellId = cellId;
        info.faceLocalId = faceLocalId;
        info.vertexCount = nVerts;

        for (int i = 0; i < nVerts; ++i)
        {
            grid->GetPoint(face->GetPointId(i), info.p[i]);
            for (int axis = 0; axis < 3; ++axis)
                info.center[axis] += info.p[i][axis] / static_cast<double>(nVerts);
        }

        double cellCenter[3]{};
        for (vtkIdType i = 0; i < cell->GetNumberOfPoints(); ++i)
        {
            double q[3]{};
            grid->GetPoint(cell->GetPointId(i), q);
            for (int axis = 0; axis < 3; ++axis)
                cellCenter[axis] += q[axis] / cell->GetNumberOfPoints();
        }

        const std::array<double, 3> e1{{info.p[1][0] - info.p[0][0],
                                        info.p[1][1] - info.p[0][1],
                                        info.p[1][2] - info.p[0][2]}};
        const std::array<double, 3> e2{{info.p[nVerts - 1][0] - info.p[0][0],
                                        info.p[nVerts - 1][1] - info.p[0][1],
                                        info.p[nVerts - 1][2] - info.p[0][2]}};
        std::array<double, 3> rawNormal{{e1[1] * e2[2] - e1[2] * e2[1],
                                         e1[2] * e2[0] - e1[0] * e2[2],
                                         e1[0] * e2[1] - e1[1] * e2[0]}};
        const double rawNorm = std::sqrt(rawNormal[0] * rawNormal[0]
                                         + rawNormal[1] * rawNormal[1]
                                         + rawNormal[2] * rawNormal[2]);
        if (rawNorm <= kDirectionEpsilon)
            continue;

        info.inward = normalized(rawNormal);
        info.areaWeight = (nVerts == 3) ? (0.5 * rawNorm) : rawNorm;
        const std::array<double, 3> towardCell{{cellCenter[0] - info.center[0],
                                                cellCenter[1] - info.center[1],
                                                cellCenter[2] - info.center[2]}};
        const double directionDot = info.inward[0] * towardCell[0]
                                    + info.inward[1] * towardCell[1]
                                    + info.inward[2] * towardCell[2];
        if (directionDot < 0.0)
        {
            for (double& value : info.inward)
                value = -value;
        }
        faces.push_back(info);
    }

    if (faces.isEmpty())
    {
        if (errMsg)
            *errMsg = QStringLiteral("没有找到可用于区域布置的有效三维实体表面。");
        return {};
    }

    // 含三角面（四面体/三棱柱/金字塔）时自动走“实际间排距”算法，避免因非结构网格报错。
    const bool effectiveUseSpacing = useSpacing || hasTriangleFace;

    double gridBounds[6]{};
    grid->GetBounds(gridBounds);
    const double gridDiagonal = std::sqrt(
        (gridBounds[1] - gridBounds[0]) * (gridBounds[1] - gridBounds[0])
        + (gridBounds[3] - gridBounds[2]) * (gridBounds[3] - gridBounds[2])
        + (gridBounds[5] - gridBounds[4]) * (gridBounds[5] - gridBounds[4]));
    const double edgeTolerance = qMax(1.0e-8, gridDiagonal * 1.0e-10);
    const auto pointKey = [edgeTolerance](const double p[3])
    {
        return QStringLiteral("%1,%2,%3")
            .arg(qRound64(p[0] / edgeTolerance))
            .arg(qRound64(p[1] / edgeTolerance))
            .arg(qRound64(p[2] / edgeTolerance));
    };
    const auto edgeKey = [&pointKey](const double a[3], const double b[3])
    {
        QString first = pointKey(a);
        QString second = pointKey(b);
        if (second < first)
            std::swap(first, second);
        return first + QLatin1Char('|') + second;
    };

    QHash<QString, QVector<int>> edgeOwners;
    for (int faceIndex = 0; faceIndex < faces.size(); ++faceIndex)
    {
        const int nv = faces[faceIndex].vertexCount;
        for (int edge = 0; edge < nv; ++edge)
        {
            edgeOwners[edgeKey(faces[faceIndex].p[edge],
                               faces[faceIndex].p[(edge + 1) % nv])]
                .push_back(faceIndex);
        }
    }

    // 按实际间排距允许平滑曲面（如洞室拱顶，相邻面夹角 <= 35°）归为同一区域，
    // 随后再按局部法向偏差自动切片，既不拒绝弯曲表面又保证间排距投影不畸变。
    const double kRegionCosTolerance = effectiveUseSpacing
        ? std::cos(35.0 * 3.14159265358979323846 / 180.0)
        : 0.9961946980917455; // cos(5 deg)
    QVector<QVector<int>> adjacency(faces.size());
    for (auto it = edgeOwners.constBegin(); it != edgeOwners.constEnd(); ++it)
    {
        const QVector<int>& owners = it.value();
        for (int i = 0; i < owners.size(); ++i)
        {
            for (int j = i + 1; j < owners.size(); ++j)
            {
                const FaceInfo& a = faces[owners[i]];
                const FaceInfo& b = faces[owners[j]];
                const double ndot = a.inward[0] * b.inward[0]
                                  + a.inward[1] * b.inward[1]
                                  + a.inward[2] * b.inward[2];
                if (ndot < kRegionCosTolerance)
                    continue;
                adjacency[owners[i]].push_back(owners[j]);
                adjacency[owners[j]].push_back(owners[i]);
            }
        }
    }

    QVector<QVector<int>> regions;
    QVector<bool> visited(faces.size(), false);
    const double kPatchMaxCos = std::cos(35.0 * 3.14159265358979323846 / 180.0);
    for (int seed = 0; seed < faces.size(); ++seed)
    {
        if (visited[seed])
            continue;
        const std::array<double, 3> seedNormal = faces[seed].inward;
        QVector<int> region;
        QVector<int> stack{seed};
        visited[seed] = true;
        while (!stack.isEmpty())
        {
            const int current = stack.takeLast();
            region.push_back(current);
            for (int next : adjacency[current])
            {
                if (visited[next])
                    continue;
                if (effectiveUseSpacing)
                {
                    const double d = seedNormal[0] * faces[next].inward[0]
                                   + seedNormal[1] * faces[next].inward[1]
                                   + seedNormal[2] * faces[next].inward[2];
                    if (d < kPatchMaxCos)
                        continue;
                }
                visited[next] = true;
                stack.push_back(next);
            }
        }
        regions.push_back(region);
    }
    if (selectedRegionCount)
        *selectedRegionCount = regions.size();

    const auto dot3 = [](const std::array<double, 3>& a,
                         const std::array<double, 3>& b)
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto buildLevels = [](QVector<double> values, double tolerance)
    {
        QVector<double> levels;
        if (values.isEmpty())
            return levels;
        std::sort(values.begin(), values.end());
        double sum = values.front();
        int count = 1;
        double center = values.front();
        for (int i = 1; i < values.size(); ++i)
        {
            if (std::abs(values[i] - center) <= tolerance)
            {
                sum += values[i];
                ++count;
                center = sum / count;
            }
            else
            {
                levels.push_back(center);
                sum = values[i];
                count = 1;
                center = values[i];
            }
        }
        levels.push_back(center);
        return levels;
    };
    const auto nearestLevel = [](double value, const QVector<double>& levels)
    {
        auto position = std::lower_bound(levels.cbegin(), levels.cend(), value);
        if (position != levels.cbegin() &&
            (position == levels.cend() || value - *(position - 1) <= *position - value))
            --position;
        return int(position - levels.cbegin());
    };

    for (const QVector<int>& region : regions)
    {
        if (region.isEmpty())
            continue;

        std::array<double, 3> regionNormal{{0.0, 0.0, 0.0}};
        for (int faceIndex : region)
        {
            const FaceInfo& face = faces[faceIndex];
            for (int axis = 0; axis < 3; ++axis)
                regionNormal[axis] += face.inward[axis] * face.areaWeight;
        }
        regionNormal = normalized(regionNormal);
        if (std::abs(regionNormal[0]) + std::abs(regionNormal[1])
                + std::abs(regionNormal[2]) <= kDirectionEpsilon)
        {
            if (errMsg)
                *errMsg = QStringLiteral("所选整片表面弯曲过大，请分成多个区域选择。");
            return {};
        }

        // 每个区域的两个网格方向直接来自“这次点击的 seed 面”的两组相邻边。
        // 不再用全局 Z 猜“横向/纵向”；用户在视图里直接看 U/V 方向。
        vtkIdType regionSeedFaceKey = -1;
        int regionSeedFaceIndex = -1;
        for (int seedIndex = m_surfaceLayoutSeedFaces.size() - 1; seedIndex >= 0; --seedIndex)
        {
            const vtkIdType seedFaceKey = m_surfaceLayoutSeedFaces[seedIndex];
            for (int faceIndex : region)
            {
                if (faces[faceIndex].faceKey == seedFaceKey)
                {
                    regionSeedFaceKey = seedFaceKey;
                    regionSeedFaceIndex = faceIndex;
                    break;
                }
            }
            if (regionSeedFaceIndex >= 0)
                break;
        }
        if (regionSeedFaceIndex < 0)
        {
            // 子曲面片或框选区域未必包含点击基准面，自动取该片首面作为基准。
            regionSeedFaceIndex = region.front();
            regionSeedFaceKey = faces[regionSeedFaceIndex].faceKey;
        }

        const FaceInfo& seedFace = faces[regionSeedFaceIndex];
        std::array<double, 3> edgeA{{seedFace.p[1][0] - seedFace.p[0][0],
                                     seedFace.p[1][1] - seedFace.p[0][1],
                                     seedFace.p[1][2] - seedFace.p[0][2]}};
        edgeA = normalized(edgeA);
        std::array<double, 3> edgeB{};
        if (seedFace.vertexCount == 4)
        {
            edgeB = normalized({seedFace.p[3][0] - seedFace.p[0][0],
                                seedFace.p[3][1] - seedFace.p[0][1],
                                seedFace.p[3][2] - seedFace.p[0][2]});
        }
        else
        {
            edgeB = normalized(perpendicular(seedFace.inward, edgeA));
        }
        if (std::abs(edgeA[0]) + std::abs(edgeA[1]) + std::abs(edgeA[2]) <= kDirectionEpsilon ||
            std::abs(edgeB[0]) + std::abs(edgeB[1]) + std::abs(edgeB[2]) <= kDirectionEpsilon)
        {
            if (errMsg)
                *errMsg = QStringLiteral("无法识别点击网格面的两个网格方向。");
            return {};
        }

        // 为了让同一片面上不同点击位置的 U/V 方向尽量稳定：
        // 有明显竖向分量时，V 取更接近全局 Z 的那组边；水平面则 U 取更接近全局 X 的那组边。
        const std::array<double, 3> globalZ{{0.0, 0.0, 1.0}};
        const std::array<double, 3> globalX{{1.0, 0.0, 0.0}};
        std::array<double, 3> horizontal{}; // UI：U 向
        std::array<double, 3> vertical{};   // UI：V 向
        const double zA = std::abs(dot3(edgeA, globalZ));
        const double zB = std::abs(dot3(edgeB, globalZ));
        if (qMax(zA, zB) > 0.25)
        {
            if (zA >= zB)
            {
                vertical = edgeA;
                horizontal = edgeB;
            }
            else
            {
                vertical = edgeB;
                horizontal = edgeA;
            }
        }
        else
        {
            const double xA = std::abs(dot3(edgeA, globalX));
            const double xB = std::abs(dot3(edgeB, globalX));
            if (xA >= xB)
            {
                horizontal = edgeA;
                vertical = edgeB;
            }
            else
            {
                horizontal = edgeB;
                vertical = edgeA;
            }
        }

        const auto appendBar = [&](const FaceInfo& face, const BarPoint& start) {
            if (bars.size() >= kMaxSemiAutoBars)
            {
                if (errMsg)
                    *errMsg = tr("当前区域将生成超过 %1 根锚杆，请增大间距或排距。").arg(kMaxSemiAutoBars);
                return false;
            }
            PreviewBar bar;
            bar.start = start;
            bar.surfaceKey = QStringLiteral("%1/%2/%3/%4").arg(face.faceKey)
                .arg(start[0], 0, 'g', 17).arg(start[1], 0, 'g', 17).arg(start[2], 0, 'g', 17);
            const auto params = m_surfaceOverrides.value(bar.surfaceKey, BarPoint{length, 0.0, 0.0});
            BarPoint normal = face.inward;
            if (reverseDirection)
                for (double& v : normal)
                    v = -v;
            bar.direction = normal;
            if (params[1] != 0.0)
            {
                BarPoint v = normalized(perpendicular(normal, horizontal));
                const BarPoint u = perpendicular(v, normal);
                if (dot3(v, vertical) < 0.0)
                    for (double& component : v)
                        component = -component;
                constexpr double radiansPerDegree = 0.017453292519943295;
                const double tilt = params[1] * radiansPerDegree;
                const double azimuth = std::remainder(params[2], 360.0) * radiansPerDegree;
                const double alongU = std::sin(tilt) * std::cos(azimuth);
                const double alongV = std::sin(tilt) * std::sin(azimuth);
                for (int axis = 0; axis < 3; ++axis)
                    bar.direction[axis] = std::cos(tilt) * normal[axis] + alongU * u[axis] + alongV * v[axis];
            }
            for (int axis = 0; axis < 3; ++axis)
                bar.end[axis] = bar.start[axis] + params[0] * bar.direction[axis];
            bars.push_back(std::move(bar));
            return true;
        };
        const auto setGuide = [&](double scale) {
            if (!m_surfaceLayoutSeedFaces.isEmpty() && regionSeedFaceKey == m_surfaceLayoutSeedFaces.last())
            {
                m_surfaceGuideValid = true;
                m_surfaceGuideOrigin = seedFace.center;
                m_surfaceGuideNormal = seedFace.inward;
                m_surfaceGuideU = horizontal;
                m_surfaceGuideV = vertical;
                m_surfaceGuideScale = scale;
            }
        };

        if (effectiveUseSpacing)
        {
            const auto uAxis = normalized(perpendicular(perpendicular(regionNormal, horizontal), regionNormal));
            if (uAxis == BarPoint{})
            {
                if (errMsg)
                    *errMsg = tr("无法确定该施工面的布置方向。");
                return {};
            }
            auto vAxis = perpendicular(regionNormal, uAxis);
            if (dot3(vAxis, vertical) < 0.0)
                for (double& v : vAxis)
                    v = -v;
            horizontal = uAxis;
            vertical = vAxis;
            const double edgeScale = qMax(pointDistance(seedFace.p[0], seedFace.p[1]),
                                          pointDistance(seedFace.p[0], seedFace.p[seedFace.vertexCount - 1]));
            setGuide(edgeScale * 2.4);
            // 当用户停留在“按网格间隔”但选中了三角面时，按平均边长 × 间隔自动折算为实际间排距。
            double spacingU = m_surfaceSpacingU->value();
            double spacingV = m_surfaceSpacingV->value();
            if (!useSpacing)
            {
                double avgEdge = 0.0;
                int edgeCount = 0;
                for (int faceIndex : region)
                {
                    const auto& f = faces[faceIndex];
                    for (int e = 0; e < f.vertexCount; ++e)
                    {
                        avgEdge += pointDistance(f.p[e], f.p[(e + 1) % f.vertexCount]);
                        ++edgeCount;
                    }
                }
                const double baseEdge = edgeCount > 0 ? qMax(1.0e-4, avgEdge / edgeCount) : 1.0;
                spacingU = baseEdge * intervalU;
                spacingV = baseEdge * intervalV;
            }
            QSet<QPair<qint64, qint64>> placed;
            constexpr double epsilon = 1.0e-8;
            for (int faceIndex : region)
            {
                const auto& face = faces[faceIndex];
                const int nv = face.vertexCount;
                std::array<QPointF, 4> uv{};
                for (int i = 0; i < nv; ++i)
                {
                    BarPoint p{};
                    for (int axis = 0; axis < 3; ++axis)
                        p[axis] = face.p[i][axis] - seedFace.center[axis];
                    uv[i] = QPointF(dot3(p, uAxis) / spacingU, dot3(p, vAxis) / spacingV);
                }
                const auto uBounds = std::minmax_element(uv.begin(), uv.begin() + nv,
                    [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
                const auto vBounds = std::minmax_element(uv.begin(), uv.begin() + nv,
                    [](const QPointF& a, const QPointF& b) { return a.y() < b.y(); });
                const double u0 = uBounds.first->x(), u1 = uBounds.second->x();
                const double v0 = vBounds.first->y(), v1 = vBounds.second->y();
                constexpr double exactIntegerLimit = 4.0e15;
                if (!(u0 >= -exactIntegerLimit && u1 <= exactIntegerLimit &&
                      v0 >= -exactIntegerLimit && v1 <= exactIntegerLimit))
                {
                    if (errMsg)
                        *errMsg = tr("间排距相对于区域尺寸过小，请增大间距或排距。");
                    return {};
                }
                // Scan the narrower axis and clip each row to the polygon's edges.
                const bool scanV = (v1 - v0) <= (u1 - u0);
                const auto rowOf = [scanV](const QPointF& p) { return scanV ? p.y() : p.x(); };
                const auto colOf = [scanV](const QPointF& p) { return scanV ? p.x() : p.y(); };
                const auto first = static_cast<qint64>(std::ceil((scanV ? v0 : u0) - epsilon));
                const auto last = static_cast<qint64>(std::floor((scanV ? v1 : u1) + epsilon));
                for (qint64 row = first; row <= last; ++row)
                {
                    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
                    for (int i = 0; i < nv; ++i)
                    {
                        const QPointF& a = uv[i];
                        const QPointF& b = uv[(i + 1) % nv];
                        const double ra = rowOf(a), rb = rowOf(b);
                        if (row < qMin(ra, rb) - epsilon || row > qMax(ra, rb) + epsilon)
                            continue;
                        const double ca = colOf(a), cb = colOf(b);
                        if (std::abs(rb - ra) <= epsilon)
                        {
                            lo = qMin(lo, qMin(ca, cb));
                            hi = qMax(hi, qMax(ca, cb));
                        }
                        else
                        {
                            const double t = std::clamp((row - ra) / (rb - ra), 0.0, 1.0);
                            const double column = ca + (cb - ca) * t;
                            lo = qMin(lo, column);
                            hi = qMax(hi, column);
                        }
                    }
                    if (lo > hi)
                        continue;
                    const auto firstCol = static_cast<qint64>(std::ceil(lo - epsilon));
                    const auto lastCol = static_cast<qint64>(std::floor(hi + epsilon));
                    for (qint64 col = firstCol; col <= lastCol; ++col)
                    {
                        const QPair<qint64, qint64> index = scanV ? qMakePair(col, row) : qMakePair(row, col);
                        BarPoint start{};
                        if (placed.contains(index) || !pointOnPolygon(QPointF(index.first, index.second), uv, nv, face.p, start))
                            continue;
                        if (!appendBar(face, start))
                            return {};
                        placed.insert(index);
                    }
                }
            }
            continue;
        }

        QVector<double> uValues;
        QVector<double> vValues;
        uValues.reserve(region.size());
        vValues.reserve(region.size());
        double avgSpanU = 0.0;
        double avgSpanV = 0.0;

        struct IndexedFace
        {
            int faceIndex = -1;
            double u = 0.0;
            double v = 0.0;
        };
        QVector<IndexedFace> indexedFaces;
        indexedFaces.reserve(region.size());

        for (int faceIndex : region)
        {
            const FaceInfo& face = faces[faceIndex];
            const std::array<double, 3> c = face.center;
            const double u = dot3(c, horizontal);
            const double v = dot3(c, vertical);
            uValues.push_back(u);
            vValues.push_back(v);

            double minU = std::numeric_limits<double>::max();
            double maxU = -std::numeric_limits<double>::max();
            double minV = std::numeric_limits<double>::max();
            double maxV = -std::numeric_limits<double>::max();
            for (int p = 0; p < 4; ++p)
            {
                const std::array<double, 3> q{{face.p[p][0], face.p[p][1], face.p[p][2]}};
                const double pu = dot3(q, horizontal);
                const double pv = dot3(q, vertical);
                minU = qMin(minU, pu);
                maxU = qMax(maxU, pu);
                minV = qMin(minV, pv);
                maxV = qMax(maxV, pv);
            }
            avgSpanU += qMax(0.0, maxU - minU);
            avgSpanV += qMax(0.0, maxV - minV);
            indexedFaces.push_back(IndexedFace{faceIndex, u, v});
        }

        const double regionFaceCount = static_cast<double>(region.size());
        avgSpanU /= regionFaceCount;
        avgSpanV /= regionFaceCount;
        const double toleranceU = qMax(gridDiagonal * 1.0e-9, avgSpanU * 0.25);
        const double toleranceV = qMax(gridDiagonal * 1.0e-9, avgSpanV * 0.25);
        const QVector<double> columns = buildLevels(uValues, toleranceU);
        const QVector<double> rows = buildLevels(vValues, toleranceV);

        // 网格间隔从本区域这次实际点击的 seed 面起算。
        int seedColumn = -1;
        int seedRow = -1;
        for (const IndexedFace& indexed : indexedFaces)
        {
            if (faces[indexed.faceIndex].faceKey != regionSeedFaceKey)
                continue;
            seedColumn = nearestLevel(indexed.u, columns);
            seedRow = nearestLevel(indexed.v, rows);
            break;
        }
        if (seedColumn < 0 || seedRow < 0)
        {
            if (errMsg)
                *errMsg = QStringLiteral("无法定位本次点击的基准网格面。");
            return {};
        }

        setGuide(qMax(avgSpanU, avgSpanV) * 2.4);

        for (const IndexedFace& indexed : indexedFaces)
        {
            const int column = nearestLevel(indexed.u, columns);
            const int row = nearestLevel(indexed.v, rows);
            const int deltaColumn = std::abs(column - seedColumn);
            const int deltaRow = std::abs(row - seedRow);
            if (deltaColumn % intervalU != 0 || deltaRow % intervalV != 0)
                continue;

            const FaceInfo& face = faces[indexed.faceIndex];
            if (!appendBar(face, face.center))
                return {};
        }
    }

    return bars;
}

void BarElementPlacementWidget::beginCoordinatePick(PickTarget target)
{
    if (placementMode() != PlacementMode::Manual || !m_pageActive)
        return;

    if (m_manualPickActive && m_pickTarget == target)
    {
        finishCoordinatePick();
        setPickStatus(QString());
        return;
    }
    if (m_manualPickActive)
        finishCoordinatePick();

    if (m_records)
        m_records->clearSelection();
    clearRecordHighlight();

    PickManager& picker = PickManager::instance();
    picker.activate(getPageType(), m_uuid, PickMode::Node);
    picker.setBoxSelectEnabled(getPageType(), m_uuid, false);
    picker.setClickPickEnabled(getPageType(), m_uuid, true);
    picker.clearSelection(getPageType(), m_uuid, PickMode::Node);
    m_manualPickActive = true;

    m_pickTarget = target;
    m_pickStartButton->setText(target == PickTarget::Start ? QStringLiteral("取消选择")
                                                           : QStringLiteral("从模型选择"));
    m_pickEndButton->setText(target == PickTarget::End ? QStringLiteral("取消选择")
                                                       : QStringLiteral("从模型选择"));
    m_pickDirectionButton->setText(target == PickTarget::DirectionPoint
                                       ? QStringLiteral("取消选择")
                                       : QStringLiteral("从模型选择方向"));

    if (target == PickTarget::Start)
        setPickStatus(QStringLiteral("请在模型中点击锚头位置"));
    else if (target == PickTarget::End)
        setPickStatus(QStringLiteral("请在模型中点击锚固端位置"));
    else
        setPickStatus(QStringLiteral("请在模型中点击锚杆朝向的一侧"));
}

void BarElementPlacementWidget::finishCoordinatePick()
{
    if (m_manualPickActive)
    {
        PickManager& picker = PickManager::instance();
        picker.clearSelection(getPageType(), m_uuid, PickMode::Node);
        picker.deactivate(getPageType(), m_uuid, PickMode::Node);
        m_manualPickActive = false;
    }

    m_pickTarget = PickTarget::None;
    if (m_pickStartButton)
    {
        m_pickStartButton->setEnabled(true);
        m_pickStartButton->setText(QStringLiteral("从模型选择"));
    }
    if (m_pickEndButton)
    {
        m_pickEndButton->setEnabled(true);
        m_pickEndButton->setText(QStringLiteral("从模型选择"));
    }
    if (m_pickDirectionButton)
    {
        m_pickDirectionButton->setEnabled(true);
        m_pickDirectionButton->setText(QStringLiteral("从模型选择方向"));
    }
}

void BarElementPlacementWidget::applyPickedCoordinate(int nodeId,
                                                       double x, double y, double z)
{
    Q_UNUSED(nodeId);
    if (m_pickTarget == PickTarget::None)
        return;

    const PickTarget target = m_pickTarget;
    const double xyz[3] = {x, y, z};
    if (target == PickTarget::DirectionPoint)
    {
        const double dx = x - m_start[0]->value();
        const double dy = y - m_start[1]->value();
        const double dz = z - m_start[2]->value();
        const double norm = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (norm <= kDirectionEpsilon)
        {
            finishCoordinatePick();
            setPickStatus(QStringLiteral("方向参考点不能与锚头重合"));
            return;
        }
        const double direction[3] = {dx / norm, dy / norm, dz / norm};
        for (int axis = 0; axis < 3; ++axis)
            m_direction[axis]->setValue(direction[axis]);
        updateEndFromLengthDirection(false);
    }
    else
    {
        QDoubleSpinBox** coordinate = target == PickTarget::Start ? m_start : m_end;
        for (int axis = 0; axis < 3; ++axis)
            coordinate[axis]->setValue(xyz[axis]);
        if (target == PickTarget::Start &&
            definitionMode() == DefinitionMode::HeadLengthDirection)
        {
            // 若按当前默认方向沿杆长延伸会伸出实体网格，则自动推断朝向围岩内部的方向；
            // 若当前方向已指向实体内部（例如用户或自动化用例显式指定了方向），则保持不动。
            const double len = m_length ? m_length->value() : 0.0;
            const std::array<double, 3> curDir = normalized({
                m_direction[0]->value(), m_direction[1]->value(), m_direction[2]->value()});
            if (len > kDirectionEpsilon && curDir != BarPoint{})
            {
                const double probeLen = qMin(len, 0.25);
                const double curProbe[3] = {
                    xyz[0] + probeLen * curDir[0],
                    xyz[1] + probeLen * curDir[1],
                    xyz[2] + probeLen * curDir[2]};
                if (!isPointInsideSolid(curProbe, 0.005))
                {
                    std::array<double, 3> inferred{};
                    if (tryInferInwardDirection(xyz, inferred))
                    {
                        const double infProbe[3] = {
                            xyz[0] + probeLen * inferred[0],
                            xyz[1] + probeLen * inferred[1],
                            xyz[2] + probeLen * inferred[2]};
                        if (isPointInsideSolid(infProbe, 0.005))
                        {
                            for (int axis = 0; axis < 3; ++axis)
                            {
                                const QSignalBlocker blocker(m_direction[axis]);
                                m_direction[axis]->setValue(inferred[axis]);
                            }
                        }
                    }
                }
            }
            updateEndFromLengthDirection(false);
        }
    }

    finishCoordinatePick();

    if (target == PickTarget::Start)
    {
        setPickStatus(definitionMode() == DefinitionMode::TwoPoints
                          ? QStringLiteral("已获取锚头，请继续选择锚固端")
                          : QStringLiteral("已获取锚头"));
    }
    else if (target == PickTarget::End)
    {
        setPickStatus(QStringLiteral("端点已确定"));
    }
    else
    {
        setPickStatus(QStringLiteral("方向已更新"));
    }
    updateLengthLabel();
}

void BarElementPlacementWidget::updateDefinitionUi()
{
    if (m_pickTarget != PickTarget::None)
        finishCoordinatePick();
    const bool byDirection = definitionMode() == DefinitionMode::HeadLengthDirection;
    m_lengthDirectionPanel->setVisible(byDirection);
    m_pickEndButton->setVisible(!byDirection);
    m_endRowLabel->setText(byDirection ? QStringLiteral("锚固端（计算）")
                                      : QStringLiteral("锚固端位置"));
    for (auto* spin : m_end)
        spin->setEnabled(!byDirection);

    if (byDirection)
        updateEndFromLengthDirection(false);
    updateLengthLabel();
    setPickStatus(QString());
}

bool BarElementPlacementWidget::updateEndFromLengthDirection(bool showWarning)
{
    if (!m_length || !m_direction[0])
        return false;

    const double vector[3] = {m_direction[0]->value(),
                              m_direction[1]->value(),
                              m_direction[2]->value()};
    const double norm = std::sqrt(vector[0] * vector[0] + vector[1] * vector[1]
                                  + vector[2] * vector[2]);
    if (norm <= kDirectionEpsilon)
    {
        if (showWarning)
            QMessageBox::warning(this, QStringLiteral("锚杆方向"), QStringLiteral("方向向量不能为零。"));
        if (m_lengthLabel)
            m_lengthLabel->setText(QStringLiteral("当前方向无效"));
        return false;
    }

    const double length = m_length->value();
    if (length <= kDirectionEpsilon)
    {
        if (showWarning)
            QMessageBox::warning(this, QStringLiteral("锚杆长度"), QStringLiteral("锚杆长度必须大于 0。"));
        return false;
    }

    for (int axis = 0; axis < 3; ++axis)
    {
        const QSignalBlocker blocker(m_end[axis]);
        m_end[axis]->setValue(m_start[axis]->value() + length * vector[axis] / norm);
    }
    updateLengthLabel();
    return true;
}

void BarElementPlacementWidget::updateLengthLabel()
{
    if (!m_lengthLabel || !m_start[0] || !m_end[0])
        return;
    const double dx = m_end[0]->value() - m_start[0]->value();
    const double dy = m_end[1]->value() - m_start[1]->value();
    const double dz = m_end[2]->value() - m_start[2]->value();
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    m_lengthLabel->setText(QStringLiteral("锚杆长度  %1").arg(QString::number(length, 'g', 10)));
    updatePreview();
}

void BarElementPlacementWidget::setPickStatus(const QString& text)
{
    if (!m_pickStatus)
        return;
    m_pickStatus->setText(text);
    m_pickStatus->setVisible(!text.trimmed().isEmpty());
}

void BarElementPlacementWidget::setActionStatus(const QString& text)
{
    if (!m_actionStatus)
        return;
    m_actionStatus->setText(text);
    m_actionStatus->setVisible(!text.trimmed().isEmpty());
}

void BarElementPlacementWidget::updateArrayUi()
{
    if (!m_arrayMode || !m_arrayRow)
        return;
    m_arrayRow->setVisible(m_arrayMode->currentData().toInt() == 1);
    updatePreview();
}

std::array<double, 3> BarElementPlacementWidget::currentArrayOffset() const
{
    std::array<double, 3> offset{{0.0, 0.0, 0.0}};
    if (!m_arrayMode || m_arrayMode->currentData().toInt() == 0)
        return offset;

    const double spacing = m_arraySpacing->value();
    const int axis = m_arrayAxis->currentData().toInt();
    if (axis >= 0 && axis <= 2)
    {
        offset[axis] = spacing;
        return offset;
    }

    if (axis == kLegacyDirectionData)
    {
        for (int i = 0; i < 3; ++i)
            offset[i] = m_legacyArrayDirection[i] * spacing;
    }
    return offset;
}

void BarElementPlacementWidget::loadLegacyArrayOffset(const QJsonArray& values)
{
    std::array<double, 3> offset{{0.0, 0.0, 0.0}};
    for (int axis = 0; axis < 3 && axis < values.size(); ++axis)
        offset[axis] = values.at(axis).toDouble();

    const double length = std::sqrt(offset[0] * offset[0] + offset[1] * offset[1]
                                    + offset[2] * offset[2]);
    if (length <= 1.0e-12)
    {
        m_arraySpacing->setValue(1.0);
        m_arrayAxis->setCurrentIndex(0);
        m_legacyArrayDirection = {{0.0, 0.0, 0.0}};
        return;
    }

    m_arraySpacing->setValue(length);
    int nonZero = 0;
    int exactAxis = -1;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (std::abs(offset[axis]) > 1.0e-12)
        {
            ++nonZero;
            exactAxis = axis;
        }
    }

    if (nonZero == 1 && offset[exactAxis] > 0.0)
    {
        m_arrayAxis->setCurrentIndex(exactAxis);
        m_legacyArrayDirection = {{0.0, 0.0, 0.0}};
        return;
    }

    m_legacyArrayDirection = {{offset[0] / length, offset[1] / length, offset[2] / length}};
    if (m_arrayAxis->findData(kLegacyDirectionData) < 0)
        m_arrayAxis->addItem(QStringLiteral("原工程偏移方向"), kLegacyDirectionData);
    m_arrayAxis->setCurrentIndex(m_arrayAxis->findData(kLegacyDirectionData));
}

void BarElementPlacementWidget::initializeMaterialNumber()
{
    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!service)
        return;

    const auto records = service->barElementRecords();
    for (const BarElementRecordInfo& record : records)
    {
        if (!record.placementUuid.trimmed().isEmpty() && record.placementUuid == m_uuid &&
            record.matype >= 3 && record.matype <= 300)
        {
            m_assignedMatype = record.matype;
            refreshMaterialOptions();
            return;
        }
    }

    const QSet<int> usedByGrid = service->getAvailableMatypes();
    if (m_assignedMatype >= 3 && m_assignedMatype <= 300 &&
        !usedByGrid.contains(m_assignedMatype))
    {
        refreshMaterialOptions();
        return;
    }

    QSet<int> unavailable = usedByGrid;
    if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        const QMap<int, QString> configured = materialService->calculationMaterialLabels();
        for (auto it = configured.constBegin(); it != configured.constEnd(); ++it)
        {
            if (it.key() >= 3 && it.key() <= 300)
                unavailable.insert(it.key());
        }
    }

    m_assignedMatype = 0;
    for (int candidate = 3; candidate <= 300; ++candidate)
    {
        if (!unavailable.contains(candidate))
        {
            m_assignedMatype = candidate;
            break;
        }
    }
    refreshMaterialOptions();
}

void BarElementPlacementWidget::refreshMaterialOptions()
{
    if (!m_materialCombo)
        return;
    const QSignalBlocker blocker(m_materialCombo);
    const QString prevEntryId = m_selectedMaterialEntryId;
    m_materialCombo->clear();

    const QString autoLabel = (m_assignedMatype >= 3 && m_assignedMatype <= 300)
                                  ? QStringLiteral("自动分配（编号 %1）").arg(m_assignedMatype)
                                  : QStringLiteral("自动分配");
    m_materialCombo->addItem(autoLabel, QString());
    m_materialCombo->setItemData(0, 0, Qt::UserRole + 1);

    int targetIdx = 0;
    if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        const auto options = materialService->barMaterialOptions();
        for (const BarMaterialOption& opt : options)
        {
            const QString label = opt.canonicalMatype >= 3
                                      ? QStringLiteral("%1（编号 %2）").arg(opt.name).arg(opt.canonicalMatype)
                                      : QStringLiteral("%1（待绑定）").arg(opt.name);
            const int idx = m_materialCombo->count();
            m_materialCombo->addItem(label, opt.entryId);
            m_materialCombo->setItemData(idx, opt.canonicalMatype, Qt::UserRole + 1);

            if (!prevEntryId.isEmpty() && opt.entryId == prevEntryId)
                targetIdx = idx;
            else if (prevEntryId.isEmpty() && targetIdx == 0 &&
                     m_assignedMatype >= 3 && opt.canonicalMatype == m_assignedMatype)
            {
                targetIdx = idx;
            }
        }
    }

    m_materialCombo->setCurrentIndex(targetIdx);
    m_selectedMaterialEntryId = m_materialCombo->itemData(targetIdx, Qt::UserRole).toString();
    const int selectedMatype = m_materialCombo->itemData(targetIdx, Qt::UserRole + 1).toInt();
    if (selectedMatype >= 3 && selectedMatype <= 300)
        m_assignedMatype = selectedMatype;
}

int BarElementPlacementWidget::resolveMaterialNumberForCreate(QString* outMaterialEntryToBind)
{
    if (outMaterialEntryToBind)
        outMaterialEntryToBind->clear();
    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!service)
        return 0;

    if (m_materialCombo && m_materialCombo->currentIndex() > 0)
    {
        const QString entryId = m_materialCombo->currentData(Qt::UserRole).toString();
        const int canonicalMatype = m_materialCombo->currentData(Qt::UserRole + 1).toInt();
        if (canonicalMatype >= 3 && canonicalMatype <= 300)
        {
            m_assignedMatype = canonicalMatype;
            return canonicalMatype;
        }
        if (outMaterialEntryToBind && !entryId.isEmpty())
            *outMaterialEntryToBind = entryId;
    }

    const auto records = service->barElementRecords();
    for (const BarElementRecordInfo& record : records)
    {
        if (!record.placementUuid.trimmed().isEmpty() && record.placementUuid == m_uuid &&
            record.matype >= 3 && record.matype <= 300 &&
            (!outMaterialEntryToBind || outMaterialEntryToBind->isEmpty()))
        {
            m_assignedMatype = record.matype;
            return m_assignedMatype;
        }
    }

    const QSet<int> usedByGrid = service->getAvailableMatypes();
    if (m_assignedMatype >= 3 && m_assignedMatype <= 300 &&
        !usedByGrid.contains(m_assignedMatype))
    {
        return m_assignedMatype;
    }

    QSet<int> unavailable = usedByGrid;
    if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        const QMap<int, QString> configured = materialService->calculationMaterialLabels();
        for (auto it = configured.constBegin(); it != configured.constEnd(); ++it)
        {
            if (it.key() >= 3 && it.key() <= 300)
                unavailable.insert(it.key());
        }
    }

    for (int candidate = 3; candidate <= 300; ++candidate)
    {
        if (!unavailable.contains(candidate))
        {
            m_assignedMatype = candidate;
            return candidate;
        }
    }
    return 0;
}

void BarElementPlacementWidget::updateMaterialStatus()
{
    refreshMaterialOptions();
}

QString BarElementPlacementWidget::previewPropId(const QString& suffix) const
{
    return QStringLiteral("mesh.bar-placement.%1.%2").arg(m_uuid, suffix);
}

void BarElementPlacementWidget::ensureRecordHighlightActor()
{
    if (!m_visual)
        m_visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!m_visual || m_recordHighlightActor)
        return;

    m_recordHighlightPolyData = vtkSmartPointer<vtkPolyData>::New();
    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputData(m_recordHighlightPolyData);
    mapper->ScalarVisibilityOff();
    mapper->SetResolveCoincidentTopologyToPolygonOffset();
    mapper->SetRelativeCoincidentTopologyLineOffsetParameters(-1.0, -8.0);

    m_recordHighlightActor = vtkSmartPointer<vtkActor>::New();
    m_recordHighlightActor->SetMapper(mapper);
    m_recordHighlightActor->PickableOff();
    m_recordHighlightActor->SetVisibility(false);
    auto* property = m_recordHighlightActor->GetProperty();
    property->SetColor(1.0, 0.82, 0.08);
    property->SetLineWidth(3.4);
    property->SetPointSize(8.0);
    property->RenderLinesAsTubesOn();
    property->RenderPointsAsSpheresOn();
    property->LightingOff();
    property->SetOpacity(1.0);

    m_visual->addProp(previewPropId(QStringLiteral("record-highlight")),
                      m_recordHighlightActor, QStringLiteral("网格"),
                      QStringLiteral("选中锚杆"), false, false);
}

void BarElementPlacementWidget::showRecordHighlight(int recordId)
{
    ensureRecordHighlightActor();
    if (!m_recordHighlightActor || !m_recordHighlightPolyData || recordId <= 0)
    {
        clearRecordHighlight();
        return;
    }

    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    vtkUnstructuredGrid* grid = service ? service->getVtkUnstructuredGrid().GetPointer() : nullptr;
    vtkDataArray* recordIds = grid && grid->GetCellData()
                                  ? grid->GetCellData()->GetArray("BAR_GROUP")
                                  : nullptr;
    if (!grid || !grid->GetPoints() || !recordIds)
    {
        clearRecordHighlight();
        return;
    }

    auto points = vtkSmartPointer<vtkPoints>::New();
    auto lines = vtkSmartPointer<vtkCellArray>::New();
    auto verts = vtkSmartPointer<vtkCellArray>::New();
    int highlightedBars = 0;
    for (vtkIdType cellId = 0; cellId < grid->GetNumberOfCells(); ++cellId)
    {
        if (cellId >= recordIds->GetNumberOfTuples() ||
            static_cast<int>(recordIds->GetTuple1(cellId)) != recordId)
        {
            continue;
        }

        vtkCell* cell = grid->GetCell(cellId);
        if (!cell || cell->GetCellDimension() != 1 || !cell->GetPointIds() ||
            cell->GetPointIds()->GetNumberOfIds() < 2)
        {
            continue;
        }

        QVector<vtkIdType> highlightPointIds;
        highlightPointIds.reserve(cell->GetPointIds()->GetNumberOfIds());
        for (vtkIdType local = 0; local < cell->GetPointIds()->GetNumberOfIds(); ++local)
        {
            double xyz[3]{};
            grid->GetPoint(cell->GetPointIds()->GetId(local), xyz);
            highlightPointIds.push_back(points->InsertNextPoint(xyz));
        }
        lines->InsertNextCell(highlightPointIds.size(), highlightPointIds.constData());
        const vtkIdType headPoint = highlightPointIds.first();
        verts->InsertNextCell(1, &headPoint);
        ++highlightedBars;
    }

    m_recordHighlightPolyData->SetPoints(points);
    m_recordHighlightPolyData->SetLines(lines);
    m_recordHighlightPolyData->SetVerts(verts);
    m_recordHighlightPolyData->Modified();
    m_recordHighlightActor->SetVisibility(highlightedBars > 0);
    if (m_visual)
        m_visual->render();
}

void BarElementPlacementWidget::clearRecordHighlight()
{
    if (m_recordHighlightPolyData)
    {
        m_recordHighlightPolyData->Initialize();
        m_recordHighlightPolyData->Modified();
    }
    if (m_recordHighlightActor)
        m_recordHighlightActor->SetVisibility(false);
    if (m_visual)
        m_visual->render();
}

void BarElementPlacementWidget::showPreviewBarHighlight(const PreviewBar& bar)
{
    ensureRecordHighlightActor();
    if (!m_recordHighlightActor || !m_recordHighlightPolyData)
        return;
    vtkNew<vtkPoints> points;
    points->SetDataTypeToDouble();
    const vtkIdType ids[] = {points->InsertNextPoint(bar.start.data()), points->InsertNextPoint(bar.end.data())};
    vtkNew<vtkCellArray> lines;
    vtkNew<vtkCellArray> heads;
    lines->InsertNextCell(2, ids);
    heads->InsertNextCell(1, ids);
    m_recordHighlightPolyData->SetPoints(points);
    m_recordHighlightPolyData->SetLines(lines);
    m_recordHighlightPolyData->SetVerts(heads);
    m_recordHighlightPolyData->Modified();
    m_recordHighlightActor->SetVisibility(true);
    m_visual->render();
}

void BarElementPlacementWidget::ensurePreviewActors()
{
    if (!m_visual)
        m_visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!m_visual || m_previewActor)
        return;

    m_previewPolyData = vtkSmartPointer<vtkPolyData>::New();
    auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    mapper->SetInputData(m_previewPolyData);
    mapper->ScalarVisibilityOff();

    m_previewActor = vtkSmartPointer<vtkActor>::New();
    m_previewActor->SetMapper(mapper);
    // 预览只负责显示，绝不能参与任何节点/面/框选。
    m_previewActor->PickableOff();
    auto* prop = m_previewActor->GetProperty();
    prop->SetLineWidth(2.6);
    prop->SetPointSize(6.5);
    prop->RenderLinesAsTubesOn();
    prop->RenderPointsAsSpheresOn();
    prop->SetOpacity(1.0);
    const QColor color = barDisplayColor();
    prop->SetColor(color.redF(), color.greenF(), color.blueF());
    m_visual->addProp(previewPropId(QStringLiteral("geometry")), m_previewActor,
                      QStringLiteral("网格"), QStringLiteral("锚杆布置预览"), false, false);

    // 越界锚杆独立红色预览，提醒端点未落在实体网格内。
    m_invalidPreviewPolyData = vtkSmartPointer<vtkPolyData>::New();
    auto invalidMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    invalidMapper->SetInputData(m_invalidPreviewPolyData);
    invalidMapper->ScalarVisibilityOff();
    m_invalidPreviewActor = vtkSmartPointer<vtkActor>::New();
    m_invalidPreviewActor->SetMapper(invalidMapper);
    m_invalidPreviewActor->PickableOff();
    auto* invalidProp = m_invalidPreviewActor->GetProperty();
    invalidProp->SetLineWidth(3.0);
    invalidProp->SetPointSize(7.5);
    invalidProp->RenderLinesAsTubesOn();
    invalidProp->RenderPointsAsSpheresOn();
    invalidProp->SetOpacity(1.0);
    invalidProp->SetColor(0.93, 0.25, 0.25);
    m_visual->addProp(previewPropId(QStringLiteral("invalid-geometry")), m_invalidPreviewActor,
                      QStringLiteral("网格"), QStringLiteral("越界锚杆预览"), false, false);

    // 区域布置方向指示：只显示本次最后点击面的两个网格方向。
    m_surfaceGuidePolyData = vtkSmartPointer<vtkPolyData>::New();
    auto guideMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
    guideMapper->SetInputData(m_surfaceGuidePolyData);
    guideMapper->ScalarVisibilityOff();
    m_surfaceGuideActor = vtkSmartPointer<vtkActor>::New();
    m_surfaceGuideActor->SetMapper(guideMapper);
    m_surfaceGuideActor->PickableOff();
    m_surfaceGuideActor->SetVisibility(false);
    m_surfaceGuideActor->GetProperty()->SetLineWidth(3.0);
    m_surfaceGuideActor->GetProperty()->RenderLinesAsTubesOn();
    m_surfaceGuideActor->GetProperty()->SetColor(0.0, 0.62, 1.0);
    m_visual->addProp(previewPropId(QStringLiteral("surface-guide")), m_surfaceGuideActor,
                      QStringLiteral("网格"), QStringLiteral("锚杆布置方向"), false, false);

    m_surfaceULabelActor = vtkSmartPointer<vtkBillboardTextActor3D>::New();
    m_surfaceULabelActor->PickableOff();
    m_surfaceULabelActor->SetVisibility(false);
    m_surfaceULabelActor->GetTextProperty()->SetFontSize(15);
    m_surfaceULabelActor->GetTextProperty()->SetBold(true);
    m_surfaceULabelActor->GetTextProperty()->SetColor(0.0, 0.62, 1.0);
    m_surfaceULabelActor->SetInput("U");
    m_visual->addProp(previewPropId(QStringLiteral("surface-guide-u")), m_surfaceULabelActor,
                      QStringLiteral("网格"), QStringLiteral("锚杆 U 向"), false, false);

    m_surfaceVLabelActor = vtkSmartPointer<vtkBillboardTextActor3D>::New();
    m_surfaceVLabelActor->PickableOff();
    m_surfaceVLabelActor->SetVisibility(false);
    m_surfaceVLabelActor->GetTextProperty()->SetFontSize(15);
    m_surfaceVLabelActor->GetTextProperty()->SetBold(true);
    m_surfaceVLabelActor->GetTextProperty()->SetColor(0.0, 0.62, 1.0);
    m_surfaceVLabelActor->SetInput("V");
    m_visual->addProp(previewPropId(QStringLiteral("surface-guide-v")), m_surfaceVLabelActor,
                      QStringLiteral("网格"), QStringLiteral("锚杆 V 向"), false, false);

    m_startLabelActor = vtkSmartPointer<vtkBillboardTextActor3D>::New();
    m_startLabelActor->PickableOff();
    m_startLabelActor->GetTextProperty()->SetFontSize(13);
    m_startLabelActor->GetTextProperty()->SetBold(false);
    m_startLabelActor->GetTextProperty()->SetBackgroundOpacity(0.3);
    m_startLabelActor->GetTextProperty()->SetBackgroundColor(0.12, 0.12, 0.12);
    m_startLabelActor->GetTextProperty()->SetColor(color.redF(), color.greenF(), color.blueF());
    m_visual->addProp(previewPropId(QStringLiteral("start-label")), m_startLabelActor,
                      QStringLiteral("网格"), QStringLiteral("锚头坐标"), false, false);

    m_endLabelActor = vtkSmartPointer<vtkBillboardTextActor3D>::New();
    m_endLabelActor->PickableOff();
    m_endLabelActor->GetTextProperty()->SetFontSize(13);
    m_endLabelActor->GetTextProperty()->SetBold(false);
    m_endLabelActor->GetTextProperty()->SetBackgroundOpacity(0.3);
    m_endLabelActor->GetTextProperty()->SetBackgroundColor(0.12, 0.12, 0.12);
    m_endLabelActor->GetTextProperty()->SetColor(color.redF(), color.greenF(), color.blueF());
    m_visual->addProp(previewPropId(QStringLiteral("end-label")), m_endLabelActor,
                      QStringLiteral("网格"), QStringLiteral("锚固端坐标"), false, false);
}

void BarElementPlacementWidget::removePreviewActors()
{
    if (!m_visual)
        m_visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (m_visual)
    {
        m_visual->removeProp(previewPropId(QStringLiteral("geometry")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("invalid-geometry")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("surface-guide")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("surface-guide-u")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("surface-guide-v")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("start-label")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("end-label")), false);
        m_visual->removeProp(previewPropId(QStringLiteral("record-highlight")), false);
        m_visual->render();
    }
    m_previewPolyData = nullptr;
    m_previewActor = nullptr;
    m_invalidPreviewPolyData = nullptr;
    m_invalidPreviewActor = nullptr;
    m_validPreviewRows.clear();
    m_invalidPreviewRows.clear();
    m_recordHighlightPolyData = nullptr;
    m_recordHighlightActor = nullptr;
    m_surfaceGuidePolyData = nullptr;
    m_surfaceGuideActor = nullptr;
    m_surfaceULabelActor = nullptr;
    m_surfaceVLabelActor = nullptr;
    m_startLabelActor = nullptr;
    m_endLabelActor = nullptr;
}

void BarElementPlacementWidget::updatePreview()
{
    if (!m_previewActor || !m_previewPolyData)
        return;

    auto points = vtkSmartPointer<vtkPoints>::New();
    points->SetDataTypeToDouble();
    auto lines = vtkSmartPointer<vtkCellArray>::New();
    auto verts = vtkSmartPointer<vtkCellArray>::New();

    auto invalidPoints = vtkSmartPointer<vtkPoints>::New();
    invalidPoints->SetDataTypeToDouble();
    auto invalidLines = vtkSmartPointer<vtkCellArray>::New();
    auto invalidVerts = vtkSmartPointer<vtkCellArray>::New();

    m_validPreviewRows.clear();
    m_invalidPreviewRows.clear();

    const BoundaryPolicy policy = boundaryPolicy();
    auto appendPreviewSegment = [&](int rowIdx, const std::array<double, 3>& start,
                                    const std::array<double, 3>& end, bool markBothEnds,
                                    int& validCount, int& clippedCount, int& invalidCount)
    {
        const BarValidationResult vr = validateBarSegment(start, end, policy);
        if (vr.startValid && vr.endValid)
        {
            const vtkIdType p0 = points->InsertNextPoint(start.data());
            const vtkIdType p1 = points->InsertNextPoint(vr.effectiveEnd.data());
            vtkIdType ids[2] = {p0, p1};
            lines->InsertNextCell(2, ids);
            verts->InsertNextCell(1, &ids[0]);
            if (markBothEnds)
                verts->InsertNextCell(1, &ids[1]);
            m_validPreviewRows.push_back(rowIdx);
            ++validCount;
            if (vr.clipped)
                ++clippedCount;
        }
        else
        {
            const vtkIdType p0 = invalidPoints->InsertNextPoint(start.data());
            const vtkIdType p1 = invalidPoints->InsertNextPoint(end.data());
            vtkIdType ids[2] = {p0, p1};
            invalidLines->InsertNextCell(2, ids);
            if (!vr.startValid)
                invalidVerts->InsertNextCell(1, &ids[0]);
            if (!vr.endValid)
                invalidVerts->InsertNextCell(1, &ids[1]);
            m_invalidPreviewRows.push_back(rowIdx);
            ++invalidCount;
        }
    };

    if (m_surfaceGuideActor)
        m_surfaceGuideActor->SetVisibility(false);
    if (m_surfaceULabelActor)
        m_surfaceULabelActor->SetVisibility(false);
    if (m_surfaceVLabelActor)
        m_surfaceVLabelActor->SetVisibility(false);

    if (isSurfaceSemiAuto())
    {
        int selectedFaces = 0;
        QString error;
        QVector<PreviewBar> bars = buildSurfaceBars(&error, &selectedFaces, nullptr);

        // 若用户尚未手动切过朝向，且当前全部锚杆指向模型外而反向后有有效锚杆，自动翻回围岩侧。
        if (error.isEmpty() && !bars.isEmpty() && !m_surfaceDirectionUserSet && m_surfaceDirectionMode)
        {
            const int sampleCount = qMin(bars.size(), 16);
            int curIn = 0;
            int flipIn = 0;
            for (int i = 0; i < sampleCount; ++i)
            {
                const int idx = (sampleCount == bars.size()) ? i : (i * bars.size()) / sampleCount;
                const auto& b = bars.at(idx);
                const double probeLen = qMin(pointDistance(b.start.data(), b.end.data()), 0.25);
                const double pCur[3] = {
                    b.start[0] + probeLen * b.direction[0],
                    b.start[1] + probeLen * b.direction[1],
                    b.start[2] + probeLen * b.direction[2]};
                const double pFlip[3] = {
                    b.start[0] - probeLen * b.direction[0],
                    b.start[1] - probeLen * b.direction[1],
                    b.start[2] - probeLen * b.direction[2]};
                if (isPointInsideSolid(pCur, 0.005))
                    ++curIn;
                if (isPointInsideSolid(pFlip, 0.005))
                    ++flipIn;
            }
            if (curIn == 0 && flipIn > 0)
            {
                const int flippedIdx = (m_surfaceDirectionMode->currentData().toInt() == 0) ? 1 : 0;
                const QSignalBlocker blocker(m_surfaceDirectionMode);
                m_surfaceDirectionMode->setCurrentIndex(m_surfaceDirectionMode->findData(flippedIdx));
                bars = buildSurfaceBars(&error, &selectedFaces, nullptr);
            }
        }

        const bool hasBars = error.isEmpty() && !bars.isEmpty();
        if (!hasBars && m_previewPickInteractor)
            stopPreviewBarPick();
        m_editSurfaceBarsButton->setEnabled(hasBars);
        m_pickPreviewBarButton->setEnabled(hasBars && m_visual && m_visual->interactor());

        if (m_surfaceGuideActor && m_surfaceGuidePolyData &&
            m_surfaceULabelActor && m_surfaceVLabelActor)
        {
            const bool showGuide = error.isEmpty() && m_surfaceGuideValid && m_surfaceGuideScale > 0.0;
            m_surfaceGuideActor->SetVisibility(showGuide);
            m_surfaceULabelActor->SetVisibility(showGuide);
            m_surfaceVLabelActor->SetVisibility(showGuide);
            if (showGuide)
            {
                auto guidePoints = vtkSmartPointer<vtkPoints>::New();
                auto guideLines = vtkSmartPointer<vtkCellArray>::New();
                std::array<double, 3> origin = m_surfaceGuideOrigin;
                // 略微向表面外侧抬起，避免与网格线重合闪烁。
                for (int axis = 0; axis < 3; ++axis)
                    origin[axis] -= m_surfaceGuideNormal[axis] * m_surfaceGuideScale * 0.05;
                std::array<double, 3> endU = origin;
                std::array<double, 3> endV = origin;
                for (int axis = 0; axis < 3; ++axis)
                {
                    endU[axis] += m_surfaceGuideU[axis] * m_surfaceGuideScale;
                    endV[axis] += m_surfaceGuideV[axis] * m_surfaceGuideScale;
                }
                const vtkIdType p0 = guidePoints->InsertNextPoint(origin.data());
                const vtkIdType p1 = guidePoints->InsertNextPoint(endU.data());
                const vtkIdType p2 = guidePoints->InsertNextPoint(endV.data());
                vtkIdType uIds[2] = {p0, p1};
                vtkIdType vIds[2] = {p0, p2};
                guideLines->InsertNextCell(2, uIds);
                guideLines->InsertNextCell(2, vIds);
                m_surfaceGuidePolyData->SetPoints(guidePoints);
                m_surfaceGuidePolyData->SetLines(guideLines);
                m_surfaceGuidePolyData->Modified();
                m_surfaceULabelActor->SetPosition(endU.data());
                m_surfaceVLabelActor->SetPosition(endV.data());
            }
        }

        int validCount = 0;
        int clippedCount = 0;
        int invalidCount = 0;
        for (int i = 0; i < bars.size(); ++i)
        {
            const PreviewBar& bar = bars.at(i);
            appendPreviewSegment(i, bar.start, bar.end, false, validCount, clippedCount, invalidCount);
        }

        const int effectiveCount = (policy == BoundaryPolicy::SkipInvalid) ? validCount : bars.size();
        if (m_createButton)
        {
            m_createButton->setText(error.isEmpty() && effectiveCount > 0
                                        ? QStringLiteral("生成 %1 根").arg(effectiveCount)
                                        : QStringLiteral("生成锚杆"));
        }
        if (m_clearSurfaceButton)
            m_clearSurfaceButton->setEnabled(selectedFaces > 0);

        if (m_surfaceStatus)
        {
            m_surfaceStatus->setStyleSheet(QString());
            if (!error.isEmpty())
            {
                m_surfaceStatus->setText(friendlyBarError(error));
            }
            else if (selectedFaces <= 0)
            {
                m_surfaceStatus->setText(m_surfaceDraftInvalidated
                                             ? tr("网格已变化，请重新选择施工面。")
                                             : m_surfacePickActive
                                             ? QStringLiteral("请在模型中点击施工面")
                                             : QStringLiteral("勾选“启用点选”后，在模型中选择施工面"));
            }
            else
            {
                m_surfaceDraftInvalidated = false;
                QString summary = QStringLiteral("已选 %1 面 · 预计 %2 根")
                                      .arg(selectedFaces).arg(bars.size());
                if (clippedCount > 0)
                    summary += QStringLiteral("（%1 根截断至边界）").arg(clippedCount);
                if (invalidCount > 0)
                {
                    summary += (policy == BoundaryPolicy::SkipInvalid)
                                   ? QStringLiteral(" · 将跳过 %1 根越界").arg(invalidCount)
                                   : QStringLiteral(" · %1 根端点越界（红线）").arg(invalidCount);
                    m_surfaceStatus->setStyleSheet(QStringLiteral("color: #c2410c;"));
                }
                m_surfaceStatus->setText(summary);
            }
        }

        if (m_startLabelActor)
            m_startLabelActor->SetVisibility(0);
        if (m_endLabelActor)
            m_endLabelActor->SetVisibility(0);
    }
    else if (placementMode() == PlacementMode::TextFile)
    {
        int validCount = 0;
        int clippedCount = 0;
        int invalidCount = 0;
        for (int i = 0; i < m_textBars.size(); ++i)
        {
            const auto& bar = m_textBars.at(i);
            appendPreviewSegment(i, bar.start, bar.end, false, validCount, clippedCount, invalidCount);
        }
        if (m_textStatus)
        {
            m_textStatus->setStyleSheet(QString());
            if (m_textBars.isEmpty())
            {
                m_textStatus->setText(tr("尚未读取锚杆坐标"));
            }
            else
            {
                QString summary = tr("已读取 %1 根锚杆").arg(m_textBars.size());
                if (clippedCount > 0)
                    summary += QStringLiteral("（%1 根截断至边界）").arg(clippedCount);
                if (invalidCount > 0)
                {
                    summary += QStringLiteral(" · %1 根端点越界（红线）").arg(invalidCount);
                    m_textStatus->setStyleSheet(QStringLiteral("color: #c2410c;"));
                }
                m_textStatus->setText(summary);
            }
        }
        if (m_startLabelActor)
            m_startLabelActor->SetVisibility(false);
        if (m_endLabelActor)
            m_endLabelActor->SetVisibility(false);
    }
    else
    {
        if (!m_start[0] || !m_end[0])
            return;
        const int requestedCount =
            (m_arrayMode && m_arrayMode->currentData().toInt() == 1 && m_arrayCount)
                ? m_arrayCount->value()
                : 1;
        const int previewCount = qMin(requestedCount, kPreviewBarLimit);
        const std::array<double, 3> offset = currentArrayOffset();

        int validCount = 0;
        int clippedCount = 0;
        int invalidCount = 0;
        for (int copy = 0; copy < previewCount; ++copy)
        {
            std::array<double, 3> first{};
            std::array<double, 3> second{};
            for (int axis = 0; axis < 3; ++axis)
            {
                first[axis] = m_start[axis]->value() + copy * offset[axis];
                second[axis] = m_end[axis]->value() + copy * offset[axis];
            }
            appendPreviewSegment(copy, first, second, true, validCount, clippedCount, invalidCount);
        }

        if (m_lengthLabel)
        {
            const double dx = m_end[0]->value() - m_start[0]->value();
            const double dy = m_end[1]->value() - m_start[1]->value();
            const double dz = m_end[2]->value() - m_start[2]->value();
            const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
            QString text = QStringLiteral("锚杆长度  %1").arg(QString::number(length, 'g', 10));
            m_lengthLabel->setStyleSheet(QString());
            if (clippedCount > 0)
                text += QStringLiteral("（%1 根截断至边界）").arg(clippedCount);
            if (invalidCount > 0)
            {
                text += QStringLiteral(" · %1 根端点在实体外").arg(invalidCount);
                m_lengthLabel->setStyleSheet(QStringLiteral("color: #c2410c;"));
            }
            m_lengthLabel->setText(text);
        }

        if (m_createButton)
        {
            m_createButton->setText(requestedCount > 1
                                        ? QStringLiteral("添加 %1 根").arg(requestedCount)
                                        : QStringLiteral("添加锚杆"));
        }

        if (m_startLabelActor)
        {
            const double x = m_start[0]->value();
            const double y = m_start[1]->value();
            const double z = m_start[2]->value();
            const QString label = QStringLiteral("锚头");
            m_startLabelActor->SetInput(label.toUtf8().constData());
            m_startLabelActor->SetPosition(x, y, z);
            m_startLabelActor->SetVisibility(1);
        }

        if (m_endLabelActor)
        {
            const double x = m_end[0]->value();
            const double y = m_end[1]->value();
            const double z = m_end[2]->value();
            const QString label = QStringLiteral("锚固端");
            m_endLabelActor->SetInput(label.toUtf8().constData());
            m_endLabelActor->SetPosition(x, y, z);
            m_endLabelActor->SetVisibility(1);
        }
    }

    m_previewPolyData->SetPoints(points);
    m_previewPolyData->SetLines(lines);
    m_previewPolyData->SetVerts(verts);
    m_previewPolyData->Modified();

    if (m_invalidPreviewPolyData)
    {
        m_invalidPreviewPolyData->SetPoints(invalidPoints);
        m_invalidPreviewPolyData->SetLines(invalidLines);
        m_invalidPreviewPolyData->SetVerts(invalidVerts);
        m_invalidPreviewPolyData->Modified();
    }

    if (m_visual)
        m_visual->render();
}

QJsonObject BarElementPlacementWidget::saveJson()
{
    QJsonObject obj;
    QJsonArray start;
    QJsonArray end;
    QJsonArray direction;
    QJsonArray offset;
    for (int axis = 0; axis < 3; ++axis)
    {
        start.append(m_start[axis]->value());
        end.append(m_end[axis]->value());
        direction.append(m_direction[axis]->value());
    }
    const auto arrayOffset = currentArrayOffset();
    for (double value : arrayOffset)
        offset.append(value);

    obj[QStringLiteral("placement_mode")] = m_placementMode->currentData().toInt();
    obj[QStringLiteral("definition_mode")] = m_definitionMode->currentData().toInt();
    obj[QStringLiteral("start")] = start;
    obj[QStringLiteral("end")] = end;
    obj[QStringLiteral("length")] = m_length->value();
    obj[QStringLiteral("direction")] = direction;
    obj[QStringLiteral("surface_length")] = m_surfaceLength->value();
    obj[QStringLiteral("surface_grid_interval_u")] = m_surfaceGridIntervalU->value();
    obj[QStringLiteral("surface_grid_interval_v")] = m_surfaceGridIntervalV->value();
    obj[QStringLiteral("surface_spacing_mode")] = m_surfaceSpacingMode->currentIndex();
    obj[QStringLiteral("surface_spacing_u")] = m_surfaceSpacingU->value();
    obj[QStringLiteral("surface_spacing_v")] = m_surfaceSpacingV->value();
    QJsonObject overrides;
    for (auto it = m_surfaceOverrides.cbegin(); it != m_surfaceOverrides.cend(); ++it)
        overrides.insert(it.key(), QJsonArray{it.value()[0], it.value()[1], it.value()[2]});
    if (!overrides.isEmpty())
        obj[QStringLiteral("surface_overrides")] = overrides;
    QJsonArray textBars;
    for (const auto& bar : m_textBars)
        textBars.append(QJsonArray{bar.start[0], bar.start[1], bar.start[2], bar.end[0], bar.end[1], bar.end[2]});
    if (!textBars.isEmpty())
        obj[QStringLiteral("text_bars")] = textBars;
    obj[QStringLiteral("surface_whole_face")] = m_surfaceWholeFace->isChecked();
    obj[QStringLiteral("surface_direction_mode")] = m_surfaceDirectionMode->currentData().toInt();
    // installation_stage 保存正数施工级，installation_layer 保存真实负 LAYER，与网格和 IIIN.DAT 保持一致。
    const int layerVal = installationLayerValue();
    obj[QStringLiteral("installation_stage")] = std::abs(layerVal);
    obj[QStringLiteral("installation_layer")] = layerVal;
    obj[QStringLiteral("anchoring_mode")] = m_anchoringMode ? m_anchoringMode->currentData().toInt() : 0;
    obj[QStringLiteral("segment_count")] = segmentCountForCreate();
    obj[QStringLiteral("boundary_policy")] = static_cast<int>(boundaryPolicy());
    if (!m_selectedMaterialEntryId.isEmpty())
        obj[QStringLiteral("material_entry_id")] = m_selectedMaterialEntryId;
    obj[QStringLiteral("array_mode")] = m_arrayMode->currentData().toInt();
    obj[QStringLiteral("array_offset")] = offset;
    obj[QStringLiteral("array_spacing")] = m_arraySpacing->value();
    obj[QStringLiteral("array_axis")] = m_arrayAxis->currentData().toInt();
    obj[QStringLiteral("matype")] = m_assignedMatype;
    obj[QStringLiteral("array_count")] =
        m_arrayMode->currentData().toInt() == 1 ? m_arrayCount->value() : 1;
    return obj;
}

void BarElementPlacementWidget::loadJson(const QJsonObject& obj)
{
    const auto loadCoordinates = [](const QJsonArray& values, QDoubleSpinBox* spins[3])
    {
        for (int axis = 0; axis < 3 && axis < values.size(); ++axis)
            spins[axis]->setValue(values.at(axis).toDouble());
    };
    loadCoordinates(obj.value(QStringLiteral("start")).toArray(), m_start);
    loadCoordinates(obj.value(QStringLiteral("end")).toArray(), m_end);

    if (obj.contains(QStringLiteral("matype")))
    {
        const int storedMatype = obj.value(QStringLiteral("matype")).toInt(0);
        m_assignedMatype = (storedMatype >= 3 && storedMatype <= 300) ? storedMatype : 0;
    }
    else
    {
        m_assignedMatype = 0;
    }
    m_selectedMaterialEntryId = obj.value(QStringLiteral("material_entry_id")).toString();

    const int storedArrayCount = obj.value(QStringLiteral("array_count")).toInt(1);
    m_arrayCount->setValue(qMax(2, storedArrayCount));
    const int arrayMode = obj.contains(QStringLiteral("array_mode"))
                              ? obj.value(QStringLiteral("array_mode")).toInt(0)
                              : (storedArrayCount > 1 ? 1 : 0);
    const int arrayModeIndex = m_arrayMode->findData(arrayMode);
    if (arrayModeIndex >= 0)
        m_arrayMode->setCurrentIndex(arrayModeIndex);

    if (obj.contains(QStringLiteral("array_spacing")) &&
        obj.contains(QStringLiteral("array_axis")))
    {
        m_arraySpacing->setValue(obj.value(QStringLiteral("array_spacing")).toDouble(1.0));
        const int axis = obj.value(QStringLiteral("array_axis")).toInt(0);
        const int index = m_arrayAxis->findData(axis);
        if (index >= 0)
            m_arrayAxis->setCurrentIndex(index);
        else
            loadLegacyArrayOffset(obj.value(QStringLiteral("array_offset")).toArray());
    }
    else
    {
        loadLegacyArrayOffset(obj.value(QStringLiteral("array_offset")).toArray());
    }

    const int definition = obj.value(QStringLiteral("definition_mode"))
                               .toInt(static_cast<int>(DefinitionMode::TwoPoints));
    const int definitionIndex = m_definitionMode->findData(definition);
    if (definitionIndex >= 0)
        m_definitionMode->setCurrentIndex(definitionIndex);

    if (obj.contains(QStringLiteral("length")))
        m_length->setValue(obj.value(QStringLiteral("length")).toDouble(1.0));
    else
    {
        const double dx = m_end[0]->value() - m_start[0]->value();
        const double dy = m_end[1]->value() - m_start[1]->value();
        const double dz = m_end[2]->value() - m_start[2]->value();
        m_length->setValue(std::sqrt(dx * dx + dy * dy + dz * dz));
    }

    const QJsonArray storedDirection = obj.value(QStringLiteral("direction")).toArray();
    if (storedDirection.size() >= 3)
    {
        for (int axis = 0; axis < 3; ++axis)
            m_direction[axis]->setValue(storedDirection.at(axis).toDouble());
    }
    else
    {
        const double dx = m_end[0]->value() - m_start[0]->value();
        const double dy = m_end[1]->value() - m_start[1]->value();
        const double dz = m_end[2]->value() - m_start[2]->value();
        const double norm = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (norm > kDirectionEpsilon)
        {
            m_direction[0]->setValue(dx / norm);
            m_direction[1]->setValue(dy / norm);
            m_direction[2]->setValue(dz / norm);
        }
    }

    m_surfaceLength->setValue(obj.value(QStringLiteral("surface_length")).toDouble(m_length->value()));
    m_surfaceGridIntervalU->setValue(obj.value(QStringLiteral("surface_grid_interval_u")).toInt(1));
    m_surfaceGridIntervalV->setValue(obj.value(QStringLiteral("surface_grid_interval_v")).toInt(1));
    m_surfaceSpacingU->setValue(obj.value(QStringLiteral("surface_spacing_u")).toDouble(1.0));
    m_surfaceSpacingV->setValue(obj.value(QStringLiteral("surface_spacing_v")).toDouble(1.0));
    m_surfaceSpacingMode->setCurrentIndex(obj.value(QStringLiteral("surface_spacing_mode")).toInt() == 1 ? 1 : 0);
    m_surfaceOverrides.clear();
    const auto overrides = obj.value(QStringLiteral("surface_overrides")).toObject();
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
    {
        const QJsonArray a = it.value().toArray();
        if (a.size() != 3)
            continue;
        const auto missing = std::numeric_limits<double>::quiet_NaN();
        const BarPoint params{a.at(0).toDouble(missing), a.at(1).toDouble(missing), a.at(2).toDouble(missing)};
        if (params[0] > kDirectionEpsilon && params[0] <= 1.0e12 &&
            params[1] >= 0.0 && params[1] <= 90.0 && std::isfinite(params[2]))
            m_surfaceOverrides.insert(it.key(), params);
    }
    m_textBars.clear();
    const auto textBars = obj.value(QStringLiteral("text_bars")).toArray();
    m_textBars.reserve(textBars.size());
    for (const auto& stored : textBars)
    {
        QVector<double> values;
        for (const auto& v : stored.toArray())
            values.push_back(v.toDouble(std::numeric_limits<double>::quiet_NaN()));
        PreviewBar bar;
        if (!readBarEndpoints(values, bar.start, bar.end, bar.direction))
        {
            m_textBars.clear();
            break;
        }
        m_textBars.push_back(std::move(bar));
    }
    m_surfaceWholeFace->setChecked(obj.value(QStringLiteral("surface_whole_face")).toBool(true));
    const int surfaceDirection = obj.value(QStringLiteral("surface_direction_mode")).toInt(0);
    const int surfaceDirectionIndex = m_surfaceDirectionMode->findData(surfaceDirection);
    if (surfaceDirectionIndex >= 0)
    {
        const QSignalBlocker blocker(m_surfaceDirectionMode);
        m_surfaceDirectionMode->setCurrentIndex(surfaceDirectionIndex);
    }
    m_surfaceDirectionUserSet = obj.contains(QStringLiteral("surface_direction_mode"));

    int installationStage = 1;
    if (obj.contains(QStringLiteral("installation_layer")))
        installationStage = std::abs(obj.value(QStringLiteral("installation_layer")).toInt(1));
    else if (obj.contains(QStringLiteral("installation_stage")))
        installationStage = std::abs(obj.value(QStringLiteral("installation_stage")).toInt(1));
    m_installationLayer->setValue(std::clamp(std::max(1, installationStage), 1, 999));

    const int storedSegs = obj.value(QStringLiteral("segment_count")).toInt(1);
    const int anchoringMode = obj.contains(QStringLiteral("anchoring_mode"))
                                  ? obj.value(QStringLiteral("anchoring_mode")).toInt(0)
                                  : (storedSegs > 1 ? 1 : 0);
    if (m_anchoringMode)
    {
        const int aIdx = m_anchoringMode->findData(anchoringMode);
        m_anchoringMode->setCurrentIndex(aIdx >= 0 ? aIdx : 0);
    }
    if (m_segmentCount)
        m_segmentCount->setValue(std::clamp(storedSegs > 1 ? storedSegs : 4, 2, 50));

    // 旧工程或自动化夹具未显式配置越界策略时保持“原样生成”，避免改变历史行为。
    const int policyVal = obj.value(QStringLiteral("boundary_policy"))
                              .toInt(static_cast<int>(BoundaryPolicy::KeepRaw));
    if (m_boundaryPolicy)
    {
        const int pIdx = m_boundaryPolicy->findData(policyVal);
        m_boundaryPolicy->setCurrentIndex(pIdx >= 0 ? pIdx : 0);
    }

    const int placement = obj.value(QStringLiteral("placement_mode"))
                              .toInt(static_cast<int>(PlacementMode::Manual));
    const int placementIndex = m_placementMode->findData(placement);
    if (placementIndex >= 0)
        m_placementMode->setCurrentIndex(placementIndex);

    updateDefinitionUi();
    updateArrayUi();
    updateAnchoringUi();
    updateMaterialStatus();
    updatePlacementUi();
    refreshRecords();
}

void BarElementPlacementWidget::refreshData()
{
    initializeMaterialNumber();
    updateMaterialStatus();
    refreshRecords();
    updatePreview();
}

void BarElementPlacementWidget::refreshRecords()
{
    int selectedRecordId = 0;
    const QList<QTableWidgetItem*> selectedItems = m_records->selectedItems();
    if (!selectedItems.isEmpty() && m_records->item(selectedItems.first()->row(), 0))
    {
        selectedRecordId =
            m_records->item(selectedItems.first()->row(), 0)->data(Qt::UserRole).toInt();
    }
    clearRecordHighlight();
    m_records->setRowCount(0);
    m_records->setVisible(false);
    if (m_recordEmptyLabel)
        m_recordEmptyLabel->setVisible(true);

    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!service)
        return;

    const auto records = service->barElementRecords();
    const bool hasScopedRecords = std::any_of(
        records.cbegin(), records.cend(),
        [](const BarElementRecordInfo& record)
        {
            return !record.placementUuid.trimmed().isEmpty();
        });

    QHash<int, QString> barMatNames;
    if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        for (const BarMaterialOption& opt : materialService->barMaterialOptions())
        {
            if (opt.canonicalMatype >= 3)
                barMatNames.insert(opt.canonicalMatype, opt.name);
        }
    }

    bool foundMatype = false;
    int rowToRestore = -1;
    for (const BarElementRecordInfo& record : records)
    {
        if (hasScopedRecords && record.placementUuid != m_uuid)
            continue;

        if (!foundMatype && record.matype >= 3 && record.matype <= 300)
        {
            m_assignedMatype = record.matype;
            foundMatype = true;
        }

        const int row = m_records->rowCount();
        m_records->insertRow(row);
        const int stage = qMax(1, qAbs(record.installationLayer));
        const QString matLabel = barMatNames.contains(record.matype)
                                     ? barMatNames.value(record.matype)
                                     : QStringLiteral("MAT %1").arg(record.matype);
        auto* countItem = new QTableWidgetItem(
            QStringLiteral("%1 单元 · 第%2级 · %3").arg(record.cellCount).arg(stage).arg(matLabel));
        countItem->setData(Qt::UserRole, record.id);
        countItem->setData(Qt::UserRole + 1, record.installationLayer);
        countItem->setData(Qt::UserRole + 2, record.matype);
        countItem->setToolTip(QStringLiteral("记录 #%1：%2 个杆单元，安装于第 %3 级（LAYER=%4），材料分区 %5")
                                  .arg(record.id)
                                  .arg(record.cellCount)
                                  .arg(stage)
                                  .arg(-stage)
                                  .arg(record.matype));
        countItem->setTextAlignment(Qt::AlignVCenter | Qt::AlignLeft);
        m_records->setItem(row, 0, countItem);
        if (record.id == selectedRecordId)
            rowToRestore = row;

        auto* removeButton = new QPushButton(QStringLiteral("删除"), m_records);
        removeButton->setFlat(true);
        removeButton->setProperty("inlineAction", true);
        m_records->setCellWidget(row, 1, removeButton);
        connect(removeButton, &QPushButton::clicked, this, [this, row]()
        {
            m_records->setCurrentCell(row, 0);
            removeSelectedRecord();
        });
    }

    const bool hasRecords = m_records->rowCount() > 0;
    m_records->setVisible(hasRecords);
    if (m_recordEmptyLabel)
        m_recordEmptyLabel->setVisible(!hasRecords);
    if (m_editRecordButton)
        m_editRecordButton->setEnabled(false);
    if (hasRecords)
    {
        const int tableHeight = qBound(120, m_records->rowCount() * 32 + 2, 260);
        m_records->setMinimumHeight(tableHeight);
        m_records->setMaximumHeight(tableHeight);
        if (rowToRestore >= 0)
            m_records->setCurrentCell(rowToRestore, 0);
    }

    updateMaterialStatus();
}

void BarElementPlacementWidget::editSelectedRecord()
{
    if (!m_records)
        return;
    const int row = m_records->currentRow();
    QTableWidgetItem* item = (row >= 0) ? m_records->item(row, 0) : nullptr;
    if (!item)
        return;

    const int recordId = item->data(Qt::UserRole).toInt();
    const int curLayer = item->data(Qt::UserRole + 1).toInt();
    const int curMatype = item->data(Qt::UserRole + 2).toInt();
    if (recordId <= 0)
        return;

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("修改锚杆记录"));
    auto* dlgLayout = new QVBoxLayout(&dlg);
    auto* dlgForm = new QFormLayout();

    auto* stageSpin = new QSpinBox(&dlg);
    stageSpin->setRange(1, 999);
    stageSpin->setPrefix(QStringLiteral("第 "));
    stageSpin->setSuffix(QStringLiteral(" 级"));
    stageSpin->setValue(qMax(1, qAbs(curLayer)));
    dlgForm->addRow(QStringLiteral("安装施工级"), stageSpin);

    auto* matCombo = new QComboBox(&dlg);
    matCombo->addItem(QStringLiteral("保持当前（编号 %1）").arg(curMatype), QString());
    matCombo->setItemData(0, curMatype, Qt::UserRole + 1);
    int initialIdx = 0;
    if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
    {
        for (const BarMaterialOption& opt : materialService->barMaterialOptions())
        {
            const QString label = opt.canonicalMatype >= 3
                                      ? QStringLiteral("%1（编号 %2）").arg(opt.name).arg(opt.canonicalMatype)
                                      : QStringLiteral("%1（绑定当前编号 %2）").arg(opt.name).arg(curMatype);
            const int idx = matCombo->count();
            matCombo->addItem(label, opt.entryId);
            matCombo->setItemData(idx, opt.canonicalMatype >= 3 ? opt.canonicalMatype : curMatype,
                                  Qt::UserRole + 1);
            if (opt.canonicalMatype == curMatype && initialIdx == 0)
                initialIdx = idx;
        }
    }
    matCombo->setCurrentIndex(initialIdx);
    dlgForm->addRow(QStringLiteral("锚杆材料"), matCombo);
    dlgLayout->addLayout(dlgForm);

    auto* btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    dlgLayout->addWidget(btns);
    connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;

    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!service)
        return;

    const int newLayer = -qMax(1, stageSpin->value());
    const int newMatype = matCombo->currentData(Qt::UserRole + 1).toInt();
    const QString bindEntryId = matCombo->currentData(Qt::UserRole).toString();
    QString err;
    if (!service->updateBarElementRecord(recordId, newLayer, newMatype, &err))
    {
        QMessageBox::warning(this, QStringLiteral("修改锚杆记录失败"),
                             err.isEmpty() ? QStringLiteral("无法修改该批锚杆。") : err);
        return;
    }
    if (!bindEntryId.isEmpty() && newMatype >= 3)
    {
        if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
        {
            bool alreadyAssigned = false;
            for (const BarMaterialOption& opt : materialService->barMaterialOptions())
            {
                if (opt.entryId == bindEntryId && opt.canonicalMatype >= 3)
                {
                    alreadyAssigned = true;
                    break;
                }
            }
            if (!alreadyAssigned)
                materialService->assignMatypesToMaterial(bindEntryId, {newMatype}, nullptr);
        }
    }
    refreshRecords();
    setActionStatus(QStringLiteral("已更新记录（第 %1 级 · 编号 %2）")
                        .arg(stageSpin->value()).arg(newMatype));
}

void BarElementPlacementWidget::createBars()
{
    finishCoordinatePick();

    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!service)
    {
        QMessageBox::warning(this, QStringLiteral("添加锚杆失败"), QStringLiteral("无法访问当前网格。"));
        return;
    }

    QString materialEntryToBind;
    const int matype = resolveMaterialNumberForCreate(&materialEntryToBind);
    if (matype < 3 || matype > 300)
    {
        QMessageBox::warning(this, QStringLiteral("无法生成锚杆"),
                             QStringLiteral("没有可用的锚杆材料，请先整理材料设置。"));
        return;
    }

    QString resultMessage;
    int barCount = 0;
    int clippedCount = 0;
    int skippedCount = 0;
    const bool textImport = placementMode() == PlacementMode::TextFile;
    const int segCount = segmentCountForCreate();
    const int layerVal = installationLayerValue();
    const BoundaryPolicy policy = boundaryPolicy();

    if (isSurfaceSemiAuto() || textImport)
    {
        QString buildError;
        const QVector<PreviewBar> bars = textImport ? m_textBars : buildSurfaceBars(&buildError);
        if (!buildError.isEmpty())
        {
            QMessageBox::warning(this, QStringLiteral("无法生成锚杆"),
                                 friendlyBarError(buildError));
            return;
        }
        if (bars.isEmpty())
        {
            QMessageBox::information(this, tr("布置锚杆"), textImport
                ? tr("请先读取锚杆坐标。") : tr("请先点选需要布置锚杆的网格面。"));
            return;
        }

        QVector<BarElementPlacement> placements;
        placements.reserve(bars.size());
        for (const PreviewBar& bar : bars)
        {
            const BarValidationResult vr = validateBarSegment(bar.start, bar.end, policy);
            if (!(vr.startValid && vr.endValid) && policy == BoundaryPolicy::SkipInvalid)
            {
                ++skippedCount;
                continue;
            }
            if (vr.clipped)
                ++clippedCount;

            BarElementPlacement placement;
            placement.start = bar.start;
            placement.end = vr.clipped ? vr.effectiveEnd : bar.end;
            placement.segmentCount = segCount;
            placement.arrayCount = 1;
            placement.arrayOffset = {{0.0, 0.0, 0.0}};
            placement.installationLayer = layerVal;
            placement.matype = matype;
            placement.placementUuid = m_uuid;
            placements.push_back(placement);
        }

        if (placements.isEmpty())
        {
            QMessageBox::warning(this, QStringLiteral("无法生成锚杆"),
                                 QStringLiteral("所有预览锚杆均有端点位于实体网格外，请调整方向或长度后重试。"));
            return;
        }

        if (!service->appendBarElementsBatch(placements, &resultMessage))
        {
            QMessageBox::warning(
                this, QStringLiteral("无法生成锚杆"),
                friendlyBarError(resultMessage.isEmpty()
                                     ? QStringLiteral("无法修改当前网格。")
                                     : resultMessage));
            return;
        }
        barCount = placements.size();
    }
    else
    {
        if (definitionMode() == DefinitionMode::HeadLengthDirection &&
            !updateEndFromLengthDirection(true))
            return;

        std::array<double, 3> baseStart{};
        std::array<double, 3> baseEnd{};
        for (int axis = 0; axis < 3; ++axis)
        {
            baseStart[axis] = m_start[axis]->value();
            baseEnd[axis] = m_end[axis]->value();
        }
        int arrayCount = 1;
        std::array<double, 3> arrayOffset{{0.0, 0.0, 0.0}};
        if (m_arrayMode->currentData().toInt() == 1)
        {
            arrayCount = m_arrayCount->value();
            arrayOffset = currentArrayOffset();
            if (m_arraySpacing->value() <= kDirectionEpsilon)
            {
                QMessageBox::warning(this, QStringLiteral("锚杆阵列"),
                                     QStringLiteral("阵列间距必须大于 0。"));
                return;
            }
        }

        const double dx = baseEnd[0] - baseStart[0];
        const double dy = baseEnd[1] - baseStart[1];
        const double dz = baseEnd[2] - baseStart[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) <= 1.0e-12)
        {
            QMessageBox::warning(this, QStringLiteral("锚杆位置"),
                                 QStringLiteral("锚头和锚固端不能重合。"));
            return;
        }

        if (policy == BoundaryPolicy::KeepRaw)
        {
            BarElementPlacement placement;
            placement.start = baseStart;
            placement.end = baseEnd;
            placement.segmentCount = segCount;
            placement.installationLayer = layerVal;
            placement.matype = matype;
            placement.placementUuid = m_uuid;
            placement.arrayCount = arrayCount;
            placement.arrayOffset = arrayOffset;

            if (!service->appendBarElements(placement, &resultMessage))
            {
                QMessageBox::warning(
                    this, QStringLiteral("无法添加锚杆"),
                    friendlyBarError(resultMessage.isEmpty()
                                         ? QStringLiteral("无法修改当前网格。")
                                         : resultMessage));
                return;
            }
            barCount = placement.arrayCount;
        }
        else
        {
            QVector<BarElementPlacement> placements;
            placements.reserve(arrayCount);
            for (int copy = 0; copy < arrayCount; ++copy)
            {
                std::array<double, 3> s{};
                std::array<double, 3> e{};
                for (int axis = 0; axis < 3; ++axis)
                {
                    s[axis] = baseStart[axis] + copy * arrayOffset[axis];
                    e[axis] = baseEnd[axis] + copy * arrayOffset[axis];
                }
                const BarValidationResult vr = validateBarSegment(s, e, policy);
                if (!(vr.startValid && vr.endValid) && policy == BoundaryPolicy::SkipInvalid)
                {
                    ++skippedCount;
                    continue;
                }
                if (vr.clipped)
                    ++clippedCount;
                BarElementPlacement placement;
                placement.start = s;
                placement.end = vr.clipped ? vr.effectiveEnd : e;
                placement.segmentCount = segCount;
                placement.arrayCount = 1;
                placement.arrayOffset = {{0.0, 0.0, 0.0}};
                placement.installationLayer = layerVal;
                placement.matype = matype;
                placement.placementUuid = m_uuid;
                placements.push_back(placement);
            }
            if (placements.isEmpty())
            {
                QMessageBox::warning(this, QStringLiteral("无法添加锚杆"),
                                     QStringLiteral("锚杆端点均位于实体网格外，请调整位置、方向或长度后重试。"));
                return;
            }
            if (!service->appendBarElementsBatch(placements, &resultMessage))
            {
                QMessageBox::warning(
                    this, QStringLiteral("无法添加锚杆"),
                    friendlyBarError(resultMessage.isEmpty()
                                         ? QStringLiteral("无法修改当前网格。")
                                         : resultMessage));
                return;
            }
            barCount = placements.size();
        }
    }

    if (!materialEntryToBind.isEmpty())
    {
        if (auto* materialService = ServiceRegistry::instance().getService<MaterialManagerService>())
            materialService->assignMatypesToMaterial(materialEntryToBind, {matype}, nullptr);
    }

    auto& picker = PickManager::instance();
    if (textImport)
        m_textBars.clear();
    if (isSurfaceSemiAuto())
    {
        if (m_surfacePreviewTimer)
            m_surfacePreviewTimer->stop();
        picker.clearSelection(getPageType(), m_uuid, PickMode::Face);
        m_surfaceLayoutSeedFaces.clear();
        m_surfaceDraftFaces.clear();
        deactivateSurfacePick();
    }
    else
    {
        picker.clearSelection(getPageType(), m_uuid, PickMode::Node);
    }

    // 网格显示刷新由 MeshModuleController 统一同步 PickManager。
    updatePlacementUi();
    refreshRecords();
    if (m_records && m_records->rowCount() > 0)
        m_records->setCurrentCell(m_records->rowCount() - 1, 0);
    updateMaterialStatus();
    if (isSurfaceSemiAuto())
    {
        // 生成后立即清掉区域预览；不再额外排队一次延迟刷新。
        if (m_surfacePreviewTimer)
            m_surfacePreviewTimer->stop();
        updatePreview();
    }
    QString status = QStringLiteral("已生成 %1 根锚杆").arg(barCount);
    if (segCount > 1)
        status += QStringLiteral("（每根 %1 段）").arg(segCount);
    if (clippedCount > 0)
        status += QStringLiteral("，%1 根截断至边界").arg(clippedCount);
    if (skippedCount > 0)
        status += QStringLiteral("，跳过 %1 根越界").arg(skippedCount);
    setActionStatus(status);
}

void BarElementPlacementWidget::removeSelectedRecord()
{
    const int row = m_records->currentRow();
    if (row < 0 || !m_records->item(row, 0))
        return;

    const int recordId = m_records->item(row, 0)->data(Qt::UserRole).toInt();
    auto* service = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    QString error;
    if (!service || !service->removeBarElementRecord(recordId, &error))
    {
        QMessageBox::warning(this, QStringLiteral("删除锚杆失败"),
                             error.isEmpty() ? QStringLiteral("无法修改当前网格。") : error);
        return;
    }

    updatePlacementUi();
    refreshRecords();
    setActionStatus(QStringLiteral("锚杆已删除"));
}

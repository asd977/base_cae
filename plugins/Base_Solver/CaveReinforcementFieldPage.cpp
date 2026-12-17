#include <CompactDoubleSpinBox.h>
#include "CaveReinforcementFieldPage.h"

#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkIdList.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>
#include <vtkStaticPointLocator.h>
#include <vtkUnstructuredGrid.h>

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QJsonObject>
#include <QLabel>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace
{
constexpr double kPi = 3.14159265358979323846;

struct FieldRow
{
    vtkIdType cellId = -1;
    int material = 0;
    int layer = 1;
    int dimension = 0;
    std::array<double, 3> center{{0.0, 0.0, 0.0}};
    std::array<double, 5> alfa{{1.0, 0.0, -1000.0, 0.0, 0.0}};
};

QVector<double> numbersInLine(const QString& line)
{
    static const QRegularExpression number(
        QStringLiteral(R"([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[EeDd][-+]?\d+)?)"));
    QVector<double> values;
    auto it = number.globalMatch(line);
    while (it.hasNext())
    {
        QString token = it.next().captured();
        token.replace(QLatin1Char('D'), QLatin1Char('E'), Qt::CaseInsensitive);
        bool ok = false;
        const double value = token.toDouble(&ok);
        if (ok)
            values.push_back(value);
    }
    return values;
}

bool loadImat(const QString& filePath, QVector<QVector<double>>* values, QString* error)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        if (error)
            *error = QStringLiteral("无法读取当前材料设置。请检查材料后重试。");
        return false;
    }
    QTextStream in(&file);
    const QVector<double> header = numbersInLine(in.readLine());
    if (header.size() < 2)
    {
        if (error)
            *error = QStringLiteral("当前材料数据不完整，请重新保存材料设置。");
        return false;
    }
    const int materialCount = static_cast<int>(header.at(0));
    const int parameterCount = static_cast<int>(header.at(1));
    if (materialCount <= 0 || parameterCount <= 0)
    {
        if (error)
            *error = QStringLiteral("当前材料数据无效，请检查材料设置。");
        return false;
    }
    values->fill(QVector<double>(parameterCount + 1, 0.0), materialCount + 1);
    const int groupCount = (materialCount + 9) / 10;
    for (int group = 0; group < groupCount; ++group)
    {
        if (in.atEnd())
            break;
        in.readLine();
        if (in.atEnd())
            break;
        in.readLine();
        for (int parameter = 1; parameter <= parameterCount && !in.atEnd(); ++parameter)
        {
            const QVector<double> row = numbersInLine(in.readLine());
            const int columnCount = qMin(10, static_cast<int>(row.size()) - 1);
            for (int column = 0; column < columnCount; ++column)
            {
                const int material = group * 10 + column + 1;
                if (material <= materialCount)
                    (*values)[material][parameter] = row.at(column);
            }
        }
    }
    return true;
}

double materialValue(const QVector<QVector<double>>& values, int material, int parameter)
{
    if (material <= 0 || material >= values.size() || parameter <= 0 ||
        parameter >= values.at(material).size())
        return 0.0;
    return values.at(material).at(parameter);
}

std::array<double, 3> cellCenter(vtkUnstructuredGrid* grid, vtkCell* cell)
{
    std::array<double, 3> center{{0.0, 0.0, 0.0}};
    if (!grid || !cell || cell->GetNumberOfPoints() <= 0)
        return center;
    for (vtkIdType i = 0; i < cell->GetNumberOfPoints(); ++i)
    {
        double xyz[3]{};
        grid->GetPoint(cell->GetPointId(i), xyz);
        for (int axis = 0; axis < 3; ++axis)
            center[axis] += xyz[axis];
    }
    for (double& value : center)
        value /= cell->GetNumberOfPoints();
    return center;
}

double distanceSquared(const std::array<double, 3>& a, const std::array<double, 3>& b)
{
    double result = 0.0;
    for (int axis = 0; axis < 3; ++axis)
    {
        const double delta = a[axis] - b[axis];
        result += delta * delta;
    }
    return result;
}

double pointSegmentDistance(const std::array<double, 3>& point,
                            const std::array<double, 3>& a,
                            const std::array<double, 3>& b,
                            double extension,
                            bool* withinExtendedSegment)
{
    std::array<double, 3> ab{};
    double lengthSquared = 0.0;
    double projection = 0.0;
    for (int axis = 0; axis < 3; ++axis)
    {
        ab[axis] = b[axis] - a[axis];
        lengthSquared += ab[axis] * ab[axis];
        projection += (point[axis] - a[axis]) * ab[axis];
    }
    if (lengthSquared <= 1.0e-24)
    {
        if (withinExtendedSegment)
            *withinExtendedSegment = false;
        return std::numeric_limits<double>::max();
    }
    const double length = std::sqrt(lengthSquared);
    const double t = projection / lengthSquared;
    const double extensionRatio = extension / length;
    if (withinExtendedSegment)
        *withinExtendedSegment = t >= -extensionRatio && t <= 1.0 + extensionRatio;
    std::array<double, 3> closest{};
    for (int axis = 0; axis < 3; ++axis)
        closest[axis] = a[axis] + t * ab[axis];
    return std::sqrt(distanceSquared(point, closest));
}

struct FormulaResult
{
    double stiffnessRatio = 1.0;
    double deltaC = 0.0;
    double deltaPhi = 0.0;
    double deltaPressure = 0.0;
};

bool reinforcementFormula(int tag, double rockE, double rockC, double rockPhi,
                          double diameter, double barE, double shearStrength,
                          double spacing, double rowSpacing, double groupFactor,
                          double prestress, FormulaResult* output)
{
    if (!output || rockE <= 0.0 || diameter <= 0.0 || spacing <= 0.0 ||
        rowSpacing <= 0.0)
        return false;
    const double radians = rockPhi * kPi / 180.0;
    const double sinPhi = std::sin(radians);
    const double cosPhi = std::cos(radians);
    const double tanPhi = std::tan(radians);
    const double area = spacing * rowSpacing;
    const double singleBarArea = kPi * diameter * diameter / 4.0;
    const double pressure = prestress / area;
    double reinforcedE = rockE + 2.5 * pressure;
    double deltaC1 = 0.0;
    double deltaC2 = 0.0;
    double reinforcedPhi = rockPhi;

    if (tag == 1)
    {
        deltaC1 = groupFactor * shearStrength * singleBarArea / area;
    }
    else if (tag == 2 || tag == 3)
    {
        if (tag == 3)
            deltaC1 = groupFactor * shearStrength * singleBarArea / area;
        if (std::abs(sinPhi) <= 1.0e-12)
            return false;
        deltaC2 = groupFactor * prestress * tanPhi / (2.0 * area)
                  * (1.0 + 1.0 / sinPhi);
    }
    else if (tag == 4)
    {
        const double radius = diameter / 2.0;
        const double alpha = 2.0 * kPi * radius * tanPhi / area;
        reinforcedE = (barE * kPi * radius * radius
                       + rockE * (area - kPi * radius * radius)) / area;
        const double denominator = (1.0 + sinPhi) * alpha + 2.0;
        if (std::abs(denominator) <= 1.0e-12)
            return false;
        const double sinReinforced = qBound(-1.0,
            ((1.0 + sinPhi) * alpha + 2.0 * sinPhi) / denominator, 1.0);
        reinforcedPhi = std::asin(sinReinforced) * 180.0 / kPi;
        const double cosReinforced = std::cos(reinforcedPhi * kPi / 180.0);
        const double strengthDenominator = (1.0 + sinPhi) * cosReinforced;
        if (std::abs(strengthDenominator) <= 1.0e-12)
            return false;
        deltaC1 = rockC * (1.0 + alpha) * (1.0 - sinReinforced) * cosPhi
                  / strengthDenominator;
    }
    else
    {
        return false;
    }

    output->stiffnessRatio = reinforcedE / rockE;
    output->deltaC = deltaC1 + deltaC2;
    output->deltaPhi = reinforcedPhi - rockPhi;
    output->deltaPressure = pressure;
    return std::isfinite(output->stiffnessRatio) && std::isfinite(output->deltaC)
           && std::isfinite(output->deltaPhi) && std::isfinite(output->deltaPressure);
}

QString scientific(double value)
{
    return QString::number(value, 'E', 6);
}

bool writeAlfaie(const QString& path, int dimension, const QVector<FieldRow>& rows,
                 QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        if (error)
            *error = QStringLiteral("无法准备围岩加固计算数据。");
        return false;
    }
    QTextStream out(&file);
    out << QStringLiteral("%1 %2 %3  NELEMT  MADIM  MAALFA\n")
               .arg(rows.size(), 8).arg(dimension, 8).arg(5, 8);
    out << (dimension == 2
                ? QStringLiteral("      KE          XC            YC              AKP       DC          LATYPE_JA      DFAI          DP\n")
                : QStringLiteral("      KE          XC            YC            ZC              AKP       DC          LATYPE_JA      DFAI          DP\n"));
    for (int index = 0; index < rows.size(); ++index)
    {
        const FieldRow& row = rows.at(index);
        out << QStringLiteral("%1 ").arg(index + 1, 8);
        for (int axis = 0; axis < dimension; ++axis)
            out << scientific(row.center[axis]).rightJustified(14) << QLatin1Char(' ');
        out << QString::number(row.alfa[0], 'f', 6).rightJustified(11) << QLatin1Char(' ');
        for (int column = 1; column < 5; ++column)
            out << scientific(row.alfa[column]).rightJustified(14) << QLatin1Char(' ');
        out << QLatin1Char('\n');
    }
    if (!file.commit())
    {
        if (error)
            *error = QStringLiteral("无法保存围岩加固计算数据。");
        return false;
    }
    return true;
}

bool writeAlfajd(const QString& path, vtkUnstructuredGrid* grid, int targetDimension,
                 const QVector<FieldRow>& rows, QString* error)
{
    if (!grid)
        return false;
    QVector<QVector<int>> connected(static_cast<int>(grid->GetNumberOfPoints()));
    for (int row = 0; row < rows.size(); ++row)
    {
        const FieldRow& value = rows.at(row);
        if (value.dimension != targetDimension || value.material == 1 || value.layer < 1)
            continue;
        vtkCell* cell = grid->GetCell(value.cellId);
        if (!cell || !cell->GetPointIds())
            continue;
        for (vtkIdType i = 0; i < cell->GetPointIds()->GetNumberOfIds(); ++i)
        {
            const vtkIdType pid = cell->GetPointId(i);
            if (pid >= 0 && pid < connected.size())
                connected[static_cast<int>(pid)].push_back(row);
        }
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        if (error)
            *error = QStringLiteral("无法准备围岩加固计算数据。");
        return false;
    }
    QTextStream out(&file);
    out << QStringLiteral("%1 %2  NUMNP,MAALFA\n")
               .arg(grid->GetNumberOfPoints(), 8).arg(5, 8);
    out << QStringLiteral("      JD      AKP       DC          LATYPE_JA      DFAI          DP\n");
    for (vtkIdType pid = 0; pid < grid->GetNumberOfPoints(); ++pid)
    {
        std::array<double, 5> value{{1.0, 0.0, -1000.0, 0.0, 0.0}};
        const QVector<int>& adjacent = connected.at(static_cast<int>(pid));
        if (!adjacent.isEmpty())
        {
            value = {{0.0, 0.0, -1000.0, 0.0, 0.0}};
            for (int row : adjacent)
            {
                const auto& source = rows.at(row).alfa;
                value[0] += source[0] / adjacent.size();
                value[1] += source[1] / adjacent.size();
                value[2] = qMax(value[2], source[2]);
                value[3] += source[3] / adjacent.size();
                value[4] += source[4] / adjacent.size();
            }
        }
        out << QStringLiteral("%1 ").arg(pid + 1, 8)
            << QString::number(value[0], 'f', 6).rightJustified(11) << QLatin1Char(' ');
        for (int column = 1; column < 5; ++column)
            out << scientific(value[column]).rightJustified(14) << QLatin1Char(' ');
        out << QLatin1Char('\n');
    }
    if (!file.commit())
    {
        if (error)
            *error = QStringLiteral("无法保存围岩加固计算数据。");
        return false;
    }
    return true;
}

}

CaveReinforcementFieldPage::CaveReinforcementFieldPage(QWidget* parent)
    : BasePage(QStringLiteral("CaveReinforcementField"))
{
    Q_UNUSED(parent);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_groupBox = new QGroupBox(QStringLiteral("围岩等效加固"), this);
    m_form = new QFormLayout(m_groupBox);
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    m_form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_form->setHorizontalSpacing(14);
    m_form->setVerticalSpacing(8);

    m_mode = new QComboBox(m_groupBox);
    m_mode->setObjectName(QStringLiteral("comboReinforcementFieldMode"));
    m_mode->addItem(QStringLiteral("不使用"), static_cast<int>(Mode::Disabled));
    m_mode->addItem(QStringLiteral("基于实际杆单元"), static_cast<int>(Mode::ExistingBars));
    m_mode->addItem(QStringLiteral("基于开挖轮廓"), static_cast<int>(Mode::Conceptual));
    m_form->addRow(QStringLiteral("加固方式"), m_mode);

    m_overlapNoticeLabel = new QLabel(
        QStringLiteral("注：已有杆单元仍参与计算，注意重复加固。"),
        m_groupBox);
    m_overlapNoticeLabel->setObjectName(QStringLiteral("labelReinforcementOverlapNotice"));
    m_overlapNoticeLabel->setWordWrap(true);
    m_overlapNoticeLabel->setStyleSheet(QStringLiteral("color: #c26400;"));
    m_overlapNoticeLabel->setToolTip(
        QStringLiteral("已有杆单元仍然参与计算，等效加固将额外提升围岩材料参数，需注意重复计入加固效果。"));
    m_form->addRow(m_overlapNoticeLabel);

    m_formula = new QComboBox(m_groupBox);
    m_formula->addItem(QStringLiteral("张建海系列公式"), 1);
    m_formula->addItem(QStringLiteral("Indraratna 公式"), 2);
    m_actualStiffness = new CompactDoubleSpinBox(m_groupBox);
    m_actualStiffness->setRange(1.0, 1000.0);
    m_actualStiffness->setDecimals(6);
    m_actualStiffness->setValue(1.05);
    m_actualStiffness->setToolTip(
        QStringLiteral("张建海系列公式使用的加固区模量增长倍数。"));
    m_indraratnaStiffnessCorrection = new CompactDoubleSpinBox(m_groupBox);
    m_indraratnaStiffnessCorrection->setRange(0.01, 1000.0);
    m_indraratnaStiffnessCorrection->setDecimals(6);
    m_indraratnaStiffnessCorrection->setValue(1.0);
    m_indraratnaStiffnessCorrection->setToolTip(
        QStringLiteral("乘在 Indraratna 公式自动计算的模量增长倍数上；1.0 表示不修正原公式结果，最终值不低于 1.0。"));
    m_form->addRow(QStringLiteral("计算公式"), m_formula);
    m_form->addRow(QStringLiteral("模量增长倍数"), m_actualStiffness);
    m_form->addRow(QStringLiteral("模量修正系数"), m_indraratnaStiffnessCorrection);

    const auto makePositive = [this](double value)
    {
        auto* spin = new CompactDoubleSpinBox(m_groupBox);
        spin->setRange(0.0, 1.0e9);
        spin->setDecimals(6);
        spin->setValue(value);
        return spin;
    };
    m_barLength = makePositive(9.0);
    m_barLength->setSuffix(QStringLiteral(" m"));
    m_barDeltaC = makePositive(0.30);
    m_barDeltaC->setSuffix(QStringLiteral(" MPa"));
    m_cableLength = makePositive(30.0);
    m_cableLength->setSuffix(QStringLiteral(" m"));
    m_cableDeltaC = makePositive(0.50);
    m_cableDeltaC->setSuffix(QStringLiteral(" MPa"));
    m_conceptStiffness = makePositive(1.05);
    m_conceptStiffness->setMinimum(1.0);
    m_form->addRow(QStringLiteral("锚杆作用深度"), m_barLength);
    m_form->addRow(QStringLiteral("锚杆黏聚力增量"), m_barDeltaC);
    m_form->addRow(QStringLiteral("锚索作用深度"), m_cableLength);
    m_form->addRow(QStringLiteral("锚索黏聚力增量"), m_cableDeltaC);
    m_form->addRow(QStringLiteral("模量增长倍数"), m_conceptStiffness);

    root->addWidget(m_groupBox);

    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CaveReinforcementFieldPage::updateModeUi);
    connect(m_formula, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CaveReinforcementFieldPage::updateModeUi);
    updateModeUi();
}

void CaveReinforcementFieldPage::beforeLoad() {}
void CaveReinforcementFieldPage::beforeUnload() {}

CaveReinforcementFieldPage::Mode CaveReinforcementFieldPage::mode() const
{
    return static_cast<Mode>(m_mode->currentData().toInt());
}

void CaveReinforcementFieldPage::updateModeUi()
{
    if (!m_form)
        return;
    const bool existingBars = mode() == Mode::ExistingBars;
    const bool conceptual = mode() == Mode::Conceptual;
    const bool useZhangFormula = m_formula->currentData().toInt() == 1;

    if (m_overlapNoticeLabel)
        m_form->setRowVisible(m_overlapNoticeLabel, existingBars || conceptual);
    m_form->setRowVisible(m_formula, existingBars);
    m_form->setRowVisible(m_actualStiffness, existingBars && useZhangFormula);
    m_form->setRowVisible(m_indraratnaStiffnessCorrection, existingBars && !useZhangFormula);
    m_actualStiffness->setEnabled(existingBars && useZhangFormula);
    m_indraratnaStiffnessCorrection->setEnabled(existingBars && !useZhangFormula);

    m_form->setRowVisible(m_barLength, conceptual);
    m_form->setRowVisible(m_barDeltaC, conceptual);
    m_form->setRowVisible(m_cableLength, conceptual);
    m_form->setRowVisible(m_cableDeltaC, conceptual);
    m_form->setRowVisible(m_conceptStiffness, conceptual);
}

QJsonObject CaveReinforcementFieldPage::saveJson()
{
    QJsonObject obj;
    obj[QStringLiteral("mode")] = static_cast<int>(mode());
    obj[QStringLiteral("formula")] = m_formula->currentData().toInt();
    obj[QStringLiteral("actual_stiffness")] = m_actualStiffness->value();
    obj[QStringLiteral("indraratna_stiffness_correction")] =
        m_indraratnaStiffnessCorrection->value();
    obj[QStringLiteral("bar_length")] = m_barLength->value();
    obj[QStringLiteral("bar_delta_c_mpa")] = m_barDeltaC->value();
    obj[QStringLiteral("cable_length")] = m_cableLength->value();
    obj[QStringLiteral("cable_delta_c_mpa")] = m_cableDeltaC->value();
    obj[QStringLiteral("concept_stiffness")] = m_conceptStiffness->value();
    return obj;
}

void CaveReinforcementFieldPage::loadJson(const QJsonObject& obj)
{
    int storedMode = obj.value(QStringLiteral("mode")).toInt(0);
    if (storedMode == 3)
        storedMode = static_cast<int>(Mode::Disabled);
    const int modeIndex = m_mode->findData(storedMode);
    if (modeIndex >= 0)
        m_mode->setCurrentIndex(modeIndex);
    const int formulaIndex = m_formula->findData(obj.value(QStringLiteral("formula")).toInt(1));
    if (formulaIndex >= 0)
        m_formula->setCurrentIndex(formulaIndex);
    m_actualStiffness->setValue(obj.value(QStringLiteral("actual_stiffness")).toDouble(1.05));
    m_indraratnaStiffnessCorrection->setValue(
        obj.value(QStringLiteral("indraratna_stiffness_correction")).toDouble(1.0));
    m_barLength->setValue(obj.value(QStringLiteral("bar_length")).toDouble(9.0));
    m_barDeltaC->setValue(obj.value(QStringLiteral("bar_delta_c_mpa")).toDouble(0.30));
    m_cableLength->setValue(obj.value(QStringLiteral("cable_length")).toDouble(30.0));
    m_cableDeltaC->setValue(obj.value(QStringLiteral("cable_delta_c_mpa")).toDouble(0.50));
    m_conceptStiffness->setValue(obj.value(QStringLiteral("concept_stiffness")).toDouble(1.05));
    updateModeUi();
}

bool CaveReinforcementFieldPage::exportFieldFiles(
    const QString& inputDirectory, vtkUnstructuredGrid* grid, int targetDimension,
    const QHash<vtkIdType, int>& effectiveCellLayers,
    const QVector<ReinforcementFaceSample>& excavationFaces, QString* errorMessage) const
{
    QDir directory(inputDirectory);
    if (!directory.exists() && !QDir().mkpath(directory.absolutePath()))
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法准备围岩加固计算数据。请先保存工程后重试。");
        return false;
    }
    const QString alfaiePath = directory.filePath(QStringLiteral("ALFAIE.DAT"));
    const QString alfajdPath = directory.filePath(QStringLiteral("ALFAJD.DAT"));
    const Mode fieldMode = mode();
    if (!grid || grid->GetNumberOfCells() <= 0 || targetDimension < 2 || targetDimension > 3)
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("当前网格不能生成围岩等效加固参数场。");
        return false;
    }

    vtkDataArray* materials = grid->GetCellData()->GetArray("MATYPE");
    vtkDataArray* layers = grid->GetCellData()->GetArray("LAYER");
    QVector<FieldRow> rows;
    rows.reserve(static_cast<int>(grid->GetNumberOfCells()));
    for (vtkIdType cellId = 0; cellId < grid->GetNumberOfCells(); ++cellId)
    {
        vtkCell* cell = grid->GetCell(cellId);
        if (!cell || (cell->GetCellDimension() != targetDimension &&
                      cell->GetCellDimension() != 1))
            continue;
        FieldRow row;
        row.cellId = cellId;
        row.dimension = cell->GetCellDimension();
        row.material = materials ? static_cast<int>(materials->GetTuple1(cellId)) : 2;
        row.layer = effectiveCellLayers.contains(cellId)
                        ? effectiveCellLayers.value(cellId)
                        : (layers ? static_cast<int>(layers->GetTuple1(cellId)) : 1);
        row.center = cellCenter(grid, cell);
        if (row.dimension == 1 || fieldMode == Mode::Disabled)
            row.alfa[2] = 0.0;
        rows.push_back(row);
    }
    if (rows.isEmpty())
    {
        if (errorMessage)
            *errorMessage = QStringLiteral("当前网格没有可导出的实体或杆单元。");
        return false;
    }

    // The staged support branch always opens ALFAIE. A neutral field keeps
    // every material parameter unchanged when equivalent reinforcement is off.
    QVector<QVector<double>> imat;
    if (fieldMode != Mode::Disabled &&
        !loadImat(directory.filePath(QStringLiteral("IMAT.DAT")), &imat, errorMessage))
        return false;

    if (fieldMode == Mode::Conceptual)
    {
        if (excavationFaces.isEmpty())
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("没有可用于概化加固计算的开挖面。");
            return false;
        }
        if (m_cableLength->value() < m_barLength->value())
        {
            if (errorMessage)
                *errorMessage = QStringLiteral("锚索作用深度不能小于锚杆作用深度。");
            return false;
        }
        auto facePoints = vtkSmartPointer<vtkPoints>::New();
        facePoints->SetNumberOfPoints(static_cast<vtkIdType>(excavationFaces.size()));
        for (int i = 0; i < excavationFaces.size(); ++i)
            facePoints->SetPoint(i, excavationFaces.at(i).center.data());
        auto facePoly = vtkSmartPointer<vtkPolyData>::New();
        facePoly->SetPoints(facePoints);
        auto faceLocator = vtkSmartPointer<vtkStaticPointLocator>::New();
        faceLocator->SetDataSet(facePoly);
        faceLocator->BuildLocator();

        int processed = 0;
        for (FieldRow& row : rows)
        {
            if ((++processed & 8191) == 0)
                QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            row.alfa = {{1.0, 0.0, 0.0, 0.0, 0.0}};
            if (row.dimension != targetDimension || row.material == 1 || row.layer < 0)
                continue;
            const int excavationFlag = static_cast<int>(materialValue(imat, row.material, 100));
            if (excavationFlag == -1 || excavationFlag == 1)
                continue;

            const vtkIdType nearestIdx = faceLocator->FindClosestPoint(row.center.data());
            if (nearestIdx < 0 || nearestIdx >= excavationFaces.size())
                continue;
            const ReinforcementFaceSample& nearest = excavationFaces.at(static_cast<int>(nearestIdx));
            const double distance = std::sqrt(distanceSquared(row.center, nearest.center));
            const int nearestLayer = nearest.layer;
            if (distance <= m_barLength->value())
            {
                row.alfa[0] = m_conceptStiffness->value();
                row.alfa[1] = (m_barDeltaC->value() + m_cableDeltaC->value()) * 1.0e6;
                row.alfa[2] = nearestLayer;
            }
            else if (distance < m_cableLength->value())
            {
                row.alfa[0] = m_conceptStiffness->value();
                row.alfa[1] = m_cableDeltaC->value() * 1.0e6;
                row.alfa[2] = nearestLayer;
            }
        }
    }
    else if (fieldMode == Mode::ExistingBars)
    {
            struct Bar
            {
                std::array<double, 3> a{};
                std::array<double, 3> b{};
                int material = 0;
                int layer = -1;
                double length = 0.0;
                double spacing = 0.0;
                double rowSpacing = 0.0;
                double boundingDistance = 0.0;
                double equivalentRadius = 0.0;
                double influenceDistance = 0.0;
                double diameter = 0.0;
                double tensileStrength = 0.0;
                double prestress = 0.0;
                double barE = 0.0;
                double barYield = 0.0;
                int formulaTag = 4;
                std::array<double, 3> minBound{};
                std::array<double, 3> maxBound{};
            };
            const int formula = m_formula->currentData().toInt();
            QVector<Bar> bars;
            for (const FieldRow& row : rows)
            {
                if (row.dimension != 1)
                    continue;
                vtkCell* cell = grid->GetCell(row.cellId);
                if (!cell || cell->GetNumberOfPoints() < 2)
                    continue;
                Bar bar;
                bar.material = row.material;
                bar.layer = row.layer;
                const double configuredArea = materialValue(imat, bar.material, 8);
                if (configuredArea <= 0.0)
                    continue;
                double xyz[3]{};
                grid->GetPoint(cell->GetPointId(0), xyz);
                std::copy(xyz, xyz + 3, bar.a.begin());
                grid->GetPoint(cell->GetPointId(1), xyz);
                std::copy(xyz, xyz + 3, bar.b.begin());
                bar.length = std::sqrt(distanceSquared(bar.a, bar.b));
                if (bar.length <= 1.0e-12)
                    continue;
                bar.spacing = materialValue(imat, bar.material, 38);
                bar.rowSpacing = materialValue(imat, bar.material, 37);
                if (bar.spacing > 0.0 && bar.rowSpacing > 0.0 &&
                    bar.spacing <= 9.9 && bar.rowSpacing <= 9.9)
                {
                    bar.boundingDistance = qMax(bar.spacing, bar.rowSpacing);
                    bar.equivalentRadius = std::sqrt(bar.spacing * bar.rowSpacing / kPi);
                    bar.influenceDistance = qMin(0.5 * bar.length, bar.boundingDistance);
                    bar.diameter = std::sqrt(4.0 * configuredArea / kPi);
                    bar.tensileStrength = materialValue(imat, bar.material, 92);
                    bar.prestress =
                        materialValue(imat, bar.material, 93) * materialValue(imat, bar.material, 89);
                    bar.barE = materialValue(imat, bar.material, 2);
                    bar.barYield = materialValue(imat, bar.material, 12);
                    bar.formulaTag = 4;
                    if (formula == 1)
                    {
                        if (bar.prestress < 0.01)
                            bar.formulaTag = 1;
                        else
                            bar.formulaTag = bar.tensileStrength < 390.0e6 ? 3 : 2;
                    }
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        bar.minBound[axis] = qMin(bar.a[axis], bar.b[axis]) - bar.boundingDistance;
                        bar.maxBound[axis] = qMax(bar.a[axis], bar.b[axis]) + bar.boundingDistance;
                    }
                }
                bars.push_back(bar);
            }
            if (bars.isEmpty())
            {
                if (errorMessage)
                    *errorMessage = QStringLiteral("当前网格中没有已配置杆材料的一维杆单元。请先布置杆单元并完成杆材料设置。");
                return false;
            }

            // 建立 3D 体素空间哈希索引，避免实体单元 × 杆单元 O(N×M) 全量遍历阻塞界面线程。
            constexpr double kVoxelSize = 5.0;
            struct VoxelKey
            {
                int x = 0;
                int y = 0;
                int z = 0;
                bool operator==(const VoxelKey& o) const
                {
                    return x == o.x && y == o.y && z == o.z;
                }
            };
            auto hashVoxel = [](const VoxelKey& k) -> size_t
            {
                const size_t h1 = std::hash<int>{}(k.x);
                const size_t h2 = std::hash<int>{}(k.y);
                const size_t h3 = std::hash<int>{}(k.z);
                return h1 ^ (h2 * 2654435761u) ^ (h3 * 40503u);
            };
            std::unordered_map<VoxelKey, QVector<int>, decltype(hashVoxel)> barGrid(
                static_cast<size_t>(bars.size()) * 4 + 64, hashVoxel);
            for (int barIdx = 0; barIdx < bars.size(); ++barIdx)
            {
                const Bar& bar = bars.at(barIdx);
                if (bar.boundingDistance <= 0.0)
                    continue;
                const int ix0 = static_cast<int>(std::floor(bar.minBound[0] / kVoxelSize));
                const int ix1 = static_cast<int>(std::floor(bar.maxBound[0] / kVoxelSize));
                const int iy0 = static_cast<int>(std::floor(bar.minBound[1] / kVoxelSize));
                const int iy1 = static_cast<int>(std::floor(bar.maxBound[1] / kVoxelSize));
                const int iz0 = static_cast<int>(std::floor(bar.minBound[2] / kVoxelSize));
                const int iz1 = static_cast<int>(std::floor(bar.maxBound[2] / kVoxelSize));
                for (int ix = ix0; ix <= ix1; ++ix)
                {
                    for (int iy = iy0; iy <= iy1; ++iy)
                    {
                        for (int iz = iz0; iz <= iz1; ++iz)
                            barGrid[VoxelKey{ix, iy, iz}].push_back(barIdx);
                    }
                }
            }

            int processed = 0;
            for (FieldRow& row : rows)
            {
                if ((++processed & 8191) == 0)
                    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
                if (row.dimension != targetDimension || row.material == 1 || row.layer < 0)
                    continue;
                const int excavationFlag = static_cast<int>(materialValue(imat, row.material, 100));
                if (excavationFlag == -1 || excavationFlag == 1)
                    continue;
                const VoxelKey cellVoxel{
                    static_cast<int>(std::floor(row.center[0] / kVoxelSize)),
                    static_cast<int>(std::floor(row.center[1] / kVoxelSize)),
                    static_cast<int>(std::floor(row.center[2] / kVoxelSize))};
                const auto bucketIt = barGrid.find(cellVoxel);
                if (bucketIt == barGrid.end())
                    continue;

                const double rockE = materialValue(imat, row.material, 2);
                const double rockC = materialValue(imat, row.material, 12);
                const double rockPhi = materialValue(imat, row.material, 11);
                std::array<double, 4> maxC{};
                std::array<double, 4> maxPhi{};
                std::array<double, 4> maxPressure{};
                bool reinforced = false;
                double maximumStiffnessRatio = 1.0;
                double nearestDistance = std::numeric_limits<double>::max();
                int nearestLayer = -1000;
                for (int barIdx : bucketIt->second)
                {
                    const Bar& bar = bars.at(barIdx);
                    if (row.center[0] < bar.minBound[0] || row.center[0] > bar.maxBound[0] ||
                        row.center[1] < bar.minBound[1] || row.center[1] > bar.maxBound[1] ||
                        row.center[2] < bar.minBound[2] || row.center[2] > bar.maxBound[2])
                        continue;
                    bool within = false;
                    const double distance = pointSegmentDistance(
                        row.center, bar.a, bar.b, 0.5 * bar.equivalentRadius, &within);
                    if (!within || distance >= bar.influenceDistance)
                        continue;

                    FormulaResult result;
                    if (!reinforcementFormula(
                            bar.formulaTag, rockE, rockC, rockPhi, bar.diameter,
                            bar.barE, bar.barYield, bar.spacing, bar.rowSpacing,
                            3.5, bar.prestress, &result))
                        continue;
                    reinforced = true;
                    const int index = qBound(1, bar.formulaTag, 4) - 1;
                    maxC[index] = qMax(maxC[index], result.deltaC);
                    maxPhi[index] = qMax(maxPhi[index], result.deltaPhi);
                    maxPressure[index] = qMax(maxPressure[index], result.deltaPressure);
                    maximumStiffnessRatio = qMax(maximumStiffnessRatio,
                                                  result.stiffnessRatio);
                    if (distance < nearestDistance)
                    {
                        nearestDistance = distance;
                        nearestLayer = bar.layer;
                    }
                }
                if (!reinforced)
                    continue;
                row.alfa[0] = formula == 1 ? m_actualStiffness->value()
                                           : qMax(1.0, maximumStiffnessRatio
                                                           * m_indraratnaStiffnessCorrection->value());
                for (int index = 0; index < 4; ++index)
                {
                    row.alfa[1] += maxC[index];
                    row.alfa[3] += maxPhi[index];
                    row.alfa[4] += maxPressure[index];
                }
                row.alfa[2] = nearestLayer;
            }
        }

    if (!writeAlfaie(alfaiePath, targetDimension, rows, errorMessage))
        return false;
    if (!writeAlfajd(alfajdPath, grid, targetDimension, rows, errorMessage))
        return false;
    return true;
}

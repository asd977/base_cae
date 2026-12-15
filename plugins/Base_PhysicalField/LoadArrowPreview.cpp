#include "LoadArrowPreview.h"

#include <ServiceRegistry.h>
#include <services/VisualWidgetService.h>

#include <vtkActor.h>
#include <vtkArrowSource.h>
#include <vtkCell.h>
#include <vtkFloatArray.h>
#include <vtkGlyph3DMapper.h>
#include <vtkIdList.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkProperty.h>
#include <vtkSmartPointer.h>
#include <vtkUnsignedCharArray.h>
#include <vtkUnstructuredGrid.h>

#include <QVector>
#include <algorithm>
#include <array>
#include <cmath>

namespace
{
constexpr int kMaxPreviewArrows = 160;
constexpr int kMaxGlobalBodyArrows = 36;

struct ArrowAnchor
{
    std::array<double, 3> pos{0.0, 0.0, 0.0};
    std::array<double, 3> dir{0.0, 0.0, 0.0};
    double weight = 1.0;
};

double modelDiagonal(vtkUnstructuredGrid* solid, vtkUnstructuredGrid* line,
                     std::array<double, 3>& outCenter)
{
    vtkUnstructuredGrid* ref = (solid && solid->GetNumberOfPoints() > 0) ? solid : line;
    if (!ref || ref->GetNumberOfPoints() <= 0)
    {
        outCenter = {0.0, 0.0, 0.0};
        return 1.0;
    }
    double b[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    ref->GetBounds(b);
    outCenter = {0.5 * (b[0] + b[1]), 0.5 * (b[2] + b[3]), 0.5 * (b[4] + b[5])};
    const double diag = std::sqrt((b[1] - b[0]) * (b[1] - b[0]) +
                                  (b[3] - b[2]) * (b[3] - b[2]) +
                                  (b[5] - b[4]) * (b[5] - b[4]));
    return diag > 1.0e-9 ? diag : 1.0;
}

bool cellSubEntityCenter(vtkUnstructuredGrid* grid, vtkIdType key, PickMode mode,
                         std::array<double, 3>& outCenter)
{
    if (!grid)
        return false;
    const vtkIdType cellId = (key >> 4);
    const int localId = int(key & 0xF);
    if (cellId < 0 || cellId >= grid->GetNumberOfCells())
        return false;
    vtkCell* cell = grid->GetCell(cellId);
    if (!cell)
        return false;

    vtkIdList* ids = nullptr;
    if (mode == PickMode::Edge)
    {
        if (cell->GetCellDimension() == 1 || localId == 15)
            ids = cell->GetPointIds();
        else if (localId >= 0 && localId < cell->GetNumberOfEdges())
        {
            if (vtkCell* edge = cell->GetEdge(localId))
                ids = edge->GetPointIds();
        }
    }
    else
    {
        if (cell->GetCellDimension() == 2 || localId == 15)
            ids = cell->GetPointIds();
        else if (localId >= 0 && localId < cell->GetNumberOfFaces())
        {
            if (vtkCell* face = cell->GetFace(localId))
                ids = face->GetPointIds();
        }
    }

    if (!ids || ids->GetNumberOfIds() <= 0)
        return false;

    double sum[3] = {0.0, 0.0, 0.0};
    const vtkIdType n = ids->GetNumberOfIds();
    for (vtkIdType i = 0; i < n; ++i)
    {
        const vtkIdType pid = ids->GetId(i);
        if (pid < 0 || pid >= grid->GetNumberOfPoints())
            return false;
        double p[3];
        grid->GetPoint(pid, p);
        sum[0] += p[0];
        sum[1] += p[1];
        sum[2] += p[2];
    }
    outCenter = {sum[0] / double(n), sum[1] / double(n), sum[2] / double(n)};
    return true;
}

void renderArrowAnchors(const QString& propId, const QString& title,
                        const QVector<ArrowAnchor>& anchors, double baseLength,
                        const std::array<unsigned char, 3>& rgb)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;

    visual->removeProp(propId, false);
    if (anchors.isEmpty() || !(baseLength > 1.0e-12))
    {
        visual->render();
        return;
    }

    auto points = vtkSmartPointer<vtkPoints>::New();
    auto dirs = vtkSmartPointer<vtkFloatArray>::New();
    dirs->SetNumberOfComponents(3);
    dirs->SetName("load_preview_dir");
    auto scales = vtkSmartPointer<vtkFloatArray>::New();
    scales->SetNumberOfComponents(1);
    scales->SetName("load_preview_scale");
    auto colors = vtkSmartPointer<vtkUnsignedCharArray>::New();
    colors->SetNumberOfComponents(3);
    colors->SetName("load_preview_rgb");

    points->Allocate(anchors.size());
    dirs->Allocate(anchors.size() * 3);
    scales->Allocate(anchors.size());
    colors->Allocate(anchors.size() * 3);

    for (const ArrowAnchor& anchor : anchors)
    {
        const double len = std::max(1.0e-6, baseLength * anchor.weight);
        // 箭尖精准指向受力点，箭尾沿反方向退后一个箭长，直观体现“施加作用力”
        const double tail[3] = {
            anchor.pos[0] - anchor.dir[0] * len,
            anchor.pos[1] - anchor.dir[1] * len,
            anchor.pos[2] - anchor.dir[2] * len
        };
        const float dir[3] = {
            static_cast<float>(anchor.dir[0]),
            static_cast<float>(anchor.dir[1]),
            static_cast<float>(anchor.dir[2])
        };
        points->InsertNextPoint(tail);
        dirs->InsertNextTuple(dir);
        scales->InsertNextValue(static_cast<float>(len));
        colors->InsertNextTypedTuple(rgb.data());
    }

    auto poly = vtkSmartPointer<vtkPolyData>::New();
    poly->SetPoints(points);
    poly->GetPointData()->AddArray(dirs);
    poly->GetPointData()->AddArray(scales);
    poly->GetPointData()->SetScalars(colors);

    auto arrow = vtkSmartPointer<vtkArrowSource>::New();
    arrow->SetTipResolution(10);
    arrow->SetShaftResolution(10);
    arrow->SetTipLength(0.34);
    arrow->SetTipRadius(0.085);
    arrow->SetShaftRadius(0.028);

    auto mapper = vtkSmartPointer<vtkGlyph3DMapper>::New();
    mapper->SetInputData(poly);
    mapper->SetSourceConnection(arrow->GetOutputPort());
    mapper->OrientOn();
    mapper->SetOrientationModeToDirection();
    mapper->SetOrientationArray("load_preview_dir");
    mapper->SetScaleModeToScaleByMagnitude();
    mapper->SetScaleArray("load_preview_scale");
    mapper->SetScaleFactor(1.0);
    mapper->SetScalarModeToUsePointData();
    mapper->SetColorModeToDirectScalars();
    mapper->ScalarVisibilityOn();

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    actor->GetProperty()->LightingOn();
    actor->GetProperty()->SetAmbient(0.42);
    actor->GetProperty()->SetDiffuse(0.70);
    actor->GetProperty()->SetSpecular(0.15);

    visual->addProp(propId, actor, title, title, false, false);
    visual->render();
}
} // namespace

void LoadArrowPreview::clear(const QString& propId, bool renderNow)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;
    visual->removeProp(propId, false);
    if (renderNow)
        visual->render();
}

void LoadArrowPreview::showBoundaryVectorPreview(const QString& propId, const QString& title,
                                                 const QString& domain, const QString& uuid,
                                                 PickMode mode, double fx, double fy, double fz,
                                                 const std::array<unsigned char, 3>& rgb)
{
    const double mag = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (!(mag > 1.0e-18))
    {
        clear(propId, true);
        return;
    }

    PickManager& pm = PickManager::instance();
    vtkUnstructuredGrid* solid = pm.solidGrid();
    vtkUnstructuredGrid* line = pm.lineGrid();
    std::array<double, 3> center;
    const double diag = modelDiagonal(solid, line, center);

    QVector<std::array<double, 3>> positions;
    auto collect = [&](vtkUnstructuredGrid* grid, GridKind kind)
    {
        if (!grid)
            return;
        const QVector<vtkIdType> keys = pm.getIdList(domain, uuid, mode, kind);
        if (keys.isEmpty())
            return;
        const int stride = std::max(1, int(std::ceil(double(keys.size()) / double(kMaxPreviewArrows))));
        for (int i = 0; i < keys.size(); i += stride)
        {
            std::array<double, 3> pos;
            if (cellSubEntityCenter(grid, keys[i], mode, pos))
                positions.push_back(pos);
        }
    };
    collect(solid, GridKind::Solid);
    collect(line, GridKind::Line);

    if (positions.isEmpty())
    {
        clear(propId, true);
        return;
    }

    const std::array<double, 3> unitDir = {fx / mag, fy / mag, fz / mag};
    QVector<ArrowAnchor> anchors;
    anchors.reserve(positions.size());
    for (const auto& pos : positions)
        anchors.push_back({pos, unitDir, 1.0});

    renderArrowAnchors(propId, title, anchors, diag * 0.058, rgb);
}

void LoadArrowPreview::showNodeVectorPreview(const QString& propId, const QString& title,
                                             const QString& domain, const QString& uuid,
                                             double fx, double fy, double fz,
                                             const std::array<unsigned char, 3>& rgb,
                                             bool globalFallbackWhenEmpty)
{
    const double mag = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (!(mag > 1.0e-18))
    {
        clear(propId, true);
        return;
    }

    PickManager& pm = PickManager::instance();
    vtkUnstructuredGrid* solid = pm.solidGrid();
    vtkUnstructuredGrid* line = pm.lineGrid();
    std::array<double, 3> center;
    const double diag = modelDiagonal(solid, line, center);

    QVector<std::array<double, 3>> positions;
    auto collectSelected = [&](vtkUnstructuredGrid* grid, GridKind kind)
    {
        if (!grid)
            return;
        const QVector<vtkIdType> pids = pm.getSelectedPointIds(domain, uuid, kind);
        if (pids.isEmpty())
            return;
        const int stride = std::max(1, int(std::ceil(double(pids.size()) / double(kMaxPreviewArrows))));
        for (int i = 0; i < pids.size(); i += stride)
        {
            const vtkIdType pid = pids[i];
            if (pid < 0 || pid >= grid->GetNumberOfPoints())
                continue;
            double p[3];
            grid->GetPoint(pid, p);
            positions.push_back({p[0], p[1], p[2]});
        }
    };
    collectSelected(solid, GridKind::Solid);
    collectSelected(line, GridKind::Line);

    if (positions.isEmpty() && globalFallbackWhenEmpty)
    {
        vtkUnstructuredGrid* ref = (solid && solid->GetNumberOfPoints() > 0) ? solid : line;
        if (ref && ref->GetNumberOfPoints() > 0)
        {
            const vtkIdType total = ref->GetNumberOfPoints();
            const vtkIdType stride = std::max<vtkIdType>(1, total / kMaxGlobalBodyArrows);
            for (vtkIdType pid = 0; pid < total && positions.size() < kMaxGlobalBodyArrows;
                 pid += stride)
            {
                double p[3];
                ref->GetPoint(pid, p);
                positions.push_back({p[0], p[1], p[2]});
            }
        }
    }

    if (positions.isEmpty())
    {
        clear(propId, true);
        return;
    }

    const std::array<double, 3> unitDir = {fx / mag, fy / mag, fz / mag};
    QVector<ArrowAnchor> anchors;
    anchors.reserve(positions.size());
    for (const auto& pos : positions)
        anchors.push_back({pos, unitDir, 1.0});

    renderArrowAnchors(propId, title, anchors, diag * 0.058, rgb);
}

void LoadArrowPreview::showTrapezoidalPreview(const QString& propId, const QString& title,
                                              const QString& domain, const QString& uuid,
                                              PickMode mode, int idir, double height, double rho,
                                              double pgrout, int verticalAxis)
{
    PickManager& pm = PickManager::instance();
    vtkUnstructuredGrid* solid = pm.solidGrid();
    vtkUnstructuredGrid* line = pm.lineGrid();
    std::array<double, 3> modelCenter;
    const double diag = modelDiagonal(solid, line, modelCenter);

    const int loadAxis = std::clamp(idir - 1, 0, 2);
    const int vAxis = std::clamp(verticalAxis - 1, 0, 2);

    QVector<std::array<double, 3>> positions;
    auto collect = [&](vtkUnstructuredGrid* grid, GridKind kind)
    {
        if (!grid)
            return;
        const QVector<vtkIdType> keys = pm.getIdList(domain, uuid, mode, kind);
        if (keys.isEmpty())
            return;
        const int stride = std::max(1, int(std::ceil(double(keys.size()) / double(kMaxPreviewArrows))));
        for (int i = 0; i < keys.size(); i += stride)
        {
            std::array<double, 3> pos;
            if (cellSubEntityCenter(grid, keys[i], mode, pos))
                positions.push_back(pos);
        }
    };
    collect(solid, GridKind::Solid);
    collect(line, GridKind::Line);

    if (positions.isEmpty())
    {
        clear(propId, true);
        return;
    }

    double maxAbsP = 0.0;
    QVector<double> pressures;
    pressures.reserve(positions.size());
    for (const auto& pos : positions)
    {
        const double p = std::max(height - pos[vAxis], 0.0) * rho * 9.81 + pgrout;
        pressures.push_back(p);
        maxAbsP = std::max(maxAbsP, std::abs(p));
    }

    if (!(maxAbsP > 1.0e-12))
    {
        clear(propId, true);
        return;
    }

    QVector<ArrowAnchor> anchors;
    anchors.reserve(positions.size());
    for (int i = 0; i < positions.size(); ++i)
    {
        const double p = pressures[i];
        if (std::abs(p) <= 1.0e-12)
            continue;
        const auto& pos = positions[i];
        // 正压力沿选定轴指向模型内侧，负压力向外，直观反映侧压梯度方向
        const double inwardSign = (pos[loadAxis] <= modelCenter[loadAxis]) ? 1.0 : -1.0;
        const double dirSign = (p >= 0.0) ? inwardSign : -inwardSign;
        std::array<double, 3> dir = {0.0, 0.0, 0.0};
        dir[loadAxis] = dirSign;
        const double ratio = std::abs(p) / maxAbsP;
        const double weight = 0.35 + 0.80 * ratio;
        anchors.push_back({pos, dir, weight});
    }

    renderArrowAnchors(propId, title, anchors, diag * 0.062, {30, 136, 198});
}

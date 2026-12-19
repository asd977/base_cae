#include "CaveBoltRepairDialog.h"
#include "CaveBoltRepair.h"

#include <services/MeshModuleControllerService.h>
#include <services/VisualWidgetService.h>
#include <QCheckBox>
#include <QDialog>
#include <QSignalBlocker>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QVBoxLayout>
#include <vtkActor.h>
#include <vtkCamera.h>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkLineSource.h>
#include <vtkPointData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkRenderer.h>
#include <vtkSphereSource.h>
#include <vtkUnstructuredGrid.h>

namespace CaveBoltRepair
{
namespace
{
class Preview
{
    VisualWidgetService* view;
    vtkSmartPointer<vtkCamera> camera;
    vtkSmartPointer<vtkActor> surface, lines;
    double opacity = 1;
    int visible = 0;
    const QString rodId = QStringLiteral("cave.bolt.preview.rod");
    const QString startId = QStringLiteral("cave.bolt.preview.start");
    const QString finishId = QStringLiteral("cave.bolt.preview.finish");

    void draw(const QString& id, vtkAlgorithmOutput* output, double r, double g, double b)
    {
        vtkNew<vtkPolyDataMapper> mapper;
        mapper->SetInputConnection(output);
        auto actor = vtkSmartPointer<vtkActor>::New();
        actor->SetMapper(mapper);
        actor->PickableOff();
        actor->GetProperty()->SetColor(r,g,b);
        actor->GetProperty()->SetLineWidth(4);
        actor->GetProperty()->LightingOff();
        view->removeProp(id, false);
        view->addProp(id, actor, {}, {}, false, false);
    }

public:
    explicit Preview(VisualWidgetService* v) : view(v) {}
    void focus(const Conflict& c)
    {
        if (!view || !view->renderer())
            return;
        if (!camera)
        {
            camera = vtkSmartPointer<vtkCamera>::New();
            camera->DeepCopy(view->renderer()->GetActiveCamera());
            surface = vtkActor::SafeDownCast(view->getProp(QStringLiteral("mesh.imported.surface")));
            lines = vtkActor::SafeDownCast(view->getProp(QStringLiteral("mesh.imported.line")));
            if (surface)
            {
                opacity = surface->GetProperty()->GetOpacity();
                surface->GetProperty()->SetOpacity(0.12);
            }
            if (lines)
            {
                visible = lines->GetVisibility();
                lines->VisibilityOff();
            }
        }
        vtkNew<vtkLineSource> rod;
        rod->SetPoint1(c.original.data());
        rod->SetPoint2(c.opposite.data());
        draw(rodId, rod->GetOutputPort(), 0.1, 0.35, 1);
        vtkNew<vtkSphereSource> marker;
        marker->SetCenter(c.original.data());
        marker->SetRadius(std::max(.01, c.length * .012));
        draw(startId, marker->GetOutputPort(), 1, .15, .05);
        view->removeProp(finishId, false);
        if (c.repairable)
        {
            vtkNew<vtkSphereSource> end;
            end->SetCenter(c.proposed.data());
            end->SetRadius(std::max(.008, c.length * .009));
            draw(finishId, end->GetOutputPort(), 0, .85, .35);
        }
        double bounds[6];
        for (int k = 0; k < 3; ++k)
        {
            bounds[2*k] = std::min(c.original[k], c.opposite[k]) - .02;
            bounds[2*k+1] = std::max(c.original[k], c.opposite[k]) + .02;
        }
        view->focusBounds(bounds, 1.4, true);
    }
    ~Preview()
    {
        if (!camera)
            return;
        view->removeProp(rodId, false);
        view->removeProp(startId, false);
        view->removeProp(finishId, false);
        if (surface)
            surface->GetProperty()->SetOpacity(opacity);
        if (lines)
            lines->SetVisibility(visible);
        if (view->renderer())
            view->renderer()->GetActiveCamera()->DeepCopy(camera);
        view->render();
    }
};

using Changes = QHash<qint64, Point>;
enum Action { Close, Apply, Undo };
Action choose(QWidget* parent, VisualWidgetService* visual, const Inspection& scan,
              const QHash<int, qint64>& pointIds, Changes& changes, int applied)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("锚杆检查与修复"));
    dialog.setObjectName(QStringLiteral("caveBoltRepairDialog"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* summary = new QLabel(QStringLiteral("已检查 %1 根    未连接 %2 个端点    已调整 %3 个端点")
        .arg(scan.checked).arg(scan.conflicts.size()).arg(applied));
    layout->addWidget(summary);
    auto* table = new QTableWidget(scan.conflicts.size(), 7);
    table->setHorizontalHeaderLabels({QStringLiteral("级次"), QStringLiteral("锚杆单元"),
        QStringLiteral("端点"), QStringLiteral("节点"), QStringLiteral("原长 (m)"),
        QStringLiteral("调整后 (m)"), QStringLiteral("缩短 (m)")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table);
    int selectable = 0;
    for (int i = 0; i < scan.conflicts.size(); ++i)
    {
        const auto& c = scan.conflicts[i];
        const QStringList fields = {QString::number(c.stage), QString::number(c.element),
            QString::number(c.end), QString::number(c.node), QString::number(c.length, 'f', 5),
            c.repairable ? QString::number(c.length - c.movement, 'f', 5) : QStringLiteral("手动处理"),
            c.repairable ? QString::number(c.movement, 'f', 5) : QStringLiteral("—")};
        for (int j = 0; j < fields.size(); ++j)
            table->setItem(i, j, new QTableWidgetItem(fields[j]));
        if (c.repairable)
        {
            table->item(i, 0)->setCheckState(Qt::Unchecked);
            ++selectable;
        }
    }
    auto* buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    auto* all = new QCheckBox(QStringLiteral("全选可修复项"));
    auto* focus = new QPushButton(QStringLiteral("定位"));
    auto* apply = new QPushButton(QStringLiteral("应用所选"));
    auto* undo = new QPushButton(QStringLiteral("撤销本次调整"));
    auto* close = new QPushButton(QStringLiteral("关闭"));
    buttons->addWidget(all);
    buttons->addWidget(focus);
    buttons->addStretch();
    buttons->addWidget(undo);
    buttons->addWidget(apply);
    buttons->addWidget(close);
    close->setDefault(true);
    apply->setAutoDefault(false);
    undo->setAutoDefault(false);
    undo->setVisible(applied > 0);
    all->setEnabled(selectable);
    apply->setEnabled(false);
    focus->setEnabled(visual && table->rowCount());
    if (table->rowCount())
        table->selectRow(0);
    Preview preview(visual);
    const auto locate = [&]() {
        if (table->currentRow() >= 0)
            preview.focus(scan.conflicts[table->currentRow()]);
    };
    QObject::connect(focus, &QPushButton::clicked, &dialog, locate);
    QObject::connect(table, &QTableWidget::cellDoubleClicked, &dialog, locate);
    int selected = 0;
    QObject::connect(table, &QTableWidget::itemChanged, &dialog, [&](QTableWidgetItem* item) {
        selected += item->checkState() == Qt::Checked ? 1 : -1;
        QSignalBlocker block(all);
        all->setChecked(selected == selectable);
        apply->setEnabled(selected > 0);
        apply->setText(QStringLiteral("应用所选 (%1)").arg(selected));
    });
    QObject::connect(all, &QCheckBox::toggled, &dialog, [&](bool on) {
        for (int i = 0; i < table->rowCount(); ++i)
            if (scan.conflicts[i].repairable)
                table->item(i, 0)->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    });
    QObject::connect(apply, &QPushButton::clicked, &dialog, [&]() {
        for (int i = 0; i < table->rowCount(); ++i)
        {
            const auto& c = scan.conflicts[i];
            if (c.repairable && table->item(i, 0)->checkState() == Qt::Checked)
                changes.insert(pointIds.value(c.node, -1), c.proposed);
        }
        dialog.done(Apply);
    });
    QObject::connect(undo, &QPushButton::clicked, &dialog, [&]() { dialog.done(Undo); });
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    dialog.resize(660, table->rowCount() ? 425 : 165);
    if (parent)
        dialog.move(parent->window()->mapToGlobal(QPoint(30, 170)));
    return static_cast<Action>(dialog.exec());
}
}

Report review(QWidget* parent, MeshModuleControllerService* service, VisualWidgetService* visual,
              const QMap<int, int>& removalBySource, const QSet<int>& inactiveMaterials, int lastStage)
{
    const auto failure = [parent](const QString& error) {
        QMessageBox::warning(parent, QStringLiteral("锚杆检查与修复"), error);
        return Report{};
    };
    const auto grid = service ? service->getVtkUnstructuredGrid() : vtkSmartPointer<vtkUnstructuredGrid>{};
    if (!grid || !grid->GetNumberOfCells())
        return failure(QStringLiteral("没有可检查的网格"));

    // Use the same numbering as IIIN. Point IDs survive export, cell IDs
    // are dense after filtering lower-dimensional boundary elements.
    QHash<int, qint64> pointIds;
    auto* nodes = grid->GetPointData()->GetArray("node_id");
    for (vtkIdType pid = 0; pid < grid->GetNumberOfPoints(); ++pid)
        pointIds.insert(nodes ? int(nodes->GetTuple1(pid)) : int(pid+1), pid);
    auto* ids = grid->GetCellData()->GetArray("elem_id");
    QVector<int> sourceIds{0};
    QMap<int, int> removal;
    for (vtkIdType cid = 0; cid < grid->GetNumberOfCells(); ++cid)
    {
        auto* cell = grid->GetCell(cid);
        if (!cell || (cell->GetCellDimension() != 3 && cell->GetCellDimension() != 1))
            continue;
        const int source = ids ? int(ids->GetTuple1(cid)) : int(cid+1);
        if (cell->GetCellDimension() == 3 && removalBySource.contains(source))
            removal.insert(sourceIds.size(), removalBySource.value(source));
        sourceIds.append(source);
    }
    if (removal.size() != removalBySource.size() || pointIds.size() != grid->GetNumberOfPoints())
        return failure(QStringLiteral("开挖区域或节点编号与当前网格不一致"));

    QTemporaryDir dir;
    Changes originals;
    while (true)
    {
        const QString path = dir.filePath(QStringLiteral("IIIN.DAT"));
        QString error;
        if (!dir.isValid() || !service->exportIiinDatFile(path, &error))
            return failure(error.isEmpty() ? QStringLiteral("无法导出网格") : error);
        const auto stamp = grid->GetMTime();
        Inspection scan;
        std::atomic_bool stop{false};
        QProgressDialog progress(QStringLiteral("正在检查锚杆连接…"), QStringLiteral("取消"), 0, 0, parent);
        if (!originals.isEmpty())
            progress.setCancelButton(nullptr);
        progress.setMinimumDuration(0);
        progress.setWindowTitle(QStringLiteral("锚杆检查与修复"));
        auto* worker = QThread::create([&]() {
            EmbeddedBar::Mesh mesh;
            if (!mesh.load(path, 3, sourceIds.size()-1) || stop.load())
                return;
            for (int id = 1; id < mesh.elements.size(); ++id)
            {
                auto& cell = mesh.elements[id];
                if (cell.type != 1 && !removal.contains(id) && inactiveMaterials.contains(cell.material))
                    cell.material = 1;
            }
            scan = inspect(mesh, removal, lastStage, &stop);
            for (auto& c : scan.conflicts)
                c.element = sourceIds.at(c.element);
        });
        QObject::connect(worker, &QThread::finished, &progress, &QDialog::accept, Qt::QueuedConnection);
        worker->start();
        const bool cancelled = progress.exec() != QDialog::Accepted;
        stop.store(true);
        worker->wait();
        delete worker;
        if (cancelled)
            return {};
        if (!scan.complete)
            return failure(QStringLiteral("无法读取三维网格或锚杆节点"));
        for (auto& c : scan.conflicts)
        {
            const auto pid = pointIds.value(c.node, -1);
            if (pid < 0)
                return failure(QStringLiteral("锚杆节点编号与当前网格不一致"));
            Point actual;
            grid->GetPoint(pid, actual.data());
            for (int k = 0; k < 3; ++k)
                if (std::abs(actual[k] - c.original[k]) > 1.e-5)
                    c.repairable = false;
        }
        Changes changes;
        const auto action = choose(parent, visual, scan, pointIds, changes, originals.size());
        if (grid != service->getVtkUnstructuredGrid() || grid->GetMTime() != stamp)
            return failure(QStringLiteral("网格已变化，请重新检查"));
        if (action == Close)
        {
            Report report;
            report.complete = true;
            for (const auto& c : scan.conflicts)
                ++report.byStage[c.stage];
            return report;
        }
        if (action == Undo)
            changes = originals;
        else
            for (auto it = changes.cbegin(); it != changes.cend(); ++it)
                if (!originals.contains(it.key()))
                    grid->GetPoint(it.key(), originals[it.key()].data());
        if (!service->moveIsolatedBarEndpoints(grid, changes))
            return failure(QStringLiteral("锚杆节点被共用或网格已变化，未应用调整"));
        if (action == Undo)
            originals.clear();
    }
}
}

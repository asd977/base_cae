#include "CellAreaPickGeometry.h"
#include "EventManager.h"
#include "PickManager.h"
#include "PluginInterface.h"
#include "ProjectNode.h"
#include "PublicConstants.h"
#include "PublicVariables.h"
#include "ServiceRegistry.h"
#include "StyleManager.h"
#include "services/MaterialManagerService.h"
#include "services/MeshModuleControllerService.h"
#include "services/ProjectManagerService.h"
#include "services/UiFrameService.h"
#include "services/VisualWidgetService.h"
#include "struct/MeshMap.h"
#include "../plugins/Base_Mesh/core/SmeshGridMerger.h"
#include "../plugins/Base_Solver/CaveExcavationBodyPage.h"
#include "../plugins/Base_Solver/SlopeExcavationProtocol.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QLineEdit>
#include <QMenu>
#include <QPluginLoader>
#include <QPushButton>
#include <QSet>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUuid>

#include <vtkActor.h>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkIdList.h>
#include <vtkIntArray.h>
#include <vtkMapper.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>
#include <vtkUnstructuredGrid.h>
#include <vtkUnstructuredGridWriter.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace
{
void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

class TestProjectTree final : public ProjectManagerService
{
  public:
    void addTreeItem(ProjectNode* node) override
    {
        if (!node)
            return;
        if (node->data(0, ProjectNode::RoleModule).toString() == QStringLiteral("Material"))
        {
            for (int i = m_tree.topLevelItemCount() - 1; i >= 0; --i)
            {
                if (m_tree.topLevelItem(i)->data(0, ProjectNode::RoleModule).toString() == QStringLiteral("Material"))
                    delete m_tree.takeTopLevelItem(i);
            }
        }
        m_tree.addTopLevelItem(node);
    }

    void setCurrentItem(ProjectNode* node) override
    {
        m_tree.setCurrentItem(node);
    }

    ProjectNode* findNodeByUuid(const QString& uuid) override
    {
        for (QTreeWidgetItemIterator it(&m_tree); *it; ++it)
            if (auto* node = dynamic_cast<ProjectNode*>(*it); node && node->getUuid() == uuid)
                return node;
        return nullptr;
    }

    ProjectNode* currentItem() const
    {
        return dynamic_cast<ProjectNode*>(m_tree.currentItem());
    }

    void setNodeDimmed(const QString& uuid, bool dimmed) override
    {
        Q_UNUSED(uuid);
        Q_UNUSED(dimmed);
    }

  private:
    QTreeWidget m_tree;
};

vtkSmartPointer<vtkUnstructuredGrid> makeHexStripGrid(int count, int regionId, int matypeId)
{
    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    auto points = vtkSmartPointer<vtkPoints>::New();

    QHash<QString, vtkSmartPointer<vtkIntArray>> arrays;
    for (const QString& name : {"MATYPE", "LAYER", "src_part", "KETYPE", "CELL_DIM", "elem_id"})
    {
        auto arr = vtkSmartPointer<vtkIntArray>::New();
        arr->SetName(name.toUtf8().constData());
        arrays.insert(name, arr);
        grid->GetCellData()->AddArray(arr);
    }

    for (int ix = 0; ix <= count; ++ix)
    {
        const double x = static_cast<double>(ix);
        for (int iz = 0; iz <= 1; ++iz)
        {
            const double z = static_cast<double>(iz);
            for (int iy = 0; iy <= 1; ++iy)
                points->InsertNextPoint(x, static_cast<double>(iy), z);
        }
    }
    const auto ptIndex = [](int ix, int iy, int iz) -> vtkIdType
    {
        return static_cast<vtkIdType>(ix * 4 + iz * 2 + iy);
    };

    for (int i = 0; i < count; ++i)
    {
        vtkIdType hex[8] = {ptIndex(i, 0, 0), ptIndex(i + 1, 0, 0), ptIndex(i + 1, 1, 0), ptIndex(i, 1, 0),
                            ptIndex(i, 0, 1), ptIndex(i + 1, 0, 1), ptIndex(i + 1, 1, 1), ptIndex(i, 1, 1)};
        const vtkIdType cid = grid->InsertNextCell(VTK_HEXAHEDRON, 8, hex);
        arrays["MATYPE"]->InsertNextValue(matypeId);
        arrays["LAYER"]->InsertNextValue(1);
        arrays["src_part"]->InsertNextValue(regionId);
        arrays["KETYPE"]->InsertNextValue(6);
        arrays["CELL_DIM"]->InsertNextValue(3);
        arrays["elem_id"]->InsertNextValue(static_cast<int>(cid + 1));
    }

    grid->SetPoints(points);
    return grid;
}

bool writeVtkGrid(vtkUnstructuredGrid* grid, const QString& path)
{
    auto writer = vtkSmartPointer<vtkUnstructuredGridWriter>::New();
    writer->SetFileName(path.toUtf8().constData());
    writer->SetInputData(grid);
    return writer->Write() == 1;
}

void testPolygonAndContainment()
{
    // Concave L-shaped polygon: [0,10]x[0,10] minus upper-right quadrant [5,10]x[5,10].
    const QVector<QPointF> lPoly{
        {0.0, 0.0}, {10.0, 0.0}, {10.0, 5.0}, {5.0, 5.0}, {5.0, 10.0}, {0.0, 10.0}};

    check(CellAreaPickGeometry::pointInPolygon2D(2.0, 2.0, lPoly),
          "point inside concave polygon");
    check(CellAreaPickGeometry::pointInPolygon2D(2.5, 7.5, lPoly),
          "point inside upper arm of L polygon");
    check(!CellAreaPickGeometry::pointInPolygon2D(7.5, 7.5, lPoly),
          "point inside concave notch must be outside");
    check(!CellAreaPickGeometry::pointInPolygon2D(-1.0, 5.0, lPoly),
          "exterior point must be outside");

    // Convex box [0,10]x[0,10] to verify Centroid / AllNodes / Crossing modes.
    const QVector<QPointF> box{{0.0, 0.0}, {10.0, 0.0}, {10.0, 10.0}, {0.0, 10.0}};

    const QVector<QPointF> insidePts{{2.0, 2.0}, {4.0, 2.0}, {4.0, 4.0}, {2.0, 4.0}};
    check(CellAreaPickGeometry::cellMatchesArea2D(insidePts, {3.0, 3.0}, box, CellPickContainment::Centroid),
          "fully inside cell matches Centroid");
    check(CellAreaPickGeometry::cellMatchesArea2D(insidePts, {3.0, 3.0}, box, CellPickContainment::AllNodes),
          "fully inside cell matches AllNodes");
    check(CellAreaPickGeometry::cellMatchesArea2D(insidePts, {3.0, 3.0}, box, CellPickContainment::Crossing),
          "fully inside cell matches Crossing");

    // Centroid inside (8, 5), one edge extending outside to x=12.
    const QVector<QPointF> partialPts{{6.0, 4.0}, {12.0, 4.0}, {12.0, 6.0}, {6.0, 6.0}};
    check(CellAreaPickGeometry::cellMatchesArea2D(partialPts, {8.0, 5.0}, box, CellPickContainment::Centroid),
          "centroid-inside cell matches Centroid");
    check(!CellAreaPickGeometry::cellMatchesArea2D(partialPts, {8.0, 5.0}, box, CellPickContainment::AllNodes),
          "partial cell fails AllNodes");
    check(CellAreaPickGeometry::cellMatchesArea2D(partialPts, {8.0, 5.0}, box, CellPickContainment::Crossing),
          "partial cell matches Crossing");

    // Centroid outside (12, 5), corners all outside, yet edges cross right boundary x=10 (8..15).
    const QVector<QPointF> straddlePts{{8.0, 4.0}, {15.0, 4.0}, {15.0, 6.0}, {8.0, 6.0}};
    check(!CellAreaPickGeometry::cellMatchesArea2D(straddlePts, {12.0, 5.0}, box, CellPickContainment::Centroid),
          "straddling cell with centroid outside fails Centroid");
    check(!CellAreaPickGeometry::cellMatchesArea2D(straddlePts, {12.0, 5.0}, box, CellPickContainment::AllNodes),
          "straddling cell fails AllNodes");
    check(CellAreaPickGeometry::cellMatchesArea2D(straddlePts, {12.0, 5.0}, box, CellPickContainment::Crossing),
          "straddling cell matches Crossing");

    // Edge crosses polygon through interior even with zero vertices inside: segment (-2, 5)-(12, 5).
    const QVector<QPointF> skewPts{{-2.0, 5.0}, {12.0, 5.0}, {12.0, 12.0}, {-2.0, 12.0}};
    check(CellAreaPickGeometry::cellMatchesArea2D(skewPts, {5.0, 11.0}, box, CellPickContainment::Crossing),
          "segment crossing polygon boundary matches Crossing");

    // Far exterior cell fails all containment modes.
    const QVector<QPointF> farPts{{20.0, 20.0}, {22.0, 20.0}, {22.0, 22.0}, {20.0, 22.0}};
    check(!CellAreaPickGeometry::cellMatchesArea2D(farPts, {21.0, 21.0}, box, CellPickContainment::Centroid),
          "far cell fails Centroid");
    check(!CellAreaPickGeometry::cellMatchesArea2D(farPts, {21.0, 21.0}, box, CellPickContainment::AllNodes),
          "far cell fails AllNodes");
    check(!CellAreaPickGeometry::cellMatchesArea2D(farPts, {21.0, 21.0}, box, CellPickContainment::Crossing),
          "far cell fails Crossing");

    std::cout << "Geometry: 2D polygon and Centroid/AllNodes/Crossing checks passed\n";
}

void testWorkflowWithPlugins(QApplication& app)
{
    check(StyleManager::applyTheme(app, "blue"), "apply theme");
    auto& registry = ServiceRegistry::instance();
    const auto startPlugin = [](const QString& name) {
        auto* loader = new QPluginLoader(QCoreApplication::applicationDirPath() + "/plugins/" + name + ".dll");
        check(loader->load(), qPrintable(loader->errorString()));
        auto* plugin = qobject_cast<PluginInterface*>(loader->instance());
        check(plugin, qPrintable("plugin interface missing: " + name));
        plugin->start();
    };
    for (const QString& name : {"Base_UiFrame", "Base_Visualization", "Base_ProjectManager",
                                "Base_Output", "Base_Mesh"})
        startPlugin(name);

    TestProjectTree testTree;
    auto* previousTree = registry.getService<ProjectManagerService>();
    registry.registerService<ProjectManagerService>(&testTree);
    startPlugin(QStringLiteral("Base_MaterialManager"));

    auto* mesh = registry.getService<MeshModuleControllerService>();
    auto* materials = registry.getService<MaterialManagerService>();
    check(mesh && materials, "mesh and material services");

    QTemporaryDir projectDir;
    check(projectDir.isValid(), "temporary project dir");
    check(QDir().mkpath(QFileInfo(QDir(projectDir.path()).filePath(PublicConstants::kMeshProjectFileName)).absolutePath()),
          "project data subdir");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey, projectDir.path(), "mesh-group-test");

    mesh->newProject();
    materials->newProject();

    // 4-cell hex strip in REGION=1, MATYPE=1.
    const QString vtkPath = projectDir.filePath("strip4.vtk");
    auto grid = makeHexStripGrid(4, 1, 1);
    check(writeVtkGrid(grid, vtkPath), "write 4-cell vtk");
    QString err;
    check(mesh->importGeneratedSmeshMesh(vtkPath, &err), qPrintable(err));

    check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0, 1, 2, 3}),
          "initial REGION=1 contains all 4 cells");

    // 1. Overlapping non-carving Selection groups + carving group + persistence across reload.
    int softId = 0;
    check(mesh->saveSelectionGroup(0, QStringLiteral("软弱带"), {1, 2}, QStringLiteral("#FF5722"),
                                   false, &softId, &err) && softId > 0,
          qPrintable(err));
    int excavId = 0;
    check(mesh->saveSelectionGroup(0, QStringLiteral("第二级开挖体"), {0, 1}, QStringLiteral("#00BCD4"),
                                   false, &excavId, &err) && excavId > 0 && excavId != softId,
          qPrintable(err));
    int carvedId = 0;
    check(mesh->saveSelectionGroup(0, QStringLiteral("独立剥离区"), {3}, QStringLiteral("#9C27B0"),
                                   true, &carvedId, &err) && carvedId > 0,
          qPrintable(err));

    check((mesh->domainCells({"Selection", 3, softId}) == QSet<MeshIdType>{1, 2}),
          "Selection group 软弱带 retains cells {1,2}");
    check((mesh->domainCells({"Selection", 3, excavId}) == QSet<MeshIdType>{0, 1}),
          "Overlapping Selection group 第二级开挖体 retains cells {0,1}");
    check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0, 1, 2}),
          "Carving removes cell 3 from REGION=1 while leaving non-carved overlap cells");

    // Delete carved group before material/excavation tests? Keep it, just verify persistence first!
    check(mesh->saveProject(), "save mesh project");
    mesh->closeProject();
    check(mesh->loadProject(), "reload mesh project");

    const QVector<MeshTagSet> reloadedTags = mesh->selectionTagSets(true);
    check(reloadedTags.size() == 3, "3 custom Selection groups persisted across reload");
    std::array<double, 6> softBoundsBeforeRemesh{};
    bool foundSoft = false;
    bool foundExcav = false;
    for (const MeshTagSet& tag : reloadedTags)
    {
        check(!tag.stale, "reloaded selection groups are not stale");
        check(tag.hasRefBounds, "reloaded selection group preserves refBounds");
        if (tag.key.id == softId)
        {
            foundSoft = true;
            softBoundsBeforeRemesh = tag.refBounds;
            check(tag.name == QStringLiteral("软弱带") && tag.colorHex == QStringLiteral("#FF5722"),
                  "soft group metadata reloaded");
            check((QSet<MeshIdType>(tag.cellIds.cbegin(), tag.cellIds.cend()) == QSet<MeshIdType>{1, 2}),
                  "soft group cells reloaded");
        }
        else if (tag.key.id == excavId)
        {
            foundExcav = true;
            check(tag.name == QStringLiteral("第二级开挖体") && tag.colorHex == QStringLiteral("#00BCD4"),
                  "excavation group metadata reloaded");
            check((QSet<MeshIdType>(tag.cellIds.cbegin(), tag.cellIds.cend()) == QSet<MeshIdType>{0, 1}),
                  "excavation group cells reloaded");
        }
    }
    check(foundSoft && foundExcav, "both primary Selection groups reloaded");
    check(std::abs(softBoundsBeforeRemesh[0] - 1.0) < 1e-6 && std::abs(softBoundsBeforeRemesh[1] - 3.0) < 1e-6,
          "soft group refBounds cover x=[1, 3]");

    // Delete 独立剥离区 and test deleting API + restore REGION=1 cleanly for material override check.
    check(mesh->deleteSelectionGroup(carvedId, &err), qPrintable(err));
    check(mesh->selectionTagSets(true).size() == 2, "deleteSelectionGroup removes carved group");

    // 2. Material assignment: Tier 1 background override + Tier 2 overlapping Selection conflict.
    materials->addMaterialFromMenu("dagangshan_isotropic");
    materials->addMaterialFromMenu("dagangshan_isotropic");
    materials->addMaterialFromMenu("dagangshan_isotropic");
    const auto matEntries = materials->assignableMaterialEntries();
    check(matEntries.size() == 3, "3 material entries created");
    const QString matA = matEntries[0].first;
    const QString matB = matEntries[1].first;
    const QString matC = matEntries[2].first;

    QString msg;
    check(materials->assignGroupToMaterial(matA, DomainKey{"REGION", 3, 1}, &msg), qPrintable(msg));
    check(materials->assignGroupToMaterial(matB, DomainKey{"Selection", 3, softId}, &msg),
          qPrintable("Tier 1 Selection override on REGION=1 should succeed cleanly: " + msg));
    check(msg.contains(QStringLiteral("生效 2")),
          "Tier 1 Selection override reports effective cell count cleanly");

    vtkUnstructuredGrid* compiledGrid = mesh->getVtkUnstructuredGrid();
    vtkDataArray* matypeArr = compiledGrid ? compiledGrid->GetCellData()->GetArray("MATYPE") : nullptr;
    check(matypeArr && matypeArr->GetNumberOfTuples() == 4, "compiled MATYPE array present");
    const int m0 = static_cast<int>(std::llround(matypeArr->GetTuple1(0)));
    const int m1 = static_cast<int>(std::llround(matypeArr->GetTuple1(1)));
    const int m2 = static_cast<int>(std::llround(matypeArr->GetTuple1(2)));
    const int m3 = static_cast<int>(std::llround(matypeArr->GetTuple1(3)));
    check(m0 != m1 && m1 == m2 && m0 == m3,
          "Tier 1 Selection override writes distinct MATYPE onto cells {1,2} while leaving {0,3} on REGION background");

    // Assign overlapping Selection group {0,1} to matC: ordered override cleanly lets matC override cell 1.
    QString overrideMsg;
    check(materials->assignGroupToMaterial(matC, DomainKey{"Selection", 3, excavId}, &overrideMsg),
          qPrintable(overrideMsg));
    matypeArr = mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE");
    const int c0 = static_cast<int>(std::llround(matypeArr->GetTuple1(0)));
    const int c1 = static_cast<int>(std::llround(matypeArr->GetTuple1(1)));
    const int c2 = static_cast<int>(std::llround(matypeArr->GetTuple1(2)));
    const int c3 = static_cast<int>(std::llround(matypeArr->GetTuple1(3)));
    check(c3 == m0 && c2 == m1 && c0 == c1 && c0 != c2 && c0 != c3,
          "Ordered Tier 2 override: matC overrides cells {0,1}, matB keeps cell 2, matA keeps cell 3");

    // Ordered override must export cleanly without blocking on overlap.
    check(materials->generateIMATFile(), "generateIMATFile succeeds with ordered group overrides");
    check(QFileInfo::exists(projectDir.filePath(QStringLiteral("工程数据/计算输入/IMAT.DAT"))),
          "IMAT.DAT exported for ordered material groups");

    // Verify UI list labels display effective/overridden counts on matA & matB.
    if (ProjectNode* nodeB = testTree.findNodeByUuid(matB))
    {
        if (auto* pageB = nodeB->getPage())
        {
            auto* listB = pageB->findChild<QListWidget*>(QStringLiteral("appliedMatypesList"));
            check(listB && listB->count() == 1 &&
                      listB->item(0)->text().contains(QStringLiteral("生效 1/2")) &&
                      listB->item(0)->text().contains(QStringLiteral("覆盖")),
                  "Overridden material entry displays effective 1/2 count and blocker name");
        }
    }

    // Verify persistence of assignment order across save/load, and priority promotion when re-assigned.
    check(materials->saveProject(), "save material project with applied_groups and order");
    check(materials->loadProject(), "reload material project with applied_groups and order");
    check(materials->assignedMaterialLabelForGroup(DomainKey{"Selection", 3, softId}) == matEntries[1].second,
          "reloaded material retains assigned Selection group");
    matypeArr = mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE");
    check(static_cast<int>(std::llround(matypeArr->GetTuple1(1))) ==
              static_cast<int>(std::llround(matypeArr->GetTuple1(0))),
          "reloaded order keeps cell 1 overridden by matC");

    // Re-assigning/promoting matB's softId puts matB on top of matC on overlapping cell 1.
    check(materials->assignGroupToMaterial(matB, DomainKey{"Selection", 3, softId}, &msg), qPrintable(msg));
    matypeArr = mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE");
    check(static_cast<int>(std::llround(matypeArr->GetTuple1(1))) ==
              static_cast<int>(std::llround(matypeArr->GetTuple1(2))),
          "Promoting matB overrides overlapping cell 1 back to matB");

    // 3. Cavern Excavation integration: assign overlapping Selection group {0,1} without conflicting with Material!
    {
        CaveExcavationBodyPage cavePage;
        cavePage.setExcavationLayer(2);
        cavePage.beforeLoad();
        auto* combo = cavePage.findChild<QComboBox*>("groupCombo");
        auto* addBtn = cavePage.findChild<QPushButton*>("addGroupButton");
        check(combo && addBtn, "CaveExcavationBodyPage combo and add button");

        int excavComboIdx = -1;
        const QString targetToken = QStringLiteral("Selection|3|%1").arg(excavId);
        for (int i = 0; i < combo->count(); ++i)
        {
            if (combo->itemData(i, Qt::UserRole).toString() == targetToken)
            {
                excavComboIdx = i;
                break;
            }
        }
        check(excavComboIdx >= 0, "CaveExcavationBodyPage lists custom Selection group in groupCombo");
        combo->setCurrentIndex(excavComboIdx);
        addBtn->click();

        QVector<int> elems = cavePage.selectedElementIds();
        std::sort(elems.begin(), elems.end());
        check((elems == QVector<int>{1, 2}), "CaveExcavationBodyPage resolves Selection group element IDs {1, 2}");

        const QJsonObject savedCave = cavePage.saveJson();
        cavePage.beforeUnload();

        CaveExcavationBodyPage reloadedCave;
        reloadedCave.beforeLoad();
        reloadedCave.loadJson(savedCave);
        QVector<int> reloadedElems = reloadedCave.selectedElementIds();
        std::sort(reloadedElems.begin(), reloadedElems.end());
        check((reloadedElems == QVector<int>{1, 2}),
              "CaveExcavationBodyPage round-trips custom Selection group through saveJson/loadJson");
        reloadedCave.beforeUnload();
    }

    // 4. Verify MeshGroupingWidget is single-page (no boundary tab / no batch tools) and row highlight works.
    {
        const bool openedGrouping = mesh->openMeshGroupingForNewGroup();
        check(openedGrouping, "openMeshGroupingForNewGroup creates/selects MeshGroupingWidget node");
        ProjectNode* groupNode = testTree.currentItem();
        BasePage* page = groupNode ? groupNode->getPage() : nullptr;
        check(page != nullptr, "MeshGroupingWidget page available");
        page->beforeLoad();
        app.processEvents();
        // Exit queued new-group editor cleanly.
        for (QPushButton* btn : page->findChildren<QPushButton*>())
        {
            if (btn->text() == QStringLiteral("取消"))
            {
                btn->click();
                break;
            }
        }
        check(page->findChild<QTabWidget*>(QStringLiteral("tabGroupingInfo")) == nullptr,
              "MeshGroupingWidget has no tabGroupingInfo");
        check(page->findChild<QTableWidget*>(QStringLiteral("tblBoundaryGroups")) == nullptr,
              "MeshGroupingWidget has no tblBoundaryGroups");
        for (QAbstractButton* btn : page->findChildren<QAbstractButton*>())
        {
            check(!btn->text().contains(QStringLiteral("批量工具")),
                  "MeshGroupingWidget has no batch tools button");
            check(!btn->text().contains(QStringLiteral("赋材料")),
                  "MeshGroupingWidget has no assign-material button");
        }
        auto* tree = page->findChild<QTreeWidget*>(QStringLiteral("meshGroupsTree"));
        auto* visual = registry.getService<VisualWidgetService>();
        check(tree && visual, "MeshGroupingWidget group tree and visual service");
        check(tree->topLevelItemCount() == 3, "the group tree always has three sections");
        auto* customGroups = tree->topLevelItem(0);
        auto* materialsGroup = tree->topLevelItem(1);
        auto* layersGroup = tree->topLevelItem(2);
        auto* renameButton = page->findChild<QPushButton*>(QStringLiteral("renameMeshGroupButton"));
        check(customGroups->text(0) == QStringLiteral("自定义分组（2）") &&
              materialsGroup->text(0) == QStringLiteral("材料分组（1）") &&
              layersGroup->text(0) == QStringLiteral("分层分组（1）"),
              "the three sections label and count their own groups");
        check(customGroups->isExpanded() && !materialsGroup->isExpanded() && !layersGroup->isExpanded(),
              "only the custom section starts expanded");
        check(renameButton && !renameButton->isEnabled(), "rename requires one selected group");
        page->resize(560, 680);
        page->show();
        const auto selectGroup = [tree](QTreeWidgetItem* item) {
            tree->setCurrentItem(item, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        };
        selectGroup(customGroups->child(0));
        app.processEvents();
        bool singleMenuOpened = false;
        bool singleMenuHasAssignMaterial = false;
        QTimer::singleShot(0, page, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu)
                return;
            singleMenuOpened = true;
            for (QAction* action : menu->actions())
            {
                if (action->text().contains(QStringLiteral("赋予材料")) ||
                    action->text().contains(QStringLiteral("赋材料")))
                {
                    singleMenuHasAssignMaterial = true;
                }
            }
            menu->close();
        });
        const QPoint singleRowPos = tree->visualItemRect(customGroups->child(0)).center();
        check(QMetaObject::invokeMethod(tree, "customContextMenuRequested", Qt::DirectConnection,
                                       Q_ARG(QPoint, singleRowPos)),
              "open single-row context menu");
        check(singleMenuOpened && !singleMenuHasAssignMaterial,
              "MeshGroupingWidget context menu has no assign-material action");

        QString layerErr;
        check(!materials->assignGroupToMaterial(matA, DomainKey{QStringLiteral("LAYER"), 3, 1}, &layerErr),
              "MaterialManager rejects assigning material directly to a LAYER group");
        auto* previewActor = vtkActor::SafeDownCast(
            visual->getProp(QStringLiteral("mesh.grouping.selection.preview")));
        check(previewActor && previewActor->GetMapper(),
              "Selecting group row adds selection preview actor");
        previewActor->GetMapper()->Update();
        auto* previewPoly =
            vtkPolyData::SafeDownCast(previewActor->GetMapper()->GetInputDataObject(0, 0));
        check(previewPoly && previewPoly->GetNumberOfPolys() >= 1,
              "Selecting group row highlights cells in 3D viewport");

        auto renameSelected = [&](const QString& name) {
            check(renameButton->isEnabled(), "rename enabled for a single selected row");
            bool dialogOpened = false;
            QTimer::singleShot(0, page, [&] {
                auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                if (dialog)
                {
                    dialogOpened = true;
                    dialog->setTextValue(name);
                    dialog->accept();
                }
            });
            renameButton->click();
            check(dialogOpened, "rename opens the name dialog");
        };
        renameSelected(QStringLiteral("重命名自定义组"));
        check(customGroups->child(0)->text(0) == QStringLiteral("重命名自定义组"),
              "custom group shows its new name");

        materialsGroup->setExpanded(true);
        selectGroup(materialsGroup->child(0));
        renameSelected(QStringLiteral("重命名原始组"));
        check(materialsGroup->isExpanded() && !layersGroup->isExpanded() &&
              materialsGroup->child(0)->text(0) == QStringLiteral("重命名原始组"),
              "rename refresh preserves the section expansion states");
        materialsGroup->setExpanded(false);
        check(tree->selectedItems().isEmpty() && !renameButton->isEnabled(),
              "collapsing a section clears its selected rows");
        layersGroup->setExpanded(true);
        check(layersGroup->child(0)->text(0) == QStringLiteral("LAYER=1") && !materialsGroup->isExpanded(),
              "layer section can open independently of the material section");

        selectGroup(customGroups->child(0));
        layersGroup->child(0)->setSelected(true);
        check(tree->selectedItems().size() == 2, "rows from different sections can be selected together");
        check(!renameButton->isEnabled(), "rename is disabled for multiple rows");
        bool mergeOffered = false;
        QTimer::singleShot(0, page, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu)
                return;
            menu->close();
            for (QAction* action : menu->actions())
            {
                if (action->text() == QStringLiteral("合并为新网格组…") && action->isEnabled())
                {
                    mergeOffered = true;
                    action->trigger();
                    break;
                }
            }
        });
        const QPoint selectedRow = tree->visualItemRect(customGroups->child(0)).center();
        check(QMetaObject::invokeMethod(tree, "customContextMenuRequested", Qt::DirectConnection,
                                       Q_ARG(QPoint, selectedRow)), "open the selected rows' context menu");
        check(mergeOffered, "right-clicking selected rows offers merge");

        auto* groupName = page->findChild<QLineEdit*>();
        check(groupName && groupName->isVisible() && groupName->text() == QStringLiteral("合并网格组"),
              "merge opens the editor with a name field");
        QComboBox* previewMode = nullptr;
        for (auto* widget : QApplication::allWidgets())
            if (widget->objectName() == QStringLiteral("meshGroupingPreviewMode"))
                previewMode = qobject_cast<QComboBox*>(widget);
        check(previewMode, "group editor preview controls");
        const auto previewCellIds = [&]()
        {
            auto* actor = vtkActor::SafeDownCast(visual->getProp(QStringLiteral("mesh.grouping.selection.preview")));
            auto* data = actor && actor->GetMapper()
                ? vtkPolyData::SafeDownCast(actor->GetMapper()->GetInputDataObject(0, 0)) : nullptr;
            auto* ids = data ? data->GetCellData()->GetArray("vtkOriginalCellIds") : nullptr;
            check(ids, "editor preview preserves original picking IDs");
            QSet<MeshIdType> cells;
            for (vtkIdType i = 0; i < ids->GetNumberOfTuples(); ++i)
                cells.insert(static_cast<MeshIdType>(ids->GetTuple1(i)));
            return cells;
        };
        PickManager::instance().cellAreaPicked("MeshGroupingCellEditor", "cells", {2, 0}, true);
        previewMode->setCurrentIndex(previewMode->findData(1));
        check((previewCellIds() == QSet<MeshIdType>{1, 3}), "isolate preview maps to the selected cell IDs");
        previewMode->setCurrentIndex(previewMode->findData(2));
        check((previewCellIds() == QSet<MeshIdType>{0, 2}), "hide-selected preview maps the complement");
        PickManager::instance().cellAreaPicked("MeshGroupingCellEditor", "cells", {2, 0}, false);
        previewMode->setCurrentIndex(previewMode->findData(1));
        check((previewCellIds() == QSet<MeshIdType>{0, 1, 2, 3}), "whole-grid preview keeps original cell IDs");
        const QString mergedName = QStringLiteral("两个重叠组的并集");
        groupName->setText(mergedName);
        page->beforeUnload();
        check(!visual->getProp(QStringLiteral("mesh.grouping.selection.preview")),
              "leaving the editor hides the draft's preview");
        PickManager::instance().cellAreaPicked("MeshGroupingCellEditor", "cells", {0}, true);
        page->beforeLoad();
        check(groupName->isVisible() && groupName->text() == mergedName && previewMode->currentData().toInt() == 1 &&
              previewCellIds() == QSet<MeshIdType>({0, 1, 2, 3}),
              "returning to the editor restores the name, selection and preview mode");
        for (QPushButton* button : page->findChildren<QPushButton*>())
        {
            if (button->text() == QStringLiteral("保存网格组"))
            {
                button->click();
                break;
            }
        }
        const auto mergedGroups = mesh->selectionTagSets(false);
        const auto merged = std::find_if(mergedGroups.cbegin(), mergedGroups.cend(),
                                         [&](const MeshTagSet& group) { return group.name == mergedName; });
        check(merged != mergedGroups.cend(), "merge saves a named custom group");
        check((mesh->domainCells({"Selection", 3, merged->key.id}) == QSet<MeshIdType>{0, 1, 2, 3}),
              "merging across sections takes the deduplicated union");
        check((mesh->domainCells({"Selection", 3, softId}) == QSet<MeshIdType>{1, 2}) &&
              (mesh->domainCells({"Selection", 3, excavId}) == QSet<MeshIdType>{0, 1}) &&
              materials->assignedMaterialLabelForGroup({"Selection", 3, softId}) == matEntries[1].second,
              "merge retains both source groups and material bindings");
        check(mesh->deleteSelectionGroup(merged->key.id, &err), qPrintable(err));
        check(QMetaObject::invokeMethod(page, "startNewGroupSelection", Qt::DirectConnection),
              "start a draft for topology invalidation");
        PickManager::instance().cellAreaPicked("MeshGroupingCellEditor", "cells", {0}, false);
        page->beforeUnload();
        mesh->getVtkUnstructuredGrid()->GetPoints()->Modified();
        page->beforeLoad();
        check(!groupName->isVisible(), "a draft does not resume against changed mesh geometry");
        page->hide();
        page->beforeUnload();
    }

    // 5. Deleting a custom Selection group prunes it from MaterialManager and restores underlying MATYPE.
    {
        int tempDelId = 0;
        check(mesh->saveSelectionGroup(0, QStringLiteral("临时覆盖组"), {3}, QStringLiteral("#795548"),
                                       false, &tempDelId, &err) && tempDelId > 0,
              qPrintable(err));
        const DomainKey tempKey{"Selection", 3, tempDelId};
        check(materials->assignGroupToMaterial(matC, tempKey, &msg), qPrintable(msg));
        matypeArr = mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE");
        const int matA_id = static_cast<int>(std::llround(matypeArr->GetTuple1(0))); // wait: cell 3 reverted to matA
        check(static_cast<int>(std::llround(matypeArr->GetTuple1(3))) != m0,
              "temp custom group overrides cell 3 away from matA");
        check(mesh->deleteSelectionGroup(tempDelId, &err), qPrintable(err));
        check(materials->assignedMaterialLabelForGroup(tempKey).isEmpty(),
              "deleted Selection group is pruned from MaterialManager");
        matypeArr = mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE");
        check(static_cast<int>(std::llround(matypeArr->GetTuple1(3))) == m0,
              "deleting overriding Selection group restores underlying material m0 on cell 3");
        (void)matA_id;
    }

    // 6. Remeshing preserves Selection groups as stale with empty cellIds, intact refBounds,
    //    and CaveExcavationBodyPage::staleSelectedGroupNames() reports referenced stale groups.
    CaveExcavationBodyPage caveStaleCheck;
    caveStaleCheck.beforeLoad();
    caveStaleCheck.loadJson(QJsonObject{{
        QStringLiteral("selected_domains"),
        QJsonArray{QJsonObject{
            {QStringLiteral("category"), QStringLiteral("Selection")},
            {QStringLiteral("dim"), 3},
            {QStringLiteral("id"), excavId}}}
    }});

    const QString remeshPath = projectDir.filePath("strip6.vtk");
    auto remeshGrid = makeHexStripGrid(6, 1, 1);
    check(writeVtkGrid(remeshGrid, remeshPath), "write 6-cell remesh vtk");
    check(mesh->importGeneratedSmeshMesh(remeshPath, &err), qPrintable(err));

    const QStringList caveStaleNames = caveStaleCheck.staleSelectedGroupNames();
    check((caveStaleNames == QStringList{QStringLiteral("第二级开挖体")}),
          "CaveExcavationBodyPage::staleSelectedGroupNames detects remeshed stale group");
    caveStaleCheck.beforeUnload();

    const QVector<MeshTagSet> activeAfterRemesh = mesh->selectionTagSets(false);
    const QVector<MeshTagSet> allAfterRemesh = mesh->selectionTagSets(true);
    check(activeAfterRemesh.isEmpty(), "stale groups excluded when includeStale=false");
    check(allAfterRemesh.size() == 2, "custom Selection groups preserved on remesh");
    for (const MeshTagSet& tag : allAfterRemesh)
    {
        check(tag.stale, "remeshed Selection group marked stale");
        check(tag.cellIds.isEmpty(), "stale Selection group cellIds cleared to prevent stale index mismatch");
        check(tag.hasRefBounds, "stale Selection group retains refBounds");
        if (tag.key.id == softId)
        {
            for (int k = 0; k < 6; ++k)
                check(std::abs(tag.refBounds[k] - softBoundsBeforeRemesh[k]) < 1e-6,
                      "stale Selection group refBounds unchanged across remesh");
        }
    }
    check(mesh->saveSelectionGroup(excavId, QStringLiteral("第二级开挖体"), {2, 4}, {}, false, nullptr, &err),
          qPrintable(err));
    caveStaleCheck.beforeLoad();
    check(caveStaleCheck.staleSelectedGroupNames().isEmpty() &&
              caveStaleCheck.selectedElementIds() == QVector<int>{3, 5},
          "reselecting stale members restores existing excavation references");
    caveStaleCheck.beforeUnload();

    // 7. SlopeExcavationProtocol auto-deducts partial overlap across ordered stages while rejecting empty net stage.
    {
        QTemporaryDir slopeDir;
        check(slopeDir.isValid(), "slope auto-deduct temp dir");
        QDir input(slopeDir.path());
        auto slopeGrid = makeHexStripGrid(4, 1, 3);
        QString iiinText;
        QTextStream inOut(&iiinText);
        inOut << slopeGrid->GetNumberOfPoints() << " 3 4 8 0\n";
        inOut << "NODE X Y Z\n";
        for (vtkIdType p = 0; p < slopeGrid->GetNumberOfPoints(); ++p)
        {
            double pt[3]{};
            slopeGrid->GetPoint(p, pt);
            inOut << (p + 1) << " " << pt[0] << " " << pt[1] << " " << pt[2] << "\n";
        }
        for (vtkIdType c = 0; c < slopeGrid->GetNumberOfCells(); ++c)
        {
            vtkIdList* ids = slopeGrid->GetCell(c)->GetPointIds();
            inOut << (c + 1);
            for (vtkIdType k = 0; k < ids->GetNumberOfIds(); ++k)
                inOut << " " << (ids->GetId(k) + 1);
            inOut << " 6 3 1\n";
        }
        QFile iiinFile(input.filePath("IIIN.DAT"));
        check(iiinFile.open(QIODevice::WriteOnly | QIODevice::Text), "write IIIN.DAT fixture");
        iiinFile.write(iiinText.toUtf8());
        iiinFile.close();

        SlopeExcavationProtocol::Prepared prepared;
        QString slopeErr;
        if (!SlopeExcavationProtocol::prepare(input, slopeGrid, 3, true, {{1, 2}, {2, 3}}, prepared, slopeErr))
            throw std::runtime_error(slopeErr.toUtf8().constData());
        check(prepared.layers.value(0) == -1 && prepared.layers.value(1) == -1 &&
                  prepared.layers.value(2) == -2 && prepared.layers.value(3) == 1,
              "SlopeExcavationProtocol deducts earlier excavated element 2 from stage 2 leaving element 3");

        QString emptyStageErr;
        check(!SlopeExcavationProtocol::prepare(input, slopeGrid, 3, true, {{1, 2}, {1, 2}}, prepared, emptyStageErr),
              "SlopeExcavationProtocol rejects stage whose entire selection was already excavated");
    }

    mesh->closeProject();
    mesh->newProject();
    materials->newProject();
    const QString legacyGridPath = projectDir.filePath("legacy-material.vtk");
    check(writeVtkGrid(makeHexStripGrid(4, 1, 3), legacyGridPath), "write legacy material fixture");
    check(mesh->importGeneratedSmeshMesh(legacyGridPath, &err), qPrintable(err));
    MshPickMap legacyMap = mesh->mshPickMapSolid();
    legacyMap.materialGroupCategory = QStringLiteral("MATYPE");
    legacyMap.excavationGroupCategory = QStringLiteral("MATYPE");
    mesh->setMshPickMapSolid(legacyMap);

    materials->addMaterialFromMenu("dagangshan_isotropic");
    materials->addMaterialFromMenu("dagangshan_isotropic");
    const auto legacyEntries = materials->assignableMaterialEntries();
    check(legacyEntries.size() == 2, "two legacy fixture materials");
    check(materials->assignMatypesToMaterial(legacyEntries[0].first, {3}, &msg), qPrintable(msg));
    const QJsonObject legacyExcavation{
        {"selected_domains", QJsonArray{QJsonObject{{"category", "MATYPE"}, {"dim", 3}, {"id", 3}}}}
    };
    CaveExcavationBodyPage legacyCave;
    legacyCave.loadJson(legacyExcavation);
    const QVector<int> allElements{1, 2, 3, 4};
    check(legacyCave.selectedElementIds() == allElements, "legacy excavation finds original material domain");
    int legacyOverlayId = 0;
    check(mesh->saveSelectionGroup(0, "Legacy overlay", {0, 1, 2, 3}, {}, false, &legacyOverlayId, &err),
          qPrintable(err));
    check(materials->assignGroupToMaterial(legacyEntries[1].first, {"Selection", 3, legacyOverlayId}, &msg),
          qPrintable(msg));
    check(legacyCave.selectedElementIds() == allElements,
          "overriding every cell material does not change the existing excavation region");
    const DomainKey originalMaterial{QLatin1String(kOriginalMatypeCategory), 3, 3};
    const QString originalMaterialName = QStringLiteral("原始材料分组名称");
    check(mesh->renameSourceMeshGroup(originalMaterial, originalMaterialName, &err), qPrintable(err));

    // MaterialEntryWidget dropdown must keep original MATYPE=3 (with its renamed label and 4 cells)
    // and never leak compiled MATYPE=4 as a selectable source domain.
    {
        auto* node = testTree.findNodeByUuid(legacyEntries[0].first);
        auto* page = node ? node->getPage() : nullptr;
        check(page && page->getPageType() == QStringLiteral("MaterialEntryWidget"), "legacy material entry page");
        page->beforeLoad();
        app.processEvents();
        QComboBox* matCombo = nullptr;
        for (QComboBox* combo : page->findChildren<QComboBox*>())
        {
            if (combo->findData(QStringLiteral("__new_group__")) >= 0)
            {
                matCombo = combo;
                break;
            }
        }
        check(matCombo != nullptr, "found MaterialEntryWidget group assignment combo");
        const int origIdx = matCombo->findData(QStringLiteral("MATYPE|3|3"));
        check(origIdx >= 0, "MaterialEntryWidget keeps covered original MATYPE=3 in dropdown");
        check(matCombo->itemText(origIdx).contains(originalMaterialName) &&
                  matCombo->itemText(origIdx).contains(QStringLiteral("4 单元")),
              "MaterialEntryWidget displays original renamed name and true original cell count");
        check(matCombo->findData(QStringLiteral("MATYPE|3|4")) < 0,
              "MaterialEntryWidget does not leak compiled MATYPE=4 into source domain options");
        page->beforeUnload();
    }

    check(mesh->saveProject() && materials->saveProject(), "save fully covered legacy project");
    mesh->closeProject();
    QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_snapshot.cache.vtu")));
    check(mesh->loadProject() && materials->loadProject(), "restore legacy fixture via the DAT snapshot");

    auto matypeValues = [&]() {
        auto restored = mesh->getVtkUnstructuredGrid();
        auto* array = restored->GetCellData()->GetArray("MATYPE");
        QVector<int> values;
        for (vtkIdType cid = 0; cid < restored->GetNumberOfCells(); ++cid)
            values.push_back(static_cast<int>(array->GetTuple1(cid)));
        return values;
    };
    check(matypeValues() == QVector<int>{4, 4, 4, 4}, "overlay persists after DAT-only reload");
    check(mesh->domainDisplayText(originalMaterial) == originalMaterialName,
          "original group name persists after DAT-only reload");
    legacyCave.loadJson(legacyExcavation);
    check(legacyCave.selectedElementIds() == allElements,
          "original excavation survives reload without the VTK cache");
    check(mesh->saveSelectionGroup(legacyOverlayId, "Legacy overlay", {1}, {}, false, nullptr, &err), qPrintable(err));
    check(matypeValues() == QVector<int>{3, 4, 3, 3}, "shrinking the group restores all removed cells");
    check(mesh->deleteSelectionGroup(legacyOverlayId, &err), qPrintable(err));
    check(matypeValues() == QVector<int>{3, 3, 3, 3}, "deleting the last overlay restores the legacy material");

    mesh->closeProject();
    {
        QTemporaryDir legacyVtkProject;
        check(legacyVtkProject.isValid() && QDir(legacyVtkProject.path()).mkpath(QStringLiteral("工程数据")),
              "legacy VTK project directory");
        const auto unicodeName = QStringLiteral("旧网格.vtk");
        const auto unicodePath = legacyVtkProject.filePath(QStringLiteral("工程数据/") + unicodeName);
        check(QFile::copy(vtkPath, unicodePath), "place original VTK fixture at Unicode path");
        PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey, legacyVtkProject.path(), "mesh-group-test");
        mesh->newProject();
        check(mesh->importGeneratedSmeshMesh(unicodePath, &err), qPrintable(err));
        check(mesh->getVtkUnstructuredGrid()->GetNumberOfCells() == 4, "Unicode VTK import retains all cells");
        mesh->closeProject();
        QFile state(legacyVtkProject.filePath(PublicConstants::kMeshProjectFileName));
        check(state.open(QIODevice::WriteOnly), "legacy VTK project state");
        state.write(QJsonDocument(QJsonObject{{"has_grid", true}, {"mesh_restore_mode", "vtk"}, {"snapshot_file", unicodeName}}).toJson());
        state.close();
        for (int open = 0; open < 2; ++open)
        {
            check(mesh->loadProject() && mesh->getVtkUnstructuredGrid()->GetNumberOfCells() == 4,
                  "legacy VTK snapshot restores from the project data directory and its new cache");
            mesh->closeProject();
        }
    }
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey, projectDir.path(), "mesh-group-test");
    mesh->newProject();
    constexpr int largeCellCount = 120001;
    const auto largePath = projectDir.filePath("large-strip.vtk");
    check(writeVtkGrid(makeHexStripGrid(largeCellCount, 1, 3), largePath), "write large mesh fixture");
    check(mesh->importGeneratedSmeshMesh(largePath, &err), qPrintable(err));
    check(mesh->saveSelectionGroup(0, "Small group", {1, 114001}, {}, false, nullptr, &err), qPrintable(err));
    check(mesh->openMeshGroupingForNewGroup(), "large fixture grouping page");
    auto* page = testTree.currentItem()->getPage();
    page->beforeLoad();
    app.processEvents();
    const auto findButton = [page](const QString& label)
    {
        for (auto* button : page->findChildren<QPushButton*>())
            if (button->text() == label)
                return button;
        return static_cast<QPushButton*>(nullptr);
    };
    auto* cancel = findButton(QStringLiteral("取消"));
    auto* isolate = findButton(QStringLiteral("仅显示此组"));
    auto* showAll = findButton(QStringLiteral("恢复全部"));
    check(cancel && isolate && showAll, "grouping editor and isolation buttons");
    cancel->click();
    auto* groups = page->findChild<QTreeWidget*>("meshGroupsTree");
    QTreeWidgetItem* fullGroup = nullptr;
    for (int i = 0; i < groups->topLevelItemCount(); ++i)
    {
        auto* section = groups->topLevelItem(i);
        for (int j = 0; j < section->childCount(); ++j)
            if (section->child(j)->text(1).toInt() == largeCellCount)
                fullGroup = section->child(j);
    }
    check(fullGroup, "large source group available for isolation");
    fullGroup->parent()->setExpanded(true);
    const auto selectGroup = [groups](QTreeWidgetItem* item) {
        groups->setCurrentItem(item, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    };
    selectGroup(fullGroup);
    check(page->property("mesh.grouping.preview.pending").toBool(), "large highlight is queued");
    selectGroup(groups->topLevelItem(0)->child(0));
    check(page->property("mesh.grouping.preview.cells").toLongLong() == 2, "small highlight replaces queued large highlight");
    selectGroup(fullGroup);
    isolate->click();
    QElapsedTimer wait;
    wait.start();
    while (page->property("mesh.grouping.preview.pending").toBool() && wait.elapsed() < 15000)
    {
        app.processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    auto* visuals = registry.getService<VisualWidgetService>();
    auto* overlay = vtkActor::SafeDownCast(visuals->getProp(QStringLiteral("mesh.grouping.selection.preview")));
    check(!page->property("mesh.grouping.preview.pending").toBool() && overlay &&
              page->property("mesh.grouping.preview.cells").toLongLong() == largeCellCount,
          "large isolation renders all members and discards superseded requests");
    showAll->click();
    page->beforeUnload();
    app.processEvents();
    check(!visuals->getProp(QStringLiteral("mesh.grouping.selection.preview")) &&
              !page->property("mesh.grouping.preview.pending").toBool(),
          "leaving the page cancels queued preview and removes the overlay");

    // 7. ID / Group / Domain mapping chain regression checks (Bugs #1-#9 + zero-copy pointer)
    {
        // Zero-copy mshPickMapSolidPtr() matches mshPickMapSolid()
        const MshPickMap* pickPtr = mesh->mshPickMapSolidPtr();
        check(pickPtr != nullptr && pickPtr->tagSets.size() == mesh->mshPickMapSolid().tagSets.size(),
              "mshPickMapSolidPtr returns valid zero-copy map");

        // Bug #2: Multi-region REGION (src_part + GroupName) survives VTU cache deletion & IIIN.DAT rebuild
        auto multiReg = makeHexStripGrid(4, 1, 3);
        auto* sp = vtkIntArray::SafeDownCast(multiReg->GetCellData()->GetArray("src_part"));
        auto gn = vtkSmartPointer<vtkStringArray>::New();
        gn->SetName("GroupName");
        gn->SetNumberOfValues(4);
        for (vtkIdType cid = 0; cid < 4; ++cid)
        {
            const int rid = (cid < 2) ? 1 : 2;
            sp->SetValue(cid, rid);
            gn->SetValue(cid, rid == 1 ? "围岩" : "断层带");
        }
        multiReg->GetCellData()->AddArray(gn);
        const QString multiPath = projectDir.filePath("multi_region.vtk");
        check(writeVtkGrid(multiReg, multiPath), "write multi-region vtk");
        check(mesh->importGeneratedSmeshMesh(multiPath, &err), qPrintable(err));
        check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0, 1}), "multi-region initial REGION=1");
        check((mesh->domainCells({"REGION", 3, 2}) == QSet<MeshIdType>{2, 3}), "multi-region initial REGION=2");
        check(mesh->saveProject(), "save multi-region project");

        // Delete VTU binary & display caches to force IIIN.DAT rebuild
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_grid.vtu")));
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_surface.vtp")));
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_line.vtu")));
        mesh->closeProject();
        check(mesh->loadProject(), "reload multi-region from IIIN.DAT without VTU cache");
        check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0, 1}),
              "REGION=1 survives VTU cache deletion");
        check((mesh->domainCells({"REGION", 3, 2}) == QSet<MeshIdType>{2, 3}),
              "REGION=2 survives VTU cache deletion");
        check(mesh->domainDisplayText({"REGION", 3, 2}).contains(QStringLiteral("断层带")),
              "REGION GroupName survives VTU cache deletion");
        // Second reload hits the freshly rebuilt VTU cache and must STILL keep REGION=1 & REGION=2
        mesh->closeProject();
        check(mesh->loadProject(), "second reload from rebuilt VTU cache");
        check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0, 1}) &&
                  (mesh->domainCells({"REGION", 3, 2}) == QSet<MeshIdType>{2, 3}),
              "rebuilt VTU cache preserves restored REGION arrays");

        // Bug #6: Carving provenance reuse on edit + restore on edit & delete
        int carveTestId = 0;
        check(mesh->saveSelectionGroup(0, QStringLiteral("局部剥离"), {1}, QStringLiteral("#4CAF50"),
                                       true, &carveTestId, &err) && carveTestId > 0, qPrintable(err));
        check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0}),
              "carving {1} leaves REGION=1 with {0}");
        check(mesh->availableDomains(QStringLiteral("REGION")).size() == 3,
              "carving creates exactly 1 new REGION");
        // Re-edit the carved group to {0, 1} and back to {1}: must reuse carved ID, never leak a 4th REGION
        check(mesh->saveSelectionGroup(carveTestId, QStringLiteral("局部剥离改"), {0, 1}, QStringLiteral("#4CAF50"),
                                       true, &carveTestId, &err), qPrintable(err));
        check(mesh->saveSelectionGroup(carveTestId, QStringLiteral("局部剥离回"), {1}, QStringLiteral("#4CAF50"),
                                       true, &carveTestId, &err), qPrintable(err));
        check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0}),
              "shrinking carved group restores removed cell 0 back to REGION=1");
        check(mesh->availableDomains(QStringLiteral("REGION")).size() == 3,
              "editing carved group reuses carved REGION ID without creating orphan regions");
        check(mesh->deleteSelectionGroup(carveTestId, &err), qPrintable(err));
        check((mesh->domainCells({"REGION", 3, 1}) == QSet<MeshIdType>{0, 1}) &&
                  mesh->availableDomains(QStringLiteral("REGION")).size() == 2,
              "deleting carved group restores carved cell 1 back to REGION=1");

        // Bug #3: Mixed-dim grid (leading 2D quad + 4 3D hexes) Selection cellIds remap on IIIN.DAT reload
        auto mixedGrid = vtkSmartPointer<vtkUnstructuredGrid>::New();
        auto mixedPts = vtkSmartPointer<vtkPoints>::New();
        mixedPts->DeepCopy(multiReg->GetPoints());
        mixedGrid->SetPoints(mixedPts);
        QHash<QString, vtkSmartPointer<vtkIntArray>> mArr;
        for (const QString& n : {"MATYPE", "LAYER", "src_part", "KETYPE", "CELL_DIM", "elem_id"})
        {
            auto a = vtkSmartPointer<vtkIntArray>::New();
            a->SetName(n.toUtf8().constData());
            mArr.insert(n, a);
            mixedGrid->GetCellData()->AddArray(a);
        }
        // Cell 0: lower-dim quad on x=0 face (dropped by IIIN.DAT export)
        vtkNew<vtkIdList> qIds;
        qIds->InsertNextId(0); qIds->InsertNextId(1); qIds->InsertNextId(3); qIds->InsertNextId(2);
        mixedGrid->InsertNextCell(VTK_QUAD, qIds);
        mArr["MATYPE"]->InsertNextValue(0);
        mArr["LAYER"]->InsertNextValue(0);
        mArr["src_part"]->InsertNextValue(0);
        mArr["KETYPE"]->InsertNextValue(0);
        mArr["CELL_DIM"]->InsertNextValue(2);
        mArr["elem_id"]->InsertNextValue(0);
        // Cells 1..4: the 4 hexes from multiReg
        for (vtkIdType hc = 0; hc < 4; ++hc)
        {
            mixedGrid->InsertNextCell(multiReg->GetCellType(hc), multiReg->GetCell(hc)->GetPointIds());
            mArr["MATYPE"]->InsertNextValue(3);
            mArr["LAYER"]->InsertNextValue(1);
            mArr["src_part"]->InsertNextValue(hc < 2 ? 1 : 2);
            mArr["KETYPE"]->InsertNextValue(6);
            mArr["CELL_DIM"]->InsertNextValue(3);
            mArr["elem_id"]->InsertNextValue(static_cast<int>(hc + 1));
        }
        const QString mixedPath = projectDir.filePath("mixed_dim.vtk");
        check(writeVtkGrid(mixedGrid, mixedPath), "write mixed-dim vtk");
        check(mesh->importGeneratedSmeshMesh(mixedPath, &err), qPrintable(err));
        int mixedSelId = 0;
        check(mesh->saveSelectionGroup(0, QStringLiteral("跨快照选区"), {2, 4}, QStringLiteral("#2196F3"),
                                       false, &mixedSelId, &err) && mixedSelId > 0, qPrintable(err));
        check(mesh->saveProject(), "save mixed-dim project");
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_grid.vtu")));
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_surface.vtp")));
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_line.vtu")));
        mesh->closeProject();
        check(mesh->loadProject(), "reload mixed-dim project from IIIN.DAT");
        check(mesh->getVtkUnstructuredGrid()->GetNumberOfCells() == 4,
              "IIIN.DAT reload drops lower-dim quad leaving 4 solid cells");
        check((mesh->domainCells({"Selection", 3, mixedSelId}) == QSet<MeshIdType>{1, 3}),
              "Selection cellIds {2,4} remapped accurately to {1,3} after IIIN.DAT reload");

        // Bug #5: removeBarElementRecord remaps Selection cellIds & preserves remaining bar records
        check(mesh->importGeneratedSmeshMesh(multiPath, &err), qPrintable(err));
        int barSelId = 0;
        check(mesh->saveSelectionGroup(0, QStringLiteral("删杆保留区"), {1, 3}, QStringLiteral("#FF9800"),
                                       false, &barSelId, &err) && barSelId > 0, qPrintable(err));
        BarElementPlacement p1;
        p1.start = {0.5, 0.5, 0.0}; p1.end = {0.5, 0.5, 1.0};
        p1.segmentCount = 2; p1.arrayCount = 1; p1.installationLayer = -1; p1.matype = 10;
        p1.placementUuid = QStringLiteral("bar-place-1");
        BarElementPlacement p2;
        p2.start = {2.5, 0.5, 0.0}; p2.end = {2.5, 0.5, 1.0};
        p2.segmentCount = 2; p2.arrayCount = 1; p2.installationLayer = -2; p2.matype = 11;
        p2.placementUuid = QStringLiteral("bar-place-2");
        check(mesh->appendBarElements(p1, &err), qPrintable(err));
        check(mesh->appendBarElements(p2, &err), qPrintable(err));
        const auto barsBefore = mesh->barElementRecords();
        check(barsBefore.size() == 2, "two bar element records appended");
        check(mesh->removeBarElementRecord(barsBefore.first().id, &err), qPrintable(err));
        check(mesh->barElementRecords().size() == 1, "one bar record remains after deletion");
        check((mesh->domainCells({"Selection", 3, barSelId}) == QSet<MeshIdType>{1, 3}),
              "Selection cellIds remain valid after removeBarElementRecord");
        // Verify bar_element_groups snapshot_element_ids survives VTU cache deletion even with elem_id gaps
        check(mesh->saveProject(), "save project with gapped bar elem_id");
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_grid.vtu")));
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_surface.vtp")));
        QFile::remove(projectDir.filePath(QStringLiteral("工程数据/mesh_line.vtu")));
        mesh->closeProject();
        check(mesh->loadProject(), "reload project with gapped bar elem_id from IIIN.DAT");
        const auto barsReloaded = mesh->barElementRecords();
        check(barsReloaded.size() == 1 && barsReloaded.first().cellCount == 2 &&
                  barsReloaded.first().placementUuid == QStringLiteral("bar-place-2") &&
                  barsReloaded.first().installationLayer == -2,
              "bar_element_groups snapshot_element_ids aligns bar record after IIIN.DAT rebuild");

        // Verify updateBarElementRecord edits installation stage and matype in-place without recreating bars
        check(mesh->updateBarElementRecord(barsReloaded.first().id, -4, 25, &err), qPrintable(err));
        const auto barsEdited = mesh->barElementRecords();
        check(barsEdited.size() == 1 && barsEdited.first().installationLayer == -4 &&
                  barsEdited.first().matype == 25,
              "updateBarElementRecord updates layer to -4 and matype to 25");
        check(!mesh->updateBarElementRecord(barsReloaded.first().id, -4, 3, &err),
              "updateBarElementRecord rejects matype already used by solid cells");
        // Restore layer=-2 / matype=11 for subsequent merger test
        check(mesh->updateBarElementRecord(barsReloaded.first().id, -2, 11, &err), qPrintable(err));

        // Bug #8: SmeshGridMerger::mergeBySrcPart preserves negative LAYER and BAR_* arrays
        {
            vtkUnstructuredGrid* baseWithBar = mesh->getVtkUnstructuredGrid();
            check(baseWithBar != nullptr, "base grid with bar present");
            auto subReg2 = makeHexStripGrid(2, 2, 3);
            QString mergeErr;
            auto merged = SmeshGridMerger::mergeBySrcPart(baseWithBar, subReg2, QSet<int>{2}, &mergeErr);
            check(merged != nullptr, qPrintable(mergeErr));
            auto* mergedLayer = vtkIntArray::SafeDownCast(merged->GetCellData()->GetArray("LAYER"));
            auto* mergedBarGroup = vtkIntArray::SafeDownCast(merged->GetCellData()->GetArray("BAR_GROUP"));
            auto* mergedBarUuid = vtkStringArray::SafeDownCast(
                merged->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
            check(mergedLayer && mergedBarGroup && mergedBarUuid,
                  "SmeshGridMerger preserves LAYER, BAR_GROUP, BAR_PLACEMENT_UUID arrays");
            int retainedNegLayerBars = 0;
            for (vtkIdType cid = 0; cid < merged->GetNumberOfCells(); ++cid)
            {
                if (mergedBarGroup->GetValue(cid) > 0)
                {
                    check(mergedLayer->GetValue(cid) == -2,
                          "SmeshGridMerger preserves negative bar installation LAYER=-2");
                    check(QString::fromStdString(mergedBarUuid->GetValue(cid)) == QStringLiteral("bar-place-2"),
                          "SmeshGridMerger preserves BAR_PLACEMENT_UUID");
                    ++retainedNegLayerBars;
                }
            }
            check(retainedNegLayerBars == 2, "all 2 retained bar cells keep negative LAYER and BAR_* metadata");
        }

        // Bug #1, #6 (MATYPE carve), #7, #9: .dat import dirty tracking, MATYPE carve, & stale Selection on replace
        const QString datFilePath = projectDir.filePath("clean_source.dat");
        check(mesh->exportIiinDatFile(datFilePath, &err), qPrintable(err));
        auto* meshObj = dynamic_cast<QObject*>(mesh);
        check(meshObj != nullptr, "mesh service is QObject");
        int groupsChangedHits = 0;
        EventManager::instance().registerHandler(QStringLiteral("mesh.groups.changed"),
                                                 [&](const QVariantMap&) { ++groupsChangedHits; });
        check(QMetaObject::invokeMethod(meshObj, "importGridFile", Qt::DirectConnection,
                                        Q_ARG(QString, datFilePath)),
              "invoke importGridFile on .dat");
        check(groupsChangedHits > 0, "importGridFile broadcasts mesh.groups.changed");
        // Previous Selection group from before .dat import must be preserved as stale!
        bool foundStaleAfterImport = false;
        for (const MeshTagSet& tag : mesh->selectionTagSets(true))
        {
            if (tag.name == QStringLiteral("删杆保留区") && tag.stale && tag.cellIds.isEmpty())
                foundStaleAfterImport = true;
        }
        check(foundStaleAfterImport, "importGridFile preserves prior Selection metadata marked stale");
        check(mesh->sourceMeshFilePath() == datFilePath,
              "freshly imported unmodified .dat exposes sourceMeshFilePath");

        // MATYPE carving on .dat grid works AND marks .dat dirty!
        int datCarveId = 0;
        check(mesh->saveSelectionGroup(0, QStringLiteral("DAT剥离材料"), {0}, QStringLiteral("#E91E63"),
                                       true, &datCarveId, &err) && datCarveId > 0, qPrintable(err));
        check(mesh->sourceMeshFilePath().isEmpty(),
              "editing MATYPE on imported .dat marks .dat dirty so sourceMeshFilePath becomes empty");
        // Verify cell 0 got a distinct MATYPE from cell 1, and deleting datCarveId restores cell 0!
        auto* datMat = vtkIntArray::SafeDownCast(mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE"));
        check(datMat && datMat->GetValue(0) != datMat->GetValue(1),
              "carving on MATYPE-backed .dat grid assigns a distinct MATYPE to carved cell");
        const int origCell1Mat = datMat->GetValue(1);
        check(mesh->deleteSelectionGroup(datCarveId, &err), qPrintable(err));
        datMat = vtkIntArray::SafeDownCast(mesh->getVtkUnstructuredGrid()->GetCellData()->GetArray("MATYPE"));
        check(datMat && datMat->GetValue(0) == origCell1Mat,
              "deleting carved MATYPE group restores cell 0 back to original MATYPE");

        // Re-import clean .dat and verify applyCompiledMatypesToSolidCells also marks .dat dirty
        check(QMetaObject::invokeMethod(meshObj, "importGridFile", Qt::DirectConnection,
                                        Q_ARG(QString, datFilePath)),
              "re-invoke importGridFile on .dat");
        check(mesh->sourceMeshFilePath() == datFilePath, "re-imported .dat is clean again");
        QHash<MeshIdType, int> compiledMats;
        compiledMats.insert(0, 7);
        check(mesh->applyCompiledMatypesToSolidCells(compiledMats, &err), qPrintable(err));
        check(mesh->sourceMeshFilePath().isEmpty(),
              "applyCompiledMatypesToSolidCells marks .dat dirty so solver exports updated MATYPE");
    }

    mesh->closeProject();
    registry.registerService<ProjectManagerService>(previousTree);
    std::cout << "Workflow: Selection group persistence, carving, ordered override, prune/revert, cavern & slope excavation deduction, and remesh stale checks passed\n";
}
} // namespace

int main(int argc, char** argv)
{
    std::cout.setf(std::ios::unitbuf);
    QApplication app(argc, argv);
    try
    {
        testPolygonAndContainment();
        testWorkflowWithPlugins(app);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

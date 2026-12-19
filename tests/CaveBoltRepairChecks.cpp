#include "CaveBoltRepairDialog.h"
#include "CaveBoltRepair.h"
#include "PluginInterface.h"
#include "PublicConstants.h"
#include "PublicVariables.h"
#include "ServiceRegistry.h"
#include "StyleManager.h"
#include "services/MeshModuleControllerService.h"
#include "services/VisualWidgetService.h"
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QMessageBox>
#include <QPluginLoader>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <vtkUnstructuredGrid.h>
#include <iostream>

static void check(bool ok, const char* message)
{
    if (!ok)
    {
        std::cerr << message << std::endl;
        std::exit(1);
    }
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    StyleManager::applyTheme(app, "blue");
    for (const QString& name : {"Base_UiFrame", "Base_Visualization", "Base_ProjectManager",
                                "Base_Output", "Base_Mesh"})
    {
        auto* loader = new QPluginLoader(QCoreApplication::applicationDirPath()+"/plugins/"+name+".dll");
        check(loader->load(), qPrintable(loader->errorString()));
        auto* plugin = qobject_cast<PluginInterface*>(loader->instance());
        check(plugin, "plugin interface");
        plugin->start();
    }
    auto& registry = ServiceRegistry::instance();
    auto* mesh = registry.getService<MeshModuleControllerService>();
    auto* visual = registry.getService<VisualWidgetService>();
    check(mesh && visual, "services");
    QTemporaryDir dir;
    check(dir.isValid() && QDir().mkpath(QFileInfo(dir.filePath(PublicConstants::kMeshProjectFileName))
        .absolutePath()), "temporary directory");
    PublicVariables::instance().set(PublicConstants::kProjectDirectoryKey, dir.path(), "bolt-test");
    mesh->newProject();
    const QString path = dir.filePath("input.dat");
    if (argc > 1)
        check(QFile::copy(app.arguments()[1], path), "copy mesh into temporary project");
    else
    {
        QFile file(path);
        check(file.open(QFile::WriteOnly), "fixture");
        file.write("14 3 3 8 5 1 0 0 0\n6 3 0 2 0 1 0 1\n"
            "0 0 0 1\n1 0 0 2\n1 1 0 3\n0 1 0 4\n0 0 1 5\n1 0 1 6\n1 1 1 7\n0 1 1 8\n"
            "2 0 0 9\n2 1 0 10\n2 0 1 11\n2 1 1 12\n0.5 0.5 0.5 13\n1.5 0.5 0.5 14\n"
            "1 1 2 3 4 5 6 7 8 6 3 -1 0 0\n2 2 9 10 3 6 11 12 7 6 4 1 0 0\n"
            "3 13 14 0 0 0 0 0 0 1 5 -1 0 0\n");
    }
    EmbeddedBar::Mesh input;
    QFile dat(path);
    check(dat.open(QFile::ReadOnly), "read fixture");
    check(input.load(path, 3, dat.readLine().simplified().split(' ').at(2).toInt()), "load fixture");
    dat.close();
    QMap<int, int> removal;
    const QSet<int> crane{22,34,40};
    for (int i = 1; i < input.elements.size(); ++i)
    {
        const auto& cell = input.elements[i];
        if (cell.type != 1 && cell.layer < 0 && !crane.contains(cell.material))
            removal.insert(i, -cell.layer);
    }
    const int expected = argc > 2 ? app.arguments()[2].toInt() : 1;
    QTimer poll;
    int step = 0;
    QObject::connect(&poll, &QTimer::timeout, [&]() {
        auto* w = QApplication::activeModalWidget();
        if (auto* msg = qobject_cast<QMessageBox*>(w))
            check(false, qPrintable(msg->text()));
        if (!w || w->objectName() != "caveBoltRepairDialog")
            return;
        auto* table = w->findChild<QTableWidget*>();
        std::cout << "step " << step << ", conflicts " << table->rowCount() << std::endl;
        check(table->rowCount() == ((step == 0 || step == 2) ? expected : 0), "unexpected conflicts");
        const auto click = [&](const QString& label) {
            for (auto* button : w->findChildren<QPushButton*>())
                if (button->text().startsWith(label) && button->isEnabled())
                {
                    button->click();
                    return;
                }
            check(false, qPrintable(label));
        };
        if (step == 0 || step == 2)
        {
            check(table->item(0,0)->checkState() == Qt::Unchecked, "no default mutation");
            if (step == 0)
                click("定位");
            w->findChild<QCheckBox*>()->click();
            click("应用所选");
        }
        else if (step == 1)
            click("撤销本次调整");
        else
            click("关闭");
        ++step;
    });
    poll.start(50);
    check(QMetaObject::invokeMethod(dynamic_cast<QObject*>(mesh), "importGridFile",
          Qt::DirectConnection, Q_ARG(QString, path)), "import grid");
    auto result = CaveBoltRepair::review(nullptr, mesh, visual, removal, {}, 1);
    check(step == 4 && result.complete && result.byStage.isEmpty(), "apply and undo");
    check(mesh->sourceMeshFilePath().isEmpty(), "invalidate DAT");
    check(mesh->saveProject() && mesh->loadProject(), "save and reload");
    result = CaveBoltRepair::review(nullptr, mesh, visual, removal, {}, 1);
    check(step == 5 && result.complete && result.byStage.isEmpty(), "persistent repair");
    mesh->closeProject();
    return 0;
}

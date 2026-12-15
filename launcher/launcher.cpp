#include <EventManager.h>
#include <PluginInterface.h>
#include <PublicConstants.h>
#include <StyleManager.h>

#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QDebug>
#include <QDir>
#include <QEvent>
#include <QGroupBox>
#include <QGuiApplication>
#include <QIcon>
#include <QPluginLoader>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QSettings>
#include <QSlider>
#include <QStyleOption>
#include <QSurfaceFormat>
#include <QTranslator>
#include <QLibraryInfo>
#include <QtGlobal>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

#include <vtkObjectFactory.h>
#include <vtkOutputWindow.h>

class ApplicationVtkOutputWindow final : public vtkOutputWindow
{
  public:
    static ApplicationVtkOutputWindow* New();
    vtkTypeMacro(ApplicationVtkOutputWindow, vtkOutputWindow);

    void DisplayText(const char* text) override { writeToApplicationLog(QStringLiteral("信息"), text); }
    void DisplayErrorText(const char* text) override { writeToApplicationLog(QStringLiteral("错误"), text); }
    void DisplayWarningText(const char* text) override { writeToApplicationLog(QStringLiteral("警告"), text); }
    void DisplayGenericWarningText(const char* text) override
    {
        writeToApplicationLog(QStringLiteral("警告"), text);
    }
    void DisplayDebugText(const char* text) override { writeToApplicationLog(QStringLiteral("调试"), text); }

  protected:
    ApplicationVtkOutputWindow() = default;
    ~ApplicationVtkOutputWindow() override = default;

  private:
    static void writeToApplicationLog(const QString& level, const char* text)
    {
        const QString message = QString::fromUtf8(text ? text : "").trimmed();
        if (message.isEmpty())
            return;
        qWarning().noquote()
            << QStringLiteral("__RAW__[VTK %1] %2").arg(level, message);
    }
};

vtkStandardNewMacro(ApplicationVtkOutputWindow);

void onAppAboutToQuit()
{
    EventManager::instance().sendEvent(PublicConstants::kEventQuitApp);
}

class InputWheelGuard final : public QObject
{
  protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (!event)
            return QObject::eventFilter(watched, event);

        // Ensure every top-level window/dialog (including startup dialogs with separate
        // Win32 WNDCLASSes) binds the PowerChina taskbar/titlebar icon natively.
        if (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange ||
            event->type() == QEvent::DevicePixelRatioChange)
        {
            if (auto* w = qobject_cast<QWidget*>(watched); w && w->isWindow())
            {
                const Qt::WindowType wt = w->windowType();
                if (wt == Qt::Window || wt == Qt::Dialog)
                    StyleManager::applyNativeWindowIcon(w);
            }
            return QObject::eventFilter(watched, event);
        }

        if (m_forwarding || event->type() != QEvent::Wheel)
            return QObject::eventFilter(watched, event);

        QWidget* target = nullptr;
        if (auto* combo = qobject_cast<QComboBox*>(watched))
        {
            target = combo;
        }
        else if (auto* spin = qobject_cast<QAbstractSpinBox*>(watched))
        {
            if (!spin->hasFocus())
                target = spin;
        }
        else if (auto* slider = qobject_cast<QSlider*>(watched))
        {
            if (!slider->hasFocus())
                target = slider;
        }
        if (!target)
            return QObject::eventFilter(watched, event);

        // Forward wheel scroll to the nearest enclosing scroll area so scrolling
        // settings panels stays smooth without accidentally changing values.
        for (QWidget* parent = target->parentWidget(); parent; parent = parent->parentWidget())
        {
            if (auto* area = qobject_cast<QAbstractScrollArea*>(parent))
            {
                m_forwarding = true;
                QCoreApplication::sendEvent(area->viewport(), event);
                m_forwarding = false;
                break;
            }
        }
        return true;
    }

  private:
    bool m_forwarding = false;
};

int main(int argc, char** argv)
{
#ifdef Q_OS_WIN
    SetCurrentProcessExplicitAppUserModelID(L"POWERCHINA.GEOCAE.Desktop");
#endif

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    // Preserve native Windows fractional DPI scaling (125%, 150%, 175%, 200%)
    // instead of Qt's default integer rounding (RoundPreferFloor).
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
#endif

    QApplication app(argc, argv);
    auto* vtkOutput = ApplicationVtkOutputWindow::New();
    vtkOutputWindow::SetInstance(vtkOutput);
    vtkOutput->Delete();
    app.setWindowIcon(StyleManager::appIcon());
    StyleManager::ensureCheckStyle(app);

    QTranslator qtChineseTranslator;
    const QString appTranslationDir =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("translations"));
    if (qtChineseTranslator.load(QStringLiteral("qtbase_zh_CN"), appTranslationDir) ||
        qtChineseTranslator.load(QStringLiteral("qtbase_zh_CN"),
                                 QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
    {
        app.installTranslator(&qtChineseTranslator);
    }
    InputWheelGuard inputWheelGuard;
    app.installEventFilter(&inputWheelGuard);
    app.setApplicationName(QStringLiteral("POWERCHINA-GEOCAE"));
    app.setOrganizationName(QStringLiteral("POWERCHINA"));

    const QString exePath = QCoreApplication::applicationDirPath();
    QSettings uiSettings(QDir(exePath).filePath(QStringLiteral("config/file.ini")),
                         QSettings::IniFormat);
    const QString initialTheme =
        uiSettings.value(QStringLiteral("General/uiTheme"), QStringLiteral("blue")).toString();
    StyleManager::applyTheme(app, initialTheme);


    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, &onAppAboutToQuit);

    QString pluginDirPath = QDir::cleanPath(exePath) + "/plugins";
    qDebug() << "pluginDirPath " << pluginDirPath;
    QDir pluginDir(pluginDirPath);
    if (!pluginDir.exists())
    {
        qDebug() << "Plugin directory does not exist:" << pluginDirPath;
        return -1;
    }

    QMap<QString, PluginInterface*> loadedPlugins;

    QStringList pluginFiles = pluginDir.entryList(QStringList() << "*.dll" << "*.so", QDir::Files);
    for (const QString& fileName : pluginFiles)
    {
        if (fileName.compare(QStringLiteral("Base_Slover.dll"), Qt::CaseInsensitive) == 0
            && pluginFiles.contains(QStringLiteral("Base_Solver.dll"), Qt::CaseInsensitive))
        {
            qWarning() << "Skipping legacy solver plugin:" << fileName;
            continue;
        }
        QString pluginPath = pluginDir.absoluteFilePath(fileName);
        QPluginLoader* loader = new QPluginLoader(pluginPath);
        if (!loader->load())
        {
            qDebug() << "Failed to load plugin" << fileName << ":" << loader->errorString();
            delete loader;
            continue;
        }

        QObject* plugin = loader->instance();
        if (!plugin)
        {
            qDebug() << "Failed to get instance for" << fileName << ":" << loader->errorString();
            delete loader;
            continue;
        }

        PluginInterface* pluginInterface = qobject_cast<PluginInterface*>(plugin);
        if (pluginInterface)
        {
            QString name = pluginInterface->pluginName();
            loadedPlugins[name] = pluginInterface;
            qDebug() << "Loaded plugin:" << name;
        }
        else
        {
            qDebug() << "Plugin" << fileName << "does not implement PluginInterface";
            delete loader;
        }
    }

    // 可视化先启动，确保 ADS 的中央工作区先建立；随后模型树、设置和日志
    // 会稳定地落在左、右、下区域，而不是依赖旧布局文件纠正位置。
    QStringList runOrder = {"UiFrame",
                            "Visualization",
                            "ProjectManager",
                            "Output",
                            "MaterialManager",
                            "PreProcessing",
                            "Solver",
                            "PostProcessing",
                            /*"GlobalParameter",*/ "SurrogateModel",
                            "PhySicalField",
                            "BoundaryConditions",
                            "MeshModuleController"};

    for (const QString& name : runOrder)
    {
        if (loadedPlugins.contains(name))
        {
            qDebug() << "Starting plugin:" << name;
            loadedPlugins[name]->start();
        }
        else
        {
            qWarning() << "Plugin with name" << name << "not found!";
        }
    }

    EventManager::instance().sendEvent(PublicConstants::kEventLoadComplete);
    return app.exec();
}

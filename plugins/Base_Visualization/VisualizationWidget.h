#pragma once

#include <QVTKOpenGLNativeWidget.h>
#include <services/VisualWidgetService.h>

#include <QHash>
#include <QList>
#include <QPointer>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

// VTK
#include <vtkSmartPointer.h>

class vtkGenericOpenGLRenderWindow;
class vtkRenderer;
class vtkFXAAOptions;
class vtkLookupTable;
class vtkScalarBarActor;
class vtkTextActor;
class vtkAxesActor;
class vtkOrientationMarkerWidget;
class vtkCubeAxesActor;
class vtkPlane;
class vtkCallbackCommand;
class vtkCellPicker;
class vtkPlaneCollection;
class vtkProp;
class vtkMapper;
class vtkTransform;
class vtkPolyData;
class QFrame;
class QToolBar;
class QToolButton;
class QSlider;
class QMenu;
class QCheckBox;
class QComboBox;
class QLabel;
class QStackedWidget;
class CurvePlotWidget;

class VisualizationWidget : public QWidget, public VisualWidgetService
{
    Q_OBJECT
  public:
    explicit VisualizationWidget(QWidget* parent = nullptr);
    ~VisualizationWidget() override;

    // ---- VisualWidgetService ----
    void render() override;
    void resetCamera(bool renderNow = true) override;

    vtkRenderer* renderer() const override;
    vtkRenderWindow* renderWindow() const override;
    vtkRenderWindowInteractor* interactor() const override;

    bool addProp(const QString& id, vtkSmartPointer<vtkProp> prop, const QString& group = QString(),
                 const QString& name = QString(), bool resetCam = false,
                 bool renderNow = true) override;

    bool removeProp(const QString& id, bool renderNow = true) override;
    void clearAll(bool renderNow = true) override;

    vtkProp* getProp(const QString& id) const override;
    QList<QString> allIds() const override;

    bool setVisible(const QString& id, bool on, bool renderNow = true) override;
    bool setTemporaryVisible(const QString& id, bool on, bool renderNow = true) override;
    void setGroupVisible(const QString& group, bool on, bool renderNow = true) override;

    bool setOpacity(const QString& id, double alpha, bool renderNow = true) override;
    bool setTransform(const QString& id, vtkTransform* tr, bool renderNow = true) override;

    void setLookupTable(vtkLookupTable* lut, bool applyToAllActors = false,
                        bool renderNow = true) override;

    vtkLookupTable* lookupTable() const override;
    vtkScalarBarActor* scalarBarActor() const override;

    void showScalarBar(bool on, bool renderNow = true) override;
    bool isScalarBarVisible() const override;
    void setScalarBarTitle(const QString& title, bool renderNow = true) override;
    void setScalarBarNumberOfLabels(int n, bool renderNow = true) override;

    bool applyLookupTableToActor(const QString& id, const QString& scalarArrayName, double rangeMin,
                                 double rangeMax, bool useRange, bool renderNow = true) override;

    bool updateActorPolyData(const QString& id, vtkPolyData* poly, bool renderNow = true) override;
    bool showCurveFromTraceFile(const QString& traceFilePath, const QString& xField,
                                const QStringList& yFields,
                                QString* errMsg = nullptr) override;
    void showVisualizationView() override;
    void setViewToolbarVisible(bool visible) override;
    void setBrandingVisible(bool visible, bool renderNow = true) override;
    bool isBrandingVisible() const override;
    void setContextToolbar(QWidget* widget) override;
    bool isParallelProjection() const override;
    void setParallelProjection(bool parallel, bool renderNow = true) override;

    void showOrientationMarker(bool on);

  private:
    void initVtk();
    void initBrandingOverlay();
    void updateBrandingPlacement();
    void updateScalarBarTitlePlacement();
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool loadBrandingLogo(const QString& path);
    void initViewToolbar();
    void setCameraToAxis(double x, double y, double z);
    void rotateCamera(double azimuthDeg, double elevationDeg);
    void zoomCamera(double factor);
    void exportHighResScreenshot();
    void applyLiveClipPlane(bool renderNow = true);
    void applyLiveClipToProp(vtkProp* prop, const QString& id);
    void installDynamicOrbitPivot();
    void updateDynamicOrbitPivot(int x, int y);
    void updateProjectionButtonIcon();
    void updateScaleButtonIcon();
    void applyGlobalOpacity(double alpha, bool renderNow = true);
    void updateTransparencyRendering();
    void updateScaleActorBounds();
    void applyUiTheme(const QString& themeName);
    void updateToolbarIcons();

    static vtkMapper* actorMapper(vtkProp* prop);

  private:
    struct Item
    {
        QString id;
        QString name;
        QString group;
        vtkSmartPointer<vtkProp> prop;
        bool visible = true;
        double opacity = 1.0;
    };

  private:
    QStackedWidget* m_stack = nullptr;
    QVTKOpenGLNativeWidget* m_vtkWidget = nullptr;
    CurvePlotWidget* m_curvePlotWidget = nullptr;

    vtkSmartPointer<vtkGenericOpenGLRenderWindow> m_renderWindow;
    vtkSmartPointer<vtkRenderer> m_renderer;

    vtkSmartPointer<vtkLookupTable> m_lut;
    vtkSmartPointer<vtkScalarBarActor> m_scalarBar;
    QPointer<QLabel> m_scalarBarRichTitle;
    QString m_scalarBarTitleMarkup;
    QPointer<QFrame> m_brandingBadge;
    QPointer<QLabel> m_brandingLogo;
    QPointer<QLabel> m_brandingChineseName;
    QPointer<QLabel> m_brandingEnglishName;
    bool m_brandingDesiredVisible = true;

    vtkSmartPointer<vtkAxesActor> m_axes;
    vtkSmartPointer<vtkOrientationMarkerWidget> m_omw;

    QHash<QString, Item> m_registry;
    QHash<QString, bool> m_groupVisibility;

    QPointer<QFrame> m_toolbar;
    QPointer<QWidget> m_contextToolbar;
    QPointer<QVBoxLayout> m_rootLayout;
    QPointer<QToolBar> m_actionToolbar;
    QPointer<QSlider> m_globalOpacitySlider;
    QPointer<QToolButton> m_projectionButton;
    QPointer<QToolButton> m_scaleButton;
    QPointer<QToolButton> m_opacityButton;
    QPointer<QMenu> m_opacityMenu;
    QPointer<QLabel> m_opacityPercentLabel;
    bool m_isParallelProjection = true;
    vtkSmartPointer<vtkCubeAxesActor> m_cubeAxesActor;
    bool m_isScaleVisible = false;
    double m_globalOpacity = 1.0;
    int m_defaultMultiSamples = 0;
    bool m_transparencyRenderingEnabled = false;
    bool m_postViewActive = false;
    QPointer<QToolButton> m_clipButton;
    QPointer<QMenu> m_clipMenu;
    QPointer<QCheckBox> m_clipEnableCheck;
    QPointer<QComboBox> m_clipAxisCombo;
    QPointer<QCheckBox> m_clipInvertCheck;
    QPointer<QSlider> m_clipPosSlider;
    QPointer<QLabel> m_clipValueLabel;
    vtkSmartPointer<vtkPlane> m_liveClipPlane;
    vtkSmartPointer<vtkPlaneCollection> m_liveClipPlanes;
    bool m_liveClipEnabled = false;
    bool m_dynamicPivotEnabled = true;
    vtkSmartPointer<vtkCallbackCommand> m_orbitPivotObserver;
    vtkSmartPointer<vtkCellPicker> m_orbitPivotPicker;
    bool m_prePostFxaaEnabled = false;
    vtkSmartPointer<vtkFXAAOptions> m_prePostFxaaOptions;
};

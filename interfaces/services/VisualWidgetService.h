#pragma once

#include <QList>
#include <QString>

template <typename T> class vtkSmartPointer;

class QWidget;
class vtkProp;
class vtkActor;
class vtkProp3D;
class vtkTransform;
class vtkRenderer;
class vtkRenderWindow;
class vtkRenderWindowInteractor;
class vtkLookupTable;
class vtkPolyData;
class vtkMapper;
class vtkScalarBarActor;

class VisualWidgetService
{
  public:
    virtual ~VisualWidgetService() = default;

    // ---- core access ----
    virtual void render() = 0;
    virtual void resetCamera(bool renderNow = true) = 0;

    virtual vtkRenderer* renderer() const = 0;
    virtual vtkRenderWindow* renderWindow() const = 0;
    virtual vtkRenderWindowInteractor* interactor() const = 0;

    // ---- prop registry ----
    virtual bool addProp(const QString& id, vtkSmartPointer<vtkProp> prop,
                         const QString& group = QString(), const QString& name = QString(),
                         bool resetCam = false, bool renderNow = true) = 0;

    virtual bool removeProp(const QString& id, bool renderNow = true) = 0;
    virtual void clearAll(bool renderNow = true) = 0;

    virtual vtkProp* getProp(const QString& id) const = 0;
    virtual QList<QString> allIds() const = 0;

    virtual bool setVisible(const QString& id, bool on, bool renderNow = true) = 0;
    virtual void setGroupVisible(const QString& group, bool on, bool renderNow = true) = 0;

    virtual bool setOpacity(const QString& id, double alpha, bool renderNow = true) = 0;
    virtual bool setTransform(const QString& id, vtkTransform* tr, bool renderNow = true) = 0;

    // ---- LUT & ScalarBar ----
    virtual void setLookupTable(vtkLookupTable* lut, bool applyToAllActors = false,
                                bool renderNow = true) = 0;

    virtual vtkLookupTable* lookupTable() const = 0;
    virtual vtkScalarBarActor* scalarBarActor() const = 0;

    virtual void showScalarBar(bool on, bool renderNow = true) = 0;
    virtual bool isScalarBarVisible() const = 0;
    virtual void setScalarBarTitle(const QString& title, bool renderNow = true) = 0;
    virtual void setScalarBarNumberOfLabels(int n, bool renderNow = true) = 0;

    // ---- helpers ----
    virtual bool applyLookupTableToActor(const QString& id, const QString& scalarArrayName,
                                         double rangeMin, double rangeMax, bool useRange,
                                         bool renderNow = true) = 0;

    virtual bool updateActorPolyData(const QString& id, vtkPolyData* poly,
                                     bool renderNow = true) = 0;

    // ---- view switch / curve ----
    virtual bool showCurveFromTraceFile(const QString& traceFilePath, const QString& xField,
                                        const QStringList& yFields,
                                        QString* errMsg = nullptr) = 0;
    virtual void showVisualizationView() = 0;
    virtual void setViewToolbarVisible(bool visible) = 0;

    virtual void setBrandingVisible(bool visible, bool renderNow = true) = 0;
    virtual bool isBrandingVisible() const = 0;

    virtual void setContextToolbar(QWidget* widget)
    {
        Q_UNUSED(widget);
    }

    virtual bool isParallelProjection() const
    {
        return false;
    }

    virtual void setParallelProjection(bool parallel, bool renderNow = true)
    {
        Q_UNUSED(parallel);
        Q_UNUSED(renderNow);
    }

    // Optional sketch-mode hooks. Existing visual widgets remain source-compatible.
    virtual void setSketchModeEnabled(bool enabled, const QString& title = QString())
    {
        Q_UNUSED(enabled);
        Q_UNUSED(title);
    }

    virtual void setSketchStatusText(const QString& text)
    {
        Q_UNUSED(text);
    }

    // Temporary scene changes must not overwrite an object's visibility choice.
    // Keep existing viewers compatible when they do not distinguish these states.
    virtual bool setTemporaryVisible(const QString& id, bool on, bool renderNow = true)
    {
        return setVisible(id, on, renderNow);
    }

    // Optional curve / 2D / export helpers (non-pure virtual for mock compatibility).
    virtual void setCurveHighlightRow(int rowIndex)
    {
        Q_UNUSED(rowIndex);
    }

    virtual bool exportCurrentCurveCsv(QWidget* parent = nullptr)
    {
        Q_UNUSED(parent);
        return false;
    }

    virtual bool exportCurrentCurveImage(QWidget* parent = nullptr)
    {
        Q_UNUSED(parent);
        return false;
    }

    virtual bool exportHighResViewImage(QWidget* parent = nullptr)
    {
        Q_UNUSED(parent);
        return false;
    }

    virtual void set2DInteractionLocked(bool locked)
    {
        Q_UNUSED(locked);
    }

    virtual void set2DScaleAxesVisible(bool visible, bool renderNow = true)
    {
        Q_UNUSED(visible);
        Q_UNUSED(renderNow);
    }

    virtual QWidget* renderCanvasWidget() const
    {
        return nullptr;
    }

    // Focus the active camera on a 3D bounding box while keeping current viewing angle.
    virtual void focusBounds(const double bounds[6], double paddingFactor = 1.6,
                             bool renderNow = true)
    {
        Q_UNUSED(bounds);
        Q_UNUSED(paddingFactor);
        Q_UNUSED(renderNow);
    }

    // Re-sync VTK depth peeling when an external module mutates actor opacity directly.
    virtual void refreshTransparencyRendering()
    {
    }
};

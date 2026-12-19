#pragma once

#include <BasePage.h>
#include <PickManager.h>
#include "core/MeshDraftTopology.h"

#include <QVector>
#include <QHash>
#include <array>
#include <vtkSmartPointer.h>

class QCheckBox;
class QComboBox;
class QJsonArray;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;
class QWidget;
class VisualWidgetService;
class vtkActor;
class vtkBillboardTextActor3D;
class vtkPolyData;
class vtkRenderWindowInteractor;
class vtkStaticCellLocator;
class vtkUnstructuredGrid;

class BarElementPlacementWidget : public BasePage
{
    Q_OBJECT

  public:
    explicit BarElementPlacementWidget(QWidget* parent = nullptr);
    ~BarElementPlacementWidget() override;

    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

    void refreshData();

  signals:
    void placementOpened();

  private slots:
    void createBars();
    void removeSelectedRecord();
    void editSelectedRecord();
    void reverseManualDirection();

  private:
    enum class PlacementMode
    {
        Manual = 0,
        SurfaceSemiAuto = 1,
        TextFile = 2
    };

    enum class DefinitionMode
    {
        HeadLengthDirection = 0,
        TwoPoints = 1
    };

    enum class PickTarget
    {
        None,
        Start,
        End,
        DirectionPoint
    };

    enum class BoundaryPolicy
    {
        KeepRaw = 0,
        ClipToBoundary = 1,
        SkipInvalid = 2
    };

    struct BarValidationResult
    {
        bool startValid = true;
        bool endValid = true;
        bool clipped = false;
        std::array<double, 3> effectiveEnd{{0.0, 0.0, 0.0}};
    };

    struct PreviewBar
    {
        std::array<double, 3> start{{0.0, 0.0, 0.0}};
        std::array<double, 3> end{{0.0, 0.0, 0.0}};
        std::array<double, 3> direction{{0.0, 0.0, 0.0}};
        QString surfaceKey;
    };

    PlacementMode placementMode() const;
    DefinitionMode definitionMode() const;
    BoundaryPolicy boundaryPolicy() const;
    int installationLayerValue() const;
    int segmentCountForCreate() const;
    bool isSurfaceSemiAuto() const;
    void ensureSolidLocator() const;
    void resetSolidLocator();
    bool isPointInsideSolid(const double xyz[3], double tolerance = 0.01) const;
    bool clipSegmentToSolid(const std::array<double, 3>& start,
                            const std::array<double, 3>& end,
                            std::array<double, 3>& outEnd) const;
    BarValidationResult validateBarSegment(const std::array<double, 3>& start,
                                           const std::array<double, 3>& end,
                                           BoundaryPolicy policy) const;
    bool tryInferInwardDirection(const double startXyz[3],
                                 std::array<double, 3>& outDir) const;
    void updatePlacementUi();
    void handlePlacementModeChanged();
    void activateSurfacePick();
    void deactivateSurfacePick();
    void updateSurfacePickStatus();
    void applyWholeSurfacePick(vtkIdType seedFaceKey, bool selected);
    void scheduleSurfacePreview();
    void clearSurfaceSelection();
    void rememberSurfaceDraft();
    void restoreSurfaceDraft();
    bool ensureSurfaceDraftTopology(vtkUnstructuredGrid* grid);
    void importTextBars();
    void editSurfaceBars(int initialRow = -1);
    void beginPreviewBarPick();
    void stopPreviewBarPick(bool resumeSurfacePick = true);
    int previewBarAt(int x, int y) const;
    void showPreviewBarHighlight(const PreviewBar& bar);
    QVector<PreviewBar> buildSurfaceBars(QString* errMsg = nullptr,
                                         int* selectedFaceCount = nullptr,
                                         int* selectedRegionCount = nullptr);
    void beginCoordinatePick(PickTarget target);
    void finishCoordinatePick();
    void applyPickedCoordinate(int nodeId, double x, double y, double z);
    void updateDefinitionUi();
    bool updateEndFromLengthDirection(bool showWarning = false);
    void updateLengthLabel();
    void setPickStatus(const QString& text);
    void setActionStatus(const QString& text);
    void updateArrayUi();
    void updateAnchoringUi();
    void refreshRecords();
    void initializeMaterialNumber();
    void refreshMaterialOptions();
    void updateMaterialStatus();
    int resolveMaterialNumberForCreate(QString* outMaterialEntryToBind = nullptr);
    void ensureRecordHighlightActor();
    void showRecordHighlight(int recordId);
    void clearRecordHighlight();
    void ensurePreviewActors();
    void removePreviewActors();
    void clearPreviewGeometry();
    void markManualParametersChanged();
    void updatePreview();
    QString previewPropId(const QString& suffix) const;
    QDoubleSpinBox* coordinateSpin(double value = 0.0);
    QDoubleSpinBox* directionSpin(double value = 0.0);
    std::array<double, 3> currentArrayOffset() const;
    void loadLegacyArrayOffset(const QJsonArray& offset);

    QComboBox* m_placementMode = nullptr;
    QWidget* m_manualPanel = nullptr;
    QWidget* m_surfacePanel = nullptr;
    QWidget* m_textPanel = nullptr;
    QLabel* m_textStatus = nullptr;
    QVector<PreviewBar> m_textBars;
    QComboBox* m_definitionMode = nullptr;
    QLabel* m_endRowLabel = nullptr;
    QDoubleSpinBox* m_start[3]{};
    QDoubleSpinBox* m_end[3]{};
    QPushButton* m_pickStartButton = nullptr;
    QPushButton* m_pickEndButton = nullptr;
    QPushButton* m_pickDirectionButton = nullptr;
    QPushButton* m_reverseDirectionButton = nullptr;
    QWidget* m_lengthDirectionPanel = nullptr;
    QDoubleSpinBox* m_length = nullptr;
    QDoubleSpinBox* m_direction[3]{};
    QLabel* m_pickStatus = nullptr;
    QLabel* m_lengthLabel = nullptr;

    QDoubleSpinBox* m_surfaceLength = nullptr;
    QSpinBox* m_surfaceGridIntervalU = nullptr;
    QSpinBox* m_surfaceGridIntervalV = nullptr;
    QComboBox* m_surfaceSpacingMode = nullptr;
    QDoubleSpinBox* m_surfaceSpacingU = nullptr;
    QDoubleSpinBox* m_surfaceSpacingV = nullptr;
    QHash<QString, std::array<double, 3>> m_surfaceOverrides;
    QCheckBox* m_surfaceWholeFace = nullptr;
    QComboBox* m_surfaceDirectionMode = nullptr;
    QLabel* m_surfaceStatus = nullptr;
    QCheckBox* m_surfacePickCheckBox = nullptr;
    QPushButton* m_clearSurfaceButton = nullptr;
    QPushButton* m_editSurfaceBarsButton = nullptr;
    QPushButton* m_pickPreviewBarButton = nullptr;
    QTimer* m_surfacePreviewTimer = nullptr;

    QWidget* m_manualArrayPanel = nullptr;
    QComboBox* m_arrayMode = nullptr;
    QWidget* m_arrayRow = nullptr;
    QSpinBox* m_arrayCount = nullptr;
    QDoubleSpinBox* m_arraySpacing = nullptr;
    QComboBox* m_arrayAxis = nullptr;
    QSpinBox* m_installationLayer = nullptr;
    QComboBox* m_anchoringMode = nullptr;
    QSpinBox* m_segmentCount = nullptr;
    QComboBox* m_boundaryPolicy = nullptr;
    QComboBox* m_materialCombo = nullptr;
    QLabel* m_actionStatus = nullptr;
    QPushButton* m_createButton = nullptr;
    QPushButton* m_editRecordButton = nullptr;
    QTableWidget* m_records = nullptr;
    QLabel* m_recordEmptyLabel = nullptr;

    PickTarget m_pickTarget = PickTarget::None;
    std::array<double, 3> m_legacyArrayDirection{{0.0, 0.0, 0.0}};
    int m_assignedMatype = 0;
    QString m_selectedMaterialEntryId;
    bool m_surfaceDirectionUserSet = false;
    bool m_pageActive = false;
    bool m_surfacePickActive = false;
    bool m_surfaceDraftInvalidated = false;
    bool m_manualPickActive = false;
    bool m_manualReadyToAdd = true;
    // 每次区域点击的 seed 面。网格间隔以各自 seed 为起点向四周计算。
    QVector<vtkIdType> m_surfaceLayoutSeedFaces;
    QVector<vtkIdType> m_surfaceDraftFaces;
    MeshDraftTopology m_surfaceDraftTopology;
    vtkWeakPointer<vtkRenderWindowInteractor> m_previewPickInteractor;
    unsigned long m_previewPickObserver = 0;
    bool m_resumeSurfacePick = false;
    VisualWidgetService* m_visual = nullptr;
    vtkSmartPointer<vtkPolyData> m_previewPolyData;
    vtkSmartPointer<vtkActor> m_previewActor;
    vtkSmartPointer<vtkPolyData> m_invalidPreviewPolyData;
    vtkSmartPointer<vtkActor> m_invalidPreviewActor;
    QVector<int> m_validPreviewRows;
    QVector<int> m_invalidPreviewRows;
    vtkSmartPointer<vtkPolyData> m_recordHighlightPolyData;
    vtkSmartPointer<vtkActor> m_recordHighlightActor;
    vtkSmartPointer<vtkPolyData> m_surfaceGuidePolyData;
    vtkSmartPointer<vtkActor> m_surfaceGuideActor;
    vtkSmartPointer<vtkBillboardTextActor3D> m_surfaceULabelActor;
    vtkSmartPointer<vtkBillboardTextActor3D> m_surfaceVLabelActor;
    std::array<double, 3> m_surfaceGuideOrigin{{0.0, 0.0, 0.0}};
    std::array<double, 3> m_surfaceGuideNormal{{0.0, 0.0, 0.0}};
    std::array<double, 3> m_surfaceGuideU{{0.0, 0.0, 0.0}};
    std::array<double, 3> m_surfaceGuideV{{0.0, 0.0, 0.0}};
    double m_surfaceGuideScale = 0.0;
    bool m_surfaceGuideValid = false;
    vtkSmartPointer<vtkBillboardTextActor3D> m_startLabelActor;
    vtkSmartPointer<vtkBillboardTextActor3D> m_endLabelActor;
    mutable vtkWeakPointer<vtkUnstructuredGrid> m_locatorSourceGrid;
    mutable vtkMTimeType m_locatorSourceMTime = 0;
    mutable vtkSmartPointer<vtkUnstructuredGrid> m_solidOnlyGrid;
    mutable vtkSmartPointer<vtkStaticCellLocator> m_solidLocator;
    mutable std::array<double, 6> m_solidBounds{{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
};

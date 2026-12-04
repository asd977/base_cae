#ifndef MESHGROUPINGWIDGET_H
#define MESHGROUPINGWIDGET_H

#include <BasePage.h>
#include <CellAreaPickGeometry.h>
#include <services/MeshModuleControllerService.h>
#include <struct/MeshMap.h>
#include <vtkSmartPointer.h>
#include "core/MeshDraftTopology.h"

#include <QColor>
#include <QSet>
#include <QVector>
#include <memory>

class vtkActor;
class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QShortcut;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

namespace Ui
{
class MeshGroupingWidget;
}

class MeshGroupingWidget : public BasePage
{
    Q_OBJECT

  public:
    enum class PreviewMode
    {
        Overlay = 0,
        Isolate = 1,
        HideSelected = 2
    };

    explicit MeshGroupingWidget(QWidget* parent = nullptr);
    ~MeshGroupingWidget() override;

    void beforeLoad() override;
    void beforeUnload() override;

    Q_INVOKABLE void startNewGroupSelection();

  private slots:
    void onToggleRangePreview(bool on);
    void onRangeValueChanged();

  private:
    struct GroupRowEntry
    {
        DomainKey key;
        QVector<MeshIdType> cellIds;
        QString displayName;
        int cellCount = 0;
        QString colorHex;
        QString usageText;
        bool isCustom = false;
        bool stale = false;
        bool hasRefBounds = false;
        std::array<double, 6> refBounds{{0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
    };

    void buildUnifiedGroupsUi();
    void buildSelectionEditorUi();
    void buildSelectionHudUi();

    void refreshGroupList();
    void appendSourceGroups(MeshModuleControllerService& mesh);
    void initializeRangeByGridBounds(bool force = false);

    void enterSelectionEditor(int editSelectionId, const QString& initialName,
                              const QString& colorHex, const QSet<MeshIdType>& initialCells,
                              bool allowSourceCarve = true);
    void exitSelectionEditor(bool renderNow = true);
    void attachSelectionEditor();
    void detachSelectionEditor();
    bool validateSelectionDraft();
    void saveSelectionEditor();

    void syncPickManagerCellConfig();
    void onCellAreaPicked(const QString& domain, const QString& uuid,
                          const QVector<vtkIdType>& cellIds, bool remove);
    void pushUndoSnapshot();
    void applyUndo();
    void applyRedo();
    void updateUndoRedoButtons();
    void invertSelection();
    void clearManualSelection();

    void applyCoordinateRangeToSelection(bool intersectClip);
    void updateRangePreview(bool forceOn = false);
    void clearRangePreview(bool renderNow = true);
    void showStaleReferenceBounds(const GroupRowEntry& entry);
    void clearStaleReferenceBounds(bool renderNow = true);

    void updateManualSelectionPreview();
    void updateBrowseHighlight();
    struct PreviewRequest;
    struct PreviewResult;
    static PreviewResult buildPreview(const PreviewRequest& request);
    void requestPreview(const std::shared_ptr<PreviewRequest>& request);
    void startQueuedPreview();
    void cancelPreview();
    void presentPreview(const PreviewRequest& request, const PreviewResult& result);
    void restoreSurfacePresentation(bool renderNow = false);
    void restoreProjectionMode(bool renderNow = false);

    void updateSelectionStatus();
    void updateRowActionButtons();
    const GroupRowEntry* groupEntry(const QTreeWidgetItem* item) const;
    const GroupRowEntry* currentGroupEntry() const;
    QVector<GroupRowEntry> selectedGroupEntries() const;

    void onGroupSelectionChanged();
    void onGroupDoubleClicked(QTreeWidgetItem* item, int col);
    void onGroupContextMenu(const QPoint& pos);
    void onViewContextMenu(const QString& domain, const QString& uuid, int mode,
                           const QPoint& globalPos);

    void toggleIsolateCurrentGroup();
    void clearBrowseIsolation(bool renderNow = true);
    void renameGroup(const GroupRowEntry& entry);
    void mergeSelectedGroups(const QVector<GroupRowEntry>& entries);
    void deleteCustomGroup(int id, const QString& name);
    void copySourceDomainToNewGroup(const GroupRowEntry& entry);

    QString primarySourceCategory() const;
    QString nextDefaultGroupName() const;
    QString nextPaletteColorHex() const;

  private:
    Ui::MeshGroupingWidget* ui = nullptr;

    // Group tree & browse controls
    QWidget* m_browseContainer = nullptr;
    QPushButton* m_btnNewGroup = nullptr;
    QPushButton* m_btnRename = nullptr;
    QTreeWidget* m_groupsTree = nullptr;
    QTreeWidgetItem* m_customGroups = nullptr;
    QTreeWidgetItem* m_materialGroups = nullptr;
    QTreeWidgetItem* m_layerGroups = nullptr;
    QLabel* m_staleBanner = nullptr;
    QLabel* m_previewStatus = nullptr;
    QLabel* m_draftNotice = nullptr;
    QPushButton* m_btnEditMember = nullptr;
    QPushButton* m_btnIsolate = nullptr;
    QPushButton* m_btnShowAll = nullptr;

    // Inline selection editor
    QGroupBox* m_editorBox = nullptr;
    QLabel* m_editorTitle = nullptr;
    QLineEdit* m_edtGroupName = nullptr;
    QPushButton* m_btnGroupColor = nullptr;
    QLabel* m_lblPickCount = nullptr;
    QToolButton* m_btnToggleRange = nullptr;
    QWidget* m_rangePanel = nullptr;
    QDoubleSpinBox* m_dsXMin = nullptr;
    QDoubleSpinBox* m_dsXMax = nullptr;
    QDoubleSpinBox* m_dsYMin = nullptr;
    QDoubleSpinBox* m_dsYMax = nullptr;
    QDoubleSpinBox* m_dsZMin = nullptr;
    QDoubleSpinBox* m_dsZMax = nullptr;
    QCheckBox* m_chkShowRangeBox = nullptr;
    QCheckBox* m_chkCarveFromSource = nullptr;
    QPushButton* m_btnSaveGroup = nullptr;
    QPushButton* m_btnCancelEdit = nullptr;

    // Viewport contextual HUD
    QWidget* m_selectionHud = nullptr;
    QButtonGroup* m_toolBtnGroup = nullptr;
    QButtonGroup* m_boolBtnGroup = nullptr;
    QToolButton* m_btnToolClick = nullptr;
    QToolButton* m_btnToolBox = nullptr;
    QToolButton* m_btnToolPolygon = nullptr;
    QToolButton* m_btnBoolAdd = nullptr;
    QToolButton* m_btnBoolRemove = nullptr;
    QToolButton* m_btnInvert = nullptr;
    QToolButton* m_btnClearSel = nullptr;
    QToolButton* m_btnUndo = nullptr;
    QToolButton* m_btnRedo = nullptr;
    QComboBox* m_cmbDepth = nullptr;
    QComboBox* m_cmbContainment = nullptr;
    QComboBox* m_cmbPreviewMode = nullptr;
    QShortcut* m_undoShortcut = nullptr;
    QShortcut* m_redoShortcut = nullptr;

    // State
    QVector<GroupRowEntry> m_entries;
    bool m_rebuildingGroups = false;
    bool m_editorActive = false;
    MeshDraftTopology m_draftTopology;
    int m_editingSelectionId = 0; // 0 = creating new group
    QString m_editingColorHex;
    QSet<MeshIdType> m_manualCellIds;
    QVector<QSet<MeshIdType>> m_undoStack;
    QVector<QSet<MeshIdType>> m_redoStack;

    CellPickTool m_pickTool = CellPickTool::Polygon;
    CellPickDepth m_pickDepth = CellPickDepth::Visible;
    CellPickContainment m_pickContainment = CellPickContainment::Centroid;
    CellPickBoolean m_pickBoolean = CellPickBoolean::Add;
    PreviewMode m_previewMode = PreviewMode::Overlay;

    bool m_browseIsolated = false;
    DomainKey m_browseIsolatedKey;

    bool m_surfaceDimmed = false;
    bool m_surfaceTempHidden = false;
    double m_savedSurfaceOpacity = 1.0;
    bool m_hasSavedProjection = false;
    bool m_savedParallelProjection = false;

    bool m_pageActive = false;
    std::shared_ptr<PreviewRequest> m_runningPreview;
    std::shared_ptr<PreviewRequest> m_queuedPreview;

    vtkSmartPointer<vtkActor> m_manualPreviewActor;
    vtkSmartPointer<vtkActor> m_rangePreviewActor;
    vtkSmartPointer<vtkActor> m_staleBoundsActor;
};

#endif // MESHGROUPINGWIDGET_H

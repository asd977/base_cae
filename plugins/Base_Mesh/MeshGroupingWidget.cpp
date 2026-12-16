#include "MeshGroupingWidget.h"
#include "ui_MeshGroupingWidget.h"

#include <EventManager.h>
#include <PickManager.h>
#include <ServiceRegistry.h>
#include <services/MaterialManagerService.h>
#include <services/MeshModuleControllerService.h>
#include <services/VisualWidgetService.h>
#include <struct/MeshMap.h>

#include <vtkActor.h>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCellTypes.h>
#include <vtkCubeSource.h>
#include <vtkDataArray.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkExtractCells.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkIntArray.h>
#include <vtkMapper.h>
#include <vtkNew.h>
#include <vtkOutlineFilter.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkUnstructuredGrid.h>

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
const QString kRangePreviewPropId = QStringLiteral("mesh.grouping.range.preview");
const QString kManualPreviewPropId = QStringLiteral("mesh.grouping.selection.preview");
const QString kStaleBoundsPropId = QStringLiteral("mesh.grouping.stale.bounds");
const QString kSurfacePropId = QStringLiteral("mesh.imported.surface");
const QString kPickDomain = QStringLiteral("MeshGroupingCellEditor");
const QString kPickUuid = QStringLiteral("cells");
constexpr vtkIdType kAsyncPreviewCells = 32000;
constexpr int kMaxUndoSnapshots = 20;
constexpr int kFirstAutoMatype = 3;
constexpr int kMaxSolverMatype = 300;

QIcon colorSwatchIcon(const QColor& color)
{
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(color.isValid() ? color : QColor(QStringLiteral("#2D87C8")));
    p.setPen(QColor(0, 0, 0, 80));
    p.drawRoundedRect(1, 1, 10, 10, 2, 2);
    return QIcon(pm);
}

int highestMeshDimension(vtkUnstructuredGrid* grid)
{
    if (!grid)
        return 0;
    int dim = 0;
    const vtkIdType n = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < n; ++cid)
    {
        dim = qMax(dim, vtkCellTypes::GetDimension(grid->GetCellType(cid)));
        if (dim == 3)
            break;
    }
    return dim;
}

DomainKey materialBindingKey(DomainKey key)
{
    if (key.category == QLatin1String(kOriginalMatypeCategory))
        key.category = QStringLiteral("MATYPE");
    return key;
}
} // namespace

struct MeshGroupingWidget::PreviewRequest
{
    enum class Kind { BrowseHighlight, BrowseIsolation, EditorOverlay, EditorIsolation, EditorHide };

    Kind kind = Kind::BrowseHighlight;
    vtkSmartPointer<vtkUnstructuredGrid> grid;
    QVector<QVector<MeshIdType>> groups;
    QSet<MeshIdType> selection;
    QColor color;
    std::atomic_bool cancelled{false};

    bool isEditor() const
    {
        return kind == Kind::EditorOverlay || kind == Kind::EditorIsolation || kind == Kind::EditorHide;
    }

    bool replacesSurface() const
    {
        return kind == Kind::BrowseIsolation || kind == Kind::EditorIsolation || kind == Kind::EditorHide;
    }
};

struct MeshGroupingWidget::PreviewResult
{
    vtkSmartPointer<vtkPolyData> surface;
    QSet<vtkIdType> allowedCells;
    vtkIdType cellCount = 0;
};

MeshGroupingWidget::MeshGroupingWidget(QWidget* parent)
    : BasePage("MeshGroupingWidget"), ui(new Ui::MeshGroupingWidget)
{
    Q_UNUSED(parent);
    ui->setupUi(this);

    buildUnifiedGroupsUi();
    buildSelectionEditorUi();
    buildSelectionHudUi();
    m_draftNotice = new QLabel(this);
    m_draftNotice->setWordWrap(true);
    m_draftNotice->hide();
    ui->contentLayout->insertWidget(0, m_draftNotice);
    m_previewStatus = new QLabel(tr("正在更新网格预览…"), this);
    m_previewStatus->hide();
    ui->contentLayout->addWidget(m_previewStatus);

    connect(&PickManager::instance(), &PickManager::cellAreaPicked, this,
            &MeshGroupingWidget::onCellAreaPicked);
    connect(&PickManager::instance(), &PickManager::contextMenuRequested, this,
            [this](const QString& domain, const QString& uuid, PickMode mode, const QPoint& globalPos)
            {
                if (m_pageActive && domain == kPickDomain && uuid == kPickUuid)
                    onViewContextMenu(domain, uuid, static_cast<int>(mode), globalPos);
            });

    EventManager::instance().registerHandler(
        QStringLiteral("mesh.groups.changed"), this,
        [this](const QVariantMap&)
        {
            if (m_pageActive && !m_rebuildingGroups && (!m_editorActive || !validateSelectionDraft()))
                refreshGroupList();
        });

    refreshGroupList();
}

MeshGroupingWidget::~MeshGroupingWidget()
{
    beforeUnload();
    if (m_selectionHud)
    {
        delete m_selectionHud;
        m_selectionHud = nullptr;
    }
    delete ui;
}

void MeshGroupingWidget::buildUnifiedGroupsUi()
{
    auto* tabLayout = ui->contentLayout;
    m_browseContainer = new QWidget(this);
    auto* browseLayout = new QVBoxLayout(m_browseContainer);
    browseLayout->setContentsMargins(0, 0, 0, 0);
    browseLayout->setSpacing(6);

    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(6);
    m_btnNewGroup = new QPushButton(QStringLiteral("新建网格组"), m_browseContainer);
    m_btnNewGroup->setMinimumWidth(10);
    m_btnNewGroup->setToolTip(QStringLiteral("进入三维圈选模式：支持点选、框选和多边形自由套索，新建命名网格组。"));

    m_btnRename = new QPushButton(QStringLiteral("重命名"), m_browseContainer);
    m_btnRename->setObjectName(QStringLiteral("renameMeshGroupButton"));
    m_btnRename->setMinimumWidth(10);
    m_btnRename->setToolTip(QStringLiteral("选中一组后重命名（F2）"));
    topBar->addWidget(m_btnNewGroup, 1);
    topBar->addWidget(m_btnRename);
    browseLayout->addLayout(topBar);

    m_groupsTree = new QTreeWidget(m_browseContainer);
    m_groupsTree->setObjectName(QStringLiteral("meshGroupsTree"));
    m_groupsTree->setColumnCount(3);
    m_groupsTree->setHeaderLabels(
        {QStringLiteral("组名"), QStringLiteral("单元数"), QStringLiteral("用途")});
    m_groupsTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_groupsTree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_groupsTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_groupsTree->setAlternatingRowColors(true);
    m_groupsTree->setUniformRowHeights(true);
    m_groupsTree->setMinimumSize(10, 120);
    m_groupsTree->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* header = m_groupsTree->header();
    header->setStretchLastSection(true);
    header->setMinimumSectionSize(44);
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    auto addSection = [this](const QString& title)
    {
        auto* section = new QTreeWidgetItem(m_groupsTree, {title});
        section->setFlags(Qt::ItemIsEnabled);
        section->setFirstColumnSpanned(true);
        QFont font = section->font(0);
        font.setBold(true);
        section->setFont(0, font);
        section->setData(0, Qt::UserRole, title);
        return section;
    };
    m_customGroups = addSection(QStringLiteral("自定义分组"));
    m_materialGroups = addSection(QStringLiteral("材料分组"));
    m_layerGroups = addSection(QStringLiteral("分层分组"));
    m_customGroups->setExpanded(true);
    browseLayout->addWidget(m_groupsTree, 1);

    m_staleBanner = new QLabel(m_browseContainer);
    m_staleBanner->setWordWrap(true);
    m_staleBanner->setProperty("warningBanner", true);
    m_staleBanner->setVisible(false);
    browseLayout->addWidget(m_staleBanner);

    auto* rowActions = new QHBoxLayout();
    rowActions->setSpacing(4);
    m_btnEditMember = new QPushButton(QStringLiteral("编辑成员"), m_browseContainer);
    m_btnEditMember->setMinimumWidth(10);
    m_btnIsolate = new QPushButton(QStringLiteral("仅显示此组"), m_browseContainer);
    m_btnIsolate->setMinimumWidth(10);
    m_btnShowAll = new QPushButton(QStringLiteral("恢复全部"), m_browseContainer);
    m_btnShowAll->setMinimumWidth(10);

    rowActions->addWidget(m_btnEditMember);
    rowActions->addWidget(m_btnIsolate);
    rowActions->addWidget(m_btnShowAll);
    browseLayout->addLayout(rowActions);

    tabLayout->addWidget(m_browseContainer, 1);

    connect(m_btnNewGroup, &QPushButton::clicked, this, &MeshGroupingWidget::startNewGroupSelection);
    connect(m_btnRename, &QPushButton::clicked, this, [this]()
    {
        const auto entries = selectedGroupEntries();
        if (entries.size() == 1)
            renameGroup(entries.first());
    });
    auto* renameShortcut = new QShortcut(QKeySequence(Qt::Key_F2), m_groupsTree);
    renameShortcut->setContext(Qt::WidgetShortcut);
    connect(renameShortcut, &QShortcut::activated, m_btnRename, &QPushButton::click);
    connect(m_groupsTree, &QTreeWidget::itemSelectionChanged, this,
            &MeshGroupingWidget::onGroupSelectionChanged);
    connect(m_groupsTree, &QTreeWidget::itemDoubleClicked, this,
            &MeshGroupingWidget::onGroupDoubleClicked);
    connect(m_groupsTree, &QTreeWidget::customContextMenuRequested, this,
            &MeshGroupingWidget::onGroupContextMenu);
    connect(m_groupsTree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* section)
    {
        {
            const QSignalBlocker block(m_groupsTree);
            for (int index = 0; index < section->childCount(); ++index)
                section->child(index)->setSelected(false);
        }
        onGroupSelectionChanged();
    });
    connect(m_btnEditMember, &QPushButton::clicked, this, [this]()
    {
        const GroupRowEntry* entry = currentGroupEntry();
        if (!entry)
            return;
        if (entry->isCustom)
        {
            QSet<MeshIdType> initIds;
            if (auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            {
                for (MeshIdType cid : svc->cellIdsOfTag({entry->key.category, entry->key.dim, entry->key.id}))
                    initIds.insert(cid);
            }
            enterSelectionEditor(entry->key.id, entry->displayName, entry->colorHex, initIds);
        }
        else
        {
            copySourceDomainToNewGroup(*entry);
        }
    });
    connect(m_btnIsolate, &QPushButton::clicked, this, &MeshGroupingWidget::toggleIsolateCurrentGroup);
    connect(m_btnShowAll, &QPushButton::clicked, this, [this]() { clearBrowseIsolation(true); });
}

void MeshGroupingWidget::buildSelectionEditorUi()
{
    m_editorBox = new QGroupBox(QStringLiteral("圈选编辑网格组"), this);
    m_editorBox->setVisible(false);
    auto* edLayout = new QVBoxLayout(m_editorBox);
    edLayout->setSpacing(6);

    m_editorTitle = new QLabel(QStringLiteral("新建网格组"), m_editorBox);
    QFont tf = m_editorTitle->font();
    tf.setBold(true);
    m_editorTitle->setFont(tf);
    edLayout->addWidget(m_editorTitle);

    auto* nameRow = new QHBoxLayout();
    nameRow->addWidget(new QLabel(QStringLiteral("组名称"), m_editorBox));
    m_edtGroupName = new QLineEdit(m_editorBox);
    m_edtGroupName->setPlaceholderText(QStringLiteral("输入网格组名称（如：软弱带、第2级开挖体）"));
    m_edtGroupName->setMinimumWidth(10);
    m_btnGroupColor = new QPushButton(m_editorBox);
    m_btnGroupColor->setFixedSize(28, 24);
    m_btnGroupColor->setToolTip(QStringLiteral("选择网格组颜色"));
    nameRow->addWidget(m_edtGroupName, 1);
    nameRow->addWidget(m_btnGroupColor);
    edLayout->addLayout(nameRow);

    m_lblPickCount = new QLabel(QStringLiteral("已选中：0 个单元"), m_editorBox);
    edLayout->addWidget(m_lblPickCount);

    auto* hintLbl = new QLabel(
        tr("在视图上方选择点选、框选或多边形。Ctrl+Z 撤销；切页会保留草稿。"),
        m_editorBox);
    hintLbl->setWordWrap(true);
    edLayout->addWidget(hintLbl);

    m_btnToggleRange = new QToolButton(m_editorBox);
    m_btnToggleRange->setText(QStringLiteral("按坐标范围添加 / 裁剪 ▸"));
    m_btnToggleRange->setCheckable(true);
    m_btnToggleRange->setChecked(false);
    m_btnToggleRange->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_btnToggleRange->setAutoRaise(true);
    edLayout->addWidget(m_btnToggleRange);

    m_rangePanel = new QWidget(m_editorBox);
    m_rangePanel->setVisible(false);
    auto* rangeGrid = new QGridLayout(m_rangePanel);
    rangeGrid->setContentsMargins(6, 4, 6, 4);
    rangeGrid->setSpacing(4);
    auto makeSpin = [this]()
    {
        auto* s = new QDoubleSpinBox(m_rangePanel);
        s->setRange(-1e9, 1e9);
        s->setDecimals(3);
        s->setMinimumWidth(10);
        connect(s, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                &MeshGroupingWidget::onRangeValueChanged);
        return s;
    };
    m_dsXMin = makeSpin();
    m_dsXMax = makeSpin();
    m_dsYMin = makeSpin();
    m_dsYMax = makeSpin();
    m_dsZMin = makeSpin();
    m_dsZMax = makeSpin();

    rangeGrid->addWidget(new QLabel(QStringLiteral("X"), m_rangePanel), 0, 0);
    rangeGrid->addWidget(m_dsXMin, 0, 1);
    rangeGrid->addWidget(m_dsXMax, 0, 2);
    rangeGrid->addWidget(new QLabel(QStringLiteral("Y"), m_rangePanel), 1, 0);
    rangeGrid->addWidget(m_dsYMin, 1, 1);
    rangeGrid->addWidget(m_dsYMax, 1, 2);
    rangeGrid->addWidget(new QLabel(QStringLiteral("Z"), m_rangePanel), 2, 0);
    rangeGrid->addWidget(m_dsZMin, 2, 1);
    rangeGrid->addWidget(m_dsZMax, 2, 2);

    m_chkShowRangeBox = new QCheckBox(QStringLiteral("显示范围框"), m_rangePanel);
    rangeGrid->addWidget(m_chkShowRangeBox, 3, 0, 1, 3);

    auto* rangeBtns = new QHBoxLayout();
    auto* btnRangeAdd = new QPushButton(QStringLiteral("添加范围内单元"), m_rangePanel);
    btnRangeAdd->setMinimumWidth(10);
    auto* btnRangeClip = new QPushButton(QStringLiteral("仅保留范围内(裁剪)"), m_rangePanel);
    btnRangeClip->setMinimumWidth(10);
    rangeBtns->addWidget(btnRangeAdd);
    rangeBtns->addWidget(btnRangeClip);
    rangeGrid->addLayout(rangeBtns, 4, 0, 1, 3);
    edLayout->addWidget(m_rangePanel);

    m_chkCarveFromSource = new QCheckBox(QStringLiteral("保存时从原域剥离所选单元（互斥切分）"), m_editorBox);
    m_chkCarveFromSource->setToolTip(
        QStringLiteral("默认不破坏原始几何域，允许组与组重叠；勾选后将同时在原始域中拆分出独立子域。"));
    edLayout->addWidget(m_chkCarveFromSource);
    edLayout->addStretch();

    auto* bottomRow = new QHBoxLayout();
    m_btnCancelEdit = new QPushButton(QStringLiteral("取消"), m_editorBox);
    m_btnCancelEdit->setMinimumWidth(10);
    m_btnSaveGroup = new QPushButton(QStringLiteral("保存网格组"), m_editorBox);
    m_btnSaveGroup->setMinimumWidth(10);
    bottomRow->addWidget(m_btnCancelEdit);
    bottomRow->addWidget(m_btnSaveGroup, 1);
    edLayout->addLayout(bottomRow);

    ui->contentLayout->addWidget(m_editorBox);

    connect(m_btnGroupColor, &QPushButton::clicked, this, [this]()
    {
        const QColor chosen = QColorDialog::getColor(
            QColor(m_editingColorHex), this, QStringLiteral("选择网格组颜色"));
        if (chosen.isValid())
        {
            m_editingColorHex = chosen.name();
            m_btnGroupColor->setIcon(colorSwatchIcon(chosen));
            updateManualSelectionPreview();
        }
    });
    connect(m_btnToggleRange, &QToolButton::toggled, this, [this](bool on)
    {
        m_btnToggleRange->setText(on ? QStringLiteral("按坐标范围添加 / 裁剪 ▾")
                                     : QStringLiteral("按坐标范围添加 / 裁剪 ▸"));
        m_rangePanel->setVisible(on);
        if (on)
            initializeRangeByGridBounds(false);
        else
            clearRangePreview(true);
    });
    connect(m_chkShowRangeBox, &QCheckBox::toggled, this, &MeshGroupingWidget::onToggleRangePreview);
    connect(btnRangeAdd, &QPushButton::clicked, this, [this]() { applyCoordinateRangeToSelection(false); });
    connect(btnRangeClip, &QPushButton::clicked, this, [this]() { applyCoordinateRangeToSelection(true); });
    connect(m_btnCancelEdit, &QPushButton::clicked, this, [this]() { exitSelectionEditor(true); });
    connect(m_btnSaveGroup, &QPushButton::clicked, this, &MeshGroupingWidget::saveSelectionEditor);
}

void MeshGroupingWidget::buildSelectionHudUi()
{
    auto* hud = new QFrame();
    hud->setObjectName(QStringLiteral("meshGroupingSelectionHud"));
    hud->setFrameShape(QFrame::StyledPanel);
    hud->setStyleSheet(
        QStringLiteral("#meshGroupingSelectionHud { background: palette(window); "
                       "border-bottom: 1px solid palette(mid); }"));
    auto* layout = new QHBoxLayout(hud);
    layout->setContentsMargins(8, 3, 8, 3);
    layout->setSpacing(4);

    auto makeToolBtn = [hud](const QString& text, const QString& tip, bool checkable)
    {
        auto* btn = new QToolButton(hud);
        btn->setText(text);
        btn->setToolTip(tip);
        btn->setCheckable(checkable);
        btn->setAutoRaise(true);
        btn->setMinimumHeight(24);
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    m_btnToolClick = makeToolBtn(QStringLiteral("点选"), QStringLiteral("左键点选单个网格单元"), true);
    m_btnToolBox = makeToolBtn(QStringLiteral("框选"), QStringLiteral("左键拖拽矩形框选网格单元"), true);
    m_btnToolPolygon = makeToolBtn(
        QStringLiteral("多边形"),
        QStringLiteral("单击绘制折线（双击或点起点闭合，Backspace回退，Esc取消）；按住左键拖动自由套索"),
        true);
    m_btnToolPolygon->setChecked(true);

    m_toolBtnGroup = new QButtonGroup(hud);
    m_toolBtnGroup->setExclusive(true);
    m_toolBtnGroup->addButton(m_btnToolClick, static_cast<int>(CellPickTool::Click));
    m_toolBtnGroup->addButton(m_btnToolBox, static_cast<int>(CellPickTool::Box));
    m_toolBtnGroup->addButton(m_btnToolPolygon, static_cast<int>(CellPickTool::Polygon));

    layout->addWidget(new QLabel(QStringLiteral("圈选:"), hud));
    layout->addWidget(m_btnToolClick);
    layout->addWidget(m_btnToolBox);
    layout->addWidget(m_btnToolPolygon);

    auto addSep = [hud, layout]()
    {
        auto* line = new QFrame(hud);
        line->setFrameShape(QFrame::VLine);
        line->setFrameShadow(QFrame::Sunken);
        layout->addWidget(line);
    };
    addSep();

    m_btnBoolAdd = makeToolBtn(QStringLiteral("+加选"), QStringLiteral("将新命中单元加入当前选区 (Shift)"), true);
    m_btnBoolRemove = makeToolBtn(QStringLiteral("-减选"), QStringLiteral("从当前选区移除新命中单元 (Ctrl)"), true);
    m_btnBoolAdd->setChecked(true);
    m_boolBtnGroup = new QButtonGroup(hud);
    m_boolBtnGroup->setExclusive(true);
    m_boolBtnGroup->addButton(m_btnBoolAdd, static_cast<int>(CellPickBoolean::Add));
    m_boolBtnGroup->addButton(m_btnBoolRemove, static_cast<int>(CellPickBoolean::Remove));

    m_btnInvert = makeToolBtn(QStringLiteral("反选"), QStringLiteral("反选当前最高维单元"), false);
    m_btnClearSel = makeToolBtn(QStringLiteral("清空"), QStringLiteral("清空当前已选单元"), false);
    m_btnUndo = makeToolBtn(QStringLiteral("撤销"), QStringLiteral("撤销上一步选区操作 (Ctrl+Z)"), false);
    m_btnRedo = makeToolBtn(QStringLiteral("重做"), QStringLiteral("重做选区操作 (Ctrl+Y)"), false);

    layout->addWidget(m_btnBoolAdd);
    layout->addWidget(m_btnBoolRemove);
    layout->addWidget(m_btnInvert);
    layout->addWidget(m_btnClearSel);
    layout->addWidget(m_btnUndo);
    layout->addWidget(m_btnRedo);
    addSep();

    m_cmbDepth = new QComboBox(hud);
    m_cmbDepth->addItem(QStringLiteral("仅可见"), static_cast<int>(CellPickDepth::Visible));
    m_cmbDepth->addItem(QStringLiteral("穿透选取"), static_cast<int>(CellPickDepth::Through));
    m_cmbDepth->setToolTip(QStringLiteral("仅可见：只选面向镜头的表层单元；穿透：贯穿前后（自动切正交投影防畸变）"));

    m_cmbContainment = new QComboBox(hud);
    m_cmbContainment->addItem(QStringLiteral("形心命中"), static_cast<int>(CellPickContainment::Centroid));
    m_cmbContainment->addItem(QStringLiteral("全包含"), static_cast<int>(CellPickContainment::AllNodes));
    m_cmbContainment->addItem(QStringLiteral("相交"), static_cast<int>(CellPickContainment::Crossing));
    m_cmbContainment->setToolTip(QStringLiteral("形心命中边缘最平齐；全包含严格内含；相交沾边即选"));

    m_cmbPreviewMode = new QComboBox(hud);
    m_cmbPreviewMode->setObjectName(QStringLiteral("meshGroupingPreviewMode"));
    m_cmbPreviewMode->addItem(QStringLiteral("高亮叠加"), static_cast<int>(PreviewMode::Overlay));
    m_cmbPreviewMode->addItem(QStringLiteral("仅看所选"), static_cast<int>(PreviewMode::Isolate));
    m_cmbPreviewMode->addItem(QStringLiteral("看挖空效果"), static_cast<int>(PreviewMode::HideSelected));
    m_cmbPreviewMode->setToolTip(QStringLiteral("切换查看方式：半透明叠加、仅看已选体或隐藏所选体看开挖轮廓"));

    layout->addWidget(m_cmbDepth);
    layout->addWidget(m_cmbContainment);
    layout->addWidget(m_cmbPreviewMode);
    layout->addStretch(1);

    m_selectionHud = hud;
    m_selectionHud->hide();

    m_undoShortcut = new QShortcut(QKeySequence::Undo, this);
    m_undoShortcut->setEnabled(false);
    m_undoShortcut->setContext(Qt::WindowShortcut);
    m_redoShortcut = new QShortcut(QKeySequence::Redo, this);
    m_redoShortcut->setEnabled(false);
    m_redoShortcut->setContext(Qt::WindowShortcut);
    connect(m_undoShortcut, &QShortcut::activated, this, [this]()
    {
        if (m_editorActive)
            applyUndo();
    });
    connect(m_redoShortcut, &QShortcut::activated, this, [this]()
    {
        if (m_editorActive)
            applyRedo();
    });

    connect(m_toolBtnGroup, &QButtonGroup::idClicked, this, [this](int id)
    {
        m_pickTool = static_cast<CellPickTool>(id);
        syncPickManagerCellConfig();
    });
    connect(m_boolBtnGroup, &QButtonGroup::idClicked, this, [this](int id)
    {
        m_pickBoolean = static_cast<CellPickBoolean>(id);
        syncPickManagerCellConfig();
    });
    connect(m_btnInvert, &QToolButton::clicked, this, &MeshGroupingWidget::invertSelection);
    connect(m_btnClearSel, &QToolButton::clicked, this, &MeshGroupingWidget::clearManualSelection);
    connect(m_btnUndo, &QToolButton::clicked, this, &MeshGroupingWidget::applyUndo);
    connect(m_btnRedo, &QToolButton::clicked, this, &MeshGroupingWidget::applyRedo);

    connect(m_cmbDepth, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]()
    {
        m_pickDepth = static_cast<CellPickDepth>(m_cmbDepth->currentData().toInt());
        if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
        {
            if (m_pickDepth == CellPickDepth::Through)
            {
                if (!m_hasSavedProjection)
                {
                    m_savedParallelProjection = visual->isParallelProjection();
                    m_hasSavedProjection = true;
                }
                visual->setParallelProjection(true, true);
            }
            else
            {
                restoreProjectionMode(true);
            }
        }
        syncPickManagerCellConfig();
    });
    connect(m_cmbContainment, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]()
    {
        m_pickContainment = static_cast<CellPickContainment>(m_cmbContainment->currentData().toInt());
        syncPickManagerCellConfig();
    });
    connect(m_cmbPreviewMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]()
    {
        m_previewMode = static_cast<PreviewMode>(m_cmbPreviewMode->currentData().toInt());
        updateManualSelectionPreview();
    });
}

void MeshGroupingWidget::beforeLoad()
{
    if (m_pageActive)
        return;
    m_pageActive = true;
    PickManager::instance().updateStructure();
    if (m_editorActive && validateSelectionDraft())
    {
        attachSelectionEditor();
        return;
    }
    refreshGroupList();
    initializeRangeByGridBounds(false);
}

void MeshGroupingWidget::beforeUnload()
{
    if (!m_pageActive)
        return;
    m_pageActive = false;
    if (m_editorActive)
        detachSelectionEditor();
    else
        cancelPreview();
    clearBrowseIsolation(false);
    clearStaleReferenceBounds(false);
    clearRangePreview(false);

    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
    {
        visual->removeProp(kManualPreviewPropId, false);
        visual->render();
    }
    m_manualPreviewActor = nullptr;
}

void MeshGroupingWidget::startNewGroupSelection()
{
    if (!m_editorActive)
        enterSelectionEditor(0, nextDefaultGroupName(), nextPaletteColorHex(), {});
}

QString MeshGroupingWidget::primarySourceCategory() const
{
    if (auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        const QString matCat = svc->domainCategoryForUse(MeshDomainUse::MaterialRegion);
        if (!matCat.isEmpty())
            return matCat;
    }
    return QStringLiteral("REGION");
}

QString MeshGroupingWidget::nextDefaultGroupName() const
{
    QSet<QString> existingNames;
    for (const GroupRowEntry& e : m_entries)
        existingNames.insert(e.displayName);
    int idx = 1;
    while (existingNames.contains(QStringLiteral("网格组 %1").arg(idx)))
        ++idx;
    return QStringLiteral("网格组 %1").arg(idx);
}

QString MeshGroupingWidget::nextPaletteColorHex() const
{
    static const QStringList kPalette = {
        QStringLiteral("#E07A2B"), QStringLiteral("#2D87C8"), QStringLiteral("#3B9E62"),
        QStringLiteral("#9B59B6"), QStringLiteral("#D94F4F"), QStringLiteral("#16A085"),
        QStringLiteral("#C08221"), QStringLiteral("#5C6BC0")
    };
    int customCount = 0;
    for (const GroupRowEntry& e : m_entries)
        if (e.isCustom)
            ++customCount;
    return kPalette.at(customCount % kPalette.size());
}

void MeshGroupingWidget::refreshGroupList()
{
    QSet<DomainKey> prevSelected;
    for (const GroupRowEntry& e : selectedGroupEntries())
        prevSelected.insert(e.key);
    const auto* previousItem = groupEntry(m_groupsTree->currentItem());
    const DomainKey prevCurrent = previousItem ? previousItem->key : DomainKey{};

    m_rebuildingGroups = true;
    const QSignalBlocker treeBlock(m_groupsTree);
    const auto sections = {m_customGroups, m_materialGroups, m_layerGroups};
    for (auto* section : sections)
        qDeleteAll(section->takeChildren());
    m_entries.clear();

    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    auto* matSvc = ServiceRegistry::instance().getService<MaterialManagerService>();

    const auto selectionGroups = svc ? svc->selectionTagSets(true) : QVector<MeshTagSet>{};
    for (const MeshTagSet& set : selectionGroups)
    {
        GroupRowEntry entry;
        entry.key = DomainKey{set.key.category, set.key.dim, set.key.id};
        entry.displayName = set.name.trimmed().isEmpty()
            ? QStringLiteral("网格组 %1").arg(set.key.id)
            : set.name.trimmed();
        entry.cellCount = set.stale ? 0 : set.cellIds.size();
        entry.cellIds = set.stale ? QVector<MeshIdType>{} : set.cellIds;
        entry.colorHex = set.colorHex.isEmpty() ? QStringLiteral("#E07A2B") : set.colorHex;
        entry.isCustom = true;
        entry.stale = set.stale;
        entry.hasRefBounds = set.hasRefBounds;
        entry.refBounds = set.refBounds;
        if (set.stale)
        {
            entry.usageText = QStringLiteral("⚠️ 网格已重划，待重选确认");
        }
        else if (matSvc)
        {
            const QString matLabel = matSvc->assignedMaterialLabelForGroup(entry.key).trimmed();
            entry.usageText = matLabel.isEmpty() ? QStringLiteral("自定义组") : QStringLiteral("材料: %1").arg(matLabel);
        }
        else
        {
            entry.usageText = QStringLiteral("自定义组");
        }
        m_entries.push_back(entry);
    }

    if (svc)
        appendSourceGroups(*svc);

    for (int row = 0; row < m_entries.size(); ++row)
    {
        const GroupRowEntry& e = m_entries.at(row);
        auto* section = m_materialGroups;
        if (e.isCustom)
            section = m_customGroups;
        else if (e.key.category.compare(QStringLiteral("LAYER"), Qt::CaseInsensitive) == 0)
            section = m_layerGroups;

        const QString nameText = e.stale
            ? QStringLiteral("⚠️ %1").arg(e.displayName)
            : e.displayName;
        auto* item = new QTreeWidgetItem(section, {
            nameText, e.stale ? QStringLiteral("-") : QString::number(e.cellCount), e.usageText
        });
        item->setData(0, Qt::UserRole, row);
        item->setIcon(0, colorSwatchIcon(QColor(e.colorHex)));
        item->setToolTip(0, e.displayName);
        item->setToolTip(2, e.usageText);
        item->setTextAlignment(1, Qt::AlignCenter);
        if (e.stale)
        {
            const QColor warnBg(255, 244, 229);
            for (int column = 0; column < m_groupsTree->columnCount(); ++column)
                item->setBackground(column, warnBg);
        }
        if (e.key == prevCurrent && section->isExpanded())
            m_groupsTree->setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);
        if (prevSelected.contains(e.key))
            item->setSelected(true);
    }
    for (auto* section : sections)
    {
        section->setText(0, QStringLiteral("%1（%2）")
            .arg(section->data(0, Qt::UserRole).toString()).arg(section->childCount()));
    }

    m_rebuildingGroups = false;
    updateRowActionButtons();
    updateBrowseHighlight();
}

void MeshGroupingWidget::appendSourceGroups(MeshModuleControllerService& mesh)
{
    auto* materials = ServiceRegistry::instance().getService<MaterialManagerService>();
    const auto tags = mesh.domainTagSets();
    const QString material = mesh.domainCategoryForUse(MeshDomainUse::MaterialRegion);
    const QString excavation = mesh.domainCategoryForUse(MeshDomainUse::ExcavationRegion);
    const QString originalMatype = QLatin1String(kOriginalMatypeCategory);
    MshPickMap fallbackPickMap;
    const MshPickMap* pickMapPtr = mesh.mshPickMapSolidPtr();
    if (!pickMapPtr)
    {
        fallbackPickMap = mesh.mshPickMapSolid();
        pickMapPtr = &fallbackPickMap;
    }
    const auto& displayNames = pickMapPtr->groupDisplayNames;
    const bool hasOriginalMatypes = std::any_of(tags.cbegin(), tags.cend(), [&originalMatype](const MeshTagSet& tag) {
        return tag.key.category == originalMatype;
    });
    auto sourceCategory = [&](const QString& category) {
        return hasOriginalMatypes && category.compare(QStringLiteral("MATYPE"), Qt::CaseInsensitive) == 0
            ? originalMatype : category;
    };
    const QStringList categories{sourceCategory(material), sourceCategory(excavation)};
    for (const MeshTagSet& tag : tags)
    {
        const bool isLayer = tag.key.category.compare(QStringLiteral("LAYER"), Qt::CaseInsensitive) == 0;
        if (tag.stale || tag.key.category == QStringLiteral("Selection") ||
            (!isLayer && !categories.contains(tag.key.category, Qt::CaseInsensitive)))
            continue;
        GroupRowEntry entry;
        entry.key = {tag.key.category, tag.key.dim, tag.key.id};
        const DomainKey bindingKey = materialBindingKey(entry.key);
        const QString labelKey = QStringLiteral("%1/%2/%3").arg(bindingKey.category).arg(tag.key.dim).arg(tag.key.id);
        entry.displayName = displayNames.value(labelKey, tag.name).trimmed();
        if (entry.displayName.isEmpty() || (tag.key.category == originalMatype &&
            entry.displayName == QStringLiteral("%1=%2").arg(originalMatype).arg(tag.key.id)))
            entry.displayName = QStringLiteral("%1=%2").arg(bindingKey.category).arg(tag.key.id);
        entry.cellCount = tag.cellIds.size();
        entry.cellIds = tag.cellIds;
        entry.colorHex = QColor::fromHsv(((tag.key.id * 47) % 360 + 360) % 360, 150, 210).name();
        const QString assigned = (!isLayer && materials)
            ? materials->assignedMaterialLabelForGroup(bindingKey).trimmed() : QString();
        if (isLayer)
            entry.usageText = QStringLiteral("初始施工层");
        else if (!assigned.isEmpty())
            entry.usageText = QStringLiteral("初始域 · 材料: %1").arg(assigned);
        else
            entry.usageText = QStringLiteral("初始域");
        m_entries.push_back(entry);
    }
}

void MeshGroupingWidget::enterSelectionEditor(int editSelectionId, const QString& initialName,
                                              const QString& colorHex,
                                              const QSet<MeshIdType>& initialCells, bool allowSourceCarve)
{
    cancelPreview();
    clearBrowseIsolation(false);
    clearStaleReferenceBounds(false);

    m_editorActive = true;
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    m_draftTopology.capture(svc ? svc->getVtkUnstructuredGrid().GetPointer() : nullptr);
    m_draftNotice->hide();
    m_editingSelectionId = editSelectionId;
    m_editingColorHex = colorHex.trimmed().isEmpty() ? nextPaletteColorHex() : colorHex.trimmed();
    m_manualCellIds = initialCells;
    m_undoStack.clear();
    m_redoStack.clear();

    m_browseContainer->setVisible(false);
    m_editorBox->setVisible(true);
    if (editSelectionId > 0)
        m_editorTitle->setText(QStringLiteral("编辑网格组：%1").arg(initialName));
    else
        m_editorTitle->setText(allowSourceCarve ? QStringLiteral("新建网格组（三维圈选）")
                                               : QStringLiteral("合并为新网格组"));
    m_edtGroupName->setText(initialName);
    if (!allowSourceCarve)
    {
        m_edtGroupName->setFocus();
        m_edtGroupName->selectAll();
    }
    m_btnGroupColor->setIcon(colorSwatchIcon(QColor(m_editingColorHex)));
    m_chkCarveFromSource->setChecked(false);
    m_chkCarveFromSource->setVisible(editSelectionId <= 0 && allowSourceCarve);

    m_previewMode = PreviewMode::Overlay;
    if (m_cmbPreviewMode)
    {
        const QSignalBlocker block(m_cmbPreviewMode);
        m_cmbPreviewMode->setCurrentIndex(0);
    }

    if (m_pageActive)
        attachSelectionEditor();
}

void MeshGroupingWidget::attachSelectionEditor()
{
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
    {
        visual->setContextToolbar(m_selectionHud);
        if (m_pickDepth == CellPickDepth::Through)
        {
            if (!m_hasSavedProjection)
            {
                m_savedParallelProjection = visual->isParallelProjection();
                m_hasSavedProjection = true;
            }
            visual->setParallelProjection(true, false);
        }
    }

    PickManager::instance().updateStructure();
    syncPickManagerCellConfig();
    m_undoShortcut->setEnabled(true);
    m_redoShortcut->setEnabled(true);
    updateUndoRedoButtons();
    updateSelectionStatus();
    updateManualSelectionPreview();
    if (m_btnToggleRange->isChecked() && m_chkShowRangeBox->isChecked())
        updateRangePreview();
}

void MeshGroupingWidget::detachSelectionEditor()
{
    cancelPreview();
    m_undoShortcut->setEnabled(false);
    m_redoShortcut->setEnabled(false);
    clearRangePreview(false);

    PickManager::instance().setCellPickingOverrideActor(nullptr, false);
    PickManager::instance().clearCellPickingConfig(kPickDomain, kPickUuid);
    PickManager::instance().deactivate(kPickDomain, kPickUuid, PickMode::Face);

    restoreSurfacePresentation(false);
    restoreProjectionMode(false);

    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
    {
        visual->removeProp(kManualPreviewPropId, false);
        visual->setContextToolbar(nullptr);
    }
    m_manualPreviewActor = nullptr;
}

void MeshGroupingWidget::exitSelectionEditor(bool renderNow)
{
    if (!m_editorActive)
        return;
    if (m_pageActive)
        detachSelectionEditor();
    m_editorActive = false;
    m_editingSelectionId = 0;
    m_manualCellIds.clear();
    m_undoStack.clear();
    m_redoStack.clear();
    if (m_btnToggleRange->isChecked())
    {
        const QSignalBlocker block(m_btnToggleRange);
        m_btnToggleRange->setChecked(false);
        m_btnToggleRange->setText(tr("按坐标范围添加 / 裁剪 ▸"));
        m_rangePanel->hide();
    }

    m_editorBox->setVisible(false);
    m_browseContainer->setVisible(true);
    updateRowActionButtons();
    if (renderNow)
        updateBrowseHighlight();
}

bool MeshGroupingWidget::validateSelectionDraft()
{
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (svc && m_draftTopology.matches(svc->getVtkUnstructuredGrid()))
        return true;
    exitSelectionEditor(false);
    m_draftNotice->setText(tr("网格已变化，原圈选已清除。请重新选择单元。"));
    m_draftNotice->show();
    return false;
}

void MeshGroupingWidget::saveSelectionEditor()
{
    if (!validateSelectionDraft())
    {
        refreshGroupList();
        return;
    }
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!svc)
    {
        QMessageBox::warning(this, QStringLiteral("网格分组"), QStringLiteral("网格管理服务未就绪。"));
        return;
    }
    const QString name = m_edtGroupName ? m_edtGroupName->text().trimmed() : QString();
    if (name.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("保存网格组"), QStringLiteral("请输入网格组名称。"));
        return;
    }
    if (m_manualCellIds.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("保存网格组"), QStringLiteral("请先在视图中圈选至少一个单元。"));
        return;
    }

    QVector<MeshIdType> ids;
    ids.reserve(m_manualCellIds.size());
    for (MeshIdType cid : m_manualCellIds)
        ids.push_back(cid);
    std::sort(ids.begin(), ids.end());

    int savedId = 0;
    QString err;
    const bool carve = m_chkCarveFromSource && m_chkCarveFromSource->isVisible() &&
                       m_chkCarveFromSource->isChecked();
    if (!svc->saveSelectionGroup(m_editingSelectionId, name, ids, m_editingColorHex, carve,
                                   &savedId, &err))
    {
        QMessageBox::warning(this, QStringLiteral("保存失败"),
                             err.isEmpty() ? QStringLiteral("保存网格组失败。") : err);
        return;
    }

    exitSelectionEditor(false);
    refreshGroupList();

    for (int row = 0; row < m_customGroups->childCount(); ++row)
    {
        auto* item = m_customGroups->child(row);
        if (groupEntry(item)->key.id == savedId)
        {
            m_customGroups->setExpanded(true);
            m_groupsTree->setCurrentItem(item, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            m_groupsTree->scrollToItem(item);
            break;
        }
    }
    updateBrowseHighlight();
}

void MeshGroupingWidget::syncPickManagerCellConfig()
{
    if (!m_pageActive || !m_editorActive)
        return;
    PickManager::instance().setCellPickingConfig(
        kPickDomain, kPickUuid, true, m_pickTool, m_pickDepth, m_pickContainment, m_pickBoolean);
}

void MeshGroupingWidget::onCellAreaPicked(const QString& domain, const QString& uuid,
                                          const QVector<vtkIdType>& cellIds, bool remove)
{
    if (!m_pageActive || !m_editorActive || domain != kPickDomain || uuid != kPickUuid || cellIds.isEmpty())
        return;

    QSet<MeshIdType> next = m_manualCellIds;
    for (vtkIdType cid : cellIds)
    {
        const MeshIdType mid = static_cast<MeshIdType>(cid);
        if (remove)
            next.remove(mid);
        else
            next.insert(mid);
    }
    if (next == m_manualCellIds)
        return;

    pushUndoSnapshot();
    m_manualCellIds = std::move(next);
    updateSelectionStatus();
    updateManualSelectionPreview();
}

void MeshGroupingWidget::pushUndoSnapshot()
{
    m_undoStack.push_back(m_manualCellIds);
    while (m_undoStack.size() > kMaxUndoSnapshots)
        m_undoStack.removeFirst();
    m_redoStack.clear();
    updateUndoRedoButtons();
}

void MeshGroupingWidget::applyUndo()
{
    if (!m_editorActive || m_undoStack.isEmpty())
        return;
    m_redoStack.push_back(m_manualCellIds);
    m_manualCellIds = m_undoStack.takeLast();
    updateUndoRedoButtons();
    updateSelectionStatus();
    updateManualSelectionPreview();
}

void MeshGroupingWidget::applyRedo()
{
    if (!m_editorActive || m_redoStack.isEmpty())
        return;
    m_undoStack.push_back(m_manualCellIds);
    m_manualCellIds = m_redoStack.takeLast();
    updateUndoRedoButtons();
    updateSelectionStatus();
    updateManualSelectionPreview();
}

void MeshGroupingWidget::updateUndoRedoButtons()
{
    if (m_btnUndo)
        m_btnUndo->setEnabled(!m_undoStack.isEmpty());
    if (m_btnRedo)
        m_btnRedo->setEnabled(!m_redoStack.isEmpty());
}

void MeshGroupingWidget::invertSelection()
{
    if (!m_editorActive)
        return;
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    vtkUnstructuredGrid* grid = svc ? svc->getVtkUnstructuredGrid().GetPointer() : nullptr;
    if (!grid)
        return;
    const int meshDim = highestMeshDimension(grid);
    if (meshDim < 2)
        return;

    pushUndoSnapshot();
    QSet<MeshIdType> inverted;
    const vtkIdType n = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < n; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (cell && cell->GetCellDimension() == meshDim && !m_manualCellIds.contains(cid))
            inverted.insert(cid);
    }
    m_manualCellIds = std::move(inverted);
    updateSelectionStatus();
    updateManualSelectionPreview();
}

void MeshGroupingWidget::clearManualSelection()
{
    if (!m_editorActive || m_manualCellIds.isEmpty())
        return;
    pushUndoSnapshot();
    m_manualCellIds.clear();
    updateSelectionStatus();
    updateManualSelectionPreview();
}

void MeshGroupingWidget::applyCoordinateRangeToSelection(bool intersectClip)
{
    if (!m_editorActive)
        return;
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    vtkUnstructuredGrid* grid = svc ? svc->getVtkUnstructuredGrid().GetPointer() : nullptr;
    if (!grid)
        return;
    const int meshDim = highestMeshDimension(grid);
    if (meshDim < 2)
        return;

    const double xmin = std::min(m_dsXMin->value(), m_dsXMax->value());
    const double xmax = std::max(m_dsXMin->value(), m_dsXMax->value());
    const double ymin = std::min(m_dsYMin->value(), m_dsYMax->value());
    const double ymax = std::max(m_dsYMin->value(), m_dsYMax->value());
    const double zmin = std::min(m_dsZMin->value(), m_dsZMax->value());
    const double zmax = std::max(m_dsZMin->value(), m_dsZMax->value());

    QSet<MeshIdType> inRange;
    const vtkIdType n = grid->GetNumberOfCells();
    for (vtkIdType cid = 0; cid < n; ++cid)
    {
        vtkCell* cell = grid->GetCell(cid);
        if (!cell || cell->GetCellDimension() != meshDim)
            continue;
        vtkIdList* pids = cell->GetPointIds();
        if (!pids || pids->GetNumberOfIds() <= 0)
            continue;
        double cx = 0.0, cy = 0.0, cz = 0.0;
        for (vtkIdType i = 0; i < pids->GetNumberOfIds(); ++i)
        {
            double p[3];
            grid->GetPoint(pids->GetId(i), p);
            cx += p[0];
            cy += p[1];
            cz += p[2];
        }
        const double inv = 1.0 / static_cast<double>(pids->GetNumberOfIds());
        cx *= inv;
        cy *= inv;
        cz *= inv;
        if (cx >= xmin && cx <= xmax && cy >= ymin && cy <= ymax && cz >= zmin && cz <= zmax)
            inRange.insert(cid);
    }

    pushUndoSnapshot();
    if (intersectClip)
    {
        QSet<MeshIdType> clipped;
        for (MeshIdType cid : m_manualCellIds)
        {
            if (inRange.contains(cid))
                clipped.insert(cid);
        }
        m_manualCellIds = std::move(clipped);
    }
    else
    {
        m_manualCellIds.unite(inRange);
    }
    updateSelectionStatus();
    updateManualSelectionPreview();
}

void MeshGroupingWidget::updateSelectionStatus()
{
    if (!m_lblPickCount)
        return;
    int totalTopCells = 0;
    if (auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
    {
        if (vtkUnstructuredGrid* grid = svc->getVtkUnstructuredGrid().GetPointer())
        {
            const int dim = highestMeshDimension(grid);
            const vtkIdType n = grid->GetNumberOfCells();
            for (vtkIdType cid = 0; cid < n; ++cid)
                if (vtkCell* c = grid->GetCell(cid); c && c->GetCellDimension() == dim)
                    ++totalTopCells;
        }
    }
    const double pct = totalTopCells > 0
        ? (100.0 * static_cast<double>(m_manualCellIds.size()) / static_cast<double>(totalTopCells))
        : 0.0;
    m_lblPickCount->setText(
        QStringLiteral("已选中：%1 个单元（占全网 %2%）")
            .arg(m_manualCellIds.size())
            .arg(QString::number(pct, 'f', 1)));
}

void MeshGroupingWidget::restoreSurfacePresentation(bool renderNow)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;
    if (m_surfaceDimmed)
    {
        if (auto* surfActor = vtkActor::SafeDownCast(visual->getProp(kSurfacePropId)))
            surfActor->GetProperty()->SetOpacity(m_savedSurfaceOpacity);
        m_surfaceDimmed = false;
    }
    if (m_surfaceTempHidden)
    {
        visual->setTemporaryVisible(kSurfacePropId, true, false);
        m_surfaceTempHidden = false;
    }
    if (renderNow)
        visual->render();
}

void MeshGroupingWidget::restoreProjectionMode(bool renderNow)
{
    if (!m_hasSavedProjection)
        return;
    if (auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>())
        visual->setParallelProjection(m_savedParallelProjection, renderNow);
    m_hasSavedProjection = false;
}

MeshGroupingWidget::PreviewResult MeshGroupingWidget::buildPreview(const PreviewRequest& request)
{
    using Kind = PreviewRequest::Kind;
    PreviewResult result;
    const auto cellCount = request.grid->GetNumberOfCells();
    std::vector<vtkIdType> ids;
    if (request.kind == Kind::EditorHide)
    {
        const int dimension = highestMeshDimension(request.grid);
        ids.reserve(cellCount);
        for (vtkIdType id = 0; id < cellCount; ++id)
        {
            if ((id & 4095) == 0 && request.cancelled.load())
                return {};
            if (!request.selection.contains(id) &&
                vtkCellTypes::GetDimension(request.grid->GetCellType(id)) == dimension)
                ids.push_back(id);
        }
    }
    else
    {
        const auto append = [&](const auto& members)
        {
            ids.reserve(ids.size() + members.size());
            for (MeshIdType id : members)
                if (id >= 0 && id < cellCount)
                    ids.push_back(static_cast<vtkIdType>(id));
        };
        if (request.isEditor())
            append(request.selection);
        else
            for (const auto& group : request.groups)
                append(group);

        if (request.cancelled.load())
            return {};
        if (!std::is_sorted(ids.begin(), ids.end()))
            std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    }

    result.cellCount = static_cast<vtkIdType>(ids.size());
    if (ids.empty())
    {
        result.surface = vtkSmartPointer<vtkPolyData>::New();
        return result;
    }
    if (request.cancelled.load())
        return {};

    const bool restrictPicking = request.kind == Kind::EditorHide || request.kind == Kind::EditorIsolation;
    vtkNew<vtkDataSetSurfaceFilter> surface;
    if (result.cellCount == cellCount)
    {
        surface->SetInputData(request.grid);
        surface->SetPassThroughCellIds(restrictPicking);
    }
    else
    {
        vtkNew<vtkExtractCells> extract;
        extract->SetInputData(request.grid);
        extract->SetCellIds(ids.data(), result.cellCount);
        extract->SetAssumeSortedAndUniqueIds(true);
        extract->Update();
        if (request.cancelled.load())
            return {};

        auto* subset = extract->GetOutput();
        if (restrictPicking)
        {
            vtkNew<vtkIdTypeArray> originalIds;
            originalIds->SetName("vtkOriginalCellIds");
            originalIds->SetNumberOfValues(subset->GetNumberOfCells());
            for (vtkIdType i = 0; i < subset->GetNumberOfCells(); ++i)
                originalIds->SetValue(i, ids[i]);
            subset->GetCellData()->AddArray(originalIds);
        }
        surface->SetInputData(subset);
    }
    surface->Update();
    if (request.cancelled.load())
        return {};

    result.surface = surface->GetOutput();
    if (restrictPicking)
    {
        result.allowedCells.reserve(result.cellCount);
        for (vtkIdType id : ids)
            result.allowedCells.insert(id);
    }
    return result;
}

void MeshGroupingWidget::cancelPreview()
{
    if (m_runningPreview)
        m_runningPreview->cancelled.store(true);
    m_queuedPreview.reset();
    setProperty("mesh.grouping.preview.pending", false);
    setProperty("mesh.grouping.preview.cells", 0);
    if (m_previewStatus)
        m_previewStatus->hide();
}

void MeshGroupingWidget::requestPreview(const std::shared_ptr<PreviewRequest>& request)
{
    using Kind = PreviewRequest::Kind;
    qsizetype estimatedCells = request->selection.size();
    for (const auto& group : request->groups)
        estimatedCells += group.size();
    const auto fullCells = request->grid->GetNumberOfCells();
    if (request->kind == Kind::EditorHide)
        estimatedCells = fullCells;
    if (estimatedCells < kAsyncPreviewCells && fullCells < 250000)
    {
        presentPreview(*request, buildPreview(*request));
        return;
    }

    m_queuedPreview = request;
    setProperty("mesh.grouping.preview.pending", true);
    m_previewStatus->show();
    startQueuedPreview();
}

void MeshGroupingWidget::startQueuedPreview()
{
    if (m_runningPreview || !m_queuedPreview)
        return;

    const auto request = std::move(m_queuedPreview);
    m_runningPreview = request;
    const auto result = std::make_shared<PreviewResult>();
    auto* thread = QThread::create([request, result]
    {
        if (request->cancelled.load())
            return;
        try
        {
            *result = buildPreview(*request);
        }
        catch (...)
        {
            request->cancelled.store(true);
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, thread, [thread] { thread->wait(); },
            Qt::DirectConnection);
    connect(thread, &QThread::finished, this, [this, request, result]
    {
        m_runningPreview.reset();
        if (m_queuedPreview)
        {
            startQueuedPreview();
            return;
        }
        if (!property("mesh.grouping.preview.pending").toBool())
            return;
        setProperty("mesh.grouping.preview.pending", false);
        m_previewStatus->hide();
        if (!request->cancelled.load())
            presentPreview(*request, *result);
        else if (m_editorActive)
            PickManager::instance().setCellPickingOverrideActor(nullptr, false);
    }, Qt::QueuedConnection);
    thread->start();
}

void MeshGroupingWidget::presentPreview(const PreviewRequest& request, const PreviewResult& result)
{
    using Kind = PreviewRequest::Kind;
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual || !result.surface)
        return;

    if (request.replacesSurface())
    {
        visual->setTemporaryVisible(kSurfacePropId, false, false);
        m_surfaceTempHidden = true;
    }
    setProperty("mesh.grouping.preview.cells", QVariant::fromValue<qlonglong>(result.cellCount));
    if (result.surface->GetNumberOfCells() == 0)
    {
        visual->render();
        return;
    }

    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputData(result.surface);
    mapper->ScalarVisibilityOff();
    vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
    mapper->SetRelativeCoincidentTopologyPolygonOffsetParameters(-2.0, -2.0);

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    const bool browseHighlight = request.kind == Kind::BrowseHighlight;
    const bool editorOverlay = request.kind == Kind::EditorOverlay;
    const bool restrictPicking = request.kind == Kind::EditorIsolation || request.kind == Kind::EditorHide;
    actor->SetPickable(restrictPicking);
    actor->GetProperty()->SetColor(request.color.redF(), request.color.greenF(), request.color.blueF());
    actor->GetProperty()->SetOpacity(browseHighlight ? 0.42 : (editorOverlay ? 0.90 : 1.0));
    actor->GetProperty()->SetEdgeVisibility(!browseHighlight);
    actor->GetProperty()->SetEdgeColor(0.15, 0.15, 0.15);
    actor->GetProperty()->SetLighting(!browseHighlight);
    visual->addProp(kManualPreviewPropId, actor, QStringLiteral("网格"),
                    request.kind == Kind::BrowseIsolation ? QStringLiteral("隔离组显示") : QStringLiteral("选择预览"),
                    false, false);
    m_manualPreviewActor = actor;
    if (restrictPicking)
        PickManager::instance().setCellPickingOverrideActor(actor, true, result.allowedCells);
    visual->render();
}

void MeshGroupingWidget::updateManualSelectionPreview()
{
    using Kind = PreviewRequest::Kind;
    cancelPreview();
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    auto* mesh = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    auto* grid = mesh ? mesh->getVtkUnstructuredGrid().GetPointer() : nullptr;
    if (!visual)
        return;

    visual->removeProp(kManualPreviewPropId, false);
    m_manualPreviewActor = nullptr;
    PickManager::instance().setCellPickingOverrideActor(nullptr, false);
    restoreSurfacePresentation(false);
    if (!grid || !m_editorActive)
    {
        visual->render();
        return;
    }

    auto request = std::make_shared<PreviewRequest>();
    if (m_previewMode == PreviewMode::Overlay)
    {
        request->kind = Kind::EditorOverlay;
        if (m_manualCellIds.isEmpty())
        {
            visual->render();
            return;
        }
        if (auto* surface = vtkActor::SafeDownCast(visual->getProp(kSurfacePropId)))
        {
            m_savedSurfaceOpacity = surface->GetProperty()->GetOpacity();
            m_surfaceDimmed = true;
            surface->GetProperty()->SetOpacity(0.22);
        }
    }
    else
    {
        request->kind = m_previewMode == PreviewMode::HideSelected ? Kind::EditorHide : Kind::EditorIsolation;
        PickManager::instance().setCellPickingOverrideActor(nullptr, true);
    }

    request->selection = m_manualCellIds;
    request->color = request->kind == Kind::EditorHide ? QColor(QStringLiteral("#9FB0C0"))
                                                     : QColor(m_editingColorHex);
    request->grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    request->grid->CopyStructure(grid);
    requestPreview(request);
}

void MeshGroupingWidget::updateBrowseHighlight()
{
    using Kind = PreviewRequest::Kind;
    if (m_editorActive)
        return;

    cancelPreview();
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    auto* mesh = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    auto* grid = mesh ? mesh->getVtkUnstructuredGrid().GetPointer() : nullptr;
    if (!visual)
        return;

    clearStaleReferenceBounds(false);
    visual->removeProp(kManualPreviewPropId, false);
    m_manualPreviewActor = nullptr;
    restoreSurfacePresentation(false);

    const auto selected = selectedGroupEntries();
    const bool stale = selected.size() == 1 && selected.first().stale;
    if (stale)
        m_staleBanner->setText(tr("网格组「%1」在重新划分网格后已失效。点击「编辑成员」可参照旧轮廓重新圈选。")
                              .arg(selected.first().displayName));
    m_staleBanner->setVisible(stale);

    auto request = std::make_shared<PreviewRequest>();
    if (m_browseIsolated)
    {
        const auto it = std::find_if(m_entries.cbegin(), m_entries.cend(),
            [this](const GroupRowEntry& entry) { return entry.key == m_browseIsolatedKey; });
        if (it != m_entries.cend() && !it->cellIds.isEmpty())
        {
            request->kind = Kind::BrowseIsolation;
            request->color = QColor(QStringLiteral("#E0852E"));
            request->groups.push_back(it->cellIds);
        }
        else
            clearBrowseIsolation(false);
    }
    if (!m_browseIsolated && stale)
    {
        showStaleReferenceBounds(selected.first());
        return;
    }
    if (!m_browseIsolated && !selected.isEmpty())
    {
        request->color = QColor(selected.first().colorHex);
        for (const auto& entry : selected)
            if (!entry.cellIds.isEmpty())
                request->groups.push_back(entry.cellIds);
    }
    if (!grid || request->groups.isEmpty())
    {
        visual->render();
        return;
    }

    request->grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    request->grid->CopyStructure(grid);
    requestPreview(request);
}

void MeshGroupingWidget::showStaleReferenceBounds(const GroupRowEntry& entry)
{
    if (!entry.hasRefBounds)
        return;
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;

    vtkNew<vtkCubeSource> cube;
    cube->SetBounds(entry.refBounds[0], entry.refBounds[1],
                    entry.refBounds[2], entry.refBounds[3],
                    entry.refBounds[4], entry.refBounds[5]);
    vtkNew<vtkOutlineFilter> outline;
    outline->SetInputConnection(cube->GetOutputPort());
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputConnection(outline->GetOutputPort());

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    actor->GetProperty()->SetColor(0.90, 0.30, 0.15);
    actor->GetProperty()->SetLineWidth(2.0);
    actor->GetProperty()->SetLineStipplePattern(0xF0F0);
    actor->GetProperty()->LightingOff();

    visual->removeProp(kStaleBoundsPropId, false);
    visual->addProp(kStaleBoundsPropId, actor, QStringLiteral("网格"),
                    QStringLiteral("旧网格组空间轮廓"), false, true);
    m_staleBoundsActor = actor;
}

void MeshGroupingWidget::clearStaleReferenceBounds(bool renderNow)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;
    visual->removeProp(kStaleBoundsPropId, renderNow);
    m_staleBoundsActor = nullptr;
}

const MeshGroupingWidget::GroupRowEntry* MeshGroupingWidget::groupEntry(const QTreeWidgetItem* item) const
{
    if (!item || !item->parent())
        return nullptr;
    const int index = item->data(0, Qt::UserRole).toInt();
    return index >= 0 && index < m_entries.size() ? &m_entries.at(index) : nullptr;
}

const MeshGroupingWidget::GroupRowEntry* MeshGroupingWidget::currentGroupEntry() const
{
    const auto items = m_groupsTree->selectedItems();
    return items.size() == 1 ? groupEntry(items.first()) : nullptr;
}

QVector<MeshGroupingWidget::GroupRowEntry> MeshGroupingWidget::selectedGroupEntries() const
{
    QVector<GroupRowEntry> out;
    for (const auto* item : m_groupsTree->selectedItems())
    {
        if (const auto* entry = groupEntry(item))
            out.push_back(*entry);
    }
    return out;
}

void MeshGroupingWidget::updateRowActionButtons()
{
    const GroupRowEntry* cur = currentGroupEntry();
    const bool hasOne = (cur != nullptr);
    m_btnRename->setEnabled(hasOne);
    if (m_btnEditMember)
    {
        m_btnEditMember->setEnabled(hasOne);
        m_btnEditMember->setText(cur && !cur->isCustom ? QStringLiteral("基于此域建组")
                                                       : QStringLiteral("编辑成员"));
    }
    if (m_btnIsolate)
        m_btnIsolate->setEnabled(hasOne && !cur->stale);
    if (m_btnShowAll)
        m_btnShowAll->setEnabled(m_browseIsolated);
}

void MeshGroupingWidget::onGroupSelectionChanged()
{
    if (m_rebuildingGroups)
        return;
    updateRowActionButtons();
    updateBrowseHighlight();
}

void MeshGroupingWidget::onGroupDoubleClicked(QTreeWidgetItem* item, int col)
{
    const auto* entry = groupEntry(item);
    if (!entry)
        return;
    const GroupRowEntry e = *entry;
    if (col == 0)
    {
        renameGroup(e);
    }
    else if (e.isCustom)
    {
        QSet<MeshIdType> initIds;
        if (auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
        {
            for (MeshIdType cid : svc->cellIdsOfTag({e.key.category, e.key.dim, e.key.id}))
                initIds.insert(cid);
        }
        enterSelectionEditor(e.key.id, e.displayName, e.colorHex, initIds);
    }
}

void MeshGroupingWidget::onGroupContextMenu(const QPoint& pos)
{
    auto* item = m_groupsTree->itemAt(pos);
    if (!groupEntry(item))
        return;
    if (!item->isSelected())
        m_groupsTree->setCurrentItem(item, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    const auto entries = selectedGroupEntries();
    if (entries.isEmpty())
        return;

    QMenu menu(this);
    if (entries.size() > 1)
    {
        const int dim = entries.first().key.dim;
        const bool canMerge = std::all_of(entries.cbegin(), entries.cend(), [dim](const GroupRowEntry& entry)
        {
            return !entry.stale && entry.cellCount > 0 && entry.key.dim == dim;
        });
        auto* merge = menu.addAction(QStringLiteral("合并为新网格组…"), this, [this, entries]()
        {
            mergeSelectedGroups(entries);
        });
        merge->setEnabled(canMerge);
        if (!canMerge)
            merge->setText(QStringLiteral("合并需要有效的同维网格组"));
        menu.exec(m_groupsTree->viewport()->mapToGlobal(pos));
        return;
    }

    const GroupRowEntry* entry = &entries.first();
    menu.addAction(QStringLiteral("重命名"), this, [this, e = *entry]() { renameGroup(e); });
    if (entry->isCustom)
    {
        menu.addAction(QStringLiteral("编辑成员（圈选）"), this, [this, e = *entry]()
        {
            QSet<MeshIdType> initIds;
            if (auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>())
            {
                for (MeshIdType cid : svc->cellIdsOfTag({e.key.category, e.key.dim, e.key.id}))
                    initIds.insert(cid);
            }
            enterSelectionEditor(e.key.id, e.displayName, e.colorHex, initIds);
        });
        if (!entry->stale)
        {
            menu.addAction(QStringLiteral("基于此组复制为新建网格组..."), this, [this, e = *entry]()
            {
                copySourceDomainToNewGroup(e);
            });
        }
        menu.addAction(QStringLiteral("删除网格组"), this, [this, e = *entry]()
        {
            deleteCustomGroup(e.key.id, e.displayName);
        });
    }
    else
    {
        menu.addAction(QStringLiteral("基于此域复制为新建网格组..."), this, [this, e = *entry]()
        {
            copySourceDomainToNewGroup(e);
        });
    }

    menu.addSeparator();
    if (!entry->stale)
    {
        menu.addAction(QStringLiteral("仅显示此组（隔离）"), this,
                       &MeshGroupingWidget::toggleIsolateCurrentGroup);
    }
    if (m_browseIsolated)
    {
        menu.addAction(QStringLiteral("恢复显示全部"), this, [this]() { clearBrowseIsolation(true); });
    }

    menu.exec(m_groupsTree->viewport()->mapToGlobal(pos));
}

void MeshGroupingWidget::onViewContextMenu(const QString& domain, const QString& uuid, int,
                                           const QPoint& globalPos)
{
    if (!m_editorActive || domain != kPickDomain || uuid != kPickUuid)
        return;

    QMenu menu(this);
    menu.addAction(QStringLiteral("保存网格组"), this, &MeshGroupingWidget::saveSelectionEditor);
    menu.addAction(QStringLiteral("反选"), this, &MeshGroupingWidget::invertSelection);
    menu.addAction(QStringLiteral("清空选择"), this, &MeshGroupingWidget::clearManualSelection);
    menu.addSeparator();
    menu.addAction(QStringLiteral("取消编辑"), this, [this]() { exitSelectionEditor(true); });
    menu.exec(globalPos);
}

void MeshGroupingWidget::toggleIsolateCurrentGroup()
{
    const GroupRowEntry* entry = currentGroupEntry();
    if (!entry || entry->stale)
        return;
    if (m_browseIsolated && m_browseIsolatedKey == entry->key)
    {
        clearBrowseIsolation(true);
        return;
    }
    m_browseIsolated = true;
    m_browseIsolatedKey = entry->key;
    updateRowActionButtons();
    updateBrowseHighlight();
}

void MeshGroupingWidget::clearBrowseIsolation(bool renderNow)
{
    if (!m_browseIsolated)
        return;
    m_browseIsolated = false;
    m_browseIsolatedKey = DomainKey{};
    restoreSurfacePresentation(false);
    updateRowActionButtons();
    if (renderNow)
        updateBrowseHighlight();
}

void MeshGroupingWidget::renameGroup(const GroupRowEntry& entry)
{
    bool ok = false;
    const QString nextName = QInputDialog::getText(
        this, QStringLiteral("重命名网格组"), QStringLiteral("新名称："),
        QLineEdit::Normal, entry.displayName, &ok).trimmed();
    if (!ok || nextName.isEmpty() || nextName == entry.displayName)
        return;
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!svc)
        return;
    QString err;
    const bool renamed = entry.isCustom ? svc->renameSelectionGroup(entry.key.id, nextName, &err)
                                        : svc->renameSourceMeshGroup(entry.key, nextName, &err);
    if (!renamed)
    {
        QMessageBox::warning(this, QStringLiteral("重命名失败"), err);
        return;
    }
    refreshGroupList();
}

void MeshGroupingWidget::mergeSelectedGroups(const QVector<GroupRowEntry>& entries)
{
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!svc)
        return;

    QSet<MeshIdType> cells;
    for (const GroupRowEntry& entry : entries)
    {
        const auto groupCells = svc->domainCells(entry.key);
        if (groupCells.isEmpty())
        {
            QMessageBox::warning(this, QStringLiteral("合并网格组"),
                                 QStringLiteral("网格组「%1」已失效，请刷新选择后重试。").arg(entry.displayName));
            return;
        }
        cells.unite(groupCells);
    }

    enterSelectionEditor(0, QStringLiteral("合并网格组"), nextPaletteColorHex(), cells, false);
}

void MeshGroupingWidget::deleteCustomGroup(int id, const QString& name)
{
    if (QMessageBox::question(
            this, QStringLiteral("删除网格组"),
            QStringLiteral("确定删除网格组「%1」？\n原始网格单元不会被删除。").arg(name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!svc)
        return;
    QString err;
    if (!svc->deleteSelectionGroup(id, &err))
    {
        QMessageBox::warning(this, QStringLiteral("删除失败"), err);
        return;
    }
    clearBrowseIsolation(false);
    refreshGroupList();
}

void MeshGroupingWidget::copySourceDomainToNewGroup(const GroupRowEntry& entry)
{
    auto* svc = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!svc)
        return;
    const QSet<MeshIdType> cells = svc->domainCells(entry.key);
    enterSelectionEditor(0, QStringLiteral("%1_子组").arg(entry.displayName),
                         nextPaletteColorHex(), cells);
}

void MeshGroupingWidget::initializeRangeByGridBounds(bool force)
{
    if (!m_dsXMin || !m_dsXMax || !m_dsYMin || !m_dsYMax || !m_dsZMin || !m_dsZMax)
        return;
    auto* meshService = ServiceRegistry::instance().getService<MeshModuleControllerService>();
    if (!meshService)
        return;

    vtkSmartPointer<vtkUnstructuredGrid> grid = meshService->getVtkUnstructuredGrid();
    if (!grid || grid->GetNumberOfPoints() <= 0)
        return;

    const bool hasUserRange = std::abs(m_dsXMin->value() - m_dsXMax->value()) > 1e-12 ||
                              std::abs(m_dsYMin->value() - m_dsYMax->value()) > 1e-12 ||
                              std::abs(m_dsZMin->value() - m_dsZMax->value()) > 1e-12;
    if (hasUserRange && !force)
        return;

    double bounds[6] = {0, 0, 0, 0, 0, 0};
    grid->GetBounds(bounds);
    const QSignalBlocker b1(m_dsXMin), b2(m_dsXMax), b3(m_dsYMin), b4(m_dsYMax), b5(m_dsZMin), b6(m_dsZMax);
    m_dsXMin->setValue(bounds[0]);
    m_dsXMax->setValue(bounds[1]);
    m_dsYMin->setValue(bounds[2]);
    m_dsYMax->setValue(bounds[3]);
    m_dsZMin->setValue(bounds[4]);
    m_dsZMax->setValue(bounds[5]);
}

void MeshGroupingWidget::onToggleRangePreview(bool on)
{
    if (on)
        updateRangePreview(true);
    else
        clearRangePreview();
}

void MeshGroupingWidget::onRangeValueChanged()
{
    if (m_chkShowRangeBox && m_chkShowRangeBox->isChecked())
        updateRangePreview(true);
}

void MeshGroupingWidget::updateRangePreview(bool forceOn)
{
    if (!m_chkShowRangeBox || (!forceOn && !m_chkShowRangeBox->isChecked()))
    {
        clearRangePreview(false);
        return;
    }
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;

    double xmin = m_dsXMin->value(), xmax = m_dsXMax->value();
    double ymin = m_dsYMin->value(), ymax = m_dsYMax->value();
    double zmin = m_dsZMin->value(), zmax = m_dsZMax->value();
    if (xmin > xmax) std::swap(xmin, xmax);
    if (ymin > ymax) std::swap(ymin, ymax);
    if (zmin > zmax) std::swap(zmin, zmax);

    vtkNew<vtkCubeSource> cube;
    cube->SetBounds(xmin, xmax, ymin, ymax, zmin, zmax);
    vtkNew<vtkOutlineFilter> outline;
    outline->SetInputConnection(cube->GetOutputPort());
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputConnection(outline->GetOutputPort());

    auto actor = vtkSmartPointer<vtkActor>::New();
    actor->SetMapper(mapper);
    actor->PickableOff();
    actor->GetProperty()->SetColor(1.0, 0.2, 0.2);
    actor->GetProperty()->SetLineWidth(2.0);
    actor->GetProperty()->LightingOff();

    visual->removeProp(kRangePreviewPropId, false);
    visual->addProp(kRangePreviewPropId, actor, QStringLiteral("网格"),
                    QStringLiteral("分组范围框"), false, true);
    m_rangePreviewActor = actor;
}

void MeshGroupingWidget::clearRangePreview(bool renderNow)
{
    auto* visual = ServiceRegistry::instance().getService<VisualWidgetService>();
    if (!visual)
        return;
    visual->removeProp(kRangePreviewPropId, renderNow);
    m_rangePreviewActor = nullptr;
}

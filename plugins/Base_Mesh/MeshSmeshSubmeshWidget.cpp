#include <CompactDoubleSpinBox.h>
#include "MeshSmeshSubmeshWidget.h"
#include "core/MeshAutoSizing.h"
#include <ServiceRegistry.h>
#include <services/PreProcessingService.h>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QMetaObject>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {
QDoubleSpinBox* sizeEditor(QWidget* owner, const char* name, double value=0.) {
    auto* field=new CompactDoubleSpinBox(owner); field->setObjectName(name);
    field->setDecimals(8); field->setRange(0,1.e12); field->setSpecialValueText(QObject::tr("继承父级"));
    field->setValue(value); field->setKeyboardTracking(false); return field;
}
QComboBox* inheritedToggle(QWidget* owner, const char* name) {
    auto* box=new QComboBox(owner); box->setObjectName(name);
    box->addItem(QObject::tr("继承父级"),-1); box->addItem(QObject::tr("关闭"),0); box->addItem(QObject::tr("启用"),1); return box;
}
}

MeshSmeshSubmeshWidget::MeshSmeshSubmeshWidget(int dimension, QWidget* parent)
    : BasePage("MeshSmeshSubmeshWidget"), m_dimension(dimension)
{
    Q_UNUSED(parent);
    const auto kind=dimension==3?tr("体"):dimension==2?tr("面"):tr("边");
    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addWidget(m_selectionPresentation.createViewSelector(this));
    m_name=new QLineEdit(kind+tr("网格设置"),this);
    m_name->setObjectName("submeshName");
    auto* nameRow=new QFormLayout;
    nameRow->addRow(tr("名称"),m_name);
    layout->addLayout(nameRow);
    auto* group=new QGroupBox(dimension==3?tr("尺寸控制"):tr("网格参数"),this);
    auto* form=new QFormLayout(group);
    form->setSpacing(7);
    m_paramsForm=form;
    m_max=sizeEditor(this,"submeshMaxSize");
    static_cast<CompactDoubleSpinBox*>(m_max)->setAdaptiveScaleStepping(true);
    m_recommendSize=new QPushButton(tr("按区域推荐"),this);
    m_recommendSize->setObjectName("submeshRecommendSize");
    m_recommendSize->setToolTip(dimension>=2
        ? tr("根据已选几何推荐最大尺寸，继承的最小尺寸改为自动。")
        : tr("根据已选几何推荐最大尺寸。"));
    auto* sizeRow=new QHBoxLayout;
    sizeRow->addWidget(m_max,1);
    sizeRow->addWidget(m_recommendSize);
    form->addRow(tr("最大尺寸"),sizeRow);
    connect(m_recommendSize,&QPushButton::clicked,this,&MeshSmeshSubmeshWidget::recommendSize);
    m_minMode=new QComboBox(this); m_minMode->setObjectName("submeshMinimumMode");
    m_minMode->addItem(tr("继承父级"),-1); m_minMode->addItem(tr("自动"),0); m_minMode->addItem(tr("指定尺寸"),1);
    m_min=sizeEditor(this,"submeshMinSize",.1); m_min->setSpecialValueText(QString()); m_min->setMinimum(1.e-8);
    static_cast<CompactDoubleSpinBox*>(m_min)->setAdaptiveScaleStepping(true);
    if (dimension>=2) {
        form->addRow(tr("最小尺寸"),m_minMode);
        form->addRow(tr("最小尺寸值"),m_min);
        form->setRowVisible(m_min,false);
    }
    else { m_minMode->hide(); m_min->hide(); }
    m_min->setEnabled(false);
    connect(m_minMode,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this]{
        const bool manual=m_minMode->currentData().toInt()==1;
        m_min->setEnabled(manual);
        if(m_paramsForm && m_dimension>=2)m_paramsForm->setRowVisible(m_min,manual);
    });
    if(dimension==3) {
        m_fineness=new QComboBox(this); m_fineness->setObjectName("submeshFineness"); m_fineness->addItem(tr("继承父级"),-1);
        const QStringList levels{tr("极粗"),tr("粗"),tr("标准"),tr("细"),tr("极细")};
        for(int i=0;i<levels.size();++i)m_fineness->addItem(levels[i],i);
        form->insertRow(0,tr("细化程度"),m_fineness);

        m_advancedToggle=new QToolButton(this);
        m_advancedToggle->setObjectName(QStringLiteral("submeshAdvancedToggle"));
        m_advancedToggle->setText(tr("高级参数"));
        m_advancedToggle->setCheckable(true);
        m_advancedToggle->setChecked(false);
        m_advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_advancedToggle->setArrowType(Qt::RightArrow);
        m_advancedToggle->setAutoRaise(true);

        m_advancedContainer=new QWidget(this);
        m_advancedContainer->setObjectName(QStringLiteral("submeshAdvancedContainer"));
        m_advancedContainer->setVisible(false);
        auto* advOuter=new QVBoxLayout(m_advancedContainer);
        advOuter->setContentsMargins(0,0,0,0);
        auto* advGroup=new QGroupBox(m_advancedContainer);
        auto* advForm=new QFormLayout(advGroup);
        advForm->setSpacing(7);

        m_algorithmMode=new QComboBox(advGroup); m_algorithmMode->setObjectName("submeshAlgorithmMode");
        m_algorithmMode->addItem(tr("跟随整体（仅控制尺寸）"),SmeshMeshOptions::Inherit);
        m_algorithmMode->addItem(tr("强制四面体"),SmeshMeshOptions::ForceTet);
        m_algorithmMode->setToolTip(tr("仅控制该体区域的局部尺寸与密度；如需指定结构化映射或扫掠，请使用「扫掠/六面体设置」。"));
        advForm->addRow(tr("网格算法"),m_algorithmMode);

        m_scope=new QComboBox(advGroup); m_scope->setObjectName("submeshSizingScope");
        m_scope->addItem(tr("表面及内部"),1); m_scope->addItem(tr("仅内部"),0);
        advForm->addRow(tr("作用范围"),m_scope);

        m_optimize=inheritedToggle(advGroup,"submeshOptimize"); advForm->addRow(tr("网格优化"),m_optimize);
        m_curvature=inheritedToggle(advGroup,"submeshCurvature"); advForm->addRow(tr("曲率细化"),m_curvature);
        advOuter->addWidget(advGroup);

        connect(m_advancedToggle,&QToolButton::toggled,this,[this](bool expanded){
            m_advancedToggle->setArrowType(expanded?Qt::DownArrow:Qt::RightArrow);
            m_advancedContainer->setVisible(expanded);
        });
    } else if(dimension==2) {
        m_algorithmMode=new QComboBox(this); m_algorithmMode->setObjectName("submeshAlgorithmMode");
        m_algorithmMode->addItem(tr("跟随整体"),0); m_algorithmMode->addItem(tr("相邻体使用四面体"),1);
        m_algorithmMode->setToolTip(tr("此设置使拥有该面的自动划分体使用四面体，而不是在二维面上生成四面体。"));
        form->insertRow(0,tr("网格算法"),m_algorithmMode);
        m_faceCurvature=new QSpinBox(this); m_faceCurvature->setObjectName("submeshCurvatureSegments");
        m_faceCurvature->setRange(0,1000); m_faceCurvature->setSpecialValueText(tr("继承父级"));
        form->addRow(tr("曲率分段数"),m_faceCurvature);
    } else {
        m_segments=new QSpinBox(this); m_segments->setObjectName("submeshEdgeSegments"); m_segments->setRange(0,1000000);
        m_segments->setSpecialValueText(tr("按尺寸继承 / 计算")); form->addRow(tr("固定分段数"),m_segments);
        m_bias=new CompactDoubleSpinBox(this); m_bias->setObjectName("submeshEdgeBias"); m_bias->setRange(.001,1000); m_bias->setValue(1);
        form->addRow(tr("分段比例"),m_bias); m_bias->setEnabled(false);
        connect(m_segments,QOverload<int>::of(&QSpinBox::valueChanged),this,
                &MeshSmeshSubmeshWidget::updateSizeRecommendationControls);
    }
    layout->addWidget(group);
    if(m_advancedToggle && m_advancedContainer) {
        layout->addWidget(m_advancedToggle);
        layout->addWidget(m_advancedContainer);
    }
    auto* entitiesGroup=new QGroupBox(tr("几何范围"),this);
    auto* entitiesLayout=new QVBoxLayout(entitiesGroup);
    entitiesLayout->setContentsMargins(8, 8, 8, 8);
    m_entities=new QListWidget(this);
    m_entities->setObjectName("submeshEntities");
    m_entities->setMinimumHeight(125);
    entitiesLayout->addWidget(m_entities,1);
    layout->insertWidget(2,entitiesGroup,1);
    auto* buttons=new QHBoxLayout;
    m_pick=new QPushButton(tr("拾取"),this);
    m_pick->setObjectName("submeshPickGeometry");
    auto* refresh=new QPushButton(tr("刷新"),this); auto* all=new QPushButton(tr("全选"),this); auto* clear=new QPushButton(tr("清空"),this);
    buttons->addWidget(m_pick);buttons->addWidget(refresh);buttons->addWidget(all);buttons->addWidget(clear); entitiesLayout->addLayout(buttons);
    m_selectionCount=new QLabel(entitiesGroup);
    entitiesLayout->addWidget(m_selectionCount);
    connect(m_pick,&QPushButton::clicked,this,[this]{
        if(m_picking){stopGeometryPick();return;}
        if(auto* view=findChild<QComboBox*>(QStringLiteral("meshSettingsViewSelector")))view->setCurrentIndex(0);
        auto* bridge=dynamic_cast<QObject*>(ServiceRegistry::instance().getService<PreProcessingService>());
        bool ok=false;
        if(bridge) QMetaObject::invokeMethod(bridge,"beginExternalEntityPick",Qt::DirectConnection,
            Q_RETURN_ARG(bool,ok),Q_ARG(QObject*,this),Q_ARG(int,m_dimension));
        m_picking=ok;
        if(ok)m_pick->setText(tr("取消"));
        else QMessageBox::warning(this,tr("几何选取"),tr("请先创建或导入几何。"));
    });
    connect(refresh,&QPushButton::clicked,this,&MeshSmeshSubmeshWidget::refreshEntities);
    auto toggleAll=[this](bool checked){
        const QSignalBlocker block(m_entities);
        for(int i=0;i<m_entities->count();++i) {
            auto* item=m_entities->item(i);
            if (item->flags() & Qt::ItemIsEnabled)
                item->setCheckState(checked?Qt::Checked:Qt::Unchecked);
        }
    };
    connect(all,&QPushButton::clicked,this,[this,toggleAll]{toggleAll(true);updateSelection();});
    connect(clear,&QPushButton::clicked,this,[this,toggleAll]{toggleAll(false);updateSelection();});
    connect(m_entities,&QListWidget::itemChanged,this,[this]{updateSelection();});
    connect(m_entities,&QListWidget::currentItemChanged,this,[this](QListWidgetItem* item){
        if(auto* pre=ServiceRegistry::instance().getService<PreProcessingService>();pre){
            if(item && (item->flags() & Qt::ItemIsEnabled) && m_selectionPresentation.showingGeometry())
                pre->highlightEntities(m_dimension,QList<int>{item->data(Qt::UserRole).toInt()},true);
            else pre->clearEntityHoverHighlight();
        }
    });
    if (dimension == 3) {
        auto* computeRow = new QHBoxLayout;
        computeRow->setContentsMargins(0, 0, 0, 0);
        auto* singleCompute = new QPushButton(tr("仅生成此域（增量）"), this);
        singleCompute->setObjectName(QStringLiteral("computeSingleDomainSubmesh"));
        singleCompute->setToolTip(tr("仅划分当前体网格设置包含的几何体，并将结果增量合并到现有网格中（不重算其他域）。"));
        auto* compute = new QPushButton(tr("生成整体网格"), this);
        compute->setObjectName(QStringLiteral("computeSubmesh"));
        compute->setToolTip(tr("按当前所有区域设置重新生成整体网格。"));
        computeRow->addWidget(singleCompute, 1);
        computeRow->addWidget(compute, 1);
        layout->addLayout(computeRow);
        auto* planHost = new QWidget(this);
        planHost->setObjectName(QStringLiteral("meshAutomaticPlanHost"));
        auto* planLayout = new QVBoxLayout(planHost);
        planLayout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(planHost);
        connect(singleCompute, &QPushButton::clicked, this, [this] {
            stopGeometryPick();
            emit computeSingleDomainRequested(getUuid());
        });
        connect(compute, &QPushButton::clicked, this, [this] {
            stopGeometryPick();
            emit computeRequested(QString());
        });
    } else {
        auto* compute = new QPushButton(tr("应用并生成网格"), this);
        compute->setToolTip(tr("整体为自动模式时，将按当前所有区域设置重新生成整体网格，以保持共享界面一致。"));
        compute->setObjectName("computeSubmesh");
        layout->addWidget(compute);
        connect(compute, &QPushButton::clicked, this, [this] { stopGeometryPick(); emit computeRequested(getUuid()); });
    }
    connect(m_name,&QLineEdit::textChanged,this,&MeshSmeshSubmeshWidget::configurationChanged);
    connect(m_name,&QLineEdit::textEdited,this,[this]{ m_autoGenerated=false; });
    auto markManualEdit=[this]{ m_autoGenerated=false; };
    connect(m_max,qOverload<double>(&QDoubleSpinBox::valueChanged),this,markManualEdit);
    connect(m_minMode,qOverload<int>(&QComboBox::currentIndexChanged),this,markManualEdit);
    connect(m_min,qOverload<double>(&QDoubleSpinBox::valueChanged),this,markManualEdit);
    if(m_fineness) connect(m_fineness,qOverload<int>(&QComboBox::currentIndexChanged),this,markManualEdit);
    if(m_optimize) connect(m_optimize,qOverload<int>(&QComboBox::currentIndexChanged),this,markManualEdit);
    if(m_curvature) connect(m_curvature,qOverload<int>(&QComboBox::currentIndexChanged),this,markManualEdit);
    if(m_scope) connect(m_scope,qOverload<int>(&QComboBox::currentIndexChanged),this,markManualEdit);
    if(m_algorithmMode) {
        connect(m_algorithmMode,QOverload<int>::of(&QComboBox::currentIndexChanged),
                this,&MeshSmeshSubmeshWidget::configurationChanged);
        connect(m_algorithmMode,qOverload<int>(&QComboBox::currentIndexChanged),this,markManualEdit);
    }
    updateSizeRecommendationControls();
}

MeshSmeshSubmeshWidget::~MeshSmeshSubmeshWidget(){stopGeometryPick();m_selectionPresentation.leave();}
void MeshSmeshSubmeshWidget::beforeLoad(){m_selectionPresentation.enter();refreshEntities();}
void MeshSmeshSubmeshWidget::beforeUnload(){
    stopGeometryPick();
    if(auto* pre=ServiceRegistry::instance().getService<PreProcessingService>())pre->clearEntityHoverHighlight();
    m_selectionPresentation.leave();
}
void MeshSmeshSubmeshWidget::stopGeometryPick(){
    if(m_picking)
        if(auto* bridge=dynamic_cast<QObject*>(ServiceRegistry::instance().getService<PreProcessingService>()))
            QMetaObject::invokeMethod(bridge,"stopExternalEntityPick",Qt::DirectConnection,Q_ARG(QObject*,this));
    m_picking=false;
    if(m_pick)m_pick->setText(tr("拾取"));
}
bool MeshSmeshSubmeshWidget::event(QEvent* event){
    if(event->type()==static_cast<QEvent::Type>(QEvent::User+421) && m_picking){
        const int dim=property("_geometryExternalPickDim").toInt();
        const int id=property("_geometryExternalPickId").toInt();
        bool found=false;
        if(dim==m_dimension && id>0){
            for(int i=0;i<m_entities->count();++i){
                auto* item=m_entities->item(i);
                if(item->data(Qt::UserRole).toInt()==id && (item->flags() & Qt::ItemIsEnabled)){
                    item->setCheckState(item->checkState()==Qt::Checked?Qt::Unchecked:Qt::Checked);
                    m_entities->setCurrentItem(item);
                    m_entities->scrollToItem(item);
                    found=true;break;
                }
            }
        }
        stopGeometryPick();
        if(!found) QMessageBox::warning(this,tr("几何选取"),tr("该实体不在当前可选范围内，或已由扫掠任务占用。"));
        return true;
    }
    return BasePage::event(event);
}
void MeshSmeshSubmeshWidget::refreshEntities()
{
    auto* pre=ServiceRegistry::instance().getService<PreProcessingService>(); if(!pre)return;
    const auto available=m_available?m_available(m_dimension):pre->listEntityIds(m_dimension);
    const QSet<int> reserved=(m_dimension==3 && m_reservedVolumes)?m_reservedVolumes():QSet<int>{};
    // Sweep owns its solids. Reconcile old project selections as well as live
    // edits, so the UI and the serialized scope cannot disagree.
    bool changed=false;
    for (int i=m_selected.size()-1;i>=0;--i) {
        if (reserved.contains(m_selected[i])) {
            m_selected.removeAt(i);
            changed=true;
        }
    }
    const QSignalBlocker block(m_entities);
    m_entities->clear();
    for(const auto& text:available){
        const int id=text.toInt();if(id<=0)continue;
        const bool swept=reserved.contains(id);
        auto* item=new QListWidgetItem(tr("%1 %2").arg(m_dimension==3?tr("体"):m_dimension==2?tr("面"):tr("边")).arg(id)
                                       +(swept?tr("（已用于扫掠）"):QString()),m_entities);
        item->setData(Qt::UserRole,id);
        item->setCheckState(!swept && m_selected.contains(id)?Qt::Checked:Qt::Unchecked);
        if (swept) {
            item->setFlags(item->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable));
            item->setToolTip(tr("已分配给扫掠网格，请先从扫掠节点移除。"));
        } else item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    }
    // Geometry IDs which have vanished remain in the selection to fail
    // validation explicitly; only sweep ownership causes automatic release.
    QList<int> highlighted;
    for(int i=0;i<m_entities->count();++i){
        const auto* item=m_entities->item(i);
        if((item->flags() & Qt::ItemIsEnabled) && item->checkState()==Qt::Checked)highlighted.append(item->data(Qt::UserRole).toInt());
    }
    m_selectionPresentation.setSelectedEntities(m_dimension,highlighted);
    updateSizeRecommendationControls();
    if(changed) emit configurationChanged();
}
void MeshSmeshSubmeshWidget::updateSelection()
{
    m_autoGenerated = false;
    m_selected.clear();QList<int> highlight;
    for(int i=0;i<m_entities->count();++i) {
        auto* item=m_entities->item(i);
        if ((item->flags() & Qt::ItemIsEnabled) && item->checkState()==Qt::Checked) {
            const int id=item->data(Qt::UserRole).toInt();m_selected.push_back(id);highlight.push_back(id);
        }
    }
    m_selectionPresentation.setSelectedEntities(m_dimension,highlight);
    updateSizeRecommendationControls();
    emit configurationChanged();
}

void MeshSmeshSubmeshWidget::updateSizeRecommendationControls()
{
    const bool fixedSegments = m_segments && m_segments->value() > 0;
    if (m_bias)
        m_bias->setEnabled(fixedSegments);
    m_max->setEnabled(!fixedSegments);
    m_recommendSize->setEnabled(!fixedSegments && !m_selected.isEmpty());
    if(m_selectionCount){
        int available=0,selected=0;
        for(int i=0;i<m_entities->count();++i){
            const auto* item=m_entities->item(i);
            if(!(item->flags() & Qt::ItemIsEnabled))continue;
            ++available;
            if(item->checkState()==Qt::Checked)++selected;
        }
        m_selectionCount->setText(tr("已选 %1 / %2").arg(selected).arg(available));
        m_pick->setEnabled(available>0);
    }
}

void MeshSmeshSubmeshWidget::recommendSize()
{
    if (m_selected.isEmpty() || (m_segments && m_segments->value() > 0))
        return;

    QVariantList ids;
    ids.reserve(m_selected.size());
    for (int id : m_selected)
        ids.push_back(id);
    auto* geometry = ServiceRegistry::instance().getService<PreProcessingService>();
    const double span = MeshAutoSizing::geometrySpan(geometry, m_dimension, ids);
    if (span <= 0.0)
    {
        QMessageBox::warning(this, tr("区域网格尺寸"), tr("无法获取所选几何的尺寸，请刷新几何范围并重新选择。"));
        return;
    }

    const int fineness = m_fineness ? m_fineness->currentData().toInt() : -1;
    const double recommended = MeshAutoSizingFormula::maximumFromSpan(span, fineness >= 0 ? fineness : 2);
    const int minMode = m_minMode->currentData().toInt();
    const double manualMin = minMode == 1 ? m_min->value() : 0.0;
    m_max->setValue(std::max({recommended, manualMin, 1.e-8}));
    if (m_dimension >= 2 && minMode < 0)
        m_minMode->setCurrentIndex(m_minMode->findData(0));
    m_autoGenerated = false;
    emit configurationChanged();
}

SmeshSubmeshSettings MeshSmeshSubmeshWidget::settings() const
{
    SmeshSubmeshSettings s;s.uuid=getUuid();s.name=m_name->text();s.dimension=m_dimension;s.entityIds=m_selected;
    s.maxSize=m_max->value()>0?m_max->value():-1.;
    s.minSize=m_minMode->currentData().toInt()<0?-1.:m_minMode->currentData().toInt()==0?0.:m_min->value();
    if(m_scope)s.surfaceSizing=m_scope->currentData().toBool();
    if(m_algorithmMode)s.algorithmMode=m_algorithmMode->currentData().toInt();
    s.allowAutoDecompose=true;
    if(m_fineness)s.fineness=m_fineness->currentData().toInt();
    if(m_optimize)s.optimize=m_optimize->currentData().toInt();
    if(m_curvature)s.surfaceCurvature=m_curvature->currentData().toInt();
    if(m_segments){s.edgeSegments=m_segments->value();s.edgeBias=m_bias->value();if(s.edgeSegments>0)s.maxSize=-1.;}
    if(m_faceCurvature)s.curvatureSegments=m_faceCurvature->value();return s;
}
QJsonObject MeshSmeshSubmeshWidget::saveJson()
{
    const auto s=settings();QJsonArray ids;for(int id:s.entityIds)ids.append(id);
    return {{"name",s.name},{"dimension",s.dimension},{"entity_ids",ids},{"max_size",s.maxSize},{"min_size",s.minSize},
        {"fineness",s.fineness},{"optimize",s.optimize},{"curvature",s.surfaceCurvature},{"surface_sizing",s.surfaceSizing},
        {"algorithm_mode",s.algorithmMode},{"allow_auto_decompose",s.allowAutoDecompose},{"edge_segments",s.edgeSegments},{"edge_bias",s.edgeBias},
        {"curvature_segments",s.curvatureSegments},{"auto_generated",m_autoGenerated}};
}
void MeshSmeshSubmeshWidget::loadJson(const QJsonObject& obj)
{
    QString name=obj.value("name").toString(m_name->text());
    const QString legacy=m_dimension==3?tr("体 SubMesh"):m_dimension==2?tr("面 SubMesh"):tr("边 SubMesh");
    if(name==legacy)name=m_dimension==3?tr("体网格设置"):m_dimension==2?tr("面网格设置"):tr("边网格设置");
    m_name->setText(name);
    m_selected.clear();
    for(const auto& value:obj.value("entity_ids").toArray())if(value.toInt()>0&&!m_selected.contains(value.toInt()))m_selected.push_back(value.toInt());
    m_max->setValue(std::max(0.,obj.value("max_size").toDouble(-1.)));
    const double minimum=obj.value("min_size").toDouble(-1.);m_minMode->setCurrentIndex(minimum<0?0:minimum==0?1:2);if(minimum>0)m_min->setValue(minimum);
    auto set=[&](QComboBox* combo,const char* key,int fallback){if(combo)combo->setCurrentIndex(std::max(0,combo->findData(obj.value(key).toInt(fallback))));};
    set(m_fineness,"fineness",-1);set(m_optimize,"optimize",-1);set(m_curvature,"curvature",-1);
    if(m_algorithmMode) {
        const int savedMode = obj.value("algorithm_mode").toInt(0);
        const int clampedMode = (savedMode == SmeshMeshOptions::ForceTet) ? SmeshMeshOptions::ForceTet : SmeshMeshOptions::Inherit;
        m_algorithmMode->setCurrentIndex(std::max(0, m_algorithmMode->findData(clampedMode)));
    }
    if(m_scope) {
        m_scope->setCurrentIndex(obj.value("surface_sizing").toBool(true)?0:1);
        m_scope->setEnabled(true);
    }
    if(m_segments){m_segments->setValue(obj.value("edge_segments").toInt());m_bias->setValue(obj.value("edge_bias").toDouble(1.));}
    if(m_faceCurvature)m_faceCurvature->setValue(obj.value("curvature_segments").toInt());
    if(m_paramsForm && m_dimension>=2)
        m_paramsForm->setRowVisible(m_min,m_minMode->currentData().toInt()==1);
    if(m_dimension==3 && m_advancedToggle) {
        const bool adv=(m_algorithmMode && m_algorithmMode->currentData().toInt()!=SmeshMeshOptions::Inherit)
            || (m_scope && !m_scope->currentData().toBool())
            || (m_optimize && m_optimize->currentData().toInt()!=-1)
            || (m_curvature && m_curvature->currentData().toInt()!=-1);
        m_advancedToggle->setChecked(adv);
    }
    m_autoGenerated=obj.value("auto_generated").toBool(false);
    updateSizeRecommendationControls();
}

void MeshSmeshSubmeshWidget::setDisplayName(const QString& name) { m_name->setText(name); }

void MeshSmeshSubmeshWidget::applyDomainPreset(const QString& displayName, const QVector<int>& entityIds,
                                               double maxSize, int minMode, double minSize,
                                               int fineness, int surfaceCurvature, int algorithmMode,
                                               int optimizeMode)
{
    {
        const QSignalBlocker bName(m_name);
        const QSignalBlocker bMax(m_max);
        const QSignalBlocker bMinMode(m_minMode);
        const QSignalBlocker bMin(m_min);
        const QSignalBlocker bFineness(m_fineness);
        const QSignalBlocker bCurv(m_curvature);
        const QSignalBlocker bOptimize(m_optimize);
        const QSignalBlocker bAlgo(m_algorithmMode);

        if (!displayName.trimmed().isEmpty())
            m_name->setText(displayName);
        m_selected = entityIds;
        if (maxSize > 0.0)
            m_max->setValue(maxSize);
        else
            m_max->setValue(0.0);

        const int resolvedMinMode = std::clamp(minMode, -1, 1);
        const int minModeIdx = m_minMode->findData(resolvedMinMode);
        if (minModeIdx >= 0)
            m_minMode->setCurrentIndex(minModeIdx);
        m_min->setEnabled(resolvedMinMode == 1);
        if (m_paramsForm && m_dimension >= 2)
            m_paramsForm->setRowVisible(m_min, resolvedMinMode == 1);
        if (resolvedMinMode == 1 && minSize > 0.0)
            m_min->setValue(minSize);

        if (m_fineness) {
            const int idx = m_fineness->findData(fineness);
            if (idx >= 0) m_fineness->setCurrentIndex(idx);
        }
        if (m_optimize) {
            const int idx = m_optimize->findData(std::clamp(optimizeMode, -1, 1));
            if (idx >= 0) m_optimize->setCurrentIndex(idx);
        }
        if (m_curvature) {
            const int idx = m_curvature->findData(std::clamp(surfaceCurvature, -1, 1));
            if (idx >= 0) m_curvature->setCurrentIndex(idx);
        }
        if (m_algorithmMode) {
            const int idx = m_algorithmMode->findData(algorithmMode);
            if (idx >= 0) m_algorithmMode->setCurrentIndex(idx);
        }
    }
    refreshEntities();
    if (m_dimension == 3 && m_advancedToggle) {
        const bool adv = (m_algorithmMode && m_algorithmMode->currentData().toInt() != SmeshMeshOptions::Inherit)
            || (m_scope && !m_scope->currentData().toBool())
            || (m_optimize && m_optimize->currentData().toInt() != -1)
            || (m_curvature && m_curvature->currentData().toInt() != -1);
        m_advancedToggle->setChecked(adv);
    }
    updateSizeRecommendationControls();
    emit configurationChanged();
}

void MeshSmeshSubmeshWidget::addForceTetVolume(int volumeUiId)
{
    if (m_dimension != 3 || volumeUiId <= 0) return;
    m_autoGenerated = false;
    if (m_algorithmMode) {
        const int idx = m_algorithmMode->findData(SmeshMeshOptions::ForceTet);
        if (idx >= 0) m_algorithmMode->setCurrentIndex(idx);
    }
    if (!m_selected.contains(volumeUiId))
        m_selected.push_back(volumeUiId);
    refreshEntities();
    emit configurationChanged();
}

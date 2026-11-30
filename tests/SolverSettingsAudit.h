#pragma once

#include <BasePage.h>
#include <QPointer>
#include <QIntValidator>
#include <PickManager.h>
#include <ContextMenuHub.h>
#include <services/VisualWidgetService.h>
#include <vtkCubeSource.h>
#include <vtkPolyDataMapper.h>
#include <vtkActor.h>

inline QJsonValue canonicalSolverSettings(const QJsonValue& value,const QString& field={})
{
    if(value.isObject()){auto out=value.toObject();for(auto it=out.begin();it!=out.end();++it)it.value()=canonicalSolverSettings(it.value(),it.key());return out;}
    if(value.isArray()){
        QVector<QJsonValue> values;for(const auto& v:value.toArray())values.append(canonicalSolverSettings(v));
        // Grouping distinct child page types is presentation order. Preserve
        // root analysis order, same-type construction/excavation order and all
        // parameter tables, which do carry calculation/batch semantics.
        if(field=="children")std::stable_sort(values.begin(),values.end(),[](const QJsonValue& a,const QJsonValue& b){return a.toObject()["type"].toString()<b.toObject()["type"].toString();});
        QJsonArray out;for(const auto& v:values)out.append(v);return out;
    }
    return value;
}

inline QJsonArray settingsChangedKeys(const QJsonObject& a,const QJsonObject& b)
{
    QSet<QString> keys;for(auto it=a.begin();it!=a.end();++it)keys.insert(it.key());
    for(auto it=b.begin();it!=b.end();++it)keys.insert(it.key());
    QStringList sorted(keys.begin(),keys.end());sorted.sort();QJsonArray result;
    for(const auto& key:sorted)if(a.value(key)!=b.value(key))result.append(key);
    return result;
}

inline int auditSolverBoundaryGroups(QApplication& app,QTreeWidget& tree,const QString& project)
{
    QJsonArray checks;QSet<QString> tested;
    for(QTreeWidgetItemIterator it(&tree);*it;++it){
        auto* n=dynamic_cast<ProjectNode*>(*it);auto* page=n?n->getPage():nullptr;if(!page)continue;
        const auto type=page->getPageType();
        if(!type.startsWith("StressBoundary")&&!type.startsWith("SeepageBoundary"))continue;
        if(tested.contains(type))continue;
        auto* groups=page->findChild<QComboBox*>("comboBoxGroup");auto* add=page->findChild<QPushButton*>("btnBatchAdd");
        if(!groups||!add)continue;
        const auto original=page->saveJson();auto empty=original;
        for(const auto* key:{"picked_solid","picked_line","face_solid","face_line","edge_solid","edge_line"})empty[key]=QJsonArray{};
        page->loadJson(empty);
        for(int i=0;i<3;++i)page->beforeLoad();
        int chosen=-1;for(int i=0;i<groups->count();++i)if(groups->itemData(i).toInt()==1001&&groups->itemData(i,Qt::UserRole+1).toString()=="SmeshBoundary"){chosen=i;break;}
        if(chosen<0){page->loadJson(original);continue;}
        groups->setCurrentIndex(chosen);add->click();app.processEvents(QEventLoop::AllEvents,10);
        const auto selected=page->saveJson();int count=0;
        for(const auto* key:{"picked_solid","picked_line","face_solid","face_line","edge_solid","edge_line"})count+=selected[key].toArray().size();
        auto* clear=page->findChild<QPushButton*>(type.startsWith("StressBoundary")?"btnClear":"btnClear");
        if(clear)clear->click();
        const auto cleared=page->saveJson();int remaining=0;
        for(const auto* key:{"picked_solid","picked_line","face_solid","face_line","edge_solid","edge_line"})remaining+=cleared[key].toArray().size();
        checks.append(QJsonObject{{"page_type",type},{"selected_count",count},{"remaining_after_clear",remaining},
            {"passed",count>0&&(!clear||remaining==0)},{"button_enabled",add->isEnabled()}});
        page->loadJson(original);page->beforeUnload();tested.insert(type);
    }
    bool passed=checks.size()>=3;for(const auto& c:checks)passed&=c.toObject()["passed"].toBool();
    QFile out(QDir(project).filePath("solver-boundary-group-audit.json"));if(!out.open(QIODevice::WriteOnly))return 62;
    out.write(QJsonDocument(QJsonObject{{"checks",checks},{"passed",passed}}).toJson());
    return passed?0:63;
}

inline int auditMeasurePointImport(QApplication& app,QTreeWidget& tree,const QString& project,vtkUnstructuredGrid* grid)
{
    for(QTreeWidgetItemIterator it(&tree);*it;++it){
        auto* n=dynamic_cast<ProjectNode*>(*it);auto* page=n?n->getPage():nullptr;
        if(!page||page->getPageType()!="GeoStressRegressionMeasurePoint")continue;
        if(!grid||grid->GetNumberOfPoints()<6)return 64;
        std::cout<<"MEASURE_BEGIN"<<std::endl;
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);page->beforeLoad();const auto original=page->saveJson();
        const int dim=PublicVariables::instance().get(PublicConstants::kMeshDimension).toInt();
        QFile f(QDir(project).filePath("measure-import.csv"));if(!f.open(QIODevice::WriteOnly))return 65;
        QTextStream text(&f);text<<"coordinates and stresses\n";
        for(int i=0;i<3;++i){double p[3];grid->GetPoint(i,p);text<<p[0]<<','<<p[1]<<',';
            if(dim==3)text<<p[2]<<',';text<<"1.5,2.5,";if(dim==3)text<<"3.5,";text<<".1";if(dim==3)text<<",.2,.3";text<<'\n';}
        text.flush();f.close();QMetaObject::invokeMethod(page,"onClearClicked",Qt::DirectConnection);
        QPointer<QFileDialog> selectedDialog;int ticks=0;
        QTimer chooser;QObject::connect(&chooser,&QTimer::timeout,[&]{
            if(selectedDialog){if(++ticks>=10){
                if(auto* edit=selectedDialog->findChild<QLineEdit*>("fileNameEdit"))edit->setText(f.fileName());
                const auto files=selectedDialog->selectedFiles();
                if(files.contains(f.fileName())&&QFileInfo::exists(f.fileName()))
                    QMetaObject::invokeMethod(selectedDialog,"done",Qt::DirectConnection,Q_ARG(int,int(QDialog::Accepted)));
            }return;}
            for(auto* w:QApplication::topLevelWidgets())if(auto* dialog=qobject_cast<QFileDialog*>(w);dialog&&dialog->isVisible()){
                selectedDialog=dialog;dialog->setDirectory(project);dialog->selectFile(QFileInfo(f.fileName()).fileName());
                std::cout<<"MEASURE_DIALOG_SELECTED"<<std::endl;break;
            }
        });chooser.start(20);QTimer budget;budget.setSingleShot(true);
        QObject::connect(&budget,&QTimer::timeout,[&]{for(auto* w:QApplication::topLevelWidgets())if(auto* dialog=qobject_cast<QFileDialog*>(w))dialog->reject();});budget.start(5000);
        std::cout<<"MEASURE_IMPORT"<<std::endl;
        QMetaObject::invokeMethod(page,"onImportClicked",Qt::DirectConnection);chooser.stop();budget.stop();
        std::cout<<"MEASURE_IMPORTED"<<std::endl;
        const auto imported=page->saveJson();
        PickManager::instance().setSelectedPointIds(page->getPageType(),n->getUuid(),GridKind::Solid,{0,5},true);
        QMetaObject::invokeMethod(page,"onAppendSelectedPointsClicked",Qt::DirectConnection);
        const int appended=page->saveJson()["measure_points"].toArray().size();
        QMetaObject::invokeMethod(page,"onAddManualRowClicked",Qt::DirectConnection);
        const int manual=page->saveJson()["measure_points"].toArray().size();
        if(auto* table=page->findChild<QTableWidget*>("measureTable")){table->selectRow(table->rowCount()-1);QMetaObject::invokeMethod(page,"onRemoveRowsClicked",Qt::DirectConnection);}
        const auto saved=page->saveJson();page->loadJson(saved);const bool roundtrip=page->saveJson()==saved;
        const bool passed=imported["measure_points"].toArray().size()==3&&appended==4&&manual==5&&saved["measure_points"].toArray().size()==4&&roundtrip;
        QFile out(QDir(project).filePath("measure-import-audit.json"));out.open(QIODevice::WriteOnly);
        out.write(QJsonDocument(QJsonObject{{"passed",passed},{"dimension",dim},{"imported",imported},
            {"appended_count",appended},{"manual_count",manual},{"roundtrip",roundtrip}}).toJson());
        page->loadJson(original);page->beforeUnload();return passed?0:66;
    }
    return 67;
}

inline int auditSolverBatch(QApplication& app,QTreeWidget& tree,const QString& project,QObject* solver,bool stop)
{
    ProjectNode* root=nullptr;for(QTreeWidgetItemIterator it(&tree);*it;++it)if(auto* n=dynamic_cast<ProjectNode*>(*it);n&&n->data(0,ProjectNode::RoleKind)=="SolverRoot"){root=n;break;}
    if(!root||!root->getPage())return 68;auto* page=root->getPage();page->beforeLoad();
    auto* list=page->findChild<QTreeWidget*>("batchAnalysisTree");auto* all=page->findChild<QPushButton*>("batchSelectAllButton");
    auto* clear=page->findChild<QPushButton*>("batchClearButton");auto* run=page->findChild<QPushButton*>("batchComputeButton");
    auto* cancel=page->findChild<QPushButton*>("batchStopButton");if(!list||!all||!clear||!run||!cancel||list->topLevelItemCount()!=2)return 69;
    all->click();bool selectAll=true;for(int i=0;i<2;++i)selectAll&=list->topLevelItem(i)->checkState(0)==Qt::Checked;
    clear->click();bool cleared=true;for(int i=0;i<2;++i)cleared&=list->topLevelItem(i)->checkState(0)==Qt::Unchecked;
    all->click();QJsonArray transitions;QHash<QString,QString> last;QElapsedTimer elapsed;elapsed.start();
    run->click();if(stop)QTimer::singleShot(650,cancel,[cancel]{cancel->click();});int maximumRunning=0,idle=0;
    while(elapsed.elapsed()<30000){
        app.processEvents(QEventLoop::AllEvents,20);int running=0;
        for(auto* p:solver->findChildren<QProcess*>())running+=p->state()!=QProcess::NotRunning;
        maximumRunning=qMax(maximumRunning,running);
        for(auto* n:root->getChildren()){
            QFile f(QDir(project).filePath(n->text(0)+QStringLiteral("/分析信息.json")));if(!f.open(QIODevice::ReadOnly))continue;
            const auto state=QJsonDocument::fromJson(f.readAll()).object()["state"].toString();
            if(last[n->getUuid()]!=state){last[n->getUuid()]=state;transitions.append(QJsonObject{{"uuid",n->getUuid()},{"title",n->text(0)},{"state",state},{"ms",double(elapsed.elapsed())}});}
        }
        if(!running&&run->isEnabled()&&!transitions.isEmpty()){if(++idle>10)break;}else idle=0;
        QThread::msleep(10);
    }
    const bool timedOut=elapsed.elapsed()>=30000;if(timedOut)cancel->click();
    QJsonArray final;for(int i=0;i<list->topLevelItemCount();++i)final.append(QJsonObject{{"name",list->topLevelItem(i)->text(0)},{"status",list->topLevelItem(i)->text(1)}});
    QFile out(QDir(project).filePath("batch-settings-audit.json"));out.open(QIODevice::WriteOnly);
    out.write(QJsonDocument(QJsonObject{{"select_all",selectAll},{"clear_all",cleared},{"maximum_simultaneous_processes",maximumRunning},
        {"transitions",transitions},{"final",final},{"stop_requested",stop},{"timed_out",timedOut}}).toJson());
    return selectAll&&cleared&&!timedOut&&maximumRunning==1?0:70;
}

inline int auditSolverTreeCommands(QApplication& app,QTreeWidget& tree,const QString& project,QObject* solver)
{
    ProjectNode* root=nullptr;for(QTreeWidgetItemIterator it(&tree);*it;++it)if(auto* n=dynamic_cast<ProjectNode*>(*it);n&&n->data(0,ProjectNode::RoleKind)=="SolverRoot"){root=n;break;}
    if(!root)return 71;QJsonArray checks;auto record=[&](QString label,bool passed){checks.append(QJsonObject{{"feature",label},{"passed",passed}});};
    const int count=root->childCount();QSet<QString> originalAnalyses;for(auto* n:root->getChildren())originalAnalyses.insert(n->getUuid());
    for(const auto* name:{"seepageButton","damButton","slopeButton","caveButton","blockButton"}){
        auto* button=root->getPage()->findChild<QPushButton*>(name);if(button)button->click();record(name,button!=nullptr);
    }
    QMetaObject::invokeMethod(solver,"onSpecificationCheckAction",Qt::DirectConnection);record("six_analysis_entries",root->childCount()==count+6);
    auto find=[&](QString kind){ProjectNode* found=nullptr;for(QTreeWidgetItemIterator it(&tree);*it;++it)if(auto* n=dynamic_cast<ProjectNode*>(*it);n&&n->data(0,ProjectNode::RoleKind)==kind)found=n;return found;};
    auto action=[&](ProjectNode* n,QString text){if(!n)return false;QMenu menu;
        ContextMenuHub::instance().buildMenu("project_tree.node",&menu,{{"module","Solver"},{"kind",n->data(0,ProjectNode::RoleKind)},{"uuid",n->getUuid()}});
        for(auto* a:menu.actions())if(a->text()==text){a->trigger();app.processEvents(QEventLoop::AllEvents,5);return true;}return false;};
    auto* support=find("CaveSupportComputation");int before=support?support->childCount():0;
    record("add_excavation_body",action(support,QStringLiteral("新增开挖体"))&&support->childCount()==before+1);
    action(support,QStringLiteral("新增开挖体"));
    auto* block=find("CaveBlockStabilityAnalysis");before=block?block->childCount():0;
    record("add_block_plane",action(block,QStringLiteral("新增滑块面"))&&block->childCount()==before+1);
    action(block,QStringLiteral("新增滑块面"));
    auto* plane=find("CaveBlockPlane");auto* parent=plane?dynamic_cast<ProjectNode*>(plane->parent()):nullptr;
    const int oldIndex=parent?parent->indexOfChild(plane):-1;record("move_block_plane",action(plane,QStringLiteral("上移"))&&parent->indexOfChild(plane)<oldIndex);
    auto* limit=find("SlopeLimitEquilibriumAnalysis");before=root->childCount();record("duplicate_limit_analysis",action(limit,QStringLiteral("复制分析"))&&root->childCount()==before+1);
    limit=find("SlopeLimitEquilibriumAnalysis");QTimer answers;
    QObject::connect(&answers,&QTimer::timeout,[&]{for(auto* w:QApplication::topLevelWidgets()){
        if(auto* input=qobject_cast<QInputDialog*>(w);input&&input->isVisible()){input->setTextValue("EntryAudit");input->accept();}
        if(auto* box=qobject_cast<QMessageBox*>(w);box&&box->isVisible()&&box->windowTitle()==QStringLiteral("删除计算项"))if(auto* yes=box->button(QMessageBox::Yes))yes->click();
    }});answers.start(10);
    record("rename_analysis",action(limit,QStringLiteral("重命名"))&&limit->text(0)=="EntryAudit");
    // This newly-created analysis has never been computed; only the isolated
    // fixture's tree item is removed, with no existing result directory.
    const auto emptyWorkspace=QDir(project).absoluteFilePath("EntryAudit");
    const bool isolated=!originalAnalyses.contains(limit->getUuid())&&!QFileInfo::exists(emptyWorkspace);
    before=root->childCount();record("delete_new_analysis",isolated&&action(limit,QStringLiteral("删除"))&&root->childCount()==before-1);answers.stop();
    bool passed=true;for(const auto& c:checks)passed&=c.toObject()["passed"].toBool();
    QFile out(QDir(project).filePath("solver-tree-commands-audit.json"));out.open(QIODevice::WriteOnly);out.write(QJsonDocument(QJsonObject{{"checks",checks},{"passed",passed}}).toJson());
    return passed?0:72;
}

inline int auditLimitSectionSources(QApplication& app,QTreeWidget& tree,const QString& project,VisualWidgetService* visual,int dimension)
{
    BasePage* page=nullptr;for(QTreeWidgetItemIterator it(&tree);*it;++it)if(auto* n=dynamic_cast<ProjectNode*>(*it);n&&n->data(0,ProjectNode::RoleKind)=="SlopeLimitEquilibriumSection"){page=n->getPage();break;}
    if(!page)return 76;page->beforeLoad();const auto original=page->saveJson();QJsonArray checks;
    auto current=[&]{const auto list=page->saveJson()["cases"].toArray();return list.isEmpty()?QJsonObject{}:list[0].toObject();};
    auto click=[&](QString label){for(auto* b:page->findChildren<QPushButton*>())if(b->text()==label){b->click();app.processEvents(QEventLoop::AllEvents,10);return true;}return false;};
    auto record=[&](QString label,bool invoked){const auto c=current();const auto state=c["state"].toObject();
        // Section models store the upper profile, not a closed CAD polygon;
        // a flat rectangular specimen legitimately has two profile nodes.
        checks.append(QJsonObject{{"feature",label},{"passed",invoked&&state["nodes"].toArray().size()>=2&&state["materials"].toArray().size()>0},
            {"source_type",c["source_type"]},{"node_count",state["nodes"].toArray().size()},{"material_count",state["materials"].toArray().size()}});};
    record(dimension==3?"3D mesh section":"2D mesh section",click(dimension==3?QStringLiteral("当前三维网格"):QStringLiteral("当前二维网格")));
    if(dimension==3){
        // This is the visible closed-surface contract consumed by the solver
        // page from geometry actors. CAD construction itself is out of scope.
        vtkNew<vtkCubeSource> cube;cube->SetBounds(0,10,0,4,0,5);cube->Update();
        auto mapper=vtkSmartPointer<vtkPolyDataMapper>::New();mapper->SetInputData(cube->GetOutput());
        auto actor=vtkSmartPointer<vtkActor>::New();actor->SetMapper(mapper);
        visual->addProp("settings_geology_face",actor);page->beforeLoad();record("geometry actor section",click(QStringLiteral("当前几何模型"))&&current()["source_type"].toString()=="geometry");
    }
    const auto cases=original["cases"].toArray();const QString dat=cases.isEmpty()?QString():cases[0].toObject()["dat"].toString();
    QFile f(QDir(project).filePath("section-import.dat"));if(!f.open(QIODevice::WriteOnly))return 77;f.write(dat.toUtf8());f.close();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);QPointer<QFileDialog> dialog;int ticks=0;QTimer choose;
    QObject::connect(&choose,&QTimer::timeout,[&]{
        if(dialog){if(++ticks>10){if(auto* edit=dialog->findChild<QLineEdit*>("fileNameEdit"))edit->setText(f.fileName());
            if(dialog->selectedFiles().contains(f.fileName()))QMetaObject::invokeMethod(dialog,"done",Qt::DirectConnection,Q_ARG(int,int(QDialog::Accepted)));}return;}
        for(auto* w:QApplication::topLevelWidgets())if(auto* file=qobject_cast<QFileDialog*>(w);file&&file->isVisible()){dialog=file;dialog->setDirectory(project);dialog->selectFile(f.fileName());break;}
    });choose.start(20);const bool imported=click(QStringLiteral("导入已有断面"));choose.stop();record("DAT section import",imported&&current()["state"].toObject()["nodes"].toArray().size()==5);
    bool passed=true;for(const auto& c:checks)passed&=c.toObject()["passed"].toBool();
    QFile out(QDir(project).filePath("limit-section-sources-audit.json"));out.open(QIODevice::WriteOnly);out.write(QJsonDocument(QJsonObject{{"passed",passed},{"checks",checks}}).toJson());
    page->loadJson(original);page->beforeUnload();return passed?0:78;
}

inline int auditSolverPageActions(QApplication& app,QTreeWidget& tree,const QString& project)
{
    QJsonArray checks;QSet<QString> tested;
    for(QTreeWidgetItemIterator it(&tree);*it;++it){
        auto* n=dynamic_cast<ProjectNode*>(*it);auto* page=n?n->getPage():nullptr;if(!page)continue;
        const auto type=page->getPageType();const auto original=page->saveJson();page->beforeLoad();
        auto pair=[&](QString feature,QString addName,QString removeName,QString tableName,QString stateKey){
            const auto key=type+"|"+feature;if(tested.contains(key))return;
            auto* add=page->findChild<QPushButton*>(addName);auto* remove=page->findChild<QPushButton*>(removeName);
            if(!add||!remove||!add->isEnabled()||!add->isVisibleTo(page))return;
            const int before=page->saveJson()[stateKey].toArray().size();add->click();app.processEvents(QEventLoop::AllEvents,5);
            const int after=page->saveJson()[stateKey].toArray().size();
            auto* table=page->findChild<QTableWidget*>(tableName);if(table&&table->rowCount())table->setCurrentCell(table->rowCount()-1,0);
            remove->click();const int remaining=page->saveJson()[stateKey].toArray().size();
            checks.append(QJsonObject{{"page_type",type},{"feature",feature},{"passed",after==before+1&&remaining==before},
                {"before",before},{"after_add",after},{"after_remove",remaining}});tested.insert(key);page->loadJson(original);
        };
        if(type=="SlopeStabilityAnalysis")pair("strength reserve rows","addReserveRowBtn","removeReserveRowBtn","strengthReserveTable","strength_reserve");
        if(type=="DamDynamicAnalysis")pair("dynamic material mapping rows","btnAddMapping","btnRemoveMapping","dynamicMaterialTable","dynamic_material_table");
        if(type.startsWith("SeepageBoundary")){
            pair("water level curve points","btnAddWaterLevelPoint","btnRemoveWaterLevelPoint","tableWaterLevelCurve","water_level_curve");
            const auto key=type+"|reset curve";auto* reset=page->findChild<QPushButton*>("btnResetWaterLevelCurve");
            if(reset&&reset->isEnabled()&&reset->isVisibleTo(page)&&!tested.contains(key)){
                reset->click();const auto count=page->saveJson()["water_level_curve"].toArray().size();
                checks.append(QJsonObject{{"page_type",type},{"feature","reset curve"},{"passed",count==2}});tested.insert(key);page->loadJson(original);
            }
        }
        if(type=="FillStorageCycle")for(const auto& spec:QVector<QPair<QString,QString>>{{"btnEditWet","wet_table"},{"btnEditDrop","drop_table"}}){
            const auto key=type+"|"+spec.first;auto* button=page->findChild<QPushButton*>(spec.first);if(tested.contains(key)||!button||!button->isEnabled())continue;
            const int before=page->saveJson()[spec.second].toArray().size();button->click();
            checks.append(QJsonObject{{"page_type",type},{"feature",spec.second+" add row"},{"passed",page->saveJson()[spec.second].toArray().size()==before+1}});
            tested.insert(key);page->loadJson(original);
        }
        page->loadJson(original);page->beforeUnload();
    }
    bool passed=!checks.isEmpty();for(const auto& c:checks)passed&=c.toObject()["passed"].toBool();
    QFile out(QDir(project).filePath("solver-page-actions-audit.json"));out.open(QIODevice::WriteOnly);out.write(QJsonDocument(QJsonObject{{"checks",checks},{"passed",passed}}).toJson());
    return passed?0:79;
}

// Exercises actual loaded pages. These are binding/persistence checks only;
// independent native calculations and exported-file checks are reported apart.
inline int auditSolverSettingsPages(QApplication& app,QTreeWidget& tree,const QString& project)
{
    struct Page {QPointer<BasePage> page;QString kind,uuid,title;int depth;};
    QVector<Page> pages;QSet<QString> kinds;
    for(QTreeWidgetItemIterator it(&tree);*it;++it){
        auto* n=dynamic_cast<ProjectNode*>(*it);if(!n||!n->getPage())continue;
        auto* root=n;while(root->parent())root=dynamic_cast<ProjectNode*>(root->parent());
        if(!root||root->data(0,ProjectNode::RoleKind).toString()!="SolverRoot")continue;
        const auto kind=n->data(0,ProjectNode::RoleKind).toString();
        const auto identity=kind+"|"+n->getPage()->getPageType();
        if(kinds.contains(identity))continue;kinds.insert(identity);
        int depth=0;for(auto* p=n->parent();p;p=p->parent())++depth;
        BasePage* target=n->getPage();
        if(target->saveJson().isEmpty())for(auto* nested:target->findChildren<BasePage*>())if(!nested->saveJson().isEmpty()){target=nested;break;}
        pages.append({target,kind,n->getUuid(),n->text(0),depth});
    }
    std::stable_sort(pages.begin(),pages.end(),[](const Page& a,const Page& b){return a.depth>b.depth;});
    QJsonArray reports;
    int mutations=0,mismatches=0;
    for(const auto& entry:pages){
        auto page=entry.page;if(!page)continue;page->beforeLoad();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        const auto baseline=page->saveJson();
        QVector<QPointer<QWidget>> widgets;
        for(auto* w:page->findChildren<QWidget*>()){
            bool cellEditor=false;for(auto* p=w->parentWidget();p&&p!=page;p=p->parentWidget())if(qobject_cast<QTableWidget*>(p)){cellEditor=true;break;}
            if(cellEditor)continue;
            if(qobject_cast<QComboBox*>(w)||qobject_cast<QCheckBox*>(w)||qobject_cast<QRadioButton*>(w)
               ||qobject_cast<QSpinBox*>(w)||qobject_cast<QDoubleSpinBox*>(w)
               ||(qobject_cast<QLineEdit*>(w)&&w->objectName()!="qt_spinbox_lineedit")
               ||qobject_cast<QTableWidget*>(w)||(qobject_cast<QGroupBox*>(w)&&qobject_cast<QGroupBox*>(w)->isCheckable()))widgets.append(w);
        }
        QJsonArray controls;
        int ordinal=0;
        for(auto w:widgets){
            ++ordinal;if(!page||!w)continue;
            page->loadJson(baseline);app.processEvents(QEventLoop::AllEvents,5);if(!page||!w)continue;
            QStringList labels;
            if(auto* parent=w->parentWidget())for(auto* label:parent->findChildren<QLabel*>(QString(),Qt::FindDirectChildrenOnly))
                if(!label->text().isEmpty())labels.append(label->text().left(100));
            QJsonObject info{{"class",w->metaObject()->className()},{"object_name",w->objectName()},
                {"ordinal",ordinal},{"nearby_labels",labels.join(" / ").left(300)},
                {"enabled",w->isEnabled()},{"visible_in_page",w->isVisibleTo(page)},
                {"tooltip",w->toolTip().left(250)}};
            QJsonArray probes,options;
            auto probe=[&](const QString& value,auto change){
                if(!page||!w)return;
                page->loadJson(baseline);app.processEvents(QEventLoop::AllEvents,2);if(!page||!w)return;
                const bool enabled=w->isEnabled();const bool visible=w->isVisibleTo(page);change();app.processEvents(QEventLoop::AllEvents,2);if(!page)return;
                const auto saved=page->saveJson();page->loadJson(saved);const auto restored=page->saveJson();
                const auto delta=settingsChangedKeys(saved,restored);++mutations;if(!delta.isEmpty())++mismatches;
                probes.append(QJsonObject{{"value",value},{"enabled_before",enabled},{"visible_before",visible},
                    {"changed_keys",settingsChangedKeys(baseline,saved)},{"saved",saved},
                    {"roundtrip_delta",delta},{"restored",delta.isEmpty()?QJsonObject{}:restored}});
            };
            if(auto* combo=qobject_cast<QComboBox*>(w)){
                const int count=combo->count();
                for(int i=0;i<count;++i){
                    if(!w)break;const auto label=combo->itemText(i);const auto data=combo->itemData(i);
                    options.append(QJsonObject{{"index",i},{"label",label},{"data",QJsonValue::fromVariant(data)}});
                    probe(label,[&,i]{if(w&&i<combo->count())combo->setCurrentIndex(i);});
                }
            }else if(auto* group=qobject_cast<QGroupBox*>(w)){
                info["label"]=group->title();for(bool state:{false,true})probe(state?"true":"false",[&,state]{if(w)group->setChecked(state);});
            }else if(auto* check=qobject_cast<QAbstractButton*>(w)){
                info["label"]=check->text();for(bool state:{false,true})probe(state?"true":"false",[&,state]{if(w)check->setChecked(state);});
            }else if(auto* spin=qobject_cast<QSpinBox*>(w)){
                info["minimum"]=spin->minimum();info["maximum"]=spin->maximum();
                const int value=qBound(spin->minimum(),spin->value()==2?3:2,spin->maximum());probe(QString::number(value),[&]{if(w)spin->setValue(value);});
            }else if(auto* spin=qobject_cast<QDoubleSpinBox*>(w)){
                info["minimum"]=spin->minimum();info["maximum"]=spin->maximum();
                const double value=qBound(spin->minimum(),spin->value()==.25?.5:.25,spin->maximum());probe(QString::number(value),[&]{if(w)spin->setValue(value);});
            }else if(auto* edit=qobject_cast<QLineEdit*>(w)){
                info["read_only"]=edit->isReadOnly();info["original_text"]=edit->text();
                if(!edit->isReadOnly()&&!edit->text().contains('/')&&!edit->text().contains('\\')){
                    const QString value=qobject_cast<const QIntValidator*>(edit->validator())?"2":"0.25";
                    probe(value,[&]{if(w){edit->setText(value);QMetaObject::invokeMethod(edit,"editingFinished",Qt::DirectConnection);}});
                }
            }else if(auto* table=qobject_cast<QTableWidget*>(w)){
                info["rows"]=table->rowCount();info["columns"]=table->columnCount();
                for(int col=0;col<table->columnCount();++col){
                    if(!table->rowCount())break;
                    auto* item=table->item(0,col);
                    if((item&&(item->flags()&Qt::ItemIsEditable))||table->cellWidget(0,col)){
                        probe(QString("cell 0,%1").arg(col),[&,col]{if(w){
                            if(auto* cell=table->item(0,col);cell&&(cell->flags()&Qt::ItemIsEditable))cell->setText("2");
                            else if(auto* spin=qobject_cast<QDoubleSpinBox*>(table->cellWidget(0,col)))spin->setValue(.25);
                            else if(auto* spin=qobject_cast<QSpinBox*>(table->cellWidget(0,col)))spin->setValue(2);
                            else if(auto* combo=qobject_cast<QComboBox*>(table->cellWidget(0,col)))combo->setCurrentIndex(qMax(0,combo->count()-1));
                        }});
                    }
                }
            }
            info["options"]=options;info["probes"]=probes;controls.append(info);
        }
        if(page){page->loadJson(baseline);page->beforeUnload();}
        reports.append(QJsonObject{{"kind",entry.kind},{"page_type",page?page->getPageType():QString()},{"title",entry.title},{"uuid",entry.uuid},
            {"state",baseline},{"controls",controls}});
        QFile out(QDir(project).filePath("solver-settings-ui-audit.json"));if(!out.open(QIODevice::WriteOnly))return 60;
        out.write(QJsonDocument(QJsonObject{{"pages",reports},{"mutations",mutations},{"roundtrip_mismatches",mismatches},
            {"scope","actual Qt controls and persistence; not native numerical acceptance"}}).toJson());
    }
    std::cout<<"SOLVER_SETTINGS_AUDIT pages="<<reports.size()<<" mutations="<<mutations<<" roundtrip_mismatches="<<mismatches<<std::endl;
    return reports.isEmpty()?61:0;
}

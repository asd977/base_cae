#pragma once

#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkCell.h>
#include <vtkUnstructuredGrid.h>
#include <PickManager.h>

inline int auditSuspendedBoltPage(QApplication& app,QTreeWidget& tree,const QString& project,
                                  PhysicalFieldService* physical)
{
    for(QTreeWidgetItemIterator it(&tree);*it;++it){auto* node=dynamic_cast<ProjectNode*>(*it);
        if(!node||node->text(0)!=QStringLiteral("嵌入杆端点专用标记")||!node->getPage())continue;
        auto* page=node->getPage();page->loadJson({{"ux","1"},{"uy","1"},{"uz","1"}});page->beforeLoad();
        auto& picker=PickManager::instance();picker.clearSelection(page->getPageType(),node->getUuid(),PickMode::Node);
        const bool invoked=QMetaObject::invokeMethod(page,"onSetAllBarsSuspended",Qt::DirectConnection);
        app.processEvents(QEventLoop::AllEvents,10);const auto form=page->saveJson();
        const auto selected=picker.getIdList(page->getPageType(),node->getUuid(),PickMode::Node,GridKind::Line);
        QJsonArray ids;for(auto id:selected)ids.append(double(id));
        const bool passed=invoked&&form["ux"]=="-10000"&&form["uy"]=="-10000"&&form["uz"]=="-10000"&&
            QSet<vtkIdType>(selected.begin(),selected.end())==QSet<vtkIdType>{508,509}&&physical->saveProject()&&physical->generateIIIDFile();
        QFile output(QDir(project).filePath("suspended-button-audit.json"));output.open(QIODevice::WriteOnly);
        output.write(QJsonDocument(QJsonObject{{"passed",passed},{"node_ids",ids},{"saved_form",form},
            {"scope","Actual suspended-node button on a fixture with only nonshared bar endpoints; shared-node mixtures are not covered by this check"}}).toJson());
        page->beforeUnload();return passed?0:83;
    }
    return 82;
}

// Actual loaded mesh menu/page handlers; no direct insertion into mesh DAT.
inline int auditBoltWorkflow(QApplication& app,QTreeWidget& tree,const QString& project,
                             MeshModuleControllerService* mesh,MaterialManagerService* materials,
                             SolverService* solver)
{
    QFile input(QDir(project).filePath("bolt-workflow-definition.json"));if(!input.open(QIODevice::ReadOnly))return 80;
    const auto definition=QJsonDocument::fromJson(input.readAll()).object();QJsonArray checks;QSet<QString> pageIds;
    auto record=[&](QString name,bool passed,QJsonObject data=QJsonObject{}){data["feature"]=name;data["passed"]=passed;checks.append(data);};
    for(const auto& stepValue:definition["placements"].toArray()){
        const auto step=stepValue.toObject();QSet<QString> before;
        for(QTreeWidgetItemIterator it(&tree);*it;++it)if(auto* n=dynamic_cast<ProjectNode*>(*it);n&&n->data(0,ProjectNode::RoleKind)=="BarElementPlacement")before.insert(n->getUuid());
        EventManager::instance().sendEvent(PublicConstants::kActionPreprocessBarElements);app.processEvents(QEventLoop::AllEvents,10);
        ProjectNode* node=nullptr;for(QTreeWidgetItemIterator it(&tree);*it;++it)if(auto* n=dynamic_cast<ProjectNode*>(*it);n&&n->data(0,ProjectNode::RoleKind)=="BarElementPlacement"&&!before.contains(n->getUuid()))node=n;
        record("create placement page",node&&node->getPage());if(!node||!node->getPage())break;
        pageIds.insert(node->getUuid());auto* page=node->getPage();auto initial=step["state"].toObject();
        if(step.contains("picked_points")){initial["start"]=QJsonArray{0.,0.,0.};initial["end"]=QJsonArray{1.,1.,1.};initial["direction"]=QJsonArray{0.,0.,1.};}
        page->loadJson(initial);page->beforeLoad();
        if(step.contains("picked_points")){
            const auto picks=step["picked_points"].toArray();
            for(int i=0;i<picks.size();++i){
                const auto pick=picks[i].toObject();const auto xyz=pick["xyz"].toArray();
                QList<QPushButton*> buttons;for(auto* b:page->findChildren<QPushButton*>())if(b->text()==QStringLiteral("从模型选择"))buttons.append(b);
                QPushButton* button=nullptr;
                if(pick["target"].toString()=="direction"){
                    for(auto* b:page->findChildren<QPushButton*>())if(b->text()==QStringLiteral("从模型选择方向"))button=b;
                }
                if(pick["target"].toString()!="direction"&&buttons.size()>=2)button=buttons[pick["target"].toString()=="start"?0:1];
                record("coordinate pick button exists",button!=nullptr);if(!button)continue;
                button->click();
                PickManager::instance().nodePicked(page->getPageType(),node->getUuid(),GridKind::Solid,0,1,xyz[0].toDouble(),xyz[1].toDouble(),xyz[2].toDouble(),{});
                app.processEvents(QEventLoop::AllEvents,10);
            }
            const auto form=page->saveJson();const auto expected=step["state"].toObject();
            record("node pick fills form coordinates",form["start"]==expected["start"]&&(expected["definition_mode"].toInt()==0?form["direction"]==expected["direction"]:form["end"]==expected["end"]),{{"saved_form",form}});
        }
        if(step.contains("surface_face")){
            for(auto* b:page->findChildren<QCheckBox*>())if(b->text()==QStringLiteral("启用点选"))b->setChecked(true);
            const auto face=step["surface_face"].toArray();auto& picker=PickManager::instance();const auto key=picker.packFaceKey(face[0].toInt(),face[1].toInt());
            picker.setSelectedFaceKeys(page->getPageType(),node->getUuid(),GridKind::Solid,{key},true);
            picker.facePicked(page->getPageType(),node->getUuid(),GridKind::Solid,key,true);app.processEvents(QEventLoop::AllEvents,20);
            record("surface selection reaches page",!picker.getIdList(page->getPageType(),node->getUuid(),PickMode::Face,GridKind::Solid).isEmpty());
        }
        const auto grid=mesh->getVtkUnstructuredGrid();const auto oldCells=grid?grid->GetNumberOfCells():0;
        const int oldRecords=mesh->barElementRecords().size();const bool invoked=QMetaObject::invokeMethod(page,"createBars",Qt::DirectConnection);
        app.processEvents(QEventLoop::AllEvents,20);const auto records=mesh->barElementRecords();const int expected=step["expected_bars"].toInt(1);
        record("create bars via placement handler",invoked&&records.size()==oldRecords+1&&mesh->getVtkUnstructuredGrid()->GetNumberOfCells()==oldCells+expected,
            {{"expected_bars",expected},{"new_records",records.size()-oldRecords},{"cell_delta",double(mesh->getVtkUnstructuredGrid()->GetNumberOfCells()-oldCells)},{"saved_form",page->saveJson()}});
        if(records.size()>oldRecords){const auto added=records.last();
            QJsonArray segments;auto currentGrid=mesh->getVtkUnstructuredGrid();
            for(vtkIdType cellId=oldCells;cellId<currentGrid->GetNumberOfCells();++cellId){auto* cell=currentGrid->GetCell(cellId);if(cell->GetNumberOfPoints()!=2)continue;QJsonArray ends;
                for(int e=0;e<2;++e){double xyz[3];currentGrid->GetPoint(cell->GetPointId(e),xyz);ends.append(QJsonArray{xyz[0],xyz[1],xyz[2]});}segments.append(ends);}
            record("created segment coordinates",segments.size()==expected,{{"segments",segments}});
            record("installation stage and material",added.installationLayer==step["state"].toObject()["installation_layer"].toInt(-1)&&added.matype>=3,
                {{"layer",added.installationLayer},{"matype",added.matype},{"record_cells",added.cellCount}});
            if(step["remove"].toBool()){
                const bool removed=QMetaObject::invokeMethod(page,"removeSelectedRecord",Qt::DirectConnection);app.processEvents(QEventLoop::AllEvents,10);
                record("remove selected placement record",removed&&mesh->barElementRecords().size()==oldRecords&&mesh->getVtkUnstructuredGrid()->GetNumberOfCells()==oldCells);
            }
        }
        page->beforeUnload();
    }
    QSet<int> barMatypes;QJsonArray originalRecords;
    for(const auto& r:mesh->barElementRecords()){barMatypes.insert(r.matype);originalRecords.append(QJsonObject{{"id",r.id},{"matype",r.matype},{"layer",r.installationLayer},{"cells",r.cellCount},{"uuid",r.placementUuid}});}
    for(int matype:barMatypes){
        QSet<QString> before;for(const auto& entry:materials->assignableMaterialEntries())before.insert(entry.first);
        materials->addMaterialFromMenu("huangjinping_bar_element");QString newEntry;
        for(const auto& entry:materials->assignableMaterialEntries())if(!before.contains(entry.first))newEntry=entry.first;
        QString diagnostic;record("assign real bar material",!newEntry.isEmpty()&&materials->assignMatypesToMaterial(newEntry,{matype},&diagnostic),{{"matype",matype},{"diagnostic",diagnostic}});
    }
    record("save project after placements",mesh->saveProject()&&materials->saveProject()&&solver->saveProject());
    const auto count=mesh->getVtkUnstructuredGrid()->GetNumberOfCells();const auto recordCount=mesh->barElementRecords().size();
    const bool loaded=mesh->loadProject()&&materials->loadProject()&&solver->loadProject();
    record("reload bar geometry and records",loaded&&mesh->getVtkUnstructuredGrid()->GetNumberOfCells()==count&&mesh->barElementRecords().size()==recordCount);
    QJsonArray restoredRecords;for(const auto& r:mesh->barElementRecords())restoredRecords.append(QJsonObject{{"id",r.id},{"matype",r.matype},{"layer",r.installationLayer},{"cells",r.cellCount},{"uuid",r.placementUuid}});
    record("reload preserves installation/material/ownership",originalRecords==restoredRecords);
    bool passed=!checks.isEmpty();for(const auto& c:checks)passed&=c.toObject()["passed"].toBool();
    QFile out(QDir(project).filePath("bolt-workflow-audit.json"));out.open(QIODevice::WriteOnly);out.write(QJsonDocument(QJsonObject{{"passed",passed},{"checks",checks},{"records",restoredRecords},
        {"scope","Real Qt menu/form creation, record removal, material assignment and project reload; no mouse ray-casting simulation"}}).toJson());return passed?0:81;
}

"""Create bolts through loaded pages, then use saved projects for staged native runs."""
import argparse
import copy
import math
import os
from pathlib import Path
import subprocess
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--archive',type=Path,required=True);ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--driver',type=Path,required=True);ap.add_argument('--cases',nargs='*');a=ap.parse_args();a.output.mkdir(parents=True,exist_ok=False);driver=a.driver.resolve()
    env=os.environ.copy();env['PATH']='C:/Qt/6.7.3/msvc2022_64/bin;'+env['PATH'];coverage={'projects':[],'scope':'User bolt-creation form, material assignment, save/reload and staged excavation; block stability excluded'};rows=[]
    def placement(start,end,stage=1,**kw):
        return dict(state=dict(placement_mode=0,definition_mode=1,start=start,end=end,length=math.dist(start,end),direction=[end[i]-start[i]for i in range(3)],installation_layer=-stage,array_mode=0,array_count=1,array_spacing=1.,array_axis=1,**kw),expected_bars=1)
    one=placement([4.,0.,0.],[8.,2.,2.]);direction=copy.deepcopy(one);direction['state']['definition_mode']=0
    array=placement([4.,0.,0.],[8.,2.,2.],2);array['state'].update(array_mode=1,array_count=3);array['expected_bars']=3
    sharedArray=copy.deepcopy(array);sharedArray['state'].update(array_count=2,array_spacing=2.);sharedArray['expected_bars']=2
    left=placement([-8.,0.,2.],[-4.,2.,2.],2);removed=placement([-8.,2.,-2.],[-4.,2.,-2.],1);removed['remove']=True
    definitions=[('B1','two point stage1',[one]),('B2','head length direction',[direction]),('B3','array stage2',[array]),('B4','two materials stages and delete',[one,left,removed]),('B5','three excavation stages install3',[placement([4.,0.,0.],[8.,2.,2.],3)]),('B6','three excavation stages install1',[one]),('B7','three excavation stages install2',[placement([4.,0.,0.],[8.,2.,2.],2)]),('B8','single nonshared endpoints',[placement([4.,1.,0.],[8.,3.,2.],2)]),('B9','array shared endpoints',[sharedArray])]
    for identifier,label,steps in definitions:
        if a.cases and identifier not in a.cases:continue
        target=a.output/identifier;s=copy_project(a.archive/'ss28/native/CA',target,['CT31']);node=clone(s['items'][0],identifier);s['items']=[node]
        support=child(node,'CaveSupportComputation');support['state']['cases'][0]['if_j1toa']='1'
        support['state']['reinforcement_field']={'mode':1,'formula':1,'actual_stiffness':1.05,'indraratna_stiffness_correction':1.0}
        if identifier in ['B5','B6','B7']:
            bodies=[c for c in support['children']if c['type']=='CaveExcavationBody'];third=clone(bodies[-1],'第3级开挖')
            bodies[-1]['state'].update(selected_groups=[5],selected_domains=[{'category':'MATYPE','dim':3,'id':5}]);third['state'].update(excavation_layer=-3,selected_groups=[7],selected_domains=[{'category':'MATYPE','dim':3,'id':7}]);support['children'].append(third)
            support['state'].update(iexca_max=3,excavation_days=['0','1','2']);support['state']['cases'][0]['iexca_end']='-3'
        write(target/'工程数据/solver.json',s);write(target/'bolt-workflow-definition.json',{'label':label,'placements':steps})
        log=target/'placement-driver.log'
        with log.open('wb')as out:run=subprocess.run([str(driver),str(target),node['uuid'],'cpu','audit-bolt-workflow'],cwd=driver.parent,env=env,stdout=out,stderr=subprocess.STDOUT,timeout=90,creationflags=subprocess.CREATE_NO_WINDOW)
        report=read(target/'bolt-workflow-audit.json')if(target/'bolt-workflow-audit.json').exists()else{'passed':False}
        rows.append(dict(id=identifier,returncode=run.returncode,**report));write(a.output/'creation-results.json',{'cases':rows});print(identifier,'UI',report['passed'],flush=True)
        coverage['projects'].append(dict(directory=identifier,cases=[dict(id=identifier,title=identifier,analysis_uuid=node['uuid'],features=[label,'real loaded placement handler','staged excavation'],depends_on=[],timeout_seconds=90 if identifier in ['B5','B6','B7'] else 30)]))
    write(a.output/'coverage.json',coverage)


if __name__=='__main__':main()

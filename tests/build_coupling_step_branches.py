"""Prepare a real transient history with intermediate results and filling-only continuation."""
import argparse
import copy
from pathlib import Path
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--settings-suite',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);a=ap.parse_args()
    a.output.mkdir(parents=True,exist_ok=False);data=a.output/'D';s=copy_project(a.settings_suite/'DA',data,['DS3','DW1']);templates=s['items'];s['items']=[];record={'directory':'D','cases':[]};coverage={'projects':[record]}
    seep=clone(next(n for n in templates if n['type']=='SeepageAnalysis'),'TS1－含中间时刻的瞬态渗流');seep['state'].update(dt=.02,tsta=0.,tend=4.)
    for c in seep['children']:
        if c['type']in ['SeepageBoundaryUpstreamWater','SeepageBoundaryDownstreamWater']:
            h=3.;c['state'].update(water_level=h,water_level_curve=[{'time':0.,'head':h},{'time':4.,'head':3.2 if 'Upstream'in c['type']else h}])
    n=clone(next(n for n in templates if n['type']=='DamAnalysis'),'FILLONLY－先填筑后仅蓄水')
    fill=child(n,'FillStorageCycle')['state'];first=copy.deepcopy(fill['circle_table'][0]);first[3:6]=['0','0','0'];first[6:10]=['1','0','0','0'];second=copy.deepcopy(first);second[3:6]=['0','3','0'];second[6:10]=['0','0','1','0'];fill['circle_table']=[first,second]
    s['items']=[seep,n]
    for node,identifier in [(seep,'TS1'),(n,'FILLONLY')]:record['cases'].append(dict(id=identifier,title=node['title'],analysis_uuid=node['uuid'],features=[node['title']],depends_on=[],timeout_seconds=25))
    record['cases'][-1]['expected_rejection']='要求各阶段的填筑/流变/蓄水开关组合保持一致'
    extend_targets(a.settings_suite,s,record,seep)
    write(data/'工程数据/solver.json',s);write(a.output/'coverage.json',coverage);print('Prepared real transient history and fill-only continuation')


def extend_targets(source,s,record,seep):
    template=next(n for n in read(source/'DA/工程数据/solver.json')['items']if n['title'].startswith('DC2－'))
    for identifier,step in [('CSTEP_FINAL','final'),('CSTEP_BAD','1')]:
        if any(c['id']==identifier for c in record['cases']):continue
        node=clone(template,identifier+'－瞬态耦合时刻'+step);fill=child(node,'FillStorageCycle')['state'];fill.update(seepage_source_uuid=seep['uuid'],seepage_source_name=seep['title'],seepage_result_type='transient',seepage_transient_step=step)
        s['items'].append(node);case=dict(id=identifier,title=node['title'],analysis_uuid=node['uuid'],features=['瞬态全场时刻关联'+step],depends_on=['TS1'],timeout_seconds=25)
        if identifier=='CSTEP_BAD':case['expected_rejection']='非稳态计算时刻'
        record['cases'].append(case)


if __name__=='__main__':main()

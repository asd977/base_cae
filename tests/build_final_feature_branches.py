"""Free-surface/drain transient combinations, later lining installation and output selection."""
import argparse
import copy
from pathlib import Path
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--settings-suite',type=Path,required=True)
    ap.add_argument('--previous-suite',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);a=ap.parse_args()
    a.output.mkdir(parents=True,exist_ok=False);coverage={'projects':[],'scope':'remaining reachable physical/sequence branches; mesh, GPU and equation-method variants excluded'}
    def project(code,source,prefix):
        target=a.output/code;s=copy_project(source,target,[prefix]);n=s['items'][0];s['items']=[];r={'directory':code,'cases':[]};coverage['projects'].append(r);return target,s,n,r
    def add(b,code,label,change=lambda n:None,geo=False):
        target,s,t,r=b;n=clone(t,code+'－'+label);change(n);s['items'].append(n);r['cases'].append(dict(id=code,title=n['title'],analysis_uuid=n['uuid'],features=[label],depends_on=[],timeout_seconds=20,**({'initial_geostress':True}if geo else {})));write(target/'工程数据/solver.json',s)
    source=a.previous_suite/'渗流_二维边界对照';b=project('H',source,'H05');drain=child(next(n for n in read(source/'工程数据/solver.json')['items']if n['title'].startswith('H04')),'SeepageBoundaryDrainWell')
    for natural,well,compute in [(1,0,2),(1,0,3),(0,1,2),(0,1,3),(1,1,1),(1,1,2),(1,1,3)]:
        def hydraulic(n,natural=natural,well=well,compute=compute):
            n['state'].update(natural_free_surface=bool(natural),drain_well=bool(well),compute_type=compute,dt=.02,tsta=0.,tend=.2,itag_free=0)
            if well:child(n,'SeepageBoundaryDrainWell')['state']=copy.deepcopy(drain['state'])
            for c in n['children']:
                if c['type']in ['SeepageBoundaryUpstreamWater','SeepageBoundaryDownstreamWater']:
                    h=c['state'].get('water_level',0.);c['state']['water_level_curve']=[{'time':0.,'head':h},{'time':.2,'head':h}]
        add(b,'H'+str(natural)+str(well)+str(compute),f'天然面{natural}排水{well}模式{compute}',hydraulic)
    b=project('C',a.previous_suite/'洞室_边界专项回归','B04')
    def crane(n):
        support=child(n,'CaveSupportComputation');bodies=[c for c in support['children']if c['type']=='CaveExcavationBody'];third=clone(bodies[-1],'第3级开挖')
        bodies[-1]['state'].update(selected_groups=[5],selected_domains=[{'category':'MATYPE','dim':3,'id':5}]);third['state'].update(excavation_layer=-3,selected_groups=[7],selected_domains=[{'category':'MATYPE','dim':3,'id':7}]);support['children'].append(third)
        support['state'].update(iexca_max=3,excavation_days=['0','1','2'],crane_beam_enabled=True,crane_beam_install_stage=3,line_10='-3')
        for c in support['state']['cases']:c['iexca_end']='-3'
    add(b,'CL3','三开挖级第三级安装吊车梁',crane,True)
    b=project('S',a.settings_suite/'SL','SR3')
    add(b,'SO0','关闭指定储备系数的结果输出',lambda n:n['state'].update(strength_reserve=[{'factor':'1','ifpr':'1'},{'factor':'1.05','ifpr':'0'}]))
    write(a.output/'coverage.json',coverage);print('Prepared',sum(len(p['cases'])for p in coverage['projects']),'final feature cases')


if __name__=='__main__':main()

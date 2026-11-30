"""Small native cases for the solver-settings branches, independent of UI probes."""
import argparse
import copy
import uuid
from pathlib import Path
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child,walk


HEX_FACES=[[0,4,7,3],[1,2,6,5],[0,1,5,4],[3,7,6,2],[0,3,2,1],[4,5,6,7]]


def mesh_boundaries(data):
    lines=(data/'mesh_snapshot.iiin.dat').read_text('ascii').splitlines()
    header=list(map(int,lines[0].split()));count,dim,width=header[0],header[1],header[3]
    points=[list(map(float,row.split()[:dim])) for row in lines[2:count+2]]
    limits=[(min(p[a] for p in points),max(p[a] for p in points)) for a in range(dim)]
    faces={f'{a}{s}':[] for a in range(dim) for s in range(2)}
    for ci,line in enumerate(lines[count+2:]):
        row=list(map(int,line.split()));ns=row[1:width+1]
        slots=HEX_FACES if dim==3 else [[0,1],[1,2],[2,3],[3,0]]
        for fi,slot in enumerate(slots):
            xyz=[points[ns[i]-1] for i in slot]
            for a in range(dim):
                for side in range(2):
                    if all(abs(p[a]-limits[a][side])<1e-8 for p in xyz):faces[f'{a}{side}'].append(ci*16+fi)
    nodes={f'{a}{s}':[i for i,p in enumerate(points) if abs(p[a]-limits[a][s])<1e-8]
           for a in range(dim) for s in range(2)}
    return faces,nodes,points


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--previous-suite',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True);args=ap.parse_args()
    root=args.output;root.mkdir(parents=True,exist_ok=False);base=args.previous_suite
    coverage={'projects':[],'scope':'all solver-setting branches, independent native evidence','solver_source_modified':False}
    def project(name,seed):
        target=root/name;solver=copy_project(seed,target);solver['items']=[]
        record={'directory':name,'cases':[]};coverage['projects'].append(record)
        return target,solver,record
    def add(bundle,template,identifier,label,change=lambda n:None,features=None,dependencies=None,phase=None):
        target,solver,record=bundle;n=clone(template,identifier+'－'+label);change(n)
        for p in walk(n):
            values=p.get('state',{}).get('base_values')
            if values:values[0]=str(target/'工程数据/计算输入')+'/'
        solver['items'].append(n);case={'id':identifier,'title':n['title'],'analysis_uuid':n['uuid'],
            'features':features or [label],'depends_on':dependencies or [],'timeout_seconds':15}
        if phase:case['initial_geostress']=True
        record['cases'].append(case);return n
    dam_seed=base/'坝_多工况回归';dam_nodes=read(dam_seed/'工程数据/solver.json')['items']
    static=next(n for n in dam_nodes if n['title'].startswith('D06'))
    modal=next(n for n in dam_nodes if n['title'].startswith('D12'))
    da=project('DA',dam_seed);faces,nodes,points=mesh_boundaries(da[0]/'工程数据')
    mat=read(da[0]/'工程数据/material.json')
    for model in mat['models']:
        for entry in model['entries']:
            if 3 in entry.get('applied_matypes',[]):entry['properties']['弹性模量（GPa）']='0.5'
    elastic=next(m for m in mat['models'] if m['key']=='linear_elastic')
    wet_entry=copy.deepcopy(elastic['entries'][-1]);wet_entry.update(id='{'+str(uuid.uuid4())+'}',name='浸润后弹性材料',
        applied_matypes=[],transition_only=True,transition_matype=5);wet_entry['properties']['弹性模量（GPa）']='0.7'
    elastic['entries'].append(wet_entry);mat['added_entry_ids'].append(wet_entry['id'])
    dyn=next(m for m in mat['models'] if m['key']=='dam_dynamic');entry={'id':'{'+str(uuid.uuid4())+'}',
        'name':'测试动力本构','applied_matypes':[],'transition_only':True,'transition_matype':6,'properties':{}}
    dyn['entries'].append(entry);mat['added_entry_ids'].append(entry['id'])
    write(da[0]/'工程数据/material.json',mat)
    # Real hydraulic boundary and freezing selections, all on this same mesh.
    def water(n):
        fill=child(n,'FillStorageCycle')['state'];fill['circle_table']=[['2','3','0','0','3','0','1','0','1','0','NONE','NONE']]
        fill['values']['IFIIWL_FACE']='1'
        for c in n['children']:
            if c['type'] in ['StressBoundaryDamUpstream','StressBoundaryDamBase']:
                c['state'].update(pick_mode='face',face_solid=faces['00'] if c['type']=='StressBoundaryDamUpstream' else faces['20'],face_line=[])
    seep_seed=base/'渗流_二维边界对照';seep_nodes=read(seep_seed/'工程数据/solver.json')['items']
    seep_template=next(n for n in seep_nodes if n['title'].startswith('H01'))
    def seep_dam(n,compute):
        n['state'].update(compute_type=compute,dt=.02,tsta=0,tend=.2,natural_free_surface=False,drain_well=False,
                          upstream_water_level=3.,downstream_water_level=3.)
        for c in n['children']:
            if c['type'] in ['SeepageBoundaryUpstreamWater','SeepageBoundaryDownstreamWater']:
                c['state'].update(picked_solid=nodes['00'] if 'Upstream' in c['type'] else nodes['01'],picked_line=[],
                    boundary_condition_type='head',water_level=3.,head=3.,water_level_curve=[{'time':0,'head':3},{'time':.2,'head':3.2 if compute>1 and 'Upstream' in c['type'] else 3}])
            else:c['state'].update(picked_solid=[],picked_line=[])
    steady=add(da,seep_template,'DS1','同网格稳态渗流',lambda n:seep_dam(n,1))
    transient=add(da,seep_template,'DS3','同网格组合渗流',lambda n:seep_dam(n,3))
    add(da,static,'DW1','蓄水面压力',water)
    def wet(n):
        water(n);s=child(n,'FillStorageCycle')['state'];s['values']['IFWET']='1';s['wet_table']=[['4','5']]
    add(da,static,'DW2','浸润材料转换',wet)
    def drop(n):
        water(n);s=child(n,'FillStorageCycle')['state'];s['values']['IFDROP']='1';s['drop_table']=[['3','2']]
    add(da,static,'DW3','水位骤降',drop)
    def creep(n,fill):
        water(n);n['state']['base_values'][20]='.02';row=child(n,'FillStorageCycle')['state']['circle_table'][0];row[5 if fill else 2]='0.1';row[9 if fill else 7]='1'
    add(da,static,'DW4','填筑期流变',lambda n:creep(n,False))
    add(da,static,'DW5','蓄水期流变',lambda n:creep(n,True))
    def ice(n):
        water(n)
        n['state'].update(ice_deformation_enabled=True,freeze_thaw_enabled=True);n['state']['base_values'][36]='.001'
        child(n,'DamIceRegion')['state'].update(picked_solid=[i for i,p in enumerate(points) if p[2]>3],picked_line=[])
    add(da,static,'DW6','结冰变形',ice)
    for code,source,result_type in [('DC1',steady,'steady'),('DC2',transient,'transient')]:
        def coupled(n,source=source,result_type=result_type):
            water(n);s=child(n,'FillStorageCycle')['state'];s.update(seepage_source_uuid=source['uuid'],seepage_source_name=source['title'],
                seepage_result_type=result_type,seepage_transient_step='final');s['values']['IFIIWL_BODY']='2'
        add(da,static,code,'关联'+result_type+'渗流',coupled,dependencies=['DS1' if result_type=='steady' else 'DS3'])
    for value in [1,2,3,4]:
        add(da,static,'DI'+str(value),'迭代方法'+str(value),lambda n,v=value:n['state']['base_values'].__setitem__(19,f'{v} 100'))
        add(da,static,'DP'+str(value),'平均应力方式'+str(value),lambda n,v=value:n['state'].update(pgen_value=str(v),axis_values=['1',str(v)]))
    for value in [1,2,3]:
        add(da,static,'DT'+str(value),'坝型'+str(value),lambda n,v=value:n['state']['base_values'].__setitem__(9,str(v)))
        add(da,static,'AX'+str(value),'上游坐标轴'+str(value),lambda n,v=value:(water(n),n['state'].update(upstream_axis_value=str(v))))
    for order in [1,5]:
        add(da,modal,'DM'+str(order),'模态阶数'+str(order),lambda n,v=order:child(n,'DamDynamicAnalysis')['state'].update(modal_order=v))
    def dynamic(n,settle=False,mapping=False,rayleigh=False,quiet=False):
        n['state']['base_values'][18]='3';s=child(n,'DamDynamicAnalysis')['state']
        s.update(modal_order=3);s['values'].update(IFMODE='1',IFWAVE='1',IFSETT='1' if settle else '0',DT='.02',TSTA='0',TEND='.2')
        if mapping:s['dynamic_material_table']=[['4','6']]
        if rayleigh:n['state']['base_values'][15:18]=['1','.02','.001']
        if quiet:
            selection={'pick_mode':'face','face_solid':faces['00']+faces['01']+faces['10']+faces['11']+faces['20'],'face_line':[],'edge_solid':[],'edge_line':[]}
            n['state'].update(quiet_boundary_enabled=True,quiet_boundary_selection=selection)
            child(n,'QuietBoundary')['state']['selection']=selection
    for code,label,kwargs in [('DY1','静动联合',{}),('DY2','永久沉降',{'settle':True}),('DY3','静动材料转换',{'mapping':True}),
                              ('DY4','瑞雷阻尼',{'rayleigh':True}),('DY5','粘弹边界',{'quiet':True})]:
        add(da,modal,code,label,lambda n,k=kwargs:dynamic(n,**k))
    # Each strength/iteration branch is tested with an otherwise unchanged small box.
    sl_seed=base/'边坡_多工况回归';sl_nodes=read(sl_seed/'工程数据/solver.json')['items'];sl=project('SL',sl_seed)
    baseline=next(n for n in sl_nodes if n['title'].startswith('S01'))
    for value in range(5):
        add(sl,baseline,'SR'+str(value),'强度控制'+str(value),lambda n,v=value:(n['state']['base_values'].__setitem__(2,str(v)),
            n['state'].update(strength_reserve=[{'factor':'1','ifpr':'1'},{'factor':'1.05','ifpr':'1'}])))
    for value in [0,1,2,3]:
        add(sl,baseline,'SI'+str(value),'边坡迭代'+str(value),lambda n,v=value:n['state']['base_values'].__setitem__(4,str(v)))
    # Flux boundaries and natural-head correction variants on the existing Darcy box.
    se=project('SE',seep_seed)
    for side in ['Upstream','Downstream']:
        def flux(n,side=side):
            c=child(n,'SeepageBoundary'+side+'Water')['state'];c.update(boundary_condition_type='flux',flux=2e-6)
            n['state']['upstream_flux' if side=='Upstream' else 'downstream_flux']=2e-6
        add(se,seep_template,'F'+('U' if side=='Upstream' else 'D')+'1',side+'通量',flux)
    natural=next(n for n in seep_nodes if n['title'].startswith('H05'))
    for correction in [0,1,2]:
        add(se,natural,'NC'+str(correction),'天然水头修正'+str(correction),lambda n,v=correction:child(n,'SeepageBoundaryNaturalSeepage')['state'].update(natural_correction=v))
    for inherited in [0,1]:
        add(se,natural,'NH'+str(inherited),'继承天然水头'+str(inherited),lambda n,v=inherited:n['state'].update(itag_free=v))
    # All four excavation task switches, both unloading algorithms and age switch.
    ca_seed=base/'洞室_边界专项回归';ca_nodes=read(ca_seed/'工程数据/solver.json')['items'];ca=project('CA',ca_seed)
    cave=next(n for n in ca_nodes if n['title'].startswith('B01'))
    for index,key in enumerate(['if_eall','if_jall','if_e1toa','if_j1toa'],1):
        for method in [1,2]:
            def tasks(n,key=key,method=method):
                s=child(n,'CaveSupportComputation')['state'];c=s['cases'][0]
                for k in ['if_eall','if_jall','if_e1toa','if_j1toa']:c[k]='1' if k==key else '0'
                s['line_23']=str(method)
                if 'j' in key:s['reinforcement_field']={'mode':2,'bar_length':9,'bar_delta_c_mpa':.3,'cable_length':30,'cable_delta_c_mpa':.5,'concept_stiffness':1.05}
            add(ca,cave,f'CT{index}{method}',key+'卸载'+str(method),tasks)
    add(ca,cave,'CD1','施工时间开关',lambda n:child(n,'CaveSupportComputation')['state']['cases'][0].update(iday_case='1'))
    # Same mesh and valid geostress boundaries exercise the slope excavation entry.
    sx=project('SX',ca_seed)
    for reinforced in [0,1]:
        def slope_excavation(n,reinf=reinforced):
            n['children']=[clone(child(cave,'GeoStressRegressionAnalysis'),'初始地应力')]
            n['state']['excavation']={'enabled':True,'support':reinf,'stages':[
                {'excavation_layer':-i,'selected_group_category':'MATYPE','selected_group_dim':3,'selected_groups':[mat],
                 'selected_domains':[{'category':'MATYPE','dim':3,'id':mat}]} for i,mat in [(1,4),(2,7)]],
                'reinforcement':{'mode':2,'bar_length':9,'bar_delta_c_mpa':.3,'cable_length':30,'cable_delta_c_mpa':.5,'concept_stiffness':1.05}}
        add(sx,baseline,'SX'+str(reinforced),'边坡分级开挖'+str(reinforced),slope_excavation,phase='geostress')
    for target,solver,record in [da,sl,se,ca,sx]:
        write(target/'工程数据/solver.json',solver)
    write(root/'coverage.json',coverage)
    print({'projects':len(coverage['projects']),'cases':sum(len(p['cases']) for p in coverage['projects'])})


if __name__=='__main__':main()

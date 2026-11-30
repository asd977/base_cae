"""Complete valid transition, dam zoning, groundwater and bar settings fixtures."""
import argparse
import copy
from pathlib import Path
import uuid
from audit_solver_settings import copy_project
from build_solver_settings_cases import mesh_boundaries
from build_geotechnical_regression import read,write,clone,child,walk


def uid():return '{'+str(uuid.uuid4())+'}'


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('suite',type=Path)
    ap.add_argument('--previous-suite',type=Path,required=True);a=ap.parse_args();root=a.suite;base=a.previous_suite
    coverage=read(root/'coverage.json')
    if any(p['directory']=='PF' for p in coverage['projects']):raise RuntimeError('already extended')
    da=root/'DA/工程数据';mat=read(da/'material.json');elastic=next(m for m in mat['models'] if m['key']=='linear_elastic')
    if not any(e.get('transition_matype')==5 for e in elastic['entries']):
        wet=copy.deepcopy(elastic['entries'][-1]);wet.update(id=uid(),name='浸润后弹性材料',applied_matypes=[],transition_only=True,transition_matype=5)
        wet['properties']['弹性模量（GPa）']='0.7';elastic['entries'].append(wet);mat['added_entry_ids'].append(wet['id'])
    dynamic=next(m for m in mat['models'] if m['key']=='dam_dynamic')
    if not any(e.get('transition_matype')==6 for e in dynamic['entries']):
        entry={'id':uid(),'name':'动力本构','properties':{},'applied_matypes':[],'transition_only':True,'transition_matype':6}
        dynamic['entries'].append(entry);mat['added_entry_ids'].append(entry['id'])
    write(da/'material.json',mat)
    settings=read(da/'solver.json');by_id={n['title'].split('－')[0]:n for n in settings['items']}
    child(by_id['DW2'],'FillStorageCycle')['state']['wet_table']=[['4','5']]
    for k in ['DW4','DW5']:by_id[k]['state']['base_values'][20]='.02'
    child(by_id['DW6'],'FillStorageCycle')['state'].update(copy.deepcopy(child(by_id['DW1'],'FillStorageCycle')['state']))
    for c in by_id['DW6']['children']:
        if c['type'] in ['StressBoundaryDamUpstream','StressBoundaryDamBase']:c['state']=copy.deepcopy(child(by_id['DW1'],c['type'])['state'])
    child(by_id['DY3'],'DamDynamicAnalysis')['state']['dynamic_material_table']=[['4','6']]
    write(da/'solver.json',settings)
    for p in coverage['projects']:
        for case in p['cases']:
            if case['id'] in ['DT1','DT2','DT3']:
                case['expected_rejection']='指定混凝土面板' if case['id']=='DT1' else '指定防渗心墙'
    def new_project(name,seed):
        path=root/name;s=copy_project(seed,path);s['items']=[];rec={'directory':name,'cases':[]};coverage['projects'].append(rec)
        return path,s,rec
    def add(bundle,template,identifier,label,change=lambda n:None,dependencies=None):
        path,s,rec=bundle;n=clone(template,identifier+'－'+label);change(n)
        for c in walk(n):
            vals=c.get('state',{}).get('base_values')
            if vals:vals[0]=str(path/'工程数据/计算输入')+'/'
        s['items'].append(n);rec['cases'].append({'id':identifier,'title':n['title'],'analysis_uuid':n['uuid'],
            'features':[label],'depends_on':dependencies or [],'timeout_seconds':15});return n
    pf=new_project('PF',root/'DA');data=pf[0]/'工程数据';lines=(data/'mesh_snapshot.iiin.dat').read_text('ascii').splitlines()
    count=int(lines[0].split()[0]);pts=[list(map(float,r.split()[:3])) for r in lines[2:count+2]];groups={3:[],4:[],7:[]}
    for i,line in enumerate(lines[count+2:]):
        row=line.split();ns=list(map(int,row[1:9]));material=int(row[10])
        if material==4 and sum(pts[j-1][0] for j in ns)/8>5:material=7;row[10]='7'
        groups[material].append(str(i));lines[count+2+i]=' '.join(row)
    for name in ['mesh_snapshot.iiin.dat','计算输入/IIIN.DAT']:(data/name).write_text('\n'.join(lines)+'\n',encoding='ascii')
    tags=read(data/'mesh_map.json')
    for t in tags['tag_sets']:
        if t['key']['category']=='MATYPE':t['cell_ids']=groups[t['key']['id']]
    tags['tag_sets'].append({'key':{'category':'MATYPE','dim':3,'id':7},'name':'特殊材料区域','cell_ids':groups[7],
        'point_ids':[],'edge_keys':[],'face_keys':[],'source':'small dam zoning fixture'});write(data/'mesh_map.json',tags)
    pmat=read(data/'material.json');em=next(m for m in pmat['models'] if m['key']=='linear_elastic')
    entry=copy.deepcopy(next(e for e in em['entries'] if e.get('applied_matypes')==[4]));entry.update(id=uid(),name='面板或心墙',applied_matypes=[7])
    entry['properties'].update({'序号':'7','编号':'7'});em['entries'].append(entry);pmat['added_entry_ids'].append(entry['id']);write(data/'material.json',pmat)
    sp=add(pf,by_id['DS1'],'PS1','分区网格渗流')
    for mode in [1,2,3]:
        def zoning(n,v=mode):
            n['state']['base_values'][9]=str(v);n['state']['construction_region_roles']={'MATYPE/3/3':1,'MATYPE/3/4':2,'MATYPE/3/7':3 if v==1 else 5}
        add(pf,by_id['DW1'],'PT'+str(mode),'有效坝型'+str(mode),zoning)
    for mode in [1,2]:
        def uplift(n,v=mode):
            n['state']['base_values'][9]='1';n['state']['construction_region_roles']={'MATYPE/3/3':1,'MATYPE/3/4':2,'MATYPE/3/7':3}
            fill=child(n,'FillStorageCycle')['state'];fill['values']['IFIIWL_SEEP']=str(v)
            if v==2:fill.update(seepage_source_uuid=sp['uuid'],seepage_source_name=sp['title'],seepage_result_type='steady')
        add(pf,by_id['DW1'],'UP'+str(mode),'坝基扬压力'+str(mode),uplift,['PS1'] if mode==2 else [])
    write(data/'solver.json',pf[1])
    # A matched seepage result drives the existing cave groundwater/lining entry.
    ca=root/'CA/工程数据';cs=read(ca/'solver.json');ca_rec=next(p for p in coverage['projects'] if p['directory']=='CA');ca_bundle=(root/'CA',cs,ca_rec)
    cm=read(ca/'material.json')
    for model in cm['models']:
        for e in model['entries']:e.update(seepage_model_key='jk_corewall_steady_seepage',seepage_properties={'渗透系数K(Lu)':'400','比储量S':'0.001','允许比降':'1'})
    write(ca/'material.json',cm);faces,nodes,points=mesh_boundaries(ca)
    def seep_cave(n):
        n['state'].update(compute_type=1,upstream_water_level=20,downstream_water_level=20)
        for c in n['children']:
            if c['type'] in ['SeepageBoundaryUpstreamWater','SeepageBoundaryDownstreamWater']:
                c['state'].update(picked_solid=nodes['00'] if 'Upstream' in c['type'] else nodes['01'],picked_line=[],
                    water_level=20,head=20,water_level_curve=[{'time':0,'head':20},{'time':1,'head':20}])
    add(ca_bundle,by_id['DS1'],'GS1','围岩同网格渗流',seep_cave)
    cave_templates=read(base/'洞室_边界专项回归/工程数据/solver.json')['items'];liner=next(n for n in cave_templates if n['title'].startswith('B02'))
    add(ca_bundle,liner,'GW1','地下水衬砌关联',lambda n:child(n,'CaveSupportComputation')['state'].update(groundwater_enabled=True),['GS1'])
    cave=next(n for n in cave_templates if n['title'].startswith('B01'))
    def measured(n):
        geo=child(n,'GeoStressRegressionAnalysis');geo['state']['calc_mode']=1;measure=[]
        for i in [0,30,70,180,300,500]:
            p=points[i];measure.append(dict(node_id=str(i+1),pid=i,x=str(p[0]),y=str(p[1]),z=str(p[2]),sgx='.5',sgy='.4',sgz='.3',txy='.02',tyz='.01',tzx='.01'))
        geo['children'].append({'uuid':uid(),'type':'GeoStressRegressionMeasurePoint','title':'实测点', 'state':{'measure_points':measure},'children':[]})
    add(ca_bundle,cave,'GR1','实测多元回归',measured);write(ca/'solver.json',cs)
    # One real 3D auxiliary bar, connected to existing rock nodes. Both formulas
    # receive the same bar geometry/material; no artificial native field files.
    br=new_project('BR',base/'洞室_边界专项回归');bd=br[0]/'工程数据';lines=(bd/'mesh_snapshot.iiin.dat').read_text('ascii').splitlines()
    h=lines[0].split();nn=int(h[0]);ne=int(h[2]);xyz=[tuple(map(float,l.split()[:3])) for l in lines[2:nn+2]]
    ends=[xyz.index(p)+1 for p in [(4.,0.,0.),(8.,2.,2.)]];h[2]=str(ne+1);lines[0]=' '.join(h)
    lines.append(f'{ne+1} '+' '.join(map(str,ends+[0]*6))+' 1 8 -1 0 0')
    for name in ['mesh_snapshot.iiin.dat','计算输入/IIIN.DAT']:(bd/name).write_text('\n'.join(lines)+'\n',encoding='ascii')
    tags=read(bd/'mesh_map.json');tags['tag_sets'].append({'key':{'category':'MATYPE','dim':1,'id':8},'name':'斜向辅助锚杆',
        'cell_ids':[str(ne)],'point_ids':[],'edge_keys':[],'face_keys':[],'source':'connected actual bar fixture'});write(bd/'mesh_map.json',tags)
    bm=read(bd/'material.json');model=next(m for m in bm['models'] if m['key']=='huangjinping_bar_element')
    template=next(m for m in read(Path('C:/test/rock/cave3d_s/工程数据/material.json'))['models'] if m['key']=='huangjinping_bar_element')['entries'][0]
    entry=copy.deepcopy(template);entry.update(id=uid(),name='斜向测试锚杆',applied_matypes=[8]);entry['properties'].update({'序号':'8','编号':'8','预应力T（KN）':'10','间距(m)':'1','排距(m)':'1'})
    model['entries'].append(entry);bm['added_entry_ids'].append(entry['id']);write(bd/'material.json',bm)
    for formula in [1,2]:
        def bars(n,v=formula):
            s=child(n,'CaveSupportComputation')['state'];s['cases'][0]['if_j1toa']='1';s['reinforcement_field']={'mode':1,'formula':v,'actual_stiffness':1.05,'indraratna_stiffness_correction':1.0}
        add(br,cave,'BF'+str(formula),'实际锚杆公式'+str(formula),bars)
    write(bd/'solver.json',br[1]);write(root/'coverage.json',coverage)
    print('cases',sum(len(p['cases']) for p in coverage['projects']))


if __name__=='__main__':main()

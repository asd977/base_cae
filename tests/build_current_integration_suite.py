"""Build fresh small projects for the current installed frontend/native solvers.

Only reads the chosen template projects. No native process or global directory
file is touched here. Existing analytical/specialist case builders are reused.
"""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import sys
import uuid
import xml.etree.ElementTree as ET
from build_geotechnical_regression import read, write, clone, child, add_case, install_pulse

REPO = Path(__file__).resolve().parents[1]
ROCK = Path('C:/test/rock')

def uid():
    return '{' + str(uuid.uuid4()) + '}'

def skeleton(source, target, dimension=3):
    data = target/'工程数据'
    (data/'计算输入').mkdir(parents=True)
    xml = ET.parse(next(source.glob('*.xml')))
    xml.getroot().find('Name').text = target.name
    globals_ = xml.getroot().find('GlobalValues')
    if globals_ is not None:
        for item in globals_:
            if item.attrib.get('key') == 'mesh_dimension':
                item.text = str(dimension)
    xml.write(target/(target.name+'.xml'), encoding='utf-8', xml_declaration=True)
    for name in ['material.json', 'solver.json']:
        write(data/name, read(source/'工程数据'/name))
    write(data/'mesh.json', {'module':'Mesh','root_title':'网格','has_grid':True,
        'snapshot_file':'工程数据/mesh_snapshot.iiin.dat','mesh_restore_mode':'dat',
        'vertical_axis':3 if dimension==3 else 2,'nodes':[],'edge_rules':[],'face_rules':[],'volume_rules':[]})
    write(data/'preprocessing.json', {'module':'Preprocessing','items':[]})
    write(data/'postprocessing.json', {'items':[]})
    write(data/'physical_field.json', {'module':'PhysicalField','root_title':'约束与荷载','items':[]})
    return data

def box_mesh(data,nz=2):
    from extend_kinematic_thermal_regression import mesh
    points,cells,_ = mesh(2,2,nz,False)
    points = [tuple(v*5 for v in p) for p in points]
    text=f'{len(points)} 3 {len(cells)} 8 5 1 0 0 0\n7 3 0 10 0 5 0 5\n'
    text+=''.join(' '.join(map(str,p))+f' {i+1}\n' for i,p in enumerate(points))
    text+=''.join(f'{i+1} '+' '.join(map(str,c))+' 6 3 1 0 0\n' for i,c in enumerate(cells))
    for name in [data/'mesh_snapshot.iiin.dat',data/'计算输入/IIIN.DAT']:
        name.write_text(text,encoding='ascii')
    write(data/'mesh_map.json', {'mesh_dim':3,'material_group_category':'MATYPE',
        'excavation_group_category':'LAYER','phys_id_to_dim':{},'phys_id_to_name':{},'tag_sets':[
        {'key':{'category':k,'dim':3,'id':v},'name':'测试域','cell_ids':[str(i) for i in range(len(cells))],
         'point_ids':[],'edge_keys':[],'face_keys':[],'source':'synthetic current integration'}
        for k,v in [('MATYPE',3),('LAYER',1)]]})
    items=[]
    for axis,name in enumerate(['X零面法向约束','Y零面法向约束','底面法向约束']):
        flags=['1','1','1'];flags[axis]='0'
        items.append({'uuid':uid(),'kind':'DisplacementConstraint','domain':'DisplacementConstraintWidget',
            'title':name,'node_solid':[i for i,p in enumerate(points) if p[axis]==0],
            'page_data':dict(zip(['ux','uy','uz'],flags))})
    write(data/'physical_field.json',{'module':'PhysicalField','root_title':'约束与荷载','items':items})
    return points,cells

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--output',type=Path,required=True)
    a=ap.parse_args(); root=a.output.resolve(); root.mkdir(parents=True,exist_ok=False)
    coverage={'projects':[],'solver_source_modified':False,'scope':'current isolated small-model integration'}
    write(root/'coverage.json',coverage)
    # Minimal templates for existing independent builders; no original result or mesh cache is copied.
    cave=root/'洞室_多工况回归'; data=skeleton(ROCK/'cave3d_s',cave)
    material=read(data/'material.json')
    for model in material['models']:
        for entry in model.get('entries',[]):
            entry['properties']['半开挖区荷载释放系数']='1'
    write(data/'material.json',material)
    slope=root/'边坡_多工况回归'; data=skeleton(ROCK/'terrain_cases_20261123/slope',slope)
    points,cells=box_mesh(data)
    material=read(data/'material.json')
    for model in material['models']:
        for entry in model.get('entries',[]):
            entry['applied_matypes']=[3]
            entry['properties'].update({'编号':'3','变形模量E（GPa）':'1','容重t/m3':'2.5','泊松比μ':'0.25',
                '凝聚力C‘（MPa）':'5','抗剪断强度内摩擦系数':'0.577350269'})
    write(data/'material.json',material)
    template=read(data/'solver.json')['items'][0]
    project={'module':'Solver','root_title':'计算分析','state':{'compute_device':'cpu'},'items':[]}; cases=[]
    for identifier,title,mode,modal,wave,quiet,factors in [
        ('S01','小方体自重',1,0,0,False,[1]),('S02','强度折减扫描',1,0,0,False,[1,1.1,1.2]),
        ('S03','静力模态',3,3,0,False,[1,1.05]),('S04','固定边界短时程',3,3,1,False,[1,1.05]),
        ('S05','粘弹边界短时程',3,3,1,True,[1,1.05])]:
        n=clone(template,identifier+'－'+title);s=n['state'];s['excavation']={'enabled':False}
        s['base_values'][2]='3';s['base_values'][5]='100';s['base_values'][18]=str(mode)
        s.update(ifmode=str(modal),ifwave=str(wave),dt='.02',tsta='0',tend='.2',quiet_boundary_enabled=quiet,
            strength_reserve=[{'factor':str(f),'ifpr':'1'} for f in factors])
        n['children']=[x for x in n.get('children',[]) if x['type']!='GeoStressRegressionAnalysis']
        add_case(project,n,[title],cases)
    write(data/'solver.json',project);install_pulse(slope)
    coverage=read(root/'coverage.json');coverage['projects'].append({'directory':slope.name,'cases':cases});write(root/'coverage.json',coverage)
    # Current seepage and dam templates on the same small geometry.
    dam=root/'坝_多工况回归'; data=skeleton(ROCK/'dsx_ba_文档配置',dam);box_mesh(data,3)
    material=read(data/'material.json')
    elastic=next(m for m in material['models'] if m['key']=='linear_elastic');entry=copy.deepcopy(elastic['entries'][0])
    entry.update(id=uid(),name='测试弹性体',applied_matypes=[3]);entry['properties'].update({'编号':'3','变形模量E（GPa）':'1','容重t/m3':'2.5','泊松比μ':'0.25'})
    entry.update(seepage_model_key='jk_corewall_steady_seepage',seepage_properties={'渗透系数K(Lu)':'400','比储量S':'0.001','允许比降':'0.38'})
    for m in material['models']:m['entries']=[entry] if m['key']=='linear_elastic' else []
    material['added_entry_ids']=[entry['id']];write(data/'material.json',material)
    template=read(data/'solver.json')['items'][0]; project={'module':'Solver','root_title':'计算分析','state':{'compute_device':'cpu'},'items':[]};cases=[]
    for identifier,title,modal in [('D06','小方体填筑自重',False),('D12','填筑后模态',True)]:
        n=clone(template,identifier+'－'+title);s=n['state'];s['construction_region_roles']={'MATYPE/3/3':2}
        s['base_values'][18]='3' if modal else '1'; s['base_values'][30]='0'
        fill=child(n,'FillStorageCycle')['state'];fill.update(circle_table=[['1','1','0','0','0','0','1','0','1','0','NONE','NONE']],
            values={'IFDROP':'0','IFIIWL_BODY':'0','IFIIWL_FACE':'0','IFIIWL_SEEP':'0','IFWET':'0'},wet_table=[],drop_table=[])
        child(n,'DamDynamicAnalysis')['state'].update(modal_order=3,values={'DT':'.02','IFMODE':'3' if modal else '0','IFSETT':'0','IFWAVE':'0','TEND':'.2','TSTA':'0','WOMI_1':'0'})
        for x in n.get('children',[]):
            if x['type'].startswith('StressBoundary'):x['state'].update(face_solid=[],face_line=[],picked_faces=[],picked_edges=[])
        add_case(project,n,[title],cases)
    seep=clone(read(ROCK/'terrain_cases_20261123/earthdam/工程数据/solver.json')['items'][0],'D04－渗流模板')
    project['items'].append(seep);write(data/'solver.json',project);install_pulse(dam)
    coverage=read(root/'coverage.json');coverage['projects'].append({'directory':dam.name,'cases':cases});write(root/'coverage.json',coverage)
    for builder in ['extend_cavern_boundary_regression.py','build_cavern_2d_comparison.py',
                    'build_seepage_boundary_comparison.py','build_mechanical_load_regression.py',
                    'extend_kinematic_thermal_regression.py','extend_planar_beam_regression.py']:
        subprocess.run([sys.executable,'-X','utf8',str(REPO/'tests'/builder),str(root)],check=True)
    finalize_generated_cases(root)
    coverage=read(root/'coverage.json')
    for rec in coverage['projects']:
        for c in rec['cases']:c['timeout_seconds']=30
    write(root/'coverage.json',coverage)
    print(json.dumps({'suite':str(root),'projects':len(coverage['projects']),
        'cases':sum(len(p['cases']) for p in coverage['projects'])},ensure_ascii=False))

def fix_cave_quiet_selections(data,dim,solver):
    """Translate existing boundary-node sets to persistent VTK face/edge keys."""
    lines=(data/'mesh_snapshot.iiin.dat').read_text('ascii').splitlines()
    header=list(map(int,lines[0].split()));count,width=header[0],header[3]
    raw=(data/'计算输入/FA_DYNA.DAT').read_text('ascii').splitlines();face_width=int(raw[0].split()[1])-2
    requested={}
    for line in raw[2:]:
        row=list(map(int,line.split()));requested.setdefault(row[1],set()).add(frozenset(row[3:3+face_width]))
    slots=([[0,4,7,3],[1,2,6,5],[0,1,5,4],[3,7,6,2],[0,3,2,1],[4,5,6,7]] if dim==3 else
           [[0,1],[1,2],[2,3],[3,0]])
    keys=[]
    for ci,line in enumerate(lines[count+2:]):
        row=list(map(int,line.split()));ns=row[1:width+1]
        for fi,slot in enumerate(slots):
            if frozenset(ns[i] for i in slot) in requested.get(row[0],set()):keys.append(ci*16+fi)
    for n in solver['items']:
        support=child(n,'CaveSupportComputation')['state']
        if support.get('quiet_boundary_enabled'):
            support['quiet_boundary_selection']={'pick_mode':'face' if dim==3 else 'edge',
                'face_solid':keys if dim==3 else [],'edge_solid':keys if dim==2 else [],'face_line':[],'edge_line':[]}


def finalize_generated_cases(root):
    """Supply real foundation/fill layers and selected absorbing boundary faces."""
    data=root/'坝_多工况回归/工程数据'
    box_mesh(data,3)
    path=data/'mesh_snapshot.iiin.dat';lines=path.read_text('ascii').splitlines();count=int(lines[0].split()[0]);start=count+2
    points=[list(map(float,r.split()[:3])) for r in lines[2:start]];groups={3:[],4:[]}
    for i,line in enumerate(lines[start:]):
        row=line.split();center=sum(points[int(n)-1][2] for n in row[1:9])/8
        material=3 if center<5/3 else 4;row[10]=str(material);row[11]='1' if material==3 else '2' if center<10/3 else '3';groups[material].append(str(i));lines[start+i]=' '.join(row)
    for p in [path,data/'计算输入/IIIN.DAT']:p.write_text('\n'.join(lines)+'\n',encoding='ascii')
    tags=read(data/'mesh_map.json');tags['tag_sets']=[{'key':{'category':k,'dim':3,'id':v},'name':name,
        'cell_ids':groups[m],'point_ids':[],'edge_keys':[],'face_keys':[],'source':'synthetic current integration'}
        for k,v,m,name in [('MATYPE',3,3,'坝基'),('MATYPE',4,4,'坝体'),('LAYER',1,3,'坝基')]]
    for layer in [2,3]:tags['tag_sets'].append({'key':{'category':'LAYER','dim':3,'id':layer},'name':f'填筑层{layer}',
        'cell_ids':[str(i) for i,r in enumerate(lines[start:]) if int(r.split()[11])==layer],
        'point_ids':[],'edge_keys':[],'face_keys':[],'source':'synthetic current integration'})
    write(data/'mesh_map.json',tags)
    mat=read(data/'material.json');model=next(m for m in mat['models'] if m['entries']);entry=model['entries'][0]
    entry['properties'].update({'编号':'3','序号':'3','弹性模量（GPa）':'1'});entry['applied_matypes']=[3]
    second=copy.deepcopy(entry);second.update(id=uid(),name='填筑体',applied_matypes=[4]);second['properties'].update({'编号':'4','序号':'4'})
    model['entries']=[entry,second];mat['added_entry_ids']=[entry['id'],second['id']];write(data/'material.json',mat)
    solver=read(data/'solver.json')
    for n in solver['items']:
        if n['type']=='DamAnalysis':
            n['state']['construction_region_roles']={}
            n['state']['base_values'][9]='4'
            child(n,'FillStorageCycle')['state']['circle_table']=[['2','3','0','0','0','0','1','0','0','0','NONE','NONE']]
            if n['title'].startswith('D12'):
                child(n,'DamDynamicAnalysis')['state'].update(modal_order=3,values={'DT':'.02','IFMODE':'1','IFSETT':'0','IFWAVE':'0','TEND':'.2','TSTA':'0','WOMI_1':'0'})
    write(data/'solver.json',solver)
    # The current crane selector uses the same configured domain category as
    # excavation. Keep the same actual cells while expressing both via MATYPE.
    for name,dim in [('洞室_边界专项回归',3),('洞室_二维边界对照',2)]:
        data=root/name/'工程数据';tags=read(data/'mesh_map.json');tags['excavation_group_category']='MATYPE';write(data/'mesh_map.json',tags)
        solver=read(data/'solver.json')
        for n in solver['items']:
            support=child(n,'CaveSupportComputation')['state']
            if any(c.get('if_jall')=='1' or c.get('if_j1toa')=='1' for c in support.get('cases',[])):
                support['reinforcement_field']={'mode':2,'bar_length':9.,'bar_delta_c_mpa':.3,
                    'cable_length':30.,'cable_delta_c_mpa':.5,'concept_stiffness':1.05}
            for page in child(n,'CaveSupportComputation').get('children',[]):
                if page['type']=='CaveExcavationBody':
                    state=page['state'];ids=[4,6] if state.get('excavation_layer')==-1 else [5,7]
                    state.update(selected_group_category='MATYPE',selected_group_dim=dim,selected_groups=ids,
                        selected_domains=[{'category':'MATYPE','dim':dim,'id':i} for i in ids])
        fix_cave_quiet_selections(data,dim,solver)
        if dim==3 and not any(n['title'].startswith('B10') for n in solver['items']):
            n=clone(solver['items'][0],'B10－概化围岩加固')
            support=child(n,'CaveSupportComputation')['state'];support['cases'][0]['if_j1toa']='1'
            support['reinforcement_field']={'mode':2,'bar_length':9.,'bar_delta_c_mpa':.3,
                'cable_length':30.,'cable_delta_c_mpa':.5,'concept_stiffness':1.05}
            coverage=read(root/'coverage.json');record=next(p for p in coverage['projects'] if p['directory']==name)
            add_case(solver,n,['概化围岩加固','非零等效参数场'],record['cases']);write(root/'coverage.json',coverage)
        write(data/'solver.json',solver)
    data=root/'边坡_多工况回归/工程数据';lines=(data/'mesh_snapshot.iiin.dat').read_text('ascii').splitlines();count=int(lines[0].split()[0])
    points=[list(map(float,r.split()[:3])) for r in lines[2:count+2]];faces=[]
    slots=[[0,4,7,3],[1,2,6,5],[0,1,5,4],[3,7,6,2],[0,3,2,1],[4,5,6,7]]
    for ci,line in enumerate(lines[count+2:]):
        ns=list(map(int,line.split()[1:9]))
        for fi,slot in enumerate(slots):
            xyz=[points[ns[i]-1] for i in slot]
            if any(all(abs(p[a]-v)<1e-8 for p in xyz) for a,v in [(0,0),(0,10),(1,0),(1,5),(2,0)]):faces.append(ci*16+fi)
    solver=read(data/'solver.json')
    for n in solver['items']:
        if n['state'].get('quiet_boundary_enabled'):
            selection={'pick_mode':'face','face_solid':faces,'face_line':[],'edge_solid':[],'edge_line':[]}
            n['state']['quiet_boundary_selection']=selection
            for c in n.get('children',[]):
                if c['type']=='QuietBoundary':c['state']['selection']=selection
    write(data/'solver.json',solver)
    install_pulse(root/'坝_多工况回归')

if __name__=='__main__':
    main()

"""Residual-strength choices, excavation material states and interior regression samples."""
import argparse
import copy
from pathlib import Path
import uuid
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child
from build_all_solver_branches import defaults,materials
from build_solver_settings_cases import mesh_boundaries


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--settings-suite',type=Path,required=True)
    ap.add_argument('--previous-suite',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);a=ap.parse_args()
    a.output.mkdir(parents=True,exist_ok=False);coverage={'projects':[],'scope':'remaining physical choices, excluding mesh and equation solver methods'};props=defaults()
    def project(code,source,prefix):
        target=a.output/code;s=copy_project(source,target,[prefix]);template=s['items'][0];s['items']=[];r={'directory':code,'cases':[]};coverage['projects'].append(r);return target,s,template,r
    def add(b,identifier,label,geo=False,**meta):
        target,s,t,r=b;n=clone(t,identifier+'－'+label);s['items'].append(n);r['cases'].append(dict(id=identifier,title=n['title'],analysis_uuid=n['uuid'],features=[label],depends_on=[],timeout_seconds=20,**({'initial_geostress':True}if geo else {}),**meta));write(target/'工程数据/solver.json',s);return n
    for friction,cohesion in [(0,0),(0,1),(1,0),(1,1)]:
        code='MC'+str(friction)+str(cohesion);b=project(code,a.settings_suite/'DA','DW1')
        p={**props['dagangshan_isotropic'],'残余摩擦系数沿用峰值':str(friction),'残余凝聚力沿用峰值':str(cohesion),
           '残余抗剪断强度内摩擦系数':'.6','残余凝聚力C‘（MPa）':'.5','抗压强度Rc（MPa）':'80','抗拉强度Rt（MPa）':'1','抗拉强度按输入值':'1','剪胀角(°)':'5'}
        materials(b[0]/'工程数据','dagangshan_isotropic',p);add(b,code,'残余强度开关'+str(friction)+str(cohesion)+'及显式抗拉压强度',residual_friction_peak=friction,residual_cohesion_peak=cohesion)
    b=project('HZ',a.settings_suite/'CA','CT31');data=b[0]/'工程数据';mat=read(data/'material.json');entries=[]
    for number,zone in [(3,0),(4,-1),(5,-2),(6,1),(7,2)]:
        p={**props['huangjinping_underground_plant'],'编号':str(number),'序号':str(number),'岩类分区':str(zone),'母岩材料编号':'3' if zone else '0','再生时对应开挖级':'2' if zone==1 else '0'}
        entries.append(dict(id='{'+str(uuid.uuid4())+'}',name='围岩状态'+str(zone),applied_matypes=[number],properties=p,seepage_model_key='',creep_model_key='',transition_only=False,transition_matype=-1))
    for m in mat['models']:m['entries']=entries if m['key']=='huangjinping_underground_plant' else []
    mat['added_entry_ids']=[e['id']for e in entries];write(data/'material.json',mat);add(b,'HZ1','普通半开挖开挖再生加固五类围岩',geo=True,rock_zones=[0,-1,-2,1,2])
    for code,source,prefix,ref_project,ref_prefix in [('G3',a.settings_suite/'CA','CT31',a.settings_suite/'CA','GF1'),('G2',a.previous_suite/'洞室_二维边界对照','P01',a.previous_suite/'洞室_二维边界对照','P01')]:
        b=project(code,source,prefix);data=b[0]/'工程数据';faces,_,points=mesh_boundaries(data);dim=len(points[0]);lines=(data/'mesh_snapshot.iiin.dat').read_text('ascii').splitlines();nn,_,ne,width=map(int,lines[0].split()[:4]);cells=[list(map(int,row.split()[1:width+1])) for row in lines[nn+2:nn+2+ne]]
        reference=next(ref_project.glob(ref_prefix+'*/GEOSTR/MODSTR.TXT'));stress={int(row[0]):list(map(float,row[1:])) for line in reference.read_text('gb18030',errors='replace').splitlines()[3:] if len(row:=line.split())>=dim+2}
        candidates=[]
        for cell in cells:
            centre=[sum(points[j-1][axis]for j in cell)/len(cell) for axis in range(dim)]
            if abs(centre[0])<7 or abs(centre[-1])>9:continue
            count=6 if dim==3 else 3;values=[-sum(stress[j][axis] for j in cell)/len(cell)/1e6 for axis in range(count)];candidates.append((centre,values))
        assert len(candidates)>=12
        sample_count=min(24,len(candidates))
        measured=[]
        for i in range(sample_count):
            p,v=candidates[i*(len(candidates)-1)//(sample_count-1)];row=dict(node_id='',pid='-1',x=str(p[0]),y=str(p[1]),z=str(p[2])if dim==3 else '0',sgx=str(v[0]),sgy=str(v[1]),sgz=str(v[2])if dim==3 else '0',txy=str(v[3]if dim==3 else v[2]),tyz=str(v[4])if dim==3 else '0',tzx=str(v[5])if dim==3 else '0');measured.append(row)
        geo=child(b[2],'GeoStressRegressionAnalysis');geo['state'].update(calc_mode=1,factor='1',**{'lambda':'0'});proto=child(geo,'GeoStressRegressionSideFace');sides=[]
        for axis in range(dim-1):
            for side in range(2):
                s=clone(proto,'独立侧面'+str(len(sides)+1));s['state'].update(face_index=len(sides)+1,idir=str(axis+1),gama='2500',height=str(max(p[-1]for p in points)),pgrout='0',picked_faces=faces[str(axis)+str(side)]if dim==3 else [],picked_edges=faces[str(axis)+str(side)]if dim==2 else []);sides.append(s)
        geo['children']=sides+[c for c in geo['children']if c['type']not in ['GeoStressRegressionSideFace','GeoStressRegressionMeasurePoint']]
        geo['children'].append(dict(uuid='{'+str(uuid.uuid4())+'}',type='GeoStressRegressionMeasurePoint',title='内部合成测点',state={'measure_points':measured},children=[]))
        outer=child(geo,'GeoStressRegressionOuterForce');outer['state'].update(fx='0',fy='0',fz='0',picked_faces=faces[str(dim-1)+'1']if dim==3 else [],picked_edges=faces[str(dim-1)+'1']if dim==2 else [])
        add(b,code,f'内部{sample_count}测点自重合成回归',geo=True,expected_geo_mode=1,minimum_geo_points=sample_count,synthetic_measurement_source=str(reference))
    write(a.output/'coverage.json',coverage);print('Prepared',sum(len(p['cases'])for p in coverage['projects']),'physical follow-up cases')


if __name__=='__main__':main()

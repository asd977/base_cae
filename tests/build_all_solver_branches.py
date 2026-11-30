"""Fill feature-branch gaps without multiplying mesh/element-type combinations."""
import argparse
import copy
from pathlib import Path
import re
import shutil
import uuid
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child

REPO=Path(__file__).resolve().parents[1]


def defaults():
    text=(REPO/'plugins/Base_MaterialManager/MaterialLibraryData.cpp').read_text('utf8')
    text=text.split('QString defaultMaterialPropertyValue',1)[1].split('QVector<MaterialModel> createDefaultMaterialModels',1)[0]
    matches=list(re.finditer(r'if\s*\(modelKey\s*==\s*QStringLiteral\("([^"]+)"\)\)',text));result={}
    for i,m in enumerate(matches):
        block=text[m.end():matches[i+1].start() if i+1<len(matches) else len(text)]
        values=dict(re.findall(r'\{QStringLiteral\("([^"]+)"\),\s*QStringLiteral\("([^"]*)"\)\}',block))
        if values:result[m[1]]=values
    result['linear_elastic']={'变形模量E（GPa）':'1','弹性模量（GPa）':'1','泊松比μ':'.25','容重t/m3':'2.5'}
    return result


def materials(data,key,properties,creep=None,creep_properties=None):
    value=read(data/'material.json');entries=[]
    for number in [3,4]:
        e=dict(id='{'+str(uuid.uuid4())+'}',name=key+str(number),applied_matypes=[number],transition_only=False,transition_matype=-1,
            properties={**properties,'编号':str(number),'序号':str(number),'材料编号':str(number)},seepage_model_key='',creep_model_key=creep or '',creep_properties=creep_properties or {})
        entries.append(e)
    for model in value['models']:model['entries']=entries if model['key']==key else []
    value['added_entry_ids']=[e['id'] for e in entries];value['material_transitions']=[];write(data/'material.json',value)


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--settings-suite',type=Path,required=True)
    ap.add_argument('--previous-suite',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);a=ap.parse_args()
    a.output.mkdir(parents=True,exist_ok=False);props=defaults();coverage={'projects':[],'scope':'all frontend solver features, excluding mesh-type permutations','native_sources_modified':False}
    def project(code,seed,prefix):
        target=a.output/code;s=copy_project(seed,target,[prefix]);template=s['items'][0];s['items']=[]
        record={'directory':code,'cases':[]};coverage['projects'].append(record);return target,s,template,record
    def add(bundle,identifier,label,change=lambda n:None,geo=False,**metadata):
        target,s,template,record=bundle;n=clone(template,identifier+'－'+label);change(n);s['items'].append(n)
        record['cases'].append(dict(id=identifier,title=n['title'],analysis_uuid=n['uuid'],features=[label],depends_on=[],timeout_seconds=20,**({'initial_geostress':True} if geo else {}),**metadata))
        write(target/'工程数据/solver.json',s);return n
    continuum=['linear_elastic','hoek_brown_rock','drucker_prager_rock','huangjinping_underground_plant','soil_eb','soil_emu','soil_emu_crush','dagangshan_isotropic','soil_nanshui','soil_kg']
    for i,key in enumerate(continuum,1):
        b=project('M'+str(i),a.settings_suite/'DA','DW1');materials(b[0]/'工程数据',key,props[key])
        add(b,'M'+str(i)+'S',key+'静力',model_key=key)
        def modal(n):
            n['state']['base_values'][18]='3';d=child(n,'DamDynamicAnalysis')['state'];d['modal_order']=3;d['values'].update(IFMODE='1',IFWAVE='1',IFSETT='0',DT='.02',TSTA='0',TEND='.2')
        add(b,'M'+str(i)+'D',key+'静动',modal,model_key=key)
    for subtype in range(2,7):
        b=project('DP'+str(subtype),a.settings_suite/'DA','DW1');p={**props['drucker_prager_rock'],'DP子类型':str(subtype)};materials(b[0]/'工程数据','drucker_prager_rock',p)
        add(b,'DPS'+str(subtype),'DP子类型'+str(subtype),model_key='drucker_prager_rock',dp_subtype=subtype)
    for index,key in enumerate(['shenzhujiang_creep','liguoying_creep','nine_param_creep','xiyuan_creep'],1):
        b=project('CR'+str(index),a.settings_suite/'CC','CC0');materials(b[0]/'工程数据','soil_nanshui',props['soil_nanshui'],key,props[key])
        add(b,'CR'+str(index)+'B',key+'非流变对照',creep_model=key)
        for suffix,seed in [('P','CC1'),('F','CC2')]:
            b[2].clear();b[2].update(next(n for n in read(a.settings_suite/'CC/工程数据/solver.json')['items'] if n['title'].startswith(seed+'－')))
            add(b,'CR'+str(index)+suffix,key+('填筑流变' if suffix=='P' else '蓄水流变'),creep_model=key)
    for liquefaction in [0,1]:
        b=project('LQ'+str(liquefaction),a.settings_suite/'DA','DY3');value=read(b[0]/'工程数据/material.json')
        for model in value['models']:
            if model['key']=='dam_dynamic':
                for e in model['entries']:e['properties']={**props['dam_dynamic'],**e['properties'],'是否液化':str(liquefaction)}
        write(b[0]/'工程数据/material.json',value);add(b,'LQ'+str(liquefaction),'动力本构液化开关'+str(liquefaction),liquefaction=liquefaction)
    b=project('SE',a.settings_suite/'DA','DS1');value=read(b[0]/'工程数据/material.json')
    for m in value['models']:
        for e in m['entries']:
            if e.get('applied_matypes'):e.update(seepage_model_key='jk_corewall_anisotropic_seepage',seepage_properties={**props['jk_corewall_anisotropic_seepage'],'渗透系数Kx(Lu)':'400','渗透系数Ky(Lu)':'200','渗透系数Kz(Lu)':'100','比储量S':'.001'})
    write(b[0]/'工程数据/material.json',value)
    def head_gradient(n):
        n['state'].update(upstream_water_level=3.,downstream_water_level=1.)
        for c in n['children']:
            if c['type']in ['SeepageBoundaryUpstreamWater','SeepageBoundaryDownstreamWater']:
                head=3. if 'Upstream' in c['type'] else 1.;c['state'].update(water_level=head,water_level_curve=[{'time':0.,'head':head},{'time':.2,'head':head}])
    add(b,'AN1','各向异性稳态渗流',head_gradient,seepage_model='anisotropic',analytic_head={'intercept_m':3.,'gradient_x':-.2,'tolerance_m':1e-5})
    for compute in [2,3]:
        def transient(n,v=compute):head_gradient(n);n['state'].update(compute_type=v,dt=.02,tsta=0.,tend=.2)
        add(b,'AN'+str(compute),'各向异性渗流模式'+str(compute),transient,seepage_model='anisotropic')
    for code,seed,prefix in [('C',a.settings_suite/'CA','CT31'),('P',a.previous_suite/'洞室_二维边界对照','P01')]:
        b=project(code,seed,prefix)
        for method in range(4):
            add(b,code+'I'+str(method),'洞室迭代方法'+str(method),lambda n,v=method:child(n,'CaveSupportComputation')['state'].update(line_24=str(v)+' 100'),geo=True)
        def damping(n):child(n,'CaveSupportComputation')['state'].update(line_18='1',line_22='3',ifmode='3',ifwave='1',dt=.02,tsta=0.,tend=.2)
        add(b,code+'DAMP','洞室分材料阻尼',damping,geo=True)
    b=project('S',a.settings_suite/'SL','SR3')
    for mode in [0,1]:
        def damp(n,v=mode):n['state']['base_values'][18]='3';n['state']['base_values'][14]=str(v);n['state']['base_values'][15:18]=['1','.02','.001'];n['state'].update(ifmode='3',ifwave='1',dt='.02',tsta='0',tend='.2')
        add(b,'SDAMP'+str(mode),'边坡阻尼方式'+str(mode),damp)
    b=project('RF',a.settings_suite/'DA','DW1');n=add(b,'RF0','仅静力复用基岩状态',lambda n:n['state'].update(rock_values=['0','0']))
    source=next((a.settings_suite/'DA').glob('DW1*/DISK00'));destination=b[0]/n['title']/'DISK00';destination.parent.mkdir();shutil.copytree(source,destination)
    write(a.output/'coverage.json',coverage);write(a.output/'material_defaults.json',props)
    print('Prepared',sum(len(p['cases'])for p in coverage['projects']),'new non-mesh branch cases in',len(coverage['projects']),'projects')


if __name__=='__main__':main()

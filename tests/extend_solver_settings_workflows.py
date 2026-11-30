"""Multi-stage, damping, post-excavation and material-compatible freezing cases."""
import argparse
import copy
from pathlib import Path
import shutil
import uuid
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('suite',type=Path);a=ap.parse_args();root=a.suite
    coverage=read(root/'coverage.json')
    def load(name):
        path=root/name/'工程数据/solver.json';s=read(path);rec=next(r for r in coverage['projects'] if r['directory']==name);return path,s,rec
    def add(s,rec,template,identifier,label,change,geo=False):
        n=clone(template,identifier+'－'+label);change(n);s['items'].append(n)
        c={'id':identifier,'title':n['title'],'analysis_uuid':n['uuid'],'features':[label],'depends_on':[],'timeout_seconds':20}
        if geo:c['initial_geostress']=True
        rec['cases'].append(c);return n
    path,s,rec=load('DA');by={n['title'].split('－')[0]:n for n in s['items']}
    def circles(n):
        first=copy.deepcopy(child(n,'FillStorageCycle')['state']['circle_table'][0]);first[0:2]=['2','2'];first[4]='2'
        second=copy.deepcopy(first);second[0:2]=['3','3'];second[3:5]=['2','3']
        child(n,'FillStorageCycle')['state']['circle_table']=[first,second]
    add(s,rec,by['DW1'],'DW7','两阶段填筑蓄水',circles)
    def cases(n):
        extra=clone(child(n,'FillStorageCycle'),'第二施工工况');extra['state']['circle_table'][0][4]='4';n['children'].append(extra)
    add(s,rec,by['DW1'],'DW8','两个施工工况',cases)
    add(s,rec,by['DY1'],'DY6','分材料阻尼',lambda n:(n['state']['base_values'].__setitem__(14,'1'),n['state'].update(rock_values=['1','1'])))
    write(path,s)
    path,s,rec=load('SX');baseline=s['items'][0]
    def reserve(n):n['state']['base_values'][25]='1';n['state']['strength_reserve']=[{'factor':'1','ifpr':'1'},{'factor':'1.05','ifpr':'1'}]
    add(s,rec,baseline,'SX2','开挖后强度储备',reserve,True)
    for shape in [1,2]:
        def modal(n,v=shape):n['state']['base_values'][18]='3';n['state']['base_values'][9]=str(v);n['state'].update(ifmode='3',ifwave='0')
        add(s,rec,baseline,'SX'+str(shape+2),'动力构型'+str(shape),modal,True)
    write(path,s)
    # Explicitly reuse a real computed static state for slope dynamic-only.
    path,s,rec=load('SL');baseline=next(n for n in s['items'] if n['title'].startswith('SR3'))
    n=add(s,rec,baseline,'SD2','边坡仅动力续算',lambda n:(n['state']['base_values'].__setitem__(18,'2'),n['state'].update(ifmode='3',ifwave='0')))
    src=root/'SL'/baseline['title']/'CASE01';dst=root/'SL'/n['title']/'CASE01';dst.parent.mkdir();shutil.copytree(src,dst)
    write(path,s)
    # DDKESOIL_INIT only supports the native soil constitutive families, so
    # freezing also gets a real Nanshui-material case, beyond the rejected
    # linear-elastic compatibility probe DW6.
    source=root/'DA';target=root/'IC';ices=copy_project(source,target,['DW6']);node=ices['items'][0]
    node=clone(node,'IC1－南水材料结冰');ices['items']=[node];write(target/'工程数据/solver.json',ices)
    material=read(target/'工程数据/material.json');template=next(m for m in read(Path('C:/test/rock/dsx_ba_文档配置/工程数据/material.json'))['models'] if m['key']=='soil_nanshui')['entries'][0]
    entries=[]
    for number in [3,4]:
        e=copy.deepcopy(template);e.update(id='{'+str(uuid.uuid4())+'}',name='结冰测试材料'+str(number),applied_matypes=[number],transition_only=False,transition_matype=-1)
        e['properties'].update({'序号':str(number),'编号':str(number)});entries.append(e)
    for m in material['models']:m['entries']=entries if m['key']=='soil_nanshui' else []
    material['added_entry_ids']=[e['id'] for e in entries];write(target/'工程数据/material.json',material)
    coverage['projects'].append({'directory':'IC','cases':[{'id':'IC1','title':node['title'],'analysis_uuid':node['uuid'],
        'features':['支持土工本构下的结冰'], 'depends_on':[],'timeout_seconds':20}]})
    target=root/'CC';creep=copy_project(root/'IC',target);creep['items']=[]
    material=read(target/'工程数据/material.json')
    for model in material['models']:
        for entry in model['entries']:
            entry.update(seepage_model_key='',seepage_properties={},creep_model_key='shenzhujiang_creep',
                creep_properties={'应变速率系数α':'0.004','体积流变系数b':'0.0009','剪切流变系数d':'0.007'})
    write(target/'工程数据/material.json',material);rec={'directory':'CC','cases':[]};coverage['projects'].append(rec)
    for identifier,seed in [('CC0','DW1'),('CC1','DW4'),('CC2','DW5')]:
        add(creep,rec,by[seed],identifier,'非零流变参数'+seed,lambda n:None)
    write(target/'工程数据/solver.json',creep)
    write(root/'coverage.json',coverage)


if __name__=='__main__':main()

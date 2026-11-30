"""Inventory and exercise every solver settings page on isolated small projects."""
import argparse
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import xml.etree.ElementTree as ET
from build_geotechnical_regression import read, write, clone, child


def copy_project(source, destination, prefixes=None):
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copytree(source/'工程数据', destination/'工程数据')
    xml_files = list(source.glob('*.xml'))
    if xml_files:
        xml = ET.parse(xml_files[0])
        xml.getroot().find('Name').text = destination.name
        xml.write(destination/(destination.name+'.xml'), encoding='utf-8', xml_declaration=True)
    path = destination/'工程数据/solver.json'
    solver = read(path)
    if prefixes:
        solver['items'] = [n for n in solver['items'] if any(n['title'].startswith(p) for p in prefixes)]
    write(path, solver)
    return solver


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--previous-suite', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--driver', type=Path, required=True)
    ap.add_argument('--settings-suite', type=Path)
    args = ap.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    ctypes.windll.kernel32.SetErrorMode(0x8003)
    driver = args.driver.resolve()
    env = os.environ.copy()
    env['PATH'] = 'C:/Qt/6.7.3/msvc2022_64/bin;'+env['PATH']
    base = args.previous_suite
    sources = [('DA',args.settings_suite/'DA' if args.settings_suite else base/'坝_多工况回归',None),
               ('CA',base/'洞室_边界专项回归',['B05','B10']),
               ('CP',base/'洞室_二维边界对照',['P02','P03']),
               ('SL',base/'边坡_多工况回归',['S02']),
               ('SE',base/'渗流_二维边界对照',None),
               ('LE',base/'validation/external_entries/LE_0_1',None),
               ('BL',base/'validation/external_entries/block_3d',None)]
    results = []
    for name,source,prefixes in sources:
        target = args.output/name
        solver = copy_project(source,target,prefixes)
        if name=='SL':
            tags=read(target/'工程数据/mesh_map.json');tags['excavation_group_category']='MATYPE';write(target/'工程数据/mesh_map.json',tags)
            node=solver['items'][0]
            node['state']['excavation']={'enabled':True,'support':1,
                'stages':[{'excavation_layer':-1,'selected_group_category':'MATYPE','selected_group_dim':3,
                           'selected_groups':[3],'selected_domains':[{'category':'MATYPE','dim':3,'id':3}]}],
                'reinforcement':{'mode':2,'bar_length':9,'bar_delta_c_mpa':.3,'cable_length':30,'cable_delta_c_mpa':.5,'concept_stiffness':1.05}}
        if name=='DA':
            for node in solver['items']:
                if node['type']!='DamAnalysis':continue
                child(node,'FillStorageCycle')['state'].update(wet_table=[['4','5']],drop_table=[['1','0']])
                child(node,'DamDynamicAnalysis')['state']['dynamic_material_table']=[['4','6']]
        if name in ('CA','CP'):
            for node in solver['items']:
                geo=child(node,'GeoStressRegressionAnalysis')
                if not any(c['type']=='GeoStressRegressionMeasurePoint' for c in geo['children']):
                    template={'uuid':'{00000000-0000-4000-8000-000000000001}','type':'GeoStressRegressionMeasurePoint',
                              'title':'实测数据','state':{'measure_points':[]},'children':[]}
                    geo['children'].append(clone(template,'实测地应力'))
        write(target/'工程数据/solver.json',solver)
        log=target/'ui-driver.log'
        with log.open('wb') as out:
            run=subprocess.run([str(driver),str(target),solver['items'][0]['uuid'],'cpu','audit-solver-settings'],
                               cwd=driver.parent,env=env,stdout=out,stderr=subprocess.STDOUT,timeout=180,
                               creationflags=subprocess.CREATE_NO_WINDOW)
        path=target/'solver-settings-ui-audit.json'
        record=read(path) if path.exists() else {}
        record.update(project=name,returncode=run.returncode,log=str(log))
        with (target/'project-roundtrip-driver.log').open('wb') as out:
            persisted=subprocess.run([str(driver),str(target),solver['items'][0]['uuid'],'cpu','roundtrip-solver-settings'],
                cwd=driver.parent,env=env,stdout=out,stderr=subprocess.STDOUT,timeout=30,creationflags=subprocess.CREATE_NO_WINDOW)
        check=target/'solver-project-roundtrip.json';record['project_roundtrip']=read(check) if check.exists() else {'passed':False}
        results.append(record)
        write(args.output/'ui-results.json',{'projects':results})
        print(name,run.returncode,'pages',len(record.get('pages',[])),
              'probes',record.get('mutations'),'mismatches',record.get('roundtrip_mismatches'),flush=True)


if __name__=='__main__':
    main()

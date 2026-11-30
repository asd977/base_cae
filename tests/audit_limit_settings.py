"""Exercise the additional limit-equilibrium solver-setting branches."""
import argparse
import copy
import os
from pathlib import Path
import subprocess
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--previous-suite',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True);ap.add_argument('--driver',type=Path,required=True);a=ap.parse_args()
    a.output.mkdir(parents=True,exist_ok=False);driver=a.driver.resolve();source=a.previous_suite/'validation/external_entries/LE_0_1'
    template=read(source/'工程数据/solver.json')['items'][0]
    saved=read(source/'external-analysis-audit.json')['state'];rows=[]
    env=os.environ.copy();env['PATH']='C:/Qt/6.7.3/msvc2022_64/bin;'+env['PATH']
    variants=[('LP1','浸润线',{'pore_method':0,'phreatic':[['1','6','2']]}),
              ('LP2','Ru孔压',{'pore_method':2}),
              ('LW1','坡外水位',{'outside_water_enabled':True,'outside_water_level':2.,'pore_method':0,'phreatic':[['6','7','2']]}),
              ('LE1','水平地震',{'earthquake_enabled':True,'earthquake_mode':0,'earthquake_intensity':7,'earthquake_h':1,'earthquake_v':0}),
              ('LE2','竖向地震',{'earthquake_enabled':True,'earthquake_mode':1,'earthquake_intensity':7,'earthquake_h':0,'earthquake_v':1}),
              ('LE3','水平竖向组合',{'earthquake_enabled':True,'earthquake_mode':2,'earthquake_intensity':7,'earthquake_h':1,'earthquake_v':1}),
              ('LE4','水平反方向',{'earthquake_enabled':True,'earthquake_mode':0,'earthquake_intensity':7,'earthquake_h':-1,'earthquake_v':0}),
              ('LS1','搜索步长',{'mode':1,'search_step':1.,'slice_count':100}),
              ('LF1','目标安全系数',{'required_factor':1.5}),
              ('LM1','Sarma地震水位',{'method':3,'earthquake_enabled':True,'earthquake_mode':2,'earthquake_intensity':7,'earthquake_h':1,'earthquake_v':-1,
                                    'pore_method':0,'phreatic':[['6','7','2']],'outside_water_enabled':True,'outside_water_level':2.})]
    for identifier,label,change in variants:
        target=a.output/identifier;solver=copy_project(source,target);node=clone(template,identifier+'－'+label)
        node['state']=copy.deepcopy(saved);node['state']['last_job']=''
        case=node['state']['cases'][0];case['id']=identifier;case['last_job']='';node['state']['current_case']=identifier
        case['state'].update(change)
        if change.get('outside_water_enabled'):
            case['state']['nodes'].extend([['6','2.6','2'],['7','20','2']])
        elif change.get('pore_method')==0:case['state']['nodes'].append(['6','20','2'])
        if identifier=='LP2':
            for material in case['state']['materials']:material[-1]='0.2'
        solver['items']=[node];write(target/'工程数据/solver.json',solver)
        log=target/'driver.log'
        with log.open('wb') as out:
            result=subprocess.run([str(driver),str(target),node['uuid'],'cpu','audit-limit-equilibrium'],
                cwd=driver.parent,env=env,stdout=out,stderr=subprocess.STDOUT,timeout=35,creationflags=subprocess.CREATE_NO_WINDOW)
        report=target/'external-analysis-audit.json';record=read(report) if report.exists() else {'passed':False}
        record.update(id=identifier,label=label,requested=change,returncode=result.returncode,log=str(log));rows.append(record)
        write(a.output/'results.json',{'cases':rows});print(identifier,record['passed'],record.get('factor'),flush=True)


if __name__=='__main__':main()

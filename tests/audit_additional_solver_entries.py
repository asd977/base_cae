"""Run the three limit-equilibrium methods and the block-stability UI entry.

Fresh small projects, actual plugins/executables, serialized access to legacy
global directories. Native solver files are never edited.
"""
import argparse
import copy
import ctypes
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
from build_geotechnical_regression import read,write,clone

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('suite',type=Path);ap.add_argument('--driver',type=Path,required=True);a=ap.parse_args()
    ctypes.windll.kernel32.SetErrorMode(0x8003)
    output=a.suite/'validation/external_entries';output.mkdir(parents=True,exist_ok=False)
    seed=a.suite/'荷载对照_均匀面力';repo=Path(__file__).resolve().parents[1]
    cpp=(repo/'plugins/Base_Solver/SlopeStandardMethodDialog.cpp').read_text('utf-8-sig')
    body=cpp.split('QString SlopeStandardAnalysisWidget::defaultDatText()',1)[1].split('\n}',1)[0]
    dat=''.join(json.loads(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"',body))
    base=read(Path('C:/test/rock/1117/工程数据/solver.json'))
    template=next(n for n in base['items'] if n['type']=='SlopeLimitEquilibriumAnalysis')
    env=os.environ.copy();env['PATH']='C:/Qt/6.7.3/msvc2022_64/bin;'+env['PATH']
    process_list=subprocess.check_output(['tasklist','/FO','CSV','/NH'],creationflags=subprocess.CREATE_NO_WINDOW).decode('gbk',errors='replace').lower()
    if any(n in process_list for n in ['pccae_cpu.exe','pccae_gpu.exe','a0_femanalysis.exe']):raise RuntimeError('A native solver is running')
    lock=Path('D:/IIIDIR.regression.lock');stream=lock.open('x');stream.write(str(os.getpid()));stream.close()
    originals={p:p.read_bytes() if p.exists() else None for p in [Path('D:/IIIDIR.DAT'),Path('C:/IIIDIR.DAT')]};rows=[]
    try:
        for mode in [0,1]:
            for method in [1,2,3]:
                name=f'LE_{mode}_{method}';target=output/name;target.mkdir();shutil.copytree(seed/'工程数据',target/'工程数据')
                lines=dat.splitlines();lines[1]=f'{mode} 0.5';lines[2]=str(method);text='\n'.join(lines)+'\n'
                node=clone(template,name);case_id=name
                node['state']={'schema':'SlopeLimitEquilibriumAnalysis.v4','cases':[{'id':case_id,'name':name,'dat':text,'last_job':'','required_factor':1.3,'state':{}}],
                    'current_case':case_id,'legacy_dat':text,'last_job':''};node['children']=[]
                write(target/'工程数据/solver.json',{'module':'Solver','items':[node]})
                log=target/'driver.log';started=time.time()
                with log.open('wb') as f:r=subprocess.run([str(a.driver.resolve()),str(target.resolve()),node['uuid'],'cpu','audit-limit-equilibrium'],env=env,cwd=a.driver.parent,stdout=f,stderr=subprocess.STDOUT,timeout=35,creationflags=subprocess.CREATE_NO_WINDOW)
                report=target/'external-analysis-audit.json';record=read(report) if report.exists() else {'passed':False,'missing_report':True}
                record.update(id=name,method=method,automatic_search=bool(mode),returncode=r.returncode,seconds=round(time.time()-started,2),log=str(log));rows.append(record);print(name,record['passed'],record.get('factor'),flush=True)
        target=output/'block_3d';target.mkdir();shutil.copytree(seed/'工程数据',target/'工程数据')
        node={'uuid':'{11223344-1234-1234-1234-123456789abc}','type':'CaveBlockStabilityAnalysis','title':'块体小模型',
            'state':{'weight':'25','fx':'1','fy':'0','fz':'0','x_min':'0','x_max':'2','y_min':'0','y_max':'1','z_min':'0','z_max':'1'},'children':[]}
        for i,points in enumerate([[(0,0,0),(0,1,0),(2,0,1)],[(0,0,0),(2,0,0),(0,0,1)],[(0,1,0),(0,1,1),(2,1,0)]]):
            state={'fp':'0.577350269','c':'1','rt':'0'}
            for j,p in enumerate(points,1):state.update({f'x{j}':str(p[0]),f'y{j}':str(p[1]),f'z{j}':str(p[2])})
            node['children'].append({'uuid':f'{{22222222-1234-1234-1234-{i:012d}}}','type':'CaveBlockPlane','title':f'滑面{i+1}','state':state})
        write(target/'工程数据/solver.json',{'module':'Solver','items':[node]});log=target/'driver.log'
        with log.open('wb') as f:r=subprocess.run([str(a.driver.resolve()),str(target.resolve()),node['uuid'],'cpu','audit-block-stability'],env=env,cwd=a.driver.parent,stdout=f,stderr=subprocess.STDOUT,timeout=35,creationflags=subprocess.CREATE_NO_WINDOW)
        report=target/'external-analysis-audit.json';record=read(report) if report.exists() else {'passed':False,'missing_report':True}
        record.update(id='block_3d',returncode=r.returncode,log=str(log));rows.append(record);print('block_3d',record['passed'],flush=True)
    finally:
        for p,b in originals.items():
            if b is None:
                if p.exists():p.unlink()
            else:p.write_bytes(b)
        lock.unlink()
        write(output/'results.json',{'cases':rows,'global_directories_restored':all((p.read_bytes() if p.exists() else None)==b for p,b in originals.items())})

if __name__=='__main__':main()

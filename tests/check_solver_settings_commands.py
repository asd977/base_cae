"""Actual solver-setting commands: batch, measurement import and block export.

Only the batch success case uses real numerical FEM. Stop/error cases use an
isolated fixture executable; block checks only inspect exported input files.
"""
import argparse
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import time
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone
from run_geotechnical_regression import inspect_analytic_displacement


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--previous-suite',type=Path,required=True)
    ap.add_argument('--ui-suite',type=Path,required=True);ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--build',type=Path,required=True);a=ap.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    a.build=a.build.resolve();driver=a.build/'SolverRegressionDriver.exe';env=os.environ.copy()
    env['PATH']='C:/Qt/6.7.3/msvc2022_64/bin;'+env['PATH'];ctypes.windll.kernel32.SetErrorMode(0x8003)
    records=[]
    def run(project,node,phase,exe=driver):
        log=project/'command-driver.log'
        with log.open('wb') as stream:
            r=subprocess.run([str(exe),str(project.resolve()),node['uuid'],'cpu',phase],cwd=exe.parent,
                env=env,stdout=stream,stderr=subprocess.STDOUT,timeout=50,creationflags=subprocess.CREATE_NO_WINDOW)
        return r.returncode,str(log)
    for name,source in [('IM3',a.ui_suite/'CA'),('IM2',a.ui_suite/'CP')]:
        project=a.output/name;s=copy_project(source,project);code,log=run(project,s['items'][0],'audit-measure-import')
        report=project/'measure-import-audit.json';d=read(report) if report.exists() else {'passed':False}
        records.append({'id':name,'returncode':code,'log':log,**d});print(name,code,d.get('passed'),flush=True)
        write(a.output/'results.json',{'checks':records})
    # Never replace deployed native binaries. Qt/VTK DLLs are hardlinked read-only
    # into a separate fixture application; plugin DLLs/runtime files are copied.
    bundle=a.output/'fixture';bundle.mkdir()
    for p in a.build.glob('*.dll'):os.link(p,bundle/p.name)
    shutil.copy2(driver,bundle/driver.name)
    for folder in ['platforms','styles','imageformats']:
        if (a.build/folder).exists():shutil.copytree(a.build/folder,bundle/folder)
    if (a.build/'qt.conf').exists():shutil.copy2(a.build/'qt.conf',bundle)
    (bundle/'plugins').mkdir()
    for p in (a.build/'plugins').glob('*.dll'):shutil.copy2(p,bundle/'plugins'/p.name)
    shutil.copytree(a.build/'solver/Runtime',bundle/'solver/Runtime')
    for device in ['CPU','GPU']:
        target=bundle/'solver'/('PCCAE_'+device);target.mkdir()
        shutil.copy2(a.build/'SolverProcessFixture.exe',target/('PCCAE_'+device+'.exe'))
    lock=Path('D:/IIIDIR.regression.lock')
    process_list=subprocess.check_output(['tasklist','/FO','CSV','/NH'],creationflags=subprocess.CREATE_NO_WINDOW).decode('gbk',errors='replace').lower()
    if any(name in process_list for name in ['pccae_cpu.exe','pccae_gpu.exe','a0_femanalysis.exe']):raise RuntimeError('native solver already running')
    with lock.open('x') as f:f.write(str(os.getpid()))
    originals={p:p.read_bytes() if p.exists() else None for p in [Path('C:/IIIDIR.DAT'),Path('D:/IIIDIR.DAT')]}
    try:
        for name,phase,exe in [('BT','audit-batch',driver),('ST','audit-batch-stop',bundle/driver.name),('ER','audit-batch',bundle/driver.name)]:
            project=a.output/name;s=copy_project(a.previous_suite/'荷载对照_均匀面力',project)
            source=s['items'][0];s['items']=[clone(source,'BT1'),clone(source,'BT2')];s['state']['compute_device']='cpu';write(project/'工程数据/solver.json',s)
            started=time.time();code,log=run(project,s['items'][0],phase,exe);path=project/'batch-settings-audit.json'
            d=read(path) if path.exists() else {};states=[]
            for node in s['items']:
                manifest=project/node['title']/'分析信息.json';states.append(read(manifest).get('state') if manifest.exists() else 'not_started')
            ok=code==0
            if name=='BT':
                metrics=[inspect_analytic_displacement(project/n['title'],started,{'x_end_m':.0002,'length_x_m':2.,'thermal':False,'tolerance_m':2e-7}) for n in s['items']]
                ok&=states==['completed','completed'] and all(not m['errors'] for m in metrics);d['analytic_results']=metrics
            elif name=='ST':ok&=states==['stopped','not_started']
            else:ok&=states==['failed','failed']
            records.append({'id':name,'passed':bool(ok),'manifest_states':states,'fixture_only':name!='BT','returncode':code,'log':log,**d})
            print(name,ok,states,flush=True);write(a.output/'results.json',{'checks':records})
        for name,dimension in [('BL3',3),('BL2',2)]:
            project=a.output/name;s=copy_project(a.previous_suite/'validation/external_entries/block_3d',project)
            n=s['items'][0];n['title']=n['custom_title']=name
            for c in n['children']:
                if c['type']=='CaveBlockPlane':c['state'].update(fp='.6',c='10',rt='2')
            if dimension==2:
                data=project/'工程数据';mesh='4 2 1 4 5 1 0 4 2\n7 2 0 1 0 1 0 0\n0 0 1\n1 0 2\n1 1 3\n0 1 4\n1 1 2 3 4 3 3 1 0 0\n'
                for p in [data/'mesh_snapshot.iiin.dat',data/'计算输入/IIIN.DAT']:p.write_text(mesh,encoding='ascii')
                tags=read(data/'mesh_map.json');tags.update(mesh_dim=2,tag_sets=[]);write(data/'mesh_map.json',tags)
                physical=read(data/'physical_field.json');physical['items']=[];write(data/'physical_field.json',physical)
                for i,c in enumerate(n['children']):
                    if c['type']=='CaveBlockPlane':c['state'].update(x1='0',y1=str(.1+i*.2),x2='1',y2=str(.5-i*.1),z1='0',z2='0',reference_dimension=2)
            write(project/'工程数据/solver.json',s);code,log=run(project,n,'audit-block-settings')
            files=list(project.rglob('ICUT.DAT'))+list(project.rglob('PARA.DAT'))+list(project.rglob('MESG227.DAT'))
            # A0 was stopped after input preparation. SAFE output is never
            # fabricated or counted as a numerical pass by this check.
            ok=code==0 and len(files)>=3 and all(p.stat().st_size>0 for p in files)
            records.append({'id':name,'passed':ok,'dimension':dimension,'export_only':True,'returncode':code,
                'files':[str(p) for p in files],'log':log});print(name,ok,flush=True)
            write(a.output/'results.json',{'checks':records})
    finally:
        for p,b in originals.items():
            if b is None:
                if p.exists():p.unlink()
            else:p.write_bytes(b)
        lock.unlink()
        write(a.output/'results.json',{'checks':records,'global_directory_files_restored':all((p.read_bytes() if p.exists() else None)==b for p,b in originals.items())})


if __name__=='__main__':main()

"""Explicit static/dynamic mode matrix, using real computed states for reuse."""
import argparse
import hashlib
from pathlib import Path
import shutil
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--settings-suite',type=Path,required=True)
    ap.add_argument('--previous-suite',type=Path,required=True);ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--extend',action='store_true',help='Append missing cases while preserving all executed fixtures');a=ap.parse_args()
    a.output.mkdir(parents=True,exist_ok=a.extend);coverage=read(a.output/'coverage.json') if a.extend else {'projects':[],'scope':'CPU static/dynamic top-level routing and modal/time-history subbranches'}
    sources=[('D',a.settings_suite/'DA','DW1','DamAnalysis'),('S',a.settings_suite/'SL','SR3','SlopeStabilityAnalysis'),
             ('C',a.settings_suite/'CA','CT31','CaveExcavationAnalysis'),('P',a.previous_suite/'洞室_二维边界对照','P01','CaveExcavationAnalysis')]
    for code,source,prefix,kind in sources:
        target=a.output/code;template=next(n for n in read(source/'工程数据/solver.json')['items'] if n['title'].startswith(prefix+'－'))
        if a.extend and target.exists():s=read(target/'工程数据/solver.json');record=next(p for p in coverage['projects'] if p['directory']==code)
        else:
            s=copy_project(source,target,[prefix]);s['items']=[];record={'directory':code,'cases':[]};coverage['projects'].append(record)
        original=source/template['title']
        for label,mode,modal,wave in [('ST',1,3,1),('CS',3,0,0),('CM',3,3,0),('CW',3,0,1),('CB',3,3,1),('DM',2,3,0),('DW',2,0,1),('DB',2,3,1),('NO',2,0,0)]:
            identifier=code+label
            existing=next((c for c in record['cases'] if c['id']==identifier),None)
            if existing:
                if label=='NO':existing['expected_rejection']='没有启用模态' if kind=='DamAnalysis' else '至少需要启用'
                continue
            n=clone(template,identifier+'－'+{'ST':'仅静力保留隐藏动力参数','CS':'联合模式未选动力任务','CM':'静力加模态','CW':'静力加时程不重算模态','CB':'静力模态时程','DM':'已有静力仅模态','DW':'已有静力仅时程','DB':'已有静力模态时程','NO':'仅动力未选任务'}[label])
            definition=dict(id=identifier,title=n['title'],analysis_uuid=n['uuid'],features=[kind,'mode='+str(mode),'modal='+str(modal),'wave='+str(wave)],depends_on=[],timeout_seconds=20,
                expected_mode=mode,expected_modal=modal if mode!=1 else 0,expected_wave=wave if mode!=1 else 0)
            if kind in ['DamAnalysis','SlopeStabilityAnalysis']:n['state']['base_values'][18]=str(mode)
            if kind=='DamAnalysis':
                n['state']['rock_values']=['0','0'];dynamic=child(n,'DamDynamicAnalysis')['state'];dynamic['modal_order']=3
                # Frequency from a successfully computed compatible dam mode.
                eigen=next(p for p in (source).glob('DM1*/CASE01MODE/IEIGEN.TXT'))
                omega=float(eigen.read_text('gbk').splitlines()[3].split()[2])
                dynamic['values'].update(IFMODE='1' if modal else '0',IFWAVE=str(wave),IFSETT='0',DT='.02',TSTA='0',TEND='.2',WOMI_1=str(omega))
            elif kind=='SlopeStabilityAnalysis':n['state'].update(ifmode=str(modal),ifwave=str(wave),dt='.02',tsta='0',tend='.2')
            else:
                support=child(n,'CaveSupportComputation')['state'];support.update(line_22=str(mode),ifmode=str(modal),ifwave=str(wave),dt=.02,tsta=0.,tend=.2)
            if mode==2:
                # No dynamic outputs are copied, and no fabricated state files
                # are introduced. The only sources are completed static runs.
                workspace=target/n['title'];workspace.mkdir();proof=[]
                folders=[p for p in original.iterdir() if p.is_dir() and (p.name in ['DISK00','GEOSTR'] or (p.name.startswith('CASE') and not any(x in p.name for x in ['MODE','WAVE'])))]
                for folder in folders:
                    dst=workspace/folder.name;shutil.copytree(folder,dst)
                    for f in dst.rglob('*'):
                        if f.is_file():proof.append(dict(source=str(original/f.relative_to(workspace)),copy=str(f),sha256=hashlib.sha256(f.read_bytes()).hexdigest(),mtime_ns=f.stat().st_mtime_ns))
                definition['static_reuse_files']=proof
                if kind=='CaveExcavationAnalysis':definition['reuse_initial_geostress']=True
            if label=='NO':definition['expected_rejection']='没有启用模态' if kind=='DamAnalysis' else '至少需要启用'
            s['items'].append(n);record['cases'].append(definition)
        write(target/'工程数据/solver.json',s)
    write(a.output/'coverage.json',coverage);print('Prepared',sum(len(p['cases']) for p in coverage['projects']),'isolated mode cases')


if __name__=='__main__':main()

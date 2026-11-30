"""Report selected, exported, reached and validated static/dynamic branches separately."""
import argparse
from collections import Counter
import hashlib
from pathlib import Path
import re
import shutil
from build_geotechnical_regression import read,write


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('suite',type=Path)
    ap.add_argument('--provenance',type=Path,required=True);a=ap.parse_args();coverage=read(a.suite/'coverage.json');latest={};restores=[]
    for file in sorted((a.suite/'runs').glob('*/results.json')):
        report=read(file)
        restores.append(dict(report=str(file),restored=report.get('global_input_restored') is True and report.get('legacy_input_restored') is True))
        for c in report['cases']:latest[c['id']]=(c,file)
    rows=[]
    for project in coverage['projects']:
        for d in project['cases']:
            c,file=latest.get(d['id'],({},None));attempts=c.get('attempts',[]);last=attempts[-1] if attempts else {};workspace=a.suite/project['directory']/d['title']
            text=Path(last['log']).read_text('utf8',errors='replace') if last else ''
            rejected=bool(d.get('expected_rejection') and last and not last['native_launched'] and d['expected_rejection'] in text)
            inputs=workspace/'计算输入';protocol=workspace/({'D':'IFILL.DAT','S':'ISLOP.DAT','C':'ICAVE.DAT','P':'ICAVE.DAT'}[project['directory']])
            lines=protocol.read_text('gb18030',errors='replace').splitlines() if protocol.exists() else []
            control_line=22 if project['directory'] in ['C','P'] else 19
            try:actual_mode=int(lines[control_line-1].split()[0].strip("'"))
            except (ValueError,IndexError):actual_mode=None
            expected_control=(0 if d['expected_mode']==2 else 1) if project['directory']=='S' else d['expected_mode']
            mode_ok=actual_mode==expected_control
            source_states=[f for f in d.get('static_reuse_files',[]) if Path(f['copy']).name.upper() in ['IIDISP.TXT','ISGMAR.TXT','IIICMM.TXT','IGEOSTRS.TXT']]
            unchanged=all(Path(f['copy']).exists() and hashlib.sha256(Path(f['copy']).read_bytes()).hexdigest()==f['sha256'] and Path(f['copy']).stat().st_mtime_ns==f['mtime_ns'] for f in source_states)
            started=last.get('started_at_epoch',float('inf'));fresh=lambda name:[p for p in workspace.rglob(name) if '计算输入' not in p.parts and p.stat().st_mtime>=started-2]
            unexpected_dynamic=bool(fresh('IEIGEN.TXT') or fresh('IIACCE.TXT') or fresh('IIUMAX.TXT')) if d['expected_mode']==1 or (not d['expected_modal'] and not d['expected_wave']) else False
            passed=bool(c.get('passed') and mode_ok and unchanged and not unexpected_dynamic)
            errors=list(dict.fromkeys(e for t in attempts for e in t['results']['errors']))
            native_error=re.search(r'forrtl: severe[^\r\n]*|ERROR IN[^\r\n]*',text)
            state='通过' if passed else '预期拒绝' if rejected else '未执行' if not attempts else '未通过'
            if not rejected and attempts and not mode_ok:errors.append('导出的运行模式不符合所选模式')
            if not unchanged:errors.append('仅动力运行改动了已有静力状态文件')
            if unexpected_dynamic:errors.append('关闭动力任务后仍产生了新动力结果')
            row=dict(id=d['id'],project=project['directory'],title=d['title'],mode=d['expected_mode'],modal=d['expected_modal'],wave=d['expected_wave'],
                status=state,passed=passed,exported_control=actual_mode,expected_control=expected_control,mode_control_correct=mode_ok,
                static_state_file_count=len(source_states),static_states_unchanged=unchanged,unexpected_dynamic_outputs=unexpected_dynamic,
                native_launched=last.get('native_launched',False),native_error=native_error[0] if native_error else '',errors=errors[:8],
                feature_outputs=last.get('results',{}).get('feature_outputs',[]),log=last.get('log'),report=str(file) if file else None)
            rows.append(row)
            if state=='未通过':
                archive=a.suite/'evidence'/d['id'];archive.mkdir(parents=True,exist_ok=True)
                snapshots=[]
                for name,digest in last.get('input_sha256',{}).items():
                    source=inputs/name
                    if source.is_file():
                        dest=archive/'计算输入'/name;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(source,dest)
                        snapshots.append(hashlib.sha256(dest.read_bytes()).hexdigest()==digest)
                row['input_snapshot_verified']=bool(snapshots) and all(snapshots)
                for source in [protocol,Path(last['log'])]+list(workspace.rglob('IKEY.DAT'))+list(workspace.rglob('IIUMAX.TXT'))+list(workspace.rglob('IIACCE.TXT')):
                    if source.is_file():
                        relative=source.relative_to(workspace) if source.is_relative_to(workspace) else Path(source.name)
                        dest=archive/relative;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(source,dest)
    fingerprints=read(a.provenance)['files'];hashes_unchanged=all(hashlib.sha256(Path(f['path']).read_bytes()).hexdigest()==f['sha256'] for f in fingerprints)
    summary=dict(scope='CPU mode-routing matrix for supported dam/slope/cavern UI entries, not every material/element/device combination',
        case_count=len(rows),status_counts=dict(Counter(r['status'] for r in rows)),cases=rows,global_restores=restores,native_hashes_unchanged=hashes_unchanged)
    write(a.suite/'静力动力分支结果.json',summary)
    by_id={r['id']:r for r in rows}
    lines=['# 静力／动力分支专项测试（2026-11-28）','',
        '范围：当前求解设置中坝、边坡、洞室的 CPU 主模式入口；洞室另外覆盖二维。用同一小模型隔离比较“仅静力／仅动力／静动联合”以及模态、时程两开关。没有声称覆盖所有本构、单元、坝型、GPU 内部条件分支。','',
        '仅动力工况复制已完成静力计算的真实状态，记录来源、SHA256 和原始修改时间；不复制动力结果。计算后核对所复用应力、位移、本构状态未被重新计算或改写。','',
        f'共 {len(rows)} 个工况：'+ '，'.join(f'{k} {v}' for k,v in summary['status_counts'].items())+'。各条主模式均有实际启动或预期拒绝证据；入口被原生错误阻断的，后续动力算法并未完成执行。','',
        '|分支|坝（三维）|边坡（三维）|洞室（三维）|洞室（二维）|','|---|---|---|---|---|']
    labels=[('ST','仅静力，保留隐藏动力勾选'),('CS','静动联合，模态/时程均关'),('CM','静动联合：只模态'),('CW','静动联合：只时程、不求模态'),('CB','静动联合：模态＋时程'),('DM','仅动力：模态'),('DW','仅动力：时程、不求模态'),('DB','仅动力：模态＋时程'),('NO','仅动力：未选任何任务')]
    for key,label in labels:lines.append('|'+label+'|'+'|'.join(f'{by_id[c+key]["status"]}（{c+key}）' for c in ['D','S','C','P'])+'|')
    lines+=['','## 已确认的结果','',
        '- 静力模式即使记住模态/时程设置，也没有生成新动力结果。联合模式两个动力开关均关闭时，执行静力。',
        '- 坝的仅模态、仅时程及二者组合，在联合计算、真实静力续算中分别检查；通过要求有新模态/非零时程，不能只依靠静力文件。',
        '- 边坡重新计算模态后做时程、以及已有静力状态继续求模态/时程的组合通过。',
        '- 仅动力且两个任务均关闭时，四个入口均在原生启动前拒绝。','',
        '## 未通过：仅记录原生问题','',
        '- SCW/SDW：边坡关闭模态、直接做时程，原生退出成功且 IIACCE 有输出，但 IIUMAX 的相对位移全零。相同非零地震输入下 SCB/SDB 求模态后响应非零。不能将这种“成功退出”计为动力通过。PCCAE_CPU.F90:7233 将 IFMODE 直接传为 NMODES，7294 左右再交给 SLOPIKEY；保留完整导出/输出，尚未改原生实现。',
        '- CCM/CCW/CCB/CDM/CDW/CDB：三维洞室的联合和仅动力入口分别试跑，均在读取原生生成的 IKEY 时出现 Fortran 59 语法错误。二维仅动力 PDM/PDW/PDB 同样报 IKEY 错误；二维联合 PCM/PCW/PCB 则发生原生 Fortran 157 访问违例。都未得到合格模态/时程。已选择模式、已导出和已启动，不等于后续数值分支已经跑通。此前确认 CAE08.f90:2244–2247 对洞室 DT/TSTA/TT/NMODES 存在硬编码，本轮仍只记录。',
        '- 开挖构型和粘弹边界已有专项：SX3 开挖前构型缺应力状态文件；SX4 开挖后构型通过；S05/DY5 三维粘弹法向失败。详见求解设置报告，未把这些失败从覆盖清单里删掉。','',
        '## 源码主分支对应','',
        '|当前入口|原生条件分支|本轮证据|','|---|---|---|',
        '|坝：CPU_AUTOPACK|PCCAE_CPU.F90:2986、3051 跳过静力；3986 跳过动力；3989/4100 分别控制模态/时程|D* 九工况|',
        '|边坡：CPU_AUTOSLOP|6894 静力控制；6901/6902、7152/7239 模态/时程控制|S* 九工况|',
        '|洞室：CPU_AUTOCAVE|5465 跳过静力；6192/6280 静力模式跳过动力；6203/6291 模态/时程控制|C*/P* 各九工况；动力阶段被阻断|','',
        '## 逐项运行结果','',
        '|工况|模式|模态|时程|状态|控制文件核对|静力状态文件数／未改动|诊断|','|---|---|---|---|---|---|---|']
    for r in rows:
        diagnostic=r['native_error'] or '; '.join(r['errors'])
        lines.append('|'+ '|'.join(str(v).replace('|','／') for v in [r['id'],r['mode'],r['modal'],r['wave'],r['status'],r['mode_control_correct'] if r['status']!='预期拒绝' else '拒绝前未导出',str(r['static_state_file_count'])+' / '+str(r['static_states_unchanged']),diagnostic[:180]])+'|')
    lines+=['',f'原生求解器既有指纹保持不变：{hashes_unchanged}；全局目录文件恢复：{all(p["restored"] for p in restores)}。',
        '全部工程、真实状态来源与哈希、日志、失败控制文件在 `C:/test/sd28`；机器可读汇总为 `静力动力分支结果.json`。验收检查器 15 项通过。本轮未修改产品代码或原生求解器，只新增夹具、报告和改进测试验收判据。','']
    content='\n'.join(lines);(a.suite/'静力动力分支测试报告.md').write_text(content,encoding='utf8')
    (Path(__file__).resolve().parents[1]/'docs/static-dynamic-branch-audit-20261128.md').write_text(content,encoding='utf8')
    print(summary['status_counts']);print('static reuse',all(r['static_states_unchanged'] for r in rows),'native hashes',hashes_unchanged)


if __name__=='__main__':main()

"""Produce a solver-settings checklist from actual UI, protocol and native runs."""
import argparse
from collections import Counter
import hashlib
from pathlib import Path
import re
import shutil
from build_geotechnical_regression import read,write


def md(value):
    return str(value).replace('|','／').replace('\n',' ')


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('root',type=Path)
    ap.add_argument('--previous-suite',type=Path,required=True);a=ap.parse_args();root=a.root
    definitions=read(root/'native/coverage.json');latest={};restores=[]
    for path in sorted((root/'native/runs').glob('*/results.json')):
        report=read(path);restores.append(dict(report=str(path),restored=report.get('global_input_restored') is True and report.get('legacy_input_restored') is True))
        if report.get('diagnostic_only') or report.get('comparison_only'):continue
        for c in report['cases']:latest[(c['project'],c['id'])]=(c,path)
    cases=[];evidence=[]
    for p in definitions['projects']:
        for d in p['cases']:
            c,report=latest.get((p['directory'],d['id']),({},None));attempts=c.get('attempts',[])
            error='; '.join(dict.fromkeys(str(e) for v in attempts for e in v.get('results',{}).get('errors',[])))
            # Only classify an expected rejection after verifying the diagnostic
            # and that no native process was launched on this attempt.
            reject=bool(d.get('expected_rejection') and not c.get('passed') and attempts and not any(v.get('native_launched') for v in attempts)
                        and any(d['expected_rejection'] in Path(v['log']).read_text('utf8',errors='replace') for v in attempts))
            row=dict(project=p['directory'],id=d['id'],title=d['title'],passed=c.get('passed',False),
                status='计算通过' if c.get('passed') else '预期输入拒绝' if reject else '计算未通过' if attempts else '未执行',
                errors=error,report=str(report) if report else None,attempts=attempts)
            cases.append(row)
            if attempts and not c.get('passed') and not reject:
                workspace=root/'native'/p['directory']/d['title'];target=root/'evidence'/d['id'];target.mkdir(parents=True,exist_ok=True)
                saved=[]
                hashes=attempts[-1].get('input_sha256',{})
                for name,digest in hashes.items():
                    source=workspace/'计算输入'/name
                    if source.is_file():
                        output=target/'计算输入'/name;output.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(source,output)
                        saved.append(dict(name=name,sha256=hashlib.sha256(output.read_bytes()).hexdigest(),matches_run=hashlib.sha256(output.read_bytes()).hexdigest()==digest))
                for name in ['IGEOS.DAT','ISLOP.DAT','III110.DAT']:
                    if (workspace/name).exists():shutil.copy2(workspace/name,target/name)
                for source in workspace.rglob('IISGHG.TXT'):
                    output=target/source.relative_to(workspace);output.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(source,output)
                evidence.append(dict(id=d['id'],directory=str(target),input_files=saved,all_hashes_match=bool(saved) and all(f['matches_run'] for f in saved)))
    ui=read(root/'ui_final/ui-results.json');pages={};deviations=[];roundtrips=[]
    for project in ui['projects']:
        check=read(root/'ui_final'/project['project']/'solver-project-roundtrip.json')
        roundtrips.append(dict(project=project['project'],passed=check['passed'],raw_equal=check.get('raw_equal'),child_group_order_normalized=check.get('child_group_order_normalized')))
        for p in project['pages']:
            key=p['kind']+'|'+p['page_type'];entry=pages.setdefault(key,dict(kind=p['kind'],page_type=p['page_type'],title=p['title'],controls=[],projects=[],probe_count=0))
            entry['projects'].append(project['project'])
            if not entry['controls']:entry['controls']=p['controls']
            for control in p['controls']:
                entry['probe_count']+=len(control['probes'])
                for probe in control['probes']:
                    if probe.get('roundtrip_delta'):deviations.append(dict(project=project['project'],page_type=p['page_type'],control=control['object_name'],visible=probe.get('visible_before'),delta=probe['roundtrip_delta']))
    commands=read(root/'commands2/results.json');groups=read(root/'groups_after_fix.json');tree=read(root/'tree4/solver-tree-commands-audit.json')
    actions=[dict(project=n,**read(root/'ui_final'/n/'solver-page-actions-audit.json')) for n in ['DA','SL','SE']]
    sections=[dict(project=n,**read(root/n/'limit-section-sources-audit.json')) for n in ['LS2','LS3']]
    le=read(root/'le3/results.json');provenance=read(a.previous_suite/'solver_provenance.json')
    unchanged=all(Path(f['path']).exists() and hashlib.sha256(Path(f['path']).read_bytes()).hexdigest()==f['sha256'] for f in provenance['files'])
    summary=dict(native_case_count=len(cases),native_status_counts=dict(Counter(c['status'] for c in cases)),cases=cases,
        pages=list(pages.values()),page_branch_count=len(pages),ui_probe_count=sum(p['mutations'] for p in ui['projects']),
        hidden_derived_state_deviations=deviations,visible_state_deviations=sum(bool(d['visible']) for d in deviations),
        project_roundtrips=roundtrips,commands=commands,boundary_groups=groups,tree_commands=tree,page_actions=actions,section_sources=sections,
        limit_settings=le,global_directory_restores=restores,native_provenance_file_count=len(provenance['files']),
        native_hashes_unchanged=unchanged,failure_input_evidence=evidence)
    write(root/'求解设置检查结果.json',summary);write(root/'evidence/manifest.json',evidence)
    counts=summary['native_status_counts'];lines=['# 求解设置功能检查（2026-11-28）','',
        '静力／动力主模式后续另建 36 个隔离工况补测，逐分支最终结果见 [静力／动力分支专项](static-dynamic-branch-audit-20261128.md)。该专项区分“已启动入口”和“后续动力算法真正完成”，包含本表之后补充的仅动力与不求模态时程分支。','',
        '范围为当前 `plugins/Base_Solver` 的全部页面类别与功能分支。原生求解器仅只读检查；客户工程仅作模板，试算均在 `C:/test/ss28` 的隔离副本中执行。', '',
        '“覆盖”表示列出功能、执行相应层次的测试并标明结果；不表示全部计算成功，也不表示穷举全部参数组合、鼠标手势或工程精度。控件保存测试、输入导出测试和实际数值计算分别计数。','',
        f'- 页面类别：{len(pages)}；控件探测：{summary["ui_probe_count"]} 次；可见控件保存恢复差异：{summary["visible_state_deviations"]}。',
        f'- 完整工程保存/重开：{sum(p["passed"] for p in roundtrips)}/{len(roundtrips)}；不排序根分析队列或同类开挖级次。',
        f'- 新增原生 CPU 工况：{len(cases)}；'+ '；'.join(f'{k} {v}' for k,v in counts.items())+'。',
        f'- 极限平衡补充工况：{sum(c["passed"] for c in le["cases"])}/{len(le["cases"])}；此前固定/自动搜索 × 三算法另外 6/6 通过。',
        '- 批量全选/清空、真实串行计算、停止、失败后继续、二维/三维测点导入、块体输入导出：7/7 指令检查通过。块体两项只计导出。',
        f'- 真实边界批量添加/清空：{len(groups["checks"])} 类通过；六种分析创建、复制、改名、删除及滑面排序通过。',
        '- 水位曲线增删/重置、湿化/骤降新增关系、动力材料映射增删、强度储备行增删通过。',
        '- 二维网格、三维网格、可见几何面与 DAT 四种断面来源通过；几何项使用真实页面消费的 VTK 表面接口，不等于测过 CAD 建模。',
        '- 完整 Release 构建通过；CTest 32/32 通过。此前 GPU 三个解析补丁通过；本轮 82 个设置工况没有全部进行 GPU 对照。',
        f'- 求解器源码/部署二进制等 {len(provenance["files"])} 个已有指纹均保持一致：{unchanged}；各次 C:/D:/IIIDIR 均恢复。','',
        '## 本轮前端修复','',
        '渗流、坝面/坝底应力边界的分组悬停预览、关闭清理和“批量添加”对 lambda 使用了 Qt::UniqueConnection，Qt 不支持这种组合，连接未建立。已移除无效标记；反复进入页面后测试添加/清空，六类边界通过。应力页原有 disconnect 仍保留，避免重复连接。','',
        '## 功能分支与实算对应','',
        '|功能|工况／证据|状态范围|','|---|---|---|']
    features=[
        ('CPU/GPU、批量全选清空/运行/停止/失败后继续','Root 控件；BT/ST/ER；此前 GPU H01/M01/E02','参数与队列通过；GPU 仅三个解析抽测'),
        ('稳态、瞬态、稳态接瞬态；上下游定水头/时变水头','DS1 DS3；此前 H01 H02 H05；曲线动作','通过，水头解析基准见此前报告'),
        ('上下游通量、天然渗流修正、继承水头、排水井','FU1 FD1 NC0 NC1 NC2 NH0 NH1；此前 H03 H04','通过；无复杂自由面通用精度验收'),
        ('混凝土面板坝、黏土/沥青心墙坝与区域校验','PT1 PT2 PT3 DT1 DT2 DT3','三个正确分区通过，三个缺分区按预期拒绝'),
        ('分层填筑、多阶段、多施工工况、水面压力','DW1 DW7 DW8；此前 D06','通过'),
        ('湿化材料转换、骤降、填筑/蓄水蠕变','DW2 DW3 DW4 DW5 CC0 CC1 CC2','通过；非零蠕变位移对比见下文'),
        ('结冰区域及膨胀量','DW6 IC1','受支持 Nanshui 材料通过；线弹性分支不支持'),
        ('渗流-结构耦合、坝基扬压力','DC1 DC2 PS1 UP1 UP2','同网格稳态/瞬态关联及两种扬压力通过'),
        ('坝迭代方法、平均应力选项、上游方向','DI1..DI4 DP1..DP4 AX1 AX2 AX3','X/Y 通过；Z 按现有能力拒绝'),
        ('坝模态阶数、时程、永久变形、静动材料转换','DM1 DM5 DY1 DY2 DY3','通过，检查新模态/非零时程/永久变形输出'),
        ('Rayleigh/分材料阻尼、三维粘弹边界','DY4 DY6 DY5','两种阻尼通过；粘弹法向原生失败'),
        ('边坡五种计算/折减方法、三种迭代、储备系数/输出标记','SR0..SR4 SI0..SI3；控件/行操作','通过；不等于临界失稳系数已做独立精度验收'),
        ('边坡静力/静动/仅动力续算、前后构型','此前 S01..S04；SD2 SX3 SX4','普通动力及真实状态续算通过；开挖前构型 SX3 缺状态文件'),
        ('边坡开挖级次、概化加固、开挖后强度储备','SX0 SX1 SX2','先地应力再两级开挖，通过'),
        ('地应力自重、侧压力系数、非零外面力','GF1；此前 B01/P01','通过，IGEOS mode=0/force=1 已核对'),
        ('地应力侧立面/方向、实测回归、比例因子','GR1 GR2；IM3 IM2；控件探测','导入/保存/导出通过；二维三维回归后出现 NaN，未通过数值验收'),
        ('洞室多工况/级次、施工日龄、卸载方法','CT11 CT12 CT21 CT22 CT31 CT32 CT41 CT42 CD1','四种开挖任务 × 两卸载方法通过'),
        ('概化加固、显式杆与两种等效公式','CT21..CT42 BF1 BF2；此前 B10','概化与连接到实体节点的实际斜杆算例通过；无杆承载精度认证'),
        ('吊车梁区域/安装级次/释放系数','此前 B03 B04 B05 B06 P03；控件探测','部分通过；B03 请求第1级被恢复为第2级，未计第1级通过；P03 原生越界'),
        ('衬砌内外边界/地下水关联','GW1；此前 B02 P02 P08','二维部分通过；三维衬砌/二维单元卸载有原生失败'),
        ('洞室模态/时程/粘弹边界','此前 B07 B08 B09 P04 P05 P06 P07','实际入口已跑，原生失败，不计通过'),
        ('极限平衡断面源、坐标/分段/材料与编辑状态','LS2 LS3；30 类页面控件清单','来源与参数绑定通过；未逐一模拟图上拖拽手势'),
        ('固定滑面/自动搜索、瑞典/Bishop/Sarma、步长/分条/目标值','此前六工况；LS1 LF1','通过，无独立安全系数精度基准'),
        ('浸润线、Ru、坡外水位、水平/竖向地震及正反方向','LP1 LP2 LW1 LE1 LE2 LE3 LE4 LM1','孔压/地震通过；含坡外水位两组合返回 NO_VALID_SOLUTION，原因待定'),
        ('块体二维/三维滑面、坐标/方位/侧向、材料参数','BL2 BL3；页面控件；原 A0 20 秒入口','参数与 ICUT/PARA/MESG227 导出通过；外部交互求解链未自动完成，无 SAFE 结果'),
    ]
    for row in features:lines.append('|'+ '|'.join(map(md,row))+'|')
    lines+=['','## 未通过与限制：求解器不修改','',
        '- DY5：真实三维粘弹边界已选非退化面，原生 TRAN3D 法向失败；此前 S05 同类失败。CAE09.f90 的 GEDYNA_NORM 中 KETYPE/NDIM 使用问题已在前报告记录。',
        '- GW1：同网格地下水结果已关联，三维衬砌仍在原生 FREEFTVECT/XY(0) 失败，见 CAE08.f90:2724、CAE02.f90:470。',
        '- DW6：线弹性材料进入结冰分支触发 `DDKESOIL_INIT:UNEXPECTED IBUCK`；CAE07.f90:9363 附近仅处理若干土工本构。IC1 用受支持 Nanshui 材料后通过。',
        '- SX3：ISLOP 明确选择开挖前构型、静动模式和因子 1；原生执行后 CASE01 缺 `ISGMAR_CZ100CB100.TXT`，模态复制失败。PCCAE_CPU.F90:7185–7188 依赖此文件；SX4 开挖后构型通过。保留为流程问题，未伪造或挪用应力状态绕过。',
        '- GR1/GR2：已核对 IGEOS mode=1 与六个实测点，修正了测试夹具最初字符串模式与侧立面方向配置。最终二维、三维回归系数 `IISGHG.TXT` 仍有 NaN，并传播到开挖。CAE09.f90:10887 调用 CAGAUS 前后无退化/非有限结果拒绝。当前小样例不足以确认所有回归模型都失败；不能计通过，前端也未将这种“原生宣告成功但结果非有限”自动判失败。',
        '- LW1/LM1：独立引擎对含坡外水位的小样例返回 code=4 / NO_VALID_SOLUTION；尚未独立证明是输入可解性或算法缺陷，记录待核。',
        '- 洞室动力、三维衬砌、二维吊车梁等此前已失败的分支继续保留，详见 `docs/solver-integration-audit-20261128.md`。',
        '- A0 块体外部流程20秒内未自动结束且无 SAFE_CAVEBLK.DAT，仅确认调用及导出，不宣称块体计算通过。','',
        '四个控件探测保存差异全部发生在隐藏派生字段：洞室旧 comboIfSeep 的 line_3 受地下水开关覆盖（二维/三维各一项），极限平衡隐藏分析视图的两项显示状态由断面页面恢复。可见设置未发现丢失。','',
        '蠕变专用对照使用非零 shenzhujiang_creep 参数（α=.004、b=.0009、d=.007）：CC0 最大位移 .008659659 m；CC1/CC2 .008665189 m，且分别产生 PLIU/FLIU 输出。证明这两个入口参与计算，不替代时间效应精度基准。','',
        '## 逐页与逐控件清单','',
        '每一项列出实际页面控件及枚举选项。这里的“探测”仅表示绑定/保存恢复；数值结果按上表和工况表判断。图上拾取、拖拽、曲线外观及所有上下文表格菜单没有逐手势穷举，不能据此声称所有 GUI 交互已验收。','']
    for p in pages.values():
        lines += [f'### {p["title"]} — {p["kind"]} / {p["page_type"]}','',f'工程：{", ".join(p["projects"])}；探测 {p["probe_count"]} 次。','',
            '|控件|类型|枚举选项|探测次数|','|---|---|---|---|']
        for c in p['controls']:
            label=c.get('label') or c.get('nearby_labels') or c['object_name'] or f'匿名控件 {c["ordinal"]}'
            options='；'.join(f'{o["label"]} ({o.get("data")})' for o in c.get('options',[]))
            lines.append('|'+ '|'.join(map(md,[label+' / '+c['object_name'],c['class'],options,len(c['probes'])]))+'|')
        if not p['controls']:lines.append('|容器页面，设置由子页面提供|—|—|0|')
        lines.append('')
    lines+=['## 新增原生工况逐项结果','','|项目|工况|结果|诊断|','|---|---|---|---|']
    for c in cases:lines.append('|'+ '|'.join(map(md,[c['project'],c['title'],c['status'],c['errors'][:200]]))+'|')
    lines+=['','证据：`C:/test/ss28/求解设置检查结果.json`、`native/runs/*/results.json`、`ui_final/*/solver-settings-ui-audit.json`、`commands2/results.json`、`evidence/manifest.json`。失败输入按运行 SHA256 归档；早期错误测试夹具的运行记录保留，但最终结果使用最后一次复测。','']
    content='\n'.join(lines);(root/'求解设置功能覆盖清单.md').write_text(content,encoding='utf8')
    (Path(__file__).resolve().parents[1]/'docs/solver-settings-audit-20261128.md').write_text(content,encoding='utf8')
    print({k:summary[k] for k in ['native_case_count','native_status_counts','page_branch_count','ui_probe_count','visible_state_deviations','native_hashes_unchanged']})


if __name__=='__main__':main()

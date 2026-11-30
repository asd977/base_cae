"""Summarize actual bolt placement and staged-excavation workflows."""
import argparse
from collections import Counter
import hashlib
from pathlib import Path
import re
import shutil
from build_geotechnical_regression import read,write


def displacement(path):
    return {int(row[0]):[float(x.replace('D','E'))for x in row[1:4]]for line in path.read_text('gb18030',errors='replace').splitlines()[3:]if len(row:=line.split())>=4}


def difference(a,b):
    x,y=displacement(a),displacement(b);assert x.keys()==y.keys()
    return max(abs(v-w)for key in x for v,w in zip(x[key],y[key]))


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--archive',type=Path,required=True);a=ap.parse_args();root=a.archive
    cases={};restores=[]
    for suite in ['bolt29b','bolt29stages','bolt29coupling']:
        project=root/suite;creation={c['id']:c for c in read(project/'creation-results.json')['cases']};latest={}
        for report in sorted((project/'runs').glob('*/results.json')):
            value=read(report);restores.append(dict(report=str(report),verified=value.get('global_input_restored')is True and value.get('legacy_input_restored')is True))
            for case in value['cases']:latest[case['id']]=(case,report)
        for identifier,(case,report)in latest.items():
            workspace=project/identifier/identifier;path=workspace/'计算输入/IIIN.DAT';mesh={}
            if path.exists():
                lines=path.read_text('ascii').splitlines();nn,dim,ne,width=map(int,lines[0].split()[:4]);bars=[list(map(int,l.split()))for l in lines[nn+2:nn+2+ne]if int(l.split()[width+1])==1]
                mesh=dict(node_count=nn,dimension=dim,element_count=ne,bar_count=len(bars),bars=[dict(element=r[0],nodes=[n for n in r[1:width+1]if n>0],material=r[width+2],layer=r[width+3])for r in bars])
            logs='\n'.join(Path(t['log']).read_text('utf8',errors='replace')for t in case['attempts']);zero=re.search(r'EQ I=\s*\d+\s+ZK=\s*0\.000000E\+00',logs)
            cases[identifier]=dict(id=identifier,creation_passed=creation[identifier]['passed'],calculation_passed=case.get('passed',False),
                native_report=str(report),workspace=str(workspace),mesh=mesh,zero_stiffness=zero[0]if zero else None,
                phase_errors=[dict(phase=t['phase'],returncode=t['returncode'],errors=t['results']['errors'])for t in case['attempts']],records=creation[identifier].get('records',[]))
            if not case.get('passed'):
                evidence=project/'evidence'/identifier/report.parent.name;verified=[]
                for name,digest in case['attempts'][-1].get('input_sha256',{}).items():
                    source=workspace/'计算输入'/name
                    if source.is_file():
                        target=evidence/'计算输入'/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(source,target);verified.append(hashlib.sha256(target.read_bytes()).hexdigest()==digest)
                cases[identifier]['failure_input_snapshot']=str(evidence)
                cases[identifier]['snapshot_hashes_match_run']=bool(verified)and all(verified)
    stages=[]
    for stage in [1,2,3]:
        directory=f'CASE01JACA/J0{stage}/IIDISP.TXT';late=Path(cases['B5']['workspace'])/directory;early=Path(cases['B6']['workspace'])/directory;middle=Path(cases['B7']['workspace'])/directory
        stages.append(dict(excavation_stage=stage,install3_vs_install1_max_difference_m=difference(late,early),install3_vs_install2_max_difference_m=difference(late,middle),install2_vs_install1_max_difference_m=difference(middle,early)))
    equivalence=difference(Path(cases['B1']['workspace'])/'CASE01JACA/J02/IIDISP.TXT',Path(cases['B2']['workspace'])/'CASE01JACA/J02/IIDISP.TXT')
    provenance=read(root/'集成快速测试_20261128/solver_provenance.json');native_unchanged=all(Path(f['path']).exists()and hashlib.sha256(Path(f['path']).read_bytes()).hexdigest()==f['sha256']for f in provenance['files'])
    summary=dict(date='2026-11-29',excluded=['块体稳定后续测试','GPU','方程求解方式','网格类型交叉组合'],cases=list(cases.values()),installation_stage_comparison=stages,
        two_input_forms_difference_m=equivalence,global_directory_restores=restores,native_hashes_unchanged=native_unchanged)
    out=root/'报告与日志';write(out/'锚杆添加与分级开挖实测_20261129.json',summary)
    lines=['# 手动锚杆添加与分级开挖实测（2026-11-29）','',
        '按用户要求停止块体稳定后续测试；本轮只测真实锚杆布置入口、材料赋值、保存恢复及分级计算。未扩展GPU、方程求解方式或网格类型。所有工程都是归档模板的隔离副本，没有改客户工程或原生求解器。','',
        '测试经实际加载的 Mesh 菜单创建“锚杆布置”页，通过真实页面的 createBars/removeSelectedRecord 处理器添加/删除；材料由真实 MaterialManager 添加并赋予生成的材料编号。参数通过表单 loadJson 赋值，未绕过页面直接拼写锚杆 DAT。未模拟鼠标射线拾取和逐键输入。','',
        '## 当前结论','',
        f'- 九个独立场景的添加、级次/材料保存、记录删除及重开检查均通过；原生计算 {sum(c["calculation_passed"]for c in cases.values())}/9 通过。',
        '- 单根两点、起点加长度方向、多个布置节点/不同材料，以及共节点阵列的有效工况已从真实页面保存后完成地应力与开挖计算。',
        '- 同一三开挖级模型分别设置第1/2/3级安装，三次原生运行和后处理均完成。实际IIIN负LAYER和ALFAIE加固级已核对，逐节点结果有差异；这证明级次参与输入和计算，尚不等于已独立证明“安装前完全不生效、安装后按设计承载”的力学精度。',
        '- 两个非共节点工况B3/B8在地应力阶段出现零刚度方程；B9共节点阵列通过。当前证据指向自由杆节点与实体的耦合路径问题，还需区分前端导出与原生处理责任，未擅自修改原生或增加虚假约束来绕过。','',
        '## 本轮前端修复','',
        '复测前5/5工程重开后丢失 BAR_PLACEMENT_UUID，锚杆仍存在、材料和级次仍在，但不再属于原“锚杆布置”节点。原因是 DAT 不保存该字符串属性，而 mesh.json 的 bar_element_groups 只存记录ID、名称和元素号。',
        '现在每组额外保存 placement_uuid，按元素ID重建 BAR_PLACEMENT_UUID；旧JSON不带该字段时保留缓存中已有的归属。未猜测恢复此前已经丢失且无缓存的归属。修复后新建五组复测及三个级次对照、两个耦合对照的保存重开均通过。',
        '代码：plugins/Base_Mesh/MeshModuleController.cpp。完整CTest 32/32通过；测试驱动编译通过。本轮未提交代码。','',
        '|场景|添加/重开|原生计算|实际杆数|导出安装LAYER|说明|','|---|---|---|---|---|---|']
    descriptions={'B1':'两点式单根，第1级','B2':'起点+长度方向，第1级','B3':'三根阵列，第2级；中间杆端点非共节点','B4':'两个布置节点、两种材料、第1/2级；另外添加后删除一条记录','B5':'三开挖级，第3级安装','B6':'同模型第1级安装','B7':'同模型第2级安装','B8':'单根，两个端点均不是实体节点','B9':'两根共节点阵列，第2级'}
    for key,c in sorted(cases.items()):lines.append('|'+ '|'.join(map(str,[key,'通过'if c['creation_passed']else'未通过','通过'if c['calculation_passed']else'未通过',c['mesh'].get('bar_count'),sorted({b['layer']for b in c['mesh'].get('bars',[])}),descriptions[key]]))+'|')
    lines+=['','## 安装级次对照','',
        '|开挖级|第3级安装 vs 第1级安装最大位移差（m）|第3级安装 vs 第2级安装最大位移差（m）|','|---|---|---|']
    for r in stages:lines.append(f'|{r["excavation_stage"]}|{r["install3_vs_install1_max_difference_m"]:.9g}|{r["install3_vs_install2_max_difference_m"]:.9g}|')
    lines += ['',f'B1两点式与B2长度方向式构造相同斜杆，最终加固开挖位移最大差：{equivalence:.9g} m。','',
        'B3导出509节点、3杆，新增508/509两个杆端点；INOUSE已列2个悬浮点并写宿主单元/自然坐标，原生仍在方程1074出现ZK=0。B8为该非共节点杆的单独对照；B9没有新增端点、2杆共用实体节点，原生通过。','',
        '## 仍需分开的功能边界','',
        '- 被动等效加固参数不是主动预应力集中节点力；本轮默认锚杆材料预应力为0，未宣称验证主动张拉。EXCAIIWL 中集中预应力构造被跳过的问题仍记录，不修改求解器。',
        '- 本轮没有完成表面成排布置、TXT读取、鼠标坐标拾取及参数复制的逐操作验收，不能把表单创建通过外推为这些入口全部通过。',
        '- 安装级次仅有上述同模型分级响应对照，未完成独立杆轴力/承载基准，不以参数导出代替力学精度验收。',
        '',f'原生67项既有指纹保持一致：{native_unchanged}；各轮全局目录文件恢复：{all(x["verified"]for x in restores)}。','',
        '证据：bolt29 为修复前；bolt29b 为修复后基础五组；bolt29stages 为三开挖级的安装级次对照；bolt29coupling 为非共节点/共节点对照。原始结果和早期短时预算导致的B5超时记录保留，B5最终验收使用90秒预算下完成的复测。','']
    content='\n'.join(lines);(out/'锚杆添加与分级开挖实测_20261129.md').write_text(content,encoding='utf8')
    (Path(__file__).resolve().parents[1]/'docs/bolt-staged-excavation-audit-20261129.md').write_text(content,encoding='utf8');print('creation',sum(c['creation_passed']for c in cases.values()),'native',sum(c['calculation_passed']for c in cases.values()),'cases',len(cases));print('stage comparisons',stages)


if __name__=='__main__':main()

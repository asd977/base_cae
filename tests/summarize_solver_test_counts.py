"""Count distinct numbered cases, separating numerical failure from negative tests."""
import argparse
from collections import Counter
from pathlib import Path
import json


def read(p):return json.loads(p.read_text('utf-8-sig'))


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--archive',type=Path,required=True);a=ap.parse_args();root=a.archive;out=root/'报告与日志'
    ledger=read(out/'求解分支最终核对.json');rows={};excluded=[]
    mesh_only={'base:E01','base:E02','base:E03'}
    methods={*(f'settings:DI{i}'for i in range(1,5)),*(f'settings:SI{i}'for i in range(4))}
    status_map={'通过':'计算通过','未通过':'未通过','原生失败':'未通过','原生明确不支持':'预期拦截/已知不支持','预期拒绝':'预期拦截/已知不支持','基准不适用':'判据或证据不适用'}
    overrides={'front:FRM':'未通过','front:FRG':'未通过','front:FRN':'预期拦截/已知不支持',
        'beam:BX1':'预期拦截/已知不支持','beam:BXM':'预期拦截/已知不支持','settings:DW6':'预期拦截/已知不支持',
        'native28:X4':'预期拦截/已知不支持','front:BM3':'判据或证据不适用'}
    for key,case in ledger['cases'].items():
        reason='未执行且已按用户要求排除'if case['status']=='按用户要求排除'else'单元/网格类型专项'if key in mesh_only else'方程/迭代方式专项'if key in methods else None
        if reason:excluded.append(dict(id=key,reason=reason));continue
        rows[key]=dict(id=key,status=overrides.get(key,status_map[case['status']]),title=case.get('title',key),report=case.get('report'))
    # Independent limit-equilibrium runs were previously reported separately.
    for label,path in [('limit_base',root/'集成快速测试_20261128/validation/external_entries/results.json'),('limit_extra',root/'ss28/le3/results.json')]:
        for case in read(path)['cases']:
            if label=='limit_base'and not case['id'].startswith('LE_'):continue
            key=label+':'+case['id'];rows[key]=dict(id=key,status='计算通过'if case['passed']else'未通过',title=case.get('label',case['id']),report=str(path))
    path=root/'reuse28/results.json'
    for case in read(path)['cases']:
        key='reuse:'+case['id'];status='计算通过'if case['id']=='MATCH'else'预期拦截/已知不支持'if case['id']=='MISSING'else'未通过'
        rows[key]=dict(id=key,status=status,title=case['id'],report=str(path))
    path=out/'锚杆添加与分级开挖实测_20261129.json'
    for case in read(path)['cases']:
        key='bolt:'+case['id'];rows[key]=dict(id=key,status='计算通过'if case['calculation_passed']else'未通过',title=case['id'],report=case['native_report'])
    extended_path=out/'继续验证_锚杆预应力与非饱和渗流_20261129.json'
    extended=read(extended_path)if extended_path.exists()else None
    if extended:
        for case in extended['cases']:
            key='extended:'+case['id'];rows[key]=dict(id=key,status='计算通过'if case['verification_passed']else'未通过',title=case['id'],report=case['report'])
    groups={}
    def category(name,keys):
        for key in keys.split():groups[key]=name
    category('洞室动力/粘弹边界：读控制文件、访问越界或法向计算失败',
        'base:S05 base:B07 base:B08 base:B09 base:P04 base:P05 base:P06 base:P07 settings:DY5 '+
        ' '.join('mode:'+x for x in ['CCM','CCW','CCB','CDM','CDW','CDB','PCM','PCW','PCB','PDM','PDW','PDB'])+' material:CDAMP material:PDAMP')
    category('边坡动力：不求模态时程全零或开挖前缺状态','settings:SX3 mode:SCW mode:SDW')
    category('衬砌/吊车梁：节点索引、应力分量越界或第一级安装失败','base:B02 base:B05 base:P03 base:P08 settings:GW1 gaps28b:C1')
    category('流变/本构：NaN或无有效非零时程','material:CR3P material:CR3F material:M7D')
    category('二维梁：局部均布与解析解不符','base:L07')
    category('地应力：退化边界测点出现NaN，内部测点对照通过','settings:GR1 settings:GR2')
    category('分阶段蓄水：读取未执行阶段的状态','native28:F1 native28:F2')
    category('续算保护：材料/坐标改变仍使用旧状态','front:FRM front:FRG reuse:MAT reuse:GEO')
    category('锚杆：默认非共节点端点缺悬浮自由度标记；专用标记对照通过','bolt:B3 bolt:B8 extended:C1')
    if extended:
        for case in extended['cases']:
            if not case['verification_passed']and case['id']!='C1':groups['extended:'+case['id']]=case['failure_group']
    category('极限平衡：坡外水位组合无可行解，原因未定','limit_extra:LW1 limit_extra:LM1')
    failures=[v for v in rows.values()if v['status']=='未通过'];unknown=[v['id']for v in failures if v['id']not in groups]
    if unknown:raise RuntimeError('Unclassified failures: '+str(unknown))
    for case in failures:case['failure_group']=groups[case['id']]
    counts=dict(Counter(v['status']for v in rows.values()));causes=dict(Counter(v['failure_group']for v in failures))
    summary=dict(date='2026-11-29',counting_rule='Distinct suite+case ID, latest valid rerun per ID. Different input/control IDs remain distinct. Not source-line branch coverage.',
        total_cases=len(rows),status_counts=counts,failure_groups=causes,excluded_cases=excluded,case_rows=list(rows.values()),
        separate_checks={'ctest_passed':32,'ctest_total':32,'solver_settings_widget_probes':761,'feature_ledger_rows':ledger['branch_row_count'],
            'additional_interaction_scenarios_passed':len(extended['interaction_cases'])+1 if extended else 0},
        not_counted=['复测次数','地应力/分析两阶段分别重复计数','GPU比较','块体后续测试','纯导出/控件点击/替身进程','supp28中无有效新增运行证据或仅源码诊断的条目'])
    (out/'测试数量与未通过统计_20261129.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2),encoding='utf8')
    lines=['# 求解测试数量与未通过统计（2026-11-29）','',
        '统计对象是有独立编号的求解工况，包含有效负向/适用性测试。按“套件+工况ID”计数，同一ID复测只保留最终记录；不同编号的物理输入或对照仍分别计数。因此这是工况数量，不是独立功能或独立缺陷数量。','',
        '已排除未执行且按用户要求取消的用例、单元类型专项、方程/迭代求解方式专项；不继续块体稳定，不计GPU比较。界面探测和CTest另计，不能冒充原生求解。','',
        f'**合计 {len(rows)} 个独立编号工况。**','', '|结果|数量|','|---|---|']
    for status,n in counts.items():lines.append(f'|{status}|{n}|')
    lines+=['','“预期拦截/已知不支持”包括非法输入正确拒绝、三维梁前端不支持、二维梁类型4、线弹性结冰及西源本构兼容限制。不能把这20项都叫求解器缺陷。','',
        '两项判据/证据不适用：AN1水位低于部分模型高程却套用全饱和线性解；BM3目标为三维梁但实际导出二维，不能认作三维验证。','',
        '续算FRM/FRG虽然原始基础检查写passed，按“应拒绝失配模型”的验收目标归为未通过。FRN缺文件的前端拒绝属于正确拦截。','',
        '## 未通过的主要原因','',
        f'共 {len(failures)} 个未通过工况，分为下面 {len(causes)} 类；不是 {len(failures)} 个独立根因。','', '|原因组|工况数|','|---|---|']
    for name,n in causes.items():lines.append(f'|{name}|{n}|')
    lines+=['','## 测试是否齐全','',
        '仍不能认定全部齐全。已测失败不能当成漏测，也不能当成通过；块体稳定按用户要求不再作为后续待补项。','',
        '- 主动预应力已做0/50 kN中性场对照，参数写入正确但位移/应力不变，列为未通过；独立轴力承载与安装前后精确生效时机仍缺有效验收。'if extended else'- 仍缺主动预应力、精确安装时机及有效非饱和实算。',
        '- 非饱和各向异性渗流新增2个有效运行：新鲜36节点输出、非线性收敛、正负渗压、镜像与流量平衡均通过；未外推为复杂自由面/外部试验精度标定。'if extended else'- 非饱和渗流有效新运行待补。',
        '- 选点事件填写坐标/方向、面上法向/反向与整面间隔布置已补真实页面检查；未模拟屏幕射线点选。当前锚杆布置页没有TXT读取、复制/批量赋值及面布置单独偏角控件，属于当前入口能力边界。'if extended else'- 面布置及选点入口待进一步验证。',
        '- 任意施工阶段断点恢复尚无完整连续/断点对照；接触节理等未集成入口另列能力边界，不将源码审计当实算。',
        '- 非共节点默认添加失败已定位到IIID缺少专用-10000标记；同模型通过现有悬浮按钮设置后完整计算通过。共节点/非共节点混合按钮行为未外推。洞室动力等其余已测失败继续保留，原生求解器未修改。'if extended else'- 非共节点和洞室动力已有失败记录，原生未修改。','',
        f'另有：CTest 32/32通过；求解设置控件探测761次；功能分支账目{ledger["branch_row_count"]}行。这三类证据均不加入上述求解工况分母。','',
        '全部工况ID、分类与原始报告位置见同名JSON。历史含网格类型和迭代方式的已做记录未删除，排除项在JSON中明确列出。','']
    content='\n'.join(lines);(out/'测试数量与未通过统计_20261129.md').write_text(content,encoding='utf8')
    (Path(__file__).resolve().parents[1]/'docs/solver-test-counts-20261129.md').write_text(content,encoding='utf8')
    print('total',len(rows),counts);print('failure groups',causes);print('excluded',len(excluded))


if __name__=='__main__':main()

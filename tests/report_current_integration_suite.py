"""Summarize current evidence without importing historical acceptance claims."""
import argparse
from collections import Counter
import hashlib
from pathlib import Path
import re
from build_geotechnical_regression import read, write


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('suite', type=Path)
    args = parser.parse_args()
    root = args.suite.resolve()
    coverage = read(root/'coverage.json')
    latest, comparisons, restores = {}, [], []
    for path in sorted((root/'runs').glob('*/results.json')):
        report = read(path)
        if report.get('diagnostic_only'):
            continue
        restores.append({'report':str(path),'restored':report.get('global_input_restored') is True
                         and report.get('legacy_input_restored') is True})
        for case in report['cases']:
            if 'passed' not in case:
                continue
            if report.get('comparison_only'):
                comparisons.append({'report':str(path),**case})
            else:
                latest[(case['project'],case['id'])] = (case,path)
    rows = []
    for project in coverage['projects']:
        for definition in project['cases']:
            record,path = latest.get((project['directory'],definition['id']),({},None))
            attempts = record.get('attempts',[])
            last = attempts[-1] if attempts else {}
            errors = last.get('results',{}).get('errors',[])
            native_error = ''
            if last.get('log'):
                text = Path(last['log']).read_text('utf8',errors='replace')
                match = re.search(r'forrtl: severe[^\r\n]*|DIALOG: [^\r\n]*',text)
                if match:
                    native_error = match[0]
            rows.append({'id':definition['id'],'project':project['directory'],'title':definition['title'],
                'passed':record.get('passed',False),'completed':record.get('completed',False),
                'status':record.get('result_status','not_run'),'device':last.get('device'),
                'native_launched':last.get('native_launched',False),'errors':errors,
                'native_error':native_error,'analytic':last.get('results',{}).get('analytic_displacement',
                    last.get('results',{}).get('analytic_head',{})),
                'postprocessing_generated':last.get('results',{}).get('postprocessing_generated',False),
                'log':last.get('log'),'report':str(path) if path else None})
    provenance = read(root/'solver_provenance.json')
    unchanged = all(Path(f['path']).exists() and hashlib.sha256(Path(f['path']).read_bytes()).hexdigest()==f['sha256']
                    for f in provenance['files'])
    summary = {'case_count':len(rows),'passed':sum(c['passed'] for c in rows),
               'failed':sum(not c['passed'] for c in rows),'cases':rows,
               'device_smoke_cases':comparisons,'global_directory_restores':restores,
               'native_hashes_match_recorded_provenance':unchanged,
               'qualification':'Functional small-case audit, with analytical checks where defined; not general engineering certification.'}
    write(root/'run_summary.json',summary)
    by_id = {c['id']:c for c in rows}
    groups = [
        ('零位移、滚动与端面约束','M01 M09 M10 B01 P01','实际输入与计算；泊松补丁粗细网格'),
        ('非零指定位移、刚体平移','M06 M07 M08','逐节点解析对照'),
        ('点力、线力、面力、任意体力','M01 M02 M03 M04','独立解析补丁'),
        ('均匀温差、温度梯度、热弯曲','M05 M11 M12','hex8/hex20 解析对照'),
        ('梁端力、端力矩、指定转角','M13 M14 M16','位移与转角分别验收'),
        ('梁全长均布、三角分布','M15 L06 L08 L09','位移与转角解析对照'),
        ('梁内部集中力/力矩/轴力','L01 L02 L03','距固定端0.5m处加载，解析对照'),
        ('梁类型5','L05','仅有限结果检查，无独立解析验收'),
        ('梁局部均布类型7','L07','原生结果与独立解析值不符，记录求解器问题'),
        ('四面体、三棱柱、金字塔实体','E01 E02 E03','真实旧IIIN导入、面选择、压力补丁与后处理'),
        ('二维洞室、三维洞室分级开挖','P01 B01','先地应力后两级开挖'),
        ('衬砌内外界面','B02 P02 P08','有效加固输入后二维面力卸载通过；三维及二维单元卸载分支仍异常'),
        ('吊车梁安装与卸载','B03 B04 B05 B06 P03','B03阶段1被界面恢复为2；只验证阶段2。释放系数1/0.5产生不同DCL位移，见crane_release_comparison.json'),
        ('概化围岩加固','B10','非零ALFAIE/ALFAJD与原生计算；不等于显式杆单元精度验收'),
        ('洞室模态、初始状态、卸载后模态','B07 P06 P07','原生读IKEY失败；源码另有控制量硬编码'),
        ('洞室固定边界/粘弹边界时程','B08 B09 P04 P05','未通过，不把普通静力结果算作动力通过'),
        ('边坡自重、强度折减扫描','S01 S02','扫描1/1.1/1.2；不等于极限失稳系数已验证'),
        ('边坡模态、固定边界时程','S03 S04','检查新模态与非零时程；无动力解析解基准'),
        ('三维粘弹边界','S05','20个真实非退化面，原生法向计算仍报错'),
        ('坝分层填筑、自重','D06','1层坝基+2层填筑'),
        ('坝填筑后模态','D12','新频率及振型检查'),
        ('已有静力状态续算','D17','复用D12真实文件、SHA256记录；无前端证书保护的证明'),
        ('稳态定水头与静水自由面','H01 H05','两项逐节点水头解析解'),
        ('稳态转瞬态、天然面与排水','H02 H03 H04','实际求解与结果检查'),
    ]
    matrix = ['# 当前集成功能覆盖矩阵','',
              '状态区分：原生计算 / 解析对照 / 前端或协议测试 / 未验证。所有组合与全部参数边界不在本轮小样例穷举范围内。','',
              '|功能|工况|本轮结果|范围|','|---|---|---|---|']
    for feature,ids,note in groups:
        selected = [by_id[k] for k in ids.split()]
        good = sum(c['passed'] for c in selected)
        matrix.append(f'|{feature}|{ids}|{good}/{len(selected)} 通过|{note}|')
    other = [
        ('独立极限平衡','固定滑面/自动搜索 × 瑞典、Bishop、Sarma，6/6通过；只验运行、结果新鲜且安全系数有限正值'),
        ('块体稳定','真实A0入口试算20秒未完成、无SAFE_CAVEBLK.DAT；交互链未打通，不能据此断言算法错误'),
        ('材料目录','13种模型逐项默认参数导出；12项导出，线弹性缺必填模量被拒绝。每种本构精度及单元兼容性未逐项验证'),
        ('荷载页面保存恢复','实体、二维梁两套各9页通过；只代表参数持久化，鼠标逐一拾取交互未全测'),
        ('错误边界拦截','冲突位移、错误自动加载模式、实体节点力矩、二维实体转角，4/4在原生启动前拒绝'),
        ('进程与日志','隔离替身进程测试见validation/process_policy_checks.json；不计入数值求解通过数'),
        ('CAD、SMESH、材料选区、后处理','32项CTest通过；导入、地形布尔、范围、混合网格、显示、轮廓、刷新等，具体范围见CTest日志和源码'),
        ('TRACE与安全系数曲线','S02检查计算结果；参数编辑后完整桌面交互、临界失稳夹逼及TRACE绘图全流程未专项实测'),
        ('库水面力、蓄水/骤降、结冰、渗流结构耦合','当前原生小套件未验收；DamInputProtocolChecks仅覆盖协议，不代表这些物理分支计算已通过'),
        ('显式锚杆/锚索与角度','CaveReinforcementFieldChecks通过算法/导出检查，B10概化加固计算通过；显式杆单元、安装级次及承载精度未原生验收'),
        ('定通量、复杂自由面渗流','本轮未建立非零通量或复杂自由面解析基准'),
        ('接触、节理、任意三维梁与杆','没有专项原生验收；二维梁类型4在原生中明确不支持'),
        ('任意断点续算/失配保护','有效静力续算通过；当前代码未检出STATIC_STATE证书功能，相关3项旧回归明确跳过'),
        ('规范校核','菜单现映射独立极限平衡，不能宣称另有全规范条文验收'),
        ('工程精度、复杂几何、大规模性能','未做通用网格收敛、全部本构、实测/动力解析对照及大规模性能试验'),
    ]
    matrix += [f'|{feature}|—|分层记录|{note}|' for feature,note in other]
    (root/'功能覆盖矩阵.md').write_text('\n'.join(matrix)+'\n',encoding='utf8')
    external = read(root/'validation/external_entries/results.json')
    le = [c for c in external['cases'] if c['id'].startswith('LE_')]
    lines = ['# 前端与求解器集成检查（2026-11-28）','',
        f"当前前端基础提交：`{provenance['frontend_head']}`；本轮前端修复未提交。测试目录：`{root}`。",
        '原客户工程仅作模板读取。所有计算在新建小工程中进行，外部Fortran源码未编辑，未重编求解器。',
        f"原生CPU工况 {len(rows)} 项：{summary['passed']} 通过、{summary['failed']} 失败；独立极限平衡 {sum(c['passed'] for c in le)}/{len(le)} 通过，另计。",
        '32/32 CTest、13项回归结果检查通过；两套共18个荷载页面保存恢复检查和4个错误边界拒绝检查通过。',
        f"GPU另选 {len(comparisons)} 个小工况试算，{sum(c['passed'] for c in comparisons)} 个通过；不代表完整CPU/GPU一致性验收。",
        f"记录后的原生源码及部署程序SHA256仍匹配：{unchanged}。逐轮全局目录文件恢复记录见run_summary.json。",
        '', '## 本轮修复','',
        '1. 二维梁荷载类型6曾被页面最大值4截断，导出又按二维上限3跳过，导致均布荷载不生效。已保留原生1–9类型并按二维梁拓扑导出，M15/L06解析对照和参数保存恢复通过。类型4原生不支持，类型7另有原生缺陷，不能据此宣称全部类型可用。',
        '2. GdalTerrainChecks原依赖固定客户目录，空源后先访问空形体而崩溃，且有写回客户工程的代码。已使用临时DXF与合成地形执行构建、洞室/边坡布尔和坝谷拟合，移除客户工程写回。',
        '3. 测试器现在保留前端拒绝启动的失败证据，不再因输入目录不存在而中断整个套件；结果汇总不套用历史70工况的结论。',
        '', '## 求解器及协议问题（仅记录）','',
        '- **二维梁局部均布（L07）**：L=2m、A=0.5m、q=1000N/m、EI=2×10⁷N·m²。解析端挠度−1.953125×10⁻⁶m、转角−1.0416667×10⁻⁶rad；实际−2.259115×10⁻⁴m、−1.675781×10⁻⁴rad。原生CAE09.f90的FLTYPE类型7（约2477–2482行）等效荷载公式异常，未改。输入日志确认类型7/A/P原样导出。',
        '- **三维粘弹边界（S05）**：TRAN3D收到3个全零点报零边长。独立检查20个输入面首三角形均非退化，最小面积3.125m²。CAE09.f90:13087的GEDYNA_NORM使用未在本过程赋值或传入的KETYPE/NDIM，属于明确源码风险；与本次失败的因果仍需原生调试确认。',
        '- **三维衬砌（B02/B05）**：有效加固输入后仍在CHENIIWL→FREEFTVECT→XYXYA失败，XY数组下标为0。CAE08.f90:2724附近对未赋值的JMC调用INDEP，随后取NA/NB/NC并调用XYXYA；记录原生缺陷。二维面力卸载衬砌P02通过。',
        '- **二维吊车梁（P03）**：原生READRR/CAE05.f90:2398读取第4分量，RR第二维上限为3，出现Fortran 408越界。输入/输出分量约定需继续核对，未修改原生。',
        '- **二维单元卸载后的模态/衬砌（P07/P08）**：分别经DYNAIIWL、CHENIIWL进入WRIT_IIWL，在CAE01.f90:2905出现访问违例。保留原始调用栈，未改求解器。',
        '- **洞室动力（B07–B09、P04–P07）**：实际出现READ_IKEY的I/O语法错误/无合格新模态或时程。另查CAE08.f90:2244–2247硬编码DT=.0002、TT=100、NMODES=0，会覆盖用户请求。硬编码为源码事实，不将全部失败都武断归因于它。',
        '- **块体稳定**：20秒内无新SAFE_CAVEBLK.DAT，已停止本次测试进程。当前外部A0交互入口尚未自动完成；归为未验证，非数值算法缺陷结论。',
        '- **续算失配保护**：D17复用真实静力后有新时程，当前前端未找到旧测试所要求的STATIC_STATE.json证书逻辑，因此不把旧报告的防失配能力当作现状。',
        '- **不完整加固配置的前端校验**：此前部分样例开启加固任务却将参数场设为Disabled，导出会删除ALFA文件，后续COPY_ALFAIE失败。现已通过真实页面配置非零概化参数场重测，B03/B04/B06/B10/P02通过。旧失败保留为配置/校验缺口证据，不再归类为求解器缺陷；生产校验尚未修改。',
        '', '## 逐项运行记录','', '|工况|结果|解析指标或失败原因|日志|','|---|---|---|---|']
    for c in rows:
        reason = str(c['analytic']) if c['passed'] and c['analytic'] else '；'.join(c['errors'])
        if not c['passed'] and c['native_error']:
            reason += '；'+c['native_error']
        reason = reason.replace('|','/').replace('\n',' ')
        log = f"[日志]({Path(c['log']).as_posix()})" if c['log'] else '未运行'
        lines.append(f"|{c['id']} {c['title']}|{'通过' if c['passed'] else '失败'}|{reason}|{log}|")
    lines += ['', '## 证据与限制','',
        '- run_summary.json：每项最新完整运行、原生是否启动、解析误差、后处理标记及设备试算。',
        '- 功能覆盖矩阵.md：所有已识别功能类别及未验收项目。通过、失败、协议检查、未覆盖分开记录。',
        '- solver_provenance.json：基础提交和原生源码/部署程序哈希。quiet_boundary_geometry_check.json：粘弹面几何复核。',
        '- validation：材料导出、页面保存恢复、错误边界、外部入口与进程测试。早期失败日志保留；输入fixture修正后的完整重跑用于最终状态。',
        '- evidence/native_failures：最终13项失败的输入、生成IKEY和关键结果快照；manifest.json逐文件核对与对应运行记录的SHA256一致。',
        '- 有限值、完成标记和小模型解析对照不代表所有本构、组合、复杂几何和工程精度均已验收。']
    (root/'集成检查报告.md').write_text('\n'.join(lines)+'\n',encoding='utf8')
    print(dict(Counter(c['status'] for c in rows)))


if __name__ == '__main__':
    main()

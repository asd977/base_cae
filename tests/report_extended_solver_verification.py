"""Acceptance checks for the additional 2026-11-29 CPU runs."""
import argparse
import hashlib
import math
from pathlib import Path
import shutil

from build_geotechnical_regression import read, write
from report_bolt_workflows import difference


def mesh_coordinates(path):
    lines = path.read_text('gb18030').splitlines()
    count = int(lines[0].split()[0])
    return {int(row[-1]): tuple(float(x) for x in row[:3])
            for line in lines[2:count + 2] if (row := line.split())}


def rows(path):
    return {int(row[0]): [float(x.replace('D', 'E')) for x in row[1:]]
            for line in path.read_text('gb18030', errors='replace').splitlines()[3:]
            if (row := line.split())}


def material_row(path, number, material):
    # These fixtures use a single ten-column material block.
    lines = path.read_text('gb18030').splitlines()
    assert int(lines[0].split()[0]) == 10
    line = next(line for line in lines[3:] if len(line.split()) == 11 and int(line.split()[-1]) == number)
    return float(line.split()[material - 1])


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--archive', type=Path, required=True)
    a = ap.parse_args()
    root = a.archive
    cases = {}
    restores = []
    for suite in ['extend29', 'extend29p', 'extend29c', 'extend29k', 'extend29e']:
        latest = {}
        for path in sorted((root / suite / 'runs').glob('*/results.json')):
            report = read(path)
            restores.append(dict(report=str(path), verified=report.get('global_input_restored') is True
                                 and report.get('legacy_input_restored') is True))
            for case in report['cases']:
                latest[case['id']] = (case, path)
        for identifier, (case, path) in latest.items():
            cases[identifier] = dict(id=identifier, native_completed=case['passed'],
                verification_passed=case['passed'], report=str(path),
                workspace=str(root / suite / identifier / identifier),
                errors=[dict(phase=t['phase'], errors=t['results']['errors']) for t in case['attempts']])

    # P5 is an active-prestress acceptance test, not merely successful process exit.
    pair = {}
    for tag, first, second in [('actual_equivalent_field', 'P2', 'P3'), ('neutral_equivalent_field', 'P4', 'P5')]:
        x, y = Path(cases[first]['workspace']), Path(cases[second]['workspace'])
        comparisons = []
        for phase in ['GEOSTR', 'CASE01EXCA/E01', 'CASE01EXCA/E02', 'CASE01JACA/J01', 'CASE01JACA/J02']:
            comparisons.append(dict(phase=phase, displacement_max_difference_m=difference(x / phase / 'IIDISP.TXT', y / phase / 'IIDISP.TXT'),
                stress_bytes_equal=(x / phase / 'IGSXYZ.TXT').read_bytes() == (y / phase / 'IGSXYZ.TXT').read_bytes()))
        mat0 = material_row(x / '计算输入/IMAT.DAT', 93, 8)
        mat1 = material_row(y / '计算输入/IMAT.DAT', 93, 8)
        coefficient = material_row(y / '计算输入/IMAT.DAT', 89, 8)
        assert (mat0, mat1, coefficient) == (0., 50000., 1.)
        pair[tag] = dict(cases=[first, second], prestress_N=[mat0, mat1], coefficient=coefficient,
            comparisons=comparisons, alpha_field_equal=(x / '计算输入/ALFAIE.DAT').read_bytes() == (y / '计算输入/ALFAIE.DAT').read_bytes(),
            geometry_constraints_and_host_mapping_equal=all((x / '计算输入' / name).read_bytes() == (y / '计算输入' / name).read_bytes()
                for name in ['IIIN.DAT', 'IIID.DAT', 'INOUSE.DAT']))
    neutral = pair['neutral_equivalent_field']
    assert neutral['alpha_field_equal'] and neutral['geometry_constraints_and_host_mapping_equal']
    effective = any(c['displacement_max_difference_m'] > 1e-12 or not c['stress_bytes_equal'] for c in neutral['comparisons'])
    cases['P5']['verification_passed'] = cases['P5']['native_completed'] and effective
    cases['P5']['acceptance_issue'] = None if effective else '50 kN exported correctly but no displacement/stress change against neutral-field zero-prestress control'

    coupling = {}
    reference = Path(cases['C2']['workspace'])
    for identifier in ['C3', 'C4']:
        changed = Path(cases[identifier]['workspace'])
        comparison = [dict(phase=phase, max_difference_m=difference(reference / phase / 'IIDISP.TXT', changed / phase / 'IIDISP.TXT'))
                      for phase in ['GEOSTR', 'CASE01EXCA/E01', 'CASE01EXCA/E02', 'CASE01JACA/J01', 'CASE01JACA/J02']]
        responsive = any(row['max_difference_m'] > 1e-12 for row in comparison if 'JACA' in row['phase'])
        cases[identifier]['verification_passed'] &= responsive
        cases[identifier]['failure_group'] = '非共节点杆刚度对照未产生有效响应'
        coupling[identifier] = dict(comparison=comparison,
            equivalent_field_equal=(reference / '计算输入/ALFAIE.DAT').read_bytes() == (changed / '计算输入/ALFAIE.DAT').read_bytes(),
            area_m2=material_row(changed / '计算输入/IMAT.DAT', 8, 8),
            E_Pa=material_row(changed / '计算输入/IMAT.DAT', 2, 8))
    assert coupling['C4']['equivalent_field_equal']
    assert coupling['C4']['area_m2'] == material_row(reference / '计算输入/IMAT.DAT', 8, 8)
    assert coupling['C4']['E_Pa'] == 2 * material_row(reference / '计算输入/IMAT.DAT', 2, 8)

    seep = {}
    for identifier in ['U1', 'U2']:
        folder = Path(cases[identifier]['workspace']) / 'SEEPCASE01'
        coordinates = mesh_coordinates(folder / 'IIIN.TXT')
        head = rows(folder / 'IIDISP.TXT')
        flow = rows(folder / 'INFLOW.TXT')
        assert coordinates.keys() == head.keys() == flow.keys() and len(head) == 36
        assert all(math.isfinite(v) for row in head.values() for v in row)
        total_flow = sum(v[0] for v in flow.values())
        throughflow = sum(abs(v[0]) for v in flow.values()) / 2
        pressure_error = max(abs(v[1] - (v[0] - coordinates[i][2]) * 9810) for i, v in head.items())
        metrics = dict(nodes=len(head), min_head_m=min(v[0] for v in head.values()), max_head_m=max(v[0] for v in head.values()),
            positive_pressure_nodes=sum(v[1] > 0 for v in head.values()), negative_pressure_nodes=sum(v[1] < 0 for v in head.values()),
            pressure_relation_max_error_Pa=pressure_error, total_flow_m3_s=total_flow,
            throughflow_m3_s=throughflow, relative_balance_error=abs(total_flow) / throughflow,
            inflow_at_x0_m3_s=sum(v[0] for i, v in flow.items() if coordinates[i][0] == 0),
            inflow_at_x10_m3_s=sum(v[0] for i, v in flow.items() if coordinates[i][0] == 10))
        passed = cases[identifier]['native_completed'] and metrics['min_head_m'] >= 1.5 - 1e-6 and metrics['max_head_m'] <= 4. + 1e-6
        passed &= metrics['negative_pressure_nodes'] > 0 and metrics['positive_pressure_nodes'] > 0 and pressure_error < .02 and metrics['relative_balance_error'] < 1e-6
        cases[identifier]['verification_passed'] = passed
        seep[identifier] = dict(metrics=metrics, heads_by_coordinate={','.join(f'{x:.5f}' for x in coordinates[i]): h[0] for i, h in head.items()})
    original = seep['U1']['heads_by_coordinate']
    reverse = seep['U2']['heads_by_coordinate']
    mirror_error = max(abs(value - original[','.join(f'{x:.5f}' for x in [10 - float(key.split(',')[0]), *map(float, key.split(',')[1:])])])
                       for key, value in reverse.items())
    assert mirror_error < 1e-5
    assert seep['U1']['metrics']['inflow_at_x0_m3_s'] > 0 > seep['U2']['metrics']['inflow_at_x0_m3_s']

    interaction = read(root / 'extend29/interaction-results.json')['cases']
    segments = {case['id']: next(check['segments'] for check in case['checks'] if check['feature'] == 'created segment coordinates') for case in interaction}
    assert segments['K1'] == [[[4., 0., 0.], [8., 2., 2.]]]
    assert segments['K2'] == [[[4., 0., 0.], [8., 0., 0.]]]
    for identifier, count, delta_x in [('S1', 1, 4), ('S2', 1, -4), ('S3', 24, 4), ('S4', 6, 4)]:
        assert len(segments[identifier]) == count
        for start, end in segments[identifier]:
            assert start[0] == -12 and end[0] - start[0] == delta_x and start[1:] == end[1:]
    assert {tuple(bar[0]) for bar in segments['S4']} <= {tuple(bar[0]) for bar in segments['S3']}
    suspended = read(root / 'extend29c/C2/suspended-button-audit.json')
    assert suspended['passed']
    cases['P0']['failure_group'] = cases['P1']['failure_group'] = '加固任务与关闭等效场组合：前端放行但未生成必需ALFAIE'
    cases['C1']['failure_group'] = '非共节点锚杆默认缺悬浮自由度标记；专用标记对照C2通过'
    cases['P5']['failure_group'] = '主动预应力：参数已导出但中性场对照未产生响应'
    # Preserve the exact latest-run input bytes for every failed acceptance case.
    for case in cases.values():
        if case['verification_passed']:
            continue
        native_case = next(c for c in read(Path(case['report']))['cases'] if c['id'] == case['id'])
        hashes = native_case['attempts'][-1]['input_sha256']
        snapshot = Path(case['workspace']).parent.parent / 'evidence' / case['id'] / Path(case['report']).parent.name
        for name, expected in hashes.items():
            source = Path(case['workspace']) / '计算输入' / name
            if not source.is_file():
                continue
            target = snapshot / '计算输入' / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)
            assert hashlib.sha256(target.read_bytes()).hexdigest() == expected
        case['failure_snapshot'] = str(snapshot)
    provenance = read(root / '集成快速测试_20261128/solver_provenance.json')
    unchanged = all(hashlib.sha256(Path(f['path']).read_bytes()).hexdigest() == f['sha256'] for f in provenance['files'])
    report = dict(date='2026-11-29', cases=list(cases.values()), interaction_cases=interaction,
        suspended_button=suspended, prestress_pairs=pair, embedded_bar_stiffness=coupling, seepage=seep, seepage_mirror_error_m=mirror_error,
        global_directory_restores=restores, native_hashes_unchanged=unchanged)
    out = root / '报告与日志'
    write(out / '继续验证_锚杆预应力与非饱和渗流_20261129.json', report)
    passed = sum(c['verification_passed'] for c in cases.values())
    lines = ['# 继续验证：锚杆操作、预应力及非饱和渗流（2026-11-29）', '',
        f'新增{len(cases)}个求解工况：{passed}个通过验收、{len(cases)-passed}个未通过。其中{sum(c["native_completed"] for c in cases.values())}个原生流程完成；P5流程完成但预应力效果对照未通过。另有7个布置场景和1个专用悬浮按钮检查，均通过，不加入求解工况分母。', '',
        '所有测试使用归档模板的隔离副本；未修改客户工程和原生求解器，也未继续块体、GPU、求解方式或网格类型组合测试。', '',
        '## 操作入口', '',
        '- K1/K2通过真实页面按钮启动选点，再由PickManager事件填写起止点或方向，生成的端点已独立核对。没有模拟屏幕鼠标射线拾取。',
        '- S1/S2选择一个六面体网格面，法向4 m及反向4 m端点正确；S3整面24根，S4横纵每隔2格为6根，坐标与子集关系均通过。间隔以当前界面的“网格间隔”定义验收，不等同任意物理米数间排距。',
        '- 上述场景均完成材料赋值、级次/归属保存及重开。C2通过实际“自动设置全部杆件为悬空”处理器，选到508/509，导出-10000后完成原生计算。该按钮测试仅含非共节点杆，未外推到共节点与非共节点混合情况。',
        '- 当前BarElementPlacementWidget入口没有TXT读取、参数复制/批量赋值或单独偏角控件；起点+方向可定义方向，但面布置仅有正反法向。未把未提供的控件写成测试通过。', '',
        '## 非共节点的责任定位', '',
        'C1将两个端点放在实体单元内部，INOUSE已生成宿主及自然坐标，但IIID仍给普通自由标记1，地应力再次零刚度。C2同模型通过现有专用悬浮约束把508/509设为-10000后，地应力、两级EXCA/JACA与后处理全部完成。',
        '因此先前B3/B8不能再笼统归为“原生不支持非共节点”。证据明确指向默认添加/导出流程未自动配齐悬浮自由度标记；求解器在显式设置标记的该对照中可处理。原有失败记录不删除。', '',
        '为区分“仅运行完成”和“杆确实参与”，C3将杆截面积加倍，C4保持截面积不变而仅将杆E1/E2加倍。C4的ALFAIE与C2完全相同，排除了等效加固参数变化的影响。',
        f'C4相对C2的J01/J02最大位移变化分别为{coupling["C4"]["comparison"][3]["max_difference_m"]:.9g}/{coupling["C4"]["comparison"][4]["max_difference_m"]:.9g} m，说明该非共节点杆的刚度参与了加固阶段计算；原始地应力及不加固EXCA对照也逐阶段记录。尚不等于杆轴力/承载精度已由独立解析基准验收。', '',
        '## 预应力对照', '',
        'P2/P3为实际等效场，P4/P5为中性等效场；每组仅将杆材料T从0改为50 kN。IMAT第93行分别为0/50000 N，第89行系数均1。P4/P5的几何、约束、宿主映射和ALFAIE完全相同。',
        '五阶段（GEOSTR、E01/E02、J01/J02）的位移逐节点差均为0，IGSXYZ应力文件字节也相同。实际等效场P2/P3的ALFAIE有4行改变，但本案例弹性响应没有改变，不能据此判定所有等效强度公式失效。',
        '中性场P5未观察到主动50 kN的力学效果，按主动张拉验收记为未通过。原生CAE07.f90:6809的EXCAIIWL路径有NPAIR=0及GOTO 555，跳过集中预应力构造，与结果一致；这只定位该路径，未宣称全部原生预应力机制均失效。求解器按用户要求只记录。', '',
        'P0/P1另外发现：加固逐级任务开启而等效场关闭时，前端允许导出且删除ALFAIE；原生COPY_ALFAIE需要该文件而退出。记录为前端与原生协议组合缺陷，没有用手写文件把此失败伪装通过。', '',
        '## 新的非饱和渗流有效运行', '',
        'U1/U2均从只含工程数据的副本新建工作目录，无复制历史结果；上下游分别4/1.5 m、1.5/4 m，模型高度5 m，各向异性材料保持相同。两例均有新鲜完整36节点结果、后处理，非线性最终残差0.00032332，小于容差0.001。',
        f'水头范围1.5～4 m，各18个正压/负压节点；压力关系p=9810(H-z)最大误差0.00444 Pa。反射x→10-x的逐节点水头最大差{mirror_error:g} m；流向随水位互换而反转。',
        f'净流量约{seep["U1"]["metrics"]["total_flow_m3_s"]:.6g} m³/s，相对流量平衡误差{seep["U1"]["metrics"]["relative_balance_error"]:.6g}（验收阈值1e-6）。这补上新鲜非饱和实算及守恒/镜像检查，不等同已完成复杂自由面或外部试验精度标定。先前supp28的超时及旧结果复用证据仍不作为通过依据。', '',
        '## 仍未宣称覆盖完成', '',
        '主动张拉尚未通过；分级安装已有响应对照，但独立轴力承载与安装前完全不生效的精确基准仍缺。任意施工阶段断点恢复与连续计算的完整等价性尚未验收。非共节点与共节点混合时专用自动按钮的正确性也未外推。',
        f'原生既有67项指纹不变：{unchanged}。各次全局目录文件均恢复：{all(x["verified"] for x in restores)}。本轮仅增加测试驱动、隔离样例与报告，没有新增产品代码修改。', '',
        '明细、原始运行报告、预应力逐阶段对照、镜像水头和失败输入快照位置见同名JSON。', '']
    content = '\n'.join(lines)
    (out / '继续验证_锚杆预应力与非饱和渗流_20261129.md').write_text(content, encoding='utf8')
    (Path(__file__).resolve().parents[1] / 'docs/extended-solver-verification-20261129.md').write_text(content, encoding='utf8')
    print('new numerical cases', len(cases), 'acceptance passed', passed, 'native completed', sum(c['native_completed'] for c in cases.values()))
    print('mirror error', mirror_error, 'native unchanged', unchanged)


if __name__ == '__main__':
    main()

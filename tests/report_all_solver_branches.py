"""Portable, evidence-based feature ledger; no native run and no historical log rewrites."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re


def read(path):return json.loads(path.read_text('utf-8-sig'))


class Archive:
    def __init__(self,root):self.root=root
    def resolve(self,value):
        p=Path(value)
        if p.exists():return p
        s=str(value).replace('\\','/');old='C:/test/rock/集成快速测试_20261128'
        if s.lower().startswith(old.lower()):return self.root/'集成快速测试_20261128'/s[len(old):].lstrip('/')
        if s.lower().startswith('c:/test/'):
            relative=s[len('C:/test/'):]
            if not relative.lower().startswith('geocae_20261128/'):return self.root/relative
        return p


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--archive',type=Path,required=True);a=ap.parse_args();archive=Archive(a.archive)
    extended_path=a.archive/'报告与日志/继续验证_锚杆预应力与非饱和渗流_20261129.json'
    extended=read(extended_path)if extended_path.exists()else None
    suites={'base':'集成快速测试_20261128','settings':'ss28/native','mode':'sd28','material':'ab28a','extra':'ax28a','phase':'af28','step':'as28',
            'time':'followup28','darcy':'darcy28','water':'hyd28','coupled':'coupled28','front':'front28','beam':'beam28'}
    cases={};restores=[]
    for label,relative in suites.items():
        root=a.archive/relative
        if not(root/'coverage.json').exists():continue
        defs={c['id']:dict(project=p['directory'],**c)for p in read(root/'coverage.json')['projects']for c in p['cases']}
        latest={}
        for report in sorted((root/'runs').glob('*/results.json')):
            data=read(report)
            if data.get('comparison_only')or data.get('diagnostic_only')or data.get('cancelled_by_user'):continue
            restores.append(dict(report=str(report),verified=data.get('global_input_restored')is True and data.get('legacy_input_restored')is True))
            for c in data['cases']:latest[c['id']]=(c,report)
        for identifier,d in defs.items():
            c,report=latest.get(identifier,({},None));attempts=c.get('attempts',[]);log='\n'.join(archive.resolve(t['log']).read_text('utf8',errors='replace')for t in attempts if archive.resolve(t.get('log','')).is_file())
            rejected=bool(d.get('expected_rejection')and attempts and not any(t.get('native_launched')for t in attempts)and d['expected_rejection']in log)
            status='按用户要求排除'if d.get('excluded_by_user')else'通过'if c.get('passed')else'预期拒绝'if rejected else'未通过'if attempts else'无运行记录'
            if label=='material'and identifier=='AN1':status='基准不适用'
            key=label+':'+identifier;cases[key]=dict(id=identifier,suite=label,title=d.get('title'),status=status,passed=c.get('passed',False),report=str(report)if report else None,
                logs=[str(archive.resolve(t['log']))for t in attempts],errors=list(dict.fromkeys(e for t in attempts for e in t.get('results',{}).get('errors',[])))[:6])
    # Direct-native diagnostics have their own schemas. Keep their explicitly
    # reviewed verdicts; a zero exit code alone is never used as acceptance.
    diagnostic_verdicts={'gaps28b':{'C1':'原生失败','C3':'通过'},'gaps28':{'L1':'通过','L4':'原生明确不支持'},
        'native28':{'B0':'通过','F1':'原生失败','F2':'原生失败','S1':'通过','X4':'原生失败','X0':'通过'}}
    for name,verdicts in diagnostic_verdicts.items():
        file=a.archive/name/'results.json'
        if not file.exists():continue
        for c in read(file)['cases']:
            if c['id']in verdicts:cases[name+':'+c['id']]=dict(id=c['id'],suite=name,status=verdicts[c['id']],report=str(file),logs=[],diagnostic_only=True)
    rows=[]
    def branch(group,name,refs,note='',status=None):
        keys=refs.split()if isinstance(refs,str)else refs;found=[cases[k]for k in keys if k in cases]
        verdict=status or ('通过'if found and all(c['status']=='通过'for c in found)else'见分项结果')
        rows.append(dict(group=group,branch=name,status=verdict,evidence=keys,note=note))
    for prefix,label in [('D','坝'),('S','边坡'),('C','三维洞室'),('P','二维洞室')]:
        for suffix,title in [('ST','仅静力'),('CS','联合模式不选动力任务'),('CM','静力加模态'),('CW','静力加时程、不求模态'),('CB','静力加模态及时程'),('DM','已有静力仅模态'),('DW','已有静力仅时程、不求模态'),('DB','已有静力加模态及时程'),('NO','仅动力未选任务')]:
            branch('静力/动力',label+'：'+title,'mode:'+prefix+suffix,status='预期拒绝'if suffix=='NO'else None)
    for index,name in enumerate(['线弹性','Hoek–Brown','Drucker–Prager','围岩开挖','E-B','E-μ','E-μ破碎','Mohr–Coulomb','南水','K-G'],1):
        for suffix,phase in [('S','静力'),('D','静动')]:branch('材料',name+'：'+phase,'material:M'+str(index)+suffix,'代表小工况，未穷举屈服面上的每个应力状态。')
    for subtype in range(1,7):branch('材料','DP 子类型 '+str(subtype),'material:M3S'if subtype==1 else'material:DPS'+str(subtype))
    for bits in ['00','01','10','11']:branch('材料','残余摩擦/凝聚力沿用峰值 '+bits,'extra:MC'+bits,'显式抗拉/抗压强度及非零剪胀角；自动强度另有 M8 对照。')
    branch('材料','普通、半开挖、开挖、再生、加固围岩分区','extra:HZ1','同一工况五种有效材料分区，非每个底层条件的行覆盖证明。')
    for index,name in enumerate(['三参数','七参数','九参数','六参数（西源）'],1):
        for suffix,phase in [('B','附加模型/无流变对照'),('P','填筑流变'),('F','蓄水流变')]:
            branch('流变',name+'：'+phase,'material:CR'+str(index)+suffix,status='已有兼容限制，前端拒绝'if index==4 else None)
    for flag in [0,1]:branch('动力本构','液化开关 '+str(flag),'material:LQ'+str(flag))
    for ident,name in [('DW1','水面压力'),('DW2','湿化材料转换'),('DW3','水位骤降'),('DW7','多施工阶段'),('DW8','多个施工工况'),('DC1','稳态渗流体力关联'),('DC2','瞬态最终体力关联'),('UP1','线性折减坝基扬压力'),('UP2','渗流节点水头扬压力'),('DY2','地震永久变形'),('DY3','静动材料转换'),('IC1','支持土工本构的结冰'),('DW6','线弹性结冰不兼容')]:branch('坝施工/耦合',name,'settings:'+ident)
    for ident,name in [('PT1','面板堆石坝'),('PT2','黏土心墙坝'),('PT3','沥青心墙坝'),('DW1','均质坝')]:branch('坝型',name,'settings:'+ident)
    branch('坝施工/耦合','复用基岩状态','material:RF0')
    branch('坝施工/耦合','先填筑、后续阶段单独蓄水','step:FILLONLY','原生隔离对照 F1/F2 也出现错误状态继承；不是已跑通的施工序列。','前端限制；原生诊断失败')
    branch('坝施工/耦合','非最终瞬态时刻传递与结构响应','time:CMID time:CEND coupled:MID coupled:END coupled:OFF','读取第100/200步文件；必须参考 coupled28 的响应差，而非只比较退出码。')
    branch('坝施工/耦合','不存在的瞬态时刻','step:CSTEP_BAD',status='预期拒绝')
    for ident,name in [('H01','稳态定水头'),('H02','稳态接瞬态'),('H03','稳态天然自由面'),('H04','排水井'),('H05','天然面静水对照')]:branch('渗流',name,'base:'+ident)
    for ident,name in [('FU1','上游通量'),('FD1','下游通量'),('NC0','保持天然水头'),('NC1','天然水头下限取上游'),('NC2','天然水头下限取下游'),('NH0','不继承天然水头'),('NH1','继承天然水头')]:branch('渗流',name,'settings:'+ident)
    branch('渗流','各向异性全饱和正/反水头解析对照','darcy:DARCY_F darcy:DARCY_R','原 AN1 的线性判据不适用于水头低于部分模型高程的工况。')
    branch('渗流','各向异性纯瞬态与联合','material:AN2 material:AN3')
    branch('渗流','天然面+排水井稳态组合/继承开关','water:W0 water:W1')
    branch('渗流','纯瞬态天然面和继承','water:W2','实际传入的是排水井；天然面被移除、继承为0，不能用成功运行冒充该分支通过。','当前入口不支持')
    branch('渗流','天然面/排水井联合工况','phase:H103 phase:H013 phase:H111 phase:H113','纯瞬态 H102/H112 的天然面不计通过。')
    for ident,name in [('GF1','自重侧压力与非零外面力')]:branch('地应力',name,'settings:'+ident)
    branch('地应力','三维内部合成测点回归','extra:G3')
    branch('地应力','二维内部合成测点回归','extra:G2')
    branch('地应力','退化边界测点','settings:GR1 settings:GR2','NaN未被产品当失败拦截；有效内部测点对照通过，不能说整个回归模块都坏了。','退化输入处理缺陷')
    for task,name in [(1,'不加固一次开挖'),(2,'加固一次开挖'),(3,'不加固逐级开挖'),(4,'加固逐级开挖')]:
        for method,label in [(1,'面卸载'),(2,'单元卸载')]:branch('洞室开挖',name+'：'+label,'settings:CT'+str(task)+str(method))
    branch('洞室开挖','施工日龄','settings:CD1')
    for ident,name in [('SX0','边坡分级开挖'),('SX1','边坡开挖加固'),('SX2','开挖后强度储备'),('SX3','开挖前动力构型'),('SX4','开挖后动力构型')]:branch('边坡',name,'settings:'+ident)
    for ident,name in [('B04','第二级吊车梁'),('B06','吊车梁部分释放')]:branch('支护',name,'base:'+ident)
    branch('支护','第三级安装吊车梁','phase:CL3')
    branch('支护','第一级安装吊车梁',['gaps28b:C1'],'原生直接诊断见 CPU补测_覆盖缺口；第一级未被计作通过。','原生失败')
    branch('支护','二维衬砌面卸载','base:P02')
    branch('支护','三维衬砌及地下水','base:B02 settings:GW1',status='原生失败')
    branch('支护','二维衬砌单元卸载','base:P08',status='原生失败')
    branch('支护','二维吊车梁','base:P03',status='原生失败')
    for formula in [1,2]:branch('支护','实际斜杆等效公式 '+str(formula),'settings:BF'+str(formula),'确认入口/导出/实体计算，不等于主动预应力和安装级次的工程精度验收。')
    branch('支护','主动预应力集中节点力',['extended:P5']if extended else[],
        '0/50 kN中性等效场对照已实算，IMAT正确改变但位移/应力未变；EXCAIIWL 中 NPAIR=0; GOTO555 与结果一致，不外推全部原生预应力路径。'if extended else'EXCAIIWL 中 NPAIR=0; GOTO555 是源代码事实；不外推全部初始应力路径。',
        '主动张拉效果对照未通过'if extended else'源码发现被绕过；未数值验收')
    if extended:
        branch('支护','非共节点杆与实体耦合',['extended:C1','extended:C2','extended:C4'],
            '默认添加缺IIID专用-10000标记而零刚度；现有悬浮按钮补齐后完整通过。仅杆E加倍且ALFAIE不变时JACA响应改变，证明该对照杆刚度参与；未做独立轴力解析精度验收。','默认流程失败；专用标记及刚度对照通过')
        branch('渗流','非饱和各向异性稳态',['extended:U1','extended:U2'],
            '新鲜36节点结果，正/负压、非线性收敛、互换水位镜像和流量平衡通过；不使用supp28复制的旧结果。未外推复杂自由面精度。','代表工况通过')
    branch('边界','三维粘弹性边界','base:S05 settings:DY5',status='原生失败')
    branch('边界','二维洞室粘弹时程','base:P05',status='动力前置错误阻断')
    branch('阻尼','系统/分材料及 Rayleigh 物理参数','settings:DY4 settings:DY6 material:SDAMP0 material:SDAMP1')
    branch('阻尼','洞室分材料阻尼','material:CDAMP material:PDAMP',status='动力前置错误阻断')
    branch('结果选择','储备系数指定项不输出','phase:SO0','核对仅有 CZ100CB100 输出，没有 CZ100CB105 输出。')
    for factor in range(5):branch('边坡强度','荷载/强度储备控制码 '+str(factor),'settings:SR'+str(factor),'属于物理控制选项；不新增方程/迭代求解方式测试。')
    branch('极限平衡','三算法的固定滑弧/自动搜索',[],'此前6个代表工况已完成；按要求不再扩展求解方式。','已有代表实算')
    branch('极限平衡','浸润线、Ru、地震水平/竖向/组合/反向',[],'ss28/le3/results.json：LP1 LP2 LE1 LE2 LE3 LE4 通过。','代表工况通过')
    branch('极限平衡','坡外水位组合',[],'LW1/LM1 返回 NO_VALID_SOLUTION；未独立判定不可解还是算法缺陷。','未通过，原因未定')
    branch('续算','匹配模型','front:FR0')
    branch('续算','缺少应力文件','front:FRN',status='预期拒绝')
    branch('续算','材料/坐标失配','front:FRM front:FRG','基础运行检查虽标 passed，保护验收应失败：模型变了仍复用旧状态，时程与对照相同。','失配保护缺陷')
    branch('续算','任意施工阶段断点重启',[],'现有证据是同模型仅动力续算；没有覆盖所有施工阶段的恢复与连续计算对照。','仍未全面验证')
    branch('块体稳定','二维/三维参数、ICUT/PARA导出',[],'ss28/commands2/results.json 中 BL2/BL3 仅作为导出证据。','导出通过')
    branch('块体稳定','单滑/双滑/支护后安全系数',[],'supp28 的二维输出仅265字节法向力；三维输出含零荷载且 III110 报 BLKDIR3D 错误，不能凭SAFE存在计完整求解通过。','未取得合格完整数值验收')
    branch('接触/节理','开闭、黏着与滑移',[],'现有产品没有独立设置入口或合格实算夹具；源码审计不是开闭滑移测试。','未集成/未实算')
    branch('原生额外入口','拱坝 IAUTO=1、重力坝 IAUTO=2、反演占位 IAUTO=7',[],'当前求解设置暴露土石坝而非这两个原生入口；占位入口没有实现调用。','当前产品未集成')
    branch('原生额外入口','瞬态固结/对流扩散等仅原生分支',[],'不得用现有 IPROB=22 普通渗流试算替代未暴露物理模式。','当前产品未集成')
    provenance=read(a.archive/'集成快速测试_20261128/solver_provenance.json');native_unchanged=all(Path(f['path']).is_file()and hashlib.sha256(Path(f['path']).read_bytes()).hexdigest()==f['sha256']for f in provenance['files'])
    # These four sets are disjoint new fixtures; do not sum historical suites
    # that deliberately contain reruns and overlapping physical branches.
    new=[v for k,v in cases.items()if k.split(':')[0]in ['material','extra','phase','step']and v['status']!='按用户要求排除']
    metadata=dict(archive=str(a.archive),excluded=['网格/单元类型交叉组合','GPU扩展','方程和迭代求解方式扩展'],
        branch_row_count=len(rows),new_case_count=len(new),new_status_counts=dict(Counter(c['status']for c in new)),
        native_fingerprints_unchanged=native_unchanged,global_directory_restores=restores,branches=rows,cases=cases,
        subsequent_verification=str(extended_path)if extended else None)
    output=a.archive/'报告与日志';output.mkdir(exist_ok=True)
    (output/'求解分支最终核对.json').write_text(json.dumps(metadata,ensure_ascii=False,indent=2),encoding='utf8')
    lines=['# 求解功能分支最终核对（2026-11-29更新）','',
        f'归档根目录：`{a.archive}`。按用户最新要求排除网格/单元类型组合、GPU扩展和求解方式扩展。历史日志中的原绝对路径保持不变，由目录索引映射到归档位置。','',
        '**不能认定所有求解分支均已完整数值验收。** 当前可配置功能已建立逐项账目并补测主要缺口；仍有原生错误阻断、未集成入口和未完成数值验收的功能。此清单是功能与物理开关层次的核对，不是原生每一个 IF 条件的执行覆盖率。','',
        f'本轮四套新增物理夹具合计 {len(new)} 例：'+ '，'.join(f'{k} {v}'for k,v in metadata['new_status_counts'].items())+'。不把不适用的 AN1 线性判据视为算法缺陷；全饱和正/反向解析对照以 darcy28 为准。各批次有复测和对照，不跨全部历史套件相加通过率。','',
        '2026-11-29另追加12个求解工况，8通过、4未通过，另8个交互场景检查通过；独立统计及证据见《继续验证_锚杆预应力与非饱和渗流_20261129》和《测试数量与未通过统计_20261129》。'if extended else'',
        '## 后续补测改变的结论','',
        '- followup28 在水位曲线中加入真实的中间时刻，TDTRACE 随之导出；第100步和第200步全场都已生成，中间时刻耦合并非当前软件缺失功能。coupled28 又证明对应体力被施加，结构位移响应确实不同。',
        '- darcy28 的饱和解析对照通过，原AN1的全饱和线性判据不适用。supp28超时且复用旧结果，不计有效非饱和验收；2026-11-29的U1/U2已补有效新运行、镜像/渗压/守恒检查。'if extended else'- 非饱和仍需有效新运行，supp28超时及复制旧结果不计通过。',
        '- ax28a 的内部测点回归在二维/三维均通过。旧边界测点产生NaN的问题保留为退化输入处理缺陷，不能说全部回归都失败。',
        '- 新补测文件中把“生成SAFE文件”作为块体PASSED判据，验收不充分：二维文件未提供单滑/双滑安全系数；三维日志含 `ERROR IN BLKDIR3D` 且结果有零合力。该项仍不能计完整通过。',
        '- 节理/接触和预应力的新报告包括源代码审计，不能把这类证据称为已完成所有开闭/滑移或主动预应力实算。接触入口检索应针对真实的 plugins/interfaces，而非不存在的 src 目录。','',
        '## 完整功能账目','',
        '|类别|分支|验收状态|工况／证据|说明|','|---|---|---|---|---|']
    for r in rows:lines.append('|'+ '|'.join(str(x).replace('|','／').replace('\n',' ')for x in [r['group'],r['branch'],r['status'],' '.join(r['evidence']),r['note']])+'|')
    lines+=['','## 仍不能签收为全部完成的项目','',
        '1. 原生已测失败：洞室动力、三维粘弹边界、部分衬砌/吊车梁、边坡不求模态时程及开挖前动力构型、九参数流变与破碎E-μ动态等。问题已记录，未修改求解器。',
        '2. 仍缺任意施工阶段断点恢复、精确安装生效时机及独立杆轴力/承载基准；主动预应力已实测未通过。非饱和U1/U2代表实算已补齐。块体稳定按用户要求不再继续测试。'if extended else'2. 任意施工阶段恢复、主动预应力、安装时机及杆轴力仍待完整验收；块体不再继续测试。',
        '3. 产品未集成：接触/节理独立入口，以及原生拱坝/重力坝等额外入口；不把原生有代码当成当前产品已有功能。',
        '4. 已复现集成缺陷：模型/材料变化后的续算失配保护；原生宣告成功但NaN/零响应未被产品按失败处理。',
        '',f'原生既有 {len(provenance["files"])} 项源码/二进制指纹一致：{native_unchanged}。读取到的正常结束运行目录恢复记录均通过：{all(c["verified"]for c in restores)}。本次核对没有运行求解器，也没有改写历史日志或原始JSON。','',
        '详细证据：`求解分支最终核对.json`；目录对应见归档根的 `目录索引.md`。首轮、求解设置、静动力专项及后续CPU补测报告均保留。','']
    content='\n'.join(lines);(output/'求解分支最终核对.md').write_text(content,encoding='utf8')
    (Path(__file__).resolve().parents[1]/'docs/all-solver-branches-audit-20261128.md').write_text(content,encoding='utf8')
    print({k:metadata[k]for k in ['branch_row_count','new_case_count','new_status_counts','native_fingerprints_unchanged']})


if __name__=='__main__':main()

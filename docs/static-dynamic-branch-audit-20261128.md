# 静力／动力分支专项测试（2026-11-28）

范围：当前求解设置中坝、边坡、洞室的 CPU 主模式入口；洞室另外覆盖二维。用同一小模型隔离比较“仅静力／仅动力／静动联合”以及模态、时程两开关。没有声称覆盖所有本构、单元、坝型、GPU 内部条件分支。

仅动力工况复制已完成静力计算的真实状态，记录来源、SHA256 和原始修改时间；不复制动力结果。计算后核对所复用应力、位移、本构状态未被重新计算或改写。

共 36 个工况：通过 18，预期拒绝 4，未通过 14。各条主模式均有实际启动或预期拒绝证据；入口被原生错误阻断的，后续动力算法并未完成执行。

|分支|坝（三维）|边坡（三维）|洞室（三维）|洞室（二维）|
|---|---|---|---|---|
|仅静力，保留隐藏动力勾选|通过（DST）|通过（SST）|通过（CST）|通过（PST）|
|静动联合，模态/时程均关|通过（DCS）|通过（SCS）|通过（CCS）|通过（PCS）|
|静动联合：只模态|通过（DCM）|通过（SCM）|未通过（CCM）|未通过（PCM）|
|静动联合：只时程、不求模态|通过（DCW）|未通过（SCW）|未通过（CCW）|未通过（PCW）|
|静动联合：模态＋时程|通过（DCB）|通过（SCB）|未通过（CCB）|未通过（PCB）|
|仅动力：模态|通过（DDM）|通过（SDM）|未通过（CDM）|未通过（PDM）|
|仅动力：时程、不求模态|通过（DDW）|未通过（SDW）|未通过（CDW）|未通过（PDW）|
|仅动力：模态＋时程|通过（DDB）|通过（SDB）|未通过（CDB）|未通过（PDB）|
|仅动力：未选任何任务|预期拒绝（DNO）|预期拒绝（SNO）|预期拒绝（CNO）|预期拒绝（PNO）|

## 已确认的结果

- 静力模式即使记住模态/时程设置，也没有生成新动力结果。联合模式两个动力开关均关闭时，执行静力。
- 坝的仅模态、仅时程及二者组合，在联合计算、真实静力续算中分别检查；通过要求有新模态/非零时程，不能只依靠静力文件。
- 边坡重新计算模态后做时程、以及已有静力状态继续求模态/时程的组合通过。
- 仅动力且两个任务均关闭时，四个入口均在原生启动前拒绝。

## 未通过：仅记录原生问题

- SCW/SDW：边坡关闭模态、直接做时程，原生退出成功且 IIACCE 有输出，但 IIUMAX 的相对位移全零。相同非零地震输入下 SCB/SDB 求模态后响应非零。不能将这种“成功退出”计为动力通过。PCCAE_CPU.F90:7233 将 IFMODE 直接传为 NMODES，7294 左右再交给 SLOPIKEY；保留完整导出/输出，尚未改原生实现。
- CCM/CCW/CCB/CDM/CDW/CDB：三维洞室的联合和仅动力入口分别试跑，均在读取原生生成的 IKEY 时出现 Fortran 59 语法错误。二维仅动力 PDM/PDW/PDB 同样报 IKEY 错误；二维联合 PCM/PCW/PCB 则发生原生 Fortran 157 访问违例。都未得到合格模态/时程。已选择模式、已导出和已启动，不等于后续数值分支已经跑通。此前确认 CAE08.f90:2244–2247 对洞室 DT/TSTA/TT/NMODES 存在硬编码，本轮仍只记录。
- 开挖构型和粘弹边界已有专项：SX3 开挖前构型缺应力状态文件；SX4 开挖后构型通过；S05/DY5 三维粘弹法向失败。详见求解设置报告，未把这些失败从覆盖清单里删掉。

## 源码主分支对应

|当前入口|原生条件分支|本轮证据|
|---|---|---|
|坝：CPU_AUTOPACK|PCCAE_CPU.F90:2986、3051 跳过静力；3986 跳过动力；3989/4100 分别控制模态/时程|D* 九工况|
|边坡：CPU_AUTOSLOP|6894 静力控制；6901/6902、7152/7239 模态/时程控制|S* 九工况|
|洞室：CPU_AUTOCAVE|5465 跳过静力；6192/6280 静力模式跳过动力；6203/6291 模态/时程控制|C*/P* 各九工况；动力阶段被阻断|

## 逐项运行结果

|工况|模式|模态|时程|状态|控制文件核对|静力状态文件数／未改动|诊断|
|---|---|---|---|---|---|---|
|DST|1|0|0|通过|True|0 / True||
|DCM|3|3|0|通过|True|0 / True||
|DCW|3|0|1|通过|True|0 / True||
|DCB|3|3|1|通过|True|0 / True||
|DDM|2|3|0|通过|True|9 / True||
|DDW|2|0|1|通过|True|9 / True||
|DDB|2|3|1|通过|True|9 / True||
|DNO|2|0|0|预期拒绝|拒绝前未导出|9 / True|postprocessing results were not generated; No generated analysis input directory|
|DCS|3|0|0|通过|True|0 / True||
|SST|1|0|0|通过|True|0 / True||
|SCM|3|3|0|通过|True|0 / True||
|SCW|3|0|1|未通过|True|0 / True|missing fresh finite nonzero wave response IIUMAX.TXT|
|SCB|3|3|1|通过|True|0 / True||
|SDM|2|3|0|通过|True|3 / True||
|SDW|2|0|1|未通过|True|3 / True|missing fresh finite nonzero wave response IIUMAX.TXT|
|SDB|2|3|1|通过|True|3 / True||
|SNO|2|0|0|预期拒绝|拒绝前未导出|3 / True|postprocessing results were not generated|
|SCS|3|0|0|通过|True|0 / True||
|CST|1|0|0|通过|True|0 / True||
|CCM|3|3|0|未通过|True|0 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\C\CCM－静力加模态\CASE01MODE\IKEY.DAT|
|CCW|3|0|1|未通过|True|0 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\C\CCW－静力加时程不重算模态\CASE01WAVE\IKEY.DAT|
|CCB|3|3|1|未通过|True|0 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\C\CCB－静力模态时程\CASE01MODE\IKEY.DAT|
|CDM|2|3|0|未通过|True|10 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\C\CDM－已有静力仅模态\CASE01MODE\IKEY.DAT|
|CDW|2|0|1|未通过|True|10 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\C\CDW－已有静力仅时程\CASE01WAVE\IKEY.DAT|
|CDB|2|3|1|未通过|True|10 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\C\CDB－已有静力模态时程\CASE01MODE\IKEY.DAT|
|CNO|2|0|0|预期拒绝|拒绝前未导出|10 / True|postprocessing results were not generated; No generated analysis input directory|
|CCS|3|0|0|通过|True|0 / True||
|PST|1|0|0|通过|True|0 / True||
|PCM|3|3|0|未通过|True|0 / True|forrtl: severe (157): Program Exception - access violation|
|PCW|3|0|1|未通过|True|0 / True|forrtl: severe (157): Program Exception - access violation|
|PCB|3|3|1|未通过|True|0 / True|forrtl: severe (157): Program Exception - access violation|
|PDM|2|3|0|未通过|True|13 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\P\PDM－已有静力仅模态\CASE01MODE\IKEY.DAT|
|PDW|2|0|1|未通过|True|13 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\P\PDW－已有静力仅时程\CASE01WAVE\IKEY.DAT|
|PDB|2|3|1|未通过|True|13 / True|forrtl: severe (59): list-directed I/O syntax error, unit 10, file C:\test\sd28\P\PDB－已有静力模态时程\CASE01MODE\IKEY.DAT|
|PNO|2|0|0|预期拒绝|拒绝前未导出|13 / True|postprocessing results were not generated; No generated analysis input directory|
|PCS|3|0|0|通过|True|0 / True||

原生求解器既有指纹保持不变：True；全局目录文件恢复：True。
全部工程、真实状态来源与哈希、日志、失败控制文件在 `C:/test/sd28`；机器可读汇总为 `静力动力分支结果.json`。验收检查器 15 项通过。本轮未修改产品代码或原生求解器，只新增夹具、报告和改进测试验收判据。

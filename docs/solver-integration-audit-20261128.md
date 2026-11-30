# 求解器集成检查记录（2026-11-28）

本记录为第一轮综合检查。用户随后将范围明确为“求解设置全部功能”；补充的 30 类页面、761 次控件探测、82 个原生设置工况及逐项状态见 [求解设置专项检查](solver-settings-audit-20261128.md)。下文第一轮“未验证”的部分已在专项中补测，以专项最终状态为准。

基于当前 `1e3e0e360034673246fb7814be88f26eeacc7f2f`，即恢复接入 GMDS 前代码后的版本。外部求解器源码位于 `D:/NASGEWIN64`，本轮只读，未修改、重编或提交原生求解器。

完整工程、输入、输出与日志：`C:/test/rock/集成快速测试_20261128`。原客户工程仅作模板读取。

## 已执行与结果

|层次|结果|实际范围|
|---|---|---|
|当前完整构建|通过|Qt 6.7.3 / MSVC 2022 Release|
|CTest|32/32 通过|CAD、SMESH、范围/材料选择、协议、日志、后处理及显示等|
|原生 CPU 小工况|45/58 通过，13 失败|静力、开挖、支护、动力、渗流、填筑、续算、机械/温度/梁荷载、不同实体拓扑|
|独立极限平衡|6/6 通过|固定滑面/自动搜索 × 瑞典、Bishop、Sarma；非独立精度验收|
|GPU 抽测|3/3 通过|定水头、hex8 面力、三棱柱面力；均有解析对照，不代表完整 CPU/GPU 一致性|
|参数保存恢复|两套各 9 页通过|三维实体、二维梁；非全部鼠标交互验收|
|非法边界|4/4 拒绝|冲突位移、错误自动加载模式、实体力矩、二维实体转角；均未启动原生|
|进程策略|4/4 通过|隔离替身进程，自然结束、保留错误、非零退出、手动停止；不计作数值计算|
|结果检查器|13 项通过|有限值、新结果、收敛、模态、时程、水头、位移和梁转角等判据|
|块体稳定|未通过自动链验收|真实 A0 入口 20 秒内未产生 SAFE_CAVEBLK.DAT，已停止本次测试进程|

最终判据及完整功能分类见测试目录的 `集成检查报告.md`、`功能覆盖矩阵.md` 和 `run_summary.json`。失败输入经复核后重跑，早期配置失败不作为求解器缺陷计数。

最终 13 项失败的导出输入、原生生成的 IKEY、关键结果已另外归档至 `evidence/native_failures`，13/13 输入快照均与各自运行记录的 SHA256 匹配，见该目录的 `manifest.json`。

58 个 CPU 工况的最终失败项：S05、B02、B05、B07、B08、B09、P03、P04、P05、P06、P07、P08、L07。

## 已修复的前端与测试问题

- 二维梁均布荷载类型 6 被页面最大值 4 截断，导出又按二维上限 3 丢弃。已支持保留 1–9 类型，并仅对存在二维梁的网格采用相应导出范围。M15/L06 挠度和转角解析对照通过。类型 4 原生不支持、类型 7 原生有误，仍单列。
- 原 `GdalTerrainChecks` 依赖固定用户目录，空数据后访问空形体崩溃，且包含写回用户工程的操作。已改用临时 DXF 与合成地形进行构建、洞室/边坡布尔、坝谷拟合，并检查空源安全失败。
- 回归驱动器遇到前端拒绝且没有输入目录时，现在记录失败并继续套件。新增小工程生成器、梁荷载/实体拓扑扩展、极限平衡/块体入口审计及当前证据汇总器。

## 求解器问题：仅记录

### 1. 梁局部均布荷载公式不符（L07）

二维悬臂梁 L=2m，固定端至 A=0.5m 受均布 q=1000N/m，EI=2×10⁷N·m²。

|量|解析值|原生结果|
|---|---|---|
|端挠度 m|−1.953125e−6|−2.259115e−4|
|端转角 rad|−1.0416667e−6|−1.675781e−4|

前端日志确认 LDTYPE=7、A=0.5、P=1000 原样传递。`B_VICSUB/CAE09.f90` 的 `FLTYPE` 类型 7（约 2477–2482 行）含 `RJ=(2*AL-A)*Q*(AL**3)/(2*AL**3)` 等异常公式。未修改。

### 2. 三维粘弹边界法向（S05/B09）

`TRAN3D` 收到 3 个全零点并报零边长。S05 的 20 个输入面首三角形均非退化，最小面积 3.125m²，见 `quiet_boundary_geometry_check.json`。

`CAE09.f90:13087` 的 `GEDYNA_NORM` 使用未在该过程赋值或传入的 `KETYPE`、`NDIM`，是明确源码风险。与本次失败的完整因果仍需原生调试确认。

### 3. 三维衬砌法向/节点索引（B02/B05）

有效加固输入后，调用栈为 `CHENIIWL → FREEFTVECT → XYXYA`，在 `CAE02.f90:470` 访问 `XY(0,...)`。

`CAE08.f90:2724` 附近的 `FREEFTVECT` 对未赋值的局部数组 `JMC` 调用 `INDEP`，再使用生成的 NA/NB/NC 取坐标。输入衬砌边界中的节点为正常正编号。二维面力卸载衬砌 P02 通过，不能据此认可三维分支。

### 4. 二维吊车梁应力分量（P03）

`READRR/CAE05.f90:2398` 按文件声明的第 4 分量读取，接收数组 RR 第二维上限为 3，触发 Fortran 408 越界。保留数据及调用栈；前后文件分量约定仍需核对。

三维安装阶段 2 的 B04/B06 已通过，释放系数 1.0/0.5 的 DCL 位移分别产生约 4.9948e−5m、1.676364e−4m 最大差异，见 `crane_release_comparison.json`。B03 请求阶段 1 被当前界面恢复为阶段 2，不能算作第 1 级安装已验证。

### 5. 洞室动力控制与生成的 IKEY（B07/B08/P04/P05/P06）

实际计算在 `READ_IKEY/CAE01.f90:2036` 附近读取原生生成的 IKEY 时出现 Fortran 59 语法错误，未生成合格的新模态/时程。

另确认 `CAE08.f90:2244–2247` 硬编码 `DT=.0002, TSTA=0, TT=100, NMODES=0`，覆盖用户参数。这是独立源码事实，不能把所有读文件错误都归因于这四行。

### 6. 单元卸载后的模态/衬砌（P07/P08）

分别从 `DYNAIIWL`、`CHENIIWL` 进入 `WRIT_IIWL`，在 `CAE01.f90:2905` 写单元应力荷载时访问违例。原始调用栈已保存，未修改求解器。

## 前端配置缺口与未验收项

- 开启“加固开挖”同时关闭加固参数场时，前端删除 ALFA 文件但仍允许启动，原生随后报缺文件。本轮补齐真实非零概化参数场后，B03/B04/B06/B10/P02 通过。这属于配置/校验缺口，不再误记为原生算法缺陷；生产校验未改。
- 有效静力复用后 D17 产生了新时程，但当前代码未检出旧测试要求的 `STATIC_STATE.json` 证书功能。复制文件的 SHA256 记录只证明试验来源，不证明软件有模型/状态失配保护；相关 3 项旧负向测试明确跳过。
- 13 种材料的默认参数导出逐项检查：12 项有输出，线弹性因默认模量空值被拒绝；有效模量的线弹性材料在 D06/D12 实际运行。未逐本构做承载/屈服精度验收，梁/杆默认模型在实体 fixture 上的导出也不等于单元兼容性验收。
- 库水/骤降/结冰、完整渗流结构耦合、显式锚杆锚索、接触节理、任意三维梁、完整 TRACE 编辑交互、复杂几何与大规模性能仍未做专项原生验收。矩阵明确标记，不能把协议检查或界面存在当作计算通过。
- 块体稳定当前为外部 A0 交互入口，自动运行未完成，不据此下算法错误结论。

## 复现

使用新目录生成工程，不覆盖现有套件。构建 `SolverRegressionDriver` 后依次运行（PowerShell，`$build` 指当前构建目录，`$suite` 指新目录）：

```powershell
python -X utf8 tests/build_current_integration_suite.py --output $suite
python -X utf8 tests/extend_beam_load_type_checks.py $suite
python -X utf8 tests/extend_solid_element_checks.py $suite --driver "$build/SolverRegressionDriver.exe"
python -X utf8 tests/run_geotechnical_regression.py $suite --driver "$build/SolverRegressionDriver.exe" --devices cpu --timeout 20 --postprocess
python -X utf8 tests/extend_dam_reuse_regression.py $suite --static-folder CASE01PACK01 --allow-uncertified
python -X utf8 tests/run_geotechnical_regression.py $suite --driver "$build/SolverRegressionDriver.exe" --cases D17 --devices cpu --timeout 20 --postprocess
python -X utf8 tests/audit_additional_solver_entries.py $suite --driver "$build/SolverRegressionDriver.exe"
```

原生计算必须串行，测试器检查已有进程，持有目录协议锁，并在退出时恢复 C/D 盘的 IIIDIR。新建 fixture 的早期失败、未运行项、CPU/GPU 抽测和最终完整重跑分别保留，不能混合计为“全功能全部通过”。

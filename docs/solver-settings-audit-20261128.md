# 求解设置功能检查（2026-11-28）

静力／动力主模式后续另建 36 个隔离工况补测，逐分支最终结果见 [静力／动力分支专项](static-dynamic-branch-audit-20261128.md)。该专项区分“已启动入口”和“后续动力算法真正完成”，包含本表之后补充的仅动力与不求模态时程分支。

范围为当前 `plugins/Base_Solver` 的全部页面类别与功能分支。原生求解器仅只读检查；客户工程仅作模板，试算均在 `C:/test/ss28` 的隔离副本中执行。

“覆盖”表示列出功能、执行相应层次的测试并标明结果；不表示全部计算成功，也不表示穷举全部参数组合、鼠标手势或工程精度。控件保存测试、输入导出测试和实际数值计算分别计数。

- 页面类别：30；控件探测：761 次；可见控件保存恢复差异：0。
- 完整工程保存/重开：7/7；不排序根分析队列或同类开挖级次。
- 新增原生 CPU 工况：82；计算通过 72；计算未通过 6；预期输入拒绝 4。
- 极限平衡补充工况：8/10；此前固定/自动搜索 × 三算法另外 6/6 通过。
- 批量全选/清空、真实串行计算、停止、失败后继续、二维/三维测点导入、块体输入导出：7/7 指令检查通过。块体两项只计导出。
- 真实边界批量添加/清空：6 类通过；六种分析创建、复制、改名、删除及滑面排序通过。
- 水位曲线增删/重置、湿化/骤降新增关系、动力材料映射增删、强度储备行增删通过。
- 二维网格、三维网格、可见几何面与 DAT 四种断面来源通过；几何项使用真实页面消费的 VTK 表面接口，不等于测过 CAD 建模。
- 完整 Release 构建通过；CTest 32/32 通过。此前 GPU 三个解析补丁通过；本轮 82 个设置工况没有全部进行 GPU 对照。
- 求解器源码/部署二进制等 67 个已有指纹均保持一致：True；各次 C:/D:/IIIDIR 均恢复。

## 本轮前端修复

渗流、坝面/坝底应力边界的分组悬停预览、关闭清理和“批量添加”对 lambda 使用了 Qt::UniqueConnection，Qt 不支持这种组合，连接未建立。已移除无效标记；反复进入页面后测试添加/清空，六类边界通过。应力页原有 disconnect 仍保留，避免重复连接。

## 功能分支与实算对应

|功能|工况／证据|状态范围|
|---|---|---|
|CPU/GPU、批量全选清空/运行/停止/失败后继续|Root 控件；BT/ST/ER；此前 GPU H01/M01/E02|参数与队列通过；GPU 仅三个解析抽测|
|稳态、瞬态、稳态接瞬态；上下游定水头/时变水头|DS1 DS3；此前 H01 H02 H05；曲线动作|通过，水头解析基准见此前报告|
|上下游通量、天然渗流修正、继承水头、排水井|FU1 FD1 NC0 NC1 NC2 NH0 NH1；此前 H03 H04|通过；无复杂自由面通用精度验收|
|混凝土面板坝、黏土/沥青心墙坝与区域校验|PT1 PT2 PT3 DT1 DT2 DT3|三个正确分区通过，三个缺分区按预期拒绝|
|分层填筑、多阶段、多施工工况、水面压力|DW1 DW7 DW8；此前 D06|通过|
|湿化材料转换、骤降、填筑/蓄水蠕变|DW2 DW3 DW4 DW5 CC0 CC1 CC2|通过；非零蠕变位移对比见下文|
|结冰区域及膨胀量|DW6 IC1|受支持 Nanshui 材料通过；线弹性分支不支持|
|渗流-结构耦合、坝基扬压力|DC1 DC2 PS1 UP1 UP2|同网格稳态/瞬态关联及两种扬压力通过|
|坝迭代方法、平均应力选项、上游方向|DI1..DI4 DP1..DP4 AX1 AX2 AX3|X/Y 通过；Z 按现有能力拒绝|
|坝模态阶数、时程、永久变形、静动材料转换|DM1 DM5 DY1 DY2 DY3|通过，检查新模态/非零时程/永久变形输出|
|Rayleigh/分材料阻尼、三维粘弹边界|DY4 DY6 DY5|两种阻尼通过；粘弹法向原生失败|
|边坡五种计算/折减方法、三种迭代、储备系数/输出标记|SR0..SR4 SI0..SI3；控件/行操作|通过；不等于临界失稳系数已做独立精度验收|
|边坡静力/静动/仅动力续算、前后构型|此前 S01..S04；SD2 SX3 SX4|普通动力及真实状态续算通过；开挖前构型 SX3 缺状态文件|
|边坡开挖级次、概化加固、开挖后强度储备|SX0 SX1 SX2|先地应力再两级开挖，通过|
|地应力自重、侧压力系数、非零外面力|GF1；此前 B01/P01|通过，IGEOS mode=0/force=1 已核对|
|地应力侧立面/方向、实测回归、比例因子|GR1 GR2；IM3 IM2；控件探测|导入/保存/导出通过；二维三维回归后出现 NaN，未通过数值验收|
|洞室多工况/级次、施工日龄、卸载方法|CT11 CT12 CT21 CT22 CT31 CT32 CT41 CT42 CD1|四种开挖任务 × 两卸载方法通过|
|概化加固、显式杆与两种等效公式|CT21..CT42 BF1 BF2；此前 B10|概化与连接到实体节点的实际斜杆算例通过；无杆承载精度认证|
|吊车梁区域/安装级次/释放系数|此前 B03 B04 B05 B06 P03；控件探测|部分通过；B03 请求第1级被恢复为第2级，未计第1级通过；P03 原生越界|
|衬砌内外边界/地下水关联|GW1；此前 B02 P02 P08|二维部分通过；三维衬砌/二维单元卸载有原生失败|
|洞室模态/时程/粘弹边界|此前 B07 B08 B09 P04 P05 P06 P07|实际入口已跑，原生失败，不计通过|
|极限平衡断面源、坐标/分段/材料与编辑状态|LS2 LS3；30 类页面控件清单|来源与参数绑定通过；未逐一模拟图上拖拽手势|
|固定滑面/自动搜索、瑞典/Bishop/Sarma、步长/分条/目标值|此前六工况；LS1 LF1|通过，无独立安全系数精度基准|
|浸润线、Ru、坡外水位、水平/竖向地震及正反方向|LP1 LP2 LW1 LE1 LE2 LE3 LE4 LM1|孔压/地震通过；含坡外水位两组合返回 NO_VALID_SOLUTION，原因待定|
|块体二维/三维滑面、坐标/方位/侧向、材料参数|BL2 BL3；页面控件；原 A0 20 秒入口|参数与 ICUT/PARA/MESG227 导出通过；外部交互求解链未自动完成，无 SAFE 结果|

## 未通过与限制：求解器不修改

- DY5：真实三维粘弹边界已选非退化面，原生 TRAN3D 法向失败；此前 S05 同类失败。CAE09.f90 的 GEDYNA_NORM 中 KETYPE/NDIM 使用问题已在前报告记录。
- GW1：同网格地下水结果已关联，三维衬砌仍在原生 FREEFTVECT/XY(0) 失败，见 CAE08.f90:2724、CAE02.f90:470。
- DW6：线弹性材料进入结冰分支触发 `DDKESOIL_INIT:UNEXPECTED IBUCK`；CAE07.f90:9363 附近仅处理若干土工本构。IC1 用受支持 Nanshui 材料后通过。
- SX3：ISLOP 明确选择开挖前构型、静动模式和因子 1；原生执行后 CASE01 缺 `ISGMAR_CZ100CB100.TXT`，模态复制失败。PCCAE_CPU.F90:7185–7188 依赖此文件；SX4 开挖后构型通过。保留为流程问题，未伪造或挪用应力状态绕过。
- GR1/GR2：已核对 IGEOS mode=1 与六个实测点，修正了测试夹具最初字符串模式与侧立面方向配置。最终二维、三维回归系数 `IISGHG.TXT` 仍有 NaN，并传播到开挖。CAE09.f90:10887 调用 CAGAUS 前后无退化/非有限结果拒绝。当前小样例不足以确认所有回归模型都失败；不能计通过，前端也未将这种“原生宣告成功但结果非有限”自动判失败。
- LW1/LM1：独立引擎对含坡外水位的小样例返回 code=4 / NO_VALID_SOLUTION；尚未独立证明是输入可解性或算法缺陷，记录待核。
- 洞室动力、三维衬砌、二维吊车梁等此前已失败的分支继续保留，详见 `docs/solver-integration-audit-20261128.md`。
- A0 块体外部流程20秒内未自动结束且无 SAFE_CAVEBLK.DAT，仅确认调用及导出，不宣称块体计算通过。

四个控件探测保存差异全部发生在隐藏派生字段：洞室旧 comboIfSeep 的 line_3 受地下水开关覆盖（二维/三维各一项），极限平衡隐藏分析视图的两项显示状态由断面页面恢复。可见设置未发现丢失。

蠕变专用对照使用非零 shenzhujiang_creep 参数（α=.004、b=.0009、d=.007）：CC0 最大位移 .008659659 m；CC1/CC2 .008665189 m，且分别产生 PLIU/FLIU 输出。证明这两个入口参与计算，不替代时间效应精度基准。

## 逐页与逐控件清单

每一项列出实际页面控件及枚举选项。这里的“探测”仅表示绑定/保存恢复；数值结果按上表和工况表判断。图上拾取、拖拽、曲线外观及所有上下文表格菜单没有逐手势穷举，不能据此声称所有 GUI 交互已验收。

### 上游渗流边界 — SeepageBoundary / SeepageBoundaryUpstreamWater

工程：DA, SE；探测 34 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|点选节点 / checkEnablePointPick|QCheckBox||2|
|分组类型 / 按分组添加 / comboBoxDim|CustomComboBox|全部边界分组 (-1)；点分组 (0)；线分组 (1)；面分组 (2)|4|
|分组类型 / 按分组添加 / comboBoxGroup|CustomComboBox||0|
|初始水头 / 取节点高程 / 水头处理 / comboNaturalCorrection|QComboBox|保持天然水头 (None)；下限取上游水头 (None)；下限取下游水头 (None)|3|
|类型 / 上游水位 / 水位调节 / 上游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / comboBoundaryConditionType|QComboBox|水位边界 (0)；通量边界 (1)|2|
|类型 / 上游水位 / 水位调节 / 上游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / spinWaterLevel|QDoubleSpinBox||1|
|类型 / 上游水位 / 水位调节 / 上游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / spinFlux|QDoubleSpinBox||1|
|类型 / 上游水位 / 水位调节 / 上游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / tableWaterLevelCurve|QTableWidget||2|
|显示当前水位 / checkShowWaterLevelPreview|QCheckBox||2|
|渗流边界设置 / tableNodes|QTableWidget||0|

### 下游渗流边界 — SeepageBoundary / SeepageBoundaryDownstreamWater

工程：DA, SE；探测 34 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|点选节点 / checkEnablePointPick|QCheckBox||2|
|分组类型 / 按分组添加 / comboBoxDim|CustomComboBox|全部边界分组 (-1)；点分组 (0)；线分组 (1)；面分组 (2)|4|
|分组类型 / 按分组添加 / comboBoxGroup|CustomComboBox||0|
|初始水头 / 取节点高程 / 水头处理 / comboNaturalCorrection|QComboBox|保持天然水头 (None)；下限取上游水头 (None)；下限取下游水头 (None)|3|
|类型 / 下游水位 / 水位调节 / 下游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / comboBoundaryConditionType|QComboBox|水位边界 (0)；通量边界 (1)|2|
|类型 / 下游水位 / 水位调节 / 下游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / spinWaterLevel|QDoubleSpinBox||1|
|类型 / 下游水位 / 水位调节 / 下游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / spinFlux|QDoubleSpinBox||1|
|类型 / 下游水位 / 水位调节 / 下游边界通量 / 水位变化过程 / 时间递增，覆盖分析时段。 / 高程 0 ～ 5 m；水位穿过边界。 / tableWaterLevelCurve|QTableWidget||2|
|显示当前水位 / checkShowWaterLevelPreview|QCheckBox||2|
|渗流边界设置 / tableNodes|QTableWidget||0|

### 天然渗流初始面 — SeepageNaturalBoundary / SeepageBoundaryNaturalSeepage

工程：DA, SE；探测 26 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|点选节点 / checkEnablePointPick|QCheckBox||2|
|分组类型 / 按分组添加 / comboBoxDim|CustomComboBox|全部边界分组 (-1)；点分组 (0)；线分组 (1)；面分组 (2)|4|
|分组类型 / 按分组添加 / comboBoxGroup|CustomComboBox||0|
|初始水头 / 取节点高程 / 水头处理 / comboNaturalCorrection|QComboBox|保持天然水头 (0)；下限取上游水头 (1)；下限取下游水头 (2)|3|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / comboBoundaryConditionType|QComboBox||0|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / spinWaterLevel|QDoubleSpinBox||1|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / spinFlux|QDoubleSpinBox||1|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / tableWaterLevelCurve|QTableWidget||0|
|显示边界预览 / checkShowWaterLevelPreview|QCheckBox||2|
|渗流边界设置 / tableNodes|QTableWidget||0|

### 排水井区域 — SeepageBoundary / SeepageBoundaryDrainWell

工程：DA, SE；探测 26 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|点选节点 / checkEnablePointPick|QCheckBox||2|
|分组类型 / 按分组添加 / comboBoxDim|CustomComboBox|全部边界分组 (-1)；点分组 (0)；线分组 (1)；面分组 (2)|4|
|分组类型 / 按分组添加 / comboBoxGroup|CustomComboBox||0|
|初始水头 / 取节点高程 / 水头处理 / comboNaturalCorrection|QComboBox|保持天然水头 (None)；下限取上游水头 (None)；下限取下游水头 (None)|3|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / comboBoundaryConditionType|QComboBox||0|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / spinWaterLevel|QDoubleSpinBox||1|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / spinFlux|QDoubleSpinBox||1|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / tableWaterLevelCurve|QTableWidget||0|
|显示边界预览 / checkShowWaterLevelPreview|QCheckBox||2|
|渗流边界设置 / tableNodes|QTableWidget||0|

### 填筑与三级蓄水 — FillStorageCycle / FillStorageCycle

工程：DA；探测 48 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|坝基渗透荷载 / 坝体渗流体力 / 坝体水压力 / comboIFIIWL_SEEP|QComboBox|不施加坝基扬压力 (0)；按折减系数线性分布 (1)；按渗流场节点水头计算 (2)|3|
|坝基渗透荷载 / 坝体渗流体力 / 坝体水压力 / comboIFIIWL_BODY|QComboBox|不考虑 (0)；读取渗流结果（水头 + 节点体力） (2)|2|
|坝基渗透荷载 / 坝体渗流体力 / 坝体水压力 / comboIFIIWL_FACE|QComboBox|不考虑 (0)；考虑水面压力 (1)|2|
|来源工况 / 结果类型 / 用于坝体渗流体力计算。 / comboSeepageSource|QComboBox|未选择渗流工况 ()；DS1－同网格稳态渗流 ({beacc164-10cc-4ce8-8997-2797a5dd25e9})；DS3－同网格组合渗流 ({aa3f5347-fefc-4fc7-8227-0b8c64bf087a})|3|
|来源工况 / 结果类型 / 用于坝体渗流体力计算。 / comboSeepageResultType|QComboBox|稳态结果 (steady)；非稳态结果 (transient)|2|
|计算时刻 / 关联工况暂无可用的非稳态时刻结果。 / comboSeepageTransientStep|QComboBox|请选择非稳态计算时刻 ()|1|
|湿化计算 / groupWet|QGroupBox||2|
|共 1 组 / comboIFWET|QComboBox|不考虑 (0)；考虑 (1)|2|
|共 1 组 / |QTableWidget||2|
|水位骤降计算 / groupDrop|QGroupBox||2|
|共 1 组 / comboIFDROP|QComboBox|不考虑 (0)；考虑 (1)|2|
|共 1 组 / |QTableWidget||2|
|提取阶数 / comboIFMODE|QComboBox|不计算 (0)；计算 (1)|2|
|提取阶数 / editModalOrder|QLineEdit||1|
|设置当前计算工况需要执行的动力任务；静力－动力材料转换仅对当前工况生效。 / 模态分析 / 地震波时程分析 / 地震永久沉降 / 计算时步 / 起始时间 / 终止时间 / 一阶圆频率 ω1 / comboIFWAVE|QComboBox|不计算 (0)；计算 (1)|2|
|设置当前计算工况需要执行的动力任务；静力－动力材料转换仅对当前工况生效。 / 模态分析 / 地震波时程分析 / 地震永久沉降 / 计算时步 / 起始时间 / 终止时间 / 一阶圆频率 ω1 / comboIFSETT|QComboBox|不计算 (0)；计算 (1)|2|
|设置当前计算工况需要执行的动力任务；静力－动力材料转换仅对当前工况生效。 / 模态分析 / 地震波时程分析 / 地震永久沉降 / 计算时步 / 起始时间 / 终止时间 / 一阶圆频率 ω1 / editDT|QLineEdit||1|
|设置当前计算工况需要执行的动力任务；静力－动力材料转换仅对当前工况生效。 / 模态分析 / 地震波时程分析 / 地震永久沉降 / 计算时步 / 起始时间 / 终止时间 / 一阶圆频率 ω1 / editTSTA|QLineEdit||1|
|设置当前计算工况需要执行的动力任务；静力－动力材料转换仅对当前工况生效。 / 模态分析 / 地震波时程分析 / 地震永久沉降 / 计算时步 / 起始时间 / 终止时间 / 一阶圆频率 ω1 / editTEND|QLineEdit||1|
|设置当前计算工况需要执行的动力任务；静力－动力材料转换仅对当前工况生效。 / 模态分析 / 地震波时程分析 / 地震永久沉降 / 计算时步 / 起始时间 / 终止时间 / 一阶圆频率 ω1 / editWOMI1|QLineEdit||1|
|启用模态分析或地震波时程分析后使用下列材料转换关系。 / |QTableWidget||0|
|填筑蓄水 / |QTableWidget||12|

### 动力分析 — DamDynamicAnalysis / DamDynamicAnalysis

工程：DA；探测 13 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / comboIFMODE|QComboBox|不计算 (0)；计算 (1)|2|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / editModalOrder|QLineEdit||1|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / comboIFWAVE|QComboBox|不计算 (0)；计算 (1)|2|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / comboIFSETT|QComboBox|不计算 (0)；计算 (1)|2|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / editDT|QLineEdit||1|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / editTSTA|QLineEdit||1|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / editTEND|QLineEdit||1|
|模态分析 / 提取阶数 / 地震波时程分析 / 地震永久沉降 / 计算时步 DT / 起始时间 TSTA / 终止时间 TEND / 一阶圆频率 ω1 / editWOMI1|QLineEdit||1|
|启用模态分析或地震波时程分析后设置材料转换关系。 / 共 1 组 / dynamicMaterialTable|QTableWidget||2|

### 上游水压力作用面 — StressBoundary / StressBoundaryDamUpstream

工程：DA；探测 0 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|应力边界设置 / 提示：可框选网格面，或按边界分组添加。 / 提示：按住上档键拖拽框选，按住控制键拖拽取消选择 / comboBoxGroup|CustomComboBox||0|

### 坝基扬压力作用面 — StressBoundary / StressBoundaryDamBase

工程：DA；探测 0 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|应力边界设置 / 提示：可框选网格面，或按边界分组添加。 / 提示：按住上档键拖拽框选，按住控制键拖拽取消选择 / comboBoxGroup|CustomComboBox||0|

### 结冰区域 — DamIceRegion / DamIceRegion

工程：DA；探测 13 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|点选节点 / checkEnablePointPick|QCheckBox||2|
|分组类型 / 按分组添加 / comboBoxDim|CustomComboBox|全部边界分组 (-1)；点分组 (0)；线分组 (1)；面分组 (2)|4|
|分组类型 / 按分组添加 / comboBoxGroup|CustomComboBox||0|
|初始水头 / 取节点高程 / 水头处理 / comboNaturalCorrection|QComboBox|保持天然水头 (None)；下限取上游水头 (None)；下限取下游水头 (None)|3|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / comboBoundaryConditionType|QComboBox||0|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / spinWaterLevel|QDoubleSpinBox||1|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / spinFlux|QDoubleSpinBox||1|
|类型 / 水位 / 水位调节 / 边界通量 / - / 水位变化过程 / 时间递增，覆盖分析时段。 / - / tableWaterLevelCurve|QTableWidget||0|
|显示边界预览 / checkShowWaterLevelPreview|QCheckBox||2|
|渗流边界设置 / tableNodes|QTableWidget||0|

### 粘弹性边界 — QuietBoundary / QuietBoundary

工程：DA, CA, CP, SL；探测 0 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|应力边界设置 / 提示：可框选网格面，或按边界分组添加。 / 提示：按住上档键拖拽框选，按住控制键拖拽取消选择 / comboBoxGroup|CustomComboBox||0|

### DS1－同网格稳态渗流 — SeepageAnalysis / SeepageAnalysis

工程：DA, SE；探测 30 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|计算类型 / 最大迭代次数 / 天然渗流场 / 天然水头继承 / 排水井 / 天然水头在“天然渗流初始面”中设置。 / comboComputeType|QComboBox|稳定渗流 (1)；非稳定渗流 (2)；稳定 + 非稳定 (3)|3|
|计算类型 / 最大迭代次数 / 天然渗流场 / 天然水头继承 / 排水井 / 天然水头在“天然渗流初始面”中设置。 / spinIter|QSpinBox||1|
|启用 / checkNaturalFreeSurface|QCheckBox||2|
|计算类型 / 最大迭代次数 / 天然渗流场 / 天然水头继承 / 排水井 / 天然水头在“天然渗流初始面”中设置。 / comboItagFree|QComboBox|不继承天然水头 (0)；继承天然水头 (1)|2|
|启用 / checkDrainWell|QCheckBox||2|
|时间步长 / 起始时间 / 终止时间 / 水位过程需覆盖起止时间。 / spinDt|QDoubleSpinBox||1|
|时间步长 / 起始时间 / 终止时间 / 水位过程需覆盖起止时间。 / spinTsta|QDoubleSpinBox||1|
|时间步长 / 起始时间 / 终止时间 / 水位过程需覆盖起止时间。 / spinTend|QDoubleSpinBox||1|
|spinMainPropertyNo / spinMainPropertyNo|QSpinBox||1|
|spinControlledPropertyNo / spinControlledPropertyNo|QSpinBox||1|

### DW1－蓄水面压力 — DamAnalysis / DamAnalysis

工程：DA；探测 49 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|计算类型 / 坝体类型 / comboLine19|QComboBox|仅静力计算 (1)；仅动力计算（使用本工况已有静力结果） (2)；先静力后动力计算 (3)|3|
|计算类型 / 坝体类型 / comboDamType|QComboBox|均质坝 (4)；混凝土面板堆石坝 (1)；粘土心墙堆石坝 (2)；沥青心墙堆石坝 (3)|4|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / comboMethodIter|QComboBox|中点增量法（土坝填筑） (4)|1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editIter|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editLine21|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editX1|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editX2|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editX3|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editAlfa1|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editAlfa2|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / editAlfa3|QLineEdit||1|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / comboAxisUp|QComboBox|X 轴 (1)；Y 轴 (2)；Z 轴 (3)|3|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / comboPgen|QComboBox|三向平均 (1)；中小主应力平均 (2)；两种平均再平均 (3)；按主应力条件切换 (4)|4|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / comboIfRock|QComboBox|优先复用已有基岩状态 (0)；本次重新计算基岩自重 (1)|2|
|迭代方法 / 最大迭代次数 / 蠕变计算时间步长 / 扬压力折减位置 X1 / 扬压力折减位置 X2 / 扬压力折减位置 X3 / 折减系数 α1 / 折减系数 α2 / 折减系数 α3 / 上下游轴向 / 平均应力方式 / 岩体自重计算 / 地基材料处理 / comboIfIso|QComboBox|按建模材料计算 (0)|1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / comboLine15|QComboBox|系统统一阻尼 (0)；按材料分别设置阻尼 (1)|2|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / comboLine16|QComboBox|非瑞雷阻尼 (0)；瑞雷阻尼 (1)|2|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine17|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine18|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine22|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine23|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine24|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine25|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine26|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine27|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine28|QLineEdit||1|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / comboLine29|QComboBox|不计算 (0)；计算 (1)|2|
|阻尼类型 / 瑞雷阻尼 / 质量阻尼系数 / 刚度阻尼系数 / 水平最大地震加速度 / 竖向最大地震加速度 / 反应谱第一特征周期（秒） / 反应谱第二特征周期（秒） / 反应谱最大放大系数 / 反应谱指数 / 地震震级 / 模态特征值求解 / 模态阶数 / editLine30|QLineEdit||1|
|启用粘弹性边界 / quietBoundaryCheck|QCheckBox||2|
|结冰变形 / groupFreezeThaw|QGroupBox||2|
|启用后，请在“结冰区域”选择受冰冻作用的节点。 / 冰线膨胀率 / editLine37|QLineEdit||1|
|已识别现有分层：坝基 4 个单元，坝体 8 个单元，共 2 个填筑层 / 坝体填筑层数 / constructionRegionTable|QTableWidget||1|
|已识别现有分层：坝基 4 个单元，坝体 8 个单元，共 2 个填筑层 / 坝体填筑层数 / fillLayerCount|QSpinBox||1|

### 计算分析 — SolverRoot / display

工程：DA, CA, CP, SL, SE, LE, BL；探测 21 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|计算设备 / 方程求解方式 / comboComputeDevice|QComboBox|CPU 计算 (cpu)；GPU 计算 (gpu)|2|
|计算设备 / 方程求解方式 / comboGpuMode|QComboBox|GPU 加速求解（IDEVICE=1） (1)|1|

### 侧立面 — GeoStressRegressionSideFace / GeoStressRegressionSideFace

工程：CA, CP, SL；探测 30 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|提示：Shift 框选网格面，Ctrl 取消选择。 / 批量选择 / groupCombo|CustomComboBox||0|
|开启面点选 / pickEnableCheckBox|QCheckBox||2|
|侧面约束方向 / 侧压高程 H (m) / 视图调节 / 介质密度 ρ (kg/m³) / 附加常压 p₀ (Pa) / p = ρg·max(H-z, 0) + p₀ / idirCombo|QComboBox|X 方向 (1)；Y 方向 (2)；Z 方向 (3)|3|
|侧面约束方向 / 侧压高程 H (m) / 视图调节 / 介质密度 ρ (kg/m³) / 附加常压 p₀ (Pa) / p = ρg·max(H-z, 0) + p₀ / heightSpinBox|QDoubleSpinBox||1|
|侧面约束方向 / 侧压高程 H (m) / 视图调节 / 介质密度 ρ (kg/m³) / 附加常压 p₀ (Pa) / p = ρg·max(H-z, 0) + p₀ / gamaSpinBox|QDoubleSpinBox||1|
|侧面约束方向 / 侧压高程 H (m) / 视图调节 / 介质密度 ρ (kg/m³) / 附加常压 p₀ (Pa) / p = ρg·max(H-z, 0) + p₀ / pgroutSpinBox|QDoubleSpinBox||1|
|显示侧压预览 / showPreviewCheckBox|QCheckBox||2|

### 实测地应力 — GeoStressRegressionMeasurePoint / GeoStressRegressionMeasurePoint

工程：CA, CP, SL；探测 6 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|开启节点点选 / pickEnableCheckBox|QCheckBox||2|
|measureTable / measureTable|QTableWidget||0|

### 外面力 — GeoStressRegressionOuterForce / GeoStressRegressionOuterForce

工程：CA, CP, SL；探测 15 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|提示：Shift 框选网格面，Ctrl 取消选择。 / 批量选择 / groupCombo|CustomComboBox||0|
|开启面点选 / pickEnableCheckBox|QCheckBox||2|
|X 方向力 / Y 方向力 / Z 方向力 / 三个方向力均为 0 时，仅生成地表面，不施加外力。 / fxEdit|QLineEdit||1|
|X 方向力 / Y 方向力 / Z 方向力 / 三个方向力均为 0 时，仅生成地表面，不施加外力。 / fyEdit|QLineEdit||1|
|X 方向力 / Y 方向力 / Z 方向力 / 三个方向力均为 0 时，仅生成地表面，不施加外力。 / fzEdit|QLineEdit||1|

### 衬砌内边界 — CaveLiningInnerBoundary / CaveLiningInnerBoundary

工程：CA, CP；探测 0 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|应力边界设置 / 提示：可框选网格面，或按边界分组添加。 / 提示：按住上档键拖拽框选，按住控制键拖拽取消选择 / comboBoxGroup|CustomComboBox||0|

### 衬砌外边界 — CaveLiningOuterBoundary / CaveLiningOuterBoundary

工程：CA, CP；探测 0 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|应力边界设置 / 提示：可框选网格面，或按边界分组添加。 / 提示：按住上档键拖拽框选，按住控制键拖拽取消选择 / comboBoxGroup|CustomComboBox||0|

### 吊车梁区域 — CaveCraneBeamArea / CaveCraneBeamArea

工程：CA, CP；探测 10 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|分组 / groupCombo|CustomComboBox|围岩（编号 3） (3)；待开挖围岩（编号 4） (4)；再生混凝土衬砌（编号 5） (5)；独立吊车梁（编号 6） (6)；第二级待开挖围岩（编号 7） (7)|5|

### 开挖体（层号 -1） — CaveExcavationBody / CaveExcavationBody

工程：CA, CP；探测 16 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|开挖层号 / excavationLayerSpinBox|QSpinBox||1|
|分组 / groupCombo|CustomComboBox|围岩（编号 3） (3)；待开挖围岩（编号 4） (4)；再生混凝土衬砌（编号 5） (5)；独立吊车梁（编号 6） (6)；第二级待开挖围岩（编号 7） (7)|5|
|启用视图点选 / |QCheckBox||2|

### 地应力回归分析 — GeoStressRegression / GeoStressRegressionAnalysis

工程：CA, CP, SL；探测 15 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|地应力回归参数 / 虚拟自重应力场参与系数 / 地应力计算方式 / 预留字段 / 侧压力系数 / 侧立面和实测地应力点在此模式下不参与计算；可使用侧压力系数与“外面力”修正自重应力场。 / factorEdit|QLineEdit||1|
|地应力回归参数 / 虚拟自重应力场参与系数 / 地应力计算方式 / 预留字段 / 侧压力系数 / 侧立面和实测地应力点在此模式下不参与计算；可使用侧压力系数与“外面力”修正自重应力场。 / calcModeCombo|QComboBox|仅计算自重应力 (None)；按实测地应力多元回归 (None)|2|
|地应力回归参数 / 虚拟自重应力场参与系数 / 地应力计算方式 / 预留字段 / 侧压力系数 / 侧立面和实测地应力点在此模式下不参与计算；可使用侧压力系数与“外面力”修正自重应力场。 / reservedEdit|QLineEdit||1|
|地应力回归参数 / 虚拟自重应力场参与系数 / 地应力计算方式 / 预留字段 / 侧压力系数 / 侧立面和实测地应力点在此模式下不参与计算；可使用侧压力系数与“外面力”修正自重应力场。 / lambdaEdit|QLineEdit||1|

### 开挖与加固分析 — CaveSupportComputation / CaveSupportComputation

工程：CA, CP；探测 136 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|计算类型 / comboCalculationType|QComboBox|仅进行静力开挖计算 (1)；仅进行动力计算 (2)；静力开挖后继续动力计算 (3)|3|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / comboIfSeep|QComboBox|不考虑 (0)；考虑 (3)|2|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / line5Edit|QLineEdit||1|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / line7Edit|QLineEdit||1|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / line10Edit|QLineEdit||1|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / line11Edit|QLineEdit||1|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / comboExcavationLoadMethod|QComboBox|按开挖面计算 (1)；按开挖单元计算 (2)|2|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / comboIterationMethod|QComboBox|线弹性分析 (0)；初应变法 (1)；初应力法 (2)；变刚度法（切线刚度法） (3)|4|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / line25Edit|QLineEdit||1|
|地下水影响 / 洞内水位 / 衬砌外水位 / 衬砌安装级 / 衬砌安装前围岩荷载释放系数 / 开挖荷载来源 / 非线性迭代方法 / 加固对应荷载分级 / 最大迭代次数 / spinIterationCount|QSpinBox||1|
|最大开挖级 / spinIexcaMax|QSpinBox||1|
|最大开挖级 / tableExcavationDays|QTableWidget||1|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / editIexcaSta|QLineEdit||0|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / comboIfEall|QComboBox|不进行不加固条件下一次开挖成洞计算 (0)；计算不加固条件下一次开挖成洞 (1)|2|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / comboIfJall|QComboBox|不进行加固条件下一次开挖成洞计算 (0)；计算加固条件下一次开挖成洞 (1)|2|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / comboIfE1toa|QComboBox|不进行不加固条件下逐级开挖成洞计算 (0)；计算不加固条件下逐级开挖成洞 (1)|2|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / comboIfJ1toa|QComboBox|不进行加固条件下逐级开挖成洞计算 (0)；计算加固条件下逐级开挖成洞 (1)|2|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / comboJaMethod|QComboBox|普通加固 (1)；考虑再生区 (2)|2|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / comboIfChen|QComboBox|不计算 (0)；计算 (1)|2|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / editIdayCase|QLineEdit||1|
|起始开挖级 / 一次成洞（不加固） / 一次成洞（加固） / 逐级开挖（不加固） / 逐级开挖（加固） / 加固方式 / 衬砌内力计算 / 长期稳定日期 / 终止开挖级 / 衬砌材料 / editIexcaEnd|QLineEdit||0|
|阻尼方式 / 阻尼参数 / 瑞雷阻尼质量系数 / 瑞雷阻尼刚度系数 / comboDampingMode|QComboBox|使用系统统一阻尼 (0)；使用分材料阻尼 (1)|2|
|阻尼方式 / 阻尼参数 / 瑞雷阻尼质量系数 / 瑞雷阻尼刚度系数 / line19Edit|QLineEdit||1|
|阻尼方式 / 阻尼参数 / 瑞雷阻尼质量系数 / 瑞雷阻尼刚度系数 / line20Edit|QLineEdit||1|
|阻尼方式 / 阻尼参数 / 瑞雷阻尼质量系数 / 瑞雷阻尼刚度系数 / line21Edit|QLineEdit||1|
|模态阶数 / 时程分析开关 / 地震波文件 / 时间步 / 起始时刻 / 终止时刻 / spinModalCount|QSpinBox||1|
|模态阶数 / 时程分析开关 / 地震波文件 / 时间步 / 起始时刻 / 终止时刻 / comboIfWave|QComboBox|不进行时程分析 (0)；进行时程分析 (1)|2|
|spinDt / spinDt|QDoubleSpinBox||1|
|X 方向加速度 / Y 方向加速度 / Z 方向加速度 / editAccX|QLineEdit||1|
|X 方向加速度 / Y 方向加速度 / Z 方向加速度 / editAccY|QLineEdit||1|
|X 方向加速度 / Y 方向加速度 / Z 方向加速度 / editAccZ|QLineEdit||1|
|模态阶数 / 时程分析开关 / 地震波文件 / 时间步 / 起始时刻 / 终止时刻 / spinTsta|QDoubleSpinBox||1|
|模态阶数 / 时程分析开关 / 地震波文件 / 时间步 / 起始时刻 / 终止时刻 / spinTend|QDoubleSpinBox||1|
|启用粘弹性边界 / quietBoundaryCheck|QCheckBox||2|
|计算方式 / |QComboBox|关闭（不使用等效加固参数场） (0)；根据现有杆单元计算 (1)；按开挖面概化参数计算 (2)|3|
|计算公式 / 张建海公式模量增长倍数 / Indraratna 模量结果修正系数 / |QComboBox|张建海系列公式 (1)；Indraratna 公式 (2)|2|
|计算公式 / 张建海公式模量增长倍数 / Indraratna 模量结果修正系数 / |QDoubleSpinBox||1|
|计算公式 / 张建海公式模量增长倍数 / Indraratna 模量结果修正系数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|计算衬砌内力 / |QCheckBox||2|
|考虑地下水影响 / |QCheckBox||2|
|考虑吊车梁施工 / |QCheckBox||2|
|安装阶段 / 围岩荷载释放系数 / 请在本节点下的“吊车梁区域”中选择实体区域。进入该节点后其余模型会半透明显示。 / |QComboBox|第 2 级开挖后 (2)|1|
|安装阶段 / 围岩荷载释放系数 / 请在本节点下的“吊车梁区域”中选择实体区域。进入该节点后其余模型会半透明显示。 / |QDoubleSpinBox||1|

### B05－衬砌与吊车梁联合 — CaveExcavationAnalysis / CaveExcavationAnalysis

工程：CA, CP；探测 0 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|容器页面，设置由子页面提供|—|—|0|

### 开挖级 1 — SlopeExcavationStage / SlopeExcavationStage

工程：SL；探测 4 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|开挖层号 / excavationLayerSpinBox|QSpinBox||1|
|分组 / groupCombo|CustomComboBox|演示岩土：φ=32°，c=0.15MPa（编号 3） (3)|1|
|启用视图点选 / |QCheckBox||2|

### 开挖面加固 — SlopeReinforcementField / SlopeReinforcementField

工程：SL；探测 12 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|计算方式 / |QComboBox|关闭（不使用等效加固参数场） (0)；根据现有杆单元计算 (1)；按开挖面概化参数计算 (2)|3|
|计算公式 / 张建海公式模量增长倍数 / Indraratna 模量结果修正系数 / |QComboBox|张建海系列公式 (1)；Indraratna 公式 (2)|2|
|计算公式 / 张建海公式模量增长倍数 / Indraratna 模量结果修正系数 / |QDoubleSpinBox||1|
|计算公式 / 张建海公式模量增长倍数 / Indraratna 模量结果修正系数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|
|锚杆作用深度（m） / 锚杆黏聚力增量（MPa） / 锚索作用深度（m） / 锚索黏聚力增量（MPa） / 加固区模量增长倍数 / |QDoubleSpinBox||1|

### S02－强度折减扫描 — SlopeStabilityAnalysis / SlopeStabilityAnalysis

工程：SL；探测 48 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / line3Combo|QComboBox|荷载增量法 (0)；强度储备法（降低黏聚力） (1)；强度储备法（降低摩擦强度） (2)；强度储备法（同时降低黏聚力和摩擦强度） (3)；强度储备法（同时降低弹性模量、黏聚力和摩擦强度） (4)|5|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / gravityXEdit|QLineEdit||1|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / line5Combo|QComboBox|初应变法 (1)；初应力法 (2)；变刚度法 (3)；线弹性分析 (0)|4|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / line6Edit|QLineEdit||1|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / line7Edit|QLineEdit||1|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / line8Combo|QComboBox|仅施加重力 (1)；施加已设置的外部荷载 (2)|2|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / gravityYEdit|QLineEdit||1|
|求解方法 / 重力加速度 X / 力学分析方法 / 最大迭代次数 / 迭代误差阈值 / 施加荷载方式 / 提示：边坡计算时，模型中的全部网格分层将统一按第一层处理。 / 重力加速度 Y / 重力加速度 Z / gravityZEdit|QLineEdit||1|
|计算开挖后强度储备 / postExcavationReserveCheck|QCheckBox||2|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / dtEdit|QLineEdit||1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / tstaEdit|QLineEdit||1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / tendEdit|QLineEdit||1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / ifModeCombo|QComboBox|0 - 不计算 (0)；1 阶 (1)；2 阶 (2)；3 阶 (3)；5 阶 (5)；10 阶 (10)|6|
|匿名控件 14 / |QLineEdit||1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / ifWaveCombo|QComboBox|否 (0)；是 (1)|2|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / line15Combo|QComboBox|系统统一阻尼 (0)|1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / line16Combo|QComboBox|非瑞雷阻尼 (0)；瑞雷阻尼 (1)|2|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / line17Edit|QLineEdit||1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / line18Edit|QLineEdit||1|
|时程计算步长 / 计算起始时刻 / 计算终止时刻 / 是否计算振动模态 / 是否进行时程计算 / 阻尼作用范围 / 瑞雷阻尼 / 阻尼比 / 刚度阻尼系数 fk / 动力计算构型 / dynamicExcavationShape|QComboBox|开挖前构型 (1)；开挖后构型 (2)|2|
|启用粘弹性边界 / quietBoundaryCheck|QCheckBox||2|
|strengthReserveTable / strengthReserveTable|QTableWidget||2|
|计算类型 / line19Combo|QComboBox|仅静力计算 (1)；仅动力计算 (2)；静力后继续动力计算 (3)|3|
|启用分级开挖 / slopeExcavationEnabled|QCheckBox||2|
|施工流程：1. 先在“地应力回归分析”中计算初始地应力 → 2. 在左侧工程树中依次设置各“开挖级”选区 → 3. 如需加固则配置“开挖面加固” → 4. 点击下方“数值法计算”。 / 支护方式 / 已配置 1 个开挖级（请在左侧工程树中点击对应“开挖级”节点选择开挖区域）。 / slopeExcavationSupportMode|QComboBox|逐级开挖，不加固 (None)；逐级开挖，考虑加固 (None)|2|

### 断面 — SlopeLimitEquilibriumSection / SlopeLimitEquilibriumSection

工程：LE；探测 70 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|断面 / 工况 / |QComboBox|TWO_LAYER_SLOPE (LE_0_1)|1|
|原模型 / |QCheckBox||2|
|断面区域 / |QCheckBox||2|
|计算坡面 / |QCheckBox||2|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QTableWidget||6|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QComboBox|区域 1 (0)；区域 2 (1)|2|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QLineEdit||1|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|瑞典圆弧法 (1)；毕肖普法（推荐） (2)；Sarma 法 (3)|3|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|自动搜索（推荐） (1)；指定滑弧 (0)|2|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|快速 (0.5)；标准 (0.2)；精细 (0.1)|3|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|标准 (50)；高精度 (100)|2|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QDoubleSpinBox||1|
|地下水 / 浸润线 / 坡外水面高程 / 地震烈度 / |QComboBox|无地下水 (-1)；浸润线 (0)；Ru 法 (2)|3|
|考虑坡外水位 / |QCheckBox||2|
|地下水 / 浸润线 / 坡外水面高程 / 地震烈度 / |QDoubleSpinBox||1|
|考虑地震作用 / |QCheckBox||2|
|地下水 / 浸润线 / 坡外水面高程 / 地震烈度 / |QSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QComboBox|仅水平向 (0)；仅竖向 (1)；水平 + 竖向 (2)|3|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QComboBox|负方向 (-1)；不考虑 (0)；正方向 (1)|3|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QComboBox|负方向 (-1)；不考虑 (0)；正方向 (1)|3|
|高程方向 / 剖面方向 / 剖面位置 / 目标边坡 / |QComboBox||0|
|高程方向 / 剖面方向 / 剖面位置 / 目标边坡 / |QComboBox||0|
|匿名控件 35 / |QDoubleSpinBox||1|
|高程方向 / 剖面方向 / 剖面位置 / 目标边坡 / |QComboBox||0|
|仅在自动识别不合适时调整。 / 分区识别字段 / 折线简化容差 / |QComboBox||0|
|仅在自动识别不合适时调整。 / 分区识别字段 / 折线简化容差 / |QDoubleSpinBox||1|
|匿名控件 39 / |QTableWidget||0|
|匿名控件 40 / |QTableWidget||2|
|匿名控件 41 / |QTableWidget||3|
|匿名控件 42 / |QTableWidget||2|
|仅在自动识别不合适时调整。 / 分区识别字段 / 折线简化容差 / |QComboBox|节点 (None)；边界线 (None)；外坡面 (None)；浸润线 (None)|4|

### LE_0_1 — SlopeLimitEquilibriumAnalysis / SlopeLimitEquilibriumAnalysis

工程：LE；探测 70 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|极限平衡 / 工况 / |QComboBox|TWO_LAYER_SLOPE (LE_0_1)|1|
|原模型 / |QCheckBox||2|
|断面区域 / |QCheckBox||2|
|计算坡面 / |QCheckBox||2|
|高程方向 / 剖面方向 / 剖面位置 / 目标边坡 / |QComboBox||0|
|高程方向 / 剖面方向 / 剖面位置 / 目标边坡 / |QComboBox||0|
|匿名控件 7 / |QDoubleSpinBox||1|
|高程方向 / 剖面方向 / 剖面位置 / 目标边坡 / |QComboBox||0|
|仅在自动识别不合适时调整。 / 分区识别字段 / 折线简化容差 / |QComboBox||0|
|仅在自动识别不合适时调整。 / 分区识别字段 / 折线简化容差 / |QDoubleSpinBox||1|
|匿名控件 11 / |QTableWidget||0|
|匿名控件 12 / |QTableWidget||2|
|匿名控件 13 / |QTableWidget||3|
|匿名控件 14 / |QTableWidget||2|
|仅在自动识别不合适时调整。 / 分区识别字段 / 折线简化容差 / |QComboBox|节点 (None)；边界线 (None)；外坡面 (None)；浸润线 (None)|4|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QTableWidget||6|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QComboBox|区域 1 (0)；区域 2 (1)|2|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|孔隙水压力比 Ru / 材料区域 / 内摩擦角 φ (°) / 黏聚力 c (kPa) / 天然重度 γ (kN/m³) / 饱和重度 γsat (kN/m³) / |QDoubleSpinBox||1|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QLineEdit||1|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|瑞典圆弧法 (1)；毕肖普法（推荐） (2)；Sarma 法 (3)|3|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|自动搜索（推荐） (1)；指定滑弧 (0)|2|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|快速 (0.5)；标准 (0.2)；精细 (0.1)|3|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QComboBox|标准 (50)；高精度 (100)|2|
|算例名称 / 计算方法 / 滑动面 / 搜索精度 / 计算精度 / |QDoubleSpinBox||1|
|地下水 / 浸润线 / 坡外水面高程 / 地震烈度 / |QComboBox|无地下水 (-1)；浸润线 (0)；Ru 法 (2)|3|
|考虑坡外水位 / |QCheckBox||2|
|地下水 / 浸润线 / 坡外水面高程 / 地震烈度 / |QDoubleSpinBox||1|
|考虑地震作用 / |QCheckBox||2|
|地下水 / 浸润线 / 坡外水面高程 / 地震烈度 / |QSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QDoubleSpinBox||1|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QComboBox|仅水平向 (0)；仅竖向 (1)；水平 + 竖向 (2)|3|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QComboBox|负方向 (-1)；不考虑 (0)；正方向 (1)|3|
|搜索步长 LTH / 竖向条分数 / 固定圆弧半径 R / 圆心 X / 圆心 Y / 水的重度 / 实际边坡高度 / 地震组合 / 水平地震方向 / 竖向地震方向 / |QComboBox|负方向 (-1)；不考虑 (0)；正方向 (1)|3|

### 滑块面 — CaveBlockPlane / CaveBlockPlane

工程：BL；探测 14 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|启用点选 / pickCheckBox|QCheckBox||2|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / x1Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / y1Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / z1Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / x2Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / y2Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / z2Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / x3Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / y3Edit|QDoubleSpinBox||1|
|点1 X / 点1 Y / 点1 Z / 点2 X / 点2 Y / 点2 Z / 点3 X / 点3 Y / 点3 Z / z3Edit|QDoubleSpinBox||1|
|摩擦系数 f / 黏聚力 c (kPa) / 抗拉强度 Rt (kPa) / fpEdit|QDoubleSpinBox||1|
|摩擦系数 f / 黏聚力 c (kPa) / 抗拉强度 Rt (kPa) / cEdit|QDoubleSpinBox||1|
|摩擦系数 f / 黏聚力 c (kPa) / 抗拉强度 Rt (kPa) / rtEdit|QDoubleSpinBox||1|

### 块体稳定分析 — CaveBlockStabilityAnalysis / CaveBlockStabilityAnalysis

工程：BL；探测 21 次。

|控件|类型|枚举选项|探测次数|
|---|---|---|---|
|ICUT文件 / 结果文件 / icutFileEdit|QLineEdit||1|
|ICUT文件 / 结果文件 / safeFileEdit|QLineEdit||1|
|容重 γ（kN/m³） / weightEdit|QDoubleSpinBox||1|
|X 下限 / X 上限 / Y 下限 / Y 上限 / Z 下限 / Z 上限 / xMinEdit|QDoubleSpinBox||1|
|X 下限 / X 上限 / Y 下限 / Y 上限 / Z 下限 / Z 上限 / xMaxEdit|QDoubleSpinBox||1|
|X 下限 / X 上限 / Y 下限 / Y 上限 / Z 下限 / Z 上限 / yMinEdit|QDoubleSpinBox||1|
|X 下限 / X 上限 / Y 下限 / Y 上限 / Z 下限 / Z 上限 / yMaxEdit|QDoubleSpinBox||1|
|X 下限 / X 上限 / Y 下限 / Y 上限 / Z 下限 / Z 上限 / zMinEdit|QDoubleSpinBox||1|
|X 下限 / X 上限 / Y 下限 / Y 上限 / Z 下限 / Z 上限 / zMaxEdit|QDoubleSpinBox||1|
|全局 X 分量 / 全局 Y 分量 / 全局 Z 分量 / fxEdit|QDoubleSpinBox||1|
|全局 X 分量 / 全局 Y 分量 / 全局 Z 分量 / fyEdit|QDoubleSpinBox||1|
|全局 X 分量 / 全局 Y 分量 / 全局 Z 分量 / fzEdit|QDoubleSpinBox||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / comboIfDir|QComboBox|自动判断 (0)|1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / axEdit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / ayEdit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / azEdit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / bxEdit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / byEdit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / bzEdit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / im1Edit|QLineEdit||1|
|方向定义方式 / 起点 A - X / 起点 A - Y / 起点 A - Z / 终点 B - X / 终点 B - Y / 终点 B - Z / 指定面 1 / 指定面 2 / im2Edit|QLineEdit||1|

## 新增原生工况逐项结果

|项目|工况|结果|诊断|
|---|---|---|---|
|DA|DS1－同网格稳态渗流|计算通过||
|DA|DS3－同网格组合渗流|计算通过||
|DA|DW1－蓄水面压力|计算通过||
|DA|DW2－浸润材料转换|计算通过||
|DA|DW3－水位骤降|计算通过||
|DA|DW4－填筑期流变|计算通过||
|DA|DW5－蓄水期流变|计算通过||
|DA|DW6－结冰变形|计算未通过|postprocessing results were not generated; ERROR IN DDKESOIL_INIT:UNEXPECTED IBUCK|
|DA|DC1－关联steady渗流|计算通过||
|DA|DC2－关联transient渗流|计算通过||
|DA|DI1－迭代方法1|计算通过||
|DA|DP1－平均应力方式1|计算通过||
|DA|DI2－迭代方法2|计算通过||
|DA|DP2－平均应力方式2|计算通过||
|DA|DI3－迭代方法3|计算通过||
|DA|DP3－平均应力方式3|计算通过||
|DA|DI4－迭代方法4|计算通过||
|DA|DP4－平均应力方式4|计算通过||
|DA|DT1－坝型1|预期输入拒绝|postprocessing results were not generated|
|DA|AX1－上游坐标轴1|计算通过||
|DA|DT2－坝型2|预期输入拒绝|postprocessing results were not generated|
|DA|AX2－上游坐标轴2|计算通过||
|DA|DT3－坝型3|预期输入拒绝|postprocessing results were not generated|
|DA|AX3－上游坐标轴3|预期输入拒绝|postprocessing results were not generated; No generated analysis input directory|
|DA|DM1－模态阶数1|计算通过||
|DA|DM5－模态阶数5|计算通过||
|DA|DY1－静动联合|计算通过||
|DA|DY2－永久沉降|计算通过||
|DA|DY3－静动材料转换|计算通过||
|DA|DY4－瑞雷阻尼|计算通过||
|DA|DY5－粘弹边界|计算未通过|postprocessing results were not generated; missing fresh valid modal eigenvalues/mode output; missing fresh finite nonzero wave response IIACCE.TXT; missing fresh finite nonzero wave response IIUMAX.T|
|DA|DW7－两阶段填筑蓄水|计算通过||
|DA|DW8－两个施工工况|计算通过||
|DA|DY6－分材料阻尼|计算通过||
|SL|SR0－强度控制0|计算通过||
|SL|SR1－强度控制1|计算通过||
|SL|SR2－强度控制2|计算通过||
|SL|SR3－强度控制3|计算通过||
|SL|SR4－强度控制4|计算通过||
|SL|SI0－边坡迭代0|计算通过||
|SL|SI1－边坡迭代1|计算通过||
|SL|SI2－边坡迭代2|计算通过||
|SL|SI3－边坡迭代3|计算通过||
|SL|SD2－边坡仅动力续算|计算通过||
|SE|FU1－Upstream通量|计算通过||
|SE|FD1－Downstream通量|计算通过||
|SE|NC0－天然水头修正0|计算通过||
|SE|NC1－天然水头修正1|计算通过||
|SE|NC2－天然水头修正2|计算通过||
|SE|NH0－继承天然水头0|计算通过||
|SE|NH1－继承天然水头1|计算通过||
|CA|CT11－if_eall卸载1|计算通过||
|CA|CT12－if_eall卸载2|计算通过||
|CA|CT21－if_jall卸载1|计算通过||
|CA|CT22－if_jall卸载2|计算通过||
|CA|CT31－if_e1toa卸载1|计算通过||
|CA|CT32－if_e1toa卸载2|计算通过||
|CA|CT41－if_j1toa卸载1|计算通过||
|CA|CT42－if_j1toa卸载2|计算通过||
|CA|CD1－施工时间开关|计算通过||
|CA|GS1－围岩同网格渗流|计算通过||
|CA|GW1－地下水衬砌关联|计算未通过|postprocessing results were not generated; ERROR 3 IN SUB Z05_AUTOCAVE: FILE IISEEP.DAT DOES NOT EXIST!|
|CA|GR1－实测多元回归|计算未通过|C:\test\ss28\native\CA\GR1－实测多元回归\CASE01EALL\IIDISP.TXT: nonfinite displacement; C:\test\ss28\native\CA\GR1－实测多元回归\CASE01EXCA\E01\IIDISP.TXT: nonfinite displacement; C:\test\ss28\native\CA\GR1－实测多元回归\|
|CA|GF1－非零地应力外面力|计算通过||
|SX|SX0－边坡分级开挖0|计算通过||
|SX|SX1－边坡分级开挖1|计算通过||
|SX|SX2－开挖后强度储备|计算通过||
|SX|SX3－动力构型1|计算未通过|postprocessing results were not generated; missing fresh valid modal eigenvalues/mode output|
|SX|SX4－动力构型2|计算通过||
|PF|PS1－分区网格渗流|计算通过||
|PF|PT1－有效坝型1|计算通过||
|PF|PT2－有效坝型2|计算通过||
|PF|PT3－有效坝型3|计算通过||
|PF|UP1－坝基扬压力1|计算通过||
|PF|UP2－坝基扬压力2|计算通过||
|BR|BF1－实际锚杆公式1|计算通过||
|BR|BF2－实际锚杆公式2|计算通过||
|IC|IC1－南水材料结冰|计算通过||
|CC|CC0－非零流变参数DW1|计算通过||
|CC|CC1－非零流变参数DW4|计算通过||
|CC|CC2－非零流变参数DW5|计算通过||
|CP|GR2－二维实测多元回归|计算未通过|C:\test\ss28\native\CP\GR2－二维实测多元回归\CASE01EALL\IIDISP.TXT: nonfinite displacement; C:\test\ss28\native\CP\GR2－二维实测多元回归\CASE01EXCA\E01\IIDISP.TXT: nonfinite displacement; C:\test\ss28\native\CP\GR2－二维实|

证据：`C:/test/ss28/求解设置检查结果.json`、`native/runs/*/results.json`、`ui_final/*/solver-settings-ui-audit.json`、`commands2/results.json`、`evidence/manifest.json`。失败输入按运行 SHA256 归档；早期错误测试夹具的运行记录保留，但最终结果使用最后一次复测。

# summary.jsonl

<a name="summarysection汇总和算子基础信息"></a>

<!--
文档维护说明
精简汇总、性能提示和Roofline时保留统计范围、公式、单位、阈值及缺失值语义。
保留主文档和工具参考引用的锚点。交付前核对字段含义和链接，并运行`git diff --check`。
-->

`summary.jsonl`记录性能汇总和算子基础信息，每行保存一个JSON对象。两种模式都用`OpInfoSummary`记录单次Kernel调用的基础指标。

| 模式 | 每份摘要的内容 |
|---|---|
| `kernel`模式 | 包含所选Section中适用的汇总记录、性能提示（`PerformanceHints`）和算子概览（`OpInfoSummary`）。选择`Roofline`或`OverheadStat`时包含对应记录。没有提示命中时，`hints`为空数组。 |
| `application`模式 | 每次名称和设备可确定的成功核函数调用各生成一份摘要。每份只有一条`OpInfoSummary`，包含基础指标、调用标识、采集状态和字段不可用原因。 |

文件位置和目录命名见[结果目录结构](../../06_npu_compute.md#结果目录结构)。

<a name="kernel-replay摘要"></a>

## kernel模式摘要

Section汇总及`Roofline`、`OpOverhead`记录按所属Section的名称升序排列，每类至多一条。最后依次为`PerformanceHints`和`OpInfoSummary`。

指标的汇总口径见[Block与Task指标的关系](common.md#block与task指标的关系)。

### PerformanceHints

`category`为`PerformanceHints`，`hints`为命中的单行提示字符串数组。历史报告可能没有此记录。比值字段按原始比值判定（`0.50`表示50%），容量按`1 KB = 1024 B`换算。

| 提示 | 适用核类型 | Section及字段 | 触发条件与检查方向 |
|---|---|---|---|
| PH01 | AIV | `PipeUtilization`：`aiv_vec_ratio`及完整AIV流水集合 | `aiv_vec_ratio > 0.50`且为集合最大值；检查Vector指令序列、冗余计算、转换和归约。 |
| PH02 | AIC、AIV | `PipeUtilization`：`aic_scalar_ratio` / `aiv_scalar_ratio` | 对应值`> 0.30`；检查循环内地址计算、参数重建、分支和可外提不变量。 |
| PH03 | AIC、AIV | `PipeUtilization`：`aic_mte2_ratio` / `aiv_mte2_ratio`及对应完整流水集合 | 对应值`> 0.50`且为该核类型集合最大值；检查搬入链路、搬运粒度和数据复用。 |
| PH04 | AIV | `Memory`：`GM_to_UB_datas(KB)`、`aiv_mte2_instructions` | 指令数`> 0`且两个汇总值相除`< 16 KB/指令`；检查相邻搬运合并和连续访问。 |
| PH05 | AIC、AIV | `PipeUtilization`：`aic_icache_miss_rate` / `aiv_icache_miss_rate` | 对应值`> 0.15`；检查代码体积、循环展开和模板分支。 |
| PH06 | AIC、AIV | `PipeUtilization`：同一Task内各Block执行实例的耗时 | 按核类型和sub-block角色分组计算`I = (max(t_i) - min(t_i)) / max(t_i)`，各核类型取有效组最大值，`I >= 0.10`时提示核间耗时分布不均匀；检查任务切分、尾块分配及各核工作量。 |

AIV流水比较集合为`aiv_vec_ratio`、`aiv_scalar_ratio`、`aiv_mte2_ratio`、`aiv_mte3_ratio`；AIC集合为`aic_cube_ratio`、`aic_scalar_ratio`、`aic_mte1_ratio`、`aic_mte2_ratio`、`aic_mte3_ratio`、`aic_fixpipe_ratio`。比较集合需完整有效，并列最大值也满足最大值条件。

PH01–PH05使用未舍入的Task汇总值。PH06使用Block耗时，对应`aic_time(us)`或`aiv_time(us)`。按`(blockId, subBlockId, coreType)`去重后，每组至少需要两个正的有限耗时及有效频率。同组频率相同，判定时使用未舍入的周期计算等价比例。

所需数据缺失或无效时，跳过受影响的规则和核类型。每种适用核类型每条规则至多对应一条提示，按提示编号排序，同一编号下AIC在AIV之前。

以下记录中，`aiv_mte2_ratio`为AIV流水集合的最大值。

```json
{"category":"PerformanceHints","hints":["[PH03][AIV] aiv_mte2_ratio（MTE2 流水占比）为 82%，超过 50% 且占比最高；建议检查搬入链路、搬运粒度和数据复用。"]}
```

### Section汇总记录

每个适用的Section对应一条Task级汇总记录，`category`为Section名称。字段名和单位沿用对应CSV，省略`block_id`和`sub_block_id`。AIC和AIV分别统计。缺少有效数据的字段为`"NA"`。计数以整数输出，其他有限数值保留六位小数。

CSV和JSONL中的命中率、缺失率和带宽使用率按无量纲比值输出，字段名省略单位。

### Roofline

`Roofline`数据保存在`category`为`Roofline`的记录中。每个数据点汇总同一计算类型和位宽在整个Kernel上的计算量。计算量大于零的组合才对应数据点。

| 数据点名称 | 计算类型 |
|---|---|
| `aiv_simd_b8`、`aiv_simd_b16`、`aiv_simd_b32` | AIV SIMD |
| `aiv_simt_b8`、`aiv_simt_b16`、`aiv_simt_b32` | AIV SIMT |
| `aic_b8`、`aic_b16`、`aic_b32` | AIC Cube |

名称末尾的`b8`、`b16`、`b32`表示计算指令涉及的数据位宽。相同位宽的浮点和整数运算归入同一组。

| 字段 | 单位 | 含义与来源 |
|---|---|---|
| `p_peak` | OP/s | 理论峰值算力，按设备对应核数、核频率及位宽计算。 |
| `b_peak` | GB/s | 工具采用的理论GM带宽参考值：SIMD和Cube为1600，SIMT为800。 |
| `w` | OP | 当前计算类型和位宽的实际运算量，通过专用计算量采集重放获取。 |
| `t` | s | Roofline专用轮次的Task Duration。从未插桩PMU重放的有效任务起止记录计算，再从微秒换算为秒。 |
| `q` | B | 整个Kernel的逻辑GM读写字节数。累加搬运指令的字节数，以及SIMT全局内存读写指令的活跃线程执行次数乘对应的数据字节数。 |

`t`和`q`由同一记录内的所有数据点共用。`q`表示逻辑访存量，不表示实际穿过L2到达片外内存的流量。无法获得有效值的字段写为字符串`"NA"`；没有有效计算量时，记录仅包含`category`。

**理论算力。** 设`b`为位宽，`N_AIV`和`N_AIC`为设备的AIV和AIC核数，`f_AIV`和`f_AIC`为对应核频率（MHz）。频率依次取有效的当前频率、额定频率或默认值1650 MHz。

- SIMD和SIMT：`p_peak = N_AIV × (256 × 2) × (8 / b) × f_AIV × 10^6`。
- Cube：`p_peak = N_AIC × (8192 × 2) × (8 / b) × f_AIC × 10^6`。

**实际计算量。** SIMD按计算指令的执行计数统计，SIMT采用warp级指令执行计数；两者均对每个计数按位宽乘以512（b8）、256（b16）或128（b32）。Cube按各条MMAD采集记录的矩阵维度累计`2 × M × N × K`，位宽取A矩阵的数据位宽。

**绘制Roofline。** 当`q`和`t`均大于零时，实际点的横坐标为算术强度`I = w / q`（OP/B），纵坐标为实际计算性能`P = w / t`（OP/s）。理论上限为`min(p_peak, b_peak × 10^9 × I)`（OP/s），其中`10^9`将GB/s换算为B/s。

示例：一条仅包含AIV SIMD b16数据点的记录。

```json
{"category":"Roofline","aiv_simd_b16":{"p_peak":27033600000000,"b_peak":1600,"w":8388608,"t":0.00001,"q":524288}}
```

### OpOverhead

核函数的头开销是指从 STARS 开始调度任务到 AI Core 开始执行核函数所用的时间。工具以首条 MTE2 或 VF SIMT 指令开始执行的时刻作为核函数开始执行的时刻。

启用 `OverheadStat` 后，工具为每次选中的核函数调用在 `summary.jsonl` 中写入一条 `OpOverhead` 记录。记录中的四个时间戳来自同一次插桩重放。

| 字段 | 含义 |
| :--- | :--- |
| `Task Start(ns)` | STARS 开始调度任务的时点，作为时间零点，值为 0。 |
| `Block Start(ns)` | 从开始调度到选中 Block 对应的 AI Core 开始初始化的时间。 |
| `Kernel Start(ns)` | 从开始调度到选中 Block 对应的子核取回首条指令的时间。 |
| `MTE2/VF_SIMT Start(ns)` | 从开始调度到同一子核开始执行首条 MTE2 或 VF SIMT 指令的时间，即头开销。 |

工具按 Block 开始初始化、取回首条指令、开始执行目标指令的顺序比较有效候选，前一项相同时比较下一项，选择最早的一组。各字段均以任务开始调度为基准，按设备系统计数器频率换算为纳秒，四舍五入到整数。

无法确定任务开始时间时，四个字段均为 `"NA"`。缺少计数器频率时，仅保留时间零点。没有完整匹配时，保留可确定的任务开始时间和最早的有效 Block 开始时间，其余字段为 `"NA"`。纯 SIMT 场景下，头开销采集结果不准确。

```json
{"category":"OpOverhead","Task Start(ns)":0,"Block Start(ns)":15,"Kernel Start(ns)":25,"MTE2/VF_SIMT Start(ns)":55}
```

本例中，核函数的头开销为 55 ns。

## OpInfoSummary字段

下表适用于两种模式。字段不可用时，以字符串`"NA"`表示。理论算力保留两位小数，其他派生数值保留六位小数。

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 记录类别。固定为OpInfoSummary；不可用条件：不允许为NA。 |
| `Op Name` | string/NA | 当前Kernel的可读名称。用于标识当前汇总对应的Kernel；不可用条件：未获得Kernel名称元数据。 |
| `Op Type` | string/NA | 优先由Kernel元数据配比判定的算子类型，缺失时使用类型查询或Task PMU。cube表示仅AIC，vector表示仅AIV，mix表示同时包含AIC和AIV；不可用条件：无可识别的Kernel类型元数据及Task PMU类型。 |
| `Task Duration(us)` | number/NA | 当前Kernel对应Task的执行时长。用于观察Kernel的整体执行时长；不可用条件：缺少有效Task Log时间区间。 |
| `Block Dim` | integer/NA | Task运行切分数量，即启动逻辑核数；Mix中可理解为Cube数量。cube对应AIC数量，vector对应AIV数量，mix对应主侧AIC数量；不可用条件：未获得Block Dim元数据。 |
| `Mix Block Dim` | integer/NA | Mix算子从AI处理器的逻辑Block数，可理解为Vector数量。仅 {1,1}/{1,2} 为Mix，值为AIV比例乘Block Dim；两种配比分别对应一倍、两倍Block Dim；不可用条件：非Mix、配比或维度缺失、零维度或乘法溢出。 |
| `Device Id` | integer/NA | 当前Kernel所在Device的逻辑编号。用于区分多Device场景中的采集对象；不可用条件：未获得Device元数据。 |
| `Pid` | integer | 执行当前Kernel的目标进程ID。用于关联目标进程；不可用条件：不允许为NA。 |
| `Current Freq` | number/NA | 计算指标时使用的有效Core频率，单位MHz。优先实际当前频率，不可用时回退对应额定频率；不可用条件：两者均无效，或混合Kernel的AIC与AIV有效频率不一致。各侧指标仍分别使用自身有效频率。 |
| `Rated Freq` | number/NA | 硬件信息中记录的额定Core频率。用于比较当前频率与额定频率；不可用条件：额定频率缺失，或混合Kernel的AIC与AIV额定频率不一致。 |
| `aic_flops_theoretical` | number/NA | Cube FP16理论算力。硬件Cube核数 × 8192 × 有效频率(MHz) / 10^6；保留两位小数，与逻辑Block数量及Section选择无关；不可用条件：对应硬件核数或有效频率不可用。 |
| `aiv_flops_theoretical` | number/NA | Vector FP16理论算力。硬件Vector核数 × 256 × 有效频率(MHz) / 10^6；保留两位小数，与逻辑Block数量及Section选择无关；不可用条件：对应硬件核数或有效频率不可用。 |
| `aic_flops` | number/NA | Cube FP16估算算力。aic_total_cycles × aic_cube_fp_ratio × 8192 / (TaskDuration(us) × 10^6)；使用当前Task同侧计数；保留六位小数；不可用条件：对应侧不适用、缺少必需Task PMU输入、Task时长无效或输入为负/非有限。 |
| `aiv_flops` | number/NA | Vector FP16估算算力。aiv_total_cycles × aiv_vec_ratio × 256 / (TaskDuration(us) × 10^6)；使用当前Task同侧计数；保留六位小数；不可用条件：对应侧不适用、缺少必需Task PMU输入、Task时长无效或输入为负/非有限。 |
| `aicore_parallel_utilization` | number/NA | 逻辑执行对象平均执行时间与Task时长之比。Σ Block执行时间 / (逻辑对象数量 × TaskDuration)；mix保留AIC/AIV独立对象，数量为Block Dim + Mix Block Dim；不使用设备硬件核数或活跃ratio；不可用条件：缺少有效Task时长、元数据预期数量、完整Block执行记录或有效频率。 |
| `aicore_parallel_balance` | number/NA | 完整逻辑执行对象的平均时间与最大时间之比。mean(Block执行时间) / max(Block执行时间)；mix合并各侧独立时间序列，不逐Block相加或取最大；不依赖Task时长；不可用条件：缺少完整Block执行记录、预期数量、有效频率或最大执行时间不大于零。 |
| `aicore_gm_bw_theoretical(GB/s)` | integer/NA | 计算GM带宽使用率采用的理论带宽，取值为1600 GB/s。在`kernel`模式下，未选择`Memory`时为`"NA"`。 |
| `aicore_gm_read_bw(GB/s)` | number/NA | AIC和AIV的有效主存读取带宽之和。两侧均无有效值时为`"NA"`。 |
| `aicore_gm_write_bw(GB/s)` | number/NA | AIC和AIV的有效主存写入带宽之和。两侧均无有效值时为`"NA"`。 |
| `aicore_gm_bw_usage_rate` | number/NA | GM读写带宽之和与理论带宽的比值。按 (读取带宽 + 写入带宽) / 1600计算；不可用条件：GM读取或写入带宽不可用。 |

`kernel`模式的GM读写带宽取自`Memory`汇总。`application`模式根据本次调用的可用数据提供GM读写带宽。该模式下，参与执行的核类型缺少Task级性能计数时，`Current Freq`和`Rated Freq`均为`"NA"`。

并行指标按逻辑执行对象统计，每个对象的执行时间等于总周期除以对应核类型的有效频率。全零时间时，利用率为0，均衡度为`"NA"`。缺少Task时长时，均衡度仍可根据完整的逻辑执行对象计算。

算力采用FP16口径、TFLOPS单位，AIC每周期系数8192，AIV为256。估算直接使用当前Task同侧的周期和ratio，按上述公式计算。缺少Task输入时输出`"NA"`。理论算力使用硬件核数，与启动逻辑数量不同；36/72核、1650 MHz对应486.60/30.41 TFLOPS。

各侧频率依次取显式覆盖值、有效Current频率或有效Rated频率，均缺失时相关指标为`"NA"`。配比`{1,0}`/`{0,1}`对应cube/vector，`{1,1}`/`{1,2}`对应mix。Mix Block Dim为AIV比例乘Block Dim，表示从侧Vector逻辑数量。

<a name="application-replay逐kernel基础摘要"></a>

## 逐Kernel基础摘要

`application`模式的`OpInfoSummary`还包含以下字段。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `result_unit_id` | string | 本次调用的结果标识。 |
| `kernel_instance_id` | string | 进程内的Kernel实例标识。 |
| `device_epoch` | integer | 设备采集周期编号。 |
| `launch_index` | integer | 同一进程内同一设备上同名Kernel的调用序号，从`0`开始。 |
| `Task Id` | integer或`"NA"` | 本次调用对应的任务编号。 |
| `Stream Id` | integer或`"NA"` | Runtime提供的本次调用的流编号。 |
| `communication_time`、`compute_communication_overlap_time`、`compute_overhead_time` | string | 逐Kernel的通信、计算与通信重叠及计算开销时长，当前均为`"NA"`。 |
| `communication_semantics` | string | 当前固定为`"api_call"`。 |
| `collection_status` | string | 采集会话的完整性，取值为`"complete"`或`"partial"`。 |
| `unavailable_reasons` | object | 以不可用的字段名为键，记录对应的原因字符串。 |

工具按设备编号、设备采集周期和任务编号关联性能记录与核函数调用。任务编号缺失、在同一设备的同一采集周期内复用、采集周期不明确或缺少对应数据时，受影响的指标为`"NA"`，原因见`unavailable_reasons`。

三个逐Kernel通信相关时长对应的缺失原因均为`communication_intervals_not_parsed`。计算、通信和重叠时长可查阅[设备级通信摘要](app_communication_summary.md)。

[返回性能数据索引](npu_compute_performance_data.md)。

# Section介绍

根据分析目标选择指标组。除[Communication](#communication)使用`application`模式外，其余指标组均使用`kernel`模式。各组所属集合见[性能指标](../introduction.md#性能指标)。

7个PMU指标组分别生成Block级CSV明细，Task级指标见`summary.jsonl`中的[Section汇总记录](../reports/basic_info/summary_jsonl.md#section汇总记录)。已有报告时，可按[报告文件索引](../reports/reports.md)查找字段。

## 计算与流水

### ArithmeticUtilization

要判断计算工作主要落在Cube、Vector还是某类向量函数上，可先查看各类指令的活跃或发射周期，再对照指令数。PMU分别记录Cube浮点和整数指令数、Cube与Vector活跃周期，以及SIMD和SIMT向量函数的发射情况。结合周期占比与每周期发射数（IPC），可以比较两类向量函数的执行特征。

指标定义见[ArithmeticUtilization.csv](../reports/metric_files/arithmetic_utilization.md)。

### PipeUtilization

要判断算子执行期间哪些计算或搬运流水最活跃，可比较同一侧各流水的周期占比。工具根据PMU记录的活跃周期和核频率计算活跃时间。部分活跃带宽还依赖Memory或MemoryUB提供的访存计数，缺失时对应字段为`NA`。组合采集示例见[数据依赖](sets_and_sections.md#数据依赖)。

指标定义见[PipeUtilization.csv](../reports/metric_files/pipe_utilization.md)。

### ResourceConflictRatio

计算流水活跃占比较低时，可查看各单元的等待周期和Vector资源冲突周期，缩小排查范围。工具以对应核侧的总周期为分母，分别计算Cube、Vector、搬运流水的等待占比，以及Vector加载、存储和特殊函数单元的冲突占比。可用`--set basic --section ResourceConflictRatio`将此项追加到`basic`集合，也可选择`full`集合。

指标定义见[ResourceConflictRatio.csv](../reports/metric_files/resource_conflict_ratio.md)。

### OverheadStat

要了解任务调度后多久开始执行核函数，可运行`npu-compute --section OverheadStat ./app`。工具记录从STARS开始调度任务到子核执行首条MTE2或VF SIMT指令之间的关键时点。计算方法和缺失值规则见`summary.jsonl`中的[OpOverhead](../reports/basic_info/summary_jsonl.md#opoverhead)。

### Pipeline

需要确定计算和搬运是否在同一时段执行时，可以从[PipeUtilization](#pipeutilization)的活跃占比转到流水时间线，对照同一采样组中的忙碌区间和用户打点。

使用`kernel`模式，指定`--section Pipeline`或选择`basic`、`full`集合。工具通过插桩和采样生成[PipeTrace.json](../reports/timelines/pipe_trace.md)。无论启动多少逻辑核，时间线最多显示6个硬件采样组。部分流水数据可能因采集能力限制而丢失，遇到异常时请结合日志排查。

编译算子时添加`-fno-jump-tables`，否则插桩执行可能异常。采集SIMT算子时，算子中不能使用非`inline`子函数，例如`printf`和`asc_dump`。同一NPU上，同一时刻最多一个进程可采集`Pipeline`或`PmSampling`。多个进程并发使用该资源可能导致采集失败或采样数据缺失。

## 存储与访存

### Memory

要判断算子搬运了多少数据、哪条通路的平均带宽较高，可从主存读写总量开始，再查看各方向的细分数据。结合搬运指令数和PMU计数，可比较主存、L1和UB各通路的平均带宽，估算单条搬运指令的数据量。部分UB到GM的字段缺少所需插桩数据，当前固定为`NA`。

指标定义见[Memory.csv](../reports/metric_files/memory.md)。

### MemoryL0

分析Cube的输入和结果通路时，用本组指标分别查看L0A、L0B、L0C的读写带宽。本组从AIC侧的访存计数计算各方向带宽，可分别检查L1向L0A、L0B供数的情况，以及Cube对L0C的读写。

指标定义见[MemoryL0.csv](../reports/metric_files/memory_l0.md)。

### MemoryUB

分析AIV的向量访存时，可分别查看Vector对UB的读写和GM与UB之间的搬运。本组根据AIV侧计数计算读写带宽。比较时需以UB为参照确定读写方向。当前UB到GM的读取带宽固定为`NA`。

指标定义见[MemoryUB.csv](../reports/metric_files/memory_ub.md)。

### L2Cache

要评估访存对L2缓存的利用情况，可按AIC、AIV和读写方向查看PMU记录的近端、远端命中、未命中和驱逐次数。比较不同实现时，需固定[缓存控制](reproducibility.md#缓存控制)策略。

指标定义见[L2Cache.csv](../reports/metric_files/l2_cache.md)。

## 采样与指令

### Occupancy

编译算子时需添加`-fno-jump-tables`。

要观察一次SIMT向量函数调用中各Warp何时启动、持续多久，可查看Warp活动区间。若只需查看Task和Block的占用时间，任意`kernel`模式的Section都会尝试生成[AiCoreOccupancy.json](../reports/timelines/aicore_occupancy.md)。

使用`kernel`模式，指定`--section Occupancy`或选择`full`集合。工具通过专用插桩重放获取Warp记录，采集到有效记录时生成[SimtWarpOccupancy.json](../reports/timelines/simt_warp_occupancy.md)。

- 确认Kernel不含SIMT指令时，工具正常跳过Warp采集。单独选择本项也可成功退出。
- Kernel可能含SIMT指令但没有有效Warp记录时，单独采集本项会失败。组合采集时，工具提示Warp报告缺失并保留其他成功结果。

### PmSampling

编译算子时需添加`-fno-jump-tables`。

要定位SIMT指令执行期间的等待和阻塞，可以按程序计数器（PC）采样。硬件周期性观察指令状态，工具将样本映射回原始指令地址，按八类状态分别累计。

选择`--section PmSampling`或`full`集合时，须满足[Pipeline](#pipeline)所列的编译和设备并发约束。SIMT代码执行时间过短时可能错过采样时刻，导致[PcSampling](../reports/database/summary_db.md#pcsampling)表为空。工具仍会保留其他Section的有效结果。

通过[objdump.txt](../reports/instruction_and_source/instruction_info.md#objdumptxt)查看反汇编，在[symbolizer.json](../reports/instruction_and_source/instruction_info.md#symbolizerjson)中查找采样地址的函数和内联调用信息。

### SourceCounter

编译算子时需添加`-fno-jump-tables`。

需要分析一条指令的执行频次、活跃线程、全局内存访问模式或UB Bank冲突时，可用本项将插桩记录关联到原始指令地址。

使用`kernel`模式，指定`--section SourceCounter`或选择`full`集合。工具将结果写入`summary.db`的[SourceCounter](../reports/database/summary_db.md#sourcecounter)表，并提供[objdump.txt](../reports/instruction_and_source/instruction_info.md#objdumptxt)。与[PmSampling](#pmsampling)同时采集时，两者共用一份反汇编文件。

UB Bank冲突统计支持以下访问形式。

- SIMT线程通过`__ubuf__`指针直接读写线程块共享的UB数据。
- SIMD VF通过可识别的`asc_load`从UB读入向量寄存器，或通过`asc_store`从向量寄存器写回UB。

## Roofline分析

### Roofline

编译算子时需添加`-fno-jump-tables`。

Roofline将实际计算性能与给定算术强度下的理论上限放在同一坐标系中，帮助判断下一步应优先检查访存还是计算流水。

使用`kernel`模式，指定`--section Roofline`或选择`full`集合。工具用未插桩的专用PMU轮次测量Task耗时，通过专用插桩重放统计运算量和逻辑GM访问量。计算方法和绘图示例见`summary.jsonl`中的[Roofline](../reports/basic_info/summary_jsonl.md#roofline)记录。

## 通信分析

### Communication

要查看应用中计算与通信的重叠情况，先按进程和设备查看[设备级通信摘要](../reports/communication_summary/app_communication_summary.md)，再从[通信时间线](../reports/timelines/communication_trace.md)查找对应区间。需要单次Kernel的名称和调用序号时，查阅[逐Kernel基础摘要](../reports/basic_info/summary_jsonl.md#逐kernel基础摘要)。

```bash
npu-compute --replay-mode application --section Communication --no-pack ./application
```

`Communication`只支持[Application Replay](replay.md#application-replay)，须单独选择。请确保各参与进程完成初始化、业务同步和收尾。要采集AIV预定义和自定义打点，编译算子时须添加`-DASCENDC_TIME_STAMP_ON`，使`AscendC::PrintTimeStamp`上报设备时间戳。

## SIMT性能数据汇总

SIMT是Ascend 950PR&950DT系列产品新增支持的编程范式。`npu-compute`持续扩充SIMT性能数据的采集范围，本页汇总当前可采集的数据及其对应的报告。

| 数据 | Section | 报告位置 | 数据粒度与内容 |
|---|---|---|---|
| Warp活动 | `Occupancy` | [`SimtWarpOccupancy.json`](../reports/timelines/simt_warp_occupancy.md) | 按核和子核展示SIMT向量函数的调用窗口与各Warp的活动区间。 |
| SIMT向量函数发射指标 | `ArithmeticUtilization` | [`ArithmeticUtilization.csv`](../reports/metric_files/arithmetic_utilization.md)和[`summary.jsonl`](../reports/basic_info/summary_jsonl.md#section汇总记录) | `aiv_simt_vf_ratio`、`aiv_simt_vf_time`和`aiv_simt_vf_ipc`分别记录发射周期占比、发射时长和IPC。CSV提供AIV逻辑执行对象明细，`summary.jsonl`提供Task级汇总。 |
| 指令等待与阻塞采样 | `PmSampling` | [`summary.db`的`PcSampling`表](../reports/database/summary_db.md#pcsampling)、`objdump.txt`和`symbolizer.json` | `PcSampling`当前仅汇总SIMT指令的有效采样，按原始指令地址统计八类状态。`objdump.txt`提供反汇编，`symbolizer.json`提供采样地址的函数及内联调用信息。 |
| 指令执行与访存 | `SourceCounter` | [`summary.db`的`SourceCounter`表](../reports/database/summary_db.md#sourcecounter)和`objdump.txt` | 按原始指令地址汇总SIMT基本块的Warp执行次数、活跃线程执行次数、全局内存访问的Cache Line指标及UB Bank冲突。可结合`objdump.txt`定位指令。 |
| SIMT Roofline | `Roofline` | [`summary.jsonl`的`Roofline`记录](../reports/basic_info/summary_jsonl.md#roofline) | 按位宽输出计算量大于零的SIMT数据点，字段名为`aiv_simt_b8`、`aiv_simt_b16`或`aiv_simt_b32`。`t`和`q`分别表示Kernel的Task耗时和逻辑GM访存量，由同一记录中的数据点共享。 |

[用户手册目录](../README.md) · 下一节[重放模式](replay.md)

# 硬件模型

先从[算子概览](../reports/basic_info/summary_jsonl.md#opinfosummary字段)中的`Op Type`确认执行算子的核类型，再选择相应的流水和访存指标。字段前缀`aic_`和`aiv_`分别标识AIC侧和AIV侧。

## AI Core架构

图1展示Ascend 950PR&950DT系列产品中与性能指标相关的主要单元和通路。蓝色表示存储单元，绿色表示计算单元，黄色表示搬运单元。灰色实线箭头表示数据流，橙色虚线箭头表示指令流。图中各画出一组AIC和AIV，实际执行对象的数量见`Block Dim`和`Mix Block Dim`。

![图1 AI Core硬件架构。GM和L2位于左侧，AIC与AIV分别经过L1和UB获取数据。](../figures/ai_core_architecture.svg)

**图1 AI Core硬件架构**

从左向右看，MTE2将数据从全局内存（GM）搬入L1或统一缓冲区（UB）。沿图中的返回路径，Cube的计算结果可经Fixpipe送入UB，AIV也可经MTE3将UB中的数据送入L1。混合算子可利用这些片上通路在两侧交换数据。

## 计算与流水

| 核类型 | 主要执行单元 | 建议先查看的指标 |
|---|---|---|
| AIC（Cube） | Cube执行矩阵计算，Scalar处理标量和控制逻辑，MTE和Fixpipe等流水负责数据搬运及结果处理。 | `aic_cube_ratio`、各MTE流水占比及`aic_fixpipe_ratio` |
| AIV（Vector） | Vector执行向量计算，Scalar处理标量和控制逻辑，MTE在主存和片上存储之间搬运数据。 | `aiv_vec_ratio`、`aiv_scalar_ratio`、`aiv_mte2_ratio`、`aiv_mte3_ratio` |
| 混合算子（mix） | AIC和AIV协同执行同一任务。 | 按核侧分别查看活跃周期，再结合[Task与Block时间线](../reports/timelines/aicore_occupancy.md)比较执行区间。 |

一条流水活跃时，其他流水也可以执行工作。因此各流水的活跃周期占比之和可能超过1。要确认重叠发生在哪个阶段，可在[Pipeline](../metric_collection/sections.md#pipeline)中查看同一重放和采样组的忙碌区间。

## 存储层次与数据搬运

### GM与L2 Cache

GM保存输入、输出和跨核共享数据。对GM的逻辑访问量与实际主存流量可能不同，例如命中L2缓存的读取可以复用已有数据。可在[L2Cache.csv](../reports/metric_files/l2_cache.md)中查看命中和未命中计数，在[Memory.csv](../reports/metric_files/memory.md)中查看主存读写量。

### AIC数据通路

矩阵输入先经MTE2进入L1，再由MTE1分别搬入L0A和L0B。Cube从中读取左右矩阵，使用L0C保存累加结果。Fixpipe可以将结果搬至GM、L1或UB。

![图2 AIC数据通路。L1经MTE1向L0A和L0B供数，Cube与L0C交换累加数据，Fixpipe搬出结果。](../figures/aic_data_path.svg)

**图2 AIC数据通路**

| 通路 | 相关流水 | 报告文件 | 代表性指标 |
|---|---|---|---|
| GM→L1 | MTE2 | [Memory.csv](../reports/metric_files/memory.md) | `GM_to_L1_datas(KB)` |
| L1→L0A | MTE1 | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0a_write_bw(GB/s)` |
| L1→L0B | MTE1 | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0b_write_bw(GB/s)` |
| L0A→Cube | Cube | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0a_read_bw(GB/s)` |
| L0B→Cube | Cube | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0b_read_bw(GB/s)` |
| Cube→L0C | Cube | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0c_write_bw_cube(GB/s)` |
| L0C→L1 | Fixpipe | [Memory.csv](../reports/metric_files/memory.md) | `L0C_to_L1_datas(KB)` |
| L0C→GM | Fixpipe | [Memory.csv](../reports/metric_files/memory.md) | `L0C_to_GM_datas(KB)` |

分析供数情况时，可先查看[PipeUtilization.csv](../reports/metric_files/pipe_utilization.md)中的`aic_mte1_ratio`和`aic_cube_ratio`，再比较L0A、L0B的写入与读取带宽。同一批输入可以被多次读取，因此读取带宽可能高于写入带宽。

### AIV数据通路

MTE2将数据从GM搬到UB。向量函数通过寄存器访问UB中的数据，Vector执行计算，结果可写回UB，再由MTE3搬往GM或L1。图3还标出了来自L0C的输入路径。

![图3 AIV数据通路。UB连接GM、L0C、L1和两类向量寄存器，Vector通过寄存器读写数据。](../figures/aiv_data_path.svg)

**图3 AIV数据通路**

| 通路 | 相关流水 | 报告文件 | 代表性指标 |
|---|---|---|---|
| GM→UB | MTE2 | [Memory.csv](../reports/metric_files/memory.md) | `GM_to_UB_datas(KB)` |
| GM→UB | MTE2 | [PipeUtilization.csv](../reports/metric_files/pipe_utilization.md) | `aiv_mte2_active_bw(GB/s)` |
| UB→Vector | Vector | [MemoryUB.csv](../reports/metric_files/memory_ub.md) | `aiv_ub_read_bw_vector(GB/s)` |
| Vector→UB | Vector | [MemoryUB.csv](../reports/metric_files/memory_ub.md) | `aiv_ub_write_bw_vector(GB/s)` |
| UB→GM | MTE3 | [Memory.csv](../reports/metric_files/memory.md) | `UB_to_GM_datas(KB)`，当前固定为`NA` |

同一笔GM到UB的搬运在GM侧是读，在UB侧是写。比较带宽时，先确认通路、方向和时间分母，避免把同一通路两端的计数重复累加。

图中部分通路缺少独立的流量指标。例如，当前版本缺少统计UB到GM数据量所需的插桩数据。可通过`aiv_mte3_ratio`查看MTE3的活跃程度，但仅凭该占比无法推算搬运字节数。

## SIMD与SIMT

向量函数（VF）可采用SIMD或SIMT执行方式。[ArithmeticUtilization](../metric_collection/sections.md#arithmeticutilization)分别提供两类VF的指令发射指标。SIMT中，线程以Warp为单位执行指令，一次Warp执行可能只有部分线程活跃。按地址统计的Warp执行次数和活跃线程执行次数分别见[SourceCounter](../metric_collection/sections.md#sourcecounter)。查看Warp的执行区间请使用[Occupancy](../metric_collection/sections.md#occupancy)。

[用户手册目录](../README.md) · 下一节[指标与统计口径](metrics_guide.md)

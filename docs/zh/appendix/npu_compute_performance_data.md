# npu-compute性能数据

本文说明各Section CSV、`summary.jsonl`和`HardwareInfo.jsonl`的字段含义与计算方法。CSV展示Block/sub-block明细。summary包含所选PMU Section的Task级指标、Roofline数据、性能提示及`OpInfoSummary`算子概览。HardwareInfo记录主机和设备信息。

| 输出内容 | 数据范围 | 与其他数据的关系 |
|---|---|---|
| Section CSV | Block/sub-block | 当前CSV每个逻辑执行对象一行。Task汇总保存在`summary.jsonl`，省略`block_id`和`sub_block_id`。 |
| summary的PMU Section记录 | Task | 周期、计数和数据量对应累计；比例、命中率和带宽按累计基础数据及相应分母重算，不能统一理解为Block均值。 |
| `Roofline` | 当前Kernel | 按计算类型和指令数据位宽输出性能模型数据，各数据点共用Kernel耗时和GM访存量。 |
| `PerformanceHints` | 当前Task | 按预定义规则生成的检查建议，支持AIC/AIV的规则分别成条。 |
| `OpInfoSummary` | 当前Kernel | 组合Task指标、Block并行统计、运行时元数据和硬件能力信息。 |
| `HardwareInfo.jsonl` | 采集环境 | 提供主机及设备信息，与Kernel的启动逻辑数量不同。 |

同名字段的单位和基础公式一致，但统计范围、频率或时间分母可能不同。CSV与summary的对应关系见下文summary章节。

## ArithmeticUtilization（Cube及Vector指令占比和数量）

Cube及Vector类型指令的活跃周期占比和Cube指令条数保存在ArithmeticUtilization.csv中，可用于查看各类计算指令的活跃程度和Cube指令的执行数量。详情介绍请参见下表中的字段说明。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aic_cube_ratio` | AIC Cube活跃周期占AIC总周期的比值。 |
| `aic_cube_fp_ratio` | AIC Cube浮点指令活跃周期占AIC总周期的比值。 |
| `aic_cube_int_ratio` | AIC Cube整数指令活跃周期占AIC总周期的比值。 |
| `aic_cube_total_instr_number` | AIC Cube执行的总指令条数。 |
| `aic_cube_fp_instr_number` | AIC Cube执行的浮点指令条数。 |
| `aic_cube_int_instr_number` | AIC Cube执行的整数指令条数。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |
| `aiv_vec_ratio` | AIV Vector活跃周期占AIV总周期的比值。 |
| `aiv_simd_vf_ratio` | AIV SIMD VF指令发射周期占AIV总周期的比值。 |
| `aiv_vec_sfu_ratio` | AIV Vector SFU指令活跃周期占AIV总周期的比值。 |
| `aiv_simt_vf_ratio` | AIV SIMT VF指令发射周期占AIV总周期的比值。 |
| `aiv_simd_vf_time` | AIV SIMD VF指令发射总时长，单位为 us。 |
| `aiv_simd_vf_ipc` | SIMD指令发射数除以SIMD VF指令发射周期数。 |
| `aiv_simt_vf_time` | AIV SIMT VF指令发射总时长，单位为 us。 |
| `aiv_simt_vf_ipc` | SIMT EXU、DVG和DCU指令发射数之和除以4，再除以SIMT VF指令发射周期数。 |

## L2Cache（L2 Cache访问计数和命中率）

L2 Cache读写计数和命中率保存在L2Cache.csv中，可用于查看AI Cube Core和AI Vector Core访问近端、远端L2 Cache时的命中、未命中及驱逐情况。详情介绍请参见下表中的字段说明。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aic_read_close_hit` | AIC读取近端L2 Cache时的命中次数。 |
| `aic_read_close_miss` | AIC读取近端L2 Cache时的未命中次数。 |
| `aic_read_close_victim` | AIC读取近端L2 Cache时记录的驱逐次数。 |
| `aic_read_far_hit` | AIC读取远端L2 Cache时的命中次数。 |
| `aic_read_far_miss` | AIC读取远端L2 Cache时的未命中次数。 |
| `aic_read_far_victim` | AIC读取远端L2 Cache时记录的驱逐次数。 |
| `aic_read_hit_rate(%)` | AIC读取L2 Cache的命中率，以百分比表示。命中次数包括近端和远端命中，总次数包括近端和远端的命中、未命中、驱逐次数；计数齐全且总次数为零时显示为0。 |
| `aic_write_close_hit` | AIC写入近端L2 Cache时的命中次数。 |
| `aic_write_close_miss` | AIC写入近端L2 Cache时的未命中次数。 |
| `aic_write_close_victim` | AIC写入近端L2 Cache时记录的驱逐次数。 |
| `aic_write_far_hit` | AIC写入远端L2 Cache时的命中次数。 |
| `aic_write_far_miss` | AIC写入远端L2 Cache时的未命中次数。 |
| `aic_write_far_victim` | AIC写入远端L2 Cache时记录的驱逐次数。 |
| `aic_write_hit_rate(%)` | AIC写入L2 Cache的命中率，以百分比表示。命中次数包括近端和远端命中，总次数包括近端和远端的命中、未命中、驱逐次数；计数齐全且总次数为零时显示为0。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |
| `aiv_read_close_hit` | AIV读取近端L2 Cache时的命中次数。 |
| `aiv_read_close_miss` | AIV读取近端L2 Cache时的未命中次数。 |
| `aiv_read_close_victim` | AIV读取近端L2 Cache时记录的驱逐次数。 |
| `aiv_read_far_hit` | AIV读取远端L2 Cache时的命中次数。 |
| `aiv_read_far_miss` | AIV读取远端L2 Cache时的未命中次数。 |
| `aiv_read_far_victim` | AIV读取远端L2 Cache时记录的驱逐次数。 |
| `aiv_read_hit_rate(%)` | AIV读取L2 Cache的命中率，以百分比表示。命中次数包括近端和远端命中，总次数包括近端和远端的命中、未命中、驱逐次数；计数齐全且总次数为零时显示为0。 |
| `aiv_write_close_hit` | AIV写入近端L2 Cache时的命中次数。 |
| `aiv_write_close_miss` | AIV写入近端L2 Cache时的未命中次数。 |
| `aiv_write_close_victim` | AIV写入近端L2 Cache时记录的驱逐次数。 |
| `aiv_write_far_hit` | AIV写入远端L2 Cache时的命中次数。 |
| `aiv_write_far_miss` | AIV写入远端L2 Cache时的未命中次数。 |
| `aiv_write_far_victim` | AIV写入远端L2 Cache时记录的驱逐次数。 |
| `aiv_write_hit_rate(%)` | AIV写入L2 Cache的命中率，以百分比表示。命中次数包括近端和远端命中，总次数包括近端和远端的命中、未命中、驱逐次数；计数齐全且总次数为零时显示为0。 |

## Memory（内存读写带宽和数据量）

主存、L1和UB相关的读写带宽、数据量及搬运指令信息保存在Memory.csv中，可用于查看主存读写和各数据通路的搬运情况。详情介绍请参见下表中的字段说明。

带宽按搬运数据量和执行时间计算，单位为GB/s。混合算子有有效Task耗时时使用该耗时，否则使用当前Core的执行时间。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aic_l1_read_bw(GB/s)` | AIC从L1读取数据的平均带宽，单位为GB/s。 |
| `aic_l1_write_bw(GB/s)` | AIC向L1写入数据的平均带宽，单位为GB/s。 |
| `aic_main_mem_read_bw(GB/s)` | AIC主存读取平均带宽，单位为GB/s。 |
| `aic_main_mem_write_bw(GB/s)` | AIC主存写入平均带宽，单位为GB/s。 |
| `aic_mte1_instructions` | AIC执行的MTE1指令条数。 |
| `aic_mte1_ratio` | AIC MTE1活跃周期占总周期的比值。 |
| `aic_mte2_instructions` | AIC执行的MTE2指令条数。 |
| `aic_mte2_ratio` | AIC MTE2活跃周期占总周期的比值。 |
| `aic_mte3_instructions` | AIC执行的MTE3指令条数。 |
| `aic_mte3_ratio` | AIC MTE3活跃周期占总周期的比值。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |
| `aiv_ub_to_gm_bw(GB/s)` | 从UB搬运到GM的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_gm_to_ub_bw(GB/s)` | AIV GM到UB相关平均带宽，单位为GB/s。 |
| `aiv_main_mem_read_bw(GB/s)` | AIV主存读取平均带宽，单位为GB/s。 |
| `aiv_main_mem_write_bw(GB/s)` | AIV主存写入平均带宽，单位为GB/s。 |
| `aiv_mte2_instructions` | AIV执行的MTE2指令条数。 |
| `aiv_mte2_ratio` | AIV MTE2活跃周期占总周期的比值。 |
| `aiv_mte3_instructions` | AIV执行的MTE3指令条数。 |
| `aiv_mte3_ratio` | AIV MTE3活跃周期占总周期的比值。 |
| `read_main_memory_datas(KB)` | 当前数据行对应Core从主存读取的数据量，单位为KB。 |
| `write_main_memory_datas(KB)` | 当前数据行对应Core向主存写入的数据量，单位为KB。 |
| `GM_to_L1_datas(KB)` | 从GM搬运到L1的数据量，单位为KB。 |
| `GM_to_L1_bw_usage_rate(%)` | GM到L1通路平均带宽占配置最大带宽的百分比，最高显示为100%。 |
| `L0C_to_L1_datas(KB)` | 从L0C搬运到L1的数据量，单位为KB。 |
| `L0C_to_L1_bw_usage_rate(%)` | L0C到L1通路平均带宽占配置最大带宽的百分比，最高显示为100%。 |
| `L0C_to_GM_datas(KB)` | 从L0C搬运到GM的数据量，单位为KB。 |
| `L0C_to_GM_bw_usage_rate(%)` | L0C到GM通路平均带宽占配置最大带宽的百分比，最高显示为100%。 |
| `GM_to_UB_datas(KB)` | 从GM搬运到UB的数据量，单位为KB。 |
| `GM_to_UB_bw_usage_rate(%)` | GM到UB通路平均带宽占配置最大带宽的百分比，最高显示为100%。 |
| `UB_to_GM_datas(KB)` | 从UB搬运到GM的数据量，单位为KB。当前所需插桩数据未提供，固定显示为NA。 |
| `UB_to_GM_bw_usage_rate(%)` | UB到GM通路的带宽利用率，以百分比表示。当前所需插桩数据未提供，固定显示为NA。 |

GM到UB的数据量使用主存读取计数扣除两类DCache未命中相关读取计数后计算，扣除结果小于零时按零处理。GM到L1和L0C到GM分别使用AIC主存读取和写入计数计算。

## MemoryL0（L0读写带宽）

L0A、L0B、L0C与Cube或L1之间的读写带宽保存在MemoryL0.csv中，可用于查看各数据通路的平均带宽。详情介绍请参见下表中的字段说明。

带宽字段适用于AI Cube Core。带宽按搬运数据量和执行时间计算，单位为GB/s。混合算子有有效Task耗时时使用该耗时，否则使用当前Core的执行时间。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aic_l0a_read_bw(GB/s)` | L0A到Cube方向的读取带宽，单位为GB/s。 |
| `aic_l0a_write_bw(GB/s)` | L1到L0A方向的写入带宽，单位为GB/s。 |
| `aic_l0b_read_bw(GB/s)` | L0B到Cube方向的读取带宽，单位为GB/s。 |
| `aic_l0b_write_bw(GB/s)` | L1到L0B方向的写入带宽，单位为GB/s。 |
| `aic_l0c_read_bw_cube(GB/s)` | L0C到Cube方向的读取带宽，单位为GB/s。 |
| `aic_l0c_write_bw_cube(GB/s)` | Cube到L0C方向的写入带宽，单位为GB/s。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |

## MemoryUB（UB读写带宽）

UB与Vector、GM之间的读写带宽保存在MemoryUB.csv中，可用于查看Vector访问UB以及GM向UB搬入数据的平均带宽。详情介绍请参见下表中的字段说明。

带宽字段适用于AI Vector Core。带宽按搬运数据量和执行时间计算，单位为GB/s。混合算子有有效Task耗时时使用该耗时，否则使用当前Core的执行时间。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |
| `aiv_ub_read_bw_vector(GB/s)` | UB到Vector方向的数据读取带宽，单位为GB/s。 |
| `aiv_ub_write_bw_vector(GB/s)` | Vector到UB方向的数据写入带宽，单位为GB/s。 |
| `aiv_ub_read_bw_gm(GB/s)` | 从UB读取数据并搬往GM的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_ub_write_bw_gm(GB/s)` | 代表GM向UB写入数据的平均带宽，单位为GB/s。 |

## PcSampling（PC采样状态累计计数）

`PmSampling`采集的指令地址及状态累计计数保存在`summary.db`的`PcSampling`表中。`address`保存业务指令地址，同一地址的多条采样记录按状态分别累加。

| 字段名 | 字段解释 |
|---|---|
| `address` | 业务指令地址。 |
| `ibuf_empty` | 指令缓冲区为空，等待获取下一条指令。 |
| `nop_cycles` | 空操作（NOP）导致的等待。 |
| `scoreboard_not_ready` | 记分牌未就绪，当前指令等待前序指令的数据或资源就绪。 |
| `register_bank_conflict` | 多个寄存器访问竞争同一个寄存器Bank，导致等待。 |
| `resource_conflict` | 多条指令竞争同一硬件资源，导致等待。 |
| `warp_level_sync` | 等待同一Warp内线程满足同步条件。 |
| `divergence_stack_spill` | 分支发散栈空间不足，需要溢出处理时的等待。 |
| `others` | 未归入上述类别的其他等待或阻塞。 |

<a name="sourcecounter"></a>

## SourceCounter（按原始指令地址汇总的执行计数和访存指标）

`SourceCounter`指标直接写入`summary.db`的`SourceCounter`表和`FieldUnitMap`表。结果按原始ELF指令地址汇总。缺失或不适用的值记为SQL `NULL`，采集到的零值记为`0`。

| 字段名 | 字段解释 | 单位 |
|---|---|---|
| `address` | 原始ELF指令地址。 | 无 |
| `avg_cache_lines_num` | 同一指令有效访存样本的平均Cache Line数量。 | `count` |
| `avg_cache_line_utilization` | 同一指令有效访存样本的平均Cache Line利用率，以0～100的百分数保存。 | `%` |
| `ub_bank_conflict` | 同一指令返回的有效UB Bank冲突值中的最大值。 | `count` |
| `instructions_executed` | 标量指令所在基本块的执行次数，或SIMT指令所在基本块的warp执行次数，按核和子核累加。 | `count` |
| `active_threads` | 执行SIMT指令的活跃线程次数，按核和子核累加。 | `count` |

## PipeUtilization（计算和搬运单元耗时占比）

计算和搬运单元的活跃时间、周期占比、活跃带宽及指令缓存未命中率保存在PipeUtilization.csv中。可用于查看各流水的活跃时间和周期占比。详情介绍请参见下表中的字段说明。

活跃带宽使用对应流水实际活跃时间计算。部分带宽还依赖Memory或MemoryUB提供的数据，单独采集本项时可能显示为NA。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aic_cube_time(us)` | Cube流水的活跃时间，单位为us。 |
| `aic_cube_ratio` | Cube活跃周期占AIC总周期的比值。 |
| `aic_scalar_time(us)` | AIC Scalar流水的活跃时间，单位为us。 |
| `aic_scalar_ratio` | AIC Scalar活跃周期占总周期的比值。 |
| `aic_mte1_time(us)` | AIC MTE1流水的活跃时间，单位为us。 |
| `aic_mte1_ratio` | AIC MTE1活跃周期占总周期的比值。 |
| `aic_mte1_active_bw(GB/s)` | AIC MTE1活跃期间的L1读取带宽，单位为GB/s。 |
| `aic_mte2_time(us)` | AIC MTE2流水的活跃时间，单位为us。 |
| `aic_mte2_ratio` | AIC MTE2活跃周期占总周期的比值。 |
| `aic_mte2_active_bw(GB/s)` | AIC MTE2活跃期间的主存读取带宽，单位为GB/s。 |
| `aic_mte3_time(us)` | AIC MTE3流水的活跃时间，单位为us。 |
| `aic_mte3_ratio` | AIC MTE3活跃周期占总周期的比值。 |
| `aic_mte3_active_bw(GB/s)` | 代表AIC MTE3活跃期间写入L1的相关带宽，使用扣除其他通路后的L1写入计数计算，单位为GB/s。 |
| `aic_fixpipe_time(us)` | AIC Fixpipe流水的活跃时间，单位为us。 |
| `aic_fixpipe_ratio` | AIC Fixpipe活跃周期占总周期的比值。 |
| `aic_fixpipe_active_bw(GB/s)` | AIC Fixpipe活跃期间的相关数据带宽，单位为GB/s。 |
| `aic_icache_miss_rate` | AIC指令缓存未命中次数与访问总次数的比值。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |
| `aiv_vec_time(us)` | Vector流水的活跃时间，单位为us。 |
| `aiv_vec_ratio` | Vector活跃周期占AIV总周期的比值。 |
| `aiv_scalar_time(us)` | AIV Scalar流水的活跃时间，单位为us。 |
| `aiv_scalar_ratio` | AIV Scalar活跃周期占总周期的比值。 |
| `aiv_mte2_time(us)` | AIV MTE2流水的活跃时间，单位为us。 |
| `aiv_mte2_ratio` | AIV MTE2活跃周期占总周期的比值。 |
| `aiv_mte2_active_bw(GB/s)` | AIV MTE2活跃期间的GM到UB相关带宽，单位为GB/s。 |
| `aiv_mte3_time(us)` | AIV MTE3流水的活跃时间，单位为us。 |
| `aiv_mte3_ratio` | AIV MTE3活跃周期占总周期的比值。 |
| `aiv_mte3_active_bw(GB/s)` | AIV MTE3活跃期间的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_icache_miss_rate` | AIV指令缓存未命中次数与访问总次数的比值。 |

## ResourceConflictRatio（资源冲突和等待占比）

计算和搬运单元的等待周期占比、Vector资源冲突周期占比保存在ResourceConflictRatio.csv中，可用于查看各单元的等待情况以及Vector资源冲突情况。详情介绍请参见下表中的字段说明。

NA表示当前Core不适用或所需数据不可用，不表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 当前数据行所属的逻辑Block编号。 |
| `sub_block_id` | 当前Block内的Core类型和Sub-block编号。AI Cube Core显示为cubeN，AI Vector Core显示为vectorN，其中N为Sub-block编号，不是物理核编号。 |
| `aic_time(us)` | 当前数据行对应AI Cube Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aic_total_cycles` | 当前数据行对应AI Cube Core执行的总周期数。 |
| `aic_cube_wait_ratio` | AIC Cube等待周期占AIC总周期的比值。 |
| `aic_mte1_wait_ratio` | AIC MTE1等待周期占AIC总周期的比值。 |
| `aic_mte2_wait_ratio` | AIC MTE2等待周期占AIC总周期的比值。 |
| `aic_mte3_wait_ratio` | AIC MTE3等待周期占AIC总周期的比值。 |
| `aiv_time(us)` | 当前数据行对应AI Vector Core的执行时间，根据总周期数和该Core频率换算，单位为us。 |
| `aiv_total_cycles` | 当前数据行对应AI Vector Core执行的总周期数。 |
| `aiv_vec_stu_cflt_ratio` | AIV Vector STU冲突周期占AIV总周期的比值。 |
| `aiv_vec_ldu_cflt_ratio` | AIV Vector LDU冲突周期占AIV总周期的比值。 |
| `aiv_vec_sfu_cflt_ratio` | AIV Vector SFU冲突周期占AIV总周期的比值。冲突周期取四类SFU冲突计数之和。 |
| `aiv_vec_wait_ratio` | AIV Vector等待周期占AIV总周期的比值。 |
| `aiv_mte2_wait_ratio` | AIV MTE2等待周期占AIV总周期的比值。 |
| `aiv_mte3_wait_ratio` | AIV MTE3等待周期占AIV总周期的比值。 |

## summary（Section汇总和算子基础信息）

性能汇总、Roofline数据、性能提示和算子基础信息保存在`summary.jsonl`中，每行一个JSON对象。所选的PMU Section和Roofline按名称字母升序输出，重复选择只输出一次；新报告随后写入一条`PerformanceHints`，最后固定为`OpInfoSummary`。仅选择Pipeline或PmSampling时，有Kernel采集结果也必须生成摘要，包含PerformanceHints和OpInfoSummary。未执行Kernel时不凭空创建摘要。

### PerformanceHints

此记录保存当前Task的整体性能评估结论。新报告中固定包含一条，位于所选PMU Section和Roofline记录之后、`OpInfoSummary`之前；记录总数为所选PMU Section数加2，选择Roofline时再加1。历史报告可只包含Section记录与末行`OpInfoSummary`。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `category` | string | 固定为`PerformanceHints`。 |
| `hints` | string[] | 命中的提示文本，每条为单行字符串；无命中时为`[]`。 |

提示规则如下，比例字段按原始比值判定（`0.50`表示50%），容量按`1 KB = 1024 B`换算：

| 提示 | 适用核类型 | Section及字段 | 触发条件与检查方向 |
|---|---|---|---|
| PH01 | AIV | `PipeUtilization`：`aiv_vec_ratio`及完整AIV流水集合 | `aiv_vec_ratio > 0.50`且为集合最大值；检查Vector指令序列、冗余计算、转换和归约。 |
| PH02 | AIC、AIV | `PipeUtilization`：`aic_scalar_ratio` / `aiv_scalar_ratio` | 对应值`> 0.30`；检查循环内地址计算、参数重建、分支和可外提不变量。 |
| PH03 | AIC、AIV | `PipeUtilization`：`aic_mte2_ratio` / `aiv_mte2_ratio`及对应完整流水集合 | 对应值`> 0.50`且为该核类型集合最大值；检查搬入链路、搬运粒度和数据复用。 |
| PH04 | AIV | `Memory`：`GM_to_UB_datas(KB)`、`aiv_mte2_instructions` | 指令数`> 0`且两个汇总值相除`< 16 KB/指令`；检查相邻搬运合并和连续访问。 |
| PH05 | AIC、AIV | `PipeUtilization`：`aic_icache_miss_rate` / `aiv_icache_miss_rate` | 对应值`> 0.15`；检查代码体积、循环展开和模板分支。 |
| PH06 | AIC、AIV | `PipeUtilization`：同一Task内各Block执行实例的耗时 | 按核类型和sub-block角色分组计算`I = (max(t_i) - min(t_i)) / max(t_i)`，各核类型取有效组最大值，`I >= 0.10`时提示核间耗时分布不均匀；检查任务切分、尾块分配及各核工作量。 |

AIV流水比较集合为`aiv_vec_ratio`、`aiv_scalar_ratio`、`aiv_mte2_ratio`、`aiv_mte3_ratio`；AIC集合为`aic_cube_ratio`、`aic_scalar_ratio`、`aic_mte1_ratio`、`aic_mte2_ratio`、`aic_mte3_ratio`、`aic_fixpipe_ratio`。比较集合需完整有效，并列最大值也满足最大值条件。

PH01–PH05直接复用summary已经计算好的未舍入Task汇总值，不再遍历原始Task样本校验或重新汇总。PH04使用summary中的数据量除以指令数。所需汇总字段缺失、为空或无效时，跳过受影响的规则与核类型；PH04还要求指令数大于零。PH06使用内部Block采集结果，`t_i`为组内第`i`个逻辑执行实例的耗时，对应CSV字段`aic_time(us)`或`aiv_time(us)`；按`(blockId, subBlockId, coreType)`去重，每组至少两个正的有限耗时。该提示表示Task整体的核间分布，按AIC、AIV分别输出结论。同组频率相同，内部直接使用周期计算等价比例，以保持10%边界的判定一致；耗时输入仍要求有效频率。CSV显示值可辅助复核，阈值判定使用未舍入数据。

每条规则对每种适用核类型至多输出一条，按提示编号、AIC先于AIV的顺序排列。数据缺失、无效或Section未选择时跳过受影响规则，其余有效数据继续评估，原因通过统一的`ASCTOOL_DEBUG`接口写入PLOG。没有命中时仍保留空数组记录。

以下示例中`aiv_mte2_ratio=0.82`且为AIV流水集合最大值：

```json
{"category":"PerformanceHints","hints":["[PH03][AIV] aiv_mte2_ratio（MTE2 流水占比）为 82%，超过 50% 且占比最高；建议检查搬入链路、搬运粒度和数据复用。"]}
```

无命中时：

```json
{"category":"PerformanceHints","hints":[]}
```

在线采集结束后，每个summary校验通过时展示其提示，并附对应的算子名和Device；使用`--no-pack`时同样展示。性能提示写入stdout；CLI的错误、警告、报告路径及调试诊断写入stderr。例如：

```bash
npu-compute --section PipeUtilization --section Memory ./application
```

```text
npu-compute: Performance Hints
  op=MyKernel  device=0
  [PH03][AIV] aiv_mte2_ratio（MTE2 流水占比）为 82%，超过 50% 且占比最高；建议检查搬入链路、搬运粒度和数据复用。
```

无命中时，终端保持原有报告输出。规则跳过等采集侧诊断使用dlog后端，受`ASCEND_GLOBAL_LOG_LEVEL`控制；例如设为`0`开启DEBUG日志，日志保存位置由PLOG配置决定。`NPU_COMPUTE_DEBUG=1`只开启CLI调试诊断，以下命令将其与其他CLI状态信息保存在`cli-debug.log`，不会收集PLOG：

```bash
NPU_COMPUTE_DEBUG=1 npu-compute --section PipeUtilization --section Memory ./application 2>cli-debug.log
```

`--import`恢复报告内保存的提示，不重新打印提示。提示内容可从`summary.jsonl`的`PerformanceHints.hints`中查看。

### Section汇总记录

Section的`category`为对应名称：ArithmeticUtilization、L2Cache、Memory、MemoryL0、MemoryUB、PipeUtilization或ResourceConflictRatio。指标沿用对应CSV字段及单位，去除`block_id`和`sub_block_id`。每个Section直接使用当前Task的AIC/AIV计数计算一条指标记录；无有效值时保留字段并输出精确字符串`"NA"`，数值零保持number。

一份结果包含一个Task PMU对象，分别保存AIC/AIV两侧计数；同侧事件在成功的replay之间合并。Task摘要直接使用该对象，计数字段不保留小数，其他有限指标保留六位。缺少对应侧或必需事件的指标输出`"NA"`。

### Roofline

选择`--section Roofline`或`--set full`时，`summary.jsonl`包含一条`category`为`Roofline`的记录。每个数据点汇总同一计算类型和位宽在整个Kernel上的计算量，只有计算量大于零的组合才会输出。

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

### Block与Task指标的关系

以下关系针对同一侧、同一次Task、采集范围一致且完整有效的Block集合。$C_b$为Block周期，$P_b$为对应Event计数，$Q_b$为字节数，$F$为对应侧频率（MHz），$t_b=C_b/F$为执行时间（us），$T$为Task Log耗时（us）；AIC与AIV分别统计。

**统一说明：表中求和、加权和等式表示上述条件下统计含义上的等效关系，不表示当前代码累加Block数据生成Task数据。** 实现直接读取Task PMU的周期及Event计数，再计算Task指标。来自不同replay的记录、缺失数据、采样范围或显示舍入差异，都可能使显示值不严格相等。

| 指标 | Block到单次Task的关系 | 与CSV对照时的区别 |
|---|---|---|
| 总周期、指令数、L2访问计数 | $C_{\mathrm{task}}=\sum_b C_b$，可加Event计数$P_{\mathrm{task}}=\sum_b P_b$。 | 对应累计值，不是Block均值。 |
| 执行时间、流水线活跃时间 | 同频率时，$C_{\mathrm{task}}/F=\sum_b t_b$；活跃时间为$\sum_b P_b/F$。 | 是累计核时间，不能代替端到端Task耗时。 |
| 数据量 | 线性换算时$Q_{\mathrm{task}}=\sum_b Q_b$，KB按字节数除以`1024`。 | 含截零、取整等非线性修正的字段按原字段公式重算，不保证派生值可直接相加。 |
| 活跃、等待和冲突ratio | $\frac{\sum_b P_b}{\sum_b C_b}$，相当于按周期加权的比例。 | 不是各Block ratio的算术平均；多个分子Event按字段定义组合。 |
| L2命中率、I-cache miss rate | L2为$100\times\frac{\sum_b \mathrm{hit}_b}{\sum_b \mathrm{access}_b}$；I-cache为$\frac{\sum_b \mathrm{miss}_b}{\sum_b \mathrm{access}_b}$。 | 按访问量加权，I-cache不额外乘`100`；分母为零时按对应字段规则处理。 |
| 以累计执行时间为分母的带宽 | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b t_b}$，输出标签为GB/s。 | 相当于按执行时间加权的Block带宽，不是带宽之和。 |
| active bandwidth | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b \mathrm{active\_time}_b}$。 | 按活跃时间加权；非线性修正的分子仍按原公式重算。 |
| 以统一Task耗时为分母的带宽 | $\frac{Q_{\mathrm{task}}\times10^6}{1024^3\times T}$。 | 若各Block CSV也使用相同`T`且数据量可加，则对应这些Block带宽之和。 |
| Section内的带宽使用率 | 先计算Task带宽，再应用对应理论带宽和截断规则。 | 不直接平均或累加各Block使用率；OpInfoSummary的GM使用率见其独立公式。 |

Memory、MemoryL0、MemoryUB中使用operation duration的带宽字段，在同时有AIC/AIV数据且Task Log有效时以Task耗时为分母，否则按对应侧周期和频率计算；PipeUtilization的active bandwidth以流水线活跃时间为分母。summary优先实际当前频率，失效时回退对应额定频率，均缺失时不使用CSV默认频率。因此比较同名时间和带宽时，还需确认两者的有效频率和时间分母一致。

例如两个Block周期为`1000、3000`，活跃周期为`100、1500`，则Task周期为`4000`、活跃周期为`1600`，ratio为`0.4`；Block ratio的简单均值为`0.3`，不能代替Task ratio。Task的`read_main_memory_datas(KB)`和`write_main_memory_datas(KB)`分别汇总已采集两侧的主存读、写数据量；已采集侧缺少对应事件时，该字段为`"NA"`。计算使用未舍入输入，已舍入CSV值的复算可能存在末位误差。

### OpInfoSummary字段

数值字段只接受number或精确字符串`"NA"`，整数元数据只接受integer或NA；文本缺失也为NA。理论算力保留两位小数，其他派生数值保留六位。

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
| `aicore_parallel_utilization` | number/NA | 逻辑执行对象平均执行时间占Task时长的百分比。Σ Block执行时间 / (逻辑对象数量 × TaskDuration) × 100；mix保留AIC/AIV独立对象，数量为Block Dim + Mix Block Dim；不使用设备硬件核数或活跃ratio；不可用条件：缺少有效Task时长、元数据预期数量、完整Block执行记录或有效频率。 |
| `aicore_parallel_balance` | number/NA | 完整逻辑执行对象的平均时间与最大时间之比。mean(Block执行时间) / max(Block执行时间) × 100；mix合并各侧独立时间序列，不逐Block相加或取最大；不依赖Task时长；不可用条件：缺少完整Block执行记录、预期数量、有效频率或最大执行时间不大于零。 |
| `aicore_gm_bw_theoretical(GB/s)` | integer/NA | 计算GM带宽使用率时采用的理论带宽。当前值为1600 GB/s；不可用条件：未选择Memory。 |
| `aicore_gm_read_bw(GB/s)` | number/NA | Memory汇总中的AIC与AIV主存读取带宽之和。反映当前Kernel的汇总GM读取带宽；不可用条件：未选择Memory，或AIC与AIV主存读取带宽均不可用。 |
| `aicore_gm_write_bw(GB/s)` | number/NA | Memory汇总中的AIC与AIV主存写入带宽之和。反映当前Kernel的汇总GM写入带宽；不可用条件：未选择Memory，或AIC与AIV主存写入带宽均不可用。 |
| `aicore_gm_bw_usage_rate(%)` | number/NA | GM读写带宽之和占理论带宽的百分比。按 (读取带宽 + 写入带宽) / 1600 × 100计算；不可用条件：GM读取或写入带宽不可用。 |

并行指标的逻辑身份为`(blockId, subBlockId, coreType)`，忽略物理coreId变化；完整对象集合中的时间为总周期除以对应侧有效频率。缺行、冲突周期或无有效频率时不缩小分母。全零时间的利用率为0、均衡度为NA；缺Task时长仅使利用率不可用。mix保留两侧独立时间，不逐Block求和或取最大值。

算力采用FP16口径、TFLOPS单位，AIC每周期系数8192，AIV为256。估算直接使用当前Task同侧的周期和ratio，按上述公式计算。缺少Task输入时输出`"NA"`。理论算力使用硬件核数，与启动逻辑数量不同；36/72核、1650 MHz对应486.60/30.41 TFLOPS。

各侧频率优先有效Current，其次有效Rated，均缺失时不用CSV默认频率。显式`NPU_COMPUTE_FREQUENCY_MHZ`仍可覆盖。当前仅支持Ascend 950PR&950DT系列产品，合法配比`{1,0}`/`{0,1}`为cube/vector，`{1,1}`/`{1,2}`为mix。Mix Block Dim为AIV比例乘Block Dim，表示从侧Vector逻辑数量。

## HardwareInfo（主机和设备信息）

采集时的主机和设备信息保存在HardwareInfo.jsonl中，包括设备型号、Core数量、频率及内存容量等。详情介绍请参见下文各表中的字段说明。

`HardwareInfo.jsonl`每行一个JSON对象。每组快照依次包含Host Info、Device Info、CPU Information、AI Core Information、Memory Information。Kernel Replay记录首次启动所观察的设备。Application Replay可为每个已观察设备写入一组快照。设备编号已知时，四类设备记录在`category`后写入逻辑`Device Id`，可用来关联逐次launch摘要。

HBM总容量来自平台接口，NPU数量为Runtime可见设备数。查询失败的字段可能保留0或空字符串。容量最多保留两位小数并去掉末尾零，频率和计数为整数。

### Host Info

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`Host Info`。 |
| `cpu physical count` | integer | 主机在线CPU所属的物理处理器数量，即Socket/Package数量，不是物理核数量。 |
| `cpu logical count` | integer | 主机配置的逻辑CPU数量，不一定等于当前在线CPU数量或程序线程数。 |
| `memory total size(MB)` | number | 主机物理内存总容量，单位为MB，不是空闲内存或目标程序占用量。 |
| `disk total size(GB)` | number | 查询路径所在文件系统的总容量，单位为GB。Kernel Replay查询进程工作目录，Application Replay查询`/tmp`。 |

### Device Info

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`Device Info`。 |
| `npu count` | integer | Runtime可见NPU设备数量，不表示本次Kernel使用数量。 |
| `chip info` | string | SoC名称与非空芯片版本用空格连接。 |
| `arch info` | string | 设备的NPU架构编号，以字符串表示，例如3510。 |

### CPU Information

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`CPU Information`。 |
| `control cpu count` | integer | 设备侧Control CPU核数。 |
| `ai cpu count` | integer | 设备侧AI CPU核数。 |
| `ai cpu frequency(MHZ)` | integer | 设备AI CPU当前频率，单位为MHz。 |

### AI Core Information

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`AI Core Information`。 |
| `ai core count` | integer | 设备接口报告的AI Core数量，按接口原值记录。 |
| `ai cube count` | integer | 设备Cube Core数量。 |
| `ai vector count` | integer | 设备Vector Core数量。 |
| `ai cube frequency(MHZ)` | integer | Cube Core频率，单位为MHz。优先查询当前频率，其次查询固定频率。 |
| `ai vector frequency(MHZ)` | integer | Vector Core频率，单位为MHz。优先查询当前频率，其次查询固定频率。 |

任一侧的两种频率均无法取得时，两侧回退到1650 MHz。跳过设备查询时，两侧保留0。

### Memory Information

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`Memory Information`。 |
| `hbm total(MB)` | number | 平台接口报告的HBM总容量，单位为MB。 |
| `hbm used(MB)` | number | Runtime可分配HBM总量减去空闲量后得到的已使用容量，单位为MB。 |
| `hbm frequency(MHZ)` | integer | 设备接口返回的HBM频率，单位为MHz。 |

## Pipeline（流水时间线）

采样流水的忙碌区间保存在PipeTrace.json中，可用于查看同一次重放中各采样流水的忙碌时间及区间重叠情况。详情介绍请参见下文各表中的字段说明。

`PipeTrace.json`采用Trace Event格式，每个事件记录一条流水从忙碌开始到忙碌结束的完整区间。事件开始时间以当前重放中最早的有效采样时间为起点。

### 顶层字段

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `displayTimeUnit` | string | 固定为`ns`，是查看器展示单位；不改变`ts`和`dur`的us数据单位。 |
| `profilingType` | string | 固定为`op`。 |
| `schemaVersion` | integer | 当前结构版本为1。 |
| `traceEvents` | array | 完整区间事件数组。空数组表示此次没有导出的事件。 |

### 事件字段

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `cname` | string | 事件颜色，由对应流水或DFX Region编号决定。 |
| `dur` | number | 区间持续时间，单位为us，有限且非负。 |
| `name` | string | 普通事件使用SCALAR、VECTOR、CUBE、MTE1、MTE2、MTE3或FIXP。DFX事件使用`MarkStamp<regionId>`或`Region<baseRegionId>`。 |
| `ph` | string | 固定为`X`，表示完整区间事件。 |
| `pid` | string | 来源和Core轨道标识，格式见下文；此字段不是操作系统进程ID。 |
| `tid` | string | 流水轨道标识。普通事件与`name`相同，DFX事件使用对应的底层流水轨道。 |
| `ts` | number | 相对于该Replay时间原点的区间开始时间，单位为us，有限且非负。 |

### 流水和轨道

`MarkStamp<regionId>`持续一个Core周期，沿用所在流水的颜色。配对的标记可生成`Region<baseRegionId>`区间，颜色由`baseRegionId % 12`选取。

| 流水名称 | `cname` | 含义 |
|---|---|---|
| SCALAR | startup | 标量流水忙碌区间。 |
| VECTOR | rail_idle | Vector流水忙碌区间。 |
| CUBE | rail_response | Cube流水忙碌区间。 |
| MTE1 | thread_state_iowait | MTE1搬运流水忙碌区间。 |
| MTE2 | yellow | MTE2搬运流水忙碌区间。 |
| MTE3 | rail_animation | MTE3搬运流水忙碌区间。 |
| FIXP | thread_state_unknown | Fixpipe流水忙碌区间。 |

单个来源片段的`pid`为`group<group_id>.<core>`；多个来源片段合并时为：

```text
process<process_ordinal>.result<result_sequence>.device<device_id>.replay<replay_id>.group<group_id>.<core>
```

其中process ordinal是来源进程目录的排序序号，result sequence是结果序号，device id和replay id用于区分采集来源。`core`为`cubecore`、`veccore0`或`veccore1`。轨道由`(pid, tid)`共同确定。

`group_id`范围为0～5，最多6个采样Group；它不等于逻辑Block或物理Core编号。即使Kernel启用了全部Core，时间线也最多展示6个Group，不能根据轨道数推断实际启用核数。Block标识未写入事件。

事件结束时间为开始时间加持续时间，数组顺序不代表时间顺序。不同轨道可以重叠，多Replay之间也没有由此建立统一连续时间轴。只写入起止齐全的忙碌区间，缺少端点的区间会跳过；空数组仅表示没有完整区间。不同流水的忙碌时间可能重叠，累计忙碌时间不能直接等同于Kernel执行时长。

## Communication（通信流水时间线）

`--replay-mode application --section Communication`将AiCpu、CCU和AIV的通信与计算区间导出到`CommunicationTrace.json`。文件采用Trace Event格式，时间按设备时钟校准后换算为微秒。同一设备上的计算、通信及重叠区间可在融合轨道中对照查看。

### 顶层结构

文件顶层为JSON数组，包含轨道元数据和区间事件。`process_name`、`process_sort_index`、`thread_name`和`thread_sort_index`是命名及排序事件，使用`ph`为`M`。时间块使用`ph`为`X`。

### 区间事件字段

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `name` | string | 时间块名称，取值见下文的流水和轨道。 |
| `ph` | string | 固定为`X`，表示完整区间事件。 |
| `pid` | integer | 设备和轨道组在Trace中的标识。通过同一`pid`的`process_name`事件读取轨道组名称。 |
| `tid` | integer | 轨道组内的轨道标识。通过同一`(pid, tid)`的`thread_name`事件读取轨道名称。 |
| `ts` | number | 区间开始时间，单位为微秒。 |
| `dur` | number | 区间持续时间，单位为微秒。区间结束时间为`ts + dur`。 |
| `args` | object | 任务、指令或融合区间的属性。区间事件中的属性值以字符串写入。 |

### 流水和轨道

轨道组名称中的`<deviceId>`为设备编号。查看器通过`(pid, tid)`将区间事件放到对应轨道。

| 轨道组 | 轨道 | 时间块及含义 |
|---|---|---|
| `AiCpu-Compute-Npu<deviceId>` | `Stream<streamId>`或`Stream unresolved` | AiCpu通信场景中的Kernel计算区间。设备TaskLog提供起止边界。时间块使用Kernel名称，名称不可用时显示`AiCpu-Comp-Launch`。 |
| `AiCpu-Communication-Npu<deviceId>` | `Plane <planeId>`，Plane信息不可用时为`Communication` | `AiCpu-Comm-Task`为用设备TaskLog配对并关联HCCL任务记录得到的通信任务区间。 |
| `Ccu-Compute-Npu<deviceId>` | `Stream<streamId>`或`Stream unresolved` | CCU通信场景中的Kernel计算区间。展示Cube、Vector或融合计算任务。时间块使用Kernel名称，名称不可用时显示`Ccu-Comp-Launch`。 |
| `Ccu-Communication-Npu<deviceId>` | `Communication` | `Wait`为等待指令区间，`LoopGroup`为循环组指令区间，均来自设备CCU Mission记录。 |
| `AIV-Npu<deviceId>` | `Compute` | Kernel计算任务区间，起止边界来自设备TaskLog。时间块使用Kernel名称，名称不可用时显示`AIV-Comp-Launch`。 |
| `AIV-Npu<deviceId>` | `block<blockId>-cube0` | Cube侧的Block区间。时间块名为`cube time`，起止边界来自设备BlockLog。 |
| `AIV-Npu<deviceId>` | `block<blockId>-vector0`、`block<blockId>-vector1` | Vector侧的两个逻辑子Block轨道，按已采到的Block显示。`vector time`表示设备BlockLog中的Block执行区间，配对的设备打点也绘制在所属Vector轨道。 |
| `Computation-Communication-Fusion-Npu<deviceId>` | `compute` | `Compute`从该设备最早的计算开始时间延伸到最晚的计算结束时间。 |
| `Computation-Communication-Fusion-Npu<deviceId>` | `communication` | `Communication`从该设备最早的通信开始时间延伸到最晚的通信结束时间。 |
| `Computation-Communication-Fusion-Npu<deviceId>` | `overlap` | `Overlap`取`Compute`和`Communication`两个区间的交集。 |

计算轨道的`Stream<streamId>`使用该计算任务对应的Runtime TaskTrack流号。关联不到可用流号时，AiCpu和CCU的计算时间块归入`Stream unresolved`。例如，双卡CCU样例在`Ccu-Compute-Npu4`的`Stream61`轨道显示`vector_add`对应的Kernel时间块，`Ccu-Communication-Npu4`的`Communication`轨道显示`StreamId=60`的`Wait`和`LoopGroup`。

#### AIV打点

AIV轨道先显示`Compute`，再按`blockId`升序显示Block轨道。同一Block按`cube0`、`vector0`、`vector1`排序。轨道名中的`blockId`和`0`、`1`是逻辑Block及子Block编号。BlockLog和打点记录的Core编号可分别查看`BlockLog Core Id`和`Physical Core Id`。

工具按打点的逻辑编号和设备时间戳将其关联到唯一的Vector Block，并在同一Block和物理Core内配对。

| 打点类型 | 时间块名称 | 配对方式 |
|---|---|---|
| 预定义通信打点 | 操作名，例如`INIT`、`COMMIT`、`WAIT`、`QUERY`、`FINALIZE`和`BARRIER`。 | 用成对的`descId`标记开始和结束。例如，`COMMIT`使用`0x1010`和`0x1011`，`WAIT`使用`0x1020`和`0x1021`。有效区间参与融合轨道的`Communication`汇总。 |
| 自定义打点 | `descId`的十进制表示，例如`65577`。 | 对大于`0xffff`的自定义`descId`，按时间顺序配对同一`descId`的两条打点。区间供明细轨道查看。 |

区间缺少可用边界时无法绘制。已确定边界的时间块仍可显示，其缺失属性按下文规则呈现。

### 时间块属性

| 字段名 | 适用时间块 | 字段解释 |
|---|---|---|
| `StreamId`、`TaskId` | 任务、Block及指令区间 | `StreamId`为Runtime流号，`TaskId`为关联的完整任务号。CCU按设备号和任务号关联Runtime TaskTrack中的`CCU_LAUNCH`记录。找不到可用流号时显示`N/A`。 |
| `StartTime`、`EndTime` | 任务、Block及指令区间 | 区间起止时间，单位为微秒，使用与`ts`和`dur`相同的时间轴。 |
| `SqeType` | Kernel计算区间 | 计算任务的执行类型。`AIC`表示Cube计算，`AIV`表示Vector计算，`FUSION`表示包含AI Core计算的融合任务。 |
| `SqId`、`planeID`、`notifyID`、`stage`、`workFlowMode` | `AiCpu-Comm-Task` | HCCL任务明细中的设备提交队列号、通信Plane、通知标识、通信阶段和工作流模式。 |
| `itemId`、`cclTag`、`groupName`、`localRank`、`remoteRank`、`rankSize` | `AiCpu-Comm-Task` | HCCL任务类型、集合通信类型和通信域的标识，以及上报的本端rank、对端rank和通信域大小。 |
| `timeStamp`、`durationEstimated`、`srcAddr`、`dstAddr`、`dataSize` | `AiCpu-Comm-Task` | HCCL上报的时间戳、估算时长、源地址、目的地址及字节数。区间的实际时长见事件字段`dur`。 |
| `opType`、`dataType`、`linkType`、`transportType`、`rdmaType`、`role` | `AiCpu-Comm-Task` | 归约操作、数据类型、链路类型、传输类型、RDMA子类型和任务角色。部分不适用的枚举值在上报为零时显示为`N/A (reported 0)`。 |
| `reserve`、`reserves` | `AiCpu-Comm-Task` | 保留字段的原始十六进制值。 |
| `LpInstrId`、`setckeBitInstrId`、`Notify Rank Id`、`Die Id` | `LoopGroup`、`Wait` | 设备记录提供循环组指令号、等待指令号和Die编号。等待记录可根据相对计数确定`Notify Rank Id`。缺少对应指令或有效计数时，相关属性显示`N/A`。 |
| `Data Size`、`Bandwidth (MB/s)`、`Reduce Op Type`、`Input Data Type`、`Output Data Type` | `LoopGroup` | 根据Host GroupInfo展示数据量和归约属性。带宽按字节数除以区间持续微秒数计算。缺少GroupInfo时相关属性显示`N/A`。 |
| `Mask`、`Maximum Delay Channel`、`Maximum Channel Delay` | `Wait` | Host WaitSignalInfo提供掩码和通道关联信息，通道延迟还需要设备通道统计。缺少相应记录时，相关属性显示`N/A`。 |
| `BlockId`、`SubBlockId`、`CoreType`、`BlockLog Core Id` | AIV Block和打点区间 | 从设备BlockLog获取Block编号、子Block编号、Core类型及BlockLog中的Core编号。 |
| `Start DescId`、`End DescId`、`Start PC`、`End PC`、`Physical Core Id` | AIV打点区间 | 来自配对的打点记录，指令标识和PC以十六进制显示。 |
| `deviceId`、`communicationMode`、`aggregation`、`intervalCount` | 融合轨道的`Compute`、`Communication` | 分别表示设备编号、通信模式、聚合方式和聚合前的区间数。`Overlap`使用聚合方式`envelopeIntersection`，通过`computeEnvelopeUs`和`communicationEnvelopeUs`记录两侧聚合区间时长。 |

可选属性未采到、无法唯一关联或命中协议定义的无效值时，显示为字符串`N/A`。有效零值保留，例如`Notify Rank Id`可以为`0`。当上报端用零占位且协议缺少有效性标记时，Trace里可能仍显示`0`。

### 输出文件

| 文件 | 内容 |
|---|---|
| `CommunicationTrace.json` | AiCpu、CCU和AIV的Trace Event时间线，按设备展示计算、通信和重叠区间。 |
| `app_communication_summary.jsonl` | 每个设备一条`DeviceCommunicationSummary`。计算和通信时长分别取融合轨道上对应区间的长度，重叠时长取两者交集的长度。缺少计算或通信区间时，相应时长及依赖它的重叠时长显示为`NA`。 |
| `HardwareInfo.jsonl` | 每个已观察设备对应五类硬件记录。设备记录带`Device Id`，数值在设备资源存活时读取。未查询到的值可能保留0或空字符串。 |
| `device<id>/op-<编码名称>/<launch_index>/summary.jsonl` | 每个名称和设备可确定的成功launch输出一条`OpInfoSummary`。重复同名调用分别输出。长名称目录回退为`instance-<编号>`，原名保留在摘要中。 |

多进程采集时，`CommunicationTrace.json`和`app_communication_summary.jsonl`保存在各自的`pid-<pid>`目录。

通信采集固定启用`PROF_OP_TIMESTAMP_MASK | PROF_TASK_TIME_MASK | PROF_TASK_TIME_L1_MASK | PROF_AICPU_TRACE_MASK | PROF_AICORE_METRICS_MASK`（`0x10000080e`）。单轮基础PMU启用ALL_BLOCK，十个slot依次为808、1281、0x422、0x423和六个INVALID，用于采集浮点或向量活跃周期、GM读写、总周期和任务时间。

`OpInfoSummary`沿用summary章节中的算子基础信息计算公式。950按`deviceId/deviceEpoch/taskSn`关联采集记录与launch，`Stream Id`使用Runtime流号。缺失任务身份、同一采集周期内任务号复用、采集周期不确定或没有对应数据时，相应指标显示`NA`并通过`unavailable_reasons`说明原因。`collection_status`表示采集会话的完整性。`communication_time`、`compute_communication_overlap_time`和`compute_overhead_time`暂为`NA`，原因为`communication_intervals_not_parsed`。

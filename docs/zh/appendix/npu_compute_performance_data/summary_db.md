# 性能数据库（`summary.db`）

<a name="sqlite数据库"></a>

`summary.db`采用SQLite格式，与原CSV位于同一结果目录。下表列出各表的数据来源和字段说明。

| 数据表 | 数据来源 | 内容 |
|---|---|---|
| `ArithmeticUtilization` | 同名CSV | [ArithmeticUtilization](arithmetic_utilization.md)。 |
| `FieldUnitMap` | 带单位映射的数据表或成功写入的CSV记录。 | `field_name`保存字段名，`unit`保存单位。无单位时为SQL `NULL`。 |
| `L2Cache` | 同名CSV | [L2Cache](l2_cache.md)。 |
| `Memory` | 同名CSV | [Memory](memory.md)。 |
| `MemoryL0` | 同名CSV | [MemoryL0](memory_l0.md)。 |
| `MemoryUB` | 同名CSV | [MemoryUB](memory_ub.md)。 |
| `PcSampling` | `PmSampling` Section | 按SIMT指令地址汇总八种等待或阻塞状态的采样计数。见[PC采样状态说明](#pcsamplingpc采样状态累计计数)。 |
| `PipeUtilization` | 同名CSV | [PipeUtilization](pipe_utilization.md)。 |
| `ResourceConflictRatio` | 同名CSV | [ResourceConflictRatio](resource_conflict_ratio.md)。 |
| `SourceCounter` | `SourceCounter` Section | 按原始指令地址汇总的执行计数和访存指标，见[SourceCounter指标说明](#sourcecounter)。 |

## PcSampling（PC采样状态累计计数）

`summary.db`的`PcSampling`表当前仅记录映射到原始SIMT指令地址的有效采样。`address`保存原始指令地址，同一地址的采样记录按状态分别累加。没有有效的SIMT指令样本时，表为空。

| 字段名 | 字段解释 |
|---|---|
| `address` | 原始SIMT指令地址。 |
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

`summary.db`的`SourceCounter`表按原始ELF指令地址汇总指标，每个地址一行。字段单位保存在`FieldUnitMap`表中。缺失或不适用的指标记为SQL `NULL`，有效的零值记为`0`。至少有一项有效指标的地址才会出现在表中。

| 字段名 | SQLite类型 | 单位 | 字段解释 |
|---|---|---|---|
| `address` | `INTEGER` | 无 | 原始ELF中的指令地址，可与`objdump.txt`中的反汇编地址对应。 |
| `avg_cache_lines_num` | `REAL` | `count` | SIMT全局内存读写指令每个有效Warp访存样本涉及的平均Cache Line数量。 |
| `avg_cache_line_utilization` | `REAL` | `%` | SIMT全局内存读写指令的有效Warp访存样本的平均Cache Line利用率，按0～100的百分数存储。 |
| `ub_bank_conflict` | `INTEGER` | `count` | 同一指令地址下有效UB Bank冲突值的最大值。适用于支持的SIMT共享UB访存和SIMD VF向量UB访存。 |
| `instructions_executed` | `INTEGER` | `count` | 对标量指令，记录其所在基本块的执行次数。对SIMT指令，记录其所在基本块的Warp执行次数。两种计数均按指令地址跨核和子核累加。 |
| `active_threads` | `INTEGER` | `count` | SIMT指令的活跃线程执行次数。每次执行时参与的线程数均计入总数，按指令地址跨核和子核累加。 |

两个Cache Line平均值均按各核和子核的有效样本数加权。例如，同一指令在两组中分别有1个和3个有效样本，各组的平均Cache Line数量为2和4，最终写入`avg_cache_lines_num`的值为`(2 × 1 + 4 × 3) / (1 + 3) = 3.5`。缺少有效的全局内存访存样本时，两个字段均为SQL `NULL`。

[返回性能数据索引](npu_compute_performance_data.md)。

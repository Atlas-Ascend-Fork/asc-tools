# summary.db

<a name="sqlite数据库"></a>

性能数据库`summary.db`采用SQLite格式，与原始CSV文件位于同一结果目录。下表列出各表的数据来源和字段说明。

| 数据表 | 数据来源 | 内容 |
|---|---|---|
| `ArithmeticUtilization` | 同名CSV | [ArithmeticUtilization](../metric_files/arithmetic_utilization.md) |
| `FieldUnitMap` | 带单位映射的数据表或成功写入的CSV记录。 | `field_name`保存字段名，`unit`保存单位。无单位时为SQL `NULL`。 |
| `L2Cache` | 同名CSV | [L2Cache](../metric_files/l2_cache.md) |
| `Memory` | 同名CSV | [Memory](../metric_files/memory.md) |
| `MemoryL0` | 同名CSV | [MemoryL0](../metric_files/memory_l0.md) |
| `MemoryUB` | 同名CSV | [MemoryUB](../metric_files/memory_ub.md) |
| `PcSampling` | `PmSampling` Section | 按SIMT指令地址汇总八种等待或阻塞状态的采样计数。见[PC采样状态说明](#pcsampling)。 |
| `PipeUtilization` | 同名CSV | [PipeUtilization](../metric_files/pipe_utilization.md) |
| `ResourceConflictRatio` | 同名CSV | [ResourceConflictRatio](../metric_files/resource_conflict_ratio.md) |
| `SourceCounter` | `SourceCounter` Section | 按原始指令地址汇总的执行计数和访存指标，见[SourceCounter指标说明](#sourcecounter)。 |

## PcSampling

采集[PmSampling](../../metric_collection/sections.md#pmsampling)时生成此表。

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

### 从样本定位指令

1. 在数据库中按关注的状态排序。例如，检查数据依赖时，可查询`scoreboard_not_ready`样本较多的地址。

   ```sql
   SELECT address, scoreboard_not_ready
   FROM PcSampling
   ORDER BY scoreboard_not_ready DESC
   LIMIT 5;
   ```

2. 用`address`对照[objdump.txt](../instruction_and_source/instruction_info.md#objdumptxt)中的原始指令地址，再从[symbolizer.json](../instruction_and_source/instruction_info.md#symbolizerjson)查看函数和内联调用信息。编译时使用`-lineinfo`可以在反汇编中查看源码行号。
3. 样本数反映采样时观察到该状态的次数。频繁执行的指令也可能积累较多样本。需要区分执行频次与等待情况时，结合[SourceCounter](#sourcecounter)查看同一地址的执行次数。

## SourceCounter

采集[SourceCounter](../../metric_collection/sections.md#sourcecounter)时生成此表。

`summary.db`的`SourceCounter`表按原始ELF指令地址汇总指标，每个地址一行。字段单位保存在`FieldUnitMap`表中。缺失或不适用的指标记为SQL `NULL`，有效的零值记为`0`。至少有一项有效指标的地址才会出现在表中。

| 字段名 | SQLite类型 | 单位 | 字段解释 |
|---|---|---|---|
| `address` | `INTEGER` | 无 | 原始ELF中的指令地址，可与`objdump.txt`中的反汇编地址对应。 |
| `avg_cache_lines_num` | `REAL` | `count` | SIMT全局内存读写指令每个有效Warp访存样本涉及的平均Cache Line数量。 |
| `avg_cache_line_utilization` | `REAL` |  | SIMT全局内存读写指令的有效Warp访存样本的平均Cache Line利用率，按0～1的无量纲比值存储。 |
| `ub_bank_conflict` | `INTEGER` | `count` | 同一指令地址下有效UB Bank冲突值的最大值。适用于支持的SIMT共享UB访存和SIMD VF向量UB访存。 |
| `instructions_executed` | `INTEGER` | `count` | 对标量指令，记录其所在基本块的执行次数。对SIMT指令，记录其所在基本块的Warp执行次数。两种计数均按指令地址跨核和子核累加。 |
| `active_threads` | `INTEGER` | `count` | SIMT指令的活跃线程执行次数。每次执行时参与的线程数均计入总数，按指令地址跨核和子核累加。 |

两个Cache Line平均值均按各核和子核的有效样本数加权。例如，同一指令在两组中分别有1个和3个有效样本，各组的平均Cache Line数量为2和4，最终写入`avg_cache_lines_num`的值为`(2 × 1 + 4 × 3) / (1 + 3) = 3.5`。缺少有效的全局内存访存样本时，两个字段均为SQL `NULL`。

### 数据解读

对同一条SIMT指令，当`instructions_executed`为正且`active_threads`有效时，用`active_threads`除以`instructions_executed`可得到每次Warp执行时的平均活跃线程数。再对照`objdump.txt`中对应地址的指令类型，判断是否需要检查分支或尾部处理。

分析GM访问时，结合平均Cache Line数量和利用率查看数据在缓存行中的分布。分析UB访问时，`ub_bank_conflict`表示观测到的最大冲突值，不能由它直接推算发生冲突的次数。

## 查询指标

实际存在的表取决于所选Section和入库结果。先在结果目录中运行`sqlite3 -readonly ./summary.db`，执行`.tables`查看表名。在有`Memory`表的报告中，可以用以下查询定位AIV执行时间最长的五个逻辑执行对象。

```sql
PRAGMA table_info("Memory");
SELECT unit FROM FieldUnitMap WHERE field_name = 'aiv_time';
SELECT block_id, sub_block_id, aiv_time
FROM "Memory"
WHERE aiv_time IS NOT NULL
ORDER BY aiv_time DESC, block_id, sub_block_id
LIMIT 5;
```

入库时，CSV列名末尾的单位会拆到`FieldUnitMap`表中。例如`aiv_time(us)`对应列`aiv_time`，单位为`us`。CSV中的`NA`映射为SQL `NULL`，有效零值保留为`0`。上述查询排除缺失时长，同时保留有效的零值。

`PcSampling`与`SourceCounter`均按原始指令地址汇总。需要关联时，使用同一份报告的`address`与`objdump.txt`对照。某个地址缺少采样记录时，仍可单独查看该地址的执行计数。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

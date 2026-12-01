# Performance Database (`summary.db`)

<a name="sqlite-database"></a>

`summary.db` uses the SQLite format and is stored in the same result directory as the original CSV files. The following table describes the source and contents of each table.

| Table | Data source | Content |
|---|---|---|
| `ArithmeticUtilization` | CSV with the same name | [ArithmeticUtilization](arithmetic_utilization.md). |
| `FieldUnitMap` | Tables with unit mappings or CSV records in the database. | `field_name` stores the column name, and `unit` stores its unit or SQL `NULL` if it has no unit. |
| `L2Cache` | CSV with the same name | [L2Cache](l2_cache.md). |
| `Memory` | CSV with the same name | [Memory](memory.md). |
| `MemoryL0` | CSV with the same name | [MemoryL0](memory_l0.md). |
| `MemoryUB` | CSV with the same name | [MemoryUB](memory_ub.md). |
| `PcSampling` | `PmSampling` Section | Sample counts for eight wait or stall states, grouped by SIMT instruction address. See [PC Sampling States](#pcsampling-pc-sampling-state-totals). |
| `PipeUtilization` | CSV with the same name | [PipeUtilization](pipe_utilization.md). |
| `ResourceConflictRatio` | CSV with the same name | [ResourceConflictRatio](resource_conflict_ratio.md). |
| `SourceCounter` | `SourceCounter` Section | Execution counts and memory metrics aggregated by original instruction address. See [SourceCounter metrics](#sourcecounter). |

## PcSampling (PC sampling state totals)

The `PcSampling` table in `summary.db` currently contains only valid samples mapped to original SIMT instruction addresses. `address` stores the original instruction address. Samples for the same address are summed separately for each state. With no valid SIMT instruction samples, the table is empty.

| Field | Description |
|---|---|
| `address` | Original SIMT instruction address. |
| `ibuf_empty` | The instruction buffer is empty, waiting for the next instruction. |
| `nop_cycles` | Waiting caused by no-operation (NOP) instructions. |
| `scoreboard_not_ready` | The scoreboard is not ready; the instruction waits for data or resources from previous instructions. |
| `register_bank_conflict` | Register accesses contend for the same register bank, causing a stall. |
| `resource_conflict` | Multiple instructions contend for the same hardware resource, causing a stall. |
| `warp_level_sync` | Waiting for threads in the same warp to meet synchronization conditions. |
| `divergence_stack_spill` | Waiting for spill handling when the divergence stack has insufficient space. |
| `others` | Other waiting or stall states outside the categories above. |

<a name="sourcecounter"></a>

## SourceCounter (Execution counts and memory metrics aggregated by original instruction address)

The `SourceCounter` table in `summary.db` aggregates metrics into one row per original ELF instruction address. `FieldUnitMap` stores the units. Missing or inapplicable metrics are stored as SQL `NULL`, and valid zero values are stored as `0`. An address appears in the table when at least one metric is available.

| Field | SQLite type | Unit | Description |
|---|---|---|---|
| `address` | `INTEGER` | None | Original ELF instruction address. Use it to find the instruction in `objdump.txt`. |
| `avg_cache_lines_num` | `REAL` | `count` | Average number of cache lines accessed per valid Warp sample for a SIMT global-memory load or store. |
| `avg_cache_line_utilization` | `REAL` | `%` | Average cache line utilization across valid Warp samples for a SIMT global-memory load or store, stored as a percentage from 0 to 100. |
| `ub_bank_conflict` | `INTEGER` | `count` | Maximum valid UB bank conflict value for the instruction address. Applies to supported SIMT shared UB accesses and SIMD VF vector UB accesses. |
| `instructions_executed` | `INTEGER` | `count` | For scalar instructions, the execution count of the containing basic block. For SIMT instructions, the Warp execution count of the containing basic block. Counts are summed by instruction address across cores and subcores. |
| `active_threads` | `INTEGER` | `count` | Cumulative active thread executions of a SIMT instruction. Each execution contributes its number of participating threads. Counts are summed by instruction address across cores and subcores. |

Both cache line averages are weighted by the number of valid samples on each core and subcore. If two groups have one and three valid samples with mean cache line counts of 2 and 4, respectively, `avg_cache_lines_num` is `(2 × 1 + 4 × 3) / (1 + 3) = 3.5`. Both fields contain SQL `NULL` when there are no valid global-memory access samples.

[Back to the performance data index](npu_compute_performance_data.md).

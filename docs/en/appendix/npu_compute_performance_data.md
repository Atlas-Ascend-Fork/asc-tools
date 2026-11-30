# npu-compute performance data

This document describes the fields and calculations in Section CSV files, `summary.jsonl`, and `HardwareInfo.jsonl`. CSV files contain Block/sub-block details. The summary contains Task metrics for the selected PMU Sections, Roofline data when selected, performance hints, and an `OpInfoSummary` operator overview. HardwareInfo records host and device information.

| Output | Scope | Relationship to other data |
|---|---|---|
| Section CSV | Block/sub-block | Current CSV output has one row per logical execution object. Task summaries are in `summary.jsonl` and omit `block_id` and `sub_block_id`. |
| PMU Section records in the summary | Task | Cycles, counters, and data volumes correspond to cumulative totals. Ratios, hit rates, and bandwidths use cumulative inputs and their respective denominators; they are not uniformly Block averages. |
| `Roofline` | Current kernel | Model inputs grouped by compute type and instruction bit width. All points share the kernel duration and GM traffic volume. |
| `PerformanceHints` | Current Task | Checks from predefined rules, with separate hints for AIC/AIV where applicable. |
| `OpInfoSummary` | Current Kernel | Combines Task metrics, Block parallel statistics, runtime metadata, and hardware capabilities. |
| `HardwareInfo.jsonl` | Collection environment | Host and device information, distinct from the Kernel's logical launch counts. |

Matching metric names use the same units and base formulas, but their scope, frequency, or time denominator may differ. See the summary section for the relationship between CSV files and the summary.

## ArithmeticUtilization (Cube and Vector instruction utilization and counts)

ArithmeticUtilization.csv contains active-cycle ratios for Cube and Vector instructions and instruction counts for Cube. Use it to examine activity by instruction type and the number of Cube instructions executed. See the field descriptions in the table below for details.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aic_cube_ratio` | Cube active cycles as a fraction of total AI Cube Core cycles. |
| `aic_cube_fp_ratio` | Cube floating-point instructions active cycles as a fraction of total AI Cube Core cycles. |
| `aic_cube_int_ratio` | Cube integer instructions active cycles as a fraction of total AI Cube Core cycles. |
| `aic_cube_total_instr_number` | Total number of instructions executed by Cube. |
| `aic_cube_fp_instr_number` | Number of floating-point instructions executed by Cube. |
| `aic_cube_int_instr_number` | Number of integer instructions executed by Cube. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |
| `aiv_vec_ratio` | Vector active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_simd_vf_ratio` | AIV SIMD VF instruction issue cycles as a fraction of total AIV cycles. |
| `aiv_vec_sfu_ratio` | Vector SFU instructions active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_simt_vf_ratio` | AIV SIMT VF instruction issue cycles as a fraction of total AIV cycles. |
| `aiv_simd_vf_time` | Total time spent issuing AIV SIMD VF instructions, in us. |
| `aiv_simd_vf_ipc` | SIMD instruction issue count divided by the number of SIMD VF instruction issue cycles. |
| `aiv_simt_vf_time` | Total time spent issuing AIV SIMT VF instructions, in us. |
| `aiv_simt_vf_ipc` | Sum of SIMT EXU, DVG, and DCU instruction issue counts divided by four, then divided by the number of SIMT VF instruction issue cycles. |

## L2Cache (L2 cache access counts and hit rates)

L2Cache.csv contains L2 read/write counts and hit rates. Use it to examine hits, misses, and evictions for near and far L2 Cache accesses by AI Cube Core and AI Vector Core. See the field descriptions in the table below for details.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aic_read_close_hit` | Number of near L2 read hits for the AI Cube Core. |
| `aic_read_close_miss` | Number of near L2 read misses for the AI Cube Core. |
| `aic_read_close_victim` | Number of near L2 read evictions for the AI Cube Core. |
| `aic_read_far_hit` | Number of far L2 read hits for the AI Cube Core. |
| `aic_read_far_miss` | Number of far L2 read misses for the AI Cube Core. |
| `aic_read_far_victim` | Number of far L2 read evictions for the AI Cube Core. |
| `aic_read_hit_rate(%)` | L2 read hit rate for the AI Cube Core, in %. The hit count includes near and far hits; the total includes near and far hits, misses, and evictions. A complete set of counters with zero total produces 0. |
| `aic_write_close_hit` | Number of near L2 write hits for the AI Cube Core. |
| `aic_write_close_miss` | Number of near L2 write misses for the AI Cube Core. |
| `aic_write_close_victim` | Number of near L2 write evictions for the AI Cube Core. |
| `aic_write_far_hit` | Number of far L2 write hits for the AI Cube Core. |
| `aic_write_far_miss` | Number of far L2 write misses for the AI Cube Core. |
| `aic_write_far_victim` | Number of far L2 write evictions for the AI Cube Core. |
| `aic_write_hit_rate(%)` | L2 write hit rate for the AI Cube Core, in %. The hit count includes near and far hits; the total includes near and far hits, misses, and evictions. A complete set of counters with zero total produces 0. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |
| `aiv_read_close_hit` | Number of near L2 read hits for the AI Vector Core. |
| `aiv_read_close_miss` | Number of near L2 read misses for the AI Vector Core. |
| `aiv_read_close_victim` | Number of near L2 read evictions for the AI Vector Core. |
| `aiv_read_far_hit` | Number of far L2 read hits for the AI Vector Core. |
| `aiv_read_far_miss` | Number of far L2 read misses for the AI Vector Core. |
| `aiv_read_far_victim` | Number of far L2 read evictions for the AI Vector Core. |
| `aiv_read_hit_rate(%)` | L2 read hit rate for the AI Vector Core, in %. The hit count includes near and far hits; the total includes near and far hits, misses, and evictions. A complete set of counters with zero total produces 0. |
| `aiv_write_close_hit` | Number of near L2 write hits for the AI Vector Core. |
| `aiv_write_close_miss` | Number of near L2 write misses for the AI Vector Core. |
| `aiv_write_close_victim` | Number of near L2 write evictions for the AI Vector Core. |
| `aiv_write_far_hit` | Number of far L2 write hits for the AI Vector Core. |
| `aiv_write_far_miss` | Number of far L2 write misses for the AI Vector Core. |
| `aiv_write_far_victim` | Number of far L2 write evictions for the AI Vector Core. |
| `aiv_write_hit_rate(%)` | L2 write hit rate for the AI Vector Core, in %. The hit count includes near and far hits; the total includes near and far hits, misses, and evictions. A complete set of counters with zero total produces 0. |

## Memory (Memory bandwidth and transfer volume)

Memory.csv contains main-memory, L1, and UB bandwidth, transfer volumes, and transfer instruction information. Use it to examine main-memory reads and writes and transfers along the data paths. See the field descriptions in the table below for details.

Bandwidth is calculated from transferred data and execution time, in GB/s. Mixed Kernels use a valid Task duration when available; otherwise the current Core execution time is used.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aic_l1_read_bw(GB/s)` | Average bandwidth for reading data from L1, in GB/s. |
| `aic_l1_write_bw(GB/s)` | Average bandwidth for writing data into L1, in GB/s. |
| `aic_main_mem_read_bw(GB/s)` | Average main-memory read bandwidth of the AI Cube Core, in GB/s. |
| `aic_main_mem_write_bw(GB/s)` | Average main-memory write bandwidth of the AI Cube Core, in GB/s. |
| `aic_mte1_instructions` | Number of MTE1 instructions executed by the AI Cube Core. |
| `aic_mte1_ratio` | MTE1 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte2_instructions` | Number of MTE2 instructions executed by the AI Cube Core. |
| `aic_mte2_ratio` | MTE2 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte3_instructions` | Number of MTE3 instructions executed by the AI Cube Core. |
| `aic_mte3_ratio` | MTE3 active cycles as a fraction of total AI Cube Core cycles. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |
| `aiv_ub_to_gm_bw(GB/s)` | Bandwidth for transferring data from UB to GM, in GB/s. Currently always NA because the required instrumentation data is unavailable. |
| `aiv_gm_to_ub_bw(GB/s)` | Average bandwidth for transferring data from GM to UB, in GB/s. |
| `aiv_main_mem_read_bw(GB/s)` | Average main-memory read bandwidth of the AI Vector Core, in GB/s. |
| `aiv_main_mem_write_bw(GB/s)` | Average main-memory write bandwidth of the AI Vector Core, in GB/s. |
| `aiv_mte2_instructions` | Number of MTE2 instructions executed by the AI Vector Core. |
| `aiv_mte2_ratio` | MTE2 active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte3_instructions` | Number of MTE3 instructions executed by the AI Vector Core. |
| `aiv_mte3_ratio` | MTE3 active cycles as a fraction of total AI Vector Core cycles. |
| `read_main_memory_datas(KB)` | Amount of main-memory data read by the Core represented by this row, in KB. |
| `write_main_memory_datas(KB)` | Amount of main-memory data written by the Core represented by this row, in KB. |
| `GM_to_L1_datas(KB)` | Amount of data transferred from GM to L1, in KB, for the current Core row. |
| `GM_to_L1_bw_usage_rate(%)` | Average bandwidth from GM to L1 as a percentage of the configured maximum for that path, capped at 100%. |
| `L0C_to_L1_datas(KB)` | Amount of data transferred from L0C to L1, in KB, for the current Core row. |
| `L0C_to_L1_bw_usage_rate(%)` | Average bandwidth from L0C to L1 as a percentage of the configured maximum for that path, capped at 100%. |
| `L0C_to_GM_datas(KB)` | Amount of data transferred from L0C to GM, in KB, for the current Core row. |
| `L0C_to_GM_bw_usage_rate(%)` | Average bandwidth from L0C to GM as a percentage of the configured maximum for that path, capped at 100%. |
| `GM_to_UB_datas(KB)` | Amount of data transferred from GM to UB, in KB, for the current Core row. |
| `GM_to_UB_bw_usage_rate(%)` | Average bandwidth from GM to UB as a percentage of the configured maximum for that path, capped at 100%. |
| `UB_to_GM_datas(KB)` | Amount of data transferred from UB to GM, in KB. Currently always NA because the required instrumentation data is unavailable. |
| `UB_to_GM_bw_usage_rate(%)` | Bandwidth utilization of the UB-to-GM path, expressed as a percentage. Currently always NA because the required instrumentation data is unavailable. |

GM-to-UB volume uses the main-memory read count after subtracting two DCache-miss-related read counts, with negative differences treated as zero. GM-to-L1 and L0C-to-GM use the AIC main-memory read and write counts, respectively.

## MemoryL0 (L0 read and write bandwidth)

MemoryL0.csv contains bandwidth between L0A, L0B, L0C and Cube or L1. Use it to examine the average bandwidth of each data path. See the field descriptions in the table below for details.

Bandwidth fields apply to AI Cube Core. Bandwidth is calculated from transferred data and execution time, in GB/s. Mixed Kernels use a valid Task duration when available; otherwise the current Core execution time is used.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aic_l0a_read_bw(GB/s)` | Average bandwidth for transferring data from L0A to Cube, in GB/s. |
| `aic_l0a_write_bw(GB/s)` | Average bandwidth for transferring data from L1 to L0A, in GB/s. |
| `aic_l0b_read_bw(GB/s)` | Average bandwidth for transferring data from L0B to Cube, in GB/s. |
| `aic_l0b_write_bw(GB/s)` | Average bandwidth for transferring data from L1 to L0B, in GB/s. |
| `aic_l0c_read_bw_cube(GB/s)` | Average bandwidth for Cube reading data from L0C, in GB/s. |
| `aic_l0c_write_bw_cube(GB/s)` | Average bandwidth for Cube writing data into L0C, in GB/s. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |

## MemoryUB (UB read and write bandwidth)

MemoryUB.csv contains bandwidth between UB and Vector or GM. Use it to examine the average bandwidth of Vector accesses to UB and transfers from GM to UB. See the field descriptions in the table below for details.

Bandwidth fields apply to AI Vector Core. Bandwidth is calculated from transferred data and execution time, in GB/s. Mixed Kernels use a valid Task duration when available; otherwise the current Core execution time is used.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |
| `aiv_ub_read_bw_vector(GB/s)` | Average bandwidth for Vector reading data from UB, in GB/s. |
| `aiv_ub_write_bw_vector(GB/s)` | Average bandwidth for Vector writing data into UB, in GB/s. |
| `aiv_ub_read_bw_gm(GB/s)` | Bandwidth for reading UB data for transfer to GM, in GB/s. Currently always NA because the required instrumentation data is unavailable. |
| `aiv_ub_write_bw_gm(GB/s)` | Average bandwidth for transferring data from GM into UB, in GB/s. |

## PcSampling (PC sampling state totals)

Instruction addresses and state totals collected by `PmSampling` are stored in the `PcSampling` table in `summary.db`. `address` stores the business instruction address, and records for the same address are summed separately for each state.

| Field | Description |
|---|---|
| `address` | Business instruction address. |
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

`SourceCounter` writes its metrics directly to the `SourceCounter` and `FieldUnitMap` tables in `summary.db`. Results are aggregated by original ELF instruction address. Missing or inapplicable values are stored as SQL `NULL`. A measured zero is stored as `0`.

| Field | Description | Unit |
|---|---|---|
| `address` | Original ELF instruction address. | None |
| `avg_cache_lines_num` | Average cache line count for valid memory samples of the instruction. | `count` |
| `avg_cache_line_utilization` | Average cache line utilization for valid memory samples of the instruction, stored as a percentage from 0 to 100. | `%` |
| `ub_bank_conflict` | Maximum valid UB bank conflict value returned for the instruction. | `count` |
| `instructions_executed` | Execution count of the scalar instruction's basic block, or warp execution count of the SIMT instruction's basic block, summed across cores and subcores. | `count` |
| `active_threads` | Number of active thread executions of a SIMT instruction, summed across cores and subcores. | `count` |

## PipeUtilization (Compute and transfer pipeline utilization)

PipeUtilization.csv contains compute and transfer pipeline active times, cycle ratios, active bandwidth, and instruction-cache miss rates. Use it to examine pipeline active times and cycle ratios. See the field descriptions in the table below for details.

Active bandwidth uses the corresponding pipeline active time. Some bandwidth fields also require data from Memory or MemoryUB and may be NA when this Section is collected alone.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aic_cube_time(us)` | Active time of the Cube pipeline on the AI Cube Core, in us. |
| `aic_cube_ratio` | Cube active cycles as a fraction of total AI Cube Core cycles. |
| `aic_scalar_time(us)` | Active time of the Scalar pipeline on the AI Cube Core, in us. |
| `aic_scalar_ratio` | Scalar active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte1_time(us)` | Active time of the MTE1 pipeline on the AI Cube Core, in us. |
| `aic_mte1_ratio` | MTE1 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte1_active_bw(GB/s)` | Bandwidth for reading L1 data during MTE1 activity, in GB/s. |
| `aic_mte2_time(us)` | Active time of the MTE2 pipeline on the AI Cube Core, in us. |
| `aic_mte2_ratio` | MTE2 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte2_active_bw(GB/s)` | Bandwidth for reading main-memory data during MTE2 activity, in GB/s. |
| `aic_mte3_time(us)` | Active time of the MTE3 pipeline on the AI Cube Core, in us. |
| `aic_mte3_ratio` | MTE3 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte3_active_bw(GB/s)` | Bandwidth for writing L1 data during MTE3 activity, using the adjusted L1 write count, in GB/s. |
| `aic_fixpipe_time(us)` | Active time of the Fixpipe pipeline on the AI Cube Core, in us. |
| `aic_fixpipe_ratio` | Fixpipe active cycles as a fraction of total AI Cube Core cycles. |
| `aic_fixpipe_active_bw(GB/s)` | Bandwidth for Fixpipe transfers during Fixpipe activity, in GB/s. |
| `aic_icache_miss_rate` | Number of instruction-cache misses divided by the total number of accesses for the AI Cube Core. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |
| `aiv_vec_time(us)` | Active time of the Vector pipeline on the AI Vector Core, in us. |
| `aiv_vec_ratio` | Vector active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_scalar_time(us)` | Active time of the Scalar pipeline on the AI Vector Core, in us. |
| `aiv_scalar_ratio` | Scalar active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte2_time(us)` | Active time of the MTE2 pipeline on the AI Vector Core, in us. |
| `aiv_mte2_ratio` | MTE2 active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte2_active_bw(GB/s)` | Bandwidth for GM-to-UB transfers during MTE2 activity, in GB/s. |
| `aiv_mte3_time(us)` | Active time of the MTE3 pipeline on the AI Vector Core, in us. |
| `aiv_mte3_ratio` | MTE3 active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte3_active_bw(GB/s)` | Bandwidth during AI Vector Core MTE3 activity, in GB/s. Currently always NA because the required instrumentation data is unavailable. |
| `aiv_icache_miss_rate` | Number of instruction-cache misses divided by the total number of accesses for the AI Vector Core. |

## ResourceConflictRatio (Resource conflict and wait ratios)

ResourceConflictRatio.csv contains compute and transfer wait-cycle ratios and Vector resource-conflict ratios. Use it to examine waits in each unit and Vector resource conflicts. See the field descriptions in the table below for details.

NA means inapplicable to the current Core or unavailable data; it does not mean zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier for this row. |
| `sub_block_id` | Core type and Sub-block identifier: cubeN for AI Cube Core or vectorN for AI Vector Core. N is the Sub-block number, not the physical Core number. |
| `aic_time(us)` | Execution time on the AI Cube Core for this row, converted from total cycles using its frequency, in us. |
| `aic_total_cycles` | Total execution cycles on the AI Cube Core for this row. |
| `aic_cube_wait_ratio` | Cube wait cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte1_wait_ratio` | MTE1 wait cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte2_wait_ratio` | MTE2 wait cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte3_wait_ratio` | MTE3 wait cycles as a fraction of total AI Cube Core cycles. |
| `aiv_time(us)` | Execution time on the AI Vector Core for this row, converted from total cycles using its frequency, in us. |
| `aiv_total_cycles` | Total execution cycles on the AI Vector Core for this row. |
| `aiv_vec_stu_cflt_ratio` | Vector STU conflict cycles as a fraction of total AI Vector Core cycles. |
| `aiv_vec_ldu_cflt_ratio` | Vector LDU conflict cycles as a fraction of total AI Vector Core cycles. |
| `aiv_vec_sfu_cflt_ratio` | Vector SFU conflict cycles as a fraction of total AI Vector Core cycles. Includes the sum of four SFU conflict counters. |
| `aiv_vec_wait_ratio` | Vector wait cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte2_wait_ratio` | MTE2 wait cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte3_wait_ratio` | MTE3 wait cycles as a fraction of total AI Vector Core cycles. |

## summary (Section summaries and operator information)

`summary.jsonl` uses JSON Lines, one object per line. The selected PMU Sections and Roofline are emitted in alphabetical order, without duplicates, followed by one `PerformanceHints` record and the final `OpInfoSummary`. Pipeline-only and PmSampling-only collections must also emit a summary containing PerformanceHints and OpInfoSummary when a Kernel collection result exists. Commands that execute no Kernel do not create a summary.

### PerformanceHints

This record stores an overall performance assessment for the current Task. New reports contain exactly one record after the selected PMU Sections and Roofline and before `OpInfoSummary`. The total is the selected PMU Section count plus 2, with one additional record when Roofline is selected. Historical reports can contain only Section records and the final `OpInfoSummary`.

| Field | JSON type | Meaning |
|---|---|---|
| `category` | string | Always `PerformanceHints`. |
| `hints` | string[] | Triggered hint messages, one line per item; `[]` when no rule triggers. |

Rules use raw ratios (`0.50` means 50%) and `1 KB = 1024 B`:

| Hint | Core types | Section and fields | Trigger and suggested checks |
|---|---|---|---|
| PH01 | AIV | `PipeUtilization`: `aiv_vec_ratio` and the complete AIV pipeline set | `aiv_vec_ratio > 0.50` and equal to the set maximum; check Vector instructions, redundant calculations, conversions, and reductions. |
| PH02 | AIC, AIV | `PipeUtilization`: `aic_scalar_ratio` / `aiv_scalar_ratio` | Value `> 0.30`; check address calculations, parameter reconstruction, branches, and loop invariants. |
| PH03 | AIC, AIV | `PipeUtilization`: `aic_mte2_ratio` / `aiv_mte2_ratio` and the corresponding complete pipeline set | Value `> 0.50` and equal to the maximum for that Core type; check input transfers, transfer granularity, and data reuse. |
| PH04 | AIV | `Memory`: `GM_to_UB_datas(KB)`, `aiv_mte2_instructions` | Instruction count `> 0` and `GM_to_UB_datas(KB) / aiv_mte2_instructions < 16 KB/instruction`; check adjacent transfer merging and contiguous access. |
| PH05 | AIC, AIV | `PipeUtilization`: `aic_icache_miss_rate` / `aiv_icache_miss_rate` | Value `> 0.15`; check code size, loop unrolling, and template branches. |
| PH06 | AIC, AIV | `PipeUtilization`: Block execution durations within the same Task | Group by Core type and sub-block role, compute `I = (max(t_i) - min(t_i)) / max(t_i)`, and take the maximum valid group for each Core type. `I >= 0.10` triggers an uneven-duration hint; check partitioning, tail Blocks, and workload distribution. |

The AIV comparison set is `aiv_vec_ratio`, `aiv_scalar_ratio`, `aiv_mte2_ratio`, and `aiv_mte3_ratio`. The AIC set is `aic_cube_ratio`, `aic_scalar_ratio`, `aic_mte1_ratio`, `aic_mte2_ratio`, `aic_mte3_ratio`, and `aic_fixpipe_ratio`. All set members must be valid; ties satisfy the maximum condition.

PH01–PH05 directly reuse the unrounded Task summary values already calculated for `summary.jsonl`, without traversing raw Task samples for validation or aggregation. PH04 divides the summary data volume by the summary instruction count. A missing, null, or invalid summary field skips the affected rule and Core type; PH04 also requires a positive instruction count. PH06 uses internal Block collection data: `t_i` is the duration of logical instance `i` in the group, corresponding to CSV field `aic_time(us)` or `aiv_time(us)`. Instances are deduplicated by `(blockId, subBlockId, coreType)`; each group requires at least two positive, finite durations. The hint describes the Task's overall distribution and produces separate AIC/AIV conclusions. The frequency is constant within a group, so the implementation calculates the equivalent ratio directly from cycles to preserve the 10% boundary; valid frequency is still required. CSV display values can help cross-check the result; threshold decisions use unrounded data.

Each rule produces at most one hint per applicable Core type, ordered by hint ID and then AIC before AIV. Missing or invalid data or an unselected Section skips the affected rule while other valid data continues to be evaluated; the unified `ASCTOOL_DEBUG` interface records the reason in PLOG. An empty array record is retained when no rule triggers.

In this example, `aiv_mte2_ratio=0.82` is the maximum AIV pipeline ratio. Hint messages are emitted in Chinese:

```json
{"category":"PerformanceHints","hints":["[PH03][AIV] aiv_mte2_ratio（MTE2 流水占比）为 82%，超过 50% 且占比最高；建议检查搬入链路、搬运粒度和数据复用。"]}
```

When no rule triggers:

```json
{"category":"PerformanceHints","hints":[]}
```

After online collection finishes, each summary's hints are displayed once that summary passes validation, with the corresponding operator name and Device. This also applies when using `--no-pack`. Performance hints go to stdout; CLI errors, warnings, report paths, and debug diagnostics go to stderr. For example:

```bash
npu-compute --section PipeUtilization --section Memory ./application
```

```text
npu-compute: Performance Hints
  op=MyKernel  device=0
  [PH03][AIV] aiv_mte2_ratio（MTE2 流水占比）为 82%，超过 50% 且占比最高；建议检查搬入链路、搬运粒度和数据复用。
```

When no rule triggers, the terminal retains the usual report output. Collector diagnostics, including skipped rules, use the dlog backend and follow `ASCEND_GLOBAL_LOG_LEVEL`; for example, `0` enables DEBUG records. PLOG configuration determines where those records are saved. `NPU_COMPUTE_DEBUG=1` enables only CLI debug diagnostics. The following command saves them together with other CLI status messages to `cli-debug.log`; it does not capture PLOG:

```bash
NPU_COMPUTE_DEBUG=1 npu-compute --section PipeUtilization --section Memory ./application 2>cli-debug.log
```

`--import` restores stored hints without printing them again. Read the hints from `PerformanceHints.hints` in `summary.jsonl`.

### Section summary records

The category is ArithmeticUtilization, L2Cache, Memory, MemoryL0, MemoryUB, PipeUtilization, or ResourceConflictRatio. Fields use the corresponding CSV names and units, excluding block_id and sub_block_id. Each Section computes one metric record directly from the current Task's AIC/AIV counters. Unavailable fields remain present and use the exact JSON string "NA"; valid zero remains a number. Counters have no decimal places; other finite metrics have six.

Each result contains one Task PMU object with separate optional AIC/AIV counters. Events for each side are merged across successful replays. `summary.jsonl` uses this object directly and writes `"NA"` for metrics with a missing side or required event. Block CSV files contain one row per logical execution object.

### Roofline

When you select `--section Roofline` or `--set full`, `summary.jsonl` contains a record whose `category` is `Roofline`. Each data point sums the operations for one compute type and bit width across the kernel. The report includes only combinations with a positive operation count.

| Data point name | Compute type |
|---|---|
| `aiv_simd_b8`, `aiv_simd_b16`, `aiv_simd_b32` | AIV SIMD |
| `aiv_simt_b8`, `aiv_simt_b16`, `aiv_simt_b32` | AIV SIMT |
| `aic_b8`, `aic_b16`, `aic_b32` | AIC Cube |

The suffix `b8`, `b16`, or `b32` indicates the bit width of the data used by the compute instruction. Floating-point and integer operations of the same bit width are grouped together.

| Field | Unit | Meaning and source |
|---|---|---|
| `p_peak` | OP/s | Theoretical peak compute throughput, calculated from the device core count, core frequency, and bit width. |
| `b_peak` | GB/s | Theoretical GM bandwidth used by the model: 1600 for SIMD and Cube, 800 for SIMT. |
| `w` | OP | Operation count for the compute type and bit width, obtained from the dedicated operation-count replay. |
| `t` | s | Task Duration from the dedicated Roofline replay. The tool uses valid task start and end records from the uninstrumented PMU replay and converts the duration from microseconds to seconds. |
| `q` | B | Logical GM bytes read and written by the entire kernel. The tool adds the bytes from data transfer instructions and, for SIMT global memory reads and writes, multiplies the active thread execution counts by the corresponding data size in bytes. |

All points in a record share `t` and `q`. The value of `q` describes logical traffic; it does not measure physical traffic reaching off-chip memory through L2. Unavailable fields contain the string `"NA"`. If no valid operation count is available, the record contains only `category`.

**Peak compute throughput.** Let `b` be the bit width, `N_AIV` and `N_AIC` the device's AIV and AIC core counts, and `f_AIV` and `f_AIC` the respective core frequencies in MHz. The tool uses the current frequency if valid, then tries the rated frequency, and otherwise uses 1650 MHz.

- SIMD and SIMT: `p_peak = N_AIV × (256 × 2) × (8 / b) × f_AIV × 10^6`.
- Cube: `p_peak = N_AIC × (8192 × 2) × (8 / b) × f_AIC × 10^6`.

**Operation count.** SIMD uses compute instruction execution counts, and SIMT uses warp-level instruction execution counts. Both multiply each count by 512 (b8), 256 (b16), or 128 (b32). For Cube, the tool sums `2 × M × N × K` over the dimensions in the MMAD records and uses the bit width of matrix A.

**Plotting Roofline.** When `q` and `t` are both positive, the point's horizontal coordinate is arithmetic intensity `I = w / q` (OP/B), and its vertical coordinate is achieved throughput `P = w / t` (OP/s). The theoretical limit is `min(p_peak, b_peak × 10^9 × I)` (OP/s), where `10^9` converts GB/s to B/s.

The following example contains a single AIV SIMD b16 point:

```json
{"category":"Roofline","aiv_simd_b16":{"p_peak":27033600000000,"b_peak":1600,"w":8388608,"t":0.00001,"q":524288}}
```

### Relationship between Block and Task metrics

The relationships below require the same Core type, the same Task execution, matching collection scope, and a complete valid Block set. Let $C_b$ be Block cycles, $P_b$ the relevant Event count, $Q_b$ bytes, $F$ the frequency for that Core type in MHz, $t_b=C_b/F$ execution time in us, and $T$ Task Log duration in us. AIC and AIV are handled separately.

**The sums, weighted relationships, and equations describe equivalent statistical meanings under these conditions, not code that accumulates Block data to generate Task data.** The implementation reads cycles and Event counts directly from Task PMU, then computes Task metrics. Different replays, missing data, sampling scope, and display rounding can prevent exact equality between displayed values.

| Metric | Relationship from Blocks to one Task | Difference when comparing with CSV |
|---|---|---|
| Total cycles, instruction counts, and L2 access counts | $C_{\mathrm{task}}=\sum_b C_b$; additive Event counts satisfy $P_{\mathrm{task}}=\sum_b P_b$. | Cumulative totals, not Block averages. |
| Execution time and pipeline active time | At the same frequency, $C_{\mathrm{task}}/F=\sum_b t_b$; active time is $\sum_b P_b/F$. | Cumulative Core time, not end-to-end Task duration. |
| Data volumes | For linear conversions, $Q_{\mathrm{task}}=\sum_b Q_b$; KB uses bytes divided by `1024`. | Fields with nonlinear adjustments such as clamping or rounding use their original formulas; derived values are not necessarily additive. |
| Active, wait, and conflict ratios | $\frac{\sum_b P_b}{\sum_b C_b}$, a cycle-weighted ratio. | Not an arithmetic mean of Block ratios; combine numerator Events as defined for each field. |
| L2 hit rates and I-cache miss rates | L2: $100\times\frac{\sum_b \mathrm{hit}_b}{\sum_b \mathrm{access}_b}$; I-cache: $\frac{\sum_b \mathrm{miss}_b}{\sum_b \mathrm{access}_b}$. | Access-weighted rates. I-cache does not multiply by `100`; zero denominators follow the corresponding field rules. |
| Bandwidth using cumulative execution time | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b t_b}$, with the output label GB/s. | An execution-time-weighted Block bandwidth, not a sum of bandwidths. |
| Active bandwidth | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b \mathrm{active\_time}_b}$. | Weighted by active time; nonlinear numerator adjustments still use the original formula. |
| Bandwidth using a common Task duration | $\frac{Q_{\mathrm{task}}\times10^6}{1024^3\times T}$. | Equals the sum of Block bandwidths only when the CSV rows also use the same `T` and data volumes are additive. |
| Bandwidth utilization within a Section | Compute Task bandwidth first, then apply the corresponding theoretical bandwidth and clipping rule. | Do not directly average or sum Block utilization values. OpInfoSummary GM utilization has its own formula below. |

Bandwidth fields in Memory, MemoryL0, and MemoryUB that use operation duration use Task duration when both AIC/AIV data and valid Task Logs are present; otherwise, they use cycles and frequency for the corresponding Core type. PipeUtilization active bandwidth uses pipeline active time. The summary prefers actual Current frequency, falls back to Rated frequency, and never substitutes CSV defaults when both are missing. Compare matching time and bandwidth fields only after checking that their effective frequencies and time denominators agree.

For example, two Blocks with cycles `1000, 3000` and active cycles `100, 1500` give Task cycles `4000`, active cycles `1600`, and ratio `0.4`. The arithmetic mean of the Block ratios is `0.3` and cannot replace the Task ratio. Task read_main_memory_datas(KB) and write_main_memory_datas(KB) sum the read and write data volumes, respectively, across the collected sides. If a collected side lacks the required event, the corresponding field is "NA". Calculations use unrounded inputs, so recomputing from rounded CSV values may differ in the last digits.

### OpInfoSummary fields

Numeric fields accept a number or the exact string "NA". Integer metadata accepts an integer or NA; missing text also uses NA. FP16 theoretical TFLOPS values have two decimal places; other derived floating-point values have six.

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always OpInfoSummary. |
| `Op Name` | string/NA | Readable Kernel name, with C++ names demangled when possible. |
| `Op Type` | string/NA | cube, vector, or mix. Prefer launch ratio/type metadata; use Task PMU only when metadata is unavailable. |
| `Task Duration(us)` | number/NA | Median valid Task duration from paired start/end records. |
| `Block Dim` | integer/NA | Launch logical Block count: Cube for mix, the corresponding Core type for a pure Kernel. |
| `Mix Block Dim` | integer/NA | Vector logical count for mix: AIV ratio times Block Dim. NA for non-mix or missing/invalid dimensions. |
| `Device Id` | integer/NA | Logical launch Device ID. |
| `Pid` | integer | Target process ID. |
| `Current Freq` | number/NA | Effective Core frequency used for calculations, in MHz. Prefer actual Current frequency, then valid Rated frequency. NA if neither is valid or the two effective mix frequencies differ; each Core type's metrics still use its own effective frequency. |
| `Rated Freq` | number/NA | Rated frequency in MHz; NA when unavailable or mix sides differ. |
| `aic_flops_theoretical` | number/NA | Hardware Cube count × 8192 × effective AIC frequency(MHz) / 10^6; FP16 TFLOPS, two decimal places. |
| `aiv_flops_theoretical` | number/NA | Hardware Vector count × 256 × effective AIV frequency(MHz) / 10^6; FP16 TFLOPS, two decimal places. |
| `aic_flops` | number/NA | aic_total_cycles × aic_cube_fp_ratio × 8192 / (TaskDuration(us) × 10^6). |
| `aiv_flops` | number/NA | aiv_total_cycles × aiv_vec_ratio × 256 / (TaskDuration(us) × 10^6). |
| `aicore_parallel_utilization` | number/NA | Sum of logical object execution times / (logical object count × TaskDuration) × 100, in percent. |
| `aicore_parallel_balance` | number/NA | Mean logical object execution time / maximum execution time × 100, in percent. Does not require Task duration. |
| `aicore_gm_bw_theoretical(GB/s)` | integer/NA | 1600 GB/s when Memory is selected, otherwise NA. |
| `aicore_gm_read_bw(GB/s)` | number/NA | Sum of available AIC/AIV main-memory read bandwidths from the Task Memory summary. |
| `aicore_gm_write_bw(GB/s)` | number/NA | Sum of available AIC/AIV main-memory write bandwidths from the Task Memory summary. |
| `aicore_gm_bw_usage_rate(%)` | number/NA | (Summary read bandwidth + summary write bandwidth) / 1600 × 100. NA if either is missing. |

Parallel metrics require the complete logical object set, identified by (blockId, subBlockId, coreType), ignoring physical coreId changes. Each time is total cycles divided by the effective frequency for that side. Missing records, conflicting duplicate cycles, or missing frequency make the metrics unavailable; the denominator is never reduced to the received row count. Mix preserves separate AIC/AIV times. All-zero times produce utilization 0 and balance NA. Missing Task duration only prevents utilization.

Estimated TFLOPS use the current Task's unrounded cycles and ratio for each side. Missing Task input produces "NA". These are active-cycle estimates, not exact operation counts. Hardware core counts are used only for theoretical compute capacity; 36/72 cores at 1650 MHz produce 486.60/30.41 TFLOPS.

Each side prefers valid Current frequency, then valid Rated frequency; missing values do not use CSV defaults. The explicit NPU_COMPUTE_FREQUENCY_MHZ override remains supported. The tool currently supports Ascend 950PR&950DT products only: ratios {1,0}/{0,1} identify pure cube/vector, while {1,1}/{1,2} identify mix. Mix Block Dim is AIV ratio times launch Block Dim, representing the logical Vector count.

## HardwareInfo (host and device information)

HardwareInfo.jsonl contains host and device information recorded during collection, including the device model, Core counts, frequencies, and memory capacities. See the field descriptions in the following tables for details.

`HardwareInfo.jsonl` stores one JSON object per line. Each snapshot has five records in the order Host Info, Device Info, CPU Information, AI Core Information, Memory Information. Kernel Replay reports the device observed at the first launch. Application Replay can write one snapshot per observed device. When known, the logical `Device Id` appears after `category` in the four device records. Use it to associate the snapshot with the per-launch summary.

Total HBM capacity comes from the platform API. NPU count is the Runtime-visible device count. Failed queries can leave 0 or an empty string. Capacities have at most two decimal places with trailing zeros removed. Frequencies and counts are integers.

### Host Info

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `Host Info`. |
| `cpu physical count` | integer | Number of physical processor packages associated with online host CPUs; not physical Core count. |
| `cpu logical count` | integer | Configured host logical CPU count; may differ from online CPUs or application threads. |
| `memory total size(MB)` | number | Total host physical memory, in MB; not free memory or target-process usage. |
| `disk total size(GB)` | number | Total filesystem capacity in GB, queried at the process working directory for Kernel Replay and at `/tmp` for Application Replay. |

### Device Info

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `Device Info`. |
| `npu count` | integer | Runtime-visible NPU count, not the number used by this Kernel. |
| `chip info` | string | SoC name followed by a non-empty chip version, separated by a space. |
| `arch info` | string | NPU architecture identifier as a string, for example 3510. |

### CPU Information

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `CPU Information`. |
| `control cpu count` | integer | Number of device-side Control CPU Cores. |
| `ai cpu count` | integer | Number of device-side AI CPU Cores. |
| `ai cpu frequency(MHZ)` | integer | Current device AI CPU frequency, in MHz. |

### AI Core Information

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `AI Core Information`. |
| `ai core count` | integer | AI Core count as reported by the device API. |
| `ai cube count` | integer | Number of device Cube Cores. |
| `ai vector count` | integer | Number of device Vector Cores. |
| `ai cube frequency(MHZ)` | integer | Cube Core frequency in MHz. The tool queries the current frequency, then the fixed frequency. |
| `ai vector frequency(MHZ)` | integer | Vector Core frequency in MHz. The tool queries the current frequency, then the fixed frequency. |

If either Core type has neither frequency, both fields fall back to 1650 MHz. If the tool skips device queries, both fields stay at 0.

### Memory Information

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `Memory Information`. |
| `hbm total(MB)` | number | Total HBM capacity reported by the platform API, in MB. |
| `hbm used(MB)` | number | Used HBM capacity obtained by subtracting free memory from Runtime-allocatable memory, in MB. |
| `hbm frequency(MHZ)` | integer | HBM frequency returned by the device API, in MHz. |

## Pipeline (pipeline timeline)

PipeTrace.json contains busy intervals of sampled pipelines. Use it to examine busy times and overlapping intervals of sampled pipelines within the same replay. See the field descriptions in the following tables for details.

`PipeTrace.json` uses the Trace Event format. Each event represents a complete interval from the start to the end of pipeline activity. Event start times are relative to the earliest valid sample timestamp in the current replay.

### Top-level fields

| Field | JSON type | Description |
|---|---|---|
| `displayTimeUnit` | string | Always `ns`, the viewer display unit. It does not change the us unit of `ts` or `dur`. |
| `profilingType` | string | Always `op`. |
| `schemaVersion` | integer | Current schema version: 1. |
| `traceEvents` | array | Array of complete interval events. An empty array means no events were exported. |

### Event fields

| Field | JSON type | Description |
|---|---|---|
| `cname` | string | Event color, selected by the pipeline or the DFX Region ID. |
| `dur` | number | Interval duration in us, finite and non-negative. |
| `name` | string | Ordinary events use SCALAR, VECTOR, CUBE, MTE1, MTE2, MTE3, or FIXP. DFX events use `MarkStamp<regionId>` or `Region<baseRegionId>`. |
| `ph` | string | Always `X`, denoting a complete interval event. |
| `pid` | string | Source and Core track identifier, as described below; not an operating-system process ID. |
| `tid` | string | Pipeline track. Ordinary events use the same value as `name`. DFX events identify their associated pipeline. |
| `ts` | number | Interval start relative to the Replay time origin, in us, finite and non-negative. |

### Pipelines and tracks

`MarkStamp<regionId>` spans one Core cycle and uses the color of its pipeline. Paired stamps can produce a `Region<baseRegionId>` interval with a color selected by `baseRegionId % 12`.

| Pipeline | `cname` | Meaning |
|---|---|---|
| SCALAR | startup | Scalar pipeline busy interval. |
| VECTOR | rail_idle | Vector pipeline busy interval. |
| CUBE | rail_response | Cube pipeline busy interval. |
| MTE1 | thread_state_iowait | MTE1 transfer pipeline busy interval. |
| MTE2 | yellow | MTE2 transfer pipeline busy interval. |
| MTE3 | rail_animation | MTE3 transfer pipeline busy interval. |
| FIXP | thread_state_unknown | Fixpipe pipeline busy interval. |

For a single source fragment, `pid` is `group<group_id>.<core>`. When multiple source fragments are merged, it becomes:

```text
process<process_ordinal>.result<result_sequence>.device<device_id>.replay<replay_id>.group<group_id>.<core>
```

The process ordinal is the sorted source-directory index; result sequence, device ID, and replay ID distinguish collection sources. `core` is `cubecore`, `veccore0`, or `veccore1`. A track is identified by `(pid, tid)`.

`group_id` ranges from 0 to 5, for at most six sampled Groups. It is not a logical Block or physical Core ID. Even when the Kernel uses all Cores, at most six Groups are shown; track count cannot determine how many Cores the Kernel used. Block identifiers are not exported in events.

An event ends at its start time plus its duration; array order is not time order. Tracks can overlap, and merging replays does not create a shared continuous time axis. Only busy intervals with both endpoints are written; incomplete intervals are skipped. An empty array means there are no complete intervals. Summing `dur` does not directly give Kernel execution time.

## Communication (communication timeline)

`--replay-mode application --section Communication` exports AiCpu, CCU, and AIV communication and compute intervals to `CommunicationTrace.json`. The file uses the Trace Event format and reports calibrated timestamps in microseconds. Use the fusion tracks to compare compute, communication, and overlap on the same device.

### Top-level structure

The file contains a JSON array of track metadata and interval events. `process_name`, `process_sort_index`, `thread_name`, and `thread_sort_index` are metadata events with `ph` set to `M`. Interval events have `ph` set to `X`.

### Interval event fields

| Field | JSON type | Description |
|---|---|---|
| `name` | string | Interval name. See Pipelines and tracks for the names shown on each track. |
| `ph` | string | Always `X` for a complete interval event. |
| `pid` | integer | Identifies the device and track group within the trace. The `process_name` event with the same `pid` gives the group name. |
| `tid` | integer | Identifies a track within the group. The `thread_name` event with the same `(pid, tid)` gives the track name. |
| `ts` | number | Interval start time in microseconds. |
| `dur` | number | Interval duration in microseconds. The end time is `ts + dur`. |
| `args` | object | Attributes of a task, instruction, or fusion interval. Values in interval events are strings. |

### Pipelines and tracks

`<deviceId>` in a group name identifies the device. The trace viewer places events on tracks using `(pid, tid)`.

| Track group | Track | Intervals |
|---|---|---|
| `AiCpu-Compute-Npu<deviceId>` | `Stream<streamId>` or `Stream unresolved` | Kernel execution in AiCpu communication workloads. TaskLog supplies the interval endpoints. Each interval uses the kernel name when available and `AiCpu-Comp-Launch` otherwise. |
| `AiCpu-Communication-Npu<deviceId>` | `Plane <planeId>` or `Communication` when the plane is unavailable | `AiCpu-Comm-Task` shows an AiCpu communication task. The tool pairs TaskLog endpoints and matches the interval to an HCCL task record. |
| `Ccu-Compute-Npu<deviceId>` | `Stream<streamId>` or `Stream unresolved` | Cube, Vector, or fused compute intervals in CCU communication workloads. Each interval uses the kernel name when available and `Ccu-Comp-Launch` otherwise. |
| `Ccu-Communication-Npu<deviceId>` | `Communication` | `Wait` shows a wait instruction interval. `LoopGroup` shows a loop group interval. Both come from device CCU Mission records. |
| `AIV-Npu<deviceId>` | `Compute` | Kernel execution intervals bounded by device TaskLog events. Each interval uses the kernel name when available and `AIV-Comp-Launch` otherwise. |
| `AIV-Npu<deviceId>` | `block<blockId>-cube0` | The `cube time` interval shows the Cube side of a block. Its endpoints come from device BlockLog records. |
| `AIV-Npu<deviceId>` | `block<blockId>-vector0`, `block<blockId>-vector1` | Tracks for the captured logical Vector sub-blocks. `vector time` shows sub-block execution from device BlockLog records. Paired markers appear on the corresponding Vector track. |
| `Computation-Communication-Fusion-Npu<deviceId>` | `compute` | `Compute` spans from the earliest compute start to the latest compute end on the device. |
| `Computation-Communication-Fusion-Npu<deviceId>` | `communication` | `Communication` spans from the earliest communication start to the latest communication end on the device. |
| `Computation-Communication-Fusion-Npu<deviceId>` | `overlap` | `Overlap` shows the intersection of `Compute` and `Communication`. |

The `Stream<streamId>` compute track uses the stream ID for the compute task from Runtime TaskTrack. If the stream ID is unavailable, AiCpu and CCU compute intervals appear on `Stream unresolved`. In the two-device CCU example, `Ccu-Compute-Npu4` shows the `vector_add` kernel on `Stream61`. The `Communication` track under `Ccu-Communication-Npu4` shows `Wait` and `LoopGroup` with `StreamId=60`.

#### AIV markers

`Compute` appears first, followed by block tracks in ascending `blockId` order. Tracks within each block appear in `cube0`, `vector0`, `vector1` order. The block and sub-block numbers in the track names are logical identifiers. `BlockLog Core Id` and `Physical Core Id` show the Core IDs from the block record and marker, respectively.

The tool uses the marker's logical identifier and device timestamp to find a unique Vector block. It pairs markers within the same block and physical Core.

| Marker type | Interval name | Pairing rule |
|---|---|---|
| Predefined communication marker | Operation name, such as `INIT`, `COMMIT`, `WAIT`, `QUERY`, `FINALIZE`, or `BARRIER`. | Each operation uses a pair of `descId` values for its start and end. For example, `COMMIT` uses `0x1010` and `0x1011`, and `WAIT` uses `0x1020` and `0x1021`. Valid intervals contribute to the `Communication` interval on the fusion track. |
| Custom marker | Decimal `descId`, such as `65577`. | For a custom `descId` greater than `0xffff`, the tool pairs two markers with the same `descId` in timestamp order. The interval appears on the detailed track. |

Only intervals with usable endpoints are displayed. An interval with valid endpoints can still appear when some attributes are unavailable.

### Interval attributes

| Field | Applies to | Description |
|---|---|---|
| `StreamId`, `TaskId` | Task, block, and instruction intervals | Runtime stream ID and full task ID. For CCU communication, Runtime TaskTrack `CCU_LAUNCH` records are matched by device and task IDs. An unavailable stream ID appears as `N/A`. |
| `StartTime`, `EndTime` | Task, block, and instruction intervals | Interval start and end times in microseconds, on the same timeline as `ts` and `dur`. |
| `SqeType` | Kernel compute intervals | Execution type of the compute task. `AIC` denotes Cube compute, `AIV` denotes Vector compute, and `FUSION` denotes a fused task that includes AI Core compute. |
| `SqId`, `planeID`, `notifyID`, `stage`, `workFlowMode` | `AiCpu-Comm-Task` | Device submission queue ID, communication plane, notification ID, communication stage, and workflow mode from HCCL task details. |
| `itemId`, `cclTag`, `groupName`, `localRank`, `remoteRank`, `rankSize` | `AiCpu-Comm-Task` | HCCL task type, collective communication type, and communication group identifiers, followed by the reported local rank, remote rank, and group size. |
| `timeStamp`, `durationEstimated`, `srcAddr`, `dstAddr`, `dataSize` | `AiCpu-Comm-Task` | HCCL-reported timestamp, estimated duration, source and destination addresses, and data size in bytes. The measured interval duration is in `dur`. |
| `opType`, `dataType`, `linkType`, `transportType`, `rdmaType`, `role` | `AiCpu-Comm-Task` | Reduction operation, data type, link type, transport type, RDMA subtype, and task role. Some inapplicable enum fields show `N/A (reported 0)` when reported as zero. |
| `reserve`, `reserves` | `AiCpu-Comm-Task` | Raw hexadecimal values of reserved fields. |
| `LpInstrId`, `setckeBitInstrId`, `Notify Rank Id`, `Die Id` | `LoopGroup`, `Wait` | Loop group instruction ID, wait instruction ID, notifying rank, and Die ID. Wait records can determine `Notify Rank Id` from relative counters. An unavailable instruction ID or notifying rank appears as `N/A`. |
| `Data Size`, `Bandwidth (MB/s)`, `Reduce Op Type`, `Input Data Type`, `Output Data Type` | `LoopGroup` | Data size and reduction attributes from host GroupInfo. Bandwidth is bytes divided by the interval duration in microseconds. These attributes appear as `N/A` when GroupInfo is unavailable. |
| `Mask`, `Maximum Delay Channel`, `Maximum Channel Delay` | `Wait` | Host WaitSignalInfo supplies the mask and channel association. Channel delay also requires device channel statistics. An attribute appears as `N/A` when the required records are unavailable. |
| `BlockId`, `SubBlockId`, `CoreType`, `BlockLog Core Id` | AIV block and marker intervals | Block number, sub-block number, Core type, and Core ID from the device BlockLog. |
| `Start DescId`, `End DescId`, `Start PC`, `End PC`, `Physical Core Id` | AIV marker intervals | Attributes of the paired markers. Marker IDs and program counters are displayed in hexadecimal. |
| `deviceId`, `communicationMode`, `aggregation`, `intervalCount` | `Compute` and `Communication` on the fusion tracks | Device ID, communication mode, aggregation method, and number of intervals before aggregation. `Overlap` uses `envelopeIntersection` and records the compute and communication envelope durations in `computeEnvelopeUs` and `communicationEnvelopeUs`. |

An optional attribute appears as the string `N/A` when its data is missing, cannot be matched uniquely, or carries a protocol-defined invalid value. The trace preserves valid zeros, such as `0` for `Notify Rank Id`. A zero supplied as a placeholder can still appear as `0` when the protocol provides no validity flag.

### Output files

| File | Contents |
|---|---|
| `CommunicationTrace.json` | Trace Event timeline for AiCpu, CCU, and AIV. It contains compute, communication, and overlap intervals by device. |
| `app_communication_summary.jsonl` | One `DeviceCommunicationSummary` per device. Compute and communication durations are the lengths of their intervals on the fusion tracks. Overlap duration is the length of their intersection. An unavailable interval and any overlap that depends on it are reported as `NA`. |
| `HardwareInfo.jsonl` | Five hardware categories per observed device. Each device record includes `Device Id`, and the tool queries device values while resources are active. An unavailable value can retain zero or an empty string. |
| `device<id>/op-<encoded-name>/<launch_index>/summary.jsonl` | One `OpInfoSummary` per successful launch with a known name and device. The report keeps repeated launches. Long names use an `instance-<index>` directory, and the summary retains the original name. |

In multi-process reports, the tool writes `CommunicationTrace.json` and `app_communication_summary.jsonl` to the corresponding `pid-<pid>` directories.

Communication collection enables `PROF_OP_TIMESTAMP_MASK | PROF_TASK_TIME_MASK | PROF_TASK_TIME_L1_MASK | PROF_AICPU_TRACE_MASK | PROF_AICORE_METRICS_MASK` (`0x10000080e`). One basic PMU pass enables ALL_BLOCK and uses ten slots for 808, 1281, 0x422, 0x423, and six INVALID entries. This pass captures floating-point or Vector activity, GM reads and writes, total cycles, and task timing.

`OpInfoSummary` uses the formulas for operator information in the summary section. On 950, the tool matches records to launches by `deviceId/deviceEpoch/taskSn`. `Stream Id` gives the Runtime stream ID. If task identity is missing, the task ID is reused within a collection epoch, the epoch is uncertain, or corresponding data is absent, the affected metric is `NA` and `unavailable_reasons` gives the cause. `collection_status` describes collection session completeness. `communication_time`, `compute_communication_overlap_time`, and `compute_overhead_time` remain `NA` with reason `communication_intervals_not_parsed`.

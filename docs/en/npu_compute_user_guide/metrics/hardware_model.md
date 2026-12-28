# Hardware Model

First confirm the operator core type from `Op Type` in the [operator summary](../reports/basic_info/summary_jsonl.md#opinfosummary-fields), then select the corresponding pipeline and memory metrics. The `aic_` and `aiv_` prefixes identify AIC and AIV data.

## AI Core Architecture

Figure 1 shows the main units and paths related to performance metrics on Ascend 950PR and 950DT. Blue denotes storage, green denotes compute, and yellow denotes data movement. Gray solid arrows show data flow. Orange dotted arrows show instruction flow. One AIC and one AIV are shown. The actual execution-object count is given by `Block Dim` and `Mix Block Dim`.

![Figure 1. AI Core hardware architecture. GM and L2 are on the left. AIC and AIV obtain data through L1 and UB.](../figures/ai_core_architecture.svg)

**Figure 1. AI Core hardware architecture**

From left to right, MTE2 moves data from global memory (GM) into L1 or the Unified Buffer (UB). Along the return paths, Cube results can move to UB through Fixpipe, and AIV can move UB data to L1 through MTE3. Mixed operators can exchange data between the two sides through these on-chip paths.

## Compute and Pipeline

| Core type | Main execution units | Metrics to inspect first |
|---|---|---|
| AIC (Cube) | Cube performs matrix computation. Scalar handles scalar and control logic. MTE and Fixpipe move data and process results. | `aic_cube_ratio`, MTE pipeline ratios, and `aic_fixpipe_ratio` |
| AIV (Vector) | Vector performs vector computation. Scalar handles scalar and control logic. MTE moves data between main memory and on-chip storage. | `aiv_vec_ratio`, `aiv_scalar_ratio`, `aiv_mte2_ratio`, and `aiv_mte3_ratio` |
| Mixed operator | AIC and AIV execute the same Task together. | Inspect active cycles by core side and compare intervals in the [Task and Block timeline](../reports/timelines/aicore_occupancy.md). |

Other pipelines can work while one pipeline is active, so the sum of active-cycle ratios can exceed one. To determine where overlap occurs, inspect busy intervals from the same replay and sample group in [Pipeline](../metric_collection/sections.md#pipeline).

## Storage Hierarchy and Data Movement

### GM and L2 Cache

GM stores inputs, outputs, and data shared across cores. Logical GM traffic can differ from actual main-memory traffic. For example, an L2 hit can reuse data already in the cache. Use [L2Cache.csv](../reports/metric_files/l2_cache.md) for hit and miss counts and [Memory.csv](../reports/metric_files/memory.md) for main-memory reads and writes.

### AIC Data Path

Matrix inputs enter L1 through MTE2, then MTE1 moves them to L0A and L0B. Cube reads the two matrices and uses L0C for accumulated results. Fixpipe can move results to GM, L1, or UB.

![Figure 2. AIC data path. L1 feeds L0A and L0B through MTE1. Cube exchanges accumulated data with L0C. Fixpipe moves results out.](../figures/aic_data_path.svg)

**Figure 2. AIC data path**

| Path | Related pipeline | Report file | Representative metric |
|---|---|---|---|
| GM→L1 | MTE2 | [Memory.csv](../reports/metric_files/memory.md) | `GM_to_L1_datas(KB)` |
| L1→L0A | MTE1 | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0a_write_bw(GB/s)` |
| L1→L0B | MTE1 | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0b_write_bw(GB/s)` |
| L0A→Cube | Cube | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0a_read_bw(GB/s)` |
| L0B→Cube | Cube | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0b_read_bw(GB/s)` |
| Cube→L0C | Cube | [MemoryL0.csv](../reports/metric_files/memory_l0.md) | `aic_l0c_write_bw_cube(GB/s)` |
| L0C→L1 | Fixpipe | [Memory.csv](../reports/metric_files/memory.md) | `L0C_to_L1_datas(KB)` |
| L0C→GM | Fixpipe | [Memory.csv](../reports/metric_files/memory.md) | `L0C_to_GM_datas(KB)` |

To analyze data supply, inspect `aic_mte1_ratio` and `aic_cube_ratio` in [PipeUtilization.csv](../reports/metric_files/pipe_utilization.md), then compare L0A and L0B write and read bandwidth. The same input can be read multiple times, so read bandwidth can exceed write bandwidth.

### AIV Data Path

MTE2 moves data from GM to UB. Vector functions access UB through registers, Vector performs the computation, and results can be written back to UB before MTE3 moves them to GM or L1. Figure 3 also shows the L0C input path.

![Figure 3. AIV data path. UB connects GM, L0C, L1, and vector registers. Vector reads and writes data through registers.](../figures/aiv_data_path.svg)

**Figure 3. AIV data path**

| Path | Related pipeline | Report file | Representative metric |
|---|---|---|---|
| GM→UB | MTE2 | [Memory.csv](../reports/metric_files/memory.md) | `GM_to_UB_datas(KB)` |
| GM→UB | MTE2 | [PipeUtilization.csv](../reports/metric_files/pipe_utilization.md) | `aiv_mte2_active_bw(GB/s)` |
| UB→Vector | Vector | [MemoryUB.csv](../reports/metric_files/memory_ub.md) | `aiv_ub_read_bw_vector(GB/s)` |
| Vector→UB | Vector | [MemoryUB.csv](../reports/metric_files/memory_ub.md) | `aiv_ub_write_bw_vector(GB/s)` |
| UB→GM | MTE3 | [Memory.csv](../reports/metric_files/memory.md) | `UB_to_GM_datas(KB)`, currently fixed to `NA` |

The same GM-to-UB transfer is a read on the GM side and a write on the UB side. Confirm the path, direction, and time denominator before comparing bandwidth to avoid counting both ends of one path twice.

Some paths lack an independent traffic metric. The current version lacks the instrumentation needed to count UB-to-GM data volume. `aiv_mte3_ratio` shows MTE3 activity, but the ratio alone cannot estimate transferred bytes.

## SIMD and SIMT

Vector functions can execute through SIMD or SIMT. [ArithmeticUtilization](../metric_collection/sections.md#arithmeticutilization) provides issue metrics for both VF types. In SIMT, threads execute in Warps and only some threads can be active in one Warp instruction. [SourceCounter](../metric_collection/sections.md#sourcecounter) reports Warp execution and active-thread execution counts by address. Use [Occupancy](../metric_collection/sections.md#occupancy) to inspect Warp intervals.

[User Guide Index](../README.md) · Next: [Common Metric Definitions](metrics_guide.md)

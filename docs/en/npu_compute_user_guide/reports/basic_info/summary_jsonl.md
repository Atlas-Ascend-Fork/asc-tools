# summary.jsonl

<a name="summary-section-summaries-and-operator-information"></a>

<!-- Documentation maintenance. Preserve data scopes, formulas, units, thresholds, and missing-value semantics when shortening the summary, performance hints, and Roofline sections. Keep anchors referenced by the main guide and tool documentation. Check field definitions and links and run `git diff --check` before submitting changes. -->

`summary.jsonl` records performance summaries and operator information, with one JSON object per line. Both modes use `OpInfoSummary` to report the basic metrics for one Kernel invocation.

| Mode | Contents of each summary |
|---|---|
| `kernel` mode | Contains summaries for applicable selected Sections, performance hints (`PerformanceHints`), and an operator overview (`OpInfoSummary`). Selecting `Roofline` adds a `Roofline` record. Selecting `OverheadStat` adds an `OpOverhead` record. If no hint triggers, `hints` is an empty array. |
| `application` mode | Produces one summary for each successful Kernel invocation with a known name and device. Each summary contains a single `OpInfoSummary` record with basic metrics, invocation identifiers, collection status, and reasons for unavailable fields. |

For file locations and directory names, see [Result Directory Structure](../../introduction.md#result-directory-structure).

<a name="kernel-replay-summary"></a>

## Summary in kernel mode

Section summaries and the `Roofline` and `OpOverhead` records appear in alphabetical order by Section name, with at most one record per category. `PerformanceHints` and `OpInfoSummary` follow in that order.

See [Relationship between Block and Task metrics](../../metrics/metrics_guide.md#relationship-between-block-and-task-metrics) for metric aggregation.

### PerformanceHints

`category` is `PerformanceHints`, and `hints` is an array of single-line strings for the hints that triggered. Historical reports may omit this record. Rules use raw ratios (`0.50` means 50%). Capacity uses `1 KB = 1024 B`.

| Hint | Core types | Section and fields | Trigger and suggested checks |
|---|---|---|---|
| PH01 | AIV | `PipeUtilization` field `aiv_vec_ratio` and the complete AIV pipeline set | `aiv_vec_ratio > 0.50` and equal to the set maximum. Check Vector instruction sequences, redundant calculations, conversions, and reductions. |
| PH02 | AIC, AIV | `PipeUtilization` fields `aic_scalar_ratio` and `aiv_scalar_ratio` | The corresponding value is `> 0.30`. Check address calculations inside loops, parameter reconstruction, branches, and invariants that can be moved outside the loop. |
| PH03 | AIC, AIV | `PipeUtilization` fields `aic_mte2_ratio` and `aiv_mte2_ratio` and their corresponding complete pipeline sets | The corresponding value is `> 0.50` and equals the maximum for that core type. Check input transfer paths, transfer granularity, and data reuse. |
| PH04 | AIV | `Memory` fields `GM_to_UB_datas(KB)` and `aiv_mte2_instructions` | The instruction count is `> 0` and the summary data volume per instruction is `< 16 KB/instruction`. Check whether adjacent transfers can be merged and whether accesses are contiguous. |
| PH05 | AIC, AIV | `PipeUtilization` fields `aic_icache_miss_rate` and `aiv_icache_miss_rate` | The corresponding value is `> 0.15`. Check code size, loop unrolling, and template branches. |
| PH06 | AIC, AIV | `PipeUtilization` Block execution durations within the same Task | Compute `I = (max(t_i) - min(t_i)) / max(t_i)` for each group by core type and sub-block role. For each core type, use the highest value from the valid groups. `I >= 0.10` triggers an uneven-duration hint. Check task partitioning, tail Block assignment, and workload per core. |

The AIV comparison set is `aiv_vec_ratio`, `aiv_scalar_ratio`, `aiv_mte2_ratio`, and `aiv_mte3_ratio`. The AIC set is `aic_cube_ratio`, `aic_scalar_ratio`, `aic_mte1_ratio`, `aic_mte2_ratio`, `aic_mte3_ratio`, and `aic_fixpipe_ratio`. All set members must be valid; ties satisfy the maximum condition.

PH01–PH05 use unrounded Task summary values. PH06 uses Block durations, corresponding to `aic_time(us)` or `aiv_time(us)`. After deduplication by `(blockId, subBlockId, coreType)`, each group needs at least two positive, finite durations and a valid frequency. Frequency is constant within a group, so the rule evaluates the equivalent ratio using unrounded cycle counts.

The tool skips the affected rule and core type when required data is missing or invalid. Each rule produces at most one hint per applicable core type. Hints are ordered by hint ID, with AIC before AIV for the same ID.

In the following record, `aiv_mte2_ratio` is the highest ratio in the AIV pipeline set.

```json
{"category":"PerformanceHints","hints":["[PH03][AIV] aiv_mte2_ratio（MTE2 流水占比）为 82%，超过 50% 且占比最高；建议检查搬入链路、搬运粒度和数据复用。"]}
```

### Section summary records

Each applicable Section has one Task-level summary record, with `category` set to the Section name. Field names and units match the corresponding CSV, excluding `block_id` and `sub_block_id`. AIC and AIV metrics are calculated separately. Unavailable fields contain `"NA"`. Counts are integers, and other finite values have six decimal places.

CSV and JSONL report hit rates, miss rates, and bandwidth usage rates as dimensionless ratios with no unit suffix.

### Roofline

The `Roofline` record has `category` set to `Roofline`. Each data point sums the operations for one compute type and bit width across the Kernel. The record includes data points for combinations with a positive operation count.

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
| `q` | B | Logical GM bytes read and written by the entire Kernel. The tool adds the bytes from data transfer instructions and, for SIMT global memory reads and writes, multiplies the active thread execution counts by the corresponding data size in bytes. |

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

### OpOverhead

Kernel launch overhead is the time from when STARS starts scheduling a task until the AI Core starts executing the kernel. The tool uses the start of the first MTE2 or VF SIMT instruction as the start of kernel execution.

With `OverheadStat` enabled, the tool writes one `OpOverhead` record to `summary.jsonl` for each selected kernel invocation. All four timestamps come from the same instrumented replay.

| Field | Meaning |
| :--- | :--- |
| `Task Start(ns)` | The time when STARS starts scheduling the task. This is the reference point and has a value of 0. |
| `Block Start(ns)` | Time from the start of scheduling until the AI Core for the selected block begins initialization. |
| `Kernel Start(ns)` | Time from the start of scheduling until the selected subcore fetches its first instruction. |
| `MTE2/VF_SIMT Start(ns)` | Time from the start of scheduling until the same subcore starts executing its first MTE2 or VF SIMT instruction. This value is the kernel launch overhead. |

The tool selects the earliest valid block initialization time, breaking ties by instruction fetch time and then by target instruction execution time. It converts each offset from the start of scheduling to nanoseconds using the device system counter frequency and rounds to the nearest integer.

If the task start is unknown, all four fields are `"NA"`. If the counter frequency is unavailable, only the reference point is retained. Without a complete match, the tool retains the task start and earliest valid block start when available and writes `"NA"` for the other fields. Measurements are inaccurate for SIMT-only kernels.

```json
{"category":"OpOverhead","Task Start(ns)":0,"Block Start(ns)":15,"Kernel Start(ns)":25,"MTE2/VF_SIMT Start(ns)":55}
```

In this example, the kernel launch overhead is 55 ns.

## OpInfoSummary fields

The fields below apply to both modes. Unavailable fields contain the string `"NA"`. FP16 theoretical TFLOPS values have two decimal places. Other derived floating-point values have six.

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always OpInfoSummary. |
| `Op Name` | string/NA | Readable name of the Kernel covered by this summary. Unavailable when the Kernel name is missing from the metadata. |
| `Op Type` | string/NA | Operator type, derived first from the ratio in the Kernel metadata, then from a type query or Task PMU. `cube` means AIC only, `vector` means AIV only, and `mix` means both AIC and AIV. Unavailable when no Kernel type metadata or Task PMU type can be recognized. |
| `Task Duration(us)` | number/NA | Execution duration of the Task associated with the Kernel, in microseconds. Unavailable when the Task Log has no valid time interval. |
| `Block Dim` | integer/NA | Number of logical cores launched for the Task. It is the AIC count for `cube`, the AIV count for `vector`, and the primary AIC count for `mix`. Unavailable when the Block Dim metadata is missing. |
| `Mix Block Dim` | integer/NA | Secondary logical Block count for a mixed operator. The AIV ratios in `{1,1}` and `{1,2}` give the logical Vector count as one or two times Block Dim, respectively. Unavailable for other ratios or when the ratio or dimension is missing, the dimension is zero, or the multiplication overflows. |
| `Device Id` | integer/NA | Logical ID of the device on which the Kernel runs. Unavailable when device metadata is missing. |
| `Pid` | integer | Target process ID. |
| `Current Freq` | number/NA | Effective core frequency used for calculations, in MHz. Uses the actual current frequency when valid and falls back to the rated frequency. Unavailable when both are invalid or when the effective AIC and AIV frequencies of a mixed Kernel differ. Each core type's metrics still use its own effective frequency. |
| `Rated Freq` | number/NA | Rated core frequency from the hardware information, used for comparison with the current frequency. Unavailable when the rated frequency is missing or when the AIC and AIV rated frequencies of a mixed Kernel differ. |
| `aic_flops_theoretical` | number/NA | Theoretical Cube FP16 throughput in TFLOPS, calculated as hardware Cube core count × 8192 × effective frequency (MHz) / 10^6. Reported to two decimal places and independent of the logical Block count and selected Sections. Unavailable when the hardware core count or effective frequency is missing. |
| `aiv_flops_theoretical` | number/NA | Theoretical Vector FP16 throughput in TFLOPS, calculated as hardware Vector core count × 256 × effective frequency (MHz) / 10^6. Reported to two decimal places and independent of the logical Block count and selected Sections. Unavailable when the hardware core count or effective frequency is missing. |
| `aic_flops` | number/NA | Estimated Cube FP16 throughput using AIC counters for the current Task. The formula is `aic_total_cycles × aic_cube_fp_ratio × 8192 / (TaskDuration(us) × 10^6)`. Reported to six decimal places. Unavailable when AIC does not apply, required Task PMU data is missing, Task duration is invalid, or an input is negative or non-finite. |
| `aiv_flops` | number/NA | Estimated Vector FP16 throughput using AIV counters for the current Task. The formula is `aiv_total_cycles × aiv_vec_ratio × 256 / (TaskDuration(us) × 10^6)`. Reported to six decimal places. Unavailable when AIV does not apply, required Task PMU data is missing, Task duration is invalid, or an input is negative or non-finite. |
| `aicore_parallel_utilization` | number/NA | Ratio of the average logical execution object duration to Task duration. Calculated as the sum of Block execution times / (logical object count × Task duration). For `mix`, count AIC and AIV objects separately for a total of Block Dim + Mix Block Dim. Unavailable when the Task duration, expected count from metadata, complete Block execution records, or effective frequency is missing or invalid. |
| `aicore_parallel_balance` | number/NA | Mean execution time across all logical objects divided by their maximum execution time. For `mix`, include AIC and AIV durations as separate entries when calculating the mean and maximum. The formula uses Block execution times. Unavailable when complete Block execution records, the expected count, or effective frequency are missing or invalid, or when the maximum execution time is zero or negative. |
| `aicore_gm_bw_theoretical(GB/s)` | integer/NA | The theoretical bandwidth used to calculate GM bandwidth utilization is 1600 GB/s. In `kernel` mode, this field contains `"NA"` if `Memory` was not selected. |
| `aicore_gm_read_bw(GB/s)` | number/NA | Sum of valid AIC and AIV main-memory read bandwidths, or `"NA"` if neither is available. |
| `aicore_gm_write_bw(GB/s)` | number/NA | Sum of valid AIC and AIV main-memory write bandwidths, or `"NA"` if neither is available. |
| `aicore_gm_bw_usage_rate` | number/NA | (Summary read bandwidth + summary write bandwidth) / 1600. NA if either is missing. |

In `kernel` mode, GM read and write bandwidths come from the `Memory` summary. In `application` mode, they use the data available for the invocation. In that mode, `Current Freq` and `Rated Freq` are both `"NA"` when Task-level performance counts are missing for any participating core type.

Parallel metrics require the complete set of logical execution objects. Each object's execution time is its total cycles divided by the effective frequency for its core type. When all execution times are zero, utilization is 0 and balance is `"NA"`. With the full set of execution times, balance can still be calculated when Task duration is unavailable.

Throughput uses FP16 and is expressed in TFLOPS. The per-cycle factors are 8192 for AIC and 256 for AIV. The estimates use the current Task's cycle count and ratio for each core type. If the required Task data is missing, the value is `"NA"`. Theoretical throughput uses hardware core counts, which are independent of the logical counts used for the launch. At 1650 MHz, 36 Cube cores give 486.60 TFLOPS and 72 Vector cores give 30.41 TFLOPS.

Each side uses an explicit frequency override when available, then the valid Current frequency, then the valid Rated frequency. If none is available, the corresponding metrics are `"NA"`. Ratios `{1,0}` and `{0,1}` identify cube and vector, respectively. Ratios `{1,1}` and `{1,2}` identify mix. Mix Block Dim is AIV ratio times launch Block Dim, representing the logical Vector count.

<a name="application-replay-per-kernel-summary"></a><a name="per-kernel-basic-summary"></a>

## Per-Kernel summary

In `application` mode, `OpInfoSummary` includes the following additional fields.

| Field | JSON type | Meaning |
|---|---|---|
| `result_unit_id` | string | Result identifier for this invocation. |
| `kernel_instance_id` | string | Kernel instance identifier within the process. |
| `device_epoch` | integer | Device collection epoch number. |
| `launch_index` | integer | Invocation index for the same Kernel name on the same device within a process, starting at `0`. |
| `Task Id` | integer or `"NA"` | Task ID for this invocation. |
| `Stream Id` | integer or `"NA"` | Stream ID provided by the Runtime for this invocation. |
| `communication_time`, `compute_communication_overlap_time`, `compute_overhead_time` | string | Per-Kernel durations for communication, compute and communication overlap, and compute overhead. All three currently contain `"NA"`. |
| `communication_semantics` | string | Currently always `"api_call"`. |
| `collection_status` | string | Collection session status, either `"complete"` or `"partial"`. |
| `unavailable_reasons` | object | Maps unavailable field names to reason strings. |

The tool associates performance records with Kernel invocations by device ID, device collection epoch, and task ID. If the task ID is missing or reused within the same epoch on the same device, the epoch is uncertain, or matching data is missing, the affected metrics contain `"NA"`. See `unavailable_reasons` for the cause.

The reason for all three unavailable per-Kernel communication-related durations is `communication_intervals_not_parsed`. For compute, communication, and overlap durations by device, see the [device communication summary](../communication_summary/app_communication_summary.md).

[Back to the performance data index](../reports.md).

# PipeUtilization.csv

`PipeUtilization.csv` records pipeline active time, active-cycle ratios, active bandwidth, and instruction cache miss rates. Active bandwidth uses the active time of the corresponding pipeline as its denominator. Some bandwidth fields depend on `Memory` or `MemoryUB` data and contain `NA` when the required data is unavailable.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `PipeUtilization` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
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
| `aic_mte3_active_bw(GB/s)` | Bandwidth for writing L1 data during MTE3 activity, in GB/s. The calculation subtracts writes from other paths from the L1 write count. |
| `aic_fixpipe_time(us)` | Active time of the Fixpipe pipeline on the AI Cube Core, in us. |
| `aic_fixpipe_ratio` | Fixpipe active cycles as a fraction of total AI Cube Core cycles. |
| `aic_fixpipe_active_bw(GB/s)` | Bandwidth for Fixpipe transfers during Fixpipe activity, in GB/s. |
| `aic_icache_miss_rate` | Instruction-cache misses divided by total accesses for the AI Cube Core. |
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
| `aiv_icache_miss_rate` | Instruction-cache misses divided by total accesses for the AI Vector Core. |

## Data Interpretation

Pipelines can operate concurrently. For example, Vector and MTE2 ratios of 0.7 and 0.6 on the same AIV indicate overlap. Use the same-round timeline in [Pipeline](../timelines/pipe_trace.md) to locate the overlap.

If a path transfers 1 MiB in 10 us of active time over a 20 us observation interval, active-time bandwidth is twice the bandwidth calculated from the total interval. Confirm that the path and data volume are the same before comparing bandwidths. Collect both Memory and MemoryUB according to the [data dependencies](../../metric_collection/sets_and_sections.md#data-dependencies) when active bandwidth is required.

[Back to the performance data index](../reports.md).

# MemoryL0.csv

`MemoryL0.csv` records AIC L0 read and write bandwidth.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `MemoryL0` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
| `aic_l0a_read_bw(GB/s)` | Average bandwidth for transferring data from L0A to Cube, in GB/s. |
| `aic_l0a_write_bw(GB/s)` | Average bandwidth for transferring data from L1 to L0A, in GB/s. |
| `aic_l0b_read_bw(GB/s)` | Average bandwidth for transferring data from L0B to Cube, in GB/s. |
| `aic_l0b_write_bw(GB/s)` | Average bandwidth for transferring data from L1 to L0B, in GB/s. |
| `aic_l0c_read_bw_cube(GB/s)` | Average bandwidth for Cube reading data from L0C, in GB/s. |
| `aic_l0c_write_bw_cube(GB/s)` | Average bandwidth for Cube writing data into L0C, in GB/s. |

## Data Interpretation

For L0A, the write direction transfers data from L1 into L0A and the read direction transfers data from L0A to Cube. The same input may be read multiple times, so read and write bandwidths can differ.

When the two input bandwidths differ substantially, check matrix dimensions and data reuse. Then compare MTE1 and Cube active cycles in [PipeUtilization](../metric_files/pipe_utilization.md) with Cube wait cycles in [ResourceConflictRatio](../metric_files/resource_conflict_ratio.md) to identify supply stalls.

[Back to the performance data index](../reports.md).

# ResourceConflictRatio.csv

`ResourceConflictRatio.csv` records wait-cycle ratios for compute and transfer units and the fraction of Vector cycles with resource conflicts.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `ResourceConflictRatio` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
| `aic_cube_wait_ratio` | Cube wait cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte1_wait_ratio` | MTE1 wait cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte2_wait_ratio` | MTE2 wait cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte3_wait_ratio` | MTE3 wait cycles as a fraction of total AI Cube Core cycles. |
| `aiv_vec_stu_cflt_ratio` | Vector STU conflict cycles as a fraction of total AI Vector Core cycles. |
| `aiv_vec_ldu_cflt_ratio` | Vector LDU conflict cycles as a fraction of total AI Vector Core cycles. |
| `aiv_vec_sfu_cflt_ratio` | Vector SFU conflict cycles as a fraction of total AI Vector Core cycles. Includes the sum of four SFU conflict counters. |
| `aiv_vec_wait_ratio` | Vector wait cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte2_wait_ratio` | MTE2 wait cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte3_wait_ratio` | MTE3 wait cycles as a fraction of total AI Vector Core cycles. |

## Data Interpretation

Compare `aiv_vec_wait_ratio` with the Vector active ratio for the same object in [PipeUtilization](../metric_files/pipe_utilization.md). If the wait ratio is high, inspect the LDU, STU, and SFU components separately. Events may cover the same cycle, so adding them directly can double-count cycles.

Use [SourceCounter](../database/summary_db.md#sourcecounter) and the original instruction address to identify the instruction where conflicts concentrate. SourceCounter records conflicts by instruction, while this report records ratios by cycle.

[Back to the performance data index](../reports.md).

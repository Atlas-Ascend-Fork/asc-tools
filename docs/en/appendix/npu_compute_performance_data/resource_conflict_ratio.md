# ResourceConflictRatio (Resource conflict and wait ratios)

`ResourceConflictRatio.csv` records wait-cycle ratios for compute and transfer units and the fraction of Vector cycles with resource conflicts.

See [Common Section CSV Fields](common.md#common-section-csv-fields) for shared fields and missing values.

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

[Back to the performance data index](npu_compute_performance_data.md).

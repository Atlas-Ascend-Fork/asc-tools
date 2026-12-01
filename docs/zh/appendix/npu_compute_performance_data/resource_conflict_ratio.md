# ResourceConflictRatio（资源冲突和等待占比）

`ResourceConflictRatio.csv`记录计算和搬运单元的等待周期占比及Vector资源冲突周期占比。

公共字段和缺失值说明见[Section CSV公共字段](common.md#section-csv公共字段)。

| 字段名 | 字段解释 |
|---|---|
| `aic_cube_wait_ratio` | AIC Cube等待周期占AIC总周期的比值。 |
| `aic_mte1_wait_ratio` | AIC MTE1等待周期占AIC总周期的比值。 |
| `aic_mte2_wait_ratio` | AIC MTE2等待周期占AIC总周期的比值。 |
| `aic_mte3_wait_ratio` | AIC MTE3等待周期占AIC总周期的比值。 |
| `aiv_vec_stu_cflt_ratio` | AIV Vector STU冲突周期占AIV总周期的比值。 |
| `aiv_vec_ldu_cflt_ratio` | AIV Vector LDU冲突周期占AIV总周期的比值。 |
| `aiv_vec_sfu_cflt_ratio` | AIV Vector SFU冲突周期占AIV总周期的比值。冲突周期取四类SFU冲突计数之和。 |
| `aiv_vec_wait_ratio` | AIV Vector等待周期占AIV总周期的比值。 |
| `aiv_mte2_wait_ratio` | AIV MTE2等待周期占AIV总周期的比值。 |
| `aiv_mte3_wait_ratio` | AIV MTE3等待周期占AIV总周期的比值。 |

[返回性能数据索引](npu_compute_performance_data.md)。

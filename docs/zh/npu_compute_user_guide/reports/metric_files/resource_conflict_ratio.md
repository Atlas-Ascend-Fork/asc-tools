# ResourceConflictRatio.csv

`ResourceConflictRatio.csv`记录计算和搬运单元的等待周期占比及Vector资源冲突周期占比。

采集[ResourceConflictRatio](../../metric_collection/sections.md#resourceconflictratio)时，每个逻辑执行对象对应一行。Task级指标见[Section汇总记录](../basic_info/summary_jsonl.md#section汇总记录)。公共字段和缺失值说明见[Section CSV公共字段](../../metrics/metrics_guide.md#section-csv公共字段)。

## 指标说明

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

## 数据解读

将`aiv_vec_wait_ratio`与同一对象的[Vector活跃占比](../metric_files/pipe_utilization.md)对照。若等待占比较高，再看LDU、STU和SFU分项，分别检查加载、存储和特殊函数相关指令。各事件可能覆盖同一周期，直接相加会重复计数。

若要确认冲突集中在哪条访存指令上，可结合[SourceCounter](../database/summary_db.md#sourcecounter)的UB Bank冲突和原始指令地址。该表按指令记录冲突值，本页的比值按周期统计。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

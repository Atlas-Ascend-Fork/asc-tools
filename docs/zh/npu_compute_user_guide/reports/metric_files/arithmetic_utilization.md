# ArithmeticUtilization.csv

`ArithmeticUtilization.csv`记录Cube和Vector指令的活跃周期占比及Cube指令数。

采集[ArithmeticUtilization](../../metric_collection/sections.md#arithmeticutilization)时，每个逻辑执行对象对应一行。Task级指标见[Section汇总记录](../basic_info/summary_jsonl.md#section汇总记录)。公共字段和缺失值说明见[Section CSV公共字段](../../metrics/metrics_guide.md#section-csv公共字段)。

## 指标说明

| 字段名 | 字段解释 |
|---|---|
| `aic_cube_ratio` | AIC Cube活跃周期占AIC总周期的比值。 |
| `aic_cube_fp_ratio` | AIC Cube浮点指令活跃周期占AIC总周期的比值。 |
| `aic_cube_int_ratio` | AIC Cube整数指令活跃周期占AIC总周期的比值。 |
| `aic_cube_total_instr_number` | AIC Cube执行的总指令条数。 |
| `aic_cube_fp_instr_number` | AIC Cube执行的浮点指令条数。 |
| `aic_cube_int_instr_number` | AIC Cube执行的整数指令条数。 |
| `aiv_vec_ratio` | AIV Vector活跃周期占AIV总周期的比值。 |
| `aiv_simd_vf_ratio` | AIV SIMD VF指令发射周期占AIV总周期的比值。 |
| `aiv_vec_sfu_ratio` | AIV Vector SFU指令活跃周期占AIV总周期的比值。 |
| `aiv_simt_vf_ratio` | AIV SIMT VF指令发射周期占AIV总周期的比值。 |
| `aiv_simd_vf_time` | AIV SIMD VF指令发射总时长，单位为us。 |
| `aiv_simd_vf_ipc` | SIMD指令发射数除以SIMD VF指令发射周期数。 |
| `aiv_simt_vf_time` | AIV SIMT VF指令发射总时长，单位为us。 |
| `aiv_simt_vf_ipc` | SIMT EXU、DVG和DCU指令发射数之和除以4，再除以SIMT VF指令发射周期数。 |

## 数据解读

先按核侧查看`aic_cube_ratio`或`aiv_vec_ratio`。例如，Cube浮点指令数较少但活跃周期占比较高时，可以继续检查单条指令的工作量。指令条数和浮点运算量的换算取决于指令类型和计算规模，按位宽查看计算量请参见[Roofline](../basic_info/summary_jsonl.md#roofline)。

对于SIMT VF，可将`aiv_simt_vf_time`与`aiv_simt_vf_ipc`一起看。前者描述发射持续时间，后者描述发射期间的平均发射情况。需要定位等待频繁的指令地址时，进一步采集[PmSampling](../database/summary_db.md#pcsampling)。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

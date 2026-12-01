# PipeUtilization（计算和搬运单元耗时占比）

`PipeUtilization.csv`记录流水活跃时间、周期占比、活跃带宽及指令缓存未命中率。活跃带宽以对应流水的活跃时间为分母。部分带宽依赖`Memory`或`MemoryUB`数据，缺少对应数据时记为`NA`。

公共字段和缺失值说明见[Section CSV公共字段](common.md#section-csv公共字段)。

| 字段名 | 字段解释 |
|---|---|
| `aic_cube_time(us)` | Cube流水的活跃时间，单位为us。 |
| `aic_cube_ratio` | Cube活跃周期占AIC总周期的比值。 |
| `aic_scalar_time(us)` | AIC Scalar流水的活跃时间，单位为us。 |
| `aic_scalar_ratio` | AIC Scalar活跃周期占总周期的比值。 |
| `aic_mte1_time(us)` | AIC MTE1流水的活跃时间，单位为us。 |
| `aic_mte1_ratio` | AIC MTE1活跃周期占总周期的比值。 |
| `aic_mte1_active_bw(GB/s)` | AIC MTE1活跃期间的L1读取带宽，单位为GB/s。 |
| `aic_mte2_time(us)` | AIC MTE2流水的活跃时间，单位为us。 |
| `aic_mte2_ratio` | AIC MTE2活跃周期占总周期的比值。 |
| `aic_mte2_active_bw(GB/s)` | AIC MTE2活跃期间的主存读取带宽，单位为GB/s。 |
| `aic_mte3_time(us)` | AIC MTE3流水的活跃时间，单位为us。 |
| `aic_mte3_ratio` | AIC MTE3活跃周期占总周期的比值。 |
| `aic_mte3_active_bw(GB/s)` | 代表AIC MTE3活跃期间写入L1的相关带宽，使用扣除其他通路后的L1写入计数计算，单位为GB/s。 |
| `aic_fixpipe_time(us)` | AIC Fixpipe流水的活跃时间，单位为us。 |
| `aic_fixpipe_ratio` | AIC Fixpipe活跃周期占总周期的比值。 |
| `aic_fixpipe_active_bw(GB/s)` | AIC Fixpipe活跃期间的相关数据带宽，单位为GB/s。 |
| `aic_icache_miss_rate` | AIC指令缓存未命中次数与访问总次数的比值。 |
| `aiv_vec_time(us)` | Vector流水的活跃时间，单位为us。 |
| `aiv_vec_ratio` | Vector活跃周期占AIV总周期的比值。 |
| `aiv_scalar_time(us)` | AIV Scalar流水的活跃时间，单位为us。 |
| `aiv_scalar_ratio` | AIV Scalar活跃周期占总周期的比值。 |
| `aiv_mte2_time(us)` | AIV MTE2流水的活跃时间，单位为us。 |
| `aiv_mte2_ratio` | AIV MTE2活跃周期占总周期的比值。 |
| `aiv_mte2_active_bw(GB/s)` | AIV MTE2活跃期间的GM到UB相关带宽，单位为GB/s。 |
| `aiv_mte3_time(us)` | AIV MTE3流水的活跃时间，单位为us。 |
| `aiv_mte3_ratio` | AIV MTE3活跃周期占总周期的比值。 |
| `aiv_mte3_active_bw(GB/s)` | AIV MTE3活跃期间的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_icache_miss_rate` | AIV指令缓存未命中次数与访问总次数的比值。 |

[返回性能数据索引](npu_compute_performance_data.md)。

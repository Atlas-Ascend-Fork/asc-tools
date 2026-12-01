# MemoryUB（UB读写带宽）

`MemoryUB.csv`记录AIV的UB读写带宽。

公共字段和缺失值说明见[Section CSV公共字段](common.md#section-csv公共字段)。

| 字段名 | 字段解释 |
|---|---|
| `aiv_ub_read_bw_vector(GB/s)` | UB到Vector方向的数据读取带宽，单位为GB/s。 |
| `aiv_ub_write_bw_vector(GB/s)` | Vector到UB方向的数据写入带宽，单位为GB/s。 |
| `aiv_ub_read_bw_gm(GB/s)` | 从UB读取数据并搬往GM的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_ub_write_bw_gm(GB/s)` | 代表GM向UB写入数据的平均带宽，单位为GB/s。 |

[返回性能数据索引](npu_compute_performance_data.md)。

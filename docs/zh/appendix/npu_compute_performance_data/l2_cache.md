# L2Cache（L2 Cache访问计数和命中率）

<!-- 文档维护说明。按CSV列顺序逐项列出L2 Cache专属字段，公共字段的定义统一维护在公共说明中。 -->

`L2Cache.csv`按Core和读写方向分别记录L2 Cache访问计数及命中率。

公共字段和缺失值说明见[Section CSV公共字段](common.md#section-csv公共字段)。

| 字段名 | 字段解释 |
|---|---|
| `aic_read_close_hit` | AIC访问近端L2 Cache时的读命中次数。 |
| `aic_read_close_miss` | AIC访问近端L2 Cache时的读未命中次数。 |
| `aic_read_close_victim` | AIC访问近端L2 Cache时的读驱逐次数。 |
| `aic_read_far_hit` | AIC访问远端L2 Cache时的读命中次数。 |
| `aic_read_far_miss` | AIC访问远端L2 Cache时的读未命中次数。 |
| `aic_read_far_victim` | AIC访问远端L2 Cache时的读驱逐次数。 |
| `aic_read_hit_rate(%)` | AIC的L2 Cache读命中率，以百分比表示。 |
| `aic_write_close_hit` | AIC访问近端L2 Cache时的写命中次数。 |
| `aic_write_close_miss` | AIC访问近端L2 Cache时的写未命中次数。 |
| `aic_write_close_victim` | AIC访问近端L2 Cache时的写驱逐次数。 |
| `aic_write_far_hit` | AIC访问远端L2 Cache时的写命中次数。 |
| `aic_write_far_miss` | AIC访问远端L2 Cache时的写未命中次数。 |
| `aic_write_far_victim` | AIC访问远端L2 Cache时的写驱逐次数。 |
| `aic_write_hit_rate(%)` | AIC的L2 Cache写命中率，以百分比表示。 |
| `aiv_read_close_hit` | AIV访问近端L2 Cache时的读命中次数。 |
| `aiv_read_close_miss` | AIV访问近端L2 Cache时的读未命中次数。 |
| `aiv_read_close_victim` | AIV访问近端L2 Cache时的读驱逐次数。 |
| `aiv_read_far_hit` | AIV访问远端L2 Cache时的读命中次数。 |
| `aiv_read_far_miss` | AIV访问远端L2 Cache时的读未命中次数。 |
| `aiv_read_far_victim` | AIV访问远端L2 Cache时的读驱逐次数。 |
| `aiv_read_hit_rate(%)` | AIV的L2 Cache读命中率，以百分比表示。 |
| `aiv_write_close_hit` | AIV访问近端L2 Cache时的写命中次数。 |
| `aiv_write_close_miss` | AIV访问近端L2 Cache时的写未命中次数。 |
| `aiv_write_close_victim` | AIV访问近端L2 Cache时的写驱逐次数。 |
| `aiv_write_far_hit` | AIV访问远端L2 Cache时的写命中次数。 |
| `aiv_write_far_miss` | AIV访问远端L2 Cache时的写未命中次数。 |
| `aiv_write_far_victim` | AIV访问远端L2 Cache时的写驱逐次数。 |
| `aiv_write_hit_rate(%)` | AIV的L2 Cache写命中率，以百分比表示。 |

每项命中率按对应Core和读写方向分别计算，等于`100 × 近端与远端的命中次数之和 / 近端与远端的命中、未命中和驱逐次数之和`。所需计数缺失或指标不适用于当前Core时记为`NA`。计数齐全且分母为零时记为`0`。

[返回性能数据索引](npu_compute_performance_data.md)。

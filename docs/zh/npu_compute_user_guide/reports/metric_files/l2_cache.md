# L2Cache.csv

<!-- 文档维护说明。按CSV列顺序逐项列出L2 Cache专属字段，公共字段的定义统一维护在指标与统计口径中。 -->

`L2Cache.csv`按Core和读写方向分别记录L2 Cache访问计数及命中率。

采集[L2Cache](../../metric_collection/sections.md#l2cache)时，每个逻辑执行对象对应一行。Task级指标见[Section汇总记录](../basic_info/summary_jsonl.md#section汇总记录)。公共字段和缺失值说明见[Section CSV公共字段](../../metrics/metrics_guide.md#section-csv公共字段)。

## 指标说明

| 字段名 | 字段解释 |
|---|---|
| `aic_read_close_hit` | AIC访问近端L2 Cache时的读命中次数。 |
| `aic_read_close_miss` | AIC访问近端L2 Cache时的读未命中次数。 |
| `aic_read_close_victim` | AIC访问近端L2 Cache时的读驱逐次数。 |
| `aic_read_far_hit` | AIC访问远端L2 Cache时的读命中次数。 |
| `aic_read_far_miss` | AIC访问远端L2 Cache时的读未命中次数。 |
| `aic_read_far_victim` | AIC访问远端L2 Cache时的读驱逐次数。 |
| `aic_read_hit_rate` | AIC的L2 Cache读命中率。 |
| `aic_write_close_hit` | AIC访问近端L2 Cache时的写命中次数。 |
| `aic_write_close_miss` | AIC访问近端L2 Cache时的写未命中次数。 |
| `aic_write_close_victim` | AIC访问近端L2 Cache时的写驱逐次数。 |
| `aic_write_far_hit` | AIC访问远端L2 Cache时的写命中次数。 |
| `aic_write_far_miss` | AIC访问远端L2 Cache时的写未命中次数。 |
| `aic_write_far_victim` | AIC访问远端L2 Cache时的写驱逐次数。 |
| `aic_write_hit_rate` | AIC的L2 Cache写命中率。 |
| `aiv_read_close_hit` | AIV访问近端L2 Cache时的读命中次数。 |
| `aiv_read_close_miss` | AIV访问近端L2 Cache时的读未命中次数。 |
| `aiv_read_close_victim` | AIV访问近端L2 Cache时的读驱逐次数。 |
| `aiv_read_far_hit` | AIV访问远端L2 Cache时的读命中次数。 |
| `aiv_read_far_miss` | AIV访问远端L2 Cache时的读未命中次数。 |
| `aiv_read_far_victim` | AIV访问远端L2 Cache时的读驱逐次数。 |
| `aiv_read_hit_rate` | AIV的L2 Cache读命中率。 |
| `aiv_write_close_hit` | AIV访问近端L2 Cache时的写命中次数。 |
| `aiv_write_close_miss` | AIV访问近端L2 Cache时的写未命中次数。 |
| `aiv_write_close_victim` | AIV访问近端L2 Cache时的写驱逐次数。 |
| `aiv_write_far_hit` | AIV访问远端L2 Cache时的写命中次数。 |
| `aiv_write_far_miss` | AIV访问远端L2 Cache时的写未命中次数。 |
| `aiv_write_far_victim` | AIV访问远端L2 Cache时的写驱逐次数。 |
| `aiv_write_hit_rate` | AIV的L2 Cache写命中率。 |

每项命中率按对应Core和读写方向分别计算，等于`近端与远端的命中次数之和 / 近端与远端的命中、未命中和驱逐次数之和`。所需计数缺失或指标不适用于当前Core时记为`NA`。计数齐全且分母为零时记为`0`。

## 数据解读

例如，某侧近端和远端读命中分别为40和20次，合计未命中30次、驱逐10次。该侧读命中率为`(40 + 20) / (40 + 20 + 30 + 10) = 0.6`，即60%。跨Block比较时，按访问次数加权。

先确认访问总数，再解读命中率。比较不同实现时固定[缓存控制](../../metric_collection/reproducibility.md#缓存控制)策略，同时检查[Memory](../metric_files/memory.md)中的主存流量。命中率和流量共同变化时，应结合实际访问次数判断。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

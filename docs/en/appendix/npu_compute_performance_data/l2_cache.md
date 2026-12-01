# L2Cache (L2 cache access counts and hit rates)

<!-- Documentation maintenance. List each L2 cache metric by its CSV column name and in column order. Keep shared field definitions in the common reference. -->

`L2Cache.csv` records L2 cache access counts and hit rates by core type and operation.

See [Common Section CSV Fields](common.md#common-section-csv-fields) for shared fields and missing values.

| Field | Description |
|---|---|
| `aic_read_close_hit` | Number of read hits for AIC accesses to the near L2 cache. |
| `aic_read_close_miss` | Number of read misses for AIC accesses to the near L2 cache. |
| `aic_read_close_victim` | Number of read evictions for AIC accesses to the near L2 cache. |
| `aic_read_far_hit` | Number of read hits for AIC accesses to the far L2 cache. |
| `aic_read_far_miss` | Number of read misses for AIC accesses to the far L2 cache. |
| `aic_read_far_victim` | Number of read evictions for AIC accesses to the far L2 cache. |
| `aic_read_hit_rate(%)` | L2 cache read hit rate for AIC, expressed as a percentage. |
| `aic_write_close_hit` | Number of write hits for AIC accesses to the near L2 cache. |
| `aic_write_close_miss` | Number of write misses for AIC accesses to the near L2 cache. |
| `aic_write_close_victim` | Number of write evictions for AIC accesses to the near L2 cache. |
| `aic_write_far_hit` | Number of write hits for AIC accesses to the far L2 cache. |
| `aic_write_far_miss` | Number of write misses for AIC accesses to the far L2 cache. |
| `aic_write_far_victim` | Number of write evictions for AIC accesses to the far L2 cache. |
| `aic_write_hit_rate(%)` | L2 cache write hit rate for AIC, expressed as a percentage. |
| `aiv_read_close_hit` | Number of read hits for AIV accesses to the near L2 cache. |
| `aiv_read_close_miss` | Number of read misses for AIV accesses to the near L2 cache. |
| `aiv_read_close_victim` | Number of read evictions for AIV accesses to the near L2 cache. |
| `aiv_read_far_hit` | Number of read hits for AIV accesses to the far L2 cache. |
| `aiv_read_far_miss` | Number of read misses for AIV accesses to the far L2 cache. |
| `aiv_read_far_victim` | Number of read evictions for AIV accesses to the far L2 cache. |
| `aiv_read_hit_rate(%)` | L2 cache read hit rate for AIV, expressed as a percentage. |
| `aiv_write_close_hit` | Number of write hits for AIV accesses to the near L2 cache. |
| `aiv_write_close_miss` | Number of write misses for AIV accesses to the near L2 cache. |
| `aiv_write_close_victim` | Number of write evictions for AIV accesses to the near L2 cache. |
| `aiv_write_far_hit` | Number of write hits for AIV accesses to the far L2 cache. |
| `aiv_write_far_miss` | Number of write misses for AIV accesses to the far L2 cache. |
| `aiv_write_far_victim` | Number of write evictions for AIV accesses to the far L2 cache. |
| `aiv_write_hit_rate(%)` | L2 cache write hit rate for AIV, expressed as a percentage. |

Each hit rate uses the counters for the corresponding core type and operation. It is 100 times the sum of near and far hits divided by the sum of near and far hits, misses, and evictions. The rate is `NA` when a required counter is missing or the metric is inapplicable to the current core. If all required counters are available and the denominator is zero, the rate is `0`.

[Back to the performance data index](npu_compute_performance_data.md).

# L2Cache.csv

<!-- Documentation maintenance. List each L2 cache metric by its CSV column name and in column order. Keep shared field definitions in the common reference. -->

`L2Cache.csv` records L2 cache access counts and hit rates by core type and operation.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `L2Cache` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
| `aic_read_close_hit` | Number of read hits for AIC accesses to the near L2 cache. |
| `aic_read_close_miss` | Number of read misses for AIC accesses to the near L2 cache. |
| `aic_read_close_victim` | Number of read evictions for AIC accesses to the near L2 cache. |
| `aic_read_far_hit` | Number of read hits for AIC accesses to the far L2 cache. |
| `aic_read_far_miss` | Number of read misses for AIC accesses to the far L2 cache. |
| `aic_read_far_victim` | Number of read evictions for AIC accesses to the far L2 cache. |
| `aic_read_hit_rate` | L2 cache read hit rate for AIC. |
| `aic_write_close_hit` | Number of write hits for AIC accesses to the near L2 cache. |
| `aic_write_close_miss` | Number of write misses for AIC accesses to the near L2 cache. |
| `aic_write_close_victim` | Number of write evictions for AIC accesses to the near L2 cache. |
| `aic_write_far_hit` | Number of write hits for AIC accesses to the far L2 cache. |
| `aic_write_far_miss` | Number of write misses for AIC accesses to the far L2 cache. |
| `aic_write_far_victim` | Number of write evictions for AIC accesses to the far L2 cache. |
| `aic_write_hit_rate` | L2 cache write hit rate for AIC. |
| `aiv_read_close_hit` | Number of read hits for AIV accesses to the near L2 cache. |
| `aiv_read_close_miss` | Number of read misses for AIV accesses to the near L2 cache. |
| `aiv_read_close_victim` | Number of read evictions for AIV accesses to the near L2 cache. |
| `aiv_read_far_hit` | Number of read hits for AIV accesses to the far L2 cache. |
| `aiv_read_far_miss` | Number of read misses for AIV accesses to the far L2 cache. |
| `aiv_read_far_victim` | Number of read evictions for AIV accesses to the far L2 cache. |
| `aiv_read_hit_rate` | L2 cache read hit rate for AIV. |
| `aiv_write_close_hit` | Number of write hits for AIV accesses to the near L2 cache. |
| `aiv_write_close_miss` | Number of write misses for AIV accesses to the near L2 cache. |
| `aiv_write_close_victim` | Number of write evictions for AIV accesses to the near L2 cache. |
| `aiv_write_far_hit` | Number of write hits for AIV accesses to the far L2 cache. |
| `aiv_write_far_miss` | Number of write misses for AIV accesses to the far L2 cache. |
| `aiv_write_far_victim` | Number of write evictions for AIV accesses to the far L2 cache. |
| `aiv_write_hit_rate` | L2 cache write hit rate for AIV. |

Each hit rate uses the counters for the corresponding core type and operation. It is the sum of near and far hits divided by the sum of near and far hits, misses, and evictions. The rate is `NA` when a required counter is missing or the metric is inapplicable to the current core. If all required counters are available and the denominator is zero, the rate is `0`.

## Data Interpretation

For example, if near and far read hits are 40 and 20, misses total 30, and evictions total 10, the read hit rate is `(40 + 20) / (40 + 20 + 30 + 10) = 0.6`, or 60%. Weight comparisons across Blocks by access counts.

Check total accesses before interpreting a hit rate. When comparing implementations, keep the [cache-control](../../metric_collection/reproducibility.md#cache-control) policy fixed and inspect main-memory traffic in [Memory](../metric_files/memory.md). Interpret hit rate and traffic together with the actual access count.

[Back to the performance data index](../reports.md).

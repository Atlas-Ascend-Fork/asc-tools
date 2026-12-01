# Common npu-compute data definitions

## Common Section CSV Fields

<!-- Documentation maintenance. Define shared fields here and distinguish unavailable or inapplicable values from measured zeros. -->

Section CSV files report Block/sub-block details, with one row per logical execution object. Task-level metrics in `summary.jsonl` summarize AIC and AIV metrics by Section and omit `block_id` and `sub_block_id`. In CSV files, `NA` indicates an inapplicable metric or unavailable data for the current core. `0` is a numeric zero.

| Field | Description |
|---|---|
| `block_id` | Logical Block identifier. |
| `sub_block_id` | `cubeN` or `vectorN`, where `N` is the logical Sub-block number within the Block. |
| `aic_total_cycles`, `aiv_total_cycles` | Total cycles for AIC and AIV, respectively. |
| `aic_time(us)`, `aiv_time(us)` | Execution time for the corresponding core type, calculated as total cycles divided by the core frequency in MHz. |

Bandwidth metrics in `Memory`, `MemoryL0`, and `MemoryUB` are calculated from data volume and elapsed time and labeled GB/s. For a mixed Kernel with both AIC and AIV data and a valid Task Log, the calculation uses the Task duration. Otherwise, it uses the execution time of the corresponding core.



## Relationship between Block and Task metrics

Task metrics use Task PMU counts directly. The table shows equivalent relationships when the core type, Task execution, and collection scope match and the Block samples are complete. Let $C_b$ be the Block cycle count, $P_b$ the Event count, $Q_b$ the byte count, $F$ the frequency for that core type in MHz, $t_b=C_b/F$ the execution time in microseconds, and $T$ the Task Log duration in microseconds.

| Metric | Relationship from Blocks to one Task | Difference when comparing with CSV |
|---|---|---|
| Total cycles, instruction counts, and L2 access counts | $C_{\mathrm{task}}=\sum_b C_b$; additive Event counts satisfy $P_{\mathrm{task}}=\sum_b P_b$. | Cumulative totals, not Block averages. |
| Execution time and pipeline active time | At the same frequency, $C_{\mathrm{task}}/F=\sum_b t_b$; active time is $\sum_b P_b/F$. | Cumulative Core time, not end-to-end Task duration. |
| Data volumes | For linear conversions, $Q_{\mathrm{task}}=\sum_b Q_b$; KB uses bytes divided by `1024`. | Fields with nonlinear adjustments such as clamping or rounding use their original formulas; derived values are not necessarily additive. |
| Active, wait, and conflict ratios | $\frac{\sum_b P_b}{\sum_b C_b}$, a cycle-weighted ratio. | Not an arithmetic mean of Block ratios; combine numerator Events as defined for each field. |
| L2 hit rates and I-cache miss rates | L2: $100\times\frac{\sum_b \mathrm{hit}_b}{\sum_b \mathrm{access}_b}$; I-cache: $\frac{\sum_b \mathrm{miss}_b}{\sum_b \mathrm{access}_b}$. | Access-weighted rates. I-cache does not multiply by `100`; zero denominators follow the corresponding field rules. |
| Bandwidth using cumulative execution time | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b t_b}$, with the output label GB/s. | An execution-time-weighted Block bandwidth, not a sum of bandwidths. |
| Active bandwidth | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b \mathrm{active\_time}_b}$. | Weighted by active time; nonlinear numerator adjustments still use the original formula. |
| Bandwidth using a common Task duration | $\frac{Q_{\mathrm{task}}\times10^6}{1024^3\times T}$. | Equals the sum of Block bandwidths only when the CSV rows also use the same `T` and data volumes are additive. |
| Bandwidth utilization within a Section | Compute Task bandwidth first, then apply the corresponding theoretical bandwidth and clipping rule. | Apply the rule to the Task bandwidth directly. GM bandwidth utilization in `OpInfoSummary` uses a separate formula. |

When comparing with CSV values, check the replay, collection scope, effective frequency, and time denominator. The summary uses the valid current frequency and falls back to the rated frequency for the corresponding core type. If neither is available, the affected metrics contain `"NA"`. Calculations use unrounded inputs, so recalculating from displayed values may produce small differences in the last digits.

The Task fields `read_main_memory_datas(KB)` and `write_main_memory_datas(KB)` sum main-memory reads and writes, respectively, across the core types for which data was collected. If any of those core types lacks the required event, the corresponding field contains `"NA"`.

[Back to the performance data index](npu_compute_performance_data.md).

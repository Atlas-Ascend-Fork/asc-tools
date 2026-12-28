# MemoryUB.csv

`MemoryUB.csv` records AIV UB read and write bandwidth.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `MemoryUB` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
| `aiv_ub_read_bw_vector(GB/s)` | Average bandwidth for Vector reading data from UB, in GB/s. |
| `aiv_ub_write_bw_vector(GB/s)` | Average bandwidth for Vector writing data into UB, in GB/s. |
| `aiv_ub_read_bw_gm(GB/s)` | Bandwidth for reading UB data for transfer to GM, in GB/s. Currently always NA because the required instrumentation data is unavailable. |
| `aiv_ub_write_bw_gm(GB/s)` | Average bandwidth for transferring data from GM into UB, in GB/s. |

## Data Interpretation

`aiv_ub_write_bw_gm(GB/s)` describes transfers from GM into UB, while `aiv_ub_read_bw_vector(GB/s)` describes Vector reads from UB. If the latter is high, check whether multiple vector instructions repeatedly read the same UB data.

`aiv_ub_read_bw_gm(GB/s)` is currently always `NA`. Use `write_main_memory_datas(KB)` in [Memory](../metric_files/memory.md) to inspect total main-memory writes for the corresponding core. Instruction-level UB bank conflicts are available in [SourceCounter](../database/summary_db.md#sourcecounter).

[Back to the performance data index](../reports.md).

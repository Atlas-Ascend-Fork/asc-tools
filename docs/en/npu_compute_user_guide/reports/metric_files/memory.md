# Memory.csv

`Memory.csv` records read and write bandwidth, data volumes, and transfer instruction metrics for main memory, L1, and UB.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `Memory` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
| `aic_l1_read_bw(GB/s)` | Average bandwidth for reading data from L1, in GB/s. |
| `aic_l1_write_bw(GB/s)` | Average bandwidth for writing data into L1, in GB/s. |
| `aic_main_mem_read_bw(GB/s)` | Average main-memory read bandwidth of the AI Cube Core, in GB/s. |
| `aic_main_mem_write_bw(GB/s)` | Average main-memory write bandwidth of the AI Cube Core, in GB/s. |
| `aic_mte1_instructions` | Number of MTE1 instructions executed by the AI Cube Core. |
| `aic_mte1_ratio` | MTE1 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte2_instructions` | Number of MTE2 instructions executed by the AI Cube Core. |
| `aic_mte2_ratio` | MTE2 active cycles as a fraction of total AI Cube Core cycles. |
| `aic_mte3_instructions` | Number of MTE3 instructions executed by the AI Cube Core. |
| `aic_mte3_ratio` | MTE3 active cycles as a fraction of total AI Cube Core cycles. |
| `aiv_ub_to_gm_bw(GB/s)` | Bandwidth for transferring data from UB to GM, in GB/s. Currently always NA because the required instrumentation data is unavailable. |
| `aiv_gm_to_ub_bw(GB/s)` | Average bandwidth for transferring data from GM to UB, in GB/s. |
| `aiv_main_mem_read_bw(GB/s)` | Average main-memory read bandwidth of the AI Vector Core, in GB/s. |
| `aiv_main_mem_write_bw(GB/s)` | Average main-memory write bandwidth of the AI Vector Core, in GB/s. |
| `aiv_mte2_instructions` | Number of MTE2 instructions executed by the AI Vector Core. |
| `aiv_mte2_ratio` | MTE2 active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_mte3_instructions` | Number of MTE3 instructions executed by the AI Vector Core. |
| `aiv_mte3_ratio` | MTE3 active cycles as a fraction of total AI Vector Core cycles. |
| `read_main_memory_datas(KB)` | Amount of main-memory data read by the Core represented by this row, in KB. |
| `write_main_memory_datas(KB)` | Amount of main-memory data written by the Core represented by this row, in KB. |
| `GM_to_L1_datas(KB)` | Amount of data transferred from GM to L1, in KB, for the current Core row. |
| `GM_to_L1_bw_usage_rate` | Average bandwidth from GM to L1 divided by the configured maximum for that path, capped at 1. |
| `L0C_to_L1_datas(KB)` | Amount of data transferred from L0C to L1, in KB, for the current Core row. |
| `L0C_to_L1_bw_usage_rate` | Average bandwidth from L0C to L1 divided by the configured maximum for that path, capped at 1. |
| `L0C_to_GM_datas(KB)` | Amount of data transferred from L0C to GM, in KB, for the current Core row. |
| `L0C_to_GM_bw_usage_rate` | Average bandwidth from L0C to GM divided by the configured maximum for that path, capped at 1. |
| `GM_to_UB_datas(KB)` | Amount of data transferred from GM to UB, in KB, for the current Core row. |
| `GM_to_UB_bw_usage_rate` | Average bandwidth from GM to UB divided by the configured maximum for that path, capped at 1. |
| `UB_to_GM_datas(KB)` | Amount of data transferred from UB to GM, in KB. Currently always NA because the required instrumentation data is unavailable. |
| `UB_to_GM_bw_usage_rate` | Bandwidth utilization of the UB-to-GM path. Currently always NA because the required instrumentation data is unavailable. |

GM-to-UB volume uses the main-memory read count after subtracting two DCache-miss-related read counts, with negative differences treated as zero. GM-to-L1 and L0C-to-GM use the AIC main-memory read and write counts, respectively.

## Data Interpretation

For AIV transfers, divide `GM_to_UB_datas(KB)` by `aiv_mte2_instructions` when the instruction count and data are valid to estimate average transfer granularity. For small granularity, check [PH04](../basic_info/summary_jsonl.md#performancehints) for opportunities to merge adjacent transfers.

Main-memory reads can include accesses from other sources. Use the path-specific GM-to-UB fields together with [L2Cache](../metric_files/l2_cache.md) to inspect cache behavior. Path utilization is capped by the configured maximum bandwidth. The operator summary uses a separate [GM bandwidth utilization formula](../basic_info/summary_jsonl.md#opinfosummary-fields).

[Back to the performance data index](../reports.md).

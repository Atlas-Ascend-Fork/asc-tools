# MemoryUB (UB read and write bandwidth)

`MemoryUB.csv` records AIV UB read and write bandwidth.

See [Common Section CSV Fields](common.md#common-section-csv-fields) for shared fields and missing values.

| Field | Description |
|---|---|
| `aiv_ub_read_bw_vector(GB/s)` | Average bandwidth for Vector reading data from UB, in GB/s. |
| `aiv_ub_write_bw_vector(GB/s)` | Average bandwidth for Vector writing data into UB, in GB/s. |
| `aiv_ub_read_bw_gm(GB/s)` | Bandwidth for reading UB data for transfer to GM, in GB/s. Currently always NA because the required instrumentation data is unavailable. |
| `aiv_ub_write_bw_gm(GB/s)` | Average bandwidth for transferring data from GM into UB, in GB/s. |

[Back to the performance data index](npu_compute_performance_data.md).

# ArithmeticUtilization.csv

`ArithmeticUtilization.csv` records active-cycle ratios for Cube and Vector instructions and counts of Cube instructions.

See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

Collection of `ArithmeticUtilization` produces one row per logical execution object. Task-level metrics are in the [Section summary records](../basic_info/summary_jsonl.md#section-summary-records). See [Common Section CSV Fields](../../metrics/metrics_guide.md#common-section-csv-fields) for shared fields and missing values.

## Metric Definitions

| Field | Description |
|---|---|
| `aic_cube_ratio` | Cube active cycles as a fraction of total AI Cube Core cycles. |
| `aic_cube_fp_ratio` | Cube floating-point instructions active cycles as a fraction of total AI Cube Core cycles. |
| `aic_cube_int_ratio` | Cube integer instructions active cycles as a fraction of total AI Cube Core cycles. |
| `aic_cube_total_instr_number` | Total number of instructions executed by Cube. |
| `aic_cube_fp_instr_number` | Number of floating-point instructions executed by Cube. |
| `aic_cube_int_instr_number` | Number of integer instructions executed by Cube. |
| `aiv_vec_ratio` | Vector active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_simd_vf_ratio` | AIV SIMD VF instruction issue cycles as a fraction of total AIV cycles. |
| `aiv_vec_sfu_ratio` | Vector SFU instructions active cycles as a fraction of total AI Vector Core cycles. |
| `aiv_simt_vf_ratio` | AIV SIMT VF instruction issue cycles as a fraction of total AIV cycles. |
| `aiv_simd_vf_time` | Total time spent issuing AIV SIMD VF instructions, in us. |
| `aiv_simd_vf_ipc` | SIMD instruction issue count divided by the number of SIMD VF instruction issue cycles. |
| `aiv_simt_vf_time` | Total time spent issuing AIV SIMT VF instructions, in us. |
| `aiv_simt_vf_ipc` | Sum of SIMT EXU, DVG, and DCU instruction issue counts divided by four, then divided by the number of SIMT VF instruction issue cycles. |

## Data Interpretation

Start by checking `aic_cube_ratio` or `aiv_vec_ratio` for the relevant core type. A high active-cycle ratio with few Cube floating-point instructions may indicate that each instruction carries substantial work. Convert instruction counts to floating-point work according to the instruction type and problem size. See [Roofline data](../basic_info/summary_jsonl.md#roofline) for width-aware compute quantities.

For SIMT VF, read `aiv_simt_vf_time` together with `aiv_simt_vf_ipc`. The former describes issue duration and the latter describes average issue behavior during that duration. Collect [PmSampling](../database/summary_db.md#pcsampling) to locate instruction addresses with frequent waits.

[Back to the performance data index](../reports.md).

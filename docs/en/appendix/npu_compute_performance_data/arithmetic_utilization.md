# ArithmeticUtilization (Cube and Vector instruction utilization and counts)

`ArithmeticUtilization.csv` records active-cycle ratios for Cube and Vector instructions and counts of Cube instructions.

See [Common Section CSV Fields](common.md#common-section-csv-fields) for shared fields and missing values.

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

[Back to the performance data index](npu_compute_performance_data.md).

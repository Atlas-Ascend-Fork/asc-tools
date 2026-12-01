# ArithmeticUtilization（Cube及Vector指令占比和数量）

`ArithmeticUtilization.csv`记录Cube和Vector指令的活跃周期占比及Cube指令数。

公共字段和缺失值说明见[Section CSV公共字段](common.md#section-csv公共字段)。

| 字段名 | 字段解释 |
|---|---|
| `aic_cube_ratio` | AIC Cube活跃周期占AIC总周期的比值。 |
| `aic_cube_fp_ratio` | AIC Cube浮点指令活跃周期占AIC总周期的比值。 |
| `aic_cube_int_ratio` | AIC Cube整数指令活跃周期占AIC总周期的比值。 |
| `aic_cube_total_instr_number` | AIC Cube执行的总指令条数。 |
| `aic_cube_fp_instr_number` | AIC Cube执行的浮点指令条数。 |
| `aic_cube_int_instr_number` | AIC Cube执行的整数指令条数。 |
| `aiv_vec_ratio` | AIV Vector活跃周期占AIV总周期的比值。 |
| `aiv_simd_vf_ratio` | AIV SIMD VF指令发射周期占AIV总周期的比值。 |
| `aiv_vec_sfu_ratio` | AIV Vector SFU指令活跃周期占AIV总周期的比值。 |
| `aiv_simt_vf_ratio` | AIV SIMT VF指令发射周期占AIV总周期的比值。 |
| `aiv_simd_vf_time` | AIV SIMD VF指令发射总时长，单位为us。 |
| `aiv_simd_vf_ipc` | SIMD指令发射数除以SIMD VF指令发射周期数。 |
| `aiv_simt_vf_time` | AIV SIMT VF指令发射总时长，单位为us。 |
| `aiv_simt_vf_ipc` | SIMT EXU、DVG和DCU指令发射数之和除以4，再除以SIMT VF指令发射周期数。 |

[返回性能数据索引](npu_compute_performance_data.md)。

# SIMT performance data

SIMT is a newly supported programming model on Ascend 950PR&950DT series products. `npu-compute` continues to expand its SIMT profiling coverage. This page lists the SIMT data you can currently collect and where to find it in the reports.

| Data | Section | Report location | Granularity and contents |
|---|---|---|---|
| Warp activity | `Occupancy` | [`SimtWarpOccupancy.json`](../timelines/simt_warp_occupancy.md) | Shows SIMT vector function invocation windows and individual Warp activity intervals by core and subcore. |
| SIMT vector function issue metrics | `ArithmeticUtilization` | [`ArithmeticUtilization.csv`](../metric_files/arithmetic_utilization.md) and [`summary.jsonl`](../basic_info/summary_jsonl.md#section-summary-records) | `aiv_simt_vf_ratio`, `aiv_simt_vf_time`, and `aiv_simt_vf_ipc` report the issue-cycle ratio, issue duration, and IPC, respectively. The CSV provides details for each AIV logical execution object. `summary.jsonl` provides Task-level aggregates. |
| Instruction wait and stall sampling | `PmSampling` | [`PcSampling` table in `summary.db`](../database/summary_db.md#pcsampling-pc-sampling-state-totals), `objdump.txt`, and `symbolizer.json` | `PcSampling` currently counts only valid SIMT instruction samples, grouped by original instruction address and eight states. `objdump.txt` contains the disassembly. `symbolizer.json` provides function and inline call information for sampled addresses. |
| Instruction execution and memory access | `SourceCounter` | [`SourceCounter` table in `summary.db`](../database/summary_db.md#sourcecounter) and `objdump.txt` | Aggregates SIMT basic-block Warp execution counts, active thread execution counts, cache line metrics for global-memory accesses, and UB bank conflicts by original instruction address. Use `objdump.txt` to locate the instruction. |
| SIMT Roofline | `Roofline` | [`Roofline` record in `summary.jsonl`](../basic_info/summary_jsonl.md#roofline) | Reports `aiv_simt_b8`, `aiv_simt_b16`, or `aiv_simt_b32` points for bit widths with positive operation counts. The Kernel's Task duration `t` and logical GM traffic `q` are shared by the points in the same record. |

The Sections in the table use `kernel` mode. For collection instructions and requirements, see [Performance Data Collection](../../introduction.md#performance-data-collection) and [Section collection constraints](../../introduction.md#section-collection-constraints).

[Back to the performance data index](../reports.md).

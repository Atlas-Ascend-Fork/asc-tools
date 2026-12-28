# Section Introduction

Select Sections according to the analysis target. All Sections except [Communication](#communication) use `kernel` mode. See [Metrics](../introduction.md#metrics) for Set membership.

The seven PMU Sections generate Block-level CSV details. Task-level metrics are in the Section summary records of `summary.jsonl`. Use the [report index](../reports/reports.md) to find fields in an existing report.

## Compute and Pipeline

### ArithmeticUtilization

Use instruction counts and active or issue cycles to determine whether compute work is concentrated in Cube, Vector, or a vector-function type. PMU records Cube floating-point and integer instruction counts, Cube and Vector active cycles, and SIMD and SIMT vector-function issue activity. Compare cycle ratios and instructions per cycle (IPC).

See [ArithmeticUtilization.csv](../reports/metric_files/arithmetic_utilization.md) for metric definitions.

### PipeUtilization

Compare cycle ratios of pipelines on the same side to identify active compute or transfer pipelines. The tool calculates active time from PMU active cycles and core frequency. Some active bandwidth fields depend on traffic counters from `Memory` or `MemoryUB` and become `NA` when unavailable. See [data dependencies](sets_and_sections.md#data-dependencies) for a combined collection example.

See [PipeUtilization.csv](../reports/metric_files/pipe_utilization.md) for metric definitions.

### ResourceConflictRatio

When compute-pipeline activity is low, inspect wait cycles and Vector resource-conflict cycles. The tool calculates wait ratios for Cube, Vector, and transfer pipelines and conflict ratios for Vector load, store, and special-function units. Add this Section with `--set basic --section ResourceConflictRatio`, or select `full`.

See [ResourceConflictRatio.csv](../reports/metric_files/resource_conflict_ratio.md) for metric definitions.

### OverheadStat

Run `npu-compute --section OverheadStat ./app` to measure the time from STARS task scheduling to the first MTE2 or VF SIMT instruction in the sub-kernel. See `summary.jsonl` [OpOverhead](../reports/basic_info/summary_jsonl.md#opoverhead) for formulas and missing-value rules.

### Pipeline

Use the pipeline timeline to determine whether compute and transfers run in the same interval. Select `--section Pipeline` or the `basic` or `full` Set in `kernel` mode. The tool generates [PipeTrace.json](../reports/timelines/pipe_trace.md) through instrumentation and sampling. It shows at most six hardware sample groups. Some pipeline data can be missing due to collection limits.

Compile the operator with `-fno-jump-tables`. SIMT operators must not use non-`inline` sub-functions such as `printf` and `asc_dump`. On one NPU, only one process can collect `Pipeline` or `PmSampling` at a time.

## Storage and Memory

### Memory

Start with total main-memory traffic, then inspect each transfer direction to determine how much data an operator moves and which path has higher average bandwidth. Combine transfer instruction counts and PMU counters to compare main memory, L1, and UB paths. Some UB-to-GM fields are fixed to `NA` because required instrumentation is unavailable.

See [Memory.csv](../reports/metric_files/memory.md) for metric definitions.

### MemoryL0

Use this Section to inspect Cube input and result paths through L0A, L0B, and L0C. It calculates directional bandwidth from AIC memory counters.

See [MemoryL0.csv](../reports/metric_files/memory_l0.md) for metric definitions.

### MemoryUB

Use this Section to inspect Vector reads and writes to UB and transfers between GM and UB. It calculates bandwidth from AIV counters. Compare directions with UB as the reference. UB-to-GM read bandwidth is currently `NA`.

See [MemoryUB.csv](../reports/metric_files/memory_ub.md) for metric definitions.

### L2Cache

Inspect near, far, miss, and eviction counts by AIC, AIV, and direction to evaluate L2 use. Fix the [cache-control](reproducibility.md#cache-control) policy when comparing implementations.

See [L2Cache.csv](../reports/metric_files/l2_cache.md) for metric definitions.

## Sampling and Instructions

### Occupancy

Compile the operator with `-fno-jump-tables`. Use Warp intervals to observe when each Warp starts and how long it runs. Any `kernel` Section attempts to generate [AiCoreOccupancy.json](../reports/timelines/aicore_occupancy.md). Select `--section Occupancy` or `full` to generate [SimtWarpOccupancy.json](../reports/timelines/simt_warp_occupancy.md) when valid Warp records are available.

If the Kernel has no SIMT instructions, collection is skipped successfully. If SIMT instructions exist but no valid Warp record is produced, collecting this Section alone fails. Combined collection keeps other successful results.

### PmSampling

Compile with `-fno-jump-tables`. PC sampling helps locate waits and stalls during SIMT execution. The tool maps periodic hardware samples back to instruction addresses and aggregates eight states.

Select `--section PmSampling` or `full`. Short SIMT code can produce an empty [PcSampling](../reports/database/summary_db.md#pcsampling) table. Use [objdump.txt](../reports/instruction_and_source/instruction_info.md#objdumptxt) for disassembly and [symbolizer.json](../reports/instruction_and_source/instruction_info.md#symbolizerjson) for function and inline information.

### SourceCounter

Compile with `-fno-jump-tables`. Use this Section to associate instruction frequency, active threads, global-memory access patterns, and UB bank conflicts with original instruction addresses. Results are written to [SourceCounter](../reports/database/summary_db.md#sourcecounter) in `summary.db`, together with [objdump.txt](../reports/instruction_and_source/instruction_info.md#objdumptxt).

The supported UB bank-conflict forms are direct `__ubuf__` accesses by SIMT threads and recognized `asc_load` or `asc_store` accesses by SIMD VF.

## Roofline Analysis

### Roofline

Roofline places measured compute performance against the theoretical limit for a given arithmetic intensity. Select `--section Roofline` or `full` in `kernel` mode. The tool measures Task duration in an uninstrumented PMU pass and operation counts and logical GM traffic in an instrumented pass. See the [Roofline](../reports/basic_info/summary_jsonl.md#roofline) record for formulas and plotting examples.

## Communication Analysis

### Communication

To inspect compute and communication overlap, first view the [device-level communication summary](../reports/communication_summary/app_communication_summary.md), then locate intervals in the [communication timeline](../reports/timelines/communication_trace.md). Use the [per-Kernel basic summary](../reports/basic_info/summary_jsonl.md#per-kernel-basic-summary) for a single Kernel name and call index.

```bash
npu-compute --replay-mode application --section Communication --no-pack ./application
```

`Communication` supports only [Application Replay](replay.md#application-replay) and must be selected alone. Ensure that participating processes initialize, synchronize, and finalize correctly. Compile with `-DASCENDC_TIME_STAMP_ON` to collect predefined and custom AIV timestamps through `AscendC::PrintTimeStamp`.

<a name="simt-performance-data"></a>

## SIMT Performance Data Summary

SIMT is a programming paradigm newly supported by Ascend 950PR and 950DT. `npu-compute` is expanding SIMT collection. The current data and report locations are summarized below.

| Data | Section | Report | Granularity and content |
|---|---|---|---|
| Warp activity | `Occupancy` | [`SimtWarpOccupancy.json`](../reports/timelines/simt_warp_occupancy.md) | Warp activity intervals by Kernel and sub-kernel. |
| SIMT vector-function issue metrics | `ArithmeticUtilization` | [`ArithmeticUtilization.csv`](../reports/metric_files/arithmetic_utilization.md) and [`summary.jsonl`](../reports/basic_info/summary_jsonl.md#section-summary-records) | `aiv_simt_vf_ratio`, `aiv_simt_vf_time`, and `aiv_simt_vf_ipc` report issue ratio, issue time, and IPC. |
| Instruction wait and stall samples | `PmSampling` | [`PcSampling` in `summary.db`](../reports/database/summary_db.md#pcsampling), `objdump.txt`, and `symbolizer.json` | Eight states are aggregated by original instruction address. |
| Instruction execution and memory access | `SourceCounter` | [`SourceCounter` in `summary.db`](../reports/database/summary_db.md#sourcecounter) and `objdump.txt` | SIMT Warp execution, active-thread execution, cache-line, and UB bank-conflict metrics by instruction address. |
| SIMT Roofline | `Roofline` | [`Roofline` in `summary.jsonl`](../reports/basic_info/summary_jsonl.md#roofline) | SIMT data points with nonzero operation counts, using `aiv_simt_b8`, `aiv_simt_b16`, or `aiv_simt_b32`. |

[User Guide Index](../README.md) · Next: [Replay Modes](replay.md)

# Tensor API-based Matmul Pipeline Optimization (Multi-Base-Block Copying and Double Buffering)

[简体中文](../../../zh/npu_compute_user_guide/best_practices/matmul_tensor_api_pipeline_opt.md)

> **Source**: this document is adapted from [matmul_tensor_api_pipeline_opt.md](https://gitcode.com/hyolee/hyolee-docs/blob/main/matmul_tensor_api_pipeline_opt.md) in the hyolee-docs repository; the accompanying raw collection data (`npu_results/` directory) is available there. This plugin integrates npu-compute as the on-device analysis tool; for the plugin-side collection and report-viewing steps, see the performance-analysis chapter of the [User Guide](../introduction.md). This document focuses on the performance-analysis methodology after data collection and the operator pipeline optimization practice.
>
> **Note**: all npu-compute collection data in this document is **measured on a physical dav-3510 machine** (CANN 9.3.0, Ascend 950PR, 28 Cube cores); the operator implementation has been built in both npu and simulation modes, and both simulation and on-device runs passed accuracy verification (`test pass!`, error rate 0.0000). Due to collection instrumentation (PMU counter sampling), the absolute duration of single MTE2/Fixpipe busy intervals in PipeTrace.json is broadened relative to PMU statistics; therefore, judge pipeline shape (serial/overlapped, relative timing) from PipeTrace, and compare absolute durations from the PMU statistics in PipeUtilization.csv. The pipeline timeline figures (Figure 4, Figure 8) are drawn from real PipeTrace.json data, and the profiling report screenshots (Figure 3, Figure 7) and PipeUtilization raw-data screenshots (Figure 2, Figure 6) are all based on real data from the npu-compute unpacked reports. Every table's data in this document is the collected and aggregated result of real dav-3510 measurements; the raw data files are provided alongside in the `npu_results/` directory.

## 1. Case introduction

### 1.1 Operator introduction

Tensor API is the Ascend C operator development interface where Tensors and Layouts are first-class citizens: after the developer describes tensors and their layouts at each storage level via `make_tensor` and `make_frame_layout`, interfaces such as `copy` and `mmad` automatically derive copy block counts, strides, and computation scale from the Layout, performing ND, NZ, ZN and other format conversions along the way. Orchestration of data flow and synchronization is left entirely to the developer — base-block size, buffer ownership, and copy cadence are all deeply customizable, and whether the copy and compute pipelines at each level overlap in time likewise depends on how the developer organizes buffers and synchronization.

This case uses Tensor API to implement a multi-core Matmul operator with the specification below, fully recording the process from the baseline implementation, npu-compute collection, and bottleneck localization through pipeline optimization and re-test verification. The optimization means are strictly limited to two: **multi-base-block copying** and **double buffering**; the operator specification, Tiling parameters, and multi-core split are identical before and after, so the performance difference is attributable to the pipeline orchestration itself. The overall implementation schemes of the baseline and optimized versions are shown in Figure 1 and Figure 5 respectively.

**Table 1** Operator specification

| Input/Output | Shape | Data type | Format |
|---|---|---|---|
| a | 512, 1024 | float16 | ND |
| b | 1024, 896 | float16 | ND |
| c | 512, 896 | float16 | ND |

Inputs and outputs are all half (fp16): accumulation in L0C uses fp32 for accuracy, and the FIXPIPE output converts back to fp16 along the way. For the specification, **K was extended from the initial 512 to 1024** (raising per-core GM→L1 copy volume from 384KB to 512KB, exposing the copies more fully), and **N was set to 896 = 7×128 to match the 28-core split**; see §1.3 for the multi-core split and base-block partition.

### 1.2 Storage hierarchy and execution pipelines of the Ascend Cube core

Before analyzing, we need to be clear about the flow path of matmul data inside a Cube core. Ascend AI cores use a tiered storage architecture: capacities and bandwidths differ greatly across levels, and data must be copied level by level before entering the compute unit; each copy and compute stage is carried by an independent execution pipeline, executing asynchronously and synchronized via events:

**Table 2** Cube-core storage hierarchy and execution pipelines

| Storage level | Role | Data carried | Main path | Execution pipeline |
|---|---|---|---|---|
| GM (Global Memory) | Off-chip global memory | Operator inputs/outputs | — | — |
| L1 Buffer | On-chip cache | The current core's tiles | GM→L1, L1→L0 | MTE2, MTE1 |
| L0A / L0B | Cube-dedicated operand caches | Left/right matrices of one mmad | L1→L0A/L0B | MTE1 |
| L0C | Cube result accumulation buffer | Partial sums and final result of C | L0C→GM | FIXPIPE |

Along these copy paths, five pipelines participate in this operator: **MTE2** (GM→L1), **MTE1** (L1→L0A/L0B), **M** (mmad matrix multiply-accumulate), **FIXPIPE** (L0C→GM), and **SCALAR** (instruction issue, loop control, and event synchronization). In theory, as long as data dependencies allow, they can execute overlapped in time; whether they actually overlap depends on how the developer organizes buffers and synchronization.

The tiered storage also dictates that "blocking is mandatory": L0A/L0B/L0C are far smaller than the whole matrix, the operand scale a single mmad can consume is constrained by the Cube instruction form and cache capacity, so matmul is always organized in units of "base blocks" — this is where the "base block" in "multi-base-block copying" comes from.

### 1.3 Multi-core split and base-block partition

**Multi-core split**: the output matrix is partitioned with singleCoreM=128 and singleCoreN=128 into 4×7=28 output blocks, one per each of the 28 Cube cores. A single dav-3510 card (Ascend 950PR) has 28 physical Cube cores, and all 28 are used here — a 75% parallelism increase over the initial 16-core split of the case. Splitting along M/N rather than K means each core independently produces non-overlapping output blocks with no cross-core reduction; splitting along K also raises parallelism but requires an extra addition-reduction step, and is better suited to cases where M/N can no longer be split.

**Base-block partition**: base blocks take baseM=128, baseN=128, baseK=64. Each core's output block (128×128) is exactly one base block, and K is iterated 16 times at baseK granularity, accumulating partial sums in L0C. This lets us compute the per-core workload and copy volume precisely:

- Computation: 128×128×1024 = 16.78M multiply-adds (33.55 MFLOP);
- GM→L1 copy volume: A tile 128×1024×2B=256KB, B tile 1024×128×2B=256KB, 512KB total;
- L0C→GM output volume: 128×128×2B=32KB.

That works out to about 66 FLOP per byte copied (33.55M/512KB); this arithmetic-intensity value will be reused in the bottleneck characterization of §3.5.

### 1.4 Baseline: plain multi-core split

The baseline directly implements the split of §1.3; its data flow is shown in Table 3:

**Table 3** Baseline data flow

| Step | Tensor API operation | Purpose | Execution pipeline |
|---|---|---|---|
| 1 | `make_tensor` + `slice` | Create GM tensors and slice out this core's data blocks | SCALAR |
| 2 | `copy(copy_gm_to_l1)` | Copy whole A/B blocks from GM into L1 (one copy each) | MTE2 |
| 3 | `copy(copy_l1_to_l0a/l0b)` | Copy baseK slices from L1 into L0A/L0B | MTE1 |
| 4 | `mmad` | 16 rounds of matmul accumulation along K | M (Cube) |
| 5 | `copy(copy_l0c_to_gm)` | Copy the L0C result back to GM | FIXPIPE |

The implementation can be summarized as "whole-block copying + single-buffer serialization":

- **Layout organization**: GM tensors use the ND extended layout; A/B in L1, L0A, and L0C use the NZ fractal layout; L0B uses the ZN fractal layout; each `copy` automatically performs format conversion and derives copy parameters from source/destination layouts;
- **One-shot full load**: the MTE2 stage copies this core's two tiles A and B (512KB total) into the single L1 buffer in one shot, and GM is not touched again inside the K loop;
- **Single-buffer alternation**: inside the K loop, MTE1 copies one baseK slice into the single L0A/L0B buffer, and the next MTE1 may start only after mmad has consumed it;
- **Event-based ownership transfer**: all synchronization passes buffer ownership via `asc_lock`/`asc_unlock` event slots — MTE1 must wait for MTE2 to finish writing L1; mmad must wait for MTE1 to finish writing L0; the next MTE1 round must wait for the previous mmad to release L0; FIXPIPE must wait for all mmads to complete.

The overall scheme is shown in Figure 1: the left panel shows the data paths between storage levels and the single-buffer organization (slot 0/1/2 are event slots), and the right panel shows the corresponding execution structure — five pipeline stages relayed serially.

![Baseline implementation scheme](../figures/matmul/baseline_impl_scheme.png)

**Figure 1** Baseline implementation scheme: whole-block copying + single-buffer serial relay (left: data paths and buffer organization; right: execution structure sketch)

Logically this implementation is correct, but from a pipeline perspective it carries a structural cost: the five pipeline stages execute as a relay, and at any moment basically only one pipeline is busy. The measured data in §3 quantifies this cost.

## 2. Obtaining performance data

### 2.1 npu-compute and the PMU collection principle

npu-compute is the performance collection tool for Ascend NPUs: it runs the target program and, via hardware PMU (Performance Monitoring Unit) counters, collects active cycles, instruction counts, and memory access statistics for each execution pipeline, producing a `.npu-rep` report; after unpacking with `--import`, you get CSV/JSON result files organized by Section. The collection scope is chosen by Set/Section: a Set is a pre-combined collection of Sections for common analysis goals (e.g. `basic`, `full`), and a Section is one independently collectible group of metrics and result files.

One mechanism deserves special attention: PMU counter groups are limited, so the tool runs the program multiple times (replay) to collect different counter groups and merges them into one result. Two observable effects follow — in PipeTrace, some pipelines' (MTE2/Fixpipe in this case) single busy intervals are broadened relative to their true durations; and some busy intervals are skipped for missing endpoints (the terminal prints `skipped N incomplete intervals`). Hence this document's reading convention: **pipeline shape (serial/overlapped, relative timing) from PipeTrace; absolute durations from the PMU statistics in PipeUtilization** — the two corroborate each other.

This case uses the default `basic` set, whose three Sections each answer one question:

| Section | Question answered |
|---|---|
| `PipeUtilization` | Are the pipelines busy? (active time and ratios; which pipeline is the utilization bottleneck) |
| `Pipeline` (PipeTrace.json) | How are the pipelines arranged? (serial or overlapped; who waits for whom) |
| `Memory` | Is copying efficient? (data volume, average bandwidth, and bandwidth utilization) |

### 2.2 Collection commands and success criteria

The baseline and optimized versions are collected separately. Run `npu-compute --list-sets` to confirm the sets and their Section composition supported by the installed version: on the dav-3510 machine (CANN 9.3.0), the `basic` set contains 7 Sections including PipeUtilization, Pipeline, and Memory; `full` additionally contains ResourceConflictRatio.

```bash
# Confirm available sets (basic/full and their Section composition)
npu-compute --list-sets

# Collect: basic set; <executable> is the target program carrying the operator
# (run once each for the baseline and the optimized version)
npu-compute --set basic <executable>
# On successful collection the terminal prints:
# npu-compute: report= ./report_1792746473366_2b0120ea.npu-rep   (baseline)
# npu-compute: report= ./report_1792746580754_bea262bc.npu-rep   (optimized)

# Unpack the report
npu-compute --import ./report_1792746473366_2b0120ea.npu-rep
# On successful unpacking the terminal prints the actual unpack directory:
# npu-compute: unpacked= ./npu-compute-import-1792746888784-3334177-DUgrcP
```

During collection, the tool first initializes instrumentation and configures counters per Section; the target program then runs multiple times (replay) and results are merged. The `skipped N incomplete intervals` message is the phenomenon described in §2.1 — some busy intervals skipped for missing endpoints — and is expected behavior.

When unpacking, `--import` prints the unpack directory; the files inside correspond one-to-one with Table 4.

Collection succeeds when the exit code is 0, the terminal prints a `report=` path, and the report file exists; unpacking succeeds when the terminal prints an `unpacked=` path and the directory contains result files. Do **not** substitute the target program's own success message for these criteria — the `Open file failed` error the target program prints at the end comes from its result-comparison logic (no output files in the collection directory) and does not affect report generation; that is exactly why `report=`/`unpacked=` must be the criteria.

> The collections above were re-runs on dav-3510 while preparing this document, following exactly the same process as for the data analyzed here; the re-run 28-core means match the tables (e.g. baseline `aic_time` 10.01us vs 10.01us in Table 6, and the ratio sum likewise 0.88; differences are collection noise), so the conclusions in this document are reproducible.

**Table 4** Key result files in the unpack directory

| File | Contents | Use in this case |
|---|---|---|
| `PipeUtilization.csv` | Active time and active-cycle ratio per AIC/AIV pipeline (Cube, Scalar, MTE1, MTE2, Fixpipe, etc.) | Judge per-pipeline utilization and bottlenecks |
| `PipeTrace.json` | Busy-interval timeline per pipeline (`ts`/`dur`, in microseconds) | Observe serial/overlapped pipeline behavior |
| `Memory.csv` | Main memory/L1 access volume, average bandwidth, and bandwidth utilization | Judge whether copies are bursty and whether bandwidth saturates |
| `HardwareInfo.jsonl` | Host and Device hardware information | Confirm the run environment |

### 2.3 From PipeTrace.json to pipeline timeline figures

PipeTrace.json uses the Chrome Trace Event format: each busy interval is a `ph:"X"` event, with `ts`/`dur` as start and duration (microseconds), `name` as the pipeline name (MTE2/MTE1/CUBE/FIXP/SCALAR), and `pid` marking the core track (`group0.cubecore` etc. — per §2.1, each track corresponds to one replay sample). Two visualization routes follow:

- **Zero-code browsing**: drag PipeTrace.json into Chrome's `chrome://tracing` page or [Perfetto](https://ui.perfetto.dev) to interactively view each pipeline track's busy intervals — good for quickly confirming the pipeline shape;
- **Precise figures**: Figure 4 and Figure 8 are timeline Gantt charts drawn per track from PipeTrace.json — parse events, pick a coherent sampling track, and draw bars per interval; the drawn tracks match Table 7/Table 12.

The summary and overlap totals for the selected track are in Table 5; these numbers are the direct source of conclusions like "the timing between the first MTE1 interval and the MTE2 interval" and "MTE2∩CUBE overlap 2.43us" in §3.3 and §5.2:

**Table 5** Pipeline-timeline track summary and overlap totals (group0.cubecore sampling track, on-device measurement)

| Metric | Baseline | Optimized |
|---|---|---|
| Track event composition | MTE2×1, MTE1×16, CUBE×16, FIXP×1 | MTE2×3, MTE1×11, CUBE×5, FIXP×1 |
| MTE2/CUBE overlap duration | 0.00us | 2.43us |
| First MTE1 start time | 11.57us | 10.38us |
| MTE2 interval end time | 11.56us | 10.70us |
| First MTE1 vs. MTE2 timing | Starts after it ends (serial) | Starts mid-interval (0.31us early) |

### 2.4 Controlled-comparison methodology

For a performance comparison to be attributable, variable control is key. This case does three things:

1. **Same specification, same Tiling, same split**: the optimization only changes pipeline orchestration and nothing that affects computation or total copy volume, making "copy/compute volume unchanged" a verifiable conclusion (the byte-identical main-memory read volume of the two versions in §5.3 is one such proof);
2. **Same instrumentation basis**: both versions use the same collection set and instrumentation mechanism, so PMU-level systematic bias cancels in comparison;
3. **Accuracy first**: before any performance collection, both versions pass accuracy verification (`test pass!`), preventing "wrongly fast" results from polluting conclusions.

## 3. Analyzing the main bottlenecks

### 3.1 Analysis framework: pipeline ratios and time decomposition

Before reading the data, two interpretation methods used throughout.

**The ratio-sum criterion**. In `PipeUtilization`, each pipeline's `ratio` is "that pipeline's active cycles / the core's total cycles". One core can have multiple pipelines active in the same cycle, so the sum of ratios takes three typical forms:

- **Much less than 1**: there are many idle gaps between pipelines (sync waits, pipeline stalls);
- **Close to 1 with no overlap**: the pipelines relay tightly in series, at most one active at any moment — core time is approximately the sum of per-pipeline active times;
- **Greater than 1**: multiple pipelines must overlap in time, and the larger the value the fuller the overlap — direct evidence of successful software pipelining.

**The time-decomposition model**. A serially executed kernel takes approximately the sum of stages: `T_serial ≈ Σ T_stage`; under ideal software pipelining it converges to "fill + steady state + drain": `T_pipeline ≈ T_fill + max(T_stage) + T_drain`, with steady-state throughput decided by the slowest stage. Optimization is essentially converting the former into the latter, at the cost of buffer space and synchronization overhead.

Also, in `Memory`, distinguish **average bandwidth** (denominator: whole-core duration) from **active bandwidth** (denominator: pipeline active time): low average with high active bandwidth means copy capability is fine — the problem is that copy time is too concentrated; evidence of "serial copying", not "insufficient bandwidth".

### 3.2 PipeUtilization: per-pipeline utilization

PipeUtilization.csv has one row per core (28 AIC cores for this operator); a raw excerpt (AIC key columns only; AIV and other Section columns omitted):

```csv
block_id,sub_block_id,aic_time(us),aic_cube_time(us),aic_cube_ratio,aic_scalar_time(us),aic_scalar_ratio,aic_mte1_time(us),aic_mte1_ratio,aic_mte2_time(us),aic_mte2_ratio,aic_fixpipe_time(us),aic_fixpipe_ratio
0,cube0,10.175152,2.482424,0.243969,0.602424,0.059205,1.505455,0.147954,4.029697,0.396033,0.488485,0.048008
1,cube0,10.195152,2.482424,0.243491,0.647273,0.063488,1.505455,0.147664,3.683636,0.361313,0.500606,0.049102
...(28 rows total, one per AIC core)
```

The 28-core means and ratio sum are in Table 6 (data file `npu_results/baseline/PipeUtilization.csv`):

**Table 6** Baseline PipeUtilization.csv key fields (mean over 28 AIC data rows, on-device measurement)

| Metric | Value | Notes |
|---|---|---|
| `aic_time(us)` | 10.01 (min 9.75 / max 10.24) | Per-core total execution time |
| `aic_cube_time(us)` / `aic_cube_ratio` | 2.48 / 0.25 | Cube (mmad) pipeline active time and ratio |
| `aic_mte1_time(us)` / `aic_mte1_ratio` | 1.51 / 0.15 | MTE1 (L1→L0) pipeline |
| `aic_mte2_time(us)` / `aic_mte2_ratio` | 3.87 / 0.39 | MTE2 (GM→L1) pipeline, highest ratio |
| `aic_fixpipe_time(us)` / `aic_fixpipe_ratio` | 0.50 / 0.05 | FIXPIPE (L0C→GM) pipeline |
| `aic_scalar_time(us)` / `aic_scalar_ratio` | 0.47 / 0.05 | Scalar pipeline |
| Sum of pipeline ratios `sum(ratio)` | 0.88 | Close to 1 with no overlap — five stages relayed serially |

By the §3.1 criteria: the five pipelines' ratio sum is about **0.88**, close to 1 with no overlap — the stages relay tightly in series, and the per-core 10.01us is exactly the accumulation of "copy into L1 (3.87) + copy into L0 (1.51) + compute (2.48) + output (0.50) + scalar and gaps (about 1.65)". MTE2 is the single largest stage while the value-producing Cube compute is only 0.25. In time-decomposition terms: the baseline is in the `T_serial ≈ Σ T_stage` shape — a classic "pipeline never spun up".

![Baseline per-pipeline utilization raw data](../figures/matmul/base_pipe_utilization.png)

**Figure 2** Baseline PipeUtilization raw report (dav-3510 on-device, CANN 9.3.0, npu-compute compute-load analysis): per pipeline (Cube, Scalar, MTE1, MTE2, MTE3, Fixpipe) active time (us), active-cycle ratio, and active bandwidth (GB/s). The values are 28-AIC-core aggregates (e.g. `aic_time` 280.27us = per-core mean 10.01us × 28), same source as Table 6 and Table 8

This raw table expands Table 6's means into per-pipeline time, ratio, and bandwidth, revealing two baseline characteristics. **First, per-pipeline active bandwidth is not low**: MTE1 324.34GB/s, MTE2 126.08GB/s, Fixpipe 61.19GB/s — the copy hardware works at high bandwidth within its busy intervals, so the bottleneck is not "not enough bandwidth" but that copy time is too concentrated (§3.4 contrasts with whole-core-denominator average bandwidth). **Second, time and ratio are highly concentrated**: MTE2 active time 108.47us at ratio 0.39 is the largest of all stages, while the value-producing Cube is only 69.51us at 0.25; MTE3 is basically absent in this operator (0.03us, ratio 0.0001). Combined with `aic_total_cycles` 462448 (about 16789 cycles per core) and `aic_icache_miss_rate` 0, the baseline has no cache or fetch-efficiency problem — all time goes to serial waits in pipeline orchestration.

![Baseline profiling analysis report](../figures/matmul/base_profiling_analysis.png)

**Figure 3** Baseline profiling analysis report (dav-3510 on-device, CANN 9.3.0): the npu-compute unpacked report's profiling overview, aggregating per-pipeline active time/ratio and copy bandwidth; same source as Table 6 and Table 8

This report condenses the §3.2–§3.4 readings into one "health check", showing three baseline traits at a glance. **First, serial pipeline shape**: per-core `aic_time` mean 10.01us (min 9.75 / max 10.24), ratio sum 0.88 with no overlap — stages relay tightly, basically one pipeline busy at a time. **Second, compute waits for copying**: the value-producing Cube compute ratio is only 0.25, while MTE2 copying is 0.39, the largest single stage — compute capacity sits largely idle. **Third, copy time is overly concentrated**: main-memory reads 512.12KB, GM→L1 average bandwidth utilization about 30%, average read bandwidth 48.81GB/s — the copy hardware is not saturated; the 512KB of traffic is done in one burst. These three traits correspond to the three bottleneck conclusions of §3.5: serial pipelines, bursty copying, idle compute.

### 3.3 PipeTrace: pipeline timeline

A raw PipeTrace.json excerpt (first 4 events of the group0.cubecore track; `ts`/`dur` in microseconds, values as collected):

```json
{"cname":"yellow","dur":9.415757575757578,"name":"MTE2","ph":"X","pid":"group0.cubecore","tid":"MTE2","ts":2.148060606060606},
{"cname":"startup","dur":0.012727272727272698,"name":"SCALAR","ph":"X","pid":"group0.cubecore","tid":"SCALAR","ts":2.781393939393939},
{"cname":"thread_state_iowait","dur":0.09393939393939377,"name":"MTE1","ph":"X","pid":"group0.cubecore","tid":"MTE1","ts":11.569878787878789},
{"cname":"startup","dur":0.006666666666667709,"name":"SCALAR","ph":"X","pid":"group0.cubecore","tid":"SCALAR","ts":11.666242424242425}
```

Extracting the per-track event table and computing overlap and timing (overlap durations and first-MTE1 timing in Table 5), the baseline's key events are:

**Table 7** Baseline PipeTrace.json key events (group0.cubecore sampling track, on-device measurement)

| Pipeline | ts(us) | dur(us) | Meaning |
|---|---|---|---|
| MTE2 | 2.15 | 9.42* | Whole A/B block GM→L1 (512KB, one long copy) |
| SCALAR | 2.78 | 0.01 | Initialization, tensor and Layout construction |
| MTE1 | 11.57 | 0.09 | k=0: L1→L0A/L0B |
| CUBE | 11.68 | 0.24 | k=0: mmad |
| MTE1 | 11.89 | 0.09 | k=1 |
| CUBE | 12.00 | 0.24 | k=1 |
| ... | ... | ... | k=2–15: MTE1/CUBE alternate, 16 pairs total |
| FIXP | 16.66 | 6.29* | L0C→GM (waits for all mmads) |
| SCALAR | 22.95 | 0.11 | Final synchronization |

*Note: per the §2.1 sampling (replay) effect, the absolute duration of single MTE2/Fixpipe busy intervals is broadened relative to the PMU statistics (3.87us/0.50us); this table judges pipeline shape from relative timing between intervals, with durations taken from the PMU statistics in Table 6.

![Baseline pipeline timeline](../figures/matmul/baseline_pipeline_timeline.png)

**Figure 4** Baseline pipeline timeline (npu-compute PipeTrace, group0.cubecore sampling track, events matching Table 7; MTE2/Fixpipe interval durations include sampling broadening)

The Figure 4 timeline gives two pieces of structural evidence:

- **MTE2 and compute are fully serial**: the single MTE2 busy interval ends at 11.56us and the first MTE1 event starts at 11.57us — computation strictly waits for the whole-block copy to finish; MTE1/CUBE are completely idle during MTE2, and MTE2/CUBE overlap is 0. This is the direct consequence of "one-shot 512KB full load": there is nothing to compute while the copy is running;
- **Inside the K loop, MTE1 and CUBE alternate**: the 16 MTE1/CUBE pairs butt head-to-tail with total overlap of only about 0.32us (hardware pipeline stitching of adjacent instructions). This is inevitable with single L0 buffers — round i+1's copy can only start after round i's mmad releases L0; "copy then compute" alternates every round.

### 3.4 Memory: copy bandwidth distribution

**Table 8** Baseline Memory.csv key fields (28-core mean, on-device measurement)

| Metric | Value | Notes |
|---|---|---|
| `read_main_memory_datas(KB)` | 512.12 | Per-core main-memory reads (A+B, matches theory) |
| `aic_main_mem_read_bw(GB/s)` | 48.81 | Average read bandwidth (whole-core duration denominator) |
| `GM_to_L1_bw_usage_rate(%)` | 29.99 | GM→L1 average bandwidth utilization |
| `L0C_to_GM_bw_usage_rate(%)` | 2.34 | L0C→GM average bandwidth utilization |

Reading per §3.1's bandwidth convention: GM→L1 average utilization is about 30%, while copy volume over MTE2 active time gives an active-period bandwidth of about 512KB / 3.87us ≈ 132GB/s — active bandwidth is not low but average utilization is not high, meaning copy capability is not saturated; the problem is that the 512KB of traffic completes in one burst up front while MTE2 sits idle afterward. A classic "serial copy" rather than "insufficient bandwidth" shape.

### 3.5 Bottleneck conclusions and characterization

Synthesizing the three data classes, the baseline's bottlenecks are characterized as three items:

1. **Serial pipeline shape**: ratio sum 0.88 with no overlap, per-core time equals the sum of stages, Cube compute ratio only 0.25 — compute capacity sits largely idle;
2. **Bursty copying**: MTE2's single 512KB copy forms the only long busy interval, leaving compute nothing to do while it runs; average bandwidth utilization about 30%;
3. **Alternating waits inside the loop**: single L0 buffers make MTE1 and mmad alternate at base-block granularity, unable to overlap.

The machine-balance angle adds a quantitative view: this operator's per-core compute-to-GM→L1-copy time ratio is about 2.48/3.87 ≈ **0.64** — compute is faster than copying. That means even with the pipeline fully spun up, the steady-state rhythm is dictated by copying (MTE2): a memory-bound workload. And the arithmetic intensity of about 66 FLOP per byte says the problem is not "too little data starving compute" but "data arrival rhythm lagging compute". The optimization direction is thus clear: **not to reduce total copy volume, but to overlap copying with computation in time**.

## 4. Designing the optimization

The three bottleneck conclusions of §3.5 map one-to-one onto this chapter's means: **L1-level double buffering** removes the GM→L1 copy's blockage of compute (the dependency face of bottleneck 2); **L0-level double buffering** removes the MTE1/mmad alternation inside the K loop (bottleneck 3); **multi-base-block copying** splits the 512KB burst into 8 groups of 64KB, shortening the pipeline fill period (the copy shape of bottleneck 2 itself). Bottleneck 1 is the overall symptom of serial execution, resolved jointly by both means. The two are also hard-coupled: L1 double buffering uses base-block groups as copy units — without blocking, two whole-block buffers totaling 1024KB would exceed L1 capacity — so blocking is not just a tuning choice but the precondition that makes L1 double buffering feasible.

### 4.1 Software pipelining: double buffering removes dependency waits

With single buffering, the same buffer is both the producer's write target and the consumer's read source, forcing a "write → read → write again" relay; the buffer becomes a synchronization point between pipelines — the root of serialization. Double buffering (Ping/Pong) splits the buffer in two: the producer writes Ping while the consumer reads Pong, swapping roles periodically — at the cost of doubled buffer space, "mutually exclusive access to a shared resource" becomes "parallel access to independent resources". This is the classic software-pipelining idea: let the data flows of different iteration stages overlap in time.

With double buffering, kernel time shifts from `T_serial ≈ Σ T_stage` to:

```text
T_pipeline ≈ T_fill + max(T_stage) + T_drain
```

where `T_fill` is the fill period before the first block's data reaches L0 (only copying is busy), `T_drain` is the drain period of the last block's compute and output, and steady-state throughput is decided by the slowest stage. For this operator, the "slowest stage" per §3.5's balance analysis should be MTE2 — ideally, MTE1 and mmad execution time is fully hidden under MTE2 copying.

This case applies double buffering at **two levels**, both indispensable:

- **L1 level (A/B tile buffers)**: removes the dependency between "GM→L1 copying" and "L1→L0 copying + compute", letting the next group's copy-in run parallel with the current group's consumption — without it, MTE2's long copy always stands before compute;
- **L0 level (L0A/L0B buffers)**: removes the MTE1/mmad alternation inside the K loop — with only L1 double buffering, MTE2 can overlap compute, but inside the loop it's still "copy a slice, compute a slice"; L0 double buffering lets slice j+1's copy-in proceed while slice j's mmad runs.

### 4.2 Multi-base-block copying: load spreading and staggering of the copy pipeline

Double buffering answers "can it overlap"; multi-base-block copying decides "how well it overlaps".

The baseline treats 512KB as one copy burst, with two direct consequences: first, MTE2's busy time is highly concentrated and the fill period (`T_fill`) is stretched — even though only the first baseK slice is needed to start, the whole block must finish copying, delaying compute by the entire copy time (in Figure 4, the first MTE1 immediately follows the MTE2 interval's end for exactly this reason); second, L1 must hold the whole block, raising space cost and making L1-level double buffering infeasible — two whole-block buffers would exceed L1.

Multi-base-block copying splits the whole-block GM→L1 copy along K into multiple **base-block groups**: this case takes `step_k=2`, each group containing one A (128×128) and one B (128×128) base block, 64KB total, with 8 groups along K, copied in Ping/Pong alternation. The gains come from three sides:

- **Staggering**: copy traffic is spread evenly over time — 8 shorter copies interleave with compute instead of one long copy monopolizing the front;
- **Shorter fill period**: compute can start once the first 64KB group arrives; `T_fill` shrinks from "the whole 512KB copy time" to "one 64KB group's copy time", about 1/8;
- **Lower L1 residency**: only "current group + next group" need to be held, cutting L1 occupancy from 512KB to 128KB — blocking actually saves on-chip storage.

Copy granularity is a trade-off: finer granularity brings more overlap opportunities and a shorter fill period, but more copy instructions and synchronizations, with per-instruction issue overhead taking a larger share; coarser granularity is the reverse. `step_k` should be chosen so that per-group copy time roughly matches per-group compute time (here, about 0.48us copy vs. 0.47us compute); too fine amplifies overhead, too coarse wastes overlap windows.

### 4.3 Memory budget

**Table 9** Per-core buffer budget (fp16; L0C accumulates in fp32)

| Buffer | Baseline (single) | Optimized (double) |
|---|---|---|
| L1 A | 128×1024×2B = 256KB | 2 × (128×128×2B) = 64KB |
| L1 B | 1024×128×2B = 256KB | 2 × (128×128×2B) = 64KB |
| L1 total | 512KB | 128KB |
| L0A | 128×64×2B = 16KB | 2 × 16KB = 32KB |
| L0B | 64×128×2B = 16KB | 2 × 16KB = 32KB |
| L0C | 128×128×4B = 64KB | 64KB (unchanged) |

Double buffering did not increase L1 occupancy — it dropped from 512KB to 128KB; L0A/L0B doubled yet stay within capacity, and the L1 savings leave headroom for fused operators or larger `step_k`. Complete this budget table before any double-buffering refactor — it is the hard constraint of pipeline optimization.

### 4.4 Pipeline orchestration: ownership rotation of event slots

The optimized kernel's orchestration rule is clearest described as "buffer ownership": each buffer level is guarded by a pair of event slots (one per Ping/Pong); the producer locks before writing and unlocks after; the consumer locks before reading and unlocks to return the buffer — the slot acts as a cross-pipeline semaphore. The rotation rules for the two buffer levels:

**Table 10** Buffer ownership rotation rules

| Buffer | Producer → consumer | Ownership transfer rule |
|---|---|---|
| L1 group buffers (Ping/Pong) | MTE2 → MTE1 | Group head: MTE1 locks and waits for MTE2 to finish writing the group; after the last base block of the group's copy is issued, MTE1 unlocks and returns it — the buffer may then be written with the data of the **group after next** |
| L0A/L0B (Ping/Pong) | MTE1 → M | MTE1 unlocks for mmad as soon as it finishes writing; mmad unlocks when done — the buffer may then be written with the **block after next** |
| L0C | M → FIXPIPE | Locked for the whole K accumulation, returned to FIXPIPE for output after the loop |

"Group after next / block after next" is Ping/Pong interval reuse: group i writes Ping, group i+1 writes Pong, group i+2 uses Ping again — the writer must wait for the consumer to release, naturally forming "copy group i+1 ∥ consume group i" and "copy-in block j+1 ∥ compute block j" overlaps.

Prefetch happens at three points, jointly keeping the pipeline rolling from the start:

1. **Before the loop**, prefetch group 0 (into Ping);
2. **When block 0's compute is issued**, Pong has no consumer yet — directly prefetch group 1;
3. Thereafter, **whenever the current group's last base block's L1→L0 copy is issued**, the group's L1 buffer is nearly consumed, triggering prefetch of the next group (into the other buffer).

Rationale for the key design decisions:

- **`step_k=2`, not larger**: a 64KB group keeps L1 double-buffered total at 128KB, a comfortable budget; a larger `step_k` reduces instruction and sync counts but raises first-group fill latency and L1 residency, and per-group copy time would exceed per-group compute time by more, worsening the hiding;
- **No change to baseM/baseN/baseK or core count**: control variables so the gain is attributable to pipeline orchestration;
- **No triple buffering**: two-level double buffering already gives MTE2/MTE1/M pairwise overlap conditions; the marginal gain of a third buffer is mainly tolerance of copy jitter, at the cost of more L1 residency and slot synchronization.

The optimized version's overall scheme is Figure 5: the left panel shows the two-level Ping/Pong buffer organization and data paths; the right panel shows the K-direction base-block-group copying and two-level pipeline overlap — buffer sizes match Table 9's budget, and slot rotation and prefetch cadence match Table 10's rules item by item.

![Optimized implementation scheme](../figures/matmul/optimized_impl_scheme.png)

**Figure 5** Optimized implementation scheme: multi-base-block group copying + L1/L0 two-level double buffering (left: data paths and buffer organization; right: K-direction blocking and pipeline-overlap sketch; time axis not to scale)

### 4.5 Theoretical gain estimate

Taking §3.2's PMU statistics as input into `T_pipeline ≈ T_fill + max(T_stage) + T_drain` (ignoring granularity and sync overhead):

- `T_fill` ≈ first-group copy ≈ 3.87/8 ≈ 0.48us;
- Steady state ≈ max(remaining MTE2 ≈ 7×0.48 = 3.4us, compute chain ≈ CUBE 2.48 + one MTE1 0.09 ≈ 2.6us) ≈ 3.4us — the copy side is longer, confirming §3.5's balance analysis;
- `T_drain` ≈ FIXPIPE 0.50us, plus about 1–1.5us of scalar and fixed overhead.

The estimated ideal time is about **5.4–6.4us**, a theoretical ceiling of roughly **40%–50%** off the baseline's 10.01us. The actual gain must fall below this ceiling: the issue overhead of MTE2 instructions growing from 2 to 16 after blocking, scalar overhead of event synchronization, and instrumentation overhead amplified at finer instruction granularity all eat into it. Chapter 5 tests this estimate against measured data.

## 5. Verifying the optimization's performance gain

The optimized version is collected and unpacked the same way, compared against the baseline with identical operator specification and Tiling. Per-pipeline means and the ratio sum are in Table 11 (data file `npu_results/optimized/PipeUtilization.csv`).

### 5.1 Post-optimization per-pipeline utilization

**Table 11** Optimized PipeUtilization.csv key fields (mean over 28 AIC data rows, on-device measurement)

| Metric | Value | Notes |
|---|---|---|
| `aic_time(us)` | 6.30 (min 6.02 / max 6.75) | Per-core total time, down 37.0% from baseline |
| `aic_cube_time(us)` / `aic_cube_ratio` | 2.48 / 0.39 | Compute unchanged (identical to baseline); ratio up |
| `aic_mte1_time(us)` / `aic_mte1_ratio` | 1.70 / 0.27 | More instructions (finer copy granularity); active time slightly up |
| `aic_mte2_time(us)` / `aic_mte2_ratio` | 4.80 / 0.76 | 8-group blocked copies (2→16 instructions) are slightly less efficient per segment, but now hidden under compute |
| `aic_fixpipe_time(us)` / `aic_fixpipe_ratio` | 0.50 / 0.08 | Output volume halved (128×256→128×128); comparable to baseline |
| `aic_scalar_time(us)` / `aic_scalar_ratio` | 0.77 / 0.12 | More pipeline-issue instructions |

By the §3.1 criteria: the ratio sum rises from 0.88 to **1.63 (greater than 1)** — the per-core total (6.30us) is now less than the sum of per-pipeline active times (about 10.3us), so "next-group copy, L1→L0 copy, and mmad compute" must overlap in time: software pipelining holds.

![Optimized per-pipeline utilization raw data](../figures/matmul/opt_pipe_utilization.png)

**Figure 6** Optimized PipeUtilization raw report (dav-3510 on-device, CANN 9.3.0, npu-compute compute-load analysis): same-format per-pipeline table as Figure 2 (28-core aggregates; e.g. `aic_time` 176.46us = per-core mean 6.30us × 28)

Comparing Figure 6 with Figure 2 item by item makes the optimization's effect on bandwidth and ratios clear. **First, total time and cycle count drop sharply**: `aic_time` falls from 280.27us to 176.46us (**-37.0%**), and `aic_total_cycles` from 462448 to 291163 (about 16789 → 10400 cycles per core), consistent with Table 11. **Second, the ratio structure shifts up across the board**: from 0.25/0.05/0.15/0.39/0.05 (Cube/Scalar/MTE1/MTE2/Fixpipe) to 0.39/0.12/0.27/0.76/0.08, and the ratio sum from 0.88 to 1.63 — multiple pipeline stages are simultaneously active within the same cycles; the serial structure is broken. **Third, active bandwidth dips slightly but stays ample**: MTE1 324.34→287.77GB/s, MTE2 126.08→101.70GB/s, Fixpipe 61.19→60.74GB/s — after blocking, each copy instruction moves less data and inter-instruction issue gaps dilute per-segment active bandwidth, but copying is now hidden under compute (§5.4) and no longer a new bottleneck.

![Optimized profiling analysis report](../figures/matmul/opt_profiling_analysis.png)

**Figure 7** Optimized profiling analysis report (dav-3510 on-device, CANN 9.3.0): same-format profiling overview as Figure 3, showing post-optimization pipeline ratios and copy bandwidth changes

Compared with Figure 3 in the same format, the report reads off three post-optimization changes directly. **First, pipelines went from serial to overlapped**: per-core `aic_time` mean drops from 10.01us to 6.30us (**-37.0%**) and the ratio sum rises to 1.63 — per-core total is now less than the sum of active times; multiple stages overlap in time. **Second, compute is no longer blocked by copying**: Cube's ratio rises from 0.25 to 0.39 and MTE2's from 0.39 to 0.76 — with copy and compute overlapped, each stage's relative active time naturally rises, and MTE2's long copy no longer stands ahead of compute. **Third, the gain comes from orchestration, not less copying**: main-memory reads remain 512.12KB (byte-identical), average read bandwidth rises from 48.81GB/s to 77.58GB/s (+59.0%), and GM→L1 average utilization from 29.99% to 47.66% — the same data volume completes in less time; the gain comes entirely from better pipeline orchestration.

### 5.2 Post-optimization pipeline timeline

**Table 12** Optimized PipeTrace.json key events (group0.cubecore sampling track, on-device measurement)

| Pipeline | ts(us) | dur(us) | Meaning |
|---|---|---|---|
| MTE2 | 2.10 | 8.60* | 8 groups × 64KB Ping/Pong copies (interval includes sampling broadening and inter-group gaps; merged into 3 segments on this track) |
| SCALAR | 3.24 | 0.54 | Initialization, pipeline issue |
| MTE1 | 10.38 | 0.33 | k=0: L1→L0 (**starts mid-MTE2-interval**) |
| CUBE | 10.57 | 0.70 | k=0–2: consecutive merged mmads, overlapping the MTE1 interval |
| MTE2 | 10.71 | 2.00 | Copy segment 2 (prefetch of later groups) |
| MTE1 | 11.34 | 0.32 | k=3: L1→L0 |
| CUBE | 11.51 | 0.70 | k=3–4: merged mmads, still inside the MTE2 interval |
| MTE2 | 12.73 | 1.26 | Copy segment 3 (last groups) |
| MTE1 | 12.79 | 0.09 | k=7: waiting for the last copy segment |
| CUBE | 12.58 | 0.71 | k=6–7: merged mmads |
| MTE1 | 13.46 | 0.26 | k=9: L1→L0 |
| CUBE | 13.64 | 0.39 | k=8–11: merged mmads |
| CUBE | 14.10 | 0.39 | k=12–15: final merged mmads |
| FIXP | 14.47 | 6.42* | L0C→GM, butting against the last CUBE interval |
| SCALAR | 20.89 | 0.11 | Final synchronization |

*Note: as in Table 7, MTE2/Fixpipe absolute durations include sampling broadening; adjacent same-type events are merged into one interval when continuously busy (e.g. the 0.70us CUBE interval covers several base-block mmads).

![Optimized pipeline timeline](../figures/matmul/optimized_pipeline_timeline.png)

**Figure 8** Optimized pipeline timeline (npu-compute PipeTrace, group0.cubecore sampling track, events matching Table 12; adjacent same-type busy intervals merged; MTE2/Fixpipe durations include sampling broadening)

The Figure 8 timeline maps to Table 10's orchestration rules item by item:

- **Compute no longer waits for the whole-block copy**: in the baseline, the first MTE1 appears 0.01us after the MTE2 interval ends (11.57 vs 11.56, strictly serial); after optimization the first MTE1 (10.38us) starts mid-interval, about 0.31us before it ends — as soon as the first 64KB group is in place, compute starts, and the remaining 7 groups copy in parallel. This is `T_fill` shrinking from "whole-block copy time" to "one group's copy time" made visible;
- **MTE2/CUBE overlap grows from 0 to 2.43us**: of the 5 CUBE intervals, the first 4 overlap MTE2 busy intervals — the "staggering" effect of multi-base-block copying is visible;
- **MTE1 and CUBE overlap via L0 double buffering**: each MTE1/CUBE pair overlaps by about 0.1us (e.g. MTE1 10.38–10.71 and CUBE 10.57–11.27 overlap by about 0.14us) — adjacent base blocks' "copy into L0" and "mmad compute" run simultaneously, with total overlap growing from the baseline's 0.32us to 1.27us.

### 5.3 Before/after comparison

**Table 13** Key metrics before and after (28-core means, on-device measurement)

| Metric | Baseline | Optimized | Change |
|---|---|---|---|
| `aic_time` (us) | 10.01 | 6.30 | **-37.0%** |
| `aic_time` median (us) | 10.02 | 6.30 | -37.1% |
| `aic_cube_ratio` | 0.25 | 0.39 | Compute pipeline ratio up |
| `aic_mte2_ratio` | 0.39 | 0.76 | Copying hidden under compute |
| Sum of pipeline ratios | 0.88 (serial) | 1.63 (overlapped) | Pipeline parallelism markedly up |
| `read_main_memory_datas(KB)` | 512.12 | 512.12 | Identical (total copy volume unchanged) |
| `aic_main_mem_read_bw(GB/s)` | 48.81 | 77.58 | +59.0% (same data in less time) |
| `GM_to_L1_bw_usage_rate(%)` | 29.99 | 47.66 | Copying spread more evenly over time |

The statistics of the three "invariants" are in Table 14:

**Table 14** Invariant checks and bandwidth derivation (28-core means, on-device measurement)

| Check item | Baseline | Optimized | Conclusion |
|---|---|---|---|
| `read_main_memory_datas(KB)` | 512.12 | 512.12 | Identical per core (total copy volume unchanged) |
| `aic_cube_time(us)` | 2.48 | 2.48 | Identical (compute volume unchanged) |
| `aic_main_mem_read_bw(GB/s)` | 48.81 | 77.58 | **+59.0%** |
| MTE2 active-period bandwidth (GB/s) | ≈132 | ≈107 | = mean read volume / `aic_mte2_time`; see also §3.4 |

The three "invariants" provide hard evidence for attribution: main-memory reads byte-identical (copy volume unchanged), Cube active time identical (compute unchanged), and L1 occupancy actually down — **the entire gain comes from pipeline overlap**, i.e. converting `T_serial ≈ Σ T_stage` into `T_fill + max + T_drain`.

### 5.4 Measurement vs. the theoretical model

The measured -37.0% is below the 40%–50% ceiling estimated in §4.5, but the gap is explainable. The main loss item is MTE2 active time rising from 3.87us to 4.80us: blocking grows copy instructions from 2 to 16, stacking per-instruction issue overhead with instrumentation counter overhead, and the finer copy granularity lowers per-segment effective bandwidth. Plugging that back into the model: the steady state is max(remaining MTE2, compute chain); with the MTE2 side up to about 4.2us it again becomes the clear short board, moving the ideal estimate to about 6us — matching the measured 6.30us. One can say **the optimized operator entered a deeper MTE2-bound state** (`aic_mte2_ratio` at 0.76 corroborates), the marginal gain of pipeline overlap is mostly exhausted, and further optimization must target copying itself — e.g. larger `step_k` or adjusted `base_k` to cut instruction counts and raise per-copy effective bandwidth.

This also confirms §3.5's balance analysis: for a workload with a compute/copy time ratio of only 0.64, pipeline optimization "flattens" the timeline, but the ceiling is set by copy capability.

### 5.5 Accuracy verification

The optimized version passed accuracy verification both in dav-3510 simulation mode and on the physical machine (npu mode): output vs. golden data has error rate 0.0000 (`test pass!`). Double buffering and slot synchronization only change data arrival timing, not the numerical path (L0C still accumulates in fp32 round by round); the accuracy result matches expectations.

## 6. Summary

Starting from a plain multi-core-split Tensor API Matmul baseline, this case used npu-compute's PipeUtilization, PipeTrace, and Memory data to locate the bottlenecks — "five serial pipeline stages, oversized single MTE2 copies, low Cube utilization" — and applied **multi-base-block copying** (K-direction blocking, staggering the copy pipeline) plus **double buffering** (L1/L0 full-level double buffering, event-slot synchronization). On dav-3510 hardware, the per-core `aic_time` mean dropped from 10.01us to 6.30us (**-37.0%**), the pipeline ratio sum rose from 0.88 to 1.63 (above 1), and MTE2/CUBE overlap grew from 0 to 2.43us.

It is worth emphasizing that this optimization **scaled up both parallelism and problem size simultaneously**, widening the relative gain:

- **Multi-core split grew from 16 to 28 cores**: a dav-3510 (Ascend 950PR) card has 28 physical Cube cores; both versions moved from the 4×4=16-block split to 4×7=28 blocks, using all physical cores — a 75% parallelism increase (N adjusted from 1024 to 896=7×128 to fit 28 cores);
- **K doubled to amplify copy exposure**: the input spec went from m=512×k=512×n=1024 to m=512×k=1024×n=896, and the base block from 128×64×256 to 128×64×128, raising per-core GM→L1 copy volume from 384KB to 512KB (+33%) — the time Double Buffering hides is a larger share;
- **The speedup rose accordingly**: the optimization's speedup over the baseline grew from about **1.19x** in the 16-core scheme to **1.59x** in this 28-core scheme (-37.0% vs. the original -13.2%). The controlled variables are unchanged — both versions still share the same specification, Tiling, and split, so the performance difference is fully attributable to pipeline orchestration.

Three practices proved critical during the process, worth recording separately:

- **Criteria before data**: the ratio sum (<1 gaps / ≈1 serial / >1 overlapped) and the time-decomposition model (`Σ T_stage` vs `T_fill + max + T_drain`) form the quick-read entry for pipeline shape; separating average from active bandwidth distinguishes "insufficient bandwidth" from "serial copying";
- **Invariant-anchored attribution**: keep total copy volume, compute volume, and Tiling unchanged, then use invariants like "reads byte-identical, Cube time identical" to prove the gain comes from pipeline overlap rather than less work;
- **Estimate the ceiling first, then explain the gap**: before the refactor, estimate the gain ceiling with the steady-state model (40%–50% here); the gap between measurement (-37.0%) and ceiling is then explained by instruction granularity, synchronization, and instrumentation overhead — avoiding "tune, measure, believe".

Applicability and trade-offs:

- K must divide evenly (here K/(baseK×stepK) = 1024/(64×2) = 8; non-even cases need tail-block handling);
- Double buffering doubles L0A/L0B occupancy and L1 must hold two base-block groups — verify each level against **Table 9** before starting; in this case L1 occupancy actually fell;
- Event-slot synchronization adds a little Scalar overhead, amplified when base-block groups are cut too fine; a small `step_k` sweep is recommended;
- For compute-bound workloads with compute/copy time ratio significantly above 1, copying can be fully hidden and this scheme gains more; for ratios near or below 1 (0.64 here), pipeline optimization shifts the bottleneck to copy bandwidth, and bandwidth-side measures are needed to continue.

Further optimization directions:

- Assign multiple output base blocks per core (multi-block in M/N) so the previous block's FIXPIPE overlaps the next block's MTE2/M compute, amortizing the serial FIXPIPE stage;
- For the post-optimization MTE2-bound steady state, enlarge `step_k` or adjust `base_k` to cut copy instruction counts and raise per-copy effective bandwidth.

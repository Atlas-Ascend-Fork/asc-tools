# npu-compute Command-Line Usage

## Overview

<!-- Documentation maintenance. This page is the single command-line entry for the user guide. Keep environment preparation, collection, unpacking, constraints, and diagnostics here. -->

`npu-compute` analyzes NPU application performance. It runs the target program, collects the selected metrics, and reports Kernel performance data to help identify operator bottlenecks.

By default, the tool saves results as a `.npu-rep` report. Open it in a visualization tool or unpack it with `--import`. See [Performance Data Collection](#performance-data-collection) and [Viewing Reports](#viewing-reports).

### Replay Modes

<!--
Documentation maintenance.
Describe the replay unit separately from the result granularity. Both modes report data for individual Kernel invocations.
Describe the two mechanisms in parallel. The kernel mode reruns the target Kernel as needed. The application mode collects communication data during one application run.
Write `kernel` mode and `application` mode for replay. Use Kernel for a device function.
Omit the current number of collection passes in the overview. Verify current support against the CLI implementation and tests.
-->

Hardware limits how many metrics can be collected in a single Kernel execution. When the selected metrics require multiple passes, the tool collects them across replays. Both replay modes report performance data for individual Kernel invocations.

- `kernel` mode (default) analyzes one or more business Kernel launches in one process and replays each selected launch separately.
- `application` mode analyzes compute, communication, and their overlap. It currently collects communication data only and records multiple Kernel invocations and communication activity during one application run.

### Metrics

`npu-compute` groups the available performance metrics by category into Sections. A predefined Set lets you select several commonly used Sections together.

The following Sections are supported.

<!-- Documentation maintenance. Sort Sections by name and list their data, Set membership, and replay mode. Use a dash for Sections without a Set. Table rows do not need separate anchors. -->

| Section                                                              | Description                                                                                                                                                   | Set             | Supported replay mode |
| :------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------------------------------------------------------------ | :-------------- | :-------------------- |
|  `ArithmeticUtilization` | Cube FP/INT instruction counts and Cube/Vector active cycle ratios.                                                                                           | `basic`, `full` | `kernel` mode         |
|  `Communication`                 | Communication and compute timelines, with communication duration and compute–communication overlap metrics.                                                   | -               | `application` mode    |
|  `L2Cache`                             | L2 Cache access data.                                                                                                                                         | `basic`, `full` | `kernel` mode         |
|  `Memory`                               | Starts with main-memory traffic and summarizes AIC and AIV main-memory, L1, and cross-level transfer data with transfer-instruction metrics. Its UB fields focus on the GM-to-UB path and do not include local Vector-to-UB bandwidth. | `basic`, `full` | `kernel` mode         |
|  `MemoryL0`                           | Read and write bandwidth for Cube-side L0A, L0B, and L0C paths, for analyzing L0 supply and result writeback in matrix computation.                              | `basic`, `full` | `kernel` mode         |
|  `MemoryUB`                           | AIV-side UB bandwidth for local Vector-to-UB reads and writes and GM-to-UB transfers, for analyzing UB supply, reuse, and writeback in vector computation.       | `basic`, `full` | `kernel` mode         |
|  `Occupancy`                         | SIMT Warp activity timeline, written to `SimtWarpOccupancy.json`.                                                                                             | `full`          | `kernel` mode         |
|  `OverheadStat`                   | Collects timestamps to measure the time from when STARS starts scheduling a task until the AI Core starts executing the kernel.          | `basic`, `full` | `kernel` mode         |
|  `Pipeline`                           | Pipeline timeline data, written to `PipeTrace.json`.                                                                                                          | `basic`, `full` | `kernel` mode         |
|  `PipeUtilization`             | Compute and pipeline utilization data, with [data dependencies](reports/metric_files/pipe_utilization.md) for some active bandwidth metrics. | `basic`, `full` | `kernel` mode         |
|  `PmSampling`                       | Sampled SIMT instruction addresses and state counts, plus disassembly and function and inline information for sampled addresses.                              | `full`          | `kernel` mode         |
|  `ResourceConflictRatio` | Pipeline wait ratios and Vector resource conflict ratios.                                                                                                     | `full`          | `kernel` mode         |
|  `Roofline`                           | Theoretical compute throughput and bandwidth, plus Kernel operation counts, memory traffic, and duration.                                                     | `full`          | `kernel` mode         |
|  `SourceCounter`                 | Instruction execution counts, SIMT active thread execution counts, SIMT GM Pattern, and UB bank conflicts for SIMT and SIMD VF instructions.                  | `full`          | `kernel` mode         |

`Communication` does not belong to a Set.

`Memory` and `MemoryUB` can both contain GM-to-UB data, but they serve different purposes. Use `Memory` for overall operator traffic, main-memory and L1 paths, and transfer-instruction activity. Use `MemoryUB` when you need to distinguish local Vector-to-UB access or analyze AIV-side UB supply and writeback in more detail. `MemoryL0` covers Cube-side L0 paths separately.

Each Section currently supports one replay mode. Use the mode listed in the table. You can omit `--replay-mode` for Sections that use the default `kernel` mode.

See [Section collection constraints](#section-collection-constraints) for collection requirements and how the tool handles missing data. For field definitions and calculations, see [Performance Data](reports/reports.md).

For the SIMT data each Section can currently collect and where it appears in the reports, see [SIMT Performance Data](reports/metric_files/simt_performance_data.md).

## Environment Preparation

Refer to [Quick Start](../00_quick_start.md) to prepare the environment. Before use, install a CANN package that matches the target NPU and driver, and run the following command to set the environment variables:

```bash
source ${INSTALL_DIR}/set_env.sh
```

> [!NOTE]
> Replace `${INSTALL_DIR}` with the directory where the CANN software is installed. For a root installation, the default installation path is `/usr/local/Ascend/cann`.

## Getting Started

Check that your program meets the [constraints](#constraints). Replace `./application` with the path to your program and run the following command to collect performance data.

```bash
npu-compute ./application
```

After a successful collection, the tool saves a `.npu-rep` report in the current directory and prints its path.

```text
npu-compute: report= <report-path>
```

You can [open the report in a visualization tool](#viewing-reports). To inspect the raw data, replace `./profile.npu-rep` with the report path printed above and run the following command.

```bash
npu-compute --import ./profile.npu-rep
```

The tool creates a subdirectory in the current directory and prints its path after `unpacked=`. Open `summary.jsonl` in that subdirectory to view the performance summary. To choose a different destination, see [Unpacking a Report](#unpacking-a-report).

## Command Format and Options

> [!NOTE]
> Replace values enclosed in angle brackets `<>`.<br>
> Items enclosed in square brackets `[]` are optional.

<!-- Documentation maintenance. Group commands and options by usage. Use descriptive placeholders and keep allowed values, defaults, and constraints in the description column. Verify them against the CLI implementation and tests. -->

Choose one operation per command from the sections below. You can list available metrics, collect performance data, or unpack a report.

Use `-h` or `--help` on its own or with other tool options to display help. The tool still reports option parsing errors when displaying help.

### Show Help

```text
npu-compute <option>
```

| Option syntax | Repeatable | Description |
| :--- | :--- | :--- |
| `-h`, `--help` | Yes | Displays command usage and options. |

### List Available Metrics

```text
npu-compute <option>
```

| Option syntax | Repeatable | Description |
| :--- | :--- | :--- |
| `--list-sections` | No | Lists supported Section names. |
| `--list-sets` | No | Lists supported Sets and the Sections in each Set. |

Use either `--list-sections` or `--list-sets` by itself.

### Collect Performance Data

```text
npu-compute [options] [--] <program> [program-arguments]
```

| Placeholder | Description |
| :--- | :--- |
| `[options]` | Collection options listed below. Place them before the target program. |
| `[--]` | Optional separator before the target program. Required if the program name starts with `-`. |
| `<program>` | Target program. Use an absolute path, a relative path, or a command name. If you use a command name, the program must be discoverable through `PATH`. |
| `[program-arguments]` | Arguments for the target program. The tool passes everything after the program to it unchanged. |

| Option syntax | Repeatable | Description |
| :--- | :--- | :--- |
| `--section <section-name>` | Yes | Selects a Section to collect.<br>Specify a case-sensitive Section name. Run `npu-compute --list-sections` or see [Metrics](#metrics) for supported names. Repeat `--section` for each group, as in `--section Memory --section L2Cache`. |
| `--set <set-name>` | Yes | Selects a predefined Set of Sections to collect. This is equivalent to selecting each Section in the Set with `--section`.<br>Accepted values: `basic`, `full`. Names are case-sensitive.<br>In `kernel` mode, `basic` is the default if neither `--set` nor `--section` is specified. |
| `--replay-mode <mode>` | No | Selects how the tool replays the workload.<br>Accepted values: `kernel`, `application`. Default: `kernel`.<br>In `application` mode, select only `--section Communication`. See [Replay Modes](#replay-modes). |
| `--cache-control <mode>` | No | Controls L2 cache flushing before replay. The default is `all`. Specify `none` to skip L2 cache flushing.<br>`application` mode accepts both values without flushing L2. See [Controlling the L2 Cache](#controlling-the-l2-cache). |
| `-s <n>`, `--launch-skip <n>` | No | Skips the first `n` business Kernel launches that match the name filter. Range: `0` to `65535`. Default: `0`. `kernel` mode only. |
| `-c <m>`, `--launch-count <m>` | No | Collects at most `m` matching business Kernel launches after the skipped launches. Range: `1` to `65535`. If omitted, collects all subsequent matches. `kernel` mode only. |
| `-k <name>`, `--kernel-name <name>` | No | Filters business launches by the full Runtime-registered Kernel name. Names are case-sensitive. Use `regex:<pattern>` for an ECMAScript regular expression. If omitted, all names match. `kernel` mode only. |
| `--no-pack` | No | Writes raw results to a unique result subdirectory without creating a `.npu-rep` report. |
| `-o <output-path>`, `--export <output-path>` | No | Sets where collection results are saved.<br>See [Output Path Rules](#output-path-rules) for report path and directory requirements. |

#### Output Path Rules

- When packaging a report, specify a file path ending in `.npu-rep` or an existing directory. The parent directory of the report file must already exist. The tool does not overwrite existing files. If you omit `--export`, the tool saves the report in the current directory.
- With `--no-pack`, specify an existing parent directory. The tool creates a unique result subdirectory inside it. If you omit `--export`, the tool uses the current directory as the parent.
- When `kernel` mode collects multiple business Kernel launches, it stores each Kernel result in a separate `kernel-<id>/` directory. The packaged report stores the corresponding subreport as `kernel-<id>.npu.rep`.

#### Selecting Multiple Kernels

`kernel` mode applies launch filters in business launch order: it first matches names with `-k`/`--kernel-name`, then skips matches with `-s`/`--launch-skip`, and finally limits the collected matches with `-c`/`--launch-count`. For example, `-s 1 -c 3 -k A` skips the first matching `A` launch and collects up to the next three `A` launches.

`-k` accepts the full Runtime-registered Kernel name. Use [`msobjdump`](../03_msobjdump.md) with `msobjdump --dump-elf` to inspect the name and retain its Tiling Key suffix. Combine candidate names with `|` inside a `regex:` expression, for example, `-k 'regex:^(A|B)$'`. Mix Kernels are matched by their logical Runtime-registered name.

### Unpack a Report

```text
npu-compute --import <report-file> [--export <directory>]
```

| Option syntax | Repeatable | Description |
| :--- | :--- | :--- |
| `-i <report-file>`, `--import <report-file>` | No | Unpacks an existing report.<br>Specify the path to an existing `.npu-rep` report. |
| `-o <directory>`, `--export <directory>` | No | Sets where unpacked results are saved.<br>Specify an existing directory. If you omit this option, the tool uses the current directory. The tool creates a unique result subdirectory there and does not overwrite existing result directories. |

To unpack a report, use `--import` alone or with `--export` as the only additional option.

## Performance Data Collection

<!-- Documentation maintenance. Cover metric selection, replay modes, and cache options here. Keep scenario-specific commands and result descriptions in their relevant subsections. -->

The tool runs the target program and collects the selected metrics. After successful collection, it generates a `.npu-rep` report by default. For target program syntax and arguments, see [Collect Performance Data](#collect-performance-data). For chip support and program requirements, see [Constraints](#constraints).

### Selecting Metrics

If neither `--set` nor `--section` is specified, the tool selects the `basic` Set.

If a Section is selected more than once, the tool collects it only once.

### Selecting a Replay Mode

<!-- Documentation maintenance. Keep the command guidance here and the Section-to-mode mapping in the metrics table. -->

Set `--replay-mode` according to the selected Section. Select `--replay-mode application` for `Communication`. Other Sections use the default `kernel` mode, so you can omit the option.

### Controlling the L2 Cache

`--cache-control` takes effect only in `kernel` mode and defaults to `all`. With `all`, the tool flushes the L2 cache before each supported replay pass to reduce differences in the initial cache state across passes. With `--cache-control none`, the tool skips L2 cache flushing.

In `application` mode, the tool currently launches the target application once. Neither setting triggers an L2 cache flush.

L2 cache flushing requires CANN RTC to compile the cleaning kernel. Collection stops if the tool fails to prepare or run the kernel.

### Collection Examples

<!-- Documentation maintenance. Include prerequisites such as any directories used by the example. -->

Collect the `Memory` and `PipeUtilization` Sections.

```bash
npu-compute \
  --section Memory \
  --section PipeUtilization \
  ./application
```

Collect the Sections in the `full` Set.

```bash
npu-compute --set full ./application
```

Collect the `basic` Set and the `ResourceConflictRatio` Section.

```bash
npu-compute --set basic --section ResourceConflictRatio ./application
```

Collect the SIMT Warp timeline and memory metrics.

```bash
npu-compute --section Occupancy --section Memory -o ./simt-warp.npu-rep -- ./application
```

Collect communication data in `application` mode.

```bash
npu-compute --replay-mode application --section Communication --no-pack ./app
```

Pass `--input input.bin` to `./application`.

```bash
npu-compute --section PipeUtilization ./application --input input.bin
```

Run `./run.sh` with Bash.

```bash
npu-compute --section PipeUtilization bash ./run.sh
```

**Disable L2 cache flushing before replay**

```bash
npu-compute --cache-control none --section L2Cache ./application
```

### Report Output

After collection, the tool prints the report path:

```text
npu-compute: report= <report-path>
```

The default report name has the following format:

```text
report_<YYYYMMDDhhmmss>_<8-digit-random-id>.npu-rep
```

The timestamp uses local time, and the random identifier contains eight digits.

Save the report as `./reports/profile.npu-rep`:

```bash
mkdir -p ./reports
npu-compute --section PipeUtilization \
  --export ./reports/profile.npu-rep \
  ./application
```

Create an automatically named report in the `./reports` directory:

```bash
mkdir -p ./reports
npu-compute --section Memory --export ./reports ./application
```

Keep the original results directory:

Use `--no-pack` to keep collected CSV, JSON, JSONL and other result files in a unique subdirectory without creating an `.npu-rep` file:

```bash
mkdir -p ./results
npu-compute --section Memory --no-pack --export ./results ./application
```

`--no-pack` takes no value and must appear before the target program. `--no-pack` and `--export` can appear in either order; both must precede the target program. `--export` must specify an existing parent directory, not a report file name. Parent directories are not created automatically. Without `--export`, the current directory is used.

On success, the tool prints:

```text
npu-compute: directory= <parent-directory>/report_<YYYYMMDDhhmmss>_<8-digit-random-id>
```

Forcibly terminating the process may leave incomplete directories. If collection fails for some files, the tool removes the invalid files and retains the valid ones.

`summary.db` requires a SQLite shared library. If database generation fails, the terminal reports the reason and the tool retains other valid results. If `AiCoreOccupancy.json` is the only file that fails to generate, the tool logs a warning and retains the other valid results.

## Viewing Reports

<!-- Documentation maintenance. Do not preserve inline anchors when moving or shortening report descriptions. Check links and run `git diff --check` before submitting changes. -->

A `.npu-rep` report can be viewed directly with a visualization tool (see [Visualization Tool Guide](https://gitcode.com/cann/asc-vscode/blob/master/docs/user_guide.en.md#visual-report-features)), or unpacked to inspect the collected files.

To view a Chrome Trace timeline, open `chrome://tracing` in Chrome, select **Load**, and open the JSON file from the results directory.

### Report Files

<!-- Documentation maintenance. The main guide covers usage, supported metrics, and report files. Keep definitions, time bases, and aggregation rules in the performance reports and metric definition chapters and link to them from the report file table. -->

A report can contain the following files:

| File | Section | Replay mode | Content |
| :--- | :--- | :--- | :--- |
|  [`AiCoreOccupancy.json`](reports/timelines/aicore_occupancy.md) | Any `kernel` mode Section | `kernel` mode | Task and block occupancy timeline in Chrome Trace format, with replay identifiers and raw system counter values. |
| [`app_communication_summary.jsonl`](reports/communication_summary/app_communication_summary.md) | `Communication` | `application` mode | Compute, communication, and overlap durations per device. Generated when a device is identified. |
| [`CommunicationTrace.json`](reports/timelines/communication_trace.md) | `Communication` | `application` mode | Communication and compute timeline in Chrome Trace format. |
| [`HardwareInfo.jsonl`](reports/basic_info/hardware_info.md) | Any supported Section | `kernel` mode, `application` mode | Host and NPU hardware information. |
| `objdump.txt` | `PmSampling` or `SourceCounter` | `kernel` mode | Original operator disassembly. Both Sections share a single file when selected together. Compile with `-lineinfo` to include source line information. |
| [`PipeTrace.json`](reports/timelines/pipe_trace.md) | `Pipeline` | `kernel` mode | Pipeline activity timeline in Chrome Trace format. |
| [`SimtWarpOccupancy.json`](reports/timelines/simt_warp_occupancy.md) | `Occupancy` | `kernel` mode | SIMT Warp activity timeline in Chrome Trace format. Generated when valid Warp records are available. |
|  [`summary.db`](reports/database/summary_db.md) | Sections that generate CSV files, `PmSampling`, or `SourceCounter` | `kernel` mode | Stores performance data in tables. The tool generates it when data from a valid CSV is written to the database or collection for `PmSampling` or `SourceCounter` completes. |
| [`summary.jsonl`](reports/basic_info/summary_jsonl.md) | Any supported Section | `kernel` mode, `application` mode | In `kernel` mode, records a performance summary, performance hints, and an operator overview. In `application` mode, records a basic summary for each successful Kernel invocation whose name and device can be identified. |
| `symbolizer.json` | `PmSampling` | `kernel` mode | Function and inline information for sampled addresses. |
| [`<Section-name>.csv`](reports/reports.md) | `ArithmeticUtilization`, `L2Cache`, `Memory`, `MemoryL0`, `MemoryUB`, `PipeUtilization`, `ResourceConflictRatio` | `kernel` mode | Metric data for the Section. Generated when metric data is collected. |

`Pipeline` uses sampling to generate the pipeline diagram, independent of the number of cores enabled; even when all cores are enabled, the diagram shows data for at most six sampled Groups.

`summary.jsonl` stores Roofline data in a record whose `category` is `Roofline`. For field definitions and plotting formulas, see [Roofline data](reports/basic_info/summary_jsonl.md#roofline).

`OverheadStat` adds one instrumented replay for each selected kernel invocation. The default `basic` set includes this Section. To collect it alone, run `npu-compute --section OverheadStat ./app`. Each summary contains one `OpOverhead` record with times in nanoseconds relative to the start of task scheduling. For field definitions and time units, see [Kernel launch overhead](reports/basic_info/summary_jsonl.md#opoverhead).

`NA` in a CSV means that no valid value was collected for that metric; other metrics remain available.

### Unpacking a Report

Use `--import` to specify an existing `.npu-rep` report. The tool unpacks it into a result directory and prints the directory path.

```bash
npu-compute --import ./reports/profile.npu-rep
```

The tool prints the result directory path:

```text
npu-compute: unpacked= <unpacked-result-directory>
```

The unpacked directory is named `npu_rep_` followed by the report file name without the `.npu-rep` suffix. For example, `report_20261226123456_01234567.npu-rep` unpacks to `npu_rep_report_20261226123456_01234567/`.

The following command unpacks the report into a result subdirectory under `./restored`:

```bash
mkdir -p ./restored
npu-compute --import ./reports/profile.npu-rep --export ./restored
```

The result directory contains the collected files listed in [Report Files](#report-files).

### Result Directory Structure

Collected files use the same relative paths in `--no-pack` output and in unpacked `.npu-rep` reports. The terminal shows the result root as `directory=` or `unpacked=`. The files present depend on the selected Sections and collection results. An unpacked report from an incomplete collection may also contain `collection-status.json`.

**Results directory for one collection in `kernel` mode:**

```text
<result-directory>/
├── HardwareInfo.jsonl       // Host and NPU hardware information
├── Memory.csv               // Memory metrics
├── AiCoreOccupancy.json           // Task and block occupancy timeline
├── summary.db               // Performance Database
└── summary.jsonl            // Performance summary, hints, and operator overview
```

**Results directory for multiple business Kernel launches in `kernel` mode:**

```text
<result-directory>/
├── kernel-1/
│   ├── HardwareInfo.jsonl
│   ├── summary.db
│   └── summary.jsonl
└── kernel-2/
    ├── HardwareInfo.jsonl
    ├── summary.db
    └── summary.jsonl
```

Each `kernel-<id>/` directory represents one selected business Kernel launch. The files present inside depend on the selected Sections.

**Results directory for a single process in `application` mode:**

```text
<result-directory>/
├── app_communication_summary.jsonl   // Compute, communication, and overlap durations per device
├── CommunicationTrace.json           // Communication and compute timeline
├── HardwareInfo.jsonl                // Host and NPU hardware information
└── device<id>/
    └── op-<encoded-name>/
        └── <launch_index>/
            └── summary.jsonl         // Basic summary for this Kernel invocation
```

When multiple collection processes connect, each process's files follow the structure shown above under its own `pid-<PID>/` directory in the result root. If an encoded operator name is too long, the operator directory is named `instance-<index>`.

## Constraints

- The tool supports Ascend 950PR and 950DT series products. On Ascend 960DT series products, the tool currently supports PMU data collection for the following Sections: `ArithmeticUtilization`, `PipeUtilization`, `Memory`, `MemoryL0`, `MemoryUB`, `L2Cache`, and `ResourceConflictRatio`.
- Operators must be written in Ascend C.
- You can invoke operators through `<<<>>>` or `aclnn`.
- The target program must have execute permission, can be an executable or a script, and must run correctly without `npu-compute`.
- The target program and any scripts it starts must avoid invoking `npu-compute` again. If the tool detects nested collection, it stops collection and produces no report.

### kernel mode constraints

Each collection command targets one process and can profile multiple business Kernel launches from that process. Each selected Kernel launch is replayed independently and produces its corresponding result directory. For PyTorch, organize collection around one operator invocation; use `-k` or a regular expression to select Runtime Kernels expanded by that invocation.

### application mode constraints

- One collection command can profile multiple processes. For example, a parent process can call `fork` before initializing ACL, and each child can initialize ACL independently.
- Each process participating in collection must follow the ACL application programming requirements. Call `aclInit` to initialize ACL and call `aclFinalize` after synchronizing device work and finishing the threads that use the device.
- The Runtime must deliver pending profiling records from participating devices through the callback before sending the ACL finalize notification. If the notification is missing, the tool retains available results and marks collection as incomplete. If the target application exits successfully, the tool returns `3`.
- A process that uses no device can deliver an empty session if initialization and finalization complete normally and collection reports no errors.

### Section collection constraints

- The `Occupancy` Section collects the SIMT Warp activity timeline. If the tool confirms that the operator has no SIMT instructions, it skips Warp collection and can exit successfully even when this is the only Section selected. If the operator may contain SIMT instructions and the tool obtains no valid Warp records, collection fails when this is the only Section selected. With other Sections selected, the tool reports that the Warp report is missing and retains the other successful results.
- `OverheadStat` measurements of kernel launch overhead are inaccurate for SIMT-only kernels.
- The `Pipeline` and `PmSampling` Sections share a hardware resource constraint. On the same device, at most one process can collect either Section at a time. When multiple processes collect either Section concurrently, one process normally produces output and the others may fail. `PmSampling` collection may also produce incomplete samples.
- Due to current limitations, some pipeline data may be lost when collecting the `Pipeline` Section. Check the logs for related errors.
- The `PmSampling` Section helps analyze stalls in SIMT instructions during operator execution. Hardware sampling is periodic. If the SIMT code in an operator runs for too short a time, it may finish between sampling instants, leaving no valid samples and an empty `PcSampling` table. The tool retains successful results from other Sections.
- The `SourceCounter` Section collects SIMT UB bank conflicts only when SIMT threads use `__ubuf__` pointers to read or write UB data shared by a thread block directly. For SIMD VF, these metrics cover recognized vector UB accesses that use `asc_load` to read UB data into vector registers or `asc_store` to write vector register data back to UB.
- To collect predefined and custom AIV timing markers with the `Communication` Section, compile the operator with `-DASCENDC_TIME_STAMP_ON` so that `AscendC::PrintTimeStamp` reports device timestamps.
- When collecting the `Pipeline` Section or the `PmSampling` Section for a SIMT operator, the operator does not support non-inline subfunctions such as `printf` and `asc_dump`.
- To collect performance data with any of the `Occupancy`, `Pipeline`, `PmSampling`, `Roofline`, or `SourceCounter` Sections, compile the operator with `-fno-jump-tables`. Without this option, the instrumented operator may run incorrectly and cause data collection to fail.

## Key Features

### Performance Hints

The tool generates performance hints only in `kernel` mode. After collection, it analyzes the collected data, generates hints when their conditions are met, and displays them in the terminal. You can find saved hints in `summary.jsonl` after unpacking a report.

For trigger conditions and thresholds, see [Performance Hint Rules](reports/basic_info/summary_jsonl.md#performancehints).

### Diagnostic Logs

Collector diagnostics go to PLOG. Set `ASCEND_GLOBAL_LOG_LEVEL=0` to enable DEBUG records. The PLOG configuration determines where the records are saved.

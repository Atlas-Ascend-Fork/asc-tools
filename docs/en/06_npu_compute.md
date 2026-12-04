# npu-compute

## Overview

<!-- Documentation maintenance. Introduce per-Kernel performance analysis, its main outputs, and where to find usage instructions. -->

`npu-compute` analyzes NPU application performance. It runs the target program, collects the selected metrics, and reports Kernel performance data to help identify operator bottlenecks.

By default, the tool saves results as a `.npu-rep` report. Open it in a visualization tool or unpack it with `--import`. See [Performance Data Collection](#performance-data-collection) and [Viewing Reports](#viewing-reports).

### Replay Modes

<!--
Documentation maintenance.
Describe the replay unit separately from the result granularity. Both modes report data for individual Kernel invocations.
Describe the two mechanisms in parallel. The kernel mode reruns the target Kernel as needed. The application mode relaunches the entire application as needed.
Write `kernel` mode and `application` mode for replay. Use Kernel for a device function.
Omit the current number of collection passes in the overview. Verify current support against the CLI implementation and tests.
-->

Hardware limits how many metrics can be collected in a single Kernel execution. When the selected metrics require multiple passes, the tool collects them across replays. Both replay modes report performance data for individual Kernel invocations.

- `kernel` mode (default) replays the target Kernel as needed within a single application run.
- `application` mode relaunches the entire target application as needed.

### Metrics

`npu-compute` groups the available performance metrics by category into Sections. A predefined Set lets you select several commonly used Sections together.

The following Sections are supported.

<!-- Documentation maintenance. Sort Sections by name and list their data, Set membership, and replay mode. Use a dash for Sections without a Set. Keep existing anchors when moving rows. -->

| Section                                                              | Description                                                                                                                                                   | Set             | Supported replay mode |
| :------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------------------------------------------------------------ | :-------------- | :-------------------- |
| <a name="section-arithmeticutilization"></a> `ArithmeticUtilization` | Cube FP/INT instruction counts and Cube/Vector active cycle ratios.                                                                                           | `basic`, `full` | `kernel` mode         |
| <a name="section-communication"></a> `Communication`                 | Communication and compute timelines, with communication duration and compute–communication overlap metrics.                                                   | -               | `application` mode    |
| <a name="section-l2cache"></a> `L2Cache`                             | L2 Cache access data.                                                                                                                                         | `basic`, `full` | `kernel` mode         |
| <a name="section-memory"></a> `Memory`                               | Main memory and on-chip memory access data.                                                                                                                   | `basic`, `full` | `kernel` mode         |
| <a name="section-memoryl0"></a> `MemoryL0`                           | L0 memory access data.                                                                                                                                        | `basic`, `full` | `kernel` mode         |
| <a name="section-memoryub"></a> `MemoryUB`                           | Unified Buffer access data.                                                                                                                                   | `basic`, `full` | `kernel` mode         |
| <a name="section-occupancy"></a> `Occupancy`                         | SIMT Warp activity timeline, written to `SimtWarpOccupancy.json`.                                                                                             | `full`          | `kernel` mode         |
| <a name="section-pipeline"></a> `Pipeline`                           | Pipeline timeline data, written to `PipeTrace.json`.                                                                                                          | `basic`, `full` | `kernel` mode         |
| <a name="section-pipeutilization"></a> `PipeUtilization`             | Compute and pipeline utilization data, with [data dependencies](appendix/npu_compute_performance_data/pipe_utilization.md) for some active bandwidth metrics. | `basic`, `full` | `kernel` mode         |
| <a name="section-pmsampling"></a> `PmSampling`                       | Sampled SIMT instruction addresses and state counts, plus disassembly and function and inline information for sampled addresses.                              | `full`          | `kernel` mode         |
| <a name="section-resourceconflictratio"></a> `ResourceConflictRatio` | Pipeline wait ratios and Vector resource conflict ratios.                                                                                                     | `full`          | `kernel` mode         |
| <a name="section-roofline"></a> `Roofline`                           | Theoretical compute throughput and bandwidth, plus Kernel operation counts, memory traffic, and duration.                                                     | `full`          | `kernel` mode         |
| <a name="section-sourcecounter"></a> `SourceCounter`                 | Instruction execution counts, SIMT active thread execution counts, SIMT GM Pattern, and UB bank conflicts for SIMT and SIMD VF instructions.                  | `full`          | `kernel` mode         |

`Communication` does not belong to a Set.

Each Section currently supports one replay mode. Use the mode listed in the table. You can omit `--replay-mode` for Sections that use the default `kernel` mode.

See [Section collection constraints](#section-collection-constraints) for collection requirements and how the tool handles missing data. For field definitions and calculations, see [Performance Data](appendix/npu_compute_performance_data/npu_compute_performance_data.md).

For the SIMT data each Section can currently collect and where it appears in the reports, see [SIMT Performance Data](appendix/npu_compute_performance_data/simt_performance_data.md).

## Environment Preparation

Refer to [Quick Start](00_quick_start.md) to prepare the environment. Before use, install a CANN package that matches the target NPU and driver, and run the following command to set the environment variables:

```bash
source ${INSTALL_DIR}/set_env.sh
```

> [!NOTE]
> Replace `${INSTALL_DIR}` with the directory where the CANN software is installed. For a root installation, the default installation path is `/usr/local/Ascend/cann`.

## Command Format and Options

`npu-compute` supports two usage modes: performance data collection and report unpacking.

### Command Format

Collect performance data:

```text
npu-compute [options] [--] <program> [program-arguments]
```

Unpack an existing report:

```text
npu-compute --import <report-file> [--export <directory>]
```

| Placeholder           | Description                                                                                                                                                                    |
| :-------------------- | :----------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `[options]`           | Tool options. Must precede the target program. See [Options](#options).                                                                                                        |
| `[--]`                | Optional separator placed before the target program to separate tool options from the target program and its arguments. Required when the target program name starts with `-`. |
| `<program>`           | Target program. Can be specified using an absolute path, a relative path, or a command name; when a command name is used, the program must be discoverable through `PATH`.     |
| `[program-arguments]` | Arguments passed unchanged to the target program.                                                                                                                              |
| `<report-file>`       | Path to an existing `.npu-rep` report.                                                                                                                                         |
| `<directory>`         | Existing directory that receives the unpacked results.                                                                                                                         |

Everything after the target program is passed to it as arguments.

> [!NOTE]
> Replace values enclosed in angle brackets `<>`.<br>
> Items enclosed in square brackets `[]` are optional.

### Options

<!-- Documentation maintenance. Use descriptive placeholders for arguments. Keep allowed values, defaults, and constraints in the description column. Verify options and defaults against the CLI implementation and tests. -->

| Option syntax                                | Applicable mode | Repeatable | Description                                                                                                                                                      |
| :------------------------------------------- | :-------------- | :--------- | :--------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `-h`, `--help`                               | All             | Yes        | Displays help.                                                                                                                                                   |
| `--list-sections`                            | Query           | No         | Lists supported Section names.                                                                                                                                   |
| `--list-sets`                                | Query           | No         | Lists `basic`, `full`, and the Sections in each Set.                                                                                                             |
| `--section <section-name>`                   | Collect         | Yes        | Selects a Section by its case-sensitive name. See [Metrics](#metrics) for available names.                                                                       |
| `--set <set-name>`                           | Collect         | Yes        | Selects the case-sensitive Set `basic` or `full`, with `basic` as the default. Selecting a Set is equivalent to selecting each of its Sections with `--section`. |
| `--replay-mode <mode>`                       | Collect         | No         | Selects either `kernel` mode or `application` mode. The default is `kernel` mode. See [Replay Modes](#replay-modes).                                             |
| `--no-pack`                                  | Collect         | No         | Outputs the original result files without packaging them into a `.npu-rep` report.                                                                               |
| `--cache-control <mode>`                     | Collect         | No         | [Controls L2 cache handling](#controlling-the-l2-cache) in `kernel` mode. Accepts `all` or `none`, with `none` as the default.                                   |
| `-i <report-file>`, `--import <report-file>` | Unpack          | No         | Unpacks the specified `.npu-rep` report.                                                                                                                         |
| `-o <output-path>`, `--export <output-path>` | Collect, Unpack | No         | Specifies the output location. See [Output Path Rules](#output-path-rules).                                                                                      |

Combination rules:

- A command can use options from only one mode, as shown in the Applicable mode column.
  - Query: accepts only one query option.
  - Unpack: accepts only `--import` (required) and `--export` (optional).
  - Collect: requires a target program; collect-mode options are optional.
- `--help` takes precedence over other options: when combined with other valid options, only help is shown.

#### Output Path Rules

<!-- Documentation maintenance. Keep output path rules in this section and link to them from the option table. -->

- Collection: specifies a report file path ending in `.npu-rep` or an existing directory. The parent directory of the report file must already exist, and existing files are not overwritten. If the option is not used, the report is saved in the current directory.
- Collection with `--no-pack`: accepts only an existing parent directory, creates a unique result subdirectory, and generates no `.npu-rep` file. Without `--export`, the current directory is used.
- Unpacking: specifies an existing directory for the unpacked results. The tool creates a unique result subdirectory inside it and does not overwrite existing result directories. If the option is not used, the results are saved in a new result subdirectory under the current directory.

Use the following commands to view help and the currently supported Sections and sets:

```bash
npu-compute --help
npu-compute --list-sections
npu-compute --list-sets
```

## Performance Data Collection

<!-- Documentation maintenance. Cover metric selection, replay modes, and cache options here. Keep scenario-specific commands and result descriptions in their relevant subsections. -->

The tool runs the target program and collects the selected metrics. After successful collection, it generates a `.npu-rep` report by default. For target program syntax and arguments, see [Command Format](#command-format). For chip support and program requirements, see [Constraints](#constraints).

### Selecting Metrics

If neither `--set` nor `--section` is specified, the tool selects the `basic` Set.

If a Section is selected more than once, the tool collects it only once.

### Selecting a Replay Mode

<!-- Documentation maintenance. Keep the command guidance here and the Section-to-mode mapping in the metrics table. -->

Set `--replay-mode` according to the selected Section. Select `--replay-mode application` for `Communication`. Other Sections use the default `kernel` mode, so you can omit the option.

### Controlling the L2 Cache

`--cache-control` applies only to `kernel` mode. Use `all` to enable L2 cache flushing before Kernel replay passes that support it. The default is `none`. Flushing reduces differences in the initial cache state across passes.

If the flush API is unavailable, the tool continues with the existing cache state. If the API returns an error, the tool records a warning in the collection log and continues.

### Collection Examples

<!-- Documentation maintenance. Include prerequisites such as any directories used by the example. -->

Run `./application` and collect the metrics in the default `basic` Set.

```bash
npu-compute ./application
```

The default collection also generates the `AiCoreOccupancy.json` task and block occupancy timeline.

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

**L2 cache flushing before replay:**

```bash
npu-compute --cache-control all --section L2Cache ./application
```

### Report Output

After collection, the tool prints the report path:

```text
npu-compute: report= <report-path>
```

The default report name has the following format:

```text
report_<timestamp-ms>_<random-id>.npu-rep
```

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
npu-compute: directory= <parent-directory>/report_<timestamp-ms>_<8-lowercase-hex-random-id>
```

Forcibly terminating the process may leave incomplete directories. If collection fails for some files, the tool removes the invalid files and retains the valid ones.

`summary.db` requires a SQLite shared library. If database generation fails, the terminal reports the reason and the tool retains other valid results. If `AiCoreOccupancy.json` is the only file that fails to generate, the tool logs a warning and retains the other valid results.

## Viewing Reports

<!-- Documentation maintenance. Preserve existing anchors when moving or shortening report descriptions. Check links and run `git diff --check` before submitting changes. -->

A `.npu-rep` report can be viewed directly with a visualization tool (see [Visualization Tool Guide](https://gitcode.com/opdevtools/plugin_release/blob/dev/docs/user_guide.md)), or unpacked to inspect the collected files.

To view a Chrome Trace timeline, open `chrome://tracing` in Chrome, select **Load**, and open the JSON file from the results directory.

### Report Files

<!-- Documentation maintenance. The main guide covers usage, supported metrics, and report files. Keep definitions, time bases, and aggregation rules in the performance data appendix and link to them from the report file table. -->

A report can contain the following files:

| File                                                                                                            | Section                                                                                                          | Replay mode                       | Content                                                                                                                                                                                                                                                                                                                                                                             |
| :-------------------------------------------------------------------------------------------------------------- | :--------------------------------------------------------------------------------------------------------------- | :-------------------------------- | :---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [`app_communication_summary.jsonl`](appendix/npu_compute_performance_data/app_communication_summary.md)         | `Communication`                                                                                                  | `application` mode                | Compute, communication, and overlap durations per device. Generated when a device is identified.                                                                                                                                                                                                                                                                                    |
| [`CommunicationTrace.json`](appendix/npu_compute_performance_data/communication_trace.md)                       | `Communication`                                                                                                  | `application` mode                | Communication and compute timeline in Chrome Trace format.                                                                                                                                                                                                                                                                                                                          |
| [`HardwareInfo.jsonl`](appendix/npu_compute_performance_data/hardware_info.md)                                  | Any supported Section                                                                                            | `kernel` mode, `application` mode | Host and NPU hardware information.                                                                                                                                                                                                                                                                                                                                                  |
| `objdump.txt`                                                                                                   | `PmSampling` or `SourceCounter`                                                                                  | `kernel` mode                     | Original operator disassembly. Both Sections share a single file when selected together. Compile with `-lineinfo` to include source line information.                                                                                                                                                                                                                               |
| <a name="task-and-block-occupancy-timeline"></a> `AiCoreOccupancy.json`                                         | Any `kernel` mode Section                                                                                        | `kernel` mode                     | [Task and block occupancy timeline](appendix/npu_compute_performance_data/aicore_occupancy.md) in Chrome Trace format, with replay identifiers and raw system counter values.                                                                                                                                                                                                              |
| [`PipeTrace.json`](appendix/npu_compute_performance_data/pipe_trace.md)                                         | `Pipeline`                                                                                                       | `kernel` mode                     | Pipeline activity timeline in Chrome Trace format.                                                                                                                                                                                                                                                                                                                                  |
| `SimtWarpOccupancy.json`                                                                                        | `Occupancy`                                                                                                      | `kernel` mode                     | [SIMT Warp activity timeline](appendix/npu_compute_performance_data/simt_warp_occupancy.md) in Chrome Trace format. Generated when valid Warp records are available.                                                                                                                                                                                                                |
| <a name="sqlite-database"></a> `summary.db`                                                                     | Sections that generate CSV files, `PmSampling`, or `SourceCounter`                                               | `kernel` mode                     | Stores performance data in tables. The tool generates it when data from a valid CSV is written to the database or collection for `PmSampling` or `SourceCounter` completes. See [Performance Database](appendix/npu_compute_performance_data/summary_db.md) for the tables it contains.                                                                                             |
| `summary.jsonl`                                                                                                 | Any supported Section                                                                                            | `kernel` mode, `application` mode | In `kernel` mode, records a performance summary, [performance hints](appendix/npu_compute_performance_data/summary_jsonl.md#performancehints), and an operator overview. In `application` mode, records a [basic summary](appendix/npu_compute_performance_data/summary_jsonl.md#per-kernel-summary) for each successful Kernel invocation whose name and device can be identified. |
| `symbolizer.json`                                                                                               | `PmSampling`                                                                                                     | `kernel` mode                     | Function and inline information for sampled addresses.                                                                                                                                                                                                                                                                                                                              |
| [`<Section-name>.csv`](appendix/npu_compute_performance_data/npu_compute_performance_data.md#section-csv-files) | `ArithmeticUtilization`, `L2Cache`, `Memory`, `MemoryL0`, `MemoryUB`, `PipeUtilization`, `ResourceConflictRatio` | `kernel` mode                     | Metric data for the Section. Generated when metric data is collected.                                                                                                                                                                                                                                                                                                               |

`Pipeline` uses sampling to generate the pipeline diagram, independent of the number of cores enabled; even when all cores are enabled, the diagram shows data for at most six sampled Groups.

`summary.jsonl` stores Roofline data in a record whose `category` is `Roofline`. For field definitions and plotting formulas, see [Roofline data](appendix/npu_compute_performance_data/summary_jsonl.md#roofline).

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

- The tool currently supports Ascend 950PR and 950DT series products only.
- Operators must be written in Ascend C.
- You can invoke operators through `<<<>>>` or `aclnn`.
- The target program must have execute permission, can be an executable or a script, and must run independently without `npu-compute`.
- The target program and any scripts it starts must avoid invoking `npu-compute` again. If the tool detects nested collection, it stops collection and produces no report.

### kernel mode constraints

Each collection command profiles one Kernel in one process. The target program must successfully invoke an operator. The tool currently supports a single invocation of a single operator.

### application mode constraints

<a name="application-replay-for-communication-data"></a>

- One collection command can profile multiple processes. For example, a parent process can call `fork` before initializing ACL, and each child can initialize ACL independently.
- Each process participating in collection must follow the ACL application programming requirements. Call `aclInit` to initialize ACL and call `aclFinalize` after synchronizing device work and finishing the threads that use the device.
- The Runtime must deliver pending profiling records from participating devices through the callback before sending the ACL finalize notification. If the notification is missing, the tool retains available results and marks collection as incomplete. If the target application exits successfully, the tool returns `3`.
- A process that uses no device can deliver an empty session if initialization and finalization complete normally and collection reports no errors.

### Section collection constraints

<a name="simt-warp-occupancy"></a>
<a name="collecting-a-simt-warp-timeline"></a>

- The `Occupancy` Section collects the SIMT Warp activity timeline. If the tool confirms that the operator has no SIMT instructions, it skips Warp collection and can exit successfully even when this is the only Section selected. If the operator may contain SIMT instructions and the tool obtains no valid Warp records, collection fails when this is the only Section selected. With other Sections selected, the tool reports that the Warp report is missing and retains the other successful results.
- Hardware limits collection of the `Pipeline` Section to one process at a time on each device. If multiple processes collect this Section concurrently on the same device, only one produces output normally. Collection fails for the other processes.
- The `PmSampling` Section shares a hardware constraint with the `Pipeline` Section. When a process collects the `PmSampling` Section, other processes on the same device cannot collect either Section concurrently. Concurrent collection may leave samples missing or cause collection to fail.
- The `PmSampling` Section helps analyze stalls in SIMT instructions during operator execution. Hardware sampling is periodic. If the SIMT code in an operator runs for too short a time, it may finish between sampling instants, leaving no valid samples and an empty `PcSampling` table. The tool retains successful results from other Sections.
- The `SourceCounter` Section collects SIMT UB bank conflicts only when SIMT threads use `__ubuf__` pointers to read or write UB data shared by a thread block directly. For SIMD VF, these metrics cover recognized vector UB accesses that use `asc_load` to read UB data into vector registers or `asc_store` to write vector register data back to UB.
- When collecting the `Pipeline` Section or the `PmSampling` Section for a SIMT operator, `noinline` `__aicore__` functions are not supported, including `printf` and `asc_dump`.

## Key Features

<a name="performance-hints-and-diagnostics"></a>

### Performance Hints

The tool generates performance hints only in `kernel` mode. After collection, it analyzes the collected data, generates hints when their conditions are met, and displays them in the terminal. You can find saved hints in `summary.jsonl` after unpacking a report.

For trigger conditions and thresholds, see [Performance Hint Rules](appendix/npu_compute_performance_data/summary_jsonl.md#performancehints).

### Diagnostic Logs

Collector diagnostics go to PLOG. Set `ASCEND_GLOBAL_LOG_LEVEL=0` to enable DEBUG records. The PLOG configuration determines where the records are saved.

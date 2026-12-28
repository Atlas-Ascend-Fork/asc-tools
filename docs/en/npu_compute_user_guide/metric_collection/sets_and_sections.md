# Sets and Sections

A Section groups performance metrics or timelines around one analysis question. A predefined Set contains several Sections for convenient selection. See [Section Introduction](sections.md) for each Section's purpose and collection requirements.

For a first analysis of one operator, use the default Set to obtain an overall view. When the analysis target is clear, select only the required Sections to reduce extra collection passes. Run `npu-compute --list-sets` and `npu-compute --list-sections` to check the Sets and Section names supported by the installed version.

## Selecting Collection Scope

| Collection goal | Selection | Collected data |
|---|---|---|
| Check launch overhead, compute, transfers, and cache basics | `--set basic` | `Pipeline`, `PipeUtilization`, `Memory`, `MemoryL0`, `MemoryUB`, `L2Cache`, `ArithmeticUtilization`, `OverheadStat` |
| Also inspect instructions, Warp, resource conflicts, and performance limits | `--set full` | `basic` plus `ResourceConflictRatio`, `PmSampling`, `SourceCounter`, `Roofline`, and `Occupancy` |
| Compare main-memory traffic and cache hits | `--section Memory --section L2Cache` | Only these two Sections |
| View communication and compute overlap in an application | `--replay-mode application --section Communication` | `Communication`, independent of both Sets, in application mode |

In `kernel` mode, omitting all Set and Section options selects `basic`. Explicit selections are expanded in command-line order, while the first occurrence of each Section is retained. For example, `--section Memory --set basic` puts `Memory` first. The actual number of passes depends on events and collection mechanisms.

## Data Dependencies

Some derived metrics require counters from other Sections. To compare pipeline ratios and active bandwidth, run:

```bash
npu-compute --section PipeUtilization --section Memory --section MemoryUB ./application
```

[PipeUtilization](sections.md#pipeutilization) provides active pipeline cycles. [Memory](sections.md#memory) and [MemoryUB](sections.md#memoryub) provide traffic counters required for active bandwidth. When only pipeline data is collected, the ratio can be valid while the related bandwidth is `NA`. Some fields also depend on instrumentation unavailable in the current version. See the [report index](../reports/reports.md) for each CSV definition.

## Pre-collection Checks

Both `basic` and `full` include [Pipeline](sections.md#pipeline), so compile the operator according to its requirements. `full` also includes collection items that depend on SIMT instructions. Check [SIMT Performance Data Summary](sections.md#simt-performance-data) first to confirm applicability.

[User Guide Index](../README.md) · Next: [Section Introduction](sections.md)

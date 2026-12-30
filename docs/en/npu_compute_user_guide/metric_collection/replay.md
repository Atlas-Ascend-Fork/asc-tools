# Replay Modes

## How to Choose

| Comparison | `kernel` (default) | `application` |
|---|---|---|
| Analysis target | Execution efficiency for selected Kernel launches in one process | Compute and communication timing in an application |
| Application scope | One or more business Kernel launches in one process | Multiple processes and multiple Kernel invocations |
| Collection mechanism | Replays each selected business Kernel launch independently | Collects records reported during one target application run |
| Supported Sections | The 12 Sections in [Section Introduction](sections.md), except `Communication` | Only [Communication](sections.md#communication) |
| Result granularity | Task, Block, pipeline intervals, Warp, and instructions, depending on the selected Sections | Per-process device summaries, compute and communication intervals, and per-invocation basic summaries |
| `--cache-control` | Supported | Accepts `all` and `none`, but currently does not flush the cache |

The replay mode determines how the tool performs collection. Both modes can provide summaries for individual Kernel invocations. See [Performance Summaries](../reports/basic_info/summary_jsonl.md) for record types.

## Kernel Replay

`kernel` mode targets one process and identifies launches in business submission order. It first matches names with `-k`/`--kernel-name`, then skips matches with `-s`/`--launch-skip`, and finally limits collection with `-c`/`--launch-count`. Each selected business Kernel launch has an independent replay process and result directory.

Selecting [OverheadStat](sections.md#overheadstat) adds an instrumented replay for each selected Kernel invocation. The four overhead timestamps come from the same replay. Both the default `basic` and `full` Sets include this Section.

The hardware can record only a limited number of PMU events at one time. Several Sections can share events, while the events for one Section can span multiple passes. Pipeline sampling, PC sampling, and instrumentation have their own execution requirements, so the number of replays cannot be inferred from the number of Sections.

1. **Determine collection passes.** The tool groups required ordinary PMU events according to counter capacity and schedules pipeline sampling, PC sampling, and dedicated passes as needed. For example, [Roofline](sections.md#roofline) uses separate passes for uninstrumented Task duration and instrumented operation counts.
2. **Prepare replay inputs.** The tool maintains copies of tracked device memory and records related allocation, copy, and initialization operations. Before a replay, it restores tracked buffers from those copies so that writes from the previous pass do not directly become the next pass's inputs. Only tracked device memory is restored. Host-side business logic runs with the application.
3. **Run collection.** In supported passes, the tool handles L2 according to [cache control](reproducibility.md#cache-control), then executes the corresponding Kernel and collects records. Some sampling passes also require warm-up.
4. **Aggregate data.** The tool combines data from multiple passes as required and generates Task summaries and details. Replay identifiers in timelines distinguish passes. When comparing pipeline activity order, use data from the same replay.

An application that invokes an operator only once can still have multiple replay identifiers in its report. Use the target Task duration to evaluate execution time. Adding durations from all passes would include the extra executions required to collect different data.

## Application Replay

`application` mode collects communication data while the original application runs. The tool starts the target application once and receives compute, communication, and task records reported by participating processes. An application can launch Kernels with the same name multiple times. The report distinguishes these invocations by device, operator name, and call index.

- In a multi-process application, the parent process can call `fork` before ACL initialization, and each child process calls `aclInit`.
- Each participating process must complete business synchronization, stop threads using the device, and call `aclFinalize`. Before sending the ACL finalize notification, Runtime must deliver pending performance records from participating devices through callbacks.
- If the finalize notification is missing, the tool keeps available data and marks collection as incomplete. If the target application exits normally, the tool returns `3`. A process that uses no device can still complete initialization and finalization and deliver an empty session when collection has no errors.

A per-process device summary records compute, communication, and overlap durations for each device. To locate one invocation, open `summary.jsonl` in the corresponding [result directory structure](../introduction.md#result-directory-structure). See [device-level communication summaries](../reports/communication_summary/app_communication_summary.md) for the calculation scope.

[User Guide Index](../README.md) · Next: [Collection Result Reproducibility](reproducibility.md)

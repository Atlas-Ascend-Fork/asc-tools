# Collection Result Reproducibility

Before comparing two collections, confirm the target program, input data, launch configuration, device model, and selected Sections. Changes in input size or distribution can change instruction paths and memory traffic. Core frequency, other workloads on the same device, and the initial cache state also affect measurements.

## Cache Control

In [Kernel Replay](replay.md#kernel-replay), restoring tracked memory lets the next pass start from the same buffer contents. The contents of L2 also depend on previous accesses, memory copies, and warm-up. Even when the input bytes are identical, the same address may hit the cache in one pass and miss in another.

`--cache-control` controls L2 cache flushing before replay. It takes effect in `kernel` mode. `application` mode accepts the option but currently does not flush the cache. It can be combined with any Section supported by the selected mode. Selecting [L2Cache](sections.md#l2cache) determines whether L2 access counts and hit rates are collected.

| Value | Behavior | Use case |
|---|---|---|
| `all` (default) | Flushes L2 before supported replay passes to reduce the effect of cache data left by previous passes. Previous execution and input restoration can still change later cache state. | Observe the effect of cache reuse in the current replay flow. The original application's warm-cache state can still change. |
| `none` | Skips the active flush. | Keep the initial state across passes as consistent as possible, or evaluate sensitivity to cache state. |

### Flush Timing and Scope

- For ordinary PMU passes, `Pipeline`, `PmSampling`, and the Roofline PMU pass, the tool restores inputs required by the pass, attempts to flush L2, and then starts collection.
- The operation is also attempted before Roofline operation-count collection and the dedicated instrumented `SourceCounter` replay. Sampling warm-up and the dedicated Warp collection for `Occupancy` do not perform this active flush.
- Flushing affects cache state at the beginning of a pass. A Kernel can still repeatedly access and reuse data within the same pass, so `all` does not guarantee a low hit rate.

The flush uses a custom operator compiled by CANN RTC. If the operator cannot be prepared or executed, the tool stops collection. Interface errors are recorded in the [diagnostic log](../introduction.md#diagnostic-logs), including the device, pass, and return status.

## Comparing Two Collections

The following example changes only the cache policy and saves the results to two unused report paths.

```bash
npu-compute --cache-control none --section L2Cache --section Memory -o ./none.npu-rep ./application
npu-compute --cache-control all --section L2Cache --section Memory -o ./all.npu-rep ./application
```

1. Compare device, frequency, Block count, and Task duration in [hardware information](../reports/basic_info/hardware_info.md) and the operator summary. Check the log for cache-flush warnings.
2. In both reports, inspect the same core side and read/write direction. Compare hit counts, total accesses, and hit rate. If traffic also changes, first check the input and execution path.
3. Combine [Memory](sections.md#memory) traffic and Task duration to determine whether a hit-rate change is accompanied by off-chip traffic or duration changes. Repeat collection to observe variation.

When comparing two operator implementations, fix the cache policy, replay mode, and Section set, and change only the implementation under test. When testing two cache policies, compare implementations within the same policy.

[User Guide Index](../README.md) · Next: [Hardware Model](../metrics/hardware_model.md)

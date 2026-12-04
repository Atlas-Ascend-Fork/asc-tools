# npu-compute performance data

This document describes the metrics, calculations, and data scopes in `npu-compute` reports.

<!-- Documentation maintenance. Cover report structure, field definitions, calculations, and missing values in this appendix. Keep collection commands, options, and procedures in the main guide. Preserve the previous appendix anchors. -->

## Common definitions

- [SIMT performance data](simt_performance_data.md).
- <a name="common-section-csv-fields"></a>[Common Section CSV Fields](common.md#common-section-csv-fields).
- <a name="relationship-between-block-and-task-metrics"></a>[Relationship between Block and Task metrics](common.md#relationship-between-block-and-task-metrics).

## Section CSV files

- <a name="arithmeticutilization-cube-and-vector-instruction-utilization-and-counts"></a>[`ArithmeticUtilization.csv`](arithmetic_utilization.md).
- <a name="l2cache-l2-cache-access-counts-and-hit-rates"></a>[`L2Cache.csv`](l2_cache.md).
- <a name="memory-memory-bandwidth-and-transfer-volume"></a>[`Memory.csv`](memory.md).
- <a name="memoryl0-l0-read-and-write-bandwidth"></a>[`MemoryL0.csv`](memory_l0.md).
- <a name="memoryub-ub-read-and-write-bandwidth"></a>[`MemoryUB.csv`](memory_ub.md).
- <a name="pipeutilization-compute-and-transfer-pipeline-utilization"></a>[`PipeUtilization.csv`](pipe_utilization.md).
- <a name="resourceconflictratio-resource-conflict-and-wait-ratios"></a>[`ResourceConflictRatio.csv`](resource_conflict_ratio.md).

## Other report files

- [`app_communication_summary.jsonl`](app_communication_summary.md) lists compute, communication, and overlap durations for each device.
- <a name="application-replay-communication-artifacts"></a>[`CommunicationTrace.json`](communication_trace.md) records individual compute and communication events and device-level summary intervals.
- <a name="hardwareinfo-host-and-device-information"></a>[`HardwareInfo.jsonl`](hardware_info.md).
  - <a name="host-info"></a>[Host Info](hardware_info.md#host-info).
  - <a name="device-info"></a>[Device Info](hardware_info.md#device-info).
  - <a name="cpu-information"></a>[CPU Information](hardware_info.md#cpu-information).
  - <a name="ai-core-information"></a>[AI Core Information](hardware_info.md#ai-core-information).
  - <a name="memory-information"></a>[Memory Information](hardware_info.md#memory-information).
- <a name="task-and-block-occupancy-timeline"></a>[`AiCoreOccupancy.json`](aicore_occupancy.md) records the task and block occupancy timeline.
- <a name="pipeline-pipeline-timeline"></a>[`PipeTrace.json`](pipe_trace.md) records busy intervals for sampled pipelines.
  - <a name="top-level-fields"></a>[File structure](pipe_trace.md#file-structure).
  - <a name="event-fields"></a>[Event fields](pipe_trace.md#event-fields).
  - <a name="pipelines-and-tracks"></a>[Tracks and intervals](pipe_trace.md#tracks-and-intervals).
- <a name="occupancy-simt-warp-activity-timeline"></a>[`SimtWarpOccupancy.json`](simt_warp_occupancy.md) records SIMT vector function windows and Warp activity intervals.
- <a name="sqlite-database"></a>[`summary.db`](summary_db.md) (Performance Database).
  - <a name="pcsampling-pc-sampling-state-totals"></a>[`PcSampling`](summary_db.md#pcsampling-pc-sampling-state-totals).
  - <a name="sourcecounter-execution-counts-and-memory-metrics-aggregated-by-original-instruction-address"></a><a name="sourcecounter"></a>[`SourceCounter`](summary_db.md#sourcecounter).
- <a name="summary-section-summaries-and-operator-information"></a>[`summary.jsonl`](summary_jsonl.md).
  - <a name="performancehints"></a>[PerformanceHints](summary_jsonl.md#performancehints).
  - <a name="section-summary-records"></a>[Section summary records](summary_jsonl.md#section-summary-records).
  - <a name="roofline"></a>[Roofline](summary_jsonl.md#roofline).
  - <a name="opinfosummary-fields"></a>[OpInfoSummary fields](summary_jsonl.md#opinfosummary-fields).
  - [Per-Kernel summary](summary_jsonl.md#per-kernel-summary).

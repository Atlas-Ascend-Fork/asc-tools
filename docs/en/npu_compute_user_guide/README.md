# npu-compute User Guide

<!--
Documentation maintenance.
Keep this complete file index synchronized with the directory index pages. Update links when chapters or report files are added, removed, or renamed.
Directory nodes use a same-name index file. Leaf nodes link directly to content pages.
-->

- [npu-compute Command-Line Usage](introduction.md)
- [Performance Data Collection](metric_collection/metric_collection.md)
  - [Selecting Metrics](introduction.md#selecting-metrics)
  - [Selecting a Replay Mode](introduction.md#selecting-a-replay-mode)
  - [Controlling the L2 Cache](introduction.md#controlling-the-l2-cache)
  - [Section Collection Constraints](introduction.md#section-collection-constraints)
- [Performance Metrics](metrics/metrics.md)
  - [Common Metric Definitions](metrics/metrics_guide.md)
- [Performance Reports](reports/reports.md)
  - [Basic Information and Performance Summaries](reports/basic_info/basic_info.md)
    - [HardwareInfo.jsonl](reports/basic_info/hardware_info.md)
    - [summary.jsonl](reports/basic_info/summary_jsonl.md)
  - [Metric Files](reports/metric_files/metric_files.md)
    - [ArithmeticUtilization.csv](reports/metric_files/arithmetic_utilization.md)
    - [PipeUtilization.csv](reports/metric_files/pipe_utilization.md)
    - [ResourceConflictRatio.csv](reports/metric_files/resource_conflict_ratio.md)
    - [Memory.csv](reports/metric_files/memory.md)
    - [MemoryL0.csv](reports/metric_files/memory_l0.md)
    - [MemoryUB.csv](reports/metric_files/memory_ub.md)
    - [L2Cache.csv](reports/metric_files/l2_cache.md)
    - [SIMT performance data](reports/metric_files/simt_performance_data.md)
  - [Performance Database](reports/database/database.md)
    - [summary.db](reports/database/summary_db.md)
  - [Timeline Files](reports/timelines/timelines.md)
    - [AiCoreOccupancy.json](reports/timelines/aicore_occupancy.md)
    - [PipeTrace.json](reports/timelines/pipe_trace.md)
    - [SimtWarpOccupancy.json](reports/timelines/simt_warp_occupancy.md)
    - [CommunicationTrace.json](reports/timelines/communication_trace.md)
  - [Communication Summary](reports/communication_summary/communication_summary.md)
    - [app_communication_summary.jsonl](reports/communication_summary/app_communication_summary.md)
  - [Instruction and Source Information](reports/instruction_and_source/instruction_and_source.md)

- [Best Practices](best_practices/best_practices.md)
  - [Add Operator Performance Tuning](best_practices/add_performance_tuning.md)
  - [Tensor API-based Matmul Pipeline Optimization](best_practices/matmul_tensor_api_pipeline_opt.md)

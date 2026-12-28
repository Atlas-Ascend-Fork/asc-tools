# npu-compute用户手册

<!--
文档维护说明
中英文混排时，中文与英文之间不加空格。保留英文短语、命令和参数内部必要的空格。
本文件是用户手册的完整文件索引。新增、删除、重命名页面或调整标题时，同步更新对应目录索引、链接和页面一级标题。
目录节点使用对应目录名的同名文件，叶子节点直接链接到内容文件。
-->

- [npu-compute命令行工具使用说明](introduction.md)
- [性能数据采集](metric_collection/metric_collection.md)
  - [Set和Section](metric_collection/sets_and_sections.md)
  - [Section介绍](metric_collection/sections.md)
  - [重放模式](metric_collection/replay.md)
  - [采集结果的可复现性](metric_collection/reproducibility.md)
- [性能指标基础](metrics/metrics.md)
  - [硬件模型](metrics/hardware_model.md)
  - [指标与统计口径](metrics/metrics_guide.md)
- [性能报告](reports/reports.md)
  - [基础信息与性能汇总](reports/basic_info/basic_info.md)
    - [HardwareInfo.jsonl](reports/basic_info/hardware_info.md)
    - [summary.jsonl](reports/basic_info/summary_jsonl.md)
  - [性能指标文件](reports/metric_files/metric_files.md)
    - [ArithmeticUtilization.csv](reports/metric_files/arithmetic_utilization.md)
    - [PipeUtilization.csv](reports/metric_files/pipe_utilization.md)
    - [ResourceConflictRatio.csv](reports/metric_files/resource_conflict_ratio.md)
    - [Memory.csv](reports/metric_files/memory.md)
    - [MemoryL0.csv](reports/metric_files/memory_l0.md)
    - [MemoryUB.csv](reports/metric_files/memory_ub.md)
    - [L2Cache.csv](reports/metric_files/l2_cache.md)
    - [SIMT性能数据](reports/metric_files/simt_performance_data.md)
  - [性能数据库](reports/database/database.md)
    - [summary.db](reports/database/summary_db.md)
  - [时间线文件](reports/timelines/timelines.md)
    - [AiCoreOccupancy.json](reports/timelines/aicore_occupancy.md)
    - [PipeTrace.json](reports/timelines/pipe_trace.md)
    - [SimtWarpOccupancy.json](reports/timelines/simt_warp_occupancy.md)
    - [CommunicationTrace.json](reports/timelines/communication_trace.md)
  - [通信汇总文件](reports/communication_summary/communication_summary.md)
    - [app_communication_summary.jsonl](reports/communication_summary/app_communication_summary.md)
  - [指令与源码信息](reports/instruction_and_source/instruction_info.md)
- [最佳实践](best_practices/best_practices.md)
  - [Add算子性能调优](best_practices/add_performance_tuning.md)
  - [基于Tensor API的Matmul算子流水优化](best_practices/matmul_tensor_api_pipeline_opt.md)

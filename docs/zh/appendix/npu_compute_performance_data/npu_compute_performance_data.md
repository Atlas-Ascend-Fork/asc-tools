# npu-compute性能数据

本文说明`npu-compute`报告中的指标、计算方法和数据范围。

<!-- 文档维护说明。附录说明报告结构、字段含义、统计口径和缺失值，采集命令、选项和操作步骤由主文档维护。保留旧版附录的锚点。 -->

## 公共说明

- [SIMT性能数据汇总](simt_performance_data.md)。
- <a name="section-csv公共字段"></a>[Section CSV公共字段](common.md#section-csv公共字段)。
- <a name="block与task指标的关系"></a>[Block与Task指标的关系](common.md#block与task指标的关系)。

## Section CSV文件

- <a name="arithmeticutilizationcube及vector指令占比和数量"></a>[`ArithmeticUtilization.csv`](arithmetic_utilization.md)。
- <a name="l2cachel2-cache访问计数和命中率"></a>[`L2Cache.csv`](l2_cache.md)。
- <a name="memory内存读写带宽和数据量"></a>[`Memory.csv`](memory.md)。
- <a name="memoryl0l0读写带宽"></a>[`MemoryL0.csv`](memory_l0.md)。
- <a name="memoryubub读写带宽"></a>[`MemoryUB.csv`](memory_ub.md)。
- <a name="pipeutilization计算和搬运单元耗时占比"></a>[`PipeUtilization.csv`](pipe_utilization.md)。
- <a name="resourceconflictratio资源冲突和等待占比"></a>[`ResourceConflictRatio.csv`](resource_conflict_ratio.md)。

## 其他报告文件

- [`app_communication_summary.jsonl`](app_communication_summary.md)记录各设备的计算、通信和重叠时长。
- <a name="application-replay通信产物"></a><a name="application-replay-通信产物"></a>[`CommunicationTrace.json`](communication_trace.md)记录计算和通信明细及设备级汇总区间。
- <a name="hardwareinfo主机和设备信息"></a>[`HardwareInfo.jsonl`](hardware_info.md)。
  - <a name="host-info"></a>[Host Info](hardware_info.md#host-info)。
  - <a name="device-info"></a>[Device Info](hardware_info.md#device-info)。
  - <a name="cpu-information"></a>[CPU Information](hardware_info.md#cpu-information)。
  - <a name="ai-core-information"></a>[AI Core Information](hardware_info.md#ai-core-information)。
  - <a name="memory-information"></a>[Memory Information](hardware_info.md#memory-information)。
- <a name="task与block占用时间线"></a>[`AiCoreOccupancy.json`](aicore_occupancy.md)记录task与block占用时间线。
- <a name="pipeline流水时间线"></a>[`PipeTrace.json`](pipe_trace.md)记录采样流水的忙碌区间。
  - <a name="顶层字段"></a>[文件结构](pipe_trace.md#文件结构)。
  - <a name="事件字段"></a>[事件字段](pipe_trace.md#事件字段)。
  - <a name="流水和轨道"></a>[轨道与区间](pipe_trace.md#轨道与区间)。
- <a name="occupancysimt-warp活动时间线"></a>[`SimtWarpOccupancy.json`](simt_warp_occupancy.md)记录SIMT向量函数的调用窗口及Warp活动区间。
- <a name="sqlite数据库"></a>[`summary.db`](summary_db.md)（性能数据库）。
  - <a name="pcsamplingpc采样状态累计计数"></a>[`PcSampling`](summary_db.md#pcsamplingpc采样状态累计计数)。
  - <a name="sourcecounter按原始指令地址汇总的执行计数和访存指标"></a><a name="sourcecounter"></a>[`SourceCounter`](summary_db.md#sourcecounter)。
- <a name="summarysection汇总和算子基础信息"></a>[`summary.jsonl`](summary_jsonl.md)。
  - <a name="performancehints"></a>[性能提示（PerformanceHints）](summary_jsonl.md#performancehints)。
  - <a name="section汇总记录"></a>[Section汇总记录](summary_jsonl.md#section汇总记录)。
  - <a name="roofline"></a>[Roofline](summary_jsonl.md#roofline)。
  - <a name="opinfosummary字段"></a>[OpInfoSummary字段](summary_jsonl.md#opinfosummary字段)。
  - [逐Kernel基础摘要](summary_jsonl.md#逐kernel基础摘要)。

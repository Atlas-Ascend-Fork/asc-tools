# 指标与统计口径

## 数据粒度

| 要回答的问题 | 统计对象与入口 |
|---|---|
| 哪一次调用、哪个设备？ | `application`模式下按进程、设备、算子和`launch_index`定位[逐Kernel基础摘要](../reports/basic_info/summary_jsonl.md#逐kernel基础摘要)。 |
| 一次任务花了多长时间？ | [算子概览](../reports/basic_info/summary_jsonl.md#opinfosummary字段)中的`Task Duration(us)`来自任务起止记录。 |
| 哪个执行对象耗时较长？ | Section CSV以Block和Sub-block标识逻辑执行对象。对照同一核侧和角色的行，进一步查看[时间线](../reports/timelines/aicore_occupancy.md)。 |
| 哪些Warp活跃，哪些地址经常出现等待？ | [Occupancy](../metric_collection/sections.md#occupancy)按Warp显示区间，[PmSampling](../metric_collection/sections.md#pmsampling)按指令地址累计采样次数。 |

例如，两个并行Block的执行时间分别为8 μs和6 μs，累计核时间为14 μs。若它们同时开始且任务在较长的Block结束时完成，Task耗时为8 μs。实际报告以任务起止记录为准。

## 指标类型和单位

计数记录事件出现的次数。周期数除以频率（MHz）得到微秒数。流水占比、命中率和带宽使用率按无量纲比值输出，例如`0.6`表示60%。PMU数据量以1024 B为1 KB，带宽标签为GB/s，换算见下表。[Roofline](../reports/basic_info/summary_jsonl.md#roofline)中的参考带宽按其绘图公式换算。

## Section CSV公共字段

<!--
文档维护说明
将重复字段定义合并到本节。明确区分缺失或不适用的值与采集到的零值。
-->

Section CSV记录Block/sub-block明细，每个逻辑执行对象一行。Task级指标保存在`summary.jsonl`，按Section汇总AIC和AIV指标，省略`block_id`和`sub_block_id`。CSV中的`NA`表示当前Core不适用或所需数据不可用，`0`表示数值零。

| 字段名 | 字段解释 |
|---|---|
| `block_id` | 逻辑Block编号。 |
| `sub_block_id` | `cubeN`或`vectorN`，其中`N`为Block内的逻辑Sub-block编号。 |
| `aic_total_cycles`、`aiv_total_cycles` | 对应侧总周期数。 |
| `aic_time(us)`、`aiv_time(us)` | 对应侧执行时间，等于总周期数除以Core频率（MHz）。 |

`Memory`、`MemoryL0`和`MemoryUB`的带宽按数据量和耗时计算，单位标为GB/s。混合算子同时有AIC、AIV数据且Task Log有效时使用Task耗时，否则使用对应Core的执行时间。

## Block与Task指标的关系

Task指标直接使用Task PMU计数计算。下表给出同一侧、同一Task、采集范围一致且Block样本完整时的等效关系。$C_b$为Block周期，$P_b$为Event计数，$Q_b$为字节数，$F$为对应侧频率（MHz），$t_b=C_b/F$为执行时间（us），$T$为Task Log耗时（us）。

| 指标 | Block到单次Task的关系 | 与CSV对照时的区别 |
|---|---|---|
| 总周期、指令数、L2访问计数 | $C_{\mathrm{task}}=\sum_b C_b$，可加Event计数$P_{\mathrm{task}}=\sum_b P_b$。 | 对应累计值，不是Block均值。 |
| 执行时间、流水线活跃时间 | 同频率时，$C_{\mathrm{task}}/F=\sum_b t_b$；活跃时间为$\sum_b P_b/F$。 | 是累计核时间，不能代替端到端Task耗时。 |
| 数据量 | 线性换算时$Q_{\mathrm{task}}=\sum_b Q_b$，KB按字节数除以`1024`。 | 含截零、取整等非线性修正的字段按原字段公式重算，不保证派生值可直接相加。 |
| 活跃、等待和冲突ratio | $\frac{\sum_b P_b}{\sum_b C_b}$，相当于按周期加权的比例。 | 不是各Block ratio的算术平均；多个分子Event按字段定义组合。 |
| L2命中率、I-cache miss rate | L2为$\frac{\sum_b \mathrm{hit}_b}{\sum_b \mathrm{access}_b}$；I-cache为$\frac{\sum_b \mathrm{miss}_b}{\sum_b \mathrm{access}_b}$。 | 按访问量加权，两者都按无量纲比值输出；分母为零时按对应字段规则处理。 |
| 以累计执行时间为分母的带宽 | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b t_b}$，输出标签为GB/s。 | 相当于按执行时间加权的Block带宽，不是带宽之和。 |
| active bandwidth | $\frac{\sum_b Q_b\times10^6}{1024^3\times\sum_b \mathrm{active\_time}_b}$。 | 按活跃时间加权；非线性修正的分子仍按原公式重算。 |
| 以统一Task耗时为分母的带宽 | $\frac{Q_{\mathrm{task}}\times10^6}{1024^3\times T}$。 | 若各Block CSV也使用相同`T`且数据量可加，则对应这些Block带宽之和。 |
| Section内的带宽使用率 | 先计算Task带宽，再应用对应理论带宽和截断规则。 | 不直接平均或累加各Block使用率；OpInfoSummary的GM使用率见其独立公式。 |

对照CSV时，需确认Replay、采集范围、有效频率和时间分母。summary使用当前有效频率，缺失时回退对应额定频率，两者均缺失时相关指标为`"NA"`。计算使用未舍入输入，按显示值复算可能有末位误差。

Task的`read_main_memory_datas(KB)`和`write_main_memory_datas(KB)`分别汇总已采集两侧的主存读写量。任一已采集侧缺少对应事件时，该字段为`"NA"`。

例如，同一侧两个Block的活跃周期分别为80和20，总周期分别为100和200。样本完整且范围一致时，Task活跃占比为`(80 + 20) / (100 + 200) ≈ 0.333333`。直接平均两个Block的占比会得到`0.45`，使总周期较少的Block权重过高。

## 数据有效性

- CSV的`NA`、JSONL的字符串`"NA"`和[SQLite](../reports/database/summary_db.md)中对应的`NULL`表示该值不可用。统计均值时要排除缺失值，并保留有效的`0`。
- 分母为零时按具体字段的定义处理。例如[L2命中率](../reports/metric_files/l2_cache.md)在计数齐全、总访问量为零时记录`0`。解释该值时应同时查看访问次数。
- 整张表为空或整个文件缺失时，先参阅[检查采集结果](../reports/reports.md)，再判断哪些数据可用于比较。

[用户手册目录](../README.md) · 下一章[性能报告](../reports/reports.md)

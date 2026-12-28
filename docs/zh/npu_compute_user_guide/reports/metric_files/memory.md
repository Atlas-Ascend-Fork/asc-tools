# Memory.csv

`Memory.csv`记录主存、L1和UB的读写带宽、数据量及搬运指令指标。

采集[Memory](../../metric_collection/sections.md#memory)时，每个逻辑执行对象对应一行。Task级指标见[Section汇总记录](../basic_info/summary_jsonl.md#section汇总记录)。公共字段和缺失值说明见[Section CSV公共字段](../../metrics/metrics_guide.md#section-csv公共字段)。

## 指标说明

| 字段名 | 字段解释 |
|---|---|
| `aic_l1_read_bw(GB/s)` | AIC从L1读取数据的平均带宽，单位为GB/s。 |
| `aic_l1_write_bw(GB/s)` | AIC向L1写入数据的平均带宽，单位为GB/s。 |
| `aic_main_mem_read_bw(GB/s)` | AIC主存读取平均带宽，单位为GB/s。 |
| `aic_main_mem_write_bw(GB/s)` | AIC主存写入平均带宽，单位为GB/s。 |
| `aic_mte1_instructions` | AIC执行的MTE1指令条数。 |
| `aic_mte1_ratio` | AIC MTE1活跃周期占总周期的比值。 |
| `aic_mte2_instructions` | AIC执行的MTE2指令条数。 |
| `aic_mte2_ratio` | AIC MTE2活跃周期占总周期的比值。 |
| `aic_mte3_instructions` | AIC执行的MTE3指令条数。 |
| `aic_mte3_ratio` | AIC MTE3活跃周期占总周期的比值。 |
| `aiv_ub_to_gm_bw(GB/s)` | 从UB搬运到GM的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_gm_to_ub_bw(GB/s)` | AIV GM到UB相关平均带宽，单位为GB/s。 |
| `aiv_main_mem_read_bw(GB/s)` | AIV主存读取平均带宽，单位为GB/s。 |
| `aiv_main_mem_write_bw(GB/s)` | AIV主存写入平均带宽，单位为GB/s。 |
| `aiv_mte2_instructions` | AIV执行的MTE2指令条数。 |
| `aiv_mte2_ratio` | AIV MTE2活跃周期占总周期的比值。 |
| `aiv_mte3_instructions` | AIV执行的MTE3指令条数。 |
| `aiv_mte3_ratio` | AIV MTE3活跃周期占总周期的比值。 |
| `read_main_memory_datas(KB)` | 当前数据行对应Core从主存读取的数据量，单位为KB。 |
| `write_main_memory_datas(KB)` | 当前数据行对应Core向主存写入的数据量，单位为KB。 |
| `GM_to_L1_datas(KB)` | 从GM搬运到L1的数据量，单位为KB。 |
| `GM_to_L1_bw_usage_rate` | GM到L1通路平均带宽占配置最大带宽的比值，最高为1。 |
| `L0C_to_L1_datas(KB)` | 从L0C搬运到L1的数据量，单位为KB。 |
| `L0C_to_L1_bw_usage_rate` | L0C到L1通路平均带宽占配置最大带宽的比值，最高为1。 |
| `L0C_to_GM_datas(KB)` | 从L0C搬运到GM的数据量，单位为KB。 |
| `L0C_to_GM_bw_usage_rate` | L0C到GM通路平均带宽占配置最大带宽的比值，最高为1。 |
| `GM_to_UB_datas(KB)` | 从GM搬运到UB的数据量，单位为KB。 |
| `GM_to_UB_bw_usage_rate` | GM到UB通路平均带宽占配置最大带宽的比值，最高为1。 |
| `UB_to_GM_datas(KB)` | 从UB搬运到GM的数据量，单位为KB。当前所需插桩数据未提供，固定显示为NA。 |
| `UB_to_GM_bw_usage_rate` | UB到GM通路的带宽利用率。当前所需插桩数据未提供，固定显示为NA。 |

GM到UB的数据量使用主存读取计数扣除两类DCache未命中相关读取计数后计算，扣除结果小于零时按零处理。GM到L1和L0C到GM分别使用AIC主存读取和写入计数计算。

## 数据解读

以AIV搬入为例，当`aiv_mte2_instructions`大于零且相关数据有效时，用`GM_to_UB_datas(KB)`除以该指令数可估算平均搬运粒度。若粒度小，可结合[PH04](../basic_info/summary_jsonl.md#performancehints)检查是否能合并相邻搬运。

主存读取量还可能包含其他来源的访问。分析GM到UB的数据时使用该通路的专有字段，再结合[L2Cache](../metric_files/l2_cache.md)查看缓存访问情况。各通路使用率按配置的最大带宽截断，算子概览的GM带宽使用率另有[计算公式](../basic_info/summary_jsonl.md#opinfosummary字段)。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

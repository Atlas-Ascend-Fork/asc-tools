# MemoryL0.csv

`MemoryL0.csv`记录AIC的L0读写带宽。

采集[MemoryL0](../../metric_collection/sections.md#memoryl0)时，每个逻辑执行对象对应一行。Task级指标见[Section汇总记录](../basic_info/summary_jsonl.md#section汇总记录)。公共字段和缺失值说明见[Section CSV公共字段](../../metrics/metrics_guide.md#section-csv公共字段)。

## 指标说明

| 字段名 | 字段解释 |
|---|---|
| `aic_l0a_read_bw(GB/s)` | L0A到Cube方向的读取带宽，单位为GB/s。 |
| `aic_l0a_write_bw(GB/s)` | L1到L0A方向的写入带宽，单位为GB/s。 |
| `aic_l0b_read_bw(GB/s)` | L0B到Cube方向的读取带宽，单位为GB/s。 |
| `aic_l0b_write_bw(GB/s)` | L1到L0B方向的写入带宽，单位为GB/s。 |
| `aic_l0c_read_bw_cube(GB/s)` | L0C到Cube方向的读取带宽，单位为GB/s。 |
| `aic_l0c_write_bw_cube(GB/s)` | Cube到L0C方向的写入带宽，单位为GB/s。 |

## 数据解读

以L0A为例，写入方向是L1向L0A搬入，读取方向是Cube从L0A取数。同一批输入可在计算中多次读取，读写带宽可能不同。

若两路输入带宽差异明显，先核对矩阵维度和数据复用方式，再结合[PipeUtilization](../metric_files/pipe_utilization.md)的MTE1与Cube活跃周期、[ResourceConflictRatio](../metric_files/resource_conflict_ratio.md)的Cube等待周期判断是否有供数等待。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

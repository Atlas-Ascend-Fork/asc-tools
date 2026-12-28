# MemoryUB.csv

`MemoryUB.csv`记录AIV的UB读写带宽。

采集[MemoryUB](../../metric_collection/sections.md#memoryub)时，每个逻辑执行对象对应一行。Task级指标见[Section汇总记录](../basic_info/summary_jsonl.md#section汇总记录)。公共字段和缺失值说明见[Section CSV公共字段](../../metrics/metrics_guide.md#section-csv公共字段)。

## 指标说明

| 字段名 | 字段解释 |
|---|---|
| `aiv_ub_read_bw_vector(GB/s)` | UB到Vector方向的数据读取带宽，单位为GB/s。 |
| `aiv_ub_write_bw_vector(GB/s)` | Vector到UB方向的数据写入带宽，单位为GB/s。 |
| `aiv_ub_read_bw_gm(GB/s)` | 从UB读取数据并搬往GM的带宽，单位为GB/s。当前所需插桩数据未提供，固定显示为NA。 |
| `aiv_ub_write_bw_gm(GB/s)` | 代表GM向UB写入数据的平均带宽，单位为GB/s。 |

## 数据解读

`aiv_ub_write_bw_gm(GB/s)`描述从GM搬入UB的带宽，`aiv_ub_read_bw_vector(GB/s)`描述Vector从UB取数的带宽。若后者较高，结合算子逻辑检查同一份UB数据是否被多条向量指令反复读取。

当前`aiv_ub_read_bw_gm(GB/s)`固定为`NA`。查看主存写入总量可使用[Memory](../metric_files/memory.md)的`write_main_memory_datas(KB)`，该字段覆盖对应核侧的主存写入。指令级UB Bank冲突见[SourceCounter](../database/summary_db.md#sourcecounter)。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

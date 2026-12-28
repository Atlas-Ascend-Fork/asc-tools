# Set和Section

指标组（Section）围绕一类分析问题组织性能指标或时间线。预定义集合（Set）包含多个指标组，便于一次选取相关数据。各指标组的用途和采集条件见[Section介绍](sections.md)。

首次分析单个算子时，可以用默认集合查看整体情况。已明确分析目标时，可以只选择所需的Section，减少额外的采集轮次。运行`npu-compute --list-sets`和`npu-compute --list-sections`可分别确认安装版本的集合成员和指标组名称。

## 选择采集范围

| 采集需求 | 选择方式 | 实际采集内容 |
|---|---|---|
| 查看头开销、计算、搬运和缓存的基本情况 | `--set basic` | `Pipeline`、`PipeUtilization`、`Memory`、`MemoryL0`、`MemoryUB`、`L2Cache`、`ArithmeticUtilization`、`OverheadStat` |
| 同时检查指令、Warp、资源冲突和性能上限 | `--set full` | 在`basic`基础上增加`ResourceConflictRatio`、`PmSampling`、`SourceCounter`、`Roofline`、`Occupancy` |
| 比较主存访问量和缓存命中情况 | `--section Memory --section L2Cache` | 仅选择这两个Section |
| 查看应用中的通信和计算重叠 | `--replay-mode application --section Communication` | `Communication`独立于两个集合，使用应用模式 |

`kernel`模式下省略所有集合和指标组选项时，工具选择`basic`。显式指定后，工具按命令行顺序展开集合并保留每个Section第一次出现的位置。例如，`--section Memory --set basic`将`Memory`放在最前面。实际采集轮次由事件和采集方式决定。

## 数据依赖

部分派生指标需要其他Section提供的计数。要同时比较流水占比和活跃带宽，可执行以下命令。

```bash
npu-compute --section PipeUtilization --section Memory --section MemoryUB ./application
```

[PipeUtilization](sections.md#pipeutilization)提供流水活跃周期，[Memory](sections.md#memory)和[MemoryUB](sections.md#memoryub)提供计算部分活跃带宽所需的访存计数。单独采集流水时，即使占比有效，相关带宽也可能为`NA`。部分字段还依赖当前版本尚未提供的插桩数据，详见[报告文件索引](../reports/reports.md)中各CSV文件的字段说明。

## 采集前检查

`basic`和`full`都包含[Pipeline](sections.md#pipeline)，请按其要求编译算子。`full`还包含依赖SIMT指令的采集项，可先按[SIMT性能数据汇总](sections.md#simt性能数据汇总)确认适用范围。

[用户手册目录](../README.md) · 下一节[Section介绍](sections.md)

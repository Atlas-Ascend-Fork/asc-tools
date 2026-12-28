# app_communication_summary.jsonl

采集[Communication](../../metric_collection/sections.md#communication)并识别到设备时，工具生成设备级通信摘要。

`app_communication_summary.jsonl`每行一个JSON对象。每个进程的文件按设备分别汇总，每个已识别的设备对应一条记录。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `category` | string | 固定为`DeviceCommunicationSummary`。 |
| `Scope` | string | 固定为`Device`。 |
| `Device Id` | integer | 设备的逻辑编号。 |
| `Compute Duration(us)` | number或`"NA"` | 从计算区间的最早起点到最晚终点的时长，单位为微秒。缺少有效计算区间时为`"NA"`。 |
| `Communication Duration(us)` | number或`"NA"` | 从通信区间的最早起点到最晚终点的时长，单位为微秒。缺少有效通信区间时为`"NA"`。 |
| `Overlap Duration(us)` | number或`"NA"` | 同一设备的计算和通信时间范围的交集长度，单位为微秒。两个范围无正长度交集时为`0`。任一范围不可用时为`"NA"`。 |

计算和通信时间范围均包含各自最早起点与最晚终点之间的空档。每个设备独立计算重叠时长。三个时长分别对应通信时间线中同一设备融合分组内`Compute`、`Communication`和`Overlap`区间的长度。两个有效范围没有正长度交集时，摘要记录`0`，时间线省略`Overlap`区间。

以下示例中的区间单位均为微秒。设备0的计算区间为`[0, 10)`和`[20, 30)`，计算范围为`[0, 30)`。通信区间`[8, 22)`落在该范围内，重叠时长为14微秒。设备1的计算区间为`[0, 10)`，通信区间为`[20, 25)`，重叠时长为0。设备2只有计算区间`[0, 10)`，通信时长和重叠时长均为`"NA"`。

```jsonl
{"category":"DeviceCommunicationSummary","Scope":"Device","Device Id":0,"Compute Duration(us)":30,"Communication Duration(us)":14,"Overlap Duration(us)":14}
{"category":"DeviceCommunicationSummary","Scope":"Device","Device Id":1,"Compute Duration(us)":10,"Communication Duration(us)":5,"Overlap Duration(us)":0}
{"category":"DeviceCommunicationSummary","Scope":"Device","Device Id":2,"Compute Duration(us)":10,"Communication Duration(us)":"NA","Overlap Duration(us)":"NA"}
```

设备级汇总区间见[通信时间线](../timelines/communication_trace.md)。多进程报告的文件路径见[结果目录结构](../../introduction.md#结果目录结构)。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

# PipeTrace.json

选择[Pipeline](../../metric_collection/sections.md#pipeline)并获得有效记录时，工具生成`PipeTrace.json`。

按[查看报告](../../introduction.md#查看报告)中的步骤打开时间线，选定同一Replay和采样组，比较`MTE2_PIPE`与`VECTOR_PIPE`轨道。若某段搬入结束后才出现计算区间，可检查该段数据依赖。若要确认实际各Block的启动和结束时间，查看[AiCoreOccupancy.json](../timelines/aicore_occupancy.md)。

<a name="pipeline流水时间线"></a>

该文件记录采样流水的忙碌区间和用户打点，可用于查看同一Replay内各流水的活动和重叠情况。

<a name="顶层字段"></a>

## 文件结构

文件根节点为JSON对象，Chrome Trace事件保存在`traceEvents`中。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `displayTimeUnit` | string | 查看器显示单位，固定为`"ns"`。 |
| `profilingType` | string | 固定为`op`。 |
| `schemaVersion` | integer | 当前结构版本为1。 |
| `traceEvents` | array | 区间事件和轨道排序元数据组成的数组。空数组表示此次没有导出的事件。 |

## 事件字段

`ph`为`"M"`且`name`为`thread_sort_index`的事件用`args.sort_index`指定轨道顺序。统计区间时只读取`ph`为`"X"`的事件，其字段如下。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `ph` | string | 固定为`"X"`，表示完整区间。 |
| `name` | string | 区间名称，取流水名称、用户定义的区间名称、`MarkStamp<regionId>`或`Region<baseRegionId>`。 |
| `pid` | string | 轨道组标识。 |
| `tid` | string | 组内轨道标识。由流水名称和轨道后缀组成。 |
| `ts` | number | 区间起点，单位为微秒。数值有限且非负。 |
| `dur` | number | 区间时长，单位为微秒。数值有限且非负。 |
| `cname` | string | 可选，Chrome Trace支持的预留颜色名。 |
| `args` | object | 命名区间包含数值`trace_id`和ELF中的`pipe_type`，例如`PIPE_M`。 |

<a name="流水和轨道"></a>
<a name="分组和轨道"></a>

## 轨道与区间

用`(pid, tid)`定位轨道。同一流水的忙碌区间和用户打点分轨显示。

| 轨道示例 | 区间含义 |
|---|---|
| `MTE2_PIPE` | MTE2流水采样到的忙碌区间。 |
| `MTE2_MARK` | 用户定义的TraceID区间和独立的MarkStamp标记。 |

`MarkStamp<regionId>`持续一个Core周期，使用所在轨道的默认颜色。配对的标记可生成`Region<baseRegionId>`区间，颜色由`baseRegionId % 12`选取。

单个来源片段的`pid`为`group<group_id>.<core>`。合并多个片段时，`pid`包含进程、结果、设备和Replay标识。

```text
process<process_ordinal>.result<result_sequence>.device<device_id>.replay<replay_id>.group<group_id>.<core>
```

`process_ordinal`为来源进程目录的排序序号，`result_sequence`为结果序号，`device_id`和`replay_id`区分设备和Replay。`core`取`cubecore`、`veccore0`或`veccore1`。`group_id`表示硬件采样组编号（0～5），据此无法推断逻辑Block、物理Core或实际启用核数。

## 用户定义的TraceID区间

运行`npu-compute --section Pipeline -- ./app`时，工具从加载的设备ELF中读取`.ascend.meta.cannbotdslprofile`。DSL在该节写入UTF-8 JSON数组，每项包含`name`、`pipe_type`和数值`trace_id`（0～1023）。多个以NUL分隔的相同条目会去重。

例如，若表中有`{"pipe_type":"PIPE_M","trace_id":3,"name":"load3d_mmad"}`，同一block的CUBE流水采到START(3) 和STOP(3) 时，图上显示一个`load3d_mmad`区间。两端时间取自采样打点。未配对的用户标记以及普通MarkStamp仍独立显示。缺表、表损坏或对应键冲突时，已配对的区间沿用`Region3`等数值名称。工具按实际收到的标记作图，不插入padding MarkStamp。

## 时间基准和解读

流水数据可能因采集能力限制而不完整。时间线中的缺失区间不能直接解释为硬件空闲，遇到报告不完整时请查看采集日志。

各Replay以最早的有效采样时间为零点，时间轴相互独立。`ts`和`dur`均以微秒计，`displayTimeUnit`仅控制查看器的显示单位。事件结束时间为`ts + dur`，同一Replay内按`ts`判断事件先后。不同流水的忙碌区间可能重叠，Kernel耗时以Kernel自身的时间记录为准。时间线保留端点齐全的区间。

## 示例

以下为采样Group 0中`veccore0`上的一段Vector流水区间，从2微秒开始，持续1.5微秒。

```json
{
  "displayTimeUnit": "ns",
  "profilingType": "op",
  "schemaVersion": 1,
  "traceEvents": [
    {"ph":"X","name":"VECTOR","pid":"group0.veccore0","tid":"VECTOR_PIPE","ts":2,"dur":1.5,"cname":"rail_idle"}
  ]
}
```

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

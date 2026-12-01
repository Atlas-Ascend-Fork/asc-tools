# PipeTrace.json

<a name="pipeline流水时间线"></a>

`PipeTrace.json`记录采样流水的完整忙碌区间，可用于查看同一Replay内各流水的活动和重叠情况。

<a name="顶层字段"></a>

## 文件结构

文件根节点为JSON对象，Chrome Trace事件保存在`traceEvents`中。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `displayTimeUnit` | string | 查看器显示单位，固定为`"ns"`。 |
| `profilingType` | string | 固定为`op`。 |
| `schemaVersion` | integer | 当前结构版本为1。 |
| `traceEvents` | array | 完整区间事件数组。空数组表示此次没有导出的事件。 |

## 事件字段

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `ph` | string | 固定为`"X"`，表示完整区间。 |
| `name` | string | 区间名称，取流水名称、`MarkStamp<regionId>`或`Region<baseRegionId>`。 |
| `pid` | string | 轨道组标识。 |
| `tid` | string | 组内轨道标识。取对应的流水名称，普通事件中与`name`相同。 |
| `ts` | number | 区间起点，单位为微秒。数值有限且非负。 |
| `dur` | number | 区间时长，单位为微秒。数值有限且非负。 |
| `cname` | string | 事件颜色，由对应流水或DFX Region编号决定。 |

<a name="流水和轨道"></a>
<a name="分组和轨道"></a>

## 轨道与区间

同一轨道组内，各轨道显示对应硬件流水的忙碌区间。例如，`VECTOR`轨道显示Vector流水的忙碌区间。`(pid, tid)`标识文件中的一条轨道。

| 轨道名称 | `cname` | 区间含义 |
|---|---|---|
| SCALAR | startup | 标量流水的忙碌区间。 |
| VECTOR | rail_idle | 向量流水的忙碌区间。 |
| CUBE | rail_response | Cube流水的忙碌区间。 |
| MTE1 | thread_state_iowait | MTE1搬运流水的忙碌区间。 |
| MTE2 | yellow | MTE2搬运流水的忙碌区间。 |
| MTE3 | rail_animation | MTE3搬运流水的忙碌区间。 |
| FIXP | thread_state_unknown | Fixpipe流水的忙碌区间。 |

`MarkStamp<regionId>`持续一个Core周期，使用所在轨道的默认颜色。配对的标记可生成`Region<baseRegionId>`区间，颜色由`baseRegionId % 12`选取。

单个来源片段的`pid`为`group<group_id>.<core>`。合并多个片段时，`pid`包含进程、结果、设备和Replay标识。

```text
process<process_ordinal>.result<result_sequence>.device<device_id>.replay<replay_id>.group<group_id>.<core>
```

`process_ordinal`为来源进程目录的排序序号，`result_sequence`为结果序号，`device_id`和`replay_id`区分设备和Replay。`core`取`cubecore`、`veccore0`或`veccore1`。`group_id`表示硬件采样组编号（0～5），据此无法推断逻辑Block、物理Core或实际启用核数。

## 时间基准和解读

各Replay以最早的有效采样时间为零点，时间轴相互独立。`ts`和`dur`均以微秒计，`displayTimeUnit`仅控制查看器的显示单位。事件结束时间为`ts + dur`，同一Replay内按`ts`判断事件先后。不同流水的忙碌区间可能重叠，Kernel耗时以Kernel自身的时间记录为准。时间线保留端点齐全的区间。

## 示例

以下为采样Group 0中`veccore0`上的一段Vector流水区间，从2微秒开始，持续1.5微秒。

```json
{
  "displayTimeUnit": "ns",
  "profilingType": "op",
  "schemaVersion": 1,
  "traceEvents": [
    {"ph":"X","name":"VECTOR","pid":"group0.veccore0","tid":"VECTOR","ts":2,"dur":1.5,"cname":"rail_idle"}
  ]
}
```

[返回性能数据索引](npu_compute_performance_data.md)。

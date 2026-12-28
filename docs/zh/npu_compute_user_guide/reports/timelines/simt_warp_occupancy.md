# SimtWarpOccupancy.json

选择[Occupancy](../../metric_collection/sections.md#occupancy)并获得有效记录时，工具生成`SimtWarpOccupancy.json`。

先查看`alignmentMode`，再选取同一VF调用中的Warp比较起止时间。若个别Warp持续时间较长，可结合[PmSampling](../database/summary_db.md#pcsampling)查看采样中常见的等待状态。

<a name="occupancysimt-warp活动时间线"></a>

<a name="simtwarpoccupancyjsonsimt-warp活动时间线"></a>

该文件记录SIMT向量函数（VF）的调用窗口和Warp的活动区间。task和block的时间区间见[task与block占用时间线](../timelines/aicore_occupancy.md)。

## 文件结构

文件根节点为JSON对象，Chrome Trace事件保存在`traceEvents`中。

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `traceEvents` | array | 包含VF和Warp区间事件及轨道元数据。 |
| `alignmentMode` | string | Warp时间戳的对齐状态，取值见「时间基准和解读」。 |
| `alignedWarpCount` | integer | 已对齐的Warp事件数。 |
| `unalignedWarpCount` | integer | 使用本地时钟的Warp事件数。 |
| `windowSource` | string | VF窗口的数据来源，固定为`"NPUBIT_VECTOR_FUNCTION_UTILIZATION"`。 |
| `syscntFrequencyMHz` | number | 设备系统计数器频率，单位为MHz。不可用时为0。 |
| `syscntOrigin` | string | 最早有效VF窗口的起点，以十进制字符串保存。有有效窗口时提供。 |

## 事件字段

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `ph` | string | `"X"`表示完整区间，`"M"`表示轨道组或轨道的元数据。 |
| `name` | string | 区间名称或元数据类型。`process_name`和`thread_name`分别设置轨道组名称和轨道名称。 |
| `cat` | string | 区间类别，取`"SIMT VF"`或`"SIMT Warp"`。 |
| `pid` | integer | 轨道组标识。 |
| `tid` | integer | 组内轨道标识。 |
| `ts` | number | 区间起点，仅用于`"X"`事件。单位取决于时钟来源。 |
| `dur` | number | 区间时长，仅用于`"X"`事件。单位取决于时钟来源。 |
| `args` | object | 区间的子核标识、计数器或时钟信息，以及元数据中的显示名称或排序索引。 |

<a name="分组和轨道"></a>

## 轨道与区间

时间线按核编号`args.aicore_id`和子核编号`args.subcore_id`组织轨道组。`(pid, tid)`标识文件中的一条轨道。同一子核中，使用本地时钟的Warp区间使用独立的`pid`。

| 轨道 | 区间含义 |
|---|---|
| `block` | `cat`为`SIMT VF`。每个区间对应该子核上的一次SIMT VF调用，边界为`args.start_syscnt`和`args.end_syscnt`中的设备系统计数器值。 |
| `warp <ID>` | `cat`为`SIMT Warp`。每个区间对应一次Warp活动。Warp编号记录在`args.warp_id`中，需结合所在轨道组和事件判断。同一个Warp编号可以在不同调用中出现。 |

<a name="对齐状态"></a>

<a name="时间单位和比较范围"></a>

## 时间基准和解读

`alignmentMode`说明Warp事件使用的时间基准。

| `alignmentMode` | 含义 |
|---|---|
| `same_replay_syscnt` | 所有Warp事件均已对齐到同一报告的设备系统计数器时间轴。 |
| `partial_same_replay_syscnt` | 已对齐的Warp和使用本地时钟的Warp同时存在。 |
| `per_subcore_clock` | 所有Warp事件均使用各自子核的本地时钟。 |

VF窗口与已对齐的Warp事件共用`syscntOrigin`作为系统计数器原点。该值取有效VF窗口的最早起点，以十进制字符串保存。VF区间以`syscntFrequencyMHz`换算为微秒。每次VF调用中，启动最早的Warp映射到该VF的起点，其余Warp按与该Warp的本地时钟差换算偏移。已对齐Warp事件中的`args.vf_start_syscnt`记录关联VF的系统计数器起点。

未对齐的Warp显示在带`(local clock)`的轨道组中，以该子核最早的Warp起始时钟值为零点。有可用核频率时，Warp的本地偏移和`dur`均按核频率换算为微秒。`args.clock_frequency_source`为`current`或`rated`时，`args.clock_frequency_mhz`分别记录采用的当前或额定频率。该核的频率不可用时，`clock_frequency_source`为`unavailable_raw_ticks`，`ts`和`dur`保留为本地时钟tick。所有Warp事件均保留原始`start_time_raw`、`end_time_raw`和`duration_raw`。

同一份报告内，可在公共时间轴上比较已对齐事件的`ts`。带`(local clock)`的轨道组应分别解读。`AiCoreOccupancy.json`以各自Task起点归零，两份文件的`ts`各有自己的原点。

## 示例

例如，`syscntOrigin = 1000`，设备系统计数器频率为100 MHz，某VF从计数1300开始，则VF的`ts = 3`微秒。某Warp比该VF中最早记录到的Warp晚200个本地tick，持续500个tick。若采用的核频率为1000 MHz，则该Warp的`ts = 3.2`微秒，`dur = 0.5`微秒。

下面的JSON片段展示一个VF窗口和与之对齐的两个Warp。`syscntOrigin`来自更早的VF窗口。

```json
{
  "alignmentMode": "same_replay_syscnt",
  "windowSource": "NPUBIT_VECTOR_FUNCTION_UTILIZATION",
  "syscntFrequencyMHz": 100,
  "alignedWarpCount": 2,
  "unalignedWarpCount": 0,
  "syscntOrigin": "1000",
  "traceEvents": [
    {"ph":"M","name":"process_name","pid":1,"tid":0,"args":{"name":"aiv0"}},
    {"ph":"M","name":"thread_name","pid":1,"tid":-1,"args":{"name":"block"}},
    {
      "ph":"X","cat":"SIMT VF","name":"block","pid":1,"tid":-1,"ts":3,"dur":1,
      "args":{"start_syscnt":"1300","end_syscnt":"1400","vf_instr_address":4096,"aicore_id":0,"subcore_id":0}
    },
    {"ph":"M","name":"thread_name","pid":1,"tid":0,"args":{"name":"warp 0"}},
    {
      "ph":"X","cat":"SIMT Warp","name":"warp 0","pid":1,"tid":0,"ts":3,"dur":0.4,
      "args":{
        "function_name":"example_vf","warp_id":0,"aicore_id":0,"subcore_id":0,"vf_instr_address":4096,
        "start_time_raw":10000,"end_time_raw":10400,"duration_raw":400,
        "clock_frequency_mhz":1000,"clock_frequency_source":"current","vf_start_syscnt":"1300"
      }
    },
    {"ph":"M","name":"thread_name","pid":1,"tid":1,"args":{"name":"warp 1"}},
    {
      "ph":"X","cat":"SIMT Warp","name":"warp 1","pid":1,"tid":1,"ts":3.2,"dur":0.5,
      "args":{
        "function_name":"example_vf","warp_id":1,"aicore_id":0,"subcore_id":0,"vf_instr_address":4096,
        "start_time_raw":10200,"end_time_raw":10700,"duration_raw":500,
        "clock_frequency_mhz":1000,"clock_frequency_source":"current","vf_start_syscnt":"1300"
      }
    }
  ]
}
```

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

# AiCoreOccupancy.json

<a name="task与block占用时间线"></a>

<!-- 文档维护说明。此页说明时间线的格式、字段、时间基准和解读规则。采集命令与选项统一放在npu-compute主文档。 -->

`AiCoreOccupancy.json`记录task的起止时间，以及task中各block和sub-block的时间区间。SIMT向量函数及Warp的活动区间见[SIMT Warp活动时间线](../timelines/simt_warp_occupancy.md)。

## 文件结构

文件根节点为JSON对象，Chrome Trace事件保存在`traceEvents`中。

| 字段          | JSON类型 | 含义                                               |
| ------------- | -------- | -------------------------------------------------- |
| `timeOrigin`  | string   | 固定为`"task-local"`，表示每个Task的起点分别归零。 |
| `status`      | string   | 固定为`"complete"`，表示这份时间线已完整生成。     |
| `diagnostics` | array    | 诊断消息的字符串数组。没有诊断消息时为空数组。     |
| `traceEvents` | array    | 包含区间事件和轨道元数据。                         |

## 事件字段

| 字段   | JSON类型 | 含义                                                                              |
| ------ | -------- | --------------------------------------------------------------------------------- |
| `ph`   | string   | `"X"`表示完整区间，`"M"`表示轨道组或轨道的元数据。                                |
| `name` | string   | 区间名称或元数据类型。`process_name`和`thread_name`分别设置轨道组名称和轨道名称。 |
| `cat`  | string   | 区间类别，取`"task"`或`"block"`。                                                 |
| `pid`  | integer  | 轨道组标识。                                                                      |
| `tid`  | integer  | 组内轨道标识。                                                                    |
| `ts`   | number   | 区间起点，单位为微秒，仅用于`"X"`事件。                                           |
| `dur`  | number   | 区间时长，单位为微秒，仅用于`"X"`事件。                                           |
| `args` | object   | 区间的任务标识、计数器和逻辑Block信息，以及元数据中的显示名称或排序索引。         |

以下为区间事件中`args`包含的标识字段。

| 字段                             | JSON类型 | 含义                                                                                                                                                               |
| -------------------------------- | -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `launchSequence`、`replayId`     | string   | Kernel调用序号和Replay编号，以十进制字符串表示。                                                                                                                   |
| `deviceId`、`taskId`、`streamId` | integer  | 设备、Task和Stream编号。                                                                                                                                           |
| `coreType`                       | string   | 逻辑执行对象的核类型，取`"AIC"`或`"AIV"`。                                                                                                                         |
| `blockId`、`subBlockId`          | integer  | 逻辑Block和Sub-block编号。                                                                                                                                         |
| `coreId32`、`coreId128`          | integer  | 分别为32字节BlockLog和128字节PMU记录中的观测核编号。                                                                                                               |
| `physicalCoreVerified`           | boolean  | 固定为`false`。即使两个观测核编号一致，轨道仍按逻辑执行对象解释。                                                                                                  |
| `identityAssociation`            | string   | `"consistent observed IDs"`表示Task中的观测核编号一致且通过区间重叠检查。`"logical block; physical core unverified"`表示因编号冲突或PMU区间重叠而按逻辑Block关联。 |

<a name="轨道与标识"></a>
<a name="分组和轨道"></a>

## 轨道与区间

每个轨道组显示一次task及其block的执行区间。`(pid, tid)`标识文件中的一条轨道。`Task window`轨道排在首行，显示整个task的起止区间。随后是显示block与sub-block区间的AIC和AIV轨道，各核类型内按`blockId`和`subBlockId`的数值排序。`AIC0`、`AIV0`等轨道名是组内显示编号，按核类型分别从0开始。区间名称保留原始逻辑编号，例如`AIC BLOCK2`和`AIV BLOCK2 SUBBLOCK0`。

<a name="区间和时间基准"></a>

## 时间基准和解读

每个设备使用首轮PMU重放的数据。每组Kernel调用、设备、Replay、Task和Stream对应一个轨道组，以本组Task起点为零点。同一轨道组内可按`ts`比较事件起点。各轨道组和SIMT Warp活动时间线各有自己的时间原点。

| 区间或字段                                   | 数据来源与含义                                                                                                                                       |
| -------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Task window`                                | 起止边界来自TaskLog（`0x00/0x01`），原始计数器见`args.taskStartCounter`和`args.taskEndCounter`。                                                     |
| Block或Sub-block区间                         | 起止边界来自匹配的128字节Block PMU记录（`0x29`），原始值见`args.blockStartCounter`和`args.blockEndCounter`。`blockCounterSource`固定为`"PMU 0x29"`。 |
| `blockLogStartCounter`、`blockLogEndCounter` | BlockLog（`0x24/0x25`）的原始边界，可与图上使用的PMU边界不同。                                                                                       |
| `pmuTotalCycles`                             | 同一条`0x29`记录中的周期计数。图上区间的`dur`由起止系统计数器之差换算，表示经过的时间。                                                              |

原始计数器和`pmuTotalCycles`以十进制字符串保存。`ts`和`dur`是以微秒为单位的数字。设`f`为`args.systemCounterFrequencyHz`中的设备系统计数器频率，`ts = (区间起点 - Task起点) × 10^6 / f`，`dur = (区间终点 - 区间起点) × 10^6 / f`。

两类记录的观测核编号冲突，或同一观测核上的PMU区间重叠时，时间线保留逻辑轨道和原始观测编号，并写入`diagnostics`。生成有效时间线需要可用的系统计数器频率、完整的TaskLog和BlockLog边界，以及可唯一匹配的`0x29`记录。两类Block区间都须落在Task窗口内。对于观测核编号一致的Task，同一观测核上的BlockLog区间重叠会使时间线无效。

## 示例

设备系统计数器频率为100 MHz时，Task起止计数1000和2000对应`ts = 0`、`dur = 10`。若某Block的PMU起止计数为1200和1500，则该Block的`ts = 2`、`dur = 3`，单位均为微秒。

下面的JSON片段展示同一分组中的Task窗口和`AIC0`轨道。片段保留区间、轨道名称和主要事件参数。

```json
{
  "timeOrigin": "task-local",
  "status": "complete",
  "diagnostics": [],
  "traceEvents": [
    {
      "ph": "M",
      "name": "process_name",
      "pid": 1,
      "tid": 0,
      "args": { "name": "launch 0 device 0 replay 1 task 7 stream 3" }
    },
    {
      "ph": "M",
      "name": "thread_name",
      "pid": 1,
      "tid": 0,
      "args": { "name": "Task window" }
    },
    {
      "ph": "X",
      "cat": "task",
      "name": "Task",
      "pid": 1,
      "tid": 0,
      "ts": 0,
      "dur": 10,
      "args": {
        "launchSequence": "0",
        "deviceId": 0,
        "replayId": "1",
        "taskId": 7,
        "streamId": 3,
        "systemCounterFrequencyHz": 100000000,
        "taskStartCounter": "1000",
        "taskEndCounter": "2000"
      }
    },
    {
      "ph": "M",
      "name": "thread_name",
      "pid": 1,
      "tid": 1,
      "args": { "name": "AIC0" }
    },
    {
      "ph": "X",
      "cat": "block",
      "name": "AIC BLOCK2",
      "pid": 1,
      "tid": 1,
      "ts": 2,
      "dur": 3,
      "args": {
        "launchSequence": "0",
        "deviceId": 0,
        "replayId": "1",
        "taskId": 7,
        "streamId": 3,
        "systemCounterFrequencyHz": 100000000,
        "taskStartCounter": "1000",
        "taskEndCounter": "2000",
        "coreType": "AIC",
        "blockId": 2,
        "subBlockId": 0,
        "coreId32": 3,
        "coreId128": 3,
        "physicalCoreVerified": false,
        "blockCounterSource": "PMU 0x29",
        "pmuTotalCycles": "3000",
        "blockStartCounter": "1200",
        "blockEndCounter": "1500",
        "blockLogStartCounter": "1190",
        "blockLogEndCounter": "1510"
      }
    }
  ]
}
```

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

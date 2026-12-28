# CommunicationTrace.json

采集[Communication](../../metric_collection/sections.md#communication)时，`CommunicationTrace.json`记录计算和通信明细，以及设备级计算、通信和重叠区间。

## 文件结构

文件根节点为Chrome Trace事件数组，直接存放区间事件和轨道元数据。数组为空时，没有可用的事件。`process_name`和`thread_name`分别设置轨道组名称和轨道名称，`process_sort_index`和`thread_sort_index`设置显示顺序。

## 事件字段

| 字段 | JSON类型 | 含义 |
|---|---|---|
| `ph` | string | `"X"`表示完整区间，`"M"`表示轨道组或轨道的元数据。 |
| `name` | string | 区间名称或元数据类型。 |
| `pid` | integer | 轨道组标识。 |
| `tid` | integer | 组内轨道标识。轨道组元数据的`tid`为`0`。 |
| `ts` | number | 区间起点，单位为微秒，仅用于`"X"`事件。 |
| `dur` | number | 区间时长，单位为微秒，仅用于`"X"`事件。 |
| `args` | object | 区间可附带任务、指令或设备级汇总属性，属性值以字符串保存。元数据可包含显示名称或排序索引。 |

<a name="时间线轨道"></a>
<a name="分组和轨道"></a>

## 轨道与区间

时间线按设备和区间类型组织轨道组。轨道组名称中的`<deviceId>`为设备编号。查看器通过`(pid, tid)`将区间显示在对应轨道上。

| 轨道组 | 轨道 | 区间含义 |
|---|---|---|
| `AiCpu-Compute-Npu<deviceId>` | `Stream<streamId>`或`Stream unresolved` | AiCpu通信场景中的Kernel计算区间。设备TaskLog提供起止边界。区间使用Kernel名称，名称不可用时显示`AiCpu-Comp-Launch`。 |
| `AiCpu-Communication-Npu<deviceId>` | `Plane <planeId>`，Plane信息不可用时为`Communication` | `AiCpu-Comm-Task`为用设备TaskLog配对并关联HCCL任务记录得到的通信任务区间。 |
| `Ccu-Compute-Npu<deviceId>` | `Stream<streamId>`或`Stream unresolved` | CCU通信场景中的Kernel计算区间。展示Cube、Vector或融合计算任务。区间使用Kernel名称，名称不可用时显示`Ccu-Comp-Launch`。 |
| `Ccu-Communication-Npu<deviceId>` | `Communication` | `Wait`为等待指令区间，`LoopGroup`为循环组指令区间，均来自设备CCU Mission记录。 |
| `AIV-Npu<deviceId>` | `Compute` | Kernel计算任务区间，起止边界来自设备TaskLog。区间使用Kernel名称，名称不可用时显示`AIV-Comp-Launch`。 |
| `AIV-Npu<deviceId>` | `block<blockId>-cube0` | Cube侧的Block区间，名为`cube time`。起止边界来自设备BlockLog。 |
| `AIV-Npu<deviceId>` | `block<blockId>-vector0`、`block<blockId>-vector1` | Vector侧的两个逻辑子Block轨道，按已采到的Block显示。`vector time`表示设备BlockLog中的Block执行区间，配对的设备打点也绘制在所属Vector轨道。 |
| `Computation-Communication-Fusion-Npu<deviceId>` | `compute` | `Compute`从该设备最早的计算开始时间延伸到最晚的计算结束时间。 |
| `Computation-Communication-Fusion-Npu<deviceId>` | `communication` | `Communication`从该设备最早的通信开始时间延伸到最晚的通信结束时间。 |
| `Computation-Communication-Fusion-Npu<deviceId>` | `overlap` | `Overlap`为`Compute`和`Communication`两个区间中长度大于零的交集。 |

计算轨道的`Stream<streamId>`使用该计算任务对应的Runtime TaskTrack流号。关联不到可用流号时，AiCpu和CCU的计算区间显示在`Stream unresolved`轨道上。例如，双卡CCU样例在`Ccu-Compute-Npu4`的`Stream61`轨道显示`vector_add`的Kernel计算区间，在`Ccu-Communication-Npu4`的`Communication`轨道显示`StreamId=60`的`Wait`和`LoopGroup`区间。

### AIV打点

工具根据算子上报的AIV预定义和自定义时间打点，在时间线上绘制配对成功的打点区间。

AIV轨道先显示`Compute`，再按`blockId`升序显示Block轨道。同一Block按`cube0`、`vector0`、`vector1`排序。轨道名中的`blockId`和`0`、`1`是逻辑Block及子Block编号。BlockLog和打点记录的Core编号可分别查看`BlockLog Core Id`和`Physical Core Id`。

工具按打点的逻辑编号和设备时间戳将其关联到唯一的Vector Block，并在同一Block和物理Core内配对。

| 打点类型 | 区间名称 | 配对方式 |
|---|---|---|
| 预定义通信打点 | 操作名，例如`INIT`、`COMMIT`、`WAIT`、`QUERY`、`FINALIZE`和`BARRIER`。 | 用成对的`descId`标记开始和结束。例如，`COMMIT`使用`0x1010`和`0x1011`，`WAIT`使用`0x1020`和`0x1021`。有效区间参与融合轨道的`Communication`汇总。 |
| 自定义打点 | `descId`的十进制表示，例如`65577`。 | 对大于`0xffff`的自定义`descId`，按时间顺序配对同一`descId`的两条打点。区间供明细轨道查看。 |

区间缺少可用边界时无法绘制。区间边界有效时，缺失属性按下文规则呈现。

## 区间属性

| 字段名 | 适用区间 | 字段解释 |
|---|---|---|
| `StreamId`、`TaskId` | 任务、Block及指令区间 | `StreamId`为Runtime流号，`TaskId`为关联的完整任务号。CCU按设备号和任务号关联Runtime TaskTrack中的`CCU_LAUNCH`记录。找不到可用流号时显示`N/A`。 |
| `StartTime`、`EndTime` | 任务、Block及指令区间 | 区间起止时间，单位为微秒，使用与`ts`和`dur`相同的时间轴。 |
| `SqeType` | Kernel计算区间 | 计算任务的执行类型。`AIC`表示Cube计算，`AIV`表示Vector计算，`FUSION`表示包含AI Core计算的融合任务。 |
| `SqId`、`planeID`、`notifyID`、`stage`、`workFlowMode` | `AiCpu-Comm-Task` | HCCL任务明细中的设备提交队列号、通信Plane、通知标识、通信阶段和工作流模式。 |
| `itemId`、`cclTag`、`groupName`、`localRank`、`remoteRank`、`rankSize` | `AiCpu-Comm-Task` | HCCL任务类型、集合通信类型和通信域的标识，以及上报的本端rank、对端rank和通信域大小。 |
| `timeStamp`、`durationEstimated`、`srcAddr`、`dstAddr`、`dataSize` | `AiCpu-Comm-Task` | HCCL上报的时间戳、估算时长、源地址、目的地址及字节数。区间的实际时长见事件字段`dur`。 |
| `opType`、`dataType`、`linkType`、`transportType`、`rdmaType`、`role` | `AiCpu-Comm-Task` | 归约操作、数据类型、链路类型、传输类型、RDMA子类型和任务角色。部分不适用的枚举值在上报为零时显示为`N/A (reported 0)`。 |
| `reserve`、`reserves` | `AiCpu-Comm-Task` | 保留字段的原始十六进制值。 |
| `LpInstrId`、`setckeBitInstrId`、`Notify Rank Id`、`Die Id` | `LoopGroup`、`Wait` | 设备记录提供循环组指令号、等待指令号和Die编号。等待记录可根据相对计数确定`Notify Rank Id`。缺少对应指令或有效计数时，相关属性显示`N/A`。 |
| `Data Size`、`Bandwidth (MB/s)`、`Reduce Op Type`、`Input Data Type`、`Output Data Type` | `LoopGroup` | 根据Host GroupInfo展示数据量和归约属性。带宽按字节数除以区间持续微秒数计算。缺少GroupInfo时相关属性显示`N/A`。 |
| `Mask`、`Maximum Delay Channel`、`Maximum Channel Delay` | `Wait` | Host WaitSignalInfo提供掩码和通道关联信息，通道延迟还需要设备通道统计。缺少相应记录时，相关属性显示`N/A`。 |
| `BlockId`、`SubBlockId`、`CoreType`、`BlockLog Core Id` | AIV Block和打点区间 | 从设备BlockLog获取Block编号、子Block编号、Core类型及BlockLog中的Core编号。 |
| `Start DescId`、`End DescId`、`Start PC`、`End PC`、`Physical Core Id` | AIV打点区间 | 来自配对的打点记录，指令标识和PC以十六进制显示。 |
| `deviceId`、`communicationMode`、`aggregation`、`intervalCount` | 融合轨道的`Compute`、`Communication` | 分别表示设备编号、通信模式、聚合方式和聚合前的区间数。`Overlap`使用聚合方式`envelopeIntersection`，通过`computeEnvelopeUs`和`communicationEnvelopeUs`记录两侧聚合区间时长。 |

可选属性未采到、无法唯一关联或命中协议定义的无效值时，显示为字符串`N/A`。有效零值保留，例如`Notify Rank Id`可以为`0`。当上报端用零占位且协议缺少有效性标记时，Trace里可能仍显示`0`。

通信模式`communicationMode`取`AIV`、`AICPU`、`CCU`或`mixed`。设备级计算和通信区间的`aggregation`为`envelope`。

## 时间基准和解读

设备计数器经校准后映射到主机的单调时钟。`ts`为该时间轴上的区间起点，`dur`为区间时长，单位均为微秒。区间终点为`ts + dur`。同一文件中的有效区间可在这条时间轴上比较。设备级计算、通信及重叠时长按设备分别统计。[设备级通信摘要](../communication_summary/app_communication_summary.md)。

多进程报告的文件路径见[结果目录结构](../../introduction.md#结果目录结构)。

## 示例

以下片段展示设备0的汇总分组、计算轨道及一段持续30微秒的计算范围。

```json
[
  {"ph":"M","name":"process_name","pid":5,"tid":0,"args":{"name":"Computation-Communication-Fusion-Npu0"}},
  {"ph":"M","name":"thread_name","pid":5,"tid":3,"args":{"name":"compute"}},
  {"ph":"X","name":"Compute","pid":5,"tid":3,"ts":100.125,"dur":30,"args":{"deviceId":"0","communicationMode":"AICPU","aggregation":"envelope","intervalCount":"2"}}
]
```

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

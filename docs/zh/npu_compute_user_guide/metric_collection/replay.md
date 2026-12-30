# 重放模式

## 如何选择

| 对比项 | `kernel`（默认） | `application` |
|---|---|---|
| 分析目标 | 一个进程中选中Kernel调用的执行效率 | 应用中计算和通信的时间关系 |
| 应用调用范围 | 单个进程中的一次或多次业务Kernel下发 | 支持多个进程和多次Kernel调用 |
| 当前采集方式 | 按选中的业务Kernel调用分别重复执行目标Kernel | 在一次目标应用运行中收集各进程上报的记录 |
| 支持的Section | [Section介绍](sections.md)中除`Communication`外的12项 | 仅[Communication](sections.md#communication) |
| 结果粒度 | Task、Block、流水区间、Warp、指令等，取决于选择的Section | 每个进程内的设备级汇总、计算和通信区间、逐次调用的基础摘要 |
| `--cache-control` | 可选 | 接受`all`和`none`，当前不执行清理 |

重放模式决定工具如何执行采集。两种模式都能提供单次Kernel调用的摘要，摘要包含的记录类型见[性能汇总](../reports/basic_info/summary_jsonl.md)。

## Kernel Replay

`kernel`模式面向一个目标进程，按照业务Kernel下发顺序识别调用。使用`-k`/`--kernel-name`完成名称匹配后，使用`-s`/`--launch-skip`跳过匹配调用，再使用`-c`/`--launch-count`限定采集数量。每个选中的业务Kernel调用拥有独立的重放过程和结果目录。

选择[OverheadStat](sections.md#overheadstat)后，每次选中的核函数调用增加一次插桩重放。四个头开销时间戳取自同一次重放。默认集合`basic`和`full`均包含该项。

硬件同时可记录的PMU事件数量有限。多个Section可共享同一事件，一个Section所需的事件也可能分布在多轮。流水采样、PC采样和插桩各有执行要求，因此不能从Section个数直接推算重放次数。

1. **确定采集轮次**。工具将所需的普通PMU事件按计数器容量分组，按需安排流水采样、PC采样和专用轮次。例如[Roofline](sections.md#roofline)分别获取未插桩的Task耗时和插桩统计的运算量。
2. **准备重放输入**。工具为受跟踪的设备内存维护副本，记录相关的分配、复制和初始化操作。重放前从副本恢复受跟踪的缓冲区，避免上一轮的写入直接成为下一轮的输入。该操作的范围限于受跟踪的设备内存，主机端业务逻辑只随应用运行。
3. **执行采集**。在支持的轮次中，工具按[缓存控制](reproducibility.md#缓存控制)配置处理L2，再执行相应的Kernel并收集记录。部分采样还需要预热。
4. **汇总数据**。工具按指标需要组合多轮数据，生成Task汇总和明细。时间线中的重放标识可用于区分不同轮次。比较流水活动的先后顺序时，应选同一轮次的数据。

例如，应用只调用一次算子，报告中仍可能出现多个重放标识。评估该算子的执行时间时，查看目标Task的时长。将各轮时长相加会计入工具为获取不同数据而重复执行的时间。

## Application Replay

当前`application`模式随应用原有执行采集通信数据。工具启动一次目标应用，接收参与进程上报的计算、通信和任务记录。应用可以多次启动同名Kernel，报告按设备、算子名称和调用序号区分这些调用。

- 多进程应用可由父进程在ACL初始化前调用`fork`，各子进程分别调用`aclInit`。
- 每个参与进程须完成业务同步，结束使用设备的线程，再调用`aclFinalize`。Runtime须在发送ACL finalize通知前，通过回调交付设备尚未提交的性能记录。
- 缺少finalize通知时，工具保留可用数据并标记采集不完整。如果目标应用正常退出，工具返回`3`。未使用设备的进程正常完成初始化和收尾，且采集无错误时，可以交付空会话。

同一进程的设备级摘要记录各设备的计算、通信和重叠时长。定位单次调用时，再进入对应的[结果目录结构](../introduction.md#结果目录结构)查`summary.jsonl`。设备级统计的计算范围见[设备级通信摘要](../reports/communication_summary/app_communication_summary.md)。

[用户手册目录](../README.md) · 下一节[采集结果的可复现性](reproducibility.md)

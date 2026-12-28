# SIMT性能数据

SIMT是Ascend 950PR和Ascend 950DT系列产品支持的编程模型。`npu-compute`持续扩展SIMT性能数据的采集范围。本页列出当前可采集的SIMT数据及其报告位置。

| 数据 | Section | 报告位置 | 粒度和内容 |
|---|---|---|---|
| Warp活动 | `Occupancy` | [`SimtWarpOccupancy.json`](../timelines/simt_warp_occupancy.md) | 按核和子核展示SIMT向量函数调用窗口与各Warp的活动区间。 |
| SIMT向量函数发射指标 | `ArithmeticUtilization` | [`ArithmeticUtilization.csv`](arithmetic_utilization.md)和[`summary.jsonl`](../basic_info/summary_jsonl.md#section汇总记录) | `aiv_simt_vf_ratio`、`aiv_simt_vf_time`和`aiv_simt_vf_ipc`分别记录发射周期占比、发射时长和IPC。CSV提供每个AIV逻辑执行对象的明细，`summary.jsonl`提供Task级汇总。 |
| 指令等待和阻塞采样 | `PmSampling` | [`summary.db`中的`PcSampling`表](../database/summary_db.md#pcsampling)、`objdump.txt`和`symbolizer.json` | `PcSampling`当前仅统计有效SIMT指令采样，按原始指令地址和8种状态分组。`objdump.txt`包含反汇编，`symbolizer.json`提供采样地址对应的函数和内联调用信息。 |
| 指令执行和访存 | `SourceCounter` | [`summary.db`中的`SourceCounter`表](../database/summary_db.md#sourcecounter)和`objdump.txt` | 按原始指令地址汇总SIMT基本块Warp执行次数、活跃线程执行次数、全局内存访问的Cache Line指标和UB Bank冲突。使用`objdump.txt`定位指令。 |
| SIMT Roofline | `Roofline` | [`summary.jsonl`中的`Roofline`记录](../basic_info/summary_jsonl.md#roofline) | 对于运算量为正的位宽，报告`aiv_simt_b8`、`aiv_simt_b16`或`aiv_simt_b32`点。同一记录中的各点共享Kernel的Task耗时`t`和逻辑GM流量`q`。 |

表中的Section使用`kernel`模式。采集方法和要求请参见[性能数据采集](../../introduction.md#性能数据采集)和[Section采集约束](../../introduction.md#section采集约束)。

[报告文件索引](../reports.md)

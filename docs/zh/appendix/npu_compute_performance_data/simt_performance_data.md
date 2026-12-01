# SIMT性能数据汇总

SIMT是Ascend 950PR&950DT系列产品新增支持的编程范式。`npu-compute`持续扩充SIMT性能数据的采集范围，本页汇总当前可采集的数据及其对应的报告。

| 数据 | Section | 报告位置 | 数据粒度与内容 |
|---|---|---|---|
| Warp活动 | `Occupancy` | [`SimtWarpOccupancy.json`](simt_warp_occupancy.md) | 按核和子核展示SIMT向量函数的调用窗口与各Warp的活动区间。 |
| SIMT向量函数发射指标 | `ArithmeticUtilization` | [`ArithmeticUtilization.csv`](arithmetic_utilization.md)和[`summary.jsonl`](summary_jsonl.md#section汇总记录) | `aiv_simt_vf_ratio`、`aiv_simt_vf_time`和`aiv_simt_vf_ipc`分别记录发射周期占比、发射时长和IPC。CSV提供AIV逻辑执行对象明细，`summary.jsonl`提供Task级汇总。 |
| 指令等待与阻塞采样 | `PmSampling` | [`summary.db`的`PcSampling`表](summary_db.md#pcsamplingpc采样状态累计计数)、`objdump.txt`和`symbolizer.json` | `PcSampling`当前仅汇总SIMT指令的有效采样，按原始指令地址统计八类状态。`objdump.txt`提供反汇编，`symbolizer.json`提供采样地址的函数及内联调用信息。 |
| 指令执行与访存 | `SourceCounter` | [`summary.db`的`SourceCounter`表](summary_db.md#sourcecounter)和`objdump.txt` | 按原始指令地址汇总SIMT基本块的Warp执行次数、活跃线程执行次数、全局内存访问的Cache Line指标及UB Bank冲突。可结合`objdump.txt`定位指令。 |
| SIMT Roofline | `Roofline` | [`summary.jsonl`的`Roofline`记录](summary_jsonl.md#roofline) | 按位宽输出计算量大于零的SIMT数据点，字段名为`aiv_simt_b8`、`aiv_simt_b16`或`aiv_simt_b32`。`t`和`q`分别表示Kernel的Task耗时和逻辑GM访存量，由同一记录中的数据点共享。 |

表中Section均使用`kernel`模式采集。具体用法和适用约束见[性能数据采集](../../06_npu_compute.md#性能数据采集)和[Section采集约束](../../06_npu_compute.md#section采集约束)。

[返回性能数据索引](npu_compute_performance_data.md)。

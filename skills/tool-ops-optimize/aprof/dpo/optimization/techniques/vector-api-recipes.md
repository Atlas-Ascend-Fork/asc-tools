---
type: "Optimization"
title: "从逐元素操作到合法批量实现"
description: "批量 stride 计算、Brcb 八行广播、Compare/Select 尾域与临时 UB、无直接 API 时的 int64 精确比较组合路径以及 Cast 舍入控制。"
tags: [task.optimization, topic.implementation.api_layer.basic_api, topic.compute.elementwise.comparison_logic]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-VECTOR-API：从逐元素操作到合法批量实现

用于向量化、广播、比较/选择和转换 Action，也供 P 预先核验实现成本。默认边界为 A2/A3 的 dav-2201、CANN 9.0.0；950 的支持表不能移植。来源和核验范围见 [3.7 来源与迁移账本](../../../references/implementation-audit.md)。[可复用 header](../../../examples/implementation-checks/vector_primitives.h) 提供独立浮点选择和八行广播微块，不固定任务 tile 或调度。

## O-BATCH-STRIDE

连续区域先用 count 重载；规则小调用很多时再用 mask/repeat/stride。对等宽 dtype，`B=32/sizeof(T)` 元素/块，`E=256/sizeof(T)` 元素/repeat。高维 block/repeat stride 通常以 32B 块计，不是元素；每个 src/dst 独立计算最后地址：

`base + (repeats-1)*repStride*32 + lastSelectedBlock*blkStride*32 + bytesInLastBlock`。

这个跨度而非 `mask*repeats*sizeof(T)` 决定分配。src stride=0 只能表达确实重复的输入，dst stride=0 不能用于把不同输出覆盖成一块。超过重载 repeat/stride 字段与硬件范围必须分批，窄化前检查。mask 只约束向量计算，不保护 GM DMA 越界；count/counter-mask/high-dimensional API 的状态规则不同，用外部 mask 后恢复正常状态再交给其他 API。

批量后读者持续更久，队列/事件要覆盖整个 batch；检查后一个 repeat 的源是否被前一个输出覆盖。把一条复杂算子拆成 vector 指令可能增加 scratch 和中间同步，需给 P 整条路径成本。

## O-BRCB-ROWS

`Brcb(dst,src,uint8_t repeats,BrcbRepeatParams{dstBlkStride,dstRepStride})`：每 repeat 读取 **8 个源元素**，各广播成一个 **32B block**，共 8 块；不是任意宽度的二维 broadcast。两端 32B 对齐且不重叠，源至少 `8*repeats` 个已初始化元素；repeats≤255。A2/A3 支持 16/32 位相关类型，不直接支持 int64。dstBlkStride=0 被按 1 处理，不能用于原地覆盖。

连续小块：float 的 `src[8] → dst[8][8]` 可用 `{1,8}` 一次；half 则为 `[8][16]`，但仍为源读域分配完整对齐块并初始化有效 8 元素。多组按实际输出跨度分配。宽行需要把 32B 微块进一步复制到各列块，或用支持的 Broadcast/重复 stride 组织计算；不要以一条 Brcb 声称完成整行。不足 8 行时在独立 UB 源槽补齐，只回写真实行；避免把相邻 owner 的 GM 行一起读进来。

选择：标量加/乘/比较有 `Adds/Muls/Maxs` 等兼容接口时直接使用；多个逐行常量可 Brcb 批量准备；同一行向量供多行复用时先考虑原向量驻留与 srcRepStride=0，避免物化 R×C 副本。计算准备指令数、扩展存储和 tile 数的总成本，由 P 决定行批量。int64 广播可按 16/32 位位型分路搬运再按原位序重组，不能转换成 float 代替原始值；具体布局先做地址/位型探针。

## O-COMPARE-SELECT

A2/A3 的 Compare：half/float 支持有序比较；int32 只有 EQ，不能猜测 int32 GT 或 int64 GT 可用。Select 的对应路径使用 half/float。逐元素条件选择不能无条件改为 Max/Min：必须核实 NaN、相等时取哪侧、±0 和位型契约。

设 n>0、元素宽 s，`c=ceil(n/(256/s))*(256/s)`。当前 Compare 实现按完整 256B repeat 读取，两个输入分别分配并初始化到 c；predicate 至少 `align_up(ceil(c/8),32)` 字节。DMA 默认补到 32B 不等于已补到 Compare 的读取边界。只初始化会读取的尾部，不必清零整个大 tile。

生产依赖为 MTE2→V；`Compare(mask,a,b,CMPMODE::GT,c)` 后保留 V 依赖，`Select(y,mask,a,b,SELMODE::VSEL_TENSOR_TENSOR_MODE,n)` 按 n 个有效元素输出；最后 V→MTE3 且只写有效 n。模式2逐 repeat 消费不同条件，模式0会重复用第一组 mask，不能互换。模式1/2在 A2/A3 另有 **8KiB API 临时 UB** 要计入总量，不能照抄950预算。

三个独立 c 元素区时，简单容量账为 `3*c*s + align_up(ceil(c/8),32) + 8192`，再加实际队列槽数、其他 scratch。复用区必须有 API alias 依据与最后消费者完成边；读域与最终有效域分别验证。

## O-EXACT-WIDE-ORDER：没有直接 API 时的组合路径

有符号 64 位整数不能整体 cast 到 FP32 比大小，2^24 以上相邻整数会合并。通用精确算法可把二补码值拆为四个 16 位 digit，从最高位到最低位字典序比较：最高 digit 解释为 int16，低三位解释为 uint16。每个 digit 都能无损表示为 FP32；若当前重载只提供 int16→FP32，低 digit 在转换后对负值加 65536（仍精确）。这是**比较键**，原 64 位 payload 保留，不能从整体浮点值重建输出。

```text
eq = true; gt = false
for digit in [3,2,1,0]:
    ka,kb = 精确转换当前 digit，最高位有符号，其余无符号
    gt = gt OR (eq AND (ka > kb))
    eq = eq AND (ka == kb)
```

实现路线：按真实字节序重解释原 UB；用 Gather/分块重排提取 digit（检查当前接口 offset 单位）；每次处理一位以复用 FP32 临时区；Compare 得到 packed predicate，And/Or 合并时按支持的位型视图与真实字节数操作；最终将同一选择条件施于四个16位 payload digit，再按原序写回。若经 int16→float→int16 搬运 digit，所有值在可精确域内，仍须按已验证舍入重载完成；不能拿 Select(float) 直接解释任意 32 位原始 payload 而假设 NaN 位型不变。

本机 dav_c220 的 vconv 实现确认 int16→float 使用 `RoundMode::CAST_NONE`；float→int16 支持 `CAST_RINT` 等具体模式而拒绝 CAST_NONE。比较键中加过65536的低digit不直接转int16：选择的 payload 仍用原signed-int16值，或先恢复其二补码表示。此范围内转换精确，完整向量分路、掩码复制与重组仍须独立核验。

这条组合路径增加 gather、转换、predicate 和重排成本；不是“必比标量快”。O 给出分块 UB 账本与选型条件，P 可将它与逐元素路径比较。随包 CPU 性质检查覆盖极值、符号边界、低位进位和随机全范围值，证明算法比较关系；**尚不是完整 AscendC int64 kernel**，向量降级与设备边界需在当前任务核验，不能把 CPU 证明写成已验证设备实现。

## O-CAST-CONTROL

检查 `(src,dst,RoundMode)` 三元组；CAST_NONE 不是通用截断或无舍入，实际含义取决于类型对。普通异宽向量转换每 repeat 有效元素以较大 dtype 的宽度算，连续 src/dst repStride 分别是 `E*sizeof(side)/32`。避免扩宽原地覆盖未读输入；中间转换区活到最后消费者。

删除两次 Cast 或融合进 Fixpipe 前，逐边写出原舍入/饱和、NaN/Inf、转换发生位置。FP32 累加→窄化→激活与 FP32 激活→窄化不等价。外提不变 Cast 可省指令但延长其 buffer 生命周期；仅复用同一个数学值的转换结果。涉及 CTRL/特殊舍入状态时保存并恢复，不能把状态泄漏到其他调用。支持表与已安装实现冲突时保留冲突，给 P 最小编译/数值核验请求。

---
type: "Optimization"
title: "统计 scratch、在线更新与梯度归并"
description: "统计 scratch 与归约尾部的组织、在线 softmax 的更新顺序、融合转换的位置以及 RMSNorm 梯度的完整归并实现。"
tags: [task.optimization, topic.compute.normalization, topic.compute.reduction, topic.precision]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/reduction/alg-welford.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-STATISTICS-FUSION

## O-RMS-GRAD-COMPLETE

对契约为二维 X[B,H]、gamma[H]、rstd[B] 的 RMSNormGrad，令 `u=dy*gamma`、`v=mean(u*x, axis=H)`，则 `dx=rstd*u - x*rstd^3*v`，`dgamma=sum(dy*x*rstd, axis=B)`。保持原 epsilon/rstd 来源与中间转换，不能将 gamma 梯度误沿 H 归约。一个 row owner 可以融合 u 与行内 v/dx；dgamma 是跨行归约，需独立 partial 和最终归并，或经验证的 atomic 路径。仅省掉 forward 中间量不代表 backward 全部依赖已闭合。

workspace 至少包含实际分块的 FP32 dgamma partial；每段H尾补0但不计入均值分母H，按真实B/H有效长度。单行、H不整除、B跨核、gamma极值、抵消与重复运行验证清零/状态边。公式按固定 ops-nn 文档/ST 实现复核，见 [3.7 来源账本](../../../references/implementation-audit.md)；其他归一化轴或 dtype 契约需重新推导。O 核验时给 P 两条归约的 owner、容量与完整 launch 成本，不能只回答“可用 ReduceSum”。

适用 CANN 9.0.0/2201；实现 [A-STATISTICS-FUSION](../../parallel-planning/actions/statistics-fusion.md)。[统计公式](../../../mental-model/knowledge/statistics-and-fusion.md) 是正文的一部分。

## O-STAT-UB

明确每个 InitBuffer 的队列数与字节数；共享 unitBuf 的各 view 需要不重叠的并存区或有 last-use 依据的 alias。RmsNorm 的显式 sharedTmpBuffer overload 可以纳入预算；隐式 PopStackBuffer 不能视为零成本。官方 single-row RMS 示例特定分支仅处理混合 dtype，不可整段当成所有 FP32/FP16/BF16 路径。gamma 可在进入行循环前加载并保留；FP32 原输入与平方/中心化区分开后才能原地覆盖统计 scratch。

每个归约尾部填归约单位元：sum/square 为 0，max 为适合任务语义的 -inf/最小值。若 DMA 不保证尾部 padding，就不能假定初始化在 DMA 后仍有效；必要时等 DMA 完成再处理真实有效末尾到向量对齐末尾。padding 不计入统计分母。V→S 读取归约标量、S→V 使用标量写入、MTE2→V/S 消费输入、V→MTE3 输出等依赖分别遵守当前 API 的事件要求，不能只放一个 PIPE_V barrier 替代跨引擎同步。

数值路径按契约选择最小足够的图：本地向量 ReduceSum 是候选，额外补偿层、每层 barrier 和标量归并都有真实成本；仅因“更稳定”就无条件增加补偿树没有依据。严格容差、动态范围和消减反例可能需要中心化/Welford/补偿；完整数值检查决定，不能降低容差。向量调用与尾部约束同时见 [O-VECTOR-MEMORY](vector-memory.md)。

## O-SOFTMAX

基础图是 ReduceMax、减 max、Exp、ReduceSum、除 sum；每步使用有效元素或中性 padding。CANN SoftMax 显式 scratch overload 及 GetSoftMaxMin/MaxTmpSize 用来核对临时容量；头文件中 isReuseSource 标为 reserved，不能据它认定实际 allocation 消失。BasicBlock 的 m%8==0、k%64==0 前提不满足时使用合法通用/尾部路径。FlashV2 更新 old max/sum 时先保留旧 max，再算 exp(old-new)，缩放旧 sum 后加新块 sum；它输出的 exp 仍需最终归一化。内部 `[splitM,64]` 与 `[splitM,8]` 临时区域是该实现的事实，不是所有布局的通用参数。

## O-RESIDUAL-ORDER

写出 `z = cast_contract(x1+x2)` 的实际类型顺序，再实现统计/归一化/affine。写 z 后原地改为 norm 前等待 MTE3→V；重用已读 x2 区载入 gamma 前，确保 V 的最后消费先于 MTE2 写入。BF16/FP16 的 cast/recast 不能因寄存器里已有 FP32 就删去；只有任务语义许可且完整验证后才可以改变。

## O-GRAD-COMPLETE

用 x/dy/rstd 的同一次载入依次或并行产生 dot、dx、dgamma 部分和，避免提前释放输入队列。dot 的统计 scratch 与保留输入分别预算。每个核只写自己的 dgamma workspace；merge kernel 从所有已完成部分和按固定顺序读取，覆盖全部列、全部行贡献及尾部。使用同一执行流的阶段顺序或任务允许的明确同步，不能假设普通核间可见性等价于全局 barrier。官方实现中的 atomic/spin 路径不是通用默认选择。

实现回执逐项映射 Action、源码与实际 kernel/metadata；完整 GM→UB 指标汇总所有阶段及所有实际执行核、全部代码副本。统计 API 名称、队列深度或源码循环均不能独自证明复用、重叠或数值通过。

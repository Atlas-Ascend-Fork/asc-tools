---
type: "Concept"
title: "分片、实际存储与推进条件"
description: "UB 容量须按真实物理分配（每份向上取整到 32 字节）核算，逻辑活跃峰值只有实际共用物理区域时才降低预留；复用合法性要求旧值最后消费者已完成。"
tags: [task.optimization, topic.memory, topic.data_movement]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-api-best-practices/references/api-buffer.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/elewise/tiling.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-performance-best-practices/reference/common/ub_resident_design.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-performance-best-practices/reference/scalar/guide.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-VECTOR-RESOURCES：分片、实际存储与推进条件

适用：CANN 9.0.0、dav-2201 的逐元素、广播、布局转换和归约。以下是源码事实和带前提的推导，尚无本版本独立 benchmark 学习通过记录。

## 语义与数值先于优化

列出所有输入、输出、shape/stride、dtype、alias、NaN/Inf、signed zero、归约顺序和容差。Sigmoid 的 `1/(1+exp(-x))`、SwiGLU 的门控乘法、maximum 的 NaN 传播不能因向量化或中间复用而改变。只在公开契约允许时改变累加顺序或转换点。树形求和降低加法链深度，但不会自动把相近量级排序，也不保证所有抵消数据更准确。

## 容量必须以真实物理分配核算

`TPipe::InitBuffer(queue,num,len)` 将每份 len 向 32 字节取整，分配 num 份并推进物理池地址；释放 queue tensor 不会撤销整个 InitBuffer 的预留。用

`U_reserved = Σ num_i × align_up(len_i_bytes,32) + Σ align_up(scratch_j_bytes,32)`

核验 UB 容量；原 dtype、FP32 转换副本、输出、reduce scratch、padding、长期驻留参数均计入。逻辑活跃峰值 `max_t Σ live_bytes_i(t)` 只有实际共用物理区域或已验证池复用时才能降低预留。不要把顺序执行的多个独立 TBuf 直接按 max 预算。

元素与字节分开：若每元素需要 b 字节、可用 UB 为 U 字节，tile 上限为 `floor((U-fixed)/b)`，没有额外乘 8。向量 repeat 的 256 字节与 DMA 的 32 字节是不同约束。材料中存在 bytes/bits 和 512 元素/字节混写，其模板不作为可执行公式。核数/UB 用已绑定环境或平台查询，不能从 npu-smi 的产品简称推断。

## 生命周期与异步完成

复用合法性要求旧值最后消费者已完成，而非 host/C++ 调用已返回。`TQue` 的队列深度、InitBuffer 的物理份数、硬件事件预算分别建模。两份 buffer 提供交叠的存储条件；只有不同 tile 的有效 DMA 与计算在真实时序上交叠才是已恢复流水。单 tile、过细 tile、同管线瓶颈或新增同步都可消除收益。

资源地址、buffer 所有者、生产者就绪、最后消费者和可再次覆盖点写入 R1–R4。不得凭 `PIPE_ALL` 名称推断跨核同步或所有跨管线依赖已满足。优先沿已有正确的 queue/event 配对，明确 MTE2→V、V→MTE3、V→MTE2 或 MTE3→V 的具体边。

## 证据边界与来源冲突

材料将 spill 称为标量瓶颈主因属于经验说法；本 skill 只将重复除模、参数构造、load/store 和发射次数列为竞争解释，需编译对象或活动证据判别。材料中的固定容量/队列数量建议不等同于所有芯片的全局上限；bank 地址映射带假设，不能据此保证固定 padding 消除冲突。

官方 ops-math 的 Add/ReduceSum 入口本次读取到 arch35 模板；可用于理解 dtype 分派、广播/归约组织，不能直接认定其 arch35 API 可在 dav-2201 编译。SocVersion 和 AIC/AIV 核数须明确区分。

阅读链：[D](../../dpo/diagnosis/families/regular-vector/FAMILY.md) → [P](../../dpo/parallel-planning/families/regular-vector/FAMILY.md) → [Action](../../dpo/parallel-planning/actions/vector-transforms.md) → [O](../../dpo/optimization/techniques/vector-memory.md)。

3.3.0 条件校准：[K-EVIDENCE-BOUNDARIES](evidence-boundaries.md) 区分实际 tiling、payload/地址跨度/私有预留，以及指令数和源码 API 次数；未知项需要具体验证，不自动转成全范围禁用。

3.3.1 补充：[K-VECTOR-COMPLETE-COST](vector-complete-cost.md) 把 owner 数、事务粒度、初始化读集和每核准备纳入同一个完整调用模型；更多核或更少逻辑字节不是独立收益保证。

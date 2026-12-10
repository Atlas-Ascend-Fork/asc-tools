---
type: "Concept"
title: "跨阶段状态与不等长任务"
description: "在线 softmax 的归一化因子与加权输出是同一个状态，全遮罩行、跨阶段槽位复用与按长度数组划分的分段任务需按实际消费边界设计驻留和推进条件。"
tags: [task.optimization, topic.attention, topic.kv_cache]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/examples/23_flash_attention_infer/fai_tiling.cpp
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/flashattention/design.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/flashattention/overview.md
    role: primary
  - resource: https://gitcode.com/cann/ops-transformer/blob/afe72144f9f2ac8441929035795db88a111b30c5/gmm/grouped_matmul/docs/GroupedMatmul算子设计介绍.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-ATTENTION-RAGGED：跨阶段状态与不等长任务

本文为带条件的源码事实和静态推导；3.3.0 的真实学习状态由独立验收决定。

## K-ATTENTION-STATE：归一化与加权输出是同一个状态

对一个 query 行，令有效 score 为 `s=scale*dot(Q,K)`，显式 mask 与 causal 条件的交集决定有效 key。跨 KV 块保留 FP32 状态 `(seen,m,l,a[Dv])`：m 是已消费有效 score 的最大值，l 是相对于 m 的指数和，a 是同一尺度的未归一化加权 V 和。新块有效最大值为 b，取 `m'=max(m,b)`、`alpha=exp(m-m')`，再做 `l'=alpha*l+sum(exp(s-m'))`、`a'=alpha*a+sum(exp(s-m')*V)`。最后只在 l>0 时输出 a/l。sum 与 a 必须使用同一个 alpha，不能只修正分母。

首个有效块直接初始化；完全无有效元素的块不求 `-inf-(-inf)`，不改变旧状态。始终未见有效 key 的行按契约写零等约定结果。不能仅用有限负数填充掩码然后假定 exp 为零。不得用输出为零推断行被全遮罩，因为有效加权结果也可能为零。

输入 FP16 不意味着概率或输出累加可以 FP16。CATLASS 示例在 P 写出前降精度，只有允许该中间舍入的数值契约才能使用这种路径。要求 FP32 score/softmax/PV 的任务必须保留相应运算路径或证明获准的等价性；不能以示例成功替代当前容差。scale、mask、exp、重标定和最终 cast 的位置都属于计算契约。

## K-ATTENTION-LIFETIME：逻辑阶段与物理实现分开

同一块的逻辑依赖是 QK→scale/mask/softmax→PV→状态/输出更新。可以由纯向量路径、同核分阶段或合适的 Cube/Vector 协同实现；阶段名称不强制某一种核类型。不同块可交错，但每个 score、概率、PV 部分结果、alpha 和状态必须带所属 query/task 与 KV 块版本。旧 alpha 未被输出更新消费前不能覆盖。

驻留状态大小约为 `4*Bq*(Dv+2)` 字节，另加谓词、对齐和实现临时区。总 UB 必须同时计入 Q/K/V 转换、score/P、scratch、输出和全部队列槽；L1/L0A/L0B/L0C 分别预算。驻留可行时可减少状态往返；超容时缩小 query/KV/output tile，或将状态分块写入明确的 GM 工作区。跨块状态与环形传递槽具有不同生命周期，槽数和索引由实际并存任务决定；无需人为要求它们的数值永远不同，但不能把不同版本误认为同一个对象。

生产完成通知不一定提供消费完成的反压。槽复用须等待最后读取完成；同核 event 不同步别的核。GM 写后读必须包含适用的完成、可见性和读取依赖，合法 queue 或显式事件均可，不能仅由用了某种封装推断正确。启动与排空属于完整调用。实际重叠须将下一块加载与本块计算的地址、版本、时间对应，仅有双槽或 API 名称不够。

## K-RAGGED-WORK：按有效工作供应执行资源

对每组 i 的矩阵形状 `(Mi,Ni,Ki)`，输出 tile 数 `Ti=ceil(Mi/Bm)*ceil(Ni/Bn)`；令前缀 `Pi=sum(j<i)Tj`。全局 tile id u 定位满足 `Pi<=u<Pi+Ti` 的组，然后解出该组坐标。固定输出 tile 的近似工作还随 Ki、尾部、布局和后处理改变；相同 tile 数不保证相同耗时。每核 u=core+q*cores 的循环可将小组与大组共享同一工作池，减少一组绑定一个核的尾部损失；对异质代价仍需观察每核有效工作和尾部。

组描述必须区分长度、累计边界、指针数组和拼接 tensor。输入/输出前缀用各自真实形状和布局计算，不能仅复用输出 tile 前缀作为字节偏移。空组跳过须符合该组输出语义；K=0 的非空输出不是 M=0。整数地址和乘积用足够位宽并检查上界。完成一个 tile 不等于完成整组；所有组所有输出都在调用内完成。

同一 KV head 的 query 合并可复用 K/V，但不是数学必要条件；它与输出/状态驻留、任务供应和尾部共同权衡。跨 KV 分派只有加入完整 partial `(m,l,a)` 合并才合法：取 M=max(mi)，对 li>0 的部分按 `exp(mi-M)` 同时重标定 li 和 ai，再做一次最终归一化。附加 workspace、同步和合并成本必须计入，不能把普通无状态 tile 调度套到共享在线状态。

## 材料边界与反例

已有 FA 设计对固定 streaming 路线、GQA 合并、queue 使用、固定流水槽和 barrier 比例提出了强建议。这些属于其实现组织，不能升级为所有平台的语义约束或验收阈值。CATLASS 的 paged/因果偏移、固定块大小和概率降精度也不是任意任务默认值。本文保留依赖、物理容量、版本隔离和完整状态合并的必要关系；具体参数、性能和工具支持仍由当前任务验证。官方测试中的已知遮罩参考问题不作为 oracle，沿用当前任务已冻结的独立比较器。

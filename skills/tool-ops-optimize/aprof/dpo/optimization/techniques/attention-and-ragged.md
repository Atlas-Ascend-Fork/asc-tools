---
type: "Optimization"
title: "在线状态更新、mask 与不等长分组实现"
description: "在线 softmax 状态更新、mask 与尾块处理、split-KV 归并、paged-KV 地址映射和组间库状态复用的实现路线及其事件与资源条件。"
tags: [task.optimization, topic.attention, topic.kv_cache, topic.implementation.masking]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/examples/23_flash_attention_infer/fai_tiling.cpp
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/flashattention/overview.md
    role: primary
  - resource: https://gitcode.com/cann/ops-transformer/blob/afe72144f9f2ac8441929035795db88a111b30c5/gmm/grouped_matmul/op_kernel/grouped_matmul.h
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-ATTENTION-RAGGED

CATLASS 读取的是 Atlas A2 示例；不把 arch35/950 的寄存器 API 或跨核 mode 带到 2201。用于落实 [A-ATTENTION-RAGGED](../../parallel-planning/actions/attention-and-ragged.md)。

P 定案前可用本条与 [矩阵 API](matrix-api-recipes.md)、[槽位与驻留](residency-pipeline.md) 核实资源/数值可行性。新增来源与当前验证范围见 [3.7 核验账本](../../../references/implementation-audit.md)。以下公式是通用算法说明，不要求替换任务原有数学契约。

## O-ONLINE-RECURRENCE / O-SPLIT-KV

对一个 query row，状态为最大值 m、分母 l、**未归一化**向量 a 和 has_valid。每个有效 KV 块先在原 dtype/scale/mask 契约下计算 score s。块最大 mb 与有效概率只包含有效 key：

```text
mnew = max(m, mb)
alpha = exp(m - mnew)                     # 只有已有非空状态才计算
p = exp(s - mnew) on valid keys, else 0
lnew = alpha*l + sum(p)
anew = alpha*a + p @ V
```

首次有效块令 alpha=0，并直接建立新状态，避免读取未初始化 a；空块不更新。最后 `O=a/l`，全无效行按任务定义处理（若定义为零则显式写零），不执行 `-inf-(-inf)` 再期待乘0消除NaN。数值域允许 Inf/NaN 时另走原契约，不用有限输入推导掩盖特殊值。

Split-KV 的每个分段先产生 `(ms,ls,as,valids)`；归并令 `m=max(valid ms)`、`w_s=exp(ms-m)`，`l=sum(w_s*ls)`、`a=sum(w_s*as)`，最后除一次。不能直接相加分段归一化输出，也不能漏掉 empty split。若 partial 已存 `Os=as/ls`，必须恢复权重 `w_s*ls` 后加权。query owner、split owner 与最终 merge owner 的输出区间明确；workspace 包括每段 m/l/a、对齐和完成信息，merge 与初始化计入完整成本。随包 CPU 测试对不同块/分段与稳定 dense softmax 对照，只验证数学与边界，不证明设备精度/性能。

## O-MASK-GQA-PAGED

mask 使用逻辑 q/k 索引：causal 上下文、prefix/left-padding、滑窗、q/k有效长度先按任务定义映射，再判断 key 是否参与；不能只用 tile 内行列差。head 共享仅在契约是标准 GQA 且 `Hq % Hkv == 0` 时用 `hkv=hq/(Hq/Hkv)`；否则遵循显式映射。不同 query/head 不能共享同一份 running state，即使复用 K/V。

Paged KV 先将逻辑 token `t` 映射为 `page_table[t/page_size]` 与页内 `t%page_size`，再按真实 head/layout stride 计算物理地址。跨页按片段搬运，不能把相邻逻辑页假设为物理连续。验证空页、末页不足、不同batch页表、重复共享页的只读属性及最大偏移；页表 index 类型、Gather offset单位与传输成本进入方案比较。

QK 的 score tile、概率 P、PV partial、running a 同时存活时分别预算。Cube 的 P dtype 可能是 half/BF16，而 softmax/running state 是 FP32；下转后再 PV 与纯 FP32 概率不是同一个数值路径，需原容差/契约允许，不能以 API 支持代替精度依据。不能照搬 CATLASS 的 half 模板来实现声明全 FP32 的注意力。

## O-ONLINE-STATE

为一个 query owner 保存 old m/l/a 与是否已见有效 key。先求新 m，再计算 alpha；a 与 l 都消费旧值之后才覆盖依赖的状态。首有效块直接初始化，空块保持旧状态，最终 l=0 时按契约输出零。向量 mask 不能让填充 key 进入 max、sum 或 PV；全遮罩需显式处理，避免 NaN。对 FP32 运算契约保留 score、exp、累加的类型及顺序，最终输出才转窄；FP16/BF16 概率缓存是另一个数值选择，不能暗中引入。

状态驻留可直接复用已有 TBuf/队列区域，但物理预留仍按同时存在的全部 allocation 计算。scratch、广播副本和数据转换空间单列。多 query/多 task 在同一核轮转时重置 state，若任务并存则独立分槽；不要用 KV 环形槽替代任务状态。

## O-STAGE-DEPENDENCIES

对每个槽记录 `(task,KV-block,producer,consumer,last-reader)`。异步 load 必须在计算开始前完成；该槽上次消费完成后才能重写。下一个 load 可提前至当前计算之前，但同一块的 QK/softmax/PV/update 依赖不变。

在当前 2201 混合核实现中，参考路径用 AIC 的 FIX 完成通知 AIV，AIV 的 MTE3 完成通知 AIC；实际 event/mode 必须与当前 SDK、参与核和 producer pipe 相符。普通 HardEvent 只建立同核 pipe 依赖。通知就绪与允许覆盖是两条边，后者不能省略。已有正确 queue 或显式事件可保留；不得只为模仿示例增加封装。末尾 drain 所有发出的工作，尾块或 mask 分支不能遗漏等待或使等待方永远收不到通知。

当路径本来是纯向量时，保留其执行域，按相同 producer/consumer 关系处理 MTE2、V、S、MTE3；为了“像 attention”而改成混合核不是 Action 的必然要求。实际能力证据需绑定当前编译产物和完整输出；静态双缓冲不能证明 overlap。

## O-GROUP-MAPPING

用足够位宽求每组输入、权重和输出的元素前缀，按实际 dtype/布局换成地址。单 tensor 拼接与指针列表不能共用未证明的偏移公式。组 id 查找必须跳过空 Ti 且有界；全局 id 到 `(group,mTile,nTile)` 的映射与 host 完全一致。

矩阵库的请求 tiling 只给约束，实际 partition/step/depth/base 字段由返回对象决定。按返回 M/N 拆输出、按完整矩阵 leading dimension 定位 A/B、按实际尾部设置形状。库对象在不同 group/tile 之间复用时遵守完成和重设要求，避免上一产品累加状态泄漏。`IterateAll` 的 sync 模板参数与运行时 enAtomic、enSequentialWrite、waitIterateAll 参数各有含义；不要凭参数位置命名，读取当前重载或使用已验证默认值。

为每个 case 检查组数、实际输出 tile 数、空组、转置与尾部。native 元数据和有效核工作须支持实际分派；usedCoreNum 字段、launch block 数与真正有用 worker 数分开解释。所有组的最终输出都参与原比较器，不以只正确处理大组换取速度。

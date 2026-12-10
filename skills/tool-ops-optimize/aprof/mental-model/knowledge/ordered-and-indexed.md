---
type: "Concept"
title: "分层 scan、索引所有权与稳定压缩"
description: "scan carry、gather/scatter 的索引所有权、排序与 Top-K 的选择归并、局部计数与稳定压缩各自有不同的全局依赖和确认边界，须分开建模。"
tags: [task.optimization, topic.compute.indexing, topic.compute.ordering]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/ops-math/blob/ce515930d875e6fb0187195e0b328ab2def4bea5/conversion/masked_select_v3/op_kernel/masked_select_v3.h
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/index/gather_v2/docs/aclnnGatherV2.md
    role: primary
  - resource: https://gitcode.com/cann/ops-math/blob/ce515930d875e6fb0187195e0b328ab2def4bea5/math/histogram_v2/op_kernel/histogram_v2_scalar.h
    role: primary
  - resource: https://gitcode.com/cann/ops-math/blob/ce515930d875e6fb0187195e0b328ab2def4bea5/math/cumsum/README.md
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/index/scatter_add/op_kernel/arch35/scatter_add_deterministic.h
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/index/scatter_add/docs/aclnnScatterAdd.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/sort/patterns.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-ORDERED-INDEXED

源码观察、以下数学推导与待测性能分开；已安装 CANN 9 的 dav-2201 API 可用性不由 arch35 源码保证。

## K-SCAN-HIERARCHY

inclusive scan 为 y[j]=Σ(i≤j)x[i]，exclusive 少含当前项，reverse 改变方向。正的 shape 不表示所有输入数值为正；负值和消去不能忽略。对一行划分不重叠连续块 t，块内前缀 s[t,j]、块总和 b[t]、块间 exclusive 前缀 c[t]=Σ(u<t)b[u]，最终 y[t,j]=s[t,j]+c[t]。三阶段依赖是所有 b 完成→c 完成→加 carry，不是只等本核。行间不能串 carry。

每块可用对数层数的树式扫描；一层读取上一层的值，不能不加证明地将同一向量的原地异步 Add 当作顺序标量循环。Hillis–Steele 以 d=1,2,4… 更新 next[j]=old[j]+(j≥d?old[j-d]:0)，ping-pong 可直接表达依赖；工作量 O(n log n)，并非所有长度最快。Sklansky/Blelloch 改变工作和同步结构，依然需尾部中性元与层间可见性。

层级扫描改变 FP32 加法结合顺序；实数等价不是逐位等价，保留原容差并测消去/长行。块总和应来自相同块扫描的最后有效项，padding 不得改变定义。行数足够时按行分核避免全局 carry；长行且行数少时分块增加并行，但计入局部结果、总和、carry 的读写与全部启动。2201 CumSum 采用转置/逐轴加法；头文件有算法枚举不意味着该架构会执行 Sklansky。

## K-INDEX-OWNERSHIP

row gather 读取 x[index[i],:] 写 y[i,:]。保持输出 i 的顺序，重复 index 是合法重复读取；其只读复用与 scatter 的写冲突不同。批量搬连续列可减少标量访问；同一 owner 重用行或连续源带时才适合驻留。index 乱序不允许把 y 按 source index 重排。INT64 全局索引和乘法不能无界缩成 uint32；本地 Gather 的 uint32 offset 是 UB 字节地址偏移，先证明落在已装载局部区间。

row scatter-add 先完整初始化 y=x，再对所有 i 累加 updates[i,:] 到 y[index[i],:]。重复目标的普通读改写并行执行会丢更新。合法选择包括：目标行唯一 owner 按原 i 顺序聚合；按键分组后局部归约再原子合并；独立 partial 后由唯一 owner 完整归并。局部无冲突不等于核间无冲突。初始 x 只能计一次，未更新的行也必须输出。重新结合或原子顺序允许与否由数值契约决定；“deterministic”源码中的量化方案不能据名称复制到 FP32 契约。已有 sorted scatter 算法仅用于分组/同步骨架，其 arch35 寄存器操作和量化不适用于当前 2201 默认路径。

## K-SELECT-MERGE

排序携带不可分离的 (value,original-index)，每个有效原始 index 恰一次；Top-K 只输出 K 个合法且不同的 index。若 ties 不要求稳定，不必强加 tie 顺序；要求稳定时普通硬件 merge 或“归并排序”名称均不构成保证。有限输入可给降序 padding 赋 -∞，同时限制有效长度，padding 的伪 index 绝不能进入输出。

对互不重叠的子集分别取最大的 min(K,子集长度) 项，再对其并集取 Top-K，与全局 Top-K 在允许的 tie 集合上等价：任一被子集丢弃的项前已有 K 个不小于它的真实项。完整排序不可用 K<N 的截断。每级保存实际有效长度 e（与地址 stride 分开），父级输出 min(K,Σe)；不能将理论块容量当成已产生的数据。尾路不足、空路、重复值均适用。

本地排序→同 owner 合并→跨 owner 合并可减少跨核轮次，但两级并非普遍强制：独立行足够多时不需跨核归并，小问题的额外阶段可能更慢。tile 由当前 API 的临时区、索引、proposal、输入、输出、对齐和同时存活分配共同约束，不继承来源固定最优参数。M 路流式归并仅按实际消耗数推进各路，耗尽路补充后再继续，防止丢失未消费的尾部。

## K-LOCAL-HISTOGRAM

显式区间 [lo,hi]、hi>lo、B>0 的有限输入：先判 x∈[lo,hi]，x==hi 进入 B-1；其余根据当前契约的分箱算术求 floor((x-lo)*B/(hi-lo))。落在整数边界附近时 FP32 运算顺序、除法改乘倒数或中间精度会改变 bin；保持已验证表达式，不能以总计数相等替代逐 bin 精确比较。不得先将越界值 clamp 到端点，越界值应忽略。浮点误差导致上端计算为 B 时需结合范围与规定的 bin 语义处理。

分核连续输入→每核局部计数→完整归并，把每元素冲突更新转换为每核每 bin 的贡献。局部需要 B*sizeof(count) 加输入和 scratch；B 太大可分 bin 区间，但重复扫描成本另计。不同核可写独立 partial 后归约，或对已清零的输出原子加；零初始化必须先于任何加，不能只靠核内 barrier。所有 bin 包括空 bin 都输出；计数类型应覆盖总 n，n<2^31 时非负局部和总计数可用 INT32。来源的静态数组/UB 计数分支是例子，标量更新成本仍须评估。

## K-STABLE-COMPACTION

将输入逻辑 row-major 序列和广播后的 mask 展平；每元素位 b[i]∈{0,1}，exclusive 前缀 p[i]=Σ(j<i)b[j]，若 b[i]=1 则 values[p[i]]=x[i]，length=Σb。块内稳定压缩、块计数前缀和及按块顺序拼接实现同一定义。按完成先后 atomic-reserve 区间会打乱块序，即使计数正确也不合法。

有两种完整实现：第一遍写局部紧凑结果到独立工作区，再按前缀搬到最终位置；或第一遍只计数，第二遍重新读取并压缩直接输出。前者多搬工作区，后者重读输入/mask；由成本和容量选择。广播 mask 的逻辑索引为列索引，行间重复模式并不允许重复使用上一行数值。全 false 时 length=0 且不能写越界；全 true 与尾块照常处理。最大容量与有效长度是两个输出约束，尾部未定义不表示可越界写。

读取路径：[D](../../dpo/diagnosis/families/ordered-and-indexed/FAMILY.md) → [P](../../dpo/parallel-planning/families/ordered-and-indexed/FAMILY.md) → [Action](../../dpo/parallel-planning/actions/ordered-and-indexed.md) → [O](../../dpo/optimization/techniques/ordered-and-indexed.md)。性能、实际资源峰值及边界数值是否通过仍须当前候选完整本机验收。

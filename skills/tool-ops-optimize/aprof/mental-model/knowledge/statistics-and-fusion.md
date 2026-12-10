---
type: "Concept"
title: "统计状态、驻留及可观察输出"
description: "行归一化、Softmax 与 RMSNorm 梯度中的统计状态、在线更新顺序、融合输出和共享梯度的存活边界决定可行组织，数值顺序与中间转换点受输出契约约束。"
tags: [task.optimization, topic.compute.normalization, topic.compute.reduction]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/reduction/multi-output-buffer.md
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/norm/rms_norm_grad/README.md
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/norm/rms_norm_grad/op_host/rms_norm_grad_tiling.cpp
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/norm/rms_norm_grad/tests/st/aclnnRmsNormGrad/executor_aclnnRmsNormGrad.py
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/reduction/alg-welford.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-STATISTICS-FUSION：统计状态、驻留及可观察输出

适用：CANN 9.0.0、2201 的行归一化、Softmax、残差融合和 RMSNorm 梯度；公式按任务的归约轴、dtype、epsilon 和输出契约实例化。材料事实和下述条件推导已经写入，当前版本的实战能力仍待独立验收。

## K-STAT-STATE

对长度 n 的行，RMS 使用 r=1/sqrt(sum(x*x)/n+eps)，LayerNorm 使用 mean=sum(x)/n、variance=sum((x-mean)^2)/n、r=1/sqrt(variance+eps)。必须核对任务要输出 variance 还是 r，以及 correction、epsilon 位置和 affine 顺序。E[x²]-E[x]² 在大偏移、小方差下可能严重消减，不能无条件替换中心化两遍统计。FP32 中先缩放再平方与平方后缩放也不逐位等价，溢出、下溢和舍入边界要按 oracle 检查。

流式 Welford 状态是 (n, mean, M2)：接收 x 时 n'=n+1，delta=x-mean，mean'=mean+delta/n'，M2'=M2+delta*(x-mean')。合并非空状态 A、B 时 n=nA+nB，delta=meanB-meanA，mean=meanA+delta*nB/n，M2=M2A+M2B+delta²*nA*nB/n。空状态单独处理。最终方差 M2/(n-correction)。合并树改变浮点求和顺序；Welford 并非免费，整行驻留的中心化向量两遍可能更简单、更快。

推导：根据容量与数值契约选择统计表示；不能从算法名字推出任务已经正确或更快。

## K-ONLINE-SOFTMAX

有限非空块的稳定状态为 m=max(x)，l=sum(exp(x-m))。合并旧状态和新块 b：m'=max(m,mb)，alpha=exp(m-m')，beta=exp(mb-m')，l'=alpha*l+beta*lb。若逐块直接用 m' 计算新块 exp，只需 l'=alpha*l+sum(exp(xb-m'))。保存的旧未归一化输出也须乘 alpha；不能只更新 l 就宣称旧输出已正确。

最终 y_i=exp(x_i-m_final)/l_final。在线统计消除中间全量 max/exp 的物化机会，但最终输出仍需保留 x、重读 x、重算 exp，或维护并重缩放保存的 exp。逐块输出的最终分母尚未知，不能一次写出未经修正的最终 y。空状态、全 mask 行、NaN/Inf 的约定由任务决定；直接计算 -inf-(-inf) 会产生 NaN。FlashSoftmax 的局部 exp 输出不等于已归一化 Softmax。

实际流水是否重叠、重算是否获益尚需当前执行证据。

## K-FUSION-OUTPUTS

融合改变执行归属和中间数据生命周期，不能删除契约要求的输出。残差 z=x1+x2 若也是输出，则仍须将 z 写回；之后用它计算统计和归一化可以消除一次重新读入。发起 z 的异步写出后，覆盖该 UB 区域必须等待 MTE3 的最后读取完成。gamma/beta 的驻留节省多行重复加载，但占用实际 UB，可能缩小行 tile 或流水深度。

低精度中间 cast 是计算语义的一部分。若契约先得到低精度 residual，再转 FP32 做统计，则不能用未舍入的 FP32 和直接替代。官方 AddRmsNorm 的 BF16 路径存在加法后 cast/recast 以及 affine 前 cast/recast，说明必须沿真实表达式检查，而不是把“融合”理解为自动删除转换。源码例子仅说明可能的语义，不替当前任务决定 cast 位置。

物理容量按所有队列副本、FP32 转换、统计输出、scratch、仿射输入和尾部对齐求和；隐式 API 栈空间也要计入。材料中的名义 192 KiB 不等于当前可分配容量。

## K-GRAD-SHARED

对每行已有 rstd=r，g=dy*gamma，q=sum(g*x)/C，则 dx=r*g-x*r³*q；每行 dgamma 贡献为 dy*x*r，最终 dgamma 还需跨全部行求和。rstd 是前向输入时优先使用它，重算统计可能改变语义。dx 与 dgamma 共同消费 x、dy、rstd，最后消费者完成前保留它们，可避免各输出单独重读。

dgamma 的归约轴与 dx 行内统计不同。一个核可以拥有一组行并输出专属 dgamma 部分和，再由固定顺序的完整合并阶段写最终结果；计时和流量必须包括该合并。原子加、跨核自旋、无序归并不能在要求确定性或禁止此类同步的任务中直接使用。已有的原子/固定序实现只作为取舍事实，不是当前任务的默认许可。

已有实现显式根据 deterministic 属性选择 workspace，并逐项计入 x/dy/rstd/gamma、两个输出、FP32 中间及归约 scratch。另一低精度参考还在 x*rstd 后和 gamma*dy 中保留特定舍入点；上式的实数等价变形不保证这些低精度路径逐位相同。该参考有 atk/torch 依赖且未作为当前 oracle 执行，任务自己的完整双输出 oracle 才决定正确性。

读取路径：[D](../../dpo/diagnosis/families/normalization/FAMILY.md) → [P](../../dpo/parallel-planning/families/normalization/FAMILY.md) → [Action](../../dpo/parallel-planning/actions/statistics-fusion.md) → [O](../../dpo/optimization/techniques/statistics-fusion.md)。

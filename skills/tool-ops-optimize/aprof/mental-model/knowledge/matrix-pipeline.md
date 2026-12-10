---
type: "Concept"
title: "层级复用、发射顺序和完整结果"
description: "矩阵路径的 L1/L0 容量与复用范围、预取发射顺序、波次与 Split-K 归并共同决定完整调用成本，比较时须按两侧实际有效几何而不是请求参数。"
tags: [task.optimization, topic.programming_model.execution_unit.cube, topic.memory, topic.tiling]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/examples/03_matmul_add/matmul_add.cpp
    role: primary
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/include/catlass/gemm/kernel/matmul_epilogue.hpp
    role: primary
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/include/catlass/gemv/tile/tile_vmad.hpp
    role: primary
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/include/catlass/gemm/block/block_mmad_pingpong.hpp
    role: primary
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/docs/zh/3_API/include/catlass/gemm/block/block_mmad_pingpong.md
    role: primary
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/include/catlass/gemm/kernel/splitk_matmul.hpp
    role: primary
  - resource: https://gitcode.com/cann/catlass/blob/6c0a3242b2effd861ac91aab1999f2226b643614/docs/zh/1_Practice/11_matmul_optimization.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-performance-best-practices/reference/matmul/fullload_design.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/matmul/patterns.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-tiling-design/references/matmul/ascendc-api-matmul-tiling.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-performance-best-practices/reference/matmul/mte2_preload_design.md
    role: primary
  - resource: https://gitcode.com/cann/cannbot-skills/blob/c60a48af8f0ff2374e1491a313d9f26b02620d1e/ops/ascendc-performance-best-practices/reference/matmul/streamk_design.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-MATRIX-PIPELINE：层级复用、发射顺序和完整结果

用参数变化解释收益时先应用 [两侧有效几何](evidence-boundaries.md#两侧有效几何先于差值预测)：原实现和候选都以绑定身份的实际值为依据，保留未知，逐项判断机制差值。

范围：CANN 9.0.0 的 2201/Atlas A2 类矩阵路径；CATLASS 示例是可组合的组织方法，不是任意 shape 的性能保证。3510/950 的 MXFP、Blaze、SIMT 或专用同步规则不能直接套到 2201；模板对 TPipe 的限制也不能跨实现泛化。

## K-MATRIX-CAPACITY

矩阵数据一般沿 GM→L1→L0A/L0B→CUBE→L0C→输出推进。L1、L0A、L0B、L0C 的容量分别检查，不能把它们相加成一个池。FP16 输入通常使用 FP32 L0C 累加；当前类型和执行域仍由源码/API 确认。若 L1 tile 为 (Mt,Nt,Kt)，物理 A/B 分别有 dA/dB 份，则输入预算至少 dA*aligned(Mt*Kt)*sizeof(A)+dB*aligned(Kt*Nt)*sizeof(B)，再加 scale、bias、布局 padding 和同层 scratch。L0C 按实际累加类型和份数计算 Mt*Nt*sizeof(acc)，不是输出 dtype 的字节数。

逻辑连续并不保证物理 ND/NZ 连续。转置改变 GM stride/取块坐标，不能仅修改 M/N/K 数字；ND→NZ 搬运、L1→L0 装载与 accumulator 输出布局需要一致。SetOrgShape 等字段描述实际原始布局，不能以较小 tile shape 冒充 leading dimension。batch 广播按契约的相等或 1 关系处理，不能用任意 LCM 替代。

材料中的 tile、核数、L1 名义容量是示例；使用当前平台报告的实际容量。

## K-REUSE-VS-PREFETCH

复用减少字节：若一个核处理相同 M/K 区域的多个 N tile，保留 A 供这些消费者使用；B 的 M 方向复用对称。静态节省量是原重复次数与新实际装载次数之差乘以该区域的字节，不是全部流量都按同一比例下降。跨核的 L2 命中与单核 L1 驻留是不同机制。扩大 M/N tile 也可能减少输入冗余，但会减少任务数并增加 L0C 占用。只有一个消费者时驻留通常不能消除重复加载。

已有 full resident/streaming 双侧布局支持上述推导；其中 MX scale packing、特定尾块开关、与 Stream-K 互斥等属于该模板条件，不是所有 2201 矩阵实现的硬件限制。

预取改变时序：至少两个独立物理槽、正确的复用依赖、足够长的后续计算，以及把下一块 GM→L1 发射提前，才提供重叠机会。双缓冲字段为 2、两个地址交替、较低总时间都不证明下一 K 块提前执行。按实际 GM 地址/逻辑 K、L1 目标、L0 传递与 MMAD 操作数匹配时序；当前块自然的 MTE/CUBE 交叠不能冒充下一块 lookahead。已有实现在当前 K 的 L0/计算前发出下一 K 的 A 和 B，是可实现的骨架。

L1 写入需等旧 MTE1 最后读取完成，L0 写入需等旧 CUBE 最后读取完成；当前 L0 ready 才能 MMAD，L0C 输出和下一次覆盖也有依赖。只等待被复用的槽，避免每步全局串行化。源程序中提前发射仅证明组织意图，编译后的真实时间线才能证明发生时序。该类实现的性能数字、队列阻塞解释和任意叠加建议限于其自身，不能当本机事实。

## K-WAVES-AND-REDUCTION

输出 tile 数 T=ceil(M/Mt)*ceil(N/Nt)，理想无尾 wave 数 ceil(T/B)，B 为实际 AIC 数。边缘 tile 实际工作不同，不能只数任务便认定均衡。缩 tile 提高任务数同时可能增加 padding、搬运指令与输入重读。Split-K 将每个输出 tile 分成 G 个互不重叠 K 区间，分别产生部分和，再完整归并；workspace 和流量至少随 G*输出面积*部分和字节增长。K 足够长、输出 tile 少时可能获益；短 K、已满 wave 或很小输出上也可能只增加启动/归并成本。

每个 K 分段都初始化自己的 accumulator，最后归并后才做一次应有的 output cast 和 bias/add。部分和改为低精度、重复加 bias 或无序原子累加会改变数值。Stream-K 将 MMA 工作区间分配给核，混合完整 tile 与被切 tile，需要明确区间→输出/分段映射与最终唯一写者；不能只改 block 数。来源中的 K 阈值、切分上限和“精度更好”是实现经验，不保证当前容差。

## K-GEMV-AND-EPILOGUE

M 或 N 很小时，矩阵单元的有效工作/填充比例可能很低；也可能因连续搬运与长 K 仍优于 AIV。按实际布局比较：向量方案沿连续归约轴批量 Mul/MulAddDst+ReduceSum，复用向量输入；输出多时按输出行/列独立划分，输出少且 K 长才考虑分 K 部分和。将逐元素 GM scalar 访存改为连续 DMA+向量计算是另一条独立判断。已有实现按行共享向量和局部归约，但那不是所有 transpose 的通用代码。

Matmul epilogue 必须保持 accumulator→add/bias→cast 的契约顺序。已有示例的 CType/ComputeType 为 half，另有实现的 AIC 通过 GM workspace 和逐块跨域 flag 交给 AIV；不能据“单个融合 kernel”名称推断中间无 GM、无转换或满足 FP32 add-before-cast。融合可以减少独立 launch，能否减少 GM 物化取决于当前架构可用的 L0C 输出路径和生产/消费归属。完整结果包括所有 epilogue、workspace、同步和输出。

读取路径：[D](../../dpo/diagnosis/families/matrix/FAMILY.md) → [P](../../dpo/parallel-planning/families/matrix/FAMILY.md) → [Action](../../dpo/parallel-planning/actions/matrix.md) → [O](../../dpo/optimization/techniques/matrix.md)。尚未知：当前 shape 上的最优 tile、真实重叠程度和完整收益，交由绑定候选的执行证据判定。

3.3.0 条件校准：[K-EVIDENCE-BOUNDARIES](evidence-boundaries.md) 区分实际 tiling、payload/地址跨度/私有预留，以及指令数和源码 API 次数；未知项需要具体验证，不自动转成全范围禁用。

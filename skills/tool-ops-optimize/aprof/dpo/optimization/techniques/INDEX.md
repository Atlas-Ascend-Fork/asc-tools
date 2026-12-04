# 实现技术指南

本目录学习“给定具体 Action 及约束，怎样用当前平台支持的技术高效实现”。本轮实现技术条目见下方索引，验证状态分别记录。已有来源与适用条件足够时直接用于实现；只有关键知识缺口、具体环境冲突或反证时再针对性核对。not_measured 表示性能未测，不否定接口或实现路径。

每个技术条目使用稳定 ID，并提供以下检索与实现信息：

- 可实现的 Action 意图及关系变化，适用的活动、数据区域/布局、归属和生命周期；可引用通用 Action ID，不只按 API 名称检索。
- 硬件架构、软件/API 版本、dtype、形状/对齐、容量及同步前提，何时应拒绝或换用另一实现。
- 将已绑定 Action 落到代码的步骤、必要片段或伪代码；单位、物理分配、事件/队列状态、尾部与数值易错点。
- 对 P 预算和依赖的影响：新增 buffer、转换、同步及并发代价，不能只列单项技巧的局部收益。
- Action 忠实度、合法性和正确性的检查方法；机制与性能证据、反例、来源及尚未验证的范围。

常见组织方向包括数据布局与搬运、缓冲复用、流水同步、向量组织、数值实现与调用安排。只创建有实质内容的条目；必需的实现说明保存在 skill 内，外部源码或文档仅作来源身份，不能要求运行时外跳才能完成实现。

检索结果是候选实现技术，不是已验证代码。组合技术后仍检查整个候选的资源、依赖和数值路径；如果必须改变 P 的关键关系，应反馈计划偏差。family 的总体组织归 P，技术条目不重新决定优化目标。

P 草案与 O feasibility 都可以直接读取此索引；技术核验按 [FLOW](../../FLOW.md) 回到 P 决策。先按关系/关键未知选一到两篇，不把全部知识装入每个阶段。API 名只作检索入口，不作“只有这一条实现”的限制。

## 3.7 补齐的可实施能力

| 关键未知/Action | 首读条目 |
| --- | --- |
| 小调用合批、Brcb多行广播、Compare/Select尾域、精确大整数比较、Cast模式 | [O-VECTOR-API](vector-api-recipes.md) |
| 原值tile驻留、SetL2CacheHint、L2访问顺序、真实UB账本、bank与槽位生命周期 | [O-RESIDENCY-PIPELINE](residency-pipeline.md) |
| 地址外提/递增、tiling字段/有限特化、有效长度与尾分派、数值边界 | [O-SCALAR-TILING-NUMERICS](scalar-tiling-numerics.md) |
| Norm/MDL/常量Matmul、Mmad累加、Fixpipe输出、split-K/stream-K | [O-MATRIX-API](matrix-api-recipes.md) + [O-MATRIX](matrix.md) |
| 在线softmax、split-KV归并、mask/GQA/paged-KV、状态与workspace | [O-ATTENTION-RAGGED](attention-and-ragged.md) |
| RMSNorm梯度两种归约、Welford、融合转换 | [O-STATISTICS-FUSION](statistics-fusion.md) |

[旧知识核验清单与来源](../../../references/implementation-audit.md) 记录 1.3.0 的每条 recipe 的去向、示例参数的处理及未验证范围；运行不需要访问旧 skill 或 materials。精确API片段和CPU算法检查在 [examples/implementation-checks](../../../examples/implementation-checks/README.md)。

## 材料学习条目

- [O-VECTOR-MEMORY](vector-memory.md)：DMA 几何、队列/事件、alias、索引、归约与数值边界；含矩形 copy/原生 16 位转置代码与 CPU 几何自检。
- [O-STATISTICS-FUSION](statistics-fusion.md)：统计 scratch、归约尾部、在线更新、cast 顺序与完整梯度归并。
- [O-MATRIX](matrix.md)：矩阵布局、分层事件、预取与驻留、分 K workspace 和 epilogue 数值顺序。
- [O-WINDOW-QUANT](window-and-quantization.md)：窗口裁剪、分母、参数队列驻留和精确转换边界。

- [O-ATTENTION-RAGGED](attention-and-ragged.md)：在线状态更新、mask/tail、实际事件与组间库状态复用。
- [O-ORDERED-INDEXED](ordered-and-indexed.md)：2201 scan/proposal/GatherMask 接口、尾部、计数和全局依赖。

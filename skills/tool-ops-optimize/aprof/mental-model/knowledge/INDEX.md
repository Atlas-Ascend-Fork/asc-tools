# 跨阶段机制知识

本目录保存跨阶段机制，不替代 D 的问题知识、P 的 execution/Action 知识或 O 的实现技术。本轮材料条目见下方索引；实战状态以快照回执为准。遇到具体任务时先依据语义、源码和环境形成局部命题，记录证据与反例，不能把目录为空解释为该机制不存在。

后续知识使用稳定ID，并写明适用条件、机制、共同资源影响、反例、验证依据和未知项。正文引用其他知识ID及关系类型，例如依赖、补充、矛盾、取代。阶段专属正文由D/P/O维护，本目录只保存跨阶段机制，避免复制。

完整案例可以在这里保留跨阶段的因果说明和阅读路径，将“当前 execution → 问题与证据 → 目标 execution → Action → 实现与结果”串起来；各阶段的详细规则引用 skill 内的所属正文。组合方案只证明整体结果时，保留组合条件，不虚构单项收益。原始实验记录和当前任务对象名不成为共享模型规则。

## 已写入的条件知识

- [K-VECTOR-RESOURCES](vector-resources.md)：容量、分片、生命周期、异步完成和来源冲突；材料已核验，本版本实战待验。
- [K-STATISTICS-FUSION](statistics-and-fusion.md)：统计状态、在线 Softmax、融合输出与共享梯度的计算和存活边界。
- [K-MATRIX-PIPELINE](matrix-pipeline.md)：矩阵层级容量、复用与预取、波次/Split-K、GEMV 和 epilogue。
- [K-WINDOW-QUANT](window-and-quantization.md)：池化 halo/边界分母、量化参数轴与转换顺序。

- [K-ATTENTION-RAGGED](attention-and-ragged.md)：在线 weighted-output 状态、全遮罩行、跨阶段槽与不等长任务。
- [K-ORDERED-INDEXED](ordered-and-indexed.md)：分层 scan、索引所有权、选择归并、局部计数与稳定压缩。
- [K-EVIDENCE-BOUNDARIES](evidence-boundaries.md)：请求与实际 tiling、父实现/候选两侧有效几何比较、验证义务、存储计量与 PMU 单位的反馈校准。
- [K-EXECUTION-OBLIGATIONS](execution-obligations.md)：关键前提→执行变化→新增代价→反证的可核验交接；随包两侧实际值和条件批处理 footprint 检查函数。

- [K-VECTOR-COMPLETE-COST](vector-complete-cost.md)：搬运粒度与活跃核数联合选择、消费者读集、索引准备摊销及当前架构归约代价；3.3.1 条件反馈增量。

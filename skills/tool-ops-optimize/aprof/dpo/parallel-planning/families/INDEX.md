# Family execution 规划知识

本目录学习一个 family 可参考的高效 execution 方案，帮助 P 从当前安排构造更好的工作、资源、数据和推进组织。当前提供 [execution 方案模板](execution-template.md)，本轮已有下方材料方案；高效性必须附适用条件和证据，不能由模板名称保证。

按计算关系、规模、dtype、依赖与硬件限制匹配方案，不能只按算子名称选择分片。与 D 使用相同的 family 标识及语义范围；D 的问题实例用于确定应改进哪些执行关系，P 的 family 方案用于提供可选的组织方法。复合算子既参考各阶段方法，也检查阶段之间的归属、驻留与完成路径是否相容。

有实质知识后创建 `<family>/FAMILY.md`，说明语义范围、主要执行方案及阅读路径。方案正文按模板保存：

- 可处理的问题与当前 execution 特征，适用范围及不适用反例。
- 完整执行骨架：分解/融合方式、任务与 tile 划分、所有权、数据驻留/移动、生命周期、阶段推进与尾部；使用示意图、伪代码或公式帮助实例化。
- 参数如何由当前 shape、硬件资源和数值契约确定；预算用实际分配与同时存活量，不能仅照抄历史最优参数。
- 相对当前方案减少的工作及新增成本、可能影响整体完成的路径、选择与排除条件。
- 哪些差异应交给 [Action 模块](../actions/INDEX.md) 实例化，以及生成 Action 时必须绑定的对象和条件。
- 来源、验证状态、反例与未知项。某环境中的已验证结果不能自动升级成所有任务的默认选择。

family 方案保留组织决策所需的技术约束，具体 API 与实现技巧的正文归 O；通用 Action 正文归 Action 模块，跨阶段机制归共享知识，使用引用连接，不重复维护。

## 材料学习条目

- [P-REGULAR-VECTOR](regular-vector/FAMILY.md)：分片、搬运、广播、复用、流水和局部/跨核归约骨架。
- [P-NORMALIZATION](normalization/FAMILY.md)：整行驻留、流式统计、残差融合和共享梯度。
- [P-MATRIX](matrix/FAMILY.md)：L1 复用、K lookahead、Split-K/GEMV 和 epilogue 的完整骨架。
- [P-WINDOW-QUANT](window-and-quantization/FAMILY.md)：窗口矩形/滚动驻留和量化参数跨消费复用。

- [P-ATTENTION-RAGGED](attention-and-ragged/FAMILY.md)：状态驻留、合法跨块流水与全局 group-tile 调度。
- [P-ORDERED-INDEXED](ordered-and-indexed/FAMILY.md)：层级前缀、目标聚合、Top-K 候选与有序压缩的完整执行。

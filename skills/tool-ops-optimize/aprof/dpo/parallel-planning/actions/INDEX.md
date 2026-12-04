# Action 模块

Action 是 P 内部从 execution 方案到具体变换的步骤。它接收“当前 → 目标”的关系差异，输出绑定当前对象、可检查前提与完成状态的动作；O 据此选择实现技术。Action 不等同于 API、shell 命令或笼统的优化方向。

阅读 [Action 实例模板](action-template.md)。当前有一个说明表达方式的 [保留数据供后续消费模板](retain-data.md)，其示意不代表任何真实任务已经满足条件或获得收益。其余模板在有实质材料时补充，不预建空分类。

## 模板与实例各存什么

- 共享模板使用稳定知识 ID，保存变换意图、适用 execution 结构、需绑定的对象、前后关系、合法性和资源条件、新增代价、反例与检查方法。
- 当前 Action 实例使用任务内 ID，绑定问题、方案、源码位置、活动、tensor 的区域/版本、资源与生命周期，并填写模板中的条件和未知项。实例写入 P 的当轮输出，不把当前对象名或参数作为共享规则。
- family 方案引用可组合的 Action 模板；O 技术条目说明能实现哪些 Action 关系与限制。模板缺失时允许 P 直接构造有依据的 Action，后续学习再决定是否提炼。

## P→O 的完成要求

O 应无需重新发现“改哪个对象、为什么改、应达到什么状态”。交接前检查对象明确、关系变化明确、约束及未知明确、实现检查可执行。关系和边界已经确定时，具体 API、buffer 分配方式、布局转换与同步原语由 O 决定。

草案中合法性、可访问性或容量尚不确定时，按 [FLOW](../../FLOW.md) 请求 O 技术核验，并指出问题、备选和对选择的影响；不能将未知写成保证，也不能把关键未知留在最终计划中。性能收益可以仍待测量。多个 Action 组合时检查共同预算、依赖和生命周期，不能以各自可行代替整体可行。

O 在定案前返回技术条件和成本供 P 修订；定案后返回 Action 落实情况及代码对应。实现阶段出现新的关键限制则保留失败，经轮末反馈进入下一候选。Action 仍是 P 内部工作；按需技术核验不新增强制 agent，也不跳过源码锁定和正式验证。

## 材料学习条目

- [A-VECTOR](vector-transforms.md)：对象绑定、关系变化、合法前提和实现完成判据。
- [A-STATISTICS-FUSION](statistics-fusion.md)：行驻留、在线状态、可观察输出及梯度共同消费。
- [A-MATRIX](matrix.md)：矩阵驻留、预取、K 分区、GEMV 复用和附加输出链的对象绑定。
- [A-WINDOW-QUANT](window-and-quantization.md)：halo 与 scale/offset 区域的共享消费变换。

- [A-ATTENTION-RAGGED](attention-and-ragged.md)：状态版本、生产消费槽与分组输出区域的绑定。
- [A-ORDERED-INDEXED](ordered-and-indexed.md)：scan carry、索引区域、run 长度、局部 bins 和压缩前缀的对象绑定。

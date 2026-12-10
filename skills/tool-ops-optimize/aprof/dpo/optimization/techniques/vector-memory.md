---
type: "Optimization"
title: "DMA 几何、队列事件与归约边界"
description: "DataCopyPad 的搬运几何与对齐、队列与事件的复用合法性、广播与索引的物化消除、归约的组织与数值边界，以及完整调用成本的分摊。"
tags: [task.optimization, topic.data_movement.data_copy, topic.implementation.synchronization, topic.memory]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-VECTOR-MEMORY：dav-2201 实现规则

适用 CANN 9.0.0。来源身份与材料冲突见 [K-VECTOR-RESOURCES](../../../mental-model/knowledge/vector-resources.md) 及其来源表。这里的伪代码只说明对象关系；当前 SDK 编译、全量正确性和能力观察仍是必要检查。

## O-COPY-GEOMETRY → A-BULK-MOVE

dav_c220 实现将 DataCopyPad 降为 GM/UB DMA，并检查 UB 起点 32B 对齐。Ext 参数中的 blockLen 是有效字节数；GM gap 是字节，UB gap 是 32B 单位，表示块尾到下一块头之间的额外距离。UB 每行的 DMA 默认跨度先按 32B 对齐，再加 UB gap；不能用未对齐有效行长直接索引下一行。若行宽 c 元素、元素字节 s，连续 UB 行距是 `align_up(c*s,32)/s`。连续 GM 行 gap 为 0。显式额外 UB 行距 q 时 gap 为 `(q-align_up(c*s,32))/32`，必须为非负整数。

检查结构字段宽度与该架构硬件范围：blockCount 实际限制及 blockLen 上限不能仅由 C++ 类型推出。超出限制分批。DataCopy 普通重载和 DataCopyPad Ext 的长度/stride 单位不能混用。padding 用有效 count/mask 排除，归约会读取的填充要设为运算恒等元（sum为0），不能依赖 `isPad=false` 的未指定内容。输出只写真实长度，不覆盖相邻核负责的数据。

## O-QUEUE / O-REUSE → A-REUSE-REGION、A-OVERLAP-TILES

`InitBuffer(q,num,bytes)` 的 num 决定物理份数，TQue 模板 depth 表示队列在途安排。沿合法的 `AllocTensor → DMA → EnQue → DeQue → compute → FreeTensor` 和输出队列链维护同步。释放必须代表消费者完成的正确事件依赖，不能将 FreeTensor 当作可任意覆盖的同步捷径。TBuf 没有自动队列交接；手动实现必须逐条保留跨管线事件，不能只加一个含糊的 barrier。

若 API 允许同址，顺序 unary 算术可复用一个 scratch；二元操作需要检查被覆盖输入是否仍有后续消费者。例如门控乘法的原输入在 sigmoid 完成后仍可能要参与乘法，不能提前覆盖。算术连续依赖用适用的向量同步；DMA 读写消费者用对应事件。保留转换位置、舍入和特殊值语义。真正复用池在阶段间 Reset；不要将独立 InitBuffer 的逻辑不同时存活误作物理复用。

两槽预取实现先画槽状态：FREE→COPYING→READY→READING→FREE；下一 tile 的 COPY 只能使用 FREE 槽。只增 num、却保留每 tile 的全局排空，不足以证明流水恢复。可由控制侧记录实际编译对象时间线与不同 tile 地址，不能用模拟绝对时长替代本机性能。

## O-BROADCAST / O-INDEX → A-ELIDE-MATERIALIZE、A-SIMPLIFY-INDEX

线性连续输入使用向量 API；真实标量广播有对应 Adds/Muls 等接口时可避免 Duplicate 的 buffer，否则在 UB 构造需要的 tile。行向量重复使用时按生命周期驻留；跨行偏移在外层算，内层递增。不能用浮点代替大整数地址除法而损坏精度。host 与 kernel 的大小乘法使用足够宽的整数并在转换到 API 字段前检查范围。

布局转换优先核对 API 的实际转换类型、shape、dtype及 scratch；NZ2ND_0213 示例不等同于任意二维转置。没有适用指令时可用分块片上重排加批量 DMA，保留小尺寸与非对齐 fallback。

## O-REDUCE → A-VECTOR-REDUCE、A-PARTITION-REDUCE

从当前 SDK 可用重载选择 ReduceSum/WholeReduceSum 或沿连续输出轴的向量 Add，核实 mask/count、repeat stride、scratch、源是否允许破坏。AR/RA 和 isReuseSource 的演示不证明所有重载在所有架构可用。非二次幂长度的折叠只处理真实 tail，不能读取未初始化 padding。FP16 输入提升累加时 FP32副本计入容量；最终转换保持原契约。

跨核 partial 必须在唯一写者完成后才合并。不同 kernel 按同一 stream 的有序 launch 可建立阶段边，单 kernel SyncAll 需要实际支持、正确工作区与所有参与核一致到达。合并也用批量搬运；避免对每个 partial 单独 GM scalar 读取。若跨核组织损害短/连续归约，在真实 shape/stride 条件上选择合法串行路径，不能按 case ID 选择。

## 验证状态

本条是材料学习初稿。构建通过只确认当前实现可编译；完整数值通过只确认声明用例；实际编译/执行证据确认 Action，独立 S/C 的冻结性能范围才确认 benchmark 学习通过。未知包括具体粒度交叉点、组合方案的最佳 tile、实际 overlap 收益和 bank 冲突，留给任务内证据。

3.3.0 反馈校准见 [K-EVIDENCE-BOUNDARIES](../../../mental-model/knowledge/evidence-boundaries.md)：依据返回 tiling 和真实资源域落实计划；区分需本机验证的未知、已观察到的限制及实际禁用分支；PMU 与源调用不能直接等同。

## O-COMPLETE-COST：以当前实现落实粗粒度与准备摊销

参考 [K-VECTOR-COMPLETE-COST](../../../mental-model/knowledge/vector-complete-cost.md)。DMA 描述符的 blockCount/blockLen 限制要按 installed dav_c220 CheckDataCopyPadParams 检查；当前源码列出 12-bit blockCount 与 21-bit 有效字节长度约束，不能以 C++ uint16/uint32 的全范围代替硬件限制。GM stride 仍用其实际 Ext 字段并在缩窄前检查；一个块时不必编码未使用的行 gap。容量、独立两端 pitch、尾部和非空任务计算必须完整。

按 P 的联合几何与 owner 方案实现；既不为填满核擅自拆细，也不为减少描述符擅自降低独立工作供应。把确实不变的 tile 关系、事件 ID 和地址基量放在合适外层；模板/常量组织须有通用适用条件和完整 fallback。对纯 copy 若有效输出读集全部由 DMA 定义，可提案删除无消费者的清零；继续保留必要 MTE2/MTE3 生产、消费、覆盖依赖。未实测不得称清零删除已加速。

Gather 的 index setup 必须计入每核完整调用。验证索引的初始化、对齐、范围与精确性；不要在 aicore 标量代码直接假定 host 类型转换受支持。payload 保持原位型，不以 FP 转换模拟排列。原生 counted ReduceSum 的 2201 实现与其它架构的 scratch 归并分支不同；遵守实际 count、mask、源破坏条件和原数值容差，不能照抄其它架构的内存预算或同步代价。

## O-LAYOUT-PRIMITIVES：有契约的实际代码与验证

[矩形搬运与 16 位转置示例](../../../references/vector-layout-examples.md) 提供可编译审查的 DataCopyPad+TQueBind copy、dense Transpose、带独立 UB 行距的 TransDataTo5HD，以及完整 input/output queue 交接。其 header 和 CPU 账本随技能保存，来源逐项绑定 CANN 9.0.0 SDK hash 和官方文档。

先匹配 dtype、布局、对齐、尾部及别名契约，再调整参数。纯 copy 支持有效短尾；固定 16×16 转置不自动支持不足微块的边缘。宏 tile 和 owner 调度由 P 决定，代码示例不固定这些性能参数。实现完成表须分别记录编译、地址/位型正确性、同步与资源、实际指令和完整调用性能，不能用任一单项替代其它项。

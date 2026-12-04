# P-MATRIX

在用更大 tile/K stage 预测节省前，按 [两侧有效几何](../../../../mental-model/knowledge/evidence-boundaries.md#两侧有效几何先于差值预测) 比较原实现和候选的实际值；原实现未知不能仅靠候选校验消除。几何差值不存在时撤回依赖它的机制前提，保留其它尚未排除的解释。

依据 [K-MATRIX-PIPELINE](../../../../mental-model/knowledge/matrix-pipeline.md)，沿输入布局和执行域选择方案。参数从物理预算、任务数和尾部推导，来源示例数字不是默认参数。

## P-L1-REUSE

选择一个核共享输入的多个消费者：例如固定 M/K，连续推进若干 N tile，A 在 L1 保留，B 流式；或固定 N/K 的对称情况。可以保留全 K 的小侧，也可以每个 K tile 同时推进多个输出 accumulator；后者同时占用更多 L0C，必须分别预算。列出每份 A/B 区域的加载次数，驻留开始/最后消费，streaming 侧的 buffer 深度、scale 与 tail。扩大 tile 和跨 tile 复用都需比较任务数、最长块与完整搬运，不能仅以组织简单排序；容量不允许整侧驻留时不能伪称 FullLoad。

## P-K-LOOKAHEAD

prologue 发当前块，若有下一块则在当前 CUBE 计算前发下一块 A/B 到空闲槽；steady state 消费当前 L1/L0，在对应旧槽最后消费者完成后发下一 K；epilogue 排空实际 outstanding copy/compute/output。给出 A/B 分开的 ready/free 事件、L0 ready/free、L0C output/reuse。下一块地址与有效 K 来自真实 K 进度，最后一块不得越界加载或等待从未发出的事件。预取是独立 Action，不能仅以“启用双缓冲”交接。

## P-WAVES-SPLITK-GEMV

先比较调整 M/N tile 后的有效工作、波次数和搬运；仍欠并行且 K 足够长时，将 K 划为 G 个覆盖且互斥的区间。每段独立初始化 FP32 等契约 accumulator，写专属 workspace，再由唯一所有者按固定顺序归并；最终 add/bias/cast 只一次。预算包含两阶段、workspace 初始化需要、部分和写读和同步。确定性要求下不默认无序 atomic。Stream-K 仅在有完整区间映射和归并方案时使用。

重新分区时并列比较最长有效 K、对齐/补零后的工作、各块尾段、任务/波次、每块输入搬运、packing、partial 写读及最终 merge。`max ceil(K_i/baseK_i)` 只是循环次数：相同次数仍可能有不同末次有效长度、数据搬运和最长块；也可能因固定满块执行而没有节省。沿实际 SDK 分支判断，不能据次数不变直接排除分区。用 `T_pack + T_partial关键路径 + T_merge` 作成本分解；各阶段内部只计算无法重叠的工作，不把重叠活动时长相加。比较增加分区、改善尾部/均衡和保持现状的条件，核数及分区数由容量、工作量、覆盖与合并代价推导。依据和反例见 [P 决策知识](../../decision-knowledge.md#矩阵分区)。

GEMV 可按多个输出共享同一输入向量，连续 DMA 矩阵行/列后向量乘加和归约；输入向量驻留按每核实际容量计算。输出任务少的长归约可分 K，短归约需核验 merge 是否主导。AIC/AIV 与转置布局分别列适用范围，不照搬另一布局的步长。

## P-GROUPED-WORK

多个矩阵共享一次调用时，先按各组的输出 tile 数与 K 工作量分配全局工作，不能默认一组一核。R2-CATLASS-GROUPED 在一组完成后按 `(startCore+groupTileCount)%coreNum` 旋转下一组起始核，避免每组尾块都落到相同核；各组的 layout、实际大小和 GM offset 仍单独维护。该方法只平衡 tile 计数，组间 K 差异大时不保证工作量均衡。持久循环减少启动，增加每核元数据和调度开销；动态任务队列只在实际同步/原子能力和任务许可明确时考虑，不以“persistent”名称证明有效。

## P-EPILOGUE

明确完整 FP32 accumulator 的去向和 add operand 的广播：本架构允许的同 kernel 完成路径，或有明确跨 AIC/AIV 同步的混合 kernel。需要 GM workspace 时承认并计入；目标是消除独立 add/cast launch 时，应实际检查 launch roster。若任务要求 add-before-output-cast，不能使用提前转 half 的模板。所有分 K 部分和合并完再加一次附加量。短矩阵可能由简单向量/标量混合 epilogue完成，但其成本、执行域合法性和目标能力必须明确验证。

输出 [A-MATRIX](../../actions/matrix.md) 实例，逐一绑定原代码的 tile、活动、事件、地址和资源；复用与流水组合时重新计算共同容量和任务数。

3.3.0 反馈校准见 [K-EVIDENCE-BOUNDARIES](../../../../mental-model/knowledge/evidence-boundaries.md)：依据返回 tiling 和真实资源域落实计划；区分需本机验证的未知、已观察到的限制及实际禁用分支；PMU 与源调用不能直接等同。

# P-NORMALIZATION：行驻留、流式统计和共享梯度

依据 [K-STATISTICS-FUSION](../../../../mental-model/knowledge/statistics-and-fusion.md)，为 D 已定位的活动选择下述完整骨架。来源见该文；本版本真实收益待验。

## P-NORM-RESIDENT

每个任务拥有一行或多行：载入输入/残差和必要 affine 参数 → 保留原始或契约舍入后的输入 → 在另一区域计算统计 → 输出所需 mean/rstd → 归一化与 affine → 写所有输出。同一核处理多行时可保留共享 gamma/beta。先算每份物理 allocation：输入队列深度×字节、保存的 FP32 输入、平方/中心化 scratch、归约 scratch、统计输出和输出队列；alias 只在最后消费者完成后减计。可原地复用被消费完的平方区，不能覆盖后续需要的原输入。

容量允许时中心化 LayerNorm 两遍在 UB 内完成，不必多次 GM 读取。RMS 的平方统计与原输入分离。容量不足时流式统计再重读输入输出；Welford 是数值稳定候选，其更多运算和合并顺序要纳入成本。分组跨核只在行任务不够且归并成本合理时考虑；不能为了满核给短行增加工作区和启动。

## P-SOFTMAX-STATE

整行驻留：load → max → x-max/exp → sum → divide → store；保留或复用区域按 API alias 约束决定。长行流式：每块计算局部 max/sumexp，与已有 (m,l) 合并 → 最终 m,l 确定 → 再遍历输入生成归一化结果。若保留 exp，要明确每次 max 变化如何 rescale 旧数据，否则选择重算。连续多块共享 max/sum 的在线更新，不等于可在任意时刻输出最终 y。

给出每块有效长度、空状态初始化、mask/特殊值规则、每个状态的唯一写者。预测减少的全量 GM 物化/调用与新增标量状态、exp、barrier、重读相抵的边界。禁止以未归一化 exp 当作最终输出。

## P-FUSED-RESIDUAL

同一 tile 内完成 residual add、契约 cast、统计、norm、affine。若 residual 是输出，先启动其 store，并在它最后被 DMA 消费后才复用区域；rstd/mean 等辅助输出仍写全。参数不变量可跨 tile/行保留。计划写出各值的 dtype、舍入点和 last use，不能仅给“合成一个 kernel”。

## P-AFFINE-LOOKAHEAD

若 gamma 与统计无数据依赖、但当前在统计后才加载，构造“提前 gamma＋必要独立缓冲/事件＋保留原统计和后处理”的独立候选；平方 scratch 与 gamma 存活区重叠时，独立区域是必要配套，不是任意附加优化。可按 tile 有界预取，等待放在 gamma 的首个消费者之前，复用放在旧消费者之后；异步 sum store 的源区仍保护到 MTE3 完成。另行比较倒数、广播、向量因子和流水的组合，不把它们视为提前搬运的必要条件。成本含 UB 增量对驻留边界/tile 的影响、额外同步、MTE2 竞争及短行覆盖；gamma 已驻留、重叠窗口短或新增缓冲导致 spill 时可能无收益。源码提前发起不证明硬件重叠，组合失败也不能单独否定它。见 [来源与边界](../../decision-knowledge.md#归一化提前加载)。

## P-SHARED-RMS-GRAD

每行加载 x/dy/rstd 及共享 gamma，计算 dot=sum(dy*gamma*x)，产生 dx，同时用保留的 x/dy/rstd 产生 dgamma 行贡献。每核处理若干行，向专属工作区写 dgamma 部分和；后续完整阶段按任务要求的固定顺序归并各核部分和，写最终 FP32 dgamma。考虑列分块时，行内 dot 必须先完整确定，保留或重读的选择要明确。

总成本含输入、gamma、rstd、部分和写读、dx/dgamma 全部输出和归并启动。不要把完整 GM 流量降低等价于主 kernel 流量降低。原子法仅在任务明确允许对应数值和同步语义时为备选；确定性输出优先有唯一所有者的部分和与显式阶段合并。

输出 [A-STATISTICS-FUSION](../../actions/statistics-fusion.md) 实例，绑定真实活动、tensor 区域、存活区间、物理容量与依赖。短行、大行、尾部、低精度转换、少行和多行分别说明条件；参数从本任务推导，不照抄来源示例常量。

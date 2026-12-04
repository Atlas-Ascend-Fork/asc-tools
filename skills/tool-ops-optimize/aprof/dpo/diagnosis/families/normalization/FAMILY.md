# D-NORMALIZATION：重复扫描、统计和多输出

语义范围：行 RMS/LayerNorm、Softmax、残差归一化、共享输入的 RMS 梯度。先读 [K-STATISTICS-FUSION](../../../../mental-model/knowledge/statistics-and-fusion.md)，来源及数值限制沿用该文。

| 当前 execution 特征 | 问题与区分证据 | 交给 P 的对象与条件 |
| --- | --- | --- |
| 每行输入为平方、统计、归一化分别从 GM 加载 | 数据移动；完整调用按 GM 区域统计读取次数/字节，区分缓存命中、对齐 padding 和额外输出写入 | 原输入的最后消费者、可驻留的行长/FP32 容量、确实可删的重读 |
| 多行重复载入相同 gamma/beta/scale | 不变量重复移动；同时核对每核行归属、参数容量与 tile 缩小代价 | 参数驻留作用域、输入布局和尾部 |
| max、exp、sum 分为全量中间 tensor 和多 kernel | 数据物化与调用成本；完整 kernel roster、工作区、GM 移动支持存在此路径；较高 MTE 占比也可能是必需输入 | 哪个统计状态可合并，最终输出是否还需重读/重算 |
| 单核长行、少量行导致空闲核 | 并行度；用有效任务数、块分布和归并代价区别于单核向量依赖链 | 行内分组及专属状态、合并算法/顺序，短行保护边界 |
| 残差先独立写回、再重新读入归一化 | 阶段间物化；核对 residual 是否是必需输出，不能把它的必需写入算作可删除 | 共享 tile、输出 DMA 最后消费、舍入边界 |
| dx 与 dgamma 分别加载 x/dy/rstd | 重复移动与独立归约；统计所有阶段、所有核、完整输出的 GM→UB 流量，不能只看 dx 主 kernel | 共同输入驻留、行内 dot 与跨行 dgamma 的两种所有权 |

相似时间可能由 scalar reduction、短行启动开销、过多 V barrier、UB 缩小后的更多 tile 或额外 dtype 转换造成。只有源码不能证明实际重叠或流量下降；源代码、编译执行产物、完整正确性和相应实际指标分别记录。无效尾部参加 sum/max、已覆盖的 residual 被 DMA 读取、方差消减及 dgamma 归并遗漏属于正确性问题，先于性能判断。

反例：超出物理 UB 的整行驻留；小行强行跨核；少量数据增加复杂在线更新；任务要求的中间低精度 cast 被融合删除；只输出部分 dgamma。材料知识不保证任何具体 shape 的性能。P 阅读 [execution 方案](../../../parallel-planning/families/normalization/FAMILY.md)。

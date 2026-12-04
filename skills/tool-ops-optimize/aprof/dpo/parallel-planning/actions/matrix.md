# A-MATRIX

tiling 参数 Action 应携带 [两侧有效几何](../../../mental-model/knowledge/evidence-boundaries.md#两侧有效几何先于差值预测) 的比较依据或未决条件：原实现请求/返回值、候选请求/预期返回值及最终分支检查。只检查候选满足请求，不足以证明相对基线减少了工作。

来自 [矩阵机制](../../../mental-model/knowledge/matrix-pipeline.md) 与 [P-MATRIX](../families/matrix/FAMILY.md)，实现见 [O-MATRIX](../../optimization/techniques/matrix.md)。

| Action | 对象及关系变化 | 必须交接的合法性和证据 |
| --- | --- | --- |
| A-L1-REUSE | 同一 GM A/B 区域的多个 load → 一次 load、多次 L1 消费；或扩大合法 tile 减少重载 | 原/新区域与消费者、加载次数、物理地址预算、最后消费、block 分布、完整 GM→L1 流量 |
| A-K-PREFETCH | 下一 K copy 在当前计算后发射 → 当前计算前发到独立槽 | 两侧实际下一 K 地址、buffer ready/free 事件、prologue/steady/drain、尾部；实际时序匹配 A/B→L1→L0→MMAD |
| A-SPLIT-K | 输出单核完整 K 或已有分区 → 新的互斥 K 部分和、唯一最终归并 | 两侧最长有效/对齐 K、尾段/波次及 packing/partial/merge 代价；区间恰覆盖、accumulator reset、workspace 容量、merge 顺序和完整输出/cast；循环次数相同不替代工作量比较 |
| A-GEMV-SHARE | 每输出反复读同一向量或 scalar GM → 多输出共享向量+连续矩阵搬运 | 布局、连续轴、输出/归约分区、向量操作和尾部、是否需要跨核 merge |
| A-FUSE-EPILOGUE | 独立 add/cast launch → 原输出链内完成一次 add/cast | 累加与附加量 dtype、广播、输出顺序、合法执行域/同步、保留 workspace 的成本、真实 launch roster |

完成判据绑定当前候选编译执行产物，不能由宏名、template 名或理论 FLOPs 代替。若容量或同步限制改变方案，O 明确记录偏差；不能删掉被要求恢复的能力后仅报告时间接近。

3.3.0 反馈校准见 [K-EVIDENCE-BOUNDARIES](../../../mental-model/knowledge/evidence-boundaries.md)：依据返回 tiling 和真实资源域落实计划；区分需本机验证的未知、已观察到的限制及实际禁用分支；PMU 与源调用不能直接等同。

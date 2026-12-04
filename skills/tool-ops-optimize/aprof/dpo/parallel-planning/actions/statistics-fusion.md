# A-STATISTICS-FUSION

配套 [P-NORMALIZATION](../families/normalization/FAMILY.md) 与 [O-STATISTICS-FUSION](../../optimization/techniques/statistics-fusion.md)。来源、公式和反例见 [跨阶段知识](../../../mental-model/knowledge/statistics-and-fusion.md)。

| Action | 必须绑定的前后关系 | 合法性与完成判据 |
| --- | --- | --- |
| A-ROW-RESIDENT | 同一行的多个 GM load → 一次 load 后由原输入区域的多个消费者共享 | 给出保存值 dtype、对齐大小、所有消费者与最后完成事件；所有物理 allocation 同时可容纳；删去的 load 对应实际 GM 区域，超容量行有合法路径 |
| A-ONLINE-STATS | 全量 max/exp/sum 中间 tensor → 有唯一写者的 (m,l) 或 Welford 状态 | 写明更新/合并公式、空状态、最终输出 pass；绑定被删除的物化和新增重读/重算，最终每个输出已归一化 |
| A-FUSE-RESIDUAL | 生产 residual 与统计/affine 分属活动 → 同一 tile 连续消费 | 保留任务要求的 residual/stat 输出及全部 cast；复用区覆盖晚于异步 store 最后读取；完整调用无多余阶段 |
| A-AFFINE-LOOKAHEAD | 统计后加载 gamma → 无依赖的统计期间向安全区域提前发起 | 必要独立区域与额外算术优化分开；最小方案保留原后处理；首消费者前 ready、最后消费者后 reuse、sum store 依赖、全 UB 及边界；编译和时序证据分别核验 |
| A-SHARE-GRAD | 两个输出链分别读取共同输入 → 共同驻留后分支消费 | 列出 dx 的行内 dot、dgamma 的行贡献及跨行归并；唯一写者/部分和 workspace 和确定合并顺序；完整两个输出和所有 kernel 都参加正确性/计时/流量 |

每个实例附源码定位、资源预算、依赖图或顺序表、保留路径、预测及反证。只有“复用”“在线”“融合”的标签不构成可执行 Action。若 O 必须改动舍入点、统计方法、核间归并或输出链，明确记录计划偏差，不能悄悄删掉目标能力。

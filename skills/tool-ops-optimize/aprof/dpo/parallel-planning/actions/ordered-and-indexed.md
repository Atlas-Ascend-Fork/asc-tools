# A-ORDERED-INDEXED

来源：[K-ORDERED-INDEXED](../../../mental-model/knowledge/ordered-and-indexed.md)，方案：[P](../families/ordered-and-indexed/FAMILY.md)，实现：[O](../../optimization/techniques/ordered-and-indexed.md)。

| Action | 必须绑定的对象 | 变换、前提及完成判据 |
| --- | --- | --- |
| A-HIERARCHICAL-SCAN | 行/块、局部 prefix、total/carry、三个阶段及同步 | 将行内依赖分解为局部和全局；每输出加且仅加此前块 carry，行间隔离、padding 中性、全部阶段计入调用 |
| A-COALESCE-GATHER | 原 index、source row/column region、唯一 output region、驻留区 | 批量连续搬运或缓存重复读取；保证原输出顺序、全局宽索引和局部 offset 单位，缓存失配有完整路径 |
| A-AGGREGATE-SCATTER | 重复 key、updates 集合、x 初值、局部 accumulator、合并 owner | 将同目标更新归并，明确核间 collision、数值顺序和初始化依赖；所有更新恰一次、x 恰一次、未更新行保留 |
| A-BATCH-SCATTER-LOAD | 原有索引次序/匹配 run、连续 update 区、暂存区和 accumulator | 只合并搬运时保留原算术/补偿次序；给出 run/tail/容量与调用成本；向量筛选/压缩属于独立可选机制，分别预算位置生成、转换、mask、同步 |
| A-REPARTITION-OWNERS | 输出行/列区间到 owner 的映射、各 owner 更新工作和 index 副本 | 唯一所有权、覆盖/无交叠、最长链与总扫描量；单热行不会因仅换 owner 变短，切列仍须保持每元素更新顺序；附加分桶/partial/合并计全 |
| A-MERGE-SORTED-RUNS | value/index 成对区域、valid/stride/consumed、各级 owner | 由独立已排序 run 完整归并，按实际消费推进；尾路/padding 不输出，下一层读前当前层全完成 |
| A-TRUNCATE-TOPK | 每个 disjoint run 的 K 候选、真实长度、比较/tie 契约 | 仅 Top-K 用 min(K,valid) 截断；保留全局足够候选，最终 K 个原始不同 index；完整排序不适用 |
| A-PRIVATIZE-HISTOGRAM | 输入片、bin 算术、局部数组、零初始化、partial/merge | 每有效输入恰一 bin，越界忽略、max 进末 bin；避免每元素全局冲突，完整整数计数和全部空 bin 写出 |
| A-PREFIX-COMPACTION | 逻辑块序、broadcast mask、局部稳定结果/count、prefix/length | 按逻辑序前缀定位，不能用完成序 reserve；无效 tail 不进入 count，正确 INT64 length 与全部有效值 |

每项将 Action ID 连到当前源码、真实 dispatch 和编译执行观察。报告新增工作区、buffer 份数、同步及 fallback；只有设置宏或填 capability 名称不构成落实证据。

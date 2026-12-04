# P-ORDERED-INDEXED

来源与数学前提：[K-ORDERED-INDEXED](../../../../mental-model/knowledge/ordered-and-indexed.md)。先选择完整执行骨架，再绑定 [Action](../../actions/ordered-and-indexed.md)。每个方案列明减少的活动、新增活动、共同容量和可回退条件。

## P-SCAN-HIERARCHY

若独立行足以供给 workers，每 owner 连续扫描自己的行/行块并传递行内 carry。少行长轴时将 (row,chunk) 展平：阶段一每 chunk 局部 scan 并写最后有效值；阶段二按 row 对 chunk totals 做 exclusive scan；阶段三把 carry 加到对应全部有效输出。若 totals 本身太长，递归相同骨架。跨 kernel 同一 stream 顺序或已支持全员 barrier 建立全局阶段依赖，闲核也不能提前越过需要全员参与的 barrier。

预算显式输入/输出 ping-pong、临时区、padding、chunk totals/carries。只有 totals 可能需 O(rows*chunks) GM；是否另存局部结果由输出可就地加 carry 的合法性决定。树扫描的额外 Add 和多阶段流量可能抵消并行收益，保留短行路径；分支依据长度/工作量/资源，不能按 case id。

## P-GATHER-LOCALITY / P-SCATTER-AGGREGATE

Gather 将每个目标行或连续列块给唯一 owner，连续 DMA 源行。仅有重复消费时缓存该行或包住多行的局部源带；为 index 建局部映射但最终按原目标 i 输出。大跨度稀疏 index 时避免加载大量无用行。缓存命中计入当前 owner，不能以全局重复率代替。

Scatter 可按目标行/列块给唯一 owner，先装 x，再扫描/分桶找匹配 updates，累加后单写；避免 atomic 但 naive 每 owner 全扫 indices 会增工作。另一骨架按源块读一次，按目标键局部聚合，写独立 partial 或原子合并；额外排序/映射只有重复足够多才可能划算。所有路径单独完成 x 初始化、未更新行和核间冲突处理，考虑多列分块时 index 共享的成本。严格顺序契约选择保持输入次序的 owner 路径；宽容差也仍需完整数值验证。

候选按剩余成本分解：行状态/补偿驻留、owner 负载、update 批量搬运、index 选择/链表构建可独立变化。在已具备驻留/批处理时，连续匹配 run 的搬运合并可沿现有 scalar 索引扫描实现；向量过滤/压缩是另一机制，比较各自最小方案与组合的目标覆盖，不默认组合或最简单者优先。索引结构按 count、重复率、连续 run 和容量选型，局部 offsets/位置生成必须检查 dtype、字节单位和支持的转换。

owner 数需同时比较最长 owner 的更新链、每 owner 行数/UB、复制 index 的总扫描量和启动。重新分配可分散落在同 owner 的多条热行，却不能缩短单热行的有序依赖；列分片可能增加并行但复制索引工作，拆分更新链还可能违反补偿/顺序契约。全调用成本含未更新行、初值、索引初始化、mask/比较/压缩、搬运和所有合并。构建或预算失败只说明实现未完成，不能充当性能反证。来源及反例见 [P 决策知识](../../decision-knowledge.md#索引更新)。

## P-SORT-MERGE / P-TOPK-CANDIDATES

每行分连续 tile，形成降序 value/index run，先在同 owner 合并，再按需要跨 owner 合并。各级记录 `(base,stride,valid,consumed)`；读写 workspace 可 ping-pong，但不得覆盖尚有消费者的数据。不同合并组同轮独立，完成一轮后再对下一轮可见；无需在不等数量的组循环中插全局 barrier。跨阶段 buffer 重用只在该阶段全部队列/pipe 完成后。

Top-K 可将每 run/每父组合并结果截到 min(K,该组实际元素数)，最终只输出 K；全排序保留全部。局部候选的上界为 Σmin(K,tileValid)，不一定比 N 少；K 很小时选择性算法有机会更好，K 接近 N 时通常失去候选缩减优势。对很短的行保留直接排序，不能强制使用多核合并。UB 限制由 API 的实需 temporary 与所有显式物理区共同求解；proposal 步长和有效长度不可混用。

## P-PRIVATE-HISTOGRAM / P-STABLE-COMPACT

Histogram 按输入分片，每 owner 保持局部 bins，完成后一次提交 partial；最后按 bins 分工归并或在已清零目标上原子累加。局部状态不合容量时比较 bin 分批重复扫描与其他分区，保留所有 bins。完整成本含清零、局部构建、合并和最终输出；不要以输出只写一次来掩盖每 bin 重扫全部输入。

Compaction 将 row-major 序列分连续 chunks：局部稳定压缩/计数→按 chunk id exclusive scan→发布最终 INT64 length 并按偏移完成 values。工作区路径保留各 chunk 的独立上界区域；重读路径保存 counts 后重新压缩，二者只选一个已预算的骨架。块的执行顺序任意，输出位置由逻辑块序唯一决定。broadcast mask 可以复用 mask 信息，但数值来自每行当前输入。零个选中元素的块照常参与 prefix 及全局同步。

收益仍未知；用当前 full-call、全部输出、尾部、重复/热点和数值范围验证，不用参考材料的历史 tile、核数、阈值或最优值作为默认常量。

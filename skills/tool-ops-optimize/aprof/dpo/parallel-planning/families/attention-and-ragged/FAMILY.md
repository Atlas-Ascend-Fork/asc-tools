# P-ATTENTION-RAGGED

来源/数值前提见 [K-ATTENTION-RAGGED](../../../../mental-model/knowledge/attention-and-ragged.md)，实现见 [O-ATTENTION-RAGGED](../../../optimization/techniques/attention-and-ragged.md)。下列组织不是固定最快参数表。

## P-ATTENTION-RESIDENT

将独立 query tile 分给一个 owner，在其生命周期内遍历全部合法 KV 块，保持 `(seen,m,l,a)`。Q 可以跨 KV 复用；K/V 是否跨多 query 复用取决于布局、共同容量和并行供应。每块完整执行 score→mask/scale→exp/state→PV/update，最终只归一化并 cast 一次。全遮罩块跳过状态更新，全遮罩行仍写完整约定输出。

列出 UB 各物理 allocation、槽深度、对齐、转换/scratch；按 `state=4*Bq*(Dv+2)` 加入总和。不要把 sum、max 或 output accumulator 的逻辑值死亡当作整块 allocation 释放。超出容量时缩小 tile 或使用明确 GM 状态分块方案；不得省略状态读写来满足预算。FP32 PV 契约下不能直接采用会先缩窄 P 的示例。

## P-ATTENTION-PIPELINE

先对两个以上 KV 块列出每个 producer、consumer、槽和版本。保持每块数据依赖，只提前发出独立的下一块搬运或可并行阶段。预加载需要空槽，计算需要已就绪槽，复用需要最后消费者完成。将 fill、steady、drain 和全遮罩/尾块短路全部写入骨架；任何短路也必须平衡已发出的事件和槽状态。代价是额外物理槽、同步和可能更小的计算 tile。收益通过完整调用确认，阶段时长加和不能证明重叠。

## P-RAGGED-TILES

由各组实际返回的单核 M/N 划分求 Ti，再用全局 tile 前缀映射 group 和组内坐标；不同组保留自己的数据基址、完整 leading dimensions、K 和尾部。同一 worker 循环消费其分派 tile，库对象复用前完成上一个产品并按 API 重设形状/地址。输出区域互不覆盖，无需为调度改变增加归并；若沿 K 划分则另设完整的有序 partial 归并。

选择较均衡的粒度时比较 `max_core(sum tile_cost)`、总 work/core、元数据和设置开销。Ki 差异明显时不能只靠 tile 个数判断均衡。连续分组、循环分派、代价分桶各有缓存与尾部权衡，先使用现有代码可支持的最小组织。无证据不添加动态工作队列。

空组不消耗虚假 tile，但仍推进正确的输入/输出偏移。task id 和字节偏移检查溢出；外层组数、每组 shape 和运行时数组都保持原契约。GQA 合并与 Split-KV 只是有条件的候选，后者必须为每个 partial 保存独立 `(m,l,a)` 并完整合并。

将差异实例化为 [A-ATTENTION-RAGGED](../../actions/attention-and-ragged.md)，附上资源公式、fallback 条件和未知的验证方式。未知库内部峰值不是已观察到的超容，不能据此无条件关闭目标能力；也不能反向把未知当作合法保证。

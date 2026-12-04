# A-ATTENTION-RAGGED

来源与适用边界：[K-ATTENTION-RAGGED](../../../mental-model/knowledge/attention-and-ragged.md)。由 P 绑定当前对象，O 按 [实现技术](../../optimization/techniques/attention-and-ragged.md) 落地。

| Action | 必须绑定 | 前提、关系变更与完成判据 |
| --- | --- | --- |
| A-RETAIN-ATTENTION-STATE | query/task owner，m/l/a/seen 的区域与版本，原 GM 往返，所有物理 buffer | 原阶段归属可合并且共同容量合法；状态保留到最后 KV 消费，更新 l 与 a 使用相同 alpha；所有输出完成后才复用，资源不足分支仍执行完整语义 |
| A-ADVANCE-ATTENTION-STAGE | 具体 next-block producer、current-block consumer、独立槽、就绪与释放边 | 提前发出没有数据依赖的活动，等待移动到第一次消费；保留当前块顺序、数值和最终 drain。不得用不同 task 的空闲时间冒充同一依赖链重叠 |
| A-FLAT-RAGGED-WORK | 每组 shape/offset，实际 M/N tile，Ti 前缀，全局 id 到输出区域映射 | 用独立输出 tile 共享工作供应；每个有效区域恰一次、无跨组状态混用，完整 K 与 tail 保留。K 切分必须另列 partial/merge Action |
| A-PARTIAL-ATTENTION-MERGE | 每个分区的有效范围与独立 m/l/a，合并 owner、临时空间和调用完成点 | 分区之间不共享在线状态；按共同最大值同时重标定 sum 和 weighted output，跳过空部分，完整结果只最终归一化。所有阶段都计时 |

每项输出 Action ID→源码位置→真实实现→偏差/待验证项。显式列出新增 slot、padding、工作区及最后消费者。仅修改宏开关也必须核实实际分支、host dispatch、编译产物和全调用，不能把请求参数写作实际结果。

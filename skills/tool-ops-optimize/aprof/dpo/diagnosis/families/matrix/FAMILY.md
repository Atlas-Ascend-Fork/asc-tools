# D-MATRIX

改变 tiling 的机会先按 [两侧有效几何](../../../../mental-model/knowledge/evidence-boundaries.md#两侧有效几何先于差值预测) 核对原实现返回值；若未知，连同身份和验证需要交给 P，不能用源码请求替代已知基线。

先读 [K-MATRIX-PIPELINE](../../../../mental-model/knowledge/matrix-pipeline.md)。范围包括 GEMM、GEMV、K 归并和 epilogue；按当前执行结构诊断。

| 执行特征 | 可检验问题 | 竞争解释与范围 |
| --- | --- | --- |
| 每个输出 tile 独立重载相同 A/B 区域 | 复用缺失：按地址/区域计算重复 GM→L1 负载，完整 PMU 流量和实际指令支持/反驳 | L2 命中可能降低时间但不消除 MTE2 指令；padding、ND2NZ、不同 dtype 改变真实字节 |
| 有 ping/pong 但下一块 MTE2 在当前 MMAD 后才开始 | 发射顺序或复用依赖：匹配下一 K 的 A/B 地址和 L1/L0/MMAD 链 | 当前块内部交叠、单侧先发和聚合 busy 都不能证明双侧 lookahead |
| 输出 tile 少于核数，或最后 wave 很稀疏 | 并行度/负载不均：任务数、实际 block 工作和尾 tile 大小 | 过小 tile 增加 MTE/标量开销；不是所有空核都值得 Split-K |
| M/N 细长而 Cube 大量填充或输出很少 | GEMV 组织候选：有效矩阵运算与填充、连续维、向量输入复用 | AIV 的额外乘加/归约依赖也可能慢；不能只按 M=1 路由 |
| matmul 后单独 add/cast launch | 调用与中间物化；看实际完整 kernel roster、workspace、转换顺序 | 合并 launch 不自动删除 GM workspace；FP16 提前 cast 属数值边界 |

多组矩阵按组绑定核或每组从同一核分配尾块时，比较各核的 tile 数与实际 K 工作量；只看总 FLOPs 或组数会掩盖偏斜。R2-CATLASS-GROUPED 的轮转起始核是计数均衡候选，不能保证不同大小/不同 K 的负载相等。

D 交给 P 的事实包括实际布局、转置、输入/累加/输出 dtype、M/N/K 分区、各层物理 allocation、buffer last-use、当前完整输出链。不能仅从耗时接近参照推断目标能力恢复。当前来源仅支持方法；每个实例的机制、正确性及性能要分别取证。

3.3.0 反馈校准见 [K-EVIDENCE-BOUNDARIES](../../../../mental-model/knowledge/evidence-boundaries.md)：依据返回 tiling 和真实资源域落实计划；区分需本机验证的未知、已观察到的限制及实际禁用分支；PMU 与源调用不能直接等同。

# D-ORDERED-INDEXED

语义和来源：[K-ORDERED-INDEXED](../../../../mental-model/knowledge/ordered-and-indexed.md)。范围为行 scan、行 gather/scatter、sort/Top-K、histogram、保序压缩；不能因都含 index 就视为同一种执行问题。

| 当前 execution | 待检验问题 | 支持或反驳的证据、竞争解释 | 给 P 的对象和边界 |
| --- | --- | --- | --- |
| 长行单 owner 顺序标量 scan，少量行 | 依赖链和供给不足 | native 有效 worker、每行长度、向量/标量工作及整调用；行已足够多时跨核 carry 可能只添成本 | 行/块划分、局部前缀和块总和、允许的加法顺序 |
| gather 按元素取 GM，或重复加载同源行 | 访存粒度或可利用只读重复 | 实际 source 行集合、每 owner 复用次数、DMA 字节/指令与输出顺序；重复 index 也可能跨核已命中 L2 | index→源行→目标行映射、驻留跨度和物理 UB |
| scatter 每更新一次全局读改写或 atomic | 热点冲突与重复写流量 | 同目标频次分布、有效更新量、初始化阶段和原子/写路径；吞吐差也可能来自源数据搬运 | 目标唯一 owner 或 partial 合并、数值允许重排范围 |
| sort 全行串行比较；Top-K 仍归并全部 N | 无必要全量工作或归并尾部瓶颈 | 各级实际有效项数、tile/API 调用、workspace 往返、最后合并耗时；小 K 与 K≈N 不能共用收益假设 | value-index 绑定、比较关系、各路实际长度和 stride |
| histogram 每元素全局更新 | bin 热点串行化 | 输入分布、局部状态、真实原子提交数和清零/归并成本；大 bins 稀疏时密集局部数组也可能昂贵 | 分箱算术、bin 计数类型、完整输出所有权 |
| 压缩逐元素写 GM，或每块独立输出长度 | 缺少批量压缩或有序全局定位 | mask 密度、块内产出数、长度发布和写偏移；atomic reserve 可高效但不保序 | 逻辑序列、广播 mask、局部产出、块计数与最终 length |

先核实实际生成的分支和编译产物。PMU 指令数不能直接按源码 API 调用数解释；元素数、字节、instruction、task、core、全调用是不同统计范围。未知的库内部资源或缺失计数并非已证实的平台失败，具体如何决策见 [K-EVIDENCE-BOUNDARIES](../../../../mental-model/knowledge/evidence-boundaries.md)。

失败判别：值不对且 index 对可能是数值/分箱；值对而 index 重复可能是 merge 长度/offset；计数对而顺序错通常是压缩块顺序；只在尾部错检查 padding 和实际长度。正确但慢仍需完整启动、初始化、归并、输出链解释，不能只看局部主核时间。

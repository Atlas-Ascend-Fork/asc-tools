# P-REGULAR-VECTOR：完整执行骨架

来源和预算规则：[K-VECTOR-RESOURCES](../../../../mental-model/knowledge/vector-resources.md)。这些方案来自材料与静态推导，选择后仍需当前任务正确性、机制和性能验证。

## P-VECTOR-PARTITION：独立连续域

将 N 个独立输出映射为连续、互不重叠的核区间，再在核内切 UB tile。给定可用核数 P、候选粒度 g（元素），可取 `B=min(P,ceil(N/g))`，按搬运对齐单位 a 计算 `L=align_up(ceil(N/B),a)`；核 k 处理 `[kL,min((k+1)L,N))`，空区间直接返回。N=0 先按契约处理，避免除零。a 来自 dtype 与操作限制，不是固定的历史元素数。

先按所有输入、输出、精度副本和双缓冲份数求可用 tile，再比较核级工作量与 tile 数。启动、尾部和小规模成本决定何时减少核数；4KB、8KB 等材料经验只提供假设起点。保持 host tiling 与 kernel 对 blockDim、tile、tail 的一致解释。

## P-VECTOR-MOVEMENT：搬运几何与布局

用地址函数重建 `(块数,有效字节,源间隔,目的间隔,UB行距)`。连续行/列可批量 DMA；transpose 优先尝试 tile 搬入、片上重排、批量写回，计算输入 tile + 输出 tile + scratch 的容量。选择的转换 API 必须支持实际 dtype、排列和内层尺寸。若只改变读写次序即可连续化，则比较它与额外格式转换的完整成本。尾行/尾列采用合法的有效长度和对齐 staging；保留通用 fallback。

## P-VECTOR-BROADCAST：地址简化与消费时展开

从输出坐标建立输入地址：输入 singleton 轴坐标取 0，其余保持对应坐标。合并相邻维必须同时保持所有输入的连续性与相同广播模式。标量输入优先考虑对应 TensorScalar 运算；重复行向量可驻留后分 tile 消费。单消费者时比较按需 UB 展开和整张量 GM 物化：后者新增中间写+读及可能的额外 launch。多消费者或参数过大时重新评估，不能无条件删除物化。

## P-VECTOR-LIFETIME / PIPELINE：复用和交叠共同预算

顺序算术链中，用旧值的最后消费者决定可覆盖区域；需要保留的原输入单列。输出区与 DMA 输入区的复用还要等待异步使用完成。缩减中间区后可增 tile 或增加轮转槽，但必须重新核算两者组合。两槽流水：预装首 tile；当前计算/写出时准备下一 tile；槽再次分配前等前一次读取完成；尾部排空。单循环 queue 轮转和显式预取都是实现候选，实际交叠需由绑定对象的时序确认。不能把对未来 tile 的预取提升到会覆盖当前输入的位置。

## P-VECTOR-REDUCE：先利用输出并行，再评估分 R

以 O、R、stride 定义归约。连续末轴可先 vector reduce 每 tile，保留 partial，再以合法顺序合并；非末轴可沿连续输出维批量向量累积，避免逐元素 GM 操作。计入 fp32 累加、scratch、有效 mask 和最后输出转换。

若 O 小、R 大且单核路径不足，再比较 G 个 R 分区：独立计算不相交 partial，写 workspace，建立全局完成边，合并产生唯一输出。workspace 至少容纳 G×O 个累加状态（按实际行距/对齐），完整成本包括 workspace 双向搬运、初始化、同步或第二次 launch。一个 partial 或小 R 时通常无分区意义；不能把「R 很大」当作跨核必然更快。确定性要求决定固定合并顺序，原子加只有契约明确允许时才用。

每个方案按 [Action](../../actions/vector-transforms.md) 绑定当前源码对象，并列出 `[前提,新增成本,反例,待测量]`。不使用 case ID 或历史最优参数进行分派。

## P-COMPLETE-MOVEMENT-COST

H、W、J、B 与映射联合选择，不预设启动所有核，也不把描述符最少作为目标。至少对照当前 execution：每 owner 有效字节/UB 工作、源码 DMA 调用、索引/VA/queue 准备、完整和尾 tile、物理预留及最后输出路径。整行粗矩形合法时仍需检查工作供应；更细矩形能增加独立 owner 时仍需计入 setup 和碎片成本。使用 [K-VECTOR-COMPLETE-COST](../../../../mental-model/knowledge/vector-complete-cost.md) 的条件模型与反例，不凭源码计数推定延迟。

为主要干预写可证伪预测，并说明哪个观测能区分描述符摊销与独立工作减少；组合改动只解释组合。owner 数相同也可能负载不同，job 数均衡不保证 padded/tail 工作均衡。纯 copy 清零按实际消费者读集决定；原生转置微块的完整读集和不足微块的边缘路径必须显式规划。跨 tile 流水同时预算首装、稳态和排空；小数据可能没有稳态。

按 [A-VECTOR](../../actions/vector-transforms.md) 绑定输出唯一所有权、两端地址、各类尾部与资源。通用矩形/原生转置示例可供 O 实施，但 API 演示不替代完整方案；未知的细分交叉点和慢 owner 留给当前任务验证。归约原生路径与额外补偿层仍按数值义务比较，不从布局结论外推。

# A-VECTOR：规则向量任务的关系变换

来源：[共同条件](../../../mental-model/knowledge/vector-resources.md)；方案：[P-REGULAR-VECTOR](../families/regular-vector/FAMILY.md)。P 将下列模板实例化为稳定 Action ID；O 返回对应源码和偏差。

| 模板 | 必须绑定的对象与前后变化 | 合法条件和完成判据 |
|---|---|---|
| A-PARTITION | 输出区域、核区间函数、host blockDim：固定/失衡划分→按输入规模的完整分片 | 每个输出恰有一个所有者，无交叠/遗漏；零长度、尾核、整数溢出有守卫 |
| A-BULK-MOVE | GM/UB区域、地址函数、DMA块几何：细粒度事务→合法批量事务 | 相同有效元素顺序；两端间隔单位正确；无越界、不把 padding 当数据；检查真实调用数 |
| A-ELIDE-MATERIALIZE | 内部广播值版本及全部消费者：全尺寸GM临时→消费者局部地址/展开 | 临时不是必需输出，所有消费者可访问原参数；新增片上展开与驻留已预算；完整调用无遗漏 |
| A-SIMPLIFY-INDEX | 热循环、输入广播模式、连续轴：逐元素除模→外层一次计算+内层递增 | 任意合法 shape/stride 地址等价；不能将具体测试值当编译期常量 |
| A-REUSE-REGION | 原值/新值、最后消费、分配区：多个独立中间区→同物理区分时使用 | API alias 合法、旧值全部消费者已完成、向量顺序与事件边完整；核验编译操作数实际区域 |
| A-OVERLAP-TILES | 当前/下一 tile、轮转槽、就绪/释放事件：强制排空→允许独立搬运和算术交叠 | 两槽真实分配、生产就绪和复用依赖保持，资源未超额；机制观察必须是有效工作交叠 |
| A-VECTOR-REDUCE | 归约输入区域、partial、mask、累加dtype：标量链→向量分块归约 | 完整元素和尾部覆盖、数值契约保持；scratch大小和可复用源已核实 |
| A-PARTITION-REDUCE | 输出所有权、R分区、workspace版本和合并核：单核R→partial+有序合并 | 无跨核未同步读；workspace容量/初始化完整；完整计时包含合并及全部kernel |

实例还要保存：关联 D 问题、当前源码位置、目标 execution、总预留字节、预期机制变化、可反驳条件。API 支持或 alias 条件未知时明确标待核验；O 无法满足则报告偏差，不把静默变更当作忠实实现。

## Action 的完整代价与读集义务

A-BULK-MOVE/A-PARTITION 必须联合绑定 H、W、J、B 及各 owner 全部有效区域，不要求 B 等于硬件核数；报告完整调用的描述符数与每核准备量。A-SIMPLIFY-INDEX 包括索引表首次生成和 GM 参数访问，不能只消除 payload 内层除模却新增更大表的标量初始化。欲删除清零时在 Action 中给出 producer 写集覆盖每个 consumer 读集的证明，并保留异步最后消费者完成边；反例是归约/Gather 读取 padding。A-VECTOR-REDUCE 记录原生与自建数值路径各自满足的契约和当前实际架构分支。详见 [K-VECTOR-COMPLETE-COST](../../../mental-model/knowledge/vector-complete-cost.md)。

A-BULK-MOVE 与 A-PARTITION 的联合实例还须绑定各 owner 的 full/tail 类型与工作量、setup 发生位置、宏 tile 与 API 微块关系、最后输出完成点。减少描述符却减少独立任务是可审查的代价，不是自动批准或否决条件；O 应按两端地址函数实现并返回 source/native 计数范围。可调整代码见 [布局示例](../../../references/vector-layout-examples.md)。

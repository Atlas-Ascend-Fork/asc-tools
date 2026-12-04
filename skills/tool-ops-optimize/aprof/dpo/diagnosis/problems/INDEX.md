# 性能问题分类

分类按限制执行的机制组织，允许同一问题跨类引用，不构成互斥标签或从指标到答案的查表。

- `parallelism/problem.md`：任务供应、负载和实际服务范围。
- `data-movement/problem.md`：逻辑与物理流量、重复物化、共享传输服务。
- `compute/problem.md`：实际计算工作、能力与精度路径。
- `dependencies/problem.md`：数据就绪、同步、资源复用与有效重叠。
- `invocation-overhead/problem.md`：启动、准备、协调和完整完成路径。

各条目先提出机制假设，再用当前任务的证据检验。诊断时必须补上当前 execution 中的对象、关系和观测范围，不能只输出分类名称。

[family 诊断知识](../families/INDEX.md) 将常见执行结构连接到这些问题：一个 family 可以涉及多个问题，一个问题也可以出现在多个 family。通用机制在本目录只维护一份；family 条目补充触发结构、特殊条件和观测定位，不复制通用正文。不存在适用经验时记录缺口，继续使用 mental model 基本关系分析。

逐元素、广播、布局和归约的问题实例优先读取 [D-REGULAR-VECTOR](../families/regular-vector/FAMILY.md)。

---
type: "Concept"
title: "有效搬运粒度、初始化和一次性准备"
description: "owner 数、事务粒度、初始化读集与每核准备共同构成完整调用成本，更多核或更少逻辑字节都不是独立收益保证，须按逐 owner 账本判断。"
tags: [task.optimization, topic.data_movement, topic.alignment, topic.tiling]
status: "stable"
sources:
  - resource: https://github.com/Ascend/msprof/blob/master/docs/en/user_guide/profile_data_file_references.md
    role: primary
  - resource: https://github.com/Ascend/msopprof/blob/master/docs/en/user_guide/msopprof_user_guide.md
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-VECTOR-COMPLETE-COST：有效搬运粒度、初始化和一次性准备

适用 CANN 9.0.0、dav-2201 的布局搬运与向量归约。该条补充 K-VECTOR-RESOURCES、P-VECTOR-MOVEMENT 和 A-BULK-MOVE；已观察事实、条件推导与待验证性能严格分开；正文不包含某题最优 tile、参考源码或 case 分派。

## K-GRANULARITY-OWNERS：联合选择几何与独立工作供应

完整调用包含启动/调度、owner 准备、有效与填充工作、同步、尾部及输出完成。粗矩形减少描述符，但会减少独立任务；细矩形增加工作供应，但可能重复准备和拆碎传输。两者均不是默认赢家。B 等于硬件核数不是目标，B 较小也不是成本低的证据。算子已使用原生重排，仅证明实现路径改变，不能据此判定剩余限制已转成带宽。

对 R×C 区域，联合考虑行批量 H、连续宽度 W、J=ceil(R/H)×ceil(C/W)、owner 数 B 及映射。B 可在允许的核预算与 J 之内选择；保留连续域和 block-cyclic 等组织，检查实际输出唯一所有权。UB 能容纳完整行时，应把“整行批量”列为合法对照，同时检查其 J 是否足以提供独立工作；不能因它合法而拒绝更细任务，也不能仅为占满核而拆碎。宏 tile、API 微块及 DMA descriptor 是三个粒度，不必一一对应。

对每个 owner k 建以下账本，再看 max 与分布，不能只看总数：

| 账本量 | 定义与用途 | 容易误读之处 |
|---|---|---|
| E_k、G_k | 有效输入/输出字节、必需及额外 GM 读写 | 地址跨度不是实际物理流量，UB padding 也不一定来自 GM |
| U_k、V_k | 对齐后的 UB 行工作、重排/向量实际覆盖范围 | 缩小有效尾部不保证固定微块指令做更少工作 |
| D_k、S_k | 源码 DMA 调用/块几何；每 owner queue/索引/VA/参数准备 | 调用数不等于硬件指令数；ΣS_k 不能当成完整调用延迟 |
| F_k、T_k | 完整 tile 与各类尾 tile 的数量、各自路径 | 相同 job 数不等于相同字节，更不等于相同时长 |
| A_k、C_k | 实际开始、最后必要输出完成时刻（若可观测） | owner/block 与物理 core 标识须对应；开始偏差和工作量差异分开 |

以共同起点定义完成时间，完整调用是“前置路径 + 最晚必要输出完成 + 后置路径”；带 workspace、第二 kernel 或转换时继续沿整个依赖图求完成路径。没有时间证据时可列出条件模型 max_k(start_k + setup_k + payload_path_k + drain_k)，但 start/setup/重叠和共享服务都未知时不填伪精确系数。独立串行 tile 的相加模型不适用于真实流水；各 owner 也会争用共享传输资源，因此总字节不变、更多 owner、较少描述符都不能单独预测时间。

可检验的对照应尽量隔离问题：同几何改变 owner 分配检验工作供应；相近有效覆盖下改变连续宽度/行批量检验事务和准备摊销；分别列出 full/tail 路径检验谁决定最后完成。预算只允许组合改动时，记录组合预测，不能把最终收益分配给未单独验证的因素。准备占主导且各 owner 都很短时，更多 owner 可能无益；只有少数长 owner、独立区域充足且共享带宽未饱和时，适度细分可能有益；尾块慢而总量小不排除尾部决定完成。

host 选择只能依据 shape/stride/dtype/resource 和实际契约。容量是上限，不是最优 tile。大地址保持足够位宽，缩窄前核验范围；确实不变的索引和参数可以外提。完整实现与通用 CPU 账本见 [矩形及原生转置示例](../../references/vector-layout-examples.md)。该联合模型是依赖关系推导，不是已校准的延迟预测器。

## K-DEFINED-READ-SET：初始化由消费者读集决定

给每个 UB 值列出 producer 写集、后续消费者读集、首次消费时刻及最后完成点。纯 copy 的每个有效输出字节若均由本轮 DMA 定义，输出仅回写有效 blockLen，且任何算术/重排/归约都不读取 padding，则全 tile 清零不改变可观察结果，可列为删除候选；对应只服务清零的向量依赖边也需重新推导。该规则来自有效范围与依赖分析，不是本次已测得的独立加速结论。

反例：归约 count 包含对齐尾部、Gather 访问填充位置、需要零扩展的格式转换或输出包含 padding。此时必须定义被读取的区域，可局部填恒等元，不能依赖 isPad=false 的未指定值。无论是否清零，输入 DMA 完成后才可读，输出 DMA 最后读取完成后才可覆盖同一区域。删除 Duplicate 不能顺手删掉仍必要的 MTE2→MTE3、MTE3→下一 MTE2 等跨管线完成边。SDK 支持与事件方向须绑定当前架构。

## K-SETUP-AMORTIZATION：把局部索引准备计入完整调用

以索引表辅助 Gather 等变换时，一次 kernel 调用内每个 owner 都可能重建表。若每 owner 只有很少 payload tile，O(table_elements) 的准备成本可能抵消向量搬运收益；“核内只初始化一次”不等于开销很小。需要以当前完整调用测量检验，不能仅凭源码推定准备时间占比。

将布局写成字节偏移的解析式，比较计算索引、保存索引与使用专用布局 API 的完整成本。索引必须在消费前定义，完整映射在范围内，索引存储要保留到最后消费者。临时借用 payload 缓冲时，准备必须在首次载入 payload 前结束；不规则布局需单独推导。

Gather 的局部偏移按 API 要求使用字节单位；排列操作保持 payload 的原位型。大整数地址不能用浮点近似。host C++ 合法不代表 device 标量路径合法，所用转换和指令必须通过目标编译器验证，不能以静态模拟代替原生构建。

## K-REDUCE-MINIMAL-SUFFICIENT：数值义务与执行代价一起设计

连续轴优先核对当前架构的原生 counted ReduceSum 与实际数值契约，再决定是否需要多段补偿、双状态或自建树。补偿算法多次向量调用、标量交接及临时区均计入完整成本；更多数学操作并不自动换来任务所需的额外正确性。原生向量方案只有在原完整抵消/大动态范围/尾部等用例通过后才可取代原路径，不能根据普通随机数据推定所有数值输入安全。要求严格顺序、现有失败或不满足误差契约时保留必要补偿与确定性合并。

当前安装 SDK 的四参数 ReduceSum(dst,src,sharedTmpBuffer,count) 在 __NPU_ARCH__==2201 分支调用 counted ReduceSumImpl，不使用传入 scratch；该实现用 count mask、vcadd、get_acc_val 及内部 V/S 交接。其它架构分支可能使用 scratch 或多步归并，不能从同名 API 推断相同代价/存储。unused scratch 的 InitBuffer 仍是显式预留，除非源码真的移除；不能因实现未使用就从物理预算中扣掉。

## 判别与迁移边界

正确性、实现忠实度、机制证据与完整性能分开记录。数值通过而目标性能失败时，结论是当前组合未达标；不能改称 API 不可用。保护项质量未解决时，保留未知，不声明它已通过或已退化。遵守已有配对采集、冻结窗口和补测预算，不因接近阈值追加选择性重跑。

机制采集绑定当前源码 hash、编译对象 hash、真实 tiling、blockDim、实际运行 copy 与工具版本。先请求目标工具能提供的证据，再选模式：

- native 任务时间与 per-core PMU 可支持实际活动差异，但总量字段不能重建时间顺序。aicore_time 的等时/同时调度假设及 total_cycles 的跨 block 累计含义，不是“最慢 owner 实测耗时”。保留字段原名、单位和聚合范围。
- 当前官方 msopprof 文档中 TimelineDetail 混合上板数据与仿真指令图；InstrTimeline 的原生指令时序另有产品限制。不能把模拟 core 图当成 dav_c220 的 native 时间线，也不能从新版 master 文档推定安装的 26.0.0 支持某功能。
- 若确有本机 per-owner 时间数据，把最晚完成者映射回其 job/尾块、地址、初始化与最后 DMA，而不是只报告平均核时间。若仅有 core 聚合或抽样，明确未覆盖的 owner；若需额外时间戳，先核验目标 API、局部排空和时间基准，并将插桩运行与独立性能运行分开。没有此能力时，慢 owner 归因仍未知；可用源账本与受控整体对照提出条件解释，不能补造时间线。

采集开始前声明设备/编译资源独占窗口，确保 profiler replay、oracle replay、编译和独立性能测量不重叠，并保存实际起止与冲突记录。污染样本不能用来解释 kernel 机制；导出/分析若占用相同资源，也遵守对应锁。模拟和插桩只辅助解释，最终收益仍由未插桩的完整调用比较判断。

未知包括最优几何、最佳 owner 数、真实共享服务压力、tail 是否决定结束、setup 在全调用的比例及组合 overlap 收益。新知识只有经独立生成、完整正确性、机制和既定性能验收才算能力已证明；示例编译通过不等于任务验收通过。

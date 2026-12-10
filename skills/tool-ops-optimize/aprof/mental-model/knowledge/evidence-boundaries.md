---
type: "Concept"
title: "证据边界与两侧有效几何"
description: "请求的 tiling 值不等于返回的有效值，比较候选与原实现前须分别绑定两侧源码、编译对象与运行取值；逻辑 payload、物理分配预留与实际地址跨度是不同量，不能互相替代。"
tags: [task.optimization, topic.performance.analysis, topic.memory]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-EVIDENCE-BOUNDARIES

本条保留继承知识中的条件判断规则。历史实验身份与结果关联由控制侧保管；下述规则不证明当前候选已通过，必须绑定当前源码、编译对象与实际观测。

## K-ACTUAL-TILING

库 tiling 请求是约束/偏好，返回值才决定真正的 base、single-core partition、step、depth 和 buffer 数。除非算法正确性确实依赖特定值，不能要求返回值与请求值逐字段相等才启用优化。应按返回结果验证输出覆盖、布局对齐、K 覆盖与分层容量，再据此重算 task 数和 workspace。无效返回/不支持布局需要合法 fallback；但“某个字段不同”不等于不可实现。

### 两侧有效几何先于差值预测

当候选收益来自改变 tile、K stage、step/depth 或 worker 数时，先把**原实现与候选**放在同一比较中。对每侧分别写清：源码请求值；同任务、同平台/SDK、同配置下返回的有效值；数值来自哪份源码/编译对象/运行 metadata；仍未知的字段。形式可以是短表或文字，不要求额外共享 schema。仅验证候选返回了期望值，不能说明它相对原实现发生了变化。

优先检查已提供的原实现 qualification/build/verification 中的 native metadata；元数据有身份和覆盖不足时保留未知。若该未知决定方案选择，可在原有探针预算内请求一次针对性的配置/metadata 检查；没有必要重新验证所有已知 API。SDK host probe 只支持它实际复现的配置，不能替代最终 device 分支与输出检查。旧源码 metadata、不同 transpose/dtype 或不同配置的返回值不能挪用。

对已确认采用 CANN Norm 非 BasicK 迭代的路径，可由 `ceil(singleShape / returned baseK)` 推导逻辑 K 轮数；要比较两侧各自的 `singleShape` 和 `baseK`。这不是 DMA 指令数、并行度或加速比。BasicK、其它 scheduler 或不同 K 分区必须另查其实际循环。保持 baseK 不变但改变 singleShape/分区时，也不能据单个字段断言没有执行变化。

反例：两次不同 SetFixSplit 请求经 tiler 返回同一个有效 baseK，且每个 worker 的 K 范围也相同；此时“只因请求增大便减少 K 轮数”的机制前提被反驳。两侧某字段相等只反驳依赖该字段差值的解释，不证明全部 tiling、生成指令或运行时间相等。反之，返回值确实不同也只支持几何变化，正确性、资源、完整完成成本及性能仍要验证。

若原实现有效值未知，D 交接保留这个未知；P 不把它改写成已知低效基线。可以提出明确依赖两侧有效值的条件假设，或依据其它已有事实选择方案，但不能先用源码请求算出确定的工作量节省。Action/O 保留比较依据，最终检查候选实际走到的分支；发现关键差值不存在时，按原预算修正解释/方案或保留失败，而不是追加无界搜索。

来源与边界：Huawei CANN 9.0.0 `include/tiling/matmul/matmul_tiling_base.h` 的 SetFixSplit/GetTiling 声明、`matmul_tilingdata.h` 的 TCubeTiling 字段，以及 `impl/adv_api/detail/matmul/scheduler/iterator/k_loop/k_loop_norm.h` 的 SetSingleShape。上述轮数关系是对指定非 BasicK Norm 分支的源码推导；两侧对照方法来自当前环境对“请求变化但实际 stage 不变”的反例。它不提供通用最优 tile，也不证明文档修订能改善优化结果。

native metadata 显示 fallback 只能证明最终分支未启用，不能推定此前哪一个未记录的 guard 失败。若能力目标依赖新分支，必须在实际执行中观察该分支产生有用输出，不能用包含未调用代码的源码作为完成证据。

## K-KNOWLEDGE-STATUS

有来源、适用于当前平台/任务、无已知反证的知识默认可直接实施，不每轮重新核验全部来源。not_measured 仅指性能收益未测；它不推翻 API 可用性、实现路径或已知语义。未在当前机器重复验证也不自动成为 blocker。O 先引用已有知识；关键知识缺口、具体适用性冲突或 runtime memory 的相关反证才触发针对性查询/最小探针。

普通实现不确定性进入实际构建、正确性和性能反馈；真实语义要求和正式验收不省略。知识出错时把具体事实、适用范围与反证写入 runtime memory，不通过每轮重证整套知识防错。

## K-UNKNOWN-IS-OBLIGATION

P/O 的未知分成：缺少具体合法性前提、缺少静态容量信息、需要本机验证的行为、尚未测量的性能。将每项绑定到验证方和失败时路径；控制器承担的构建/执行检查不应被偷偷转换为所有输入永久禁用。另一方面，未知也不代表安全或正确：只能在声明约束、保留必要验证义务的候选中推进，未解决的关键条件不能报 passed。已观察到失败与尚无证据是不同状态。

## K-STORAGE-MEASURES

逻辑 payload、显式 allocation 预留、ping-pong bank spacing、实际访问地址跨度与库/编译器私有峰值不是一个数。对每个独立存储域记各 live slot 的 [start,end)、对齐、份数与最后消费者；计算 payload 和跨度时明确单位及假设。L0A/L0B/L0C/L1/UB 不可相互抵扣。看到交替地址可证明槽间关系，不能推出全部私有预留。没有 decoded ISA 或分配证据时保留私有峰值未知；host guard 的最小容量也不是编译后峰值。

## K-COUNTER-UNITS

source API 调用、DMA 指令、请求有效字节、含对齐的物理流量、每 core/每 task/全调用计数分别记账。编译器/运行时可生成额外指令，一个 DataCopy 也不保证恰好一个 PMU 计数。先确认报告单位、执行域、有效行、所有 code copy 和参与 worker，再将机制预测映射到计数；不用不匹配的单位硬凑相等。

例如要证明消除了重复读取，应把当前 owner 的全部读取/必需输入/输出与 per-owner 流量对应，并检验是否低于无复用所需下界。计数差异的具体指令来源未解析时明确未知，不能编造。解码工具返回成功但内容为不可用不能称为 ISA 审查通过。模拟指令轨迹可证先后依赖和地址关系，不能直接当作原生时间占比。

应用路径：D 区分竞争解释和观察范围；P 以实际可实现关系及资源域预算；Action 绑定请求到实际输出的检查；O 保留具体校验/fallback 并报告未知；验收绑定当前源码、编译产物和完整调用，不移用历史成功。

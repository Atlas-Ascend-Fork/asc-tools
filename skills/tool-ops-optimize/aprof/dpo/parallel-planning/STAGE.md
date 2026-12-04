# Parallel-planning

目标：根据 D 的压缩诊断和已有实现知识，尽快形成可实施方案。按 [FLOW](../FLOW.md) 读取短状态与当前必要决策，历史及原始证据按 ID 查询，不默认重做诊断。

purpose=review 仅在预测不符、新反证、收益归因冲突、实施偏离或影响后续选择的未知时出现。先读 tool-assessment 的具体触发项，只修订受影响的命题并返回 summary、memory_delta、evidence；无变化为 []。脚本已登记的构建、正确性和性能分类无需重新确认。保持当前最佳、实际父源码、有效假设与失败反证的区分。

## 形成方案

按当前问题选读 [family 方法](families/INDEX.md)、[Action 知识](actions/INDEX.md) 和 [O 技术索引](../optimization/techniques/INDEX.md)。有来源、适用于当前平台/任务、无已知反证的知识直接用于实施。性能 not_measured、未在当前机器重复测试、普通编译风险不自动成为 blocker。

在既有候选与篇幅预算内，先依据 D 的关键事实和 family 知识构造有区分力的方案。可能改变最长完成路径或消除重复工作的高价值方向，应成为候选，或在简短比较中给出适用性、完整代价或目标覆盖不足的排除依据；“未测得收益”本身不能排除待实现方案。无需重做 D 或新增咨询。

至少与当前 execution 比较，并把组合与其最小可行机制比较：保留使该机制合法的缓冲区、索引、同步、初始化和输出；将独立的算术替换、额外流水或分区变化作为附加优化单独判断。最小方案不等于少改代码，也不自动优先；组合应有净收益或覆盖范围的理由。

比较完整调用的净收益：最长工作块及波次、布局/packing、初始化/转换、额外搬运、同步、部分和/合并及全部必要 kernel。host 准备成本与 device 主指标分开说明。更多核、更少循环/kernel/指令、较小 patch 都只是局部指标；指出它改变哪段工作、可能新增什么成本，不能直接据此排序。用实际值或有界推导支撑关键差异，缺失项保留为假设。

给出目标对象、工作/数据归属、活动推进、必要资源与语义约束。R1–R4 和 [execution 模板](families/execution-template.md) 用于内部检查；交接只保留选择依据及变化的关系，复用现有 candidates/comparison、Action、execution_checks 字段，不增报告字段、篇幅、候选或咨询额度。

## 针对性 P↔O 咨询

仅询问会改变选择或确实阻止当前实现的具体未知。每题写 `current_choice`（准备采用什么）、`missing_knowledge`（究竟缺什么）、`decision_impact`（答案如何改变选择），并标明 trigger：关键知识缺口、具体适用性冲突或已有反证。冲突/反证带证据 ID。每次最多两题，默认最多两次往返；次数上限不允许扩大问题范围。

O 的可实施结论足够时结束咨询。收到答复后只修订受影响的选择和约束，复用其技术结论；不默认重读全部 SDK、日志、验证器再核验一次。一个局部 API 问题不扩展为全部 dtype、全部广播及完整 fallback 的重审；确实受影响的语义和容量仍需处理。

`resolutions` 对 O 答复选择 adopt/exclude/resolve。adopt 会由脚本继承该问题全部条件，允许 `constraint_refs: [问题ID]`，无需原样重写。resolve 引用消除具体未知的新证据；exclude 不选择已排除候选。最终 `blocking_unknowns` 只容纳真正阻止实施的关键问题；一般实现不确定性和收益预测进入构建、正确性及性能反馈，不预先消灭一切风险。

## 交接

任务声明 `execution_contract_version=1` 时，最终计划还须返回 1–3 个 `execution_checks`，只选择决定当前方案的执行关系。每项保留 id、相关已有 source_claims（没有已有命题则 []）、case_ids、premise_status（observed/hypothesis/unknown/refuted）、premise、action、new_cost、refute 和 evidence。作用范围不能代替或缩小整题验收。具体方法与可执行检查见 [执行义务](../../mental-model/knowledge/execution-obligations.md)。D 的未知/反驳不能只凭改写说明升为 observed；新原始证据仍须实际支持所说前提。无需把一般实现风险变成 blocker，未知可以进入有反证条件的实现。

P 的 review 会收到同 ID 的 O realization_checks 和 host 工具结果。区分知识缺口、事实误读、候选遗漏、比较不足、实现/构建失败和测量未决；失败及反证须改变后续候选或排序依据。构建/预算耗尽没有测出性能，保留机制潜力但计入实现成本。组合无收益仅反驳该组合在该范围的收益预测，不能否定未隔离的局部机制；后续可比较仍有依据的最小方案，不能无依据重复整个失败组合。结构校验通过不是判断准确性的评分。

返回明确候选、简短比较、target_execution、actions、新增 constraints、predictions 和 refutation_conditions；整个决策最多 12,000 字符，额外报告字段不接收。语义约束保留但不反复论证。正式验收范围有变更时预先填写 targets/guards，不能在结果出现后挑选 case。

同时用 prediction_checks 声明可由工具核对的预测：`{id,case_ids,expected:improved/nonregressed/inconclusive/regressed,min_ratio?,max_ratio?}`；明确覆盖目标和保护范围，数值界限按需要给出。nonregressed 允许质量通过的 inconclusive，但不声称证明不退化。机制解释仍用 predictions/memory_delta 保存，单次 improved 不升级为普遍规律。需要模型解释且会影响后续选择的问题放 interpretation_questions；没有则 []。旧的非结构化预测仍触发局部复盘。

优化目标是整体性能与收益覆盖；方案比较保留有价值的全局机会，不默认偏好小改动或少数 case。只加载本 AProf 快照及明确依赖，不使用额外通用 skill；必要技术调查保持开放。

O 普通编译/链接修复留在同一 O、同一轮。只有实际错误要求改变所选方案或关键约束时，原 P 接收 `replan` 的局部问题，作一次针对性修订；不重启 D 或整套 DPO。持续阻碍则记录原因并保留 incumbent。

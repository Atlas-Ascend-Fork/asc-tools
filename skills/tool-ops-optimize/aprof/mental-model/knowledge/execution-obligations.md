---
type: "Concept"
title: "让关键条件成为可核验的执行变化"
description: "把方案的关键前提转写成可核验的执行义务：当前前提与证据、作用范围、改变的活动与依赖、新增代价、可推翻的观测，未知前提只能作为待检验假设进入实现。"
tags: [task.optimization, topic.performance.analysis, topic.tiling]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-EXECUTION-OBLIGATIONS：让关键条件成为可核验的执行变化

适用：多个局部合理优化之间的条件、资源与整体代价判断。按当前任务的执行条件和实测证据选择参数。

一次方案只挑一至三个决定选择的执行关系，保持 ID：**当前前提及证据 → 作用范围 → 改变的活动/数据/依赖 → 新增代价 → 可推翻的观测**。未知前提可以作为待检验假设进入实现，不能在交接中变成已观测事实；普通编译风险不自动阻止方案。O 对同一 ID 记录真实代码位置、实现/部分实现/未实现，区分源码动作存在与编译后配置已观测。完整收益是另一个判断，不能从其中任一项推出。

## 两侧实际值检查

随包 [execution_contract.py](../../scripts/execution_contract.py) 提供 actual_delta 和 reduction_stages。输入记录包含 kind、source_sha256、scope、units、values，以及 `{path,sha256}` 的 producer。kind 接受 compiled_prepared、measured_execution 或 source_count；requested 值或缺一侧返回 unknown。两侧必须对应源码、单位及范围，原件 hash 必须一致。source_count 仍是源码模型，不是 PMU。函数验证绑定与算术，不替调用者认证任意文件的真实性。

例如逻辑 K=2048，父和候选实际 baseK 都为 512，则两侧阶段数都是 4，“候选减少阶段数”被这些值反驳。父请求 64 不能替换其实际 512，虚构 32→4 的变化。这只反驳阶段数前提，不证明候选所有变化都无效。实际 geometry 还包括 tile、尾部、buffer 份数和 merge；一个请求可能改变其他返回字段。

数据通常来自编译模块 prepare/metadata 或有身份的 native 输出。打印的硬件容量与实际 launch/tiling，须依据产生字段的源码区分。已有有效事实不需要每次重新硬件探测；只对决定性缺口作具体读回。完整构建和独立验证仍由相应工具完成。

## 条件批处理的工作范围

activated_footprint(support_rows,key_group,query_group) 计算一个明确规则：query 组内任一有效权重激活整个 key 组，该组 V 行被载入/转换一次。它分别输出有效权重数、激活组数和覆盖行数，并处理尾组。先核对实现 guard 的位置、组大小、query 共享和尾域是否符合规则；否则计数不能冒称候选实际工作。

有效权重数量不变时，扩大组可能增加载入/转换范围，跨 query 共享又可能减少重复转换。“更少 API 调用”和“更少非零”不能单独预测总成本。mask 判定位于 QK 或 V preparation 之后，无法省掉已执行活动；提前判定则新增分类、扫描和分派工作。核对源码活动顺序及真实路径，必要时锁定其余代码作最小控制。

## 结果与归因边界

源码未改动的 fallback 仍可能受编译布局或调用组织影响，保护测量不能省略。总方案退化反驳覆盖收益预测，但不能唯一反驳某个局部机制。修复失败候选的加速，也不自动是相对原始保留版本的净收益。保存原始、当前父和候选身份，直接比较所声称的基准。

full 的 task 在 execution_contract_version=1 时，用 P 的 execution_checks 和 O 的 realization_checks 保存这些关系；普通使用者可以自由使用知识与可选函数，无须采用阶段或字段。控制器检查字段、身份、代码位置和未知状态的无证据升级，不按文字长度评分，也不自动证明机制、同步正确或收益；后者仍需实际配置、执行计数、干预及完整测量。

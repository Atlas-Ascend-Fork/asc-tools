---
type: "Optimization"
title: "矩阵布局、分层事件与预取驻留"
description: "矩阵路径的布局与分形、L1/L0 分层事件、预取与驻留组织、分 K workspace 和 epilogue 数值顺序的落地方法。"
tags: [task.optimization, topic.programming_model.execution_unit.cube, topic.memory]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-MATRIX

实现 [A-MATRIX](../../parallel-planning/actions/matrix.md)，来源与限制见 [K-MATRIX-PIPELINE](../../../mental-model/knowledge/matrix-pipeline.md)。针对当前已有 kernel API/布局做最小改动，不为一个 tile 引入另一架构的模板栈。

## O-LAYOUT-RESOURCE

分别列 L1 A/B 所有槽偏移，L0A/B 所有槽偏移，L0C accumulator 范围；按实际物理布局的对齐和字节计算，避免 GM 的逻辑 stride 被当作 L1/L0 stride。GM tile offset 由原 leading dimension 与 transpose 得到。K 尾部在矩阵要求的对齐范围填 0，输出仅存有效 M/N。CANN 高阶 tiling 或 CATLASS 的 CanImplement/GetTiling 成功不证明适配所有任务，host 字段与 device 分支实际一致才有效。

CATLASS AtlasA2 Pingpong 示例分开 A/B 事件 ID：MTE1_MTE2 表示旧 L1 读完可重写；MTE2_MTE1 表示 L1 数据 ready；M_MTE1 表示旧 L0 已被 CUBE 消费；MTE1_M 表示新 L0 ready；M_FIX/FIX_M 管理 accumulator 输出与再覆盖。事件在首次空闲槽正确初始化，最终 drain 与发出的次数一致。普通 PIPE_V 或 PIPE_ALL 并不替代每个生产/消费配对的设计。unitFlag 路径依赖具体 dtype/API；来源对 int8 有明确限制，不能普遍开启。

## O-PREFETCH-REUSE

在当前 K 的 L0 装载/MMAD 之前，先对存在的下一 K 发两侧 GM→L1；等待各自目标槽 free，随后分别标 ready。当前计算只等待当前槽；最后一个 MTE1 消费后才释放该槽。L0 双缓冲同理。源代码先后还可能受指令队列调度影响，实测用逻辑 K/GM 地址、L1 destination、L0 source/destination 和 MMAD operands 追溯，不把不同 tile 的事件错误配对。

驻留侧在多个消费者之间不重新 EnQue/Load 或覆盖；streaming 侧独立推进。FullLoad 需要完整小侧确实可容纳，且各调用/tile 之间驻留域真实延续。减少 GM→L1 的验收统计所有 kernel、所有核和全部代码副本，保留实际有用 CUBE 计算及完整正确性，不能通过少算或移到未计时阶段降低指标。

## O-SPLIT-EPILOGUE

每段 accumulator 第一次 MMAD 必须初始化，其余仅累加；下个分段再次初始化。专属 workspace 偏移包含输出 tile 与 K 分段，使用足够宽整数防溢出；实际布局的 padding 不重叠。阶段完成后 merge 全部分段，并仅一次加 bias/add、cast、store。混合核跨域 flag 必须考虑闲置核提前 return 与实际参与者集合；不能等待从未产生的 flag。若已有任务使用独立 merge kernel，保持同流顺序通常比新增自旋协议简单。

Matmul+Add 模板必须检查 CType、ComputeType 和 Fixpipe cast 位置；half epilogue 不能实现要求 FP32 累加后加再 cast 的路径。若用 workspace 传给 AIV，明确它的 dtype 和同步并计入完整成本。若直接在当前支持的执行域内完成 epilogue，同样检查实际编译和 launch roster，单个源文件不等于单次 kernel 调用。

GEMV 的 Mul/MulAddDst/WholeReduceSum 按当前 dtype 和向量宽度组织，重复参数中的 srcRepStride=0 只在复用同一向量时合法；行长尾部使用有效 mask/中性 padding，退出 counter mask 状态后恢复。不同布局走对应连续搬运，避免逐元素 GM GetValue/SetValue 成为新瓶颈。

3.3.0 反馈校准见 [K-EVIDENCE-BOUNDARIES](../../../mental-model/knowledge/evidence-boundaries.md)：依据返回 tiling 和真实资源域落实计划；区分需本机验证的未知、已观察到的限制及实际禁用分支；PMU 与源调用不能直接等同。

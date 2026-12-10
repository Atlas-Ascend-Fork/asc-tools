---
type: "Optimization"
title: "窗口裁剪、参数驻留与精确转换"
description: "池化窗口裁剪与边界分母、量化参数在相同消费集合内的队列驻留，以及 round/clip/cast 精确转换边界的实现约束。"
tags: [task.optimization, topic.compute.quantization, topic.data_movement]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-WINDOW-QUANT

实现 [A-WINDOW-QUANT](../../parallel-planning/actions/window-and-quantization.md)，公式/来源见 [K-WINDOW-QUANT](../../../mental-model/knowledge/window-and-quantization.md)。

Pool：GM 只搬合法行片，UB padding 为 0；用有符号索引计算左上角，裁剪后才转无符号偏移。输入行 pitch 与 DMA stride 用实际单位；NCHW 跨行未必是一个连续矩形块。每个输出的 divisor 按 override/include-pad/有效面积分支，不让向量 padding 计入分母。ceil 尾部边界单独保持。多个输出共享已载输入时，所有局部消费者完成才覆盖；若 store 复用输入区域还须等 MTE3 最后消费。分离横纵求和与直接窗口求和都须验证任务数值容差。

Quant：将 axis 广播解析移到 tile/行边界，局部连续参数向量供同轴消费者共享；不要展开全量参数 tensor。FP32 输入量化按任务要求分别 Mul、Add，再指定 round；不能从 API 的 RoundMode 名字猜平台行为。SDK 的 RINT→int32→half→int8 路径仅在中间值及目标饱和规则合法时参考；极端输入先保证不会经历未定义/不匹配的越界转换。若显式 clamp 能保持任务有限值语义，可在危险 cast 前裁到目标边界，再按目标规则 round。验证正负 half-way、边界外值和 channel 尾部；不要改 oracle。

静态参数队列可以 DeQue→多行消费→EnQue 保持同一 allocation，最后 Free；或使用固定 TBuf，其生命周期必须真实覆盖所有行。输出 int8 的有效尾长与 DMA 对齐区分，不能写到下一行/输出外。动态 quant 的 max padding 是 0（abs 后）、输出 scale 与乘用 reciprocal 别混淆，全零行为按明确契约处理。低 bit packing 与本机不支持类型不从其他架构分支推断。

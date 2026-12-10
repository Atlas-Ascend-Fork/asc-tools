---
type: "Concept"
title: "窗口覆盖与参数复用"
description: "池化窗口重叠与边界分母规则、静态与动态量化的参数轴、转换顺序和饱和范围须按任务定义确定，量化参数在相同消费集合内可复用驻留。"
tags: [task.optimization, topic.compute.quantization]
status: "stable"
sources:
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/pooling/avg_pool3_d/docs/aclnnAvgPool2d.md
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/pooling/avg_pool3_d/op_api/aclnn_avgpool2d.cpp
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/pooling/avg_pool3_d/op_kernel/avg_pool3d_normal.h
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/pooling/avg_pool3_d/op_kernel/avg_pool3d_common.h
    role: primary
  - resource: https://gitcode.com/cann/ops-nn/blob/0413e303e6cd1986b592c3e039f2579ac0f10b62/quant/ascend_quant_v2/tests/st/aclnnAscendQuantV3/executor_aclnnAscendQuantV3.py
    role: primary
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# K-WINDOW-QUANT：窗口覆盖与参数复用

适用：有限 FP32 NCHW AvgPool2d、ND 静态 INT8 量化以及动态量化的条件推导；CANN 9.0.0/2201。实际任务语义优先，材料未证明当前候选性能。

## K-WINDOW-HALO

一维窗口起点 s=o*stride-pad，含显式 padding 的终点 e=min(s+kernel,input+pad)；实际读取范围 [max(s,0),min(e,input))。二维各维独立计算。求和只读合法输入；分母优先使用非零 divisorOverride，否则 countIncludePad=true 时使用截于 input+pad 的窗口面积，false 时使用实际有效面积。ceilMode 的末尾窗口可能小于完整 kernel，不能固定分母为 kH*kW。输出尺寸需按契约取整并排除起点完全在右侧 padding 的额外窗口，不能仅以 ceil 替代 floor 就结束。

输出 tile 大小 (Th,Tw) 时，无 dilation 的输入覆盖上界为 ((Th-1)*sH+kH)×((Tw-1)*sW+kW)，再与有效输入范围相交。相邻窗口复用 halo；加载一次输入矩形供多个输出消费，或保留滚动行缓冲，均可避免每个输出重读整个窗口。大 stride、很小 tile、大 kernel 或多边缘场景可能使保留成本高于节省。NCHW 的 W 连续，NHWC 的 C 连续，不能照搬索引和 DMA。

上述边界及 tile 复用按池化契约处理。Conv/im2col 对照：有 dilation 时有效 kernel 跨度是 (k-1)*d+1，显式 GM 展开最多带来 output_positions*kH*kW*C 的中间量；L1→L0 的硬件 img2col 可在适用类型/布局下避免全量 GM 展开，但要核对 stride、pad、dilation、通道与对齐。2201 底层参数和路径不证明任意卷积可直接套用，也不为没有 dilation 参数的 AvgPool2d 增加语义。

## K-QUANT-SEMANTICS

本组静态量化来源的公式是 round(x*scale+offset)，sqrtMode 为 true 时是 round((x*scale)*scale+offset)，并按目标整数范围饱和。不能假定所有名为 scale 的参数都是除数。per-tensor、per-channel/axis、per-token 的索引与驻留作用域分别确定；一维 scale 的长度须等于指定轴或为 1，而不是任意展平周期。

整数输出对半整数附近的舍入、饱和边界很敏感。nearest-even、away-from-zero、floor、ceil、trunc 不可互换。先转 FP16 再 round 可造成双重舍入；FMA 也可能改变 multiply 后 add 的舍入点。读过的量化参考使用 FP32 multiply/add、指定 round、clip 到 [-128,127] 后转 int8；它有外部依赖和其他 dtype 分支，只是读过的数值参考，不是本任务 oracle。当前 SDK 的 cast 用 FP32→INT32 的指定舍入，再经 half 转 int8，说明需核对实际 API 支持及中间范围。

相同 scale/offset tile 被多行消费时，先加载参数、内层循环处理多行、最后释放参数；这是复用机会，不能把 per-token 的不同参数当作跨行不变量。容量包括 FP32 输入/中间转换、参数、输出和全部 queue 副本。已有实现展示先列块后行块的组织。

动态量化需额外 max(abs(x*smooth)) 统计及输出 scale；常见公式 scale_out=max_abs/dtypeMax、q=round(value/scale_out)，所以实际量化 multiplier 与输出 scale 互为倒数。全部零、极小范围、无 smooth 情况必须由任务定义；所读动态实现路径直接除 max_abs，没有显式零分支，不能据此断言全零行结果。保持原输入或重读以完成最终 q，并保留 scale 输出。FP8/FP4/INT4 的硬件和 packing 限制单独判断，本条不默认支持。

路径：[D](../../dpo/diagnosis/families/window-and-quantization/FAMILY.md) → [P](../../dpo/parallel-planning/families/window-and-quantization/FAMILY.md) → [Action](../../dpo/parallel-planning/actions/window-and-quantization.md) → [O](../../dpo/optimization/techniques/window-and-quantization.md)。未知：具体 tile 的成本平衡、API 极端值转换和未声明格式，必须保留待验状态。

---
type: "Optimization"
title: "Matmul 配置、累加与输出闭合"
description: "MatmulType 与 tiling 配置、Mmad 累加初始化、Fixpipe 输出跨度与对齐、split-K/stream-K 的 workspace 和最终归并的实现约束。"
tags: [task.optimization, topic.implementation.api_layer.high_level_api, topic.programming_model.execution_unit.cube, topic.tiling]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-MATRIX-API：配置、累加与输出闭合

涉及配置差值的计划先检查 [两侧有效几何](../../../mental-model/knowledge/evidence-boundaries.md#两侧有效几何先于差值预测)。O 的候选合法性校验与父实现比较是两项证据义务；发现有效差值不存在时明确报告，不把成功 GetTiling 当作计划收益已实现。

适用已有 CANN Matmul 或基础 Mmad/Fixpipe 实现的 Action；与 [matrix](matrix.md) 的流水规则一起使用。来源为已固定 asc-devkit 的对应 API 和 CATLASS A2 kernel，见 [来源账本](../../../references/implementation-audit.md)。不要把不同架构、dtype、位置重载拼成一套接口。

## O-MATMUL-CONFIG

先固定 `MatmulType<A/B/C/Bias>` 的位置、ND/NZ、dtype、transpose、计算类型，host GetTiling 与 device 注册使用同一配置。把返回的 baseM/N/K、singleCoreM/N/K、step/depth/usedCoreNum 写入资源账本；请求 tiling 不代表返回原样，不能以 usedCoreNum 字段代替实际有效 worker。

Norm 与 MDL 是组织候选：更大搬运包可摊销 MTE2，但 L1 同时驻留量与 load-to-L0 轮数增加。估计 `L1A=depthA*align(baseM*baseK*stepKa*bytesA)`、B 同理，实际格式 padding 和 stepM/N 另核对；不把所有 preload/双缓冲/fullLoad 开关一起打开。某侧 fullLoad 需整个复用范围实际可容纳、后续调用不结束其生命周期。

常量化分为仅 base 三元组和 base+singleCore 六元组。前者仍需要运行时 tiling；全量常量普通 Matmul 只在对应重载允许时可用空 tiling 指针，Batch Matmul 不能据此丢掉 tiling。关闭未用 Iterate/SetTail/SetBias/End 功能前核对所有真实调用；异步完成与资源释放不能因“降低Scalar”而删除。

对输出 tile `(m0,n0)`，host/kernel 共同计算 `validM=min(tileM,M-m0)`、`validN=min(tileN,N-n0)`，A/B 地址按原 leading dimension 和 transpose 定位，不能用 validN 代替全矩阵 stride。配置原 shape 与当前尾部的函数职责分开：`SetOrgShape` 保持原布局跨度，`SetTail` 声明本次有效范围；具体重载参数顺序以当前 SDK 为准。无需尾部的 BasicBlock 仅分派到所有维度满足前提的路径。

## O-MMAD-ACCUMULATE

先画 GM→L1→L0A/B 的实际分形；逻辑 m/n/k 与物理分配不混用。A2/A3 对应文档中 A/B 起址512B、C起址1024B约束须同时满足 LoadData 与 Mmad，bias 路径另查。维度为0的 Mmad 是 NOP，不能用来初始化 C。

```text
first = true
for every nonempty K slice in the chosen order:
    load operands, wait MTE1→M
    Mmad(C,A,B, logical_m,logical_n,logical_k, cmatrixInitVal=first)
    first = false
    publish M→MTE1 before overwriting operand slots
after all K: M→FIX, output; FIX→M before recycling C
```

首有效片初始化，其余累加；每个独立 split-K 段重新初始化。带 bias 的重载与已废弃 isBias 字段不能混淆。K 尾的物理装载仍需 padding/有效读域证明；float kDirectionAlign 与 LoadData 布局配套，不抄950配置。小输出块的 M 内依赖与跨流水边不同，保留当前 SDK wrapper 的处理，不能因加入一个 PIPE_ALL 就删除所有协议。

先用 unitFlag=0 的正确路径；unitFlag 是 Mmad/Fixpipe 配对的细粒度输出协议，不能在还要继续本地 K 累加时提前发布最终值。若开启需同时核实 dtype、行列方向、尾标志、布局转换和最终 drain，不能只给 Mmad 填一个值。

## O-FIXPIPE-OUTPUT

V220 对应重载下源 L0C/NZ 与目的 ND 的 stride 单位不同：srcStride 表示以 `16*sizeof(accumulator)` 为单位的源跨度；ND dstStride 是目的行元素跨度，绝非 tile 的有效 N。源地址需满足 Fixpipe64B及上游Mmad更强的对齐。nSize 的16对齐限制（部分 channel-split 路径另有条件）不能用逻辑尾 N 硬填；选择已有合法尾路径，或写入有明确物理容量的 padded workspace 后裁剪，绝不扩大用户 GM 写域。

同类型输出使用允许的 NoQuant；F322F16/F322BF16 的 RINT 与原 cast 需一致，quant scale 不是普通 cast，另核对轴/布局和数值顺序。融合 bias/激活只在完整 K/全部 split partial 结束后一次执行；非线性不能分散到每段 partial。若契约是 FP32 accumulate+FP32 add→half，不能用先 Fixpipe half 再 half Add 的替代。

## O-SPLITK-AND-STREAMK

并行度不足且 K 足够长时，分 K 需成本模型：多出 `splits*M*N*sizeof(partial)` 写入及归并读/写、launch/同步，换更多有效核；不能只看单核 K 变短。每段偏移包含输出 tile、split 和物理 padding，用64位乘加并检查地址范围。K 不整除、空段和有效 worker 集合共同决定调度。

最易闭合的是独立 partial buffer 加同流 merge kernel；merge 先累加所有 FP32 partial，再一次 bias/epilogue/cast。Atomic 路线要核实dtype/数值顺序、输出清零及全局完成；清零和 merge 在完整计时域内。Stream-K 还需 tile 边界 partial 的 owner、计数/同步和不重复最终化，不能仅改 grid 就命名 Stream-K。CATLASS 示例可提供组织依据，不能证明当前 SDK 已实例化其所有依赖；缺少库依赖时优先复用当前项目已有合法低层接口。

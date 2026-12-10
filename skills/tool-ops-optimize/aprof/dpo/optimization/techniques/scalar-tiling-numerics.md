---
type: "Optimization"
title: "地址外提、tiling 特化与数值边界"
description: "地址与控制侧简化、tiling 字段的有限特化、有效长度与尾部分派、数值转换边界的实现方法与需要保留的合法分派。"
tags: [task.optimization, topic.tiling, topic.precision]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-SCALAR-TILING-NUMERICS

来源和旧能力对应见 [核验账本](../../../references/implementation-audit.md)。用于地址与控制简化、合法分派和数值边界 Action。不要因这些改动容易实现，就跳过对仍占主要工作量的向量化/驻留/布局方案比较。

## O-ADDRESS-LIFETIME

写明每个 offset 的单位和依赖轴：`base + row*rowPitch + tile*tilePitch`。外提在该循环内不变的乘积，用足够宽的整数递增；拓宽发生在乘法之前。不同 dtype、独立 pitch、paged KV 的不同页各自递增，跨页须重新取真实物理基址。改调度时比较旧/新访问序列与 owner 区间，而不是只看循环次数。

首、主、尾分离须推演 0/1/2 个 tile，单 tile 同时满足 first/last，空任务不能产生 `tileCount-1` 下溢。K 累加初始化只在首个有效片发生，尾 flag 和 store 只执行一次。提取 stride/tiling 热字段保留原 ABI 的类型、offset、pack、size；不为缓存几个字段重写 tiling 结构。读取一次不变值可缓存为局部 const，动态值就近定义；长期缓存全部字段可能增加 spill。

LocalTensor 视图可外提的前提是物理身份不变。队列每次 AllocTensor 可能返回另一个槽，不能复用上次视图。模板只覆盖有语义条件的有限组合，估计组合数 `tile_choices*dtypes*features`、代码体积和 fallback；不能把当前 case 的测量参数当通用常量。编译器已经 CSE 消掉的重复表达式没有再次省指令的证据。

## O-DISPATCH-VALID-LENGTH

host 以真实 shape/stride/dtype/alignment 与设备资源分派，不按 case ID。逻辑长度 n、DMA合法行距、向量读取域和物理分配长度是四件事；无尾特化只接收严格满足整除与对齐的任务。尾分支保留合法的 DataCopyPad/count/mask，不能为省分支扩大用户分配。0长输入按原契约处理，尤其空归约不能由任意填充值代替。

动态选择/非零输出同时区分 capacity、valid_count 和有效前缀。先产生各块 count，再按原次序计算前缀，唯一 owner 写对应区间，最终写 valid_count；输出容量末尾不是全部有效数据。跨核计数/归并完成边不可省略。极端检查：全选/全不选、短尾、最后一个有效元素、最大容量、空组，以及 protected gap 的哨兵。

## O-NUMERIC-BOUNDARY

逐边记录 storage dtype、compute dtype、cast/rounding、saturation、epsilon/scale/bias 的位置；移动或融合转换必须保持契约。不能把 FP32 小整数无损转换推广到 int64 全域；精确比较路线见 [vector-api-recipes](vector-api-recipes.md)。最大值还要区分有序比较选择与 API 的 NaN/符号零行为。

归约换树/分段会改变浮点顺序；检查合法容差，不放宽 oracle。Welford 对两个非空状态 `(na,ma,M2a)`、`(nb,mb,M2b)`：`d=mb-ma; n=na+nb; m=ma+d*nb/n; M2=M2a+M2b+d*d*na*nb/n`。空状态为身份元单独分支，count 是有效元素数；最终 `variance=M2/(n-correction)` 的定义域与 dtype 沿用契约。不擅自 clamp 负方差、替换除法近似或移动 epsilon。

向 P 报告精度换取资源的实际代价：扩宽副本、分段 partial、最终归并和 cast 都占空间/带宽。至少推演大均值小方差、正负抵消、极值、长 K、±0、NaN/Inf（若属输入域）、全 mask、空/单元素与 rounding 中点。API 对特殊值有限制时说明冲突和替代，不能删掉相关用例获得通过。

---
type: "Optimization"
title: "scan、gather/scatter 与排序压缩实现"
description: "CumSum 与手写树扫描、Gather/Scatter 的索引与原子路径、Sort/MrgSort/TopK 的 proposal 布局、Histogram 计数与 GatherMask 压缩的实现约束。"
tags: [task.optimization, topic.compute.ordering, topic.compute.indexing, topic.implementation.api_layer.basic_api]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-ORDERED-INDEXED

语义公式见 [K](../../../mental-model/knowledge/ordered-and-indexed.md)。落实 [A-ORDERED-INDEXED](../../parallel-planning/actions/ordered-and-indexed.md)；保留已正确的当前源码/封装，只改 Action 所需关系。

## O-SCAN-2201

CANN 9 的 `adv_api/math/cumsum.h` 支持 2201；带显式 temporary 的调用为 `CumSum<T,config>(dst,lastRow,src,tmpBytes,info)`。`CumSumConfig` 字段为 isLastAxis、isReuseSource、outputLastRow、algorithm；`CumSumInfo` 为 outter、inner（inner 32 字节对齐）。默认函数配置为 true,false,true；结构体自身 outputLastRow 默认 false，不可混同。`lastRow` 表示二维输出最后一整行，不是每行最后一个标量；块 carry 应显式读取该块最后有效 scan 元素。对齐 padding 在 valid 之后置 0，最终输出 valid。

当前 common 2201 实现对 last-axis 转置后逐轴 Add，再转回。FP32 显式 temporary 的源码最小项为 `2*16*inner*sizeof(float)`，另有 input/output 和 lastRow 等；可通过 `GetCumSumMaxMinTmpSize(shape,typeSize,isLastAxis,isReuseSource,max,min)`取得本 API 要求，不把上式当所有架构的总 UB。无 tmp 重载使用 PopStackBuffer，仍消耗物理内存。不要看到 Sklansky 枚举就声称 2201 已使用树扫描。

手写树时先初始化当前有效数据及尾部 0；对 d=1,2,4…，用独立 old/next 区域读取上一层、写下一层，等待本层 V 完成后交换角色。逐段实现必须避免未对齐 shifted pointer 的非法 vector 操作；可用已合法的搬运/局部 offset 构造，标量边界与整层向量主体分开。层间 V 依赖、GM/UB 的 MTE2/V/MTE3 依赖和 kernel 间全局依赖不能互相替代。carry 总和与结果用 FP32，最终数值按原比较器验证。

## O-GATHER-SCATTER

行 gather 的优先实现是索引确定后 DMA 连续列，尾列用合法 DataCopyPad/已验证尾部路径，整个 index*rowStride 用足够位宽。2201 `Gather(dst,src,offsetU32,srcBaseAddr,count)` 的 source/destination 都在 UB；源码以 UB 地址加 srcBaseAddr 并传 vgather，offset 是字节偏移，不能把全局 INT64 行 index 直接交给它。缓存映射命中后计算 `(globalRow-localBase)*localRowStride+col`，检查范围，再乘 dtype 字节转局部 offset。

Scatter owner 路径以 x 初始化 accumulator，按当前合法顺序遍历属于该 owner 的更新，vector Add 连续列，完成后单写。局部 key aggregation 必须携带原始 update id；改变顺序、精度或结合方式都记录。原子路径的输出初始化是独立先行阶段，SetAtomicAdd 的作用区间仅包正确的 GM 写，随后 SetAtomicNone，避免泄漏到其他输出。所有重复目标都必须覆盖核间竞争；核内 TQue/fence 不能解决跨核读改写竞争。

## O-SORT-TOPK-2201

已安装 SDK 的 basic proposal 接口提供 `Sort<T,isFullSort>(dst,concat,indexU32,tmp,repeatTime)`、`Sort32`、`MrgSort<T,isExhaustedSuspension>(dst,sortList,lengthsU16[4],consumedU32[4],validBit,repeatTime)`、`Extract(values,indices,sorted,repeatTime)`。2201 的 Concat 将局部视图赋为原 src；Sort 首先 Sort32，isFullSort 才进一步 DoFullSort。Sort32 基础块为 32 项，repeatTime 的当前检查范围 0..255；大长度分合法调用，不溢出参数。

2201 FP32 sorted record 为 2 个 float-sized 单位（8 字节 value/index），half 为 4 个 half-sized 单位；用 GetSortOffset/GetSortLen 表达布局，不能按元素数直接偏移 proposal。index 内容是整数位模式，不得数值 cast 成 float 后丢精度。填充 -∞、生成原始列 index、完整本地排序后再提取有效数量。tmp、索引、proposal、输出和对齐都计入 UB；不照搬固定每元素近似或来源推荐 tile。

流式 MrgSort 的各路长度、validBit 及 exhausted 模式要与当前签名一致；有耗尽暂停时 returned consumed 分别更新四路，不能假定都消费相同长度。所有 source buffers 在最后读完成后才能补充，输出完成后才能覆写；跨核层次使用完整阶段同步，闲核仍履行全局 barrier。最终长度/索引去重由语义检查，指令存在不是排序完整性证明。

`adv_api/sort/topk.h` 对 2201 的带 tmp 重载接受 FP16/FP32 值、INT32 索引、BOOL finish、TopkTiling、TopKInfo 和 isLargest；`isInitIndex=true` 表示传入输入 index，false 由 API 生成。当前 arch35 专用的新 SortConfig/RADIX_SELECT 重载不能直接用于 2201。Top-K 模式、tiling 与 temporary 要与所用 API 一致。允许保留当前正确排序实现，只在上层对每个已完整排序 run 截断到 min(K,valid)，不强制改 API。

## O-HISTOGRAM-COMPACTION

Histogram 局部 counters 首先清零、对全部有效输入按原分箱算术累加，处理 x==hi 到最后 bin；部分和加法在已证明不会溢出的整数类型执行。使用 extra overflow bin 再并入末 bin是来源中的一种实现，但显式分支也合法；两者都不能吞掉区间外值。全局原子合并需要先行清零，或采用独立 partial+唯一归并 owner避免依赖库外隐式清零。局部 scalar GetValue/SetValue、vector Duplicate 与 DMA 之间保持正确 S/V/MTE 依赖；未做实际向量聚合时不能声称所有计数为向量计算。

压缩可用 `GatherMask(dst,src,packedMask,true,validCount,params,rsvdCnt)`，src 为 FP32 时示例将 packed bitmask 解释为 uint32。BOOL 字节数组不是 packed bitmask：先按有效输入构造位，尾位清零；不要将二者直接 reinterpret。当前来源以 mask cast 后 CompareScalar 生成位图，随后 GatherMask 得到局部有序值和实际数目。Get/SetValue 和 vector 之间需完成/可见性，数量单位是元素，不是字节。

每块的 rsvdCnt 累积成宽 count，按逻辑块 id 做 exclusive prefix，最终 length 用 INT64。工作区 compact 路径从本块独立区域搬有效 count 到最终 prefix；第二遍路径在 prefix 完成后再重读压缩。广播 mask 按逻辑列映射，跨行块需拆分或正确取模。输出 validCount=0 时跳过零长搬运但继续需要的同步；DataCopyPad 只写有效字节，不能以无定义 tail 为理由写出最大容量。

完整检查包括 scan 所有阶段、scatter 初始化和未更新行、sort/Top-K 双输出、histogram 每个 bin、compaction length 与有效序列。编译可用、源码有向量指令、局部结果正确、机制恢复和完整性能通过是不同结论。

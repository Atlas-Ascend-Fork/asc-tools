---
type: "Optimization"
title: "驻留、缓存与真实槽位"
description: "原值 tile 驻留、SetL2CacheHint 选择、L2 访问顺序、真实 UB 账本与 bank/槽位生命周期的实现方法，以及哪些情况不构成有效流水。"
tags: [task.optimization, topic.memory, topic.implementation.pipeline]
status: "draft"
sources: []
created_at: "2026-12-04T03:23:22Z"
updated_at: "2026-12-04T03:23:22Z"
platforms: [a2, a3]
---

# O-RESIDENCY-PIPELINE：驻留、缓存与真实槽位

落实复用、融合、流水和批量搬运 Action；基础 DMA 单位与队列语义见 [vector-memory](vector-memory.md)，来源见 [核验账本](../../../references/implementation-audit.md)。P 可以用此条核算条件；“有 double buffer”本身不是 overlap 证据。

## O-RAW-TILE-RESIDENCY

先列输入的原值区域、消费者及归属。输入 B 的同一 tile 被一个 owner 的 q 个行/阶段重复读取时，独立保留原始 B tile，让其他输入和输出槽推进；总 GM 读取可从 q×B_bytes 减到一次，代价是常驻 B_bytes、可能缩小流式 tile。先用地址公式证明消费者真的读取同一片值，不能只比较 shape 相同。

```text
load B[b0:b1] once → B_ready
for each authorized consumer r:
    acquire streaming A/output slots
    load A[r] → ready
    compute with original resident B (B is not overwritten)
    publish output → last-reader completion → release streaming slots
after B's last real reader completes: release/reload B
```

队列驻留可保持一次 DeQue 后的 LocalTensor 直到最后使用再 FreeTensor，不能对同一 tensor 每行重复 DeQue/EnQue 冒充新数据。TBuf 则显式处理 MTE2→V 与 V→下一次MTE2覆盖依赖。消费侧若原地写 B，另分输出/scratch；重新加载被破坏 B 会抵消复用收益。跨核 UB 不共享，跨 kernel 普通 UB/L1 生命周期不延续；不能将同 owner 的片上驻留外推为跨调用驻留。

## O-CACHE-POLICY / O-L2-ORDER

`global.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_DISABLE)` 可作为已确认单遍流式张量的候选；缺省是 NORMAL。逐张量列读核、次数、复用距离与邻近消费者。共享小 B、跨 tile 重用输入先保留 NORMAL；不能对整个算子一律关闭。PERSISTENT 即使出现在枚举或950预览文档中也不代表当前A2/A3可用。hint 不改变 UB 生命周期、同步或 GM 所有权。

若计划依赖 L2，先确认相关 GM 视图没有 DISABLE。以连续 shard 为外层、复用消费者为内层，可以缩短复用距离；前提是输出独立、地址遍历集合相同，不改变归约/atomic 的合法顺序。活跃工作集约是复用 shard 加其间流式竞争数据；L2 容量是共享资源，不承诺驻留/命中。保留多核负载与尾部，无实测的命中率不能作为已获得加速。cache hint 与访问顺序是不同变量，O 回报其组合，P 决定如何比较。

## O-PHYSICAL-BUDGET / O-BANK-LAYOUT

`Σqueue(numSlots*align(slotBytes,32)) + Σ独立TBuf + API临时区 + padding` 才是实际 UB 预留。活跃逻辑区的最大和只是可共享布局下界；两个独立 InitBuffer 不会因用途串行而自动共享。受控 arena 按 `max(offset+span)` 高水位计量，不按有用数据量。L1/L0A/L0B/L0C 分别核算，不拿 UB 余量抵另一存储不足。

串行阶段共享 scratch 时检查 API alias 和完整的 last-reader→next-writer 边；若只有全局 barrier 才安全，向 P 报告失去的 overlap。槽数翻倍、扩宽到 FP32、predicate、8KiB Select临时区、bank padding 必须进入同一账本。

Bank 优化从实际编译后的物理地址和每 repeat 的 block/stride 出发，检查两源读与跨 repeat 写回。A2/A3 官方 Add/bank 示例的地址与 tile 数仅属于其布局；“随便偏移32B”并非规则。必要时在已独占 arena 内改偏移或小幅改变 tile 对齐，重新核算容量及 queue ping/pong；禁止照搬950位域或示例绝对地址。没有目标映射/冲突证据时，它是后续核验候选，不阻止更直接的数据路径改进。

## O-SLOT-GENERATION

每个槽记录 `(logical-task, generation, buffer-domain, producer, readers)`，就绪与允许覆盖是两条边：

| 槽 | ready | free |
| --- | --- | --- |
| 输入 UB | MTE2→V | V 的最后读者→MTE2 |
| 输出 UB | V→MTE3 | MTE3→V |
| L1 A/B | MTE2→MTE1 | 最后一次 MTE1→MTE2 |
| L0 A/B | MTE1→M | M→MTE1 |
| L0C | M→FIX | FIX→M |
| 跨核 score/P/PV workspace | 实际生产 pipe 的跨核通知 | 全部真实消费者完成通知 |

同核 HardEvent 不能代替跨核通知。空任务、尾块、启动和排空必须与等待方一致；不等待不存在的下一块，也不复用尚在异步读取的槽。初始 free token 与 ready token 数量对应真实发出工作。深度下界是同域同时占用区间 `[acquire,last_read_complete)` 的最大重叠数；描述符、握手 workspace、running softmax state 是不同域，不能统一 `%2` 或 `%3`。

TQue 模板 depth 与 InitBuffer 的 num 是两种限制：前者限制已 EnQue 未 DeQue 的在途句柄，后者决定物理 buffer 份数。depth=1、num=2 不允许连续 EnQue 两个输入再 DeQue；若提前发下一次 CopyIn，先确认当前句柄已 DeQue 或队列深度允许该调度。双缓冲不意味着所有队列事件自动适配新的发射顺序。

先画单 tile/两 tile/尾 tile，再把 t+1 load 提前至 t compute 前；当前计算只等当前槽，最后排空全部已发工作。源顺序本身不证明并行，要检查生成指令与时间线，最终看完整调用。新增槽或改 owner 超过 P 预算时在定案前技术回执中提出修订。

## O-FUSION-LIFETIME

链内中间张量无外部消费者且原数值边界保留时，可去掉写回/重读；理论省流量 `2*Σ中间(n_j*sizeof(dtype_j))`，不是速度。逐操作标最后使用点：例如 sigmoid/gate 后还要乘原 x，不能提前覆盖 x。向量依赖、MTE2/V/MTE3 边和最终输出必须完整。Cube epilogue 需全 K（或全部 split partial）最终化后才执行非线性和一次 bias，见 [matrix-api-recipes](matrix-api-recipes.md)。

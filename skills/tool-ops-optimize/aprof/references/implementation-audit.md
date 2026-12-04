# 3.7 O 实现知识核验与迁移

1.3.0 的 O 是待核验清单，不是目标平台的 API 权威。逐项提取可复用机制，与 3.6.0 现有正文合并；重新核对 A2/A3 的类型/重载、尾域、单位与资源前提。历史 maximum 的实现、case 到参数映射、速度数字未收录。正文可独立使用，materials 和旧 skill 只用于来源审计。

本次清单覆盖旧 O 的 **26 条 recipe、5 个 example**。没有用旧文件篇幅代替能力覆盖；旧路由/回退职责归入技术 INDEX 与 FLOW，固定实例尺寸和性能结果不作为新技能参数。精确旧文件 SHA256、来源文件 SHA256 与版本见 [机器账本](implementation-sources.json)。`contract_reviewed_and_mapped` 表示机制/适用条件核对与正文落点，不等于每条设备实现已验证。

| 1.3.0 recipe（branches 下） | 3.7 落点 | 核验/处理重点 |
| --- | --- | --- |
| `buffer-lifetime/recipes/arch22-bank-layout.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 保留实际地址/高水位分析；不移植固定地址或32B偏移捷径 |
| `buffer-lifetime/recipes/reuse.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 逻辑活跃下界与独立物理分配分开；最后消费者完成边 |
| `cube-api/recipes/fixpipe-output.md` | [matrix-api-recipes](../dpo/optimization/techniques/matrix-api-recipes.md) | NZ/ND stride单位、有效尾写域、舍入和上游对齐 |
| `cube-api/recipes/matmul-config.md` | [matrix-api-recipes](../dpo/optimization/techniques/matrix-api-recipes.md) | Norm/MDL、部分/完整常量、返回tiling与尾部分派 |
| `cube-api/recipes/mmad-accumulation.md` | [matrix-api-recipes](../dpo/optimization/techniques/matrix-api-recipes.md) | 首个有效K初始化、空片NOP、跨管线与全K最终化 |
| `fusion-composition/recipes/cube-vector-epilogue.md` | [matrix-api-recipes](../dpo/optimization/techniques/matrix-api-recipes.md) | bias/非线性只在完整K后执行；保留转换位置 |
| `fusion-composition/recipes/cv-multistage-handoff.md` | [attention-and-ragged](../dpo/optimization/techniques/attention-and-ragged.md) | 公式与producer/reader关系保留；不用来源的固定调度/槽数 |
| `fusion-composition/recipes/vector-chain-residency.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 中间消费者、原值最后使用、GM流量上界 |
| `memory-transfer/recipes/cache-hint.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 已安装接口与官方预览交叉核对；不启用PERSISTENT |
| `memory-transfer/recipes/coalesce.md` | [vector-memory](../dpo/optimization/techniques/vector-memory.md) | 沿用已核对DMA几何和独立pitch示例 |
| `memory-transfer/recipes/input-tile-residency.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 原值、地址域、同owner复用、流式槽与驻留槽分离 |
| `memory-transfer/recipes/l2-reuse-order.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 先确认cache可用，再检查工作集与访问序列 |
| `memory-transfer/recipes/strided-pad.md` | [vector-memory](../dpo/optimization/techniques/vector-memory.md) | 沿用DataCopyPad字节/32B单位、合法范围与有效尾 |
| `pipeline-sync/recipes/pipeline.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | ready/free双边、每级容量、启动/排空 |
| `pipeline-sync/recipes/slots.md` | [residency-pipeline](../dpo/optimization/techniques/residency-pipeline.md) | 按域、代次和真实生命周期求深度，不统一取模 |
| `precision-boundaries/recipes/bounds.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 有效数/容量、空输入、越界和地址拓宽 |
| `precision-boundaries/recipes/numeric.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 原舍入/特殊值/归约契约与Welford空状态 |
| `scalar-control/recipes/constant-lifetime.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 编译期/launch/tile值分离、spill与有限特化代价 |
| `scalar-control/recipes/hot-loop-address.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 单位、递增、0/1/2 tile与首尾完成边 |
| `scalar-control/recipes/tilingdata-access.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 保留ABI并缓存热点字段，不更改序列化 |
| `tiling-tail/recipes/dispatch.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 基于语义shape/stride/dtype条件的特化及fallback |
| `tiling-tail/recipes/valid-length.md` | [scalar-tiling-numerics](../dpo/optimization/techniques/scalar-tiling-numerics.md) | 逻辑有效域、DMA域、vector域和容量分开 |
| `vector-api/recipes/batch.md` | [vector-api-recipes](../dpo/optimization/techniques/vector-api-recipes.md) | repeat/stride实际跨度、mask状态与别名 |
| `vector-api/recipes/cast-control.md` | [vector-api-recipes](../dpo/optimization/techniques/vector-api-recipes.md) | 实际RoundMode与CTRL状态作用域；不猜普遍舍入语义 |
| `vector-api/recipes/cast.md` | [vector-api-recipes](../dpo/optimization/techniques/vector-api-recipes.md) | 类型/模式三元组、异宽stride和中间生存期 |
| `vector-api/recipes/compare-select-tail.md` | [vector-api-recipes](../dpo/optimization/techniques/vector-api-recipes.md) | Compare256B读域、packed predicate、Select模式2与8KiB临时区 |

旧 example 的 ub-accumulator、tile-amortization、prefetch-boundaries、sigmoid-pipeline、exp-tile8192 对应机制已归入驻留/流水、DMA、尾部与数值条目；固定 tile=8192、经验拐点或加速倍数不进入分派。新 Brcb/Compare 片段与算法检查独立于历史任务源码。

## 新 family 的补全

- Matmul：配置到真实资源的闭合、全K累加、Fixpipe尾写、split-K归并和stream-K额外条件。来源为 asc-devkit Matmul/Mmad/Fixpipe API 与 CATLASS basic/split-K/stream-K；不要求引入整个模板库。
- Attention：在线 m/l/a 更新、split-KV稳定归并、空/全mask、GQA/paged逻辑地址、score/P/PV/state分域与概率下转的数值代价。CATLASS A2的half路径不是通用FP32模板。
- 统计/融合：RMSNormGrad 的行内与跨行两条归约完整闭合，已有Welford/量化/窗口知识继续路由。masked/ragged有效长度与capacity分别检查，不用额外case索引调参。
- 通用缺API场景：int64有序比较的16位精确键算法及组合实现路线，区分数学证明、当前SDK接口支持与完整设备代码。

## 来源边界与冲突

材料仓库固定版本：asc-devkit `c8c1b9df6bb9cd61c09751c7ef414b89e06af274`；CATLASS `6c0a3242b2effd861ac91aab1999f2226b643614`；ops-nn `0413e303e6cd1986b592c3e039f2579ac0f10b62`；ops-transformer `afe72144f9f2ac8441929035795db88a111b30c5`。这些已有核验结果适用于所记平台时直接使用；只有版本/适用性冲突、关键缺口或反证才针对指定头文件复查，不从 master 支持表推定已安装功能。此表是离线知识来源账本，不是运行时每轮检查表。

[官方 SetL2CacheHint 预览页](https://asc.gitcode.com/api/SIMD-API/basic_api/data_structures/GlobalTensor/SetL2CacheHint.html) 的 PERSISTENT 枚举同时声明功能尚不支持；本机路径仅采用 NORMAL/DISABLE。该网页为开发预览，不能覆盖已安装SDK。旧recipes中若引用不同revision或950规则，仅迁移符合当前架构的机制。

ops-transformer 的 flash_attention_score CPU 示例存在 `skip_invalid_row` 参数遮蔽同名函数的路径，不能作为全遮罩正确性参照。本次attention CPU检查独立实现稳定dense softmax，限定示例中的全遮罩输出为零；运行时始终使用任务原oracle。CATLASS示例的存在不证明其未安装子依赖可构建；保留当前项目接口优先，不冒充已跑完库示例。

## 验证范围

原版开发阶段分别记录了 CPU 算法、D/P/O 状态机与设备编译回执。完整回执随原始交付保管。本次接入的验证结果独立记录。

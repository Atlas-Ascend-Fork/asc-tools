---
okf_version: "0.2"
---

# 故障模式与案例

本目录沉淀容易出现精度异常的机制、算子特有风险和历史诊断经验。结合实际计算链、标记的敏感点与失败现象，查阅相关经验，形成有依据的候选并开展低成本验证；不必等到已有可疑区间才使用。

系统定位取得新观察后，再针对异常环节核对相关经验。现象相似不等于根因相同，使用时检查当前输入、源码与环境是否满足适用条件。

| 入口 | 什么时候读 |
| --- | --- |
| [通用故障模式](mechanisms/index.md) | 计算链涉及类型转换、累加、地址、缓冲复用、同步、尾块等敏感点，核对常见错误机制及触发条件 |
| [算子特有风险](operators/index.md) | 根据算子族识别容易出错的计算阶段及诊断经验 |
| [历史案例](cases/index.md) | 对照具体输入、错误现象与排查过程，借鉴关键观察和验证方式 |

## 按症状选择检查

下表将高频硬件触发点与常见残差直接连到正文。按当前计算链敏感点与异常现象锁定吻合条目即可，不必遍读无关页面；进入子卡后先核对适用条件（有卡首 `[快速排除]` 时先看该节，无则结合卡首说明与命中章节判断；导语未列举或证据不足时保留相关候选），再决定是否深入。

> **[不要停在索引表]**：锁定匹配行后，紧接着使用原生 `read` 第 2 跳直读 `<skill_base_dir>/references/patterns/<目标相对路径>`（例如 `mechanisms/...`、`operators/...` 或 `cases/...`），先按卡首 `[快速排除]`（若有）或卡首说明与命中章节核对适用条件及跨代硬件/API 契约，再将约束代入 `op_host` 与 `op_kernel` 实际参数公式及退化边界。

| 当前症状或计算结构 | 相关章节 | 可先做的检查 |
| --- | --- | --- |
| 单跑 PASS、批跑 FAIL、同 shape 异标量属性互踩或 golden 口径争议 | [Golden 与 Host 缓存契约](mechanisms/golden-host-contract.md) | 核对 ACLNN `L2_DFX_PHASE_1` / `DFX_IN` 是否漏 `OP_ATTR` 标量/C++ 参（先用 `DISABLE_L2_CACHE=1` 证伪），严禁把批跑失败缩成单用例 |
| Matmul/Mmad/Fixpipe 跨代步长、`nSize`、GEMV、`kDirectionAlign` 或 `L0C->UB` | [Matmul/MMAD](operators/matmul-mmad.md)、[卷积](operators/convolution.md) | 核对 `Fixpipe` `nSize` 16 对齐与 V220(NZ2NZ:32B/NZ2ND:elem)/Arch3510(elem) stride、`M==1 && K>16` GEMV ND/Zz、`kDirectionAlign`（A2/A3 vs 950PR）与多轴 `M>16×K%16!=0` 核验 |
| Vector `<32B DataCopyPad` 脏尾、`Nd2Nz` 或 `LoadDataWithTranspose` 分形错位 | [搬运与对齐](mechanisms/data-movement-alignment.md) | 核对 `<32B` `isPad=false` 脏尾（`left==right==0` 填待搬运块首元素值，首元素非零即非零脏尾）、GM 1B vs UB 32B、`Nd2Nz` 单位、A2/A3 `dstGap=1` 与 950PR `L1->L0B` 专属/V2 参数 |
| 尾块错漏、`TransDataTo5HD repeatTimes==1`、`SetMaskCount` 或 `SetLoopModePara` | [尾块与跨 tile 状态](mechanisms/tiling-tail-state.md) | 核对 `repeatTimes==1` 零 stride、尾块 `SetMaskCount→SetMaskNorm`/`ResetMask`、`SetLoopModePara→ResetLoopModePara` 及 A5 `Reg::UpdateMask` |
| Arch 3510 `0-ULP`/`FTZ_FALSE`、`Exp` FTZ、`fp->int SAT`、`Select` 多 repeat 或 `CAST_RINT` | [Cast 与舍入](mechanisms/cast-rounding.md)、[动态量化](operators/dynamic-quant.md) | 核对 `DivAlgo`/`SqrtAlgo`/`RsqrtAlgo`（`0ULP` 仅 `float`，`RsqrtConfig` 无 `SpecificMode`）、`Exp` FTZ vs `Mul`、`Reg::Cast` `SAT/NO_SAT`、`Select` 模式 1/2（A2/A3/310P 预留 8KB UB） |
| 偶发波动、事件耗尽/碰撞、原子残留、SIMT 打印或 Scalar DCache 脏行 | [流水同步](mechanisms/pipeline-sync-visibility.md)、[缓冲别名](mechanisms/buffer-lifetime-alias.md) | 核对 `Alloc/ReleaseEventID`（非 `Fetch`）、`SetAtomicAdd`/`DisableDmaAtomic`、SIMT `Simt::printf` 及 Scalar 写 GM / 950PR `SetCtrlSpr` 前调 `DataCacheCleanAndInvalid` |
| 多核归并偏差、`1 AIC:2 AIV` 争槽、尾核死锁或索引错位 | [多核所有权](mechanisms/multicore-ownership.md)、[索引归属](mechanisms/index-address-ownership.md) | 核对 `GetSubBlockIdx`、`(blockIdx, subBlockIdx)` 槽位、`CrossCore*` mode 0/1/2/4 与消费流水，及硬件 `SyncAll` 禁尾核早退 |
| 归约/池化(`ceil_mode`)偏差、尾块矢量归约 `SetMaskCount` 污染或 950PR 传 0 | [归约与池化](operators/reduction.md#自适应平均池化的小窗口对照)（尾块联查 [尾块状态](mechanisms/tiling-tail-state.md)） | 核对 `ceil_mode` 有效交集除数、尾块 `SetMaskCount→SetMaskNorm`、`WholeReduce*` 256B 分块、`Duplicate uint8_t` 及 950PR `count>0` 守卫 |
| `Sort32`/`MrgSort` `-NaN`/tie 顺序、双输出 `(value, index)` 逆序配对或传 0 | [排序与归并](operators/sort-merge.md) | 核对 `-NaN`/tie 稳定性、`value`/`index` 须用向量化 `CreateVecIndex`+`Gather`/`GatherMask` 同步反转（禁标量循环）及 950PR `repeatTime>0` |
| Log/Atanh 近零误差突增，输出变零 | [近零逐步对照](mechanisms/accumulation-order.md#atanh-近零的逐步对照) | 保存 `x`、舍入后的 `1±x` 和输出，区分输入量化、加法吞没与函数近似 |
| 多项式未选分支污染出 NaN，或 Exp/Cosh 有限与 Inf 交界失配 | [未选分支](mechanisms/special-values.md#未选分支也可能污染结果)、[分类边界](mechanisms/special-values.md#有限与-inf-分类边界) | 分别保存两支类别排查 `0*NaN` 传播；在相邻可表示值上核对变换、Exp 与乘法 |
| 分块 Norm 局部正常，合并统计或分母错误 | [状态更新时序](operators/normalization.md#统计状态的原地更新时序)、[迭代预算](operators/normalization.md#倒数与开方的迭代预算) | 用两不等长异均值块核对旧/新状态，统计闭合后再查近似分母 |
| Softplus 后段重复/极负归零，或 SIMT/RegBase 仅单实现通过 | [Softplus 案例](operators/softplus-v2-grad.md#按残余症状进入案例)、[跨实现对照](mechanisms/algorithm-parameter-contract.md#跨实现的小量放大对照) | 分别进入 repeat/mask 或 subnormal 支路；核对跨实现真实分派与中间量 |
| 融合算子逐元素通过、只有 bias 超差，或主尾列类别分叉 | [GRU bias 案例](cases/thnn-fused-gru-bias-reduction.md) | 保留归约前未收窄值，核对当前参考的求和语义、主尾列与合并层级 |

GRU 等历史案例先匹配当前需求与参考版本；要求已改变时，借鉴观察方法，不照搬旧求和树。修复后出现新的分段漏写时，再查[可变计数副作用](mechanisms/tiling-tail-state.md#可变计数被消费后续输出漏写与清零不完整)。

快速验证的范围与退出条件见 [SKILL 四步调试闭环](../../SKILL.md#四步调试闭环)，实验及系统定位的操作方法见 [diagnosis](../diagnosis/index.md)。伴随知识查询能力（`ascendc-api-knowledge-query` / `knowledge-query` / `runtime-api-knowledge-query`）与本目录子卡**互补非替代**：前者核实 API 签名、参数单位与文档规格，本目录沉淀跨代硬件约束、分形/步长陷阱与持久状态契约；若外部查询未命中具体底层约束，立即回查本目录对应子卡正文，禁止对 CANN SDK、`opp/built-in` 或技能目录执行 `glob`/`find`/`grep -r` 遍历。经验中的 CANN/NPU 或输入条件只覆盖正文明确说明的范围。

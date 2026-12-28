---
type: Mechanism
title: Cast、舍入与中间精度
description: 通过转换前后位模式和局部对照，区分舍入、整数表示丢失、过早降精度与存储覆盖。
tags: [Cast, 舍入, 中间精度, 整数表示]
---

# Cast、舍入与中间精度

## [快速排除]

- **何时读**：低精度/超越函数或倒数开方（`Exp`/`Ln`/`Log`/`Div`/`Sqrt`/`Rsqrt`/`Acos`/`Asin`/`Atan`）超差、次正规数冲零（FTZ）、`fp→int` 溢出饱和/回绕、`0*NaN` 选路、`Compare+Select` 多 repeat 错选（含 8KB UB 预留），或 `Cast`/`RoundMode`/双重舍入偏置时查阅。
- **读完能决定什么**：锁定 Arch 3510 `SpecificMode`/`Config` `0-ULP`/`FTZ_FALSE`、指令级 `Exp` FTZ vs `Mul` 保留次正规数、Memory vs `Reg::Cast` `SAT`/`NO_SAT`、`Acos`/`Asin`/`Atan` 精度带、`Select` 模式 1/2 与 8KB UB 约束及单步 `CAST_RINT`。
- **何时无需读**：异常为整块地址错位、全零漏写或纯整型索引/同步错误且不涉及浮点舍入、超越函数或 `Select` 掩码时直接跳过本卡。

## 高频跨代硬件与 API 契约核对

1. **Arch 3510（`__NPU_ARCH__ == 3510` 等）高精度与 `FTZ_FALSE` 完整契约**：
   - 默认模式 `INTRINSIC` 遵循编译器 `--cce-ftz`（默认 `true`，将 subnormal 冲零）；
   - **`Exp`/`Ln`/`Log`/`Log2`/`Log10`/`Reciprocal`**：最高 **`PRECISION_1ULP_FTZ_FALSE`**（`AscendC::Reg::*` 使用 `*SpecificMode{mrgMode, algo}`；`Reciprocal` 仅 Memory 接口提供 `ReciprocalConfig{algo}`，无 `SpecificMode`）；
   - **`Div`/`Sqrt`/`Rsqrt`**：最高 **`PRECISION_0ULP_FTZ_FALSE` 严格仅支持 `float`**（`half` 最高为 `PRECISION_1ULP_FTZ_FALSE`）；`AscendC::Reg::Div`/`Sqrt` 使用 `DivSpecificMode{mrgMode, precisionMode, algo}` / `SqrtSpecificMode{mrgMode, precisionMode, algo}`（`precisionMode=true`），Memory 接口使用 `DivConfig{algo}` / `SqrtConfig{algo}`，而 **`Rsqrt` 无 `SpecificMode` 结构体**（仅 Memory `AscendC::RsqrtConfig{algo}`）。注意：`Sqrt`/`Rsqrt` 的 `0ULP` 仅提供 `FTZ_FALSE`（且 `Sqrt` `FAST_INVERSE`/`PRECISION_0ULP_FTZ_FALSE` 在 `float` 输入 `> 8.507e37` 时输出 `0`），而 `Div` `0ULP` 同时提供 `FTZ_TRUE`/`FTZ_FALSE`。
2. **指令级 `Exp` FTZ vs `Mul` 保留次正规数（严禁误判“硬件无法表示”）**：
   - NPU 的 FTZ 是指令级而非向量单元整体限制：`Exp` 对落入 subnormal 窗口的输出（FP32 `z ∈ (-104, -87.3)`）默认冲零，而 **`Mul` 对 subnormal 输入与输出均正确保留**；
   - 需保留 subnormal 时优先启用对应指令的 `FTZ_FALSE` 模式（或按规格允许做数学等价的数值稳定性改写），**不得笼统宣称“硬件不支持 subnormal”**；申请 1-ULP 容差豁免前必须先逐元素比对 FP32 中间值排除实现或模式误差。
3. **Memory `AscendC::Cast` vs Reg `AscendC::Reg::Cast`（`SatMode::SAT` / `NO_SAT`）**：
   - Memory `Cast`（`vconv`）在 `fp → int` 溢出时**恒饱和**到目标整型最值（`INT_MAX`/`INT_MIN`），`RoundMode` 仅管小数舍入不管溢出；
   - Reg `AscendC::Reg::Cast`（`CastTrait.satMode`）同时支持 **`SatMode::SAT`** 与 **`SatMode::NO_SAT`**（由 `SetCtrlSpr` 的 `CTRL[60]`/`CTRL[59]` 控制：`CTRL[60]=0` 时由指令 `satMode` 决定；`CTRL[60]=1` 时 `CTRL[59]=1` 全局非饱和截断回绕低位、`CTRL[59]=0` 全局饱和；注意 `SetCtrlSpr` 须在 `SIMD_VF` 外调用）。若与 CPU/NumPy `astype(int32)` 回绕（UB 常得 `INT32_MIN`）分叉，须先核对算子契约要求的饱和语义再决定对齐 golden 或钳制输入域。
4. **`Compare` + `Select` 防 `0*NaN`、`VSEL_CMPMASK_SPR` 多 repeat 与 8KB UB 预留**：
   - 用 `mask*a + (1-mask)*b` 时未选支 `NaN`/`Inf` 会经 `0 * NaN = NaN` 污染结果，应改用 **`Compare` + `Select`**；
   - `Select` 模式 0（`VSEL_CMPMASK_SPR`）有效位仅 `256/sizeof(T)` bit（FP32 为 64 bit）且多 repeat 反复复用第 0 块掩码——多 repeat 须用 **模式 1（`VSEL_TENSOR_SCALAR_MODE`）** 或 **模式 2（`VSEL_TENSOR_TENSOR_MODE`）**。**Atlas A2/A3（及 310P AI Core）使用模式 1/2 必须预留 8KB UB 临时空间**；而 Ascend 950PR/DT 仅在不传 `mask` 的高维切分重载下占用 8KB UB（显式传 `mask` 及前 n 个数据重载不占 8KB UB）。
5. **`Acos`/`Asin`/`Atan` 精度带与单步 `CAST_RINT` 防双重舍入**：
   - `Asin`/`Acos` 以 **`|x| = 1/√2 ≈ 0.7071f`** 分界转半角/余角缩减（警惕 `Acos` 在 `x→+1` 处 `π/2 - Asin(x)` 相消损失）；`Atan` 在 `(0, tan(π/8) ≈ 0.4142)` 采用泰勒近似，高严格度容差下须核对临界带截断误差；
   - 量化/取整应采用单步 FP32 `CAST_RINT`（四舍六入五成双；`CAST_NONE` 在有精度损失时等价 `CAST_RINT`），严禁经 `FP32 → half → int8` 引入双重舍入（如 `100.51 → 100.5 → 100` 错成 `100` 而非 `101`）。

阶梯状误差、半 ULP 差异或只在 dtype 边界失败，可以提高 Cast 候选优先级，但不能直接确认 RoundMode。先保存 Cast 前后的值和位模式，确认首次信息损失是否确实发生在该边。

## 区分实验

1. 固定 Cast 输入位模式，只切换目标版本和精确 dtype 组合明确支持的舍入模式或饱和模式。
2. 样本同时包含正负非整数、tie 两侧、范围边界（含 subnormal 窗口与整型溢出点）、正负零和当前接口允许的特殊值。
3. 对每种模式事先计算预测位模式，并确认构建产物采用了修改后的调用。
4. 增加一个完整 repeat 与一个 tail，防止把 mask 或有效长度错误误判为舍入差异。

先列出整条计算链的显式和隐式 Cast，标记第一次缩窄位置。最终输出改成 FP32 但上游仍发生缩窄时，结果不会恢复；相反，中间 dtype 扩大后局部边界移动，才支持过早降精度候选。整数或索引进入低精度浮点前，要用位模式和可表示边界验证信息损失，不能假设“先转更宽浮点再转窄”会恢复已经不可表示的整数。

## 整数进入 FP16 的可表示性探针

不要写成“所有大于 2048 的整数都不能由 FP16 精确表示”。FP16 的有效二进制精度为 11 位：绝对值不超过 2048 的整数都可精确表示；超过后表示间距随指数增大，因此仍有部分整数可表示。例如 2048、2050 和 4096 可精确表示，而 2049、4097 不可精确表示。负值按相同间距规律检查，不用单个正边界外推全部输入域。

用实际业务索引的最小值、最大值和边界邻点做 `integer -> FP16 -> wider/integer oracle` 往返探针，同时保存输入整数、FP16 位模式、回读值和首次碰撞的两个整数。若约定要求逐个整数精确，地址、计数或索引运算应保留整数表示，不能靠容差掩盖碰撞。

`integer -> FP32 -> FP16` 仍受最终 FP16 间距限制，不能绕过窄化；而较大整数在 FP32 中也可能先丢失低位，所以“先转 FP32”不是通用修复。具体 Cast 重载、舍入模式和 dtype 组合是否受当前产品支持必须查询对应版本 API 页；缺少权威证据时保持 UNKNOWN。

## int32 转 FP32：同为四字节也可能丢失整数低位

FP32 有 24 位有效二进制精度：绝对值不超过 `2^24` 的整数都可精确表示，超过后只有部分整数可表示。在最近偶数舍入的数值模型中，`16777217 → 16777216`，但 `16777218` 仍可精确表示；负数按相同间距检查。同为四字节、转换后范围没有溢出，或模式名称含 `NONE`，都不能证明信息无损。

当索引、计数或离散标签在转换后碰撞时，给实际业务范围加入相邻整数、`2^24` 两侧和正负对照，记录整数原值、浮点位模式及回读值。只在转换之后增大 dtype 无法恢复低位；若当前任务要求逐个整数精确，保留整数链作为对照，并核对实际调用支持的模式。这里的数值模型不替代目标 API 的运行结果。

需要一条已限定 profile 的输入、位模式和触发/control 例子时，按需查看 [整数进入浮点链：相邻整数碰撞](../cases/integer-float-collision.md)；它不外推当前任务的 Cast 重载或业务范围。

## 宽化 Cast：数值误差还是存储覆盖

若 FP16/BF16→FP32 后反而出现整段错值，或只有复用同一缓冲时失败，同时检查数值转换与目的区覆盖。`ReinterpretCast` 或另取一个不同 dtype 的 Tensor 视图不等于新分配；对连续有效的 `n` 个元素，源、目的所需字节数分别由 `n * sizeof(src_dtype)` 和 `n * sizeof(dst_dtype)` 计算，mask/repeat 路径还要展开各次真实读写区间。总容量足够与源数据在消费前未被覆盖是两个不同条件。

固定 Cast 文档提醒较短 dtype 转较长 dtype 时地址重叠可能导致错误；它不能被简化为所有重载、产品和输入范围均必然失败。先按当前 API 的地址重叠规则核对，再只将目的 Tensor 改为独立且容量足够的区域，保持源位模式、count/mask、stride 和 RoundMode 不变，比较 Cast 前后首个分叉。若独立目的区消除了错值且地址账本支持覆盖，提高存储候选；若仍失败，按当前支持重载及 Cast 前后位模式继续检查转换链和上游。改变布局同时改变了 tiling、对齐或调度时仍需排除混杂。

若目标写入已经覆盖尚未读取的源数据，调用之后增加 barrier 或更换 RoundMode 都不能恢复它。具体片内读写先后不从这张地址账本推断；生命周期与 alias 的其它分叉见 [Buffer 生命周期、绑定与别名](buffer-lifetime-alias.md)。

## 比例偏差与舍入配置

整数转 half 后出现固定倍率偏差时，先确认实际走普通 Cast 还是反量化路径，并记录当前 scale；不要按历史倍率直接修正。跨产品移植后 float→half 的误差方向改变，则分别核对重载、支持的 RoundMode 和真实配置，用正负半整数附近的样本比较转换前后值。接口被拒或枚举存在但组合不支持时，使用 `ascendc-api-knowledge-query` 查类型转换规则，不能用 ReinterpretCast 代替数值转换。

### 量化中间精度与参考结果

AscendQuant 的 float→int8 路径可能在内部先把输入、scale、offset 转成 half，具体过程使用 `ascendc-api-knowledge-query` 查所用量化重载。若比原 CPU 参考误差大，可以建立含 half 中间量的模型来找首次分叉；这个模型用于解释实现，不自动替代任务的验收基准。只有算子定义证明原基准有误时才更正，否则应修复计算路径。

“入口先量化到低精度 → 高精度求值 → 转回输出类型”也是一条待核对的数值路径，不自动代表项目要求或不可避免的误差下界。它与 golden 超差只说明两条路径存在差异，不能据此宣布口径错误或排除实现问题；按已确认定义构造独立局部参考，再检查实际路径的剩余偏差。

量化输出集中在最大值附近时，分别检查 scale 的解码值、量化前数值和实际饱和模式；不要直接调整 scale 的取整方向。动态统计、scale 与倒数混用等问题见[动态量化](../operators/dynamic-quant.md)，MX/E8M0 另见[精度模式](precision-mode-approximation.md#mxe8m0-边界)。

## 模式名称与 SIMT 转换

模式名称不是无损或实际生效的证明。CANN 9.1 Memory Cast 将有精度损失时的 CAST_NONE 解释为 CAST_RINT；当前 dtype、产品和重载是否允许仍须查询。AscendQuant 的部分可配置舍入路径还存在不支持的 roundMode 回退默认模式且不报错的说明；配置写进源码但结果不随之变化时，先核对组合表，再用 tie 两侧和边界值比较实际位模式，不直接判为编译器忽略配置。

SIMT 转换按精确函数查询，不把 Tensor Cast 的 RoundMode 表或 FP8 的特殊值规则套到 half、BF16、整数转换。对 half2、bfloat16x2 等打包类型，先展开真实分量并对齐输入输出位置，再比较每个分量的舍入、饱和和异常值；只有打包路径失败时，同时保留布局与数值两类候选。

## 判断规则

- Cast 前匹配、Cast 后稳定匹配另一已支持模式，才支持 RoundMode 候选。
- 仅范围外分叉优先检查溢出、饱和和转换约束。
- 扩大中间 dtype 有效、修改某项最终 Cast 设置无效时，可提升过早降精度候选的优先级；先核对各改动的实际范围与采用，不能据此排除最终转换另有问题。
- Cast 前已经分叉，只能说明更早已有可见差异，不能据此排除 Cast 自身另有错误或锁定上游根因。用已确认转换语义分别重放实际与可信参考输入，区分本段未解释的偏差及已有差异的放大或隐藏。

跨 FP16、BF16、FP32 或整数的 A/B 测试同时改变了表示范围、尾数和可能的实现路径，只能用于缩小范围。RoundMode 名称、枚举值、默认行为和 dtype 支持必须查询当前版本的精确重载；旧案例中的固定模式配对只作为待验证主题。

若小增量只在最终升宽前丢失，按需查看 [FP16 升精度：在首次信息损失前改变位置](../cases/fp16-promotion-boundary.md) 的首次窄化对照；仍以当前逐操作约定决定能否调整提升位置。

枚举值存在不代表某个重载、dtype 组合和产品支持它；编译通过也不能替代输出位模式验证。

Cast 的源目的重叠约束按目标产品与具体重载使用当前环境适用的 API 查询能力（如 `ascendc-api-knowledge-query`）或官方文档核实，涉及版本差异时再查对应单头文件或做最小对照。收口对齐 `SKILL.md` 步骤 4 尺度：先完成 **0 NPU 静态核查与本地脚本对齐语义计算**（核查相邻 `dtype`/模板分支，并将目标 `dtype` 舍入点、分段阈值与特殊值域代入源码算式验算），在最新构建产物上跑通原有相关测试；仅在原测试未覆盖所改路径等真实未覆盖风险时，补充**至多 1 批**有针对性的最小多轴隔离上板核验，不重复零增益测试或扫跑无关模式。

# 适用范围与限制

使用本 Skill 前先确认本页条件。任一条件不满足时，说明不支持的具体条件，不强行进入诊断流程。

## 适用范围声明

- soc：Ascend 系列 NPU 单机多卡（**触发不限代际**——本 Skill 的触发面按"Ascend 单机多卡通信异常"现象匹配，不限定具体芯片代际；验证基线与跨代际使用纪律见下「验证环境记录与移植指导」）。
- cann：CANN 9.0.0 是历史验证基线，不是仅允许该版本的门禁。实际使用核对构建与运行加载的版本/路径、所需公开API与引擎是否可用；版本不同本身不构成拒绝理由。历史工具链依赖下界 ≥8.5（runtime / ge-executor / metadef / asc-devkit / bisheng-compiler），具体工程要求以其声明与实际构建为准。
- bisheng：bisheng-compiler ≥8.5。
- op_class：HCCL 集合通信与点对点通信编排（AllReduce / Broadcast / Reduce / AllGather / ReduceScatter / Send / Recv / BatchSendRecv 等）及自研主机侧/设备 kernel 通信引擎的用户协议层。
- 诊断工具使用 CANN 标准安装路径下的 plog / msprof / msnpureport / hccn_tool / hccl_test / msaicerr。
- device id 约定（关键易错点）：区分三类编号域——① 用户可见逻辑 device id（受 `ASCEND_RT_VISIBLE_DEVICES` 裁剪后的 `0..N-1`，供 `aclrtSetDevice` / `aclrtGetDevice`、`aclrtMemSetAccess` 等 ACL 运行时接口及 `msprof` / `msaicerr` 使用，ACL 与 HAL 的编号域契约须按当前安装 SDK 头文件分别核对，避免对已内部重映射的 ACL 接口重复转换）；② 物理 chip / NPU id（供 `hccn_tool` / `hccl_test` 使用）；③ 驱动逻辑 device id（供 `msnpureport -d`、plog `deviceLogicId` 及 `halSqCqQuery` 等底层驱动/HAL 实体接口按驱动域编号寻址；设置 `ASCEND_RT_VISIBLE_DEVICES` 后，进程内 `aclrtSetDevice` 重映射的用户可见逻辑号与 `msnpureport` 所用的驱动逻辑号并不等价，具体容器与版本语义以现场 `--help` 为准）。只要契约 `editable_files`（或授权排查范围）包含主机侧运行时、传输层或动态符号封装（`dl_*_api`），必须核查是否存在硬编码 `devId = 0` 或未转换 `devPhyId` 的路径：应补全显式转换（如 `drvGetLocalDevIDByHostDevID` 或 `aclrtGetPhyDevIdByLogicDevId`），不得以单卡进程恰好为 `0` 而放行硬编码；当排查物理设备号级 P2P 使能或编号转换符号（如 `rtEnableP2P`、`drvGetLocalDevIDByHostDevID`）时，须用 `nm -D` / `rg` 进一步核查 `$ASCEND_HOME_PATH` 下的底层运行时与 HAL 库/头文件（`libruntime.so`、`libascend_hal.so` 及对应 `runtime` 头文件），绝不可仅查 `libascendcl.so` 就断言底层无此符号或无法转换。接口报参数无效或驱动内部错误（如 `507899`，其文档定义为内部驱动错误，须结合伴随日志区分调用参数/编号域误传与底层驱动故障）时，逐阶段核对物理分配、虚拟地址映射、访问权限设置到通信初始化各调用所需的编号域契约。对照见 [INDEX.md](INDEX.md) 工具索引与 [rank-localization.md](method/rank-localization.md)。

## 验证环境记录与移植指导

核对 950/910B 架构与通信引擎支持范围时，按[知识访问说明](knowledge-access.md)使用[知识检索脚本](../scripts/comm_knowledge_query.py)，以现场芯片指定 `--platform`。

适用性分三层，使用前按层核对：

1. **触发层（不限代际）**：触发面按"Ascend 系列 NPU 单机多卡通信异常（HCCL 集合通信/MC2 通算融合调用域）"现象匹配，非 910B1 独占——其他 Ascend 代际的同类现象现场同样进入本 Skill 流程。
2. **验证基线层（verified_on）**：soc=Ascend 910B1；cann=9.0.0。本 Skill 的症状分流表、共存边界判定规则（B1/B2）、rank 定位方法与修复模式，在 112 例真实 910B1 单机多卡异常现场（9 类异常，含修复后真机数据级校验回归）上采集、验证并多轮迭代。该基线是**已验证事实的覆盖范围声明**，不反推其他代际不可用。
3. **移植指导层（其他 Ascend 代际，如 Ascend 950 / Atlas A3 系列）**：诊断方法论（症状分流 / 异常 rank 定位 / 决策树）与六类诊断工具用法可按类别迁移，但旧基线不能证明当前环境已验证。工具输出格式、日志路径、错误码和选项可能随版本漂移；按[知识访问说明](knowledge-access.md)检索固定版本知识卡、核对其官方来源及现场工具 `--help`，记录实际版本与输出。知识未覆盖或证据不足时标记未知，不通过推测补造结论。

## 不适用边界

- 纯硬件故障排查（掉卡、器件损坏、供电/温度告警）：按硬件运维流程处理。本 Skill 仅在通信证据指向硬件疑似（ECC / SVID / HWERR 等）时，给出转硬件排查的建议路径，不替代硬件诊断。
- 单卡、非通信类问题：算子数值精度、性能调优不在范围内。
- 非 Ascend 平台（如 CUDA/NCCL 体系）：工具链与判定规则均不适用。

## 结论边界

- 诊断结论只覆盖本次现场证据（日志 / plog / 退出码 / 源码）能支撑的范围；判定要件不满足时输出「证据不足 + 待采集清单」，不推测。
- 仅基于本次现场证据给出结论；未实际复验时，不声称已完成验证。
- 静默无报错的现场（stderr 为空、无超时/原语报错行）不等于无异常——编排层超时兜底、数据级校验失败等非显式信号同样构成证据，见 [INDEX.md](INDEX.md) 症状分流表相应条目。

## 跨域转诊边界（可选，用于多领域编排代理）

- **独立模式保持不变**：直接调用本 Skill 时，仍按 [SKILL.md](../SKILL.md#5-把结论讲给用户听) 交付完整七节报告与三态验证结果（`PASS` / `FAIL` / `UNVERIFIED`），无需输出编排转诊字段。
- **跨域转诊（C1）**：仅当本 Skill 作为 `multi_card` 域被上层多领域编排代理调用时输出 `next_route` 字段，且仅使用标准小写枚举：`compile` | `runtime` | `aicore` | `multi_card` | `precision` | `null`（严禁填写 Skill 名称如 `tool-compile-debug` 或 `Tiling` 等非标准标签）。当新增证据证实根因完全位于多卡通信之外时，立即停止通信侧修改，保留已采集原始证据，并按以下映射输出目标域：

| 经证据证实的域外/域内情形 | `next_route` | 处理动作 |
|---|---|---|
| 单卡前端编译/链接失败，未进入多卡通信流程 | `next_route: compile` | 停止通信侧修改，保留编译日志与原始证据 |
| 单卡本地 Host Runtime 异常（无跨卡/多 PE 通信参与） | `next_route: runtime` | 停止通信侧修改，转单卡 Runtime 排查 |
| 单卡纯 AI Core 算子核内故障（非通信/通算融合） | `next_route: aicore` | 停止通信侧修改，转 AI Core 域 |
| 通信流、通知槽、搬运对齐与跨轮状态均已验证通过，仅余纯浮点舍入精度差异 | `next_route: precision` | 停止通信侧修改，保留全部通信验证与数值证据 |
| 根因仍属多卡通信域内（含补丁就绪未回放或证据未闭环） | `next_route: null` | 保留本域内结论与下一步补采/验证项 |

- **四态交付语义（C2）**：受上层编排代理调用时可采用四态结论（`PASS` / `FAIL` / `UNVERIFIED` / `UNRESOLVED`）：`UNRESOLVED` 表示根因或证据链尚未闭环、仍需补采或转诊；`UNVERIFIED` 表示诊断或修复补丁已就绪但尚未完成目标设备实跑回放。

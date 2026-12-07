---
name: tool-comm-debug
description: 排查与修复 Ascend/CANN 单机多卡、多 PE 通信及通算融合故障，覆盖 HCCL、Hcomm、SHMEM、HyBM、CCU、HIXL、CPU_TS/AIV 和自定义 Ascend C。触发：卡住（hang）或超时、单 rank 先报错、跨卡建链/P2P/资源快照装载/通道初始化返回非零错误码、跨模块 POD/控制表 ABI 不一致、CCU 事件死锁、参数回退、微码错误或确定性归约异常、正常退出但数据错误或跨轮状态异常、原生 ACLNN/MC2/MoE 融合失败。仅提供相关日志或源码、未提及“多卡通信”时也适用。不触发：非 Ascend 平台、没有跨卡或 PE 通信的单卡纯计算、环境安装、无正确性问题或挂起报错的纯性能调优。
license: CANN-2.0
metadata:
  version: "1.1.0"
---

# 多卡通信排查与修复

从用户提供的源码、症状、退出码或日志开始，定位最早出错的一侧、等待位置或首个错误数据。
诊断任务交付原因和证据。获准修复时，完成最小修改，按公开输出契约验证真实设备结果。

## 1. 确认现场与排查范围

- 从入口脚本、公开配置及 `INPUT_DIR`、`META_FILE`、`OUTPUT_DIR` 解析本次输入输出位置，只访问授权目录。[产物定位边界](references/fix/common-constraints.md#产物定位边界)
- 离线使用当前工程、已配置的 SDK 和驱动。复用可信环境摘要，有缺项或矛盾时，用现场 `npu-smi`、版本文件和构建配置核对实际构建与加载路径。[适用范围](references/applicability.md)
- 区分进程可见的用户逻辑号、物理卡号和驱动逻辑号，按接口声明追踪每次转换的来源与返回码。
- 默认用 `core` 从日志和源码定位并验证。需要多卡链路或 Rank/Stream 依赖分析时选 `full`。证据不足时，明确哪项补采可以区分当前候选。

## 2. 按症状定位

### 卡住、超时或接口报错

保留各 rank 的退出码、首个非零返回码、stderr/stdout 关键行及最后完成的动作。对大日志先定位命中行，再读相邻上下文。
plog 取自本次配置或已提供的授权快照。对齐各 rank 的调用次序、参数、提交和完成状态，区分首错、等待和缺席侧。[症状分流表](references/INDEX.md)

- 跨卡建链、资源快照或通道初始化失败时，从首错接口追到调用方，核对设备号域、描述符和消费端返回码。
- 通知、队列或缓冲复用时，把每次等待对应到一次可达的发布，检查资源何时完成消费并可再次使用。[通知与实际资源](references/method/protocol-data-flow.md#通知与实际资源)
- 结合 `references/symptoms/<type>.md` 区分候选。工具结果与初判冲突时，按 B1/B2 规则复核异常类型、异常 rank、等待位置和根因。[边界判定](references/boundaries.md)

### 程序正常结束，但数值或跨轮状态异常

从公开输入追到设备计算、通信暂存、消费端和落盘输出，记录第一处偏差。[通信数据流与完整输出核查](references/method/protocol-data-flow.md)

- 按 rank 和轮次标明数据归属、生产者与消费者，核对通知、缓冲和累加状态在复用前的完成条件。
- 区分字节与元素，核对偏移、有效长度、覆盖范围和 dtype。涉及 AIV/MTE 尾部搬运时检查 GM/UB 对齐。[搬运对齐](references/method/aiv-transfer-alignment.md)
- 为实际输出记录路径、rank、轮次、dtype 和有效长度。定位时跟踪首个差异，验收时比较契约要求的全部输出。

### CCU 控制面、事件批等待与微码/图模式异常

按首错阶段核对协议与快照、参数回退、事件批次或异常指令。任务完成后发生偏差时，核对归约槽序、二维切片与图模式缓存。[CCU 排查方法](references/method/ccu-communication-debug.md)

### 原生 ACLNN / MC2 与 MoE

区分参数及 tiling 准备、设备提交和等待完成。跨 rank 对齐通信调用，再核查 Dispatch/Combine 的路由、尺度及跨流依赖。
某 rank 在准备阶段失败时，先解释该侧首错，再说明其他 rank 的超时。[原生融合链路](references/method/native-fused-operators.md)

## 3. 用工具回答具体问题

先写清要区分的候选，用 `rg` 定位目标函数或结构体，再按行读取声明、调用点和错误分支。
首轮定位通常控制在十次定向检索或读取内；取得首因定位证据后转入第 4 节做全量 `editable_files` 核查与修改，为构建和双卡实测留出时间。

初读日志或源码，一旦识别出通信栈（HCCL、Hcomm、CCU、SHMEM、HyBM、HIXL、URMA）、融合算子（`AllGatherMatmul`、`GatherMatmul`、`MatmulReduceScatter`、`MoeDistribute*`）、具体 API 或芯片（950、910B），在 `$ASCEND_HOME_PATH` 核对工程实际引用的公开头文件，同时用 [scripts/comm_knowledge_query.py](scripts/comm_knowledge_query.py) 定向检索一次 cannbot-knowledge。优先将当前已加载 `SKILL.md` 同级的 `scripts/comm_knowledge_query.py` 设为 `SKILL_Q`；未获知该路径时再按下方顺序定位，并将示例关键词和平台换成现场值。

```bash
SKILL_Q=""
_d="$PWD"
while [ "$_d" != "/" ] && [ "$_d" != "$HOME" ]; do
  [ -f "$_d/.agents/skills/tool-comm-debug/scripts/comm_knowledge_query.py" ] && { SKILL_Q="$_d/.agents/skills/tool-comm-debug/scripts/comm_knowledge_query.py"; break; }
  _d=$(dirname "$_d")
done
[ -n "$SKILL_Q" ] || [ ! -f "${OPENCODE_CONFIG_DIR:-${XDG_CONFIG_HOME:-$HOME/.config}/opencode}/skills/tool-comm-debug/scripts/comm_knowledge_query.py" ] || SKILL_Q="${OPENCODE_CONFIG_DIR:-${XDG_CONFIG_HOME:-$HOME/.config}/opencode}/skills/tool-comm-debug/scripts/comm_knowledge_query.py"
[ -n "$SKILL_Q" ] || [ ! -f "${CLAUDE_CONFIG_DIR:-$HOME/.claude}/skills/tool-comm-debug/scripts/comm_knowledge_query.py" ] || SKILL_Q="${CLAUDE_CONFIG_DIR:-$HOME/.claude}/skills/tool-comm-debug/scripts/comm_knowledge_query.py"
[ -n "$SKILL_Q" ] || SKILL_Q="$HOME/.agents/skills/tool-comm-debug/scripts/comm_knowledge_query.py"
"${CANNBOT_PYTHON:-python3}" -B "$SKILL_Q" search --query "HcommBatchModeEnd" --platform 910b -k 4
```

首轮限 `1 search + <= 2 read`。从结果中选 1–2 张直接命中的卡，对每张执行 `"${CANNBOT_PYTHON:-python3}" -B "$SKILL_Q" read --card "<path>" --max-lines 120`。禁止用裸 `ls` 或全树 `grep -rn` 遍历 `knowledge/`。输出以 `NO_EXTERNAL_KNOWLEDGE_MOUNTED` 开头或命中数为 0 时，立即转用 `$ASCEND_HOME_PATH` 头文件和内置 `references/`。[知识访问说明](references/knowledge-access.md)

- 用卡片核对 950/910B 架构、`Drain` / `quiet` / `Commit` 各自覆盖的完成域、批量与立即提交语义，以及算子 tiling 和路由约束。核对 `platforms`、`status`、`updated_at`，在报告第 5 节引用实际读过的 `knowledge/...` 卡片路径。
- 精确 C/C++ 声明以本次构建使用的 `$ASCEND_HOME_PATH` 公开头文件为准。旧卡或草稿与已安装 SDK 声明冲突时，采用安装版本的声明。沿当前工程源码确认调用路径，用现场设备日志和退出码确定实际运行行为。
- 现有日志留有明确缺口时，查 `references/tools/<tool>.md`，选用 msprof、msnpureport、hccn_tool、hccl_test 或 msaicerr，并用 `timeout` 限时。
- 复用本次会话已确认且未受修改影响的证据。判断某个分支是否执行，要有当前调用参数、日志或运行结果支撑。

## 4. 把修复做到能验证

落码前完整阅读[八项修复约束](references/fix/common-constraints.md)，按证据选读[修复索引](references/fix/INDEX.md)。
只在 `editable_files` 内修改和调试。保留要求的设备引擎、计算、同步、全部 rank 和轮次，以及受保护的输入、golden 和判定脚本。

**可见性隔离与真实跨卡 P2P**

当 `ASCEND_RT_VISIBLE_DEVICES` 使各进程的本地用户 `devId` 从 `0` 重映射，且 `aclrtDeviceEnablePeerAccess` 因本地用户号冲突报错时，跨卡 peer 使能必须实际执行，严禁条件跳过或空操作。
检查 `editable_files` 中主机 runtime 与传输封装是否存在硬编码 `devId = 0`，核实物理号到本地号转换（如 `drvGetLocalDevIDByHostDevID`）、`dl_*_api` 动态符号封装及 `$ASCEND_HOME_PATH` `libruntime.so` / 头文件声明。按接口签名核对每个参数的编号域：如 `rtEnableP2P(localUserId, remotePhyId, flags)` 本端传本地用户号 `deviceId_`、对端传物理卡号 `remotePhyId`，自环判重比较双方物理卡号。
逐一核查 `editable_files` 中全部兄弟内存段和通道实现，包括 VMM、DRV、ACL 及基类，同步校验导出端物理卡号与描述符协议版本，向上传播失败码。

**跨模块 POD、控制表与消费端**

- 修改 `pkg_inc/` 或 `include/` 公共头副本时，对照 `$ASCEND_HOME_PATH` 安装头（`diff -u`）与固定 wire 生产端契约，对齐结构布局、有效回调 `typedef` 名称并移除已删除的旧回调，同步更新调用点与控制槽枚举；无关 `typedef` 与枚举仅在 SDK 未删除或改名时保留。
- 提供 `extern "C"` 接口的公共头保持纯 C，仅包含声明所需的 C 头文件；`static_assert` / `offsetof` 布局检查放在 `.cc` / `.cpp` 实现中。
- 同时核对 wire 生产端写出的 ABI 版本常量与快照消费端接受的版本常量。按生产端和 SDK 契约对齐字段布局与版本检查；生产端版本固定时，消费端须按该版本解码。
- 逐一审查全部 `editable_files`，从共享头追到每个快照装载器和通道/消费端 `.cc`。读取字段前校验 ABI 头的版本、魔数与大小，解引用前检查空指针和哨兵值，使用通道前确认远端缓冲与资源就绪，分发前检查槽位上下界。沿调用链确认装载、初始化和消费的非零错误码传回调用方。
- 判定受影响调用链上的 `editable_files` 无需修改前，按[八项修复约束](references/fix/common-constraints.md)完成对应伴生路径核查；涉及设备侧 RMA、传输分支或核内搬运时，同步核查设备引擎 pipe 与 UB 暂存区间。

**按构建时长和可用资源安排验证**

预计构建耗时较长且任务要求文件报告时，可在启动编译前按指定报告路径起草七节内容，记录已有证据及待运行的验收判据。报告文件名以用户或工程约定为准。
运行 `build-project.py` / `build.sh` 时优先沿用工程默认并发设置，按环境取值时遵循工程与容器资源约束（见[修复通用约束](references/fix/common-constraints.md)）。

**用本次设备输出验收**

保留构建和运行命令自身的退出码，包括经 `tail` 等管道过滤日志的情况。确认输出由最新修改后的本次成功运行生成。
逐 rank、逐轮核对输出位置、长度、数值及异常遥测和残留控制标志。缺少比较器时，从公开语义和实际输入独立计算参考值，仅用于比较设备输出。
对修改涉及的长度边界和跨轮状态补测。构建与运行每次结束后，更新报告第 5、6 节实测证据、遥测结论与伴生核查依据，交付前清除待验证占位文本。

## 5. 把结论讲给用户听

报告开头用一两行写明实际构建、运行环境与证据来源，正文保留以下七节。引用关键文件、函数、rank 和日志行。

1. **异常类型**　使用 `communication-timeout`、`collective-param-mismatch`、`rank-group-mismatch`、`single-rank-block`、`stream-event-cycle`、`sync-imbalance`、`comm-operator-anomaly` 或 `composite`。证据不足时写候选与缺口。
2. **异常 rank**　区分出错侧、等待侧和缺席侧，附已有 pid/deviceLogicId 证据，标明未知项。
3. **等待点 / 卡死点**　定位到算子或函数。纯数值故障写明通信已完成，并给出首个错误输出或数据流位置。
4. **根因**　写明受损契约、触发条件与后果。仅当存在两个及以上可分别证实并独立修复的根因时归为 `composite`（单大根因涉及多文件仍按对应单型归类）；逐项注明涉事 `editable_files` 文件与符号职责，并给出未修改文件的核查依据。
5. **证据链**　每项结论关联源码行、关键日志或工具结果。实测后补入构建及各 rank 运行状态、数值比较与遥测证据。
6. **修复建议**　写清修改位置、恢复的机制、验证范围及遥测结论，分别列出通过、失败和未执行项。
7. **自评**　仅与明确授权的参考实现对照，说明一致程度与原因。未提供时写“未作参考实现对照”。

确认各 rank 有效参与、API 契约和 runtime 依赖均正常，且定位到内部 `comm-engine-protocol-fault` 后，停滞在 §1 填 `stream-event-cycle`，通信完成后数据损坏在 §1 填 `comm-operator-anomaly`。两者均在 §4 根因写明“用户引擎协议层（comm-engine-protocol-fault）”，说明具体的通知等待或数据损坏机制。[引擎协议故障](references/symptoms/comm-engine-protocol-fault.md)

## 6. 去哪里查细节

| 当前需要 | 阅读位置 |
|---|---|
| 确认平台、版本或设备编号域 | [适用范围](references/applicability.md) |
| 核对知识库位置、卡片适用范围与证据引用 | [CANN 知识检索说明](references/knowledge-access.md) |
| 按算子、API、通信机制或错误码查卡 | [知识检索脚本](scripts/comm_knowledge_query.py) |
| 从症状筛选候选、区分并存故障 | [总索引](references/INDEX.md)、[边界判定](references/boundaries.md) |
| 追踪数据归属与跨轮状态 | [数据流方法](references/method/protocol-data-flow.md) |
| 核查 CCU 通道、硬件事件、模板与图回放 | [CCU 通信排查](references/method/ccu-communication-debug.md) |
| 核查原生算子阶段、路由与融合数学 | [原生融合链路](references/method/native-fused-operators.md) |
| 确认工具命令、解释结果或选择替代工具 | `references/tools/` 中对应工具页 |
| 核查修复范围、兄弟分支和验收条件 | [公共约束](references/fix/common-constraints.md)、[修复索引](references/fix/INDEX.md) |

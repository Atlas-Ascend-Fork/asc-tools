---
name: tool-comm-debug
description: 定位或修复任何 Ascend/CANN 多卡、多 PE 通信及通算融合故障时，首步加载 tool-comm-debug。覆盖 HCCL、Hcomm、SHMEM、HyBM、CCU、HIXL、CPU_TS/AIV、自定义 Ascend C 与 ACLNN/MC2/MoE。触发：卡住（hang）、超时、单 rank 先报错，跨卡建链、P2P 使能、资源快照装载或通道初始化失败，跨模块 POD 与控制表 ABI 不一致，CCU 事件死锁、执行路径回退、微码或确定性归约异常，以及正常退出但数据错误、跨轮状态残留或融合算子结果偏差。按 rank 对齐首错、等待点和设备输出，追踪生产端到消费端的首个差异。仅提供相关日志或源码、未提及“多卡通信”时同样首步加载。不触发：非 Ascend 平台、没有跨卡或 PE 通信的单卡纯计算、单卡纯编译或单卡本地 Host Runtime 异常、环境安装、无正确性问题或挂起报错的纯性能调优。
license: CANN-2.0
metadata:
  version: "3.1.0"
---

# 多卡通信排查与修复

从用户提供的源码、症状、退出码或日志开始，定位最早出错的一侧、等待位置或首个错误数据。
诊断任务交付原因和证据。获准修复时，完成最小修改，按公开输出契约验证真实设备结果。

## 1. 确认现场与排查范围

- 从入口脚本、公开配置及 `INPUT_DIR`、`META_FILE`、`OUTPUT_DIR` 解析输入输出位置，只访问授权目录；开局锁定全量在范围文件（若有 `repro/contract.json` 核对 `editable_files`，或盘点 `repro/project/` 与用户提供的源码/日志清单）。[产物定位边界](references/fix/common-constraints.md#产物定位边界)
- **工作区内一律只传相对路径（硬红线）**：调用 `read`/`write`/`edit` 访问工作区文件时，覆盖工具默认绝对路径提示，`filePath` **一律传相对路径**（`input.json`、`repro/contract.json`、`repro/project/...`、`result.md`），**严禁以 `/` 开头手写或拼接长绝对路径**（单字符拼写误差即触发越界判废；仅当工具对相对路径实际报错时，原样复用工具输出的 `$PWD`，严禁手写拼接）；仅 `<skill_files>` 参考卡允许传其给定路径，工作区外系统/SDK 路径（`/tmp/...`、`/usr/local/Ascend/...` 等）改用只读 shell `rg`/`sed`。归档解压、临时脚本及本地构建放工作区 `.tmp/` 并用相对路径访问（禁 `/tmp/...`）；`result.md` 定稿合并为 1–2 次编辑。
- 全程离线（含环境核查），禁止任何网络探测或下载命令。只读诊断直接从现场日志、版本文件与构建配置提取环境摘要，严禁以 `npu-smi` 等设备探测拖延 `result.md` 初稿落盘；仅在获准真机运行/核验时按需补齐设备映射。[适用范围](references/applicability.md)
- 区分用户逻辑号、物理卡号和驱动逻辑号，按接口声明追踪转换来源与返回码。默认用 `core` 定位验证；需多卡链路或 Rank/Stream 依赖分析时选 `full`。

## 2. 按症状定位

### 首步 L2 参考卡分派（工具调用第 2–6 步必做）

读完用户材料（若有 `input.json`、`repro/contract.json` 与首错日志先读）后，**第 2–6 步必读 1 张最匹配 L2 卡（不可跳过）**：直接按 `<skill_files>` 或相对当前 `SKILL.md` 的路径 `read` 最匹配 L2 参考卡（不遍历全目录）：

| 现场特征 | 立即读取的 L2 参考卡 |
|---|---|
| AIV/SIMT 队列算术与回绕、延迟提交/`sqSafeMode`/URMA CQ 轮询、子通信域/单例生命周期、配置项 optional/哨兵透传、C ABI 边界 | [生产不变量与边界清单](references/method/production-invariants.md) |
| HCOMM `CommEngine`×协议矩阵、建链/导出导入、屏障/Task Cache、`AICPU_TS`/`CPU_TS` 线程与通道实体 ABI（`asccom_res_entity_defs.h`/`hcomm_res_entity_defs.h`、`asccomm_runtime`/`asccomm_transport`/`c_adpt`）、Notify 分段表、`SqContext` 类型枚举或 AIV 软同步 | [HCOMM 引擎契约](references/method/hcomm-engine-contracts.md) |
| CCU 控制面/快照/POD-ABI/回调枚举、事件批等待、微码/图模式、HCCL 2D OmniPipe/Broadcast/Scatter 模板与切片计算 | [CCU 排查方法](references/method/ccu-communication-debug.md) |
| 自研引擎静默停滞/假成功/507034 或多阶段跨层独立故障 | [引擎协议故障](references/symptoms/comm-engine-protocol-fault.md)、[复合异常](references/symptoms/composite.md) |
| 原生 ACLNN、MC2/MoE（`op_tiling`/`op_kernel`/`mc2/`、`tiling`、UB/L1 或通信窗口预算）、dtype/bias 泛型特化、尾块对齐、多调用方联查或 Dispatch/Combine 路由 | [原生融合链路](references/method/native-fused-operators.md) |

### 卡住、超时或接口报错

保留各 rank 退出码、首个非零返回码、stderr/stdout 关键行及最后完成动作；大日志先定位命中行再读相邻上下文。plog 取自本次配置或授权快照，对齐各 rank 调用次序、参数、提交和完成状态，区分首错、等待和缺席侧。[症状分流表](references/INDEX.md)

- 跨卡建链、资源快照或通道初始化失败时，从首错追到调用方，核对设备号域、描述符和消费端返回码；通知、队列或缓冲复用时，把每次等待对应到可达发布并核对消费完成条件。[通知与实际资源](references/method/protocol-data-flow.md#通知与实际资源)
- 工具结果与初判冲突时，读 [边界判定](references/boundaries.md) 按 B1/B2 复核异常类型、异常 rank、等待点与根因；原生融合区分参数/tiling 准备、设备提交和等待完成，某 rank 准备阶段报错时先解释该侧首错再说明对端超时。

### 程序正常结束，但数值或跨轮状态异常

从公开输入追到设备计算、通信暂存、消费端和落盘输出，记录第一处偏差。[通信数据流与完整输出核查](references/method/protocol-data-flow.md)

- 按 rank 和轮次标明数据归属、生产者与消费者，核对通知、缓冲和累加状态复用前的完成条件；区分字节与元素，核对偏移、有效长度和 dtype，AIV/MTE 尾部搬运核查 [搬运对齐](references/method/aiv-transfer-alignment.md)。

## 3. 用工具回答具体问题

1. **`editable_files` 优先门禁、定向切片读与禁读冗余 Harness**：存在 `repro/contract.json` 时，只读诊断或 `editable_files <= 2` 先 `rg`/审阅全部 `editable_files`（`<400` 行完整通读；`>400` 行先 `rg -n` 直达报错符号/分支/入口函数并仅读定向 `<=200` 行切片，**严禁单次 `read` >250 行或连续 4–6 次线性翻页 800–1500 行大文件**，禁裸读 `hcomm_aiv_urma.h` 或单轮通读 ≥4 个大文件）；**授权 `repro-repair` 且 `editable_files >= 3` 或多阶段失败时，严禁开局通读全部文件，严格按第 2(b) 条单阶段增量读取与修改**。**`repro/contract.json` 已给出构建/运行命令时，严禁读取 `build-project.py`/`run-project.py` 或无关 harness/shim/example**（仅实际失败排障时再读）。全部 `editable_files` 审计完前，禁解压 `offline/*.tar.gz` 或巡检非可编辑源码树。
2. **分模式工具调用预算与执行次序（只读诊断 vs 授权 `repro-repair`）**：
   - **(a) 只读诊断模式（无改码权限）**：指定 `result.md` 时，确立主假设或完成 `editable_files` 首轮审计后，**最迟在第 18–20 次工具调用前**（且落盘前禁连续 >2 轮重推理）**立即用相对路径写出完整七节 `result.md` 初稿**。初稿前仅读主日志、`repro/contract.json`、至多 1 张 L2 卡、`editable_files` 及至多 1–2 个非可编辑断言/入口；**严禁**深读无关 harness/依赖树、解压 `.tar.gz`、运行 `npu-smi`/环境探测、`find /usr/local/Ascend`/`diff -u`、编译 `.tmp` 探针或调 `comm_knowledge_query.py`。未指定文件时按七节直接交付。
   - **(b) 授权 `repro-repair` 模式（改码并真机验证）**：**明确不适用 `#18–20` 初稿硬顶与 `>=22` 熔断**。`log/device.log` 已含明确失败阶段与返回码时，**严禁先跑修复前基线构建或运行、严禁自写/编译 `.tmp/*.cpp` 探针，并最迟在第 15 次工具调用前完成首处主根因落码与首阶段编译**。当 `editable_files >= 3` 或日志含 `>= 2` 个独立失败阶段（`st0..stN` / `STAGE_0..N`）时，严格执行**分阶段增量“单阶段闭环（修改 → 编译/快检）”**：每轮仅用 `rg -n` 读/改 `<=2` 个文件（`<=200` 行定向切片），跨文件符号/声明改动同轮原子同步并立即触发工程快构建/CPU 核验，**当前阶段编过/通过后再切入下一阶段**。**防 32K 推理上限硬门禁**：单轮严禁跨 `>1` 个失败阶段或同时综合 `>=3` 个大文件/全量模板做脑内仿真，用短动作轮次与编译器反馈替代长推理。**首过即写检查点与终验收尾**：首次编译与运行通过后（或耗时过半仍未全通过/修改受阻时）**立即先落盘完整七节检查点 `result.md`**；待全量验证入口（如 `run-project.py`）返回 0、全部输出/不变量核验通过且完成全部 `editable_files` 四维伴生审计无新增改码后，**立即就地更新完整七节 `result.md` 并退出**，严禁在无新增改码时重复跑第 2/3 次全量 NPU（严禁超时未写或仅留进度片段）。
3. **只读熔断器、有界探索硬顶与逐文件台账**：
   - **(a) 只读落盘后熔断器**：仅限只读诊断模式——若首稿 `result.md` 在 **第 `>=22` 次工具调用**（或历经 `>=2` 轮重推理）才写出，且已覆盖全部 `editable_files` 并给出清晰根因与源码/日志证据，**立即停止退出**，严禁继续发起可选 SDK `diff -u`、知识查询、归档查证或探针。
   - **(b) 落盘后非编辑探索硬顶（`<=4–6` 次）**：只读未熔断或修复验毕后，全部可选非编辑探索合计 `<=4–6` 次——至多 1 条单命令 `$ASCEND_HOME_PATH` 只读 `diff -u`、`<=1` 次 `comm_knowledge_query.py`、`<=2` 条定向归档查证（仅在全部 `editable_files` 审毕且仍有明确符号缺口时使用，禁解压 >1 个 `.tar.gz`）；只读首稿 `<20` 次且现场有预构建只读复现/sanitizer/CPU 校验入口时，可在该额度内至多跑 1 次有界（`timeout 30`）只读观测。
   - **(c) 逐文件台账与干净收尾**：完成四维伴生审计并**在 `result.md` 中逐条点名 `repro/contract.json` 的每个 `editable_files`**（写明具体缺陷/修复或实据排除依据，禁 `allto_all_matmul*` 等通配符略过兄弟文件）后，方可标“无需修改”或排除 `composite`（≥2 处独立缺陷即读 [复合异常](references/symptoms/composite.md)）；定稿合并为 **`<=1–2` 次 `edit`（禁 ≥5 次零碎微改）**，完稿即退。

- **禁随意判清与反过早降级**：严禁仅因日志未命中、运行期已通过（`returncode=0`）、局部算术成立、小输入未溢出或恰好取 `0` 就把任一未改动 `editable_file`（尤指内部 `.h`、公共 utils/tiling 头或兄弟算子）判“无需修改”。
  - **跨层枚举硬判定**：线程层（`ThreadEntity`/`HcommThreadSqContext`/`acquire_task_id`，要求 `HCOMM_THREAD_SQ_CONTEXT_TYPE_RTSQ`）混用通道层枚举（如 `HCOMM_SQ_CONTEXT_TYPE_UB_JFS`）属主动 ABI 缺陷，严禁以 `0 == 0` 误判无需修改。
  - **三条反过早判清**：(i) 凡 `editable_files` 已查实的契约/守卫缺陷（如对可选子资源无条件空指针校验），严禁因更早阶段崩溃未运行到该行而降级为次级/可选；(ii) 步进/索引/偏移用有符号 32 位 `int` 与 `uint64_t`/`u64` 混用属主动结构性窄化缺陷，严禁因小输入未溢出判清；(iii) 严禁因通用宏展开等价放过领域专用宏隔离，亦严禁因 `sizeof` 通过放过逐字段 `offsetof` `static_assert`；共享工具/tiling/公共头契约变更须联动审计 `editable_files` 全部兄弟调用方透传。
  - **判清前四维审计**：(1) **初稿落盘后**（未熔断时）对 `$ASCEND_HOME_PATH` 安装头执行单命令只读 `diff -u`；**无对应安装头时立即启用生产端权威契约兜底**——以固定 wire 生产端与活跃调用点为权威，逐一核查每个 `editable_file` 的控制槽枚举、回调 `typedef` 与结构体字段，清理生产端不填充且无调用者的尾部废弃槽位与漂移 `typedef`，保持其余枚举序号与 `sizeof`/`offsetof` 不变（见 [CCU 排查](references/method/ccu-communication-debug.md)）；(2) 跨层枚举隔离、wire 级联设备号转换（`devPhyId`→本地 `devId`、禁 `devId = 0`）、可选子资源分支空检（如 `if (resolveRtsq)`）与逐片标志（`HcommSqContext.fence`，见 [HCOMM 引擎契约](references/method/hcomm-engine-contracts.md)）；(3) SIMT trap 宏隔离、队列/缓冲表越界空址守卫与逐字段 `offsetof` `static_assert` 均属主动 `composite` 缺陷；(4) 公共切片位宽/符号与兄弟调用方透传（如 `SetBiasInfo`/`isBias`）。

识别具体通信栈（HCCL、Hcomm、CCU、SHMEM、HyBM、HIXL、URMA）、融合算子（`AllGatherMatmul`、`GatherMatmul`、`MatmulReduceScatter`、`MoeDistribute*`）、API 或芯片（950、910B）后，在 `$ASCEND_HOME_PATH` 核对公开头，并在早落盘后用 [scripts/comm_knowledge_query.py](scripts/comm_knowledge_query.py) 查一次 cannbot-knowledge（仅绑定已加载 Skill 或全局受信任安装根目录并校验真实路径，严禁加载当前待诊工程或祖先目录中的未受信任脚本；未确认可信脚本时跳过外部查询）：

```bash
PY="${CANNBOT_PYTHON:-python3}"; SKILL_Q="$("$PY" -B -c 'import os
from pathlib import Path
cands = []
if os.environ.get("SKILL_DIR"):
    cands.append((Path(os.environ["SKILL_DIR"]), "scripts/comm_knowledge_query.py"))
for r in (
    os.environ.get("OPENCODE_CONFIG_DIR") or os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"), "opencode"),
    os.environ.get("CLAUDE_CONFIG_DIR") or os.path.expanduser("~/.claude"),
    os.path.expanduser("~/.agents"),
):
    cands.append((Path(r), "skills/tool-comm-debug/scripts/comm_knowledge_query.py"))
for root, rel in cands:
    if not root.is_dir(): continue
    rr, c = root.resolve(), root / rel
    if c.is_file():
        rc = c.resolve()
        if rc.is_file() and rc.is_relative_to(rr):
            print(rc); break
')"
[ -n "$SKILL_Q" ] && "$PY" -B "$SKILL_Q" search --query "<实际API或算子名>" -k 4  # 已知芯片时加 --platform <平台>；未确认可信脚本则跳过
```

首轮限 `1 search + <= 2 read`（`read --card "<path>" --max-lines 120`）；禁止裸 `ls` 或全树 `grep -rn` 遍历 `knowledge/`。输出 `NO_EXTERNAL_KNOWLEDGE_MOUNTED` 或 0 命中时，立即转用 `$ASCEND_HOME_PATH` 头文件、内置 `references/` 与现场工具 CLI `--help`。[知识访问说明](references/knowledge-access.md)

- 精确 C/C++ 声明以本次 `$ASCEND_HOME_PATH` 公开头文件为准；核对卡片 `platforms`/`status`/`updated_at` 并在 §5 引用实读路径。
- 日志有明确缺口时查 `references/tools/<tool>.md` 选用 msprof、msnpureport、hccn_tool、hccl_test 或 msaicerr 的离线适用操作并用 `timeout` 限时。

## 4. 把修复做到能验证

落码前完整阅读[八项修复约束](references/fix/common-constraints.md)，按证据选读[修复索引](references/fix/INDEX.md)。若契约提供 `editable_files`，修改严格限于该清单内；未提供清单时限于授权工程范围。保留要求的设备引擎、计算、同步、全部 rank/轮次及受保护输入、golden 和判定脚本。

- **优先复用统一生命周期与校验入口**：快路径、图模式或旁路分支绕过工程已有的统一资源分配/生命周期或参数校验入口时，优先补齐前置必需字段并路由复用该统一辅助函数，避免在局部手写重复的资源操作或碎片化检查。
- **可见性隔离与真实跨卡 P2P**：`ASCEND_RT_VISIBLE_DEVICES` 重映射本地用户 `devId` 致 `aclrtDeviceEnablePeerAccess` 报错时，严禁跳过或空操作；检查硬编码 `devId = 0`、物理号转换（`drvGetLocalDevIDByHostDevID`）、`dl_*_api` 与实际 SDK 头/库，按签名区分本端用户号与对端物理号（如 `rtEnableP2P`），覆盖 VMM/DRV/ACL 及基类导出导入并传播失败码。
- **跨模块 POD、控制表与消费端**：修改 `pkg_inc/` 或 `include/` 公共头副本时对照安装头（`diff -u`）或按 §3 生产端权威契约兜底，审计全部 `editable_files` 并对齐布局、回调 `typedef` 与枚举，清理未填充/无调用者的尾部废弃槽位且保持保留枚举序号与 `sizeof`/`offsetof` 不变。`extern "C"` 头保持纯 C，C++ `static_assert` 放 `.cc`/`.cpp`；读取前校验版本/魔数/尺寸/空指针/槽位边界并传播非零返回码。
- **逐文件范围与分阶段编译**：未改动 `editable_file` 判清前必经 §3 四维审计与[公共约束](references/fix/common-constraints.md)四环核查（严禁凭运行通过直接跳过）；按 §3.2(b) 单阶段增量落码与原子同步编译（沿用工程默认并发），首过或耗时过半即写检查点 `result.md`，终验后就地更新。
- **模式区分与本次设备验收（只读诊断 vs 授权 `repro-repair`）**：只读诊断禁改码重编；授权 `repro-repair` 按 §3.2(b) 跳过修复前基线与 `.tmp` 探针——增量阶段用工程快构建/CPU 快检，最终用工程完整 NPU 入口（如 `run-project.py`）确认修复；**严禁为做修复前 A/B 对照而回滚已验证通过的工作区源码**（基线直接引用 `log/device.log`，源码须始终保持最新通过状态）。保留真实退出码（含管道），`returncode=0` 且产物来自本次运行；逐字段、逐 rank、逐轮核对结构化结果、精确队列/计数不变量（如头尾守恒）、未配置默认路径与越界回退默认值的一致性、头文件契约清理（含废弃声明与回调 `typedef` 同步）、遥测及 destroy/recreate 生命周期，缺比较器时独立计算 CPU 参考；对 `$ASCEND_HOME_PATH` 头文件或 `.so` 符号探测合计 `<=3` 条命令，受阻立即回到 `editable_files` 与头文件契约，归因“环境限制”前须隔离对照证实。

## 5. 把结论讲给用户听

报告开头用一两行写明实际构建、运行环境与证据来源，正文保留以下七节，引用关键文件、函数、rank 和日志行。

1. **异常类型**　固定使用 `communication-timeout`、`collective-param-mismatch`、`rank-group-mismatch`、`single-rank-block`、`stream-event-cycle`、`sync-imbalance`、`comm-operator-anomaly` 或 `composite`（真实 Ascend 多卡或引擎故障严禁写“八类均不适用”），并在同节并列写明底层机制域（如绕过统一资源生命周期路径、集合一致性、POD/ABI 契约错配、缓冲与同步协议等）：
   - **自研引擎协议层故障（`comm-engine-protocol-fault`）**：各 rank 有效参与、API 契约与 runtime 依赖均正常时，停滞填 `stream-event-cycle`，通信完成后数据损坏填 `comm-operator-anomaly`，并在 §4 写明“用户引擎协议层（comm-engine-protocol-fault）”及具体通知/缓冲机制。[引擎协议故障](references/symptoms/comm-engine-protocol-fault.md)
   - **单层非协议类缺陷**：单一引擎/头文件/tiling/ABI/宏契约缺陷填 `comm-operator-anomaly`。
   - **复合缺陷**：跨层或跨阶段存在 ≥2 个可独立触发的缺陷填 `composite`，并逐项列出各组成单类（含同步/并发分量 `sync-imbalance` 或 `stream-event-cycle`）；完成 §3 落盘后伴生审计前严禁排除 `composite`。证据不足时写候选与缺口。
2. **异常 rank**　区分出错侧、等待侧和缺席侧，附已有 pid/deviceLogicId 证据，标明未知项。
3. **等待点 / 卡死点**　定位到算子或函数；纯数值故障写明通信已完成并给出首个错误输出或数据流位置。
4. **根因**　写明受损契约、触发条件与后果；逐条列出全部 `editable_files` 涉事文件/符号职责及未修改文件的具体排除依据，并用 1–2 行基于实据排除相邻健康层（如已通过的基线阶段、HBM 或通信探针）。仅当存在 ≥2 个可分别证实并独立修复的根因时归 `composite`。
5. **证据链**　每项结论关联源码行、关键日志或工具结果；实测后补入构建、修复前后对照（基线取自 `log/device.log` 或实跑）、各 rank 状态、数值比较、遥测及边界核验证据。
6. **修复建议**　写清修改位置、恢复机制、验证范围及遥测，以三态（`PASS` / `FAIL` / `UNVERIFIED`）分列。授权 `repro-repair` 契约内验收全通过时，契约外宿主机运维项另列“适用范围与现场部署说明”，不得将契约外项或 `log/device.log` 已证实项标 `UNVERIFIED`（只读未执行项仍标 `UNVERIFIED`）。
7. **自评**　仅与明确授权的参考实现对照并说明一致程度；未提供时写“未作参考实现对照”。

独立使用保持上述七节报告与三态不变；受上层多领域编排代理按 `multi_card` 域调用时的跨域转诊（`next_route`）与四态交付（含 `UNRESOLVED`）见 [适用范围](references/applicability.md#跨域转诊边界可选用于多领域编排代理)。

## 6. 去哪里查细节

| 当前需要 | 阅读位置 |
|---|---|
| 确认平台、版本、设备编号域或可选跨域转诊边界 | [适用范围](references/applicability.md) |
| 核对知识库位置、卡片适用范围与证据引用 | [CANN 知识检索说明](references/knowledge-access.md) |
| 按算子、API、通信机制或错误码查卡 | [知识检索脚本](scripts/comm_knowledge_query.py) |
| 从症状筛选候选、区分并存故障 | [总索引](references/INDEX.md)、[边界判定](references/boundaries.md) |
| 追踪数据归属与跨轮状态 | [数据流方法](references/method/protocol-data-flow.md) |
| 核查 HCOMM 契约、生产不变量、CCU 或原生融合链路 | 见 §2 首步 L2 参考卡分派表 |
| 确认工具命令、解释结果或选择替代工具 | `references/tools/` 中对应工具页 |
| 核查修复范围、四环调用链伴生检查和验收条件 | [公共约束](references/fix/common-constraints.md)、[修复索引](references/fix/INDEX.md) |

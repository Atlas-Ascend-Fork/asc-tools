<!--
Copyright (c) 2026 Huawei Technologies Co., Ltd.
This document is licensed under the CANN Open Software License Agreement Version 2.0 (the "License").
-->
# HCOMM 引擎、协议矩阵与控制面/数据面契约（CANN 9.2.0）

核查 HCOMM 引擎-协议合法组合、建链/内存导出导入、有序屏障、AICPU Task Cache、AIV 软同步与 AICPU 部署门禁。精确签名以 `$ASCEND_HOME_PATH` 公开头文件为准。

## 1. `CommEngine` × 产品 × `CommProtocol` 真值表

`CommEngine`：`CPU(0)`、`CPU_TS(1)`、`AICPU(2)`、`AICPU_TS(3)`、`AIV(4)`、`CCU(5)`。
`CommProtocol`：`HCCS(0)`、`ROCE(1)`、`PCIE(2)`、`SIO(3)`、`UB_CTP(4, alias UBC_CTP)`、`UBC_TP(5, 不建议)`、`UB_MEM(6)`、`UBOE(7)`、`HCCS_ONLY(8, 一卡双DIE)`、`UB_RTP(9, alias UBG)`。

| 引擎 | 产品边界 | `HcclChannelAcquire` 支持协议 | 同步/下发关键链 | 引擎特有故障点 |
|---|---|---|---|---|
| **Host CPU** (`COMM_ENGINE_CPU`) | 950（Atlas 350 不支持） | 950：`ROCE`（`ChannelCreate` 另支持 `UB_CTP`） | Host 线程直驱（`thread=0`）：`EndpointCreate(HOST)`→`MemReg/Export/Import`→`ChannelCreate`+`GetStatus`；`ROCE` 走 `WriteNbiOnThread`/`ReadNbiOnThread`→`HcommChannelFenceOnThread`（需全局 Flush 时再接 `HcommFenceOnThread`）；`UB_CTP` 仅通道级 `ChannelDrain/ChannelFence`（不支持 `WriteNbi/ReadNbi/Fence`） | `ChannelNotifyWaitOnThread` 仅 `ROCE` 且 `timeOut>0`；`WriteNbi/ReadNbi` 仅 `ROCE`；`ROCE` 漏 `ChannelFence` 直接 `Fence` 写未落盘 |
| **Host CPU+TS** (`COMM_ENGINE_CPU_TS`) | Atlas A2 (910B，800I/300I/200I Box) | A2：`ROCE`、`HCCS`、`HCCS_ONLY` | Stream+Notify（`HcclThreadAcquire`/`WithStream`）；**A2/A3 强制成对 `HcommBatchModeStart/End`** | 漏配对/跨线程 `BatchModeStart/End` 挂死；对端窗口与本域 `HcclBuffer` 混用 |
| **AI CPU+TS** (`COMM_ENGINE_AICPU_TS`) | 950、Atlas A3 | 950：`UBOE`、`UB_CTP`、`UB_RTP`、`ROCE`（Atlas 350 无 `ROCE`）；A3：`ROCE`、`HCCS`、`HCCS_ONLY` | `HcclThreadAcquire`（不支持 `WithStream`）；`HcclEngineCtxGet/Create`→控制 Notify→`aclrtLaunchKernelWithConfig`→`HcommAcquireComm`→`BatchModeStart/End`→`ReleaseComm` | 部署门禁未过；控制/Channel Notify 混用假成功；成功路径漏 `BatchModeEnd` 二次卡死；控制线程误提数据面丢任务 |
| **AIV** (`COMM_ENGINE_AIV`) | 950；A3 仅超节点内；A2 仅单机 | 950：`UB_CTP`、`UB_RTP`、`UB_MEM`、`ROCE`（内存语义 `UB_MEM`） | Vector Core + 片上软同步（32B/flag）；`HcclThreadAcquire` **不支持** `AIV` | 见 §4；AIV 直驱 URMA 双方交换内存数不等建链失败 |
| **CCU** (`COMM_ENGINE_CCU`) | 仅 950PR&950DT | 950：**仅 `COMM_PROTOCOL_UB_CTP`**（**不支持 `UB_RTP`**） | `HcclThreadAcquireWithStream(CCU)`（`HcclThreadAcquire` 不支持）；`Loop`/`LoopGroup` + `Event`/`Notify` | 误配 A2/A3 或 `UB_RTP`；其余见[CCU 排查](ccu-communication-debug.md) |

**AICPU 部署门禁**：加载失败核查 ① 验签策略状态（通过当前 HDK 支持的只读查询或部署配置与加载日志核对 `custom-op-secverify-mode`，受管机严禁私自调用 `npu-smi set` 修改策略）；② `ascend_package_load.ini` 白名单；③ 算子 JSON `functionName` 与导出符号一致。

## 2. 控制面不变量

1. **`HcclRankGraphGetLinks`**：返回库管内存**禁释放**；同域重调可能令前次失效，须立即拷贝；选路以物理拓扑为准。
2. **Channel 建链与复用**：`HcommChannelCreate` 为惰性建链，须循环调用 `HcommChannelGetStatus(channels, num, statusList)`——**先查 `HcommResult` 返回码（非 0 为接口调用失败，不得读陈旧 `statusList`）**，成功后再查 `statusList[i]`（任一 `>= HCOMM_CHANNEL_STATUS_FAILED_INTERNAL` 即建链终止失败，全为 `HCOMM_CHANNEL_STATUS_READY` 方可发数）。`HcommChannelDesc.port` 禁与域监听端口冲突；`exchangeAllMems==false` 须填 `memHandles`/`memHandleNum`。`HcclChannelAcquire` 复用键 `commId+engine+remoteRank+channelProtocol`，同域禁并发。`CCU` 通道固定 4 个 Notify，`ChannelCreate` 最多交换 1 份 `memHandle`。
3. **内存导出/导入**：`memTag` 含 `\0` ≤256B（超长 `HCCL_E_PARA`）。950 上 `UB_MEM`/`PCIe` Endpoint **不支持 `HcommMemExport`/`HcommMemImport`**（打印 `not supported`）。同 Endpoint 重复 `HcommMemImport` 按引用计数复用，须等次配对 `HcommMemUnimport`。AIV 直驱 URMA 双方交换内存数须一致。
4. **Thread 隔离**：`HcclThreadAcquire` 仅支持 `CPU_TS`/`AICPU_TS`（`notifyNumPerThread∈[0,256]`）；`HcclThreadAcquireWithStream` 仅支持 `CPU`/`CPU_TS`/`CCU`。`Thread Notify`（rank 内）、`Channel Notify`（跨 rank）与 `Host↔AICPU 控制 Notify` 三域严禁混用。

## 3. 数据面屏障、并发与 AICPU Task Cache

1. **句柄禁并发**：同一 `ThreadHandle`/`ChannelHandle` 全生命周期禁多线程并发。
2. **`HCCL Buffer` 分块中转**：默认 200MB（可通过 `HCCL_BUFFSIZE` 配置）；异步通信前拷入 `HCCL Buffer` 防释放失效，分块上限须按实际可用本端/对端容量（`HcclGetHcclBuffer`/`HcclChannelGetHcclBuffer` 扣除偏移与方向布局）核算，超限须切块（AIV 须在 Host 多次 Launch）。
3. **批模式**：仅 950 支持立即与批模式；A2/A3 须同线程成对 `HcommBatchModeStart/End` 且 `batchTag` 一致。
4. **有序三元组（严格核对产品×引擎×协议）**：
   - `HcommChannelDrainOnThread`：等前序完成但不约束后续保序；**950 `Host CPU`（`COMM_ENGINE_CPU`）仅支持 `ROCE`/`UB_CTP`**，**A3 `AICPU_TS` 仅支持 `ROCE`**（注：CANN 9.2.0 `HcommChannelDrainOnThread` 单页约束虽并列标注 A2/A3 AI CPU 侧 `AICPU_TS`+`ROCE`，但 §1 `CommEngine` 引擎矩阵中 Atlas A2 仅开放 `CPU_TS` 与单机 `AIV`，A2 引擎选型不得据此选用 `AICPU_TS`，遇版本差异以现场 `$ASCEND_HOME_PATH` 头文件及实测支持为准）。
   - `HcommChannelFenceOnThread`（**仅 950**）：通道级前后读写屏障；**`AICPU_TS` 仅支持 `UB_CTP`/`UBoE`**（不支持 `UB_RTP`/`ROCE`），**`Host CPU` 仅支持 `ROCE`/`UB_CTP`**。
   - `HcommFenceOnThread`（**仅 950 `Host CPU` + `ROCE`**）：线程安全全局 Flush，不等待具体通道读写；需确保指定通道写完成时须**先调 `HcommChannelFenceOnThread` 再调 `HcommFenceOnThread`**。
5. **AICPU Task Cache（仅 950）**：`HcommAicpuTsTaskCacheLookup` → Miss 时 `Start(tag, addrs, sizes, count)`…`End` → Hit 时 `Execute(tag, addrs, sizes, count)`。**硬约束**：同一 `tag` 的 Lookup→Start…End/Execute 须串行化（即使分属不同句柄，并发 Lookup 同一未填充 `tag` 会命中不完整条目）；`Execute` 的 `tag`/`count`/`sizes[]` 须与 `Start` 完全一致；`HcommAicpuTsTaskCacheClear(tag)` **仅支持 AI CPU 模式下在 Device 侧调用**，通信域销毁前或故障快恢时须经 Device 侧 AI CPU 路径清理失效 SQE/WQE（不可直接于 Host 侧调用）。

## 4. AIV 软同步与 Vector Core 不变量

- Host `HcclEngineCtxCreate(AIV)` 后**必调 `aclrtMemset(..., 0)` 清零软同步区**，再 `HcclCommMemReg` → `HcclChannelAcquire(UB_MEM)` → `HcclChannelGetRemoteMems`。
- `DataCopy`/`DataCopyPad`/`CpGM2GM` 与 `Record1vN`/`WaitNv1` 之间必插 `PipeBarrier<PIPE_ALL>()`；单次数据超当前可用 `HCCL Buffer` 容量（默认 200MB，按实际配置核算）须 Host 分块多次 Launch。
- 用 `aclrtGetResInCurrentThread(VECTOR_CORE)` 控核；`aclrtLaunchKernelWithHostArgs` 配 `ACL_RT_ENGINE_TYPE_AIV` 与 `TIMEOUT_US`（误轮询本 rank 槽触发 507034 `vector core timeout`）；二进制须含 `EXPORT_AIV_META_INFO`。
- AIV 直驱 URMA CQ 溢出/轮询路径的 `sqSafeMode` 真实上界（`cqHead`）与零迭代 UB 写回禁令见 [生产不变量与边界清单](production-invariants.md)。

## 5. AICPU TS / CPU_TS 跨文件耦合与实体 ABI 核查清单（POD 头 × Runtime/Adapter/Channel `.cc`）

当 `repro/contract.json` 的 `editable_files` 同时包含共享 POD 头与内部 runtime/adapter/channel `.h`/`.cc` 文件时，落盘 `result.md` 初稿后须逐文件核查以下独立缺陷，未逐项核实前不得将任一文件标为“无需修改”或排除 `composite`：

1. **初稿落盘后执行安装头 `diff -u`**：在只读诊断阶段（**严格于写出 `result.md` 初稿之后执行，绝不在初稿前停滞或阻塞**）通过只读 shell（`find "$ASCEND_HOME_PATH"` + `diff -u`）比对可编辑公共头与已安装 CANN 公开头的结构体布局、控制槽及回调签名差异；固定 wire 生产端已按既定布局序列化时，在消费端公共头与 `.cc` 同步改名配对回调 `typedef`、移除废弃回调及控制槽，并验证保留枚举的数值序号未前移或错位（详见 [CCU 排查](ccu-communication-debug.md)）。
2. **禁止 `0U` 语义推断与跨层枚举混用**：严禁仅凭结构体字段初始化为 `0U` 推断其协议语义，或以 `0 == 0` 认可跨层枚举混用——典型反例是在线程层路径（`ThreadEntity`/`HcommThreadSqContext`/`acquire_task_id`）混用通道层枚举 `HCOMM_SQ_CONTEXT_TYPE_UB_JFS` 并误判为“满足契约 / 无需修改”；线程层必须使用 `HCOMM_THREAD_SQ_CONTEXT_TYPE_RTSQ`（`rtsqContext`），按实体层严格隔离 Thread 与 Channel 枚举域及 Notify 分段表归属。
3. **wire 变更级联至内部 `.h`/`.cc` 与 `devPhyId` → 本地 `devId` 映射**：遵循 CANN 9.2.0 `comm_op_dev_guide` 控制面与数据面分离边界，当公共 wire 结构体增删或重排字段时，必须级联审计全部内部运行时 `.h` 接口签名与 `.cc` 的 `devPhyId -> localDevId` 转换链（如 `drvGetLocalDevIDByHostDevID`，严禁硬编码 `devId = 0`，区分本端用户号与对端物理号域并向上传播转换失败码），不得因内部 `.h` 未出现在首错日志而跳过。
4. **可选子资源空指针检查限定于特性分支内**：对可选硬件/通道子资源（如 Notify-only 等无需 RTSQ 的路径），将 `sqContextAddr == nullptr` 等非空校验严格限定在对应特性分支内部（如 `if (resolveRtsq)`），防止合法轻量路径被前置空指针检查误拒。
5. **逐分片控制标志透传（`HcommSqContext.fence`）**：核对 `HcommSqContext.fence` 等控制标志在 POD 布局中的偏移、字节宽度与序列化对齐，并沿多 slice 拆分循环追踪首片消费（first-slice consumption）及后续分片的清零/透传语义，防止标志丢失或跨片误触发。

- **`AICPU_TS` 实体 ABI 四文件耦合速查**（`hcomm_res_entity_defs.h`/`asccom_res_entity_defs.h` + `asccomm_runtime.{h,cc}` + `asccomm_transport.cc` + `aicpu_ts_asccomm_primitives_c_adpt.cc`）：
  - **(a)** `#pragma pack` 与 `HcommSqContext.fence` 尾段偏移（如 offset 120）及多片首片消费/续片清零；
  - **(b)** `devPhyId -> localDevId`（`drvGetLocalDevIDByHostDevID`），禁止硬编码 `devId = 0`；
  - **(c)** Notify-only `sqContextAddr == nullptr` 校验限定于 `if (resolveRtsq)` 内；
  - **(d)** Thread vs Channel `SqContextType` 枚举隔离（`HCOMM_THREAD_SQ_CONTEXT_TYPE_RTSQ` vs `HCOMM_SQ_CONTEXT_TYPE_UB_JFS`）与 127-slot 分段 Notify 链空段守卫（null-segment guard）。

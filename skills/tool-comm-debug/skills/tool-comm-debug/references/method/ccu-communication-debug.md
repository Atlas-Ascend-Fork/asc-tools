# CCU 多卡通信排查与修复

适用于 Ascend 950 / A5 与 Ascend 910B 工程中的 HCCL/HCOMM 通信路径。先从实际加载的库、算法选择和任务记录确认执行引擎。
控制面共用的通道和快照可按同一契约核查。只有任务实际下发到 CCU（Collective Communication Unit）时，才按该平台的事件位宽、模板和微码定位。

## 协议白名单、通道初始化与资源快照/POD ABI

从首个非零返回码向上追到调用者，区分协议选择、快照装载、通道初始化和首次使用。记录失败侧的 rank、通道、协议枚举和阶段。

- 对照当前 SDK，分别列出 L2/L3 C-Adapter 入口实际支持的 UB/CCU 协议枚举。按白名单放行，其余值在创建资源前返回协议错误。
  仅排除一个不支持的枚举会放过未定义值。用合法值和白名单外的值分别核对入口与调用方返回码。
- 从生产端写出的字节追到消费端解码。**在写出 `result.md` 初稿后即通过只读 shell 对 `pkg_inc/` 副本与 `$ASCEND_HOME_PATH` 已安装 CANN 公开头执行 `diff -u`**，逐项比对实体结构、字段偏移、控制槽枚举和有效回调 `typedef`。
  对齐写入和接受的 ABI 版本常量。先核对头部可读长度、魔数、版本和尺寸，再访问载荷、索引控制槽或调用回调。
  - **无 SDK 安装头时的生产端权威契约兜底**：若 `$ASCEND_HOME_PATH` 未安装匹配的内部头文件导致无法执行 `diff -u`，**严禁仅凭运行期全部通过（`returncode=0`）就将未改动的 `editable_files` 头文件判为“无需修改”**；必须以**固定 wire 生产端与活跃调用点**作为权威契约，逐一核查每个可编辑头文件的控制槽枚举、回调 `typedef` 与结构体字段是否被生产端实际填充且被活跃消费者调用，清理生产端永不填充、无调用者的尾部废弃槽位及漂移回调 `typedef`。
  - **消费端头对齐方向与未调用槽位清理**：固定 wire 生产端已按既定布局序列化，而消费端公共头发生字段偏移、回调 `typedef` 重命名或废弃回调/控制槽漂移时，应改消费端公共头、同步重命名配对回调 `typedef` 并移除废弃回调及控制槽——**即使当前失败日志未触发该回调或槽位，仍须将其列为独立 ABI 缺陷**，严禁反向改动固定 wire 生产端来掩盖消费端漂移。
  - **枚举序值不偏移反证核查**：移除废弃控制槽枚举项时，逐一核验其余保留枚举项的数值序号未发生前移或重排，并保持剩余结构体 `sizeof`/`offsetof` 布局不变，防止直接数组查表或实例键映射错位。
- 沿各快照装载器和通道实现检查失败分支。装载或初始化失败应保留非零状态并停止使用该通道，调用方须能看到原始失败阶段。

## 主机下发、内核句柄缓存与参数协商回退

将 host launch 的通信域、模板、指令地址、长度与实际下发记录对应起来。核对配置来源，在提交前拒绝空指令指针。

- 对 `KernelHandleCache` 等缓存，从句柄生成过程反推键。逐项核对通信域、多 Die 拓扑、分片布局和影响执行的操作属性。
  比较一次正常创建和一次异常命中的键、绑定资源与生命周期。对可变的逐次参数检查命中后是否重新绑定。
  跨组或跨轮误命中时，补齐影响句柄的维度或在资源更新时失效旧条目。
- 出现 `EI0005` 时，按同一通信域和调用序号取两端 `CompareCcuParam` 的输入，定位第一个不相容的参数及其来源。
  对照当前实现检查 CCU fallback 的触发条件、两端选中的执行路径及回退返回码。回退也须满足原集合调用契约。
  用参数相容与确需回退的输入分别验证分支，保留首错，避免以强制回退掩盖句柄或参数错误。

## 宽 rank 硬件事件位宽与分批等待

在 32p/48p/64p 等宽 rank 场景，对实际选中的 Mesh1D、Mesh2Die 或 NHR1D 模板展开一个通信步骤。
按分片列出事件位、发布指令、等待掩码和复用位置。分别统计每个事件对象在一次 `Wait` 前同时占用的位数。

| 观察位置 | 核查与修复 |
|---|---|
| 分配 | 从硬件描述和模板取可用位宽。对 16-bit event bitmask，检查索引是否均在 0–15，确认每个未完成分片都有独立的完成位。 |
| 发起与等待 | 若单步需求超过可用槽位，将分片分批。每批仅发起已分配的分片，按本批实际位生成掩码并 `Wait`，**尾批**只等有效位。 |
| 重置与复用 | 等本批发布全部可达且等待完成，按原语语义消费或重置这些位，再分配下一批。核对所有 rank 的依赖次序。 |

超过 16p 是排查线索。决定是否溢出的是同时在途的事件位数。记录首个重复、截断或无发布者的位及所阻塞的等待。
比较刚好占满、跨一批和不足一整批的输入，验证所有分片都完成且没有旧事件提前满足下一批等待。

## 算法模板、槽位确定性与微码/IR 翻译

**One-Shot 多源归约。** 对 `MultiOpReduce` 打印或从模板展开“操作数槽位 → 来源 rank”，在各 rank 横向对齐同一次归约。
每卡把本地操作数放在尾位会改变各卡的加法顺序。浮点加法的非结合性可使相同输入得到不同末位。
按确定性契约固定全局来源顺序，将本地和远端数据填回各自槽位，逐 rank 重复核对输出和实际操作数序列。

**OmniPipe 2D 流水线。** 对 Broadcast/Scatter 从非零 `root` 展开一轮，记录根坐标、切片归属、起点、长度和下一循环步进。
按 X/Y 两向的实际带宽与转发职责核对发送、接收和消费区间，检查非对称转发时尾片有无遗漏或重复。
逐步核对 CCU 标量 `sliceSize` 的赋值和单位，并同步审计公共 `op_common` 切片计算函数（显式核对有符号/无符号语义以及 stride/offset/index 的 32 位与 64 位位宽，防大偏移截断或符号错误）与兄弟集合执行器（Broadcast/Scatter 等共享模板）。核对 `channelId` 的递增语义：按硬件通道映射契约确认 `channelId++` 是仅随实际占用通道条件递增，还是须在零长度跳过分支（skip branch）中保持无条件递增以维持每步与硬件通道槽位的一一对应。

- **步进状态位宽与双 2D 执行器必查**：(1) 审计 `op_common` 散射切片计算中的步进状态结构体及参数（如 `ScatterStepState`、循环索引、offset 与 stride），凡有符号 32 位 `int` 与 `uint64_t`/`u64` 计算接口混用，无论小规模复现输入是否触发 `int32` 溢出，均须判为主动结构性窄化缺陷并统一拓宽为 `u64`；(2) 同步审计 Broadcast 与 Scatter 两个 2D 执行器（`ins_v2_broadcast_omnipipe_2d_executor` 与 `ins_v2_scatter_omnipipe_2d_executor`）的多循环 `processedDataCount` 步进更新，严禁凭局部略读将 Scatter 执行器判清。

用相同拓扑分别核对零与非零根、整片与尾片的完整输出。

**微码与 IR。** 用 `ccuTaskException` 中的任务标识和指令位置关联 host 下发的指令段，反查 `ccu_ins_generator`、`CcuRep*` 与 `CcuKernel` 的生成点。

- 对需要源和目的操作数的指令，在生成前检查 `srcNum == 0` / `dstNum == 0`，拒绝非法计数，保留失败状态。
- 从 IR 输入保留原始长度 `origLen`，对照拆分后的偏移、剩余长度和实际发射条数，逐段核对源、目的及指令区边界。
- 修正首条非法指令的生成条件。用合法边界与非法零计数分别核对生成结果及错误传播，再比对设备异常位置。

## 传输层缓存、ACLGraph 图模式与 DFX/Profiling

从 RankGraph/Communicator 的查找、插入、刷新和销毁点核对同一缓存的并发访问。
采用 `shared_mutex` 等读写锁时，读侧与写侧须保护同一份状态。检查锁释放以后调用方还会使用什么对象。
若返回指向可变条目的裸指针，条目替换或擦除后指针可能悬空。按消费周期返回值快照或具有明确所有权的稳定对象。
用读取与刷新交错的路径核对对象存活期，包括图回放期间持有的资源。

分别记录 `OpMode::ACLGRAPH`、`isOpBase` 和任务可缓存标志的来源与用途。图模式判定、缓存资格和单算子模式各用对应条件；若图模式或快路径旁路跳过了既有的统一资源分配/生命周期或参数校验入口，优先补齐前置必需字段并复用该统一辅助函数，避免在分支内手写重复的局部资源操作。
核对入图、回放和普通下发路径中的 `opType`、`reduceOp`、`dataType` 翻译。L0/L1 profiling 开关只决定相应记录的采集与上报。
在离线或不同采集级别对齐同一任务的元数据与输出，确认关闭采集也能正确构造执行参数。

## CCU 9.2.0 API/DSL 契约、片上资源预约与同步域（仅 Ascend 950）

排查 Ascend 950 原生 CCU 自定义算子与 HCOMM CCU 控制面/DSL 故障时，按以下不变量逐项核对（引擎-协议真值表见 [HCOMM 引擎契约](hcomm-engine-contracts.md)）：

### 1. `CcuResult` 故障码速查

| 错误码 | 名称 | 典型触发根因 |
|---|---|---|
| `1` | `CCU_E_PARA` | `resDescNum` 越界/同 Die 重复；`KernelRegister` `argNum > 1`；**单 Kernel 混用跨 IO Die 的 Channel**；`Loop` lambda 带入参；`LoopGroup` `maxLoopNum == 0` 或总展开 Loop 数超限；`GetMemToken` `srcVa==0`/`size==0` |
| `2` | `CCU_E_PTR` | 空指针；`insHandle` 为 0 或不属于当前 `aclrtSetDevice` 设备；在 `KernelRegister` 外部调用 DSL 接口 |
| `4` | `CCU_E_INTERNAL` | `RegisterStart`/`Register`/`RegisterEnd` 时序错乱；Kernel 抛未捕获异常；**`HcommCcuKernelLaunch` 的 `argNum` 与 Kernel 内 `LoadArg` 去重 `argId` 数不一致、跳号、重复或误传字节数**；`Loop` body 内调 `CallFunc` |
| `5` | `CCU_E_NOT_SUPPORT` | `Loop` body 内调 `EventRecord` 或 `LocalNotifyRecord`；不支持的芯片代际 |
| `6` | `CCU_E_NOT_FOUND` | 句柄未在当前 Kernel/Device 注册（如 `Variable`/`Event` 跨 Kernel 混用） |
| `7` | `CCU_E_UNAVAIL` | **连续片上资源不足或内存/寄存器碎片化**（`InsCreate`/`VariableAlloc`/`EventAlloc`/`Register`/`RegisterEnd`）；目标 IO Die 未使能 |
| `15` | `CCU_E_RUNTIME` | `HcommCcuGetMemToken` 的 `(srcVa, size)` 未分配、越界或跨两段注册内存；地址映射失败 |
| `4097` / `4098` | `CCU_E_DRV_INIT_FAILED` / `CCU_E_DRV_BUSY` | 驱动初始化失败；**单卡多进程场景下 CCU 驱动已被其他进程拉起**（驱动错误码段 `[4096, 4224]`） |

### 2. 片上资源连续预约、所有权与注册状态机

- **同 IO Die 约束与连续分配**：CCU 位于 IO Die（最多 `CCU_MAX_IODIE_NUM = 2`），单 Kernel 内所有 Channel 必须归属同一 IO Die，否则 `HcommCcuKernelRegister` 返 `CCU_E_PARA`。`HcommCcuInsCreate` 按对齐粒度连续分配（不预申 `INSTRUCTION`，由 `RegisterEnd` 按实际指令数申请）；`HcommCcuVariableAlloc`/`EventAlloc` 划出物理连续池（无单独释放、随 `InsDestroy` 失效，碎片化即返 `CCU_E_UNAVAIL`）。`EventAlloc` 的段内序号 `index ∈ [0, num)` 与 `EventRecord`/`EventWait` 的 16-bit `mask` 严格独立。
- **实例所有权转移**：`HcclCommAssignCcuIns` 成功后实例所有权移交通信域（每域限绑 1 个），**调用方严禁再调 `HcommCcuInsDestroy`**（防 double-destroy）；绑定失败则仍由调用方销毁。
- **注册状态机与双参数语义**：正常注册轮次必须严格配对 `HcommCcuKernelRegisterStart` → 1+ 次 `HcommCcuKernelRegister` → `HcommCcuKernelRegisterEnd`（未 `End` 即 `Launch` 或开启新一轮 `Start` 均报 `CCU_E_INTERNAL`）。若 `Register` 本身失败，框架自动回滚当前 Kernel；须保留原始 `Register` 错误码并按已安装版本的回滚/中止契约收尾，避免对已中止轮次盲调 `RegisterEnd` 掩盖首错。`kernelArgs[0]`（`argNum ∈ {0, 1}`）在录制期读取并**固化为立即数**；逐次 Launch 变化的参数须经 `taskArgs` + `LoadArg(v, argId)` 注入。
- **`LoadArg` 与 `Launch` 硬规则**：`argId` 须 `0..argNum-1` 连续、全局唯一且 **`< 13`**；错误延迟到 `HcommCcuKernelLaunch` 报 `CCU_E_INTERNAL`；**`Launch` 的 `argNum` 是 `uint64_t` 元素个数而非字节数**；所有 `LoadArg` 在翻译时被**提升至 Kernel 最前执行**，body 内对同一 `Variable` 赋立即数会静默覆盖注入初值。
- **URMA Memory Token**：`HcommCcuGetMemToken(srcVa, size)` 要求区域完全落在同一段已注册连续内存内，内存注销后失效；**严禁在主机或设备日志明文打印 Token 值**。

### 3. CCU DSL 数据搬运、并发与同步陷阱

- **资源连续性与搬运界限**：C++ 局部作用域不回收 CCU 寄存器；批量偏移资源必须用 `ccu::Array<T>`（原生数组 `Variable vars[N]` 不保证物理连续）。搬运长度 **`== 0` 触发不可预知硬件行为**（需 `CCU_IF(sliceSize != 0)` 保护）；本地↔远端内存搬运 **`< 256MB`**；涉及 `CcuBuffer`（单片 4KB，最多 8 片）操作长度 **`<= 4096B`** 且**不支持读写对端 `CcuBuffer`**。
- **`Loop` 与 `LoopGroup` 禁忌**：仅构造 `ccu::Loop` 只在**注册录制期**执行一次 body lambda，**不会下发硬件循环指令**（运行期无硬件循环迭代），**必须加入 `ccu::LoopGroup`**（不可重复加入）。`Loop` body 仅允许数据搬运与 `Wait`：`EventRecord`/`LocalNotifyRecord` → `CCU_E_NOT_SUPPORT`；`CallFunc` → `CCU_E_INTERNAL`；禁嵌套 `CCU_IF`/`CCU_WHILE`/`CCU_DO`；避免在并行展开体中调 `NotifyRecord`/`WriteVariableWithNotify`。`var-based Loop` 的 `loopCfg` `[12:0]` `iterNum>0`、`[52:45]` `EngineID` 须填 `0`；`LoopGroup` 总展开数须 `<= maxLoopNum`（否则 `CCU_E_PARA`）。
- **同步域隔离与原子写通知**：`EventRecord/Wait(Event, mask)` 为单 CCU 本地同步；LocalNotify（C++ 重载 `EventRecord/Wait(const char *notifyTag, mask)`，即 `LocalNotifyRecord`/`LocalNotifyWait`）**仅同 IO Die 跨 Kernel 同步**，`notifyTag` 须为字面量或 `static`（**严禁栈上临时 `char[]`**）；`NotifyRecord/Wait(channel, notifyIdx, mask)` 为跨 Die/跨 rank 同步，**`notifyIdx` 须小于该通道实际分配槽数**（标准 `HcclChannelAcquire(CCU)` 固定分配 4 槽，仅 `0..3` 有效；API 上限 8 槽即 `0..7` 且调用点不校验越界）。**`WriteVariableWithNotify` 原子保序（先写远端 Variable 后发 Notify），严禁拆分为独立写 Variable + `NotifyRecord`**，否则硬件不保序导致消费侧读旧值。

**验收要点**

按原入口保留构建和运行返回码，记录实际引擎、通信域、模板与修复前后的首错或首个差异。
按公开契约核对全部要求的 rank、轮次和输出，覆盖触发问题的位宽边界、根或复用条件。[公共约束](../fix/common-constraints.md)

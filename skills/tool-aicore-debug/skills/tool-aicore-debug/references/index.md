# AI Core 异常特征与修复文档总索引

按 `SKILL.md` 第 2.1 节确认目标芯片型号与状态（未知且有权限时用 `npu-smi info` 区分 `910X` 与 `950`；`950` 系列满足独立 C/C++ 单算子同步条件时优先经 `tool-npu-check` 执行检查，Python/挂起场景先锁定实际命中的 `tilingKey` 与 `arch35` 模板，见第八节），再按表象分区对照**报错码**、**正常输入与故障输入的边界差异**及**源码特征词**，只打开命中的 **1~2 篇** `references/guides/*.md` 指南执行排查与修复。

## 一、P1 全局显存访问异常（`910X`: `0x800000` / `0x8000` / `SMMU` / `errcode ∈ {1, 141}`；`950`: `error code ∈ {95, 334, 271, 0}`）

| 报错码或运行表现 | 正常输入与故障输入对比特征 | 源码特征词（直接搜索核对） | 直达专题修复指南 |
| --- | --- | --- | --- |
| `0x800000`、`0x8000`、`507015` | 常规设备侧非负 `group_list` / 压缩状态块表通过；传入负分组、超总行数分组、压缩算子 `Compressor` 越界 `state_block_table`（接口契约要求主控报 `161002`，注意**不含**分页注意力/闪电索引器 `block_table`）或主机侧裸缓冲（`host_placed`）时崩溃 | `groupList`、`group_list`、`stateBlockTable`、`aclnnCompressor`、`GetPlacement`、`aclrtPointerGetAttributes` | `references/guides/host_pointer_and_control_tensor.md` |
| `0x800000`、`0x8000`、`950 error code: 95` | 合法序列与配对张量通过；非单调累积序列、`S1 > S2`、两序列元素数不等、必填传空、成对可选张量单侧为空或**前向可选输入非空（如 `value`/`probs`）而对应反向梯度输出为空（`nullptr`）**时写空指针崩溃 | `actualSeqLengths`、`cu_seqlens`、`s1`、`s2`、`sinks`、`dValueOut`、`probs_grad`、`OutOptional`、`161001` | `references/guides/host_seqlen_and_dim_contract.md` |
| `950 error code: 95`、`950 error code: 271` | **`950 (arch35)` 特定分支漏配 16MB 系统工作区（如 `dCosFlag == 1` 的广播路径 `workspaces[0]` 未加 `sysWorkSpaceSize`）**；或小列宽（如 `cols < 32`）核内调 `AscendC::Broadcast` 高阶 API 前未初始化 `TPipe` 触发 MPU `271` 野指针 | `GetUserWorkspace`、`GetLibApiWorkSpaceSize`、`sysWorkSpace`、`workspaces`、`TPipe`、`AscendC::Broadcast` | `references/guides/host_tiling_state_and_threshold.md`、`references/guides/mem_ub_and_stack_bounds.md` |
| `0x800000`、`0x8000`、`errcode=1`、`950 error code: 334`、`950 error code: 0`（伴 `507015`/`507035`） | **核内过滤/归一化/钳制并返回 `0`（严禁主控报错）**：`950` SIMT 核函数负索引（`-1`）先转无符号变成 `0xFFFFFFFF` 触发 `334`、槽位负值（`< -1`）或上界 `>= cacheLength` 触发 `error code: 0`、池化 `argmax` 越界、词嵌入负/超界索引、**分页注意力/闪电索引器 `blockTable` 负/超界页号或 `seqused_k` 超物理块池容量**、或 **TND 成对全零 `cu_seqlens`（`[0,0]`）触发 `bIndex > dimB` 越界读** | `__simt_vf__`、`slot`、`argmax`、`embedding`、`numWeights`、`blockTable`、`seqused`、`bIndex`、`dimB` | `references/guides/mem_window_overflow_and_index_clamp.md` |
| `0x800000`、`errcode=1`（`biu_l2_write_oob`） | 对齐形状通过，非整除尾块、`sizeof(OutIdxT)` 与 `sizeof(InIdxT)` 字节宽度混用或大 `DataCopy` 步长越过输出张量分配末址 | `DataCopy`、`DataCopyPad`、`DataCopyExtParams`、`SetGlobalBuffer`、`tailLen`、`dstStride` | `references/guides/mem_datacopy_and_pad_constraints.md` |
| `errcode=141`（`fixp_err_out_write_overflow`）、`fixp_biu_rdwr_resp` | 矩阵乘写回 GM 越界（须按 `SetAtomicAdd` 是否开启区分原子累加写越界与普通 `Fixpipe` 写越界） | `Fixpipe`、`FixpipeParamsV220`、`SetAtomicAdd`、`SetAtomicNone`、`dstStride`、`dstNdStride` | `references/guides/mem_fixpipe_and_cube_bounds.md` |
| `0x8000`、`0x10`（裸核运行期加载崩溃） | 裸设备核函数直接用 `bisheng -c` 产出未重定位对象即在运行期被 `binary_load` 加载执行（若报错直接发生在构建编译或链接阶段而非运行期设备执行，停手并重分诊至 `compile`） | `bisheng`、`--cce-aicore-only`、`ld.lld`、`aicorelinux`、`binary_load` | `references/guides/arch_compile_and_bare_kernel_link.md` |

## 二、P2 片上缓存越界（`910X`: `0x4000000000000000` / `0x4000` / `0x200000000` / `0x1000000000000` / `errcode ∈ {24,26,42,47,48,93,103,124,125,154}`；`950`: `error code ∈ {341, 82, 271, "82, 341", "263, 82", "5, 152", "5, 131"}`）

| 报错码或运行表现 | 正常输入与故障输入对比特征 | 源码特征词（直接搜索核对） | 直达专题修复指南 |
| --- | --- | --- | --- |
| `0x4000000000000000`、`errcode ∈ {124, 154}` | 固定规格阈值内通过，刚越过单列/单行固定缓冲常数上限时报 UB 越界 | `TILE_LENGTH`、`MAX_`、`ACL_ERROR_INVALID_PARAM`、`getrf`、`getri`、`infershape` | `references/guides/host_spec_bound_and_align_guard.md` |
| `0x4000000000000000`、`0x4000`、`errcode=154`、`950 error code: 341` | 常规尺寸通过，大空间维度（如 `> 65536`）使 `idx * inLen` 32 位乘法溢出；或 `950` 读取 `GetSpr<SpecialPurposeReg::AR>()` 为 `0` 时直接无符号 `- 1` 下溢回绕访问 UB | `inLen`、`outLen`、`startIdx`、`endIdx`、`SpecialPurposeReg::AR`、`GetSpr` | `references/guides/mem_window_overflow_and_index_clamp.md`、`references/guides/mem_ub_and_stack_bounds.md` |
| `0x4000000000000000`、`0x4000`、`errcode=154`、`950 error code ∈ {341, 82, "82, 341", 271}` | **`910X (192KB)` 或 `950 (256KB)` 主控 `Tiling` 与核内 UB 分配失步**：最小输入即越界（主控省掉临时缓冲而核内仍切分）；`950` 下 FP16/BF16 输入配 FP32 `tmpBuffer` 误按 2B 对齐步长（16 元素）而非 4B 步长（8 元素）读写、非连续视图 `GetTilingKey` 按逻辑 `varInAxis` 而核内 `CalculateMask` 按存储 `varStorageInAxis` 分配、`int64` 偏移 `OFFSET_T` 在主控误按 `int32` 预算、或尾块 `AscendC::TopK` 在 `currTileNum < k` 时越界 | `InitBuffer`、`GetWithOffset`、`xUbAlignB32_`、`varStorageInAxis`、`OFFSET_T`、`TopK`、`maxUbSize`、`TBuf` | `references/guides/mem_ub_and_stack_bounds.md` |
| `errcode ∈ {124, 125}`、`950 error code ∈ {82, "82, 341"}`（注意非 `exit_code=124`） | `DataCopyPad` 隐式 32B 行对齐写穿 UB、`DataCopyExtParams` 输出与输入索引类型字节宽度不一致（`int64` vs `int32`），或普通 MTE 读写 UB 跨度超出 `LocalTensor` 分配 | `DataCopyPad`、`leftPadding`、`rightPadding`、`DataCopyExtParams`、`DataCopy` | `references/guides/mem_datacopy_and_pad_constraints.md` |
| `0x200000000`、`errcode ∈ {24, 26, 42, 47, 48, 93}`、`950 error code: 263, 82` | `LoadData2D`、`LoadData3D`、`Nd2Nz` 或 `950` 全量装载 `TilingKey` 分支读写跨度超出 512KB L1 分配（如主控漏判 L1 字节上限误走全载核模板） | `LoadData2D`、`LoadData3D`、`CopyGm2Cbuf`、`Nd2Nz`、`tilingKey`、`l1Size`、`c0` | `references/guides/mem_loaddata_2d_3d_constraints.md`、`references/guides/host_tiling_state_and_threshold.md` |
| `0x1000000000000`、`0x1000000008000`、`0x4000000000`、`errcode=103`、`950 error code ∈ {"5, 152", "5, 131"}` | `Mmad` 或 L1->L0 搬运跨出 L0A/L0B（64KB，**`950` 开启乒乓双缓冲时单侧上限 32KB**：`Split-K` 增大 `baseK` 或 `Pertile` 选 `baseM/baseN=512` 导致 `baseM * baseK * sizeof(T) > 32KB` 回绕）或 L0C（128KB） | `Mmad`、`AdjustBaseK`、`AdjustBaseBlockPertile`、`maxBaseK`、`Fixpipe`、`cL0c` | `references/guides/mem_fixpipe_and_cube_bounds.md` |

## 三、P3 指令非法或地址未对齐（`910X`: `0x10` / `0x10000` / `0x1000` / `0x9e` / `0xa0` / `errcode ∈ {30,31,35,36,53,101,126}`；`950`: `error code ∈ {"80, 340", 340, 82}`）

| 报错码或运行表现 | 正常输入与故障输入对比特征 | 源码特征词（直接搜索核对） | 直达专题修复指南 |
| --- | --- | --- | --- |
| `0x10000`、`0x1000`、`507035`、`950 error code: 82` | 对齐倍数维度通过而非对齐倍数报错；或大维度/多缓冲区使单核 UB 分片因子（`ubFactor` / `ubIndexFactor` / `Sort` 元素数）整除塌缩为 `0` | `% 8`、`headDim`、`ubFactor`、`ubIndexFactor`、`Sort`、`GRAPH_FAILED` | `references/guides/host_spec_bound_and_align_guard.md`、`references/guides/mem_ub_and_stack_bounds.md` |
| **`950 error code: 80, 340`、`340`** | **`950 (arch35)` `RegBase` / `MicroAPI` 按块搬运（`Reg::DataCopy<..., DIST_BLK>`、`StoreAlign`）或连续紧挨切分的 UB 子缓冲起始字节偏移未满足 32B 对齐**（如 BF16/FP16 按 8 元素 16B 对齐，或多类型混合核 `COMPUTE_LENGTH` 按最大类型而非最小类型凑 32B 倍数） | `StoreAlign`、`DIST_BLK`、`CeilAlign`、`RoundDown`、`COMPUTE_LENGTH`、`GetWithOffset` | `references/guides/mem_datacopy_and_pad_constraints.md`、`references/guides/mem_ub_and_stack_bounds.md` |
| `0x10000`（`ADDR_MISALIGN`） | 变长序列 `actual_seq_qlen` / `cu_seqlens` 非单调产生负行长，无符号回绕后生成非对齐地址 | `actual_seq`、`cu_seqlens`、`metadata_check`、`inValidRowCount` | `references/guides/host_seqlen_and_dim_contract.md` |
| `0x10`（`illegal instruction`） | 运行芯片与 `--cce-aicore-arch` 不符，或裸设备核函数运行期加载未执行 `--cce-aicore-only` 与 `ld.lld -m aicorelinux -Ttext=0`（编译链接期失败重分诊至 `compile`） | `--cce-aicore-arch`、`__NPU_ARCH__`、`dav-c220`、`dav-c310`、`--cce-aicore-only`、`ld.lld` | `references/guides/arch_compile_and_bare_kernel_link.md` |
| `0x10000`、`errcode ∈ {30, 31}` | 整除 `tailLen == 0` 仍调用 `DataCopy`（块长/块数为 0），或类型化指针偏移/原子写 GM 未满足 32B 对齐 | `DataCopy`、`blockLen`、`blockCount`、`SetAtomicAdd`、`align`、`% 32` | `references/guides/mem_datacopy_and_pad_constraints.md` |
| `0x1000`、`errcode=53` | Vector 计算掩码全 0、`repeatTimes == 0` 或 `repeatTimes > 255` | `SetMaskCount`、`SetVectorMask`、`repeatTimes`、`calCount` | `references/guides/mem_ub_and_stack_bounds.md` |
| `0x10000`、`0x1000`、`errcode ∈ {35, 36}` | `LoadData3D` 特征图/L1 尺寸非法、`channelSize` 非 C0 对齐、`strideW/H == 0` 或 `kStartPt/mStartPt` 非对齐越界 | `LoadData3D`、`channelSize`、`strideW`、`strideH`、`kStartPt`、`mStartPt` | `references/guides/mem_loaddata_2d_3d_constraints.md` |
| `0x9e`、`0xa0`、`errcode ∈ {101, 126}` | `Mmad` 维度为 0 或 L0C 偏移非 16 元素对齐；`Fixpipe` 非 `NZ2ND` 模式 `dstStride==0`、`unitFlag` 或 `isChannelSplit` 非法 | `Mmad`、`FixpipeParamsV220`、`unitFlag`、`isChannelSplit`、`dstStride`、`NZ2ND` | `references/guides/mem_fixpipe_and_cube_bounds.md` |

## 四、P4 核函数超时挂死（`507014` / `exit_code=124` / `rdwr_cflt` / `errcode ∈ {14, 39, 41}`）

| 报错码或运行表现 | 正常输入与故障输入对比特征 | 源码特征词（直接搜索核对） | 直达专题修复指南 |
| --- | --- | --- | --- |
| `507014`、`exit_code=124` | 正数分组通过，负分组或主机侧未搬运张量导致核内无符号超大死循环超时 | `groupList`、`group_list`、`GetPlacement`、`aclrtPointerGetAttributes` | `references/guides/host_pointer_and_control_tensor.md` |
| `507014`、`exit_code=124`、`errcode ∈ {14, 39}` | 窄块单趟通过而宽块多趟死锁；或条件分支漏 `FreeTensor`/`DeQue`/`SetFlag`、部分核早退跳过 `SyncAll`、L0 读写冲突 | `L1B_STAGES`、`ENABLE_L1_RESIDENT`、`Post`、`FwdH`、`SetFlag`、`WaitFlag`、`SyncAll` | `references/guides/sync_pipeline_and_wide_tile_deadlock.md` |
| `errcode=41`（伴随 `exit_code=124` 挂起） | `LoadData3D` 补齐后特征图仍小于卷积核尺寸（`H + 2*pad < filterH`），MTE1 窗口状态机挂起 | `LoadData3D`、`padList`、`padTop`、`filterH`、`filterW` | `references/guides/mem_loaddata_2d_3d_constraints.md` |

## 五、P5 数值异常（除零 / 非法定义域 / 次正规数刷零 / `NaN` / `Inf` / `errcode ∈ {3, 9}`）

| 报错码或运行表现 | 正常输入与故障输入对比特征 | 源码特征词（直接搜索核对） | 直达专题修复指南 |
| --- | --- | --- | --- |
| `errcode ∈ {3, 9}`、输出含 `NaN` / `Inf` 或极小数变 `0` | 零除数属性、负数开方/非正数对数、**反向算子前向输入含 `±Inf/NaN` 且 `grad == 0` 时 `0 * Inf` 产生 `NaN`**、**独立调用下 `950 (DAV_3510)` 向量 `Div` 将 FP32 次正规数（`< 1.18e-38`）刷零**、`Mmad` 首拍未清零、累加 `workspace` 未清零，或 `half` 归约超 `65504` 溢出（`agent-exception` 下无设备/切分缺陷的纯精度容差退回 `precision`） | `Div`、`DivAlgo`、`PRECISION_1ULP_FTZ_FALSE`、`Compares`、`Select`、`Sqrt`、`Ln`、`cmatrixInitVal` | `references/guides/numeric_domain_and_nan_inf.md` |
| 输出含 `NaN` 或尾块数值失真 | 非对齐尾块归约混入 UB 尾部脏值，或标量写 UB 后未刷缓存直接做 Vector 运算 | `DoSum`、`ReduceSum`、`Duplicate`、`PipeBarrier`、`DcciUBImpl` | `references/guides/sync_cache_coherency_and_norm_tail.md` |

## 六、P6 无硬件报错的静默结果或返回码异常（独立调用全覆盖；多代理模式下见 `SKILL.md` 第四节）

| 报错码或运行表现 | 正常输入与故障输入对比特征 | 源码特征词（直接搜索核对） | 直达专题修复指南 |
| --- | --- | --- | --- |
| `exit_code=0` 精度崩坏，或**合法输入**在主控误报 `561002` / `561103` / `561000` | 模板阈值漏等号（`>` vs `>=`）、单卡 `op_host` 全局 `static` 污染；**`950` 下零维标量漏升一维、纯逐元素算子硬限 8 维、切片输出视图误用 `prodX != prodY` 拒掉 `storageShape > viewShape`、`uint32_t` 字节乘积溢出误杀 `> 2^31` 行、`SplitPolicy` 窗口 `-1` 哨兵或 `maskBatch == 1` 广播未归一化、`GetTilingKey` 传 `0UL` 代替 `GetKernelType()`、`opbase` 空张量归约输出类型硬编码或非切分轴漏重置 `sliceStart=0/sliceStride=1`**；或 `910X` 非零 `viewOffset` 连续切片调 `Contiguous` 报 `561103` | `>` vs `>=`、`static`、`EnsureNotScalar`、`MAX_INPUT_RANK`、`storageShape`、`SplitPolicy`、`GetKernelType`、`ReduceTensorEmpty`、`sliceStride`、`Contiguous` | `references/guides/host_tiling_state_and_threshold.md` |
| **`exit_code=0` 超大张量尾核漏算、多核空闲核脏写或单块归约未初始化** | **`950` SIMT 核内 `startRow + perCoreN`、线程步长 `lpInputStride`、批量偏移 `batchBlockIdx * ...` 或主控 `IsLargeSize()` 三维乘积 `T*N*C` 发生 `32` 位整数溢出致尾核静默跳过**；**多核 `InitOutput` 未守卫 `vBlockIdx < preBlockTotal` 致空闲核用未初始化偏移覆写输出**；**单块即可装下的小归约 `basicBlockLoop == 0` 分支漏写致输出垃圾值** | `__simt_vf__`、`int64_t`、`IsLargeSize`、`crd2idx`、`preBlockTotal`、`InitOutput`、`basicBlockLoop` | `references/guides/mem_window_overflow_and_index_clamp.md`、`references/guides/mem_ub_and_stack_bounds.md` |
| **`exit_code=0` 单卡同一输入多次运行偶发算错（`deterministic=false`）** | 单核小尺寸全对，单卡多核协作尺寸重复运行偶发残差超标（跨卡通信异常重分诊至 `multi_card`）：生产者 `MTE3` `DataCopy` 写共享 GM 后漏加 `HardEvent::MTE3_S` 屏障与逐 64B 缓存行 `DataCacheCleanAndInvalid` 即经 `S-pipe` 发标志；或跨核 `CrossCoreSetFlag/WaitFlag` 错位 | `CopyOut`、`SetValue`、`DataCacheCleanAndInvalid`、`SINGLE_CACHE_LINE`、`MTE3_S`、`CrossCoreWaitFlag` | `references/guides/sync_cache_coherency_and_norm_tail.md`、`references/guides/sync_pipeline_and_wide_tile_deadlock.md` |
| `exit_code=0` 精度失真、整步量化未生效、副输出或**反向空梯度脏值残留** | 小维度（`elems < 64`）`repeatTime = elems / ONE_REPEAT_NUM` 整除变 `0` 跳过量化；非对齐尾块归约偏差、标量写 UB 漏刷缓存；或反向算子遇非空指针零元素 `gradOutput` 早退时漏用 `Fill(0)+ViewCopy` 清零非空 `gradInput` | `FP32_ONE_REPEAT_NUM`、`hRepeatAligned`、`DcciUBImpl`、`EmptyTensor`、`l0op::Fill`、`ViewCopy` | `references/guides/sync_cache_coherency_and_norm_tail.md`、`references/guides/host_seqlen_and_dim_contract.md` |
| `exit_code=0` 产出越界索引（`indices_max >= capacity`）或越界踩踏哨兵区（`guard_diff > 0`） | 有效键值长度超物理缓存池 `kvCache.dim0 * blockSize`；或 `ROI` 批次下标越过 `[0, batchNum)`、尾块写出长度未按实际剩余元素截断 | `seqused_k`、`blockTable`、`cmpRatio`、`kvBlockNum`、`roi_batch_ind`、`guard` | `references/guides/mem_window_overflow_and_index_clamp.md` |
| **违约输入未在主控返回 `161001`/`161002`/`561002`**（下卡崩溃、报 `561103`/`507018` 或静默返 `0`） | **`950 op_host` 漏拦跨张量公式/相等维度违约（如 `kFlat` 末维 `!= stemStride * dimQk`、无广播算子 `value.shape[0] != key.shape[0]`）、专用 `Nlast` 模板不支持的 `static` 量化模式、前向 `probs` 非空但反向 `probs_grad` 为空**；或 `910X op_api` 漏拦 `@param` 限定形状/格式（`FRACTAL_NZ` 致 `TransData` 报 `561103`）、受限类型多段广播回落 AICPU 报 `507018`、超通道上限或必选输出 `nullptr` | `aclnn_*.h`、`*_def.cpp`、`ValidateShape`、`GetShapeAttrsInfo`、`CheckFormat`、`CheckShape`、`CheckNotNull`、`GRAPH_FAILED`、`161002`、`561002` | `references/guides/host_spec_bound_and_align_guard.md`、`references/guides/host_seqlen_and_dim_contract.md` |

## 七、上板前静态预防核查入口（仅提供源码无报错日志时按模块核查）

| 待核查代码层或指令族 | 重点核查内容 | 对应专题指南 |
| --- | --- | --- |
| 编译配置、芯片宏与裸核构建 | `--cce-aicore-arch`（`dav-c220` vs `dav-c310`）、`__NPU_ARCH__`（`2201` vs `3510`）跨代字段守卫、裸核 `ld.lld` 链接 | `references/guides/arch_compile_and_bare_kernel_link.md` |
| 主控入参、放置、工作区与切分状态 | 空指针、配对可选张量、跨张量维度/属性契约、合法视图/标量防误拦、`950` 16MB 系统工作区、全局 `static` 状态防污染 | `host_*.md`（4 篇） |
| UB / RegBase / SIMT / DataCopy / Cube | `192KB`/`256KB` UB 字节对账、`RegBase` 32B 对齐、SIMT 有符号索引与 64 位偏移、`950` L0A/L0B 32KB 乒乓封顶、`TPipe`/`TopK` 前置契约 | `mem_*.md`（5 篇） |
| 同步配对、缓存刷写与数值状态 | 全分支 `Flag`/`Queue` 成对、多核空闲核守卫与 `MTE3_S` + `dcci` 握手、`950` 次正规数除法与反传 `0 * Inf` 掩码、`SetAtomicNone` 复位 | `sync_*.md`、`numeric_domain_and_nan_inf.md` |

## 八、950 三层前置定位与缺线索故障采集工具（`npu-check` / 模板符号锁定 / `msaicerr` / `asys` / `msnpureport`）

1. **Ascend 950（`dav-3510 / dav-c310 / arch35`）三层前置定位**：
   - **第一层（`tool-npu-check`）**：目标为 `950` 且被测程序为 **C/C++ 独立可执行文件（单进程单线程、单算子单次下发且含 `aclrtSynchronizeStream*`）**、宿主已挂载 `tool-npu-check` 并获执行权限时，优先调用 `npu-check` 精确定位指令（注意 `memcheck` 检测 `GM` 与 `L1/L0A/L0B/L0C`，不检测 `UB` 内部子缓冲越界）；
   - **第二层（Python/挂起跳过与多模板 `tilingKey` 锁定）**：PyTorch/Python 用例、核超时强杀无报告、无执行权限或未挂载 `tool-npu-check` 时，如实记录“未执行/不适用”；遇到多模板复杂算子先查 `runtime_kb`、开启 `ASCEND_GLOBAL_LOG_LEVEL=1` 看主控切分日志，或**仅对当前工作区本次构建产出的 `.o`/`.so`**按报错 `pc start` 执行 1~2 次 `llvm-objdump -t/-d` 锁定命中的 `tilingKey` 与核模板（严禁读取或反汇编系统内置算子库）；
   - **第三层（源码对账）**：结合上方第一节至第六节十进制错码表，精读命中的 **1~2 篇**指南核对生效主控切分与 `arch35`/`dav-c310` 核函数源码。
2. **缺线索采集（`910X` 与 `950` 通用）**：仅当缺少错误码与 `stderr`（如仅有 `exit_code=1` 无 `stderr`）或需排除单卡硬件异常，且已获执行权限时按需使用；**已有明确报错码与源码时直接按第一节至第六节排查，不额外跑采集命令；无权限时仅列出建议命令并将验证状态标为 `UNVERIFIED`**。所有采集产物与临时脚本必须写入系统临时目录（`${TMPDIR:-/tmp}`）并在读取后清理，严禁污染工作区。

| 工具 | 适用场景 | 典型采集与解析方式（先核对现场设备编号与工具 `--help`，输出统一指向临时目录） |
| --- | --- | --- |
| `npu-check`（`tool-npu-check`，**仅限 950 C/C++ 单算子**） | `Ascend 950`（`dav-3510`）下 C/C++ 单算子单次下发可执行程序的 GM/L1/L0 越界、核内/跨核同步配对、未初始化读取与单次下发竞争前置检查 | 优先加载 `tool-npu-check` 技能；命令形态：`capture_dir="$(mktemp -d)" && npu-check --tool memcheck [--tool synccheck] [--tool initcheck] [--tool racecheck] -- <app> [args...] >"${capture_dir}/npu-check.log" 2>&1`（须含 `aclrtSynchronizeStream*`；Python/PyTorch 不适用） |
| `msnpureport` | `stderr` 与常规 `plog` 无线索，需导出 Device 侧日志、bbox 事件与寄存器快照 | 在临时目录执行 `msnpureport -a`（若不在 `PATH` 中，常见路径为 `/usr/local/Ascend/driver/tools/msnpureport`）导出全量日志与 bbox（仅 bbox 用 `-t 2`，容器内加 `--docker`；若用 `-g debug` 调高级别，复现采集后须恢复 `-g info`） |
| `asys` | 算子异常退出后需一键归集 Host/Device 现场并配对解析异常文件生成 `info.txt` | `asys collect --task_dir=<运行目录> --output=${TMPDIR:-/tmp}/asys_out_$$` 归集现场；`asys analyze -r <异常报告或采集目录> --output=${TMPDIR:-/tmp}/asys_parsed_$$` 解析产出 `info.txt` 提取错码与故障算子 |
| `msaicerr` | 解析已落盘的 AI Core Error 报告、转换算子二进制 Dump（`.bin`/`.npy`）或做单卡硬件自检 | 需先 `source set_env.sh`（依赖 `ASCEND_OPP_PATH`）；解析报告：`python3 $ASCEND_HOME_PATH/tools/msaicerr/msaicerr.py -p <report_dir> -dev <id> -out ${TMPDIR:-/tmp}/aicerr_out_$$`（`-out` 禁设为 `-p` 子目录）；解析 Dump：`-d <dump_file> -dtype <dtype> -out ${TMPDIR:-/tmp}/aicerr_parsed_$$`；单卡环境自检：`-e -dev <id>` |

完成检查或采集解析出具体故障点、十六进制/十进制错码、`errcode` 或报错关键词后，清理临时目录副产物，结合 `SKILL.md` 第 2.2 节 **P1 -> P6** 与命中指南完成修复。

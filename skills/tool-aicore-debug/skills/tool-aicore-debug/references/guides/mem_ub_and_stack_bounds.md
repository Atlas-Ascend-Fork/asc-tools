# UB 多队列总容量预算、主从子缓冲字节对账与核函数栈边界检查指南

## 一、触发指纹与子例对比

- **典型报错**：`910X` 报 `0x4000000000000000`、`0x4000`、`errcode=154`（`vec_ub_addr_wrap_around`）、`0x1000` / `errcode=53`（`vec_mask_count_illegal`）；**`950` 报 `error code: 341`（256KB UB 越界）、`82` 或 `82, 341`（MTE 写 UB 越界）、`271`（`TPipe` 未初始化或 MPU UB 边界越界），或单块归约 `exit_code=0` 输出未初始化垃圾值**。
- **过/崩子例对比**：
  1. **最小批次（`B=1, T=1`）即报 `0x4000000000000000`**：主控 `Tiling` 在特定通道/头维（如 `K=128`）算出的单步分块（如 `vStep`）偏大，核内 `TBuf::GetWithOffset` 累计偏移超出 `ubRestBytes` 或队列加总突破 192KB 物理 UB；
  2. **列宽或缓冲深度增长后越界**：小列宽或单缓冲通过，列宽增大使单行字节超 UB、开启 `BUFFER_NUM=2` 双缓冲后总和超 192KB、Vector 计算跨出已分配 `LocalTensor`、或掩码/重复次数为 `0` 时报错。
- **30 秒源码搜索词**：同时在 `op_host/` 与生效 `op_kernel/`（如 `arch22`）搜 `InitBuffer`、`GetWithOffset`、`InitLocalBuffers`、`UbCoeff`、`ubRestBytes`、`ubCalSize`、`maxUbSize`、`TBuf`、`TQue`。

## 二、必查参数与公式清单

1. **首要必做步骤：主控 `Tiling` 预算与核内 `InitBuffer` + `GetWithOffset` 逐项字节加减对账（未对完账严禁查单条指令步长或反汇编）**：
   - 遇到 `0x4000000000000000` 时，即使 `B=1, T=1` 最小输入必现，也**必须先做主控与核内的完整字节对账，严禁跳过对账去反汇编 `libascendc_check.so` 或怀疑标准归约指令步长**；
   - 打开当前芯片实际生效的核函数（如 `910B` 对应 `arch22`），逐行抄出：① 所有 `pipe.InitBuffer(que, depth, bytes)` 的总字节 `sum_que`（**同时逐行核对每条 `InitBuffer(bufA, sizeExpr)` 传入的大小变量与紧随其后的 `usedBytes += ...` 记账变量是否同名，防复制粘贴误传另一块更大缓冲的尺寸变量导致隐性多占 UB**）；② 共享工作区 `pipe.InitBuffer(tmpBuff, ubRestBytes)` 内每一次 `tmpBuff.GetWithOffset<T>(elems, offset)` 推进后的最终字节峰值 `max_tmp_bytes`（可直接把报错日志 `args(...)` 转储或主控公式算出的 `vStep`、`alignK` 代入求值）；
   - 将核内真实需求 `max_tmp_bytes` 与主控 `Tiling` 的系数函数（如 `Calc*UbCoeff`、`EvaluateBufferProfile`、`Finalize*FromUb`）逐项相减比对：**重点检查主控是否在某个融合维度（如 `aDk == FUSED_K`）无条件省去了某块临时缓冲（如 `4 * aDk` 的 `broadTmp`），而该缓冲复用仅在新架构（如 `DAV_3510 / A5`）成立、`910B (arch22)` 核函数仍无条件切出并使用该缓冲**，导致 `max_tmp_bytes > ubRestBytes` 且 `sum_que + max_tmp_bytes > 192KB`！
2. **并发存活 `TBuf` / `TQue` 总字节预算公式**：
   - 汇总同一时刻存活的全部队列与临时缓冲：`sum(queueDepth_i * alignedTileBytes_i) + sum(tbufBytes_j) <= maxUbSize`（`GetLibApiWorkSpaceSize` 预留后剩余可用 UB，910B 物理上限通常不超 192KB，严禁调用不存在的 `SetUBSize`）；
   - 双缓冲队列必须乘以 `BUFFER_NUM`（`2`），且切勿漏算 `int8_t` / `uint8_t` 量化输出队列或中间 `float` 升精度缓冲；
   - 单行总字节 `numCol * pixelBytes` 超过可用 UB 时，`Tiling` 不能仅把单次行数保底置 `1` 了事，必须对列维 `numCol` 增加列向二次切分循环。
3. **严格区分字节单位与元素单位**：
   - `pipe.InitBuffer(que, depth, bytes)` 第三个参数与 `GetWithOffset<T>(elems, byteOffset)` 的 `byteOffset` 都是**字节数（且起始地址须 32B 对齐）**；
   - `que.AllocTensor<T>()` 与 Vector 双目/单目连续指令 `Add(dst, src0, src1, calCount)` 传的是**元素个数**，须保证 `calCount * sizeof(T) <= allocatedBytes`。
4. **Vector 掩码、重复次数与负偏移守卫（防 `errcode=53 / 154 / 0x4000`）**：
   - 高级重载 `repeatTimes` 必须落在 `[1, 255]` 内（超 255 须拆循环），且掩码不得全为 `0`；
   - 严禁对 `__ubuf__` / `LocalTensor` 使用负下标或下溢指针；`__aicore__` 函数禁止递归调用与数 KB 局部栈数组（一律改用 `TBuf<TPosition::VECCALC>`）。
5. **`950 (arch35)` 256KB UB 主从口径对齐、特殊寄存器与高阶 API 契约（治 `error code: 341 / 82 / 271`）**：
   - **两代芯片 UB 容量与三类主从口径对齐**：`950` 物理 UB 为 `256KB`（扣除系统预留后约 `248KB~253KB`，区别于 `910B` 的 `192KB`），重点核查：① 半精度（FP16/BF16）输入配单精度（FP32）`tmpBuffer` 时，核内必须按 FP32 32B 对齐步长（8 元素，`xUbAlignB32_`）而非输入类型步长（16 元素，`xTypeUbAlignB32_`）寻址；② 非连续切片视图下，主控 `GetTilingKey` 与核内 `CalculateMask` 必须统一按底层存储轴长 `varStorageInAxis`（或统一逻辑轴长）预算 UB；③ `OFFSET_T = int64_t` 时主控 UB 预算必须按 `sizeof(OFFSET_T)`（8B）扣减索引缓冲，防止按 `4B` 误算导致越界或 `ubIndexFactor` 塌缩为 `0`；
   - **地址特殊寄存器、高阶 API 与单块归约守卫**：① 读取 `GetSpr<SpecialPurposeReg::AR>()` 做无符号 `- 1` 前必须先守卫 `arVal > 0`（防 `0 - 1` 回绕触发 `341`）；② 小列宽分支（如 `cols < 32`）调用 `AscendC::Broadcast` 等高阶 API 前必须先初始化 `TPipe`（防 `271` 野指针）；③ 尾块调用 `AscendC::TopK` 且 `currTileNum < k` 时先补齐填充长度并钳制写出元素数；④ 单分块即可装下的归约必须补齐 `basicBlockLoop == 0` 计算分支，防止跳过归约直接拷出未初始化 UB。

## 三、常见误区（避坑）

- **误区 1**：看到 `B=1, T=1` 最小形状报 `0x4000000000000000`，误以为“输入极小不可能是 Tiling 容量超限”，跳过 `ubRestBytes` 与 `GetWithOffset` 字节加总对账，耗费数十步反汇编检查库研究 `WholeReduceSum` 步长而超时。实际上 `B=1, T=1` 时主控仍会按错误系数算出过大的 `vStep`，直接令 `tmpBuff` 越过 192KB 物理 UB！
- **误区 2**：在 `CheckSplit` 中发现单行超 UB 后写 `rowsPerLoop = std::max(1, maxUb / rowBytes)`，结果 `1 * rowBytes` 依然大于 `maxUb`；或误把元素个数传给 `InitBuffer`、把字节数传给 `Add(..., count)`。

## 四、标准修复代码模板

```cpp
// 1. 主控 Tiling 每步 UB 系数必须覆盖当前架构（如 910B/arch22）核内无条件切出的全部 TBuf 子块
int64_t CalcPerStepUbBytes(int64_t alignDim, bool isArch35) const {
    int64_t coeff = 4 * alignDim + 8; // 状态块与行输出缓冲
    // 若仅 DAV_3510(A5) 核支持省去临时广播/矩阵乘缓冲，910B(arch22) 必须计入该 4*alignDim 字节
    if (!isArch35 || alignDim != FUSED_REDUCE_DIM) {
        coeff += 4 * alignDim;
    }
    return coeff;
}

// 2. 主控 Tiling：同时核算双缓冲 + 升精度缓冲 + 输出队列，超单行容量时启动列切分
uint64_t bytesPerElemBudget = 2 * sizeof(half) + sizeof(float) + 2 * sizeof(int8_t);
uint64_t maxColsInUb = (availableUbBytes / bytesPerElemBudget) & ~31ULL;
if (static_cast<uint64_t>(numCol) <= maxColsInUb) {
    uint64_t rows = availableUbBytes / (static_cast<uint64_t>(numCol) * bytesPerElemBudget);
    tiling.set_rowsPerLoop(static_cast<uint32_t>(rows > 0 ? rows : 1));
    tiling.set_colsPerLoop(numCol);
} else {
    tiling.set_rowsPerLoop(1);
    tiling.set_colsPerLoop(static_cast<uint32_t>(maxColsInUb));
}
```

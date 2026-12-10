# 大尺寸窗口乘法防溢出、有符号索引过滤与分页容量钳制指南

## 一、触发指纹与子例对比

- **典型报错与现象**：`910X` 报 `0x4000000000000000` / `errcode=154`（UB 越界）、`0x800000` / `0x8000`（GM 越界）；**`950` 报 `error code: 334`（SIMT/Vector 负索引无符号回绕读 GM 越界）、`error code: 0` 伴随 `507015`/`507035`（槽位负值或上界越界）**；或 `exit_code=0` 静默产出越界索引、越界踩踏哨兵区（`guard_diff > 0`）、超 `2^31` 元素尾核静默漏算。
- **过/崩子例对比**：
  1. **窗口 32 位溢出**：常规形状通过，单维超 `65536`（如 `W = 131073`）时池化/插值窗口报 UB 越界；
  2. **负索引零扩展**：合法非负下标通过，`indices` 含 `-1`、`padding_idx` 或 `>= num_weights`（测试要求正常返回 `0` 忽略越界项）时触发 `0x800000`；
  3. **分页容量未钳制**：`seqused_k` / `actual_seq_lengths_key` 超过物理块池总容量（尤其 `cmpRatio > 1` 放大后）静默产出越界索引；
  4. **分组/批次尾越界**：`group_index` 覆盖行数小于输入首维 `rowNum`，或 TND 分核尾块 `bIndex++` 后越过 `dimB` 解引用 `actualSeqLengths`。
- **30 秒源码搜索词**：在生效 `op_kernel/`（`arch22` 或 `arch35`）与 `op_host/` 搜 `inLen`、`outLen`、`numWeights`、`paddingIdx`、`blockTable`、`seqused`、`cmpRatio`、`groupIdx`、`bIndex`、`__simt_vf__`、`IsLargeSize`、`crd2idx`、`slot`、`argmax`、`roi_batch_ind`。

## 二、必查参数与公式清单

1. **池化/插值起止下标禁直接算 32 位 `idx * inLen`**：当 `idx` 与 `inLen` 均为 `int32_t`/`uint32_t` 且 `inLen > 65536` 时，`idx * inLen` 会溢出 `2^31 - 1` 变成负数。必须全维度（D/H/W 起止点）改用 `int64_t` 或商余分解公式：
   - 设 `q = inLen / outLen`，`r = inLen % outLen`；
   - 起点 `start = idx * q + (idx * r) / outLen`；
   - 终点 `end = (idx + 1) * q + ((idx + 1) * r + outLen - 1) / outLen`。
2. **动态索引按有符号类型读取并双重过滤**：`int32_t` 负值 `-1` 若经 `uint32_t` 零扩展转 `uint64_t` 会变成 `0x00000000FFFFFFFF`，绕过 `== -1` 判断！必须先按 `int32_t`/`int64_t` 有符号读取符号扩展，再统一过滤 `idx < 0 || idx >= numWeights || idx == paddingIdx`（词嵌入梯度所有核变体如 `default`/`determinist`/`small_dim` 须同步修改）。
3. **分页键值缓存（Paged KV）有效长度与输出索引的真实物理容量钳制**：
   - **严分逻辑页表跨度与物理缓存容量**：页表列宽派生的 `kSeqSize = blockTableCols * blockSize` 只是逻辑寻址槽位，**绝不能拿 `kSeqSize * cmpRatio` 当成物理 token 容量**！真实物理容量只能来自实际键值缓存张量的第 0 维块数：`kvPhysBlocks = kvCache.GetShape().GetDim(0)`，对应物理 token 容量 `kvPhysTokenCap = kvPhysBlocks * blockSize`（不乘 `cmpRatio`！若 `TilingData` 未传该字段，须在主控 `Tiling` 从 `kvCache` 形状提取写入 `TilingData` 传给核函数）；
   - 核函数内：先将展开后的有效序列长度（若乘了 `cmpRatio`，必须在乘完之后）与 `kvPhysTokenCap` 取 `min`，同步用钳制后的块数封顶 `metadata` 循环上界 `s2End`，并对读取出的 `blockId` 守卫 `0 <= blockId && blockId < kvPhysBlocks`，确保写出的任何候选索引严格 `< kvPhysTokenCap`。
4. **专家分组尾行与 TND 批次推进守卫（含成对全零 `[0,0]` 空批次）**：
   - 推进 `groupIdx` 前检查 `groupIdx < groupNum`（未覆盖尾行按算子契约提前结束或置零，禁越界读 `smooth_scales`）；
   - TND 分核扫描前缀和数组（如 `smlag_basic.h` 的 `GetTndSeqLen` 或类似 `while (offset >= cuSeqlens[bIndex]) bIndex++;`）时，**遇到 `cuSeqlens = [0, 0]` 全零空批次会无限递增 `bIndex` 越过 `dimB` 报 `0x8000` 标量越界**：必须在循环条件与解引用前严格守卫 `bIndex <= dimB`（当 `bIndex > dimB` 或首尾偏移相等时立即终止并返回长度 `0`，切勿在主控把 `[0,0]` 拒掉）。
5. **`950 (arch35)` SIMT 负索引有符号归一化、64 位偏移提升与双向槽位/ROI 守卫**：
   - **SIMT（`__simt_vf__`）负索引先行归一化（治 `error code: 334`）**：读取支持负索引（`-dim` 至 `dim - 1`）的输入时，严禁先转 `uint32_t`/`size_t`（`-1` 会零扩展为 `0xFFFFFFFF` 越界读 GM），必须先按有符号 `int64_t` 计算 `normIdx = (rawIdx < 0) ? (rawIdx + axisDim) : rawIdx`，再校验 `0 <= normIdx && normIdx < axisDim`；
   - **SIMT 与主控 64 位偏移全链路提升（治超 `2^31` 元素尾核静默跳过）**：SIMT 尾核行上界 `startRow + perCoreN`、线程步长 `lpInputStride`、大批量基址 `batchBlockIdx * ...`、坐标转线性偏移 `crd2idx` / `get_capacity`，以及主控 `IsLargeSize()` 中的三维乘积 `T * N * C`，必须显式升为 `int64_t` / `uint64_t` 计算；
   - **槽位、反向池化与 ROI 批次双向边界（治 `error code: 0` 与哨兵区踩踏）**：缓存槽位映射必须同时判 `slot < 0 || slot >= cacheLength`（严禁只判 `slot == -1` 漏掉 `-2` 或上界越界）；反向最大池化写回前守卫 `0 <= argmax && argmax < H * W`；`ROI` 算子守卫 `0 <= roiBatchInd && roiBatchInd < batchNum`。

## 三、常见误区（避坑）

- **误区 1**：对测试要求正常跑通的 `seqused_k` 超容量或 `embedding` 越界索引在主控返回 `161002` 报错，直接导致测试脚本异常退出失败。
- **误区 2**：把分页容量 `min` 钳制写在乘以 `cmpRatio` 之前，压缩比放大后最大索引依然越过物理容量。

## 四、标准修复代码模板

```cpp
// 1. 32 位安全窗口起止索引商余分解（防 idx * inLen 溢出）
__aicore__ inline int64_t SafeStartIdx(int64_t idx, int64_t outLen, int64_t inLen) {
    return idx * (inLen / outLen) + (idx * (inLen % outLen)) / outLen;
}
__aicore__ inline int64_t SafeEndIdx(int64_t idx, int64_t outLen, int64_t inLen) {
    return (idx + 1) * (inLen / outLen) + ((idx + 1) * (inLen % outLen) + outLen - 1) / outLen;
}

// 2. 核内有符号索引安全读取与范围过滤（杜绝 uint32 零扩展漏判 -1）
int64_t curIdx = isInt32Index ? static_cast<int64_t>(gmIndicesInt32.GetValue(pos))
                              : gmIndicesInt64.GetValue(pos);
if (curIdx < 0 || curIdx >= numWeights || curIdx == paddingIdx) {
    continue; // 跳过越界与填充索引，禁止写 GM
}

// 3. 分页有效键值长度在压缩比放大后的最终物理块池钳制
int64_t expandedSeqK = static_cast<int64_t>(rawSeqUsedK) * static_cast<int64_t>(cmpRatio);
if (expandedSeqK < 0) expandedSeqK = 0;
if (expandedSeqK > static_cast<int64_t>(kvPhysicalTokenCap)) {
    expandedSeqK = static_cast<int64_t>(kvPhysicalTokenCap);
}
```

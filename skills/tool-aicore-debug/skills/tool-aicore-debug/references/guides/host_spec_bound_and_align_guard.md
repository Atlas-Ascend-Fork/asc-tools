# 算子固定规格上限、维度对齐倍数主控拦截与超大维度多趟拆分指南

## 一、触发指纹与子例对比

- **典型报错**：`0x4000000000000000` / `errcode ∈ {124, 154}`（UB 越界）、`0x10000`（`ADDR_MISALIGN` 地址未对齐）、`0x1000` / `507035`（`INSTR_ILLEGAL_CFG` 指令参数为 0），或**违约格式/超通道上限回落 AICPU 报 `507018`（`21008`）、非法空辅助张量穿透 `op_api` 落入 `tiling` 报 `561103`（`EZ1008`）、`950` 专用切分模板漏拒不支持属性模式（应报 `561002`）**。
- **过/崩子例对比**：
  1. 阶数 `m=8192` 通过，`m=8193` 报 UB 越界；
  2. 权重维度 `N=64` 通过，非 8 倍数 `N=60` 报 MTE 地址未对齐；
  3. 旋转编码等算子 `headDim=4096` 通过，`headDim=8192` 或 `16384` 时单核 UB 可装行数 `ubCapacity / rowBytes` 整除塌缩为 `0` 报 `0x1000`；
  4. `NCDHW` 或 `float32+NDHWC(C<=2048)` 通过，传入 `double+NDHWC` 或 `NDHWC` 且 `C=2049 > AICORE_CHANNEL_LIMIT(2048)` 回落 AICPU 核报 `507018`；或非空 `x` 配 `scale=[0,K]` / `offset=[0]` 穿透至 `tiling` 报 `561103`；
  5. **受限数据类型多段广播回落 AICPU 报 `507018`**：`FLOAT`/`FLOAT16` 多轴交替广播通过，同受限数据类型（如 `DOUBLE`、`INT16`、`UINT16`、`UINT64`、`COMPLEX*`）低段数广播也通过，但受限数据类型在多段交替广播（压缩广播段数超 AICPU 上限，常见 `> 5`）时回落 AICPU 报 `507018`；
  6. **私有存储格式穿透 `op_api` 致 `TransData` 切分报 `561103`（`EZ1008`）**：`FORMAT_ND` 对照通过，传入 `FRACTAL_NZ` / `NC1HWC0` 等私有格式时底层 `*_TransData` 报 `Failed to execute tiling`（`561103`），而公开头文件 `aclnn_*.h` 仅声明支持 `ND` 且 `CheckParams`/`CheckInputParams` 缺失 `CheckFormat`。
- **30 秒源码搜索词**：先打开同目录 `aclnn_*.h` 读 `@param` 注释及同仓接口支持文档（若有），再在主控源码（`*_api.cpp`、`*_infershape.cpp`、`*_tiling*.cpp`、`*_host.cpp`）中搜 `CheckFormat`、`CheckShape`、`CheckDim`、`AICORE_CHANNEL_LIMIT`、`TILE_LENGTH`、`8192`、`4096`、`% 8`、`% 32`。

## 二、必查参数与公式清单

1. **凭三大客观信号判定主控前置 `161002` 拦截（严禁自造转置兜底、空张量短路或陷入 `TransData` 底层调研）**：
   - **核心判定（防无提示脚本 `rc == 0` 误导）**：动手前必查两项源码与文档事实：① 同目录公开头文件 `aclnn_*.h` 的 `@param` 注释（如明确限定 `shape为[1]`、标量或 `[1]`、`数据格式支持ND`）及同仓接口支持文档（若有）；② 底层代码是否已显式拒绝该输入，例如主控 `*_tiling*.cpp` 或 `*_TransData` 抛出 `561103`（如不支持 `scale` 首维 `< 1`、`offset` 为 `[0]` 或私有格式 `FRACTAL_NZ` 无法做 `TransData` 切分），或受限数据类型（`DOUBLE`/`INT16`/`UINT16`/`UINT64`/`COMPLEX*`）回落 AICPU 核在多段交替广播下报 `507018`，或源码定义了 `AICORE_CHANNEL_LIMIT = 2048` 常数且 `CheckTranspose` 原本就不对 `DT_DOUBLE+NDHWC` 或大通道 `NDHWC` 做转置，或突破固定单趟常数 `TILE_LENGTH = 8192` / `SLICE_SIZE_FP16 = 4096` 及硬对齐倍数 `n % 8 == 0`；辅助线索（不可单独作为拒绝依据）：复现脚本是否仅对基准对照组检验参考数值误差而对故障边界子例不算参考值。**只有 ① 或 ② 成立时**才证明该输入属于契约禁止项，**必须在同族主控第一阶段（`CheckFormat` / `CheckShape` / `CheckDim` / 受限类型广播段数校验）直接返回 `161002`（`EZ1001`）或 `100000`/`GRAPH_FAILED` 拦截，严禁擅自新增 `l0op::Transpose` 双向转置/轴重排、`l0op::BroadcastTo` 绕过、将非空主输入配空辅助参数的违约组合短路返回 `0`、或陷入 `TransData`/`Contiguous` 底层实现耗尽步数**。
   - **受限数据类型多段广播段数校验要点**：当两张量按右对齐补 `1` 后，将连续的“同需广播”与“同无需广播”维度合并压缩，若压缩后广播段数超过 AICPU 支持上限（通常为 `5` 段，即 `<= 5` 放行、`> 5` 拒绝）且 `computeType` 属于 AICPU 受限数据类型（如 `DT_DOUBLE`、`DT_INT16`、`DT_UINT16`、`DT_UINT64`、`DT_COMPLEX64`、`DT_COMPLEX128`），立即在 `op_api` 第一阶段返回 `161002`。
   - **私有格式 `TransData` `561103` 快速止损要点**：日志出现 `Failed to execute operator ..._TransData. Reason: Failed to execute tiling`（`561103`）且失败子例含 `FRACTAL_NZ` 等私有格式时，直接对照 `aclnn_*.h` 的 `@param` 数据格式声明检查 `CheckInputParams`/`CheckParams` 是否漏判 `GetViewFormat()/GetStorageFormat() == Format::FORMAT_ND`；确认违约事实后（在允许修改的任务中）直接在主控落盘 `CheckFormat` 返回 `161002` 验证，严禁在 `op_api_stub` 或 `matmul_util` 中反复研究 `TransData` 内部细节空转。
   - **`950 (arch35)` 专用切分模板不支持属性模式的主控 `GRAPH_FAILED`（`561002`）拦截**：当 `950` 某个形状分支（如非末轴 `Nlast` 专用量化模板）在 `op_host` 中仅有动态量化 `tilingKey` 且完全不消费静态量化参数（如忽略 `quant_offset`）时，若输入传入 `static` 静态量化模式，必须在属性解析入口（如 `GetShapeAttrsInfo`）直接返回 `ge::GRAPH_FAILED`（触发 `561002`），严禁去核函数自造未定义的静态量化模板。
   - **同族与全分支一次补齐**：
     ① 线性代数同族算子（如 `sgetrf` 与 `cgetrf`、`sgetri` 与 `cgetri`）必须同时修改单精度与复数全部 `*_host.cpp` 入口，超限时返回 `ACL_ERROR_INVALID_PARAM`（`100000`）；
     ② 旋转位置编码等同时含 `*_infershape.cpp` 与 `*_tiling.cpp`（含大/小 `ntokens` 多个 `tilingKey` 选择分支）的算子，若源码存在固定单趟上限（如 `headDim > 4096`），须在 `infershape` 与 `tiling` 顶层入口统一拦截 `headDim <= 0 || headDim > 4096` 并返回 `GRAPH_FAILED`；`(headDim * sizeof(T)) % 32 != 0` 仅在公开头文件或核内 `DataCopy` 明确要求 32B 行对齐时作为拒绝条件，否则应由核内尾块掩码或 `DataCopyPad` 处理，避免误拦合法维度；
     ③ 分组矩阵乘量化等对齐受限算子，在 `*_tiling.cpp` 解析出输出列宽 `n` 后立即校验 `n <= 0 || (n % 8 != 0)` 并返回 `GRAPH_FAILED`。
2. **仅当源码本身已设计动态列分片且无固定常数上限时的除零保护**：
   - 仅当算子本身专门支持任意超宽列（如通用逐元素量化列向分片算子，无 `4096`/`8192` 规格上限常数）而 `rowsPerLoop = ubSize / rowBytes` 整除变 `0` 时，才将 `rowsPerLoop` 置为 `1` 并启用核内列向分片循环。

## 三、常见误区（避坑）

- **误区 1（最高频退化根源）**：不读 `aclnn_*.h` 的 `@param` 契约与底层已有拒绝断言，看到无提示脚本统一检查返回 `0`，就给 `DT_DOUBLE+NDHWC` / `NDHWC(C>2048)` / 受限类型多段广播硬加 `l0op::Transpose` 转置重排兜底、把非空 `x` 配空 `scale=[0,K]`/`offset=[0]` 短路返回 `0`、给 `950` 仅支持动态量化的专用模板硬造静态量化核、或看到 `TransData` 报 `561103` 陷入底层实现空转。记住：**凡公开头文件明令限制或底层 Tiling/TransData/AICPU/专用模板不支持的非法组合，一律在主控第一阶段返回 `161002` 或 `GRAPH_FAILED`（`561002`）拦截**。
- **误区 2**：修同族模板算子时只改了单精度入口（如 `sgetrf`），漏改复数入口（如 `cgetrf`）；或修 `headDim > 4096` 时只改了 `LARGE_NTOKENS` 条件分支，漏了普通分支与 `infershape` 顶层拦截。修改前务必搜同目录下全部注册入口一次性补齐。

## 四、标准修复代码模板

```cpp
// 模板 1：主控拦截超固定规格阶数与非对齐维度（op_host / infershape）
constexpr int64_t MAX_SUPPORTED_ORDER = 8192;
if (m <= 0 || m > MAX_SUPPORTED_ORDER || n <= 0 || (n % 8 != 0)) {
    return ge::GRAPH_FAILED; // aclnn 封装层对应返回 ACL_ERROR_INVALID_PARAM / 161002
}

// 模板 2：合法超宽单行防止 ubRows 整除变 0，切换行内多趟分片（op_host + op_kernel）
uint32_t rowBytes = headDim * sizeof(half);
if (rowBytes <= maxUbBufBytes) {
    tiling.set_rowsPerLoop(maxUbBufBytes / rowBytes); // 至少为 1
    tiling.set_colsPerPass(headDim);
} else {
    uint32_t maxCols = (maxUbBufBytes / sizeof(half)) & ~31U; // 保持 32B 对齐（half 为 16 元素倍数）
    tiling.set_rowsPerLoop(1);
    tiling.set_colsPerPass(maxCols); // 核函数内对 [0, headDim) 按 colsPerPass 分多趟搬运计算
}
```

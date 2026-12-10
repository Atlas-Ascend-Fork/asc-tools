# 主控切分全局状态污染、模板阈值漏等号与 64 位防溢出指南

## 一、触发指纹与子例对比

- **典型表现**：`exit_code=0` 但精度严重失真、尾块结果全 0；`950` 报 `error code: 95`（漏配 16MB 系统工作区）或 `error code: 263, 82`（全载分支超 512KB L1）；或合法输入在 `GetWorkspaceSize` / `Tiling` 阶段误报 `561002`、`561103`、`561000`。
- **过/崩子例对比**：
  1. **临界点失真**：`K=1024` 和 `K=4096` 都通过，唯独卡在阈值点 `K=2048`（或整除 `tail == 0`）时精度崩坏；
  2. **跨调用污染**：单独运行失败子用例完全正常，但在同一进程连续跑完前置子用例后再跑它就报错或选错核函数；
  3. **双结构失步**：只更新了 `tilingData.matmulTiling`，未同步更新配套 `tilingData.params`（或函数末尾硬编码字面量覆盖了前面算好的字段）。
- **30 秒源码搜索词**：在 `op_host/` 全文搜文件级非 `const` 全局变量、`static `、`tilingKey`、`Special`、`> ` vs `>= `、`matmulTiling`。

## 二、必查参数与公式清单

1. **60 秒直查并清除文件级全局与 `static` 可变切分状态（严禁先读 `op_kernel`）**：
   - 凡遇到“同一输入单跑正常、在同一进程跑完前置子例（如特定 `sparse_mode` 或布局）后再跑就报 `0x800000`/`507015` 或 `tilingKey` 漂移”的跨调用污染现象，**第一步直接在主控切分源码（如 `op_host/` 或 `*_tiling*.cpp`）执行关键词搜索文件级非 `const` 全局变量与 `static` 变量（如 `BENCHMARK_TILING_KEY`），严禁去翻阅数千行的核函数或反汇编 `libcust_opapi.so`**！
   - 将任何保存偏移、模式或 `tilingKey` 覆写值的可变全局/`static` 变量移入每次调用独立零初始化的局部 `TilingContext` 结构体成员（或在主切分入口开头无条件重置为初始默认值），5 分钟内即可完成落盘与增量构建验证。
2. **逐处核查模板准入阈值 `<` 与 `<=`**：对照小分块模板的片上缓冲上限（如小模板最多容纳 `< 2048`，等于 `2048` 时已满溢覆写累加区），把误写的 `if (dim > kThreshold)` 修正为 `if (dim >= kThreshold)`。
3. **整除零尾块与双套 Tiling 结构同步**：
   - 尾块长度必须用 `tailLen = (total % tile == 0) ? tile : (total % tile)`，禁止把整除时的 `0` 下发给核函数；
   - 同时持有 `matmulTiling` 与自定义 `params` 结构体的算子，修改分块尺寸后两边字段必须同步写回，并检查函数末尾有无调试残留的硬编码赋值。
4. **64 位有界整数核算工作区与缓冲跨度**：主控计算 `workspace` 字节数及总元素数一律先转 `uint64_t` 并做乘法溢出检查；写回 `uint32_t` Tiling 字段前确认 `<= UINT32_MAX`。
5. **ACLNN `op_api` 带非零 `viewOffset` 连续切片的视图元数据保护（防 `561103`）**：
   - 预编译框架 5 参数 `executor->CreateView(t, viewShape, storageShape, strides, offset)` 的真实合法性约束为 `0 <= offset <= prod(storageShape)`（可用 `objdump` 反汇编 `libopapi.so`/`libnnopbase.so` 核实，切忌盲猜成 `offset + prod(storageShape) <= baseStorage`）；
   - 当输入是大缓存池的连续切片（`IsContiguous(tensor) == true` 但 `viewOffset > 0`、`storageShape > viewShape`）时，若前置分支多余调用了 `l0op::Contiguous(tensor, executor)`，其内部 `UnSafeReshape`（3 参数 `CreateView`）会把新张量的 `storageShape` 覆写缩窄为 `viewShape` 并保留非零 `viewOffset`，导致后续 `CreateStrideAwareView` 因 `offset > prod(viewShape)` 报 `561103`；
   - 标准修法：在单张量与 `TensorList` 两个同构归一化函数中，凡需调用 `CreateStrideAwareView` 构建带步长视图的已连续张量，**直接传入原始 `tensor`（保留池级 `storageShape`）跳过多余的 `l0op::Contiguous`**；严禁把 `CreateView` 的 `storageShape` 参数改成 `tensor->GetViewShape()`。
6. **内置 V1 通路报片上缓存（`CheckL1SizeLimit` `561103`）超限时的双通路分流核查（兼辨 `tiling` 拒绝违约入参的 `561103`）**：
   - 若输入完全合法而 `op_api` 分发层（如 `CheckV1Functionality` / `CheckV2Perf`）在大卷积核或宽特征图下选走内置 V1 通路触发 `CheckL1SizeLimit`，须同步核查：① `op_api` 是否缺少最小 L1 装载量超限兜底分流至 V2；② V2 算子自身的 `OpDef`、Tiling 与核函数是否已支持当前输入格式（如 `NCDHW` 超 L1 Vector 路径）；
   - **反向辨别**：若 `561103` 的底层报错原文是当前算子 `*_tiling.cpp` 明确拒绝非法辅助张量维度（如非空主输入 `x` 配 `scale` 首维 `< 1` 或 `offset` 形状为 `[0]`，且脚本对该子例不检验参考数值误差），根因属于 `op_api` 第一阶段 `CheckDim`/`CheckShape` 漏检，必须转按 `host_spec_bound_and_align_guard.md` 在 `op_api` 收紧校验直接返回 `161002`，严禁在 `op_api` 将违约组合短路返回 `0`。
7. **`950 (arch35)` 主控过度校验防误拦、16MB 系统工作区与切分元数据完整性**：
   - **四类合法输入防误拦（消除误报 `561002` / `561000`）**：① 零维标量（`dimNum == 0` 配 `dim = -1`）在主控入口补齐标量升 `[1]` 归一化（如 `EnsureNotScalar`）；② 纯逐元素展平核函数移除人为硬编码的 `MAX_INPUT_RANK = 8` 维度上限；③ 非连续/切片输出视图的容量校验不得要求 `prod(y.storageShape) == prod(x.viewShape)`（输出底层存储池可大于逻辑视图，仅在 `prod(y.storageShape) < prod(x.viewShape)` 时拒绝）；④ 主控总行数与字节乘积统一改用 `uint64_t`，防止超 `2^31` 行合法形状因 `uint32_t` 乘法回绕被误判拒绝；
   - **`950` `16MB` 系统工作区补齐（治 `error code: 95`）**：`arch35` 下若自定义 `GetUserWorkspace` 跳过了 `GetLibApiWorkSpaceSize()`（`16MB`），凡走广播或双分支（如 `dCosFlag == 1`）的全部 `tilingKey` 路径，必须在 `workspaces[0]` 加上或取最大 `sysWorkSpaceSize`（16MB）；
   - **切分元数据与全载 L1 守卫**：滑动窗口 `-1` 哨兵值在内外轴切分（如 `SplitPolicy` / `AdjustSinnerAndSouter`）前先归一化为全序列长度，`maskBatch == 1` 显式设置广播掩码类型，拼接 `GetTilingKey` 必须传入真实 `GetKernelType()` 而非硬编码 `0UL`；选全量装载 L1 的 `tilingKey` 前必须校验所需字节 `<= 512KB`（防 `error code: 263, 82`）；`opbase` 空张量归约使用真实输出类型 `ReduceTensorEmpty<OutDType>`，非切分轴显式重置 `sliceStart = 0; sliceStride = 1`（若单算子目录内仅见模板实例化而找不到调度类定义，应沿 `#include` 引用链或在当前工程源码树内按调度类名、`NonContiguous` / `sliceStride` / `patternID` 检索，勿局限单算子子目录）。

## 三、常见误区（避坑）

- **误区 1**：遇到临界尺寸 `K=2048` 精度错时一头扎进几千行核函数逐行比对两个模板，忽略了 `op_host` 里只有一行的模板分发条件 `>` 漏了 `=`。先看主控分走了哪个 `tilingKey` 最快。
- **误区 2**：只用单子例命令验证就以为修好跨调用污染，漏跑同进程多形状连续调用回归。

## 四、标准修复代码模板

```cpp
#include <cstdint>
#include <limits>

// 1. Host 侧 64 位防溢出整数计算辅助（用于 workspace 与跨度核算，勿拷入核函数）
constexpr bool CheckedMulU64(uint64_t a, uint64_t b, uint64_t& out) {
    if (a != 0 && b > std::numeric_limits<uint64_t>::max() / a) return false;
    out = a * b;
    return true;
}
constexpr bool CheckedAddU64(uint64_t a, uint64_t b, uint64_t& out) {
    if (b > std::numeric_limits<uint64_t>::max() - a) return false;
    out = a + b;
    return true;
}

// 2. 消除可变全局状态 + 修正临界阈值漏等号 + 同步写回配套参数
struct PerCallTilingCtx {
    uint64_t tilingKeyOffset = 0; // 每次调用独立初始化为 0，禁止放文件级全局/static
};

if (s2Size >= kSpecialThreshold) { // 注意临界值 2048 必须归入大容量 Special 模板
    SelectSpecialTemplate(ctx, tilingData);
}
tilingData.params.set_baseM(tilingData.matmulTiling.get_baseM());
tilingData.params.set_baseN(tilingData.matmulTiling.get_baseN());

// 3. op_api 归一化：已连续切片直接用原 tensor 建 stride 视图，禁先调 l0op::Contiguous 缩窄 storageShape
if (IsContiguous(tensor)) {
    normalizedTensor = completeStrideMetadata
                           ? CreateStrideAwareView(tensor, name, executor)
                           : l0op::Contiguous(tensor, executor);
}
```

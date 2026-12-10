# 变长序列偏移单调性、跨张量维度契约与空指针校验指南

## 一、触发指纹与子例对比

- **典型报错**：`0x800000`（MTE 越界）、`0x8000`（标量解引用空指针或越界）、`0x10000`（负行长无符号回绕引发地址未对齐）、`950 error code: 95`（核内解引用空输出指针写 DDR 越界），或非法入参未返回 `161001` / `161002` / `561002` / `GRAPH_FAILED`。
- **过/崩子例对比**：单调递增 `cu_seqlens` 且 `S1 <= S2` 的常规子例通过；传入非单调序列（如 `[0, 128, 24]` 产生负行长 `-104`）、末项超总行数 `T`、Q/KV 序列数组长度不一致、查询长度 `S1 > S2`、或必填/配对可选张量传 `nullptr` 时崩溃。
- **30 秒源码搜索词**：在 `op_api/` 与 `op_host/` 中搜 `actualSeqLengths`、`actual_seq`、`cu_seqlens`、`metadata_check`、`s1`、`s2`、`GetOptionalInputTensor`、`CHECK_RET`。

## 二、必查参数与公式清单

1. **必读公开头文件 `@param` 契约，并严分“`nullptr` 空指针（`161001`）”与“`numel == 0` 合法零元素空梯度清零（返回 `0`）”**：
   - **先查公开头文件 `aclnn_*.h` 的 `@param` 形状与必填声明**：动手前先打开同目录 `aclnn_*.h` 逐项核对参数是否必填（如必选输出 `result` 漏入 `CheckNotNull` 会在 `ViewCopy` 触发 `SIGSEGV`，须在 `CheckNotNull` 返回 `161001`）及固定形状约束（如 `@param step ... shape为[1]`，必须在 `CheckShape` 先校验 `step->GetViewShape().GetDimNum() == 1 && step->GetViewShape().GetDim(0) == 1` 返回 `161002`，切勿只拷回检查元素非负而漏放 `shape=[2]` 的错维输入）；
   - **彻底区分“指针为 `nullptr`”与“指针非空的 `0` 元素空张量（`numel == 0`）”**：
     ① **空指针（`tensor == nullptr`）拦截**：前向输入非空（如 `value != nullptr`、`queryRopeOptional != nullptr && keyRopeOptional != nullptr`、`sinks != nullptr`、`probs != nullptr`）且所选核模板无条件写出对应反向梯度时，若梯度输出指针传 `nullptr`（或单侧不配对），手写 `op_api` 直接返回 `ACLNN_ERR_PARAM_NULLPTR`（`161001`），**`950` 自动生成 `op_api` 的算子则在 `op_host` 的 `Tiling` 函数入口直接返回 `ge::GRAPH_FAILED`（触发 `561002`）**，严禁调 `aclrtMalloc` 分配替身缓冲或在多个核头文件里加 `nullptr` 跳过；
     ② **非空指针的零元素合法空梯度（`gradOutput != nullptr && gradOutput->IsEmpty()`）清零非空输出并返 `0`**：反向算子（如 `*Pad*Backward` 共享的 `CommonPad3dBackward`）当 `gradOutput` 指针非空但某前导维长度为 `0`（如 `gradOutput=[1, 0, 4, 4, 4]`、`self=gradInput=[1, 1, 2, 2, 2]`，后三维空间与 `padding` 合法），且源码已有 `EmptyTensor` 分支或测试对 `gradInput` 预填非零值并校验输出误差 `max_abs_err == 0` 时，属于**合法零梯度传播**！必须在空张量分支对非空 `gradInput` 调用框架 `l0op::Fill`（写 `0`）+ `l0op::ViewCopy` 并通过 `AddAsWorkspace` / `GetWorkspaceResult` 正确回填 `workspaceSize` 后正常返回 `0`，**严禁误判为前导维不匹配返回 `161002`**；
   - **在 `op_host`（`gert::Tensor`）读取设备侧 `cu_seqlens` 的最简写法**：当 `op_api` 为自动生成文件而校验位于 `op_host/*_tiling*.cpp` 时，无需 `dlopen` 探针或改 `op_api/CMakeLists.txt`，直接在 `op_host` 中 `#include "acl/acl_rt.h"`，调用 `aclrtMemcpy(hostVec.data(), bytes, tensor->GetData<int32_t>(), bytes, ACL_MEMCPY_DEVICE_TO_HOST)` 即可安全拷回小整数数组，校验元素个数 `>= 2`、首项 `== 0`、单调不减；**成对全零（`[0, 0]`）属合法退化输入必须放行并交核内 `bIndex <= dimB` 守卫**，仅当 `seqlens.back() > 0 && seqlens.back() != expectTotal` 时判违约。
2. **双侧变长序列元素个数对齐**：同时存在 Q 侧与 KV 侧序列长度数组时，必须先校验 `qSeqLen.size() == kvSeqLen.size() && qSeqLen.size() == batchSize`，禁止直接拿 Q 侧长度做下标循环读取 KV 侧数组。
3. **累积序列（TND / 前缀和）单调性、总长边界与“全零填充空批次”区分（关键防误拦）**：
   - 首项与单调性：带前导零的 `cu_seqlens` 须满足 `seq[0] == 0`，且对全部 `i >= 1` 满足 `seq[i] >= seq[i - 1]`，末项 `seq.back() <= totalTokens`（超出 `totalTokens` 必在主控拦截）；
   - **严禁误拦成对全零填充空批次（如 `cu_seqlens_q = [0, 0]` 且 `cu_seqlens_kv = [0, 0]`）**：图模式或预分配缓冲调用下，Q 与 KV 的 `cu_seqlens` 同时全为 `0`（`qSeq.back() == 0 && kSeq.back() == 0`，表示当前批次有效 token 数为 `0`）属于**合法退化调用**！若该子例触发 AI Core `0x8000` 标量越界（如 `smlag_basic.h` 等核函数递增 `bIndex` 时未判 `bIndex <= dimB` 越界读前缀和数组），**必须在核函数内补 `if (bIndex <= 0 || bIndex > dimB)` 边界保护使其安全返回 `0`，严禁在主控强制 `qSeq.back() == totalQ` 把全零退化子例报错拦掉**；
   - **不对称部分长度（`qSeq.back() > 0 && qSeq.back() != totalQ`）的主控拦截**：当 `qSeq.back() > 0` 但不等于 `totalQ`（如 `T1=64` 而 `cu_seqlens_q=[0, 32]`、`cu_seqlens_kv=[0, 1024]`），属于跨参数累加和不一致，在主控第一阶段返回错误码拦截。
4. **跨张量序列关系与 `950 op_host` 耦合维度公式契约**：
   - 对因果掩码、闪电索引（Lightning Indexer）等要求查询位置不超键值范围的算子，主控须严格校验每个批次及总维度满足 `S1 <= S2`（TND 模式下同步校验每段 `qLen_i <= kLen_i`）；
   - **`950` 跨张量公式与无广播维度相等校验（返 `ge::GRAPH_FAILED -> 561002`）**：当展平输入维度与步长/头维存在固定公式关系（如 `kFlat` 末维必须严格等于 `stemStride * dimQk`），或算子定义无广播语义而关联张量对应轴不等（如 `value.GetDim(0) != key.GetDim(0)`）时，必须在 `op_host` 的 `ValidateShape` / `Tiling` 入口直接返回 `ge::GRAPH_FAILED`，严禁在核函数内截断下标或私自补广播步长。
5. **同批多组边界输入的全量契约一次性核查**：
   - 当同一任务包含合法对照与多组违约边界输入（如空指针 `SIGSEGV`、非法空维度、非 `FORMAT_ND` 存储格式、`lse` 末轴维度不等于 `N1/N2` 或 `N1`、不对称 `cu_seqlens_q` 累加和 `!= T1`）且除 `SIGSEGV` 外均静默返回 `0` 时，应将所有违约输入与合法对照逐参数核对清楚；在获准修改 `op_host` 的前提下，无需手写 `op_api` 包装，可直接在已纳入编译的 `op_host/*_tiling*.cpp`（如 `GetBaseShapeInfo`）一次性补齐全部违约校验并返回 `GRAPH_FAILED`（框架在 `GetWorkspaceSize` 第一阶段自动转换为非零错误码返回），随后按原工程构建与运行命令实测核实。
6. **子校验返回码透传**：检查主控入口调用的 `CheckSeqLen*`、`CheckShape*` 子函数返回值是否被赋给局部变量后漏写 `if (ret != SUCCESS) return ret;`。

## 三、常见误区（避坑）

- **误区 1**：把测试脚本中本就正常拦截的另一条异常子例误当成故障去改，浪费排查时间；开工先逐个子例核对测试脚本期望是跑通还是抛错。
- **误区 2**：只在核函数给负行长加 `return` 而不补主控校验，导致测试脚本断言 `GetWorkspaceSize` 返回 `161002` 失败。主控拦截与核内 `<= 0` 保护应同时具备。

## 四、标准修复代码模板

```cpp
// 主控侧（op_host / op_api）：校验跨张量序列长度关系与累积序列单调不减
static ge::graphStatus CheckVarlenAndSeqRelation(const int64_t* qSeq, size_t qCnt,
                                                 const int64_t* kSeq, size_t kCnt,
                                                 int64_t totalQ, int64_t totalK,
                                                 bool hasLeadingZero) {
    if (qSeq == nullptr || kSeq == nullptr || qCnt == 0 || qCnt != kCnt) {
        return ge::GRAPH_FAILED;
    }
    if (hasLeadingZero && (qSeq[0] != 0 || kSeq[0] != 0)) {
        return ge::GRAPH_FAILED;
    }
    int64_t prevQ = hasLeadingZero ? 0 : 0;
    int64_t prevK = hasLeadingZero ? 0 : 0;
    const size_t startIdx = hasLeadingZero ? 1 : 0;
    for (size_t i = startIdx; i < qCnt; ++i) {
        if (qSeq[i] < prevQ || kSeq[i] < prevK) return ge::GRAPH_FAILED; // 禁止非单调负行长
        const int64_t curQLen = qSeq[i] - prevQ;
        const int64_t curKLen = kSeq[i] - prevK;
        if (curQLen > curKLen) return ge::GRAPH_FAILED;                  // 契约要求 S1 <= S2
        prevQ = qSeq[i];
        prevK = kSeq[i];
    }
    if (prevQ > totalQ || prevK > totalK) return ge::GRAPH_FAILED;
    // 注意：若 prevQ == 0 && prevK == 0（成对全零空批次），属合法填充退化输入，勿在此处拦截，由核内 bIndex <= dimB 守卫处理；
    // 仅当 prevQ > 0 && prevQ != totalQ（非零但不对称部分长度）时在主控拦截：
    if ((prevQ > 0 && prevQ != totalQ) || (prevK > 0 && prevK != totalK)) return ge::GRAPH_FAILED;
    return ge::GRAPH_SUCCESS;
}

// 2. op_host (gert::Tensor) 直接 D2H 拷回校验 cu_seqlens + 反向 op_api 条件必选梯度输出判空
// op_host: aclrtMemcpy(vec.data(), bytes, tensor->GetData<int32_t>(), bytes, ACL_MEMCPY_DEVICE_TO_HOST);
// op_api (*Grad*GetWorkspaceSize): 严禁 aclrtMalloc 替身缓冲，直接返回 161001
if (value != nullptr && dValueOut == nullptr) return ACLNN_ERR_PARAM_NULLPTR;
if ((queryRopeOptional != nullptr || keyRopeOptional != nullptr) &&
    (dQueryRopeOutOptional == nullptr || dKeyRopeOutOptional == nullptr)) {
    return ACLNN_ERR_PARAM_NULLPTR;
}

// 3. 反向算子合法零元素空梯度（gradOutput != nullptr && gradOutput->IsEmpty()）：将非空 gradInput 显式清零并返回 0
if (gradOutput->IsEmpty()) {
    if (!gradInput->IsEmpty()) {
        auto zeroOut = l0op::Fill(gradInput, zeroScalar, executor);
        CHECK_RET(zeroOut != nullptr, ACLNN_ERR_INNER_NULLPTR);
        auto copyOut = l0op::ViewCopy(zeroOut, gradInput, executor);
        CHECK_RET(copyOut != nullptr, ACLNN_ERR_INNER_NULLPTR);
    }
    // 通过当前工程框架接口（如 GetWorkspaceResult / ConvertToWorkspace）回填真实 workspaceSize，切忌漏回填或误报 161002
    return executor->ConvertToWorkspace(workspaceSize, executorOut);
}
```

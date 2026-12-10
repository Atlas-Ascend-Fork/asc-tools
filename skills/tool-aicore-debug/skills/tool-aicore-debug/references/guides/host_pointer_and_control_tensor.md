# 主机指针属性识别与控制张量（分组 / 页表）主控校验指南

## 一、触发指纹与子例对比

- **典型报错**：`0x800000`（MTE 读写越界）、`0x8000`（标量访存异常）、`507015`，或核内死循环触发 `507014` / `exit_code=124`；或异常用例未按预期返回 `161002`。
- **过/崩子例对比**：设备侧合法非负 `group_list` / `state_block_table` 子例通过；传入 `[-1]` 负数分组、总和或末项超输入总行数 `M`、显式越界块号 `>= block_num`、非法枚举属性（如 `cmpRatio`/`cacheMode`），或传入主机侧缓冲（`host_placed`）时崩溃。
- **30 秒源码搜索词**：在 `op_api/`（`aclnn_*.cpp`）与 `op_host/` 中搜 `groupList`、`group_list`、`BlockTable`、`GetPlacement`、`GetData`、`CommonProcess`、`CheckParams`。

## 二、必查参数与公式清单

1. **严分“主控报错型控制张量”与“核内掩码型分页页表”**：
   - **主控报错拦截（返回 `161002`）**：分组矩阵乘 `group_list`（含负值、前缀和非单调、累加或末项超总行数 `M`），以及直接按块号写状态池的压缩算子 `Compressor`（`aclnnCompressor`）的 `state_block_table`（块号 `< 0` 或 `>= state_cache.dim0`，以及非法 `cmpRatio`/`coff`/`cacheMode` 属性），统一在主控第一阶段返回 `ACLNN_ERR_PARAM_INVALID`（`161002`）；
   - **严禁在 `op_api` 报错的分页注意力页表**：凡属分页注意力/闪电索引器（`QuantLightningIndexer`、`QuantLightningIndexerV2`、`MlaProlog*`、`*PagedAttention*`）的 `block_table` 与 `seqused_k`，合法用例常在 `block_table` 未使用的尾部列填入 `-1` 占位或传入超容量 `seqused_k`，**绝不能在 `op_api` 校验整张 `block_table` 返回 `161002`**（必误杀合法对照组）！必须立刻转查 `references/guides/mem_window_overflow_and_index_clamp.md`，在 `op_host` 下发物理块数并在核函数内跳过越界块号、钳制 `seqused_k`。
2. **双重判定真实内存位置**：调用方未显式调用 `aclSetTensorPlaceMent` 时，`tensor->GetPlacement()` 可能保持默认值 `0`，不能单独作为主机/设备指针依据，必须同时调用 `aclrtPointerGetAttributes` 核对 `attr.location.type == ACL_MEM_LOCATION_TYPE_DEVICE`。
3. **控制张量元素值域完整约束**：
   - 计数模式（每组行数）：每个元素 `v_i >= 0`，且累加和 `sum(v_i) <= totalRows`（用 `int64_t` 累加防溢出）；
   - 前缀和模式（累积结束行）：`v_0 >= 0`、`v_i >= v_{i-1}`（单调不减），且末项 `v_{G-1} <= totalRows`；
   - `Compressor` 状态块表与属性（主控拦截型）：每个元素 `0 <= id < stateCache.dim0`，同时同步核对 `op_host` 既有属性范围（如 `cmpRatio`、`coff`、`cacheMode` 枚举合法性）在第一阶段一并校验返回 `161002`。
4. **主机侧输入张量的设备搬运（两阶段安全写法）**：若接口契约允许 `groupList` 等小控制张量位于主机内存（用 `tensor->GetPlacement() != 0 || !isDevice` 双重识别），在 `op_api` 第一阶段只做同步读取校验（切忌调 `AllocTensor`）；当主机侧控制张量需要传给设备核函数时，若框架 `ConvertToTensor` 未自动生成 H2D 拷贝，最简可靠做法是在 `op_host` Tiling 将该小数组（通常几十个元素）直接拷贝进 `TilingData` 定长数组字段传给核函数，或在第二阶段 `aclnn*` 执行入口分配临时设备缓冲 `aclrtMemcpyAsync(..., ACL_MEMCPY_HOST_TO_DEVICE, stream)`（同步在流结束后释放），严禁把主机虚拟地址直接传给核函数。
5. **自动生成 `op_api` 入口包装的符号可见性与头文件顺序铁律（防 `passed=0` 全败）**：
   - 工程默认带 `-fvisibility=hidden` 编译 `libcust_opapi.so`！若新建 `aclnn_*_wrap.cpp` 通过 `#define aclnnXxx XxxAutogen` + `#include "aclnn_xxx.cpp"` 包装生成文件，**必须严格遵守两条铁律**：
     ① **先 `#include "aclnn_xxx.h"`，再写 `#define` 宏重命名与 `#include "aclnn_xxx.cpp"`**（若先 `#define` 再包含头文件，头文件上的默认可见性声明会被转移给内部符号，导致真实外部入口变成隐藏局部符号，`ctypes`/`dlopen` 找不到符号或全挂！）；
     ② **外层包装函数定义必须显式写 `extern "C" __attribute__((visibility("default"))) aclnnStatus aclnnXxxGetWorkspaceSize(...)` 与 `aclnnXxx(...)`**；修改 `op_api/CMakeLists.txt` 从 `api_src` 移除原生成 `.cpp`、加入包装 `.cpp` 并加上 `target_include_directories(cust_opapi PRIVATE ${ASCEND_AUTOGEN_PATH})`，构建后用 `nm -D` 确认两个 `aclnn*` 符号均为 `T`（全局导出）！

## 三、常见误区（避坑）

- **误区 1**：在 `op_api` 直接对设备张量执行 `reinterpret_cast<const int64_t*>(tensor->GetData())[i]`，必触发主控 CPU `SIGSEGV` 段错误。
- **误区 2**：在第一阶段 `aclnn*GetWorkspaceSize` 内调用 `executor->AllocTensor` 试图重绑主机张量，破坏两阶段执行契约导致 `507015` 或空指针崩溃。
- **误区 3**：改 `op_host` 的 `TilingInputsDataDependency` 试图在图模式主控读取设备侧页表，在单算子 `aclnn` 路径下主机侧拿不到设备数据导致校验被跳过。小控制张量直接在 `op_api` 用同步拷回缓冲校验最稳妥。

## 四、标准修复代码模板

```cpp
#include "acl/acl_rt.h"
#include <cstdint>
#include <vector>

static bool ReadSmallIntTensorToHost(const aclTensor* tensor, int64_t elemCnt,
                                     aclDataType dtype, std::vector<int64_t>& out) {
    if (tensor == nullptr || elemCnt < 0 || elemCnt > 65536) return false;
    out.assign(static_cast<size_t>(elemCnt), 0);
    if (elemCnt == 0) return true;
    void* rawPtr = tensor->GetData();
    if (rawPtr == nullptr) return false;

    aclrtPointerAttributes attr{};
    const aclError attrRet = aclrtPointerGetAttributes(rawPtr, &attr);
    const bool isDevice = (attrRet == ACL_SUCCESS &&
                           attr.location.type == ACL_MEM_LOCATION_TYPE_DEVICE);
    const size_t elemBytes = (dtype == ACL_INT32) ? sizeof(int32_t) : sizeof(int64_t);
    std::vector<uint8_t> buf(static_cast<size_t>(elemCnt) * elemBytes);
    if (isDevice) {
        if (aclrtMemcpy(buf.data(), buf.size(), rawPtr, buf.size(),
                        ACL_MEMCPY_DEVICE_TO_HOST) != ACL_SUCCESS) {
            return false;
        }
    } else {
        std::memcpy(buf.data(), rawPtr, buf.size());
    }
    for (int64_t i = 0; i < elemCnt; ++i) {
        out[i] = (dtype == ACL_INT32)
                     ? static_cast<int64_t>(reinterpret_cast<const int32_t*>(buf.data())[i])
                     : reinterpret_cast<const int64_t*>(buf.data())[i];
    }
    return true;
}

static aclnnStatus ValidateGroupList(const aclTensor* groupList, int64_t groupCnt,
                                     int64_t totalRows, int64_t groupListType) {
    std::vector<int64_t> vals;
    if (!ReadSmallIntTensorToHost(groupList, groupCnt, groupList->GetDataType(), vals)) {
        return ACLNN_ERR_PARAM_INVALID; // 161002
    }
    int64_t prevOrSum = 0;
    for (int64_t v : vals) {
        if (v < 0) return ACLNN_ERR_PARAM_INVALID;
        if (groupListType == 0) { // 前缀和模式
            if (v < prevOrSum || v > totalRows) return ACLNN_ERR_PARAM_INVALID;
            prevOrSum = v;
        } else {                  // 计数模式
            if (v > totalRows - prevOrSum) return ACLNN_ERR_PARAM_INVALID;
            prevOrSum += v;
        }
    }
    return ACLNN_SUCCESS;
}

// 模板 2：包装 autogen/aclnn_xxx.cpp 时的正确头文件顺序与默认符号导出（防 -fvisibility=hidden 隐藏入口）
#include "aclnn_xxx.h" // 必须放在 #define 之前！
#define aclnnXxxGetWorkspaceSize XxxAutogenGetWorkspaceSize
#define aclnnXxx XxxAutogenRun
#include "aclnn_xxx.cpp"
#undef aclnnXxx
#undef aclnnXxxGetWorkspaceSize

extern "C" __attribute__((visibility("default")))
aclnnStatus aclnnXxxGetWorkspaceSize(/* 同原签名 */) {
    // 先做参数/块表值域校验，违约返回 161002，通过则转发 XxxAutogenGetWorkspaceSize(...)
}
extern "C" __attribute__((visibility("default")))
aclnnStatus aclnnXxx(void* workspace, uint64_t workspaceSize, aclOpExecutor* executor, aclrtStream stream) {
    return XxxAutogenRun(workspace, workspaceSize, executor, stream);
}
```

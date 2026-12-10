# 标量写 UB/GM 缓存刷写、多核生产者消费者握手与尾块归约精度指南

## 一、触发指纹与子例对比

- **典型表现**：`exit_code=0` 无硬件报错，但输出张量出现偶发非确定性大误差（`deterministic=false`）、固定相对误差、`NaN` 或随机旧值残留。
- **过/崩子例对比**：
  1. **多核偶发非确定算错（`deterministic=false`）**：单核小尺寸（如 `n=256`）100% 确定性通过，进入多核协作分块尺寸（如 `n >= 1024`）后同一输入重复运行 20~30 次偶发 1~数次残差超阈值；
  2. **尾块或标量改写丢失**：64 元素整倍数维度通过，非 64 对齐维度归约均值/方差严重偏大或变 `NaN`；或标量 `SetValue` 改写 UB 槽位再转 Vector/MTE 搬运时丢失改写值；
  3. **小维度整步跳过或副输出残留**：小头维（`elems < 64`）整步量化失效输出原值，或 `RMS_NORM` 模式下 `mean` 副输出含脏数据。
- **30 秒源码搜索词**：在生效 `op_kernel/` 及**全部被引用的子模块头文件**中搜 `SetValue`、`GetValue`、`CopyOut`、`DataCacheCleanAndInvalid`、`SINGLE_CACHE_LINE`、`MTE3_S`、`ONE_REPEAT`、`FP32_ONE_REPEAT_NUM`、`hRepeatTime`、`Dcci`、`Duplicate`、`DoSum`、`PipeBarrier`。

## 二、必查参数与公式清单

1. **多核生产者 `MTE3` 写共享 GM 数据 + `S-pipe` 写标志位通知消费者的跨核竞态（治 `deterministic=false` 偶发算错）**：
   - **先通读全部子模块再编译**：多文件核函数（如外层 `*_kernel.cpp` 调子模块 `kernel/*.hpp`）重编一次耗时数百秒，**切忌只看外层文件与同族模板的表层差异就匆忙启动构建**！必须先沿生效多核路径打开所有子模块头文件，重点排查**用软件 GM 标志位自旋同步的生产者-消费者握手**（如主核 0 用 `MTE3` `DataCopy(dataGm[offset], ...)` 写出主元列/共享分块后，外层经 `S-pipe` 调 `flagGm.SetValue(...)` + `dcci` 广播就绪信号，其余从核 `1..N-1` 自旋等信号后用 `MTE2` `DataCopy` 读取 `dataGm`）；
   - **双重缺失根因**：硬件 `CrossCoreSetFlag<..., PIPE_MTE3>` 会自动等待 `MTE3`，但**软件 `S-pipe` 写标志位与 `PIPE_MTE3` 完全异步，且各核缓存行不自动同步**！若 `CopyOut` 内只有 `DataCopy(dataGm[offset], ...)` 就直接返回发信号，一方面 `S-pipe` 标志可能早于 `MTE3` 写完发出，另一方面刚写出的 `dataGm` 未刷出缓存会导致从核 `MTE2` 间歇性读到旧列数据；
   - **标准修法**：紧接生产者 `DataCopy(dataGm[offset], local, elemCount)` 之后、任何 `S-pipe` 信号发布之前，**必须同时补齐两件事**：
     1. 插入 `HardEvent::MTE3_S` 流水同步屏障（`FetchEventID` -> `SetFlag<HardEvent::MTE3_S>` -> `WaitFlag<HardEvent::MTE3_S>`），保证 `MTE3` 搬出完成后 `S-pipe` 才发信号；
     2. 按 **64 字节缓存行步长**（`step = 64 / sizeof(T)`）循环覆盖 `[offset, offset + elemCount)` 全区间（含末尾不足 64B 的尾行），逐行调用 `DataCacheCleanAndInvalid<T, CacheLine::SINGLE_CACHE_LINE, DcciDst::CACHELINE_OUT>(dataGm[pos])`。
2. **单核标量改写 UB / GM 后的缓存一致性**：
   - 标量单元（Scalar）走独立 D-Cache，凡用 `ubTensor.SetValue(idx, val)` 或指针改写 UB 后交由 Vector / MTE 读取前，必须调 `DcciUBImpl`（或 `DataCacheCleanAndInvalid`）并插入 `PipeBarrier<PIPE_V>()`；
   - 标量直接写 `__gm__` 后紧接对同一缓存行做 MTE 搬运或 `SetAtomicAdd` 写回前，必须先对该 GM 地址执行 `DataCacheCleanAndInvalid<..., SINGLE_CACHE_LINE, CACHELINE_OUT>` + `PipeBarrier<PIPE_ALL>()`。
3. **Vector 清零初始化、非对齐尾块归约与副输出完整性**：
   - `Duplicate(sumBuf, 0.0f, len)` 后进入循环累加前必须补齐 `PipeBarrier<PIPE_V>()`；
   - `DoSum` / `ReduceSum` 处理不足一个 repeat 的尾块时，必须先把对齐补齐槽位清 `0` 或设精确掩码；融合算子非空可选副输出（如 `RMS_NORM` 下的 `meanOut`）须按契约零初始化写回。
4. **Vector `MaskNorm` 循环重复次数整除归零（整步量化/缩放静默跳过）**：
   - 昇腾 Vector 单次满掩码重复宽度为 **256 字节**（`float` 为 `FP32_ONE_REPEAT_NUM = 64` 元素，`half` 为 `128` 元素，务必实查头文件常量定义）；
   - 当 `Init()` 算 `hRepeatTime = totalElems / FP32_ONE_REPEAT_NUM` 时，`totalElems < 64` 会整除为 `0` 令快路径 `for` 循环执行 0 次；须计算 `hRepeatAligned = (totalElems % FP32_ONE_REPEAT_NUM == 0) ? 1 : 0`（并把易截断的 `uint8_t repeatStride` 扩为 `int64_t`），在 K/V 等全部同构快路径 `if` 末尾追加 `&& this->hRepeatAligned == 1`。
5. **`950 (arch35)` 多核启动空闲向量核输出初始化守卫（防多核越界脏写）**：
   - 当主控启动的向量核数大于实际分到前置工作块的核数（`vBlockIdx >= preBlockTotal`）时，空闲核内的分块偏移或长度未初始化；执行多核 `InitOutput` 或前置清零写回 GM 前，必须先加 `if (vBlockIdx < preBlockTotal)` 守卫，严禁无任务空闲核向输出张量写数据。

## 三、常见误区（避坑）

- **误区 1**：排查多核偶发算错（`deterministic=false`）时，只拿顶层 `*_kernel.cpp` 和同仓工具类比对 `CrossCoreWaitFlag` 就急着重编（白白耗掉 400 秒编译时间），漏查了子模块头文件里 `DataCopy` 写共享列后未做 `MTE3_S` + 逐缓存行 `dcci` 就经 `S-pipe` 发标志位的真正竞态点。
- **误区 2**：去系统共享 CANN 安装目录搜同名算子或上网抓历史代码耗尽时间；应直接在当前工作区 `op_kernel/` 内按上面清单逐项核查并一次性落盘补丁。

## 四、标准修复代码模板

```cpp
// 1. 多核生产者经 MTE3 写共享 GM 后、经 S-pipe 发就绪信号前的 MTE3_S 屏障 + 逐 64B 缓存行刷出
DataCopy(dataGm[offset], colLocal[idx], blockM);
const event_t evMte3ToS = static_cast<event_t>(GetTPipePtr()->FetchEventID(AscendC::HardEvent::MTE3_S));
AscendC::SetFlag<AscendC::HardEvent::MTE3_S>(evMte3ToS);
AscendC::WaitFlag<AscendC::HardEvent::MTE3_S>(evMte3ToS);
constexpr int32_t ELEMS_PER_CACHELINE = 64 / static_cast<int32_t>(sizeof(T));
for (int32_t i = 0; i < blockM; i += ELEMS_PER_CACHELINE) {
    AscendC::DataCacheCleanAndInvalid<T, AscendC::CacheLine::SINGLE_CACHE_LINE,
                                      AscendC::DcciDst::CACHELINE_OUT>(dataGm[offset + i]);
}
if (blockM > 0) { // 确保跨越缓存行边界时的末尾元素所在缓存行也被刷出
    AscendC::DataCacheCleanAndInvalid<T, AscendC::CacheLine::SINGLE_CACHE_LINE,
                                      AscendC::DcciDst::CACHELINE_OUT>(dataGm[offset + blockM - 1]);
}
// 此后外层再执行 flagGm.SetValue(...) + DataCacheCleanAndInvalid(flagGm) 才对从核 MTE2 安全可见

// 2. 标量改写 UB 后刷出 D-Cache + Duplicate 累加栅栏
AscendC::Duplicate<float>(sumLocal, 0.0f, alignElems);
AscendC::PipeBarrier<PIPE_V>();
for (uint32_t i = validElems; i < alignElems; ++i) {
    tailBuf.SetValue(i, 0.0f);
}
AscendC::DcciUBImpl<uint32_t, AscendC::CacheLine::ENTIRE_DATA_CACHE,
                    AscendC::DcciDst::CACHELINE_OUT>();
AscendC::PipeBarrier<PIPE_V>();
AscendC::Add(sumLocal, sumLocal, tailBuf, alignElems);

// 3. MaskNorm 快路径防止 totalElems < 64 时 hRepeatTime = totalElems / 64 整除为 0 跳过循环
this->hRepeatAligned = (this->kvHeadNum * hiddenSize % FP32_ONE_REPEAT_NUM == 0) ? 1 : 0;
if (onceStep * this->kvHeadNum < MAX_UINT8 && repeatStrideF < MAX_UINT8 && this->hRepeatAligned == 1) {
    // K 与 V 两处同构分支须同步加守卫
}
```

# 基于 Ascend C Toolkit 插件的 Add 算子性能调优

本文以固定 Shape 的 Add 算子为例，使用 Ascend C Toolkit 插件完成性能报告查看、瓶颈定位与优化效果分析。优化方法包括多核切分、大块搬运、双缓冲机制，以及合理采用L2 Cache bypass。具体代码请参考 [add.asc](https://gitcode.com/cann/asc-devkit/blob/9.3.0-beta.1/examples/01_simd_cpp_api/05_best_practices/00_vector_compute/add_high_performance/add.asc)。

## 1. 案例介绍

### 1.1 算子规格

Add 执行两个矩阵的逐元素相加：

$$
z_{i,j}=x_{i,j}+y_{i,j}
$$

| 输入/输出 | Shape | 数据类型 | 存储布局 |
|---|---|---|---|
| x | 8192 × 8192 | half（float16） | 连续行存储 |
| y | 8192 × 8192 | half（float16） | 连续行存储 |
| z | 8192 × 8192 | half（float16） | 连续行存储 |

### 1.2 采集环境与优化路径

**采集环境**

| 使用产品 | 使用的 CANN 软件版本 |
|---|---|
| Ascend 950PR&950DT 系列产品 | ≥ CANN 9.3.0 |

**优化路径**

| Case | 优化策略 |
| --- | --- |
| case0 | 单核标量计算，作为基线 |
| case1 | 使用向量 Add 替换标量循环 |
| case2 | 沿行方向均匀切分到多核 |
| case3 | 增大单次搬运和计算粒度 |
| case4 | 使用 Ping/Pong 双缓冲 |
| case5 | 为 x、y 设置 L2 Cache bypass |

## 2. 使用插件获取和查看性能数据

### 2.1 打开工程与切换 Case

在 VS Code 中打开算子文件，确认 Ascend C Toolkit 的环境脚本指向实际 CANN 安装位置。本工程配置为 `/usr/local/Ascend/cann/set_env.sh`，上板分析工具为 `npu-compute`。

Case 在**编译时**选择：`CMakeLists.txt` 中的 `SCENARIO_NUM` 通过 `SCENARIO` 宏控制执行分支。

以 case3 为例，工程匹配的构建需要按照 `SCENARIO_NUM=3` 设置，若改为 0～5 即可构建其他版本：

程序启动日志应显示 `Running case 3...`；`Case 3 completed.` 表示程序执行结束。

### 2.2 上板采集

1. 在插件操作面板中，点击“性能调优”下“上板分析”右侧的齿轮，确认使用 `npu-compute`。
2. 为6个case选择相同的采集指标。本文分析主要使用 `PipeUtilization`、`Pipeline`、`Memory`、`L2Cache`，已有报告还包含 `ArithmeticUtilization`、`MemoryUB`、`ResourceConflictRatio`。
3. 点击“上板分析”，按界面提示确认采集。插件会先编译，再运行采集，并自动打开报告。检查终端中的 case 编号、目标程序路径和实际采集命令。
4. 当前插件实现将报告写入 `.vscode/opprof/npu-compute_<timestamp>/result.npu-rep`。
5. 对 case0～case5 分别执行上述流程，记录精度结果、编译参数及采集配置。

插件入口介绍见《[使用操作文档](../introduction.md#性能数据采集)》。

### 2.3 本文的统计口径

| 指标 | 数据来源 | 本文使用方式 |
|---|---|---|
| Task Duration（μs） | `summary.jsonl` 的 `OpInfoSummary` | 报告记录的整体任务耗时；用于计算加速比，不等于包含数据生成和文件读写的应用总耗时 |
| `aiv_time(us)` | `PipeUtilization.csv` | 有效 AIV 数据行的算术均值 |
| `aiv_*_time(us)` | `PipeUtilization.csv` | 各流水活跃时长的单核均值 |
| `aiv_*_ratio` | `PipeUtilization.csv` | 各核流水占比的算术均值，以百分数展示 |
| L2 命中率 | `summary.jsonl` 的 `L2Cache` | 报告汇总值，字段单位已为百分数 |

## 3. 逐步优化与性能分析

### 3.1 Case 0：单核标量版本（基线）

**实现方式**：单核处理完整输入，每轮搬运 4096 个 half，通过标量单元逐元素读取、转换、相加并写回 UB。

```cpp
for (uint32_t i = 0; i < curLen; i++) {
    float xVal = (float)xLocal.GetValue(i);
    float yVal = (float)yLocal.GetValue(i);
    zLocal.SetValue(i, (half)(xVal + yVal));
}
```

**性能数据**（单核）：

| 指标 | 时长（μs） | 占比 |
|---|---:|---:|
| Task Duration | 1,268,516.699 | — |
| AIV 总执行时间 | 1,268,858.432 | — |
| Vector | 0.000 | 0.00% |
| Scalar | 1,261,260.424 | 99.40% |
| MTE2 | 7,605.796 | 0.60% |
| MTE3 | 3,360.916 | 0.26% |

![case0：Scalar 长时间占用流水，整体耗时约 1268.52 ms](../figures/add/case0.png)

**图1** case0 的插件可视化报告。时间线中 Scalar 长条占据主要执行区间，侧栏 Scalar 累计活跃时长约 1,261,260.42 μs。

**瓶颈分析**：整体耗时约 1.269 秒，Scalar 占比达到 99.40%，Vector 活跃时长为 0。标量运算串行执行，无法利用硬件并行能力，该场景仅作为Add运算性能对比样例，在实际业务场景中不建议用户使用Scalar运算。

**下一步**：使用 `AscendC::Add` 替换标量循环。

### 3.2 Case 1：单核向量版本

**实现方式**：`KernelAdd::ProcessSingle()`，仍由一个核处理完整数据，搬运粒度保持 4096，只将计算部分替换为向量 API。

```cpp
AscendC::Add(zLocal, xLocal, yLocal, curLen);
```

每轮分别搬入 x、y 各 8192 Byte，计算 4096 个输出元素，再搬出 z 的 8192 Byte。

**性能数据**（单核）：

| 指标 | 时长（μs） | 占比 |
|---|---:|---:|
| Task Duration | 8,753.267 | — |
| AIV 总执行时间 | 8,754.475 | — |
| Vector | 953.251 | 10.89% |
| Scalar | 347.779 | 3.97% |
| MTE2 | 7,593.421 | 86.74% |
| MTE3 | 3,453.763 | 39.45% |

![case1：Vector 计算段较短，MTE2 搬入占主要时间](../figures/add/case1.png)

**图2** case1 的局部时间线。MTE2 搬入后执行 Vector，下一轮 MTE2 与上一轮 MTE3 已出现重叠。

**优化效果**：Task Duration 从 1,268,516.699 μs 降至 8,753.267 μs，耗时减少 **99.31%**，加速约 **144.92 倍**。Scalar 单元活跃时长从 1,261,260.424 μs 降至 347.779 μs，主要计算已转移到 Vector单元。

**瓶颈分析**：MTE2 占比为 86.74%，Vector 仅为 10.89%。单核每轮都要等待输入，当前性能重点转为扩大数据搬运与计算的并行规模。

**下一步**：沿行方向切分数据，启用多个 AIV 核，增大搬运粒度来提升带宽利用率

### 3.3 Case 2：多核均匀切分与小块搬运

**实现方式**：沿行方向把两个输入矩阵均匀分给 64 个核。每个核根据自己的编号计算起始行，将 x、y、z 的 GM 视图定位到同一段行区间，再按 4096 个元素一块完成搬入、向量加法和搬出。

**核心代码**：下面针对本例 8192 行可被 64 整除的情况，展示每核数据范围的计算。

```cpp
constexpr uint32_t totalM = 8192;
constexpr uint32_t totalN = 8192;
constexpr uint32_t coreNum = 64;
constexpr uint32_t rowsPerCore = totalM / coreNum;  // 每核 128 行
constexpr uint32_t elementsPerCore = rowsPerCore * totalN;

uint32_t blockIdx = AscendC::GetBlockIdx();
uint32_t startRow = blockIdx * rowsPerCore;
uint32_t offset = startRow * totalN;  // 按 half 元素计的偏移

xGm.SetGlobalBuffer((__gm__ half*)x + offset, elementsPerCore);
yGm.SetGlobalBuffer((__gm__ half*)y + offset, elementsPerCore);
zGm.SetGlobalBuffer((__gm__ half*)z + offset, elementsPerCore);
```

每核处理 1,048,576 个元素，每轮处理 4096 个元素，共执行 256 轮。第 `i` 轮在当前核 GM 视图中的起始偏移为 `i × 4096`，两个输入与输出使用相同偏移，从而保持逐元素对应关系。

**性能数据**（64 核均值）：

| 指标 | 时长（μs） | 占比 |
|---|---:|---:|
| Task Duration | 281.852 | — |
| AIV 总执行时间 | 272.044 | — |
| Vector | 14.895 | 5.48% |
| Scalar | 5.851 | 2.15% |
| MTE2 | 255.241 | 93.85% |
| MTE3 | 57.138 | 21.01% |

![case2：多个 AIV 核并行处理，MTE2 仍占主导](../figures/add/case2.png)

**图3** case2 的多核局部时间线。各核呈现相似的搬入、计算与搬出节奏，整体耗时降至 281.85 μs。

**优化效果**：相比 case1，整体耗时减少 **96.78%**，加速约 **31.06 倍**。单核 Vector 活跃时长从 953.251 μs 降至 14.895 μs，约为原来的 1/64，符合每核工作量缩小的预期。

**瓶颈分析**：整体加速未达到 64 倍，因为多核共享内存系统，搬运吞吐并不会随核数线性增长。MTE2 占比上升至 93.85%，每核仍需执行 256 轮小块搬运及同步，后续应减少循环和指令下发开销。

**下一步**：在 UB 容量允许的范围内增大处理粒度。

### 3.4 Case 3：增大搬运粒度

**实现方式**：保持 64 核的行切分方式，将每核的分块长度从 4096 增大到 21760。每轮先计算块起点与剩余元素数，再取剩余长度和分块长度中的较小值，依次搬入两个输入、计算相加并搬出结果。这样减少循环次数，同时确保最后一块只处理有效数据。

**核心逻辑示意**：以下代码突出分块与尾块处理，省略了缓冲复用和流水间的事件同步；实际实现必须在缓冲可复用、搬入完成、计算完成后分别推进对应操作。

```cpp
constexpr uint32_t dataCopyLen = 21760;
uint32_t totalBlocks = (totalElementsPerCore + dataCopyLen - 1) / dataCopyLen;

for (uint32_t i = 0; i < totalBlocks; ++i) {
    uint32_t startElement = i * dataCopyLen;
    uint32_t remainElements = totalElementsPerCore - startElement;
    uint32_t curLen = remainElements > dataCopyLen ? dataCopyLen : remainElements;

    // 输入缓冲可复用后，搬入当前块。
    AscendC::DataCopy(xLocal, xGm[startElement], curLen);
    AscendC::DataCopy(yLocal, yGm[startElement], curLen);
    // 等待搬入完成且输出缓冲可复用后，计算当前块。
    AscendC::Add(zLocal, xLocal, yLocal, curLen);
    // 等待计算完成后，搬出当前块。
    AscendC::DataCopy(zGm[startElement], zLocal, curLen);
}
```

每个输入的单次搬运量变为 **43,520 Byte = 85 × 512 Byte**。每核 1,048,576 个元素拆成 48 个完整块和 1 个尾块，尾块为 4096 个元素，每核循环次数从 256 降至 **49**。实现中使用 `curLen = min(remainElements, dataCopyLen)` 处理尾块。

**性能数据**（64 核均值）：

| 指标 | 时长（μs） | 占比 |
|---|---:|---:|
| Task Duration | 249.670 | — |
| AIV 总执行时间 | 244.635 | — |
| Vector | 10.909 | 4.46% |
| Scalar | 1.472 | 0.60% |
| MTE2 | 231.920 | 94.81% |
| MTE3 | 86.888 | 35.52% |

![case3：搬运块增大，MTE2 之间仍可见计算和同步间隙](../figures/add/case3.png)

**图4** case3 的多核局部时间线。与 case2 相比，每轮处理的数据更多；放大后仍能观察到 MTE2 相邻区间之间的 Vector 计算段。

**优化效果**：Task Duration 从 281.852 μs 降至 249.670 μs，耗时减少 **11.42%**。Scalar 均值从 5.851 μs 降至 1.472 μs，Vector 均值从 14.895 μs 降至 10.909 μs，MTE2 均值从 255.241 μs 降至 231.920 μs。

**瓶颈分析**：更大的处理块摊薄了循环与同步开销，但单组输入缓冲仍受 `V_MTE2` 依赖约束，Vector 读完后才能复用输入区域。MTE2 占比仍为 94.81%，下一步可以通过双缓冲减少因缓冲复用导致的停顿。此时 MTE3 均值反而升至 86.888 μs，说明单条流水指标不一定随整体耗时同步下降，需结合重叠关系分析。

**下一步**：为 x、y、z 分别分配 Ping/Pong 缓冲区。

### 3.5 Case 4：双缓冲优化

**实现方式**：为 x、y、z 各分配 Ping/Pong 两块 UB 缓冲。偶数轮使用 Ping，奇数轮使用 Pong，每组缓冲有独立的同步事件。第 `i` 轮使用一组缓冲时，第 `i+1` 轮可以使用另一组，使不同块的搬入、计算和搬出具备重叠条件；同一组缓冲再次使用前，必须等待上一轮使用者完成读写。

**核心代码**：以下为循环内的缓冲选择与事件同步片段，`startElement` 和 `curLen` 按 case3 的分块方法计算。

```cpp
int32_t eventID = ((loopIdx & 1) == 0 ? EVENT_ID0 : EVENT_ID1);
AscendC::LocalTensor<half>& xLocal = ((loopIdx & 1) == 0 ? xPing : xPong);
AscendC::LocalTensor<half>& yLocal = ((loopIdx & 1) == 0 ? yPing : yPong);
AscendC::LocalTensor<half>& zLocal = ((loopIdx & 1) == 0 ? zPing : zPong);

// 1. 等待当前槽的输入被读完，再搬入新数据。
AscendC::WaitFlag<AscendC::HardEvent::V_MTE2>(eventID);
AscendC::DataCopy(xLocal, xGm[startElement], curLen);
AscendC::DataCopy(yLocal, yGm[startElement], curLen);
AscendC::SetFlag<AscendC::HardEvent::MTE2_V>(eventID);

// 2. 等待输入就绪、旧输出搬出，再计算并释放输入缓冲。
AscendC::WaitFlag<AscendC::HardEvent::MTE2_V>(eventID);
AscendC::WaitFlag<AscendC::HardEvent::MTE3_V>(eventID);
AscendC::Add(zLocal, xLocal, yLocal, curLen);
AscendC::SetFlag<AscendC::HardEvent::V_MTE2>(eventID);
AscendC::SetFlag<AscendC::HardEvent::V_MTE3>(eventID);

// 3. 等待计算完成，搬出结果并释放输出缓冲。
AscendC::WaitFlag<AscendC::HardEvent::V_MTE3>(eventID);
AscendC::DataCopy(zGm[startElement], zLocal, curLen);
AscendC::SetFlag<AscendC::HardEvent::MTE3_V>(eventID);
```

同步关系如下：

| 事件方向 | 保护的数据依赖 |
|---|---|
| `V_MTE2` | Vector 已读完该槽输入，允许 MTE2 复用输入缓冲 |
| `MTE2_V` | 该槽输入搬入完成，允许 Vector 读取 |
| `MTE3_V` | 该槽输出搬出完成，允许 Vector 覆盖输出缓冲 |
| `V_MTE3` | Vector 计算完成，允许 MTE3 搬出 |

循环前，分别为 `EVENT_ID0/1` 设置 `V_MTE2` 和 `MTE3_V` 事件，表示两组输入、输出缓冲初始均可用；循环内交替使用两组事件；循环后等待两组 `V_MTE2` 和 `MTE3_V` 事件完成收尾。双缓冲使同一槽位隔一轮才被复用，为不同数据块的搬运与计算重叠提供条件。

**性能数据**（64 核均值）：

| 指标 | 时长（μs） | 占比 |
|---|---:|---:|
| Task Duration | 243.733 | — |
| AIV 总执行时间 | 241.562 | — |
| Vector | 10.878 | 4.50% |
| Scalar | 1.611 | 0.67% |
| MTE2 | 240.024 | 99.36% |
| MTE3 | 138.877 | 57.49% |

![case4：双缓冲后 MTE2 在稳态区间近乎连续，并与 Vector、MTE3 重叠](../figures/add/case4.png)

**图5** case4 的局部时间线。MTE2 呈现连续长条，Vector 与 MTE3 分布在其执行期间，侧栏 MTE2 占比约为 99%。

**优化效果**：Task Duration 从 249.670 μs 降至 243.733 μs，耗时减少 **2.38%**。MTE2 占比从 94.81% 提升至 99.36%，输入搬运的空隙进一步减少。

**瓶颈分析**：双缓冲并未带来翻倍收益，因为 Add 本身计算很短，而且单缓冲版本已有搬入与搬出的部分重叠。MTE2、MTE3 时长均有增加，Vector 时长基本不变；报告反映的是并发形态改变后的净收益，不能由某一条流水变长就认定整体退化。此时瓶颈仍集中在搬运侧，应进一步检查 Cache 策略。

**下一步**：针对输入只顺序读取一次的特征，尝试 L2 Cache bypass。

### 3.6 Case 5：双缓冲与输入 L2 Cache bypass

**实现方式**：在分块搬运开始前，对 x、y 的 GM Tensor 设置 L2 Cache bypass 提示，使后续输入搬运采用该访问策略。仍按 case4 的 Ping/Pong 调度完成搬入、Add 和搬出；此阶段调整的是输入访问的 Cache 策略。

**核心代码**：在输入 GM 视图建立后、首次 `DataCopy` 前设置提示，后续各轮搬入均使用这些视图。

```cpp
xGm.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_DISABLE);
yGm.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_DISABLE);
// 后续每轮等待所选 Ping/Pong 输入缓冲可用后，执行：
AscendC::DataCopy(xLocal, xGm[startElement], curLen);
AscendC::DataCopy(yLocal, yGm[startElement], curLen);
// 随后的计算、搬出与事件同步按 case4 的流程执行。
```

z 未设置相同提示。该策略适合本例的大规模顺序输入访问：x、y 在一次 kernel 内都只读取一次，缺少输入数据复用机会。

**性能数据**（64 核均值）：

| 指标 | 时长（μs） | 占比 |
|---|---:|---:|
| Task Duration | 168.320 | — |
| AIV 总执行时间 | 169.561 | — |
| Vector | 10.876 | 6.41% |
| Scalar | 1.606 | 0.95% |
| MTE2 | 164.984 | 97.30% |
| MTE3 | 18.215 | 10.74% |

![case5：输入 bypass 后 MTE2 保持连续，整体耗时缩短且 MTE3 区间明显变短](../figures/add/case5.png)

**图6** case5 的局部时间线。双缓冲的连续搬运形态得到保留，整体耗时降至 168.32 μs。

**优化效果**：相比 case4，整体耗时减少 **30.94%**；相比 case0 加速约 **7536.34 倍**。MTE2 均值从 240.024 μs 降至 164.984 μs，而 Vector 均值仍约为 10.876 μs。

**Cache 统计**：

| 指标（报告汇总口径） | case4 | case5 |
|---|---:|---:|
| L2 读命中率（%） | 0.003004 | 0.003004 |
| L2 写命中率（%） | 60.354256 | 99.999619 |
| 主存读数据量（报告字段 KB） | 262152.000 | 262152.000 |
| 主存写数据量（报告字段 KB） | 131072.000 | 131072.000 |

**原理说明**：

- **L2 Cache的作用**：
  - L2 Cache是AI Core和HBM之间的缓存层
  - 重复访问的数据可从L2 Cache读取，速度更快
- **流式访问特点**：
  - Add的输入数据只读取一次，不存在数据复用

**适用边界**：L2 bypass 的收益依赖数据量、访问方式以及上下游算子的复用关系。本文结论适用于该 Add 的独立采集结果，对于只读取一次的输入数据（如本例的x、y），设置`SetL2CacheHint(CACHE_MODE_DISABLE)`；对于需要重复访问的数据场景（如卷积的权重），保留L2 Cache。

## 4. 性能对比总结

### 4.1 六个 Case 的整体收益

| Case | 优化策略 | Task Duration（μs） | AIV 均值（μs） | 较前一 Case 耗时减少 | 相对 case0 加速比 |
|---|---|---:|---:|---:|---:|
| case0 | 单核标量 | 1,268,516.699 | 1,268,858.432 | — | 1.00× |
| case1 | 单核向量 | 8,753.267 | 8,754.475 | 99.31% | 144.92× |
| case2 | 64 核、小块搬运 | 281.852 | 272.044 | 96.78% | 4500.65× |
| case3 | 64 核、大块搬运 | 249.670 | 244.635 | 11.42% | 5080.77× |
| case4 | 双缓冲 | 243.733 | 241.562 | 2.38% | 5204.53× |
| case5 | 双缓冲 + 输入 L2 bypass | 168.320 | 169.561 | 30.94% | 7536.34× |

### 4.2 如何根据报告选择下一步优化

| 报告现象 | 本案例对应阶段 | 优化动作 | 验证重点 |
|---|---|---|---|
| Scalar 长时间占用，Vector 几乎不工作 | case0 → case1 | 用向量 API 替换标量循环 | Scalar 时长和整体耗时是否下降 |
| 单核搬运主导，其他核未参与 | case1 → case2 | 沿连续行均匀分核 | Blocks、各核工作量与整体加速比 |
| 每核小块循环较多 | case2 → case3 | 增大搬运和计算粒度 | 循环次数、Scalar 开销、尾块正确性 |
| MTE2 在相邻块间仍有可隐藏间隙 | case3 → case4 | 使用独立 Ping/Pong 缓冲 | 时间线重叠、缓冲依赖与整体净收益 |
| 输入流式访问、L2 读命中率很低 | case4 → case5 | 对输入设置 L2 bypass | 搬运时长、读写命中率与应用场景复用 |

本例的主要收益首先来自向量化和多核并行，随后通过大块搬运降低调度开销，通过双缓冲改善流水连续性，最后调整输入 Cache 策略缩短搬运路径上的耗时。

## 5. 参考资料

- [Add 高性能样例](https://gitcode.com/cann/asc-devkit/tree/9.3.0-beta.1/examples/01_simd_cpp_api/05_best_practices/00_vector_compute/add_high_performance)

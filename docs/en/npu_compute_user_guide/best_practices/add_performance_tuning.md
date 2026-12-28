# Add Operator Performance Tuning with the Ascend C Toolkit Plugin

[简体中文](../../../zh/npu_compute_user_guide/best_practices/add_performance_tuning.md)

This document uses a fixed-shape Add operator as an example to walk through viewing profiling reports, locating bottlenecks, and analyzing optimization results with the Ascend C Toolkit plugin. Optimization methods include multi-core splitting, large-block copying, double buffering, and selectively applying L2 cache bypass. For the full source, see [add.asc](https://gitcode.com/cann/asc-devkit/blob/9.3.0-beta.1/examples/01_simd_cpp_api/05_best_practices/00_vector_compute/add_high_performance/add.asc).

## 1. Case introduction

### 1.1 Operator specification

Add performs element-wise addition of two matrices:

$$
z_{i,j}=x_{i,j}+y_{i,j}
$$

| Input/Output | Shape | Data type | Layout |
|---|---|---|---|
| x | 8192 × 8192 | half (float16) | contiguous row-major |
| y | 8192 × 8192 | half (float16) | contiguous row-major |
| z | 8192 × 8192 | half (float16) | contiguous row-major |

### 1.2 Collection environment and optimization path

**Collection environment**

| Product | CANN software version |
|---|---|
| Ascend 950PR&950DT series products | ≥ CANN 9.3.0 |

**Optimization path**

| Case | Strategy |
| --- | --- |
| case0 | Single-core scalar computation, as the baseline |
| case1 | Replace the scalar loop with vector Add |
| case2 | Split evenly across cores along the row dimension |
| case3 | Increase per-iteration copy and compute granularity |
| case4 | Use Ping/Pong double buffering |
| case5 | Set L2 cache bypass for x and y |

## 2. Collecting and viewing performance data with the plugin

### 2.1 Open the project and switch cases

Open the operator file in VS Code and confirm that the Ascend C Toolkit environment script points to the actual CANN installation. This project is configured with `/usr/local/Ascend/cann/set_env.sh` and `npu-compute` as the on-device analysis tool.

The case is selected **at build time**: `SCENARIO_NUM` in `CMakeLists.txt` controls the executed branch via the `SCENARIO` macro.

Taking case3 as an example, the matching build requires `SCENARIO_NUM=3`; set it to 0–5 to build the other versions:

The program startup log should show `Running case 3...`; `Case 3 completed.` indicates the program finished.

### 2.2 On-device collection

1. In the plugin action panel, click the gear to the right of "On-device analysis" under "Performance tuning" and confirm `npu-compute` is selected.
2. Select the same collection metrics for all six cases. This analysis mainly uses `PipeUtilization`, `Pipeline`, `Memory`, and `L2Cache`; existing reports also include `ArithmeticUtilization`, `MemoryUB`, and `ResourceConflictRatio`.
3. Click "On-device analysis" and confirm collection as prompted. The plugin builds first, then runs the collection, and opens the report automatically. Check the case number, target program path, and actual collection command in the terminal.
4. The current plugin implementation writes the report to `.vscode/opprof/npu-compute_<timestamp>/result.npu-rep`.
5. Repeat the flow for case0–case5, recording accuracy results, build parameters, and collection configuration.

For an introduction to the plugin entry points, see the [User Guide](../introduction.md#performance-data-collection).

### 2.3 Statistics conventions used in this document

| Metric | Source | How it is used here |
|---|---|---|
| Task Duration (μs) | `OpInfoSummary` in `summary.jsonl` | Overall task duration recorded in the report; used to compute speedups; not the total application time including data generation and file I/O |
| `aiv_time(us)` | `PipeUtilization.csv` | Arithmetic mean over valid AIV data rows |
| `aiv_*_time(us)` | `PipeUtilization.csv` | Per-core mean of each pipeline's active time |
| `aiv_*_ratio` | `PipeUtilization.csv` | Arithmetic mean of each core's pipeline ratio, shown as a percentage |
| L2 hit rate | `L2Cache` in `summary.jsonl` | Report summary value; the field unit is already a percentage |

## 3. Step-by-step optimization and performance analysis

### 3.1 Case 0: single-core scalar version (baseline)

**Implementation**: one core processes the entire input; each iteration copies 4096 half elements, then the scalar unit reads, converts, adds element-wise, and writes back to UB.

```cpp
for (uint32_t i = 0; i < curLen; i++) {
    float xVal = (float)xLocal.GetValue(i);
    float yVal = (float)yLocal.GetValue(i);
    zLocal.SetValue(i, (half)(xVal + yVal));
}
```

**Performance data** (single core):

| Metric | Duration (μs) | Ratio |
|---|---:|---:|
| Task Duration | 1,268,516.699 | — |
| AIV total execution time | 1,268,858.432 | — |
| Vector | 0.000 | 0.00% |
| Scalar | 1,261,260.424 | 99.40% |
| MTE2 | 7,605.796 | 0.60% |
| MTE3 | 3,360.916 | 0.26% |

![case0: Scalar occupies the pipeline for a long time; overall duration about 1268.52 ms](../figures/add/case0.png)

**Figure 1** Plugin visual report for case0. In the timeline, the long Scalar bar dominates the execution interval; the sidebar shows Scalar cumulative active time of about 1,261,260.42 μs.

**Bottleneck analysis**: overall duration is about 1.269 s with Scalar at 99.40% and zero Vector activity. Scalar computation is serial and cannot exploit the hardware's parallelism. This scenario serves only as a comparison baseline for Add; in real workloads, scalar computation is not recommended.

**Next step**: replace the scalar loop with `AscendC::Add`.

### 3.2 Case 1: single-core vector version

**Implementation**: `KernelAdd::ProcessSingle()`, still one core over the full data, copy granularity still 4096; only the computation is replaced by the vector API.

```cpp
AscendC::Add(zLocal, xLocal, yLocal, curLen);
```

Each iteration copies in x and y, 8192 bytes each, computes 4096 output elements, then copies out 8192 bytes of z.

**Performance data** (single core):

| Metric | Duration (μs) | Ratio |
|---|---:|---:|
| Task Duration | 8,753.267 | — |
| AIV total execution time | 8,754.475 | — |
| Vector | 953.251 | 10.89% |
| Scalar | 347.779 | 3.97% |
| MTE2 | 7,593.421 | 86.74% |
| MTE3 | 3,453.763 | 39.45% |

![case1: the Vector compute segment is short; MTE2 input copying dominates](../figures/add/case1.png)

**Figure 2** Partial timeline of case1. After MTE2 copies in, Vector runs; the next round's MTE2 already overlaps the previous round's MTE3.

**Optimization result**: Task Duration drops from 1,268,516.699 μs to 8,753.267 μs — a **99.31%** reduction, about **144.92×** faster. Scalar active time falls from 1,261,260.424 μs to 347.779 μs; the main computation has moved to the Vector unit.

**Bottleneck analysis**: MTE2 is at 86.74% while Vector is only 10.89%. The single core waits for input every iteration; the focus shifts to scaling up data-movement/compute parallelism.

**Next step**: split the data along rows, enable multiple AIV cores, and increase copy granularity to improve bandwidth utilization.

### 3.3 Case 2: even multi-core splitting with small-block copies

**Implementation**: the two input matrices are split evenly along the row dimension across 64 cores. Each core computes its start row from its index, positions the x, y, z GM views over the same row interval, then processes blocks of 4096 elements: copy in, vector add, copy out.

**Core code**: for this example, where the 8192 rows divide evenly by 64, the per-core data range is computed as follows.

```cpp
constexpr uint32_t totalM = 8192;
constexpr uint32_t totalN = 8192;
constexpr uint32_t coreNum = 64;
constexpr uint32_t rowsPerCore = totalM / coreNum;  // 128 rows per core
constexpr uint32_t elementsPerCore = rowsPerCore * totalN;

uint32_t blockIdx = AscendC::GetBlockIdx();
uint32_t startRow = blockIdx * rowsPerCore;
uint32_t offset = startRow * totalN;  // offset in half elements

xGm.SetGlobalBuffer((__gm__ half*)x + offset, elementsPerCore);
yGm.SetGlobalBuffer((__gm__ half*)y + offset, elementsPerCore);
zGm.SetGlobalBuffer((__gm__ half*)z + offset, elementsPerCore);
```

Each core handles 1,048,576 elements, 4096 per iteration, for 256 iterations. In iteration `i` the start offset within the core's GM view is `i × 4096`, and both inputs and the output use the same offset, preserving element-wise correspondence.

**Performance data** (mean over 64 cores):

| Metric | Duration (μs) | Ratio |
|---|---:|---:|
| Task Duration | 281.852 | — |
| AIV total execution time | 272.044 | — |
| Vector | 14.895 | 5.48% |
| Scalar | 5.851 | 2.15% |
| MTE2 | 255.241 | 93.85% |
| MTE3 | 57.138 | 21.01% |

![case2: multiple AIV cores in parallel; MTE2 still dominates](../figures/add/case2.png)

**Figure 3** Multi-core partial timeline of case2. The cores show a similar copy/compute/copy-out cadence; overall duration drops to 281.85 μs.

**Optimization result**: versus case1, a **96.78%** reduction, about **31.06×** faster. Per-core Vector active time drops from 953.251 μs to 14.895 μs — about 1/64 — consistent with the shrunken per-core workload.

**Bottleneck analysis**: overall speedup falls short of 64× because cores share the memory system and copy throughput does not scale linearly with core count. MTE2 rises to 93.85%; each core still runs 256 rounds of small-block copies plus synchronization, so loop and instruction-issue overhead should be reduced next.

**Next step**: increase processing granularity within UB capacity.

### 3.4 Case 3: larger copy granularity

**Implementation**: keep the 64-core row split and raise the per-core block length from 4096 to 21760. Each iteration first computes the block start and the remaining element count, takes the smaller of the two, then copies in both inputs, computes the add, and copies out the result. This reduces the loop count while ensuring the last block processes only valid data.

**Core logic sketch**: the code below highlights blocking and tail-block handling and omits buffer reuse and inter-pipeline event synchronization; a real implementation must advance each operation only after its buffer is reusable, its input copy has completed, and its computation has completed, respectively.

```cpp
constexpr uint32_t dataCopyLen = 21760;
uint32_t totalBlocks = (totalElementsPerCore + dataCopyLen - 1) / dataCopyLen;

for (uint32_t i = 0; i < totalBlocks; ++i) {
    uint32_t startElement = i * dataCopyLen;
    uint32_t remainElements = totalElementsPerCore - startElement;
    uint32_t curLen = remainElements > dataCopyLen ? dataCopyLen : remainElements;

    // After the input buffers are reusable, copy in the current block.
    AscendC::DataCopy(xLocal, xGm[startElement], curLen);
    AscendC::DataCopy(yLocal, yGm[startElement], curLen);
    // After input copy completes and the output buffer is reusable, compute the current block.
    AscendC::Add(zLocal, xLocal, yLocal, curLen);
    // After computation completes, copy out the current block.
    AscendC::DataCopy(zGm[startElement], zLocal, curLen);
}
```

Each input copy becomes **43,520 bytes = 85 × 512 bytes**. The 1,048,576 elements per core split into 48 full blocks plus one tail block of 4096 elements; the per-core loop count drops from 256 to **49**. The implementation uses `curLen = min(remainElements, dataCopyLen)` for the tail block.

**Performance data** (mean over 64 cores):

| Metric | Duration (μs) | Ratio |
|---|---:|---:|
| Task Duration | 249.670 | — |
| AIV total execution time | 244.635 | — |
| Vector | 10.909 | 4.46% |
| Scalar | 1.472 | 0.60% |
| MTE2 | 231.920 | 94.81% |
| MTE3 | 86.888 | 35.52% |

![case3: larger copy blocks; compute and sync gaps remain visible between MTE2 intervals](../figures/add/case3.png)

**Figure 4** Multi-core partial timeline of case3. Compared with case2, more data is processed per iteration; zooming in still shows Vector compute segments between adjacent MTE2 intervals.

**Optimization result**: Task Duration falls from 281.852 μs to 249.670 μs — an **11.42%** reduction. The Scalar mean drops from 5.851 μs to 1.472 μs, Vector from 14.895 μs to 10.909 μs, and MTE2 from 255.241 μs to 231.920 μs.

**Bottleneck analysis**: larger blocks amortize loop and synchronization overhead, but the single input buffer set is still constrained by the `V_MTE2` dependency — Vector must finish reading before the input region can be reused. MTE2 remains at 94.81%; double buffering can next reduce the stalls caused by buffer reuse. Note that the MTE3 mean actually rises to 86.888 μs, showing that a single pipeline metric does not necessarily fall in step with overall duration — analyze it together with overlap relationships.

**Next step**: allocate separate Ping/Pong buffers for x, y, and z.

### 3.5 Case 4: double-buffering optimization

**Implementation**: allocate Ping/Pong (two) UB buffers each for x, y, and z. Even iterations use Ping, odd iterations use Pong, and each buffer set has its own sync events. While iteration `i` uses one set, iteration `i+1` can use the other, enabling overlap of copy-in, compute, and copy-out across blocks; before a buffer set is reused, the previous round's reader/writer must have finished.

**Core code**: the in-loop buffer selection and event synchronization fragment; `startElement` and `curLen` follow the case3 blocking scheme.

```cpp
int32_t eventID = ((loopIdx & 1) == 0 ? EVENT_ID0 : EVENT_ID1);
AscendC::LocalTensor<half>& xLocal = ((loopIdx & 1) == 0 ? xPing : xPong);
AscendC::LocalTensor<half>& yLocal = ((loopIdx & 1) == 0 ? yPing : yPong);
AscendC::LocalTensor<half>& zLocal = ((loopIdx & 1) == 0 ? zPing : zPong);

// 1. Wait until the current slot's inputs have been read, then copy in new data.
AscendC::WaitFlag<AscendC::HardEvent::V_MTE2>(eventID);
AscendC::DataCopy(xLocal, xGm[startElement], curLen);
AscendC::DataCopy(yLocal, yGm[startElement], curLen);
AscendC::SetFlag<AscendC::HardEvent::MTE2_V>(eventID);

// 2. Wait for input ready and the old output copied out, then compute and release the input buffers.
AscendC::WaitFlag<AscendC::HardEvent::MTE2_V>(eventID);
AscendC::WaitFlag<AscendC::HardEvent::MTE3_V>(eventID);
AscendC::Add(zLocal, xLocal, yLocal, curLen);
AscendC::SetFlag<AscendC::HardEvent::V_MTE2>(eventID);
AscendC::SetFlag<AscendC::HardEvent::V_MTE3>(eventID);

// 3. Wait for computation to finish, copy out the result, and release the output buffer.
AscendC::WaitFlag<AscendC::HardEvent::V_MTE3>(eventID);
AscendC::DataCopy(zGm[startElement], zLocal, curLen);
AscendC::SetFlag<AscendC::HardEvent::MTE3_V>(eventID);
```

The synchronization relationships:

| Event direction | Data dependency it guards |
|---|---|
| `V_MTE2` | Vector has finished reading this slot's inputs; MTE2 may reuse the input buffers |
| `MTE2_V` | This slot's inputs have been copied in; Vector may read them |
| `MTE3_V` | This slot's output has been copied out; Vector may overwrite the output buffer |
| `V_MTE3` | Vector computation has finished; MTE3 may copy out |

Before the loop, set the `V_MTE2` and `MTE3_V` events for both `EVENT_ID0/1` to mark both input/output buffer sets initially available; alternate between the two event sets inside the loop; after the loop, wait on both `V_MTE2` and `MTE3_V` events to finish. Double buffering means a slot is reused only every other iteration, creating conditions for copy/compute overlap across data blocks.

**Performance data** (mean over 64 cores):

| Metric | Duration (μs) | Ratio |
|---|---:|---:|
| Task Duration | 243.733 | — |
| AIV total execution time | 241.562 | — |
| Vector | 10.878 | 4.50% |
| Scalar | 1.611 | 0.67% |
| MTE2 | 240.024 | 99.36% |
| MTE3 | 138.877 | 57.49% |

![case4: with double buffering, MTE2 is nearly continuous in the steady state and overlaps Vector and MTE3](../figures/add/case4.png)

**Figure 5** Partial timeline of case4. MTE2 shows long continuous bars with Vector and MTE3 distributed within its execution; the sidebar shows MTE2 at about 99%.

**Optimization result**: Task Duration falls from 249.670 μs to 243.733 μs — a **2.38%** reduction. MTE2 rises from 94.81% to 99.36%, further shrinking input-copy gaps.

**Bottleneck analysis**: double buffering does not double throughput because Add's computation is very short and the single-buffer version already had partial copy-in/copy-out overlap. MTE2 and MTE3 durations both increase while Vector stays roughly flat; the report reflects the net gain after the concurrency shape changes — a single pipeline getting longer does not mean overall regression. The bottleneck remains on the copy side; examine the cache policy next.

**Next step**: for inputs that are read once, sequentially, try L2 cache bypass.

### 3.6 Case 5: double buffering with L2 cache bypass on inputs

**Implementation**: before the block copying starts, set the L2 cache bypass hint on the GM tensors of x and y so subsequent input copies adopt that access policy. The Ping/Pong schedule from case4 still drives copy-in, Add, and copy-out; this stage only changes the inputs' cache policy.

**Core code**: set the hints after the input GM views are established and before the first `DataCopy`; all later iterations use these views.

```cpp
xGm.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_DISABLE);
yGm.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_DISABLE);
// In each later iteration, after the chosen Ping/Pong input buffers are available:
AscendC::DataCopy(xLocal, xGm[startElement], curLen);
AscendC::DataCopy(yLocal, yGm[startElement], curLen);
// The subsequent computation, copy-out, and event synchronization follow the case4 flow.
```

z does not get the same hint. This policy suits this example's large-scale sequential input access: x and y are each read exactly once per kernel, so there is no opportunity for input-data reuse.

**Performance data** (mean over 64 cores):

| Metric | Duration (μs) | Ratio |
|---|---:|---:|
| Task Duration | 168.320 | — |
| AIV total execution time | 169.561 | — |
| Vector | 10.876 | 6.41% |
| Scalar | 1.606 | 0.95% |
| MTE2 | 164.984 | 97.30% |
| MTE3 | 18.215 | 10.74% |

![case5: with input bypass, MTE2 stays continuous; overall duration shrinks and MTE3 intervals are visibly shorter](../figures/add/case5.png)

**Figure 6** Partial timeline of case5. The continuous double-buffered copy pattern is preserved; overall duration drops to 168.32 μs.

**Optimization result**: versus case4, a **30.94%** reduction; versus case0, about **7536.34×** faster. The MTE2 mean falls from 240.024 μs to 164.984 μs while the Vector mean stays around 10.876 μs.

**Cache statistics**:

| Metric (report summary) | case4 | case5 |
|---|---:|---:|
| L2 read hit rate (%) | 0.003004 | 0.003004 |
| L2 write hit rate (%) | 60.354256 | 99.999619 |
| Main memory read volume (report field, KB) | 262152.000 | 262152.000 |
| Main memory write volume (report field, KB) | 131072.000 | 131072.000 |

**How it works**:

- **Role of L2 cache**:
  - L2 cache sits between the AI Core and HBM.
  - Repeatedly accessed data can be read from L2 cache, which is faster.
- **Streaming access pattern**:
  - Add's inputs are read exactly once; there is no data reuse.

**Applicability boundary**: the gain from L2 bypass depends on data volume, access pattern, and reuse relationships with upstream/downstream operators. The conclusions here apply to this Add's standalone collection results. For inputs read only once (x and y here), set `SetL2CacheHint(CACHE_MODE_DISABLE)`; for data accessed repeatedly (convolution weights, for example), keep the L2 cache.

## 4. Performance comparison summary

### 4.1 Overall gains across the six cases

| Case | Strategy | Task Duration (μs) | AIV mean (μs) | Reduction vs. previous case | Speedup vs. case0 |
|---|---|---:|---:|---:|---:|
| case0 | Single-core scalar | 1,268,516.699 | 1,268,858.432 | — | 1.00× |
| case1 | Single-core vector | 8,753.267 | 8,754.475 | 99.31% | 144.92× |
| case2 | 64 cores, small-block copies | 281.852 | 272.044 | 96.78% | 4500.65× |
| case3 | 64 cores, large-block copies | 249.670 | 244.635 | 11.42% | 5080.77× |
| case4 | Double buffering | 243.733 | 241.562 | 2.38% | 5204.53× |
| case5 | Double buffering + input L2 bypass | 168.320 | 169.561 | 30.94% | 7536.34× |

### 4.2 Choosing the next optimization from the report

| Report observation | Corresponding stage | Action | What to verify |
|---|---|---|---|
| Scalar dominates for long stretches; Vector nearly idle | case0 → case1 | Replace the scalar loop with vector APIs | Whether Scalar time and overall duration drop |
| Single-core copy dominated; other cores idle | case1 → case2 | Split cores evenly along contiguous rows | Blocks, per-core workload, overall speedup |
| Many small-block loops per core | case2 → case3 | Increase copy and compute granularity | Loop count, Scalar overhead, tail-block correctness |
| MTE2 still has hideable gaps between adjacent blocks | case3 → case4 | Use independent Ping/Pong buffers | Timeline overlap, buffer dependencies, net overall gain |
| Streaming input access; very low L2 read hit rate | case4 → case5 | Set L2 bypass on inputs | Copy duration, read/write hit rates, scenario reuse |

In this example the main gains come first from vectorization and multi-core parallelism, then from larger copies reducing scheduling overhead, then double buffering improving pipeline continuity, and finally from adjusting the input cache policy to shorten time on the copy path.

## 5. References

- [Add high-performance sample](https://gitcode.com/cann/asc-devkit/tree/9.3.0-beta.1/examples/01_simd_cpp_api/05_best_practices/00_vector_compute/add_high_performance)

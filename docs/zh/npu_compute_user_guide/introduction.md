# npu-compute命令行工具使用说明

## 概述

<!-- 文档维护说明：本页是用户手册的唯一命令行入口，维护环境准备、采集、解包、约束和诊断说明。 -->

`npu-compute`是面向NPU应用的性能分析工具。它运行指定的目标程序，采集所选指标，并提供核函数（Kernel）的性能数据，帮助定位算子的性能瓶颈。

采集结果默认保存为`.npu-rep`报告，可用可视化工具打开，也可通过`--import`解包后查看。具体操作见[性能数据采集](#性能数据采集)和[查看报告](#查看报告)。

采集机制和指标说明请参见[npu-compute用户手册](README.md)。

### 重放模式

<!--
文档维护说明
区分重放单位与结果粒度。两种模式都按Kernel调用提供性能数据。
kernel模式按需重新执行目标核函数。application模式在一次应用运行中采集通信数据。
重放模式写作`kernel`模式和`application`模式。设备端核函数写作Kernel，与模式名称同句出现时可用“核函数”。
概述省略当前采集轮数。支持范围以CLI实现和测试为准。
-->

受硬件约束，每次Kernel执行时能采集的指标有限。所选指标需要多轮采集时，工具通过重放分轮获取完整数据。两种重放模式均按Kernel调用提供性能数据。

- `kernel`模式（默认）用于分析一个进程中的一次或多次业务Kernel下发。工具按选中的业务Kernel调用分别重放目标Kernel。
- `application`模式用于分析应用中的计算、通信及其重叠情况。当前仅支持采集通信数据，工具在一次应用运行中记录多次Kernel调用和通信活动。

### 性能指标

`npu-compute`支持采集的性能指标按指标组（Section）组织，每个Section包含一类性能指标。预定义集合（Set）包含多个Section，便于一次选择一组常用指标。

当前支持以下Section：

<!--
文档维护说明
指标表按Section名称排序，分别列出数据内容、所属Set和支持的重放模式。
无所属Set时用短横线。表格行无需单独添加锚点。
-->

| Section                                                              | 说明                                                                                                          | 所属Set         | 支持的重放模式    |
| :------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------------ | :-------------- | :---------------- |
|  `ArithmeticUtilization` | Cube FP/INT指令数与Cube、Vector活跃周期占比。                                                                 | `basic`、`full` | `kernel`模式      |
|  `Communication`                 | 通信与计算时间线，以及通信耗时和计算通信重叠统计。                                                            | -               | `application`模式 |
|  `L2Cache`                             | L2 Cache访问数据。                                                                                            | `basic`、`full` | `kernel`模式      |
|  `Memory`                               | 以主存访问为起点，汇总AIC和AIV的主存、L1和跨层搬运数据，以及对应的搬运指令指标。该Section中的UB字段主要描述GM↔UB通路，不包含Vector↔UB的局部读写带宽。 | `basic`、`full` | `kernel`模式      |
|  `MemoryL0`                           | Cube侧L0A、L0B和L0C的读写带宽，适合分析矩阵计算的L0供数和结果回写通路。                                      | `basic`、`full` | `kernel`模式      |
|  `MemoryUB`                           | AIV侧UB访问带宽，分别描述Vector↔UB局部读写和GM↔UB搬运，适合分析向量计算的UB供数、复用和回写。                 | `basic`、`full` | `kernel`模式      |
|  `Occupancy`                         | SIMT Warp活动时间线，输出为`SimtWarpOccupancy.json`。                                                         | `full`          | `kernel`模式      |
|  `OverheadStat`                   | 采集核函数的头开销数据，用于分析从 STARS 开始调度任务到 AI Core 开始执行核函数所用的时间。                  | `basic`、`full` | `kernel`模式      |
|  `Pipeline`                           | 流水时间线数据，输出为`PipeTrace.json`。                                                                      | `basic`、`full` | `kernel`模式      |
|  `PipeUtilization`             | 计算与流水线利用率数据，部分活跃带宽有[数据依赖](reports/metric_files/pipe_utilization.md)。 | `basic`、`full` | `kernel`模式      |
|  `PmSampling`                       | SIMT指令地址及各采样状态累计计数，另附反汇编和采样地址的函数及内联信息。                                      | `full`          | `kernel`模式      |
|  `ResourceConflictRatio` | 流水等待率与Vector资源冲突率。                                                                                | `full`          | `kernel`模式      |
|  `Roofline`                           | 理论算力和带宽，以及Kernel计算量、访存量和耗时。                                                              | `full`          | `kernel`模式      |
|  `SourceCounter`                 | 指令执行次数、SIMT活跃线程次数、SIMT GM Pattern及SIMT/SIMD VF指令的UB Bank冲突。                              | `full`          | `kernel`模式      |

`Communication`不属于任何Set。

`Memory`和`MemoryUB`都可能出现GM↔UB相关数据，但用途不同。需要了解算子整体搬运量、主存和L1通路，以及搬运指令活跃情况时选择`Memory`；需要区分Vector与UB之间的局部访问，或进一步分析AIV侧UB供数和回写时选择`MemoryUB`。`MemoryL0`单独覆盖Cube的L0通路，不与这两个Section合并。

每个Section目前只支持一种重放模式。请按表中的「支持的重放模式」列选择重放模式。使用默认的`kernel`模式时可省略`--replay-mode`。

采集条件和结果缺失时的行为见[Section采集约束](#section采集约束)。字段含义和计算方法见[报告文件索引](reports/reports.md)。

各Section当前可采集的SIMT数据及对应报告见[SIMT性能数据汇总](metric_collection/sections.md#simt性能数据汇总)。

## 环境准备

请参考[快速入门](../00_quick_start.md)完成环境准备。使用前，请安装与目标NPU和驱动匹配的CANN软件包，并执行以下命令设置环境变量：

```bash
source ${INSTALL_DIR}/set_env.sh
```

> [!NOTE]说明
> `${INSTALL_DIR}`请替换为CANN软件安装后的文件存储路径。以root用户安装为例，安装后文件默认存储路径为：`/usr/local/Ascend/cann`。

## 快速上手

请先确认目标程序符合[约束说明](#约束说明)。将`./application`替换为目标程序路径，运行以下命令采集性能数据。

```bash
npu-compute ./application
```

采集成功后，工具会在当前目录生成`.npu-rep`报告，并打印报告路径。

```text
npu-compute: report= <report-path>
```

可以[使用可视化工具打开报告](#查看报告)。如果需要查看原始数据，将`./profile.npu-rep`替换为上一步输出的报告路径，运行以下命令解包。

```bash
npu-compute --import ./profile.npu-rep
```

工具会在当前目录创建结果子目录，并在`unpacked=`后打印目录路径。进入该目录即可查看`summary.jsonl`中的性能汇总。需要指定其他解包位置时，请参见[报告解包](#报告解包)。

## 命令格式与选项

> [!NOTE]说明
> 尖括号 `<>` 内为需要替换的值。<br>
> 方括号 `[]` 内为可选项。

<!--
文档维护说明
按使用场景组织命令和选项。用有含义的尖括号占位符表示参数，将枚举值、默认值和约束放在说明列。
交付前对照 CLI 实现和测试核对命令、默认值和表格。
-->

每条命令选择下列一种用法，可查询可用指标、采集性能数据或解包已有报告。

可以单独使用 `-h` 或 `--help`，也可以与其他工具选项一起使用。显示帮助时，工具仍会报告选项解析错误。

### 查看帮助

```text
npu-compute <option>
```

| 选项格式 | 可重复 | 说明 |
| :--- | :--- | :--- |
| `-h`、`--help` | 是 | 显示命令用法和选项说明。 |

### 查询可用指标

```text
npu-compute <option>
```

| 选项格式 | 可重复 | 说明 |
| :--- | :--- | :--- |
| `--list-sections` | 否 | 列出支持的指标组名称。 |
| `--list-sets` | 否 | 列出支持的指标组集合及各集合包含的 Section。 |

单独使用 `--list-sections` 或 `--list-sets`。

### 采集性能数据

```text
npu-compute [options] [--] <program> [program-arguments]
```

| 占位符 | 说明 |
| :--- | :--- |
| `[options]` | 下表中的采集选项，必须位于目标程序之前。 |
| `[--]` | 放在目标程序前的可选分隔符。目标程序名称以 `-` 开头时必须添加。 |
| `<program>` | 目标程序，可以使用绝对路径、相对路径或命令名指定。使用命令名时，目标程序必须能够通过 `PATH` 环境变量找到。 |
| `[program-arguments]` | 目标程序的参数。目标程序后的所有内容均原样传递给它。 |

| 选项格式 | 可重复 | 说明 |
| :--- | :--- | :--- |
| `--section <section-name>` | 是 | 选择要采集的指标组。<br>指定区分大小写的指标组名称。运行 `npu-compute --list-sections` 或查看[性能指标](#性能指标)获取支持的名称。选择多个指标组时分别指定，例如 `--section Memory --section L2Cache`。 |
| `--set <set-name>` | 是 | 选择要采集的预定义指标组集合。等价于分别用 `--section` 选择集合中的各指标组。<br>可选值：`basic`、`full`。名称区分大小写。<br>在 `kernel` 模式下，省略 `--set` 和 `--section` 时默认使用 `basic`。 |
| `--replay-mode <mode>` | 否 | 选择采集时的重放方式。<br>可选值：`kernel`、`application`。默认值：`kernel`。<br>使用 `application` 模式时，仅选择 `--section Communication`。详见[重放模式](#重放模式)。 |
| `--cache-control <mode>` | 否 | 控制重放前的 L2 缓存清理。默认值为 `all`，指定 `none` 时不清理 L2 缓存。<br>`application` 模式接受这两个值，当前不执行清理。详见[控制 L2 缓存](#控制l2缓存)。 |
| `-s <n>`、`--launch-skip <n>` | 否 | 跳过名称筛选后前 `n` 次业务 Kernel 下发。取值范围：`0` 至 `65535`，默认值：`0`。仅用于 `kernel` 模式。 |
| `-c <m>`、`--launch-count <m>` | 否 | 采集跳过数量之后最多 `m` 次名称筛选后的业务 Kernel 下发。取值范围：`1` 至 `65535`，省略时采集后续全部匹配调用。仅用于 `kernel` 模式。 |
| `-k <name>`、`--kernel-name <name>` | 否 | 按 Runtime 注册的 Kernel 名称筛选业务下发。名称区分大小写；支持 `regex:<pattern>` 形式的 ECMAScript 正则表达式。省略时匹配全部名称。仅用于 `kernel` 模式。 |
| `--no-pack` | 否 | 将原始结果写入唯一的结果子目录，不生成 `.npu-rep` 报告。 |
| `-o <output-path>`、`--export <output-path>` | 否 | 设置采集结果的输出位置。<br>报告路径和目录要求见[输出路径规则](#输出路径规则)。 |

#### 输出路径规则

- 打包采集时，指定以 `.npu-rep` 结尾的报告文件路径或已有目录。报告文件的父目录必须已存在，且工具不会覆盖已有文件。省略 `--export` 时，报告保存在当前目录。
- 使用 `--no-pack` 时，指定已有父目录，工具会在其中创建唯一的结果子目录。省略 `--export` 时，使用当前目录作为父目录。
- `kernel` 模式采集多个业务 Kernel 时，每个 Kernel 的结果保存在独立的 `kernel-<id>/` 目录；打包报告中对应为 `kernel-<id>.npu.rep` 子报告。

#### 多 Kernel 筛选

`kernel` 模式按业务 Kernel 下发顺序处理筛选参数，顺序为：先使用 `-k`/`--kernel-name` 匹配名称，再使用 `-s`/`--launch-skip` 跳过匹配调用，最后使用 `-c`/`--launch-count` 限定采集数量。例如 `-s 1 -c 3 -k A` 表示跳过前一个名称为 `A` 的调用，采集之后最多三个名称为 `A` 的调用。

`-k` 传入 Runtime 注册的完整 Kernel 名称。可通过 [`msobjdump`](../03_msobjdump.md) 的 `msobjdump --dump-elf` 命令查看名称，并保留名称中的 Tiling Key 后缀。多个候选名称使用 `|` 组合，并将整体写在 `regex:` 后，例如 `-k 'regex:^(A|B)$'`。Mix Kernel 使用 Runtime 注册的逻辑名称进行匹配。

### 解包已有报告

```text
npu-compute --import <report-file> [--export <directory>]
```

| 选项格式 | 可重复 | 说明 |
| :--- | :--- | :--- |
| `-i <report-file>`、`--import <report-file>` | 否 | 解包已有报告。<br>指定已有 `.npu-rep` 报告的路径。 |
| `-o <directory>`、`--export <directory>` | 否 | 设置解包结果的输出位置。<br>指定已有目录。省略该选项时使用当前目录。工具会在其中创建唯一的结果子目录，不会覆盖已有结果目录。 |

解包时单独使用 `--import`，也可以只额外指定 `--export`。

## 性能数据采集

<!-- 文档维护说明：本节说明如何选择指标、重放模式和缓存选项，具体场景的采集命令和结果说明放在专项章节。 -->

工具运行指定的目标程序并采集所选指标，采集成功后默认生成`.npu-rep`报告。目标程序的指定方式和参数传递规则见[采集性能数据](#采集性能数据)，芯片支持范围和目标程序要求见[约束说明](#约束说明)。

### 选择指标

不指定`--set`和`--section`时，默认选择`basic` set。

多次选择中出现重复的指标组时，工具会自动合并，每个指标组只采集一次。

### 选择重放模式

<!-- 文档维护说明：在此给出操作所需的模式选择指引，其余位置引用指标表。 -->

根据所选Section设置`--replay-mode`。采集`Communication`时需指定`--replay-mode application`，采集其他Section时使用默认的`kernel`模式，可省略该选项。

### 控制L2缓存

`--cache-control`仅在`kernel`模式下生效，默认值为`all`。使用`all`时，工具在支持的重放轮次开始前清理L2缓存，以减少上一轮遗留缓存的影响。显式指定`--cache-control none`时，工具不清理L2缓存。

`application`模式接受`all`和`none`，但当前只启动一次目标应用，不执行L2缓存清理。清理过程通过CANN RTC编译自定义清理算子。清理算子准备或执行失败时，工具停止采集。

### 采集示例

<!-- 文档维护说明：示例应满足已有目录等运行前提。 -->

运行`./application`，采集默认集合basic中的指标：

```bash
npu-compute ./application
```

默认采集同时生成task与block占用时间线文件`AiCoreOccupancy.json`。

采集Memory和PipeUtilization指标组：

```bash
npu-compute \
  --section Memory \
  --section PipeUtilization \
  ./application
```

使用`--set full`采集该集合中的Section：

```bash
npu-compute --set full ./application
```

采集basic集合和ResourceConflictRatio指标组：

```bash
npu-compute --set basic --section ResourceConflictRatio ./application
```

采集SIMT Warp时间线和内存指标：

```bash
npu-compute --section Occupancy --section Memory -o ./simt-warp.npu-rep -- ./application
```

使用`application`模式采集通信数据：

```bash
npu-compute --replay-mode application --section Communication --no-pack ./app
```

向`./application`传递参数`--input input.bin`：

```bash
npu-compute --section PipeUtilization ./application --input input.bin
```

通过bash解释器运行脚本`./run.sh`：

```bash
npu-compute --section PipeUtilization bash ./run.sh
```

**禁用重放前的 L2 缓存清理**

```bash
npu-compute --cache-control none --section L2Cache ./application
```

### 报告输出

采集完成后，工具会在终端输出报告路径：

```text
npu-compute: report= <report-path>
```

默认报告的名称格式如下：

```text
report_<YYYYMMDDhhmmss>_<8-digit-random-id>.npu-rep
```

其中时间戳使用本地时间，随机标识由 8 位数字组成。

将报告保存为`./reports/profile.npu-rep`：

```bash
mkdir -p ./reports
npu-compute --section PipeUtilization \
  --export ./reports/profile.npu-rep \
  ./application
```

在`./reports`目录中生成自动命名的报告：

```bash
mkdir -p ./reports
npu-compute --section Memory --export ./reports ./application
```

直接保留原始结果目录：

使用`--no-pack`在指定父目录内创建唯一的结果子目录，保存本次CSV、JSON、JSONL等采集结果，不生成`.npu-rep`：

```bash
mkdir -p ./results
npu-compute --section Memory --no-pack --export ./results ./application
```

`--no-pack`不带值，工具选项仍应放在目标程序之前。`--no-pack`与`--export`的先后顺序不限，两者都必须放在目标程序之前。`--export`必须指向已有目录，不能指定报告文件名，也不会自动创建父目录；省略时使用当前目录。

成功后输出：

```text
npu-compute: directory= <parent-directory>/report_<YYYYMMDDhhmmss>_<8-digit-random-id>
```

注意：强制结束进程可能留下不完整目录。当采集任务中存在部分文件采集失败时，仅删除无效文件，保留其他有效文件。

`summary.db`依赖环境中的SQLite动态库。生成失败时，终端会提示原因，工具仍保留其他有效结果。`AiCoreOccupancy.json`单独生成失败时，工具记录告警并保留其他有效结果。

## 查看报告

<!-- 文档维护说明：移动或精简报告说明时无需保留行内锚点。交付前核对链接并运行`git diff --check`。 -->

`.npu-rep`报告可直接使用可视化工具查看（参见[可视化工具使用说明](https://gitcode.com/cann/asc-vscode/blob/master/docs/user_guide.md#查看性能分析报告)），也可解包后查看其中的采集文件。

查看Chrome Trace格式的时间线时，在Chrome地址栏打开`chrome://tracing`，选择**Load**并加载结果目录中的JSON文件。

### 报告文件

<!-- 文档维护说明。主文档说明采集用法、支持的指标和报告文件。字段含义、时间基准和统计口径集中放在性能报告及指标与统计口径章节，报告文件表链接到相应说明。 -->

报告可包含以下文件：

| 文件 | Section | 重放模式 | 内容 |
| :--- | :--- | :--- | :--- |
|  [`AiCoreOccupancy.json`](reports/timelines/aicore_occupancy.md) | 任意`kernel`模式的Section | `kernel`模式 | task与block占用时间线，采用Chrome Trace格式，保留重放标识和原始系统计数器值。 |
| [`app_communication_summary.jsonl`](reports/communication_summary/app_communication_summary.md) | `Communication` | `application`模式 | 各设备的计算耗时、通信耗时和重叠时长。识别到设备时生成。 |
| [`CommunicationTrace.json`](reports/timelines/communication_trace.md) | `Communication` | `application`模式 | 通信与计算时间线，采用Chrome Trace格式。 |
| [`HardwareInfo.jsonl`](reports/basic_info/hardware_info.md) | 任意支持的Section | `kernel`模式、`application`模式 | 主机和NPU硬件信息。 |
| `objdump.txt` | `PmSampling`或`SourceCounter` | `kernel`模式 | 原始算子程序的反汇编。同时选择两个Section时共用一份文件。使用`-lineinfo`编译时可显示源码行号。 |
| [`PipeTrace.json`](reports/timelines/pipe_trace.md) | `Pipeline` | `kernel`模式 | 流水活动时间线，采用Chrome Trace格式。 |
| [`SimtWarpOccupancy.json`](reports/timelines/simt_warp_occupancy.md) | `Occupancy` | `kernel`模式 | SIMT Warp活动时间线，采用Chrome Trace格式。采集到有效Warp记录时生成。 |
|  [`summary.db`](reports/database/summary_db.md) | 生成CSV的Section，或`PmSampling`、`SourceCounter` | `kernel`模式 | 按表保存性能数据。有效CSV的数据成功写入数据库，或完成`PmSampling`、`SourceCounter`任一项采集时生成。 |
| [`summary.jsonl`](reports/basic_info/summary_jsonl.md) | 任意支持的Section | `kernel`模式、`application`模式 | `kernel`模式记录性能汇总、性能提示和算子概览。`application`模式为每次名称和设备可确定的成功核函数调用各生成一份基础摘要。 |
| `symbolizer.json` | `PmSampling` | `kernel`模式 | 采样地址对应的函数和内联调用信息。 |
| [`<Section-name>.csv`](reports/reports.md) | `ArithmeticUtilization`、`L2Cache`、`Memory`、`MemoryL0`、`MemoryUB`、`PipeUtilization`、`ResourceConflictRatio` | `kernel`模式 | 对应Section的指标数据。采集到指标数据时生成。 |

`Pipeline` Section基于采样机制生成流水图，与用户启用的核数无直接关系；即使启用全部核，流水图最多展示6个采样Group的数据。

`Roofline`数据保存在`summary.jsonl`中`category`为`Roofline`的记录里。字段含义和绘图方法见[Roofline数据说明](reports/basic_info/summary_jsonl.md#roofline)。

`OverheadStat`为每次选中的业务核函数调用增加一次插桩重放。可用 `npu-compute --section OverheadStat ./app` 单独采集。默认集合`basic`已包含该项。每份摘要包含一条 `OpOverhead` 记录，各时点均以任务开始调度为零点，单位为纳秒。详情见[头开销数据说明](reports/basic_info/summary_jsonl.md#opoverhead)。

CSV中的`NA`表示该项指标未采集到有效值，其他指标仍可正常查看。

### 报告解包

使用`--import`指定已有的`.npu-rep`报告，工具将其解包到结果目录并输出该目录路径。

```bash
npu-compute --import ./reports/profile.npu-rep
```

工具输出解包结果目录的路径：

```text
npu-compute: unpacked= <unpacked-result-directory>
```

解包结果目录名称为 `npu_rep_` 加报告文件名（去除 `.npu-rep` 后缀）。例如，报告 `report_20261226123456_01234567.npu-rep` 解包为 `npu_rep_report_20261226123456_01234567/`。

以下命令将报告解包到`./restored`目录下的结果子目录：

```bash
mkdir -p ./restored
npu-compute --import ./reports/profile.npu-rep --export ./restored
```

解包结果目录中包含[报告文件](#报告文件)列出的采集文件。

### 结果目录结构

`--no-pack`结果和`.npu-rep`解包结果中的采集产物使用相同的相对路径。结果根目录以终端输出的`directory=`或`unpacked=`为准。实际生成的文件取决于所选Section和采集结果。采集不完整的报告解包后还可能包含`collection-status.json`。

**`kernel`模式单次采集的结果目录：**

```text
<结果目录>/
├── HardwareInfo.jsonl       // 主机和NPU硬件信息
├── Memory.csv               // Memory指标
├── AiCoreOccupancy.json           // task与block占用时间线
├── summary.db               // 性能数据库
└── summary.jsonl            // 性能汇总、性能提示和算子概览
```

**`kernel`模式多次业务Kernel下发的结果目录：**

```text
<结果目录>/
├── kernel-1/
│   ├── HardwareInfo.jsonl
│   ├── summary.db
│   └── summary.jsonl
└── kernel-2/
    ├── HardwareInfo.jsonl
    ├── summary.db
    └── summary.jsonl
```

每个 `kernel-<id>/` 目录对应一次被筛选并完成采集的业务 Kernel 调用，目录内文件取决于所选 Section。

**`application`模式下单个进程的采集结果目录：**

```text
<结果目录>/
├── app_communication_summary.jsonl   // 各设备的计算、通信和重叠时长
├── CommunicationTrace.json           // 通信与计算时间线
├── HardwareInfo.jsonl                // 主机和NPU硬件信息
└── device<id>/
    └── op-<编码名称>/
        └── <launch_index>/
            └── summary.jsonl         // 本次Kernel调用的基础摘要
```

多个采集进程连接时，每个进程的产物按上述结构保存在结果根目录下对应的`pid-<PID>/`中。算子名称编码过长时，使用`instance-<编号>`作为算子目录名。

## 约束说明

- 芯片类型：支持Ascend 950PR&950DT系列产品。Ascend 960DT系列产品当前支持PMU性能数据采集，包括`ArithmeticUtilization`、`PipeUtilization`、`Memory`、`MemoryL0`、`MemoryUB`、`L2Cache`和`ResourceConflictRatio`。
- 编程语言：待采集的算子当前仅支持Ascend C。
- 算子调用方式：支持通过`<<<>>>`或`aclnn`调用算子。
- 目标程序必须具有执行权限，可以是可执行文件或脚本，能够在未使用`npu-compute`时正确执行。
- 目标程序及其启动的脚本不能再次运行`npu-compute`，检测到嵌套采集时本次采集失败且不会生成报告。

### kernel模式调用约束

每条采集命令面向一个目标进程，可采集该进程中的多次业务 Kernel 下发。每次选中的 Kernel 调用独立重放并生成对应结果目录。PyTorch 场景按一次算子调用组织采集；一次 PyTorch 算子调用展开的多个 Runtime Kernel 可通过 `-k` 或正则表达式选择。

### application模式调用约束

- 一条采集命令可采集多个进程。例如，父进程可在执行ACL初始化前调用`fork`，由子进程分别初始化ACL。
- 每个参与采集的进程都须遵循ACL程序编写规范，调用`aclInit`初始化ACL，并在完成业务同步、结束使用设备的线程后调用`aclFinalize`。
- Runtime须在发送ACL finalize通知前，通过回调交付参与采集的设备尚未提交的性能记录。缺少通知时，工具保留可用结果并标记采集不完整。如果目标应用正常退出，工具返回`3`。
- 未使用设备的进程正常完成初始化和收尾，且采集过程无错误时，可成功交付空会话。

### Section采集约束

- `Occupancy` Section用于采集SIMT Warp活动时间线。确认算子不含SIMT指令时，工具正常跳过Warp采集，单独选择该Section也可成功退出。如果算子可能包含SIMT指令但未获得有效Warp记录，单独采集该Section会失败。与其他Section同采时，工具提示Warp报告缺失并保留其他成功结果。
- 纯 SIMT 核函数的 `OverheadStat` 头开销采集结果不准确。
- `Pipeline` 和 `PmSampling` Section 受同一硬件资源限制。同一NPU上，同一时刻最多一个进程可以采集这两个Section中的任意一个。多个进程并发采集时，通常只有一个进程能正常输出，其余进程可能采集失败；`PmSampling` 还可能出现采样数据缺失。
- 受当前采集能力限制，采集`Pipeline` Section时可能丢失部分流水数据，相关错误信息可在日志中查看。
- `PmSampling` Section用于分析SIMT指令的阻塞情况。硬件按周期采样，SIMT代码执行时间过短时可能错过采样时刻，导致`PcSampling`表为空。工具仍会保留其他Section的成功结果。
- `SourceCounter` Section的SIMT UB Bank冲突指标仅支持SIMT线程通过`__ubuf__`指针直接读写线程块共享的UB数据。SIMD VF的对应指标仅支持可识别的向量UB读写形式，也就是通过`asc_load`从UB读入向量寄存器，或通过`asc_store`从向量寄存器写回UB。
- 使用`Communication` Section采集AIV预定义和自定义时间打点时，需在编译算子时添加`-DASCENDC_TIME_STAMP_ON`，使`AscendC::PrintTimeStamp`上报设备时间戳。
- 为SIMT算子采集`Pipeline` Section或`PmSampling` Section时，算子不支持使用非`inline`的子函数，例如`printf`和`asc_dump`。
- 使用`Occupancy`、`Pipeline`、`PmSampling`、`Roofline`或`SourceCounter` Section采集性能数据时，算子编译需要添加`-fno-jump-tables`编译参数，否则算子插桩执行可能运行异常，导致数据采集失败。

## 关键特性说明

### 性能提示

性能提示仅在`kernel`模式下生成。采集结束后，工具会分析采集到的数据，满足触发条件时生成性能提示并在终端显示。解包已有报告后，可在`summary.jsonl`中查看保存的提示。

触发条件和阈值见[性能提示规则](reports/basic_info/summary_jsonl.md#performancehints)。

### 诊断日志

采集侧诊断写入PLOG。设置`ASCEND_GLOBAL_LOG_LEVEL=0`可开启DEBUG日志，保存位置由PLOG配置决定。

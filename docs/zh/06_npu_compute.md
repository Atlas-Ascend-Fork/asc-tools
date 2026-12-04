# npu-compute

## 概述

<!-- 文档维护说明：概述交代逐Kernel性能分析的用途、主要输出和操作入口。 -->

`npu-compute`是面向NPU应用的性能分析工具。它运行指定的目标程序，采集所选指标，并提供核函数（Kernel）的性能数据，帮助定位算子的性能瓶颈。

采集结果默认保存为`.npu-rep`报告，可用可视化工具打开，也可通过`--import`解包后查看。具体操作见[性能数据采集](#性能数据采集)和[查看报告](#查看报告)。

### 重放模式

<!--
文档维护说明
区分重放单位与结果粒度。两种模式都按Kernel调用提供性能数据。
对称描述两种机制。kernel模式按需重新执行目标核函数，application模式按需重新启动完整应用。
重放模式写作`kernel`模式和`application`模式。设备端核函数写作Kernel，与模式名称同句出现时可用“核函数”。
概述省略当前采集轮数。支持范围以CLI实现和测试为准。
-->

受硬件约束，每次Kernel执行时能采集的指标有限。所选指标需要多轮采集时，工具通过重放分轮获取完整数据。两种重放模式均按Kernel调用提供性能数据。

- `kernel`模式（默认）以目标核函数为重放单位，在同一次应用执行中按需重新执行该核函数。
- `application`模式以完整应用为重放单位，按需重新启动目标应用。

### 性能指标

`npu-compute`支持采集的性能指标按指标组（Section）组织，每个Section包含一类性能指标。预定义集合（Set）包含多个Section，便于一次选择一组常用指标。

当前支持以下Section：

<!--
文档维护说明
指标表按Section名称排序，分别列出数据内容、所属Set和支持的重放模式。
无所属Set时用短横线。移动表格行时保留已有锚点。
-->

| Section                                                              | 说明                                                                                                          | 所属Set         | 支持的重放模式    |
| :------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------------ | :-------------- | :---------------- |
| <a name="section-arithmeticutilization"></a> `ArithmeticUtilization` | Cube FP/INT指令数与Cube、Vector活跃周期占比。                                                                 | `basic`、`full` | `kernel`模式      |
| <a name="section-communication"></a> `Communication`                 | 通信与计算时间线，以及通信耗时和计算通信重叠统计。                                                            | -               | `application`模式 |
| <a name="section-l2cache"></a> `L2Cache`                             | L2 Cache访问数据。                                                                                            | `basic`、`full` | `kernel`模式      |
| <a name="section-memory"></a> `Memory`                               | 主存和片上存储访问数据。                                                                                      | `basic`、`full` | `kernel`模式      |
| <a name="section-memoryl0"></a> `MemoryL0`                           | L0存储访问数据。                                                                                              | `basic`、`full` | `kernel`模式      |
| <a name="section-memoryub"></a> `MemoryUB`                           | Unified Buffer访问数据。                                                                                      | `basic`、`full` | `kernel`模式      |
| <a name="section-occupancy"></a> `Occupancy`                         | SIMT Warp活动时间线，输出为`SimtWarpOccupancy.json`。                                                         | `full`          | `kernel`模式      |
| <a name="section-pipeline"></a> `Pipeline`                           | 流水时间线数据，输出为`PipeTrace.json`。                                                                      | `basic`、`full` | `kernel`模式      |
| <a name="section-pipeutilization"></a> `PipeUtilization`             | 计算与流水线利用率数据，部分活跃带宽有[数据依赖](appendix/npu_compute_performance_data/pipe_utilization.md)。 | `basic`、`full` | `kernel`模式      |
| <a name="section-pmsampling"></a> `PmSampling`                       | SIMT指令地址及各采样状态累计计数，另附反汇编和采样地址的函数及内联信息。                                      | `full`          | `kernel`模式      |
| <a name="section-resourceconflictratio"></a> `ResourceConflictRatio` | 流水等待率与Vector资源冲突率。                                                                                | `full`          | `kernel`模式      |
| <a name="section-roofline"></a> `Roofline`                           | 理论算力和带宽，以及Kernel计算量、访存量和耗时。                                                              | `full`          | `kernel`模式      |
| <a name="section-sourcecounter"></a> `SourceCounter`                 | 指令执行次数、SIMT活跃线程次数、SIMT GM Pattern及SIMT/SIMD VF指令的UB Bank冲突。                              | `full`          | `kernel`模式      |

`Communication`不属于任何Set。

每个Section目前只支持一种重放模式。请按表中的「支持的重放模式」列选择重放模式。使用默认的`kernel`模式时可省略`--replay-mode`。

采集条件和结果缺失时的行为见[Section采集约束](#section采集约束)。字段含义和计算方法见[性能数据说明](appendix/npu_compute_performance_data/npu_compute_performance_data.md)。

各Section当前可采集的SIMT数据及对应报告见[SIMT性能数据汇总](appendix/npu_compute_performance_data/simt_performance_data.md)。

## 环境准备

请参考[快速入门](00_quick_start.md)完成环境准备。使用前，请安装与目标NPU和驱动匹配的CANN软件包，并执行以下命令设置环境变量：

```
source ${INSTALL_DIR}/set_env.sh
```

> [!NOTE]说明
> `${INSTALL_DIR}`请替换为CANN软件安装后的文件存储路径。以root用户安装为例，安装后文件默认存储路径为：`/usr/local/Ascend/cann`。

## 命令格式与选项

`npu-compute`支持性能数据采集和报告解包两种使用方式。

### 命令格式

采集性能数据：

```text
npu-compute [options] [--] <program> [program-arguments]
```

解包已有报告：

```text
npu-compute --import <report-file> [--export <directory>]
```

| 占位符                | 说明                                                                                                   |
| :-------------------- | :----------------------------------------------------------------------------------------------------- |
| `[options]`           | 工具选项，必须位于目标程序之前，见[选项](#选项)。                                                      |
| `[--]`                | 可选分隔符，放在目标程序前，用于分隔工具选项和目标程序及其参数。目标程序名称以`-`开头时必须添加。      |
| `<program>`           | 目标程序，可以使用绝对路径、相对路径或命令名指定；使用命令名时，该程序必须能够通过`PATH`环境变量找到。 |
| `[program-arguments]` | 原样传递给目标程序的参数。                                                                             |
| `<report-file>`       | 已有`.npu-rep`报告文件的路径。                                                                         |
| `<directory>`         | 保存解包结果的已有目录。                                                                               |

目标程序后的所有内容均作为程序参数传递。

> [!NOTE]说明
> 尖括号`<>`内为需要替换的值。<br>
> 方括号`[]`内为可选项。

### 选项

<!--
文档维护说明
用有含义的尖括号占位符表示参数，将枚举值、默认值和约束放在说明列。
交付前对照CLI实现和测试核对命令、默认值和表格。
-->

| 选项格式                                     | 适用模式   | 可重复 | 说明                                                                                                    |
| :------------------------------------------- | :--------- | :----- | :------------------------------------------------------------------------------------------------------ |
| `-h`、`--help`                               | 全部       | 是     | 显示帮助信息。                                                                                          |
| `--list-sections`                            | 查询       | 否     | 列出支持的指标组名称。                                                                                  |
| `--list-sets`                                | 查询       | 否     | 列出`basic`、`full`及其包含的Section。                                                                  |
| `--section <section-name>`                   | 采集       | 是     | 按名称选择指标组，区分大小写。可用名称见[性能指标](#性能指标)。                                         |
| `--set <set-name>`                           | 采集       | 是     | 选择指标组集合：`basic`或`full`，区分大小写，默认`basic`。等价于分别用`--section`选择集合中的各指标组。 |
| `--replay-mode <mode>`                       | 采集       | 否     | 支持`kernel`模式和`application`模式，默认为`kernel`模式。详见[重放模式](#重放模式)。                    |
| `--no-pack`                                  | 采集       | 否     | 不打包`.npu-rep`，直接输出原始结果。                                                                    |
| `--cache-control <mode>`                     | 采集       | 否     | [控制L2缓存](#控制l2缓存)，可选`all`或`none`，默认`none`。仅适用于`kernel`模式。                        |
| `-i <report-file>`、`--import <report-file>` | 解包       | 否     | 解包指定的`.npu-rep`报告。                                                                              |
| `-o <output-path>`、`--export <output-path>` | 采集、解包 | 否     | 指定输出位置。可用路径见[输出路径规则](#输出路径规则)。                                                 |

组合规则：

- 一条命令只能使用“适用模式”列中同一模式的选项。
  - 查询：只接受一个查询选项。
  - 解包：只接受`--import`（必需）和`--export`（可选）。
  - 采集：必须指定目标程序，采集模式选项按需使用。
- `--help`优先于其他选项：与其他有效选项组合时只显示帮助。

#### 输出路径规则

<!-- 文档维护说明：在此集中说明输出路径规则，选项表链接到本节。 -->

- 采集：指定以`.npu-rep`结尾的报告文件路径或已有目录。报告文件的父目录必须已存在，且不会覆盖已有文件。不使用该选项时，报告保存在当前目录。
- 配合`--no-pack`采集：仅接受已有父目录，在其中创建唯一结果子目录，不生成`.npu-rep`文件；省略`--export`时使用当前目录。
- 解包：指定保存解包结果的已有目录，工具会在其中创建唯一的结果子目录，不会覆盖已有结果目录。不使用该选项时，解包结果保存在当前目录下新建的结果子目录中。

使用以下命令查看帮助和当前支持的指标组、集合：

```bash
npu-compute --help
npu-compute --list-sections
npu-compute --list-sets
```

## 性能数据采集

<!-- 文档维护说明：本节说明如何选择指标、重放模式和缓存选项，具体场景的采集命令和结果说明放在专项章节。 -->

工具运行指定的目标程序并采集所选指标，采集成功后默认生成`.npu-rep`报告。目标程序的指定方式和参数传递规则见[命令格式](#命令格式)，芯片支持范围和目标程序要求见[约束说明](#约束说明)。

### 选择指标

不指定`--set`和`--section`时，默认选择`basic` set。

多次选择中出现重复的指标组时，工具会自动合并，每个指标组只采集一次。

### 选择重放模式

<!-- 文档维护说明：在此给出操作所需的模式选择指引，其余位置引用指标表。 -->

根据所选Section设置`--replay-mode`。采集`Communication`时需指定`--replay-mode application`，采集其他Section时使用默认的`kernel`模式，可省略该选项。

### 控制L2缓存

`--cache-control`仅适用于`kernel`模式。`all`为支持缓存清理的Kernel重放轮次启用L2缓存清理，默认值为`none`。清理在重放轮次开始前执行，用于减少各轮缓存初始状态的差异。

L2缓存清理接口不可用时，工具跳过清理并继续采集。接口返回错误时，工具在采集日志中记录告警并继续采集。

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

**重放前清理L2缓存：**

```bash
npu-compute --cache-control all --section L2Cache ./application
```

### 报告输出

采集完成后，工具会在终端输出报告路径：

```text
npu-compute: report= <report-path>
```

默认报告的名称格式如下：

```text
report_<timestamp-ms>_<random-id>.npu-rep
```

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
npu-compute: directory= <parent-directory>/report_<timestamp-ms>_<8-lowercase-hex-random-id>
```

注意：强制结束进程可能留下不完整目录。当采集任务中存在部分文件采集失败时，仅删除无效文件，保留其他有效文件。

`summary.db`依赖环境中的SQLite动态库。生成失败时，终端会提示原因，工具仍保留其他有效结果。`AiCoreOccupancy.json`单独生成失败时，工具记录告警并保留其他有效结果。

## 查看报告

<!-- 文档维护说明：移动或精简报告说明时保留已有锚点。交付前核对链接并运行`git diff --check`。 -->

`.npu-rep`报告可直接使用可视化工具查看（参见[可视化工具使用说明](https://gitcode.com/opdevtools/plugin_release/blob/dev/docs/user_guide.md)），也可解包后查看其中的采集文件。

查看Chrome Trace格式的时间线时，在Chrome地址栏打开`chrome://tracing`，选择**Load**并加载结果目录中的JSON文件。

### 报告文件

<!-- 文档维护说明。主文档说明采集用法、支持的指标和报告文件。字段含义、时间基准和统计口径集中放在性能数据附录，报告文件表链接到相应说明。 -->

报告可包含以下文件：

| 文件                                                                                                          | Section                                                                                                          | 重放模式                        | 内容                                                                                                                                                                                                                                                                            |
| :------------------------------------------------------------------------------------------------------------ | :--------------------------------------------------------------------------------------------------------------- | :------------------------------ | :------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| [`app_communication_summary.jsonl`](appendix/npu_compute_performance_data/app_communication_summary.md)       | `Communication`                                                                                                  | `application`模式               | 各设备的计算耗时、通信耗时和重叠时长。识别到设备时生成。                                                                                                                                                                                                                        |
| [`CommunicationTrace.json`](appendix/npu_compute_performance_data/communication_trace.md)                     | `Communication`                                                                                                  | `application`模式               | 通信与计算时间线，采用Chrome Trace格式。                                                                                                                                                                                                                                        |
| [`HardwareInfo.jsonl`](appendix/npu_compute_performance_data/hardware_info.md)                                | 任意支持的Section                                                                                                | `kernel`模式、`application`模式 | 主机和NPU硬件信息。                                                                                                                                                                                                                                                             |
| `objdump.txt`                                                                                                 | `PmSampling`或`SourceCounter`                                                                                    | `kernel`模式                    | 原始算子程序的反汇编。同时选择两个Section时共用一份文件。使用`-lineinfo`编译时可显示源码行号。                                                                                                                                                                                  |
| <a name="task与block占用时间线"></a> `AiCoreOccupancy.json`                                                   | 任意`kernel`模式的Section                                                                                        | `kernel`模式                    | [task与block占用时间线](appendix/npu_compute_performance_data/aicore_occupancy.md)，采用Chrome Trace格式，保留重放标识和原始系统计数器值。                                                                                                                                             |
| [`PipeTrace.json`](appendix/npu_compute_performance_data/pipe_trace.md)                                       | `Pipeline`                                                                                                       | `kernel`模式                    | 流水活动时间线，采用Chrome Trace格式。                                                                                                                                                                                                                                          |
| `SimtWarpOccupancy.json`                                                                                      | `Occupancy`                                                                                                      | `kernel`模式                    | [SIMT Warp活动时间线](appendix/npu_compute_performance_data/simt_warp_occupancy.md)，采用Chrome Trace格式。采集到有效Warp记录时生成。                                                                                                                                           |
| <a name="sqlite数据库"></a> `summary.db`                                                                      | 生成CSV的Section，或`PmSampling`、`SourceCounter`                                                                | `kernel`模式                    | 按表保存性能数据。有效CSV的数据成功写入数据库，或完成`PmSampling`、`SourceCounter`任一项采集时生成。所含数据表见[性能数据库](appendix/npu_compute_performance_data/summary_db.md)。                                                                                             |
| `summary.jsonl`                                                                                               | 任意支持的Section                                                                                                | `kernel`模式、`application`模式 | `kernel`模式记录性能汇总、[性能提示](appendix/npu_compute_performance_data/summary_jsonl.md#performancehints)和算子概览。`application`模式为每次名称和设备可确定的成功核函数调用各生成一份[基础摘要](appendix/npu_compute_performance_data/summary_jsonl.md#逐kernel基础摘要)。 |
| `symbolizer.json`                                                                                             | `PmSampling`                                                                                                     | `kernel`模式                    | 采样地址对应的函数和内联调用信息。                                                                                                                                                                                                                                              |
| [`<Section-name>.csv`](appendix/npu_compute_performance_data/npu_compute_performance_data.md#section-csv文件) | `ArithmeticUtilization`、`L2Cache`、`Memory`、`MemoryL0`、`MemoryUB`、`PipeUtilization`、`ResourceConflictRatio` | `kernel`模式                    | 对应Section的指标数据。采集到指标数据时生成。                                                                                                                                                                                                                                   |

`Pipeline` Section基于采样机制生成流水图，与用户启用的核数无直接关系；即使启用全部核，流水图最多展示6个采样Group的数据。

`Roofline`数据保存在`summary.jsonl`中`category`为`Roofline`的记录里。字段含义和绘图方法见[Roofline数据说明](appendix/npu_compute_performance_data/summary_jsonl.md#roofline)。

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

- 芯片类型：当前仅支持Ascend 950PR&950DT系列产品。
- 编程语言：待采集的算子当前仅支持Ascend C。
- 算子调用方式：支持通过`<<<>>>`或`aclnn`调用算子。
- 目标程序必须具有执行权限，可以是可执行文件或脚本，能够在未使用`npu-compute`时独立运行。
- 目标程序及其启动的脚本不能再次运行`npu-compute`，检测到嵌套采集时本次采集失败且不会生成报告。

### kernel模式调用约束

每条采集命令仅采集一个进程中的一个Kernel。目标程序须成功执行一次算子调用，当前仅支持单算子、单次调用。

### application模式调用约束

<a name="application-replay通信数据采集"></a>

- 一条采集命令可采集多个进程。例如，父进程可在执行ACL初始化前调用`fork`，由子进程分别初始化ACL。
- 每个参与采集的进程都须遵循ACL程序编写规范，调用`aclInit`初始化ACL，并在完成业务同步、结束使用设备的线程后调用`aclFinalize`。
- Runtime须在发送ACL finalize通知前，通过回调交付参与采集的设备尚未提交的性能记录。缺少通知时，工具保留可用结果并标记采集不完整。如果目标应用正常退出，工具返回`3`。
- 未使用设备的进程正常完成初始化和收尾，且采集过程无错误时，可成功交付空会话。

### Section采集约束

<a name="simt-warp-occupancy"></a>
<a name="采集simt-warp时间线"></a>

- `Occupancy` Section用于采集SIMT Warp活动时间线。确认算子不含SIMT指令时，工具正常跳过Warp采集，单独选择该Section也可成功退出。如果算子可能包含SIMT指令但未获得有效Warp记录，单独采集该Section会失败。与其他Section同采时，工具提示Warp报告缺失并保留其他成功结果。
- `Pipeline` Section受硬件限制。同一NPU上，多个进程同时采集该Section时，只有一个进程能正常输出，其余进程采集失败。
- `PmSampling` Section受硬件限制。同一NPU上，采集该Section时，其他进程不能同时采集`PmSampling` Section或`Pipeline` Section。并发采集可能导致采样数据缺失或采集失败。
- `PmSampling` Section用于分析SIMT指令的阻塞情况。硬件按周期采样，SIMT代码执行时间过短时可能错过采样时刻，导致`PcSampling`表为空。工具仍会保留其他Section的成功结果。
- `SourceCounter` Section的SIMT UB Bank冲突指标仅支持SIMT线程通过`__ubuf__`指针直接读写线程块共享的UB数据。SIMD VF的对应指标仅支持可识别的向量UB读写形式，也就是通过`asc_load`从UB读入向量寄存器，或通过`asc_store`从向量寄存器写回UB。
- 为SIMT算子采集`Pipeline` Section或`PmSampling` Section时，不支持使用`noinline`的`__aicore__`函数，例如`printf`和`asc_dump`。

## 关键特性说明

<a name="性能提示与诊断日志"></a>

### 性能提示

性能提示仅在`kernel`模式下生成。采集结束后，工具会分析采集到的数据，满足触发条件时生成性能提示并在终端显示。解包已有报告后，可在`summary.jsonl`中查看保存的提示。

触发条件和阈值见[性能提示规则](appendix/npu_compute_performance_data/summary_jsonl.md#performancehints)。

### 诊断日志

采集侧诊断写入PLOG。设置`ASCEND_GLOBAL_LOG_LEVEL=0`可开启DEBUG日志，保存位置由PLOG配置决定。

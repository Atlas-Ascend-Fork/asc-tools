# npu-check

## 概述

npu-check是面向昇腾NPU的运行时正确性检查工具，帮助客户在算子开发中进行正确性检查。通过npu-check启动应用，即可查看错误类型、发生位置和检查结果。

本手册面向Ascend C算子开发者，介绍环境准备、命令行用法、检查功能、报告阅读和典型使用示例。

通过Agent使用本工具时，可参考[tool-npu-check Skill](../../skills/tool-npu-check/SKILL.md)，了解适用范围、检查类型选择、受控运行、报告解读和算子复测。

### 检查功能

| 功能 | 主要用途 | 适合检查的问题 |
| --- | --- | --- |
| `memcheck` | 检查越界访问问题 | 算子是否存在越界访问，例如访问未分配的GM，或访问超出AI Core内Buffer大小的地址 |
| `synccheck` | 检查设备同步操作是否正确配对 | 重复设置事件、等待未设置的事件、设置事件后未等待，事件设置和等待不配对问题 |
| `initcheck` | 检查持久化寄存器和内存是否在使用前完成初始化 | 搬运或计算指令依赖的持久化寄存器尚未设置，或者读取尚未初始化的内存 |
| `racecheck` | 检查缺少必要同步的冲突内存访问 | 写后读、读后写、写后写竞争及原子写语义竞争 |

四种功能可以分别运行，也可以在同一次应用执行中同时启用。

### 使用场景

npu-check常见使用场景：

- 完成新算子后，检查正常输入范围、边界输入范围和尾块处理是否异常。
- 调整分块、搬运长度或stride后，检查访问是否异常。
- 修改流水间同步逻辑后，检查同步操作。
- 应用出现结果偶发错误或设备执行异常时，尝试定位问题。

正确的数值结果不代表代码一定正确。例如，程序的读取范围可能已经超过了分配范围，但超出部分的数据没有参与最终计算，输出仍然正确。

## 环境准备

请参考[快速入门](00_quick_start.md)完成环境准备。使用前，请安装与目标NPU和驱动匹配的CANN软件包，并执行以下命令设置环境变量：

```bash
source ${INSTALL_DIR}/set_env.sh
```

> `${INSTALL_DIR}`请替换为CANN软件安装后的文件存储路径。以root用户安装为例，安装后文件默认存储路径为：`/usr/local/Ascend/cann`。

### 关于源码信息

若需要根据报告直接定位到源码文件和行号，编译算子时需要保留行号信息。

## 命令格式

```text
npu-check [--tool <checktype>]... [-k NAME] [-s N] [-c M] [--log-file <filepath>] [--deadlock-timeout <seconds>] [--] <application> [args...]
```

`<application>`为必选参数（仅查看帮助时除外），表示要检查的可执行程序；`[args...]`为可选参数，表示传递给该程序的命令行参数。

### 选项

| 选项 | 必选/可选 | 输入 | 默认行为 | 说明 |
| --- | --- | --- | --- | --- |
| `--tool <checktype>` | 可选 | `memcheck`、`synccheck`、`initcheck`、`racecheck` | 未指定时启用`memcheck` | 可多次指定，用于同时启用多个工具；重复指定同一工具不会重复检查 |
| `--log-file <filepath>` | 可选 | 文件路径 | 报告显示在终端 | 保存检查诊断信息 |
| `--deadlock-timeout <seconds>` | 可选 | 正整数秒数 | 使用 Runtime 默认算子超时策略 | 设置算子执行超时时间 |
| `-k`、`--kernel-name` | 可选 | `名称[,名称...]`或`regex:表达式` | 不限名称 | 精确匹配任一原始设备ELF入口符号，或对Runtime完整注册名做ECMAScript正则搜索；均区分大小写 |
| `-s`、`--launch-skip` | 可选 | 非负十进制整数 | 0 | 前N次启动不进行npu-check检测 |
| `-c`、`--launch-count` | 可选 | 正十进制整数 | 不限次数 | 跳过后仅对接下来的连续M次启动进行npu-check检测 |
| `-h`、`--help` | 可选 | 无 | 不显示帮助 | 显示命令帮助 |
| `--` | 可选 | 无 | 可选添加 | 用于分隔工具参数和应用参数 |

`-s`和`-c`可以分别多次指定。对同一个选项（包括短选项和对应的长选项）而言，最后一次出现的值覆盖之前的值，不会合并出多个检测窗口。例如，`-s 2 --launch-skip 4 -c 3 --launch-count 5`最终按`-s 4 -c 5`生效。每次出现的选项都必须带合法值。`--`之后的`-s`、`-c`属于应用参数，会原样传递给目标程序。

## 使用示例

运行指定类型的检查，将`<checktype>`替换为`memcheck`、`synccheck`、`initcheck`或`racecheck`：

```text
npu-check --tool <checktype> ./my_app
```

不指定功能的情况下，默认使能内存访问检查（memcheck）：

```bash
npu-check ./my_app
```

使能全部检查：

```bash
npu-check --tool memcheck --tool synccheck --tool initcheck --tool racecheck ./my_app
```

### 筛选要检查的算子

`-k`按入口名筛选，`-s`/`-c`按连续启动位置筛选。仅支持单流筛选，启动序号从1开始；先确定检测窗口再筛选入口，名称不匹配也占用序号且后续不补位。所有Kernel照常执行，只有符合筛选条件的启动才进行npu-check检测，各检查器共享筛选结果。以下示例依次对第3至第5次启动中的`add`、多个完整符号和以`add`开头的Runtime注册名进行npu-check检测：

```bash
npu-check -k add -s 2 -c 3 -- ./my_app
npu-check -k add,mul,sub -- ./my_app
npu-check -k 'regex:^add' -- ./my_app
```

同时指定`-k`、`-s`和`-c`时，三者按交集生效。工具先用`-s`和`-c`确定检测窗口，再在窗口内用`-k`匹配入口名称。`-s N`使前N次启动不进行npu-check检测，`-c M`最多对接下来的M次启动进行npu-check检测，因此检测窗口为第`N+1`至第`N+M`次启动；省略`-c`时从第`N+1`次一直检测到应用结束。`-c`统计启动位置，不统计名称匹配成功次数，窗口内不匹配的启动仍占位且不会补位，这些启动会执行但不进行npu-check检测。例如应用依次启动`mul`、`sub`、`add`、`mul`、`add`、`add`时，`-k add -s 2 -c 3`只对第3和第5次启动进行npu-check检测；第4次因名称不匹配而执行但不检测，第1、2次因被跳过而执行但不检测，第6次在检测窗口外并执行但不检测。

`-k`用英文逗号分隔多个完整符号（两侧不加空格、名称不能为空），或用`regex:`对Runtime完整注册名做ECMAScript正则搜索（表达式中的逗号不分隔名称）；单引号仅用于Shell转义，`-k 'add'`与`-k add`均为精确匹配。窗口内仅命中`add`时，会话结束分别对`mul`、`sub`各告警一次；重复名称只告警一次，列表全部未命中时不再追加总告警。单名称、正则或仅窗口筛选确认零命中时仍只告警一次。告警不改变退出码。

#### 查询ELF中的Kernel名称

精确匹配时，`-k`需要设备ELF中的原始入口符号，而非源码函数名；`device.o`应替换为应用实际加载的设备侧ELF文件，不能使用Host可执行文件。先列出已定义的全局函数，再查看Kernel元数据段：

```bash
readelf -Ws device.o | awk '$4 == "FUNC" && $5 == "GLOBAL" && $7 != "UND" {print $8}'
readelf -SW device.o | grep -F '.ascend.meta.'
```

若第一条输出`_Z3addPi_mix_aic`且第二条包含`.ascend.meta._Z3addPi_mix_aic`，入口名即为`_Z3addPi_mix_aic`；无对应元数据段的辅助函数不是Kernel入口。`_Z`开头的C++修饰名可用`c++filt`查看签名；末尾有编译器追加的`_mix_aic`或`_mix_aiv`时，先去掉后缀再反修饰。下面的命令不改变变量中保存的原名，也适用于无这两种后缀的符号：

```bash
kernel='_Z3addPi_mix_aic'
printf '%s\n' "$kernel" | sed -E 's/_mix_(aic|aiv)$//' | c++filt
```

输出`add(int*)`说明对应源码中的`add`函数。**反修饰仅用于识别算子**，传给`-k`的必须是完整原名，不能用`add(int*)`或去掉后缀的`_Z3addPi`代替：

```bash
npu-check --tool memcheck -k "$kernel" -- ./my_app
```

该命令只对AIC侧进行npu-check检测；检查AIV侧改用ELF中对应的`_Z3addPi_mix_aiv`，两侧仍作为一次MIX启动执行。检查整个MIX启动时按Runtime完整注册名匹配，如注册名为`matmul`时使用`-k 'regex:^matmul$'`。MIX单侧检测仅支持单独启用memcheck；独立辅助函数仅支持能通过ELF重定位确认由单个AIV入口直接调用的本地`.vector.thread`函数，共享、归属不明或其他类型不支持。无法解析原始入口、无法验证插桩隔离或检查器依赖双侧事件时，工具保留原始启动，报错并标记检测不完整；排查跨Kernel访问问题时，请扩大范围或取消筛选。

### 指定报告输出位置

保存到指定文件：

```bash
mkdir -p reports
npu-check --tool memcheck --log-file reports/memcheck.log ./my_app
```

指定`--log-file`后，检查报告写入文件，不再在终端重复显示。应用程序的打屏行为不受影响。

### 设置算子执行超时

指定超时时间（单位：秒）：

```bash
npu-check --deadlock-timeout 5 ./my_app
```

上述命令将算子执行超时时间设置为5秒，可用于排查算子执行卡住的问题。算子执行超时时，Runtime 返回错误，应用按原有错误处理流程处理。

## 约束说明

- 当前设备检查范围为Ascend 950PR&950DT系列产品。
- 当前支持通过`<<<>>>`和`aclnn`进行单算子单次调用。
- `memcheck`支持检测指令的GM越界访问，以及UB、L1、L0A、L0B、L0C中超出buffer边界的访问。
- `synccheck`支持检测核内同步配对问题和重复设置同步问题，以及核间同步配对问题。
- `initcheck`支持检测搬运和计算指令依赖的持久化寄存器初始化问题，以及GM、UB、L1、L0A、L0B、L0C的内存初始化问题。
- `racecheck`支持检测GM、UB、L1、L0A、L0B、L0C的竞争访问问题。
- `racecheck`支持ADD/MIN/MAX/EXCH/CAS原子写检查。相同原子模式的写访问之间不视为竞争冲突；不同原子模式访问重叠地址且缺少必要同步时，报告原子写语义竞争。原子写与普通读写之间也参与竞争检查。
- 未启用原子模式的写访问按普通写检查。不支持或无法识别的原子配置会使竞争分析不完整。
- `racecheck`在单次launch内可报告多个竞争，发现首个竞争后继续检测其他内存区间；同一内存区间仅报告首次确认的竞争，后续竞争不重复报告。
- 目标程序必须能在未使用`npu-check`时独立运行。
- 目标程序必须是可执行文件。
- 支持多进程运行，不支持多线程运行。
- `racecheck`支持检测`simd vf`中的UB读写与其他流水访存之间的竞争问题。
- `initcheck`、`racecheck`和`memcheck`均不支持SIMD VF中的`Scatter`和`Gather`（含`GatherB`）检测。
- 当前`initcheck`和`racecheck`均不支持SIMT访存及其与SIMD之间的数据依赖分析，SIMD与SIMT混合场景的检测结果不能作为整个算子的完整检查结论。
- `memcheck`的UB分区边界检查仅支持默认的8 KiB预留空间，不支持使用`--cce-disable-asc-reserved-ubuf`或`--cce-disable-vf-stack-reserved-ubuf`关闭部分或全部预留空间的场景。此类配置下，UB布局可能无法识别或与实际布局不一致，无法保证UB分区边界检查结果正确；错误数为0不代表检查通过。
- SIMT VF的一次UB写入须完整落在同一个静态区、动态区（含对齐填充）、预留区或Data Cache中；跨区、未分配空间和物理越界写入均报告非法访问。布局不可用或采集记录丢失时，分析不完整。
- 当前内置采集器尚不支持采集SIMT VF的STS、UB原子和归约写入，仅运行现有CLI无法完成这些指令的检查。通用ST需由采集方先确认目标地址空间为UB。
- 算子使用非`inline`子函数时不支持检测。
- 使用`npu-check`检查算子时，算子的设备侧二进制需保留插桩所需的局部符号。缺少这些符号的算子不支持检测，例如使用`ld.lld -x`（`--discard-all`）链接时移除了这些符号的算子。
- `initcheck`内存初始化问题若属于竞争问题（例如写后读场景），则只能保证不误报；若存在竞争问题，工具会按预期报错。
- `synccheck`同步配对检查，以及`initcheck`、`racecheck`这种依赖同步关系的诊断，仅支持硬同步场景。若通过软件逻辑实现同步，则相关诊断结果不可靠。Ascend 950PR&950DT系列产品上支持检测的硬同步接口及范围如下。

  | 同步范围 | Ascend C基础API | 对应C API |
  | --- | --- | --- |
  | 核内流水间事件同步 | `SetFlag/WaitFlag`、`TQueSync::SetFlag/WaitFlag` | `asc_sync_notify/asc_sync_wait` |
  | 核内流水锁同步 | `Mutex::Lock/Unlock` | `asc_lock/asc_unlock` |
  | 核间模式0：全部AIC或全部AIV同步 | `CrossCoreSetFlag<0, pipe>/CrossCoreWaitFlag<0, pipe>` | `asc_sync_inter_arrive/asc_sync_inter_wait` |
  | 核间模式1：同一group内全部AIV同步 | `CrossCoreSetFlag<1, pipe>/CrossCoreWaitFlag<1, pipe>` | `asc_sync_subblock_arrive/asc_sync_subblock_wait` |
  | 核间模式2：同一group内AIC与全部AIV同步 | `CrossCoreSetFlag<2, pipe>/CrossCoreWaitFlag<2, pipe>` | `asc_sync_block_arrive/asc_sync_block_wait` |
  | 核间模式4：同一group内AIC与单个AIV同步 | `CrossCoreSetFlag<4, pipe>/CrossCoreWaitFlag<4, pipe>` | `asc_sync_intra_arrive/asc_sync_intra_wait` |
  | 全核硬同步 | 无workspace参数的`SyncAll<isAIVOnly>()`、`SyncAll<isAIVOnly, config>()` | 无 |

  若诊断信息显示高阶API内部存在同步不配对、初始化问题或竞争问题，则本次检出的诊断结果不可靠。

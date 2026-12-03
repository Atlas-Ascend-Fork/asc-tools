# cpu debug

## 概述

在算子部署到NPU上之前，CPU Debug工具帮助用户在CPU上进行功能和精度的基本验证。开发者使用Ascend C编写算子Kernel侧源码，通过bisheng编译器编译生成CPU域的可执行程序，即可使用gdb等常规调试手段对算子进行调试。

## 环境准备

请参考[快速入门](00_quick_start.md#prepare&install)完成环境准备。


## 使用方法

以[cpudebug](../../examples/02_cpudebug/)样例为例，只需以下两步即可开始CPU调试。

### 步骤1：添加头文件引用

在通过`<<<>>>`调用核函数的源文件中，添加如下代码：

```c
#ifdef ASCENDC_CPU_DEBUG
#include "cpu_debug_launch.h"
#endif
```
bisheng编译器在CPU调试模式下会通过该头文件对`<<<>>>`形式的核函数调用进行转义，从而在CPU上执行核函数，该修改不会影响代码在NPU模式下的编译运行。

### 步骤2：编译并运行

以dav-2201架构的NPU（如Ascend910B1）为例：

```bash
mkdir -p build && cd build;
cmake -DCMAKE_ASC_RUN_MODE=cpu -DCMAKE_ASC_ARCHITECTURES=dav-2201 ..;make -j;
./add
```

- 编译选项说明

    | 选项 | 说明 |
    |------|------|
    | `CMAKE_ASC_RUN_MODE` | 指定为`cpu`, 开启CPU域编译 |
    | `CMAKE_ASC_ARCHITECTURES` | 指定NPU架构版本号，CMake会根据该值配置对应的CPU调试依赖库。<br>`dav-2201` 对应 Atlas A2/A3 系列，`dav-3510` 对应 Ascend 950PR/Ascend 950DT |

## 调试方法

编译生成的CPU域可执行程序支持通过gdb进行调试。gdb支持设置断点、查看寄存器和内存状态、单步执行、查看调用栈等常用调试操作。

CPU Debug通过为每个核函数启动单独的子进程来模拟NPU的执行逻辑，因此使用gdb调试时，需要设置`follow-fork-mode`让gdb跟踪子进程，才能在核函数内部断点调试。

基本用法如下：

```bash
gdb ./build/add
```

进入gdb后，先设置跟踪子进程模式：

```text
(gdb) set follow-fork-mode child
```

然后按需进行调试，常用操作：

```text
# 在核函数入口处设置断点
(gdb) break Compute

# 运行程序
(gdb) run

# 单步执行
(gdb) next

# 继续执行到下一个断点
(gdb) continue
```

> **说明**：`set follow-fork-mode child` 告诉gdb在fork创建子进程时切换到子进程进行调试。如果不设置该选项，gdb默认跟踪父进程，将无法进入核函数内部。

## 切回NPU模式

CPU调试完成后，清除build目录并重新配置cmake即可切回NPU模式运行。步骤1中添加的`#ifdef`代码无需移除，在NPU模式下不会产生任何影响。

```bash
rm -r build;
mkdir -p build && cd build;
cmake -DCMAKE_ASC_ARCHITECTURES=dav-2201 ..;make -j;
./add
```

## CPU 调试检查与日志分析

### 概述

Ascend C Tools提供的孪生调试分为debug功能和运行时检查功能，debug功能包含诸如是否合法使用接口，参数校验等，在此之上运行时检查提供了内存检查、内存生命周期管理、内存地址依赖管理、同步事件管理等功能。需要注意的是，只有当debug阶段正常退出（即未有ASSERT校验），运行时检查才会输出完整的校验日志及分析。

### 环境准备

请参考[快速入门](00_quick_start.md)完成环境准备

### 使用方法

基于Ascend C编程语言开发的算子通过[CPU调试使用方法](#使用方法)在CPU域执行时，CPU调试运行时会同步对算子实现进行检查，算子的执行过程和检索到的Error以*_npuchk.log文件的形式保存在CPU域算子可执行文件执行路径下npuchk文件夹内。通过执行以下命令，一键式生成检查结果。

  ``` bash
  # 未指定log文件，自动在当前路径下搜索log文件，其中git_clone_path为本代码仓克隆路径
  python3 ${git_clone_path}/asc-tools/npuchk/ascendc_npuchk_report.py

  # 指定log文件
  python3 ${git_clone_path}/asc-tools/npuchk/ascendc_npuchk_report.py npuchk/xxx_npuchk.log
  ```

- 检测到Error：命令行执行完毕后，失败结果打屏。例如错误码ErrorRead3及相关失败信息如下：

  ``` bash
  [V] [ErrorRead3] on read 0x7f328c11b010 0x800B
  Rule：读取越界，长度超出经Ascend C框架的alloc_buf申请实际有效的数据（开始/结尾）
  ### vadd((__ubuf__ half*)7f328c11b810, (__ubuf__ half*)0xf328c11b010, (__ubuf__*)0x7f328c11b410, (uint8_t)1, (uint8_t)1, (uint8_t)1, (uint8_t)1, (uint8_t)8, (uint8_t)8, (uint8_t)8);

  ---------------------- ERROR STATISTICS ----------------------
  1， ErrorRead3，读取越界，长度超出经Ascend C框架的alloc_buf申请实际有效的数据（开始/结尾）
  ```

- 未检测到Error：命令执行完毕，无打屏。

若检测到Error，可在log中查看详细的执行过程。根据日志信息，划分为以下几个功能点。

#### 异常检测

运行时检查对内存读写、指令同步、Tensor操作的合法性进行检测，常见的失败类型及对应字段如下，

- **ErrorRead1:**
    非法内存读取数据：整段内存未经过Ascend C框架的AllocTensor申请或已被FreeTensor。
- **ErrorRead2:**
    [可疑问题]读取无效数据；读取的内存部分/全部从未被写过，读取的数据可能是无效数据。
- **ErrorRead3:**
    读取越界，长度超出Ascend C框架的AllocTensor申请实际有效的数据（开始/结尾）。
- **ErrorRead4:**
    读取地址非32字节对齐。
- **ErrorWrite1:**
    非法内存写入数据，未经过Ascend C框架的AllocTensor申请或已被FreeTensor。
- **ErrorWrite2:**
    写入越界，长度超出经Ascend C框架的AllocTensor申请实际有效的数据（开始/结尾）。
- **ErrorWrite3:**
    [可疑问题]重复写入，前一次写入的内存没有被取走，重复写入。
- **ErrorWrite4:**
    写入地址非32字节对齐。
- **ErrorSync1:**
    写入存在同步问题，pipe内缺少pipe barrier或pipe间缺少set/wait。
- **ErrorSync2:**
    读取存在同步问题，pipe内缺少pipe barrier或pipe间缺少set/wait。
- **ErrorSync3:**
    set/wait使用不配对，缺少set或者wait。
- **ErrorSync4:**
    出现set/wait的eventID重复，比如mte2:set0/set0，vector:set0/wait0。
- **ErrorLeak:**
    内存泄漏，存在申请内存未释放问题。
- **ErrorFree:**
    内存重复释放，调用free_buf释放过，再次调用free_buf。
- **ErrorBuffer0:**
    tensor内存未使用Ascend C框架的InitBuffer进行初始化。
- **ErrorBuffer1:**
    tensor的que类型与初始化时不一致。
- **ErrorBuffer2:**
    VECIN/VECOUT/VECCALC的操作不合规。
- **ErrorBuffer3:**
    tensor的操作内存不合法，可能原因：内存未分配/内存越界。
- **ErrorBuffer4:**
    TBufPool资源池未使用Ascend C框架的InitBufPool接口初始化。

#### EnQue/DeQue错误场景检查

对于VECIN/VECOUT/VECCALC类型的Tensor，判断Tensor出现在搬运/计算指令时是否处于正确的状态，以保证同步的正确性，对于异常的状态，会在日志中记录。

#### GM内存多核踩踏检查

基于GM全局内存的管理机制，记录每个核操作的GM地址范围，发现多核写入地址范围有重叠的情况，记录错误；支持Atomic add场景下，对于重叠地址不记录错误。


### 使用示例

下面以[add](https://gitcode.com/cann/asc-devkit/blob/9.3.0/examples/01_simd_cpp_api/00_introduction/01_add/add_tpipe_tque/add_tpipe_tque.asc)为示例，介绍在调用CPU调测API并使用gdb/printf对算子核函数进行调试之后，开发者可以基于生成的log文件使用日志分析脚本检查Kernel源码的实现逻辑。

**步骤1**:构造错误用例

在add_custom代码的CopyIn函数中加入如下FreeTensor操作。

``` cpp
AscendC::LocalTensor<float> xLocal = inQueueX.AllocTensor<float>();
AscendC::LocalTensor<float> yLocal = inQueueY.AllocTensor<float>();
// 此处增加以下一行代码来构造错误示例
inQueueX.FreeTensor(xLocal);
// 剩余代码保持不变
AscendC::DataCopy(xLocal, xGm, blockLength);
AscendC::DataCopy(yLocal, yGm, blockLength);
inQueueX.EnQue(xLocal);
inQueueY.EnQue(yLocal);
```

在这里进行FreeTensor会导致非法内存写入数据。

**步骤2**:使用cpu debug生成log文件

参考[CPU调试使用方法](#使用方法)执行以下命令编译生成CPU域的算子可执行文件，add_custom_x_x_npuchk.log文件保存在执行路径中新建的build文件夹下npuchk文件夹中。

```bash
mkdir -p build && cd build;
cmake ..  -DCMAKE_ASC_RUN_MODE=cpu -DCMAKE_ASC_ARCHITECTURES=${SOC_VERSION}; make -j
python3 ../scripts/gen_data.py
./demo
python3 ../scripts/verify_result.py output/output.bin output/golden.bin
```

**步骤3**:找到对应的log文件进行检查

由于用例为多核用例，每个核都会生成一个相应的log文件，以0核为例，生成log文件为add_custom_0_0_vec_npuchk.log，执行如下命令进行检查。

``` shell
python3 ${git_clone_path}/asc-tools/npuchk/ascendc_npuchk_report.py npuchk/add_custom_0_0_vec_npuchk.log
```

  - 若不指定xxx_npuchk.log，脚本将会自动检索路径下的以“_npuchk.log”为后缀的文件进行检查。

此时查看log文件可以看到执行时CPU调试日志记录的堆栈信息。

**步骤4**:根据打屏信息判断错误类型

示例用例出现错误，会出现如下信息。

``` shell
----------------------ERROR STATISTICS----------------------
1，ErrorBuffer2，VECIN/VECOUT/VECCALC的操作不合规
1，ErrorWrite1，非法内存写入数据：未经过Ascend C框架的alloc_buf申请或已经free
```

此时可根据上方异常检测部分判断错误类型。

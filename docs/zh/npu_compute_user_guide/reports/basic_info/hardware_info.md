# HardwareInfo.jsonl

`HardwareInfo.jsonl`记录主机和NPU硬件信息，每行保存一个JSON对象。每组快照依次包含一条主机记录`Host Info`和四条设备记录`Device Info`、`CPU Information`、`AI Core Information`、`Memory Information`。`kernel`模式报告保存首次启动时观察到的设备快照。多设备报告可包含每个已观察设备的快照。

设备编号已知时，四类设备记录均在`category`之后保存逻辑`Device Id`。同一进程的结果中，可用该编号关联[逐Kernel基础摘要](../basic_info/summary_jsonl.md#逐kernel基础摘要)和[设备级通信摘要](../communication_summary/app_communication_summary.md)。

HBM总容量来自平台接口，NPU数量为Runtime可见设备数。查询失败的字段可能保留0或空字符串。容量最多保留两位小数并去掉末尾零，频率和计数为整数。

## Host Info

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`Host Info`。 |
| `cpu physical count` | integer | 主机在线CPU所属的物理处理器数量，即Socket/Package数量，不是物理核数量。 |
| `cpu logical count` | integer | 主机配置的逻辑CPU数量，不一定等于当前在线CPU数量或程序线程数。 |
| `memory total size(MB)` | number | 主机物理内存总容量，单位为MB，不是空闲内存或目标程序占用量。 |
| `disk total size(GB)` | number | 查询路径所在文件系统的总容量，单位为GB。`kernel`模式查询进程工作目录，`application`模式查询`/tmp`。 |

## Device Info

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`Device Info`。 |
| `npu count` | integer | Runtime可见NPU设备数量，不表示本次Kernel使用数量。 |
| `chip info` | string | SoC名称与非空芯片版本用空格连接。 |
| `arch info` | string | 设备的NPU架构编号，以字符串表示，例如3510。 |

## CPU Information

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`CPU Information`。 |
| `control cpu count` | integer | 设备侧Control CPU核数。 |
| `ai cpu count` | integer | 设备侧AI CPU核数。 |
| `ai cpu frequency(MHZ)` | integer | 设备AI CPU当前频率，单位为MHz。 |

## AI Core Information

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`AI Core Information`。 |
| `ai core count` | integer | 设备接口报告的AI Core数量，按接口原值记录。 |
| `ai cube count` | integer | 设备Cube Core数量。 |
| `ai vector count` | integer | 设备Vector Core数量。 |
| `ai cube frequency(MHZ)` | integer | Cube Core频率，单位为MHz。优先查询当前频率，其次查询固定频率。 |
| `ai vector frequency(MHZ)` | integer | Vector Core频率，单位为MHz。优先查询当前频率，其次查询固定频率。 |

任一侧的两种频率均无法取得时，两侧回退到1650 MHz。跳过设备查询时，两侧保留0。

## Memory Information

| 字段名 | JSON类型 | 字段解释 |
|---|---|---|
| `category` | string | 固定为`Memory Information`。 |
| `hbm total(MB)` | number | 平台接口报告的HBM总容量，单位为MB。 |
| `hbm used(MB)` | number | Runtime可分配HBM总量减去空闲量后得到的已使用容量，单位为MB。 |
| `hbm frequency(MHZ)` | integer | 设备接口返回的HBM频率，单位为MHz。 |

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

# 指令与源码信息

## objdump.txt

采集[PmSampling](../../metric_collection/sections.md#pmsampling)或[SourceCounter](../../metric_collection/sections.md#sourcecounter)时，工具输出原始算子程序的反汇编。两项同时采集时共用一份文件。编译时添加`-lineinfo`，可在反汇编中查看有调试信息的源码行号。

[PcSampling](../database/summary_db.md#pcsampling)和[SourceCounter](../database/summary_db.md#sourcecounter)表中的`address`是整数。查找反汇编时，将它转换为十六进制，再与同一份报告中的指令地址匹配。例如，十进制地址`4096`对应十六进制`0x1000`。可用以下查询列出采样地址。

```sql
SELECT address, printf('0x%x', address) AS hex_address
FROM PcSampling
ORDER BY address;
```

## symbolizer.json

采集[PmSampling](../../metric_collection/sections.md#pmsampling)时，工具按采样地址保存函数和内联调用信息。文件顶层为JSON数组，空数组表示没有可供查询的地址记录。

| 字段 | 含义 |
|---|---|
| `Address` | 原始指令地址的十六进制字符串，与数据库中的`address`按数值关联。 |
| `ModuleName` | 解析符号使用的模块，取值为`PmSamplingOriginal.o`或`PmSamplingCompanion.o`。 |
| `SymbolizerAddress` | 使用伴随模块解析时的查询地址，仅在使用该模块时提供。关联原始反汇编时使用`Address`。 |
| `Symbol` | 对应地址的栈帧数组，包含可解析的函数和内联调用信息。 |

先按`Address`找到目标记录，再查看`Symbol`各帧中的`FunctionName`、`FileName`和`Line`。当文件名为空或行号无效时，可回到反汇编按地址检查指令。

[报告文件索引](../reports.md) · [用户手册目录](../../README.md)

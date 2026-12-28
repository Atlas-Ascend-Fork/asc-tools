# Instruction and Source Information

## objdump.txt

When collecting [PmSampling](../../metric_collection/sections.md#pmsampling) or [SourceCounter](../../metric_collection/sections.md#sourcecounter), `npu-compute` outputs the disassembly of the original operator program. The same file is shared when both Sections are collected. Add `-lineinfo` when compiling to include source line information in the disassembly.

The `address` fields in the [`PcSampling`](../database/summary_db.md#pcsampling) and [`SourceCounter`](../database/summary_db.md#sourcecounter) tables are integers. Convert an address to hexadecimal before matching it with an instruction address in the same report. For example, decimal address `4096` is hexadecimal `0x1000`.

```sql
SELECT address, printf('0x%x', address) AS hex_address
FROM PcSampling
ORDER BY address;
```

## symbolizer.json

When collecting [PmSampling](../../metric_collection/sections.md#pmsampling), the tool stores function and inline-call information by sampled address. The top level is a JSON array. An empty array means that no address records are available for lookup.

| Field | Description |
|---|---|
| `Address` | Hexadecimal string for the original instruction address. It is associated with the database `address` field by value. |
| `ModuleName` | Module used for symbol resolution, either `PmSamplingOriginal.o` or `PmSamplingCompanion.o`. |
| `SymbolizerAddress` | Lookup address used when the companion module resolves the symbol. It is present only with that module. Use `Address` for the original disassembly. |
| `Symbol` | Array of stack frames for the address, including resolvable functions and inline calls. |

Find the target record by `Address`, then inspect `FunctionName`, `FileName`, and `Line` in the `Symbol` frames. If the file name is empty or the line number is invalid, return to the disassembly and check the instruction by address.

[Report Index](../reports.md) · [User Guide Index](../../README.md)

# HardwareInfo.jsonl

`HardwareInfo.jsonl` records host and NPU hardware information, with one JSON object per line. Each snapshot contains one host record, `Host Info`, followed by four device records in order, `Device Info`, `CPU Information`, `AI Core Information`, and `Memory Information`. In `kernel` mode, the report stores a snapshot of the device observed at the first launch. A multi-device report can contain one snapshot per observed device.

When known, the logical `Device Id` appears after `category` in each of the four device records. Within the same process's results, this ID links the snapshot to the [per-Kernel summaries](../basic_info/summary_jsonl.md#per-kernel-summary) and the [device communication summary](../communication_summary/app_communication_summary.md).

Total HBM capacity comes from the platform API. NPU count is the Runtime-visible device count. Failed queries can leave 0 or an empty string. Capacities have at most two decimal places with trailing zeros removed. Frequencies and counts are integers.

## Host Info

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `Host Info`. |
| `cpu physical count` | integer | Number of physical processor packages associated with online host CPUs; not physical Core count. |
| `cpu logical count` | integer | Configured host logical CPU count; may differ from online CPUs or application threads. |
| `memory total size(MB)` | number | Total host physical memory, in MB; not free memory or target-process usage. |
| `disk total size(GB)` | number | Total filesystem capacity in GB, queried at the process working directory for `kernel` mode and at `/tmp` for `application` mode. |

## Device Info

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `Device Info`. |
| `npu count` | integer | Runtime-visible NPU count, not the number used by this Kernel. |
| `chip info` | string | SoC name followed by a non-empty chip version, separated by a space. |
| `arch info` | string | NPU architecture identifier as a string, for example 3510. |

## CPU Information

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `CPU Information`. |
| `control cpu count` | integer | Number of device-side Control CPU Cores. |
| `ai cpu count` | integer | Number of device-side AI CPU Cores. |
| `ai cpu frequency(MHZ)` | integer | Current device AI CPU frequency, in MHz. |

## AI Core Information

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `AI Core Information`. |
| `ai core count` | integer | AI Core count as reported by the device API. |
| `ai cube count` | integer | Number of device Cube Cores. |
| `ai vector count` | integer | Number of device Vector Cores. |
| `ai cube frequency(MHZ)` | integer | Cube Core frequency in MHz. The tool queries the current frequency, then the fixed frequency. |
| `ai vector frequency(MHZ)` | integer | Vector Core frequency in MHz. The tool queries the current frequency, then the fixed frequency. |

If either Core type has neither frequency, both fields fall back to 1650 MHz. If the tool skips device queries, both fields stay at 0.

## Memory Information

| Field | JSON type | Description |
|---|---|---|
| `category` | string | Always `Memory Information`. |
| `hbm total(MB)` | number | Total HBM capacity reported by the platform API, in MB. |
| `hbm used(MB)` | number | Used HBM capacity obtained by subtracting free memory from Runtime-allocatable memory, in MB. |
| `hbm frequency(MHZ)` | integer | HBM frequency returned by the device API, in MHz. |

[Back to the performance data index](../reports.md).

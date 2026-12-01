# app_communication_summary.jsonl

`app_communication_summary.jsonl` contains one JSON object per line. Each process's file summarizes its results by device, with one record per identified device.

| Field | JSON type | Meaning |
|---|---|---|
| `category` | string | Always `DeviceCommunicationSummary`. |
| `Scope` | string | Always `Device`. |
| `Device Id` | integer | Logical device ID. |
| `Compute Duration(us)` | number or `"NA"` | Time from the earliest compute start to the latest compute end, in microseconds. The value is `"NA"` when no valid compute interval is available. |
| `Communication Duration(us)` | number or `"NA"` | Time from the earliest communication start to the latest communication end, in microseconds. The value is `"NA"` when no valid communication interval is available. |
| `Overlap Duration(us)` | number or `"NA"` | Length of the intersection of the compute and communication spans on the same device, in microseconds. The value is `0` when the two spans have no positive-length intersection and `"NA"` when either span is unavailable. |

Each span includes gaps between its earliest start and latest end. Overlap is calculated independently for each device. The three durations correspond to the lengths of the `Compute`, `Communication`, and `Overlap` intervals in the device's fusion group in the communication timeline. If two valid spans have no positive-length intersection, the summary records `0` and the timeline omits the `Overlap` interval.

The following example uses intervals in microseconds. Device 0 has compute intervals `[0, 10)` and `[20, 30)`, giving a compute span of `[0, 30)`. Its communication interval `[8, 22)` falls within that span, giving 14 microseconds of overlap. Device 1 has a compute interval of `[0, 10)` and a communication interval of `[20, 25)`, giving zero overlap. Device 2 has only the compute interval `[0, 10)`, so its communication and overlap durations are `"NA"`.

```jsonl
{"category":"DeviceCommunicationSummary","Scope":"Device","Device Id":0,"Compute Duration(us)":30,"Communication Duration(us)":14,"Overlap Duration(us)":14}
{"category":"DeviceCommunicationSummary","Scope":"Device","Device Id":1,"Compute Duration(us)":10,"Communication Duration(us)":5,"Overlap Duration(us)":0}
{"category":"DeviceCommunicationSummary","Scope":"Device","Device Id":2,"Compute Duration(us)":10,"Communication Duration(us)":"NA","Overlap Duration(us)":"NA"}
```

For the summary intervals and paths in multi-process reports, see the [communication timeline](communication_trace.md) and [result directory structure](../../06_npu_compute.md#result-directory-structure).

[Back to the performance data index](npu_compute_performance_data.md).

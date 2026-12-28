# CommunicationTrace.json

`CommunicationTrace.json` records individual compute and communication events, plus device-level compute, communication, and overlap intervals.

## File structure

The root is a Chrome Trace event array containing interval events and track metadata. An empty array indicates that no events are available. The `process_name` and `thread_name` events name the track groups and tracks, respectively. The `process_sort_index` and `thread_sort_index` events set display order.

## Event fields

| Field | JSON type | Meaning |
|---|---|---|
| `ph` | string | `"X"` denotes a complete interval. `"M"` denotes metadata for a track group or an individual track. |
| `name` | string | Interval name or metadata type. |
| `pid` | integer | Track group identifier. |
| `tid` | integer | Track identifier within the group. Track group metadata uses `tid = 0`. |
| `ts` | number | Interval start in microseconds, present on `"X"` events. |
| `dur` | number | Interval duration in microseconds, present on `"X"` events. |
| `args` | object | Intervals may include task, instruction, or device summary attributes. Interval attributes are stored as strings. Metadata may include a display name or sort index. |

<a name="timeline-tracks"></a>
<a name="groups-and-tracks"></a>

## Tracks and intervals

The timeline organizes track groups by device and interval type. The `<deviceId>` in each track group name identifies the device. The viewer uses `(pid, tid)` to display each interval on its track.

| Track group | Track | Interval meaning |
|---|---|---|
| `AiCpu-Compute-Npu<deviceId>` | `Stream<streamId>` or `Stream unresolved` | Kernel execution in AiCpu communication workloads. TaskLog supplies the interval endpoints. Each interval uses the Kernel name when available and `AiCpu-Comp-Launch` otherwise. |
| `AiCpu-Communication-Npu<deviceId>` | `Plane <planeId>` or `Communication` when the plane is unavailable | `AiCpu-Comm-Task` shows an AiCpu communication task. The tool pairs TaskLog endpoints and matches the interval to an HCCL task record. |
| `Ccu-Compute-Npu<deviceId>` | `Stream<streamId>` or `Stream unresolved` | Cube, Vector, or fused compute intervals in CCU communication workloads. Each interval uses the Kernel name when available and `Ccu-Comp-Launch` otherwise. |
| `Ccu-Communication-Npu<deviceId>` | `Communication` | `Wait` shows a wait instruction interval. `LoopGroup` shows a loop group interval. Both come from device CCU Mission records. |
| `AIV-Npu<deviceId>` | `Compute` | Kernel execution intervals bounded by device TaskLog events. Each interval uses the Kernel name when available and `AIV-Comp-Launch` otherwise. |
| `AIV-Npu<deviceId>` | `block<blockId>-cube0` | The `cube time` interval shows the Cube side of a block. Its endpoints come from device BlockLog records. |
| `AIV-Npu<deviceId>` | `block<blockId>-vector0`, `block<blockId>-vector1` | Tracks for the captured logical Vector sub-blocks. `vector time` shows sub-block execution from device BlockLog records. Paired markers appear on the corresponding Vector track. |
| `Computation-Communication-Fusion-Npu<deviceId>` | `compute` | `Compute` spans from the earliest compute start to the latest compute end on the device. |
| `Computation-Communication-Fusion-Npu<deviceId>` | `communication` | `Communication` spans from the earliest communication start to the latest communication end on the device. |
| `Computation-Communication-Fusion-Npu<deviceId>` | `overlap` | `Overlap` shows the intersection of `Compute` and `Communication` when its duration is positive. |

The `Stream<streamId>` compute track uses the stream ID for the compute task from Runtime TaskTrack. If the stream ID is unavailable, AiCpu and CCU compute intervals appear on `Stream unresolved`. In the two-device CCU example, `Ccu-Compute-Npu4` shows the `vector_add` Kernel on `Stream61`. The `Communication` track under `Ccu-Communication-Npu4` shows `Wait` and `LoopGroup` with `StreamId=60`.

### AIV markers

The tool pairs predefined and custom AIV timing markers reported by the operator and displays the resulting intervals on the timeline.

`Compute` appears first, followed by block tracks in ascending `blockId` order. Tracks within each block appear in `cube0`, `vector0`, `vector1` order. The block and sub-block numbers in the track names are logical identifiers. `BlockLog Core Id` and `Physical Core Id` show the Core IDs from the block record and marker, respectively.

The tool uses the marker's logical identifier and device timestamp to find a unique Vector block. It pairs markers within the same block and physical Core.

| Marker type | Interval name | Pairing rule |
|---|---|---|
| Predefined communication marker | Operation name, such as `INIT`, `COMMIT`, `WAIT`, `QUERY`, `FINALIZE`, or `BARRIER`. | Each operation uses a pair of `descId` values for its start and end. For example, `COMMIT` uses `0x1010` and `0x1011`, and `WAIT` uses `0x1020` and `0x1021`. Valid intervals contribute to the `Communication` interval on the fusion track. |
| Custom marker | Decimal `descId`, such as `65577`. | For a custom `descId` greater than `0xffff`, the tool pairs two markers with the same `descId` in timestamp order. The interval appears on the detailed track. |

Only intervals with usable endpoints are displayed. An interval with valid endpoints can still appear when some attributes are unavailable.

## Interval attributes

| Field | Applies to | Description |
|---|---|---|
| `StreamId`, `TaskId` | Task, block, and instruction intervals | Runtime stream ID and full task ID. For CCU communication, the tool matches Runtime TaskTrack `CCU_LAUNCH` records by device and task IDs. An unavailable stream ID appears as `N/A`. |
| `StartTime`, `EndTime` | Task, block, and instruction intervals | Interval start and end times in microseconds, on the same timeline as `ts` and `dur`. |
| `SqeType` | Kernel compute intervals | Execution type of the compute task. `AIC` denotes Cube compute, `AIV` denotes Vector compute, and `FUSION` denotes a fused task that includes AI Core compute. |
| `SqId`, `planeID`, `notifyID`, `stage`, `workFlowMode` | `AiCpu-Comm-Task` | Device submission queue ID, communication plane, notification ID, communication stage, and workflow mode from HCCL task details. |
| `itemId`, `cclTag`, `groupName`, `localRank`, `remoteRank`, `rankSize` | `AiCpu-Comm-Task` | HCCL task type, collective communication type, and communication group identifiers, followed by the reported local rank, remote rank, and group size. |
| `timeStamp`, `durationEstimated`, `srcAddr`, `dstAddr`, `dataSize` | `AiCpu-Comm-Task` | HCCL-reported timestamp, estimated duration, source and destination addresses, and data size in bytes. The measured interval duration is in `dur`. |
| `opType`, `dataType`, `linkType`, `transportType`, `rdmaType`, `role` | `AiCpu-Comm-Task` | Reduction operation, data type, link type, transport type, RDMA subtype, and task role. Some inapplicable enum fields show `N/A (reported 0)` when reported as zero. |
| `reserve`, `reserves` | `AiCpu-Comm-Task` | Raw hexadecimal values of reserved fields. |
| `LpInstrId`, `setckeBitInstrId`, `Notify Rank Id`, `Die Id` | `LoopGroup`, `Wait` | Loop group instruction ID, wait instruction ID, notifying rank, and Die ID. Wait records can determine `Notify Rank Id` from relative counters. An unavailable instruction ID or notifying rank appears as `N/A`. |
| `Data Size`, `Bandwidth (MB/s)`, `Reduce Op Type`, `Input Data Type`, `Output Data Type` | `LoopGroup` | Data size and reduction attributes from host GroupInfo. Bandwidth is bytes divided by the interval duration in microseconds. These attributes appear as `N/A` when GroupInfo is unavailable. |
| `Mask`, `Maximum Delay Channel`, `Maximum Channel Delay` | `Wait` | Host WaitSignalInfo supplies the mask and channel association. Channel delay also requires device channel statistics. An attribute appears as `N/A` when the required records are unavailable. |
| `BlockId`, `SubBlockId`, `CoreType`, `BlockLog Core Id` | AIV block and marker intervals | Block number, sub-block number, Core type, and Core ID from the device BlockLog. |
| `Start DescId`, `End DescId`, `Start PC`, `End PC`, `Physical Core Id` | AIV marker intervals | Attributes of the paired markers. Marker IDs and program counters are displayed in hexadecimal. |
| `deviceId`, `communicationMode`, `aggregation`, `intervalCount` | `Compute` and `Communication` on the fusion tracks | Device ID, communication mode, aggregation method, and number of intervals before aggregation. `Overlap` uses `envelopeIntersection` and records the compute and communication envelope durations in `computeEnvelopeUs` and `communicationEnvelopeUs`. |

An optional attribute appears as the string `N/A` when its data is missing, cannot be matched uniquely, or carries a protocol-defined invalid value. The trace preserves valid zeros, such as `0` for `Notify Rank Id`. A zero supplied as a placeholder can still appear as `0` when the protocol provides no validity flag.

The `communicationMode` value is `AIV`, `AICPU`, `CCU`, or `mixed`. For device-level compute and communication intervals, `aggregation` is `envelope`.

## Time base and interpretation

Device counters are calibrated to the host's monotonic clock. `ts` gives the interval start on that time axis, and `dur` gives the interval duration. Both are in microseconds. An interval ends at `ts + dur`. Valid intervals in the same file share this time axis. The report summarizes compute, communication, and overlap durations separately for each device. See [Device Communication Summary](../communication_summary/app_communication_summary.md).

For paths in multi-process reports, see [Result Directory Structure](../../introduction.md#result-directory-structure).

## Example

This excerpt shows the summary group and compute track for device 0, with a compute span of 30 microseconds.

```json
[
  {"ph":"M","name":"process_name","pid":5,"tid":0,"args":{"name":"Computation-Communication-Fusion-Npu0"}},
  {"ph":"M","name":"thread_name","pid":5,"tid":3,"args":{"name":"compute"}},
  {"ph":"X","name":"Compute","pid":5,"tid":3,"ts":100.125,"dur":30,"args":{"deviceId":"0","communicationMode":"AICPU","aggregation":"envelope","intervalCount":"2"}}
]
```

[Back to the performance data index](../reports.md).

# AiCoreOccupancy.json

<a name="task-and-block-occupancy-timeline"></a>

<!-- Documentation maintenance. Cover the trace format, fields, time bases, and interpretation here. Keep collection commands and options in the npu-compute guide. -->

`AiCoreOccupancy.json` records each task's start and end times, along with intervals for its blocks and sub-blocks. For SIMT vector function and Warp intervals, see the [SIMT Warp activity timeline](simt_warp_occupancy.md).

## File structure

The root is a JSON object with Chrome Trace events in `traceEvents`.

| Field         | JSON type | Meaning                                                                                          |
| ------------- | --------- | ------------------------------------------------------------------------------------------------ |
| `timeOrigin`  | string    | Always `"task-local"`. Each Task starts at its own zero.                                         |
| `status`      | string    | Always `"complete"`, indicating that this trace was generated in full.                           |
| `diagnostics` | array     | Array of diagnostic strings. An empty array indicates that the trace has no diagnostic messages. |
| `traceEvents` | array     | Contains interval events and track metadata.                                                     |

## Event fields

| Field  | JSON type | Meaning                                                                                                            |
| ------ | --------- | ------------------------------------------------------------------------------------------------------------------ |
| `ph`   | string    | `"X"` denotes a complete interval. `"M"` denotes metadata for a track group or an individual track.                |
| `name` | string    | Interval name or metadata type. `process_name` and `thread_name` name the track groups and tracks, respectively.   |
| `cat`  | string    | Interval category, either `"task"` or `"block"`.                                                                   |
| `pid`  | integer   | Track group identifier.                                                                                            |
| `tid`  | integer   | Track identifier within the group.                                                                                 |
| `ts`   | number    | Interval start in microseconds, present on `"X"` events.                                                           |
| `dur`  | number    | Interval duration in microseconds, present on `"X"` events.                                                        |
| `args` | object    | Task identifiers, counters, and logical Block details for intervals, or a display name or sort index for metadata. |

The following identifiers appear in `args` for interval events.

| Field                            | JSON type | Meaning                                                                                                                                                                                                                                           |
| -------------------------------- | --------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `launchSequence`, `replayId`     | string    | Kernel invocation sequence and replay ID as decimal strings.                                                                                                                                                                                      |
| `deviceId`, `taskId`, `streamId` | integer   | Device, Task, and stream IDs.                                                                                                                                                                                                                     |
| `coreType`                       | string    | Core type of the logical execution object, either `"AIC"` or `"AIV"`.                                                                                                                                                                             |
| `blockId`, `subBlockId`          | integer   | Logical Block and Sub-block IDs.                                                                                                                                                                                                                  |
| `coreId32`, `coreId128`          | integer   | Core IDs observed in the 32-byte BlockLog and 128-byte PMU records, respectively.                                                                                                                                                                 |
| `physicalCoreVerified`           | boolean   | Always `false`. Interpret the tracks as logical execution objects even when both observed core IDs agree.                                                                                                                                         |
| `identityAssociation`            | string    | `"consistent observed IDs"` indicates that the Task's observed core IDs agree and passed the overlap checks. `"logical block; physical core unverified"` indicates logical Block association due to conflicting IDs or overlapping PMU intervals. |

<a name="tracks-and-identifiers"></a>
<a name="groups-and-tracks"></a>

## Tracks and intervals

Each track group shows execution intervals for one task and its blocks. The pair `(pid, tid)` identifies a track within the file. The first track, `Task window`, shows the full task interval. The AIC and AIV tracks show block and sub-block intervals, sorted within each core type by numeric `blockId` and `subBlockId`. Track names such as `AIC0` and `AIV0` use display indices that start at zero for each core type within the group. Interval names retain the original logical IDs, as in `AIC BLOCK2` and `AIV BLOCK2 SUBBLOCK0`.

<a name="intervals-and-time-base"></a>

## Time base and interpretation

Each device uses data from its first PMU replay. Each combination of Kernel invocation, device, replay, Task, and stream has its own track group, with time zero at that Task's start. Compare `ts` values within a track group. Each track group and the SIMT Warp activity timeline have their own time origin.

| Interval or field                            | Source and meaning                                                                                                                                                                                   |
| -------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Task window`                                | The boundaries come from TaskLog (`0x00/0x01`). See `args.taskStartCounter` and `args.taskEndCounter` for the raw counters.                                                                          |
| Block or Sub-block interval                  | The boundaries come from the matching 128-byte Block PMU record (`0x29`). See `args.blockStartCounter` and `args.blockEndCounter` for the raw counters. `blockCounterSource` is always `"PMU 0x29"`. |
| `blockLogStartCounter`, `blockLogEndCounter` | The original BlockLog (`0x24/0x25`) boundaries, which can differ from the PMU boundaries shown on the timeline.                                                                                      |
| `pmuTotalCycles`                             | The cycle count from the same `0x29` record. The displayed interval's `dur` measures elapsed time from the difference between its system counters.                                                   |

Raw counters and `pmuTotalCycles` are decimal strings. `ts` and `dur` are numbers in microseconds. Let `f` be the device system-counter frequency in `args.systemCounterFrequencyHz`. Then `ts = (interval start - Task start) × 10^6 / f` and `dur = (interval end - interval start) × 10^6 / f`.

When the two records disagree on the observed core ID, or PMU intervals overlap on the same observed core, the trace retains the logical tracks and raw IDs and adds a message to `diagnostics`. A valid trace requires an available system-counter frequency, complete TaskLog and BlockLog boundaries, and uniquely matched `0x29` records. Both sets of Block intervals must lie inside the Task window. If a Task has consistent observed core IDs, overlapping BlockLog intervals on the same observed core invalidate the trace.

## Example

For example, at a system-counter frequency of 100 MHz, Task counters of 1000 and 2000 give `ts = 0` and `dur = 10`. A Block with PMU counters of 1200 and 1500 has `ts = 2` and `dur = 3`. All four values are in microseconds.

This JSON excerpt shows the Task window and the `AIC0` track in the same group. It includes the intervals, track names, and selected event arguments.

```json
{
  "timeOrigin": "task-local",
  "status": "complete",
  "diagnostics": [],
  "traceEvents": [
    {
      "ph": "M",
      "name": "process_name",
      "pid": 1,
      "tid": 0,
      "args": { "name": "launch 0 device 0 replay 1 task 7 stream 3" }
    },
    {
      "ph": "M",
      "name": "thread_name",
      "pid": 1,
      "tid": 0,
      "args": { "name": "Task window" }
    },
    {
      "ph": "X",
      "cat": "task",
      "name": "Task",
      "pid": 1,
      "tid": 0,
      "ts": 0,
      "dur": 10,
      "args": {
        "launchSequence": "0",
        "deviceId": 0,
        "replayId": "1",
        "taskId": 7,
        "streamId": 3,
        "systemCounterFrequencyHz": 100000000,
        "taskStartCounter": "1000",
        "taskEndCounter": "2000"
      }
    },
    {
      "ph": "M",
      "name": "thread_name",
      "pid": 1,
      "tid": 1,
      "args": { "name": "AIC0" }
    },
    {
      "ph": "X",
      "cat": "block",
      "name": "AIC BLOCK2",
      "pid": 1,
      "tid": 1,
      "ts": 2,
      "dur": 3,
      "args": {
        "launchSequence": "0",
        "deviceId": 0,
        "replayId": "1",
        "taskId": 7,
        "streamId": 3,
        "systemCounterFrequencyHz": 100000000,
        "taskStartCounter": "1000",
        "taskEndCounter": "2000",
        "coreType": "AIC",
        "blockId": 2,
        "subBlockId": 0,
        "coreId32": 3,
        "coreId128": 3,
        "physicalCoreVerified": false,
        "blockCounterSource": "PMU 0x29",
        "pmuTotalCycles": "3000",
        "blockStartCounter": "1200",
        "blockEndCounter": "1500",
        "blockLogStartCounter": "1190",
        "blockLogEndCounter": "1510"
      }
    }
  ]
}
```

[Back to the performance data index](npu_compute_performance_data.md).

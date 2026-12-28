# PipeTrace.json

<a name="pipeline-pipeline-timeline"></a>

`PipeTrace.json` records busy intervals and user-defined marks for sampled pipelines. Use the trace to examine pipeline activity and overlap within a replay.

<a name="top-level-fields"></a>

## File structure

The root is a JSON object with Chrome Trace events in `traceEvents`. The array can also contain track-order metadata.

| Field | JSON type | Meaning |
|---|---|---|
| `displayTimeUnit` | string | Viewer display unit, always `"ns"`. |
| `profilingType` | string | Always `op`. |
| `schemaVersion` | integer | Current schema version: 1. |
| `traceEvents` | array | Interval events and track-order metadata. An empty array means no events were exported. |

## Event fields

| Field | JSON type | Meaning |
|---|---|---|
| `ph` | string | Always `"X"`, which denotes a complete interval. |
| `name` | string | Interval name, which is a pipeline name, a user-defined region name, `MarkStamp<regionId>`, or `Region<baseRegionId>`. |
| `pid` | string | Track group identifier. |
| `tid` | string | Track identifier within the group. It is the name of the associated pipeline and matches `name` for ordinary events. |
| `ts` | number | Interval start in microseconds. The value is finite and non-negative. |
| `dur` | number | Interval duration in microseconds. The value is finite and non-negative. |
| `cname` | string | Optional reserved Chrome Trace color name. |
| `args` | object | Named regions contain the numeric `trace_id` and the ELF `pipe_type`, for example `PIPE_M`. |

<a name="pipelines-and-tracks"></a>
<a name="groups-and-tracks"></a>

## Tracks and intervals

Each track in a group shows busy intervals for its corresponding hardware pipeline. For example, the `VECTOR` track shows busy intervals for the Vector pipeline. The pair `(pid, tid)` identifies a track within the file. Busy intervals and user marks use separate tracks.

| Track name | `cname` | Interval meaning |
|---|---|---|
| `SCALAR_PIPE` | startup | Scalar pipeline busy interval. |
| `VECTOR_PIPE` | rail_idle | Vector pipeline busy interval. |
| `CUBE_PIPE` | rail_response | Cube pipeline busy interval. |
| `MTE1_PIPE` | thread_state_iowait | MTE1 transfer pipeline busy interval. |
| `MTE2_PIPE` | thread_state_runnable | MTE2 transfer pipeline busy interval. |
| `MTE3_PIPE` | rail_animation | MTE3 transfer pipeline busy interval. |
| `FIXP_PIPE` | thread_state_unknown | Fixpipe pipeline busy interval. |
| `<PIPE>_MARK` | varies | User-defined TraceID regions and standalone MarkStamp events. |

`MarkStamp<regionId>` spans one Core cycle and uses the track's default color. Paired stamps can produce a `Region<baseRegionId>` interval with a color selected by `baseRegionId % 12`.

For a single source fragment, `pid` is `group<group_id>.<core>`. In a merged trace, it also includes process, result, device, and replay identifiers.

```text
process<process_ordinal>.result<result_sequence>.device<device_id>.replay<replay_id>.group<group_id>.<core>
```

`process_ordinal` is the index of the source process directory in sorted order, and `result_sequence` is the result sequence number. `device_id` and `replay_id` identify the device and replay. `core` is `cubecore`, `veccore0`, or `veccore1`. `group_id` is the hardware sampling group number and ranges from 0 to 5. It cannot be used to infer the logical Block, physical core, or number of cores enabled.

## User-defined TraceID regions

When you run `npu-compute --section Pipeline -- ./app`, the tool reads `.ascend.meta.cannbotdslprofile` from the loaded device ELF. The DSL writes a UTF-8 JSON array of entries with `name`, `pipe_type`, and an integer `trace_id` (0–1023). Identical entries in NUL-separated arrays are deduplicated.

For example, with `{"pipe_type":"PIPE_M","trace_id":3,"name":"load3d_mmad"}`, a sampled START(3) and STOP(3) on the same block and CUBE pipeline produce one `load3d_mmad` interval at the sampled timestamps. Unpaired user marks and ordinary MarkStamp events are visible individually. A missing or malformed table, or a conflicting entry for that key, leaves the numeric interval name, such as `Region3`. The tool uses the collected marks without inserting padding MarkStamp instructions.

## Time base and interpretation

Each replay has an independent time axis starting at its earliest valid sample timestamp. Both `ts` and `dur` are in microseconds. `displayTimeUnit` controls the viewer display unit. An event ends at `ts + dur`. Use `ts` to determine event order within the same replay. Busy intervals on different pipelines can overlap. Use the Kernel’s own timing records for its total duration. The trace includes busy intervals with both endpoints. Current collection limitations can cause some pipeline data to be missing. A missing interval does not by itself prove that the hardware was idle. Check the collection logs when the report is incomplete.

## Example

This Vector pipeline interval on `veccore0` in sample group 0 starts at 2 microseconds and lasts 1.5 microseconds.

```json
{
  "displayTimeUnit": "ns",
  "profilingType": "op",
  "schemaVersion": 1,
  "traceEvents": [
    {"ph":"X","name":"VECTOR","pid":"group0.veccore0","tid":"VECTOR_PIPE","ts":2,"dur":1.5,"cname":"rail_idle"}
  ]
}
```

[Back to the performance data index](../reports.md).

# SimtWarpOccupancy.json

<a name="occupancy-simt-warp-activity-timeline"></a>

<a name="simtwarpoccupancyjson-simt-warp-activity-timeline"></a>

`SimtWarpOccupancy.json` records SIMT vector function (VF) invocation windows and Warp activity intervals. For task and block intervals, see the [task and block occupancy timeline](aicore_occupancy.md).

## File structure

The root is a JSON object with Chrome Trace events in `traceEvents`.

| Field | JSON type | Meaning |
|---|---|---|
| `traceEvents` | array | Contains VF and Warp intervals and track metadata. |
| `alignmentMode` | string | Warp timestamp alignment status. See Time base and interpretation for the possible values. |
| `alignedWarpCount` | integer | Number of aligned Warp events. |
| `unalignedWarpCount` | integer | Number of Warp events on local clocks. |
| `windowSource` | string | VF window data source, always `"NPUBIT_VECTOR_FUNCTION_UTILIZATION"`. |
| `syscntFrequencyMHz` | number | Device system-counter frequency in MHz, or 0 when unavailable. |
| `syscntOrigin` | string | Start of the earliest valid VF window as a decimal string. Present when the source contains a valid window. |

## Event fields

| Field | JSON type | Meaning |
|---|---|---|
| `ph` | string | `"X"` denotes a complete interval. `"M"` denotes metadata for a track group or an individual track. |
| `name` | string | Interval name or metadata type. `process_name` and `thread_name` name the track groups and tracks, respectively. |
| `cat` | string | Interval category, either `"SIMT VF"` or `"SIMT Warp"`. |
| `pid` | integer | Track group identifier. |
| `tid` | integer | Track identifier within the group. |
| `ts` | number | Interval start for `"X"` events. The unit depends on the clock source. |
| `dur` | number | Interval duration for `"X"` events. The unit depends on the clock source. |
| `args` | object | Subcore identifiers, counters, and clock information for intervals, or a display name or sort index for metadata. |

<a name="groups-and-tracks"></a>

## Tracks and intervals

The timeline organizes track groups by core ID (`args.aicore_id`) and subcore ID (`args.subcore_id`). The pair `(pid, tid)` identifies a track within the file. Within a subcore, Warp intervals on the local clock use a separate `pid`.

| Track | Interval meaning |
|---|---|
| `block` | `cat` is `SIMT VF`. Each interval represents one SIMT VF invocation on that subcore. `args.start_syscnt` and `args.end_syscnt` hold the device system-counter boundaries. |
| `warp <ID>` | `cat` is `SIMT Warp`. Each interval represents one Warp activity record. `args.warp_id` identifies the Warp within its track group and event context. The same Warp ID can appear in different invocations. |

<a name="alignment-status"></a>

<a name="time-units-and-comparisons"></a>

## Time base and interpretation

`alignmentMode` identifies the time base used by Warp events.

| `alignmentMode` | Meaning |
|---|---|
| `same_replay_syscnt` | All Warp events align to the report's device system-counter time axis. |
| `partial_same_replay_syscnt` | The report contains both aligned Warps and Warps on local clocks. |
| `per_subcore_clock` | All Warp events use their respective subcore's local clock. |

VF windows and aligned Warp events share `syscntOrigin`, the earliest start of a valid VF window, stored as a decimal string. VF intervals use `syscntFrequencyMHz` to convert system-counter values to microseconds. For each VF invocation, the tool maps the earliest Warp start to the VF start. Other Warps use offsets converted from the difference in their local clock values. An aligned Warp's `args.vf_start_syscnt` identifies its VF start on the system counter.

Unaligned Warps appear in a track group labeled `(local clock)`. Each track group uses the subcore's earliest Warp start clock as its zero. When a core frequency is available, it converts Warp offsets and `dur` to microseconds. `args.clock_frequency_source` is `current` or `rated` when `args.clock_frequency_mhz` holds the current or rated frequency, respectively. When the core frequency is unavailable, `clock_frequency_source` is `unavailable_raw_ticks`, and `ts` and `dur` are in local clock ticks. Every Warp event retains the raw `start_time_raw`, `end_time_raw`, and `duration_raw` values.

Within one report, compare aligned events by their `ts` values on the shared time axis. Interpret each `(local clock)` track group on its own axis. `AiCoreOccupancy.json` starts each Task at its own zero, so `ts` in the two files uses different origins.

## Example

For example, with `syscntOrigin = 1000` and a system-counter frequency of 100 MHz, a VF that starts at counter 1300 has `ts = 3` microseconds. A Warp that starts 200 local ticks after that VF's earliest recorded Warp and lasts 500 ticks has `ts = 3.2` microseconds and `dur = 0.5` microseconds at a core frequency of 1000 MHz.

This JSON excerpt shows one VF window and its two aligned Warps. An earlier VF window supplies `syscntOrigin`.

```json
{
  "alignmentMode": "same_replay_syscnt",
  "windowSource": "NPUBIT_VECTOR_FUNCTION_UTILIZATION",
  "syscntFrequencyMHz": 100,
  "alignedWarpCount": 2,
  "unalignedWarpCount": 0,
  "syscntOrigin": "1000",
  "traceEvents": [
    {"ph":"M","name":"process_name","pid":1,"tid":0,"args":{"name":"aiv0"}},
    {"ph":"M","name":"thread_name","pid":1,"tid":-1,"args":{"name":"block"}},
    {
      "ph":"X","cat":"SIMT VF","name":"block","pid":1,"tid":-1,"ts":3,"dur":1,
      "args":{"start_syscnt":"1300","end_syscnt":"1400","vf_instr_address":4096,"aicore_id":0,"subcore_id":0}
    },
    {"ph":"M","name":"thread_name","pid":1,"tid":0,"args":{"name":"warp 0"}},
    {
      "ph":"X","cat":"SIMT Warp","name":"warp 0","pid":1,"tid":0,"ts":3,"dur":0.4,
      "args":{
        "function_name":"example_vf","warp_id":0,"aicore_id":0,"subcore_id":0,"vf_instr_address":4096,
        "start_time_raw":10000,"end_time_raw":10400,"duration_raw":400,
        "clock_frequency_mhz":1000,"clock_frequency_source":"current","vf_start_syscnt":"1300"
      }
    },
    {"ph":"M","name":"thread_name","pid":1,"tid":1,"args":{"name":"warp 1"}},
    {
      "ph":"X","cat":"SIMT Warp","name":"warp 1","pid":1,"tid":1,"ts":3.2,"dur":0.5,
      "args":{
        "function_name":"example_vf","warp_id":1,"aicore_id":0,"subcore_id":0,"vf_instr_address":4096,
        "start_time_raw":10200,"end_time_raw":10700,"duration_raw":500,
        "clock_frequency_mhz":1000,"clock_frequency_source":"current","vf_start_syscnt":"1300"
      }
    }
  ]
}
```

[Back to the performance data index](npu_compute_performance_data.md).

# npu-check

## Overview

npu-check is a runtime correctness checking tool for Ascend NPUs. It helps users check operator correctness during development. Run an application with npu-check to view error types, locations, and check results.

This guide is intended for Ascend C operator developers. It covers environment setup, command-line usage, checking features, report reading, and usage examples.

When using this tool through an Agent, refer to the [tool-npu-check Skill](../../skills/tool-npu-check/SKILL.md) for applicability checks, checker selection, controlled execution, report interpretation, and operator retesting.

### Checking Features

| Feature | Purpose | Issues Checked |
| --- | --- | --- |
| `memcheck` | Checks out-of-bounds access issues | Out-of-bounds accesses in an operator, such as accessing unallocated GM or an address beyond the buffer size in the AI Core |
| `synccheck` | Checks whether device synchronization operations are correctly paired | Repeated event notifications, waits for events that have not been notified, notifications without corresponding waits, and mismatched notification/wait pairs |
| `initcheck` | Checks whether persistent registers and memory are initialized before use | Data-transfer or compute instructions using persistent registers before they are set, or reads from uninitialized memory |
| `racecheck` | Checks conflicting memory accesses that lack required synchronization | Read-after-write, write-after-read, and write-after-write races and atomic write semantic conflicts |

The four features can be used separately or enabled together for the same application run.

### Usage Scenarios

Typical uses of npu-check include:

- Checking normal inputs, boundary inputs, and tail-block handling after developing an operator.
- Checking memory accesses after changing tiling, copy lengths, or strides.
- Checking synchronization after modifying inter-pipeline synchronization logic.
- Investigating intermittent incorrect results or device execution errors.

Correct numerical results do not necessarily mean the code is correct. For example, a program may read beyond an allocation while still producing correct output because the extra data does not contribute to the final computation.

## Environment Preparation

Follow the [Quick Start](00_quick_start.md) to prepare the environment. Before using npu-check, install a CANN package compatible with the target NPU and driver, then run the following command to set the environment variables:

```bash
source ${INSTALL_DIR}/set_env.sh
```

> Replace `${INSTALL_DIR}` with the path where the CANN package is installed. When the package is installed as the root user, the default path is `/usr/local/Ascend/cann`.

### Source Location Information

To locate source files and line numbers directly from a report, preserve line information when compiling the operator.

## Command Format

```text
npu-check [--tool <checktype>]... [-k NAME] [-s N] [-c M] [--log-file <filepath>] [--deadlock-timeout <seconds>] [--] <application> [args...]
```

`<application>` is required (except when viewing help only) and specifies the executable to check. `[args...]` is optional and specifies the command-line arguments passed to that executable.

### Options

| Option | Required/Optional | Input | Default Behavior | Description |
| --- | --- | --- | --- | --- |
| `--tool <checktype>` | Optional | `memcheck`, `synccheck`, `initcheck`, `racecheck` | Enables `memcheck` when omitted | Can be specified multiple times to enable multiple tools; repeating the same tool does not repeat the check |
| `--log-file <filepath>` | Optional | A file path | Displays the report in the terminal | Saves diagnostic information |
| `--deadlock-timeout <seconds>` | Optional | Positive integer seconds | Uses the Runtime default operator timeout policy | Sets the operator execution timeout |
| `-k`, `--kernel-name` | Optional | `name[,name...]` or `regex:expression` | Any name | Match any listed device ELF entry symbol exactly, or search the full Runtime registration name with an ECMAScript regex; case-sensitive. |
| `-s`, `--launch-skip` | Optional | Nonnegative decimal integer | 0 | Do not run npu-check on the first N launches. |
| `-c`, `--launch-count` | Optional | Positive decimal integer | Unlimited | Run npu-check only on the next M consecutive launches after the skipped positions. |
| `-h`, `--help` | Optional | None | Does not display help | Displays command help |
| `--` | Optional | None | Optional | Separates tool options from application arguments |

`-s` and `-c` may each be specified more than once. For each option, including its short and long aliases, the last occurrence overrides earlier values. The values are not combined into multiple check windows. For example, `-s 2 --launch-skip 4 -c 3 --launch-count 5` takes effect as `-s 4 -c 5`. Every occurrence must still have a valid value. Any `-s` or `-c` after `--` belongs to the application and is passed through unchanged.

## Usage Examples

Run a specific type of check, replacing `<checktype>` with `memcheck`, `synccheck`, `initcheck`, or `racecheck`:

```text
npu-check --tool <checktype> ./my_app
```

When no feature is specified, memory access checking (`memcheck`) is enabled by default:

```bash
npu-check ./my_app
```

Enable all checks:

```bash
npu-check --tool memcheck --tool synccheck --tool initcheck --tool racecheck ./my_app
```

### Filtering Kernel Launches

`-k` filters by entry name, and `-s`/`-c` limit a consecutive launch position range. Filtering applies to a single stream only; launches count from 1, and the detection range is evaluated before entry matching. Nonmatching launches still occupy positions. Every kernel still executes, and npu-check runs only on launches that satisfy the filters. All checkers share the selection. The commands below apply npu-check to entry `add` on launches 3 through 5, multiple full symbols, and Runtime registration names starting with `add`, respectively:

```bash
npu-check -k add -s 2 -c 3 -- ./my_app
npu-check -k add,mul,sub -- ./my_app
npu-check -k 'regex:^add' -- ./my_app
```

When `-k`, `-s`, and `-c` are specified together, they form an intersection. The tool first uses `-s` and `-c` to determine the detection range, then applies `-k` to match the entry name within that range. `-s N` leaves the first N launches unchecked by npu-check, and `-c M` applies npu-check to at most the next M launches, so the detection range is launches `N+1` through `N+M`; without `-c`, npu-check applies from launch `N+1` through the end of the application. Every launch still executes. `-c` counts launch positions, not successful name matches. A nonmatching launch still occupies a position and executes without npu-check. For example, if six launches have names `mul`, `sub`, `add`, `mul`, `add`, and `add` in that order, `-k add -s 2 -c 3` applies npu-check only to launches 3 and 5. Launch 4 is inside the detection range but has a different name, so it executes without npu-check. Launches 1 and 2 are skipped, and launch 6 is outside the detection range, so they also execute without npu-check.

`-k` separates full symbols with commas (no spaces or empty names) or uses `regex:` for a case-sensitive ECMAScript search of the full Runtime registration name (commas do not separate names); single quotes only protect shell characters, so `-k 'add'` and `-k add` both match exactly. If only `add` matches within the window, the final report warns once each for `mul` and `sub`; duplicate names warn once, and no additional aggregate warning is added when the whole list misses. A single name, regex, or window-only filter still warns once on zero matches. Warnings do not change the exit code.

#### Finding Kernel Names in an ELF File

For an exact match, `-k` takes the original entry symbol from the device ELF, not the source function name; replace `device.o` with the device ELF loaded by the application, not the host executable. List defined global functions, then check the kernel metadata sections:

```bash
readelf -Ws device.o | awk '$4 == "FUNC" && $5 == "GLOBAL" && $7 != "UND" {print $8}'
readelf -SW device.o | grep -F '.ascend.meta.'
```

If the first output lists `_Z3addPi_mix_aic` and the second contains `.ascend.meta._Z3addPi_mix_aic`, the entry name is `_Z3addPi_mix_aic`; helper functions without a metadata section are not kernel entries. For a mangled C++ name starting with `_Z`, use `c++filt` to view the signature; if the compiler appended `_mix_aic` or `_mix_aiv`, strip that suffix before demangling. The command below preserves the original name in the variable and also works for symbols without either suffix:

```bash
kernel='_Z3addPi_mix_aic'
printf '%s\n' "$kernel" | sed -E 's/_mix_(aic|aiv)$//' | c++filt
```

The output `add(int*)` identifies the `add` function in source. **Use the demangled name only to identify the operator**; pass the full original symbol to `-k`, not `add(int*)` or `_Z3addPi`:

```bash
npu-check --tool memcheck -k "$kernel" -- ./my_app
```

This applies npu-check only to the AIC side; for the AIV side, use the corresponding `_Z3addPi_mix_aiv` symbol from the ELF. Both sides still execute in one MIX launch. To apply npu-check to the entire MIX launch, match the full Runtime registration name, e.g. use `-k 'regex:^matmul$'` when the registered name is `matmul`. Selecting one MIX member requires memcheck alone; the only supported out-of-line helpers are local `.vector.thread` functions whose ELF relocations identify a single AIV entry as their direct caller, while shared helpers and helpers with unknown ownership or other types remain unsupported. If the entry cannot be resolved, isolation cannot be verified, or a checker requires both sides, the original launch runs and the tool reports an error and marks analysis incomplete; widen or remove filters when investigating cross-kernel issues.

### Specifying the Report Location

Save to a specified file:

```bash
mkdir -p reports
npu-check --tool memcheck --log-file reports/memcheck.log ./my_app
```

When `--log-file` is specified, the report is written to the file and is not also displayed in the terminal. The application's console output is not affected.

### Setting the operator execution timeout

Specify the timeout in seconds:

```bash
npu-check --deadlock-timeout 5 ./my_app
```

This command sets the operator execution timeout to 5 seconds to help investigate operators that appear to hang. If an operator times out, Runtime returns an error that the application handles through its existing error handling flow.

## Constraints

- Device checking currently covers Ascend 950PR&950DT series products.
- A single invocation of a single operator through either `<<<>>>` or ACLNN is currently supported.
- `memcheck` checks out-of-bounds GM accesses from supported instructions and accesses beyond buffer boundaries in UB, L1, L0A, L0B, and L0C.
- `synccheck` checks intra-core and inter-core synchronization pairing issues and repeated synchronization setting issues.
- `initcheck` checks initialization of persistent registers required by data-transfer and compute instructions, as well as initialization of GM, UB, L1, L0A, L0B, and L0C memory.
- `racecheck` checks conflicting accesses to GM, UB, L1, L0A, L0B, and L0C.
- `racecheck` supports ADD/MIN/MAX/EXCH/CAS atomic write checking. Writes using the same atomic mode are not considered race conflicts; writes using different atomic modes report an atomic write semantic conflict when their address ranges overlap and required synchronization is missing. Atomic writes are also checked for conflicts with ordinary reads and writes.
- Writes with atomic mode disabled are checked as ordinary writes. Unsupported or unrecognized atomic configurations make race analysis incomplete.
- `racecheck` can report multiple races within a single launch and continues checking other memory ranges after finding the first race. Only the first confirmed race for a given memory range is reported; subsequent races in that range are not reported again.
- The target program must be able to run independently without `npu-check`.
- The target program must be an executable file.
- Multi-process execution is supported; multi-threaded execution is not supported.
- `racecheck` detects races between UB reads and writes in `simd vf` and memory accesses from other pipelines.
- `initcheck`, `racecheck`, and `memcheck` do not support `Scatter` or `Gather` (including `GatherB`) in SIMD VFs.
- Neither `initcheck` nor `racecheck` currently analyzes SIMT memory accesses or data dependencies between SIMT and SIMD. Results from mixed SIMD and SIMT scenarios do not constitute a complete check of the operator.
- UB partition boundary checking in `memcheck` supports only the default 8 KiB reserved space. Configurations that disable part or all of this space using `--cce-disable-asc-reserved-ubuf` or `--cce-disable-vf-stack-reserved-ubuf` are not supported. In these configurations, the UB layout may be unavailable or differ from the actual layout, so UB partition boundary checking results cannot be guaranteed to be correct; an error count of zero does not mean the check passed.
- Each SIMT VF UB write must stay within one static, dynamic (including alignment padding), reserved, or Data Cache region. Writes crossing regions, falling in unallocated space, or exceeding physical UB are reported as invalid. Unavailable layouts or lost trace records make analysis incomplete.
- The built-in collector does not yet capture SIMT VF STS, UB atomic, or reduction writes, so the current CLI alone cannot check these instructions. The collector must independently establish the UB address space for generic ST records.
- Operators that use non-`inline` child functions are not supported.
- To check an operator with `npu-check`, its device-side binary must retain the local symbols required for instrumentation. Operators that lack these symbols cannot be checked, for example if `ld.lld -x` (`--discard-all`) removes them during linking.
- For `initcheck` memory initialization issues that are also race conditions, such as read-after-write cases, the tool only guarantees no false positives. Existing race conditions are reported as expected.
- Synchronization pairing checks in `synccheck`, as well as diagnostics that depend on synchronization relationships, such as `initcheck` and `racecheck`, support hardware synchronization only. If synchronization is implemented through software logic, the related diagnostic results are unreliable. The following hardware synchronization APIs are supported on Ascend 950PR&950DT series products.

  | Synchronization Scope | Ascend C Basic APIs | Corresponding C APIs |
  | --- | --- | --- |
  | Intra-core pipeline events | `SetFlag/WaitFlag`, `TQueSync::SetFlag/WaitFlag` | `asc_sync_notify/asc_sync_wait` |
  | Intra-core pipeline locks | `Mutex::Lock/Unlock` | `asc_lock/asc_unlock` |
  | Inter-core mode 0: all AICs or all AIVs | `CrossCoreSetFlag<0, pipe>/CrossCoreWaitFlag<0, pipe>` | `asc_sync_inter_arrive/asc_sync_inter_wait` |
  | Inter-core mode 1: all AIVs in one group | `CrossCoreSetFlag<1, pipe>/CrossCoreWaitFlag<1, pipe>` | `asc_sync_subblock_arrive/asc_sync_subblock_wait` |
  | Inter-core mode 2: AIC and all AIVs in one group | `CrossCoreSetFlag<2, pipe>/CrossCoreWaitFlag<2, pipe>` | `asc_sync_block_arrive/asc_sync_block_wait` |
  | Inter-core mode 4: AIC and one AIV in one group | `CrossCoreSetFlag<4, pipe>/CrossCoreWaitFlag<4, pipe>` | `asc_sync_intra_arrive/asc_sync_intra_wait` |
  | Hardware synchronization across all cores | `SyncAll<isAIVOnly>()` and `SyncAll<isAIVOnly, config>()` without workspace arguments | None |

  If diagnostics indicate mismatched synchronization operations, initialization issues, or race conditions within a high-level API, the diagnostic results reported for this run are unreliable.

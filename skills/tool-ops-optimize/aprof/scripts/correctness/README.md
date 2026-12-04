# Native correctness and retained reference outputs

This module packages CANN-Bench's original golden functions and comparator at
commit `087cdbf01fdfeefaead6f78c6c09bf3a1b757b36`. It executes those functions;
it does not reproduce their formulas or replace their numerical thresholds.

The fixed policy is `fp64_cpu` for the golden input conversion and a second
`native_cpu` invocation of the same golden for the comparator's same-precision
reference. The original function's internal casts remain intact. In particular,
SwiGlu explicitly calculates its intermediate values in FP32 even when invoked
with FP64 inputs; the wrapper does not upgrade that computation or change the
policy after seeing a candidate result. No special custom threshold is supplied.

```bash
python native.py prepare --operator maximum --output /absolute/task/cache
python native.py build --source /absolute/source --output /absolute/task/build
python native.py verify --source /absolute/source --build /absolute/task/build \
  --prepared /absolute/task/cache --output /absolute/task/correctness \
  --device 0 --device-lock /tmp/aprof-device-locks/device-0.lock
python native.py replay /absolute/task/correctness/receipts/case_2.json
```

`prepare --case-ids case_2,tiny_float32` prepares an explicitly smaller case set;
the default is the complete declared scope. `--task` accepts an explicit task
manifest; without it, the packaged manifest is used, so an isolated skill snapshot
can prepare its own fixture cases. `verify --case-ids` is a diagnostic subset;
its result must not be called full-scope correctness.

`prepare` creates `prepared.json` with operator, task identity and case descriptors.
It does not allocate input tensors. The first verification of a case writes its
input files, computes the original golden/native references serially on CPU, and
records their hashes. Later rounds verify and reuse those references. A different
input, torch version, dtype, attribute, oracle package or policy invalidates reuse.
Interrupted partial cache directories are retained and must be diagnosed or a
new cache location selected; they are never silently accepted as complete.

Cases carrying `official_case_id` use the unchanged, packaged CANN-Bench
`data_generator.py` from the same commit. The wrapper passes the original shapes,
dtypes and per-input ranges plus the declared case seed to its whole-case entry
point. One PyTorch generator supplies all inputs in their original order. NaN and
infinity endpoints are represented as JSON strings. The original generator makes
a finite/NaN mixture for `[nan, nan]`, and a finite interior with infinity regions
for `[-inf, inf]`; these are not the extension tests' pure-NaN/all-infinity inputs.
The implementation's float64 random sampling, casts and special-value masks are
preserved. Large official cases are generated serially as whole cases, because
chunking or reseeding individual inputs changes their random stream.

Unmarked tiny, tail and numerical-boundary extensions retain their separate
NumPy generator. An optional `input_distributions` list overrides their global
`distribution` per input. For official cases, `input_generator=cannbench_original`
and `value_ranges` determine generation instead. Case metadata and oracle receipts
record the original generator/dtype-mapper hashes, upstream commit and PyTorch
version; cache reuse checks this identity as well as ranges, modes and seeds.
Earlier caches made with the extension generator cannot be reused as official
input evidence. The original golden functions, comparator and policy are unchanged.

`build` retains CMake stdout/stderr and writes `build-manifest.json` with the
binary path/hash and source file identities. `verify` executes the actual native
binary, retains output bytes, and invokes the independent oracle. It writes:

- `outputs/<case>.bin`: the actual NPU output, never a substituted golden.
- `receipts/<case>.json`: original oracle verdict, policy, dependencies, inputs,
  actual output, environment, and the native execution producer.
- `results.json`: overall status and every selected case's result, including
  execution/oracle failures.
- `paired-cases.json`: supported adapter arguments, input paths, same-role
  `expected-a`/`expected-b`, and the passed oracle receipt for every passed case.

The paired-plan caller combines two records with the same case/input identity:
take A's actual output as `expected-a`, B's actual output as `expected-b`, and
retain both oracle receipts. A and B need not have identical numerical bytes;
each must pass the same fixed numerical contract. The paired runner subsequently
checks each loaded role module against its own retained output bytes.

`replay` rechecks dependency and input/output hashes, then recomputes the original
golden/native functions and reruns the comparator. It does not trust a stored
`status=passed` label. Receipts reference the frozen skill snapshot and the task's
actual files; archive those dependencies together. CPU-only test fixtures are
explicitly marked `producer.kind=cpu_test_fixture` and are not NPU evidence.

All device operations use the supplied shared lock. The lock is advisory and
cannot exclude unrelated processes that ignore it. No default branch switches
oracle or loosens thresholds after a candidate fails.

## Explicit original Maximum task

An original Maximum task can bind `original_scripts` to the unchanged
`cases.py`, `gen_data.py` and `verify_result.py`, with each file's absolute path
and SHA-256. `original_maximum.py` executes that generator and comparator,
including their native dtype precision, broadcasting and integer cases.
`measurement/paired_task/original_maximum_contract.json` pins these scripts and
the adapter. This is a separate, declared contract; A/B admission rejects mixed
oracle policies. Tasks without these bindings retain the CANN-Bench path above.

The full original task roster is required by `host_controller.py`; task, script,
input, output and producer identities remain bound to correctness and paired
measurement receipts. Generated files and oracle execution logs stay under the
explicit prepared directory. There is no experiment-specific path, global oracle
override or alternate storage location.

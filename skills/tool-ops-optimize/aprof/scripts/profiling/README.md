# Independent mechanism observations

`capture.py` invokes the installed `msprof op` on a prepared, source-bound native
operator. It uses `--aic-metrics=Default`, one target kernel launch per capture,
the declared profiler replay warmup count, and the same advisory device lock as
correctness/paired measurement. This initial adapter supports the three
single-kernel elementwise projects only. Adding another launch requires extending
and testing the complete-call capture contract first.

```bash
python capture.py --binary /absolute/build/cmake/maximum --source /absolute/source \
  --prepared /absolute/task/cache --case-id case_2 --operator maximum \
  --output /absolute/task/profile --device 0 \
  --device-lock /tmp/aprof-device-locks/device-0.lock --captures 1 --warmup 5
python parse_msprof.py --input /absolute/task/profile/capture-000/raw \
  --kernel maximum_kernel --output /absolute/parsed.json
```

Each capture retains stdout/stderr, raw profiler output, source/binary/tool
identity and an oracle check of the profiled output. Parsed observations retain
kernel/collection, block/sub-block, exact file/hash/row/field, original text, unit,
and numeric value when available. A timestamped filename is accepted. Ambiguous
kernel collections, duplicate headers and malformed rows are rejected.

The known 910C/CANN 9 report families are OpBasicInfo, PipeUtilization, Memory,
MemoryUB, MemoryL0, ArithmeticUtilization, ResourceConflictRatio and L2Cache.
Missing/NA values remain unknown. Explicit `(%)` fields remain percentages even
below one. A zero counter is a valid observation. No thresholds are translated
into automatic bottleneck labels.

Scalar/vector/MTE activity and stall counters can constrain a mechanism
hypothesis. Per-core traffic and durations can support mapping/balance checks.
They do not by themselves establish a bottleneck, full hardware saturation,
causality, or actual pipeline overlap. Default CSVs do not provide a complete
event timeline. Tiling, buffer capacities and logical byte requirements also
need source and environment evidence. Distinct metric tables/internal replay
and core rows are not independent experimental repetitions.

One capture is an exploratory observation. Repeated captures remain separately
identified; this module does not invent a confidence threshold. Their duration
fields never replace the independent paired performance result. The output
explicitly carries `performance_gate=false`; only paired measurement can support
the declared optimization-benefit decision.

The shared benefit rule lives in `../measurement/paired_task/`: version
`paired_process_log_median_v1`, `exp(median(process paired log(A/B)))`, with
strict `> 1.01` / `< 1/1.01` gain/loss thresholds. Use policy `paired_task_5plus5_case_windows_v1`: five fresh processes, at most
one five-process append for noisy cases, and a frozen per-case window. A median
gain with unresolved quality warnings is not accepted. Read the [paired protocol](../measurement/paired_task/README.md)
for window selection, I-cache/order diagnosis and stopping rules; this profiler does not compute a second verdict.
The retained mean intervals are diagnostics, not median confidence intervals
or evidence of statistical significance. Raw captures, CSV and logs stay in
`/dev/shm`; only derived summaries and source/receipt identities persist.

For I-cache instability, inspect existing Task positions/order first. Add targeted
same-code/PMU captures only when they can distinguish mechanisms; PMU captures
are not mandatory in each paired run. More processes do not repair systematic
within-process bias, and 50+50 is not a guaranteed fallback.

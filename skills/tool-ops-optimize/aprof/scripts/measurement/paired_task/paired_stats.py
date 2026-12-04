# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Replay complete Task pairs and summarize fresh-process log effects.

The median of process log effects decides benefit; no calls are discarded.
Diagnostic mean intervals use processes, never individual Task repetitions.
"""

import csv
from decimal import Decimal, InvalidOperation
import hashlib
import math
from pathlib import Path
import statistics as st

PROTOCOL = "paired_complete_task_replicas_v2"
PROCESS_PROTOCOL = "paired_complete_task_replicas_v3"
DECISION_METHOD = "paired_process_log_median_v1"
MEASUREMENT_POLICY = "paired_task_5plus5_case_windows_v1"
WINDOWS = {"2+5": (2, 5), "25+25": (25, 25), "50+25": (50, 25), "50+50": (50, 50)}
MAX_PROFILE_TASKS = 64000  # Leave room below the device's 65534-task identity cycle.
# Two-sided 95% Student-t quantiles; supported predeclared process counts.
T95 = {
    2: 4.3026527297,
    3: 3.1824463053,
    4: 2.7764451052,
    5: 2.5705818356,
    7: 2.3646242510,
    9: 2.2621571629,
    11: 2.2009851601,
    19: 2.0930240544,
    29: 2.0452296421,
}
# At most two predeclared looks, at 5 and 10 processes: Bonferroni alpha=.025
# per look, for diagnostic mean intervals only. This is not an error-rate
# guarantee for median decisions, optional stopping, or selection across cases.
T975 = {4: 3.4954059325, 9: 2.6850108468}


def require(value, message):
    if not value:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def task_budget(case, configuration):
    """Conservative complete-call Task count, including eviction and prechecks."""
    kernels = case.get("kernel_counts")
    require(
        isinstance(kernels, list)
        and len(kernels) == 2
        and all(type(n) is int and n > 0 for n in kernels),
        "missing frozen per-role kernel counts",
    )
    c = configuration
    calls = (
        2 * c["replicas"]
        + c["warmup_calls"]
        + 4
        * (c["comparison_quartets"] + 2 * c["control_quartets"])
        * (c["settle_calls"] + c["calls_per_block"])
    )
    return calls * (1 + max(kernels))


def read_tasks(path):
    with Path(path).open(newline="") as stream:
        reader = csv.DictReader(stream)
        require(
            reader.fieldnames and len(reader.fieldnames) == len(set(reader.fieldnames)),
            "invalid CSV header",
        )
        require(
            {
                "Op Name",
                "Task Duration(us)",
                "Task Start Time(us)",
                "Stream ID",
                "Task ID",
            }
            <= set(reader.fieldnames),
            "missing Task columns",
        )
        raw = list(reader)
    rows = []
    for row in raw:
        require(
            None not in row and all(v is not None for v in row.values()),
            "malformed CSV row",
        )
        name = row["Op Name"].strip()
        stream = row["Stream ID"].strip()
        task = row["Task ID"].strip()
        try:
            duration = Decimal(row["Task Duration(us)"])
            started = Decimal(row["Task Start Time(us)"].strip())
        except InvalidOperation as exc:
            raise ValueError("invalid Task number") from exc
        require(
            name
            and stream
            and task
            and duration.is_finite()
            and duration > 0
            and started.is_finite(),
            "invalid Task identity/duration",
        )
        rows.append((name, duration, started, stream, task))
    require(rows and len({r[3] for r in rows}) == 1, "missing/mixed stream")
    require(len({(r[3], r[4]) for r in rows}) == len(rows), "duplicate Task identity")
    require(all(a[2] < b[2] for a, b in zip(rows, rows[1:])), "unordered Task starts")
    return rows


def parse_rows(rows, record, expected, start=0):
    require(record["protocol"] in (PROTOCOL, PROCESS_PROTOCOL), "wrong protocol")
    for k in ["calls_per_block", "settle_calls", "replicas"]:
        require(record[k] == expected[k], f"native plan changed {k}")
    require(
        len(record["startup_implementations"]) == expected["warmup_calls"],
        "startup count changed",
    )
    replicas = expected["replicas"]
    require(
        record["startup_implementations"]
        == [i % 2 for i in range(expected["warmup_calls"])],
        "startup implementation order changed",
    )
    require(
        record["startup_replicas"]
        == [(i // 2) % replicas for i in range(expected["warmup_calls"])],
        "startup copy order changed",
    )
    require(
        record["input_unchanged"] is True and record["output_checks_passed"] is True,
        "correctness failed",
    )
    require(record["eviction_bytes"] > record["l2_bytes"] > 0, "invalid L2 preparation")
    cursor = start

    def call(implementation):
        nonlocal cursor
        require(
            type(implementation) is int and implementation in (0, 1),
            "invalid implementation",
        )
        names = ["CannBenchCacheClean"] + record["kernel_names"][implementation]
        group = rows[cursor : cursor + len(names)]
        require(
            [r[0] for r in group] == names,
            "missing/extra/reordered complete-call kernel",
        )
        cursor += len(names)
        return {
            "total_us": float(sum((r[1] for r in group[1:]), Decimal(0))),
            "kernel_us": [float(r[1]) for r in group[1:]],
            "task_ids": [r[4] for r in group[1:]],
            "eviction_us": float(group[0][1]),
        }

    prechecks = record.get("precheck_implementations", [])
    require(
        prechecks
        == (
            [0] * replicas + [1] * replicas
            if record["protocol"] == PROCESS_PROTOCOL
            else []
        ),
        "precheck roster changed",
    )
    verified = [call(i) for i in prechecks]
    startup = [call(i) for i in record["startup_implementations"]]
    blocks = []
    for b in record["blocks"]:
        phase = b["phase"]
        require(type(phase) is int and phase in (0, 1, 2), "invalid phase")
        require(
            type(b["replica"]) is int and 0 <= b["replica"] < replicas,
            "invalid code copy",
        )
        require(b["role"] in (0, 1), "invalid logical role")
        require(
            b["implementation"]
            == (0 if phase == 0 else (1 if phase == 2 else b["role"])),
            "control implementation changed",
        )
        settle = [call(b["implementation"]) for _ in range(record["settle_calls"])]
        values = [call(b["implementation"]) for _ in range(record["calls_per_block"])]
        durations = [x["total_us"] for x in values]
        blocks.append(
            {
                **b,
                "settle": settle,
                "calls": values,
                "median_us": st.median(durations),
                "raw_cv": st.stdev(durations) / st.mean(durations),
            }
        )
    quartets = []
    pos = 0
    for phase in (0, 1, 2):
        n = (
            expected["comparison_quartets"]
            if phase == 1
            else expected["control_quartets"]
        )
        directions = []
        copy_directions = []
        for q in range(n):
            four = blocks[pos : pos + 4]
            pos += 4
            require(
                len(four) == 4
                and all(
                    b["phase"] == phase and b["quartet"] == q and b["position"] == i
                    for i, b in enumerate(four)
                ),
                "invalid block roster/order",
            )
            roles = [b["role"] for b in four]
            require(roles in ([0, 1, 1, 0], [1, 0, 0, 1]), "not ABBA/BAAB")
            directions.append(roles[0])
            copies = {r: {b["replica"] for b in four if b["role"] == r} for r in (0, 1)}
            require(
                all(len(v) == 1 for v in copies.values()),
                "copy changed inside quartet role",
            )
            c0 = next(iter(copies[0]))
            c1 = next(iter(copies[1]))
            require(
                c1 == (c0 if phase == 1 else (c0 + 1) % replicas),
                "unbalanced copy comparison",
            )
            copy_directions.append((c0, roles[0]))
            a = [b["median_us"] for b in four if b["role"] == 0]
            b = [b["median_us"] for b in four if b["role"] == 1]
            value = st.mean(math.log(x) for x in a) - st.mean(math.log(x) for x in b)
            quartets.append(
                {
                    "phase": phase,
                    "quartet": q,
                    "outer_role": roles[0],
                    "replica": c0,
                    "log_ratio": value,
                    "A_us": a,
                    "B_us": b,
                }
            )
        require(directions.count(0) == directions.count(1), "unbalanced role order")
        require(
            all(
                copy_directions.count((c, d)) == n // (2 * replicas)
                for c in range(replicas)
                for d in (0, 1)
            ),
            "unbalanced code copy/order",
        )
    require(pos == len(blocks), "unexpected blocks")
    return {
        "all_tasks": cursor - start,
        "prechecks": verified,
        "startup": startup,
        "blocks": blocks,
        "quartets": quartets,
    }, cursor


def parse_batch(path, records, expected):
    rows = read_tasks(path)
    cursor = 0
    results = []
    sha = digest(path)
    for record in records:
        result, cursor = parse_rows(rows, record, expected, cursor)
        result.update(task_csv=str(Path(path).resolve()), task_csv_sha256=sha)
        results.append(result)
    require(cursor == len(rows), "unaccounted Tasks")
    return results


def parse_tasks(path, record, expected):
    return parse_batch(path, [record], expected)[0]


def summarize_process(parsed, swap):
    require(type(swap) is int and swap in (0, 1), "invalid swap")
    phases = {p: [q for q in parsed["quartets"] if q["phase"] == p] for p in (0, 1, 2)}
    sign = 1 if not swap else -1
    effects = {
        p: st.mean(q["log_ratio"] for q in phases[p]) if phases[p] else None
        for p in phases
    }
    groups = {
        outer: [
            sign * q["log_ratio"]
            for q in phases[1]
            if (q["outer_role"] ^ swap) == outer
        ]
        for outer in (0, 1)
    }
    return {
        "aa_log_ratio": effects[0],
        "ab_log_ratio": sign * effects[1],
        "bb_log_ratio": effects[2],
        "copy_log_ratios": [
            st.mean(sign * q["log_ratio"] for q in phases[1] if q["replica"] == c)
            for c in sorted({q["replica"] for q in phases[1]})
        ],
        "order_contrast": st.mean(groups[0]) - st.mean(groups[1]),
        "A_us": st.median(
            b["median_us"]
            for b in parsed["blocks"]
            if b["phase"] == 1 and (b["role"] ^ swap) == 0
        ),
        "B_us": st.median(
            b["median_us"]
            for b in parsed["blocks"]
            if b["phase"] == 1 and (b["role"] ^ swap) == 1
        ),
        "A_geomean_us": math.exp(
            st.mean(
                math.log(b["median_us"])
                for b in parsed["blocks"]
                if b["phase"] == 1 and (b["role"] ^ swap) == 0
            )
        ),
        "B_geomean_us": math.exp(
            st.mean(
                math.log(b["median_us"])
                for b in parsed["blocks"]
                if b["phase"] == 1 and (b["role"] ^ swap) == 1
            )
        ),
        "swap": swap,
    }


def interval(values, confidence=0.95):
    table = T95 if confidence == 0.95 else T975 if confidence == 0.975 else {}
    require(
        len(values) - 1 in table, "unsupported predeclared process count/confidence"
    )
    require(all(math.isfinite(x) for x in values), "nonfinite process effect")
    center = st.mean(values)
    half = table[len(values) - 1] * st.stdev(values) / math.sqrt(len(values))
    return {
        "mean": center,
        "low": center - half,
        "high": center + half,
        "n_processes": len(values),
    }


LIGHTWEIGHT_POLICY = "benchmark_lightweight_median_v1"
CAPABILITY_POLICY = "benchmark_capability_median_v2"
ADMISSION_POLICIES = (LIGHTWEIGHT_POLICY, CAPABILITY_POLICY)


def decide_median(processes, *, threshold, strict, direction="above"):
    """A threshold decision on all process log ratios, without precision gates.

    Order contrast excluding zero is unresolved and cannot auto-repeat. Random
    variation matters only when removing one process changes the median verdict;
    the sensitivity calculation never removes a sample from the actual estimate.
    """
    require(
        len(processes) in (5, 10), "median policy requires all five or ten processes"
    )
    require(
        type(threshold) in (int, float)
        and math.isfinite(threshold)
        and threshold > 0
        and type(strict) is bool
        and direction in ("above", "below"),
        "invalid median threshold",
    )
    result = decide(processes, confidence=0.975, order_check="guard")
    result["historical_diagnostics"] = {
        k: result[k] for k in ("quality_failures", "quality_warnings", "quality_status")
    }
    ratios = [p["ab_log_ratio"] for p in processes]

    def passes(values):
        ratio = math.exp(st.median(values))
        if direction == "below":
            return ratio < threshold if strict else ratio <= threshold
        return ratio > threshold if strict else ratio >= threshold

    verdict = passes(ratios)
    sensitive = any(
        passes(ratios[:i] + ratios[i + 1 :]) != verdict for i in range(len(ratios))
    )
    order = result["metrics_log"]["order_contrast"]
    biased = order["low"] > 0 or order["high"] < 0
    quality = (
        "needs_diagnosis"
        if biased
        else ("needs_repeat" if len(processes) == 5 else "unresolved")
        if sensitive
        else "passed"
    )
    result.update(
        admission_policy=LIGHTWEIGHT_POLICY,
        threshold=threshold,
        strict_threshold=strict,
        threshold_direction=direction,
        threshold_passed=verdict if quality == "passed" else None,
        median_threshold_point_passed=verdict,
        leave_one_process_out_sensitive=sensitive,
        quality_status=quality,
        diagnosis_required=biased,
        quality_failures=["clear order dependence"] if biased else [],
        quality_warnings=["median threshold conclusion sensitive to process variation"]
        if sensitive
        else [],
        retry_recommended=sensitive and not biased and len(processes) == 5,
        status=result["point_status"] if quality == "passed" else "inconclusive",
        assumption="All five/ten process log ratios enter the median. A 97.5% per-look order-contrast interval excluding zero is unresolved. Leave-one-process-out sensitivity diagnoses a threshold conclusion; it never selects samples. Same-code equivalence, CV, precision and benefit interval bounds are diagnostic only.",
    )
    return result


def decide_capability_median(processes, *, threshold, strict, direction="above"):
    """Keep observed order effects, resolving only threshold-invariant effects.

    Each process effect is the balanced mean of its two order effects, so the
    latter are exactly recoverable as effect +/- half the order contrast. This
    is a sensitivity check, not a claim of equivalence or an unbiased speedup.
    """
    result = decide_median(
        processes, threshold=threshold, strict=strict, direction=direction
    )

    def passes(value):
        ratio = math.exp(value)
        if direction == "below":
            return ratio < threshold if strict else ratio <= threshold
        return ratio > threshold if strict else ratio >= threshold

    verdict = result["median_threshold_point_passed"]
    effects = [
        p["ab_log_ratio"] + sign * p["order_contrast"] / 2
        for p in processes
        for sign in (-1, 1)
    ]
    order = result["metrics_log"]["order_contrast"]
    bound = max(abs(order["low"]), abs(order["high"])) / 2
    center = result["median_log_ratio"]
    invariant = all(passes(value) == verdict for value in effects) and all(
        passes(center + sign * bound) == verdict for sign in (-1, 1)
    )
    observed = result["diagnosis_required"]
    resolved = observed and invariant and not result["leave_one_process_out_sensitive"]
    if resolved:
        result.update(
            quality_status="passed",
            diagnosis_required=False,
            quality_failures=[],
            threshold_passed=verdict,
            status=result["point_status"],
        )
    result.update(
        admission_policy=CAPABILITY_POLICY,
        order_bias_observed=observed,
        order_threshold_invariant=invariant,
        order_bias_resolved_for_threshold=resolved,
        observed_order_ratio_range=[math.exp(min(effects)), math.exp(max(effects))],
        assumption="All five/ten samples remain in the paired median. A detectable order effect stays recorded. It is resolved only for this threshold when every process in both orders, and both median +/- half-contrast interval endpoints, give the same verdict, with no leave-one-process-out ambiguity. This includes every observed placement; it does not bound unseen systematics or certify equivalent timings. Otherwise order bias remains unresolved without automatic repeat.",
    )
    return result


def decide(
    processes,
    *,
    equivalence=0.01,
    minimum_gain=0.01,
    order_tolerance=0.01,
    placement_guard=0,
    confidence=0.95,
    ratio_cv_limit=0.02,
    precision_limit=0.02,
    order_check="equivalence",
):
    require(
        0 < equivalence < 0.1 and 0 < minimum_gain < 1 and 0 < order_tolerance < 0.1,
        "invalid tolerances",
    )
    require(0 <= placement_guard < 0.1, "invalid placement guard")
    require(order_check in ("equivalence", "guard"), "invalid order check")
    require(
        0 < ratio_cv_limit < 1 and 0 < precision_limit < 1, "invalid quality limits"
    )
    controls = [
        k
        for k in ["aa_log_ratio", "bb_log_ratio"]
        if all(p[k] is not None for p in processes)
    ]
    require(
        all(
            all(p[k] is None for p in processes) or k in controls
            for k in ["aa_log_ratio", "bb_log_ratio"]
        ),
        "mixed control protocol",
    )
    metrics = {
        k: interval([p[k] for p in processes], confidence)
        for k in controls + ["ab_log_ratio", "order_contrast"]
    }
    control_limit = math.log1p(equivalence)
    order_limit = math.log1p(order_tolerance)
    failures = []
    for k in controls:
        if not (
            -control_limit <= metrics[k]["low"] <= metrics[k]["high"] <= control_limit
        ):
            failures.append(k + " not equivalent")
    order = metrics["order_contrast"]
    order_bound = max(abs(order["low"]), abs(order["high"])) / 2
    if order_check == "equivalence" and not (
        -order_limit <= order["low"] <= order["high"] <= order_limit
    ):
        failures.append("order dependence unresolved")
    # This is a conservative engineering guard band, not a formal combined CI.
    # Never subtract the measured control mean to manufacture a speedup.
    guard = max(
        [math.log1p(placement_guard)]
        + [abs(metrics[k][edge]) for k in controls for edge in ["low", "high"]]
    )
    # Every copy has both orders. Half their contrast bounds either order's
    # departure from the balanced center; keep it in the engineering guard.
    if order_check == "guard":
        guard = max(guard, order_bound)
    ab = metrics["ab_log_ratio"]
    low = ab["low"] - guard
    high = ab["high"] + guard
    median_log = st.median(p["ab_log_ratio"] for p in processes)
    speedup = math.exp(median_log)
    point_status = "inconclusive"
    if speedup > 1 + minimum_gain:
        point_status = "improved"
    elif speedup < 1 / (1 + minimum_gain):
        point_status = "regressed"
    ratios = [math.exp(p["ab_log_ratio"]) for p in processes]
    ratio_cv = st.stdev(ratios) / st.mean(ratios)
    half = math.expm1((ab["high"] - ab["low"]) / 2)
    warnings = []
    if order_check == "guard" and order_bound > order_limit:
        warnings.append("order sensitivity bound exceeds limit")
    if ratio_cv > ratio_cv_limit:
        warnings.append("process speedup CV exceeds limit")
    if half > precision_limit:
        warnings.append("diagnostic mean interval exceeds precision limit")
    # Keep all processes. Extremes are evidence of instability, not deletable noise.
    # A wide order interval may be random noise. Diagnose a displacement only
    # when the whole half-contrast interval lies beyond the tolerated band.
    systematic_order = (
        order["low"] / 2 > order_limit or order["high"] / 2 < -order_limit
    )
    diagnosis = bool(failures) or (order_check == "guard" and systematic_order)
    retry = bool(warnings) and not diagnosis
    quality = (
        "needs_diagnosis"
        if diagnosis
        else ("unresolved" if len(processes) >= 10 else "needs_repeat")
        if retry
        else "passed"
    )
    status = (
        "invalid_measurement"
        if diagnosis
        else "inconclusive"
        if retry
        else point_status
    )
    ratio_low, ratio_high = math.exp(low), math.exp(high)
    return {
        "decision_method": DECISION_METHOD,
        "measurement_policy": MEASUREMENT_POLICY,
        "median_log_ratio": median_log,
        "point_status": point_status,
        "quality_status": quality,
        "diagnosis_required": diagnosis,
        "status": status,
        "speedup_ratio": speedup,
        "speedup_pct": 100 * (speedup - 1),
        "speedup_reference_ratio": speedup,
        "diagnostic_mean_speedup_ratio": math.exp(ab["mean"]),
        "diagnostic_mean_speedup_range_ratio": [ratio_low, ratio_high],
        "diagnostic_interval_method": "process_log_mean_student_t_with_engineering_guard",
        "process_speedup_ratios": ratios,
        "process_speedup_cv_pct": 100 * ratio_cv,
        "diagnostic_mean_interval_half_width_pct": 100 * half,
        "diagnostic_confidence_per_look": confidence,
        "quality_warnings": warnings,
        "retry_recommended": retry,
        "order_check": order_check,
        "order_sensitivity_bound_pct": 100 * math.expm1(order_bound),
        "diagnostic_mean_process_interval_speedup_pct": [
            100 * math.expm1(ab["low"]),
            100 * math.expm1(ab["high"]),
        ],
        **(
            {
                "diagnostic_mean_process_t95_speedup_pct": [
                    100 * math.expm1(ab["low"]),
                    100 * math.expm1(ab["high"]),
                ]
            }
            if confidence == 0.95
            else {}
        ),
        "diagnostic_mean_speedup_range_pct": [
            100 * math.expm1(low),
            100 * math.expm1(high),
        ],
        "calibration_guard_log": guard,
        "minimum_gain": minimum_gain,
        "control_equivalence": equivalence,
        "placement_guard": placement_guard,
        "metrics_log": metrics,
        "quality_failures": failures,
        "processes": processes,
        "assumption": "Benefit is a paired log-median point decision, not a statistical significance claim. Diagnostic t intervals describe the mean log effect, assuming independent approximately normal process effects; they are not median confidence intervals. The engineering guard does not bound arbitrary systematic errors.",
    }

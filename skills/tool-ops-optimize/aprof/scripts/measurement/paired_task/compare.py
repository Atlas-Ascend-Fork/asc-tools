#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Run a frozen paired-Task matrix, then replay it without touching the device."""

from pathlib import Path
from datetime import datetime, timezone
from fractions import Fraction
import argparse
import csv
import fcntl
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from paired_stats import (
    T95,
    PROTOCOL,
    PROCESS_PROTOCOL,
    DECISION_METHOD,
    MEASUREMENT_POLICY,
    WINDOWS,
    MAX_PROFILE_TASKS,
    task_budget,
    digest,
    require,
    parse_tasks,
    parse_batch,
    summarize_process,
    decide,
)
from paired_stats import (
    CAPABILITY_POLICY,
    ADMISSION_POLICIES,
    decide_median,
    decide_capability_median,
)


def save(path, data):
    with Path(path).open("x") as f:
        json.dump(data, f, indent=2, allow_nan=False)


def read(path):
    return json.loads(Path(path).read_text())


def verify_bindings(plan):
    bindings = {}
    for request in plan["requests"]:
        for binding in request["bindings"] + [
            {"path": request["argv"][0], "sha256": request["binary_sha256"]}
        ]:
            path, sha = binding["path"], binding["sha256"]
            require(
                path not in bindings or bindings[path] == sha,
                "conflicting artifact binding: " + path,
            )
            bindings[path] = sha
    # Batches share most dependencies; hash each bound path once per check.
    for path, sha in bindings.items():
        require(digest(path) == sha, "changed bound artifact: " + path)


def validate(plan):
    require(
        plan.get("decision_method") == DECISION_METHOD,
        "unsupported decision method; replay historical runs with their frozen collector",
    )
    require(
        plan.get("measurement_policy") == MEASUREMENT_POLICY,
        "unsupported measurement policy; replay historical runs with their frozen collector",
    )
    require(plan["protocol"] in (PROTOCOL, PROCESS_PROTOCOL), "unsupported protocol")
    require(
        plan["mode"]
        == ("lean" if plan["protocol"] == PROCESS_PROTOCOL else "calibration"),
        "mode/protocol mismatch",
    )
    require(
        type(plan["replicates"]) is int and plan["replicates"] - 1 in T95,
        "unsupported fresh-process count",
    )
    decision = plan["decision"]
    keys = {"equivalence", "minimum_gain", "order_tolerance", "placement_guard"}
    if plan["protocol"] == PROCESS_PROTOCOL:
        keys |= {"confidence", "ratio_cv_limit", "precision_limit", "order_check"}
        require(
            plan["replicates"] in (5, 10) and decision.get("confidence") == 0.975,
            "process protocol requires 5/10 processes and predeclared two-look intervals",
        )
        require(
            0 < decision["ratio_cv_limit"] < 1 and 0 < decision["precision_limit"] < 1,
            "invalid quality limits",
        )
        require(
            decision.get("order_check") == "guard",
            "process protocol requires the order sensitivity guard",
        )
    require(set(decision) == keys, "decision keys")
    expected = {
        "equivalence": 0.01,
        "minimum_gain": 0.01,
        "order_tolerance": 0.01,
        "placement_guard": 0.015,
    }
    if plan["protocol"] == PROCESS_PROTOCOL:
        expected.update(
            confidence=0.975,
            ratio_cv_limit=0.02,
            precision_limit=0.02,
            order_check="guard",
        )
        require(
            "repeat_sequence" in plan,
            "ordinary measurement must predeclare one targeted repeat",
        )
    require(decision == expected, "thresholds differ from frozen measurement policy")
    require(
        all(
            type(v) in (int, float) and math.isfinite(v)
            for k, v in decision.items()
            if k != "order_check"
        ),
        "finite decision tolerances required",
    )
    require(
        0 < decision["equivalence"] < 0.1
        and 0 < decision["order_tolerance"] < 0.1
        and 0 < decision["minimum_gain"] < 1
        and 0 <= decision["placement_guard"] < 0.1,
        "invalid decision tolerance",
    )
    require(
        type(plan["visible_device"]) is int and plan["visible_device"] >= 0,
        "visible device",
    )
    require(
        type(plan["native_timeout_seconds"]) is int
        and 0 < plan["native_timeout_seconds"] <= 3600,
        "native timeout",
    )
    require(
        Path(plan["device_lock"]).is_absolute()
        and Path(plan["exporter"]).is_absolute(),
        "absolute device lock/exporter required",
    )
    validate_configuration(plan["configuration"])
    require(plan["replicates"] == 5, "new plans start with five fresh processes")
    ids = [r["id"] for r in plan["requests"]]
    require(len(ids) == len(set(ids)) and ids, "duplicate/empty requests")
    case_ids = [c["id"] for r in plan["requests"] for c in r["cases"]]
    require(
        len(case_ids) == len(set(case_ids))
        and set(case_ids) == set(plan["case_ids"])
        and len(case_ids) == len(plan["case_ids"]),
        "duplicate/missing case across batches",
    )
    if "admission_policy" in plan:
        require(
            plan["admission_policy"] in ADMISSION_POLICIES
            and plan["protocol"] == PROCESS_PROTOCOL,
            "unsupported admission policy",
        )
        require(
            set(plan["performance_rules"]) == set(case_ids),
            "median threshold scope mismatch",
        )
        for rule in plan["performance_rules"].values():
            require(
                {"threshold", "strict"}
                <= set(rule)
                <= {"threshold", "strict", "direction"}
                and type(rule["threshold"]) in (int, float)
                and math.isfinite(rule["threshold"])
                and rule["threshold"] > 0
                and type(rule["strict"]) is bool
                and rule.get("direction", "above") in ("above", "below"),
                "invalid frozen median threshold",
            )
    for r in plan["requests"]:
        c = r["configuration"]
        validate_configuration(c)
        require(
            c["replicas"] == 8 and c["comparison_quartets"] == 16,
            "eight copies and sixteen comparison quartets required",
        )
        require(
            c["control_quartets"]
            == (0 if plan["protocol"] == PROCESS_PROTOCOL else 16),
            "wrong calibration controls",
        )
        counts = [task_budget(case, c) for case in r["cases"]]
        budget = (
            sum(counts)
            if plan["protocol"] == PROCESS_PROTOCOL
            else max(counts, default=0)
        )
        require(
            type(r["task_budget"]) is int
            and budget == r["task_budget"] <= MAX_PROFILE_TASKS,
            "invalid profile Task budget",
        )
        for case in r["cases"]:
            choice = case["measurement_window"]
            require(
                choice["window"] in WINDOWS
                and WINDOWS[choice["window"]]
                == (c["settle_calls"], c["calls_per_block"]),
                "case window differs from batch",
            )
            require(
                c["warmup_calls"]
                == (
                    16
                    if choice["window"] == "2+5"
                    and plan["protocol"] == PROCESS_PROTOCOL
                    else 100
                ),
                "wrong startup warmup",
            )
            require(
                isinstance(choice["reason"], str) and choice["reason"].strip(),
                "missing window choice reason",
            )
            require(
                all(item in r["bindings"] for item in choice["evidence"]),
                "unbound window evidence",
            )
        require(
            re.fullmatch(r"[a-zA-Z0-9_-]+", r["id"]) is not None, "unsafe request id"
        )
        require(
            r["argv"] and all(isinstance(x, str) and "\0" not in x for x in r["argv"]),
            "invalid argv",
        )
        require(Path(r["argv"][0]).is_absolute(), "absolute native binary required")
        if "output_verifier" in r:
            verifier = r["output_verifier"]
            require(
                len(verifier) >= 2
                and all(isinstance(v, str) and v and "\0" not in v for v in verifier),
                "invalid output verifier",
            )
            require(
                Path(verifier[0]).is_absolute() and Path(verifier[1]).is_absolute(),
                "absolute verifier paths required",
            )
            require(
                all(
                    any(b["path"] == name for b in r["bindings"])
                    for name in verifier[:2]
                ),
                "unbound output verifier/interpreter",
            )
            require(
                any(b["path"] == plan["exporter"] for b in r["bindings"]),
                "unbound profiler exporter",
            )
        require(
            r["cases"] and len({c["id"] for c in r["cases"]}) == len(r["cases"]),
            "empty/duplicate cases",
        )
        for case in r["cases"]:
            require(
                re.fullmatch(r"[a-zA-Z0-9_-]+", case["id"]) is not None,
                "unsafe case id",
            )
            require(
                case["argv"]
                and len(case["argv"]) % 2 == 0
                and all(
                    isinstance(v, str) and v and not any(ord(c) < 32 for c in v)
                    for v in case["argv"]
                ),
                "invalid case argv",
            )
            if "output_verifier" in r:
                require(
                    len(case.get("kernel_names", [])) == 2
                    and all(
                        names and all(isinstance(name, str) and name for name in names)
                        for names in case["kernel_names"]
                    ),
                    "missing frozen per-role kernel sequence",
                )
                require(
                    case["kernel_counts"]
                    == [len(names) for names in case["kernel_names"]],
                    "kernel count budget differs from frozen sequence",
                )
                require(
                    len(case.get("workspace_bytes", [])) == 2
                    and all(type(n) is int and n >= 0 for n in case["workspace_bytes"]),
                    "missing frozen workspace requirements",
                )
    required = {(r, i) for r in ids for i in range(plan["replicates"])}
    actual = [(x["request_id"], x["replicate"]) for x in plan["sequence"]]
    require(
        len(actual) == len(required) and set(actual) == required,
        "incomplete/duplicate execution roster",
    )
    if "repeat_sequence" in plan:
        require(
            plan["protocol"] == PROCESS_PROTOCOL and plan["replicates"] == 5,
            "only a five-process first look can repeat",
        )
        repeat = [(x["request_id"], x["replicate"]) for x in plan["repeat_sequence"]]
        require(
            len(repeat) == 5 * len(ids)
            and set(repeat) == {(r, i) for r in ids for i in range(5, 10)},
            "invalid repeat roster",
        )
    for x in plan["sequence"] + plan.get("repeat_sequence", []):
        require(
            type(x["case_reverse"]) is int and x["case_reverse"] in (0, 1),
            "invalid case order",
        )
        require(
            type(x["swap"]) is int
            and x["swap"] in (0, 1)
            and type(x["seed"]) is int
            and 0 <= x["seed"] < 2**31,
            "invalid randomization",
        )
        require(
            type(x["load_swap"]) is int and x["load_swap"] in (0, 1),
            "invalid module order",
        )
        require(
            type(x["padding_mib"]) is int and 0 <= x["padding_mib"] <= 512,
            "invalid allocation padding",
        )
    return plan


def validate_configuration(c):
    require(
        set(c)
        == {
            "warmup_calls",
            "settle_calls",
            "calls_per_block",
            "comparison_quartets",
            "control_quartets",
            "replicas",
        },
        "configuration keys",
    )
    require(all(type(v) is int for v in c.values()), "integer configuration required")
    require(
        0 <= c["warmup_calls"] <= 10000
        and 0 <= c["settle_calls"] <= 100
        and 3 <= c["calls_per_block"] <= 100,
        "invalid call count",
    )
    require(
        2 <= c["comparison_quartets"] <= 1024
        and c["comparison_quartets"] % 2 == 0
        and 0 <= c["control_quartets"] <= 1024
        and c["control_quartets"] % 2 == 0,
        "balanced quartets required",
    )
    require(
        2 <= c["replicas"] <= 32
        and all(
            c[k] % (2 * c["replicas"]) == 0
            for k in ["comparison_quartets", "control_quartets"]
        ),
        "balanced code copies required",
    )


def selected_cases(results):
    selected = {}
    for r in results.values():
        if r["retry_recommended"]:
            selected.setdefault(r["request_id"], []).append(r["case_id"])
    return selected


def execution(plan, root):
    requests = {r["id"]: r for r in plan["requests"]}
    schedule = [(slot, requests[slot["request_id"]]) for slot in plan["sequence"]]
    if (root / "repeat.json").exists():
        repeat = read(root / "repeat.json")
        require(
            plan.get("repeat_sequence")
            and repeat["plan_sha256"] == digest(root / "plan.json"),
            "repeat plan changed",
        )
        require(
            digest(root / "first-results.json") == repeat["first_results_sha256"],
            "first-round evidence changed",
        )
        require(
            repeat["selected"] == selected_cases(read(root / "first-results.json"))
            and repeat["selected"],
            "repeat case selection changed",
        )
        for slot in plan["repeat_sequence"]:
            key = slot["request_id"]
            if key not in repeat["selected"]:
                continue
            request = requests[key]
            cases = [c for c in request["cases"] if c["id"] in repeat["selected"][key]]
            require(
                [c["id"] for c in cases] == repeat["selected"][key],
                "invalid repeated cases",
            )
            schedule.append((slot, {**request, "cases": cases}))
    return schedule


def replay(root, _fresh_checks=None, _verified_checks=None):
    root = Path(root)
    plan = validate(read(root / "plan.json"))
    verify_bindings(plan)
    collector = read(root / "collector-source.json")
    require(
        set(collector) == {Path(__file__).name, "paired_stats.py"},
        "collector manifest is incomplete",
    )
    for name, sha in collector.items():
        require(
            digest(root / "collector" / name) == sha
            and digest(Path(__file__).with_name(name)) == sha,
            "collector changed; replay with the saved collector",
        )
    results = {}
    per_case = {(r["id"], c["id"]): [] for r in plan["requests"] for c in r["cases"]}
    for slot, request in execution(plan, root):
        path = root / f"{slot['request_id']}-{slot['replicate']}"
        receipt = read(path / "receipt.json")
        require(receipt["returncode"] == 0, "failed native process")
        require(
            receipt["slot"] == slot
            and receipt["argv"]
            == request["argv"] + ["--case-file", str(path / "cases.tsv")],
            "receipt roster changed",
        )
        require(
            digest(path / "stdout") == receipt["stdout_sha256"]
            and digest(path / "cases.tsv") == receipt["cases_sha256"],
            "native evidence changed",
        )
        if "stderr_sha256" in receipt:
            require(
                digest(path / "stderr") == receipt["stderr_sha256"],
                "native stderr changed",
            )
        if "output_verifier" in request:
            checks = replay_outputs(
                request, path, receipt, (_fresh_checks or {}).get(str(path))
            )
            if _verified_checks is not None:
                _verified_checks[str(path)] = checks
        prefix = "PAIRED_TASK_JSON:"
        lines = (path / "stdout").read_text().splitlines()
        records = [json.loads(x[len(prefix) :]) for x in lines if x.startswith(prefix)]
        modules = [
            json.loads(x[len("PAIRED_MODULE_JSON:") :])
            for x in lines
            if x.startswith("PAIRED_MODULE_JSON:")
        ]
        metadata = [
            json.loads(x[len("PAIR_METADATA_JSON:") :])
            for x in lines
            if x.startswith("PAIR_METADATA_JSON:")
        ]
        cases = request["cases"][::-1] if slot["case_reverse"] else request["cases"]
        if "output_verifier" in request:
            require(len(metadata) == 2 * len(cases), "extra/missing case metadata")
        require(
            (path / "cases.tsv").read_text()
            == "".join("\t".join([c["id"]] + c["argv"]) + "\n" for c in cases),
            "case arguments changed",
        )
        require(
            [r["case_id"] for r in records] == [c["id"] for c in cases]
            and [r["case_id"] for r in modules] == [c["id"] for c in cases],
            "native case roster changed",
        )
        require(
            all(r["protocol"] == plan["protocol"] for r in records),
            "native protocol changed",
        )

        def task_table(directory):
            tables = list(
                directory.glob("PROF_*/mindstudio_profiler_output/op_summary*.csv")
            )
            require(len(tables) == 1, "missing/ambiguous Task table")
            exported = read(directory / "export.json")
            require(
                exported["returncode"] == 0
                and digest(tables[0]) == exported["task_csv_sha256"],
                "exported Task evidence changed",
            )
            return tables[0]

        if plan["protocol"] == PROCESS_PROTOCOL:
            parsed_cases = parse_batch(
                task_table(path / "profile"), records, request["configuration"]
            )
        else:
            parsed_cases = [
                parse_tasks(
                    task_table(path / "profile" / case["id"]),
                    record,
                    request["configuration"],
                )
                for case, record in zip(cases, records)
            ]
        for case, record, module, parsed in zip(cases, records, modules, parsed_cases):
            expected_counts = (
                case["kernel_counts"][::-1] if slot["swap"] else case["kernel_counts"]
            )
            require(
                [len(names) for names in record["kernel_names"]] == expected_counts,
                "native kernel count differs from Task budget",
            )
            if "output_verifier" in request:
                require(
                    module.get("output_validation") == "external_oracle_v1",
                    "numerical validation mode changed",
                )
                expected = (
                    case["kernel_names"][::-1] if slot["swap"] else case["kernel_names"]
                )
                require(
                    record["kernel_names"] == expected,
                    "kernel sequence differs from frozen role/case",
                )
                actual = [m for m in metadata if m["case_id"] == case["id"]]
                require(
                    [m["role"] for m in actual] == [0, 1], "missing/extra role metadata"
                )
                require(
                    [m["kernel_names"] for m in actual] == case["kernel_names"]
                    and [m["workspace_bytes"] for m in actual]
                    == case["workspace_bytes"],
                    "role requirements changed after native verification",
                )
            require(
                record["pid"] == receipt["pid"] and record["seed"] == slot["seed"],
                "wrong native session",
            )
            require(
                all(module[k] == slot[k] for k in ["swap", "load_swap", "padding_mib"]),
                "module crossover changed",
            )
            require(
                len(module["entries"]) == 2 * request["configuration"]["replicas"]
                and len(set(module["entries"])) == len(module["entries"]),
                "code copies reused an entry",
            )
            directory = path / "profile" / case["id"]
            directory.mkdir(exist_ok=True)
            summary = summarize_process(parsed, slot["swap"])
            summary.update(
                replicate=slot["replicate"],
                pid=receipt["pid"],
                padding_mib=slot["padding_mib"],
                load_swap=slot["load_swap"],
                batch_wall_s=receipt["native_wall_s"],
                batch_cases=len(cases),
                cost_ns=record["cost_ns"],
                task_csv=parsed["task_csv"],
                task_csv_sha256=parsed["task_csv_sha256"],
            )
            per_case[request["id"], case["id"]].append(summary)
            if plan["protocol"] == PROTOCOL:
                (directory / "parsed.json").write_text(
                    json.dumps(parsed, indent=2, allow_nan=False)
                )
            (directory / "summary.json").write_text(
                json.dumps(summary, indent=2, allow_nan=False)
            )
    for (request_id, case_id), rows in per_case.items():
        rows.sort(key=lambda x: x["replicate"])
        repeated = (root / "repeat.json").exists() and case_id in read(
            root / "repeat.json"
        )["selected"].get(request_id, [])
        count = 10 if repeated else plan["replicates"]
        require(
            len(rows) == count and len({x["pid"] for x in rows}) == count,
            "missing/reused process identity",
        )
        if (root / "repeat.json").exists():
            first = case_decision(plan, case_id, rows[:5])
            saved = read(root / "first-results.json")[request_id + "/" + case_id]
            require(
                all(first[k] == saved[k] for k in first), "first-round decision changed"
            )
        result = case_decision(plan, case_id, rows)
        result.update(
            request_id=request_id,
            case_id=case_id,
            plan_sha256=digest(root / "plan.json"),
        )
        result["repeat_available"] = (
            bool(plan.get("repeat_sequence")) and not (root / "repeat.json").exists()
        )
        result["next_action"] = (
            "inspect_environment_or_protocol"
            if result["diagnosis_required"]
            else "repeat_once"
            if result["retry_recommended"] and result["repeat_available"]
            else "inspect_environment_or_protocol"
            if result["retry_recommended"]
            else "none"
        )
        case = next(
            c
            for r in plan["requests"]
            if r["id"] == request_id
            for c in r["cases"]
            if c["id"] == case_id
        )
        result["measurement_window"] = case["measurement_window"]
        add_hap(result, case)
        results[request_id + "/" + case_id] = result
        print(
            request_id + "/" + case_id,
            result["status"],
            f"paired median speedup {result['speedup_ratio']:.3f}x",
            "diagnostic mean range",
            [round(x, 3) for x in result["diagnostic_mean_speedup_range_ratio"]],
            result["quality_failures"] + result["quality_warnings"],
            flush=True,
        )
    (root / "results.json").write_text(json.dumps(results, indent=2, allow_nan=False))
    write_report(root, results, plan)
    return results


def case_decision(plan, case_id, rows):
    if plan.get("admission_policy") in ADMISSION_POLICIES:
        method = (
            decide_capability_median
            if plan["admission_policy"] == CAPABILITY_POLICY
            else decide_median
        )
        return method(rows, **plan["performance_rules"][case_id])
    return decide(rows, **plan["decision"])


def add_hap(result, case):
    for role in ("A", "B"):
        values = [
            p.get(role + "_geomean_us", p[role + "_us"]) for p in result["processes"]
        ]
        result[role + "_us"] = math.exp(statistics.mean(math.log(x) for x in values))
    result["hap"] = None
    anchor = case.get("hap")
    if not anchor:
        result["hap_omission_reason"] = "no complete HAP reference supplied"
        return
    b = anchor.get("baseline_perf_us")
    h = anchor.get("t_hw_us")

    def valid(x):
        return type(x) in (int, float) and math.isfinite(x) and x > 0

    if (
        anchor.get("formula_version") != "HAP_sow.v1"
        or not anchor.get("hardware_reference")
        or not valid(b)
        or not valid(h)
        or b <= h
    ):
        result["hap_omission_reason"] = (
            "HAP requires HAP_sow.v1, a hardware reference and finite B_ref > H > 0"
        )
        return
    reference = anchor["reference"]
    require(digest(reference["path"]) == reference["sha256"], "HAP reference changed")
    source = read(reference["path"])
    entry = source.get("cases", {}).get(anchor["case_id"], {})
    require(
        entry.get("baseline_perf_us") == b
        and entry.get("t_hw_us") == h
        and source.get("formula_version") == anchor["formula_version"]
        and source.get("hardware_reference") == anchor["hardware_reference"],
        "HAP anchor binding changed",
    )
    if result["quality_status"] != "passed":
        result["hap_omission_reason"] = "current timing failed its quality checks"
        return
    B, H, C = (Fraction(str(x)) for x in (b, h, result["B_us"]))
    score = Fraction(1) if C <= H else (B - H) / ((C - H) + (B - H))
    result["hap"] = {
        "formula_version": "HAP_sow.v1",
        "score": float(score),
        "baseline_reference_us": b,
        "hardware_reference_us": h,
        "candidate_us": result["B_us"],
        "reference": reference,
        "hardware_reference": anchor["hardware_reference"],
        "interpretation": "Descriptive score against the supplied frozen anchor; not evidence of a current-device ceiling or optimization benefit.",
    }
    result["hap_omission_reason"] = None


def write_report(root, results, plan):
    rows = []
    for request in plan["requests"]:
        for case in request["cases"]:
            r = results[request["id"] + "/" + case["id"]]
            rows.append(
                {
                    "request": request["id"],
                    "case": case["id"],
                    "decision_method": r["decision_method"],
                    "measurement_policy": r["measurement_policy"],
                    "window": r["measurement_window"]["window"],
                    "point_status": r["point_status"],
                    "quality_status": r["quality_status"],
                    "speedup_reference_ratio": r["speedup_reference_ratio"],
                    "diagnostic_mean_range_low_ratio": r[
                        "diagnostic_mean_speedup_range_ratio"
                    ][0],
                    "diagnostic_mean_range_high_ratio": r[
                        "diagnostic_mean_speedup_range_ratio"
                    ][1],
                    "speedup_ratio": r["speedup_ratio"],
                    "baseline_us": r["A_us"],
                    "candidate_us": r["B_us"],
                    "gain_pct": r["speedup_pct"],
                    "processes": len(r["processes"]),
                    "speedup_cv_pct": r["process_speedup_cv_pct"],
                    "status": r["status"],
                    "retry_recommended": r["retry_recommended"],
                    "next_action": r["next_action"],
                    "HAP_sow": r["hap"]["score"] if r["hap"] else "",
                    "HAP_reference": r["hap"]["hardware_reference"]
                    if r["hap"]
                    else r["hap_omission_reason"],
                    "warnings": "; ".join(
                        r["quality_failures"] + r["quality_warnings"]
                    ),
                }
            )
    if not any(r["HAP_sow"] != "" for r in rows):
        for r in rows:
            r.pop("HAP_sow")
            r.pop("HAP_reference")
    with (root / "report.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def run(plan_path, output):
    plan = validate(read(plan_path))
    verify_bindings(plan)
    root = Path(output).resolve()
    root.mkdir()
    save(root / "plan.json", plan)
    (root / "collector").mkdir()
    for name in [Path(__file__).name, "paired_stats.py"]:
        shutil.copy2(Path(__file__).with_name(name), root / "collector" / name)
    save(
        root / "collector-source.json",
        {p.name: digest(p) for p in (root / "collector").iterdir()},
    )
    fresh_checks = collect(plan, root, execution(plan, root), "initial")
    return replay(root, fresh_checks)


def repeat(root):
    root = Path(root).resolve()
    require(
        not (root / "repeat.json").exists(),
        "one repeat already used; all evidence remains, investigate unresolved instability",
    )
    plan = validate(read(root / "plan.json"))
    require(plan.get("repeat_sequence"), "no repeat was predeclared")
    verified_checks = {}
    first = replay(root, _verified_checks=verified_checks)
    selected = selected_cases(first)
    if not selected:
        print("No cases require another round.")
        return first
    save(root / "first-results.json", first)
    save(
        root / "repeat.json",
        {
            "plan_sha256": digest(root / "plan.json"),
            "first_results_sha256": digest(root / "first-results.json"),
            "selected": selected,
        },
    )
    schedule = [
        (slot, request)
        for slot, request in execution(plan, root)
        if slot["replicate"] >= 5
    ]
    fresh_checks = collect(plan, root, schedule, "repeat")
    # Reuse only checks verified in this invocation; rehash old and new bytes.
    verified_checks.update(fresh_checks or {})
    return replay(root, verified_checks)


def replay_outputs(request, path, receipt, fresh=None):
    require(
        "output_checks_sha256" in receipt
        and digest(path / "output-checks.json") == receipt["output_checks_sha256"],
        "missing/changed numerical checks",
    )
    saved = read(path / "output-checks.json")
    if fresh is None:
        # An explicit/offline replay always reruns the independent numerical oracle.
        require(
            check_outputs(request, path) == saved,
            "numerical replay differs from collected checks",
        )
    else:
        # Only collect()/this invocation's replay supply an in-memory receipt.
        # Revalidate every byte
        # after export; persisted receipts alone never enable this fast path.
        require(
            fresh == saved and fresh["status"] == "passed",
            "fresh numerical checks changed/failed",
        )
        require(fresh.get("files"), "missing snapshot bindings")
        for artifact in fresh["files"]:
            require(
                digest(artifact["path"]) == artifact["sha256"],
                "snapshot changed after numerical check: " + artifact["path"],
            )
    return saved


def check_outputs(request, path, allow_failed=False):
    p = subprocess.run(
        request["output_verifier"] + ["--process-directory", str(path)],
        capture_output=True,
        text=True,
        timeout=1800,
        env=dict(
            os.environ,
            PYTHONDONTWRITEBYTECODE="1",
            OMP_NUM_THREADS="1",
            MKL_NUM_THREADS="1",
            TORCH_DEVICE_BACKEND_AUTOLOAD="0",
        ),
    )
    for name, data in (
        ("output-verifier.stdout", p.stdout),
        ("output-verifier.stderr", p.stderr),
    ):
        if not (path / name).exists():
            (path / name).write_text(data)
    try:
        result = json.loads(p.stdout)
    except ValueError:
        raise ValueError("independent snapshot oracle failed: " + p.stderr[-2000:])
    require(
        result.get("status") in ("passed", "failed")
        and p.returncode == (0 if result["status"] == "passed" else 1),
        "invalid snapshot oracle receipt",
    )
    require(
        allow_failed or result["status"] == "passed", "snapshot oracle rejected output"
    )
    return result


def collect(plan, root, schedule, label):
    verify_bindings(plan)
    fresh_checks = {}
    env = dict(
        os.environ,
        ASCEND_RT_VISIBLE_DEVICES=str(plan["visible_device"]),
        OMP_NUM_THREADS="1",
        MKL_NUM_THREADS="1",
        PYTHONDONTWRITEBYTECODE="1",
        TMPDIR=str(root),
        DIAG_PROFILE_L0="0",
        PAIR_PROCESS_PROFILE=str(int(plan["protocol"] == PROCESS_PROTOCOL)),
    )
    for variable, name in [
        ("ASCEND_PROCESS_LOG_PATH", "ascend-logs"),
        ("ASCEND_WORK_PATH", "ascend-work"),
        ("ASCEND_CACHE_PATH", "ascend-cache"),
        ("XDG_CACHE_HOME", "cache"),
    ]:
        directory = root / name
        directory.mkdir(exist_ok=True)
        env[variable] = str(directory)
    save(
        root / (label + "-environment.json"),
        {
            "ASCEND_HOME_PATH": os.environ.get("ASCEND_HOME_PATH"),
            "visible_device": plan["visible_device"],
            "cpu_affinity": sorted(os.sched_getaffinity(0)),
        },
    )
    with Path(plan["device_lock"]).open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        p = subprocess.run(
            ["npu-smi", "info"], capture_output=True, text=True, timeout=30
        )
        (root / (label + "-device-before.txt")).write_text(p.stdout + p.stderr)
        require(p.returncode == 0, "NPU status failed")
        for index, (slot, request) in enumerate(schedule):
            c = request["configuration"]
            path = root / f"{slot['request_id']}-{slot['replicate']}"
            path.mkdir()
            (path / "profile").mkdir()
            current = dict(
                env,
                APROF_TASK_PROFILE_DIR=str(path / "profile"),
                PAIR_SEED=str(slot["seed"]),
                PAIR_SWAP=str(slot["swap"]),
                PAIR_LOAD_SWAP=str(slot.get("load_swap", 0)),
                PAIR_PADDING_MIB=str(slot["padding_mib"]),
                PAIR_REPLICAS=str(c["replicas"]),
                PAIR_WARMUP=str(c["warmup_calls"]),
                PAIR_SETTLE=str(c["settle_calls"]),
                PAIR_CALLS=str(c["calls_per_block"]),
                PAIR_QUARTETS=str(c["comparison_quartets"]),
                PAIR_CONTROLS=str(c["control_quartets"]),
            )
            cases = request["cases"][::-1] if slot["case_reverse"] else request["cases"]
            (path / "cases.tsv").write_text(
                "".join("\t".join([c["id"]] + c["argv"]) + "\n" for c in cases)
            )
            argv = request["argv"] + ["--case-file", str(path / "cases.tsv")]
            started = datetime.now(timezone.utc).isoformat()
            start = time.monotonic()
            with (path / "stdout").open("w") as out, (path / "stderr").open("w") as err:
                p = subprocess.Popen(
                    argv, cwd=path, env=current, stdout=out, stderr=err
                )
                try:
                    rc = p.wait(timeout=plan["native_timeout_seconds"])
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
                    rc = p.returncode
            receipt = {
                "slot": slot,
                "argv": argv,
                "cases_sha256": digest(path / "cases.tsv"),
                "pid": p.pid,
                "returncode": rc,
                "started_at": started,
                "native_wall_s": time.monotonic() - start,
                "binary_sha256": request["binary_sha256"],
                "stdout_sha256": digest(path / "stdout"),
                "stderr_sha256": digest(path / "stderr"),
            }
            # Always retain native failures, including failures in the CPU oracle.
            if rc == 0 and "output_verifier" in request:
                try:
                    checks = check_outputs(request, path, allow_failed=True)
                    save(path / "output-checks.json", checks)
                    receipt["output_checks_sha256"] = digest(
                        path / "output-checks.json"
                    )
                    require(
                        checks["status"] == "passed",
                        "independent snapshot oracle rejected output",
                    )
                    fresh_checks[str(path)] = checks
                except Exception as exc:
                    receipt["output_error"] = str(exc)
                    save(path / "receipt.json", receipt)
                    raise
            save(path / "receipt.json", receipt)
            require(rc == 0, "native failure: " + str(path))
            print(
                "native",
                index + 1,
                "/",
                len(schedule),
                path.name,
                round(receipt["native_wall_s"], 3),
                flush=True,
            )
        fcntl.flock(lock, fcntl.LOCK_UN)
    verify_bindings(plan)
    for slot, request in schedule:
        path = root / f"{slot['request_id']}-{slot['replicate']}"
        directories = (
            [path / "profile"]
            if plan["protocol"] == PROCESS_PROTOCOL
            else [path / "profile" / case["id"] for case in request["cases"]]
        )
        for directory in directories:
            profiles = list(directory.glob("PROF_*"))
            require(len(profiles) == 1, "profile count")
            start = time.monotonic()
            with (
                (directory / "export.stdout").open("w") as out,
                (directory / "export.stderr").open("w") as err,
            ):
                p = subprocess.run(
                    [
                        sys.executable,
                        plan["exporter"],
                        "export",
                        "summary",
                        "-dir",
                        str(profiles[0]),
                        "--format",
                        "csv",
                    ],
                    env=env,
                    stdout=out,
                    stderr=err,
                    timeout=120,
                )
            require(p.returncode == 0, "export failure: " + str(directory))
            tables = list(
                profiles[0].glob("mindstudio_profiler_output/op_summary*.csv")
            )
            require(len(tables) == 1, "export Task table count")
            save(
                directory / "export.json",
                {
                    "returncode": p.returncode,
                    "wall_s": time.monotonic() - start,
                    "task_csv_sha256": digest(tables[0]),
                },
            )
            print("export", path.name, directory.name, flush=True)
    return fresh_checks


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="command", required=True)
    runp = sub.add_parser("run")
    runp.add_argument("--plan", required=True)
    runp.add_argument("--output", required=True)
    replayp = sub.add_parser("replay")
    replayp.add_argument("directory")
    repeatp = sub.add_parser("repeat")
    repeatp.add_argument("directory")
    a = p.parse_args()
    if a.command == "run":
        run(a.plan, a.output)
    elif a.command == "repeat":
        repeat(a.directory)
    else:
        replay(a.directory)


if __name__ == "__main__":
    main()

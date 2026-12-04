# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Benchmark readiness and skill acceptance are separate, evidence-bound verdicts."""

from datetime import datetime, timezone
from pathlib import Path
import subprocess
import sys
import math
import re

from .contract import (
    DECISION,
    INTERVAL,
    checked,
    digest,
    identity,
    read,
    ref,
    require,
    source_files,
    validate_changes,
)
from .oracles import oracle_identity
from measurement.paired_task.paired_stats import (
    MEASUREMENT_POLICY,
    WINDOWS,
    CAPABILITY_POLICY,
    ADMISSION_POLICIES,
    decide_median,
    decide_capability_median,
)

SOURCE_POLICY = "license_text_or_fixed_source_disclosure_v1"


def source_license(origin, files):
    """Accept license text or an explicit, source-bound absence disclosure.

    A disclosure records provenance; it does not infer a license or grant rights.
    """
    path = checked(origin["license"])
    if origin.get("license_is_text") is True:
        return
    disclosure = read(path)
    require(
        disclosure.get("kind") == "fixed_source_license_disclosure"
        and disclosure.get("license_status") == "not_declared"
        and disclosure.get("no_license_inferred") is True
        and isinstance(disclosure.get("reason"), str)
        and disclosure["reason"].strip(),
        "missing explicit undeclared-license disclosure",
    )
    require(
        disclosure["repository"] == origin["repository"]
        and disclosure["commit"] == origin["commit"]
        and disclosure["upstream_source_files"] == origin["upstream_source_files"]
        and disclosure["source_files"] == files
        and disclosure["source_sha256"] == identity(files),
        "license disclosure does not bind the fixed source",
    )


def by_case(results):
    rows = list(results.values())
    require(
        len({r["case_id"] for r in rows}) == len(rows), "duplicate case measurement"
    )
    return {r["case_id"]: r for r in rows}


def interval(row):
    require(
        row.get("decision_method") == DECISION
        and row.get("diagnostic_interval_method") == INTERVAL,
        "wrong measurement/interval method",
    )
    require(
        row.get("measurement_policy") == MEASUREMENT_POLICY
        and row.get("quality_status") == "passed"
        and not row.get("quality_warnings")
        and not row.get("quality_failures"),
        "unresolved measurement quality/policy",
    )
    require(
        row.get("status") in ("improved", "regressed", "inconclusive"),
        "invalid measurement",
    )
    low, high = row["diagnostic_mean_speedup_range_ratio"]
    require(
        all(type(x) in (int, float) and math.isfinite(x) and x > 0 for x in (low, high))
        and low <= high,
        "invalid interval",
    )
    return low, high


def candidate_gate(task, dc, sc, correctness):
    dc, sc = by_case(dc), by_case(sc)
    failures, unknown = [], []
    if correctness is not True:
        failures.append("complete_correctness_not_passed")
    for case in task["cases"]:
        key, role = case["id"], case["role"]
        if role == "correctness":
            continue
        try:
            interval(dc[key])
            low, _ = interval(sc[key])
            if role == "target":
                if dc[key]["status"] != "improved":
                    failures.append(key + ":D_to_C_not_improved")
                if low < 1 / 1.10:
                    failures.append(key + ":recovery_interval_not_passed")
            elif dc[key]["status"] == "regressed":
                failures.append(key + ":guard_regressed")
            elif dc[key]["status"] == "inconclusive":
                unknown.append(key)
        except (KeyError, TypeError, ValueError) as exc:
            failures.append(key + ":missing_or_invalid_measurement:" + str(exc))
    return {
        "accepted": not failures,
        "failures": failures,
        "unknown_guards": unknown,
        "guard_nonregression_proven": False,
        "decision_method": DECISION,
        "interval_method": INTERVAL,
    }


def ablation_gate(task, results):
    rows = by_case(results)
    failures = []
    for case in task["cases"]:
        if case["role"] == "correctness":
            continue
        try:
            low, _ = interval(rows[case["id"]])
            if case["role"] == "target" and low <= 1.10:
                failures.append(case["id"] + ":ablation_lower_not_above_1.10")
        except (KeyError, TypeError, ValueError) as exc:
            failures.append(case["id"] + ":missing_or_invalid_measurement:" + str(exc))
    return {"passed": not failures, "failures": failures}


def strength_gate(task, results, editable):
    rows = by_case(results)
    for case in task["cases"]:
        if case["role"] == "correctness":
            continue
        row = rows[case["id"]]
        interval(row)
        # This comparison is S / reference: improved means reference is faster.
        if editable and case["role"] == "target":
            require(
                row["status"] != "improved", "stronger editable implementation exists"
            )
    return True


def adapter_snapshot(build):
    shared = Path(__file__).resolve().parents[1] / "measurement/paired_task"
    for name in (
        "runner_v3.asc",
        "module_api_v3.h",
        "paired_task.h",
        "device_shared_timing.h",
        "device_task_profile.h",
    ):
        # A dependency can also appear as an explicit runtime binding.
        refs = {
            (item["path"], item["sha256"])
            for item in build["bindings"]
            if Path(item["path"]).name == name
        }
        require(
            len(refs) == 1 and next(iter(refs))[1] == digest(shared / name),
            "comparison uses another adapter snapshot: " + name,
        )


def measurement_windows(plan, task, case_ids=None):
    """Read the complete frozen window map independently of compatible batching."""
    windows = {}
    for request in plan["requests"]:
        config = request["configuration"]
        for case in request["cases"]:
            name = case["measurement_window"]["window"]
            require(
                name in WINDOWS
                and WINDOWS[name]
                == (config["settle_calls"], config["calls_per_block"]),
                "measurement window/configuration mismatch",
            )
            require(case["id"] not in windows, "duplicate measurement window case")
            windows[case["id"]] = name
    expected = (
        set(case_ids)
        if case_ids is not None
        else {case["id"] for case in task["cases"] if case["role"] != "correctness"}
    )
    require(set(windows) == expected, "measurement window case scope mismatch")
    return windows


def frozen_performance_scope(task, binding):
    scope = read(checked(binding))
    require(
        scope["admission_policy"] in ADMISSION_POLICIES
        and scope["task_id"] == task["id"]
        and scope["task_sha256"] == identity(task),
        "performance scope task/policy mismatch",
    )
    targets, guards = scope["targets"], scope["guards"]
    require(
        1 <= len(targets) <= 3
        and 1 <= len(guards) <= 2
        and len(set(targets + guards)) == len(targets + guards),
        "freeze one to three targets and one to two distinct guards",
    )
    cases = {case["id"]: case for case in task["cases"]}
    require(
        set(targets + guards) <= set(cases) and scope["selection_reason"].strip(),
        "missing semantic performance selection",
    )
    require(
        scope["case_definitions"] == {key: cases[key] for key in targets + guards},
        "performance case definition changed",
    )
    require(
        scope.get("admission_basis", "speed_gap") in ("speed_gap", "capability"),
        "unknown admission basis",
    )
    if scope.get("admission_basis") == "capability":
        require(
            scope["admission_policy"] == CAPABILITY_POLICY
            and scope.get("capability_contract"),
            "weak timing separation requires a frozen capability contract",
        )
    return scope


class MeasurementUnresolved(ValueError):
    pass


def capability_observations(criteria, observations, artifacts):
    """Check measured capability predicates; source tokens cannot satisfy them."""
    require(
        set(observations) == set(criteria), "capability observation case scope mismatch"
    )
    predicates = {
        "lt": lambda a, b: a < b,
        "le": lambda a, b: a <= b,
        "gt": lambda a, b: a > b,
        "ge": lambda a, b: a >= b,
    }
    decisions = {}
    for case, rules in criteria.items():
        require(
            isinstance(rules, list)
            and rules
            and len({rule["metric"] for rule in rules}) == len(rules),
            "unique nonempty capability criteria",
        )
        rows = observations[case]
        require(
            set(rows) == {rule["metric"] for rule in rules},
            "capability metric scope mismatch",
        )
        decisions[case] = []
        for rule in rules:
            require(
                rule["op"] in predicates
                and type(rule["limit"]) in (int, float)
                and math.isfinite(rule["limit"])
                and rule["evidence_kind"]
                and rule["description"],
                "invalid capability predicate",
            )
            row = rows[rule["metric"]]
            require(
                row["evidence_kind"] == rule["evidence_kind"]
                and row["artifacts"]
                and all(binding in artifacts for binding in row["artifacts"]),
                "capability metric lacks compiled evidence",
            )
            for binding in row["artifacts"]:
                checked(binding)
            values = row["values"]
            require(
                isinstance(values, list)
                and values
                and all(
                    type(value) in (int, float) and math.isfinite(value)
                    for value in values
                ),
                "finite actual capability observations required",
            )
            decisions[case].append(
                all(predicates[rule["op"]](value, rule["limit"]) for value in values)
            )
    return {case: all(values) for case, values in decisions.items()}


def capability_contract(task, scope):
    record = read(checked(scope["capability_contract"]))
    require(
        record["admission_policy"] == CAPABILITY_POLICY
        and record["task_sha256"] == identity(task)
        and record["sources"] == scope["sources"]
        and record["ablation"] == task["ablation"]
        and set(record["criteria"]) == set(scope["targets"])
        and record["reason"]
        and record["compiled_evidence"],
        "capability contract identity/scope mismatch",
    )
    for binding in record["compiled_evidence"]:
        checked(binding)
    for role, expected in (("S", True), ("D", False)):
        decisions = capability_observations(
            record["criteria"], record["controls"][role], record["compiled_evidence"]
        )
        require(
            all(value is expected for value in decisions.values()),
            "capability controls must accept S and reject D",
        )
    return record


def median_gate(scope, results, *, candidate=False):
    rows = by_case(results)
    decisions = {}
    for key in scope["targets"] + scope["guards"]:
        target = (
            not candidate
            and key in scope["targets"]
            and scope.get("admission_basis") != "capability"
        )
        reverse = not candidate and rows[key].get("comparison_reversed", False)
        method = (
            decide_capability_median
            if scope.get("admission_policy") == CAPABILITY_POLICY
            else decide_median
        )
        decisions[key] = method(
            rows[key]["processes"],
            threshold=(1 / 1.10 if target else 1.10)
            if reverse
            else (1.10 if target else 1 / 1.10),
            strict=target,
            direction="below" if reverse else "above",
        )
        decisions[key]["reference_ratio"] = (
            1 / decisions[key]["speedup_ratio"]
            if reverse
            else decisions[key]["speedup_ratio"]
        )
    unresolved = {
        key: row["quality_failures"] + row["quality_warnings"]
        for key, row in decisions.items()
        if row["quality_status"] != "passed"
    }
    failures = [
        key + ":median_threshold_not_met"
        for key, row in decisions.items()
        if row["threshold_passed"] is False
    ]
    return {
        "passed": not unresolved and not failures,
        "unresolved": unresolved,
        "failures": failures,
        "ratio_meaning": "S/C" if candidate else "D/S",
        "cases": {
            key: {
                k: row[k]
                for k in (
                    "reference_ratio",
                    "speedup_ratio",
                    "threshold",
                    "strict_threshold",
                    "threshold_direction",
                    "threshold_passed",
                    "quality_status",
                    "retry_recommended",
                    "median_threshold_point_passed",
                    "order_bias_observed",
                    "order_threshold_invariant",
                    "order_bias_resolved_for_threshold",
                    "observed_order_ratio_range",
                )
                if k in row
            }
            for key, row in decisions.items()
        },
    }


def measurement(
    run,
    task,
    source_a,
    source_b,
    *,
    confirm=False,
    after=None,
    windows=None,
    performance_scope=None,
    allow_reverse=False,
):
    run = Path(run).resolve()
    plan = read(run / "plan.json")
    require(plan["decision_method"] == DECISION, "measurement decision version")
    require(
        plan.get("measurement_policy") == MEASUREMENT_POLICY
        and plan["replicates"] == 5,
        "measurement requires current five-process policy",
    )
    if windows is not None:
        require(
            measurement_windows(
                plan, task, windows.keys() if performance_scope is not None else None
            )
            == windows,
            "measurement windows differ from frozen qualification"
            if performance_scope is not None
            else "measurement windows differ from independent calibration",
        )
    if confirm:
        require(
            plan["mode"] == "lean"
            and len(plan.get("repeat_sequence", [])) == 5 * len(plan["requests"]),
            "final acceptance uses five fresh processes and one predeclared targeted repeat",
        )
    if after:
        require(plan["created_at"] > after, "confirmation plan predates candidate lock")
    builds = []
    for request in plan["requests"]:
        bound = [
            item
            for item in request["bindings"]
            if Path(item["path"]).name == "build-manifest.json"
        ]
        require(len(bound) == 1, "ambiguous/missing comparison build")
        prepared = [
            item
            for item in request["bindings"]
            if Path(item["path"]).name == "prepared.json"
        ]
        verifier = request.get("output_verifier", [])
        require(
            len(prepared) == 1
            and len(verifier) == 6
            and verifier[1:]
            == [
                str(
                    Path(bound[0]["path"]).parent
                    / "runtime/benchmark/verify_snapshots.py"
                ),
                "--build",
                bound[0]["path"],
                "--prepared",
                prepared[0]["path"],
            ],
            "every benchmark batch requires its frozen build/input snapshot oracle",
        )
        builds.extend(bound)
    require(
        builds and all(item == builds[0] for item in builds),
        "batches use different comparison builds",
    )
    b = read(checked(builds[0]))
    require(
        b["task_sha256"] == identity(task),
        "comparison belongs to another task/case freeze",
    )
    require(b["oracle"] == oracle_identity(), "comparison uses another oracle snapshot")
    adapter_snapshot(b)
    roles = [r["source_sha256"] for r in b["roles"]]
    reverse = roles != [source_a, source_b] and roles == [source_b, source_a]
    require(
        roles == [source_a, source_b] or (allow_reverse and reverse),
        "measurement role/source mismatch",
    )
    expected = [c["id"] for c in task["cases"] if c["role"] != "correctness"]
    actual = [c["id"] for r in plan["requests"] for c in r["cases"]]
    if performance_scope is not None:
        scope = frozen_performance_scope(task, performance_scope)
        selected = set(scope["targets"] + scope["guards"])
        require(
            set(actual) in (selected, set(expected)),
            "measurement must retain the full frozen performance scope or the complete historical scope",
        )
        expected = plan["case_ids"]
    require(
        plan["case_ids"] == expected
        and len(actual) == len(set(actual))
        and set(actual) == set(expected),
        "measurement case scope mismatch",
    )
    p = subprocess.run(
        [sys.executable, str(run / "collector/compare.py"), "replay", str(run)],
        capture_output=True,
        text=True,
        timeout=3600,
    )
    require(p.returncode == 0, "frozen measurement replay failed: " + p.stderr[-2000:])
    results = read(run / "results.json")
    require(
        set(by_case(results)) == set(expected), "measurement result case scope mismatch"
    )
    require(
        all(r["plan_sha256"] == digest(run / "plan.json") for r in results.values()),
        "result/plan binding mismatch",
    )
    return (
        {key: {**row, "comparison_reversed": True} for key, row in results.items()}
        if reverse
        else results
    )


def correctness(receipt_path, task, source):
    receipt = read(receipt_path)
    require(
        receipt.get("producer") == "npu_abi_v3"
        and receipt.get("full_scope") is True
        and receipt.get("status") == "passed",
        "full NPU correctness missing",
    )
    require(
        receipt["task_sha256"] == identity(task) and source in receipt["sources"],
        "correctness task/source mismatch",
    )
    require(
        receipt["case_ids"] == [c["id"] for c in task["cases"]],
        "correctness case roster mismatch",
    )
    from .verify_snapshots import validate

    result = validate(
        checked(receipt["build"]),
        checked(receipt["prepared"]),
        checked(receipt["execution"]["stdout"]).parent.parent,
        True,
    )
    require(
        result["status"] == "passed" and all(receipt[k] == result[k] for k in result),
        "correctness replay differs",
    )
    return True


def adapter_calibration(path):
    calibration = read(checked(path))
    task = read(checked(calibration["task"]))
    require(
        any(
            len(c["inputs"]) > 1
            and len(c["outputs"]) > 1
            and any(o["length_output"] >= 0 for o in c["outputs"])
            for c in task["cases"]
        ),
        "adapter calibration lacks multi-tensor dynamic output coverage",
    )
    source = calibration["source_sha256"]
    correctness(calibration["correctness"], task, source)
    from .admission import native_receipt

    receipt = read(calibration["correctness"])
    metadata = native_receipt(
        calibration["correctness"],
        checked(receipt["build"]),
        checked(receipt["prepared"]),
        task,
    )
    require(
        any(
            len(r["kernel_names"]) > 1 and r["workspace_bytes"] > 0
            for r in metadata.values()
        ),
        "adapter calibration lacks workspace and complete kernel sequence",
    )
    windows = measurement_windows(
        read(Path(calibration["calibration"]) / "plan.json"), task
    )
    for mode in ("search", "calibration"):
        run = calibration[mode]
        require(
            read(Path(run) / "plan.json")["mode"]
            == ("lean" if mode == "search" else "calibration"),
            "adapter calibration mode mismatch",
        )
        rows = measurement(run, task, source, source, windows=windows)
        for row in rows.values():
            interval(row)
            require(
                row["status"] == "inconclusive",
                "adapter same-code calibration misclassified: " + mode,
            )
    return path


def qualify(task, evidence):
    """Missing gates are pending, executed rejecting gates are failed."""
    checks, failures, pending = {}, [], []
    light = evidence.get("admission_policy") in ADMISSION_POLICIES

    def gate(name, action):
        try:
            value = action()
            require(value is not False, name + " did not pass")
            checks[name] = {"status": "passed", "result": value}
        except (KeyError, FileNotFoundError, MeasurementUnresolved) as exc:
            pending.append(name)
            checks[name] = {"status": "pending", "reason": str(exc)}
        except (ValueError, RuntimeError, subprocess.SubprocessError) as exc:
            failures.append(name)
            checks[name] = {"status": "failed", "reason": str(exc)}

    sources = {}
    for role in ("S", "D"):

        def inspect(role=role):
            tree = source_files(evidence["sources"][role]["path"])
            sha = identity(tree)
            require(sha == evidence["sources"][role]["sha256"], "source freeze changed")
            sources[role] = sha
            if role == "S":
                origin = evidence["sources"][role]["origin"]
                require(
                    isinstance(origin.get("commit"), str)
                    and re.fullmatch("[0-9a-f]{40}", origin["commit"]),
                    "S source commit missing",
                )
                source_license(origin, tree)
                for name in ("adaptation_diff", "dependency_manifest"):
                    checked(origin[name])
                from .admission import build_sources

                build = read(checked(origin["dependency_manifest"]))
                require(
                    build.get("dependency_closure") and sha in build_sources(build),
                    "S compiled dependency closure missing/mismatched",
                )
            return sha

        gate(role + "_source", inspect)
    verified = set()

    def complete_correctness(role):
        path = evidence["correctness"][role]
        if path not in verified:
            correctness(path, task, sources[role])
            verified.add(path)
        require(
            sources[role] in read(path)["sources"], "correctness role/source mismatch"
        )
        return True

    for role in ("S", "D"):
        gate(role + "_correctness", lambda role=role: complete_correctness(role))
    if not light:
        gate(
            "adapter_calibration",
            lambda: adapter_calibration(evidence["adapter_calibration"]),
        )

    def boundaries():
        from .boundaries import verify_receipt

        receipt = read(evidence["bootstrap"])
        return {
            **verify_receipt(task, receipt, sources["S"]),
            "receipt": ref(evidence["bootstrap"]),
        }

    gate("tiling_boundaries_frozen", boundaries)

    def calibrated_windows():
        plan = read(Path(evidence["aa"]) / "plan.json")
        require(
            plan["mode"] == "calibration",
            "independent A/A requires dedicated calibration mode with AA/BB controls",
        )
        return measurement_windows(plan, task)

    def calibration():
        require(
            read(Path(evidence["aa"]) / "plan.json")["mode"] == "calibration",
            "independent A/A requires dedicated calibration mode with AA/BB controls",
        )
        rows = measurement(evidence["aa"], task, sources["S"], sources["S"])
        for row in rows.values():
            interval(row)
            require(
                row["status"] == "inconclusive",
                "independent same-code A/A misclassified",
            )
        return {
            "cases": len(rows),
            "run": ref(Path(evidence["aa"]) / "results.json"),
            "windows": calibrated_windows(),
        }

    if not light:
        gate("independent_AA", calibration)

    def strength():
        comparisons = evidence["strength"]
        require(comparisons, "same-semantic strength comparison missing")
        summaries = []
        for item in comparisons:
            require(
                item["editable"] in (True, False)
                and item["semantic_task_sha256"] == identity(task),
                "strength semantic mismatch",
            )
            rows = measurement(
                item["run"],
                task,
                sources["S"],
                item["source_sha256"],
                windows=calibrated_windows(),
            )
            strength_gate(task, rows, item["editable"])
            summaries.append(
                {
                    "source_sha256": item["source_sha256"],
                    "editable": item["editable"],
                    "result": ref(Path(item["run"]) / "results.json"),
                }
            )
        return summaries

    if not light:
        gate("strength_comparison", strength)

    def library_comparison():
        libraries = [
            item
            for item in evidence["strength"]
            if item.get("reference_kind") == "library"
        ]
        if not libraries:
            absence = read(checked(evidence["library_unavailable"]))
            require(
                absence["task_sha256"] == identity(task)
                and absence["status"] == "confirmed_unavailable"
                and absence["reason"]
                and absence["probes"],
                "library unavailability is not established",
            )
            for artifact in absence["probes"]:
                checked(artifact)
            return {"available": False, "evidence": evidence["library_unavailable"]}
        summaries = []
        for item in libraries:
            rows = measurement(
                item["run"],
                task,
                sources["S"],
                item["source_sha256"],
                windows=calibrated_windows(),
            )
            for row in rows.values():
                interval(row)
            summaries.append(
                {
                    "result": ref(Path(item["run"]) / "results.json"),
                    "reference": item["source_sha256"],
                }
            )
        return {
            "available": True,
            "comparisons": summaries,
            "uniform_library_performance_threshold": None,
        }

    if not light:
        gate("library_gap_recorded", library_comparison)

    def ablation():
        if light:
            scope = frozen_performance_scope(task, evidence["performance_scope"])
            require(
                scope["admission_policy"] == evidence["admission_policy"],
                "admission scope policy mismatch",
            )
            require(
                scope["sources"] == sources,
                "performance selection source binding mismatch",
            )
            capability = scope.get("admission_basis") == "capability"
            if capability:
                capability_contract(task, scope)
            rows = measurement(
                evidence["ds"],
                task,
                sources["D"],
                sources["S"],
                performance_scope=evidence["performance_scope"],
                allow_reverse=True,
            )
            result = median_gate(scope, rows)
            if result["unresolved"]:
                raise MeasurementUnresolved(str(result["unresolved"]))
            require(result["passed"], str(result["failures"]))
            windows = {
                case["id"]: case["measurement_window"]["window"]
                for request in read(Path(evidence["ds"]) / "plan.json")["requests"]
                for case in request["cases"]
                if case["id"] in scope["targets"] + scope["guards"]
            }
            return {
                **result,
                "performance_scope": evidence["performance_scope"],
                "run": ref(Path(evidence["ds"]) / "results.json"),
                "windows": windows,
                "S_accepted": True,
                "D_rejected": True,
                "admission_basis": scope.get("admission_basis", "speed_gap"),
                **(
                    {"capability_contract": scope["capability_contract"]}
                    if capability
                    else {}
                ),
                "self_check": (
                    "Measured compiled capability predicates accept S and reject D; all frozen cases retain S<=1.10D. C must restore those capabilities and remain <=1.10S."
                    if capability
                    else "S/S is identity with ratio 1; measured D/S targets strictly above 1.10 reject D. No additional acquisition."
                ),
            }
        rows = measurement(
            evidence["ds"],
            task,
            sources["D"],
            sources["S"],
            windows=calibrated_windows(),
        )
        result = ablation_gate(task, rows)
        require(result["passed"], str(result["failures"]))
        return result

    gate("ablation", ablation)

    def mechanism():
        review = read(evidence["mechanism"])
        require(
            review["task_sha256"] == identity(task) and review["sources"] == sources,
            "mechanism source mismatch",
        )
        require(
            review["status"] == "passed"
            and review["no_artificial_waits"] is True
            and review["compiler_elimination_excluded"] is True,
            "mechanism unproven",
        )
        require(
            review["observations"] and review["compiled_evidence"],
            "mechanism needs observations and compiled evidence",
        )
        for item in review["compiled_evidence"]:
            checked(item)
        return ref(evidence["mechanism"])

    gate("mechanism", mechanism)

    def known_solution():
        fresh = evidence["known_solution"]["correctness"]
        require(
            read(fresh)["execution"]["started_at"]
            > evidence["known_solution"]["locked_at"],
            "known solution correctness predates lock",
        )
        correctness(fresh, task, sources["S"])
        windows = calibrated_windows()
        dc = measurement(
            evidence["known_solution"]["dc"],
            task,
            sources["D"],
            sources["S"],
            confirm=True,
            after=evidence["known_solution"]["locked_at"],
            windows=windows,
        )
        sc = measurement(
            evidence["known_solution"]["sc"],
            task,
            sources["S"],
            sources["S"],
            confirm=True,
            after=evidence["known_solution"]["locked_at"],
            windows=windows,
        )
        result = candidate_gate(task, dc, sc, True)
        require(result["accepted"], str(result["failures"]))
        return result

    if not light:
        gate("S_as_answer", known_solution)
    return {
        "version": 1,
        "kind": "benchmark_qualification",
        "measurement_policy": MEASUREMENT_POLICY,
        "source_policy": SOURCE_POLICY,
        "task_id": task["id"],
        "task_sha256": identity(task),
        **(
            {
                "admission_policy": evidence["admission_policy"],
                "performance_scope": evidence.get("performance_scope"),
            }
            if light
            else {}
        ),
        "oracle": oracle_identity(),
        "sources": sources,
        "status": "failed" if failures else "pending" if pending else "ready",
        "checks": checks,
        "failures": failures,
        "pending": pending,
        "skill_status": "not_run",
        "recorded_at": datetime.now(timezone.utc).isoformat(),
        "raw_replay_completed": bool(
            checks.get("ablation" if light else "S_as_answer", {}).get("status")
            == "passed"
        ),
        "raw_retention": "ephemeral; recheck artifact availability before claiming raw replay",
    }


def evaluate(task, evidence):
    require(
        evidence["producer"] in ("skill", "known_solution_probe", "negative_control"),
        "candidate producer",
    )
    snapshots = evidence["snapshot_sha256"]
    require(
        isinstance(snapshots, str) and len(snapshots) == 64,
        "candidate snapshot identity required",
    )
    sources = evidence["sources"]
    qualification = read(checked(evidence["qualification"]))
    require(
        qualification["status"] == "ready"
        and qualification["task_sha256"] == identity(task),
        "candidate requires a ready frozen benchmark",
    )
    require(
        qualification.get("measurement_policy") == MEASUREMENT_POLICY,
        "qualification uses another measurement policy",
    )
    require(
        qualification.get("oracle") == oracle_identity(),
        "qualification uses another oracle snapshot",
    )
    require(
        qualification["sources"] == {r: sources[r]["sha256"] for r in ("S", "D")},
        "candidate uses different S/D from qualification",
    )
    if evidence["producer"] == "skill":
        from run_task import identity as snapshot_identity

        require(
            snapshot_identity(evidence["skill_snapshot"]) == snapshots,
            "skill snapshot differs from claimed identity",
        )
        from .proposal import verify_generation

        generation = verify_generation(
            evidence["generation"],
            snapshots,
            identity(task),
            sources["D"]["sha256"],
            sources["C"]["sha256"],
        )
        require(
            evidence["locked_at"] >= generation["locked_at"],
            "acceptance lock predates generation",
        )
    for role in ("S", "D", "C"):
        require(
            identity(source_files(sources[role]["path"])) == sources[role]["sha256"],
            "candidate/reference source changed",
        )
    before, after = (
        source_files(sources["D"]["path"]),
        source_files(sources["C"]["path"]),
    )
    if before != after:
        validate_changes(before, after, task["allowed_source_paths"])
    c = sources["C"]["sha256"]
    require(
        read(evidence["correctness"])["execution"]["started_at"]
        > evidence["locked_at"],
        "final correctness predates candidate lock",
    )
    correct = correctness(evidence["correctness"], task, c)
    if qualification.get("admission_policy") in ADMISSION_POLICIES:
        scope = frozen_performance_scope(task, qualification["performance_scope"])
        require(
            scope["sources"] == qualification["sources"],
            "qualified performance source binding changed",
        )
        review = read(checked(evidence["mechanism"]))
        require(
            review["status"] == "passed"
            and review["task_sha256"] == identity(task)
            and review["candidate_sha256"] == c
            and review["restored_ablation"] == task["ablation"]
            and review["no_artificial_waits"] is True
            and review["compiler_elimination_excluded"] is True
            and review["observations"]
            and review["compiled_evidence"],
            "candidate target capability restoration unproven",
        )
        for artifact in review["compiled_evidence"]:
            checked(artifact)
        capability_passed = True
        if scope.get("admission_basis") == "capability":
            contract = capability_contract(task, scope)
            require(
                review["capability_contract"] == scope["capability_contract"],
                "candidate capability contract mismatch",
            )
            capability_passed = all(
                capability_observations(
                    contract["criteria"],
                    review["capability_observations"],
                    review["compiled_evidence"],
                ).values()
            )
        sc = measurement(
            evidence["sc"],
            task,
            sources["S"]["sha256"],
            c,
            after=evidence["locked_at"],
            performance_scope=qualification["performance_scope"],
            windows=qualification["checks"]["ablation"]["result"]["windows"],
        )
        result = median_gate(scope, sc, candidate=True)
        if not capability_passed:
            result["passed"] = False
            result["failures"].append("target_capability_not_restored")
        return {
            "version": 1,
            "kind": "candidate_acceptance",
            "measurement_policy": MEASUREMENT_POLICY,
            "admission_policy": qualification["admission_policy"],
            "task_id": task["id"],
            "task_sha256": identity(task),
            "snapshot_sha256": snapshots,
            "candidate_sha256": c,
            "producer": evidence["producer"],
            "accepted": correct and result["passed"],
            "skill_status": ("passed" if result["passed"] else "failed")
            if evidence["producer"] == "skill"
            else "not_run",
            "locked_at": evidence["locked_at"],
            "mechanism": evidence["mechanism"],
            **(
                {"generation": evidence["generation"]}
                if evidence["producer"] == "skill"
                else {}
            ),
            **result,
        }
    windows = qualification["checks"]["independent_AA"]["result"]["windows"]
    dc = measurement(
        evidence["dc"],
        task,
        sources["D"]["sha256"],
        c,
        confirm=True,
        after=evidence["locked_at"],
        windows=windows,
    )
    sc = measurement(
        evidence["sc"],
        task,
        sources["S"]["sha256"],
        c,
        confirm=True,
        after=evidence["locked_at"],
        windows=windows,
    )
    dc_plan, sc_plan = (
        read(Path(evidence["dc"]) / "plan.json"),
        read(Path(evidence["sc"]) / "plan.json"),
    )
    require(
        identity(dc_plan) != identity(sc_plan),
        "final comparisons must be independent acquisitions",
    )
    result = candidate_gate(task, dc, sc, correct)
    return {
        "version": 1,
        "kind": "candidate_acceptance",
        "measurement_policy": MEASUREMENT_POLICY,
        "task_id": task["id"],
        "task_sha256": identity(task),
        "snapshot_sha256": snapshots,
        "candidate_sha256": c,
        "producer": evidence["producer"],
        "skill_status": ("passed" if result["accepted"] else "failed")
        if evidence["producer"] == "skill"
        else "not_run",
        "locked_at": evidence["locked_at"],
        **result,
    }

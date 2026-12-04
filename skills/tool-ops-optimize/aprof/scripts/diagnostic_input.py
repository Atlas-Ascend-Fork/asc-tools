# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Project tool evidence before D reads it; raw files remain indexed, never rewritten."""

from collections import Counter
import json
from pathlib import Path
import re

from benchmark.contract import identity, require, source_files


def correctness_summary(correctness):
    if "per_case" in correctness:
        cases = correctness["per_case"]
        return {
            "status": correctness.get("status"),
            "case_count": len(cases),
            "source_unchanged": correctness.get("source_unchanged"),
            "failed_cases": [
                case.get("id") for case in cases if case.get("status") != "passed"
            ],
        }
    checks = correctness.get("checks", [])
    return {
        "status": correctness.get("status"),
        "case_count": len(correctness.get("case_ids", [])),
        "check_count": len(checks),
        "full_scope": correctness.get("full_scope"),
        "task_sha256": correctness.get("task_sha256"),
        "sources": correctness.get("sources"),
        "failed_cases": sorted(
            {check["case_id"] for check in checks if not check.get("passed")}
        ),
    }


def historical_projection(memory, workspace, prefix, bundle, source):
    historical = bundle["historical_baseline"]
    task_path = memory.checked(historical["task"])
    task_sha256 = identity(memory.read(task_path))
    actual_source = identity(source_files(source))
    require(
        historical["source_sha256"] == actual_source,
        "historical baseline source differs from current parent",
    )
    require(
        bundle.get("source_sha256", actual_source) == actual_source,
        "baseline input source differs from current parent",
    )
    if bundle.get("historical_receipts_apply_to"):
        require(
            memory.checked(bundle["historical_receipts_apply_to"]) == task_path,
            "historical receipt task binding differs",
        )
    current_task = bundle.get("task")
    if current_task:
        memory.checked(current_task)
    result = {
        "scope": "historical baseline only; not current candidate acceptance",
        "task": historical["task"],
        "task_sha256": task_sha256,
        "current_task": current_task,
        "source_sha256": actual_source,
        "current_candidate_validated": False,
        "compatibility_declaration": bundle.get("compatibility"),
        "limitations": historical.get("limitations", []),
        "evidence": {},
    }
    result["evidence"]["task"] = memory.register(
        workspace, prefix + ".historical.task", task_path
    )
    for name in ("correctness", "build", "baseline_same_source_measurement"):
        binding = historical.get(name)
        if not binding:
            continue
        path = memory.checked(binding)
        result["evidence"][name] = memory.register(
            workspace, prefix + ".historical." + name, path
        )
        if name == "correctness":
            correctness = memory.read(path)
            require(
                correctness.get("task_sha256", task_sha256) == task_sha256,
                "historical correctness task differs",
            )
            require(
                all(
                    value == actual_source
                    for value in correctness.get("sources", [actual_source])
                ),
                "historical correctness source differs",
            )
            result["correctness"] = correctness_summary(correctness)
        if name == "baseline_same_source_measurement":
            rows = [
                value
                for value in memory.read(path).values()
                if isinstance(value, dict) and "case_id" in value
            ]
            result["measurement"] = {
                "scope": "historical same-source feasibility; not candidate gain",
                "case_count": len(rows),
                "omitted_cases": max(0, len(rows) - 16),
                "cases": [
                    {
                        key: row.get(key)
                        for key in (
                            "case_id",
                            "A_us",
                            "B_us",
                            "speedup_ratio",
                            "quality_status",
                        )
                    }
                    for row in rows[:16]
                ],
            }
    return result


def prepare(memory, workspace, prefix, baseline, source):
    output = Path(workspace) / "rounds" / prefix / "diagnostic-input.json"
    if output.exists():
        return output
    bundle = memory.read(baseline)
    result = {
        "source_id": prefix + ".parent",
        "scope": bundle.get("scope", "current parent"),
        "units": {"latency": "us", "speedup": "A/B"},
        "evidence": {},
        "note": "Facts below are tool projections. Mechanisms and gains remain hypotheses until tested.",
    }
    if bundle.get("historical_baseline"):
        result["historical_baseline"] = historical_projection(
            memory, workspace, prefix, bundle, source
        )
    shared = Path(workspace) / "memory/flow-state.json"
    if shared.exists():
        completed = memory.read(shared)["completed_rounds"]
        if completed:
            previous = Path(workspace) / "rounds" / completed[-1]
            parent_files = {
                p.relative_to(source).as_posix(): memory.ref(p)["sha256"]
                for p in Path(source).rglob("*")
                if p.is_file()
            }
            old = (
                memory.read(previous / "source-freeze.json")["files"]
                if (previous / "source-freeze.json").exists()
                else {}
            )
            result["increment"] = {
                "previous_round": completed[-1],
                "feedback_id": completed[-1] + ".feedback",
                "changed_files_since_previous_candidate": sorted(
                    k
                    for k in old.keys() | parent_files.keys()
                    if old.get(k) != parent_files.get(k)
                ),
                "note": "Reuse applicable claims; update only effects of changed code, measurements or counterevidence. "
                "A failed previous candidate is not the current parent. Global opportunities remain in scope.",
            }
    data = {}
    for name in (
        "observations",
        "correctness",
        "measurement",
        "mechanism",
        "unavailable",
    ):
        item = bundle.get(name)
        path = (
            memory.checked(item)
            if isinstance(item, dict) and "path" in item
            else Path(item)
            if isinstance(item, str)
            else None
        )
        if path is None or not path.is_file():
            if item:
                result["evidence"][name] = "unavailable"
            continue
        key = memory.register(workspace, prefix + "." + name, path)
        result["evidence"][name] = key
        data[name] = memory.read(path)
    observations = data.get("observations", {})
    rows = observations.get("cases", [])
    if not rows and isinstance(data.get("measurement"), dict):
        rows = list(data["measurement"].values())
    if rows:
        result["scope"] = observations.get("scope", result["scope"])
        result["case_count"] = len(rows)
        result["quality_counts"] = dict(
            Counter(r.get("quality_status", "unknown") for r in rows)
        )
        result["window_counts"] = dict(
            Counter(
                str(r.get("measurement_window", {}).get("window", "unknown"))
                for r in rows
            )
        )
        # A table keeps units and geometry once; large rosters expose slow and suspect cases first.
        ranked = sorted(
            rows,
            key=lambda r: (
                not bool(r.get("quality_failures") or r.get("quality_warnings")),
                -(r.get("B_us") or 0),
            ),
        )
        selected = rows if len(rows) <= 32 else ranked[:16]
        result["case_columns"] = [
            "id",
            "dtype",
            "input_shapes",
            "A_us",
            "B_us",
            "speedup",
            "quality",
        ]
        result["cases"] = [
            [
                r.get("case_id"),
                r.get("dtype"),
                r.get("input_shapes"),
                r.get("A_us"),
                r.get("B_us"),
                r.get("speedup_ratio"),
                r.get("quality_status"),
            ]
            for r in selected
        ]
        result["quality_exceptions"] = [
            r.get("case_id")
            for r in rows
            if r.get("quality_warnings")
            or r.get("quality_failures")
            or r.get("quality_status") != "passed"
        ]
        result["omitted_cases"] = len(rows) - len(selected)
        if len(rows) > len(selected):
            table = output.with_name("diagnostic-all-cases.json")
            memory.save_once(table, rows)
            result["all_cases"] = memory.register(
                workspace, prefix + ".all-cases", table
            )
        result["dtype_counts"] = dict(
            Counter(str(r.get("dtype", "unknown")) for r in rows)
        )
    correctness = data.get("correctness")
    if correctness:
        cases = correctness.get("per_case", [])
        result["correctness"] = correctness_summary(correctness)
        exit_codes, configurations, log_exceptions = Counter(), Counter(), []
        for case in cases:
            receipt = case.get("receipt")
            if not receipt or not Path(receipt).is_file():
                continue
            execution = memory.read(receipt).get("producer", {}).get("execution", {})
            exit_codes[str(execution.get("exit_code", "unknown"))] += 1
            for stream in ("stdout", "stderr"):
                binding = execution.get(stream)
                if not binding:
                    continue
                path = memory.checked(binding)
                memory.register(
                    workspace, prefix + ".log." + case["id"] + "." + stream, path
                )
                if stream == "stderr" and path.stat().st_size:
                    log_exceptions.append(case["id"])
                if stream == "stdout":
                    declared = re.findall(
                        r"\b(blocks|blockNum|tile|tileElements)=(\d+)\b",
                        path.read_text(),
                    )
                    if declared:
                        configurations[",".join(k + "=" + v for k, v in declared)] += 1
        result["native_logs"] = {
            "exit_code_counts": dict(exit_codes),
            "nonempty_stderr_cases": log_exceptions,
            "launch_configuration_counts": dict(configurations),
            "scope": "Launch declarations, not measured occupancy. Logs indexed as "
            + prefix
            + ".log.CASE.stdout/stderr",
        }
    profile = data.get("mechanism")
    if profile:
        result["mechanism"] = {
            "status": profile.get("status"),
            "kind": profile.get("kind"),
            "case_id": profile.get("identity", {}).get("case", {}).get("id"),
            "scope": "Only the profiled case; raw counters/events by evidence ID.",
        }
    if "unavailable" in data:
        result["mechanism"] = {
            "status": "unavailable",
            "evidence": result["evidence"]["unavailable"],
        }
    result["source_files"] = []
    for path in sorted(Path(source).rglob("*")):
        if path.is_file():
            name = path.relative_to(source).as_posix()
            key = prefix + ".source." + name.replace("/", ".").replace(" ", "_")
            memory.register(workspace, key, path)
            result["source_files"].append({"file": name, "evidence": key})
    # Evidence inventories can be large. Save all table rows separately instead of truncating prose.
    if len(json.dumps(result, ensure_ascii=False, indent=2)) > 12000:
        table = output.with_name("diagnostic-cases.json")
        memory.save(
            table,
            {k: result.pop(k) for k in ("cases", "quality_exceptions") if k in result},
        )
        result["case_table"] = memory.register(workspace, prefix + ".case-table", table)
    if len(json.dumps(result, ensure_ascii=False, indent=2)) > 12000:
        details = output.with_name("diagnostic-inventory.json")
        memory.save(
            details,
            {
                key: result.pop(key)
                for key in ("source_files", "native_logs", "correctness")
                if key in result
            },
        )
        result["inventory"] = memory.register(
            workspace, prefix + ".diagnostic-inventory", details
        )
    memory.save(output, result)
    memory.register(workspace, prefix + ".diagnostic-input", output)
    return output

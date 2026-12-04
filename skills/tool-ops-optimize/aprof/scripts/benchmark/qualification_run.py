# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Execute qualification gates in order, retaining failed and unexecuted gates."""

from datetime import datetime, timezone
from pathlib import Path
import sys

from .contract import (
    checked,
    identity,
    ram_path,
    read,
    ref,
    require,
    save,
    source_files,
    tool_lock,
    validate_task,
)
from .execution import PAIRED, build, logged, native_verify, paired_plan, prepare
from .evidence import ablation_gate, candidate_gate, qualify
from measurement.paired_task.paired_stats import ADMISSION_POLICIES


def run(
    task_path,
    config,
    work,
    output,
    *,
    device=0,
    lock="/tmp/aprof-device-locks/device-0.lock",
    exporter,
):
    task = validate_task(read(task_path))
    work = ram_path(work)
    work.mkdir(parents=True, exist_ok=False)
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    evidence = {"sources": {}, "correctness": {}, "strength": []}
    light = config.get("admission_policy") in ADMISSION_POLICIES
    if light:
        evidence.update(
            admission_policy=config["admission_policy"],
            performance_scope=config["performance_scope"],
        )
    if config.get("bootstrap"):
        evidence["bootstrap"] = config["bootstrap"]
    if config.get("adapter_calibration"):
        evidence["adapter_calibration"] = config["adapter_calibration"]
    if config.get("library_unavailable"):
        evidence["library_unavailable"] = config["library_unavailable"]
    attempts = []
    for role in ("S", "D"):
        source = config["sources"][role]
        evidence["sources"][role] = {
            **source,
            "sha256": identity(source_files(source["path"])),
        }
    cache = {}

    def ensure(a, b, name):
        key = (str(Path(a).resolve()), str(Path(b).resolve()))
        if key not in cache:
            folder = work / name
            folder.mkdir()
            manifest = build(a, b, task_path, folder / "build")
            receipt = folder / "verify/correctness.json"
            native_verify(manifest, prepared, receipt.parent, device, lock)
            cache[key] = (manifest, receipt)
        return cache[key]

    def compare(a, b, name, mode="lean"):
        manifest, receipt = ensure(a, b, name + "-source")
        folder = work / name
        folder.mkdir()
        plan = paired_plan(
            manifest,
            prepared,
            [receipt],
            device,
            lock,
            exporter,
            mode,
            config.get("case_windows"),
            performance_scope=config["performance_scope"] if light else None,
        )
        save(folder / "plan.json", plan)
        logged(
            [
                sys.executable,
                PAIRED / "compare.py",
                "run",
                "--plan",
                folder / "plan.json",
                "--output",
                folder / "run",
            ],
            folder / "collect",
            timeout=3600,
        )
        results = read(folder / "run/results.json")
        if mode == "lean" and any(
            r.get("retry_recommended") and r.get("repeat_available")
            for r in results.values()
        ):
            logged(
                [
                    sys.executable,
                    folder / "run/collector/compare.py",
                    "repeat",
                    folder / "run",
                ],
                folder / "append",
                timeout=3600,
            )
            results = read(folder / "run/results.json")
        attempts.append(
            {
                "operation": name,
                "mode": mode,
                "results": ref(folder / "run/results.json"),
            }
        )
        return str(folder / "run"), results

    s, d = (evidence["sources"][r]["path"] for r in ("S", "D"))
    initial_pair = (s, d)
    try:
        with tool_lock(lock):
            if config.get("initial"):
                initial = config["initial"]
                prepared = checked(initial["prepared"])
                manifest, receipt = (
                    checked(initial["build"]),
                    checked(initial["correctness"]),
                )
                b = read(manifest)
                actual = [r["source_sha256"] for r in b["roles"]]
                expected = [evidence["sources"][r]["sha256"] for r in ("S", "D")]
                require(
                    b["task_sha256"] == identity(task)
                    and (actual == expected or light and actual == expected[::-1]),
                    "initial build/source/task mismatch",
                )
                if actual != expected:
                    initial_pair = (d, s)
                cache[tuple(str(Path(p).resolve()) for p in initial_pair)] = (
                    manifest,
                    receipt,
                )
            else:
                prepared = prepare(task_path, work / "inputs")
            manifest, receipt = ensure(*initial_pair, "initial")
            evidence["correctness"] = {"S": str(receipt), "D": str(receipt)}
            evidence["sources"]["S"]["origin"]["dependency_manifest"] = ref(manifest)
            if not light:
                evidence["aa"], _ = compare(s, s, "aa", "calibration")
            for i, candidate in enumerate([] if light else config["comparisons"]):
                directory, _ = compare(s, candidate["path"], f"strength-{i}")
                evidence["strength"].append(
                    {
                        "run": directory,
                        "source_sha256": identity(source_files(candidate["path"])),
                        "semantic_task_sha256": identity(task),
                        "editable": candidate["editable"],
                        "reference_kind": candidate.get("reference_kind", "editable"),
                    }
                )
            evidence["ds"], measured = (
                compare(*initial_pair, "ds") if light else compare(d, s, "ds")
            )
            if not light and ablation_gate(task, measured)["passed"]:
                locked = datetime.now(timezone.utc).isoformat()
                save(
                    work / "known-solution-lock.json",
                    {
                        "source_sha256": evidence["sources"]["S"]["sha256"],
                        "locked_at": locked,
                    },
                )
                aa_build, _ = ensure(s, s, "aa-source")
                native_verify(
                    aa_build,
                    prepared,
                    work / "known-solution-correctness",
                    device,
                    lock,
                )
                dc, dc_result = compare(d, s, "known-solution-dc")
                sc, sc_result = compare(s, s, "known-solution-sc")
                evidence["known_solution"] = {
                    "locked_at": locked,
                    "dc": dc,
                    "sc": sc,
                    "correctness": str(
                        work / "known-solution-correctness/correctness.json"
                    ),
                }
                save(
                    output / "known-solution.json",
                    {
                        "producer": "known_solution_probe",
                        "skill_status": "not_run",
                        **candidate_gate(task, dc_result, sc_result, True),
                    },
                )
            if config.get("mechanism"):
                evidence["mechanism"] = config["mechanism"]
    except (ValueError, OSError, RuntimeError) as exc:
        attempts.append(
            {
                "operation": "qualification_execution",
                "status": "failed",
                "reason": str(exc),
            }
        )
    save(output / "evidence.json", evidence)
    save(output / "attempts.json", attempts)
    report = qualify(task, evidence)
    save(output / "qualification.json", report)
    return report

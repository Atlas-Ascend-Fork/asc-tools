# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Public benchmark execution operations; no cold-start agent is launched."""

import argparse
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from benchmark.contract import (
    checked,
    freeze_cases,
    identity,
    read,
    ref,
    require,
    save,
    tool_lock,
    validate_task,
)
from benchmark.oracles import oracle_identity
from measurement.paired_task.paired_stats import (
    MEASUREMENT_POLICY,
)


def export_task(task_path, source_d, qualification_path, output):
    raise ValueError(
        "legacy export disabled: use a controller-pinned hardened package with export-package"
    )


def coverage(catalog_path, reports, snapshot=None):
    catalog_path = Path(catalog_path).resolve()
    catalog = read(catalog_path)
    found = {}
    for path in sorted(Path(reports).glob("*.json")):
        r = read(path)
        if r.get("kind") == "benchmark_qualification":
            require(r["task_id"] not in found, "ambiguous qualification reports")
            found[r["task_id"]] = (r, ref(path))
    rows = []
    for item in catalog["required_tasks"]:
        task = validate_task(read(catalog_path.parent / item["task"]))
        require(identity(task) == item["sha256"], "catalog task changed")
        entry = {
            "task_id": task["id"],
            "round": task["round"],
            "benchmark_status": "pending",
            "skill_status": "not_run",
            "reason": "qualification_not_run",
        }
        if task["id"] in found:
            r, artifact = found[task["id"]]
            require(
                r["task_sha256"] == identity(task),
                "qualification belongs to another task/case version",
            )
            if catalog.get("admission_policy"):
                require(
                    r.get("admission_policy") == catalog["admission_policy"],
                    "historical qualification cannot inherit current admission",
                )
            if r["status"] == "ready":
                require(
                    r.get("oracle") == oracle_identity(),
                    "ready qualification uses another oracle snapshot",
                )
                require(
                    r.get("measurement_policy") == MEASUREMENT_POLICY,
                    "ready qualification uses another measurement policy",
                )
            entry.update(
                benchmark_status=r["status"],
                report=artifact,
                failures=r["failures"],
                pending=r["pending"],
            )
            entry.pop("reason", None)
        rows.append(entry)
    if snapshot:
        accepted = {}
        for path in sorted(Path(reports).glob("*.json")):
            r = read(path)
            if (
                r.get("kind") == "candidate_acceptance"
                and r.get("producer") == "skill"
                and r["snapshot_sha256"] == snapshot
            ):
                require(r["task_id"] not in accepted, "ambiguous snapshot acceptance")
                accepted[r["task_id"]] = r
        for row in rows:
            r = accepted.get(row["task_id"])
            if r:
                require(
                    r.get("measurement_policy") == MEASUREMENT_POLICY,
                    "candidate uses another measurement policy",
                )
                if catalog.get("admission_policy"):
                    require(
                        r.get("admission_policy") == catalog["admission_policy"],
                        "candidate uses another admission policy",
                    )
                expected = next(
                    t["sha256"]
                    for t in catalog["required_tasks"]
                    if t["id"] == row["task_id"]
                )
                require(
                    r["task_sha256"] == expected,
                    "candidate passed an obsolete case set",
                )
                row["skill_status"] = r["skill_status"]
    rounds = {}
    for n in (1, 2, 3):
        subset = [r for r in rows if r["round"] == n]
        require(
            len(subset) == catalog["counts"][str(n)], "required task missing from round"
        )
        rounds[str(n)] = {
            "ready": all(r["benchmark_status"] == "ready" for r in subset),
            "skill_complete": all(r["skill_status"] == "passed" for r in subset),
        }
    return {
        "version": 1,
        "kind": "coverage",
        "catalog": ref(catalog_path),
        "snapshot_sha256": snapshot,
        "rounds": rounds,
        "tasks": rows,
        **(
            {"admission_policy": catalog["admission_policy"]}
            if catalog.get("admission_policy")
            else {}
        ),
        "final_skill_complete": bool(snapshot)
        and all(r["skill_complete"] for r in rounds.values()),
        "cold_start_started": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    for action in (
        "prepare",
        "build",
        "verify",
        "inspect",
        "profile",
        "plan",
        "bootstrap",
        "freeze",
        "feedback",
        "qualify",
        "qualify-run",
        "evaluate",
        "export-task",
        "report",
        "publish",
        "publish-native",
        "recompute",
    ):
        p = sub.add_parser(action)
        p.add_argument("--output", required=True)
        if action in (
            "prepare",
            "build",
            "bootstrap",
            "freeze",
            "feedback",
            "qualify",
            "qualify-run",
            "evaluate",
            "export-task",
        ):
            p.add_argument("--task", required=True)
        if action == "build":
            p.add_argument("--source-a", required=True)
            p.add_argument("--source-b", required=True)
        if action in ("verify", "inspect", "profile", "plan"):
            p.add_argument("--build", required=True)
            p.add_argument("--prepared", required=True)
        if action in (
            "verify",
            "inspect",
            "profile",
            "plan",
            "build",
            "feedback",
            "qualify-run",
        ):
            p.add_argument("--device", type=int, default=0)
            p.add_argument(
                "--device-lock", default="/tmp/aprof-device-locks/device-0.lock"
            )
        if action == "plan":
            p.add_argument("--oracle-receipt", action="append", required=True)
            p.add_argument("--exporter", required=True)
            p.add_argument(
                "--mode",
                choices=("lean", "confirm", "calibration"),
                default="lean",
                help="confirm aliases lean; calibration adds AA/BB controls",
            )
            p.add_argument(
                "--case-windows",
                help="JSON case ID -> window/symptom, reason, evidence bindings",
            )
            p.add_argument(
                "--performance-scope", help="Frozen lightweight target/guard scope JSON"
            )
            p.add_argument("--comparison-kind", choices=("ds", "sc"), default="ds")
        if action == "bootstrap":
            p.add_argument("--metadata", required=True)
        if action == "profile":
            p.add_argument("--case-id", required=True)
        if action == "qualify-run":
            p.add_argument("--source-config", required=True)
            p.add_argument("--work", required=True)
            p.add_argument("--exporter", required=True)
        if action == "feedback":
            p.add_argument("--build", required=True)
            p.add_argument("--case-id", required=True)
            p.add_argument("--hypothesis", required=True)
            p.add_argument("--dimension", required=True)
            p.add_argument("--work", required=True)
            p.add_argument("--prior-stage")
            p.add_argument(
                "--stage-ledger",
                required=True,
                help="persistent evaluator-owned directory, shared by all tasks in this stage",
            )
            p.add_argument("--qualification")
            p.add_argument(
                "--mode",
                choices=("correctness", "regression", "recovery"),
                default="correctness",
            )
            p.add_argument("--exporter")
        if action == "freeze":
            p.add_argument("--additions", required=True)
            p.add_argument("--previous")
        if action in ("qualify", "evaluate"):
            p.add_argument("--evidence", required=True)
        if action == "export-task":
            p.add_argument("--source-d", required=True)
            p.add_argument("--qualification", required=True)
        if action == "report":
            p.add_argument("--catalog", required=True)
            p.add_argument("--reports", required=True)
            p.add_argument("--snapshot")
        if action == "publish":
            p.add_argument("--run", required=True)
        if action == "publish-native":
            p.add_argument("--receipt", required=True)
        if action == "recompute":
            p.add_argument("--archive", required=True)
    p = sub.add_parser("export-package")
    p.add_argument("--archive", required=True)
    p.add_argument("--sha256", required=True)
    p.add_argument("--output", required=True)
    args = parser.parse_args()
    if args.action == "export-package":
        from benchmark.hardened import export_package

        print(
            json.dumps(
                export_package(args.archive, args.sha256, args.output),
                ensure_ascii=False,
            )
        )
        return

    action = args.action
    from benchmark import execution

    if action == "prepare":
        result = {"prepared": str(execution.prepare(args.task, args.output))}
    elif action == "build":
        with tool_lock(args.device_lock):
            result = {
                "build": str(
                    execution.build(
                        args.source_a, args.source_b, args.task, args.output
                    )
                )
            }
    elif action in ("verify", "inspect"):
        with tool_lock(args.device_lock):
            result = execution.native_verify(
                args.build,
                args.prepared,
                args.output,
                args.device,
                args.device_lock,
                action,
            )
    elif action == "profile":
        from benchmark.mechanism_profile import capture

        with tool_lock(args.device_lock):
            result = capture(
                args.build,
                args.prepared,
                args.case_id,
                args.output,
                args.device,
                args.device_lock,
            )
    elif action == "plan":
        result = execution.paired_plan(
            args.build,
            args.prepared,
            args.oracle_receipt,
            args.device,
            args.device_lock,
            args.exporter,
            args.mode,
            read(args.case_windows) if args.case_windows else None,
            performance_scope=ref(args.performance_scope)
            if args.performance_scope
            else None,
            comparison_kind=args.comparison_kind,
        )
        save(args.output, result)
    elif action == "bootstrap":
        from benchmark.boundaries import bootstrap

        result = {
            "origin": "bootstrap",
            "cases": bootstrap(validate_task(read(args.task)), args.metadata),
        }
        save(args.output, result)
    elif action == "freeze":
        task = validate_task(read(args.task))
        additions = read(args.additions)
        result = freeze_cases(
            task,
            task["cases"] + additions.get("admitted_cases", additions.get("cases", [])),
            read(args.previous) if args.previous else None,
        )
        save(args.output, result)
        save(str(args.output) + ".task.json", result["task"])
    elif action == "feedback":
        from benchmark.feedback import executor
        from benchmark.cegis import expand
        from benchmark.stage import expansion_ledger, commit_expansion

        task = validate_task(read(args.task))
        hypothesis = read(args.hypothesis)
        require(
            not Path(args.output).resolve().is_relative_to("/dev/shm"),
            "feedback lineage must be persistent; use --work for raw execution",
        )
        case = next(c for c in task["cases"] if c["id"] == args.case_id)
        b = read(args.build)
        with expansion_ledger(args.stage_ledger, task["round"], task) as history:
            if args.prior_stage:
                require(
                    read(args.prior_stage)["expansions"] == history["expansions"],
                    "prior stage differs from authoritative ledger",
                )
            tools_directory = Path(str(args.output) + ".tools")
            tool_bindings = [ref(p) for p in sorted(Path(__file__).parent.glob("*.py"))]
            shutil.copytree(
                Path(__file__).parent,
                tools_directory,
                ignore=shutil.ignore_patterns("__pycache__"),
            )
            with tool_lock(args.device_lock):
                execute = executor(
                    task,
                    args.build,
                    hypothesis,
                    args.work,
                    mode=args.mode,
                    device=args.device,
                    lock=args.device_lock,
                    exporter=args.exporter,
                    qualification=read(args.qualification)
                    if args.qualification
                    else None,
                )
                result = expand(
                    task,
                    case,
                    b["roles"][1]["source_sha256"],
                    hypothesis,
                    args.dimension,
                    execute,
                    round_number=len(history["expansions"]) + 1,
                )
            for artifact in tool_bindings:
                checked(artifact)
            result["generator_snapshot"] = [
                ref(tools_directory / Path(r["path"]).name) for r in tool_bindings
            ]
            result["stage_expansion"] = len(history["expansions"]) + 1
            result["parent_stage"] = ref(args.prior_stage) if args.prior_stage else None
            result["stage_ledger"] = str(history["directory"])
            save(args.output, result)
            if result["origin"] == "cegis" and result["status"] == "incomplete":
                frozen = freeze_cases(task, task["cases"] + result["admitted_cases"])
                save(str(args.output) + ".freeze.json", frozen)
                save(str(args.output) + ".task.json", frozen["task"])
                save(
                    str(args.output) + ".stage.json",
                    {
                        "round": task["round"],
                        "expansions": history["expansions"] + [ref(args.output)],
                        "status": "incomplete",
                        "case_freeze": ref(str(args.output) + ".freeze.json"),
                        "next_task": ref(str(args.output) + ".task.json"),
                        "requires_requalification": True,
                    },
                )
                commit_expansion(history, args.output, str(args.output) + ".stage.json")
    elif action in ("qualify", "evaluate"):
        from benchmark.evidence import qualify, evaluate

        result = (qualify if action == "qualify" else evaluate)(
            validate_task(read(args.task)), read(args.evidence)
        )
        save(args.output, result)
    elif action == "qualify-run":
        from benchmark.qualification_run import run

        result = run(
            args.task,
            read(args.source_config),
            args.work,
            args.output,
            device=args.device,
            lock=args.device_lock,
            exporter=args.exporter,
        )
    elif action == "export-task":
        result = export_task(args.task, args.source_d, args.qualification, args.output)
    elif action == "publish":
        from benchmark.archive import publish

        result = publish(args.run, args.output)
    elif action == "publish-native":
        from benchmark.archive import publish_native

        result = publish_native(args.receipt, args.output)
    elif action == "recompute":
        from benchmark.archive import recompute

        result = recompute(args.archive)
        save(args.output, result)
    else:
        result = coverage(args.catalog, args.reports, args.snapshot)
        save(args.output, result)
    print(
        json.dumps(
            {
                "action": action,
                "output": str(Path(args.output).resolve()),
                "status": result.get("status", "written"),
            },
            ensure_ascii=False,
        )
    )


if __name__ == "__main__":
    main()

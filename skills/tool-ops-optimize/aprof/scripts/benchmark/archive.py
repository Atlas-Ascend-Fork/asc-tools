# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Publish derived results after raw replay; later recomputation is not raw replay."""

from datetime import datetime, timezone
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys

from .contract import checked, digest, read, ref, require, save


def preserve_build(manifest, output):
    """Keep source and recipe snapshots, never native outputs, binaries or logs."""
    build = read(manifest)
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    root = Path(build["binary"]).parent.parent
    shutil.copy2(manifest, output / "build-manifest.json")
    for name in (
        "CMakeLists.txt",
        "runner.asc",
        "runner_v3.asc",
        "module_api.h",
        "module_api_v3.h",
        "paired_task.h",
        "device_shared_timing.h",
        "device_task_profile.h",
        "role_0.asc",
        "role_1.asc",
    ):
        shutil.copy2(root / name, output / name)
    for name in ("source_0", "source_1", "runtime"):
        shutil.copytree(
            root / name, output / name, ignore=shutil.ignore_patterns("__pycache__")
        )
    for item in build.get("build_recipe", []):
        path = checked(item)
        relative = path.relative_to(root / "build")
        dest = output / "recipe" / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, dest)
    save(
        output / "preservation.json",
        {
            "compiled_dependency_closure_recorded": bool(
                build.get("dependency_closure")
            ),
            "build_recipe_recorded": bool(build.get("build_recipe")),
            "legacy_evidence_only": not bool(
                build.get("dependency_closure") and build.get("build_recipe")
            ),
        },
    )


def publish_native(receipt_path, output):
    from .admission import native_receipt

    receipt = read(receipt_path)
    build = checked(receipt["build"])
    prepared = checked(receipt["prepared"])
    task = read(checked(read(prepared)["task"]))
    native_receipt(receipt_path, build, prepared, task)
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    preserve_build(build, output / "build-source")
    shutil.copy2(receipt_path, output / "correctness.json")
    save(output / "task.json", task)
    result = {
        "version": 1,
        "kind": "native_correctness_archive",
        "status": "passed",
        "raw_last_replayed_at": datetime.now(timezone.utc).isoformat(),
        "raw_receipt": ref(receipt_path),
        "raw_retention": "ephemeral",
        "source_and_oracle_retained": True,
        "files": {
            p.relative_to(output).as_posix(): digest(p)
            for p in sorted(output.rglob("*"))
            if p.is_file()
        },
    }
    save(output / "archive.json", result)
    return result


def publish(run, output):
    run = Path(run).resolve()
    output = Path(output).resolve()
    p = subprocess.run(
        [sys.executable, str(run / "collector/compare.py"), "replay", str(run)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=3600,
    )
    require(
        p.returncode == 0,
        "raw replay failed; cannot publish qualified measurement: " + p.stderr[-1500:],
    )
    output.mkdir(parents=True, exist_ok=False)
    for name in ("plan.json", "results.json", "collector-source.json"):
        shutil.copy2(run / name, output / name)
    for name in ("first-results.json", "repeat.json", "report.csv"):
        if (run / name).exists():
            shutil.copy2(run / name, output / name)
    shutil.copytree(
        run / "collector",
        output / "collector",
        ignore=shutil.ignore_patterns("__pycache__"),
    )
    plan = read(run / "plan.json")
    preserved = {}
    for request in plan["requests"]:
        builds = [
            item
            for item in request["bindings"]
            if Path(item["path"]).name == "build-manifest.json"
        ]
        if builds:
            require(len(builds) == 1, "ambiguous build identity")
            manifest = checked(builds[0])
            if (
                read(manifest).get("module_api_version") == 3
                and digest(manifest) not in preserved
            ):
                preserve_build(manifest, output / ("build-source-" + request["id"]))
                preserved[digest(manifest)] = "build-source-" + request["id"]
    receipts = {}
    for path in sorted(run.glob("comparison-*/receipt.json")):
        receipts[path.parent.name] = read(path)
    save(output / "process-identities.json", receipts)
    result = {
        "version": 1,
        "kind": "derived_measurement_archive",
        "raw_replay_completed_at": datetime.now(timezone.utc).isoformat(),
        "raw_run": str(run),
        "raw_retention": "ephemeral",
        "later_recompute_is_raw_replay": False,
        "files": {
            p.relative_to(output).as_posix(): digest(p)
            for p in sorted(output.rglob("*"))
            if p.is_file()
        },
    }
    save(output / "archive.json", result)
    return result


def recompute(directory):
    directory = Path(directory).resolve()
    archive = read(directory / "archive.json")
    require(archive["kind"] == "derived_measurement_archive", "not a derived archive")
    for name, sha in archive["files"].items():
        require(
            not Path(name).is_absolute() and ".." not in Path(name).parts,
            "unsafe archive entry",
        )
        checked({"path": str(directory / name), "sha256": sha})
    script = directory / "collector/paired_stats.py"
    spec = importlib.util.spec_from_file_location("_archived_paired_stats", script)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    plan, results = read(directory / "plan.json"), read(directory / "results.json")
    for row in results.values():
        if plan.get("admission_policy"):
            require(
                plan["admission_policy"]
                in getattr(
                    module,
                    "ADMISSION_POLICIES",
                    (getattr(module, "LIGHTWEIGHT_POLICY", None),),
                ),
                "unknown archived admission policy",
            )
            method = (
                module.decide_capability_median
                if plan["admission_policy"]
                == getattr(module, "CAPABILITY_POLICY", None)
                else module.decide_median
            )
            actual = method(
                row["processes"], **plan["performance_rules"][row["case_id"]]
            )
        else:
            actual = module.decide(row["processes"], **plan["decision"])
        require(
            all(row.get(k) == v for k, v in actual.items()),
            "derived statistics differ from archive",
        )
    return {
        "status": "passed",
        "kind": "derived_statistics_recomputation",
        "raw_replay_completed": False,
        "archive": ref(directory / "archive.json"),
        "cases": len(results),
        "raw_last_replayed_at": archive["raw_replay_completed_at"],
    }

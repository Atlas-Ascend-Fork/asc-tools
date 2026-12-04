# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Host-only full-candidate build and reusable, source/config-bound receipt.

The two adapters run their complete device compilation and final link. An O
statement, a small probe, or an independently supplied manifest is not a receipt.
"""

from datetime import datetime, timezone
import os
from pathlib import Path
import signal
import shutil
import shlex
import subprocess
import sys
import time

from benchmark.contract import checked, identity, read, ref, require, source_files

SCRIPTS = Path(__file__).resolve().parent


def configuration(task, override=None):
    env = task.get("environment", {})
    value = {
        "backend": "benchmark" if task.get("adapter") == "tensors-v3" else "native",
        "operator": task.get("operator"),
        "sdk": env.get("sdk", "/usr/local/Ascend/cann-9.0.0"),
        "timeout_seconds": 600,
        "max_attempts": 3,
        "max_receipt_age_seconds": 86400,
    }
    if task.get("benchmark_task"):
        value["task"] = ref(task["benchmark_task"])
    require(
        not override or set(override) <= set(value), "unsupported build configuration"
    )
    value.update(override or {})
    require(
        value["backend"] in ("native", "benchmark"),
        "full candidate build adapter required",
    )
    require(
        type(value["max_attempts"]) is int and 1 <= value["max_attempts"] <= 5,
        "build attempts must be 1..5",
    )
    require(
        type(value["timeout_seconds"]) is int and 1 <= value["timeout_seconds"] <= 1800,
        "build timeout must be 1..1800 seconds",
    )
    require(
        type(value["max_receipt_age_seconds"]) is int
        and value["max_receipt_age_seconds"] >= value["timeout_seconds"],
        "receipt lifetime must cover the complete build timeout",
    )
    return value


def environment(config):
    sdk = Path(config["sdk"]).resolve(strict=True)
    env = dict(os.environ)
    env.update(
        ASCEND_HOME_PATH=str(sdk),
        ASCEND_TOOLKIT_HOME=str(sdk),
        PATH=str(sdk / "bin") + ":" + env.get("PATH", ""),
        LD_LIBRARY_PATH=str(sdk / "lib64")
        + ":"
        + str(sdk / "aarch64-linux/lib64")
        + ":"
        + env.get("LD_LIBRARY_PATH", ""),
        PYTHONDONTWRITEBYTECODE="1",
    )
    return env


def build_identity(config):
    env = environment(config)
    sdk = Path(config["sdk"]).resolve()
    adapter = SCRIPTS / (
        "correctness/native.py"
        if config["backend"] == "native"
        else "benchmark/execution.py"
    )
    return {
        "configuration": config,
        "compiler": ref(sdk / "bin/bisheng"),
        "adapter": ref(adapter),
        "host_builder": ref(__file__),
        "tools": [ref(shutil.which(name)) for name in ("cmake", "make")],
        "sdk_versions": [
            ref(p) for p in sorted((sdk / "share/info").glob("*/version.info"))
        ],
        "environment": {
            key: env.get(key, "")
            for key in (
                "ASCEND_HOME_PATH",
                "PATH",
                "LD_LIBRARY_PATH",
                "CMAKE_PREFIX_PATH",
                "CC",
                "CXX",
                "CFLAGS",
                "CXXFLAGS",
                "LDFLAGS",
            )
        },
    }


def execute(source, folder, config):
    """Only this host path issues successful receipts; never accepts model build claims."""
    folder = Path(folder)
    output = folder / "build"
    if config["backend"] == "native":
        argv = [
            sys.executable,
            str(SCRIPTS / "correctness/native.py"),
            "build",
            "--source",
            str(source),
            "--output",
            str(output),
        ]
    else:
        task = checked(config["task"])
        argv = [
            sys.executable,
            str(SCRIPTS / "benchmark/cli.py"),
            "build",
            "--source-a",
            str(source),
            "--source-b",
            str(source),
            "--task",
            str(task),
            "--output",
            str(output),
        ]
    with (
        (folder / "stdout.log").open("w") as stdout,
        (folder / "stderr.log").open("w") as stderr,
    ):
        proc = subprocess.Popen(
            argv,
            stdout=stdout,
            stderr=stderr,
            env=environment(config),
            start_new_session=True,
        )
        try:
            returncode = proc.wait(timeout=config["timeout_seconds"])
        except BaseException:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
            raise
    require(returncode == 0, "complete candidate build failed; see build logs")
    manifest_path = output / "build-manifest.json"
    manifest = read(manifest_path)
    bindings = [ref(manifest["binary"])]
    require(bindings[0]["sha256"] == manifest["binary_sha256"], "built binary mismatch")
    for role in manifest.get("roles", []):
        require(
            ref(role["binary"])["sha256"] == role["binary_sha256"],
            "built role mismatch",
        )
        bindings.append(ref(role["binary"]))
    bindings += manifest.get("bindings", [])
    # Native's original manifest predates recipe binding. Bind generated flags/link
    # recipes and compiler dependency files here, without changing its oracle ABI.
    for path in sorted(output.rglob("*")):
        if path.is_file() and (
            path.name in ("CMakeCache.txt", "flags.make", "link.txt", "build.make")
            or path.suffix == ".d"
        ):
            bindings.append(ref(path))
            if path.suffix == ".d":
                for name in shlex.split(
                    path.read_text().replace("\\\n", " ").split(":", 1)[-1]
                ):
                    dependency = Path(name)
                    if not dependency.is_absolute():
                        dependency = path.parent / dependency
                    if dependency.is_file():
                        bindings.append(ref(dependency))
    unique = {}
    for binding in bindings:
        require(
            unique.get(binding["path"], binding) == binding,
            "dependency changed while binding build",
        )
        unique[binding["path"]] = binding
    return {
        "manifest": ref(manifest_path),
        "artifacts": list(unique.values()),
        "coverage": ["device_compile", "final_link"],
    }


def run(source, folder, config, plan):
    """Keep failed attempts too; caller serializes this with the active O request."""
    started = time.monotonic()
    checked(plan)
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=False)
    before = source_files(source)
    result = {
        "source_files": before,
        "source_sha256": identity(before),
        "plan": plan,
        "created_at": datetime.now(timezone.utc).isoformat(),
        "status": "failed",
    }
    try:
        snapshot = folder / "source"
        shutil.copytree(source, snapshot)
        require(
            source_files(snapshot) == before, "source changed while snapshotting build"
        )
        result["source_snapshot"] = str(snapshot)
        result["build_identity"] = build_identity(config)
        result.update(execute(snapshot, folder, config))
        require(source_files(source) == before, "source changed during complete build")
        require(
            build_identity(config) == result["build_identity"],
            "build configuration changed during build",
        )
        result["status"] = "passed"
    except (ValueError, OSError, RuntimeError, subprocess.TimeoutExpired) as exc:
        result["error"] = str(exc)
    result["logs"] = [
        ref(p)
        for p in sorted(folder.rglob("*"))
        if p.is_file() and (p.suffix == ".log" or p.name in ("stdout", "stderr"))
    ]
    if result["status"] == "failed":
        # Return actual diagnostic lines, keeping every full log by ID/path.
        lines = []
        for binding in result["logs"]:
            for line in checked(binding).read_text(errors="replace").splitlines():
                if any(
                    word in line.lower()
                    for word in ("error:", "undefined", "failed", "__multi3")
                ):
                    if line not in lines:
                        lines.append(line)
        result["diagnostics"] = lines[-12:]
    result["elapsed_seconds"] = time.monotonic() - started
    result["timing_scope"] = (
        "source/config checks, snapshot, full compile/link, dependency binding and diagnostics"
    )
    return result


def verify(binding, source, config, plan):
    checked(plan)
    result = read(checked(binding))
    require(
        result.get("status") == "passed"
        and result.get("coverage") == ["device_compile", "final_link"],
        "successful full device compile and final link required",
    )
    created = datetime.fromisoformat(result["created_at"])
    require(
        created.tzinfo is not None
        and -5
        <= time.time() - created.timestamp()
        <= config.get("max_receipt_age_seconds", 86400),
        "expired or future-dated build receipt; a fresh complete build is required",
    )
    require(
        result["source_files"] == source_files(source),
        "stale build receipt: source changed",
    )
    require(
        result["source_files"] == source_files(result["source_snapshot"]),
        "built source snapshot changed",
    )
    require(
        result["build_identity"] == build_identity(config),
        "stale build receipt: build configuration changed",
    )
    require(result["plan"] == plan, "stale build receipt: selected plan changed")
    checked(result["manifest"])
    for item in result["artifacts"] + result["logs"]:
        checked(item)
    return result

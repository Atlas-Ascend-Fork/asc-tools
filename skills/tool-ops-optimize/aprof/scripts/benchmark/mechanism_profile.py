# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Source-bound mechanism observations for a complete ABI v3 invocation.

The paired Task collector, not msprof-op, remains the performance gate.
"""

import json
import os
from pathlib import Path
import shlex
import shutil
import sys

from .contract import checked, ram_path, ref, require, save
from .execution import bindings, cases_for, logged, native_verify, verifier_argv


def capture(
    build_path,
    prepared_path,
    case_id,
    output,
    device=0,
    lock="/tmp/aprof-device-locks/device-0.lock",
    tool=None,
):
    b, p, task, _ = bindings(build_path, prepared_path)
    selected = [c for c in cases_for(b, p) if c["id"] == case_id]
    require(len(selected) == 1, "profile case is not in the frozen task")
    output = ram_path(output)
    output.mkdir(parents=True, exist_ok=False)
    tool = Path(tool or shutil.which("msprof") or "/missing/msprof").resolve(
        strict=True
    )
    metadata = native_verify(
        build_path, prepared_path, output / "metadata", device, lock, "inspect"
    )
    sequences = [
        row["kernel_names"] for row in metadata["metadata"] if row["case_id"] == case_id
    ]
    expected = sorted({name for sequence in sequences for name in sequence})
    count = 8 * sum(map(len, sequences))
    require(
        0 < count <= 5000, "complete invocation exceeds msprof-op launch-count capacity"
    )
    tsv = output / "cases.tsv"
    tsv.write_text("\t".join([case_id] + selected[0]["argv"]) + "\n")
    application = [
        b["binary"],
        "--device",
        "0",
        "--action",
        "verify",
        "--case-file",
        str(tsv),
    ]
    env = dict(
        os.environ,
        ASCEND_RT_VISIBLE_DEVICES=str(device),
        OMP_NUM_THREADS="1",
        MKL_NUM_THREADS="1",
    )
    result = {
        "version": 1,
        "kind": "mechanism_profile",
        "status": "failed",
        "performance_gate": False,
        "build": ref(build_path),
        "prepared": ref(prepared_path),
        "tool": ref(tool),
        "case_id": case_id,
        "sources": [r["source_sha256"] for r in b["roles"]],
        "metadata": ref(output / "metadata/metadata.json"),
        "protocol": {
            "warmup": 0,
            "launch_count": count,
            "replay_mode": "application",
            "native_code_copies_per_role": 8,
        },
        "limitations": [
            "Profiler counters alone do not prove overlap or a bottleneck.",
            "Use the paired collector to verify the ordered complete Task sequence and timing.",
            "Profiler replay is exploratory; every resulting output must still pass its oracle.",
        ],
    }
    try:
        import fcntl

        with Path(lock).open("a") as lease:
            fcntl.flock(lease, fcntl.LOCK_EX)
            execution = logged(
                [
                    tool,
                    "op",
                    "--warm-up=0",
                    f"--launch-count={count}",
                    "--replay-mode=application",
                    "--aic-metrics=Default",
                    "--output=" + str(output / "raw"),
                    "--application=" + shlex.join(application),
                ],
                output / "capture",
                cwd=output,
                env=env,
                timeout=task["resources"]["native_timeout_seconds"],
            )
        result["execution"] = execution
        bindings(build_path, prepared_path)
        oracle = logged(
            verifier_argv(build_path, prepared_path)
            + ["--process-directory", str(output), "--native"],
            output / "oracle",
            env=env,
        )
        verified = json.loads(checked(oracle["stdout"]).read_text())
        require(
            verified["status"] == "passed" and verified["case_ids"] == [case_id],
            "profiled output failed independent oracle",
        )
        result.update(oracle=oracle, oracle_checks=len(verified["checks"]))
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "profiling"))
        from parse_msprof import parse

        observations = [parse(output / "raw", name) for name in expected]
        save(output / "observations.json", observations)
        result.update(
            status="passed",
            execution=execution,
            oracle=oracle,
            oracle_checks=len(verified["checks"]),
            observations=ref(output / "observations.json"),
            kernels=expected,
        )
    except (ValueError, RuntimeError, OSError) as exc:
        result["error"] = {"type": type(exc).__name__, "message": str(exc)}
    save(output / "profile.json", result)
    return result

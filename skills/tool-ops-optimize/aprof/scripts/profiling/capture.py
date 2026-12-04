#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Independent msprof-op mechanism capture; never an optimization acceptance gate."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "correctness"))
from native import (
    device_lock,
    ensure_case,
    logged,
    native_command,
    read,
    source_files,
    source_hash,
)
from oracle import digest, ref, save, verify_output
from parse_msprof import parse


def capture(
    binary,
    source,
    prepared,
    case_id,
    operator,
    output,
    device,
    lock,
    captures=1,
    warmup=5,
    timeout=900,
    tool=None,
):
    if captures < 1 or warmup < 0 or warmup > 500:
        raise ValueError("invalid capture count or warmup")
    tool = Path(tool or shutil.which("msprof") or "/missing/msprof").resolve(
        strict=True
    )
    binary, source, output = (
        Path(binary).resolve(strict=True),
        Path(source).resolve(strict=True),
        Path(output).resolve(),
    )
    prepared_data = read(Path(prepared) / "prepared.json")
    if prepared_data["operator"] != operator:
        raise ValueError("prepared/operator mismatch")
    case = ensure_case(prepared_data, case_id)
    output.mkdir(parents=True, exist_ok=False)
    identity = {
        "binary": ref(binary),
        "source_sha256": source_hash(source),
        "source_files": source_files(source),
        "tool": ref(tool),
        "case": case,
        "logical_device": device,
        "environment": {
            key: os.environ.get(key)
            for key in (
                "ASCEND_HOME_PATH",
                "ASCEND_RT_VISIBLE_DEVICES",
                "ASCEND_VISIBLE_DEVICES",
            )
        },
    }
    toolkit = Path(os.environ.get("ASCEND_HOME_PATH", "/usr/local/Ascend/cann-9.0.0"))
    version_file = (
        toolkit / (platform.machine() + "-linux") / "ascend_toolkit_install.info"
    )
    if version_file.is_file():
        identity["toolkit_install_info"] = ref(version_file)
    logged([tool, "op", "--help"], output / "capabilities", timeout=60)
    records = []
    for i in range(captures):
        directory = output / f"capture-{i:03d}"
        directory.mkdir()
        actual = directory / "output.bin"
        command = native_command(operator, binary, case, actual, device)
        argv = [
            tool,
            "op",
            f"--warm-up={warmup}",
            "--launch-count=1",
            "--aic-metrics=Default",
            "--output=" + str(directory / "raw"),
            "--application=" + shlex.join(command),
        ]
        record = {"capture_id": i, "status": "failed"}
        try:
            with device_lock(lock, timeout):
                execution = logged(argv, directory / "execution", timeout=timeout)
            if (
                digest(binary) != identity["binary"]["sha256"]
                or source_files(source) != identity["source_files"]
            ):
                raise ValueError("source/binary changed during profile")
            receipt = verify_output(
                case,
                actual,
                directory / "oracle.json",
                {"kind": "profiled_native", "execution": execution},
            )
            if receipt["status"] != "passed":
                raise ValueError("profile output failed independent oracle")
            observations = parse(directory / "raw", operator + "_kernel")
            observations.update(capture_id=i, identity=identity)
            save(directory / "observations.json", observations)
            record.update(
                status="passed",
                observations=ref(directory / "observations.json"),
                oracle=ref(directory / "oracle.json"),
                execution=execution,
            )
        except Exception as exc:
            record["error"] = {"type": type(exc).__name__, "message": str(exc)}
        records.append(record)
    result = {
        "version": 1,
        "kind": "mechanism_profile",
        "status": "passed"
        if all(r["status"] == "passed" for r in records)
        else "failed",
        "identity": identity,
        "protocol": {
            "aic_metrics": "Default",
            "profiler_replay_warmup": warmup,
            "launch_count_per_capture": 1,
            "captures": captures,
        },
        "captures": records,
        "performance_gate": False,
        "interpretation": "exploratory" if captures == 1 else "repeated_observations",
    }
    save(output / "profile.json", result)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in (
        "binary",
        "source",
        "prepared",
        "case-id",
        "operator",
        "output",
        "device-lock",
    ):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--device", type=int, default=0)
    parser.add_argument("--captures", type=int, default=1)
    parser.add_argument("--warmup", type=int, default=5)
    parser.add_argument("--timeout", type=float, default=900)
    parser.add_argument("--tool")
    args = parser.parse_args()
    value = capture(
        args.binary,
        args.source,
        args.prepared,
        args.case_id,
        args.operator,
        args.output,
        args.device,
        args.device_lock,
        args.captures,
        args.warmup,
        args.timeout,
        args.tool,
    )
    print(
        json.dumps(
            {
                "status": value["status"],
                "profile": str(Path(args.output).resolve() / "profile.json"),
            }
        )
    )
    if value["status"] != "passed":
        raise SystemExit(1)


if __name__ == "__main__":
    main()

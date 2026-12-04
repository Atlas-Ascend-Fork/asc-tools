# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Check declared source identities against the actual compilation snapshots."""

import json
from pathlib import Path
import subprocess
import sys

from .contract import checked, digest, identity, read, require, source_files


def build_sources(build):
    require(
        build.get("module_api_version") == 3 and len(build["roles"]) == 2,
        "tensor ABI requires exactly two roles",
    )
    bound = {}
    for item in build["bindings"]:
        require(
            item["path"] not in bound or bound[item["path"]] == item["sha256"],
            "conflicting dependency identities",
        )
        bound[item["path"]] = item["sha256"]
    sources = []
    for i, role in enumerate(build["roles"]):
        # The binary path also survives derived CEGIS manifests in other folders.
        snapshot = Path(role["binary"]).parent.parent / f"source_{i}"
        actual = source_files(snapshot)
        require(
            actual == role["source_files"]
            and identity(actual) == role["source_sha256"],
            "declared source differs from compiled snapshot",
        )
        for name, sha in actual.items():
            require(
                bound.get(str((snapshot / name).resolve())) == sha,
                "compiled source missing from dependency closure",
            )
        require(
            bound.get(role["binary"]) == role["binary_sha256"],
            "role binary is not bound",
        )
        checked({"path": role["binary"], "sha256": role["binary_sha256"]})
        require(
            len(role["copies"]) == 8 and len({c["path"] for c in role["copies"]}) == 8,
            "eight distinct code copies required",
        )
        for item in role["copies"]:
            require(
                item["sha256"] == role["binary_sha256"]
                and bound.get(item["path"]) == item["sha256"],
                "replica differs from its role binary",
            )
        sources.append(role["source_sha256"])
    return sources


def case_arguments(build, prepared):
    return [
        {
            "id": item["case"]["id"],
            "argv": [
                "--spec",
                item["spec"]["path"],
                "--module-a",
                build["roles"][0]["binary"],
                "--module-b",
                build["roles"][1]["binary"],
                "--device",
                "0",
            ],
        }
        for item in prepared["cases"]
    ]


def native_receipt(path, build_path, prepared_path, task):
    """Replay actual snapshots; a passed label or hash list alone is insufficient."""
    build, prepared, receipt = read(build_path), read(prepared_path), read(path)
    require(
        receipt.get("producer") == "npu_abi_v3"
        and receipt.get("full_scope") is True
        and receipt.get("status") == "passed",
        "passed full-scope NPU oracle receipt required",
    )
    require(
        receipt["task_sha256"] == identity(task)
        and receipt["oracle"] == build["oracle"],
        "receipt task/oracle mismatch",
    )
    require(
        receipt["sources"] == build_sources(build), "receipt source role/order mismatch"
    )
    require(
        receipt["build"]
        == {"path": str(Path(build_path).resolve()), "sha256": digest(build_path)},
        "receipt belongs to another build",
    )
    require(
        receipt["prepared"]
        == {
            "path": str(Path(prepared_path).resolve()),
            "sha256": digest(prepared_path),
        },
        "receipt belongs to another input preparation",
    )
    require(
        receipt["case_ids"] == [c["id"] for c in task["cases"]],
        "receipt case scope differs from frozen task",
    )
    require(
        receipt["input_identity"] == identity([c["inputs"] for c in prepared["cases"]]),
        "receipt input identity mismatch",
    )
    execution = receipt["execution"]
    require(execution["returncode"] == 0, "native verification failed")
    directory = checked(execution["stdout"]).parent.parent
    checked(execution["stderr"])
    expected = "".join(
        "\t".join([c["id"]] + c["argv"]) + "\n" for c in case_arguments(build, prepared)
    )
    require(
        (directory / "cases.tsv").read_text() == expected,
        "native execution arguments differ from frozen cases",
    )
    for item in receipt["files"]:
        checked(item)
    validator = Path(build_path).parent / "runtime/benchmark/verify_snapshots.py"
    require(
        any(
            item["path"] == str(validator.resolve())
            and item["sha256"] == digest(validator)
            for item in build["bindings"]
        ),
        "unbound native validator",
    )
    result = subprocess.run(
        [
            sys.executable,
            str(validator),
            "--build",
            str(build_path),
            "--prepared",
            str(prepared_path),
            "--process-directory",
            str(directory),
            "--native",
        ],
        capture_output=True,
        text=True,
        timeout=1800,
    )
    require(
        result.returncode == 0,
        "native snapshot replay rejected: " + result.stderr[-1000:],
    )
    actual = json.loads(result.stdout)
    require(
        actual["status"] == "passed"
        and all(receipt.get(k) == v for k, v in actual.items()),
        "native receipt differs from actual snapshot replay",
    )
    metadata = {}
    for line in checked(execution["stdout"]).read_text().splitlines():
        if not line.startswith("PAIR_METADATA_JSON:"):
            continue
        item = json.loads(line.split(":", 1)[1])
        key = item["case_id"], item["role"]
        require(
            key not in metadata and key[1] in (0, 1),
            "duplicate/invalid native role metadata",
        )
        names = item["kernel_names"]
        require(
            names and all(isinstance(name, str) and name for name in names),
            "empty native kernel sequence",
        )
        require(
            0 <= item["workspace_bytes"] <= task["resources"]["max_workspace_bytes"],
            "native workspace cap exceeded",
        )
        metadata[key] = item
    require(
        set(metadata) == {(c["id"], r) for c in task["cases"] for r in (0, 1)},
        "native metadata scope differs from task",
    )
    return metadata

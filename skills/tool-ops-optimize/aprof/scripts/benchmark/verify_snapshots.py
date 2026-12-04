# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Trusted post-collection validation, also rerun by the frozen replay collector."""

import argparse
import json
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from benchmark.contract import checked, identity, read, ref, require, validate_task
from benchmark.oracles import oracle_identity, read_tensor, reference, verify
from benchmark.admission import build_sources


def validate(build_path, prepared_path, directory, native=False):
    b, p = read(build_path), read(prepared_path)
    build_sources(b)
    require(
        b["task_sha256"] == p["task_sha256"]
        and b["oracle"] == p["oracle"] == oracle_identity(),
        "oracle/build/prepared binding changed",
    )
    task = validate_task(read(checked(p["task"])))
    require(
        identity(task) == b["task_sha256"]
        and task["cases"] == [c["case"] for c in p["cases"]],
        "prepared task scope changed",
    )
    for artifact in b["bindings"]:
        checked(artifact)
    directory = Path(directory).resolve()
    ids = [
        line.split("\t")[0]
        for line in (directory / "cases.tsv").read_text().splitlines()
    ]
    by_id = {c["case"]["id"]: c for c in p["cases"]}
    require(
        ids and len(ids) == len(set(ids)) and set(ids) <= set(by_id),
        "invalid execution case roster",
    )
    files, results = [], []
    for key in ids:
        item = by_id[key]
        case = item["case"]
        root = directory / "snapshots" / key
        inputs = [
            read_tensor(checked(r), t) for r, t in zip(item["inputs"], case["inputs"])
        ]
        references = (reference(case, inputs), reference(case, inputs, False))
        manifest = root / "snapshots.json"
        snapshots = read(manifest)
        files.append(ref(manifest))
        require(
            len(snapshots) in ((16,) if native else (17, 19)),
            "missing/extra output snapshots",
        )
        expected_prechecks = [0] * 8 + [1] * 8
        # Logical roles can be reversed by the paired protocol.
        actual = [s["role"] for s in snapshots[:16]]
        require(
            actual in (expected_prechecks, [1 - r for r in expected_prechecks]),
            "code copy checks missing/reordered",
        )
        require(
            all(s["phase"] == "before" for s in snapshots[:16]),
            "incorrect precheck phases",
        )
        phases = [s["phase"] for s in snapshots[16:]]
        require(
            phases
            == (
                []
                if native
                else ["ab"]
                if len(snapshots) == 17
                else ["aa_before", "ab", "bb_after"]
            ),
            "stage snapshots missing/reordered",
        )
        for j, snap in enumerate(snapshots):
            require(
                snap["role"] in (0, 1)
                and snap["outputs"]
                == [f"{j}-{i}.bin" for i in range(len(case["outputs"]))],
                "snapshot output roster changed",
            )
            outputs = [
                read_tensor(root / name, t)
                for name, t in zip(snap["outputs"], case["outputs"])
            ]
            files += [ref(root / name) for name in snap["outputs"]]
            result = verify(case, inputs, outputs, references)
            results.append(
                {"case_id": key, "snapshot": j, "role": snap["role"], **result}
            )
    return {
        "version": 1,
        "status": "passed" if all(r["passed"] for r in results) else "failed",
        "task_sha256": b["task_sha256"],
        "sources": [r["source_sha256"] for r in b["roles"]],
        "oracle": b["oracle"],
        "case_ids": ids,
        "input_identity": identity([c["inputs"] for c in p["cases"]]),
        "files": files,
        "checks": results,
    }


if __name__ == "__main__":
    # This standalone verifier uses CPU tensors only. Loading accelerator
    # extensions adds seconds of startup without contributing to the oracle.
    os.environ["TORCH_DEVICE_BACKEND_AUTOLOAD"] = "0"
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "prepared", "process-directory"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--native", action="store_true")
    args = parser.parse_args()
    result = validate(args.build, args.prepared, args.process_directory, args.native)
    print(json.dumps(result, allow_nan=False))
    raise SystemExit(0 if result["status"] == "passed" else 1)

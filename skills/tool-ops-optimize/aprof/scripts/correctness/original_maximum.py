# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Task-bound adapter for the unchanged public Maximum R0 generator/comparator.

No experiment path or runtime directory is implicit. The admission contract pins
the original scripts, while every receipt also binds the task, inputs and adapter.
"""

import importlib.metadata
import json
import math
from pathlib import Path
import sys
import tempfile

from oracle import checked, digest, ref, save

HERE = Path(__file__).resolve().parent
CONTRACT = HERE.parent / "measurement/paired_task/original_maximum_contract.json"
POLICY = {
    "golden_precision": "original_R0_torch.maximum_native_dtype",
    "comparator": "original_R0_verify_result.py_unchanged",
}
COMMIT = "original_R0_SOURCE-MANIFEST.json"


def scripts(case):
    contract = json.loads(CONTRACT.read_text())
    files = case["original_scripts"]
    if set(files) != {"cases.py", "gen_data.py", "verify_result.py"}:
        raise ValueError("original Maximum needs the complete frozen script set")
    paths = {name: checked(binding) for name, binding in files.items()}
    for name, path in paths.items():
        if digest(path) != contract["original_files"][name]:
            raise ValueError(
                "original Maximum script differs from the admission contract: " + name
            )
    if len({p.parent for p in paths.values()}) != 1:
        raise ValueError("original scripts must share their import directory")
    checked(case["original_task"])
    return paths


def ensure_case(prepared, case_id):
    from native import logged

    if isinstance(prepared, (str, Path)):
        prepared = json.loads((Path(prepared) / "prepared.json").read_text())
    checked(prepared["task"])
    spec = next(c for c in prepared["cases"] if c["id"] == case_id)
    paths = scripts(spec)
    path = Path(spec["metadata"])
    if path.exists():
        case = json.loads(path.read_text())
        if any(case[k] != v for k, v in spec.items() if k != "inputs"):
            raise ValueError("original case metadata changed")
        for binding in case["inputs"] + [case["original_metadata"]]:
            checked(binding)
        return case
    directory = path.parent
    generated_root = directory.parent / "original-data"
    logged(
        [
            sys.executable,
            paths["gen_data.py"],
            "--case",
            str(spec["original_case_id"]),
            "--output",
            generated_root,
        ],
        directory.parent / ("generate-" + case_id),
    )
    metadata = generated_root / f"case_{spec['original_case_id']:02d}" / "metadata.json"
    result = json.loads(metadata.read_text())
    if any(result[k] != spec[k] for k in ("input_shapes", "dtype", "output_shape")):
        raise ValueError("original generator geometry differs from task")
    case = {
        **spec,
        "inputs": [ref(result["x1"]), ref(result["x2"])],
        "generator_files": {
            name: ref(paths[name]) for name in ("cases.py", "gen_data.py")
        },
        "original_metadata": ref(metadata),
    }
    save(path, case)
    return case


def compare(case, actual_path, *, recompute=False):
    from native import logged

    paths = scripts(case)
    for binding in case["inputs"]:
        checked(binding)
    root = Path(case["metadata"]).parent.parent / "oracle-executions"
    root.mkdir(exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix=case["id"] + "-", dir=root))
    metadata = {
        **case,
        "case_id": case["original_case_id"],
        "numel": math.prod(case["output_shape"]),
        "x1": case["inputs"][0]["path"],
        "x2": case["inputs"][1]["path"],
        "output": str(Path(actual_path).resolve()),
    }
    save(directory / "metadata.json", metadata)
    try:
        logged(
            [
                sys.executable,
                paths["verify_result.py"],
                "--metadata",
                directory / "metadata.json",
            ],
            directory / "command",
        )
    except RuntimeError:
        if not (directory / "result.json").exists():
            raise
    result = json.loads((directory / "result.json").read_text())
    result["execution_ref"] = ref(directory / "command/execution.json")
    return result


def verify_output(case, actual_path, receipt_path, producer):
    paths = scripts(case)
    result = compare(case, actual_path)
    files = {name: ref(path) for name, path in paths.items()}
    files.update(
        {
            "oracle.py": ref(HERE / "oracle.py"),
            "original_maximum.py": ref(__file__),
            "original-task.json": case["original_task"],
        }
    )
    files.update(
        {"input-" + str(i): binding for i, binding in enumerate(case["inputs"])}
    )
    receipt = {
        "version": 1,
        "status": "passed" if result["passed"] else "failed",
        "case": case,
        "policy": POLICY,
        "upstream_commit": COMMIT,
        "producer": producer,
        "environment": {
            "python": ref(sys.executable),
            "torch": importlib.metadata.version("torch"),
        },
        "replay": {"mode": "original_R0_python", "files": files},
        "checks": [
            {
                "actual": ref(actual_path),
                "dtype": case["dtype"],
                "oracle_path": "actual.bin",
            }
        ],
        "result": result,
    }
    save(receipt_path, receipt)
    return receipt


def replay(receipt_path):
    receipt = json.loads(Path(receipt_path).read_text())
    if receipt["policy"] != POLICY or receipt["upstream_commit"] != COMMIT:
        raise ValueError("original Maximum policy changed")
    for binding in receipt["replay"]["files"].values():
        checked(binding)
    result = compare(
        receipt["case"], checked(receipt["checks"][0]["actual"]), recompute=True
    )
    if result["passed"] != (receipt["status"] == "passed"):
        raise ValueError("original Maximum replay verdict changed")
    return {
        "status": receipt["status"],
        "case_id": receipt["case"]["id"],
        "replayed": True,
        "result": result,
    }

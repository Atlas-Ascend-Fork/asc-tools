# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Frozen CANN-Bench golden/comparator execution; no hand-written tolerance rules."""

from __future__ import annotations

import hashlib
import importlib.metadata
import importlib.util
import json
import math
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
VENDOR = HERE / "vendor"
POLICY = {"golden_precision": "fp64_cpu", "native_reference": "native_cpu_same_golden"}


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def save(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("x") as stream:
        json.dump(value, stream, indent=2, allow_nan=False)
        stream.write("\n")


def ref(path):
    path = Path(path).resolve(strict=True)
    return {"path": str(path), "sha256": digest(path)}


def checked(reference):
    path = Path(reference["path"])
    if not path.is_file() or digest(path) != reference["sha256"].removeprefix(
        "sha256:"
    ):
        raise ValueError("artifact changed or missing: " + str(path))
    return path


def vendor_files():
    manifest = json.loads((VENDOR / "MANIFEST.json").read_text())
    for name, expected in manifest["files"].items():
        if digest(VENDOR / name) != expected:
            raise ValueError("frozen oracle dependency changed: " + name)
    return manifest


def runtime():
    vendor_files()
    sys.path.insert(0, str(VENDOR))
    import torch
    from kernel_eval.utils.compare import compare_tensors
    from kernel_eval.utils.tensor_utils import tensors_to_fp64_cpu, tensors_to_cpu

    for module, filename in (
        ("kernel_eval.utils.compare", "compare.py"),
        ("kernel_eval.utils.tensor_utils", "tensor_utils.py"),
    ):
        if (
            Path(sys.modules[module].__file__).resolve()
            != VENDOR / "kernel_eval/utils" / filename
        ):
            raise ValueError(
                "oracle imported a different package from the frozen vendor"
            )
    torch.set_num_threads(1)
    return torch, compare_tensors, tensors_to_fp64_cpu, tensors_to_cpu


def load_tensor(path, shape, dtype, torch):
    if (
        dtype not in ("float16", "float32", "float64")
        or not shape
        or any(type(n) is not int or n <= 0 for n in shape)
    ):
        raise ValueError("unsupported tensor shape/dtype")
    size = math.prod(shape) * {"float16": 2, "float32": 4, "float64": 8}[dtype]
    path = Path(path)
    if path.stat().st_size != size:
        raise ValueError(f"tensor byte size mismatch: {path}")
    return torch.frombuffer(
        bytearray(path.read_bytes()), dtype=getattr(torch, dtype)
    ).reshape(shape)


def golden_function(operator):
    path = VENDOR / "golden" / operator / "golden.py"
    spec = importlib.util.spec_from_file_location(
        "aprof_frozen_golden_" + operator, path
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return getattr(module, operator)


def reference_values(case):
    torch, comparator, fp64_inputs, native_inputs = runtime()
    tensors = [
        load_tensor(item["path"], shape, case["dtype"], torch)
        for item, shape in zip(case["inputs"], case["input_shapes"])
    ]
    if len(tensors) != len(case["input_shapes"]):
        raise ValueError("input count mismatch")
    function = golden_function(case["operator"])
    with torch.no_grad():
        golden = function(*fp64_inputs(tensors), **case["attrs"])
        native = function(*native_inputs(tensors), **case["attrs"])
        if (
            list(golden.shape) != case["output_shape"]
            or list(native.shape) != case["output_shape"]
        ):
            raise ValueError("golden output shape differs from task contract")
    return golden, native


def prepare_reference(case, directory):
    """One CPU reference cache per frozen input; never changed to rescue a candidate."""
    directory = Path(directory)
    path = directory / "reference.json"
    identity = {
        "inputs": case["inputs"],
        "operator": case["operator"],
        "dtype": case["dtype"],
        "attrs": case["attrs"],
        "input_shapes": case["input_shapes"],
        "policy": POLICY,
        "vendor": digest(VENDOR / "MANIFEST.json"),
        "torch": importlib.metadata.version("torch"),
    }
    if path.exists():
        value = json.loads(path.read_text())
        if value["identity"] != identity:
            raise ValueError("reference cache identity changed")
        for name in ("golden", "native"):
            checked(value[name])
        return ref(path)
    directory.mkdir(parents=True, exist_ok=False)
    golden, native = reference_values(case)
    value = {"identity": identity}
    for name, tensor in (("golden", golden), ("native", native)):
        output = directory / (name + ".bin")
        output.write_bytes(tensor.contiguous().numpy().tobytes())
        value[name] = {**ref(output), "dtype": str(tensor.dtype).removeprefix("torch.")}
    save(path, value)
    return ref(path)


def compare(case, actual_path, *, recompute=False):
    if case.get("original_scripts"):
        from original_maximum import compare as original_compare

        return original_compare(case, actual_path, recompute=recompute)
    torch, comparator, _, _ = runtime()
    if "reference" in case and not recompute:
        cached = json.loads(checked(case["reference"]).read_text())
        golden = load_tensor(
            checked(cached["golden"]),
            case["output_shape"],
            cached["golden"]["dtype"],
            torch,
        )
        native = load_tensor(
            checked(cached["native"]),
            case["output_shape"],
            cached["native"]["dtype"],
            torch,
        )
    else:
        golden, native = reference_values(case)
    with torch.no_grad():
        actual = load_tensor(actual_path, case["output_shape"], case["dtype"], torch)
        result = comparator(
            actual, golden, dtype=case["dtype"], native_output=native
        ).to_dict()
    return result


def finite_json(value):
    if isinstance(value, float) and not math.isfinite(value):
        return str(value)
    if isinstance(value, dict):
        return {k: finite_json(v) for k, v in value.items()}
    if isinstance(value, list):
        return [finite_json(v) for v in value]
    return value


def verify_output(case, actual_path, receipt_path, producer):
    if case.get("original_scripts"):
        from original_maximum import verify_output as original_verify

        return original_verify(case, actual_path, receipt_path, producer)
    for item in case["inputs"]:
        checked(item)
    manifest = vendor_files()
    result = compare(case, actual_path)
    files = {"vendor/" + name: ref(VENDOR / name) for name in manifest["files"]}
    files.update({"input-" + str(i): item for i, item in enumerate(case["inputs"])})
    files["oracle.py"] = ref(__file__)
    files["vendor/MANIFEST.json"] = ref(VENDOR / "MANIFEST.json")
    if "reference" in case:
        cached = json.loads(checked(case["reference"]).read_text())
        files.update(
            {
                "reference.json": case["reference"],
                "golden.bin": cached["golden"],
                "native.bin": cached["native"],
            }
        )
    output = ref(actual_path)
    receipt = {
        "version": 1,
        "status": "passed" if result["passed"] else "failed",
        "case": case,
        "policy": POLICY,
        "upstream_commit": manifest["commit"],
        "producer": producer,
        "environment": {
            "python": ref(sys.executable),
            "torch": importlib.metadata.version("torch"),
        },
        "replay": {"mode": "aprof_v3_original_python", "files": files},
        "checks": [
            {"actual": output, "dtype": case["dtype"], "oracle_path": "actual.bin"}
        ],
        "result": finite_json(result),
    }
    save(receipt_path, receipt)
    return receipt


def replay(receipt_path):
    original = json.loads(Path(receipt_path).read_text())
    if original.get("case", {}).get("original_scripts"):
        from original_maximum import replay as original_replay

        return original_replay(receipt_path)
    receipt = json.loads(Path(receipt_path).read_text())
    if (
        receipt["policy"] != POLICY
        or receipt["upstream_commit"] != vendor_files()["commit"]
    ):
        raise ValueError("oracle policy differs from frozen policy")
    checked(receipt["environment"]["python"])
    if importlib.metadata.version("torch") != receipt["environment"]["torch"]:
        raise ValueError("torch version differs from recorded oracle environment")
    for item in receipt["replay"]["files"].values():
        checked(item)
    for item in receipt["case"]["inputs"]:
        checked(item)
    actual = checked(receipt["checks"][0]["actual"])
    result = compare(receipt["case"], actual, recompute=True)
    if bool(result["passed"]) != (receipt["status"] == "passed"):
        raise ValueError("oracle replay disagrees with recorded verdict")
    return {
        "status": receipt["status"],
        "case_id": receipt["case"]["id"],
        "replayed": True,
        "result": finite_json(result),
    }

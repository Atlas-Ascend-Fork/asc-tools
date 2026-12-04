# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Bind v3 independent correctness receipts to the two measured implementations.

This is admission, not a second correctness oracle. It checks the recorded policy,
case, ordered tensors and native producer; it never invents a tolerance or verdict.
"""

import hashlib
import json
import math
from pathlib import Path

from paired_stats import digest

HERE = Path(__file__).resolve().parent


def checked(reference, bindings):
    path = Path(reference["path"])
    if not path.is_absolute() or not path.is_file():
        raise ValueError(
            "oracle evidence requires existing absolute paths: " + str(path)
        )
    actual = digest(path)
    if actual != reference["sha256"].removeprefix("sha256:"):
        raise ValueError("oracle evidence bytes do not match: " + str(path))
    bindings.append({"path": str(path), "sha256": actual})
    return path


def role_sources(build_path, manifest, index, bindings):
    """Use compiled kernel snapshots; compare native sources by relative content."""
    role = manifest["roles"][index]
    operator = manifest["operator"]
    kernel = build_path / ("source_" + str(index))
    context = build_path / ("source_context_" + str(index))
    # Pre-admission-hardening builds captured kernels only. Their reviewed host
    # and CMake context must still exist, and is bound when admitting the plan.
    if not context.exists():
        context = Path(role["source"])
    paths = {
        "op_kernel/" + p.relative_to(kernel).as_posix(): p
        for p in kernel.rglob("*")
        if p.is_file()
    }
    paths.update(
        {
            "op_host/" + p.relative_to(context / "op_host").as_posix(): p
            for p in (context / "op_host").rglob("*")
            if p.is_file()
        }
    )
    paths["CMakeLists.txt"] = context / "CMakeLists.txt"
    if not paths["CMakeLists.txt"].is_file():
        raise ValueError(
            "elementwise admission requires the full native source context"
        )
    files = {name: digest(path) for name, path in sorted(paths.items())}
    for suffix, key in (
        ("_kernel.asc", "kernel_sha256"),
        ("_tiling.h", "tiling_sha256"),
    ):
        if files.get("op_kernel/" + operator + suffix) != role[key]:
            raise ValueError("paired compiled source snapshot changed")
    if "source_files" in role and files != role["source_files"]:
        raise ValueError("paired source context changed")
    for name, path in paths.items():
        bindings.append({"path": str(path), "sha256": files[name]})
    return files


def shape(value):
    if isinstance(value, str):
        value = [int(n) for n in value.split(",")]
    if (
        not isinstance(value, list)
        or not value
        or any(type(n) is not int or n <= 0 for n in value)
    ):
        raise ValueError("invalid oracle shape")
    return value


def semantics(case, operator, evidence):
    args, recorded = case["args"], evidence["case"]
    if (
        recorded["id"] != case["id"]
        or recorded["operator"] != operator
        or recorded["dtype"] != args["dtype"]
    ):
        raise ValueError("oracle case/operator/dtype does not match measurement")
    inputs = [shape(s) for s in recorded["input_shapes"]]
    attrs = recorded["attrs"]
    if operator == "maximum":
        expected_inputs = [shape(args["x1-shape"]), shape(args["x2-shape"])]
        if attrs != {} or inputs != expected_inputs:
            raise ValueError("oracle shapes/attrs do not match measurement")
        rank = max(map(len, inputs))
        left, right = [[1] * (rank - len(s)) + s for s in inputs]
        if any(a != b and a != 1 and b != 1 for a, b in zip(left, right)):
            raise ValueError("invalid maximum broadcast shapes")
        output = [max(a, b) for a, b in zip(left, right)]
    elif operator == "sigmoid":
        if (
            len(inputs) != 1
            or attrs != {}
            or math.prod(inputs[0]) != int(args["numel"])
        ):
            raise ValueError("oracle shapes/attrs do not match measurement")
        output = inputs[0]
    elif operator == "swi_glu":
        expected_inputs = [shape(args["shape"])]
        rank = len(expected_inputs[0])
        dim = int(args["dim"])
        recorded_dim = attrs.get("dim")
        if (
            inputs != expected_inputs
            or set(attrs) != {"dim"}
            or type(recorded_dim) is not int
            or not -rank <= dim < rank
            or not -rank <= recorded_dim < rank
            or dim % rank != recorded_dim % rank
        ):
            raise ValueError("oracle shapes/attrs do not match measurement")
        output = list(inputs[0])
        if output[dim] % 2:
            raise ValueError("SwiGlu split dimension must be even")
        output[dim] //= 2
        attrs = {"dim": dim % rank}
    else:
        raise ValueError("unreviewed oracle adapter")
    if recorded["output_shape"] != output:
        raise ValueError("oracle output shape does not match measurement")
    return {"input_shapes": inputs, "output_shape": output, "attrs": attrs}


def admit(case, manifest, sources, bindings):
    contract_path = HERE / "oracle_contract.json"
    contract = json.loads(contract_path.read_text())
    for path in (contract_path, Path(__file__).resolve()):
        bindings.append({"path": str(path), "sha256": digest(path)})
    receipts = case["oracle_receipt"]
    receipts = [receipts] if isinstance(receipts, str) else receipts
    if not receipts:
        raise ValueError("a passed independent oracle receipt is required")
    admitted = [False, False]
    semantic_case = None
    admitted_policy = None
    args, operator = case["args"], manifest["operator"]
    input_keys = ["input-" + str(i) for i in range(manifest["input_count"])]
    input_hashes = [digest(args[key]) for key in input_keys]
    output_hashes = [digest(args[key]) for key in ("expected-a", "expected-b")]
    for raw in receipts:
        path = Path(raw)
        if not path.is_absolute():
            raise ValueError("a passed independent oracle receipt is required")
        evidence = json.loads(path.read_text())
        selected_contract = HERE / (
            "original_maximum_contract.json"
            if evidence.get("case", {}).get("original_scripts")
            else "oracle_contract.json"
        )
        contract = json.loads(selected_contract.read_text())
        bindings.append(
            {"path": str(selected_contract), "sha256": digest(selected_contract)}
        )
        if admitted_policy is not None and admitted_policy != contract["policy"]:
            raise ValueError("A/B oracle policies differ")
        admitted_policy = contract["policy"]
        if (
            evidence.get("status") != "passed"
            or evidence.get("result", {}).get("passed") is not True
        ):
            raise ValueError("a passed independent oracle receipt is required")
        bindings.append({"path": str(path), "sha256": digest(path)})
        if (
            evidence["policy"] != contract["policy"]
            or evidence["upstream_commit"] != contract["upstream_commit"]
            or evidence["replay"]["mode"] != contract["replay_mode"]
        ):
            raise ValueError(
                "oracle policy/upstream differs from the frozen admission contract"
            )
        current = semantics(case, operator, evidence)
        if semantic_case is not None and current != semantic_case:
            raise ValueError("A/B oracle semantic cases differ")
        semantic_case = current
        files = evidence["replay"]["files"]
        for reference in files.values():
            checked(reference, bindings)
        checked(evidence["environment"]["python"], bindings)
        if digest(checked(files["oracle.py"], bindings)) != contract["oracle_sha256"]:
            raise ValueError(
                "oracle implementation differs from the frozen admission contract"
            )
        if "reference" in evidence["case"]:
            reference = checked(evidence["case"]["reference"], bindings)
            if digest(reference) != digest(checked(files["reference.json"], bindings)):
                raise ValueError(
                    "oracle reference cache differs from the recorded case"
                )
        if "original_files" in contract:
            if operator != "maximum":
                raise ValueError("original Maximum policy used for another operator")
            for name, expected in contract["original_files"].items():
                if digest(checked(files[name], bindings)) != expected:
                    raise ValueError("original R0 oracle/generator evidence changed")
            checked(evidence["case"]["original_task"], bindings)
        else:
            vendor_path = checked(files["vendor/MANIFEST.json"], bindings)
            if digest(vendor_path) != contract["vendor_manifest_sha256"]:
                raise ValueError(
                    "oracle vendor manifest differs from the frozen admission contract"
                )
            vendor = json.loads(vendor_path.read_text())
            if (
                vendor["commit"] != contract["upstream_commit"]
                or vendor["files"] != contract["vendor_files"]
            ):
                raise ValueError(
                    "oracle vendor differs from the frozen admission contract"
                )
            for name, expected in contract["vendor_files"].items():
                if digest(checked(files["vendor/" + name], bindings)) != expected:
                    raise ValueError("oracle vendor evidence changed")
        recorded_case = evidence["case"]
        generator = recorded_case.get("input_generator")
        if "official_case_id" in recorded_case and generator != "cannbench_original":
            raise ValueError(
                "official case requires the frozen original input generator"
            )
        if generator == "cannbench_original":
            generation = {
                "kind": generator,
                "source_commit": contract["upstream_commit"],
                "torch": evidence["environment"]["torch"],
                "files": {
                    name: contract["vendor_files"][name]
                    for name in (
                        "kernel_eval/data/data_generator.py",
                        "kernel_eval/utils/dtype_mapper.py",
                    )
                },
            }
            if recorded_case.get("input_generation") != generation:
                raise ValueError(
                    "original input generator identity differs from the frozen receipt environment"
                )
        elif generator is not None or recorded_case.get("input_generation") is not None:
            raise ValueError("unsupported or inconsistent input generator identity")
        inputs = evidence["case"]["inputs"]
        if len(inputs) != len(input_keys):
            raise ValueError("oracle ordered input count differs")
        for index, (reference, key) in enumerate(zip(inputs, input_keys)):
            if (
                digest(checked(reference, bindings)) != input_hashes[index]
                or digest(checked(files[key], bindings)) != input_hashes[index]
            ):
                raise ValueError("oracle ordered input bytes do not match measurement")
        checks = evidence["checks"]
        if len(checks) != 1 or checks[0]["dtype"] != args["dtype"]:
            raise ValueError("oracle output contract differs")
        actual = checked(checks[0]["actual"], bindings)
        output_hash = digest(actual)
        item_bytes = {
            "float16": 2,
            "float32": 4,
            "bfloat16": 2,
            "int8": 1,
            "int32": 4,
            "int64": 8,
        }.get(args["dtype"])
        if (
            item_bytes is None
            or actual.stat().st_size != math.prod(current["output_shape"]) * item_bytes
        ):
            raise ValueError("oracle output byte size differs")
        for key, dims in zip(input_keys, current["input_shapes"]):
            if Path(args[key]).stat().st_size != math.prod(dims) * item_bytes:
                raise ValueError("oracle input byte size differs")
        producer = evidence["producer"]
        execution = producer["execution"]
        if (
            producer["kind"] != "native_ascendc"
            or execution["exit_code"] != 0
            or execution["timed_out"]
        ):
            raise ValueError("oracle producer is not a successful native execution")
        native = json.loads(checked(producer["build"], bindings).read_text())
        if (
            native["operator"] != operator
            or native["source_sha256"]
            != hashlib.sha256(
                json.dumps(native["source_files"], sort_keys=True).encode()
            ).hexdigest()
        ):
            raise ValueError("oracle native build identity differs")
        binary = checked(
            {"path": native["binary"], "sha256": native["binary_sha256"]}, bindings
        )
        if execution["argv"][0] != str(binary):
            raise ValueError("oracle execution binary differs from native build")
        argv = execution["argv"][1:]
        options = dict(zip(argv[::2], argv[1::2]))
        if len(argv) % 2 or len(options) * 2 != len(argv):
            raise ValueError("oracle native execution has ambiguous arguments")
        native_args = {key.removeprefix("--"): value for key, value in options.items()}
        if (
            semantics({"id": case["id"], "args": native_args}, operator, evidence)
            != current
        ):
            raise ValueError("oracle execution semantics differ from recorded case")
        native_inputs = ["x1", "x2"] if operator == "maximum" else ["input"]
        for index, key in enumerate(native_inputs):
            path = Path(native_args[key])
            if not path.is_absolute() or digest(path) != input_hashes[index]:
                raise ValueError(
                    "oracle native execution input differs from recorded case"
                )
            bindings.append({"path": str(path), "sha256": input_hashes[index]})
        if Path(native_args["output"]).resolve() != actual.resolve():
            raise ValueError(
                "oracle native execution output differs from checked output"
            )
        for key in ("stdout", "stderr"):
            checked(execution[key], bindings)
        for index in (0, 1):
            if (
                output_hash == output_hashes[index]
                and native["source_files"] == sources[index]
            ):
                admitted[index] = True
    if not all(admitted):
        raise ValueError(
            "each A/B reference requires its own passed oracle receipt for the paired source"
        )
    return {
        "policy": contract["policy"],
        "upstream_commit": contract["upstream_commit"],
        "case": semantic_case,
        "roles_admitted": ["a", "b"],
        "scope": "native oracle evidence closure admitted; numerical oracle replay is a separate check",
    }

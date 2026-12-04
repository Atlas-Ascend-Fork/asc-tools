#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Prepare, build and verify the three bounded elementwise native projects."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import fcntl
import importlib.metadata
import importlib.util
import json
import math
import os
from pathlib import Path
import re
import signal
import subprocess
import time

from oracle import (
    VENDOR,
    checked,
    digest,
    prepare_reference,
    ref,
    replay,
    runtime,
    save,
    vendor_files,
    verify_output,
)

OPERATORS = ("maximum", "sigmoid", "swi_glu")


def task_path(operator):
    if operator not in OPERATORS:
        raise ValueError("unsupported operator")
    return Path(__file__).resolve().parent / "vendor/golden" / operator / "task.json"


def read(path):
    return json.loads(Path(path).read_text())


def select(cases, case_ids=None):
    if not case_ids:
        return cases
    ids = case_ids.split(",") if isinstance(case_ids, str) else list(case_ids)
    ids = ["case_" + str(x) if str(x).isdigit() else str(x) for x in ids]
    if len(ids) != len(set(ids)) or set(ids) - {c["id"] for c in cases}:
        raise ValueError("unknown or duplicate case ids")
    return [c for c in cases if c["id"] in ids]


def validate_case(operator, case):
    shapes, dtype = case["input_shapes"], case["dtype"]
    original = operator == "maximum" and bool(case.get("original_scripts"))
    dtypes = (
        ("float16", "float32", "bfloat16", "int8", "int32", "int64")
        if original
        else ("float16", "float32")
    )
    if dtype not in dtypes or len(shapes) != (2 if operator == "maximum" else 1):
        raise ValueError("case is outside declared dtype/input scope")
    if any(
        not shape or any(type(x) is not int or x < 1 for x in shape) for shape in shapes
    ):
        raise ValueError("shape dimensions must be positive integers")
    if case.get("input_generator") not in (None, "cannbench_original"):
        raise ValueError("unsupported input generator")
    if (
        "official_case_id" in case
        and case.get("input_generator") != "cannbench_original"
    ):
        raise ValueError("official cases require the frozen original input generator")
    if "input_distributions" in case:
        distributions = case["input_distributions"]
        if (
            not isinstance(distributions, list)
            or len(distributions) != len(shapes)
            or any(
                mode not in ("uniform", "nan", "inf", "numerical_edges")
                for mode in distributions
            )
        ):
            raise ValueError(
                "input_distributions must provide one supported distribution per input"
            )
        bounds = case.get("value_ranges")
        if bounds is not None and (
            not isinstance(bounds, list) or len(bounds) != len(shapes)
        ):
            raise ValueError("value_ranges must match input_distributions")
        for index, mode in enumerate(distributions):
            if mode == "uniform" and (
                bounds is None
                or not isinstance(bounds[index], list)
                or len(bounds[index]) != 2
                or any(
                    type(x) not in (int, float) or not math.isfinite(x)
                    for x in bounds[index]
                )
                or bounds[index][0] > bounds[index][1]
            ):
                raise ValueError(
                    "each uniform input needs a finite ordered value range"
                )
    if original:
        from original_maximum import scripts

        scripts(case)
        if case["attrs"] or type(case.get("original_case_id")) is not int:
            raise ValueError("original Maximum case identity/attrs invalid")
        rank = max(map(len, shapes))
        a, b = [[1] * (rank - len(s)) + s for s in shapes]
        if any(x != y and x != 1 and y != 1 for x, y in zip(a, b)):
            raise ValueError("invalid broadcast")
        return [max(x, y) for x, y in zip(a, b)]
    if operator == "maximum" and (shapes[0] != shapes[1] or case["attrs"]):
        raise ValueError("maximum cold start supports same-shape inputs only")
    if operator == "sigmoid" and case["attrs"]:
        raise ValueError("sigmoid has no attributes")
    if operator == "swi_glu" and (case["attrs"] != {"dim": -1} or shapes[0][-1] % 2):
        raise ValueError("SwiGlu cold start requires dim=-1 with an even last axis")
    output = list(shapes[0])
    if operator == "swi_glu":
        output[-1] //= 2
    return output


def prepare(operator, output, case_ids=None, task_file=None):
    path = Path(task_file).resolve() if task_file else task_path(operator)
    task = read(path)
    if task["operator"] != operator:
        raise ValueError("task/operator mismatch")
    ids = [case["id"] for case in task["cases"]]
    if len(ids) != len(set(ids)) or any(
        not isinstance(name, str)
        or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", name)
        for name in ids
    ):
        raise ValueError("task case ids must be unique safe filenames")
    output = Path(output).resolve()
    cases = select(task["cases"], case_ids)
    prepared = {"version": 1, "operator": operator, "task": ref(path), "cases": []}
    for case in cases:
        if task.get("original_scripts"):
            case = {
                **case,
                "original_scripts": task["original_scripts"],
                "original_task": ref(path),
            }
        directory = output / "cases" / case["id"]
        prepared["cases"].append(
            {
                **case,
                "operator": operator,
                "output_shape": validate_case(operator, case),
                "metadata": str(directory / "case.json"),
                "inputs": [
                    {"path": str(directory / f"input-{i}.bin")}
                    for i in range(len(case["input_shapes"]))
                ],
            }
        )
    path = output / "prepared.json"
    if path.exists():
        if read(path) != prepared:
            raise ValueError("prepared cache is already bound to another task/case set")
        return prepared
    output.mkdir(parents=True, exist_ok=True)
    save(path, prepared)
    return prepared


def write_input(path, shape, dtype, distribution, bounds, seed):
    import numpy as np

    rng = np.random.default_rng(seed)
    n = math.prod(shape)
    dt = getattr(np, dtype)
    maximum = np.finfo(dt).max
    edges = np.array(
        [
            0.0,
            -0.0,
            1e-7,
            -1e-7,
            1.0,
            -1.0,
            88.0,
            -88.0,
            maximum,
            -maximum,
            np.inf,
            -np.inf,
            np.nan,
        ],
        dtype=dt,
    )
    with Path(path).open("xb") as stream:
        for start in range(0, n, 1_000_000):
            count = min(1_000_000, n - start)
            if distribution == "uniform":
                lo, hi = bounds
                values = (
                    np.full(count, lo, dtype=dt)
                    if lo == hi
                    else rng.uniform(lo, hi, count).astype(dt)
                )
            elif distribution == "nan":
                values = np.full(count, np.nan, dtype=dt)
            elif distribution == "inf":
                values = np.where(
                    (np.arange(start, start + count) % 2) == 0, -np.inf, np.inf
                ).astype(dt)
            elif distribution == "numerical_edges":
                values = edges[np.arange(start, start + count) % len(edges)]
            else:
                raise ValueError("unknown input distribution")
            stream.write(values.tobytes())


def original_generator_identity():
    manifest = vendor_files()
    return {
        "kind": "cannbench_original",
        "source_commit": manifest["commit"],
        "torch": importlib.metadata.version("torch"),
        "files": {
            name: manifest["files"][name]
            for name in (
                "kernel_eval/data/data_generator.py",
                "kernel_eval/utils/dtype_mapper.py",
            )
        },
    }


def original_inputs(case):
    """Preserve the original whole-case RNG stream and special-value semantics."""
    runtime()
    path = VENDOR / "kernel_eval/data/data_generator.py"
    # Load the unchanged source without the unrelated upstream data package exports.
    spec = importlib.util.spec_from_file_location(
        "kernel_eval.data._aprof_original_generator", path
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.DataGenerator().generate_input_tensors_from_case(
        case["input_shapes"],
        [case["dtype"]] * len(case["input_shapes"]),
        case["value_ranges"],
        seed=case["seed"],
    )


def ensure_case(prepared, case_id):
    if isinstance(prepared, (str, Path)):
        prepared = read(Path(prepared) / "prepared.json")
    checked(prepared["task"])
    case = select(prepared["cases"], [case_id])[0]
    if case.get("original_scripts"):
        from original_maximum import ensure_case as original_case

        return original_case(prepared, case_id)
    generation = (
        original_generator_identity()
        if case.get("input_generator") == "cannbench_original"
        else None
    )
    path = Path(case["metadata"])
    if path.exists():
        cached = read(path)
        for key in (
            "id",
            "operator",
            "input_shapes",
            "output_shape",
            "dtype",
            "attrs",
            "seed",
            "distribution",
            "value_ranges",
        ):
            if cached[key] != case[key]:
                raise ValueError("prepared case identity changed")
        if cached.get("input_distributions") != case.get("input_distributions"):
            raise ValueError("prepared input distribution identity changed")
        if cached.get("input_generator") != case.get("input_generator"):
            raise ValueError("prepared input generator identity changed")
        if cached.get("input_generation") != generation:
            raise ValueError("prepared input generator code/environment changed")
        for item in cached["inputs"]:
            checked(item)
        checked(cached["reference"])
        prepare_reference(cached, path.parent / "reference")
        return cached
    path.parent.mkdir(parents=True, exist_ok=False)
    inputs = []
    if case.get("input_generator") == "cannbench_original":
        tensors = original_inputs(case)
        if len(tensors) != len(case["input_shapes"]):
            raise ValueError("original generator input count mismatch")
        for i, tensor in enumerate(tensors):
            if (
                list(tensor.shape) != case["input_shapes"][i]
                or str(tensor.dtype) != "torch." + case["dtype"]
            ):
                raise ValueError("original generator shape/dtype mismatch")
            target = path.parent / f"input-{i}.bin"
            with target.open("xb") as stream:
                tensor.contiguous().numpy().tofile(stream)
            inputs.append(ref(target))
        del tensors, tensor
    else:
        for i, shape in enumerate(case["input_shapes"]):
            target = path.parent / f"input-{i}.bin"
            bounds = case["value_ranges"][i] if case["value_ranges"] else None
            distribution = (
                case["input_distributions"][i]
                if "input_distributions" in case
                else case["distribution"]
            )
            write_input(
                target,
                shape,
                case["dtype"],
                distribution,
                bounds,
                case["seed"] + i * 1009,
            )
            inputs.append(ref(target))
    cached = {**case, "inputs": inputs}
    if generation:
        cached["input_generation"] = generation
    cached["reference"] = prepare_reference(cached, path.parent / "reference")
    save(path, cached)
    return cached


def source_files(source):
    source = Path(source).resolve()
    paths = [source / "CMakeLists.txt"]
    for folder in ("op_host", "op_kernel"):
        paths.extend(p for p in (source / folder).rglob("*") if p.is_file())
    return {str(p.relative_to(source)): digest(p) for p in sorted(paths)}


def source_hash(source):
    import hashlib

    return hashlib.sha256(
        json.dumps(source_files(source), sort_keys=True).encode()
    ).hexdigest()


def logged(argv, directory, *, cwd=None, timeout=900):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=False)
    started = time.time()
    timed_out = False
    with (
        (directory / "stdout.log").open("wb") as stdout,
        (directory / "stderr.log").open("wb") as stderr,
    ):
        process = subprocess.Popen(
            list(map(str, argv)),
            cwd=cwd,
            stdout=stdout,
            stderr=stderr,
            start_new_session=True,
        )
        try:
            code = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            timed_out = True
            os.killpg(process.pid, signal.SIGTERM)
            try:
                code = process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                code = process.wait()
    result = {
        "argv": list(map(str, argv)),
        "cwd": str(cwd) if cwd else os.getcwd(),
        "started_at": started,
        "elapsed_seconds": time.time() - started,
        "exit_code": code,
        "timed_out": timed_out,
        "stdout": ref(directory / "stdout.log"),
        "stderr": ref(directory / "stderr.log"),
    }
    save(directory / "execution.json", result)
    if code or timed_out:
        raise RuntimeError("command failed; see " + str(directory / "execution.json"))
    return result


@contextmanager
def device_lock(path, timeout=900):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a") as stream:
        until = time.monotonic() + timeout
        while True:
            try:
                fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() >= until:
                    raise TimeoutError("device lock timeout")
                time.sleep(0.1)
        try:
            yield
        finally:
            fcntl.flock(stream, fcntl.LOCK_UN)


def build(source, output, operator=None):
    source, output = Path(source).resolve(), Path(output).resolve()
    names = [op for op in OPERATORS if (source / "op_host" / (op + ".asc")).exists()]
    if len(names) != 1 or operator and operator != names[0]:
        raise ValueError("source must contain exactly one supported native host")
    operator = names[0]
    identity = source_files(source)
    output.mkdir(parents=True, exist_ok=False)
    logged(
        ["cmake", "-S", source, "-B", output / "cmake", "-DCMAKE_BUILD_TYPE=Release"],
        output / "configure",
    )
    logged(["cmake", "--build", output / "cmake", "-j4"], output / "compile")
    if source_files(source) != identity:
        raise ValueError("source changed during build")
    binary = output / "cmake" / operator
    manifest = {
        "version": 1,
        "operator": operator,
        "source": str(source),
        "source_files": identity,
        "source_sha256": source_hash(source),
        "binary": str(binary),
        "binary_sha256": digest(binary),
    }
    save(output / "build-manifest.json", manifest)
    return manifest


def native_command(operator, binary, case, output, device):
    def shape(dims):
        return ",".join(map(str, dims))

    common = [
        "--dtype",
        case["dtype"],
        "--output",
        str(output),
        "--device",
        str(device),
    ]
    if operator == "maximum":
        args = [
            "--x1-shape",
            shape(case["input_shapes"][0]),
            "--x2-shape",
            shape(case["input_shapes"][1]),
            "--x1",
            case["inputs"][0]["path"],
            "--x2",
            case["inputs"][1]["path"],
        ]
    else:
        args = ["--input", case["inputs"][0]["path"]]
        args += (
            ["--numel", str(math.prod(case["input_shapes"][0]))]
            if operator == "sigmoid"
            else [
                "--shape",
                shape(case["input_shapes"][0]),
                "--dim",
                str(case["attrs"]["dim"]),
            ]
        )
    return [str(binary), *args, *common]


def paired_case(case, output, receipt):
    args = {
        "dtype": case["dtype"],
        **{"input-" + str(i): v["path"] for i, v in enumerate(case["inputs"])},
        "expected-a": str(Path(output).resolve()),
        "expected-b": str(Path(output).resolve()),
    }
    shapes = case["input_shapes"]
    if case["operator"] == "maximum":
        args.update(
            {
                "x1-shape": ",".join(map(str, shapes[0])),
                "x2-shape": ",".join(map(str, shapes[1])),
            }
        )
    elif case["operator"] == "sigmoid":
        args["numel"] = str(math.prod(shapes[0]))
    else:
        args.update(
            {"shape": ",".join(map(str, shapes[0])), "dim": str(case["attrs"]["dim"])}
        )
    return {
        "id": case["id"],
        "args": args,
        "oracle_receipt": [str(Path(receipt).resolve())],
    }


def verify(
    source,
    build_dir,
    prepared_dir,
    output,
    device=0,
    lock=None,
    case_ids=None,
    timeout=900,
):
    source, output = Path(source).resolve(), Path(output).resolve()
    manifest = read(Path(build_dir) / "build-manifest.json")
    prepared = read(Path(prepared_dir) / "prepared.json")
    if (
        manifest["operator"] != prepared["operator"]
        or source_files(source) != manifest["source_files"]
    ):
        raise ValueError("build source/operator identity mismatch")
    checked({"path": manifest["binary"], "sha256": manifest["binary_sha256"]})
    output.mkdir(parents=True, exist_ok=False)
    (output / "outputs").mkdir()
    (output / "receipts").mkdir()
    rows, pairs = [], []
    for spec in select(prepared["cases"], case_ids):
        row = {"id": spec["id"], "role": spec["role"], "status": "failed"}
        try:
            case = ensure_case(prepared, spec["id"])
            actual = output / "outputs" / (case["id"] + ".bin")
            command = native_command(
                prepared["operator"], manifest["binary"], case, actual, device
            )
            with device_lock(
                lock or f"/tmp/aprof-device-locks/device-{device}.lock", timeout
            ):
                execution = logged(
                    command, output / "runs" / case["id"], timeout=timeout
                )
            receipt_path = output / "receipts" / (case["id"] + ".json")
            receipt = verify_output(
                case,
                actual,
                receipt_path,
                {
                    "kind": "native_ascendc",
                    "build": ref(Path(build_dir) / "build-manifest.json"),
                    "execution": execution,
                },
            )
            row.update(
                status=receipt["status"],
                receipt=str(receipt_path),
                output=str(actual),
                case=case,
            )
            if receipt["status"] == "passed":
                pairs.append(paired_case(case, actual, receipt_path))
        except Exception as exc:
            row["error"] = {"type": type(exc).__name__, "message": str(exc)}
        rows.append(row)
    unchanged = (
        source_files(source) == manifest["source_files"]
        and digest(manifest["binary"]) == manifest["binary_sha256"]
    )
    result = {
        "version": 1,
        "operator": prepared["operator"],
        "status": "passed"
        if unchanged and all(r["status"] == "passed" for r in rows)
        else "failed",
        "source_unchanged": unchanged,
        "per_case": rows,
        "build": ref(Path(build_dir) / "build-manifest.json"),
    }
    save(output / "results.json", result)
    save(output / "paired-cases.json", pairs)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("prepare")
    p.add_argument("--operator", required=True, choices=OPERATORS)
    p.add_argument("--output", required=True)
    p.add_argument("--case-ids")
    p.add_argument(
        "--task",
        help="explicit task manifest; defaults to the packaged frozen manifest",
    )
    b = commands.add_parser("build")
    b.add_argument("--source", required=True)
    b.add_argument("--output", required=True)
    v = commands.add_parser("verify")
    for name in ("source", "build", "prepared", "output"):
        v.add_argument("--" + name, required=True)
    v.add_argument("--device", type=int, default=0)
    v.add_argument("--device-lock")
    v.add_argument("--case-ids")
    v.add_argument("--timeout", type=float, default=900)
    r = commands.add_parser("replay")
    r.add_argument("receipt")
    args = parser.parse_args()
    if args.command == "prepare":
        value = prepare(args.operator, args.output, args.case_ids, args.task)
        result = {
            "prepared": str(Path(args.output).resolve() / "prepared.json"),
            "case_count": len(value["cases"]),
            "materialized": False,
        }
    elif args.command == "build":
        result = build(args.source, args.output)
    elif args.command == "verify":
        result = verify(
            args.source,
            args.build,
            args.prepared,
            args.output,
            args.device,
            args.device_lock,
            args.case_ids,
            args.timeout,
        )
        result = {
            "status": result["status"],
            "case_count": len(result["per_case"]),
            "results": str(Path(args.output).resolve() / "results.json"),
        }
    else:
        result = replay(args.receipt)
    print(json.dumps(result, allow_nan=False))
    if result.get("status") == "failed":
        raise SystemExit(1)


if __name__ == "__main__":
    main()

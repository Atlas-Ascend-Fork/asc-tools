# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""CPU-only numerical references. No S/D/C implementation is imported here."""

from __future__ import annotations

import importlib.util
import math
from pathlib import Path
import sys

import numpy as np

from .contract import digest, require, validate_case

VENDOR = Path(__file__).resolve().parents[1] / "correctness/vendor"
POLICY = "benchmark_cpu_fp64_native_v1"


def runtime():
    import torch

    torch.set_num_threads(1)
    sys.path.insert(0, str(VENDOR))
    from kernel_eval.utils.compare import compare_tensors

    require(
        Path(sys.modules["kernel_eval.utils.compare"].__file__).resolve()
        == VENDOR / "kernel_eval/utils/compare.py",
        "wrong comparator import",
    )
    return torch, compare_tensors


def oracle_identity():
    import torch

    paths = [
        Path(__file__),
        Path(__file__).with_name("contract.py"),
        Path(__file__).with_name("cases.py"),
        Path(__file__).with_name("verify_snapshots.py"),
        Path(__file__).with_name("admission.py"),
        VENDOR / "MANIFEST.json",
    ]
    paths += sorted((VENDOR / "kernel_eval").rglob("*.py"))
    paths += sorted((VENDOR / "golden").rglob("*.py"))
    return {
        "policy": POLICY,
        "torch": torch.__version__,
        "numpy": np.__version__,
        "files": {
            p.relative_to(Path(__file__).resolve().parents[1]).as_posix(): digest(p)
            for p in paths
        },
    }


def generate_inputs(case):
    validate_case(case)
    rng = np.random.default_rng(case["seed"])
    mode = case["distribution"]
    values = []
    if case["operator"] == "bitwise_xor":
        # Generate integer bits directly. Floating-point conversion would lose
        # coverage of low bits and signed INT32 extrema.
        for index, spec in enumerate(case["inputs"]):
            require(spec["dtype"] == "int32", "bitwise_xor input dtype")
            shape = spec["shape"]
            if mode == "uniform_int32":
                value = rng.integers(-(2**31), 2**31, size=shape, dtype=np.int32)
            elif mode == "all_zero":
                value = np.zeros(shape, dtype=np.int32)
            elif mode == "all_ones":
                value = np.full(shape, -1, dtype=np.int32)
            elif mode in ("signed_extremes", "alternating_bits"):
                pattern = (
                    [-(2**31), 2**31 - 1, -1, 0, 1, -2]
                    if mode == "signed_extremes"
                    else [0x55555555, -1431655766, 0, -1]
                )
                value = np.resize(
                    np.roll(np.array(pattern, dtype=np.int32), -index), shape
                )
            else:
                raise ValueError("undeclared bitwise_xor distribution")
            values.append(value)
        return values
    for t in case["inputs"]:
        shape, name = t["shape"], t["name"]
        dtype = np.dtype(t["dtype"])
        if name == "offsets":
            v = np.array(
                [0, *np.cumsum([int(x) for x in case["attrs"]["groups"].split(",")])],
                dtype=dtype,
            )
        elif name == "indices":
            bound = case["inputs"][0]["shape"][0]
            v = rng.integers(0, bound, size=shape, dtype=dtype)
            if mode == "hotspot":
                v.fill(0)
            if mode == "long_tail":
                v = np.minimum(rng.zipf(2, size=shape) - 1, bound - 1).astype(dtype)
        elif dtype == np.bool_:
            v = rng.random(shape) < 0.5
            if mode in ("select_none", "select_one", "seams"):
                v.fill(False)
                if mode == "select_one":
                    v.flat[-1] = True
                if mode == "seams":
                    for i in (0, 31, 32, 255, 256, 4095, 4096, v.size - 1):
                        if i < v.size:
                            v.flat[i] = True
            if mode == "select_all":
                v.fill(True)
        else:
            v = rng.uniform(-1, 1, shape).astype(dtype)
            if mode in ("zeros", "select_none"):
                v.fill(0)
            elif mode == "cancellation":
                v = np.resize(np.array([1000, 1, -1000, -1, 0.001], dtype=dtype), shape)
            elif mode == "large_offset" and name in ("x", "residual"):
                v = (4096 + rng.choice([-1, 0, 1], size=shape) / 1024).astype(dtype)
            elif mode == "extreme_finite":
                v = rng.choice([-1000, -80, 0, 80, 1000], size=shape).astype(dtype)
            elif mode == "ties":
                v = rng.integers(-3, 4, size=shape).astype(dtype)
            elif mode == "nan":
                v.fill(np.nan)
            elif mode == "inf":
                v = np.resize(np.array([-np.inf, np.inf], dtype=dtype), shape)
            elif mode == "numerical_edges":
                info = np.finfo(dtype)
                v = np.resize(
                    np.array(
                        [0, -0.0, info.tiny, -info.tiny, info.max, -info.max, 1, -1],
                        dtype=dtype,
                    ),
                    shape,
                )
            elif mode == "hotspot":
                v.fill(0)
            elif mode == "long_tail":
                v = np.minimum(rng.zipf(2, size=shape), 100).astype(dtype) / 100
            if name == "scale":
                v = rng.uniform(0.25, 2, shape).astype(dtype)
            if name == "gamma":
                v = rng.uniform(0.5, 1.5, shape).astype(dtype)
        values.append(v)
    if case["operator"] == "quant" and mode == "quant_boundary":
        values[1].fill(1)
        values[2].fill(0)
        mid = np.array(
            [-129, -128.5, -128, -127.5, -0.5, 0.5, 1.5, 126.5, 127, 127.5, 128],
            dtype=np.float32,
        )
        edges = np.concatenate(
            [np.nextafter(mid, -np.inf), mid, np.nextafter(mid, np.inf)]
        )
        values[0] = np.resize(edges, values[0].shape)
    if case["operator"] == "histogram" and mode == "bin_boundary":
        a = case["attrs"]
        edges = np.linspace(a["min"], a["max"], a["bins"] + 1, dtype=np.float32)
        values[0] = np.resize(
            np.concatenate(
                [np.nextafter(edges, -np.inf), edges, np.nextafter(edges, np.inf)]
            ),
            values[0].shape,
        )
    if case["operator"] == "rms_norm_grad":
        values[3] = (
            1
            / np.sqrt(
                np.mean(values[0].astype(np.float64) ** 2, axis=-1, keepdims=True)
                + case["attrs"]["epsilon"]
            )
        ).astype(np.float32)
    return values


def write_tensor(path, array, spec):
    storage = np.zeros(spec["capacity_bytes"], dtype=np.uint8)
    view = np.ndarray(
        spec["shape"],
        dtype=spec["dtype"],
        buffer=storage,
        strides=tuple(s * np.dtype(spec["dtype"]).itemsize for s in spec["strides"]),
    )
    view[...] = array
    Path(path).write_bytes(storage.tobytes())


def read_tensor(path, spec):
    data = Path(path).read_bytes()
    require(len(data) == spec["capacity_bytes"], "tensor file capacity mismatch")
    return np.ndarray(
        spec["shape"],
        dtype=spec["dtype"],
        buffer=data,
        strides=tuple(s * np.dtype(spec["dtype"]).itemsize for s in spec["strides"]),
    ).copy()


def reference(case, arrays, high_precision=True):
    torch, _ = runtime()
    op, attrs = case["operator"], case["attrs"]
    if op == "bitwise_xor":
        require(
            len(arrays) == 2
            and arrays[0].dtype == arrays[1].dtype == np.int32
            and arrays[0].shape == arrays[1].shape,
            "bitwise_xor oracle contract",
        )
        # CPU NumPy oracle is independent of the AscendC device implementation.
        return [torch.from_numpy(np.bitwise_xor(arrays[0], arrays[1]))]
    if op not in ("maximum", "sigmoid", "swi_glu"):
        require(
            all(np.isfinite(value).all() for value in arrays),
            "nonfinite input outside declared domain",
        )
    precision = torch.float64 if high_precision else torch.float32
    x = [
        torch.from_numpy(np.array(v, copy=True)).to(precision)
        if np.issubdtype(v.dtype, np.floating)
        else torch.from_numpy(np.array(v, copy=True))
        for v in arrays
    ]
    if op in ("maximum", "sigmoid", "swi_glu"):
        if not high_precision:
            x = [
                t.to(getattr(torch, spec["dtype"]))
                for t, spec in zip(x, case["inputs"])
            ]
        path = VENDOR / "golden" / op / "golden.py"
        loader = importlib.util.spec_from_file_location("benchmark_golden_" + op, path)
        module = importlib.util.module_from_spec(loader)
        loader.loader.exec_module(module)
        return [getattr(module, op)(*x, **attrs)]
    if op == "transpose":
        out = [x[0].T]
    elif op == "strided_copy":
        out = [x[0]]
    elif op == "broadcast_add":
        out = [x[0] + x[1]]
    elif op == "reduce_sum":
        out = [x[0].sum(dim=attrs["axis"])]
    elif op == "cumsum":
        out = [x[0].cumsum(dim=attrs["axis"])]
    elif op == "softmax":
        out = [torch.softmax(x[0], dim=-1)]
    elif op in ("rms_norm", "layer_norm", "add_rms_norm"):
        v = x[0] + x[2] if op == "add_rms_norm" else x[0]
        # AddRMSNorm exposes its FP32 sum, including that conversion boundary.
        if op == "add_rms_norm":
            v = v.to(torch.float32).to(precision)
        mean = v.mean(dim=-1, keepdim=True)
        centered = v - mean if op == "layer_norm" else v
        rstd = torch.rsqrt(
            (centered * centered).mean(dim=-1, keepdim=True) + attrs["epsilon"]
        )
        y = centered * rstd * x[1]
        if op == "layer_norm":
            y = y + x[2]
        out = [y, rstd]
        if op == "layer_norm":
            out.append(mean)
        if op == "add_rms_norm":
            out.append(v)
    elif op == "rms_norm_grad":
        v, gamma, dy, rstd = x
        u = dy * gamma
        out = [
            rstd * u - v * rstd**3 * (u * v).mean(dim=-1, keepdim=True),
            (dy * v * rstd).sum(dim=0),
        ]
    elif op in ("matmul", "gemv", "matmul_add"):
        a = x[0].T if attrs["transpose_a"] else x[0]
        b = x[1].T if attrs["transpose_b"] else x[1]
        out = [a @ b + (x[2] if op == "matmul_add" else 0)]
    elif op == "grouped_matmul":
        offsets = arrays[2]
        out = [
            torch.cat(
                [
                    x[0][offsets[g] : offsets[g + 1]] @ x[1][g]
                    for g in range(len(offsets) - 1)
                ]
            )
        ]
    elif op == "attention":
        q, k, v, mask = x
        scores = (q @ k.transpose(-1, -2)) * attrs["scale"]
        if attrs["causal"]:
            mask = mask & (
                torch.arange(scores.shape[-1])[None, :]
                <= torch.arange(scores.shape[-2])[:, None]
            )
        scores = scores.masked_fill(~mask, -torch.inf)
        all_masked = ~mask.any(dim=-1, keepdim=True)
        scores = torch.where(all_masked, torch.zeros_like(scores), scores)
        probabilities = torch.softmax(scores, dim=-1).masked_fill(all_masked, 0)
        out = [probabilities @ v]
    elif op == "avg_pool2d":
        out = [
            torch.nn.functional.avg_pool2d(
                x[0],
                attrs["window"],
                attrs["stride"],
                attrs["padding"],
                attrs["ceil_mode"],
                attrs["count_include_pad"],
                attrs["divisor_override"] or None,
            )
        ]
    elif op == "quant":
        # Contract requires separate FP32 multiply and add, then the declared rounding.
        v, scale, offset = [a.astype(np.float32) for a in arrays]
        shape = [1] * v.ndim
        shape[attrs["axis"]] = scale.size
        transformed = v * scale.reshape(shape) + offset.reshape(shape)
        rounded = {
            "round": np.rint,
            "floor": np.floor,
            "ceil": np.ceil,
            "trunc": np.trunc,
        }[attrs["round_mode"]](transformed)
        return [torch.from_numpy(np.clip(rounded, -128, 127).astype(np.int8))]
    elif op == "gather":
        out = [x[0][x[1].long()]]
    elif op == "scatter_add":
        y = x[0].clone()
        y.index_add_(0, x[1].long(), x[2])
        out = [y]
    elif op in ("sort", "topk"):
        v, index = torch.sort(x[0], dim=-1, descending=True, stable=True)
        out = [v[:, : attrs["k"]], index[:, : attrs["k"]].to(torch.int32)]
    elif op == "histogram":
        v = arrays[0].astype(np.float64)
        lo, hi, bins = attrs["min"], attrs["max"], attrs["bins"]
        valid = v[(v >= lo) & (v <= hi)]
        indices = np.minimum(
            np.floor((valid - lo) * bins / (hi - lo)).astype(np.int64), bins - 1
        )
        out = [torch.from_numpy(np.bincount(indices, minlength=bins).astype(np.int32))]
    elif op == "masked_select":
        y = torch.masked_select(x[0], x[1])
        out = [y, torch.tensor([y.numel()], dtype=torch.int64)]
    else:
        raise ValueError("missing CPU oracle: " + op)
    if not high_precision:
        out = [v.to(getattr(torch, s["dtype"])) for v, s in zip(out, case["outputs"])]
    return [v.contiguous() for v in out]


def verify(case, inputs, outputs, references=None):
    torch, compare = runtime()
    require(len(outputs) == len(case["outputs"]), "missing/extra output")
    golden, native = (
        references
        if references is not None
        else (reference(case, inputs), reference(case, inputs, False))
    )
    checks = []
    op = case["operator"]
    if op in ("sort", "topk"):
        v, indices = outputs
        source = inputs[0]
        valid = indices.shape == v.shape and np.all(
            (indices >= 0) & (indices < source.shape[-1])
        )
        if valid:
            valid = all(len(set(row.tolist())) == row.size for row in indices)
            valid = valid and np.array_equal(
                np.take_along_axis(source, indices.astype(np.int64), axis=1), v
            )
            valid = valid and np.array_equal(v, golden[0].numpy().astype(v.dtype))
        return {
            "passed": bool(valid),
            "checks": [
                {
                    "kind": "ordered_values_valid_distinct_indices_ties_allowed",
                    "passed": bool(valid),
                }
            ],
        }
    for i, (actual, spec) in enumerate(zip(outputs, case["outputs"])):
        length_index = spec.get("length_output", -1)
        if length_index >= 0:
            length = outputs[length_index]
            require(
                length.shape == (1,) and length.dtype == np.int64,
                "invalid output length tensor",
            )
            n = int(length[0])
            require(0 <= n <= actual.size, "output length outside capacity")
            actual = actual[:n]
        expected_shape = tuple(golden[i].shape)
        if actual.shape != expected_shape:
            checks.append(
                {
                    "name": spec["name"],
                    "passed": False,
                    "reason": "output shape/length mismatch",
                }
            )
            continue
        if spec["dtype"] in ("int8", "int32", "int64", "bool") or op in (
            "transpose",
            "strided_copy",
            "gather",
            "masked_select",
        ):
            passed = np.array_equal(
                actual, golden[i].numpy().astype(actual.dtype), equal_nan=True
            )
            checks.append(
                {"name": spec["name"], "passed": bool(passed), "kind": "exact_semantic"}
            )
        elif actual.size == 0:
            checks.append({"name": spec["name"], "passed": True, "kind": "empty"})
        else:
            verdict = compare(
                torch.from_numpy(np.array(actual, copy=True)),
                golden[i],
                dtype=spec["dtype"],
                native_output=native[i],
            ).to_dict()

            # Do not persist NaN diagnostics as invalid JSON; the verdict remains unchanged.
            def finite(v):
                if isinstance(v, float) and not math.isfinite(v):
                    return str(v)
                if isinstance(v, dict):
                    return {k: finite(x) for k, x in v.items()}
                if isinstance(v, list):
                    return [finite(x) for x in v]
                return v

            checks.append({"name": spec["name"], **finite(verdict)})
    return {"passed": all(c["passed"] for c in checks), "checks": checks}

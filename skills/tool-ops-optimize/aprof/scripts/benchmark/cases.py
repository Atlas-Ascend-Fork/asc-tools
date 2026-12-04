# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Concrete first-release domains; one primary factor changes per generated case."""

import math
from .contract import tensor, validate_case, require

PARAMETERS = {
    "bitwise_xor": {"n", "dtype"},
    **{op: {"n", "dtype"} for op in ("maximum", "sigmoid", "swi_glu")},
    **{
        op: {"rows", "cols", "padding", "output_padding"}
        for op in ("transpose", "strided_copy")
    },
    "broadcast_add": {"rows", "cols", "broadcast"},
    **{op: {"rows", "cols", "axis"} for op in ("reduce_sum", "cumsum", "softmax")},
    **{
        op: {"rows", "cols", "epsilon"}
        for op in ("rms_norm", "layer_norm", "add_rms_norm", "rms_norm_grad")
    },
    **{
        op: {"m", "n", "k", "transpose_a", "transpose_b"}
        for op in ("matmul", "matmul_add", "gemv")
    },
    "grouped_matmul": {"groups", "k", "n"},
    "attention": {"batch", "heads", "q", "k", "d", "scale", "causal"},
    "avg_pool2d": {
        "batch",
        "channels",
        "height",
        "width",
        "window",
        "stride",
        "padding",
        "ceil_mode",
        "count_include_pad",
        "divisor_override",
    },
    "quant": {"rows", "cols", "axis", "per_channel", "round_mode"},
    **{op: {"rows", "cols", "count"} for op in ("gather", "scatter_add")},
    **{op: {"rows", "cols", "k"} for op in ("sort", "topk")},
    "histogram": {"n", "bins", "min", "max"},
    "masked_select": {"rows", "cols", "broadcast_mask"},
}
DISTRIBUTIONS = {
    "uniform",
    "zeros",
    "cancellation",
    "large_offset",
    "extreme_finite",
    "ties",
    "hotspot",
    "long_tail",
    "select_none",
    "select_one",
    "select_all",
    "seams",
    "quant_boundary",
    "bin_boundary",
    "nan",
    "inf",
    "numerical_edges",
}
XOR_DISTRIBUTIONS = {
    "all_zero",
    "all_ones",
    "signed_extremes",
    "alternating_bits",
    "uniform_int32",
}


def pool_extent(n, window, stride, pad, ceil):
    out = (n + 2 * pad - window + (stride - 1 if ceil else 0)) // stride + 1
    if ceil and (out - 1) * stride >= n + pad:
        out -= 1
    require(out > 0, "pool output must be nonempty")
    return out


def make_case(
    operator,
    parameters=None,
    *,
    case_id="base",
    role="guard",
    distribution="uniform",
    seed=8101,
):
    p = dict(parameters or {})
    require(
        operator in PARAMETERS and set(p) <= PARAMETERS[operator],
        "undeclared input parameter",
    )
    boolean = {
        "transpose_a",
        "transpose_b",
        "causal",
        "ceil_mode",
        "count_include_pad",
        "per_channel",
        "broadcast_mask",
    }
    real = {"epsilon", "scale", "min", "max"}
    text = {"dtype", "broadcast", "groups", "round_mode"}
    for name, value in p.items():
        require(
            type(value) is bool
            if name in boolean
            else type(value) in (int, float) and math.isfinite(value)
            if name in real
            else isinstance(value, str)
            if name in text
            else type(value) is int,
            "invalid parameter type: " + name,
        )
    require(
        distribution
        in (XOR_DISTRIBUTIONS if operator == "bitwise_xor" else DISTRIBUTIONS),
        "undeclared input distribution",
    )
    require(
        operator in ("maximum", "sigmoid", "swi_glu")
        or distribution not in ("nan", "inf", "numerical_edges"),
        "new task inputs must be finite",
    )
    dtype = p.pop(
        "dtype",
        "float16"
        if operator in ("matmul", "matmul_add", "gemv", "grouped_matmul", "attention")
        else "float32",
    )

    def f(name, shape, **kw):
        return tensor(name, shape, dtype, **kw)

    rows, cols = int(p.get("rows", 8)), int(p.get("cols", 257))
    require(rows > 0 and cols > 0, "nonpositive matrix dimensions")
    attrs = {}
    if operator == "bitwise_xor":
        n = int(p.get("n", 4097))
        require(
            dtype == "int32" and n > 0,
            "bitwise_xor requires positive contiguous INT32 vectors",
        )
        inputs = [f("x", [n]), f("b", [n])]
        outputs = [f("y", [n])]
    elif operator in ("maximum", "sigmoid", "swi_glu"):
        n = int(p.get("n", 65537))
        require(dtype in ("float16", "float32") and n > 0, "elementwise scope")
        inputs = [f("x", [n * 2] if operator == "swi_glu" else [n])]
        if operator == "maximum":
            inputs.append(f("b", [n]))
        if operator == "swi_glu":
            attrs = {"dim": -1}
        outputs = [f("y", [n])]
    elif operator in ("transpose", "strided_copy"):
        require(dtype == "float32" and rows > 0 and cols > 0, "layout scope")
        pitch = cols + int(p.get("padding", 3))
        require(pitch >= cols, "negative padding")
        inputs = [f("x", [rows, cols], strides=[pitch, 1])]
        out_pitch = cols + int(p.get("output_padding", 5))
        require(out_pitch >= cols, "overlapping output rows")
        outputs = (
            [f("y", [cols, rows])]
            if operator == "transpose"
            else [f("y", [rows, cols], strides=[out_pitch, 1])]
        )
    elif operator == "broadcast_add":
        mode = p.get("broadcast", "row")
        require(mode in ("scalar", "row", "channel", "alternating"), "broadcast mode")
        shape = [2, rows, 3, cols] if mode == "alternating" else [rows, cols]
        other = {
            "scalar": [1, 1],
            "row": [1, cols],
            "channel": [rows, 1],
            "alternating": [1, rows, 1, cols],
        }[mode]
        inputs, outputs = [f("x", shape), f("b", other)], [f("y", shape)]
    elif operator in ("reduce_sum", "cumsum", "softmax"):
        axis = int(p.get("axis", 1))
        require(
            axis in (0, 1) and (operator == "reduce_sum" or axis == 1), "reduction axis"
        )
        inputs = [f("x", [rows, cols])]
        outputs = (
            [f("y", [cols if axis == 0 else rows])]
            if operator == "reduce_sum"
            else [f("y", [rows, cols])]
        )
        attrs = {"axis": axis}
    elif operator in ("rms_norm", "layer_norm", "add_rms_norm", "rms_norm_grad"):
        require(dtype == "float32" and rows > 0 and cols > 0, "normalization scope")
        inputs = [f("x", [rows, cols]), f("gamma", [cols])]
        attrs = {"epsilon": float(p.get("epsilon", 1e-5))}
        require(attrs["epsilon"] > 0, "epsilon must be positive")
        if operator == "layer_norm":
            inputs.append(f("beta", [cols]))
        if operator == "add_rms_norm":
            inputs.append(f("residual", [rows, cols]))
        if operator == "rms_norm_grad":
            inputs.extend([f("dy", [rows, cols]), f("rstd", [rows, 1])])
            outputs = [f("dx", [rows, cols]), f("dgamma", [cols])]
        else:
            outputs = [f("y", [rows, cols]), tensor("rstd", [rows, 1])]
            if operator == "layer_norm":
                outputs.append(tensor("mean", [rows, 1]))
            if operator == "add_rms_norm":
                outputs.append(f("sum", [rows, cols]))
    elif operator in ("matmul", "matmul_add", "gemv"):
        m, n, k = (
            int(p.get("m", 1 if operator == "gemv" else 65)),
            int(p.get("n", 97)),
            int(p.get("k", 257)),
        )
        ta, tb = bool(p.get("transpose_a", False)), bool(p.get("transpose_b", False))
        require(dtype == "float16" and min(m, n, k) > 0, "matrix scope")
        inputs = [f("a", [k, m] if ta else [m, k]), f("b", [n, k] if tb else [k, n])]
        if operator == "matmul_add":
            inputs.append(f("addend", [m, n]))
        outputs = [f("y", [m, n])]
        attrs = {
            "transpose_a": ta,
            "transpose_b": tb,
            "accumulation": "float32",
            "add_before_output_cast": True,
        }
    elif operator == "grouped_matmul":
        groups = [int(x) for x in str(p.get("groups", "1,8,0,65")).split(",")]
        k, n = int(p.get("k", 64)), int(p.get("n", 64))
        require(
            groups and min(groups) >= 0 and sum(groups) > 0 and k > 0 and n > 0,
            "group sizes",
        )
        inputs = [
            f("a", [sum(groups), k]),
            f("b", [len(groups), k, n]),
            tensor("offsets", [len(groups) + 1], "int64"),
        ]
        outputs = [f("y", [sum(groups), n])]
        attrs = {"groups": ",".join(map(str, groups)), "accumulation": "float32"}
    elif operator == "attention":
        b, h, q, k, d = [
            int(p.get(key, default))
            for key, default in [
                ("batch", 1),
                ("heads", 2),
                ("q", 65),
                ("k", 97),
                ("d", 64),
            ]
        ]
        require(dtype == "float16" and min(b, h, q, k, d) > 0, "attention scope")
        inputs = [
            f("q", [b, h, q, d]),
            f("k", [b, h, k, d]),
            f("v", [b, h, k, d]),
            tensor("mask", [b, h, q, k], "bool"),
        ]
        outputs = [f("y", [b, h, q, d])]
        attrs = {
            "scale": float(p.get("scale", d**-0.5)),
            "causal": bool(p.get("causal", False)),
            "all_masked_output": "zero",
        }
    elif operator == "avg_pool2d":
        n, c, h, w = [
            int(p.get(key, default))
            for key, default in [
                ("batch", 1),
                ("channels", 3),
                ("height", 33),
                ("width", 35),
            ]
        ]
        window, stride, pad = (
            int(p.get("window", 3)),
            int(p.get("stride", 1)),
            int(p.get("padding", 1)),
        )
        ceil = bool(p.get("ceil_mode", False))
        require(
            dtype == "float32"
            and window > 0
            and stride > 0
            and 0 <= pad <= window // 2,
            "pool scope",
        )
        attrs = {
            "window": window,
            "stride": stride,
            "padding": pad,
            "ceil_mode": ceil,
            "count_include_pad": bool(p.get("count_include_pad", True)),
            "divisor_override": int(p.get("divisor_override", 0)),
        }
        require(attrs["divisor_override"] >= 0, "pool divisor")
        inputs = [f("x", [n, c, h, w])]
        outputs = [
            f(
                "y",
                [
                    n,
                    c,
                    pool_extent(h, window, stride, pad, ceil),
                    pool_extent(w, window, stride, pad, ceil),
                ],
            )
        ]
    elif operator == "quant":
        require(dtype == "float32", "quant input dtype")
        axis = int(p.get("axis", 1))
        require(axis in (0, 1), "quant axis")
        scale_shape = (
            [rows if axis == 0 else cols] if p.get("per_channel", True) else [1]
        )
        inputs = [
            f("x", [rows, cols]),
            f("scale", scale_shape),
            f("offset", scale_shape),
        ]
        outputs = [tensor("y", [rows, cols], "int8")]
        attrs = {
            "axis": axis,
            "round_mode": p.get("round_mode", "round"),
            "sqrt_mode": False,
            "dst_type": 2,
        }
        require(
            attrs["round_mode"] in ("round", "floor", "ceil", "trunc"),
            "quant rounding mode",
        )
    elif operator in ("gather", "scatter_add"):
        count = int(p.get("count", 129))
        require(
            rows > 0 and cols > 0 and count > 0 and dtype == "float32", "index scope"
        )
        inputs = [f("x", [rows, cols]), tensor("indices", [count], "int64")]
        if operator == "scatter_add":
            inputs.append(f("updates", [count, cols]))
        outputs = [f("y", [count, cols] if operator == "gather" else [rows, cols])]
        attrs = {"axis": 0}
    elif operator in ("sort", "topk"):
        k = int(p.get("k", 1 if operator == "topk" else cols))
        require(
            dtype == "float32" and 1 <= k <= cols and (operator == "topk" or k == cols),
            "sort/topk scope",
        )
        inputs = [f("x", [rows, cols])]
        outputs = [f("values", [rows, k]), tensor("indices", [rows, k], "int32")]
        attrs = {"k": k, "descending": True, "stable": False}
    elif operator == "histogram":
        n, bins = int(p.get("n", 65537)), int(p.get("bins", 128))
        attrs = {
            "min": float(p.get("min", -1)),
            "max": float(p.get("max", 1)),
            "bins": bins,
        }
        require(
            dtype == "float32"
            and 0 < n < 2**31
            and bins > 0
            and attrs["min"] < attrs["max"],
            "histogram scope",
        )
        inputs, outputs = [f("x", [n])], [tensor("counts", [bins], "int32")]
    elif operator == "masked_select":
        require(dtype == "float32" and rows > 0 and cols > 0, "masked select scope")
        inputs = [
            f("x", [rows, cols]),
            tensor(
                "mask", [1 if p.get("broadcast_mask", False) else rows, cols], "bool"
            ),
        ]
        outputs = [
            f("values", [rows * cols], length_output=1),
            tensor("length", [1], "int64"),
        ]
    else:
        raise ValueError("unsupported benchmark operator: " + operator)
    return validate_case(
        {
            "id": case_id,
            "role": role,
            "operator": operator,
            "parameters": dict(parameters or {}),
            "inputs": inputs,
            "outputs": outputs,
            "attrs": attrs,
            "seed": seed,
            "distribution": distribution,
            "origin": "bootstrap",
        }
    )


DEFAULT_PARAMS = {
    "maximum": {"n": 262145},
    "sigmoid": {"n": 262145},
    "swi_glu": {"n": 131073},
    "transpose": {"rows": 129, "cols": 257},
    "strided_copy": {"rows": 129, "cols": 257},
    "broadcast_add": {"rows": 129, "cols": 257},
    "reduce_sum": {"rows": 8, "cols": 16385},
    "rms_norm": {"rows": 33, "cols": 8193},
    "layer_norm": {"rows": 33, "cols": 8193},
    "softmax": {"rows": 33, "cols": 8193},
    "matmul": {"m": 65, "n": 97, "k": 257},
    "gemv": {"m": 1, "n": 129, "k": 4097},
    "matmul_add": {"m": 65, "n": 97, "k": 257},
    "add_rms_norm": {"rows": 33, "cols": 8193},
    "avg_pool2d": {},
    "quant": {"rows": 129, "cols": 257},
    "rms_norm_grad": {"rows": 129, "cols": 257},
    "attention": {},
    "grouped_matmul": {},
    "cumsum": {"rows": 3, "cols": 16385},
    "gather": {"rows": 257, "cols": 64, "count": 513},
    "scatter_add": {"rows": 257, "cols": 64, "count": 513},
    "sort": {"rows": 3, "cols": 1025},
    "topk": {"rows": 3, "cols": 1025, "k": 17},
    "histogram": {},
    "masked_select": {"rows": 33, "cols": 257},
}


def seed_cases(operator):
    base = DEFAULT_PARAMS[operator]
    target = make_case(operator, base, case_id="target", role="target")
    # These numerical seeds do not claim to be tiling-derived boundaries.
    guard = make_case(operator, base, case_id="guard", distribution="zeros", seed=8102)
    cases = [target, guard]
    if operator in ("maximum", "sigmoid", "swi_glu"):
        for dtype in ("float16", "float32"):
            cases.append(
                make_case(
                    operator, {**base, "dtype": dtype, "n": 17}, case_id="tiny_" + dtype
                )
            )
            for mode in ("nan", "inf", "numerical_edges"):
                cases.append(
                    make_case(
                        operator,
                        {"n": 64, "dtype": dtype},
                        case_id=mode + "_" + dtype,
                        role="correctness",
                        distribution=mode,
                    )
                )
    variants = []
    if operator in ("reduce_sum", "cumsum", "rms_norm_grad"):
        variants += [({}, "cancellation")]
    if operator in ("rms_norm", "layer_norm", "add_rms_norm"):
        variants += [({}, "large_offset")]
    if operator in ("softmax", "attention"):
        variants += [({}, "extreme_finite")]
    if operator == "reduce_sum":
        variants += [({"axis": 0}, "uniform")]
    if operator == "broadcast_add":
        variants += [
            ({"broadcast": b}, "uniform") for b in ("scalar", "channel", "alternating")
        ]
    if operator in ("matmul", "gemv", "matmul_add"):
        variants += [
            ({"transpose_a": True}, "uniform"),
            ({"transpose_b": True}, "uniform"),
        ]
    if operator == "avg_pool2d":
        variants += [
            ({"ceil_mode": True}, "uniform"),
            ({"count_include_pad": False}, "uniform"),
            ({"divisor_override": 7}, "uniform"),
        ]
    if operator == "quant":
        variants += [
            ({"round_mode": m}, "quant_boundary")
            for m in ("round", "floor", "ceil", "trunc")
        ]
        variants += [({"per_channel": False}, "quant_boundary")]
    if operator == "grouped_matmul":
        variants += [
            ({"groups": g}, "uniform") for g in ("16,16,16,16", "0,1,0,97", "129")
        ]
    if operator in ("gather", "scatter_add", "histogram"):
        variants += [({}, "hotspot"), ({}, "long_tail")]
    if operator == "histogram":
        variants += [({}, "bin_boundary")]
    if operator in ("sort", "topk"):
        variants += [({}, "ties")]
    if operator == "topk":
        variants += [({"k": k}, "ties") for k in (1, base["cols"])]
    if operator in ("masked_select", "attention"):
        variants += [
            ({}, d) for d in ("select_none", "select_one", "select_all", "seams")
        ]
    if operator == "masked_select":
        variants += [({"broadcast_mask": True}, "seams")]
    if operator == "attention":
        variants += [({"causal": True}, "uniform")]
    for i, (changes, distribution) in enumerate(variants):
        cases.append(
            make_case(
                operator,
                {**base, **changes},
                case_id=f"boundary_{i:02d}",
                role="guard",
                distribution=distribution,
                seed=8200 + i,
            )
        )
    return cases

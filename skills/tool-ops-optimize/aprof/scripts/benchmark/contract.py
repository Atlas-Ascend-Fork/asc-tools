# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Fail-closed identities, tensor layouts and immutable case rosters."""

from __future__ import annotations

import contextlib
import fcntl
import hashlib
import json
import math
from pathlib import Path
import re

VERSION = 1
DECISION = "paired_process_log_median_v1"
INTERVAL = "process_log_mean_student_t_with_engineering_guard"
DTYPES = {
    "float32": (0, 4),
    "float16": (1, 2),
    "int32": (2, 4),
    "int64": (3, 8),
    "bool": (4, 1),
    "int8": (5, 1),
}
ALLOWED_SOURCE = ("op_kernel/", "op_host/")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read(path):
    def unique(pairs):
        result = {}
        for k, v in pairs:
            require(k not in result, "duplicate JSON key: " + k)
            result[k] = v
        return result

    return json.loads(
        Path(path).read_text(),
        object_pairs_hook=unique,
        parse_constant=lambda x: (_ for _ in ()).throw(
            ValueError("nonfinite JSON: " + x)
        ),
    )


def canonical(value):
    return json.dumps(
        value,
        sort_keys=True,
        separators=(",", ":"),
        ensure_ascii=False,
        allow_nan=False,
    ).encode()


def identity(value):
    return hashlib.sha256(canonical(value)).hexdigest()


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def ref(path):
    p = Path(path).resolve(strict=True)
    return {"path": str(p), "sha256": digest(p)}


def checked(item):
    p = Path(item["path"])
    require(
        p.is_absolute() and p.is_file() and digest(p) == item["sha256"],
        "changed/missing artifact: " + str(p),
    )
    return p


def save(path, value):
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("x") as f:
        f.write(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n")


def ram_path(path):
    p = Path(path).resolve()
    require(
        p.is_relative_to("/dev/shm") and p != Path("/dev/shm"),
        "raw/build artifacts must be under /dev/shm",
    )
    return p


def source_files(root):
    root = Path(root).resolve(strict=True)
    result = {}
    for p in sorted(root.rglob("*")):
        require(not p.is_symlink(), "source symlinks are not allowed: " + str(p))
        if p.is_file():
            require(
                p.suffix
                in (".asc", ".h", ".hpp", ".cpp", ".json", ".txt", ".md", ".cmake")
                or p.name in ("LICENSE",),
                "unexpected source artifact: " + str(p),
            )
            result[p.relative_to(root).as_posix()] = digest(p)
    require(result, "empty source tree")
    return result


def validate_changes(before, after, allowed):
    require(
        allowed and all(p in ALLOWED_SOURCE for p in allowed),
        "unsupported source permission",
    )
    changed = sorted(
        k for k in before.keys() | after.keys() if before.get(k) != after.get(k)
    )
    require(changed, "candidate has no source change")
    require(
        all(
            any(k.startswith(p) for p in allowed)
            and Path(k).suffix in (".asc", ".h", ".hpp", ".cpp")
            and ".." not in Path(k).parts
            for k in changed
        ),
        "candidate changed a protected file",
    )
    return changed


def tensor(name, shape, dtype="float32", *, strides=None, length_output=-1):
    shape = list(shape)
    if strides is None:
        strides = [math.prod(shape[i + 1 :]) for i in range(len(shape))]
    n = 0 if 0 in shape else (1 + sum((s - 1) * t for s, t in zip(shape, strides)))
    return {
        "name": name,
        "shape": shape,
        "dtype": dtype,
        "strides": list(strides),
        "capacity_bytes": n * DTYPES[dtype][1],
        "length_output": length_output,
    }


def validate_tensor(t):
    require(
        re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]*", t["name"]) is not None, "tensor name"
    )
    require(t["dtype"] in DTYPES, "tensor dtype")
    shape, strides = t["shape"], t["strides"]
    require(0 < len(shape) <= 8 and len(shape) == len(strides), "tensor rank")
    require(
        all(type(x) is int and x >= 0 for x in shape + strides),
        "negative/noninteger tensor geometry",
    )
    n = 0 if 0 in shape else 1 + sum((s - 1) * t for s, t in zip(shape, strides))
    require(
        type(t["capacity_bytes"]) is int
        and t["capacity_bytes"] == n * DTYPES[t["dtype"]][1]
        and t["capacity_bytes"] < 2**63,
        "tensor capacity/stride overflow",
    )
    require(type(t.get("length_output", -1)) is int, "length output index")


def validate_case(case):
    require(re.fullmatch(r"[a-zA-Z0-9_-]+", case["id"]) is not None, "unsafe case id")
    require(case["role"] in ("target", "guard", "correctness"), "case role")
    for key in ("inputs", "outputs"):
        require(
            case[key] and len({t["name"] for t in case[key]}) == len(case[key]),
            "empty/duplicate tensors",
        )
        for t in case[key]:
            validate_tensor(t)
    for t in case["outputs"]:
        k = t.get("length_output", -1)
        require(
            k == -1
            or (
                0 <= k < len(case["outputs"])
                and case["outputs"][k]["dtype"] == "int64"
                and case["outputs"][k]["shape"] == [1]
                and len(t["shape"]) == 1
            ),
            "invalid dynamic length descriptor",
        )
    require(type(case["seed"]) is int and 0 <= case["seed"] < 2**63, "case seed")
    require(isinstance(case["attrs"], dict), "case attributes")
    require(
        all(
            isinstance(k, str)
            and re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]*", k)
            and type(v) in (int, float, bool, str)
            and (not isinstance(v, float) or math.isfinite(v))
            for k, v in case["attrs"].items()
        ),
        "attributes must be finite scalar values",
    )
    return case


def validate_task(task):
    require(
        task.get("version") == VERSION and task["round"] in (1, 2, 3),
        "task version/round",
    )
    require(re.fullmatch(r"r[123]_[a-z0-9_]+", task["id"]) is not None, "task id")
    require(
        task["environment"]["soc"] == "Ascend910_9392"
        and task["environment"]["cann"] == "9.0.0",
        "unqualified environment",
    )
    require(
        task["allowed_source_paths"]
        and set(task["allowed_source_paths"]) <= set(ALLOWED_SOURCE),
        "source permissions",
    )
    require(
        set(task["hints"]) == {"questions", "mechanism", "applicability", "refutation"},
        "four hints required",
    )
    require(
        task["measurement"]["decision_method"] == DECISION
        and task["measurement"]["interval_method"] == INTERVAL,
        "measurement policy",
    )
    require(
        all(
            type(task["resources"][name]) is int and task["resources"][name] > 0
            for name in (
                "max_io_bytes",
                "max_workspace_bytes",
                "max_snapshot_bytes",
                "native_timeout_seconds",
            )
        ),
        "invalid resource budget",
    )
    require(
        task["resources"]["native_timeout_seconds"] <= 3600,
        "native timeout exceeds execution cap",
    )
    cases = task["cases"]
    require(
        cases and len({c["id"] for c in cases}) == len(cases),
        "empty/duplicate case roster",
    )
    for c in cases:
        validate_case(c)
        require(c["operator"] == task["operator"], "case operator differs from task")
        from .cases import make_case

        semantic = make_case(
            c["operator"],
            c["parameters"],
            case_id=c["id"],
            role=c["role"],
            distribution=c["distribution"],
            seed=c["seed"],
        )
        require(
            all(c[k] == semantic[k] for k in ("inputs", "outputs", "attrs")),
            "case descriptor/parameter semantics differ",
        )
        require(
            sum(t["capacity_bytes"] for k in ("inputs", "outputs") for t in c[k])
            <= task["resources"]["max_io_bytes"],
            "case resource cap",
        )
        require(
            sum(t["capacity_bytes"] for t in c["outputs"]) * 19
            <= task["resources"]["max_snapshot_bytes"],
            "case snapshot cap",
        )
    require(
        any(c["role"] == "target" for c in cases)
        and any(c["role"] == "guard" for c in cases),
        "target and guard required",
    )
    require(
        task["cegis"] == {"shrink_attempts": 32, "neighbors": 12, "rounds": 3},
        "CEGIS budgets changed",
    )
    return task


def freeze_cases(task, cases, previous=None):
    require(len({c["id"] for c in cases}) == len(cases), "duplicate frozen case")
    for c in cases:
        validate_case(c)
    if previous:
        require(
            previous["contract_sha256"] == contract_identity(task),
            "contract changed between expansions",
        )
        old = {c["id"]: c for c in previous["cases"]}
        new = {c["id"]: c for c in cases}
        require(
            all(new.get(k) == v for k, v in old.items()),
            "cannot remove/change a frozen case or its role",
        )
    old = {c["id"]: c for c in task["cases"]}
    new = {c["id"]: c for c in cases}
    require(
        all(new.get(k) == v for k, v in old.items()),
        "cannot remove/change declared cases",
    )
    updated = {**task, "cases": cases}
    validate_task(updated)
    return {
        "version": 1,
        "task_sha256": identity(updated),
        "contract_sha256": contract_identity(task),
        "parent_sha256": identity(previous) if previous else None,
        "task": updated,
        "cases": cases,
        "cases_sha256": identity(cases),
        "requires_requalification": True,
    }


def contract_identity(task):
    return identity({k: v for k, v in task.items() if k != "cases"})


@contextlib.contextmanager
def tool_lock(path):
    p = Path(str(path) + ".toolchain")
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        yield

# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Bootstrap adjacent cases only from bound, actually prepared tiling metadata."""

import copy
from .cases import make_case
from .contract import (
    checked,
    contract_identity,
    identity,
    read,
    require,
    validate_task,
)


def bootstrap(task, metadata_receipt):
    evidence = read(metadata_receipt)
    build = read(checked(evidence["build"]))
    require(
        evidence["task_sha256"] == identity(task) == build["task_sha256"],
        "tiling task identity mismatch",
    )
    require(
        evidence["sources"] == [r["source_sha256"] for r in build["roles"]],
        "tiling source mismatch",
    )
    execution = evidence["execution"]
    require(execution["returncode"] == 0, "tiling inspection failed")
    import json

    actual = [
        json.loads(line.split(":", 1)[1])
        for line in checked(execution["stdout"]).read_text().splitlines()
        if line.startswith("PAIR_METADATA_JSON:")
    ]
    require(
        actual == evidence["metadata"] and actual,
        "metadata differs from native observation",
    )
    generated, seen = (
        [],
        {
            identity(
                {k: c[k] for k in ("operator", "parameters", "distribution", "seed")}
            )
            for c in task["cases"]
        },
    )
    parents = {c["id"]: c for c in task["cases"]}
    for item in actual:
        if item["role"] != 0:
            continue
        require(item["case_id"] in parents, "metadata case is not frozen")
        if parents[item["case_id"]]["distribution"] != "uniform":
            continue
        for b in item["boundaries"]:
            require(
                b["basis"] and type(b["value"]) is int and b["value"] > 0,
                "missing boundary basis",
            )
            parameter = b["parameter"]
            if parameter.startswith("__"):
                continue
            parent = parents[item["case_id"]]
            # Bootstrap shape boundaries are guards by the predeclared policy.
            # Existing target roles and all feedback roles remain immutable.
            for role in (task["boundary_rules"].get("bootstrap_role", "guard"),):
                for delta in (-1, 0, 1):
                    value = b["value"] + delta
                    if value <= 0:
                        continue
                    parameters = {**parent["parameters"], parameter: value}
                    try:
                        c = make_case(
                            task["operator"],
                            parameters,
                            case_id=f"bootstrap_{len(generated):04d}",
                            role=role,
                            distribution=parent["distribution"],
                            seed=parent["seed"],
                        )
                    except ValueError:
                        continue
                    if (
                        sum(
                            t["capacity_bytes"]
                            for key in ("inputs", "outputs")
                            for t in c[key]
                        )
                        > task["resources"]["max_io_bytes"]
                    ):
                        continue
                    key = identity(
                        {
                            k: c[k]
                            for k in ("operator", "parameters", "distribution", "seed")
                        }
                    )
                    if key in seen:
                        continue
                    seen.add(key)
                    c["boundary"] = {
                        "parameter": parameter,
                        "value": b["value"],
                        "delta": delta,
                        "basis": b["basis"],
                        "build_sha256": evidence["build"]["sha256"],
                        "source_sha256": evidence["sources"][0],
                        "parent_case": parent["id"],
                        "role_policy": "declared_before_measurement",
                        "unchanged": [
                            "dtype",
                            "attrs_except_changed_dimension",
                            "distribution",
                            "seed",
                        ],
                    }
                    generated.append(c)
    require(generated, "no legal new tiling-derived boundaries")
    return generated


def retained_union(parent, previous, generated):
    """Preserve old case identities and append genuinely new metadata boundaries."""
    validate_task(parent)
    validate_task(previous)
    require(
        contract_identity(parent) == contract_identity(previous),
        "retained task changed the computation contract",
    )
    old = {case["id"]: case for case in previous["cases"]}
    require(
        all(old.get(case["id"]) == case for case in parent["cases"]),
        "retained task changed a seed case or role",
    )
    complete = copy.deepcopy(previous["cases"])

    def semantic_key(case):
        return identity(
            {
                key: case[key]
                for key in ("operator", "parameters", "distribution", "seed")
            }
        )

    seen = {semantic_key(case) for case in complete}
    used = set(old)
    index = 0
    for original in generated:
        key = semantic_key(original)
        if key in seen:
            continue
        while f"bootstrap_{index:04d}" in used:
            index += 1
        case = copy.deepcopy(original)
        case["id"] = f"bootstrap_{index:04d}"
        index += 1
        complete.append(case)
        seen.add(key)
        used.add(case["id"])
    validate_task({**previous, "cases": complete})
    return complete


def verify_receipt(task, receipt, source_sha256):
    """Verify either one bootstrap or its exact append-only retained-case union."""
    validate_task(task)
    parent = read(checked(receipt["parent_task"]))
    require(
        contract_identity(parent) == contract_identity(task),
        "bootstrap changed the computation contract",
    )
    metadata = read(checked(receipt["metadata"]))
    require(
        metadata["sources"][0] == source_sha256, "bootstrap does not describe frozen S"
    )
    generated = bootstrap(parent, checked(receipt["metadata"]))
    if "retained_previous_task" in receipt:
        previous = read(checked(receipt["retained_previous_task"]))
        count = len(previous["cases"])
        require(
            type(receipt.get("retained_previous_cases")) is int
            and receipt["retained_previous_cases"] == count,
            "retained case count mismatch",
        )
        complete = retained_union(parent, previous, generated)
        require(
            receipt["cases"] == complete[count:],
            "retained bootstrap generation changed",
        )
        require(
            task["cases"][: len(complete)] == complete,
            "retained/new boundary case union missing/changed",
        )
        return {
            "cases": len(complete) - count,
            "retained_cases": count,
            "generated_boundaries": len(generated),
        }
    require(
        "retained_previous_cases" not in receipt,
        "retained case count requires the previous task binding",
    )
    require(generated == receipt["cases"], "bootstrap generation changed")
    active = {case["id"]: case for case in task["cases"]}
    require(
        all(active.get(case["id"]) == case for case in parent["cases"] + generated),
        "tiling-derived boundary cases missing/changed",
    )
    return {"cases": len(generated)}

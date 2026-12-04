# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Budgeted real-feedback reduction. The executor supplies evidence, not predictions."""

from copy import deepcopy

from .cases import make_case
from .contract import checked, contract_identity, identity, require, validate_case

FAILURES = {"correctness_failure", "confirmed_regression", "confirmed_recovery_failure"}
FAULTS = {
    "environment_failure",
    "oracle_failure",
    "invalid_measurement",
    "build_failure",
}


def checked_observation(observation, candidate, hypothesis, case):
    require(
        observation["candidate_sha256"] == candidate
        and observation["hypothesis_sha256"] == hypothesis
        and observation["case_sha256"] == identity(case),
        "feedback identity mismatch",
    )
    require(
        observation.get("evidence")
        and observation.get("producer") == "real_executor_v1",
        "real execution evidence required",
    )
    for artifact in observation["evidence"]:
        checked(artifact)
    require(
        observation["kind"] in FAILURES | FAULTS | {"passed", "unknown"},
        "unclassified failure",
    )
    return observation


def shrink_candidates(case, dimension):
    value = case["parameters"].get(dimension)
    require(
        type(value) is int and value > 1,
        "shrink dimension must be a declared positive integer parameter",
    )
    # Decreasing candidates preserve every other parameter and the frozen role.
    proposed = sorted({1, value // 2, max(1, value - 1)})
    for n in proposed:
        if n >= value:
            continue
        try:
            c = make_case(
                case["operator"],
                {**case["parameters"], dimension: n},
                case_id=case["id"],
                role=case["role"],
                distribution=case["distribution"],
                seed=case["seed"],
            )
        except ValueError:
            continue
        c["origin"] = "cegis_candidate"
        yield c


def expand(
    task,
    case,
    candidate_sha256,
    hypothesis,
    dimension,
    run_case,
    *,
    prior=None,
    round_number=None,
):
    """run_case(case) must execute the frozen code and independently check the result."""
    hypothesis_sha = identity(hypothesis)
    require(
        hypothesis and dimension in case["parameters"],
        "hypothesis and change dimension required",
    )
    require(
        type(case["parameters"][dimension]) is int
        and case["parameters"][dimension] > 0,
        "feedback dimension must be a positive integer parameter",
    )
    round_ = (
        round_number
        if round_number is not None
        else 1
        if prior is None
        else prior["round"] + 1
    )
    if prior:
        require(
            prior["contract_sha256"] == contract_identity(task),
            "expansion contract changed",
        )
    require(
        type(round_) is int and 1 <= round_ <= task["cegis"]["rounds"],
        "stage expansion budget exhausted",
    )
    validate_case(case)

    def fits(c):
        return (
            sum(t["capacity_bytes"] for key in ("inputs", "outputs") for t in c[key])
            <= task["resources"]["max_io_bytes"]
            and sum(t["capacity_bytes"] for t in c["outputs"]) * 19
            <= task["resources"]["max_snapshot_bytes"]
        )

    require(fits(case), "feedback case exceeds declared resources")

    def execute(c):
        return checked_observation(run_case(c), candidate_sha256, hypothesis_sha, c)

    original = execute(case)
    record = {
        "version": 1,
        "origin": "cegis",
        "round": round_,
        "task_id": task["id"],
        "task_sha256": identity(task),
        "contract_sha256": contract_identity(task),
        "candidate_sha256": candidate_sha256,
        "hypothesis": hypothesis,
        "hypothesis_sha256": hypothesis_sha,
        "parent_sha256": identity(prior) if prior else None,
        "parent_case": case,
        "changed_dimension": dimension,
        "invariants": {k: v for k, v in case["parameters"].items() if k != dimension},
        "frozen_role": case["role"],
        "reproduction": original,
        "attempts": [],
        "neighbors": [],
        "admitted_cases": [],
    }
    if original["kind"] not in FAILURES:
        return {
            **record,
            "origin": "engineering_issue"
            if original["kind"] in FAULTS
            else "reproduction_attempt",
            "status": "engineering_fault"
            if original["kind"] in FAULTS
            else "not_reproduced",
        }
    reproduced = execute(case)
    record["confirmation"] = reproduced
    if reproduced["kind"] != original["kind"]:
        return {
            **record,
            "origin": "engineering_issue"
            if reproduced["kind"] in FAULTS
            else "reproduction_attempt",
            "status": "engineering_fault"
            if reproduced["kind"] in FAULTS
            else "not_reproduced",
        }
    current, tried = deepcopy(case), set()
    exhausted, executions = False, 0
    while executions < task["cegis"]["shrink_attempts"]:
        if current["parameters"][dimension] <= 1:
            break
        proposals = [
            c
            for c in shrink_candidates(current, dimension)
            if identity(c) not in tried and fits(c)
        ]
        if not proposals:
            break
        retained = False
        for proposal in proposals:
            if executions == task["cegis"]["shrink_attempts"]:
                exhausted = True
                break
            tried.add(identity(proposal))
            result = execute(proposal)
            executions += 1
            keep = result["kind"] == original["kind"]
            confirmation = (
                execute(proposal)
                if keep and executions < task["cegis"]["shrink_attempts"]
                else None
            )
            if confirmation is not None:
                executions += 1
            keep = (
                keep
                and confirmation is not None
                and confirmation["kind"] == result["kind"]
            )
            record["attempts"].append(
                {
                    "case": proposal,
                    "observation": result,
                    "confirmation": confirmation,
                    "retained": keep,
                }
            )
            if keep:
                current = proposal
                retained = True
                break
        if not retained:
            break
    record["minimal_case"] = current
    # Neighbor roles are chosen before testing, never based on their performance.
    n = current["parameters"][dimension]
    for delta in (-1, 1, -2, 2, -8, 8, -16, 16, -32, 32, -64, 64):
        if len(record["neighbors"]) >= task["cegis"]["neighbors"]:
            break
        if n + delta <= 0:
            continue
        try:
            neighbor = make_case(
                case["operator"],
                {**current["parameters"], dimension: n + delta},
                case_id=f"cegis_r{round_}_{identity(case)[:10]}_{len(record['neighbors']):02d}",
                role=case["role"],
                distribution=case["distribution"],
                seed=case["seed"],
            )
        except ValueError:
            continue
        if not fits(neighbor):
            continue
        neighbor["origin"] = "cegis"
        neighbor["lineage"] = {
            "parent_case_sha256": identity(case),
            "minimal_case_sha256": identity(current),
            "candidate_sha256": candidate_sha256,
            "hypothesis_sha256": hypothesis_sha,
            "dimension": dimension,
            "delta": delta,
            "invariants": record["invariants"],
        }
        result = execute(neighbor)
        record["neighbors"].append({"case": neighbor, "observation": result})
        if result["kind"] not in FAULTS:
            record["admitted_cases"].append(neighbor)
    # A reproducible failure remains unresolved until a later frozen candidate passes it.
    record["admitted_cases"].insert(
        0,
        {
            **current,
            "id": f"cegis_r{round_}_{identity(case)[:10]}_minimal",
            "origin": "cegis",
            "lineage": {
                "parent_case_sha256": identity(case),
                "candidate_sha256": candidate_sha256,
                "hypothesis_sha256": hypothesis_sha,
                "dimension": dimension,
                "invariants": record["invariants"],
            },
        },
    )

    # Intermediate failures remain obligations even if a smaller failure exists.
    def input_key(c):
        return identity(
            {k: c[k] for k in ("operator", "parameters", "seed", "distribution")}
        )

    admitted = {input_key(c) for c in record["admitted_cases"] + task["cases"]}
    for i, attempt in enumerate(record["attempts"]):
        proposal = attempt["case"]
        confirmation = attempt["confirmation"]
        if attempt["observation"]["kind"] in FAULTS or (
            confirmation and confirmation["kind"] in FAULTS
        ):
            continue
        if input_key(proposal) in admitted:
            continue
        record["admitted_cases"].append(
            {
                **proposal,
                "id": f"cegis_r{round_}_{identity(case)[:10]}_shrink_{i:02d}",
                "origin": "cegis",
                "lineage": {
                    "parent_case_sha256": identity(case),
                    "candidate_sha256": candidate_sha256,
                    "hypothesis_sha256": hypothesis_sha,
                    "dimension": dimension,
                    "invariants": record["invariants"],
                    "shrink_attempt": i,
                },
            }
        )
        admitted.add(input_key(proposal))
    record["shrink_executions"] = executions
    record["budget_exhausted"] = (
        exhausted or executions >= task["cegis"]["shrink_attempts"]
    )
    record["status"] = "incomplete"
    record["requires_requalification"] = True
    return record

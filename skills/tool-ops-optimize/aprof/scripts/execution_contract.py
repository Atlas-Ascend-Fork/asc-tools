# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Small executable checks for P/O obligations and two known failure mechanisms.

These checks preserve identities and uncertainty. They do not certify a causal
explanation, infer hardware overlap from prose, or replace numerical/performance
validation. The same arithmetic helpers are available to ordinary knowledge users.
"""

import argparse
import hashlib
import json
import math
from pathlib import Path
import re


def require(condition, message):
    if not condition:
        raise ValueError(message)


def text(item, key):
    require(
        isinstance(item.get(key), str) and item[key].strip(),
        "execution obligation missing " + key,
    )


def _raw_new_evidence(ids, old_ids, index):
    return [
        key
        for key in ids
        if key not in old_ids and index.get(key, {}).get("kind") == "raw"
    ]


def validate_plan(checks, case_ids, claims, evidence_index):
    require(
        isinstance(checks, list) and 1 <= len(checks) <= 3,
        "P final plan requires one to three decisive execution_checks",
    )
    seen = set()
    for check in checks:
        for key in ("id", "premise", "action", "new_cost", "refute"):
            text(check, key)
        require(check["id"] not in seen, "duplicate execution obligation ID")
        seen.add(check["id"])
        require(
            check.get("premise_status")
            in ("observed", "hypothesis", "unknown", "refuted"),
            "invalid premise status",
        )
        scope = check.get("case_ids")
        require(
            isinstance(scope, list)
            and scope
            and len(scope) == len(set(scope))
            and set(scope) <= set(case_ids),
            "execution obligation must bind existing cases without changing task scope",
        )
        sources = check.get("source_claims")
        require(
            isinstance(sources, list)
            and len(sources) == len(set(sources))
            and set(sources) <= set(claims),
            "source_claims must name existing task claim IDs; use [] for a new explicit hypothesis",
        )
        evidence = check.get("evidence")
        require(
            isinstance(evidence, list)
            and evidence
            and set(evidence) <= set(evidence_index),
            "execution obligation needs indexed evidence",
        )
        for cid in sources:
            old = claims[cid]
            if (
                old.get("status") in ("unknown", "refuted")
                and check["premise_status"] == "observed"
            ):
                require(
                    _raw_new_evidence(
                        evidence, old.get("evidence", []), evidence_index
                    ),
                    "unknown/refuted premise cannot become observed without newly indexed raw evidence: "
                    + cid,
                )
    return checks


def _contains_source(value, expected):
    if isinstance(value, list):
        return any(_contains_source(item, expected) for item in value)
    if not isinstance(value, dict):
        return False
    sources = value.get("sources")
    return (
        value.get("source_sha256") == expected
        or value.get("candidate_source_sha256") == expected
        or (isinstance(sources, list) and expected in sources)
        or any(_contains_source(item, expected) for item in value.values())
    )


def validate_realization(
    checks, plan_checks, candidate, evidence_index, candidate_source_sha256
):
    require(isinstance(checks, list), "O must return realization_checks")
    expected = {x["id"] for x in plan_checks}
    require(
        len(checks) == len(expected) and {x.get("id") for x in checks} == expected,
        "O must account for every selected P obligation exactly once",
    )
    candidate = Path(candidate).resolve(strict=True)
    for check in checks:
        require(
            check.get("status") in ("implemented", "partial", "not_implemented"),
            "invalid realization status",
        )
        require(
            check.get("actual_status") in ("observed", "unknown", "refuted"),
            "invalid actual-configuration status",
        )
        sites = check.get("code_sites")
        require(
            isinstance(sites, list) and (sites or check["status"] == "not_implemented"),
            "realization needs real source sites",
        )
        for site in sites:
            match = re.fullmatch(r"(op_host/[^:]+|op_kernel/[^:]+):([1-9][0-9]*)", site)
            require(
                match is not None,
                "code site must be relative op_host/op_kernel file:line",
            )
            path = (candidate / match[1]).resolve(strict=True)
            require(
                path.is_relative_to(candidate) and path.is_file(),
                "code site escaped candidate",
            )
            require(
                int(match[2]) <= len(path.read_text().splitlines()),
                "code site line is outside actual source",
            )
        text(check, "remaining_check")
        evidence = check.get("evidence")
        require(
            isinstance(evidence, list) and set(evidence) <= set(evidence_index),
            "realization uses unindexed evidence",
        )
        if check["actual_status"] == "observed":
            matched = False
            for key in evidence:
                entry = evidence_index[key]
                if entry["kind"] != "raw":
                    continue
                path = Path(entry["file"]["path"])
                require(
                    hashlib.sha256(path.read_bytes()).hexdigest()
                    == entry["file"]["sha256"],
                    "indexed realization artifact changed",
                )
                try:
                    data = json.loads(path.read_text())
                except (ValueError, UnicodeError):
                    continue
                matched = matched or _contains_source(data, candidate_source_sha256)
            require(
                matched,
                "actual candidate configuration needs raw evidence bound to this candidate; parent data and requests do not suffice",
            )
    return checks


def actual_delta(
    parent, candidate, field, relation, *, parent_sha256, candidate_sha256
):
    """Compare explicitly observed values, never substitute requested parameters.

    Callers must bind each observation to its producer artifact and audited source.
    This function checks those bindings syntactically; it does not authenticate an
    untrusted author's claim that an arbitrary number is an actual observation.
    """
    require(relation in ("less", "equal", "greater"), "invalid relation")
    accepted_kinds = ("compiled_prepared", "measured_execution", "source_count")
    for record, expected in ((parent, parent_sha256), (candidate, candidate_sha256)):
        require(
            record.get("source_sha256") == expected,
            "observation is bound to the wrong source",
        )
        if record.get("kind") not in accepted_kinds or field not in record.get(
            "values", {}
        ):
            return {
                "status": "unknown",
                "reason": "Both sides need actual values of the requested kind; source requests are not actual tiling.",
            }
        binding = record.get("producer")
        require(
            isinstance(binding, dict) and set(binding) == {"path", "sha256"},
            "observation needs a producer file binding",
        )
        path = Path(binding["path"]).resolve(strict=True)
        require(
            hashlib.sha256(path.read_bytes()).hexdigest() == binding["sha256"],
            "producer artifact changed",
        )
    require(
        parent["kind"] == candidate["kind"]
        and parent.get("units") == candidate.get("units")
        and parent.get("scope") == candidate.get("scope"),
        "observation kind, units and scope must match",
    )
    before, after = parent["values"][field], candidate["values"][field]
    require(
        type(before) in (int, float)
        and type(after) in (int, float)
        and math.isfinite(before)
        and math.isfinite(after),
        "finite numeric actual values required",
    )
    matched = {
        "less": after < before,
        "equal": after == before,
        "greater": after > before,
    }[relation]
    return {
        "status": "supported" if matched else "refuted",
        "parent": before,
        "candidate": after,
        "difference": after - before,
        "relation": relation,
        "scope": parent["scope"],
        "units": parent.get("units"),
        "limitation": "Only this observed property; no whole-call speedup or hardware bottleneck inferred.",
    }


def reduction_stages(logical_k, actual_base_k):
    require(
        type(logical_k) is int
        and type(actual_base_k) is int
        and logical_k > 0
        and actual_base_k > 0,
        "positive actual integer reduction geometry required",
    )
    return (logical_k + actual_base_k - 1) // actual_base_k


def activated_footprint(support_rows, key_group, query_group=1):
    """Exact binary-support counts for a declared whole-group activation rule.

    This is a source-model calculation, not a PMU observation. Width/tail and query
    sharing are explicit so a fixed nonzero count cannot stand in for active traffic.
    """
    require(
        type(key_group) is int
        and key_group > 0
        and type(query_group) is int
        and query_group > 0,
        "positive group sizes required",
    )
    require(
        isinstance(support_rows, list)
        and support_rows
        and all(isinstance(r, list) for r in support_rows),
        "nonempty support rows required",
    )
    width = len(support_rows[0])
    require(
        width > 0
        and all(
            len(r) == width and all(type(x) is bool for x in r) for r in support_rows
        ),
        "rectangular boolean support required",
    )
    active_groups = bulk_rows = 0
    for q in range(0, len(support_rows), query_group):
        for k in range(0, width, key_group):
            stop = min(width, k + key_group)
            if any(
                support_rows[i][j]
                for i in range(q, min(len(support_rows), q + query_group))
                for j in range(k, stop)
            ):
                active_groups += 1
                bulk_rows += stop - k
    return {
        "kind": "source_model_count",
        "nonzero_weights": sum(sum(r) for r in support_rows),
        "key_group": key_group,
        "query_group": query_group,
        "active_groups": active_groups,
        "bulk_V_rows_per_declared_query_group": bulk_rows,
        "limitation": "Assumes each activated key group loads/converts its whole width once per query group. Match the real guards, tails and sharing before interpreting this as implementation work.",
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=("actual-delta", "footprint"))
    parser.add_argument("input", type=Path)
    args = parser.parse_args()
    data = json.loads(args.input.read_text())
    result = (
        actual_delta(**data)
        if args.operation == "actual-delta"
        else activated_footprint(**data)
    )
    print(json.dumps(result, ensure_ascii=False, indent=2))

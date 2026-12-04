# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Public feedback projection; private evaluation belongs to a confined controller service."""

import math
import re


def public_feedback(result, case_ids):
    allowed = set(case_ids)
    if not all(re.fullmatch(r"case_\d{3}", key) for key in allowed):
        raise ValueError("nonpublic case identity")
    out = {
        "status": result.get("status")
        if result.get("status") in ("passed", "failed", "error")
        else "error"
    }
    if out["status"] == "error":
        codes = {
            stage + "_failed"
            for stage in (
                "input",
                "build",
                "correctness",
                "performance",
                "isolation",
                "review",
            )
        }
        out["code"] = (
            result.get("code") if result.get("code") in codes else "input_failed"
        )
        out["diagnostics"] = "controller_review_required"
        return out
    out["cases"] = []
    for row in result.get("cases", []):
        if (
            not isinstance(row, dict)
            or row.get("id") not in allowed
            or type(row.get("passed")) is not bool
            or type(row.get("copy_checks")) is not int
            or row["copy_checks"] < 0
        ):
            continue
        out["cases"].append({k: row[k] for k in ("id", "passed", "copy_checks")})
    if not out["cases"]:
        out["status"] = "error"
    performance = result.get("performance", {})
    if isinstance(performance, dict):
        rows = []
        for row in performance.get("cases", []):
            if not isinstance(row, dict) or row.get("id") not in allowed:
                continue
            clean = {"id": row["id"]}
            for key in (
                "speedup_ratio",
                "reference_ratio",
                "median_ratio",
                "independent_processes",
                "threshold",
                "order_contrast_log",
            ):
                value = row.get(key)
                if type(value) in (int, float) and math.isfinite(value):
                    clean[key] = value
            for key in (
                "threshold_passed",
                "median_threshold_point_passed",
                "retry_recommended",
                "order_bias_observed",
                "order_threshold_invariant",
            ):
                if type(row.get(key)) is bool:
                    clean[key] = row[key]
            rows.append(clean)
        if rows:
            out["performance"] = {"status": "measured", "cases": rows}
    return out


def executor(*args, **kwargs):
    raise ValueError(
        "isolation_unverified: private feedback requires a confined controller service"
    )

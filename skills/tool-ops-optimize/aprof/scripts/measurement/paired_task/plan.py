# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Freeze one build and its verified case files before touching the device."""

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
from compare import validate, verify_bindings
from paired_stats import (
    digest,
    require,
    PROTOCOL,
    PROCESS_PROTOCOL,
    DECISION_METHOD,
    MEASUREMENT_POLICY,
    WINDOWS,
    MAX_PROFILE_TASKS,
    task_budget,
)
from oracle_admission import admit, role_sources


def make_plan(
    build,
    cases_path,
    device,
    lock,
    exporter,
    mode="lean",
    hap_reference=None,
    case_windows=None,
):
    manifest_path = Path(build).resolve() / "build-manifest.json"
    manifest = json.loads(manifest_path.read_text())
    if manifest.get("module_api_version", 1) not in (1, 2):
        raise ValueError("unsupported module API version")
    if manifest.get("module_api_version") == 2 and "input_count" not in manifest:
        raise ValueError("ABI v2 requires input_count")
    input_count = manifest.get(
        "input_count", 2
    )  # Frozen v1 manifests described two inputs.
    if type(input_count) is not int or input_count not in (1, 2):
        raise ValueError("adapter input_count must be one or two")
    input_keys = tuple("input-" + str(i) for i in range(input_count))
    cases_path = Path(cases_path).resolve()
    cases = json.loads(cases_path.read_text())
    bindings = list(manifest["bindings"])
    bindings += [
        {"path": str(p), "sha256": digest(p)} for p in (manifest_path, cases_path)
    ]
    operator = manifest.get("operator")
    if operator not in ("maximum", "sigmoid", "swi_glu", "grid_sampler_3d"):
        raise ValueError("a reviewed operator is required for oracle admission")
    strict = operator != "grid_sampler_3d"
    if len(manifest["roles"]) != 2:
        raise ValueError("exactly two implementation roles are required")
    if strict and input_count != ({"maximum": 2, "sigmoid": 1, "swi_glu": 1}[operator]):
        raise ValueError("operator/input_count mismatch")
    manifest["input_count"] = input_count
    sources = (
        [role_sources(manifest_path.parent, manifest, i, bindings) for i in (0, 1)]
        if strict
        else None
    )
    prepared = []
    for case in cases:
        args = case["args"]
        if any(k in args for k in ("module-a", "module-b", "device", "case-file")):
            raise ValueError("module/device arguments belong to the frozen plan")
        if {k for k in args if k.startswith("input-")} != set(input_keys):
            raise ValueError("case input files do not match adapter input_count")
        for key in (*input_keys, "expected-a", "expected-b"):
            path = Path(args[key])
            if not path.is_absolute():
                raise ValueError("absolute input/reference paths required")
            bindings.append({"path": str(path), "sha256": digest(path)})
        # References must already have passed the operator's independent oracle.
        # Keep that receipt as evidence; this tool does not implement an oracle.
        if strict:
            admission = admit(case, manifest, sources, bindings)
        else:
            # Archived grid-R7 experiments predate the v3 native oracle schema.
            # Preserve their explicit legacy path, never use it for elementwise.
            receipts = case["oracle_receipt"]
            receipts = [receipts] if isinstance(receipts, str) else receipts
            input_hashes = set()
            output_hashes = set()
            for raw in receipts:
                receipt = Path(raw)
                evidence = json.loads(receipt.read_text())
                if not receipt.is_absolute() or evidence.get("status") != "passed":
                    raise ValueError("a passed independent oracle receipt is required")
                bindings.append({"path": str(receipt), "sha256": digest(receipt)})
                input_hashes.update(
                    v["sha256"].removeprefix("sha256:")
                    for v in evidence.get("replay", {}).get("files", {}).values()
                )
                output_hashes.update(
                    v["actual"]["sha256"].removeprefix("sha256:")
                    for v in evidence.get("checks", [])
                )
            if not all(digest(args[k]) in input_hashes for k in input_keys) or not all(
                digest(args[k]) in output_hashes for k in ("expected-a", "expected-b")
            ):
                raise ValueError(
                    "input/reference bytes do not match the passed oracle receipts"
                )
            admission = {
                "scope": "legacy grid-R7 byte binding; no v3 native source/semantic admission"
            }
        argv = [v for key, value in args.items() for v in ("--" + key, str(value))]
        for key, value in (
            ("module-a", manifest["roles"][0]["binary"]),
            ("module-b", manifest["roles"][1]["binary"]),
            ("device", "0"),
        ):
            argv += ["--" + key, value]
        # These reviewed legacy adapters launch one kernel, except grid-R7's two.
        kernels = 2 if operator == "grid_sampler_3d" else 1
        item = {
            "id": case["id"],
            "argv": argv,
            "oracle_admission": admission,
            "kernel_counts": [kernels, kernels],
        }
        reference = case.get("hap_reference", hap_reference)
        if reference:
            path = Path(reference).resolve()
            anchor = json.loads(path.read_text())
            binding = {"path": str(path), "sha256": digest(path)}
            bindings.append(binding)
            key = str(case.get("hap_case_id", case["id"]))
            item["hap"] = {
                "reference": binding,
                "case_id": key,
                "formula_version": anchor.get("formula_version"),
                "hardware_reference": anchor.get("hardware_reference"),
                **anchor.get("cases", {}).get(key, {}),
            }
        prepared.append(item)
    return assemble_plan(
        manifest, prepared, bindings, device, lock, exporter, mode, case_windows
    )


def read_case_windows(path):
    return json.loads(Path(path).read_text()) if path else None


def choose_window(spec):
    """Hints select a starting window before collection; they never certify it."""
    require(isinstance(spec, dict), "case window must be an object")
    require(
        set(spec) <= {"window", "symptom", "reason", "evidence"},
        "unknown case window fields",
    )
    hints = {
        "instruction_cache_rotation": "25+25",
        "insufficient_settle": "50+25",
        "insufficient_formal": "50+50",
    }
    if "symptom" in spec:
        require(spec["symptom"] in hints, "unknown window symptom")
    window = spec.get("window", hints.get(spec.get("symptom"), "2+5"))
    require(window in WINDOWS, "unsupported sampling window")
    require(
        not spec or isinstance(spec.get("reason"), str) and spec["reason"].strip(),
        "window choice needs a reason",
    )
    evidence = spec.get("evidence", [])
    require(
        isinstance(evidence, list), "window evidence must be a list of file bindings"
    )
    for item in evidence:
        require(
            set(item) == {"path", "sha256"} and Path(item["path"]).is_absolute(),
            "invalid window evidence binding",
        )
        require(
            digest(item["path"]) == item["sha256"],
            "changed window calibration evidence",
        )
    return {
        **spec,
        "window": window,
        "reason": spec.get(
            "reason",
            "default ordinary window; calibration scope must be established separately",
        ),
        "evidence": evidence,
    }


def assemble_plan(
    manifest, prepared, bindings, device, lock, exporter, mode="lean", case_windows=None
):
    """The single sampling-plan implementation for legacy and tensor adapters."""
    if mode not in ("lean", "confirm", "calibration"):
        raise ValueError("unknown measurement mode")
    copies = manifest["replicas"]
    require(prepared, "empty performance case list")
    request = {
        "argv": [manifest["binary"], "--device", "0"],
        "binary_sha256": manifest["binary_sha256"],
        "bindings": list({b["path"]: b for b in bindings}.values()),
    }
    request["argv"] += manifest.get("runner_arguments", [])
    lean = mode != "calibration"
    require(copies == 8, "protocol requires eight code copies per implementation")
    case_windows = {} if case_windows is None else case_windows
    require(
        isinstance(case_windows, dict)
        and set(case_windows) <= {c["id"] for c in prepared},
        "window map contains unknown cases",
    )
    configuration = {
        "replicas": copies,
        "warmup_calls": 2 * copies if lean else 100,
        "settle_calls": 2,
        "calls_per_block": 5,
        "comparison_quartets": 2 * copies,
        "control_quartets": 0 if lean else 2 * copies,
    }
    requests = []
    for case in prepared:
        choice = choose_window(case_windows.get(case["id"], {}))
        settle, formal = WINDOWS[choice["window"]]
        config = {
            **configuration,
            "settle_calls": settle,
            "calls_per_block": formal,
            "warmup_calls": 100
            if choice["window"] != "2+5" or not lean
            else 2 * copies,
        }
        case = {**case, "measurement_window": choice}
        count = task_budget(case, config)
        require(
            count <= MAX_PROFILE_TASKS,
            "one case exceeds Task identity budget; explicit collector segmentation/calibration required: "
            + case["id"],
        )
        batch = next(
            (
                r
                for r in requests
                if r["configuration"] == config
                and (not lean or r["task_budget"] + count <= MAX_PROFILE_TASKS)
            ),
            None,
        )
        if batch is None:
            batch = {
                **request,
                "bindings": list(request["bindings"]),
                "cases": [],
                "configuration": config,
                "task_budget": 0,
            }
            requests.append(batch)
        batch["cases"].append(case)
        batch["task_budget"] = (
            batch["task_budget"] + count if lean else max(batch["task_budget"], count)
        )
        batch["bindings"] += [
            item for item in choice["evidence"] if item not in batch["bindings"]
        ]
    for i, batch in enumerate(requests):
        batch["id"] = "comparison" if len(requests) == 1 else "comparison-" + str(i)

    def slot(request_id, i):
        return {
            "request_id": request_id,
            "replicate": i,
            "seed": 8100 + i,
            "swap": i % 2,
            "load_swap": (i // 2) % 2,
            "case_reverse": i % 2,
            "padding_mib": [0, 8, 128, 0, 128, 8, 0, 128, 8, 0][i],
        }

    plan = {
        "protocol": PROCESS_PROTOCOL if lean else PROTOCOL,
        "decision_method": DECISION_METHOD,
        "measurement_policy": MEASUREMENT_POLICY,
        "mode": "lean" if lean else "calibration",
        "case_ids": [c["id"] for c in prepared],
        "created_at": datetime.now(timezone.utc).isoformat(),
        "configuration": configuration,
        "replicates": 5,
        "requests": requests,
        "sequence": [slot(r["id"], i) for i in range(5) for r in requests],
        "decision": {
            "minimum_gain": 0.01,
            "equivalence": 0.01,
            "order_tolerance": 0.01,
            "placement_guard": 0.015,
        },
        "visible_device": device,
        "device_lock": str(Path(lock).resolve()),
        "native_timeout_seconds": min(
            3600,
            max(
                120, 60 * len(prepared), max(r["task_budget"] for r in requests) // 100
            ),
        ),
        "exporter": str(Path(exporter).resolve()),
    }
    if lean:
        plan["decision"].update(
            confidence=0.975,
            ratio_cv_limit=0.02,
            precision_limit=0.02,
            order_check="guard",
        )
        plan["repeat_sequence"] = [
            slot(r["id"], i) for i in range(5, 10) for r in requests
        ]
    validate(plan)
    verify_bindings(plan)
    return plan


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build", required=True)
    p.add_argument("--cases", required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--device", type=int, default=0)
    p.add_argument("--device-lock", required=True)
    p.add_argument("--exporter", required=True)
    p.add_argument(
        "--mode",
        choices=["lean", "confirm", "calibration"],
        default="lean",
        help="confirm is a compatibility alias for lean; calibration adds AA/BB controls",
    )
    p.add_argument("--hap-reference")
    p.add_argument(
        "--case-windows",
        help="JSON case ID -> window/symptom, reason, evidence bindings",
    )
    a = p.parse_args()
    result = make_plan(
        a.build,
        a.cases,
        a.device,
        a.device_lock,
        a.exporter,
        a.mode,
        a.hap_reference,
        read_case_windows(a.case_windows),
    )
    with Path(a.output).open("x") as f:
        json.dump(result, f, indent=2, allow_nan=False)

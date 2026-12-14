# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------
import json
from pathlib import Path
from typing import Any

import pytest

try:
    from jsonschema import (
        Draft202012Validator,
        ValidationError as JsonSchemaValidationError,
    )
except (
    ImportError
):  # pragma: no cover - optional cross-check when jsonschema is unavailable
    Draft202012Validator = None
    JsonSchemaValidationError = None

SCHEMA_PATH = Path(__file__).parents[1] / "schemas" / "runtime-result.schema.json"
SCHEMA = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
JSONSCHEMA_VALIDATOR = (
    Draft202012Validator(SCHEMA) if Draft202012Validator is not None else None
)


class SchemaValidationError(ValueError):
    """Raised when a runtime-result payload violates runtime-result.schema.json."""


def _is_non_bool_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _validate_runtime_result_stdlib(item: Any, schema: dict[str, Any] = SCHEMA) -> None:
    if not isinstance(item, dict):
        raise SchemaValidationError("payload must be an object")

    required_keys = set(schema["required"])
    props = schema["properties"]
    keys = set(item.keys())
    missing = required_keys - keys
    if missing:
        raise SchemaValidationError(f"missing required keys: {sorted(missing)}")
    if schema.get("additionalProperties") is False:
        extra = keys - set(props.keys())
        if extra:
            raise SchemaValidationError(f"unexpected keys: {sorted(extra)}")

    if item["schema_version"] != props["schema_version"]["const"]:
        raise SchemaValidationError("invalid schema_version")

    if item["status"] not in props["status"]["enum"]:
        raise SchemaValidationError("invalid status")

    for field in ("first_failure", "minimal_change"):
        val = item[field]
        if not (val is None or isinstance(val, (str, dict))):
            raise SchemaValidationError(f"{field} must be string, object, or null")

    hyp = item["hypothesis_id"]
    if not (hyp is None or (isinstance(hyp, str) and len(hyp) >= 1)):
        raise SchemaValidationError("hypothesis_id must be non-empty string or null")

    ver = item["verification"]
    ver_schema = props["verification"]
    if not isinstance(ver, dict):
        raise SchemaValidationError("verification must be an object")
    ver_required = set(ver_schema["required"])
    ver_props = ver_schema["properties"]
    if set(ver.keys()) != ver_required:
        raise SchemaValidationError("verification keys mismatch")
    for gate in ("verifier_integrity", "build", "npu"):
        if ver[gate] not in ver_props[gate]["enum"]:
            raise SchemaValidationError(f"invalid verification.{gate}")
    runs = ver["stable_runs"]
    if not _is_non_bool_int(runs) or runs < ver_props["stable_runs"]["minimum"]:
        raise SchemaValidationError("invalid verification.stable_runs")

    allowed_routes = set(props["next_route"]["oneOf"][0]["enum"])
    route = item["next_route"]
    if not (route is None or (isinstance(route, str) and route in allowed_routes)):
        raise SchemaValidationError(f"invalid next_route: {route!r}")

    refs = item["evidence_refs"]
    if not isinstance(refs, list) or any(
        not isinstance(ref, str) or len(ref) < 1 for ref in refs
    ):
        raise SchemaValidationError("evidence_refs must be a list of non-empty strings")

    if item["status"] == "PASS":
        pass_rule = schema["allOf"][0]["then"]["properties"]
        if not (
            isinstance(hyp, str) and len(hyp) >= pass_rule["hypothesis_id"]["minLength"]
        ):
            raise SchemaValidationError("PASS requires non-empty hypothesis_id")
        pass_ver = pass_rule["verification"]["properties"]
        for gate in ("verifier_integrity", "build", "npu"):
            if ver[gate] != pass_ver[gate]["const"]:
                raise SchemaValidationError(
                    f"PASS requires verification.{gate} == PASS"
                )
        if runs < pass_ver["stable_runs"]["minimum"]:
            raise SchemaValidationError("PASS requires stable_runs >= 3")
        if len(refs) < pass_rule["evidence_refs"]["minItems"]:
            raise SchemaValidationError("PASS requires at least one evidence_ref")
        if route is not None:
            raise SchemaValidationError("PASS requires next_route == null")


def validate_result(item: dict[str, Any]) -> None:
    _validate_runtime_result_stdlib(item, SCHEMA)
    if JSONSCHEMA_VALIDATOR is not None:
        JSONSCHEMA_VALIDATOR.validate(item)


def assert_invalid(item: dict[str, Any]) -> None:
    with pytest.raises(SchemaValidationError):
        _validate_runtime_result_stdlib(item, SCHEMA)
    if JSONSCHEMA_VALIDATOR is not None and JsonSchemaValidationError is not None:
        with pytest.raises(JsonSchemaValidationError):
            JSONSCHEMA_VALIDATOR.validate(item)


def result():
    return {
        "schema_version": "runtime-result/2.0",
        "status": "PASS",
        "first_failure": "runtime call failed",
        "hypothesis_id": "h1",
        "minimal_change": "fix output pointer",
        "verification": {
            "verifier_integrity": "PASS",
            "build": "PASS",
            "npu": "PASS",
            "stable_runs": 3,
        },
        "next_route": None,
        "evidence_refs": ["judge/receipt.json"],
    }


def test_pass_requires_all_independent_gates_and_three_runs():
    validate_result(result())
    for key in ("verifier_integrity", "build", "npu"):
        for value in ("FAIL", "UNVERIFIED", True, {}, None, "success"):
            item = result()
            item["verification"][key] = value
            assert_invalid(item)
    for runs in (0, 1, 2, -1, "3", True):
        item = result()
        item["verification"]["stable_runs"] = runs
        assert_invalid(item)


def test_schema_version_and_unverified_result():
    item = result()
    item["schema_version"] = "anything"
    assert_invalid(item)
    item = result()
    item["status"] = "UNVERIFIED"
    item["verification"]["npu"] = "UNVERIFIED"
    item["verification"]["stable_runs"] = 0
    validate_result(item)


def test_runtime_result_schema_declares_public_contract():
    schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
    assert schema["required"] == [
        "schema_version",
        "status",
        "first_failure",
        "hypothesis_id",
        "minimal_change",
        "verification",
        "next_route",
        "evidence_refs",
    ]
    assert schema["properties"]["status"]["enum"] == [
        "PASS",
        "FAIL",
        "UNVERIFIED",
        "UNRESOLVED",
    ]
    assert schema["properties"]["verification"]["required"] == [
        "verifier_integrity",
        "build",
        "npu",
        "stable_runs",
    ]
    assert schema["properties"]["next_route"]["oneOf"][0]["enum"] == [
        "compile",
        "runtime",
        "aicore",
        "tiling",
        "multi_card",
        "precision",
    ]


def test_hypothesis_id_nullable_only_for_non_pass():
    for status in ("UNRESOLVED", "UNVERIFIED", "FAIL"):
        item = result()
        item["status"] = status
        item["hypothesis_id"] = None
        item["verification"]["npu"] = "UNVERIFIED"
        item["verification"]["stable_runs"] = 0
        validate_result(item)

    for bad_hyp in (None, ""):
        item = result()
        item["hypothesis_id"] = bad_hyp
        assert_invalid(item)


def test_next_route_enforces_standard_lowercase_domains():
    for domain in (
        "compile",
        "runtime",
        "aicore",
        "tiling",
        "multi_card",
        "precision",
        None,
    ):
        item = result()
        item["status"] = "UNRESOLVED"
        item["hypothesis_id"] = None
        item["next_route"] = domain
        item["verification"]["npu"] = "UNVERIFIED"
        item["verification"]["stable_runs"] = 0
        validate_result(item)

    for invalid_route in (
        "AI Core",
        "Precision",
        "Tiling",
        "TILING",
        "Compile/Tiling",
        "agent-precision",
        "tool-aicore-debug",
        "insufficient_evidence",
        "",
    ):
        item = result()
        item["status"] = "UNRESOLVED"
        item["next_route"] = invalid_route
        assert_invalid(item)

    item = result()
    item["next_route"] = "precision"
    assert_invalid(item)

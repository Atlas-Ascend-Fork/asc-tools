# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Controller-owned task memory: short views, immutable stage deltas, indexed evidence."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
from contextvars import ContextVar
import csv
import fcntl
import hashlib
import json
import math
from pathlib import Path
import re
import tempfile

PHASES = ("D", "P", "O", "review")
KINDS = ("fact", "hypothesis", "plan", "rule")
STATUSES = ("active", "supported", "refuted", "unknown", "superseded")
VIEW_CHARS = 12000
_index_session = ContextVar("memory_evidence_index", default=None)


def read(path):
    return json.loads(Path(path).read_text())


def save(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    # Unique sibling + rename also makes independent evidence writers safe.
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as stream:
        temp = Path(stream.name)
        try:
            stream.write(
                json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n"
            )
            stream.flush()
        except BaseException:
            temp.unlink(missing_ok=True)
            raise
    try:
        temp.replace(path)
    finally:
        temp.unlink(missing_ok=True)


def save_once(path, value):
    """Immutable projections are checked on replay, never rewritten as a heartbeat."""
    path = Path(path)
    if path.exists():
        if read(path) != value:
            raise ValueError("recorded memory artifact changed: " + str(path))
    else:
        save(path, value)


@contextmanager
def evidence_session(root):
    """One index read, batched durable writes; no process-spanning cache."""
    path = Path(root).resolve() / "memory/evidence-index.json"
    current = _index_session.get()
    if current is not None and current["path"] == path:
        yield current["index"]
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.with_suffix(".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        session = {
            "path": path,
            "index": read(path) if path.exists() else {},
            "dirty": False,
        }
        token = _index_session.set(session)
        try:
            yield session["index"]
        finally:
            # Entries are immutable and valid even when the caller fails later.
            try:
                if session["dirty"]:
                    save(path, session["index"])
            finally:
                _index_session.reset(token)


def evidence_index(root):
    session = _index_session.get()
    if (
        session is not None
        and session["path"] == Path(root).resolve() / "memory/evidence-index.json"
    ):
        return session["index"]
    path = Path(root) / "memory/evidence-index.json"
    return read(path) if path.exists() else {}


def flush_evidence():
    """Publish new IDs before another durable record can reference them."""
    session = _index_session.get()
    if session is not None and session["dirty"]:
        save(session["path"], session["index"])
        session["dirty"] = False


def ref(path):
    path = Path(path).resolve()
    return {"path": str(path), "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}


def checked(binding):
    if ref(binding["path"]) != binding:
        raise ValueError("memory artifact changed: " + binding["path"])
    return Path(binding["path"])


def delta_schema():
    props = {
        "id": {"type": "string", "pattern": "^[A-Za-z][A-Za-z0-9_.-]{0,63}$"},
        "kind": {"type": "string", "enum": list(KINDS)},
        "status": {"type": "string", "enum": list(STATUSES)},
        "text": {"type": "string", "minLength": 1, "maxLength": 600},
        "scope": {"type": "string", "minLength": 1, "maxLength": 200},
        "evidence": {"type": "array", "maxItems": 8, "items": {"type": "string"}},
    }
    return {
        "type": "array",
        "maxItems": 8,
        "items": {
            "type": "object",
            "properties": props,
            "required": list(props),
            "additionalProperties": False,
        },
    }


DECISION_CHARS = {"D": 8000, "P": 12000, "O": 9000, "review": 4000}


def response_schema(phase, purpose=None, legacy=False):
    """One bounded contract for prompts, admission and the saved projection."""

    def text(limit=600):
        return {"type": "string", "maxLength": limit}

    def array(item=None, count=8):
        return {"type": "array", "maxItems": count, "items": item or text(300)}

    def obj(props, required=()):
        return {
            "type": "object",
            "properties": props,
            "required": list(required),
            "additionalProperties": False,
        }

    evidence = array(text(128), 12)
    props = {
        "summary": text(1200),
        "memory_delta": delta_schema(),
        "evidence": evidence,
    }
    if legacy:
        fields = {
            "D": ("decision", "hypothesis_id"),
            "P": (
                "decision",
                "hypothesis_id",
                "predictions",
                "refutation_conditions",
                "target_execution_markdown",
                "actions_markdown",
            ),
            "O": ("changed_files", "implementation_map_markdown"),
            "review": (),
        }
        props.update(
            {
                key: array()
                if key in ("predictions", "refutation_conditions", "changed_files")
                else text(2400)
                for key in fields[phase]
            }
        )
        return obj(props, ("summary", "memory_delta"))
    props.update(request_id=text(96), source_sha256=text(64))
    if phase == "D":
        fact = obj(
            {
                "kind": {"enum": ["fact", "hypothesis"]},
                "text": text(400),
                "evidence": evidence,
            },
            ("kind", "text", "evidence"),
        )
        opportunity = obj(
            {
                "id": text(80),
                "priority": {"enum": ["high", "medium", "low"]},
                "object": text(240),
                "summary": text(300),
                "facts": array(fact, 3),
                "unknowns": array(count=3),
                "counterevidence": array(count=3),
            },
            (
                "id",
                "priority",
                "object",
                "summary",
                "facts",
                "unknowns",
                "counterevidence",
            ),
        )
        props.update(
            opportunities=array(opportunity, 6),
            constraints=array(count=8),
            retained_claims=array(text(64), 12),
        )
    elif phase == "P":
        question = obj(
            {
                "id": text(64),
                "candidate_id": text(64),
                "current_choice": text(400),
                "missing_knowledge": text(400),
                "decision_impact": text(400),
                "trigger": {
                    "enum": [
                        "knowledge_gap",
                        "applicability_conflict",
                        "counterevidence",
                    ]
                },
                "evidence": evidence,
            },
            (
                "id",
                "candidate_id",
                "current_choice",
                "missing_knowledge",
                "decision_impact",
                "trigger",
            ),
        )
        resolution = obj(
            {
                "question_id": text(64),
                "disposition": {"enum": ["adopt", "exclude", "resolve"]},
                "rationale": text(400),
                "evidence": evidence,
            },
            ("question_id", "disposition", "rationale"),
        )
        props.update(
            decision={"enum": ["consult", "final", "stop"]},
            candidates=array(text(64), 4),
            selected_candidate=text(64),
            comparison=text(1200),
            target_execution=text(2200),
            actions=text(2800),
            constraints=array(count=12),
            constraint_refs=array(text(64), 8),
            predictions=array(count=6),
            refutation_conditions=array(count=6),
            blocking_unknowns=array(count=4),
            questions=array(question, 2),
            resolutions=array(resolution, 8),
            reason=text(800),
            targets=array(text(64), 256),
            guards=array(text(64), 256),
            measurement_windows={
                "type": "object",
                "maxProperties": 256,
                "additionalProperties": obj(
                    {
                        "window": {"enum": ["2+5", "25+25", "50+25", "50+50"]},
                        "symptom": {
                            "enum": [
                                "instruction_cache_rotation",
                                "insufficient_settle",
                                "insufficient_formal",
                            ]
                        },
                        "reason": text(300),
                        "evidence": evidence,
                    }
                ),
            },
        )
        prediction = obj(
            {
                "id": text(64),
                "case_ids": array(text(64), 256),
                "expected": {
                    "enum": ["improved", "nonregressed", "inconclusive", "regressed"]
                },
                "min_ratio": {"type": "number"},
                "max_ratio": {"type": "number"},
            },
            ("id", "case_ids", "expected"),
        )
        props.update(
            prediction_checks=array(prediction, 8),
            interpretation_questions=array(count=4),
        )
        execution_check = obj(
            {
                "id": text(64),
                "source_claims": array(text(64), 4),
                "case_ids": array(text(64), 256),
                "premise_status": {
                    "enum": ["observed", "hypothesis", "unknown", "refuted"]
                },
                "premise": text(300),
                "action": text(400),
                "new_cost": text(300),
                "refute": text(300),
                "evidence": evidence,
            },
            (
                "id",
                "source_claims",
                "case_ids",
                "premise_status",
                "premise",
                "action",
                "new_cost",
                "refute",
                "evidence",
            ),
        )
        props.update(execution_checks=array(execution_check, 3))
    elif phase == "O" and purpose == "feasibility":
        answer = obj(
            {
                "question_id": text(64),
                "status": {
                    "enum": ["feasible", "conditional", "unsupported", "unknown"]
                },
                "basis": text(700),
                "implementation_route": text(1200),
                "resource_cost": text(500),
                "conditions": array(count=8),
                "evidence": evidence,
                "next_check": text(400),
                "performance_status": {"enum": ["not_measured", "measured"]},
            },
            (
                "question_id",
                "status",
                "basis",
                "implementation_route",
                "conditions",
                "evidence",
            ),
        )
        props.update(answers=array(answer, 2))
    elif phase == "O":
        props.update(
            status={"enum": ["build", "implemented", "failed", "replan"]},
            implementation_map=text(2800),
            changed_files=array(text(240), 64),
            reason=text(800),
            plan_deviations=array(count=6),
            implementation_constraints=array(count=8),
            unresolved_questions=array(count=4),
        )
        realization = obj(
            {
                "id": text(64),
                "status": {"enum": ["implemented", "partial", "not_implemented"]},
                "actual_status": {"enum": ["observed", "unknown", "refuted"]},
                "code_sites": array(text(240), 4),
                "evidence": evidence,
                "remaining_check": text(300),
            },
            (
                "id",
                "status",
                "actual_status",
                "code_sites",
                "evidence",
                "remaining_check",
            ),
        )
        props.update(realization_checks=array(realization, 3))
    return obj(props, ("request_id", "source_sha256", "summary", "memory_delta"))


def validate_shape(value, schema, location="response"):
    if "enum" in schema and value not in schema["enum"]:
        raise ValueError(location + ": invalid choice")
    kind = schema.get("type")
    if kind == "object":
        if not isinstance(value, dict) or set(schema.get("required", [])) - set(value):
            raise ValueError(location + ": missing fields")
        if len(value) > schema.get("maxProperties", 1000):
            raise ValueError(location + ": too many fields")
        for key, item in value.items():
            child = schema.get("properties", {}).get(
                key, schema.get("additionalProperties", False)
            )
            if child is False:
                raise ValueError(
                    location
                    + ": unexpected field "
                    + key
                    + "; return the decision, not a full report"
                )
            validate_shape(item, child, location + "." + key)
    elif kind == "array":
        if not isinstance(value, list) or len(value) > schema["maxItems"]:
            raise ValueError(location + ": too many items or invalid array")
        for item in value:
            validate_shape(item, schema["items"], location)
    elif kind == "string":
        if not isinstance(value, str) or not schema.get("minLength", 0) <= len(
            value
        ) <= schema.get("maxLength", 10000):
            raise ValueError(location + ": text exceeds field budget or invalid string")
    elif kind == "number":
        if type(value) not in (int, float) or not math.isfinite(value) or value <= 0:
            raise ValueError(location + ": positive finite number required")


def decision_projection(phase, response):
    purpose = "feasibility" if "answers" in response else None
    schema = response_schema(phase, purpose, legacy="request_id" not in response)
    validate_shape(response, schema)
    projection = {
        key: response[key]
        for key in schema["properties"]
        if key != "memory_delta" and key in response and response[key] not in ("", None)
    }
    size = len(json.dumps(projection, ensure_ascii=False, indent=2)) + 1
    if size > DECISION_CHARS[phase]:
        raise ValueError(
            f"{phase} decision exceeds {DECISION_CHARS[phase]} characters; select decision-relevant facts"
        )
    # The delta is bounded separately; no report field can bypass either budget.
    if (
        len(json.dumps(response, ensure_ascii=False, indent=2))
        > DECISION_CHARS[phase] + 12000
    ):
        raise ValueError("complete response exceeds decision plus delta budget")
    return projection


def relevant_records(rd, phase, purpose=None):
    records = stage_records(rd)
    if phase == "D":
        return []
    if purpose == "feasibility":
        return records[-1:]
    if phase == "O":
        return [x for x in records if x["phase"] == "P"][-1:]
    if phase == "review":
        return [x for x in records if x["phase"] in ("P", "O")][-2:]
    return records[-2:] if records and records[-1]["phase"] == "O" else records[-1:]


def initialize(root, initial_path=None, task_path=None):
    root = Path(root)
    marker = root / "memory/format.json"
    expected = {"version": 1, "representation": "state_delta_evidence_index"}
    if marker.exists():
        if read(marker) != expected:
            raise ValueError("unsupported runtime memory format")
    else:
        save(marker, expected)
    index = evidence_index(root)
    if "initial" not in index:
        register(root, "initial", initial_path or root / "initial-model.md", "raw")
    else:
        checked(index["initial"]["file"])
    register(
        root,
        "task",
        task_path
        or root
        / ("agent-task.json" if (root / "agent-task.json").exists() else "task.json"),
        "raw",
    )


def register(root, key, path, kind="raw"):
    with evidence_session(root) as index:
        entry = {"file": ref(path), "kind": kind}
        if key in index and index[key] != entry:
            raise ValueError("evidence ID already bound to different content: " + key)
        if key not in index:
            index[key] = entry
            _index_session.get()["dirty"] = True
    return key


def register_observations(root, prefix, folder):
    # Index small tool summaries, never traverse raw profiles or correctness tensors.
    for name, paths in {
        "correctness": ("correctness/results.json", "correctness/correctness.json"),
        "profile": ("profile/report.json", "profile-unavailable.json"),
        "build": ("build/build-manifest.json",),
    }.items():
        for rel in paths:
            path = Path(folder) / rel
            if path.exists():
                register(root, prefix + "." + name, path)
                break


def validate_delta(root, updates):
    if not isinstance(updates, list) or len(updates) > 8:
        raise ValueError("memory_delta must contain at most eight changed claims")
    index = evidence_index(root)
    seen = set()
    for item in updates:
        if not isinstance(item, dict) or set(item) != set(
            delta_schema()["items"]["required"]
        ):
            raise ValueError("invalid memory_delta fields")
        key = item["id"]
        if (
            not isinstance(key, str)
            or not re.fullmatch(r"[A-Za-z][A-Za-z0-9_.-]{0,63}", key)
            or key in seen
        ):
            raise ValueError("invalid or duplicate claim ID")
        seen.add(key)
        if item["kind"] not in KINDS or item["status"] not in STATUSES:
            raise ValueError("invalid claim kind or status")
        for field, limit in (("text", 600), ("scope", 200)):
            if (
                not isinstance(item[field], str)
                or not item[field].strip()
                or len(item[field]) > limit
            ):
                raise ValueError("memory claim exceeds " + field + " budget")
        evidence = item["evidence"]
        if (
            not isinstance(evidence, list)
            or len(evidence) > 8
            or any(not isinstance(e, str) or e not in index for e in evidence)
        ):
            raise ValueError("memory references unregistered evidence")
        for key in evidence:
            checked(index[key]["file"])
        if item["status"] in ("supported", "refuted") and not any(
            index[e]["kind"] == "raw" for e in evidence
        ):
            raise ValueError("supported/refuted claim requires tool or source evidence")


def load_stage(rd, phase, parent_hash, candidate_hash=None, stage_id=None):
    receipt = Path(rd) / (stage_id or phase) / "memory-receipt.json"
    if not receipt.exists():
        return None
    value = read(receipt)
    if value["parent_source_sha256"] != parent_hash:
        raise ValueError("stage parent source changed")
    if phase in ("O", "review") and candidate_hash != value["candidate_source_sha256"]:
        raise ValueError("implemented candidate changed before stage reuse")
    return read(checked(value["response"]))


def stage_records(rd):
    """Ordered requests, including repeated P/O; accept fixed-phase old fixtures."""
    rd = Path(rd)
    index = rd / "memory-stage-index.json"
    if index.exists():
        records = read(index)
        for item in records:
            checked(item["receipt"])
        return records
    return [
        {
            "stage": phase,
            "phase": phase,
            "receipt": ref(rd / phase / "memory-receipt.json"),
        }
        for phase in PHASES
        if (rd / phase / "memory-receipt.json").exists()
    ]


def commit_stage(
    root, rd, phase, response, parent_hash, candidate_hash=None, stage_id=None
):
    if phase not in PHASES:
        raise ValueError("unknown memory stage")
    if any(
        response.get(k)
        for k in ("model_markdown", "learning_markdown", "local_hotfix_markdown")
    ):
        raise ValueError(
            "return memory_delta, not a rewritten model or learning document"
        )
    if not isinstance(response.get("summary"), str) or len(response["summary"]) > 1200:
        raise ValueError("summary must be a string of at most 1200 characters")
    validate_delta(root, response.get("memory_delta"))
    projection = decision_projection(phase, response)
    stage_id = stage_id or phase
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,95}", stage_id):
        raise ValueError("invalid memory stage ID")
    path = Path(rd) / stage_id / "response.json"
    if path.exists() and read(path) != response:
        raise ValueError("stage response already exists with different content")
    if not path.exists():
        save(path, response)
    receipt = {
        "response": ref(path),
        "parent_source_sha256": parent_hash,
        "candidate_source_sha256": candidate_hash if phase in ("O", "review") else None,
    }
    receipt_path = path.with_name("memory-receipt.json")
    if receipt_path.exists() and read(receipt_path) != receipt:
        raise ValueError("stage memory receipt changed")
    save_once(receipt_path, receipt)
    register(root, Path(rd).name + "." + stage_id, path, "judgment")
    # This projection lets the next stage read the decision without another copy of memory.
    save_once(path.with_name("decision.json"), projection)
    index_path = Path(rd) / "memory-stage-index.json"
    records = read(index_path) if index_path.exists() else []
    entry = {"stage": stage_id, "phase": phase, "receipt": ref(receipt_path)}
    existing = [x for x in records if x["stage"] == stage_id]
    if existing and existing != [entry]:
        raise ValueError("memory request identity changed")
    if not existing:
        save(index_path, records + [entry])


def claims(root, rounds, mode="full", current=None):
    root = Path(root)
    result = {}
    selected = list(rounds) if mode == "full" else []
    if current and current not in selected:
        selected.append(current)
    for rid in selected:
        for record in stage_records(root / "rounds" / rid):
            phase = record["phase"]
            value = read(checked(record["receipt"]))
            response = read(checked(value["response"]))
            for item in response["memory_delta"]:
                key = item["id"]
                if key in result and result[key]["kind"] != item["kind"]:
                    raise ValueError("claim ID changed kind: " + key)
                # Source provenance describes the judgment's subject, not the current best.
                result.pop(key, None)
                result[key] = {
                    **item,
                    "round": rid,
                    "phase": phase,
                    "source_sha256": value["candidate_source_sha256"]
                    or value["parent_source_sha256"],
                    "stage_id": record["stage"],
                    "response": value["response"],
                }
    return result


def feedback(root, rd, outcome, candidate_hash, assessment=None):
    root, rd = Path(root), Path(rd)
    register_observations(root, rd.name + ".candidate", rd / "evidence")
    for name in ("contract", "source-freeze"):
        if (rd / (name + ".json")).exists():
            register(
                root,
                rd.name + "." + name,
                rd / (name + ".json"),
                "judgment" if name == "contract" else "raw",
            )
    cases = []
    results_path = outcome.get("performance_results")
    if results_path:
        checked(
            {
                "path": str(Path(results_path).resolve()),
                "sha256": outcome["performance_results_sha256"],
            }
        )
        register(root, rd.name + ".performance", results_path)
        for row in read(results_path).values():
            cases.append(
                {
                    k: row.get(k)
                    for k in (
                        "case_id",
                        "status",
                        "quality_status",
                        "speedup_ratio",
                        "quality_warnings",
                        "quality_failures",
                    )
                }
            )
    value = {
        "round": rd.name,
        "status": outcome["status"],
        "accepted": outcome["accepted"],
        "candidate_source_sha256": candidate_hash,
        "comparison_source": read(rd / "start.json")["incumbent_source"],
        "error": outcome.get("error"),
        "regressions": outcome.get("regressions", []),
        "invalid": outcome.get("invalid", []),
        "unknown_guards": outcome.get("unknown_guards", []),
        "cases": cases,
    }
    if assessment is not None:
        for i, binding in enumerate(assessment["evidence"]):
            register(root, rd.name + ".evaluation." + str(i), checked(binding))
        if assessment.get("correctness"):
            register(
                root,
                rd.name + ".evaluation.correctness",
                checked(assessment["correctness"]),
            )
        for i, signal in enumerate(assessment["review_signals"]):
            for j, binding in enumerate(signal["evidence"]):
                register(root, rd.name + f".signal.{i}.{j}", checked(binding))
        assessment_path = rd / "tool-assessment.json"
        save_once(assessment_path, assessment)
        value["assessment_id"] = register(
            root, rd.name + ".tool-assessment", assessment_path
        )
        value["prediction_results"] = assessment["prediction_results"]
        value["review_reasons"] = assessment["review_reasons"]
        value["review_status"] = (
            "required" if assessment["review_reasons"] else "not_needed"
        )
        value["failed_builds"] = assessment.get("failed_builds", [])
    path = rd / "feedback.json"
    if path.exists() and read(path) != value:
        raise ValueError("recorded feedback changed")
    save_once(path, value)
    register(root, rd.name + ".feedback", path)
    return path


def prepare(root, rd, phase, task, state, view_dir=None, purpose=None):
    root, rd = Path(root), Path(rd)
    completed = state["completed_rounds"]
    ledger = claims(root, completed, task["memory_mode"], rd.name)
    index = evidence_index(root)
    visible_index = {
        key: value
        for key, value in index.items()
        if task["memory_mode"] == "full"
        or value["kind"] == "raw"
        or key.startswith(rd.name + ".")
    }
    # Validate the evidence actually carried into this handoff, once per ID.
    # Merely having indexed a path in an earlier operation is never a cache hit.
    for key in {key for claim in ledger.values() for key in claim["evidence"]}:
        checked(index[key]["file"])
    # The index is a retrieval address. Its full contents are not put in the prompt.
    directory = rd / (view_dir or phase)
    index_path = directory / "evidence-index.json"
    save(index_path, visible_index)
    save(directory / "claims.json", ledger)
    start = read(rd / "start.json")
    latest = (root / "rounds" / completed[-1] / "feedback.json") if completed else None
    if phase == "review":
        latest = rd / "feedback.json"
    lines = [
        "# 当前状态摘要",
        f"阶段：{rd.name}/{phase}；记忆模式：{task['memory_mode']}。",
        f"当前最佳已验证源码：{state['best_source']}；SHA256：{state['best_source_sha256']}",
        f"本轮实际父源码：{start['incumbent_source']}",
        f"父源码 SHA256：{start['incumbent_sha256']}",
        f"任务规范：{index['task']['file']['path']}；初始模型：{index['initial']['file']['path']}",
        "拟议或失败候选的判断不等于当前最佳代码事实。",
        "",
        "## 最新反馈",
        str(latest) if latest else "暂无候选反馈；基线证据见索引。",
        "",
        "## 仍有效判断与反证",
    ]
    if latest and latest.exists():
        observed = read(latest)
        if observed.get("assessment_id"):
            lines += [
                f"工具事实与预测核对：{observed['assessment_id']}；验收={observed['status']}，采纳={observed['accepted']}。",
                "局部复盘触发项："
                + json.dumps(observed["review_reasons"], ensure_ascii=False),
                "结构化预测观测："
                + ", ".join(
                    x["id"] + "=" + x["status"] for x in observed["prediction_results"]
                ),
                "保留构建失败证据：" + ", ".join(observed.get("failed_builds", [])),
                "这些是指定源码/用例的观测；不会自动升级机制假设或删除反证。",
            ]
    entries = list(reversed(list(ledger.values())))
    active = [x for x in entries if x["status"] not in ("refuted", "superseded")]
    rejected = [x for x in entries if x["status"] == "refuted"]
    # Alternate so long active claims cannot consume the refutation budget.
    buckets = (active[:12], rejected[:8])
    chosen = [bucket[i] for i in range(12) for bucket in buckets if i < len(bucket)]
    records = relevant_records(rd, phase, purpose)
    delta_refs = [
        {
            "stage": item["stage"],
            "file": read(checked(item["receipt"]))["response"],
            "json_pointer": "/memory_delta",
        }
        for item in records
    ]
    tail = [
        "",
        "## 本轮增量",
        *[f"- {v['stage']}：{v['file']['path']}#/memory_delta" for v in delta_refs],
        "",
        "## 证据索引与按需展开",
        f"证据索引：{index_path}",
        f"完整命题索引：{directory / 'claims.json'}",
        "需要比较方案、复查反证或解释未知项时按 ID 展开；不默认重读历轮全文。",
        "输出本阶段新增或修订的 memory_delta；未变化的命题不重复输出。",
        "完整构建由控制器在 O 内执行；失败回到同一 O。测量、采纳、状态与表格由控制器执行。",
    ]
    emitted = []
    for item in chosen:
        subject = (
            "当前最佳源码"
            if item["source_sha256"] == state["best_source_sha256"]
            else "其他候选/父源码"
        )
        line = (
            f"- {item['id']} [{item['kind']}/{item['status']}] {item['text']} "
            f"范围：{item['scope']}；来源：{item['round']}/{item['phase']}，{subject} {item['source_sha256'][:12]}；"
            f"证据：{','.join(item['evidence']) or '待验证'}"
        )
        if len("\n".join(lines + [line] + tail)) > VIEW_CHARS - 200:
            continue
        lines.append(line)
        emitted.append(item["id"])
    omitted = len(ledger) - len(emitted)
    lines += tail + [f"未展开 {omitted} 条（含已替代记录）；原文保留在索引中。"]
    model = directory / "handoff.md"
    model.write_text("\n".join(lines) + "\n")
    if len(model.read_text()) > VIEW_CHARS:
        raise ValueError("memory handoff exceeds character budget")
    save(
        directory / "handoff.json",
        {
            "version": 1,
            "current_state": ref(model),
            "round_delta": delta_refs,
            "evidence_index": str(index_path),
            "claims_index": str(directory / "claims.json"),
            "included_claims": emitted,
            "omitted_claims": omitted,
        },
    )
    context = [Path(start["incumbent_source"]), Path(index["task"]["file"]["path"])]
    if task.get("prepared"):
        context.append(Path(task["prepared"]) / "prepared.json")
    if latest:
        context.append(latest)
    for item in records:
        decision = rd / item["stage"] / "decision.json"
        if decision.exists():
            context.append(decision)
    return model, context


def finish(root, rd, task, state):
    root, rd = Path(root), Path(rd)
    ledger = claims(root, state["completed_rounds"], task["memory_mode"], rd.name)
    save(root / "memory/claims.json", ledger)
    reviews = [x for x in stage_records(rd) if x["phase"] == "review"]
    if reviews:
        response = read(checked(read(checked(reviews[-1]["receipt"]))["response"]))
        lines = ["# 本轮理解增量", response["summary"]]
        lines += [
            f"- {x['id']} [{x['status']}] {x['text']}；范围：{x['scope']}；证据：{','.join(x['evidence'])}"
            for x in response["memory_delta"]
        ]
    else:
        feedback_value = read(rd / "feedback.json")
        if feedback_value.get("review_status") == "not_needed":
            lines = [
                "# 本轮理解增量",
                "控制器登记构建、正确性、性能与结构化预测观测；无判断冲突，不调用 P 复盘。",
                "机制假设保持原状态；证据见 " + feedback_value["assessment_id"] + "。",
            ]
        else:
            lines = [
                "# 本轮理解增量",
                "review 未完成；不能宣称已完成证据修正。见 review-error.json。",
            ]
    (rd / "learning.md").write_text("\n".join(lines) + "\n")
    # A view is generated from records; no agent must rewrite it to save memory.
    model, _ = prepare(root, rd, "review", task, state, view_dir="memory-after")
    text = model.read_text()
    (rd / "model-after.md").write_text(text)
    (root / "task-model.md").write_text(text)


def tables(root, task, state):
    root = Path(root)
    summaries, cases = [], []
    ids = task["target_case_ids"] + task["guard_case_ids"]
    for rid in state["completed_rounds"]:
        rd = root / "rounds" / rid
        data = read(rd / "feedback.json")
        by_id = {x["case_id"]: x for x in data["cases"]}
        valid_ratios = []
        for key in ids:
            item = by_id.get(key, {})
            ratio = item.get("speedup_ratio")
            valid = (
                item.get("quality_status") == "passed"
                and not item.get("quality_warnings")
                and not item.get("quality_failures")
                and item.get("status") in ("improved", "regressed", "inconclusive")
                and type(ratio) in (int, float)
                and math.isfinite(ratio)
                and ratio > 0
            )
            if valid:
                valid_ratios.append(ratio)
            cases.append(
                {
                    "round": rid,
                    "case_id": key,
                    "comparison_source": data["comparison_source"],
                    "candidate_source_sha256": data["candidate_source_sha256"],
                    "timing_status": item.get("status", "not_measured"),
                    "speedup_vs_parent": ratio if valid else None,
                    "evidence_id": rid + ".feedback",
                }
            )
        complete = bool(ids) and len(valid_ratios) == len(ids)
        summaries.append(
            {
                "round": rid,
                "status": data["status"],
                "accepted": data["accepted"],
                "comparison_source": data["comparison_source"],
                "valid_cases": len(valid_ratios),
                "declared_cases": len(ids),
                "GM_speedup_vs_parent": math.exp(
                    sum(map(math.log, valid_ratios)) / len(ids)
                )
                if complete
                else None,
                "worst_speedup_vs_parent": min(valid_ratios) if complete else None,
                "review_status": (
                    "complete"
                    if any(x["phase"] == "review" for x in stage_records(rd))
                    else "not_needed"
                    if data.get("review_status") == "not_needed"
                    else "incomplete"
                ),
                "evidence_id": rid + ".feedback",
            }
        )
    for name, rows in (("round_summary", summaries), ("round_case_metrics", cases)):
        save(root / (name + ".json"), rows)
        if rows:
            target = root / (name + ".csv")
            temp = target.with_suffix(".csv.tmp")
            with temp.open("w", newline="") as stream:
                writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
                writer.writeheader()
                writer.writerows(rows)
            temp.replace(target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "index",
        type=Path,
        help="claims.json or evidence-index.json from the current handoff",
    )
    query = parser.add_mutually_exclusive_group(required=True)
    query.add_argument("--id", help="retrieve exactly one claim or evidence ID")
    query.add_argument(
        "--search",
        help="find IDs or claim text/scope without reading the whole history",
    )
    parser.add_argument("--limit", type=int, choices=range(1, 21), default=5)
    args = parser.parse_args()
    index = read(args.index)
    if args.id:
        value = index[args.id]
        if "file" in value:
            checked(value["file"])
    else:
        found = [
            (key, entry)
            for key, entry in index.items()
            if args.search.casefold()
            in (
                key + " " + entry.get("text", "") + " " + entry.get("scope", "")
            ).casefold()
        ]
        value = {
            "matches": len(found),
            "items": dict(found[: args.limit]),
            "omitted": max(0, len(found) - args.limit),
        }
        for entry in value["items"].values():
            if "file" in entry:
                checked(entry["file"])
    print(json.dumps(value, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

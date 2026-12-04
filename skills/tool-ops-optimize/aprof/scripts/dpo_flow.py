#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Demand-driven D/P/O handoff for an explicitly authorized audited host controller.

Emits dispatch requests; only the host calls collaboration tools. No polling agent,
implicit retry, performance decision, or claim of tool isolation lives here.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager, ExitStack
import fcntl
import importlib.util
import json
from pathlib import Path
import re
import shutil
import math
import time

from benchmark.contract import (
    ALLOWED_SOURCE,
    checked,
    identity,
    read,
    ref,
    require,
    source_files,
    validate_changes,
)
import execution_contract

SKILL = Path(__file__).resolve().parents[1]
MODE = "audited_full_access_not_strict"
SESSION_MODE = "current_session"
STAGES = {"D": "diagnosis", "P": "parallel-planning", "O": "optimization"}
_spec = importlib.util.spec_from_file_location(
    "dpo_runtime_memory", Path(__file__).with_name("runtime_memory.py")
)
memory = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(memory)
_spec = importlib.util.spec_from_file_location(
    "dpo_candidate_build", Path(__file__).with_name("candidate_build.py")
)
builder = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(builder)
_spec = importlib.util.spec_from_file_location(
    "dpo_diagnostic_input", Path(__file__).with_name("diagnostic_input.py")
)
diagnostic_input = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(diagnostic_input)
_spec = importlib.util.spec_from_file_location(
    "dpo_flow_timing", Path(__file__).with_name("flow_timing.py")
)
timing = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(timing)


def atomic(path, value):
    # A response/state referring to newly normalized evidence IDs may survive a
    # process crash. Commit the batched index first, under the same task lock.
    memory.flush_evidence()
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(
        json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n"
    )
    tmp.replace(path)


def immutable(path, value):
    path = Path(path)
    if path.exists():
        require(read(path) == value, "immutable handoff differs: " + str(path))
    else:
        atomic(path, value)
    return ref(path)


def text_field(value, key):
    require(isinstance(value.get(key), str) and value[key].strip(), "missing " + key)


def strings(value, key, nonempty=True):
    items = value.get(key)
    require(
        isinstance(items, list)
        and (bool(items) or not nonempty)
        and all(isinstance(x, str) and x.strip() for x in items),
        "invalid " + key,
    )
    return items


def refs(items):
    require(isinstance(items, list) and items, "evidence/input references required")
    for item in items:
        require(checked(item).stat().st_size > 0, "empty prerequisite")


def validate_reported_changes(body, changes, message):
    reported = strings(body, "changed_files", nonempty=False)
    require(
        len(reported) == len(set(reported)) and sorted(reported) == sorted(changes),
        message,
    )


@timing.operation("controller.initialize")
def initialize(
    root,
    candidate,
    inputs,
    allowed_paths,
    consultation_budget=2,
    *,
    mode,
    task_root=None,
    round_id="R01",
    memory_mode="full",
    build_config=None,
):
    require(
        mode in (SESSION_MODE, MODE),
        "select current_session or an authorized delegated host",
    )
    require(
        type(consultation_budget) is int and 0 <= consultation_budget <= 4,
        "consultation budget must be fixed at 0..4 before D (default 2)",
    )
    require(
        allowed_paths and all(x in ALLOWED_SOURCE for x in allowed_paths),
        "source permissions",
    )
    require(
        isinstance(inputs, dict)
        and {"task", "model", "baseline_evidence"} <= set(inputs),
        "D requires task, current source-bound model and baseline evidence",
    )
    bound_inputs = {k: ref(v) for k, v in inputs.items()}
    refs(list(bound_inputs.values()))
    candidate = Path(candidate).resolve(strict=True)
    before = source_files(candidate)
    root = Path(root).resolve()
    require(
        not root.exists() and not root.is_relative_to(candidate),
        "fresh flow outside source required",
    )
    require(re.fullmatch(r"R[0-9]{2,6}", round_id) is not None, "invalid round ID")
    task = read(checked(bound_inputs["task"]))
    build = builder.configuration(task, build_config)
    if mode == SESSION_MODE:
        max_rounds = task.get("max_rounds", 3)
        require(
            type(max_rounds) is int and 1 <= max_rounds <= 3,
            "max_rounds must be an integer in 1..3 (default 3)",
        )
        require(1 <= int(round_id[1:]) <= max_rounds, "round exceeds task budget")
        require(build["backend"] == "native", "current_session requires native tools")
    require(memory_mode in ("full", "no_judgment"), "invalid memory mode")
    task_root = Path(task_root).resolve() if task_root else root / "task-memory"
    require(not task_root.is_relative_to(candidate), "memory must be outside candidate")
    root.mkdir(parents=True)
    # Generated task-model.md will advance after review. Bind a per-round copy.
    for name in ("model", "baseline_evidence"):
        snapshot = root / "inputs" / (name + Path(inputs[name]).suffix)
        snapshot.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(checked(bound_inputs[name]), snapshot)
        bound_inputs[name] = ref(snapshot)
    config = {
        "version": 1,
        "mode": mode,
        "strict_cold_start_eligible": False,
        "candidate": str(candidate),
        "before": before,
        "source_sha256": identity(before),
        "inputs": bound_inputs,
        "allowed_paths": allowed_paths,
        "consultation_budget": consultation_budget,
        "build_config": build,
        "memory": {"root": str(task_root), "round": round_id, "mode": memory_mode},
        "instructions": {
            role: ref(SKILL / "dpo" / stage / "STAGE.md")
            for role, stage in STAGES.items()
        },
        "protocol": ref(SKILL / "dpo" / "FLOW.md"),
    }
    binding = immutable(root / "input.json", config)
    atomic(
        root / "state.json",
        {
            "input": binding,
            "phase": "D",
            "purpose": "diagnosis",
            "agents": {},
            "history": [],
            "pending": None,
            "consultations": 0,
        },
    )
    return next_action(root)


@contextmanager
def memory_session(root, state, config):
    """Serialize one task's rounds. Accepted flow history is the replay authority."""
    workspace = Path(config["memory"]["root"])
    directory = workspace / "memory"
    directory.mkdir(parents=True, exist_ok=True)
    with (directory / "flow.lock").open("a") as lock, ExitStack() as stack:
        fcntl.flock(lock, fcntl.LOCK_EX)
        stack.enter_context(memory.evidence_session(workspace))
        yield sync_memory(root, state, config)


@timing.operation("controller.sync_memory")
def sync_memory(root, state, config):
    workspace = Path(config["memory"]["root"])
    directory = workspace / "memory"
    marker = directory / "flow-task.json"
    require(
        marker.exists() or not (workspace / "state.json").exists(),
        "use a fresh flow memory workspace; no implicit legacy migration",
    )
    immutable(
        marker, {"task": config["inputs"]["task"], "mode": config["memory"]["mode"]}
    )
    memory.initialize(
        workspace, checked(config["inputs"]["model"]), checked(config["inputs"]["task"])
    )
    rid = config["memory"]["round"]
    rd = workspace / "rounds" / rid
    rd.mkdir(parents=True, exist_ok=True)
    owner = rd / "flow-input.json"
    immutable(owner, state["input"])
    state_path = directory / "flow-state.json"
    shared = read(state_path) if state_path.exists() else None
    if shared:
        require(
            shared.get("active_flow") in (None, str(root))
            or rid in shared["completed_rounds"],
            "previous round still needs evaluation/review; do not create another DPO agent",
        )
    start_path = rd / "start.json"
    if not start_path.exists():
        require(
            source_files(config["candidate"]) == config["before"],
            "parent snapshot no longer available",
        )
        parent = directory / "parents" / rid
        for name in config["before"]:
            destination = parent / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(Path(config["candidate"]) / name, destination)
        require(source_files(parent) == config["before"], "parent snapshot mismatch")
        immutable(
            start_path,
            {
                "incumbent_source": str(parent),
                "incumbent_sha256": config["source_sha256"],
            },
        )
    start = read(start_path)
    require(
        identity(source_files(start["incumbent_source"]))
        == start["incumbent_sha256"]
        == config["source_sha256"],
        "round parent source changed",
    )
    if shared is None:
        shared = {
            "completed_rounds": [],
            "best_source": start["incumbent_source"],
            "best_source_sha256": start["incumbent_sha256"],
            "active_flow": str(root),
        }
    require(
        identity(source_files(shared["best_source"])) == shared["best_source_sha256"],
        "current best source changed",
    )
    if rid not in shared["completed_rounds"]:
        shared["active_flow"] = str(root)
    if not state_path.exists() or read(state_path) != shared:
        atomic(state_path, shared)
    memory.register(workspace, rid + ".parent", start_path)
    memory.register(
        workspace, rid + ".baseline", checked(config["inputs"]["baseline_evidence"])
    )
    memory.register(
        workspace, rid + ".input-model", checked(config["inputs"]["model"]), "judgment"
    )
    brief = rd / "diagnostic-input.json"
    if not brief.exists():
        diagnostic_input.prepare(
            memory,
            workspace,
            rid,
            checked(config["inputs"]["baseline_evidence"]),
            Path(start["incumbent_source"]),
        )
    knowledge = rd / "knowledge-indexed.json"
    if not knowledge.exists():
        entries = {}
        for directory in ("dpo/optimization/techniques", "mental-model/knowledge"):
            for path in sorted((SKILL / directory).glob("*.md")):
                if path.stem != "INDEX":
                    key = memory.register(
                        workspace, "K." + Path(directory).name + "." + path.stem, path
                    )
                    entries[key] = memory.evidence_index(workspace)[key]
        immutable(knowledge, entries)
    task = read(checked(config["inputs"]["task"]))
    task = {
        **task,
        "memory_mode": config["memory"]["mode"],
        "target_case_ids": task.get("target_case_ids", []),
        "guard_case_ids": task.get("guard_case_ids", []),
    }
    for item in state["history"]:
        request = read(checked(item["request"]))
        phase = "review" if request["purpose"] == "review" else request["role"]
        stage_id = item.get("stage_id", request["request_id"])
        response = read(checked(item["response"]))
        previous = memory.load_stage(
            rd,
            phase,
            config["source_sha256"],
            item["candidate_source_sha256"],
            stage_id,
        )
        if previous is None:
            memory.commit_stage(
                workspace,
                rd,
                phase,
                response,
                config["source_sha256"],
                item["candidate_source_sha256"],
                stage_id=stage_id,
            )
        else:
            require(previous == response, "accepted memory response changed")
            if rid + "." + stage_id not in memory.evidence_index(workspace):
                memory.register(
                    workspace,
                    rid + "." + stage_id,
                    rd / stage_id / "response.json",
                    "judgment",
                )
    if state.get("freeze"):
        immutable(rd / "source-freeze.json", read(checked(state["freeze"])))
        memory.register(workspace, rid + ".source-freeze", rd / "source-freeze.json")
    if state.get("evaluation"):
        evaluation = read(checked(state["evaluation"]))
        for binding in evaluation["evidence"]:
            checked(binding)
        outcome = read(checked(evaluation["outcome"]))
        assessment = (
            read(checked(state["assessment"])) if state.get("assessment") else None
        )
        memory.feedback(
            workspace, rd, outcome, evaluation["candidate_source_sha256"], assessment
        )
    if state["phase"] == "complete" and rid not in shared["completed_rounds"]:
        if outcome["accepted"]:
            shared.update(
                best_source=config["candidate"],
                best_source_sha256=evaluation["candidate_source_sha256"],
            )
        shared["completed_rounds"].append(rid)
        shared["active_flow"] = None
        memory.finish(workspace, rd, task, shared)
        memory.tables(workspace, task, shared)
        atomic(state_path, shared)
    return workspace, rd, task, shared


@contextmanager
def locked(root):
    root = Path(root).resolve(strict=True)
    with (root / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        state = read(root / "state.json")
        config = read(checked(state["input"]))
        refs(list(config["inputs"].values()))
        refs(list(config["instructions"].values()) + [config["protocol"]])
        for item in state["history"]:
            checked(item["request"])
            checked(item["response"])
        # Before implementation, even a legal-path source edit invalidates the plan.
        implementing = (
            state["purpose"] == "implementation"
            and state["pending"]
            and state["pending"]["agent_id"]
        )
        if not implementing and state["purpose"] not in (
            "validate",
            "failed",
            "review",
            "complete",
        ):
            if not state.get("implementation_started"):
                require(
                    source_files(config["candidate"]) == config["before"],
                    "source changed before P final",
                )
            elif state["pending"] and state["purpose"] != "implementation":
                request = read(checked(state["pending"]["request"]))
                require(
                    identity(source_files(config["candidate"]))
                    == request["candidate_source_sha256"],
                    "source changed during targeted plan revision",
                )
        if state.get("freeze"):
            require(
                source_files(config["candidate"])
                == read(checked(state["freeze"]))["files"],
                "locked candidate changed",
            )
        if state.get("review_error"):
            error = read(checked(state["review_error"]))
            refs(error["evidence"])
        with memory_session(root, state, config):
            if state["pending"]:
                request = read(checked(state["pending"]["request"]))
                refs(
                    list(request["inputs"].values())
                    + request["predecessors"]
                    + [request["memory"]["claims"], request["memory"]["evidence_index"]]
                )
                if request["feedback"]:
                    checked(request["feedback"])
            yield root, state, config


@timing.operation("controller.next_action")
def next_action(root):
    replay_response = replay_error = None
    with locked(root) as (root, state, config):
        # Recover durable replies/verdicts written just before a state commit failed.
        if state.get("build_inflight"):
            attempt = state["build_inflight"]["attempt"]
            receipt = root / "builds" / f"{attempt:02d}.json"
            if not receipt.exists():
                return {
                    "action": "build_incomplete",
                    "attempt": attempt,
                    "output": state["build_inflight"]["output"],
                    "reason": "No completion receipt. Inspect the original build process/logs; do not blindly rebuild.",
                }
            complete_build(root, state, config, ref(receipt))
            atomic(root / "state.json", state)
        pending = state["pending"]
        if pending and pending["agent_id"]:
            request = read(checked(pending["request"]))
            saved = root / (request["request_id"] + ".response.json")
            intent = (
                root
                / f"{request['request_id']}.build-{state.get('build_attempts', 0) + 1}.json"
            )
            if (
                not saved.exists()
                and intent.exists()
                and not state.get("build_requested")
            ):
                saved = intent
            error = (
                Path(config["memory"]["root"])
                / "rounds"
                / config["memory"]["round"]
                / "review-error.json"
            )
            if saved.exists():
                actor = None if config["mode"] == SESSION_MODE else pending["agent_id"]
                replay_response = (request["request_id"], actor, saved)
            elif request["purpose"] == "review" and error.exists():
                recorded = read(error)
                require(
                    recorded["request"] == pending["request"]
                    and recorded["agent_id"] == pending["agent_id"],
                    "review failure request mismatch",
                )
                replay_error = error
        if replay_response or replay_error:
            replay = True
        elif not state.get("evaluation") and (root / "evaluation-input.json").exists():
            accept_evaluation(root, state, config, read(root / "evaluation-input.json"))
            atomic(root / "state.json", state)
            replay = True
        else:
            replay = False
        if replay:
            # Re-enter after releasing both locks; never dispatch already completed work.
            pass
        else:
            return action_locked(root, state, config)

    if replay_response:
        return submit(root, *replay_response)
    if replay_error:
        return fail_review(root, replay_error)
    return next_action(root)


def after_change(root, state, config):
    sync_memory(root, state, config)
    return action_locked(root, state, config)


def action_locked(root, state, config):
    if state["phase"] == "complete":
        return {
            "action": "complete",
            "source_freeze": state.get("freeze"),
            "evaluation": state["evaluation"],
            "memory_root": config["memory"]["root"],
            "review_status": (
                "incomplete"
                if state.get("review_error")
                else "not_needed"
                if state.get("review_skipped")
                else "complete"
            ),
            "review_error": state.get("review_error"),
        }
    elif state.get("build_requested"):
        return {
            "action": "build",
            "agent_id": state["agents"]["O"],
            "request": state["pending"]["request"],
            "build_config": config["build_config"],
        }
    elif state["phase"] in ("validate", "stopped"):
        return {
            "action": state["phase"],
            "reason": state.get("reason"),
            "source_freeze": state.get("freeze"),
            "generation_only": True,
            "generation": state.get("generation"),
            "evaluation_recorded": False,
        }
    if state["pending"] is None:
        number = len(state["history"]) + 1
        request_id = f"{number:02d}-{state['phase']}-{state['purpose']}"
        workspace = Path(config["memory"]["root"])
        rd = workspace / "rounds" / config["memory"]["round"]
        shared = read(workspace / "memory/flow-state.json")
        task = {
            **read(checked(config["inputs"]["task"])),
            "memory_mode": config["memory"]["mode"],
        }
        phase = "review" if state["purpose"] == "review" else state["phase"]
        model, _ = memory.prepare(
            workspace,
            rd,
            phase,
            task,
            shared,
            view_dir=request_id,
            purpose=state["purpose"],
        )
        predecessors = [
            ref(rd / x["stage"] / "decision.json")
            for x in memory.relevant_records(rd, phase, state["purpose"])
        ]
        for binding in predecessors:
            normalize_evidence(read(checked(binding)), workspace)
        if state["purpose"] == "implementation":
            predecessors = [state["plan"]]
        elif state.get("plan") and (phase == "review" or state.get("plan_revisions")):
            predecessors = [state["plan"]] + predecessors[-1:]
        request = {
            "request_id": request_id,
            "role": state["phase"],
            "purpose": state["purpose"],
            "source_sha256": config["source_sha256"],
            "candidate": config["candidate"],
            "candidate_source_sha256": identity(source_files(config["candidate"])),
            "inputs": {
                "task": config["inputs"]["task"],
                "model": ref(model),
                "baseline_evidence": ref(rd / "diagnostic-input.json"),
            },
            "memory": {
                "round": rd.name,
                "claims": ref(model.parent / "claims.json"),
                "evidence_index": ref(model.parent / "evidence-index.json"),
                "delta_schema": memory.delta_schema(),
            },
            "instruction": config["instructions"][state["phase"]],
            "protocol": config["protocol"],
            "predecessors": predecessors,
            "response_schema": memory.response_schema(phase, state["purpose"]),
            "decision_character_budget": memory.DECISION_CHARS[phase],
            "read_policy": "Read the short inputs and these predecessors first. Retrieve raw evidence/claims by ID only for a specific unknown.",
            "feedback": ref(rd / "feedback.json") if phase == "review" else None,
            "consultations_remaining": config["consultation_budget"]
            - state["consultations"],
            "write_source": state["purpose"] == "implementation",
            "mode": config["mode"],
            "strict_cold_start_eligible": False,
        }
        # At most one request exists; there is no request for a future role.
        path = root / (request["request_id"] + ".request.json")
        state["pending"] = {"request": immutable(path, request), "agent_id": None}
        atomic(root / "state.json", state)
    pending = state["pending"]
    request = read(checked(pending["request"]))
    refs(
        list(request["inputs"].values())
        + request["predecessors"]
        + [request["memory"]["claims"], request["memory"]["evidence_index"]]
    )
    if request["feedback"]:
        checked(request["feedback"])
    if config["mode"] == SESSION_MODE:
        if not pending["agent_id"]:
            record_dispatch(root, state, request, "session:" + request["role"])
        return {
            "action": "respond",
            "role": request["role"],
            "request": pending["request"],
            "build_feedback": state.get("build_feedback"),
        }
    if pending["agent_id"]:
        return {
            "action": "wait",
            "agent_id": pending["agent_id"],
            "request": pending["request"],
        }
    agent = state["agents"].get(request["role"])
    return {
        "action": "resume" if agent else "create",
        "role": request["role"],
        "agent_id": agent,
        "fork_turns": "none" if not agent else None,
        "request": pending["request"],
        "build_feedback": state.get("build_feedback"),
    }


def record_dispatch(root, state, request, actor):
    pending = state["pending"]
    state["agents"][request["role"]] = actor
    pending["agent_id"] = actor
    pending.setdefault("dispatched_at", time.time())
    if request["purpose"] == "implementation":
        state["implementation_started"] = True
    atomic(root / "state.json", state)


@timing.operation("controller.bind")
def bind(root, request_id, agent_id):
    """Host registers actual spawn/followup result, once; no agent may self-advance."""
    require(isinstance(agent_id, str) and agent_id.strip(), "actual agent id required")
    with locked(root) as (root, state, config):
        require(config["mode"] == MODE, "current_session binds requests automatically")
        pending = state["pending"]
        require(pending is not None, "call next before dispatch")
        request = read(checked(pending["request"]))
        require(request["request_id"] == request_id, "wrong request")
        require(pending["agent_id"] in (None, agent_id), "request already dispatched")
        role = request["role"]
        require(
            state["agents"].get(role, agent_id) == agent_id, "reuse existing role agent"
        )
        require(
            all(r == role or a != agent_id for r, a in state["agents"].items()),
            "roles need distinct agents",
        )
        record_dispatch(root, state, request, agent_id)
        return {"action": "wait", "agent_id": agent_id, "request": pending["request"]}


def consult(request, body, state, config):
    require(
        state["consultations"] < config["consultation_budget"],
        "consultation budget exhausted: P must select a supported alternative or stop",
    )
    candidates = strings(body, "candidates")
    questions = body.get("questions")
    require(
        isinstance(questions, list) and 1 <= len(questions) <= 2,
        "one or two targeted questions required",
    )
    previous = {
        q["id"]
        for h in state["history"]
        for q in read(checked(h["response"])).get("questions", [])
    }
    for q in questions:
        for key in (
            "id",
            "candidate_id",
            "current_choice",
            "missing_knowledge",
            "decision_impact",
        ):
            text_field(q, key)
        require(
            q["candidate_id"] in candidates and q["id"] not in previous,
            "question/candidate identity",
        )
        require(
            q.get("trigger")
            in ("knowledge_gap", "applicability_conflict", "counterevidence"),
            "not_measured or missing repeat validation is not a consultation trigger",
        )
        if q["trigger"] != "knowledge_gap":
            require(
                q.get("evidence"),
                "specific conflict/counterevidence needs an evidence ID",
            )
        for h in state["history"]:
            for old in read(checked(h["response"])).get("questions", []):
                require(
                    any(
                        q.get(k) != old.get(k)
                        for k in (
                            "candidate_id",
                            "current_choice",
                            "missing_knowledge",
                            "evidence",
                        )
                    ),
                    "same question without new knowledge gap or counterevidence",
                )
        previous.add(q["id"])
    state.update(
        phase="O", purpose="feasibility", consultations=state["consultations"] + 1
    )


def feasibility(body, state):
    draft = read(checked(state["history"][-1]["response"]))
    questions = {q["id"]: q for q in draft["questions"]}
    answers = body.get("answers")
    require(
        isinstance(answers, list) and len(answers) == len(questions),
        "answer every requested unknown",
    )
    seen = set()
    for answer in answers:
        qid = answer.get("question_id")
        require(qid in questions and qid not in seen, "wrong/duplicate answer")
        seen.add(qid)
        require(
            answer.get("status")
            in ("feasible", "conditional", "unsupported", "unknown"),
            "answer status",
        )
        for key in ("basis", "implementation_route"):
            text_field(answer, key)
        conditions = strings(answer, "conditions", nonempty=False)
        require(
            answer["status"] != "conditional" or conditions,
            "conditional answer needs conditions",
        )
        require(answer.get("evidence"), "knowledge or evidence IDs required")
    state.update(phase="P", purpose="decision")


def finalize(body, state):
    candidates = strings(body, "candidates")
    require(body.get("selected_candidate") in candidates, "selected candidate missing")
    require(
        body.get("blocking_unknowns") == [],
        "resolve concrete blocking unknowns; ordinary implementation uncertainty can proceed",
    )
    for key in ("target_execution", "actions", "comparison"):
        text_field(body, key)
    strings(body, "predictions")
    strings(body, "refutation_conditions")
    seen_checks = set()
    for check in body.get("prediction_checks", []):
        text_field(check, "id")
        cases = strings(check, "case_ids")
        require(
            check["id"] not in seen_checks and len(cases) == len(set(cases)),
            "duplicate prediction or case ID",
        )
        require(
            check.get("min_ratio", 0) <= check.get("max_ratio", math.inf),
            "inverted prediction interval",
        )
        seen_checks.add(check["id"])
    constraints = strings(body, "constraints", nonempty=False)
    questions, answers = {}, {}
    for h in state["history"]:
        old = read(checked(h["response"]))
        questions.update({q["id"]: q for q in old.get("questions", [])})
        answers.update({a["question_id"]: a for a in old.get("answers", [])})
    resolutions = body.get("resolutions")
    require(
        isinstance(resolutions, list) and len(resolutions) == len(answers),
        "P must account for every O answer",
    )
    seen = set()
    for item in resolutions:
        qid = item.get("question_id")
        require(qid in answers and qid not in seen, "resolution identity")
        seen.add(qid)
        text_field(item, "rationale")
        kind = item.get("disposition")
        require(kind in ("adopt", "exclude", "resolve"), "resolution disposition")
        if kind == "exclude":
            require(
                body["selected_candidate"] != questions[qid]["candidate_id"],
                "excluded candidate selected",
            )
        elif kind == "resolve":
            require(item.get("evidence"), "resolution needs new evidence")
        else:
            require(
                answers[qid]["status"] in ("feasible", "conditional"),
                "unknown/unsupported cannot be adopted",
            )
            constraints = list(dict.fromkeys(constraints + answers[qid]["conditions"]))
    adopted = {r["question_id"] for r in resolutions if r["disposition"] == "adopt"}
    require(
        set(body.get("constraint_refs", [])) <= adopted,
        "constraint reference must identify an adopted O answer",
    )
    state.update(phase="O", purpose="implementation")
    return {**memory.decision_projection("P", body), "constraints": constraints}


def normalize_evidence(value, workspace, index=None, verified=None):
    """Old host refs are indexed once; models use IDs in every subsequent decision."""
    if index is None:
        index = memory.evidence_index(workspace)
    if verified is None:
        verified = set()
    if isinstance(value, list):
        return [normalize_evidence(x, workspace, index, verified) for x in value]
    if not isinstance(value, dict):
        return value
    result = dict(value)
    for key, item in result.items():
        if key == "evidence":
            require(isinstance(item, list), "evidence IDs must be a list")
            ids = []
            for entry in item:
                if isinstance(entry, dict):
                    path = checked(entry)
                    entry = memory.register(
                        workspace, "E." + identity(entry)[:24], path
                    )
                require(
                    isinstance(entry, str) and entry in index,
                    "unregistered evidence ID",
                )
                if entry not in verified:
                    memory.checked(index[entry]["file"])
                    verified.add(entry)
                if entry not in ids:
                    ids.append(entry)
            result[key] = ids
        elif key != "memory_delta":
            result[key] = normalize_evidence(item, workspace, index, verified)
    return result


@timing.operation("controller.submit")
def submit(root, request_id, agent_id, response):
    body = read(response)
    with locked(root) as (root, state, config):
        workspace = Path(config["memory"]["root"])
        body = normalize_evidence(body, workspace)
        session = config["mode"] == SESSION_MODE
        if session:
            require(agent_id is None, "current_session does not take an agent ID")
            request_id = request_id or body.get("request_id")
        else:
            require(
                request_id and agent_id,
                "delegated replies require request and agent IDs",
            )
        for item in reversed(state["history"]):
            old_request = read(checked(item["request"]))
            if (
                old_request["request_id"] == request_id
                and (session or item["agent_id"] == agent_id)
                and read(checked(item["response"])) == body
            ):
                if old_request["role"] != "O" or item[
                    "candidate_source_sha256"
                ] == identity(source_files(config["candidate"])):
                    return action_locked(root, state, config)
        pending = state["pending"]
        require(
            pending
            and pending["agent_id"]
            and (session or pending["agent_id"] == agent_id),
            "response has no dispatched request",
        )
        agent_id = pending["agent_id"]
        request = read(checked(pending["request"]))
        require(
            request["request_id"] == request_id == body.get("request_id"),
            "stale response",
        )
        require(
            body.get("source_sha256") == request["source_sha256"],
            "response source mismatch",
        )
        text_field(body, "summary")
        require(len(body["summary"]) <= 1200, "summary exceeds 1200 characters")
        require(
            not any(
                body.get(k)
                for k in (
                    "model_markdown",
                    "learning_markdown",
                    "local_hotfix_markdown",
                )
            ),
            "return memory_delta, not a rewritten model or learning document",
        )
        phase = "review" if request["purpose"] == "review" else request["role"]
        memory.decision_projection(phase, body)
        memory.validate_delta(workspace, body.get("memory_delta"))
        shared = read(workspace / "memory/flow-state.json")
        ledger = memory.claims(
            workspace, shared["completed_rounds"], current=config["memory"]["round"]
        )
        for item in body["memory_delta"]:
            require(
                item["id"] not in ledger or ledger[item["id"]]["kind"] == item["kind"],
                "claim ID changed kind",
            )
        turn_event = {
            "id": "agent:" + request_id + ":" + identity(body),
            "name": "agent.observed_turn",
            "request_id": request_id,
            "role": request["role"],
            "purpose": request["purpose"],
            "agent_id": agent_id,
            "response_characters": len(json.dumps(body, ensure_ascii=False)),
            "elapsed_seconds": time.time() - pending.get("dispatched_at", time.time()),
            "scope": "bind to submit; includes tools and host waits, not pure model reasoning",
        }
        if request["purpose"] == "review":
            require(body.get("evidence"), "review evidence required")
            state.update(phase="complete", purpose="complete")
        elif request["role"] == "D":
            require(
                body.get("opportunities") or body.get("retained_claims"),
                "opportunities or retained claims required",
            )
            require(
                set(body.get("retained_claims", [])) <= set(ledger),
                "retained claim ID missing",
            )
            require(body.get("evidence"), "diagnostic evidence required")
            state.update(phase="P", purpose="decision")
        elif request["role"] == "P":
            decision = body.get("decision")
            if decision == "consult":
                consult(request, body, state, config)
            elif decision == "final":
                task_contract = read(checked(config["inputs"]["task"]))
                if task_contract.get("execution_contract_version") == 1:
                    execution_contract.validate_plan(
                        body.get("execution_checks"),
                        [c["id"] for c in task_contract["cases"]],
                        ledger,
                        memory.evidence_index(workspace),
                    )
                plan = finalize(body, state)
                require(
                    len(json.dumps(plan, ensure_ascii=False, indent=2))
                    <= memory.DECISION_CHARS["P"],
                    "effective plan exceeds decision budget",
                )
                state["plan"] = immutable(
                    root / (request_id + ".effective-plan.json"), plan
                )
                state.pop("build_receipt", None)
            else:
                require(decision == "stop", "P decision must be consult/final/stop")
                text_field(body, "reason")
                state.update(phase="stopped", purpose="stopped", reason=body["reason"])
        elif request["purpose"] == "feasibility":
            feasibility(body, state)
        elif body.get("status") == "failed":
            text_field(body, "reason")
            require(body.get("evidence"), "failure evidence required")
            if state.get("build_inflight"):
                state["interrupted_build"] = state.pop("build_inflight")
            state.pop("build_requested", None)
            state.update(phase="stopped", purpose="failed", reason=body["reason"])
        elif body.get("status") == "replan":
            text_field(body, "reason")
            require(
                body.get("evidence"), "targeted plan revision needs concrete evidence"
            )
            require(
                state.get("plan_revisions", 0) < 1,
                "persistent plan obstruction; stop with evidence",
            )
            state.update(
                phase="P",
                purpose="decision",
                plan_revisions=state.get("plan_revisions", 0) + 1,
            )
            state.pop("build_receipt", None)
        else:
            require(
                body.get("status") in ("build", "implemented"),
                "O status must be build/implemented/replan/failed",
            )
            text_field(body, "implementation_map")
            after = source_files(config["candidate"])
            if (
                read(checked(config["inputs"]["task"])).get(
                    "execution_contract_version"
                )
                == 1
            ):
                execution_contract.validate_realization(
                    body.get("realization_checks"),
                    read(checked(state["plan"]))["execution_checks"],
                    config["candidate"],
                    memory.evidence_index(workspace),
                    identity(after),
                )
            changes = validate_changes(config["before"], after, config["allowed_paths"])
            validate_reported_changes(
                body, changes, "actual edits differ from O report"
            )
            if body["status"] == "build":
                for key in (
                    "plan_deviations",
                    "implementation_constraints",
                    "unresolved_questions",
                ):
                    strings(body, key, nonempty=False)
                require(
                    not state.get("build_inflight"),
                    "inspect the incomplete build before requesting another",
                )
                require(
                    state.get("build_attempts", 0)
                    < config["build_config"]["max_attempts"],
                    "build repair budget exhausted",
                )
                stage_id = f"{request_id}.build-{state.get('build_attempts', 0) + 1}"
                state["build_requested"] = immutable(root / (stage_id + ".json"), body)
                state["history"].append(
                    {
                        "request": pending["request"],
                        "response": state["build_requested"],
                        "agent_id": agent_id,
                        "stage_id": stage_id,
                        "candidate_source_sha256": identity(after),
                    }
                )
                memory.commit_stage(
                    workspace,
                    workspace / "rounds" / config["memory"]["round"],
                    "O",
                    body,
                    config["source_sha256"],
                    identity(after),
                    stage_id=stage_id,
                )
                atomic(root / "state.json", state)
                timing.event(root, turn_event)
                return {
                    "action": "build",
                    "agent_id": agent_id,
                    "request": pending["request"],
                    "build_config": config["build_config"],
                }
            require(
                state.get("build_receipt"),
                "implemented requires a successful full candidate build receipt; request build first",
            )
            builder.verify(
                state["build_receipt"],
                config["candidate"],
                config["build_config"],
                state["plan"],
            )
            freeze = {
                "files": after,
                "source_sha256": identity(after),
                "changed_files": changes,
                "plan": state["plan"],
                "build_receipt": state["build_receipt"],
                "validation_status": "not_run",
            }
            state.update(
                phase="validate",
                purpose="validate",
                freeze=immutable(root / "source-freeze.json", freeze),
            )
        receipt = immutable(root / (request_id + ".response.json"), body)
        state["history"].append(
            {
                "request": pending["request"],
                "response": receipt,
                "agent_id": agent_id,
                "candidate_source_sha256": identity(source_files(config["candidate"])),
            }
        )
        state["pending"] = None
        if state["phase"] == "stopped":
            state["freeze"] = immutable(
                root / "source-freeze.json",
                {
                    "files": source_files(config["candidate"]),
                    "source_sha256": state["history"][-1]["candidate_source_sha256"],
                    "validation_status": "generation_stopped",
                },
            )
        if state["phase"] == "validate":
            # Generation receipts must stay valid after evaluation/review changes state.json.
            state["generation"] = immutable(root / "generation.json", state)
        atomic(root / "state.json", state)
        timing.event(root, turn_event)
        return after_change(root, state, config)


@timing.operation("controller.build_candidate")
def build_candidate(root, output=None):
    """Host command: complete build while O remains the active implementation stage."""
    with locked(root) as (root, state, config):
        require(
            state["purpose"] == "implementation"
            and state["pending"]
            and state["pending"]["agent_id"],
            "build requires the dispatched implementation O",
        )
        require(
            not state.get("build_inflight"),
            "previous build has no completion; inspect original process and logs",
        )
        require(
            state.get("build_attempts", 0) < config["build_config"]["max_attempts"],
            "build repair budget exhausted",
        )
        validate_changes(
            config["before"], source_files(config["candidate"]), config["allowed_paths"]
        )
        attempt = state.get("build_attempts", 0) + 1
        folder = (
            Path(output).resolve()
            if output
            else Path("/dev/shm")
            / ("aprof-build-" + identity(str(root))[:16])
            / f"{attempt:02d}"
        )
        require(
            not folder.is_relative_to(config["candidate"]),
            "build must be outside candidate",
        )
        require(
            not folder.exists(),
            "fresh build directory required; retain previous failures",
        )
        submission = state.get("build_requested")
        if submission:
            require(
                identity(source_files(config["candidate"]))
                == state["history"][-1]["candidate_source_sha256"],
                "source changed after O build submission; submit the updated implementation first",
            )
        state.update(
            build_attempts=attempt,
            build_inflight={
                "attempt": attempt,
                "output": str(folder),
                "submission": submission,
            },
        )
        state.pop("build_receipt", None)
        state.pop("build_requested", None)
        atomic(root / "state.json", state)
        result = builder.run(
            config["candidate"], folder, config["build_config"], state["plan"]
        )
        binding = immutable(root / "builds" / f"{attempt:02d}.json", result)
        complete_build(root, state, config, binding)
        atomic(root / "state.json", state)
        return after_change(root, state, config)


def complete_build(root, state, config, binding):
    inflight = state["build_inflight"]
    attempt = inflight["attempt"]
    result = read(checked(binding))
    evidence_id = config["memory"]["round"] + f".build.{attempt:02d}"
    memory.register(config["memory"]["root"], evidence_id, checked(binding))
    feedback = {
        "status": result["status"],
        "attempt": attempt,
        "evidence_id": evidence_id,
        "error": result.get("error"),
        "diagnostics": result.get("diagnostics", []),
        "source_sha256": result["source_sha256"],
        "evidence_index": str(
            Path(config["memory"]["root"]) / "memory/evidence-index.json"
        ),
        "next": (
            "controller delivery"
            if inflight.get("submission")
            else "submit implemented if source unchanged"
        )
        if result["status"] == "passed"
        else "repair this O request and request build again",
    }
    state["build_feedback"] = immutable(
        root / "builds" / f"{attempt:02d}.feedback.json", feedback
    )
    memory.register(
        config["memory"]["root"],
        evidence_id + ".feedback",
        checked(state["build_feedback"]),
    )
    state.setdefault("build_history", []).append(binding)
    if result["status"] == "passed":
        builder.verify(
            binding, config["candidate"], config["build_config"], state["plan"]
        )
        state["build_receipt"] = binding
        if inflight.get("submission"):
            submission = inflight["submission"]
            body = read(checked(submission))
            after = source_files(config["candidate"])
            require(
                submission == state["history"][-1]["response"]
                and identity(after) == state["history"][-1]["candidate_source_sha256"],
                "stale O build submission",
            )
            changes = validate_changes(config["before"], after, config["allowed_paths"])
            validate_reported_changes(
                body, changes, "O delivery no longer describes the built source"
            )
            state["delivery"] = immutable(
                root / "delivery.json",
                {
                    "origin": "controller_verified_build",
                    "submission": submission,
                    "request": state["pending"]["request"],
                    "agent_id": state["agents"]["O"],
                    "source_sha256": identity(after),
                    "plan": state["plan"],
                    "build_receipt": binding,
                    "implementation_map": body["implementation_map"],
                    "realization_checks": body.get("realization_checks", []),
                    "plan_deviations": body["plan_deviations"],
                    "implementation_constraints": body["implementation_constraints"],
                    "unresolved_questions": body["unresolved_questions"],
                },
            )
            freeze = {
                "files": after,
                "source_sha256": identity(after),
                "changed_files": changes,
                "plan": state["plan"],
                "build_receipt": binding,
                "delivery": state["delivery"],
                "validation_status": "not_run",
            }
            state.update(
                phase="validate",
                purpose="validate",
                pending=None,
                freeze=immutable(root / "source-freeze.json", freeze),
            )
    elif attempt >= config["build_config"]["max_attempts"]:
        state.update(
            phase="stopped",
            purpose="failed",
            reason="complete build still fails after bounded O repairs",
            pending=None,
        )
        state["freeze"] = immutable(
            root / "source-freeze.json",
            {
                "files": source_files(config["candidate"]),
                "source_sha256": identity(source_files(config["candidate"])),
                "validation_status": "generation_stopped",
                "build_failure": binding,
            },
        )
    state.pop("build_inflight")
    if state["phase"] == "validate":
        state["generation"] = immutable(root / "generation.json", state)
    elif state["pending"]:
        # Dispatch a followup to the SAME O and SAME request, then bind again.
        state["pending"]["agent_id"] = None
        state["pending"].pop("dispatched_at", None)


def generation_result(path, *, include_build=False):
    """Read-only proof of implementation; never dispatch or advance runtime memory."""
    path = Path(path)
    state = read(path)
    require(
        state["phase"] == "validate" and state["purpose"] == "validate",
        "DPO implementation has not completed",
    )
    config = read(checked(state["input"]))
    refs(
        list(config["inputs"].values())
        + list(config["instructions"].values())
        + [config["protocol"]]
    )
    for item in state["history"]:
        checked(item["request"])
        checked(item["response"])
    last = read(checked(state["history"][-1]["response"]))
    if state.get("delivery"):
        delivery = read(checked(state["delivery"]))
        require(
            delivery["origin"] == "controller_verified_build"
            and delivery["submission"] == state["history"][-1]["response"]
            and delivery["build_receipt"] == state["build_receipt"]
            and delivery["plan"] == state["plan"]
            and last.get("status") == "build",
            "invalid controller delivery provenance",
        )
    else:
        require(
            last.get("status") == "implemented", "DPO implementation has not completed"
        )
    freeze = read(checked(state["freeze"]))
    require(
        source_files(config["candidate"]) == freeze["files"], "locked candidate changed"
    )
    require(
        freeze.get("build_receipt") == state.get("build_receipt")
        and state.get("build_receipt"),
        "missing controller build receipt",
    )
    built = builder.verify(
        freeze["build_receipt"],
        config["candidate"],
        config["build_config"],
        state["plan"],
    )
    return (state, config, freeze, built) if include_build else (state, config, freeze)


@timing.operation("controller.register_evidence")
def register_evidence(root, key, path, kind="raw"):
    require(kind in ("raw", "judgment"), "invalid evidence kind")
    with locked(root) as (root, state, config):
        require(
            re.fullmatch(r"[A-Za-z][A-Za-z0-9_.-]{0,127}", key) is not None,
            "invalid evidence ID",
        )
        path = Path(path).resolve(strict=True)
        require(
            not path.is_relative_to(config["candidate"]),
            "register a frozen source/probe, not mutable candidate",
        )
        return {
            "evidence_id": memory.register(config["memory"]["root"], key, path, kind),
            "file": ref(path),
        }


def assess_evaluation(state, config, result):
    """Compare declared observables, never infer a mechanism from a speedup."""
    outcome = result["outcome"]
    plan = read(checked(state["plan"])) if state.get("plan") else {}
    reasons, predictions = [], []
    if outcome["status"] != "measured" or not outcome["accepted"]:
        reasons.append("unsuccessful_or_unmeasured_candidate")
    correctness = result.get("correctness")
    correct = read(checked(correctness)) if correctness else {}
    cases = correct.get("per_case", [])
    declared = set(plan.get("targets", []) + plan.get("guards", []))
    if (
        correct.get("status") != "passed"
        or correct.get("source_unchanged") is not True
        or not cases
        or any(c.get("status") != "passed" for c in cases)
        or not declared <= {c.get("id") for c in cases}
    ):
        reasons.append("correctness_scope_needs_interpretation")
    rows = {}
    if outcome.get("performance_results"):
        rows = {
            r["case_id"]: r
            for r in read(
                checked(
                    {
                        "path": outcome["performance_results"],
                        "sha256": outcome["performance_results_sha256"],
                    }
                )
            ).values()
        }
    checks = plan.get("prediction_checks", [])
    if not checks:
        reasons.append("missing_structured_predictions")
    covered = set()
    for prediction in checks:
        mismatched, unknown = [], []
        for cid in prediction["case_ids"]:
            covered.add(cid)
            row = rows.get(cid, {})
            ratio = row.get("speedup_ratio")
            if (
                row.get("quality_status") != "passed"
                or row.get("quality_warnings")
                or row.get("quality_failures")
                or row.get("decision_method") != "paired_process_log_median_v1"
                or row.get("measurement_policy") != "paired_task_5plus5_case_windows_v1"
                or type(ratio) not in (int, float)
                or not math.isfinite(ratio)
                or ratio <= 0
            ):
                unknown.append(cid)
                continue
            expected = prediction["expected"]
            matched = (
                row.get("status") in ("improved", "inconclusive")
                if expected == "nonregressed"
                else row.get("status") == expected
            )
            if not matched or not prediction.get(
                "min_ratio", 0
            ) <= ratio <= prediction.get("max_ratio", math.inf):
                mismatched.append(cid)
        status = "unknown" if unknown else "mismatch" if mismatched else "matched"
        predictions.append(
            {
                "id": prediction["id"],
                "status": status,
                "case_ids": prediction["case_ids"],
                "mismatched_cases": mismatched,
                "unknown_cases": unknown,
            }
        )
        if status != "matched":
            reasons.append("prediction_" + status + ":" + prediction["id"])
    if not declared or not declared <= covered:
        reasons.append("prediction_coverage_incomplete")
    reasons += ["interpretation:" + q for q in plan.get("interpretation_questions", [])]
    delivery = read(checked(state["delivery"])) if state.get("delivery") else {}
    realization_checks = delivery.get("realization_checks", [])
    for check in realization_checks:
        if check["status"] != "implemented" or check["actual_status"] != "observed":
            reasons.append("execution_obligation_needs_interpretation:" + check["id"])
    for key in ("plan_deviations", "unresolved_questions"):
        reasons += [key + ":" + q for q in delivery.get(key, [])]
    reasons += [
        "new_implementation_constraint:" + q
        for q in delivery.get("implementation_constraints", [])
        if q not in plan.get("constraints", [])
    ]
    for item in state["history"]:
        request = read(checked(item["request"]))
        if request["role"] == "O" and request["purpose"] == "implementation":
            response = read(checked(item["response"]))
            reasons += [
                "new_counterevidence:" + d["id"]
                for d in response["memory_delta"]
                if d["status"] == "refuted"
            ]
    signals = result.get("review_signals", [])
    require(isinstance(signals, list), "review signals must be a list")
    for signal in signals:
        require(
            signal.get("kind")
            in (
                "counterevidence",
                "attribution_conflict",
                "unknown",
                "implementation_deviation",
            ),
            "unknown review signal",
        )
        text_field(signal, "summary")
        refs(signal.get("evidence"))
        reasons.append(signal["kind"] + ":" + signal["summary"])
    return {
        "origin": "controller_observation",
        "candidate_source_sha256": result["candidate_source_sha256"],
        "parent_source_sha256": result["parent_source_sha256"],
        "plan": state.get("plan"),
        "build_receipt": state.get("build_receipt"),
        "correctness": correctness,
        "outcome": outcome,
        "evidence": result["evidence"],
        "review_signals": signals,
        "execution_checks": plan.get("execution_checks", []),
        "realization_checks": realization_checks,
        "failed_builds": [
            config["memory"]["round"] + f".build.{i + 1:02d}"
            for i, binding in enumerate(state.get("build_history", []))
            if read(checked(binding))["status"] != "passed"
        ],
        "prediction_results": predictions,
        "review_reasons": list(dict.fromkeys(reasons)),
        "mechanism_hypotheses": "unchanged; matched observables do not establish a general mechanism",
    }


def accept_evaluation(root, state, config, result):
    require(
        state["phase"] in ("validate", "stopped"),
        "evaluation requires a terminal candidate",
    )
    if state["phase"] == "validate":
        builder.verify(
            state["build_receipt"],
            config["candidate"],
            config["build_config"],
            state["plan"],
        )
    candidate_hash = identity(source_files(config["candidate"]))
    require(
        result.get("candidate_source_sha256") == candidate_hash,
        "evaluation candidate mismatch",
    )
    require(
        result.get("parent_source_sha256") == config["source_sha256"],
        "evaluation comparison source mismatch",
    )
    refs(result.get("evidence"))
    outcome = result.get("outcome")
    require(
        isinstance(outcome, dict) and type(outcome.get("accepted")) is bool,
        "tool outcome required",
    )
    text_field(outcome, "status")
    if outcome["accepted"]:
        require(
            state["phase"] == "validate"
            and outcome["status"] == "measured"
            and outcome.get("performance_results")
            and outcome.get("performance_results_sha256"),
            "acceptance needs implemented candidate and measured tool evidence",
        )
    if outcome.get("performance_results"):
        checked(
            {
                "path": outcome["performance_results"],
                "sha256": outcome["performance_results_sha256"],
            }
        )
    immutable(root / "evaluation-input.json", result)
    binding = immutable(root / "outcome.json", outcome)
    receipt = {
        "outcome": binding,
        "candidate_source_sha256": candidate_hash,
        "parent_source_sha256": config["source_sha256"],
        "evidence": result["evidence"],
    }
    state["evaluation"] = immutable(root / "evaluation-receipt.json", receipt)
    assessment = assess_evaluation(state, config, result)
    state["assessment"] = immutable(root / "review-assessment.json", assessment)
    if not state.get("freeze"):
        state["freeze"] = immutable(
            root / "source-freeze.json",
            {
                "files": source_files(config["candidate"]),
                "source_sha256": candidate_hash,
                "validation_status": "generation_stopped",
            },
        )
    if assessment["review_reasons"]:
        # Only the original P interprets conflicting evidence, synchronously before the next D.
        require("P" in state["agents"], "review requires the existing P agent")
        state.update(phase="P", purpose="review", pending=None)
    else:
        state.update(
            phase="complete", purpose="complete", pending=None, review_skipped=True
        )


@timing.operation("controller.record_evaluation")
def record_evaluation(root, result_path):
    """Record the host's existing tool verdict; this function never measures or decides acceptance."""
    result = read(result_path)
    with locked(root) as (root, state, config):
        if state.get("evaluation"):
            require(
                read(root / "evaluation-input.json") == result,
                "evaluation already recorded with different content",
            )
        else:
            accept_evaluation(root, state, config, result)
            atomic(root / "state.json", state)
        return after_change(root, state, config)


@timing.operation("controller.fail_review")
def fail_review(root, error_path):
    """Host records a real failed/cancelled review; preserve prior claims and tool verdict."""
    error = read(error_path)
    text_field(error, "error")
    refs(error.get("evidence"))
    with locked(root) as (root, state, config):
        require(
            state["purpose"] == "review"
            and state["pending"]
            and state["pending"]["agent_id"],
            "only a dispatched review can fail",
        )
        rd = Path(config["memory"]["root"]) / "rounds" / config["memory"]["round"]
        state["review_error"] = immutable(
            rd / "review-error.json",
            {
                **error,
                "request": state["pending"]["request"],
                "agent_id": state["pending"]["agent_id"],
                "interpretation": "review incomplete; prior claims are not claimed corrected",
            },
        )
        state.update(phase="complete", purpose="complete", pending=None)
        atomic(root / "state.json", state)
        return after_change(root, state, config)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("start")
    p.add_argument("--root", required=True)
    p.add_argument("--config", required=True)
    p = sub.add_parser("next")
    p.add_argument("--root", required=True)
    p = sub.add_parser("build")
    p.add_argument("--root", required=True)
    p.add_argument(
        "--output", help="fresh external build directory; defaults to /dev/shm"
    )
    p = sub.add_parser("record-evaluation")
    p.add_argument("--root", required=True)
    p.add_argument("--result", required=True)
    p = sub.add_parser("fail-review")
    p.add_argument("--root", required=True)
    p.add_argument("--error", required=True)
    p = sub.add_parser("register-evidence")
    p.add_argument("--root", required=True)
    p.add_argument("--id", required=True)
    p.add_argument("--path", required=True)
    p.add_argument("--kind", choices=("raw", "judgment"), default="raw")
    for name in ("bind", "submit"):
        p = sub.add_parser(name)
        p.add_argument("--root", required=True)
        p.add_argument("--request-id", required=name == "bind")
        p.add_argument("--agent-id", required=name == "bind")
        if name == "submit":
            p.add_argument("--response", required=True)
    args = parser.parse_args()
    if args.command == "start":
        result = initialize(args.root, **read(args.config))
    elif args.command == "next":
        result = next_action(args.root)
    elif args.command == "build":
        result = build_candidate(args.root, args.output)
    elif args.command == "bind":
        result = bind(args.root, args.request_id, args.agent_id)
    elif args.command == "record-evaluation":
        result = record_evaluation(args.root, args.result)
    elif args.command == "fail-review":
        result = fail_review(args.root, args.error)
    elif args.command == "register-evidence":
        result = register_evidence(args.root, args.id, args.path, args.kind)
    else:
        result = submit(args.root, args.request_id, args.agent_id, args.response)
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Reusable synchronous host bridge; stops only at a model or an unresolved tool boundary.

The current session can answer stage requests directly. A delegated host binds
its actual agent IDs. Each submission advances build, acceptance and memory
until another stage response or tool action is needed.
"""

import argparse
from contextlib import contextmanager
import fcntl
import importlib.util
import json
from pathlib import Path
import shutil
import sys

import dpo_flow as flow
import run_task as runner


class ToolIncomplete(RuntimeError):
    pass


@contextmanager
def host_lock(root):
    with (Path(root) / "host.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def snapshot():
    return {
        p.relative_to(flow.SKILL).as_posix(): flow.ref(p)["sha256"]
        for p in sorted(flow.SKILL.rglob("*"))
        if p.is_file() and "__pycache__" not in p.parts
    }


@flow.timing.operation("host.configure")
def configure(root, config):
    root = Path(root).resolve()
    with host_lock(root):
        state = flow.read(root / "state.json")
        flow.require(
            (root / "host-binding.json").exists()
            or (state["phase"] == "D" and not state["history"]),
            "configure the acceptance contract before dispatching D",
        )
        inputs = flow.read(flow.checked(state["input"]))
        flow.require(
            inputs["build_config"]["backend"] == "native",
            "this reusable native host requires native build/acceptance; keep tensors-v3 on its benchmark evaluator",
        )
        task_path = Path(config["task"]).resolve(strict=True)
        task = flow.read(task_path)
        flow.require(
            task.get("device_lock") and task.get("prepared"),
            "prepared task and existing device lock required",
        )
        # The evaluation roster is fixed before O, then P partitions it into targets/guards.
        prepared = flow.read(Path(task["prepared"]) / "prepared.json")
        case_ids = [c["id"] for c in prepared["cases"]]
        original_task = flow.read(flow.checked(prepared["task"]))
        flow.require(
            case_ids == [c["id"] for c in original_task["cases"]],
            "prepared data narrowed or reordered the original roster",
        )
        agent_task = flow.read(flow.checked(inputs["inputs"]["task"]))
        declared_ids = agent_task.get("target_case_ids", []) + agent_task.get(
            "guard_case_ids", []
        )
        flow.require(
            not declared_ids or set(declared_ids) == set(case_ids),
            "host and DPO task scopes differ",
        )
        flow.require(
            set(case_ids) == set(task["target_case_ids"] + task["guard_case_ids"]),
            "host task must cover the entire prepared performance roster",
        )
        flow.require(
            not task.get("correctness_case_ids")
            or set(task["correctness_case_ids"]) == set(case_ids),
            "host cannot narrow correctness scope",
        )
        parent = str(Path(config["parent_source"]).resolve(strict=True))
        flow.require(
            flow.source_files(parent) == inputs["before"],
            "host parent differs from actual flow parent",
        )
        output = Path(config["output"]).resolve()
        flow.require(
            not output.is_relative_to(inputs["candidate"]),
            "tool output must be outside candidate",
        )
        value = {
            **config,
            "task": flow.ref(task_path),
            "parent_source": parent,
            "parent_source_sha256": inputs["source_sha256"],
            "case_ids": case_ids,
            "prepared": flow.ref(Path(task["prepared"]) / "prepared.json"),
            "output": str(output),
            "skill_files": snapshot(),
            "original_source": str(
                Path(config.get("original_source", parent)).resolve(strict=True)
            ),
        }
        value["original_source_sha256"] = flow.identity(
            flow.source_files(value["original_source"])
        )
        memory_root = Path(inputs["memory"]["root"])
        completed = flow.read(memory_root / "memory/flow-state.json")[
            "completed_rounds"
        ]
        if completed:
            original_binding = flow.memory.evidence_index(memory_root)[
                completed[0] + ".parent"
            ]["file"]
            first = flow.read(flow.checked(original_binding))
            flow.require(
                value["original_source_sha256"] == first["incumbent_sha256"],
                "original baseline differs from the task first parent; do not relabel the incumbent as R0",
            )
        value["parent_correctness"] = flow.ref(config["parent_correctness"])
        value["original_correctness"] = flow.ref(
            config.get("original_correctness", config["parent_correctness"])
        )
        if config.get("parent_generation"):
            value["parent_generation"] = flow.ref(config["parent_generation"])
            parent_contract(root, value, task)
        else:
            flow.require(
                value["parent_source_sha256"] == value["original_source_sha256"],
                "an optimized parent requires its generation receipt to preserve the selected final contract",
            )
        binding = flow.immutable(root / "host-input.json", value)
        flow.immutable(
            root / "host-binding.json", {"input": binding, "flow_input": state["input"]}
        )
    return value


def inputs(root, *, skill_boundary):
    binding = flow.read(Path(root) / "host-binding.json")
    config = flow.read(flow.checked(binding["input"]))
    flow.require(
        flow.read(Path(root) / "state.json")["input"] == binding["flow_input"],
        "host flow binding changed",
    )
    if skill_boundary:
        flow.require(snapshot() == config["skill_files"], "host skill snapshot changed")
    task = flow.read(flow.checked(config["task"]))
    flow.checked(config["prepared"])
    if config.get("parent_generation"):
        flow.checked(config["parent_generation"])
    for name in ("parent", "original"):
        flow.require(
            flow.identity(flow.source_files(config[name + "_source"]))
            == config[name + "_source_sha256"],
            "host comparison source changed: " + name,
        )
        flow.checked(config[name + "_correctness"])
    return config, task


def contract(root, config, task, *, proposed=None):
    state = flow.read(Path(root) / "state.json")
    plan = proposed if proposed is not None else flow.read(flow.checked(state["plan"]))
    targets, guards = (
        plan.get("targets", task["target_case_ids"]),
        plan.get("guards", task["guard_case_ids"]),
    )
    flow.require(
        targets
        and len(set(targets + guards)) == len(targets + guards)
        and set(targets + guards) == set(config["case_ids"]),
        "P must preserve the complete target/guard roster",
    )
    index = flow.memory.evidence_index(
        flow.read(flow.checked(state["input"]))["memory"]["root"]
    )
    windows = {
        key: {
            **choice,
            "evidence": [
                index[e]["file"] if isinstance(e, str) else e
                for e in choice.get("evidence", [])
            ],
        }
        for key, choice in plan.get("measurement_windows", {}).items()
    }
    flow.require(
        set(windows) <= set(config["case_ids"]),
        "measurement window outside declared roster",
    )
    # Use the actual measurement module to check symptoms and evidence, before O starts.
    if windows:
        module_path = runner.SCRIPTS / "measurement/paired_task"
        sys.path.insert(0, str(module_path))
        try:
            spec = importlib.util.spec_from_file_location(
                "host_window_plan", module_path / "plan.py"
            )
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            for choice in windows.values():
                for binding in choice["evidence"]:
                    flow.checked(binding)
                module.choose_window(choice)
        finally:
            sys.path.remove(str(module_path))
    if proposed is not None:
        return {
            **task,
            "target_case_ids": targets,
            "guard_case_ids": guards,
            "measurement_windows": windows,
        }
    value = {
        "plan": state["plan"],
        "targets": targets,
        "guards": guards,
        "measurement_windows": windows,
        "candidate_parent_sha256": config["parent_source_sha256"],
    }
    # A targeted replan has its own immutable contract.
    path = Path(root) / ("host-contract-" + state["plan"]["sha256"][:16] + ".json")
    flow.immutable(path, value)
    return {
        **task,
        "target_case_ids": targets,
        "guard_case_ids": guards,
        "measurement_windows": windows,
    }


def parent_contract(root, config, task):
    """A rejected last attempt must not replace the retained parent's acceptance plan."""
    generation = flow.read(flow.checked(config["parent_generation"]))
    frozen = flow.read(flow.checked(generation["freeze"]))
    build = flow.read(flow.checked(generation["build_receipt"]))
    flow.require(
        generation["phase"] == "validate"
        and frozen["build_receipt"] == generation["build_receipt"]
        and frozen["source_sha256"] == config["parent_source_sha256"]
        and build["source_sha256"] == frozen["source_sha256"]
        and build["plan"] == generation["plan"],
        "parent generation does not bind its selected source and plan",
    )
    plan = flow.read(flow.checked(generation["plan"]))
    parent_input = flow.read(flow.checked(generation["input"]))
    index = flow.memory.evidence_index(parent_input["memory"]["root"])
    plan["measurement_windows"] = {
        key: {
            **choice,
            "evidence": [
                index[e]["file"] if isinstance(e, str) else e
                for e in choice.get("evidence", [])
            ],
        }
        for key, choice in plan.get("measurement_windows", {}).items()
    }
    return contract(root, config, task, proposed=plan)


def checkpoint(root, name, binding, function, recover=None):
    """Commit before tools; reuse a durable result, never blindly relaunch after a crash."""
    folder = Path(root) / "host-steps"
    intent, receipt = (
        folder / (name + ".intent.json"),
        folder / (name + ".receipt.json"),
    )
    if receipt.exists():
        saved = flow.read(receipt)
        flow.require(saved["input"] == binding, "host step input changed: " + name)
        for item in saved.get("artifacts", []):
            flow.checked(item)
        if saved["status"] == "failed":
            raise RuntimeError(saved["error"])
        return saved["value"]
    interrupted = intent.exists()
    flow.immutable(intent, binding)
    with flow.timing.span(root, "tool." + name):
        if interrupted:
            if recover is None:
                raise ToolIncomplete(
                    name + ": inspect the original process/logs; no completion receipt"
                )
            value = recover()
            if value is None:
                raise ToolIncomplete(
                    name + ": incomplete output; inspect the original process/logs"
                )
        else:
            try:
                value = function()
            except (RuntimeError, ValueError) as exc:
                flow.immutable(
                    receipt, {"input": binding, "status": "failed", "error": str(exc)}
                )
                raise
        artifacts = value.pop("_artifacts", [])
        flow.immutable(
            receipt,
            {
                "input": binding,
                "status": "completed",
                "value": value,
                "artifacts": artifacts,
            },
        )
        return value


def correctness_result(folder, built, config):
    path = Path(folder) / "correctness/results.json"
    if not path.exists():
        return None
    result = flow.read(path)
    flow.require(
        result["status"] == "passed" and result.get("source_unchanged") is True,
        "full native correctness failed",
    )
    flow.require(
        {c["id"] for c in result["per_case"]} == set(config["case_ids"])
        and all(c["status"] == "passed" for c in result["per_case"]),
        "correctness roster mismatch",
    )
    flow.require(
        result["build"] == built["manifest"], "correctness used a different build"
    )
    # Bind the tool's receipts and case descriptors; raw tensors retain their original tool bindings.
    artifacts = [
        flow.ref(p) for p in sorted((Path(folder) / "correctness").rglob("*.json"))
    ]
    return {"correctness": flow.ref(path), "_artifacts": artifacts}


def measurement(
    root, config, task, name, a_source, b_source, a_correctness, b_correctness
):
    folder = Path(config["output"]) / name
    binding = {
        "A": flow.source_files(a_source),
        "B": flow.source_files(b_source),
        "A_correctness": flow.ref(a_correctness),
        "B_correctness": flow.ref(b_correctness),
        "task": task,
    }

    def result():
        path = folder / "run/results.json"
        if not path.exists():
            return None
        rows = flow.read(path)
        if any(
            r.get("retry_recommended") and r.get("repeat_available")
            for r in rows.values()
        ):
            return None
        return {
            "results": flow.ref(path),
            "_artifacts": [flow.ref(folder / "plan.json"), flow.ref(path)],
        }

    def execute():
        runner.measure(
            Path(root),
            Path(a_source),
            Path(b_source),
            Path(a_correctness).parent,
            Path(b_correctness).parent,
            folder,
            task,
        )
        value = result()
        flow.require(
            value is not None,
            "measurement did not finish its allowed supplemental collection",
        )
        return value

    def recover():
        if result() is None:
            return None
        # Replay verifies raw samples and collector identity, without new device sampling.
        runner.command(
            [
                sys.executable,
                folder / "run/collector/compare.py",
                "replay",
                folder / "run",
            ],
            folder / "host-recovery-check",
            timeout=3600,
        )
        return result()

    return checkpoint(root, name, binding, execute, recover)["results"]


@flow.timing.operation("host.evaluate")
def evaluate(root, config, task):
    root = Path(root)
    output = root / "host-evaluation.json"
    if output.exists():
        return flow.record_evaluation(root, output)
    state, source, freeze, built = flow.generation_result(
        root / "generation.json", include_build=True
    )
    task = contract(root, config, task)
    folder = Path(config["output"]) / "candidate"
    evidence = [state["freeze"]]
    outcome = {"status": "attempt_failed", "accepted": False}
    correct = None
    try:

        def verify():
            runner.native(
                Path(root),
                Path(source["candidate"]),
                folder,
                task,
                built=flow.checked(built["manifest"]),
            )
            return correctness_result(folder, built, config)

        correct = checkpoint(
            root,
            "correctness",
            {
                "generation": state["generation"]
                if state.get("generation")
                else flow.ref(root / "generation.json"),
                "prepared": config["prepared"],
                "task": task,
            },
            verify,
            lambda: correctness_result(folder, built, config),
        )["correctness"]
        evidence.append(correct)
        if config.get("profile", True):

            def profile():
                path = folder / "build/build-manifest.json"
                path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(flow.checked(built["manifest"]), path)
                try:
                    runner.profile(root, Path(source["candidate"]), folder, task)
                    report = folder / "profile/profile.json"
                except (RuntimeError, ValueError) as exc:
                    report = folder / "profile-unavailable.json"
                    flow.atomic(report, {"status": "unavailable", "error": str(exc)})
                return {"evidence": flow.ref(report), "_artifacts": [flow.ref(report)]}

            profile_value = checkpoint(
                root, "mechanism", {"source": freeze, "task": task}, profile
            )
            evidence.append(profile_value["evidence"])
        parent = measurement(
            root,
            config,
            task,
            "vs-parent",
            config["parent_source"],
            source["candidate"],
            config["parent_correctness"]["path"],
            correct["path"],
        )
        evidence.append(parent)
        rows = flow.read(flow.checked(parent))
        outcome = {
            "status": "measured",
            **runner.acceptance(rows, task["target_case_ids"], task["guard_case_ids"]),
            "performance_results": parent["path"],
            "performance_results_sha256": parent["sha256"],
        }
        # Preserve existing direct R0 frequency. Ratios are never chained into a purported direct GM.
        original = (
            parent
            if config["original_source_sha256"] == config["parent_source_sha256"]
            else measurement(
                root,
                config,
                task,
                "vs-original",
                config["original_source"],
                source["candidate"],
                config["original_correctness"]["path"],
                correct["path"],
            )
        )
        flow.immutable(
            root / "comparison-bindings.json",
            {
                "vs_parent": {
                    "A_sha256": config["parent_source_sha256"],
                    "B_sha256": freeze["source_sha256"],
                    "results": parent,
                },
                "vs_original": {
                    "A_sha256": config["original_source_sha256"],
                    "B_sha256": freeze["source_sha256"],
                    "results": original,
                },
            },
        )
    except ToolIncomplete:
        raise
    except (RuntimeError, ValueError) as exc:
        outcome = {"status": "attempt_failed", "accepted": False, "error": str(exc)}
        error = root / "host-tool-error.json"
        flow.immutable(error, outcome)
        evidence.append(flow.ref(error))
    # Revalidate live source/config/plan/artifacts after all external tool work.
    flow.generation_result(root / "generation.json")
    flow.require(
        snapshot() == config["skill_files"], "host skill changed during external tools"
    )
    value = {
        "candidate_source_sha256": freeze["source_sha256"],
        "parent_source_sha256": source["source_sha256"],
        "outcome": outcome,
        "evidence": evidence,
        "correctness": correct,
    }
    flow.immutable(output, value)
    return flow.record_evaluation(root, output)


@flow.timing.operation("host.advance")
def advance(root, *, response=None, request_id=None, agent_id=None):
    root = Path(root).resolve()
    with host_lock(root):
        # Full snapshot verification once at this external boundary, not per internal transition.
        config, task = inputs(root, skill_boundary=True)
        if response:
            body = flow.read(response)
            if body.get("decision") == "final":
                # Reject a narrowed roster/window BEFORE accepting P's immutable final.
                contract(root, config, task, proposed=body)
        action = (
            flow.submit(root, request_id, agent_id, response)
            if response
            else flow.next_action(root)
        )
        while True:
            if action["action"] == "build":
                folder = Path(config["output"]) / "o-builds"
                state = flow.read(root / "state.json")
                # Same lease used by correctness/profiling/measurement; never bypass a running experiment.
                lock_path = Path(task["device_lock"] + ".toolchain")
                lock_path.parent.mkdir(parents=True, exist_ok=True)
                with lock_path.open("a") as lock:
                    fcntl.flock(lock, fcntl.LOCK_EX)
                    action = flow.build_candidate(
                        root, folder / f"{state.get('build_attempts', 0) + 1:02d}"
                    )
            elif action["action"] == "validate":
                try:
                    action = evaluate(root, config, task)
                except ToolIncomplete as exc:
                    return {"action": "tool_incomplete", "reason": str(exc)}
            elif action["action"] == "stopped":
                state = flow.read(root / "state.json")
                source = flow.read(flow.checked(state["input"]))
                frozen = flow.read(flow.checked(state["freeze"]))
                output = root / "host-evaluation.json"
                flow.immutable(
                    output,
                    {
                        "candidate_source_sha256": frozen["source_sha256"],
                        "parent_source_sha256": source["source_sha256"],
                        "evidence": [state["freeze"]],
                        "outcome": {
                            "status": "generation_stopped",
                            "accepted": False,
                            "error": action.get("reason"),
                        },
                    },
                )
                action = flow.record_evaluation(root, output)
            else:
                if action.get("request"):
                    request = flow.read(flow.checked(action["request"]))
                    if request["purpose"] == "implementation":
                        contract(root, config, task)
                    action["instruction_delivery"] = (
                        "first_use"
                        if action["action"] in ("create", "respond")
                        else "reference_only"
                    )
                    action["skill_policy"] = (
                        "Only this AProf snapshot and its explicit dependencies; no extra general skill."
                    )
                return action


@flow.timing.operation("host.final_confirmation")
def final_confirmation(root):
    """Explicit final boundary: fresh direct original comparison, then immutable reuse."""
    root = Path(root).resolve()
    with host_lock(root):
        config, task = inputs(root, skill_boundary=True)
        action = flow.next_action(root)
        flow.require(
            action["action"] == "complete",
            "finish the round and required review before final confirmation",
        )
        state = flow.read(root / "state.json")
        task = contract(root, config, task)
        outcome = flow.read(
            flow.checked(flow.read(flow.checked(state["evaluation"]))["outcome"])
        )
        if outcome["accepted"]:
            _, source, freeze = flow.generation_result(root / "generation.json")
            selected, source_hash = source["candidate"], freeze["source_sha256"]
            correct = flow.read(root / "host-evaluation.json")["correctness"]
        else:
            selected, source_hash = (
                config["parent_source"],
                config["parent_source_sha256"],
            )
            correct = config["parent_correctness"]
            if config.get("parent_generation"):
                task = parent_contract(root, config, task)
            else:
                flow.require(
                    source_hash == config["original_source_sha256"],
                    "retained parent plan is required",
                )
        flow.immutable(
            root / "final-selection.json",
            {
                "source": selected,
                "source_sha256": source_hash,
                "targets": task["target_case_ids"],
                "guards": task["guard_case_ids"],
                "measurement_windows": task.get("measurement_windows", {}),
            },
        )
        results = measurement(
            root,
            config,
            task,
            "final-independent",
            config["original_source"],
            selected,
            config["original_correctness"]["path"],
            correct["path"],
        )
        # External sampling may be long: validate the same contract again before publishing.
        inputs(root, skill_boundary=True)
        if outcome["accepted"]:
            flow.generation_result(root / "generation.json")
        elif config.get("parent_generation"):
            parent_contract(root, config, task)
        flow.require(
            flow.identity(flow.source_files(selected)) == source_hash,
            "selected source changed during confirmation",
        )
        value = {
            "comparison": "direct_original",
            "A_sha256": config["original_source_sha256"],
            "B_sha256": source_hash,
            "selected_source": selected,
            "fresh_acquisition": True,
            "results": results,
            **runner.acceptance(
                flow.read(flow.checked(results)),
                task["target_case_ids"],
                task["guard_case_ids"],
            ),
        }
        value["delivered_source"] = (
            selected if value["accepted"] else config["original_source"]
        )
        value["delivered_source_sha256"] = (
            source_hash if value["accepted"] else config["original_source_sha256"]
        )
        flow.immutable(root / "final-confirmation.json", value)
        return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("configure")
    p.add_argument("--config", required=True)
    p.add_argument("--root", required=True)
    p = sub.add_parser("advance")
    p.add_argument("--root", required=True)
    p.add_argument("--response")
    p.add_argument("--request-id")
    p.add_argument("--agent-id")
    p = sub.add_parser("bind")
    p.add_argument("--root", required=True)
    p.add_argument("--request-id", required=True)
    p.add_argument("--agent-id", required=True)
    p = sub.add_parser("final")
    p.add_argument("--root", required=True)
    args = parser.parse_args()
    if args.command == "configure":
        result = configure(args.root, flow.read(args.config))
    elif args.command == "bind":
        result = flow.bind(args.root, args.request_id, args.agent_id)
    elif args.command == "final":
        result = final_confirmation(args.root)
    else:
        result = advance(
            args.root,
            response=args.response,
            request_id=args.request_id,
            agent_id=args.agent_id,
        )
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

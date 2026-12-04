#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Run a bounded, evidence-driven D/P/O task. Tools decide acceptance, agents revise understanding."""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import fcntl
from functools import wraps
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

SCRIPTS = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))
_stats_spec = importlib.util.spec_from_file_location(
    "_controller_paired_stats", SCRIPTS / "measurement/paired_task/paired_stats.py"
)
_stats = importlib.util.module_from_spec(_stats_spec)
_stats_spec.loader.exec_module(_stats)
_memory_spec = importlib.util.spec_from_file_location(
    "_task_runtime_memory", SCRIPTS / "runtime_memory.py"
)
memory = importlib.util.module_from_spec(_memory_spec)
_memory_spec.loader.exec_module(memory)
DECISION_METHOD = _stats.DECISION_METHOD
MEASUREMENT_POLICY = _stats.MEASUREMENT_POLICY
SKILL = SCRIPTS.parent
RELEASE = SKILL.parents[1] if SKILL.parent.name == "skills" else SKILL.parent
PHASES = {"D": "diagnosis", "P": "parallel-planning", "O": "optimization"}
IGNORE = {"__pycache__", ".git", "build", "input", "output", "results", ".cache"}


class ExternalStagePending(RuntimeError):
    """The host must dispatch the prepared prompt in a fresh agent context."""


def now():
    return datetime.now(timezone.utc).isoformat()


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def read(path):
    return json.loads(Path(path).read_text())


def save(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name(path.name + ".tmp")
    temp.write_text(
        json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n"
    )
    temp.replace(path)


def files(root):
    root = Path(root)
    result = {}
    for p in sorted(root.rglob("*")):
        rel = p.relative_to(root)
        if any(part in IGNORE for part in rel.parts):
            continue
        if p.is_symlink():
            raise ValueError(f"snapshot cannot contain symlinks: {rel}")
        if p.is_file():
            result[str(rel)] = digest(p)
    return result


def identity(root):
    return hashlib.sha256(json.dumps(files(root), sort_keys=True).encode()).hexdigest()


def release_skill_dir(release, manifest):
    relative = manifest.get("skill_path", "skills/aprof")
    if relative not in ("aprof", "skills/aprof"):
        raise ValueError("invalid release skill path")
    return Path(release) / relative


def verify_release(release):
    """Validate the installed package without importing project maintenance tools."""
    release = Path(release)
    manifest = read(release / "release.json")
    installed = release_skill_dir(release, manifest)
    payload = installed if installed.parent == release else installed.parent
    if payload.is_symlink() or not payload.is_dir():
        raise ValueError("invalid release skill directory")
    actual = []
    for path in payload.rglob("*"):
        rel = path.relative_to(release)
        if "__pycache__" in rel.parts:
            continue
        if path.is_symlink():
            raise ValueError("release contains symlink: " + str(rel))
        if path.is_file():
            actual.append({"path": rel.as_posix(), "sha256": digest(path)})
    actual.sort(key=lambda item: item["path"])
    if actual != manifest["files"]:
        raise ValueError("frozen release file manifest mismatch")
    canonical = json.dumps(
        actual, ensure_ascii=False, sort_keys=True, separators=(",", ":")
    ).encode()
    if hashlib.sha256(canonical).hexdigest() != manifest["aggregate_sha256"]:
        raise ValueError("frozen release aggregate mismatch")
    return manifest


def check_source_freezes(root):
    for path in (Path(root) / "rounds").glob("*/source-freeze.json"):
        frozen = read(path)
        if files(path.parent / "candidate") != frozen["files"]:
            raise ValueError("frozen candidate changed: " + str(path.parent))
    selection = Path(root) / "final-selection.json"
    if selection.exists():
        frozen = read(selection)
        if identity(frozen["source"]) != frozen["source_sha256"]:
            raise ValueError("final selected source changed")


def copy_source(source, dest):
    shutil.copytree(source, dest, ignore=shutil.ignore_patterns(*IGNORE))


def command(argv, folder, timeout=1800, env=None):
    """A completed receipt is never silently overwritten, including failures."""
    folder = Path(folder)
    receipt = folder / "execution.json"
    if receipt.exists():
        result = read(receipt)
        for name in ("stdout", "stderr"):
            if digest(folder / (name + ".log")) != result[name + "_sha256"]:
                raise ValueError("recorded command output changed")
        if result["argv"] != [str(x) for x in argv]:
            raise ValueError("resumed command differs from recorded command")
        if result["returncode"] != 0:
            raise RuntimeError(
                f"recorded command failed; evidence retained at {folder}"
            )
        return result
    if (folder / "launch.json").exists():
        raise RuntimeError(
            f"interrupted command is not automatically repeated: {folder}"
        )
    folder.mkdir(parents=True, exist_ok=True)
    argv = [str(x) for x in argv]
    launch = {"argv": argv, "started_at": now(), "timeout_seconds": timeout}
    save(folder / "launch.json", launch)
    started = time.monotonic()
    with (
        (folder / "stdout.log").open("w") as out,
        (folder / "stderr.log").open("w") as err,
    ):
        p = subprocess.Popen(
            argv, stdout=out, stderr=err, env=env, start_new_session=True
        )
        try:
            rc = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            import signal

            os.killpg(p.pid, signal.SIGKILL)
            p.wait()
            rc = 124
    result = {
        **launch,
        "finished_at": now(),
        "returncode": rc,
        "elapsed_seconds": time.monotonic() - started,
        "stdout_sha256": digest(folder / "stdout.log"),
        "stderr_sha256": digest(folder / "stderr.log"),
    }
    save(receipt, result)
    if rc:
        raise RuntimeError(f"command failed ({rc}); see {folder}")
    return result


def schema(phase=None):
    props = {
        "summary": {"type": "string", "maxLength": 1200},
        "memory_delta": memory.delta_schema(),
        "decision": {"type": "string"},
        "hypothesis_id": {"type": "string"},
        "predictions": {"type": "array", "items": {"type": "string"}},
        "refutation_conditions": {"type": "array", "items": {"type": "string"}},
        "evidence": {"type": "array", "items": {"type": "string"}},
        "changed_files": {"type": "array", "items": {"type": "string"}},
        "target_execution_markdown": {"type": "string"},
        "actions_markdown": {"type": "string"},
        "implementation_map_markdown": {"type": "string"},
    }
    fields = {
        "D": ("decision", "hypothesis_id", "evidence"),
        "P": (
            "decision",
            "hypothesis_id",
            "predictions",
            "refutation_conditions",
            "evidence",
            "target_execution_markdown",
            "actions_markdown",
        ),
        "O": ("changed_files", "evidence", "implementation_map_markdown"),
        "review": ("evidence",),
    }
    if phase is not None:
        props = {key: props[key] for key in ("summary", "memory_delta", *fields[phase])}
    return {
        "type": "object",
        "properties": props,
        "required": list(props),
        "additionalProperties": False,
    }


def stage(root, round_dir, phase, task, model_path, context, candidate=None):
    raise RuntimeError(
        "isolation_unverified: this derivative has no enforced agent transport"
    )


def saved_stage(root, rd, phase, task, state):
    """Persist one delta; reuse a verified response after host handoff or interruption."""
    start = read(rd / "start.json")
    candidate_hash = identity(rd / "candidate") if phase in ("O", "review") else None
    cached = memory.load_stage(rd, phase, start["incumbent_sha256"], candidate_hash)
    if cached is not None:
        # Repair projections if interruption followed the immutable response receipt.
        memory.commit_stage(
            root, rd, phase, cached, start["incumbent_sha256"], candidate_hash
        )
        return cached
    model, context = memory.prepare(root, rd, phase, task, state)
    if phase == "D" and not (rd / "model-before.md").exists():
        shutil.copyfile(model, rd / "model-before.md")
    shutil.copyfile(model, rd / "working-model.md")
    before = files(rd / "candidate")
    response = stage(
        root,
        rd,
        phase,
        task,
        model,
        context,
        rd / "candidate" if phase == "O" else None,
    )
    if phase != "O" and before != files(rd / "candidate"):
        raise ValueError("only O may change the candidate")
    memory.commit_stage(
        root,
        rd,
        phase,
        response,
        start["incumbent_sha256"],
        identity(rd / "candidate") if phase in ("O", "review") else None,
    )
    return response


def acceptance(results, targets, guards):
    by_id = {r["case_id"]: r for r in results.values()}
    if len(by_id) != len(results):
        raise ValueError("duplicate case measurement")
    required = set(targets) | set(guards)
    missing = sorted(required - set(by_id))
    invalid = sorted(
        c
        for c in required & set(by_id)
        if by_id[c].get("decision_method") != DECISION_METHOD
        or by_id[c].get("measurement_policy") != MEASUREMENT_POLICY
        or by_id[c].get("quality_status") != "passed"
        or by_id[c].get("quality_warnings")
        or by_id[c].get("quality_failures")
        or by_id[c]["status"] not in ("improved", "regressed", "inconclusive")
    )
    regressions = [
        c for c in required & set(by_id) if by_id[c]["status"] == "regressed"
    ]
    unknown = [c for c in guards if c in by_id and by_id[c]["status"] == "inconclusive"]
    accepted = not (missing or invalid or regressions) and all(
        by_id[c]["status"] == "improved" for c in targets
    )
    return {
        "decision_method": DECISION_METHOD,
        "measurement_policy": MEASUREMENT_POLICY,
        "accepted": accepted,
        "missing": missing,
        "invalid": invalid,
        "regressions": regressions,
        "unknown_guards": unknown,
        "guards_classified_nonregressed": not unknown
        and not invalid
        and not missing
        and not regressions,
        "guard_nonregression_proven": False,
    }  # Median point decisions are not statistical proofs.


def merge_cases(a_path, b_path, selected):
    a = {c["id"]: c for c in read(a_path)}
    b = {c["id"]: c for c in read(b_path)}
    result = []
    for key in selected:
        ac, bc = a[key], b[key]
        ai = {k: v for k, v in ac["args"].items() if not k.startswith("expected-")}
        bi = {k: v for k, v in bc["args"].items() if not k.startswith("expected-")}
        if ai != bi:
            raise ValueError("A/B case inputs or semantics differ")
        ar = ac["oracle_receipt"]
        br = bc["oracle_receipt"]
        result.append(
            {
                "id": key,
                "args": {
                    **ai,
                    "expected-a": ac["args"]["expected-a"],
                    "expected-b": bc["args"]["expected-b"],
                },
                "oracle_receipt": (ar if isinstance(ar, list) else [ar])
                + (br if isinstance(br, list) else [br]),
            }
        )
    return result


def scripts(root):
    bundled = Path(root) / "skill" / "skills" / "aprof" / "scripts"
    return bundled if bundled.is_dir() else SCRIPTS


def serial_tool_phase(function):
    """Independent agents may overlap; all compilation/capture/export shares one lease."""

    @wraps(function)
    def wrapped(*args, **kwargs):
        task = kwargs.get("task", args[-1] if args else None)
        lock_path = Path(task["device_lock"] + ".toolchain")
        lock_path.parent.mkdir(parents=True, exist_ok=True)
        with lock_path.open("a+") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            try:
                return function(*args, **kwargs)
            finally:
                fcntl.flock(lock, fcntl.LOCK_UN)

    return wrapped


@serial_tool_phase
def native(root, source, folder, task, *, built=None):
    if task.get("adapter") == "tensors-v3":
        from benchmark.execution import build, native_verify

        manifest = built or build(
            source, source, task["benchmark_task"], folder / "build"
        )
        native_verify(
            manifest,
            Path(task["prepared"]) / "prepared.json",
            folder / "correctness",
            task["device"],
            task["device_lock"],
        )
        return folder / "correctness"
    cli = scripts(root) / "correctness" / "native.py"
    if not cli.is_file():
        # Standalone FLOW tasks do not need the legacy run/skill directory layout.
        cli = SCRIPTS / "correctness/native.py"
    build_dir = Path(built).parent if built else folder / "build"
    if not built:
        command(
            [sys.executable, cli, "build", "--source", source, "--output", build_dir],
            folder / "build-command",
        )
    argv = [
        sys.executable,
        cli,
        "verify",
        "--source",
        source,
        "--build",
        build_dir,
        "--prepared",
        task["prepared"],
        "--output",
        folder / "correctness",
        "--device",
        task["device"],
        "--device-lock",
        task["device_lock"],
    ]
    if task.get("correctness_case_ids"):
        argv += ["--case-ids", ",".join(task["correctness_case_ids"])]
    command(argv, folder / "verify-command", timeout=3600)
    build_manifest = read(build_dir / "build-manifest.json")
    if digest(build_manifest["binary"]) != build_manifest["binary_sha256"]:
        raise ValueError("verified native binary changed")
    if any(
        digest(Path(source) / name) != sha
        for name, sha in build_manifest["source_files"].items()
    ):
        raise ValueError("native source no longer matches binary")
    results = read(folder / "correctness" / "results.json")
    if results["status"] != "passed":
        raise ValueError("independent correctness did not pass")
    bindings = folder / "correctness-bindings.json"
    current = files(folder / "correctness")
    if bindings.exists() and current != read(bindings):
        raise ValueError("correctness artifacts changed")
    if not bindings.exists():
        save(bindings, current)
    return folder / "correctness"


def native_from_flow(root, flow_root, folder, task):
    """Formal correctness consumes the frozen candidate and its verified O build."""
    import dpo_flow

    state, config, freeze, built = dpo_flow.generation_result(
        Path(flow_root) / "generation.json", include_build=True
    )
    return native(
        root,
        config["candidate"],
        Path(folder),
        task,
        built=dpo_flow.checked(built["manifest"]),
    )


@serial_tool_phase
def profile(root, source, folder, task):
    if task.get("adapter") == "tensors-v3":
        from benchmark.mechanism_profile import capture

        capture(
            folder / "build/build-manifest.json",
            Path(task["prepared"]) / "prepared.json",
            task["target_case_ids"][0],
            folder / "profile",
            task["device"],
            task["device_lock"],
        )
        return
    manifest = read(folder / "build" / "build-manifest.json")
    cli = scripts(root) / "profiling" / "capture.py"
    command(
        [
            sys.executable,
            cli,
            "--binary",
            manifest["binary"],
            "--source",
            source,
            "--prepared",
            task["prepared"],
            "--case-id",
            task["target_case_ids"][0],
            "--operator",
            task["operator"],
            "--output",
            folder / "profile",
            "--device",
            task["device"],
            "--device-lock",
            task["device_lock"],
        ],
        folder / "profile-command",
        timeout=1800,
    )


@serial_tool_phase
def measure(root, a_source, b_source, a_evidence, b_evidence, folder, task):
    module = scripts(root) / "measurement" / "paired_task"
    folder.mkdir(parents=True, exist_ok=True)
    if task.get("adapter") == "tensors-v3":
        from benchmark.execution import build, native_verify, paired_plan

        manifest = build(a_source, b_source, task["benchmark_task"], folder / "build")
        # These exact paired binaries, including every code copy, must pass.
        native_verify(
            manifest,
            Path(task["prepared"]) / "prepared.json",
            folder / "paired-native",
            task["device"],
            task["device_lock"],
        )
        plan = paired_plan(
            manifest,
            Path(task["prepared"]) / "prepared.json",
            [folder / "paired-native/correctness.json"],
            task["device"],
            task["device_lock"],
            task["exporter"],
            task.get("measurement_mode", "lean"),
            task.get("measurement_windows"),
        )
        save(folder / "plan.json", plan)
        return collect_measurement(module, folder)
    selected = list(dict.fromkeys(task["target_case_ids"] + task["guard_case_ids"]))
    cases = merge_cases(
        a_evidence / "paired-cases.json", b_evidence / "paired-cases.json", selected
    )
    case_path = folder / "cases.json"
    if case_path.exists() and read(case_path) != cases:
        raise ValueError("measurement case list changed on resume")
    save(case_path, cases)
    command(
        [
            sys.executable,
            module / "build.py",
            "--adapter",
            task["operator"],
            "--source-a",
            a_source,
            "--source-b",
            b_source,
            "--output-dir",
            folder / "build",
        ],
        folder / "build-command",
    )
    window_args = []
    if task.get("measurement_windows") is not None:
        save(folder / "case-windows.json", task["measurement_windows"])
        window_args = ["--case-windows", folder / "case-windows.json"]
    command(
        [
            sys.executable,
            module / "plan.py",
            "--build",
            folder / "build",
            "--cases",
            case_path,
            "--output",
            folder / "plan.json",
            "--device",
            task["device"],
            "--device-lock",
            task["device_lock"],
            "--exporter",
            task["exporter"],
            "--mode",
            task.get("measurement_mode", "lean"),
            *window_args,
        ],
        folder / "plan-command",
    )
    return collect_measurement(module, folder)


def collect_measurement(module, folder):
    resumed = (folder / "run").exists()
    command(
        [
            sys.executable,
            module / "compare.py",
            "run",
            "--plan",
            folder / "plan.json",
            "--output",
            folder / "run",
        ],
        folder / "run-command",
        timeout=3600,
    )
    result_path = folder / "run" / "results.json"
    results = read(result_path)
    if resumed:
        command(
            [
                sys.executable,
                folder / "run/collector/compare.py",
                "replay",
                folder / "run",
            ],
            folder / ("replay-check-" + str(time.time_ns())),
            timeout=3600,
        )
        results = read(result_path)
    if any(
        r.get("retry_recommended") and r.get("repeat_available")
        for r in results.values()
    ):
        command(
            [
                sys.executable,
                folder / "run" / "collector" / "compare.py",
                "repeat",
                folder / "run",
            ],
            folder / "repeat-command",
            timeout=3600,
        )
        results = read(result_path)
    return results


def initial_model(task):
    return f"""# 当前任务模型

## 任务条件与计算契约
算子：{task["operator"]}。范围：{task.get("contract", "以冻结任务和正确性集合为准")}。
目标：{task["target_case_ids"]}；保护：{task["guard_case_ids"]}。
环境：{task.get("environment", "由实际工具回执确认")}。

## 计算语义
根据源码和冻结 oracle 建模；不得改变输入输出、数值或属性契约。

## 执行过程
尚待阅读原始 kernel、tiling 及 host 调用。源码说明不等于运行观测。

## 硬件资源
实际平台能力、存储容量、可用并行资源需要从环境资料与观测确认。

## 映射与推进约束
明确元素到工作分片、工作到资源、数据到存储、依赖与复用条件；尚未完整实例化。

## 判断、预测与未知项
H-INIT：当前瓶颈未知。不得预设某个硬件管线或优化一定有效。
目标收益由独立 paired_task 的跨进程配对 log 中位数判定；这是点估计规则，不是区间显著性证明。机制解释由源码、profiler 和区分性干预检验。
"""


def initialize(task_path, root, allow_draft=False):
    task = read(task_path)
    if task.get("adapter") == "tensors-v3":
        from benchmark.contract import (
            checked,
            identity as object_identity,
            ram_path,
            ref,
            require,
            source_files,
            validate_task,
        )

        ram_path(root)
        require(
            all(
                k in task
                for k in ("benchmark_task", "benchmark_qualification", "round_coverage")
            ),
            "benchmark cold start requires task, qualification and round coverage receipts",
        )
        benchmark = validate_task(read(task["benchmark_task"]))
        package = read(Path(task["benchmark_task"]).parent / "package.json")
        qualification = read(checked(task["benchmark_qualification"]))
        from benchmark.oracles import oracle_identity

        require(
            qualification.get("oracle") == oracle_identity(),
            "benchmark qualification uses another oracle snapshot",
        )
        require(
            qualification.get("measurement_policy") == MEASUREMENT_POLICY,
            "benchmark qualification uses another measurement policy",
        )
        coverage = read(checked(task["round_coverage"]))
        require(
            package["task_sha256"] == object_identity(benchmark),
            "exported benchmark contract changed",
        )
        require(
            qualification["status"] == "ready"
            and qualification["task_sha256"] == package["qualified_task_sha256"],
            "benchmark is not ready",
        )
        require(
            package["qualification_receipt_sha256"]
            == task["benchmark_qualification"]["sha256"],
            "export belongs to another qualification",
        )
        require(
            object_identity(source_files(task["source"]))
            == package["source_sha256"]
            == qualification["sources"]["D"],
            "cold start source is not the qualified D",
        )
        require(
            coverage["rounds"][str(benchmark["round"])]["ready"] is True,
            "the complete required round must be ready before cold start",
        )
        require(
            any(
                r["task_id"] == benchmark["id"] and r["benchmark_status"] == "ready"
                for r in coverage["tasks"]
            ),
            "round coverage omits this task",
        )
        catalog_path = checked(coverage["catalog"])
        catalog = read(catalog_path)
        declared = next(
            t for t in catalog["required_tasks"] if t["id"] == benchmark["id"]
        )
        qualified_task = catalog_path.parent / declared["task"]
        require(
            object_identity(read(qualified_task))
            == declared["sha256"]
            == qualification["task_sha256"],
            "case freeze changed since round qualification",
        )
        require(
            task["operator"] == benchmark["operator"],
            "controller operator differs from benchmark",
        )
        require(
            task["target_case_ids"]
            == [c["id"] for c in benchmark["cases"] if c["role"] == "target"]
            and task["guard_case_ids"]
            == [c["id"] for c in benchmark["cases"] if c["role"] == "guard"],
            "controller changed frozen performance roles",
        )
        require(
            read(Path(task["prepared"]) / "prepared.json")["task_sha256"]
            == object_identity(benchmark),
            "controller inputs belong to another contract",
        )
        task["benchmark_bindings"] = [
            ref(task["benchmark_task"]),
            ref(Path(task["benchmark_task"]).parent / "package.json"),
            task["benchmark_qualification"],
            task["round_coverage"],
            coverage["catalog"],
            ref(qualified_task),
        ]
        task["allowed_source_paths"] = benchmark["allowed_source_paths"]
        task["independent_final_confirmation"] = True
    for key in (
        "operator",
        "source",
        "prepared",
        "target_case_ids",
        "guard_case_ids",
        "device_lock",
        "exporter",
    ):
        if key not in task:
            raise ValueError(f"task missing {key}")
    if not task["target_case_ids"] or set(task["target_case_ids"]) & set(
        task["guard_case_ids"]
    ):
        raise ValueError("nonempty targets and disjoint guards required")
    task = {
        "max_rounds": 3,
        "model": "gpt-6-astra",
        "reasoning_effort": "max",
        "memory_mode": "full",
        "device": 0,
        "independent_final_confirmation": False,
        **task,
    }
    if type(task["independent_final_confirmation"]) is not bool:
        raise ValueError("independent_final_confirmation must be boolean")
    if not 1 <= task["max_rounds"] <= 3 or task["memory_mode"] not in (
        "full",
        "no_judgment",
    ):
        raise ValueError("invalid round budget or memory mode")
    for key in ("source", "prepared", "device_lock", "exporter"):
        task[key] = str(Path(task[key]).resolve())
    release = RELEASE
    if not (release / "release.json").exists() and not allow_draft:
        raise ValueError(
            "freeze the release first; --allow-draft is only for recorded bootstrap qualification"
        )
    if (release / "release.json").exists():
        manifest = verify_release(release)
        task["release"] = {
            key: value
            for key, value in manifest.items()
            if key not in {"files", "changes_from_parent"}
        }
    root.mkdir(parents=True)
    shutil.copytree(
        release, root / "skill", ignore=shutil.ignore_patterns("__pycache__", ".git")
    )
    copy_source(task["source"], root / "baseline")
    task["skill_snapshot_sha256"] = identity(root / "skill")
    task["baseline_sha256"] = identity(root / "baseline")
    task["prepared_manifest_sha256"] = digest(Path(task["prepared"]) / "prepared.json")
    task["qualification_draft"] = allow_draft
    save(root / "task.json", task)
    if task.get("adapter") == "tensors-v3":
        save(
            root / "agent-task.json",
            {
                k: v
                for k, v in task.items()
                if k
                not in (
                    "benchmark_qualification",
                    "round_coverage",
                    "benchmark_bindings",
                )
            },
        )
    model = initial_model(task)
    (root / "initial-model.md").write_text(model)
    (root / "task-model.md").write_text(model)
    (root / "rounds").mkdir()
    save(
        root / "state.json",
        {
            "status": "initialized",
            "completed_rounds": [],
            "best_source": str(root / "baseline"),
            "best_source_sha256": task["baseline_sha256"],
            "task_sha256": digest(root / "task.json"),
            "best_evidence": str(root / "baseline-evidence" / "correctness"),
            "started_at": now(),
        },
    )
    memory.initialize(root)
    save(
        root / "baseline-source.json",
        {
            "source": str(root / "baseline"),
            "sha256": task["baseline_sha256"],
            "files": files(root / "baseline"),
        },
    )
    memory.register(root, "R0.source", root / "baseline-source.json")
    return task


def check_run_bindings(root, task, state):
    if digest(root / "task.json") != state["task_sha256"]:
        raise ValueError("frozen task configuration changed")
    if (
        identity(root / "skill") != task["skill_snapshot_sha256"]
        or identity(root / "baseline") != task["baseline_sha256"]
    ):
        raise ValueError("frozen skill or baseline changed")
    check_source_freezes(root)
    if (
        digest(Path(task["prepared"]) / "prepared.json")
        != task["prepared_manifest_sha256"]
    ):
        raise ValueError("prepared task manifest changed")
    if task.get("adapter") == "tensors-v3":
        from benchmark.contract import checked

        for item in task["benchmark_bindings"]:
            checked(item)


def read_completed_result(root):
    """Read only a completed result still bound to its task and delivered source."""
    root = Path(root).resolve()
    state, task = read(root / "state.json"), read(root / "task.json")
    if state["status"] != "complete":
        raise ValueError("run has no completed result")
    check_run_bindings(root, task, state)
    if (
        not state.get("result_sha256")
        or digest(root / "result.json") != state["result_sha256"]
    ):
        raise ValueError("completed result missing hash binding or changed")
    result = read(root / "result.json")
    final = result["final_confirmation"]
    if final["status"] in {"benefit_confirmed", "benefit_not_confirmed"}:
        ref = final.get("performance_results", {})
        expected = (
            root / "final-confirmation/run/results.json"
            if final.get("fresh_acquisition", True)
            else Path(result["selected_candidate"]).parent
            / "evidence/performance/run/results.json"
        )
        if not expected.is_relative_to(root):
            raise ValueError("performance results outside completed run")
        if ref.get("path") != str(expected) or ref.get("sha256") != digest(expected):
            raise ValueError(
                "final performance results missing hash binding or changed"
            )
    if identity(result["delivered_source"]) != result["delivered_source_sha256"]:
        raise ValueError("delivered source no longer matches completed result")
    return result


def run(task_path, output, resume=False, allow_draft=False):
    # This derivative has no automatic enforced transport. Fail before baseline
    # tools, copying a run, or counting disabled stages as failed candidates.
    raise RuntimeError(
        "automatic run transport unavailable: use dpo_flow.py with an authorized host controller; see dpo/FLOW.md"
    )


def _legacy_run(task_path, output, resume=False, allow_draft=False):
    root = Path(output).resolve()
    if resume and not root.exists():
        raise ValueError("no run to resume")
    if resume and not (root / "memory/format.json").exists():
        raise ValueError(
            "legacy run requires its original controller; memory format is not migrated implicitly"
        )
    task = (
        read(root / "task.json") if resume else initialize(task_path, root, allow_draft)
    )
    state = read(root / "state.json")
    if state["status"] == "complete":
        return read_completed_result(root)
    check_run_bindings(root, task, state)
    baseline_folder = root / "baseline-evidence"
    baseline_evidence = native(root, root / "baseline", baseline_folder, task)
    try:
        profile(root, root / "baseline", baseline_folder, task)
    except RuntimeError as exc:
        save(
            baseline_folder / "profile-unavailable.json",
            {"error": str(exc), "interpretation": "mechanism remains unknown"},
        )
    memory.register_observations(root, "R0", baseline_folder)
    state["status"] = "optimizing"
    save(root / "state.json", state)
    for number in range(1, task["max_rounds"] + 1):
        rid = f"R{number:02d}"
        if rid in state["completed_rounds"]:
            continue
        rd = root / "rounds" / rid
        rd.mkdir(exist_ok=True)
        if not (rd / "start.json").exists():
            save(
                rd / "start.json",
                {
                    "incumbent_source": state["best_source"],
                    "incumbent_sha256": identity(state["best_source"]),
                    "incumbent_evidence": state["best_evidence"],
                    "started_at": now(),
                },
            )
            copy_source(state["best_source"], rd / "candidate")
        start = read(rd / "start.json")
        if (rd / "outcome.json").exists():
            outcome = read(rd / "outcome.json")
            checked = read(rd / "evaluation-receipt.json")
            if checked != {
                "outcome_sha256": digest(rd / "outcome.json"),
                "candidate_sha256": identity(rd / "candidate"),
            }:
                raise ValueError("completed evaluation changed before resume")
        else:
            outcome = evaluate_round(root, rd, task, state, start)
            save(rd / "outcome.json", outcome)
            save(
                rd / "evaluation-receipt.json",
                {
                    "outcome_sha256": digest(rd / "outcome.json"),
                    "candidate_sha256": identity(rd / "candidate"),
                },
            )
        memory.feedback(root, rd, outcome, identity(rd / "candidate"))
        try:
            saved_stage(root, rd, "review", task, state)
        except ExternalStagePending:
            raise
        except (RuntimeError, ValueError, FileNotFoundError) as exc:
            save(
                rd / "review-error.json",
                {
                    "error": str(exc),
                    "interpretation": "review incomplete; prior judgments are not claimed corrected",
                },
            )
        if outcome["accepted"]:
            state["best_source"] = str(rd / "candidate")
            state["best_source_sha256"] = identity(rd / "candidate")
            state["best_evidence"] = str(rd / "evidence" / "correctness")
            state["best_measurement"] = {
                "path": outcome["performance_results"],
                "sha256": outcome["performance_results_sha256"],
                "baseline": start["incumbent_source"],
            }
        state["completed_rounds"].append(rid)
        memory.finish(root, rd, task, state)
        memory.tables(root, task, state)
        save(root / "state.json", state)
        print(
            json.dumps(
                {
                    "round": rid,
                    "status": outcome["status"],
                    "accepted": outcome["accepted"],
                    "best_source": state["best_source"],
                    "feedback": str(rd / "feedback.json"),
                },
                ensure_ascii=False,
            ),
            flush=True,
        )
    return finalize(root, task, state, baseline_evidence, resume)


def evaluate_round(root, rd, task, state, start):
    rid = rd.name
    outcome = {
        "round": rid,
        "accepted": False,
        "source": str(rd / "candidate"),
        "status": "attempt_started",
    }
    try:
        for phase in ("D", "P", "O"):
            response = saved_stage(root, rd, phase, task, state)
            if phase == "P":
                contract = {
                    "round": rid,
                    "recorded_before_implementation": now(),
                    "incumbent_sha256": identity(start["incumbent_source"]),
                    "hypothesis_id": response["hypothesis_id"],
                    "decision": response["decision"],
                    "predictions": response["predictions"],
                    "refutation_conditions": response["refutation_conditions"],
                    "evidence": response["evidence"],
                }
                if not (rd / "contract.json").exists():
                    save(rd / "contract.json", contract)
                elif {
                    k: v
                    for k, v in read(rd / "contract.json").items()
                    if k != "recorded_before_implementation"
                } != {
                    k: v
                    for k, v in contract.items()
                    if k != "recorded_before_implementation"
                }:
                    raise ValueError("recorded prediction contract changed")
        before_files, after_files = (
            files(start["incumbent_source"]),
            files(rd / "candidate"),
        )
        changes = sorted(
            k
            for k in before_files.keys() | after_files.keys()
            if before_files.get(k) != after_files.get(k)
        )
        from benchmark.contract import validate_changes

        validate_changes(
            before_files, after_files, task.get("allowed_source_paths", ["op_kernel/"])
        )
        frozen = {
            "files": after_files,
            "changed_files": changes,
            "sha256": identity(rd / "candidate"),
        }
        if (rd / "source-freeze.json").exists():
            if read(rd / "source-freeze.json") != frozen:
                raise ValueError("candidate differs from source freeze")
        else:
            save(rd / "source-freeze.json", frozen)
        evidence = native(root, rd / "candidate", rd / "evidence", task)
        try:
            profile(root, rd / "candidate", rd / "evidence", task)
        except RuntimeError as exc:
            save(
                rd / "evidence" / "profile-unavailable.json",
                {"error": str(exc), "interpretation": "mechanism remains unknown"},
            )
        results = measure(
            root,
            Path(start["incumbent_source"]),
            rd / "candidate",
            Path(start["incumbent_evidence"]),
            evidence,
            rd / "evidence" / "performance",
            task,
        )
        outcome.update(
            status="measured",
            **acceptance(results, task["target_case_ids"], task["guard_case_ids"]),
        )
        outcome["performance_results"] = str(
            rd / "evidence" / "performance" / "run" / "results.json"
        )
        outcome["performance_results_sha256"] = digest(outcome["performance_results"])
    except ExternalStagePending:
        # A handoff is not an operator failure and consumes no candidate round.
        raise
    except (RuntimeError, ValueError, KeyError, FileNotFoundError) as exc:
        outcome.update(accepted=False, status="attempt_failed", error=str(exc))
    return outcome


def finalize(root, task, state, baseline_evidence, resume):
    selected = Path(state["best_source"])
    final = {"status": "no_confirmed_candidate", "accepted": False}
    if selected != root / "baseline":
        if not (root / "final-selection.json").exists():
            save(
                root / "final-selection.json",
                {
                    "source": str(selected),
                    "source_sha256": identity(selected),
                    "locked_at": now(),
                },
            )
        check_source_freezes(root)
        try:
            measured = state["best_measurement"]
            fresh_required = (
                task["independent_final_confirmation"]
                or Path(measured["baseline"]) != root / "baseline"
            )
            if fresh_required:
                fresh = native(root, selected, root / "final-correctness", task)
                results = measure(
                    root,
                    root / "baseline",
                    selected,
                    baseline_evidence,
                    fresh,
                    root / "final-confirmation",
                    {**task, "measurement_mode": "lean"},
                )
                final_results = root / "final-confirmation/run/results.json"
            else:
                final_results = Path(measured["path"])
                if digest(final_results) != measured["sha256"]:
                    raise ValueError("selected performance results changed")
                if resume:
                    command(
                        [
                            sys.executable,
                            final_results.parent / "collector/compare.py",
                            "replay",
                            final_results.parent,
                        ],
                        root / ("replay-selection-" + str(time.time_ns())),
                        timeout=3600,
                    )
                results = read(final_results)
            verdict = acceptance(
                results, task["target_case_ids"], task["guard_case_ids"]
            )
            final = {
                "status": "benefit_confirmed"
                if verdict["accepted"]
                else "benefit_not_confirmed",
                **verdict,
                "fresh_acquisition": fresh_required,
                "independent_final_confirmation": task[
                    "independent_final_confirmation"
                ],
            }
            final["performance_results"] = {
                "path": str(final_results),
                "sha256": digest(final_results),
            }
        except (RuntimeError, ValueError, KeyError, FileNotFoundError) as exc:
            final = {
                "status": "confirmation_failed",
                "accepted": False,
                "error": str(exc),
            }
    result = {
        "operator": task["operator"],
        "decision_method": DECISION_METHOD,
        "skill_snapshot_sha256": task["skill_snapshot_sha256"],
        "memory_mode": task["memory_mode"],
        "seed_id": task.get("seed_id", 1),
        "rounds": state["completed_rounds"],
        "selected_candidate": str(selected),
        "delivered_source": str(selected if final["accepted"] else root / "baseline"),
        "final_confirmation": final,
        "finished_at": now(),
    }
    result["delivered_source_sha256"] = identity(result["delivered_source"])
    save(root / "result.json", result)
    release = task.get("release", {})
    release_identity = (
        release.get("version")
        or release.get("aggregate_sha256")
        or "qualification draft"
    )
    lines = [
        f"# {task['operator']} 优化结果",
        "",
        f"最终收益确认：{final['accepted']}；状态：{final['status']}。",
        "",
        f"交付源码：{result['delivered_source']}",
        f"源码身份：{result['delivered_source_sha256']}",
        f"交付身份：{release_identity}；快照：{task['skill_snapshot_sha256']}",
        "",
        "## 任务条件",
        "",
        f"计算契约：{json.dumps(task.get('contract', {}), ensure_ascii=False)}",
        f"环境：{json.dumps(task.get('environment', {}), ensure_ascii=False)}",
        f"目标：{task['target_case_ids']}；保护：{task['guard_case_ids']}。",
        f"正确性范围：{task.get('correctness_case_ids', 'prepared 清单全部声明案例')}。",
        f"模型：{task['model']} / {task['reasoning_effort']}；记忆模式：{task['memory_mode']}；重复编号：{task.get('seed_id', 1)}。",
        "",
        "## 候选与反馈",
        "",
        "| 轮次 | 实际结果 | 采纳 | 证据与修订 |",
        "|---|---|---|---|",
    ]
    for rid in state["completed_rounds"]:
        outcome = read(root / "rounds" / rid / "outcome.json")
        lines.append(
            f"| {rid} | {outcome['status']} | {outcome['accepted']} | rounds/{rid}/outcome.json、learning.md、contract.json |"
        )
    lines += [
        "",
        "## 交付前性能判定",
        "",
        json.dumps(final, ensure_ascii=False, indent=2),
        "",
        "性能使用 5 个新进程，必要时仅异常 case 追加 5 个并合并全部样本。日常任务可复用选定候选对原始基线的有效测量；若此前只比较过非原始 incumbent，补一次对原始基线的测量。预先声明的正式独立验收使用同一协议的新采样。是否重采及实际证据路径见 performance_results。improved 是质量通过后的中位数分类，不表示区间显著性证明。",
        "保护项 inconclusive 不表示已经证明无回退；无最终收益确认时交付基线，探索代码仍保留。",
        "",
        "## 理解修订与边界",
        "",
        "最终命题和未知项见 task-model.md；逐轮预测、冲突与修订见 contract.json 和 learning.md。未完成轮末评估的轮次明确保留 review-error.json，不能宣称已纠错。",
        "机制观测只采集首个目标 case，不能据此推及所有保护 case。机制解释与收益判定分别保留。",
        "no_judgment 控制显式提供的跨轮解释，不构成文件系统隔离；原始 agent 事件保留以供审计。",
    ]
    (root / "result.md").write_text("\n".join(lines) + "\n")
    state.update(
        status="complete", finished_at=now(), result_sha256=digest(root / "result.json")
    )
    save(root / "state.json", state)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("run")
    p.add_argument("--task", required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--resume", action="store_true")
    p.add_argument(
        "--allow-draft",
        action="store_true",
        help="recorded bootstrap qualification only",
    )
    sub.add_parser("verify-release", help="Verify the installed AProf package hashes")
    p = sub.add_parser("report")
    p.add_argument("run_dir")
    p = sub.add_parser(
        "memory-schema",
        help="Print the response schema for one stage without running a model or device",
    )
    p.add_argument("--phase", choices=tuple(memory.PHASES), required=True)
    p.add_argument(
        "--purpose",
        choices=("diagnosis", "decision", "feasibility", "implementation", "review"),
    )
    p = sub.add_parser(
        "build-candidate",
        help="Complete compilation and link inside the active O stage",
    )
    p.add_argument("--flow", required=True)
    p.add_argument("--output")
    p = sub.add_parser(
        "verify-candidate",
        help="Reuse the source/config-bound O build for formal correctness",
    )
    p.add_argument("--flow", required=True)
    p.add_argument("--root", required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--task", required=True)
    p = sub.add_parser(
        "propose",
        help="Generate C from a public ABI-v3 D package; evaluator owns correctness/mechanism/S-C acceptance",
    )
    p.add_argument("--package", required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--model", default="gpt-6-astra")
    p.add_argument("--reasoning-effort", default="max")
    p.add_argument("--iteration", type=int, default=1)
    p.add_argument(
        "--agent-backend",
        choices=("codex_exec", "host_collaboration", "host_collaboration_audited"),
        default="codex_exec",
    )
    p.add_argument("--resume", action="store_true")
    args = parser.parse_args()
    if args.action == "verify-release":
        manifest = verify_release(RELEASE)
        result = {
            "files": len(manifest["files"]),
            "aggregate_sha256": manifest["aggregate_sha256"],
        }
    elif args.action == "memory-schema":
        result = memory.response_schema(args.phase, args.purpose)
    elif args.action == "build-candidate":
        import dpo_flow

        result = dpo_flow.build_candidate(args.flow, args.output)
    elif args.action == "verify-candidate":
        result = {
            "correctness": str(
                native_from_flow(
                    Path(args.root), args.flow, args.output, read(args.task)
                )
            )
        }
    elif args.action == "propose":
        from benchmark.proposal import propose

        result = propose(
            args.package,
            args.output,
            args.model,
            args.reasoning_effort,
            args.iteration,
            args.agent_backend,
            args.resume,
        )
    else:
        result = (
            run(args.task, args.output, args.resume, args.allow_draft)
            if args.action == "run"
            else read_completed_result(args.run_dir)
        )
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Hardened proposal inputs; no unverified transport can generate an accepted receipt."""

from pathlib import Path
import shutil
from .contract import checked, identity, ram_path, read, require, save, source_files
from .hardened import validate_package


def prepare_inputs(package):
    # D_clean is a new source, bound to its public manifest, never old D qualification.
    binding = validate_package(package)
    require(
        identity(source_files(Path(package) / "source")) == binding["baseline_sha256"],
        "baseline source changed",
    )
    return binding


def verify_generation(binding, snapshot, task_sha256, source_d, source_c):
    require(
        isinstance(binding, dict), "isolation_unverified: missing audited generation"
    )
    import run_task as controller

    receipt = read(checked(binding))
    require(
        receipt.get("mode") == "audited_full_access_not_strict"
        and receipt.get("strict_cold_start_eligible") is False,
        "isolation_unverified: no strict transport is installed",
    )
    require(
        receipt.get("status") == "candidate_ready"
        and receipt.get("fork_turns") == "none"
        and bool(receipt.get("agent_id")),
        "missing independent candidate generation",
    )
    require(
        receipt["snapshot_sha256"] == snapshot
        and controller.identity(receipt["skill_snapshot"]) == snapshot,
        "skill snapshot mismatch",
    )
    snapshot_dir = Path(receipt["skill_snapshot"])
    manifest = controller.verify_release(snapshot_dir)
    dpo_dir = controller.release_skill_dir(snapshot_dir, manifest) / "dpo"
    require(
        receipt["public_task_sha256"] == task_sha256
        and receipt["baseline_sha256"] == source_d
        and receipt["candidate_sha256"] == source_c,
        "public task/D_clean/candidate mismatch",
    )
    require(
        identity(source_files(receipt["candidate"])) == source_c,
        "locked candidate changed",
    )
    require(
        receipt["read_audit"]["status"] == "no_answer_access_observed"
        and receipt["read_audit"]["scope"] == "recorded_command_route_only",
        "missing scoped read audit",
    )
    for artifact in receipt["artifacts"]:
        checked(artifact)
    from dpo_flow import generation_result

    require(isinstance(receipt.get("dpo_flow"), dict), "missing completed DPO flow")
    flow_state = checked(receipt["dpo_flow"])
    require(
        flow_state.name in ("generation.json", "state.json"), "missing DPO flow state"
    )
    state, inputs, freeze = generation_result(flow_state)
    require(
        inputs["mode"] == "audited_full_access_not_strict",
        "benchmark generation requires delegated role contexts",
    )
    require(freeze["source_sha256"] == source_c, "DPO source freeze mismatch")
    require(
        inputs["source_sha256"] == source_d
        and identity(read(checked(inputs["inputs"]["task"]))) == task_sha256,
        "DPO task/baseline mismatch",
    )
    require(
        state["agents"]["O"] == receipt["agent_id"],
        "generation agent differs from DPO implementation",
    )
    for role, stage in controller.PHASES.items():
        require(
            inputs["instructions"][role]["sha256"]
            == controller.digest(dpo_dir / stage / "STAGE.md"),
            "DPO instructions differ from audited snapshot",
        )
    require(
        inputs["protocol"]["sha256"] == controller.digest(dpo_dir / "FLOW.md"),
        "DPO protocol mismatch",
    )
    return receipt


def propose(
    package,
    output,
    model,
    reasoning_effort,
    iteration=1,
    agent_backend="codex_exec",
    resume=False,
):
    binding = prepare_inputs(package)
    require(
        agent_backend == "host_collaboration_audited",
        "isolation_unverified: choose an explicitly authorized audited mode or install enforced transport",
    )
    import run_task as controller

    release = controller.RELEASE
    frozen = controller.verify_release(release)
    root = ram_path(output)
    require(
        not resume and not root.exists(),
        "use a fresh attempt directory; prior attempts remain immutable",
    )
    root.mkdir(parents=True)
    shutil.copytree(Path(package) / "source", root / "candidate")
    result = {
        **binding,
        "status": "inputs_pending",
        "release_version": frozen.get("version", frozen["aggregate_sha256"]),
        "snapshot_sha256": controller.identity(release),
        "release_aggregate_sha256": frozen["aggregate_sha256"],
        "optimization_iteration": iteration,
        "candidate": str(root / "candidate"),
        "model": model,
        "reasoning_effort": reasoning_effort,
        "mode": "audited_full_access_not_strict",
        "strict_cold_start_eligible": False,
        "dpo_entry": str(controller.SCRIPTS / "dpo_flow.py"),
        "dpo_protocol": str(controller.SKILL / "dpo" / "FLOW.md"),
        "required_inputs_before_agent_creation": ["task", "model", "baseline_evidence"],
        "required_artifacts": ["flow/generation.json", "flow/source-freeze.json"],
        "generation_status": "not_run",
        "validation_status": "not_run",
    }
    save(root / "proposal-input.json", result)
    return result

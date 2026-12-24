#!/usr/bin/env python3
# -*- coding: UTF-8 -*-
# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------
"""Offline regression tests for bundled diagnosis and verification behavior.

Run from the skill directory: python3 -m unittest discover -s tests
Synthetic projects exercise the real diagnosis pipeline. Verification tests
replay build evidence and exercise a real Python timeout without compiling;
they do not establish CANN or NPU
compatibility. Only the installed package, Python and PyYAML are required.
"""

import importlib
import importlib.util
import io
import json
import os
import sys
import tempfile
import unittest
from copy import deepcopy
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

_TESTS_DIR = Path(__file__).resolve().parent
if str(_TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(_TESTS_DIR))

from package_paths import resolve_roots  # noqa: E402

_, SKILL_ROOT = resolve_roots(__file__)
ENGINE_MODULES = SKILL_ROOT / "scripts" / "engine" / "harness/engine"
ENGINE_NAME = "harness.engine"


def load_bundled_engine():
    """Test the installed engine in a fresh process; reject a foreign import."""
    engine_root = SKILL_ROOT / "scripts/engine"
    loaded = sys.modules.get(ENGINE_NAME)
    if (
        loaded is not None
        and Path(loaded.__file__).resolve().parent != ENGINE_MODULES.resolve()
    ):
        raise RuntimeError("Run bundled behavior tests in a fresh process")
    sys.path.insert(0, str(engine_root))
    pipeline = importlib.import_module(ENGINE_NAME + ".diagnose_compile_failure")
    if Path(pipeline.__file__).resolve().parent != ENGINE_MODULES.resolve():
        raise RuntimeError("Behavior tests resolved a different engine")
    return pipeline


PIPELINE = load_bundled_engine()
VERIFY = PIPELINE.verify_runner
EVIDENCE = importlib.import_module(f"{ENGINE_NAME}.verification_evidence")


class DocumentedKnowledgeContractTest(unittest.TestCase):
    def test_probe_reports_link_to_existing_packaged_references(self):
        cause_tree = importlib.import_module(f"{ENGINE_NAME}.cause_tree")
        scenarios = (
            ("optimization_sensitive_or_compiler_limit", "probe_O0", "passed"),
            ("compiler_backend_after_preprocess", "probe_preprocess_only", "passed"),
            ("reproducible_compile_failure", "probe_direct_kernel_compile", "failed"),
        )
        for likely, probe, status in scenarios:
            with self.subTest(likely=likely):
                tree = cause_tree.build_cause_tree(
                    [],
                    category="compiler_internal",
                    phase="kernel_compile",
                    normalized={},
                    probes={
                        "interpretation": {"likely": likely},
                        "probes": [{"name": probe, "status": status}],
                    },
                )
                leaves = [
                    leaf for leaf in tree["leaves"] if leaf["kind"] == "compiler_probe"
                ]
                self.assertTrue(leaves)
                for leaf in leaves:
                    reference = (SKILL_ROOT / leaf["reference"]).resolve()
                    self.assertTrue(reference.is_relative_to(SKILL_ROOT.resolve()))
                    self.assertTrue(reference.is_file(), leaf["reference"])

    def test_version_statuses_match_documented_protocol(self):
        gate = importlib.import_module(f"{ENGINE_NAME}.version_gate")
        text = (SKILL_ROOT / "references/json-schemas.md").read_text(encoding="utf-8")
        for log, env, resolution, status in (
            (None, None, "unknown", "unknown"),
            ("8.0.RC1", None, "below_floor", "mismatch"),
            ("9.0.0", "9.1.0", "version_conflict", "mismatch"),
            ("9.2.0-beta.2", None, "supported", "match"),
        ):
            with self.subTest(log=log, env=env):
                value = gate.classify(log, env)
                self.assertEqual(
                    (value["resolution"], value["status"]), (resolution, status)
                )
                self.assertIn(f"`{resolution}`", text)
                self.assertIn(f"`{status}`", text)
        self.assertIn("requires_card_and_current_sdk_evidence", text)

    def test_symbol_query_documentation_does_not_advertise_retired_results(self):
        text = (SKILL_ROOT / "references/json-schemas.md").read_text(encoding="utf-8")
        self.assertIn("unexecuted_knowledge_request", text)
        self.assertIn("status=not_queried", text)
        for retired in ("api.query", "matching_symbol_count", "filtered_count"):
            self.assertNotIn(retired, text)


class TemporaryProjectTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="compile-debug-behavior-")
        self.addCleanup(temporary.cleanup)
        self.workspace = Path(temporary.name).resolve()
        self.project = self.workspace / "project"
        self.project.mkdir()

    def write_source(self, relative, content):
        path = self.project / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def source_snapshot(self):
        return {
            path.relative_to(self.project).as_posix(): path.read_bytes()
            for path in self.project.rglob("*")
            if path.is_file()
        }


class CommandEchoBehaviorTest(TemporaryProjectTest):
    def test_command_path_does_not_create_new_error_but_diagnostic_does(self):
        self.write_source("unit.cpp", "int value = 1;\n")
        before = EVIDENCE.failure_evidence(
            self.project,
            VERIFY.normalize_log_text("unit.cpp:1:5: error: unknown type name 'Value'"),
            target="Ascend910B1",
        )
        command = (
            "cd /work/build && /venv/bin/python /work/template-tools/compile_wrapper.py -- "
            "/sdk/bin/bisheng -c unit.cpp -o unit.o"
        )
        after = EVIDENCE.failure_evidence(
            self.project,
            VERIFY.normalize_log_text(command),
            target="Ascend910B1",
            status="passed",
        )
        self.assertEqual(after["issues"], [])
        self.assertEqual(EVIDENCE.compare_issues(before, after)["observed_new"], [])
        failed = EVIDENCE.failure_evidence(
            self.project,
            VERIFY.normalize_log_text(
                command
                + "\nunit.cpp:1:5: error: no matching function for call to 'Run'"
            ),
            target="Ascend910B1",
        )
        self.assertEqual(len(failed["issues"]), 1)
        self.assertEqual(
            EVIDENCE.compare_issues(before, failed)["observed_new"],
            [failed["issues"][0]["issue_id"]],
        )


class DiagnosisBehaviorTest(TemporaryProjectTest):
    def test_light_api_diagnostic_requests_knowledge_without_guessing_replacement(self):
        log = self.workspace / "api-failure.log"
        log.write_text(
            "kernel.cpp:3:4: error: no template named 'MatmulImpl' in namespace 'AscendC'; did you mean 'MulImpl'?\n",
            encoding="utf-8",
        )
        output = self.workspace / "diagnosis"
        with (
            patch.object(
                PIPELINE, "collect_context", side_effect=AssertionError("source read")
            ),
            patch.object(
                PIPELINE, "detect_cann", side_effect=AssertionError("environment probe")
            ),
            patch(
                "subprocess.run",
                side_effect=AssertionError("query or compiler execution"),
            ),
        ):
            bundle = PIPELINE.run_bundle(
                self.project, log, output, soc="Ascend950", context_mode="light"
            )
            result = PIPELINE.build_stdout_summary(output, bundle, "offline-api-test")
        self.assertIsNone(result["fast_path"])
        self.assertEqual(result["diagnostic_guidance"][0]["applicability"], "unknown")
        request = result["knowledge_requests"][0]
        self.assertEqual(request["skill"], "ascendc-api-knowledge-query")
        self.assertEqual(request["subject"], "MatmulImpl")
        self.assertEqual(request["target"], "Ascend950")
        self.assertEqual(request["status"], "not_queried")
        self.assertIsNone(request["platform"])
        self.assertFalse(result["verify"]["build_invoked"])

    def test_default_cli_parses_log_without_source_environment_or_build(self):
        log = self.workspace / "failure.log"
        log.write_text("unit.cpp:1:1: error: expected ';'\n", encoding="utf-8")
        output = self.workspace / "diagnosis"
        arguments = [
            "diagnose",
            "--project",
            str(self.project),
            "--build-log",
            str(log),
            "--out",
            str(output),
            "--json-stdout",
        ]
        with (
            patch.object(sys, "argv", arguments),
            patch.object(
                PIPELINE, "collect_context", side_effect=AssertionError("source read")
            ),
            patch.object(
                PIPELINE, "detect_cann", side_effect=AssertionError("environment probe")
            ),
            patch.object(VERIFY, "verify", side_effect=AssertionError("build")),
            redirect_stdout(io.StringIO()) as stream,
        ):
            self.assertEqual(PIPELINE.main(), 0)
        summary = json.loads(stream.getvalue())
        self.assertEqual(summary["context_mode"], "light")
        self.assertEqual(summary["observation_status"], "failed")
        diagnosis = json.loads((output / "diagnosis.json").read_text(encoding="utf-8"))
        self.assertEqual(diagnosis["coverage"]["source_files_read"], 0)
        self.assertFalse(diagnosis["coverage"]["build_invoked"])

    def diagnose(self, log_text):
        log = self.workspace / "build.log"
        log.write_text(log_text, encoding="utf-8")
        output = self.workspace / "diagnosis"
        before = self.source_snapshot()
        with (
            patch.object(
                PIPELINE,
                "detect_cann",
                return_value={
                    "found": False,
                    "install_dir": None,
                    "version": "unknown",
                },
            ),
            patch.object(PIPELINE, "collect_tools", return_value={}),
            patch.object(PIPELINE, "run_probes") as probes,
            patch.object(VERIFY, "verify") as verify,
            patch("subprocess.run", side_effect=AssertionError("Unexpected process")),
        ):
            files = PIPELINE.run_bundle(self.project, log, output, soc="Ascend910B1")
            summary = PIPELINE.build_stdout_summary(output, files, "offline-test")
        probes.assert_not_called()
        verify.assert_not_called()
        self.assertEqual(self.source_snapshot(), before)
        self.assertNotIn("verify", files)
        self.assertFalse(summary["verify"]["build_invoked"])
        self.assertFalse(summary["env"]["cann_found"])
        self.assertIsNone(summary["env"]["npu_devices"])
        self.assertEqual(summary["env"]["npu_probe_status"], "not_requested")
        self.assertTrue(summary["next_actions"])
        self.assertFalse(summary.get("requires_user_decision"))
        self.assertFalse(summary.get("blocked"))
        self.assertEqual(summary["top_suggestion"]["type"], "diagnostic_guidance")
        self.assertEqual(summary["top_suggestion"]["applicability"], "conditional")
        suggestions = json.loads(
            Path(files["patch_suggestions"]).read_text(encoding="utf-8")
        )["suggestions"]
        self.assertTrue(suggestions)
        self.assertTrue(all(item["patch"] == "" for item in suggestions))
        diagnosis = json.loads(Path(files["diagnosis"]).read_text(encoding="utf-8"))
        return summary, diagnosis

    def test_first_error_keeps_priority_over_candidate_note_and_later_error(self):
        self.write_source("src/compute.cpp", "void compute() { Transform(1, 2); }\n")
        summary, _ = self.diagnose(
            "src/compute.cpp:1:18: error: no matching function for call to 'Transform'\n"
            "void compute() { Transform(1, 2); }\n"
            "                 ^\n"
            "include/vector.h:20:1: note: candidate function template not viable: "
            "requires 3 arguments, but 2 were provided\n"
            "void Transform(int a, int b, int c);\n"
            "     ^\n"
            "src/compute.cpp:8:1: error: static assertion failed: unsupported architecture\n"
        )
        self.assertEqual(summary["category"], "template_error")
        self.assertEqual(
            summary["primary_error"]["message"],
            "no matching function for call to 'Transform'",
        )
        self.assertEqual(summary["primary_error"]["line"], 1)
        self.assertEqual(
            summary["diagnostic_facts"]["mechanism"]["value"],
            "overload_resolution_failure",
        )
        notes = summary["top_suggestion"]["compiler_notes"]
        self.assertTrue(
            any(note["declaration_symbol"] == "Transform" for note in notes)
        )
        self.assertTrue(
            all(note["binding"] == "same_diagnostic_block" for note in notes)
        )

    def test_undeclared_object_name_does_not_establish_tiling_or_sdk_ownership(self):
        for name in ("tiling", "regParams", "DataCopy"):
            with self.subTest(name=name):
                self.write_source(
                    "src/compute.cpp", f"void compute() {{ {name}.GetData(); }}\n"
                )
                summary, diagnosis = self.diagnose(
                    "src/compute.cpp:1:18: error: "
                    f"use of undeclared identifier '{name}'\n"
                )
                self.assertEqual(summary["category"], "unknown")
                self.assertEqual(diagnosis["classification_evidence"], [])
                facts = summary["diagnostic_facts"]
                self.assertEqual(facts["mechanism"]["value"], "undeclared_identifier")
                self.assertEqual(facts["sdk_association"]["status"], "not_established")
                self.assertIsNone(summary["root_cause_localization"])

    def test_missing_header_is_not_reclassified_as_opbuild_configuration(self):
        self.write_source("src/compute.cpp", '#include "missing.h"\n')
        for message in (
            "missing.h: No such file or directory",
            "'missing.h' file not found",
        ):
            for wrapper in (
                "",
                "CMake Error at /opt/tools/func.cmake:12 (message):\n"
                "  opbuild failed\n",
            ):
                with self.subTest(message=message, wrapper=bool(wrapper)):
                    summary, _ = self.diagnose(
                        f"src/compute.cpp:1:10: fatal error: {message}\n{wrapper}"
                    )
                    self.assertEqual(summary["category"], "header_missing")
                    self.assertEqual(summary["primary_error"]["message"], message)
                    self.assertEqual(summary["primary_error"]["line"], 1)

    def test_local_declaration_without_include_supplies_header_evidence(self):
        self.write_source("src/compute.cpp", "PacketShape plan;\n")
        self.write_source("include/contract.h", "struct PacketShape { int extent; };\n")
        summary, diagnosis = self.diagnose(
            "src/compute.cpp:1:1: error: unknown type name 'PacketShape'\n"
        )
        self.assertEqual(summary["category"], "header_missing")
        fact = diagnosis["classification_evidence"][0]
        self.assertEqual(fact["symbol"], "PacketShape")
        self.assertEqual(fact["declaration_file"], "include/contract.h")
        self.assertEqual(fact["declaration_line"], 1)
        self.assertTrue(fact["requires_include_configuration_check"])

    def test_included_declaration_does_not_supply_missing_include_evidence(self):
        self.write_source(
            "src/compute.cpp", '#include "../include/contract.h"\nPacketShape plan;\n'
        )
        self.write_source("include/contract.h", "struct PacketShape { int extent; };\n")
        summary, diagnosis = self.diagnose(
            "src/compute.cpp:2:1: error: unknown type name 'PacketShape'\n"
        )
        self.assertEqual(summary["category"], "unknown")
        self.assertEqual(diagnosis["classification_evidence"], [])

    def test_member_failure_localizes_owner_declaration_in_another_file(self):
        self.write_source("include/shape.hpp", "struct Shape {\n  int count;\n};\n")
        self.write_source(
            "src/compute.cpp",
            '#include "../include/shape.hpp"\n'
            "int compute(Shape shape) { return shape.extent; }\n",
        )
        summary, _ = self.diagnose(
            "src/compute.cpp:2:41: error: no member named 'extent' in 'Shape'\n"
        )
        self.assertEqual(
            Path(summary["primary_error"]["file"]),
            (self.project / "src/compute.cpp").resolve(),
        )
        location = summary["root_cause_localization"]
        self.assertEqual(location["root_file"], "include/shape.hpp")
        self.assertEqual(location["root_line"], 1)
        self.assertEqual(location["root_symbol"], "extent")
        self.assertEqual(location["method"], "member_owner_class_def_site")
        self.assertEqual(
            summary["diagnostic_facts"]["mechanism"]["value"], "member_lookup_failure"
        )


class VerificationBehaviorTest(TemporaryProjectTest):
    def setUp(self):
        super().setUp()
        self.source = self.write_source("compute.cpp", "int compute() { return 0; }\n")
        previous = EVIDENCE.failure_evidence(
            self.project,
            {"errors": [{"file": str(self.source), "message": "expected ';'"}]},
            target="Ascend910B1",
            build_target="device",
        )
        self.previous_path = self.workspace / "previous.json"
        self.previous_path.write_text(json.dumps(previous), encoding="utf-8")

    def passed_build(self):
        return {
            "status": "passed",
            "returncode": 0,
            "build_invoked": True,
            "expected_target": "device",
            "failure_evidence": EVIDENCE.failure_evidence(
                self.project, {}, status="passed"
            ),
            "compilation_evidence": {
                "status": "confirmed",
                "project_root": str(self.project),
                "architectures": ["2201"],
                "targets": ["device"],
                "required_sources": [str(self.source)],
                "records": [
                    {
                        "source": str(self.source),
                        "dependencies": [str(self.source)],
                        "architectures": ["2201"],
                        "target": "device",
                    }
                ],
            },
        }

    def test_cli_exception_keeps_false_true_or_unknown_dispatch_evidence(self):
        for index, dispatched in enumerate((False, True, None)):
            with self.subTest(dispatched=dispatched):
                output = self.workspace / f"exception-{index}.json"
                checkpoint = self.workspace / f"checkpoint-{index}"
                error = OSError("controlled verification failure")
                error.verification_failure = {
                    "directory": str(checkpoint),
                    "build_invoked": dispatched,
                    "executions": [],
                    "new_build_invoked": False,
                }
                with (
                    patch.object(
                        sys,
                        "argv",
                        [
                            "verify",
                            "--case",
                            str(self.project),
                            "--json-out",
                            str(output),
                            "--recovery-dir",
                            str(checkpoint),
                        ],
                    ),
                    patch.object(VERIFY, "verify", side_effect=error),
                    redirect_stdout(io.StringIO()),
                ):
                    self.assertEqual(VERIFY.main(), 1)
                report = json.loads(output.read_text(encoding="utf-8"))
                self.assertIs(report["build_invoked"], dispatched)
                self.assertEqual(report["validation_scope"]["compile"], "unconfirmed")
                self.assertEqual(
                    report["transition"],
                    "verification_not_run"
                    if dispatched is False
                    else "verification_incomplete",
                )
                self.assertIn("error", report)

    def test_cli_completed_failed_build_keeps_its_failure_with_exit_zero(self):
        output = self.workspace / "failed-build.json"
        payload = {
            "transition": "compile_failure_remaining",
            "build_invoked": True,
            "after": {"returncode": 2},
            "validation_scope": {"compile": "failed"},
        }
        with (
            patch.object(
                sys,
                "argv",
                [
                    "verify",
                    "--case",
                    str(self.project),
                    "--json-out",
                    str(output),
                    "--recovery-dir",
                    str(self.workspace / "checkpoint"),
                ],
            ),
            patch.object(VERIFY, "verify", return_value=payload),
            redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(VERIFY.main(), 0)
        self.assertEqual(json.loads(output.read_text(encoding="utf-8")), payload)

    def replay_build(self, build, with_previous=True):
        """Replace execution only; use the public evidence/transition checks."""
        execution = {
            "before": deepcopy(build),
            "after": deepcopy(build),
            "build_invoked": True,
            "verify_mode": "in_place",
            "soc_used": "Ascend910B1",
        }
        with (
            patch.object(VERIFY, "_verify_impl", return_value=execution),
            patch.object(VERIFY, "_emit_verify_audit", return_value=None),
            patch("subprocess.run", side_effect=AssertionError("Unexpected process")),
        ):
            return VERIFY.verify(
                self.project,
                soc="Ascend910B1",
                previous_result=self.previous_path if with_previous else None,
            )

    def test_matched_failure_target_and_coverage_confirm_compile_repair(self):
        result = self.replay_build(self.passed_build())
        self.assertEqual(result["transition"], "compile_failure_fixed")
        self.assertEqual(result["target_validation"]["status"], "matched")
        self.assertEqual(
            result["target_validation"]["prior_failure_coverage"]["status"], "matched"
        )
        self.assertTrue(result["error_comparison"]["disappeared"])
        self.assertEqual(result["validation_scope"]["numerical"], "not_checked")

    def test_success_without_previous_failure_is_only_compile_passed(self):
        result = self.replay_build(self.passed_build(), with_previous=False)
        self.assertEqual(result["transition"], "compile_passed")
        self.assertEqual(result["error_comparison"]["status"], "unavailable")

    def test_unrelated_compiled_source_does_not_prove_previous_failure_fixed(self):
        helper = self.write_source("helper.cpp", "int helper() { return 0; }\n")
        build = self.passed_build()
        compilation = build["compilation_evidence"]
        compilation["required_sources"] = [str(helper)]
        compilation["records"][0].update(source=str(helper), dependencies=[str(helper)])
        result = self.replay_build(build)
        self.assertEqual(result["transition"], "compile_passed")
        self.assertEqual(result["target_validation"]["status"], "matched")
        coverage = result["target_validation"]["prior_failure_coverage"]
        self.assertEqual(coverage["status"], "unconfirmed")
        self.assertEqual(coverage["missing_files"], ["compute.cpp"])

    def test_wrong_architecture_or_missing_required_source_is_unconfirmed(self):
        for missing in ("architecture", "source"):
            with self.subTest(missing=missing):
                build = self.passed_build()
                record = build["compilation_evidence"]["records"][0]
                if missing == "architecture":
                    record["architectures"] = ["3510"]
                else:
                    record["dependencies"] = []
                result = self.replay_build(build)
                self.assertEqual(result["transition"], "case_not_reproducible")
                self.assertEqual(result["target_validation"]["status"], "unconfirmed")

    def test_success_for_a_different_build_target_does_not_confirm_repair(self):
        build = self.passed_build()
        build["expected_target"] = "another_device"
        compilation = build["compilation_evidence"]
        compilation["targets"] = ["another_device"]
        compilation["records"][0]["target"] = "another_device"
        result = self.replay_build(build)
        self.assertEqual(result["transition"], "compile_passed")
        comparison = result["error_comparison"]["build_target_comparison"]
        self.assertEqual(comparison["status"], "conflict")

    def test_timeout_preserves_partial_log_and_cannot_confirm_repair(self):
        log = self.workspace / "timeout.log"
        partial = "compute.cpp:1:1: error: expected ';'"
        # The durable executor uses a worker/Popen, so mocking subprocess.run
        # would never exercise timeout handling on the current engine.
        command = [
            sys.executable,
            "-u",
            "-c",
            "import time; print(" + repr(partial) + ", flush=True); time.sleep(60)",
        ]
        build = VERIFY._execute_build(command, self.project, log, 2, self.project)
        self.assertTrue(build["build_invoked"])
        self.assertEqual(build["status"], "interrupted")
        # The receipt names the durable worker log; the requested path is the
        # journal namespace and need not be the physical output file.
        self.assertIn(
            "error: expected ';'", Path(build["log_path"]).read_text(encoding="utf-8")
        )
        result = self.replay_build(build)
        self.assertEqual(result["transition"], "verification_interrupted")
        self.assertEqual(result["reason"], "timeout")

    def test_dry_run_never_compiles_or_confirms_repair(self):
        before = self.source_snapshot()
        with (
            patch.dict(
                os.environ,
                {"ACD_WORKSPACE_ROOT": str(self.workspace / "build-workspaces")},
            ),
            patch.object(VERIFY, "_run_build") as build,
            patch.object(VERIFY, "_emit_verify_audit", return_value=None),
            patch("subprocess.run", side_effect=AssertionError("Unexpected process")),
        ):
            result = VERIFY.verify(
                self.project,
                soc="Ascend910B1",
                previous_result=self.previous_path,
                dry_run=True,
            )
        build.assert_not_called()
        self.assertTrue(result["dry_run"])
        self.assertFalse(result["build_invoked"])
        self.assertEqual(result["transition"], "verification_not_run")
        self.assertEqual(self.source_snapshot(), before)


class WorkspaceHygieneBehaviorTest(TemporaryProjectTest):
    def setUp(self):
        super().setUp()
        self.collector = importlib.import_module(
            f"{ENGINE_NAME}.build_context_collector"
        )
        self.inspect_module = importlib.import_module(f"{ENGINE_NAME}.inspect_context")
        self.write_source("CMakeLists.txt", "project(demo)\n")
        self.write_source("unit.cpp", "int value = 0;\n")

    def test_git_directory_and_gitfile_keep_clean_workspace_complete(self):
        git_dir = self.project / ".git"
        (git_dir / "objects").mkdir(parents=True)
        (git_dir / "HEAD").write_text("ref: refs/heads/main\n", encoding="utf-8")
        (self.project / "build").mkdir()
        (self.project / "build" / "CMakeCache.txt").write_text("", encoding="utf-8")

        result = self.inspect_module.inspect(self.project, question="build")
        summary = self.inspect_module.summarize(result)
        hygiene = result["build"]["workspace_hygiene"]
        self.assertEqual(hygiene["status"], "clean")
        self.assertTrue(hygiene["scan_complete"])
        self.assertTrue(hygiene["clean_for_capture"])
        self.assertEqual(hygiene["ignored_paths"], [".git"])
        self.assertNotIn("truncation_reason", hygiene)
        self.assertFalse(
            any(
                gap.get("reason", "").startswith("workspace_hygiene_")
                for gap in result["evidence"]["gaps"]
            )
        )
        self.assertEqual(
            summary["workspace_hygiene"],
            {
                "status": "clean",
                "scan_complete": True,
                "clean_for_capture": True,
                "symlink_count": 0,
                "candidate_generated_count": 0,
            },
        )

        # Git worktrees store .git as a regular pointer file rather than a directory.
        (git_dir / "HEAD").unlink()
        (git_dir / "objects").rmdir()
        git_dir.rmdir()
        self.write_source(".git", "gitdir: /tmp/repo/.git/worktrees/demo\n")

        worktree_result = self.inspect_module.inspect(self.project, question="build")
        worktree_hygiene = worktree_result["build"]["workspace_hygiene"]
        self.assertEqual(worktree_hygiene["status"], "clean")
        self.assertTrue(worktree_hygiene["scan_complete"])
        self.assertTrue(worktree_hygiene["clean_for_capture"])
        self.assertEqual(worktree_hygiene["ignored_paths"], [".git"])
        self.assertNotIn("truncation_reason", worktree_hygiene)
        self.assertFalse(
            any(
                gap.get("reason", "").startswith("workspace_hygiene_")
                for gap in worktree_result["evidence"]["gaps"]
            )
        )

    def test_git_ignore_preserves_artifacts_symlinks_and_budget_truncation(self):
        (self.project / ".git").mkdir()
        (self.project / "build_out").mkdir()
        dirty = self.collector._workspace_hygiene(self.project)
        self.assertEqual(dirty["status"], "attention_required")
        self.assertTrue(dirty["scan_complete"])
        self.assertFalse(dirty["clean_for_capture"])
        self.assertEqual(dirty["ignored_paths"], [".git"])
        self.assertIn("build_out", dirty["candidate_generated_paths"])

        (self.project / "build_out").rmdir()
        # Keep root entry count (4: .git, CMakeLists.txt, src, unit.cpp) below max_entries
        # so .git is scanned deterministically regardless of filesystem scandir order.
        for idx in range(4):
            self.write_source(f"src/extra_{idx}.cpp", "int x = 1;\n")
        truncated = self.collector._workspace_hygiene(self.project, max_entries=5)
        self.assertEqual(truncated["status"], "incomplete")
        self.assertFalse(truncated["scan_complete"])
        self.assertIsNone(truncated["clean_for_capture"])
        self.assertEqual(truncated["ignored_paths"], [".git"])
        self.assertEqual(truncated["truncation_reason"], "entry_budget_exceeded")

        dir_truncated = self.collector._workspace_hygiene(self.project, max_dirs=1)
        self.assertEqual(dir_truncated["status"], "incomplete")
        self.assertFalse(dir_truncated["scan_complete"])
        self.assertIsNone(dir_truncated["clean_for_capture"])
        self.assertEqual(dir_truncated["ignored_paths"], [".git"])
        self.assertEqual(
            dir_truncated["truncation_reason"], "directory_budget_exceeded"
        )

        class _FakeGitLink:
            name = ".git"
            path = str(self.project / ".git")

            def is_symlink(self):
                return True

        class _FakeScandir:
            def __enter__(self):
                return iter([_FakeGitLink()])

            def __exit__(self, exc_type, exc, tb):
                return False

        with patch.object(self.collector.os, "scandir", lambda _p: _FakeScandir()):
            linked = self.collector._workspace_hygiene(self.project)
        self.assertEqual(linked["status"], "attention_required")
        self.assertTrue(linked["scan_complete"])
        self.assertFalse(linked["clean_for_capture"])
        self.assertEqual(linked["ignored_paths"], [])
        self.assertEqual(linked["symlinks_outside_build"], [".git"])

    def test_common_path_admission_and_streaming_hash(self):
        import hashlib
        from harness.engine import common

        src_file = self.write_source("src/kernel.cpp", "int main() { return 0; }\n")
        self.assertEqual(
            common.first_existing_dir(
                [src_file, self.project / "missing", self.project]
            ),
            self.project.resolve(),
        )
        self.assertEqual(
            common.file_sha256_streaming(src_file, chunk_size=7),
            hashlib.sha256(src_file.read_bytes()).hexdigest(),
        )
        for bad_chunk in (0, -4, False):
            with self.assertRaises(ValueError):
                common.file_sha256_streaming(src_file, chunk_size=bad_chunk)

        self.assertTrue(common.is_prohibited_case_path(["cases", "gold.json"]))
        self.assertTrue(common.is_prohibited_case_path(["private", "note.cpp"]))
        self.assertFalse(common.is_prohibited_case_path(["src", "kernel.cpp"]))

        gold_file = self.write_source("gold/answer.cpp", "int x = 1;\n")
        self.assertIsNone(common.resolve_project_source(gold_file, self.project))
        self.assertEqual(
            common.resolve_project_source("src/kernel.cpp", self.project),
            src_file.resolve(),
        )

        # Four-state readable path admission + uncollapsed `..` and restricted SDK subpaths
        st_ok, adm_ok = common.classify_readable_path(
            src_file, allowed_roots=(self.project,)
        )
        self.assertEqual(st_ok, "admitted")
        self.assertEqual(adm_ok, src_file.resolve())
        self.assertEqual(
            common.admit_readable_path(src_file, allowed_roots=(self.project,)),
            src_file.resolve(),
        )

        for absent_candidate in (
            self.project / "src" / "missing.cpp",
            self.project / "absent_dir" / ".." / "src" / "kernel.cpp",
            self.project / "src" / "kernel.cpp" / ".." / "kernel.cpp",
        ):
            st_abs, adm_abs = common.classify_readable_path(
                absent_candidate, allowed_roots=(self.project,)
            )
            self.assertEqual((st_abs, adm_abs), ("absent", None))

        st_gold, adm_gold = common.classify_readable_path(
            gold_file, allowed_roots=(self.project,)
        )
        self.assertEqual((st_gold, adm_gold), ("rejected", None))
        st_dir, adm_dir = common.classify_readable_path(
            self.project / "src", allowed_roots=(self.project,)
        )
        self.assertEqual((st_dir, adm_dir), ("rejected", None))

        sdk_root = self.project / "fake_sdk"
        sdk_pub = self.write_source("fake_sdk/include/pub.h", "#pragma once\n")
        sdk_priv = self.write_source("fake_sdk/opp/op_impl/priv.h", "#pragma once\n")
        sdk_vendor = self.write_source(
            "fake_sdk/opp/vendors/custom/op.h", "#pragma once\n"
        )
        self.assertEqual(
            common.classify_readable_path(sdk_pub, external_sdk_roots=(sdk_root,))[0],
            "admitted",
        )
        self.assertEqual(
            common.classify_readable_path(sdk_priv, external_sdk_roots=(sdk_root,))[0],
            "rejected",
        )
        # Overlapping allowed_roots + external_sdk_roots still enforces SDK prohibited subpaths
        self.assertEqual(
            common.classify_readable_path(
                sdk_priv,
                allowed_roots=(self.project,),
                external_sdk_roots=(sdk_root,),
            )[0],
            "rejected",
        )
        # Single-pass generator arguments must not be prematurely exhausted before scope/SDK checks
        self.assertEqual(
            common.classify_readable_path(
                src_file,
                allowed_roots=(r for r in (self.project,)),
            ),
            ("admitted", src_file.resolve()),
        )
        self.assertEqual(
            common.admit_readable_path(
                sdk_pub,
                external_sdk_roots=(r for r in (sdk_root,)),
            ),
            sdk_pub.resolve(),
        )
        for restricted_sdk_file in (sdk_priv, sdk_vendor):
            self.assertEqual(
                common.classify_readable_path(
                    restricted_sdk_file,
                    allowed_roots=(self.project,),
                    external_sdk_roots=(r for r in (sdk_root,)),
                ),
                ("rejected", None),
            )

        outside_dir = self.project / "outside_link_dir"
        outside_file = self.write_source("outside_link_dir/ext.h", "#pragma once\n")
        orig_is_link = common.is_link_or_junction
        with patch.object(
            common,
            "is_link_or_junction",
            side_effect=lambda p: Path(p) == outside_dir or orig_is_link(Path(p)),
        ):
            self.assertEqual(
                common.find_first_link_ancestor_top_down(outside_file),
                outside_dir.resolve(),
            )
            # Exiting an authorized SDK root via `..` must clear authorization and reject outside links.
            escaped = (
                str(sdk_root)
                + os.sep
                + ".."
                + os.sep
                + "outside_link_dir"
                + os.sep
                + "ext.h"
            )
            self.assertEqual(
                common.classify_readable_path(
                    escaped,
                    allowed_roots=(self.project,),
                    external_sdk_roots=(sdk_root,),
                ),
                ("rejected", None),
            )
            self.assertEqual(
                common.find_first_link_ancestor_top_down(
                    escaped,
                    authorized_link_roots=(r for r in (sdk_root,)),
                ),
                outside_dir.resolve(),
            )

        # Direct cross-root symlinks, consecutive symlinks, and cyclic symlinks / RuntimeError safety
        import contextlib
        import stat as stat_mod

        non_sdk_dir = self.project / "non_sdk_dir"
        non_sdk_dir.mkdir(parents=True, exist_ok=True)
        (sdk_root / "sub").mkdir(parents=True, exist_ok=True)

        @contextlib.contextmanager
        def virtual_symlinks(link_targets, loop_paths=()):
            norm_links = {
                os.path.normcase(os.path.abspath(os.fspath(k))): v
                for k, v in link_targets.items()
            }
            norm_loops = {
                os.path.normcase(os.path.abspath(os.fspath(p))) for p in loop_paths
            }
            orig_os_lstat = os.lstat
            orig_path_lstat = Path.lstat
            orig_readlink = os.readlink
            orig_resolve = Path.resolve
            orig_os_open_v = os.open
            orig_os_close_v = os.close
            fd_dir_map = {}

            def fake_stat_for(target_str):
                return os.stat_result(
                    (
                        stat_mod.S_IFLNK | 0o777,
                        0,
                        0,
                        1,
                        0,
                        0,
                        len(target_str),
                        0,
                        0,
                        0,
                    )
                )

            def fake_os_open_v(p, flags, *args, **kwargs):
                d_fd = kwargs.get("dir_fd")
                fd_out = orig_os_open_v(p, flags, *args, **kwargs)
                if getattr(os, "O_DIRECTORY", 0) and (flags & os.O_DIRECTORY):
                    if d_fd is not None and d_fd in fd_dir_map:
                        base_p = Path(
                            os.path.abspath(os.fspath(fd_dir_map[d_fd] / os.fspath(p)))
                        )
                    else:
                        base_p = Path(os.path.abspath(os.fspath(p)))
                    fd_dir_map[fd_out] = base_p
                return fd_out

            def fake_os_close_v(fd_num):
                fd_dir_map.pop(fd_num, None)
                return orig_os_close_v(fd_num)

            def fake_os_lstat(p, *args, **kwargs):
                key = os.path.normcase(os.path.abspath(os.fspath(p)))
                if key in norm_links and not args and not kwargs:
                    return fake_stat_for(norm_links[key])
                return orig_os_lstat(p, *args, **kwargs)

            def fake_path_lstat(self_p):
                key = os.path.normcase(os.path.abspath(os.fspath(self_p)))
                if key in norm_links:
                    return fake_stat_for(norm_links[key])
                return orig_path_lstat(self_p)

            def fake_readlink(p, *args, **kwargs):
                d_fd = kwargs.get("dir_fd")
                if d_fd is not None and d_fd in fd_dir_map:
                    cand_p = fd_dir_map[d_fd] / os.fspath(p)
                else:
                    cand_p = Path(os.fspath(p))
                key = os.path.normcase(os.path.abspath(os.fspath(cand_p)))
                if key in norm_links and not args:
                    return norm_links[key]
                return orig_readlink(p, *args, **kwargs)

            def fake_resolve(self_p, strict=False):
                key = os.path.normcase(os.path.abspath(os.fspath(self_p)))
                if key in norm_loops or any(
                    key.startswith(lp + os.sep) for lp in norm_loops
                ):
                    raise RuntimeError(f"Symlink loop from {self_p}")
                return orig_resolve(self_p, strict=strict)

            with (
                patch("os.open", side_effect=fake_os_open_v),
                patch("os.close", side_effect=fake_os_close_v),
                patch("os.lstat", side_effect=fake_os_lstat),
                patch.object(Path, "lstat", autospec=True, side_effect=fake_path_lstat),
                patch("os.readlink", side_effect=fake_readlink),
                patch.object(Path, "resolve", autospec=True, side_effect=fake_resolve),
            ):
                yield

        v_alias_rel = sdk_root / "alias_rel"
        v_alias_abs = sdk_root / "alias_abs"
        v_inner = non_sdk_dir / "inner_link"
        v_chain_out = sdk_root / "chain_out"
        v_bounce = non_sdk_dir / "bounce_back"
        v_chain_bounce = sdk_root / "chain_bounce"
        v_back_sdk = non_sdk_dir / "back_to_sdk"
        v_bad_slash = sdk_root / "bad_slash"
        v_bad_dot = sdk_root / "bad_dot"
        v_in_c1 = sdk_root / "in_chain1"
        v_in_c2 = sdk_root / "sub" / "in_chain2"
        v_loop_a = self.project / "loop_a"
        v_loop_b = self.project / "loop_b"
        v_sdk_loop_a = sdk_root / "sdk_loop_a"
        v_sdk_loop_b = sdk_root / "sdk_loop_b"
        v_loop_root = self.project / "loop_sdk_root"
        sdk_pub_resolved = sdk_pub.resolve()
        src_file_resolved = src_file.resolve()
        project_resolved = self.project.resolve()

        # Trailing `/` or `/.` on a regular file is ENOTDIR (`absent` in classify_readable_path)
        for non_dir_tail in (
            str(src_file) + os.sep,
            str(src_file) + os.sep + ".",
        ):
            self.assertEqual(
                common.classify_readable_path(
                    non_dir_tail, allowed_roots=(self.project,)
                ),
                ("absent", None),
            )
            self.assertIsNotNone(common.find_first_link_ancestor_top_down(non_dir_tail))
        self.assertIsNone(
            common.find_first_link_ancestor_top_down(
                str(self.project / "missing_out_dir") + os.sep
            )
        )

        with virtual_symlinks(
            {
                v_alias_rel: "../non_sdk_dir",
                v_alias_abs: str(non_sdk_dir),
                v_inner: str(src_file),
                v_chain_out: "../non_sdk_dir/inner_link",
                v_bounce: str(sdk_pub),
                v_chain_bounce: "../non_sdk_dir/bounce_back",
                v_back_sdk: str(sdk_root),
                v_bad_slash: "include/pub.h/",
                v_bad_dot: "include/pub.h/.",
                v_in_c1: "sub/in_chain2",
                v_in_c2: "../include/pub.h",
                v_loop_a: "loop_b",
                v_loop_b: "loop_a",
                v_sdk_loop_a: "sdk_loop_b",
                v_sdk_loop_b: "sdk_loop_a",
                v_loop_root: "loop_sdk_root",
            },
            loop_paths=(v_loop_a, v_loop_b, v_sdk_loop_a, v_sdk_loop_b, v_loop_root),
        ):
            # Direct unauthorized symlink vs accessing it through an authorized SDK symlink pointing outside SDK
            for cross_candidate in (
                v_inner,
                v_alias_rel / "inner_link",
                v_alias_abs / "inner_link",
                v_chain_out,
            ):
                self.assertEqual(
                    common.classify_readable_path(
                        cross_candidate,
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
                self.assertEqual(
                    common.find_first_link_ancestor_top_down(
                        cross_candidate,
                        authorized_link_roots=(sdk_root,),
                    ),
                    v_inner,
                )

            # Consecutive symlink or cross-root bounce back into SDK (even targeting exact SDK root) is rejected
            for bounce_cand, expected_bad in (
                (v_chain_bounce, v_bounce),
                (v_alias_rel / "back_to_sdk" / "include" / "pub.h", v_back_sdk),
                (
                    str(sdk_root)
                    + os.sep
                    + ".."
                    + os.sep
                    + "non_sdk_dir"
                    + os.sep
                    + "back_to_sdk"
                    + os.sep
                    + "include"
                    + os.sep
                    + "pub.h",
                    v_back_sdk,
                ),
            ):
                self.assertEqual(
                    common.classify_readable_path(
                        bounce_cand,
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
                self.assertEqual(
                    common.find_first_link_ancestor_top_down(
                        bounce_cand,
                        authorized_link_roots=(sdk_root,),
                    ),
                    expected_bad,
                )

            # Symlinks inside SDK enforcing directory semantics on a regular file (`pub.h/` or `pub.h/.`) fail closed
            for bad_dir_link in (v_bad_slash, v_bad_dot):
                self.assertEqual(
                    common.classify_readable_path(
                        bad_dir_link,
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
                self.assertEqual(
                    common.find_first_link_ancestor_top_down(
                        bad_dir_link,
                        authorized_link_roots=(sdk_root,),
                    ),
                    bad_dir_link,
                )

            # Consecutive symlinks staying inside the authorized SDK root remain admitted
            self.assertEqual(
                common.classify_readable_path(
                    v_in_c1,
                    external_sdk_roots=(sdk_root,),
                ),
                ("admitted", sdk_pub_resolved),
            )
            self.assertIsNone(
                common.find_first_link_ancestor_top_down(
                    v_in_c1,
                    authorized_link_roots=(sdk_root,),
                )
            )

            # Cyclic symlinks raising RuntimeError (outside SDK, inside SDK, and as configured roots) fail closed
            for cyclic_cand in (v_loop_a, v_loop_a / "x.cpp", v_sdk_loop_a):
                self.assertEqual(
                    common.classify_readable_path(
                        cyclic_cand,
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
                self.assertIsNotNone(
                    common.find_first_link_ancestor_top_down(
                        cyclic_cand,
                        authorized_link_roots=(sdk_root,),
                    )
                )

            self.assertEqual(
                common.classify_readable_path(
                    src_file,
                    allowed_roots=(self.project, v_loop_root),
                    external_sdk_roots=(v_loop_root,),
                ),
                ("admitted", src_file_resolved),
            )
            self.assertEqual(
                common.classify_readable_path(
                    v_loop_root / "pub.h",
                    allowed_roots=(self.project,),
                    external_sdk_roots=(v_loop_root,),
                ),
                ("rejected", None),
            )
            self.assertIsNotNone(
                common.find_first_link_ancestor_top_down(
                    v_loop_root / "pub.h",
                    authorized_link_roots=(v_loop_root,),
                )
            )
            self.assertIsNone(
                common.resolve_project_source("src/kernel.cpp", v_loop_root)
            )
            self.assertEqual(
                common.first_existing_dir([v_loop_root, self.project]),
                project_resolved,
            )

        # Unreadable reparse point inside SDK (`os.readlink` raising EINVAL) fails closed instead of multi-hop resolve
        import errno as errno_mod

        opaque_reparse = sdk_root / "sub"
        orig_readlink_fn = os.readlink
        with (
            patch.object(
                common,
                "is_link_or_junction",
                side_effect=lambda p: Path(p) == opaque_reparse
                or orig_is_link(Path(p)),
            ),
            patch(
                "os.readlink",
                side_effect=lambda p, *a, **kw: (_ for _ in ()).throw(
                    OSError(errno_mod.EINVAL, "unreadable reparse")
                )
                if (Path(p) == opaque_reparse or Path(p).name == opaque_reparse.name)
                else orig_readlink_fn(p, *a, **kw),
            ),
        ):
            self.assertEqual(
                common.classify_readable_path(
                    opaque_reparse / "any.h",
                    allowed_roots=(self.project,),
                    external_sdk_roots=(sdk_root,),
                ),
                ("rejected", None),
            )
            self.assertEqual(
                common.find_first_link_ancestor_top_down(
                    opaque_reparse / "any.h",
                    authorized_link_roots=(sdk_root,),
                ),
                opaque_reparse,
            )

        # Real OS filesystem symlinks (POSIX / privileged Windows) or NTFS junctions (unprivileged Windows)
        real_os_symlinks_ok = False
        r_inner = non_sdk_dir / "real_inner_link"
        try:
            os.symlink(src_file, r_inner)
            real_os_symlinks_ok = True
        except OSError:
            real_os_symlinks_ok = False

        if real_os_symlinks_ok:
            r_alias = sdk_root / "real_alias"
            r_chain_out = sdk_root / "real_chain_out"
            r_in_c1 = sdk_root / "real_in_c1"
            r_in_c2 = sdk_root / "sub" / "real_in_c2"
            r_loop_a = self.project / "real_loop_a"
            r_loop_b = self.project / "real_loop_b"
            os.symlink(non_sdk_dir, r_alias, target_is_directory=True)
            os.symlink(r_inner, r_chain_out)
            os.symlink("../include/pub.h", r_in_c2)
            os.symlink("sub/real_in_c2", r_in_c1)
            os.symlink("real_loop_b", r_loop_a)
            os.symlink("real_loop_a", r_loop_b)

            for bad_real in (r_inner, r_alias / "real_inner_link", r_chain_out):
                self.assertEqual(
                    common.classify_readable_path(
                        bad_real,
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
                self.assertIsNotNone(
                    common.find_first_link_ancestor_top_down(
                        bad_real,
                        authorized_link_roots=(sdk_root,),
                    )
                )
            self.assertEqual(
                common.classify_readable_path(
                    r_in_c1,
                    external_sdk_roots=(sdk_root,),
                ),
                ("admitted", sdk_pub.resolve()),
            )
            self.assertIsNone(
                common.find_first_link_ancestor_top_down(
                    r_in_c1,
                    authorized_link_roots=(sdk_root,),
                )
            )
            self.assertEqual(
                common.classify_readable_path(
                    r_loop_a / "x.cpp",
                    allowed_roots=(self.project,),
                    external_sdk_roots=(sdk_root,),
                ),
                ("rejected", None),
            )
            self.assertIsNotNone(
                common.find_first_link_ancestor_top_down(
                    r_loop_a / "x.cpp",
                    authorized_link_roots=(sdk_root,),
                )
            )
            self.assertEqual(
                common.classify_readable_path(
                    src_file,
                    allowed_roots=(self.project, r_loop_a),
                    external_sdk_roots=(r_loop_a,),
                ),
                ("admitted", src_file.resolve()),
            )
        elif os.name == "nt":
            import _winapi

            j_inner = non_sdk_dir / "junc_src"
            j_alias = sdk_root / "junc_non_sdk"
            j_chain_out = sdk_root / "junc_chain_out"
            j_in_c1 = sdk_root / "junc_in_c1"
            j_in_c2 = sdk_root / "sub" / "junc_in_c2"
            _winapi.CreateJunction(str(self.project / "src"), str(j_inner))
            _winapi.CreateJunction(str(non_sdk_dir), str(j_alias))
            _winapi.CreateJunction(str(j_inner), str(j_chain_out))
            _winapi.CreateJunction(str(sdk_root / "include"), str(j_in_c2))
            _winapi.CreateJunction(str(j_in_c2), str(j_in_c1))
            for bad_junc in (
                j_inner / "kernel.cpp",
                j_alias / "junc_src" / "kernel.cpp",
                j_chain_out / "kernel.cpp",
            ):
                self.assertEqual(
                    common.classify_readable_path(
                        bad_junc,
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
                self.assertIsNotNone(
                    common.find_first_link_ancestor_top_down(
                        bad_junc,
                        authorized_link_roots=(sdk_root,),
                    )
                )
            self.assertEqual(
                common.classify_readable_path(
                    j_in_c1 / "pub.h",
                    external_sdk_roots=(sdk_root,),
                ),
                ("admitted", sdk_pub.resolve()),
            )
            self.assertIsNone(
                common.find_first_link_ancestor_top_down(
                    j_in_c1 / "pub.h",
                    authorized_link_roots=(sdk_root,),
                )
            )

        # Embedded NUL byte paths fail closed without raising uncaught ValueError
        self.assertEqual(
            common.classify_readable_path(
                str(src_file) + "\x00tail", allowed_roots=(self.project,)
            ),
            ("rejected", None),
        )
        self.assertIsNotNone(
            common.find_first_link_ancestor_top_down(str(src_file) + "\x00tail")
        )
        self.assertIsNone(
            common.resolve_project_source("src/kernel.cpp\x00tail", self.project)
        )

        # Host ancestor directory named `private` (e.g. macOS `/private/var/...`) does not reject in-project files
        priv_anc_proj = self.project / "private" / "nested_workspace"
        priv_anc_src = self.write_source(
            "private/nested_workspace/src/op.cpp", "int ok = 1;\n"
        )
        priv_anc_leak = self.write_source(
            "private/nested_workspace/private/leak.h", "int bad = 1;\n"
        )
        self.assertEqual(
            common.resolve_project_source("src/op.cpp", priv_anc_proj),
            priv_anc_src.resolve(),
        )
        self.assertEqual(
            common.resolve_project_source(priv_anc_src, priv_anc_proj),
            priv_anc_src.resolve(),
        )
        self.assertEqual(
            common.classify_readable_path(priv_anc_src, allowed_roots=(priv_anc_proj,)),
            ("admitted", priv_anc_src.resolve()),
        )
        self.assertIsNone(
            common.resolve_project_source("private/leak.h", priv_anc_proj)
        )
        self.assertEqual(
            common.classify_readable_path(
                priv_anc_leak, allowed_roots=(priv_anc_proj,)
            ),
            ("rejected", None),
        )

        with patch.object(Path, "lstat", side_effect=PermissionError("denied")):
            self.assertEqual(
                common.classify_readable_path(src_file, allowed_roots=(self.project,)),
                ("inaccessible", None),
            )

        # Regular file where lstat/stat succeed but actual read open (`os.open`) fails with PermissionError -> `inaccessible`
        open_calls = []
        orig_os_open_fn = os.open

        def deny_os_open(p, flags, *args, **kwargs):
            if getattr(os, "O_DIRECTORY", 0) and (flags & os.O_DIRECTORY):
                return orig_os_open_fn(p, flags, *args, **kwargs)
            open_calls.append(Path(p))
            raise PermissionError(errno_mod.EACCES, "Permission denied", os.fspath(p))

        with patch("os.open", side_effect=deny_os_open):
            self.assertEqual(
                common.classify_readable_path(src_file, allowed_roots=(self.project,)),
                ("inaccessible", None),
            )
            self.assertIsNone(
                common.admit_readable_path(src_file, allowed_roots=(self.project,))
            )
            self.assertEqual(
                common.classify_readable_path(sdk_pub, external_sdk_roots=(sdk_root,)),
                ("inaccessible", None),
            )
            # Prohibited files are rejected BEFORE probing regular-file `os.open`
            before_count = len(open_calls)
            for forbidden_cand in (gold_file, sdk_priv):
                self.assertEqual(
                    common.classify_readable_path(
                        forbidden_cand,
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )
            self.assertEqual(len(open_calls), before_count)

        # Real OS unreadable regular-file probe: POSIX mode 000 (non-root or root privilege-drop via seteuid) and Windows exclusive handle
        unreadable_file = self.write_source("src/mode000.cpp", "int secret = 0;\n")
        if hasattr(os, "geteuid"):
            self.addCleanup(
                lambda: unreadable_file.exists() and os.chmod(unreadable_file, 0o600)
            )
            os.chmod(unreadable_file, 0o000)
            try:
                if os.geteuid() != 0:
                    self.assertGreater(unreadable_file.stat().st_size, 0)
                    self.assertEqual(
                        common.classify_readable_path(
                            unreadable_file, allowed_roots=(self.project,)
                        ),
                        ("inaccessible", None),
                    )
                    self.assertIsNone(
                        common.admit_readable_path(
                            unreadable_file, allowed_roots=(self.project,)
                        )
                    )
                elif hasattr(os, "seteuid"):
                    import shutil as shutil_mod

                    base_tmp = "/tmp" if Path("/tmp").is_dir() else str(self.workspace)
                    drop_dir = Path(
                        tempfile.mkdtemp(prefix="compile-debug-drop-", dir=base_tmp)
                    ).resolve()
                    self.addCleanup(shutil_mod.rmtree, drop_dir, True)
                    os.chmod(drop_dir, 0o755)
                    drop_file = drop_dir / "mode000.cpp"
                    drop_file.write_text("int secret = 0;\n", encoding="utf-8")
                    os.chmod(drop_file, 0o000)
                    dropped = False
                    try:
                        try:
                            os.seteuid(65534)
                            dropped = True
                        except PermissionError:
                            dropped = False
                        if dropped:
                            try:
                                st_drop = drop_file.stat()
                                can_traverse = True
                            except PermissionError:
                                can_traverse = False
                            if can_traverse:
                                self.assertGreater(st_drop.st_size, 0)
                                self.assertEqual(
                                    common.classify_readable_path(
                                        drop_file, allowed_roots=(drop_dir,)
                                    ),
                                    ("inaccessible", None),
                                )
                                self.assertIsNone(
                                    common.admit_readable_path(
                                        drop_file, allowed_roots=(drop_dir,)
                                    )
                                )
                    finally:
                        if dropped:
                            os.seteuid(0)
                        if drop_file.exists():
                            os.chmod(drop_file, 0o600)
            finally:
                os.chmod(unreadable_file, 0o600)
            self.assertEqual(
                common.classify_readable_path(
                    unreadable_file, allowed_roots=(self.project,)
                ),
                ("admitted", unreadable_file.resolve()),
            )
        elif os.name == "nt":
            import ctypes
            from ctypes import wintypes

            kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
            create_file_w = kernel32.CreateFileW
            create_file_w.argtypes = [
                wintypes.LPCWSTR,
                wintypes.DWORD,
                wintypes.DWORD,
                wintypes.LPVOID,
                wintypes.DWORD,
                wintypes.DWORD,
                wintypes.HANDLE,
            ]
            create_file_w.restype = wintypes.HANDLE
            close_handle = kernel32.CloseHandle
            close_handle.argtypes = [wintypes.HANDLE]
            close_handle.restype = wintypes.BOOL

            handle = create_file_w(
                str(unreadable_file),
                0x80000000,  # GENERIC_READ
                0,  # dwShareMode = 0 (exclusive, denies subsequent O_RDONLY open while stat succeeds)
                None,
                3,  # OPEN_EXISTING
                0,
                None,
            )
            self.assertNotEqual(handle, wintypes.HANDLE(-1).value)
            try:
                self.assertGreater(unreadable_file.stat().st_size, 0)
                self.assertEqual(
                    common.classify_readable_path(
                        unreadable_file, allowed_roots=(self.project,)
                    ),
                    ("inaccessible", None),
                )
                self.assertIsNone(
                    common.admit_readable_path(
                        unreadable_file, allowed_roots=(self.project,)
                    )
                )
            finally:
                close_handle(handle)
            self.assertEqual(
                common.classify_readable_path(
                    unreadable_file, allowed_roots=(self.project,)
                ),
                ("admitted", unreadable_file.resolve()),
            )

        # Same-fd TOCTOU-free admission + read/hash (`open_admitted_readable_fd`, `sha256_admitted_streaming`, `read_admitted_bytes`, `read_admitted_text`)
        expected_src_bytes = src_file.read_bytes()
        expected_src_sha = hashlib.sha256(expected_src_bytes).hexdigest()
        st_fd_adm, adm_path_fd, raw_fd = common.open_admitted_readable_fd(
            src_file, allowed_roots=(self.project,)
        )
        self.assertEqual(st_fd_adm, "admitted")
        self.assertEqual(adm_path_fd, src_file.resolve())
        self.assertIsInstance(raw_fd, int)
        self.assertEqual(
            common.file_sha256_streaming(raw_fd, chunk_size=5, close_fd=True),
            expected_src_sha,
        )
        with self.assertRaises(ValueError):
            common.file_sha256_streaming(-1)

        self.assertEqual(
            common.sha256_admitted_streaming(
                src_file, chunk_size=9, allowed_roots=(self.project,)
            ),
            ("admitted", src_file.resolve(), expected_src_sha),
        )
        self.assertEqual(
            common.sha256_admitted_streaming(gold_file, allowed_roots=(self.project,)),
            ("rejected", None, None),
        )
        self.assertEqual(
            common.read_admitted_bytes(
                src_file, max_bytes=1024, allowed_roots=(self.project,)
            ),
            ("admitted", src_file.resolve(), expected_src_bytes),
        )
        self.assertEqual(
            common.read_admitted_bytes(
                src_file, max_bytes=3, allowed_roots=(self.project,)
            ),
            ("rejected", None, None),
        )
        self.assertEqual(
            common.read_admitted_text(src_file, allowed_roots=(self.project,)),
            ("admitted", src_file.resolve(), expected_src_bytes.decode("utf-8")),
        )

        # Post-admission & mid-traversal parent-directory TOCTOU swap resistance
        race_sub = self.project / "race_sub"
        race_victim = self.write_source("race_sub/victim.cpp", "int safe_v = 42;\n")
        outside_evil_dir = self.workspace / "outside_evil_dir"
        outside_evil_dir.mkdir(parents=True, exist_ok=True)
        evil_victim = outside_evil_dir / "victim.cpp"
        evil_victim.write_text("int evil_outside = 999;\n", encoding="utf-8")
        safe_sha = hashlib.sha256(race_victim.read_bytes()).hexdigest()

        st_pin, adm_pin, pinned_fd = common.open_admitted_readable_fd(
            race_victim, allowed_roots=(self.project,)
        )
        self.assertEqual((st_pin, adm_pin), ("admitted", race_victim.resolve()))
        assert pinned_fd is not None
        try:
            if real_os_symlinks_ok:
                moved_sub = self.project / "race_sub_moved"
                os.rename(race_sub, moved_sub)
                try:
                    os.symlink(outside_evil_dir, race_sub, target_is_directory=True)
                    # Even after parent directory is swapped to an outside symlink, hashing the pinned fd reads the original file!
                    fd_consume = pinned_fd
                    pinned_fd = -1
                    self.assertEqual(
                        common.file_sha256_streaming(fd_consume, close_fd=True),
                        safe_sha,
                    )
                    # And a fresh admission on the swapped parent symlink is rejected!
                    self.assertEqual(
                        common.sha256_admitted_streaming(
                            race_victim, allowed_roots=(self.project,)
                        ),
                        ("rejected", None, None),
                    )
                finally:
                    if race_sub.is_symlink():
                        race_sub.unlink()
                    if moved_sub.exists():
                        os.rename(moved_sub, race_sub)
            else:
                fd_consume = pinned_fd
                pinned_fd = -1
                self.assertEqual(
                    common.file_sha256_streaming(fd_consume, close_fd=True),
                    safe_sha,
                )
        finally:
            if pinned_fd >= 0:
                os.close(pinned_fd)

        if real_os_symlinks_ok and common._POSIX_DIR_FD_SUPPORTED:
            mid_dir = self.project / "race_mid"
            mid_victim = self.write_source("race_mid/victim.cpp", "int mid_ok = 1;\n")
            mid_backup = self.project / "race_mid_moved"
            orig_path_lstat_race = Path.lstat
            swapped_flag = {"done": False}

            def swap_parent_during_leaf_lstat(self_p):
                res_st = orig_path_lstat_race(self_p)
                if not swapped_flag["done"] and Path(self_p) == mid_victim.resolve():
                    swapped_flag["done"] = True
                    os.rename(mid_dir, mid_backup)
                    os.symlink(outside_evil_dir, mid_dir, target_is_directory=True)
                return res_st

            try:
                with patch.object(
                    Path,
                    "lstat",
                    autospec=True,
                    side_effect=swap_parent_during_leaf_lstat,
                ):
                    st_mid, adm_mid, sha_mid = common.sha256_admitted_streaming(
                        mid_victim, allowed_roots=(self.project,)
                    )
                self.assertNotEqual(
                    sha_mid,
                    hashlib.sha256(evil_victim.read_bytes()).hexdigest(),
                )
                self.assertEqual((st_mid, adm_mid, sha_mid), ("rejected", None, None))
            finally:
                if mid_dir.is_symlink():
                    mid_dir.unlink()
                if mid_backup.exists():
                    os.rename(mid_backup, mid_dir)

        # POSIX cross-device mount (`st_dev`) & Linux `mountinfo` bind-mount boundary detection + `authorized_mount_roots`
        mnt_vol = self.project / "mounted_vol"
        mnt_src = self.write_source("mounted_vol/ext.cpp", "int mnt_v = 1;\n")
        mnt_vol_res = mnt_vol.resolve()
        mnt_src_res = mnt_src.resolve()
        orig_os_stat_m = os.stat
        orig_os_fstat_m = os.fstat
        real_mnt_vol_ino = mnt_vol_res.lstat().st_ino
        real_mnt_src_ino = mnt_src_res.lstat().st_ino
        shifted_mount_dev = self.project.lstat().st_dev + 777

        def shift_dev(st_obj):
            vals = [
                st_obj.st_mode,
                st_obj.st_ino,
                shifted_mount_dev,
                st_obj.st_nlink,
                st_obj.st_uid,
                st_obj.st_gid,
                st_obj.st_size,
                int(st_obj.st_atime),
                int(st_obj.st_mtime),
                int(st_obj.st_ctime),
            ]
            return os.stat_result(vals)

        def fake_p_lstat_mnt(self_p):
            st_o = orig_os_stat_m(self_p, follow_symlinks=False)
            rp = Path(os.path.abspath(os.fspath(self_p)))
            if rp == mnt_vol_res or rp.is_relative_to(mnt_vol_res):
                return shift_dev(st_o)
            return st_o

        def fake_os_stat_mnt(p, *args, **kwargs):
            st_o = orig_os_stat_m(p, *args, **kwargs)
            if st_o.st_ino in {real_mnt_vol_ino, real_mnt_src_ino}:
                return shift_dev(st_o)
            return st_o

        def fake_os_fstat_mnt(fd_n):
            st_o = orig_os_fstat_m(fd_n)
            if st_o.st_ino in {real_mnt_vol_ino, real_mnt_src_ino}:
                return shift_dev(st_o)
            return st_o

        with (
            patch.object(Path, "lstat", autospec=True, side_effect=fake_p_lstat_mnt),
            patch("os.stat", side_effect=fake_os_stat_mnt),
            patch("os.fstat", side_effect=fake_os_fstat_mnt),
        ):
            self.assertTrue(common.is_posix_mount_boundary(mnt_vol_res))
            self.assertEqual(
                common.classify_readable_path(mnt_src, allowed_roots=(self.project,)),
                ("rejected", None),
            )
            self.assertEqual(
                common.open_admitted_readable_fd(
                    mnt_src, allowed_roots=(self.project,)
                ),
                ("rejected", None, None),
            )
            self.assertEqual(
                common.find_first_link_ancestor_top_down(
                    mnt_src, scope_roots=(self.project,)
                ),
                mnt_vol_res,
            )
            # Ascending via `..` out of an unauthorized mount still rejects on initial descent into the mount
            self.assertEqual(
                common.classify_readable_path(
                    str(mnt_vol)
                    + os.sep
                    + ".."
                    + os.sep
                    + "src"
                    + os.sep
                    + "kernel.cpp",
                    allowed_roots=(self.project,),
                ),
                ("rejected", None),
            )
            # Explicit `authorized_mount_roots` permits the mounted volume while preserving file verification
            self.assertEqual(
                common.classify_readable_path(
                    mnt_src,
                    allowed_roots=(self.project,),
                    authorized_mount_roots=(mnt_vol,),
                ),
                ("admitted", mnt_src_res),
            )
            self.assertIsNone(
                common.find_first_link_ancestor_top_down(
                    mnt_src,
                    scope_roots=(self.project,),
                    authorized_mount_roots=(mnt_vol,),
                )
            )

        # Same-device Linux bind mounts (`st_dev` identical) via `/proc/self/mountinfo` (including `\040` space escape, single-file bind mount, pseudo-fs, and hidden bind source)
        bind_dir = self.project / "bind dir"
        bind_src = self.write_source("bind dir/secret.cpp", "int bind_v = 2;\n")
        file_bind = self.write_source("src/file_bind.cpp", "int fb_v = 3;\n")
        hidden_bind = self.write_source("hidden_mnt/ans.cpp", "int hb_v = 4;\n")
        pseudo_bind = self.write_source("proc_mnt/env.cpp", "int pb_v = 5;\n")

        def esc_mi(p_obj: Path) -> str:
            return (
                os.fspath(p_obj.resolve()).replace("\\", "\\134").replace(" ", "\\040")
            )

        fake_mountinfo = self.workspace / "fake_mountinfo"
        fake_mountinfo.write_text(
            "\n".join(
                [
                    f"21 1 8:1 /host/ws {esc_mi(self.workspace)} rw,relatime - ext4 /dev/sda1 rw",
                    f"35 21 8:1 /etc {esc_mi(bind_dir)} rw,relatime shared:1 - ext4 /dev/sda1 rw",
                    f"36 21 8:1 /etc/passwd {esc_mi(file_bind)} ro,relatime - ext4 /dev/sda1 rw",
                    f"37 21 8:1 /data/04-hidden-set/c1 {esc_mi(hidden_bind.parent)} ro - ext4 /dev/sda1 rw",
                    f"38 21 0:27 / {esc_mi(pseudo_bind.parent)} rw,nosuid - proc proc rw",
                ]
            )
            + "\n",
            encoding="utf-8",
        )
        with patch.object(common, "_PROC_MOUNTINFO_PATH", fake_mountinfo):
            mi_tbl = common._load_linux_mountinfo()
            self.assertIn(bind_dir.resolve(), mi_tbl)
            self.assertTrue(
                common.is_posix_mount_boundary(bind_dir.resolve(), mount_table=mi_tbl)
            )
            # Host/container mount at `self.workspace` ABOVE `self.project` does not reject in-project files
            self.assertEqual(
                common.classify_readable_path(src_file, allowed_roots=(self.project,)),
                ("admitted", src_file.resolve()),
            )
            # Same-device directory bind mount and single-file bind mount inside `self.project` are rejected by default
            for unauth_bind in (bind_src, file_bind):
                self.assertEqual(
                    common.classify_readable_path(
                        unauth_bind, allowed_roots=(self.project,)
                    ),
                    ("rejected", None),
                )
            self.assertEqual(
                common.find_first_link_ancestor_top_down(
                    bind_src, scope_roots=(self.project,)
                ),
                bind_dir.resolve(),
            )
            # Explicit `authorized_mount_roots` authorizes specific directory or file bind mounts
            self.assertEqual(
                common.classify_readable_path(
                    bind_src,
                    allowed_roots=(self.project,),
                    authorized_mount_roots=(bind_dir,),
                ),
                ("admitted", bind_src.resolve()),
            )
            self.assertEqual(
                common.classify_readable_path(
                    file_bind,
                    allowed_roots=(self.project,),
                    authorized_mount_roots=(file_bind,),
                ),
                ("admitted", file_bind.resolve()),
            )
            # Pseudo-filesystem mounts (`proc`) are rejected even under `allow_external_files=True`
            self.assertEqual(
                common.classify_readable_path(pseudo_bind, allow_external_files=True),
                ("rejected", None),
            )
            # Bind mounts originating from `04-hidden-set` / `.gold` are rejected even if listed in `authorized_mount_roots`
            self.assertEqual(
                common.classify_readable_path(
                    hidden_bind,
                    allowed_roots=(self.project,),
                    authorized_mount_roots=(hidden_bind.parent,),
                ),
                ("rejected", None),
            )
            # Authorized SDK symlink jumping into an unauthorized bind mount under `allowed_roots` is still rejected
            with virtual_symlinks({sdk_root / "jump_to_bind": str(bind_src)}):
                self.assertEqual(
                    common.classify_readable_path(
                        sdk_root / "jump_to_bind",
                        allowed_roots=(self.project,),
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )

        # Linux `fdinfo` `mnt_id` parsing + fd leak safety when `os.fstat` fails after `os.open`
        fake_fdinfo_dir = self.workspace / "fake_fdinfo"
        fake_fdinfo_dir.mkdir(parents=True, exist_ok=True)
        (fake_fdinfo_dir / "77").write_text(
            "pos:\t0\nflags:\t02100000\nmnt_id:\t412\n", encoding="utf-8"
        )
        with patch.object(common, "_PROC_FDINFO_DIR", fake_fdinfo_dir):
            self.assertEqual(common._read_linux_fd_mnt_id(77), 412)
            self.assertTrue(
                common.is_posix_mount_boundary(
                    src_file.resolve(),
                    parent_stat=self.project.lstat(),
                    child_stat=src_file.lstat(),
                    parent_mnt_id=100,
                    child_mnt_id=412,
                    mount_table={},
                )
            )

        base_dir_st = self.project.lstat()
        with (
            patch("os.open", side_effect=[100, 101]),
            patch("os.stat", return_value=base_dir_st),
            patch(
                "os.fstat",
                side_effect=[base_dir_st, OSError(errno_mod.EIO, "fstat EIO")],
            ),
            patch.object(common, "_read_linux_fd_mnt_id", return_value=None),
            patch("os.close") as mock_close_chain,
        ):
            chain_res = common._open_canonical_dir_chain_posix(
                Path(self.project.anchor) / "child",
                mount_table={},
                boundary_roots=set(),
                auth_mount_set=set(),
            )
            self.assertEqual(chain_res[0], "inaccessible")
            self.assertEqual(
                sorted(c.args[0] for c in mock_close_chain.call_args_list),
                [100, 101],
            )

        with (
            patch("os.open", return_value=102),
            patch("os.fstat", side_effect=OSError(errno_mod.EIO, "fstat EIO")),
            patch("os.close") as mock_close_win,
        ):
            self.assertEqual(
                common._probe_regular_file_readable_windows(src_file),
                ("inaccessible", -1),
            )
            self.assertEqual(
                [c.args[0] for c in mock_close_win.call_args_list],
                [102],
            )

        # Invalid/non-directory configured roots (`project/missing/..`, regular file, `file/..`) must not fold or admit
        bad_missing_dotdot_str = (
            str(self.project) + os.sep + "missing_root_seg" + os.sep + ".."
        )
        bad_missing_dotdot_path = Path(bad_missing_dotdot_str)
        bad_file_dotdot_path = Path(str(src_file) + os.sep + "..")
        for invalid_root in (
            bad_missing_dotdot_path,
            bad_missing_dotdot_str,
            bad_file_dotdot_path,
            src_file,
        ):
            self.assertEqual(
                common.classify_readable_path(src_file, allowed_roots=(invalid_root,)),
                ("rejected", None),
            )
            self.assertEqual(
                common.open_admitted_readable_fd(
                    src_file, allowed_roots=(invalid_root,)
                ),
                ("rejected", None, None),
            )
            self.assertIsNone(
                common.resolve_project_source("src/kernel.cpp", invalid_root)
            )
        for invalid_sdk_root in (
            Path(str(sdk_root) + os.sep + "missing_sdk_seg" + os.sep + ".."),
            sdk_pub,
        ):
            self.assertEqual(
                common.classify_readable_path(
                    sdk_pub, external_sdk_roots=(invalid_sdk_root,)
                ),
                ("rejected", None),
            )
        self.assertIsNone(common.first_existing_dir([bad_missing_dotdot_path]))
        self.assertEqual(
            common.first_existing_dir([bad_missing_dotdot_path, self.project]),
            self.project.resolve(),
        )

        # `allow_external_files=True` must reject `private`/`gold` targets even when reached via a 1-hop SDK symlink
        ext_case_base = self.workspace / "external_case_tree"
        ext_priv_file = ext_case_base / "private" / "src" / "example.cpp"
        ext_gold_file = ext_case_base / "gold" / "src" / "example.cpp"
        ext_gold_named = ext_case_base / "src" / "gold.json"
        ext_ok_file = ext_case_base / "src" / "example.cpp"
        for ef in (ext_priv_file, ext_gold_file, ext_gold_named, ext_ok_file):
            ef.parent.mkdir(parents=True, exist_ok=True)
            ef.write_text("int ext_v = 1;\n", encoding="utf-8")

        for restricted_ext in (ext_priv_file, ext_gold_file, ext_gold_named):
            self.assertEqual(
                common.classify_readable_path(
                    restricted_ext,
                    external_sdk_roots=(sdk_root,),
                    allow_external_files=True,
                ),
                ("rejected", None),
            )
        self.assertEqual(
            common.classify_readable_path(
                ext_ok_file,
                external_sdk_roots=(sdk_root,),
                allow_external_files=True,
            ),
            ("admitted", ext_ok_file.resolve()),
        )

        v_ln_ext_priv = sdk_root / "ln_ext_priv"
        v_ln_ext_gold = sdk_root / "ln_ext_gold"
        v_ln_ext_gjson = sdk_root / "ln_ext_gjson"
        v_ln_ext_ok = sdk_root / "ln_ext_ok"
        with virtual_symlinks(
            {
                v_ln_ext_priv: str(ext_priv_file),
                v_ln_ext_gold: str(ext_gold_file),
                v_ln_ext_gjson: str(ext_gold_named),
                v_ln_ext_ok: str(ext_ok_file),
            }
        ):
            for bad_ext_link in (v_ln_ext_priv, v_ln_ext_gold, v_ln_ext_gjson):
                self.assertEqual(
                    common.classify_readable_path(
                        bad_ext_link,
                        external_sdk_roots=(sdk_root,),
                        allow_external_files=True,
                    ),
                    ("rejected", None),
                )
                self.assertEqual(
                    common.sha256_admitted_streaming(
                        bad_ext_link,
                        external_sdk_roots=(sdk_root,),
                        allow_external_files=True,
                    ),
                    ("rejected", None, None),
                )
            self.assertEqual(
                common.classify_readable_path(
                    v_ln_ext_ok,
                    external_sdk_roots=(sdk_root,),
                    allow_external_files=True,
                ),
                ("admitted", ext_ok_file.resolve()),
            )

        if real_os_symlinks_ok:
            r_ln_ext_priv = sdk_root / "real_ln_ext_priv"
            r_ln_ext_gold = sdk_root / "real_ln_ext_gold"
            os.symlink(ext_priv_file, r_ln_ext_priv)
            os.symlink(ext_gold_file, r_ln_ext_gold)
            for r_bad_ext in (r_ln_ext_priv, r_ln_ext_gold):
                self.assertEqual(
                    common.classify_readable_path(
                        r_bad_ext,
                        external_sdk_roots=(sdk_root,),
                        allow_external_files=True,
                    ),
                    ("rejected", None),
                )

        # Overlapping `allowed_roots` must be strictly order-independent (deny-wins across all matching roots)
        overlap_priv_file = self.write_source(
            "private/src/example.cpp", "int overlap_v = 1;\n"
        )
        inner_priv_root = self.project / "private" / "src"
        self.assertEqual(
            common.classify_readable_path(
                overlap_priv_file, allowed_roots=(inner_priv_root,)
            ),
            ("admitted", overlap_priv_file.resolve()),
        )
        for roots_perm in (
            (inner_priv_root, self.project),
            (self.project, inner_priv_root),
            {inner_priv_root, self.project},
        ):
            self.assertEqual(
                common.classify_readable_path(
                    overlap_priv_file, allowed_roots=roots_perm
                ),
                ("rejected", None),
            )
            self.assertEqual(
                common.sha256_admitted_streaming(
                    overlap_priv_file, allowed_roots=roots_perm
                ),
                ("rejected", None, None),
            )
        with virtual_symlinks({sdk_root / "ln_overlap_priv": str(overlap_priv_file)}):
            for roots_perm in (
                (inner_priv_root, self.project),
                (self.project, inner_priv_root),
            ):
                self.assertEqual(
                    common.classify_readable_path(
                        sdk_root / "ln_overlap_priv",
                        allowed_roots=roots_perm,
                        external_sdk_roots=(sdk_root,),
                    ),
                    ("rejected", None),
                )


if __name__ == "__main__":
    unittest.main()

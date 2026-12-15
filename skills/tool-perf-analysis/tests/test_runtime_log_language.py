# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Runtime terminal output of the tool-perf-analysis scripts must stay English.

The Chinese report prose is a product decision; what must not happen is a
runtime diagnostic that mixes both languages, because the scripts are called by
models and automation and their stdout/stderr end up in CI logs whose console
encoding may not be UTF-8.
"""

import csv
import importlib.util
import json
import re
import subprocess
import sys
from pathlib import Path

import pytest

SKILL = Path(__file__).resolve().parents[1]
SCRIPTS = SKILL / "scripts"
FIXTURE = SKILL / "evals" / "fixtures" / "msopprof_abs"
NON_ASCII = re.compile(r"[^\x00-\x7f]")


def _run(*args):
    return subprocess.run(
        [sys.executable, *map(str, args)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=False,
        timeout=120,
    )


def _load(script):
    spec = importlib.util.spec_from_file_location(
        "runtime_log_script", SCRIPTS / script
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _assert_english(result):
    assert not NON_ASCII.search(result.stdout), result.stdout
    assert not NON_ASCII.search(result.stderr), result.stderr


@pytest.mark.parametrize("script", ["diagnose.py", "extract_facts.py"])
def test_cli_help_is_ascii(script):
    result = _run(SCRIPTS / script, "--help")
    assert result.returncode == 0
    assert not NON_ASCII.search(result.stdout), result.stdout


def test_facts_run_and_missing_reasons_are_english(tmp_path):
    output = tmp_path / "facts.json"
    result = _run(
        SCRIPTS / "extract_facts.py", "--prof", FIXTURE, "--soc", "a2", "-o", output
    )
    assert result.returncode == 0, result.stderr
    _assert_english(result)
    # `missing[].reason` is both printed on stderr and rendered into the report;
    # it is a diagnostic, so it must stay ASCII (full-width punctuation included).
    facts = json.loads(output.read_text(encoding="utf-8"))
    for item in facts["missing"]:
        assert not NON_ASCII.search(item["reason"]), item["reason"]


def test_kernel_selection_reasons_are_english(tmp_path):
    # The mixed-kernel reason is prefixed at the call site (`OpBasicInfo:` /
    # `PipeUtilization:`); a full-width colon there used to leak into stderr.
    profile = tmp_path / "prof"
    profile.mkdir()
    fixture = FIXTURE
    for name in ("OpBasicInfo.csv", "PipeUtilization.csv"):
        rows = list(csv.DictReader((fixture / name).open(encoding="utf-8")))
        fields = list(rows[0].keys())
        if "Op Name" not in fields:
            fields.append("Op Name")
        with (profile / name).open("w", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=fields)
            writer.writeheader()
            for kernel in ("target_A", "other_B"):
                for row in rows:
                    writer.writerow({**row, "Op Name": kernel})
    output = tmp_path / "facts.json"
    result = _run(
        SCRIPTS / "extract_facts.py", "--prof", profile, "--soc", "a2", "-o", output
    )
    assert result.returncode == 0, result.stderr
    _assert_english(result)
    facts = json.loads(output.read_text(encoding="utf-8"))
    reasons = {item["metric"]: item["reason"] for item in facts["missing"]}
    for metric in ("op_info", "block_stats"):
        assert metric in reasons, reasons
        assert not NON_ASCII.search(reasons[metric]), reasons[metric]


def test_facts_errors_are_english(tmp_path):
    missing = _run(
        SCRIPTS / "extract_facts.py",
        "--prof",
        tmp_path / "does-not-exist",
        "-o",
        tmp_path / "facts.json",
    )
    assert missing.returncode != 0
    assert not NON_ASCII.search(missing.stderr), missing.stderr

    unknown = tmp_path / "unknown.txt"
    unknown.write_text("x", encoding="utf-8")
    detect = _run(
        SCRIPTS / "extract_facts.py", "--prof", unknown, "-o", tmp_path / "f.json"
    )
    assert detect.returncode != 0
    assert not NON_ASCII.search(detect.stderr), detect.stderr


def test_diagnose_missing_soc_error_is_english():
    result = _run(
        SCRIPTS / "diagnose.py", "--prof", FIXTURE, "-o", "/tmp/evals-nosoc-lang"
    )
    assert result.returncode != 0
    assert not NON_ASCII.search(result.stderr), result.stderr


def test_missing_ops_tune_error_is_english(monkeypatch, tmp_path):
    module = _load("diagnose.py")
    isolated_skill = tmp_path / "skills" / "tool-perf-analysis"
    isolated_skill.mkdir(parents=True)
    monkeypatch.setattr(module, "SKILL_ROOT", isolated_skill)
    monkeypatch.setattr(module, "OPS_TUNE_CANDIDATES", [])
    monkeypatch.setattr(module.Path, "home", staticmethod(lambda: tmp_path))
    monkeypatch.delenv("OPS_TUNE_HOME", raising=False)
    with pytest.raises(SystemExit) as error:
        module.find_ops_tune(None)
    message = str(error.value)
    assert "tool-ops-tune" in message
    assert not NON_ASCII.search(message), message


def test_unpack_usage_is_ascii():
    result = _run(SCRIPTS / "unpack_npu_rep.py")
    assert result.returncode != 0
    assert not NON_ASCII.search(result.stdout + result.stderr)

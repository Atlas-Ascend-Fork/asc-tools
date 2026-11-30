# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""JSONL conversion handles bad records without losing good cases."""

import csv
import json
import os
import subprocess
import sys
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "jsonl_to_cases.py"
VALID = {"inputs": [{"type": "tensor", "dtype": "float16", "shape": [2, 3]}]}


def run_cli(source, output):
    return subprocess.run(
        [sys.executable, str(SCRIPT), "--jsonl", str(source), "-o", str(output)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        env={**os.environ, "PYTHONUTF8": "1"},
        timeout=30,
    )


def test_non_object_records_are_skipped_and_valid_case_is_preserved(tmp_path):
    source, output = tmp_path / "cases.jsonl", tmp_path / "cases.csv"
    source.write_text(
        'null\n[]\n42\n"text"\ntrue\n{bad json}\n' + json.dumps(VALID) + "\n",
        encoding="utf-8",
    )
    result = run_cli(source, output)
    assert result.returncode == 0, result.stderr
    with output.open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f))
    assert rows == [{"case_id": "c07", "shape": "2x3", "dtype": "fp16", "attrs": ""}]
    assert all(f"line {i}" in result.stderr for i in range(1, 7))


def test_all_invalid_records_leave_existing_output_unchanged(tmp_path):
    source, output = tmp_path / "cases.jsonl", tmp_path / "cases.csv"
    source.write_text("null\n[]\n", encoding="utf-8")
    output.write_text("keep existing", encoding="utf-8")
    result = run_cli(source, output)
    assert result.returncode != 0
    assert "line 1" in result.stderr and "line 2" in result.stderr
    assert output.read_text(encoding="utf-8") == "keep existing"

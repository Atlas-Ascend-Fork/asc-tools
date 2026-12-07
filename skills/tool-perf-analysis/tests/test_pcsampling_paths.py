# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Exercise SQLite path handling through the report extraction CLI."""

import json
import sqlite3
import struct
import subprocess
import sys
from pathlib import Path

import pytest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "extract_facts.py"


def make_rep(payload):
    header_fmt, entry_fmt = "<8sIHHIIIQ", "<8s128sHHIQQ"
    header_size, entry_size = struct.calcsize(header_fmt), struct.calcsize(entry_fmt)
    offset = header_size + entry_size
    magic = b"npu-rep\0"
    header = struct.pack(
        header_fmt,
        magic,
        0x10000,
        1,
        header_size,
        1,
        entry_size,
        0,
        offset + len(payload),
    )
    entry = struct.pack(entry_fmt, magic, b"summary.db", 5, 0, 0, len(payload), offset)
    return header + entry + payload


@pytest.mark.parametrize("directory", ["normal", "run#1", "run%201", "run space"])
def test_pcsampling_from_sqlite_in_workdir(tmp_path, directory):
    db = tmp_path / "source.db"
    con = sqlite3.connect(db)
    try:
        con.execute(
            "CREATE TABLE PcSampling (scoreboard_not_ready INTEGER, ibuf_empty INTEGER)"
        )
        con.execute("INSERT INTO PcSampling VALUES (9, 1)")
        con.commit()
    finally:
        con.close()
    report = tmp_path / "sample.npu-rep"
    report.write_bytes(make_rep(db.read_bytes()))
    output = tmp_path / "facts.json"
    result = subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--rep",
            str(report),
            "--workdir",
            str(tmp_path / directory),
            "-o",
            str(output),
        ],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
    )
    assert result.returncode == 0, result.stderr
    pcs = json.loads(output.read_text(encoding="utf-8"))["pcsampling"]
    assert pcs is not None
    assert pcs["samples_total"] == 10
    assert pcs["top_stall"] == "scoreboard_not_ready"
    assert pcs["top_stall_pct"] == 90.0

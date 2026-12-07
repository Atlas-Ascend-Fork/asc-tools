# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""SQLite readers must preserve special characters and remain read-only."""

import importlib.util
import sqlite3
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


def load_script(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


bridge = load_script("facts_bridge", ROOT / "ops-collect/scripts/facts_bridge.py")
bench = load_script("db_bench", ROOT / "ops-collect/scripts/db_bench.py")
verdict = load_script("verdict", ROOT / "ops-verdict/scripts/verdict.py")


@pytest.mark.parametrize("directory", ["normal", "run#1", "run%201"])
@pytest.mark.parametrize("reader", ["bridge", "bench", "verdict", "task_time"])
def test_readers_handle_database_uri_characters(tmp_path, directory, reader):
    root = tmp_path / directory
    root.mkdir()
    path = root / "summary.db"
    db = sqlite3.connect(path)
    try:
        db.execute("CREATE TABLE PipeUtilization (value INTEGER)")
        db.execute("INSERT INTO PipeUtilization VALUES (7)")
        db.execute("CREATE TABLE task_time (task_type TEXT, duration_time INTEGER)")
        db.execute("INSERT INTO task_time VALUES ('AI_CORE', 9000)")
        db.commit()
    finally:
        db.close()

    if reader in ("bridge", "bench"):
        opener = bridge.open_ro_db if reader == "bridge" else bench.open_ro
        connection = opener(path)
        try:
            assert connection.execute(
                "SELECT value FROM PipeUtilization"
            ).fetchone() == (7,)
            with pytest.raises(sqlite3.OperationalError):
                connection.execute("INSERT INTO PipeUtilization VALUES (8)")
        finally:
            connection.close()
    elif reader == "verdict":
        assert verdict.load_db_rows(str(path), "PipeUtilization") == [{"value": 7}]
    else:
        assert bridge.extract_from_db(path, None)["task_duration_us"] == 9.0

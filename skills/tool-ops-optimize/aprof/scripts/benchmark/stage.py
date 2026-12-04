# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Evaluator-owned, append-only expansion ledger shared by a round's tasks."""

from contextlib import contextmanager
import fcntl
from pathlib import Path

from .contract import checked, read, ref, require, save


@contextmanager
def expansion_ledger(directory, round_number, task):
    directory = Path(directory).resolve()
    require(not directory.is_relative_to("/dev/shm"), "stage ledger must be persistent")
    directory.mkdir(parents=True, exist_ok=True)
    with (directory / "lock").open("a") as lease:
        fcntl.flock(lease, fcntl.LOCK_EX)
        header = directory / "stage.json"
        if not header.exists():
            save(header, {"version": 1, "round": round_number, "maximum_expansions": 3})
        require(
            read(header)
            == {"version": 1, "round": round_number, "maximum_expansions": 3},
            "wrong expansion stage",
        )
        entries = sorted(directory.glob("expansion-*.json"))
        require(
            [p.name for p in entries]
            == [f"expansion-{i + 1}.json" for i in range(len(entries))],
            "stage ledger has a gap or extra entries",
        )
        require(len(entries) < 3, "stage expansion budget exhausted")
        history = []
        active = {c["id"]: c for c in task["cases"]}
        for path in entries:
            entry = read(path)
            previous = read(checked(entry["feedback"]))
            require(
                entry["round"] == round_number and previous["origin"] == "cegis",
                "invalid expansion entry",
            )
            if previous["task_id"] == task["id"]:
                require(
                    all(active.get(c["id"]) == c for c in previous["admitted_cases"]),
                    "previous feedback cases must be frozen before another expansion",
                )
            history.append(entry["feedback"])
        yield {"directory": directory, "round": round_number, "expansions": history}


def commit_expansion(ledger, feedback, stage):
    result = read(feedback)
    require(
        result["origin"] == "cegis"
        and result["stage_expansion"] == len(ledger["expansions"]) + 1,
        "invalid stage commit",
    )
    save(
        ledger["directory"] / f"expansion-{result['stage_expansion']}.json",
        {"round": ledger["round"], "feedback": ref(feedback), "stage": ref(stage)},
    )

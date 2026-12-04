# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Append-only observable timings. Nested intervals are explicitly non-additive."""

from contextlib import contextmanager
from contextvars import ContextVar
from datetime import datetime, timezone
from functools import wraps
import fcntl
from collections import Counter
import json
from pathlib import Path
import time
import uuid

_parent = ContextVar("aprof_timing_parent", default=None)


def event(root, value):
    path = Path(root) / "timing.jsonl"
    if not path.parent.is_dir():
        return
    with path.open("a") as stream:
        fcntl.flock(stream, fcntl.LOCK_EX)
        stream.write(json.dumps(value, ensure_ascii=False, allow_nan=False) + "\n")


@contextmanager
def span(root, name):
    # Start before prerequisites, locks, identity verification or tool launch.
    tick = time.monotonic()
    entry = {
        "id": uuid.uuid4().hex,
        "parent_id": _parent.get(),
        "name": name,
        "started_at": datetime.now(timezone.utc).isoformat(),
        "status": "completed",
    }
    token = _parent.set(entry["id"])
    try:
        yield
    except BaseException as exc:
        entry.update(status="failed", error=str(exc))
        raise
    finally:
        entry["elapsed_seconds"] = time.monotonic() - tick
        _parent.reset(token)
        event(root, entry)


def operation(name):
    def decorate(function):
        @wraps(function)
        def wrapped(root, *args, **kwargs):
            with span(root, name):
                return function(root, *args, **kwargs)

        return wrapped

    return decorate


def summarize(root):
    root = Path(root)
    events = [
        json.loads(line)
        for line in (root / "timing.jsonl").read_text().splitlines()
        if line.strip()
    ]
    # An agent result may be durably recorded just before a host loses its reply.
    unique = {event["id"]: event for event in events}
    counts, seconds, turns = Counter(), Counter(), []
    for event in unique.values():
        counts[event["name"]] += 1
        seconds[event["name"]] += event["elapsed_seconds"]
        if event["name"] == "agent.observed_turn":
            turns.append(
                {
                    k: event[k]
                    for k in (
                        "agent_id",
                        "role",
                        "purpose",
                        "request_id",
                        "elapsed_seconds",
                        "response_characters",
                        "scope",
                    )
                }
            )
    state = json.loads((root / "state.json").read_text())
    builds = []
    for binding in state.get("build_history", []):
        value = json.loads(Path(binding["path"]).read_text())
        builds.append(
            {
                "status": value["status"],
                "elapsed_seconds": value.get("elapsed_seconds"),
                "coverage": value.get("coverage"),
                "receipt": binding,
            }
        )
    commands = []
    host_config = root / "host-input.json"
    if host_config.exists():
        output = Path(json.loads(host_config.read_text())["output"])
        # Read small command metadata only, never walk profile/tensor trees.
        for path in sorted(output.glob("*/*-command/execution.json")):
            value = json.loads(path.read_text())
            commands.append(
                {
                    "phase": str(path.relative_to(output).parent),
                    "elapsed_seconds": value["elapsed_seconds"],
                    "returncode": value["returncode"],
                }
            )
    return {
        "phase": state["phase"],
        "operation_counts": dict(counts),
        "inclusive_seconds_by_operation": dict(seconds),
        "agent_observed_turns": turns,
        "complete_builds": builds,
        "tool_commands": commands,
        "model_usage": None,
        "limits": [
            "Nested intervals overlap; do not sum them.",
            "Agent bind-to-submit includes tools and host waits, not pure reasoning.",
            "Model token/session usage must come from the host API; missing values are not estimated.",
            "File-read counts require separate IO instrumentation; these events do not estimate them.",
        ],
    }


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", required=True)
    print(json.dumps(summarize(parser.parse_args().root), ensure_ascii=False, indent=2))

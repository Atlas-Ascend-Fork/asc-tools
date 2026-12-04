#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Read source-addressed msprof CSV observations without diagnosing a bottleneck."""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re

TABLES = {
    n.lower(): n
    for n in (
        "OpBasicInfo",
        "PipeUtilization",
        "Memory",
        "MemoryUB",
        "MemoryL0",
        "ArithmeticUtilization",
        "ResourceConflictRatio",
        "L2Cache",
    )
}


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def table_name(path):
    stem = re.sub(r"_[0-9]{14,20}$", "", Path(path).stem.lower())
    return TABLES.get(stem)


def unit(field):
    for suffix, name in (
        ("(%)", "percent"),
        ("(us)", "us"),
        ("(KB)", "KB"),
        ("(GB/s)", "GB/s"),
    ):
        if suffix in field:
            return name
    if field.endswith(("_ratio", "_miss_rate")):
        return "ratio"
    if "cycles" in field:
        return "cycles"
    if "instructions" in field or "instr_number" in field:
        return "instructions"
    if field.endswith("_fops"):
        return "operations"
    if field in ("Block Dim", "Mix Block Dim"):
        return "blocks"
    return "unspecified"


def rows(path):
    with Path(path).open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        headers = [f for f in reader.fieldnames or [] if f]
        if not headers or len(headers) != len(set(headers)):
            raise ValueError("missing or duplicate CSV headers: " + str(path))
        output = []
        for number, row in enumerate(reader, 2):
            if None in row or any(value is None for key, value in row.items() if key):
                raise ValueError("malformed CSV row: " + str(path))
            output.append((number, {k: v for k, v in row.items() if k}))
        return output


def collection_kernel(directory):
    names = set()
    for path in directory.glob("*.csv"):
        if table_name(path) == "OpBasicInfo":
            for _, row in rows(path):
                name = row.get("Op Name", row.get("OP Name", "")).strip()
                if name:
                    names.add(name)
    if len(names) > 1:
        raise ValueError("ambiguous kernel identity in collection: " + str(directory))
    if names:
        return next(iter(names))
    if directory.name.isdecimal() and any(
        p.startswith("OPPROF_") for p in directory.parts
    ):
        return directory.parent.name
    return None


def parse(raw, kernel):
    raw = Path(raw).resolve()
    records, artifacts = [], []
    for path in sorted(raw.rglob("*.csv")):
        table = table_name(path)
        if not table:
            continue
        observed = collection_kernel(path.parent)
        if observed != kernel:
            continue
        sha = digest(path)
        artifacts.append({"path": str(path), "sha256": sha, "table": table})
        for line, row in rows(path):
            for field, original in row.items():
                if field in (
                    "block_id",
                    "sub_block_id",
                    "Op Name",
                    "OP Name",
                    "Op Type",
                    "Device Id",
                    "Pid",
                ):
                    continue
                text = original.strip()
                try:
                    numeric = float(text.removesuffix("%"))
                    numeric = numeric if math.isfinite(numeric) else None
                except ValueError:
                    numeric = None
                records.append(
                    {
                        "kernel": kernel,
                        "collection": str(path.parent.relative_to(raw)),
                        "table": table,
                        "file": str(path),
                        "file_sha256": sha,
                        "row": line,
                        "block_id": row.get("block_id"),
                        "sub_block_id": row.get("sub_block_id"),
                        "field": field,
                        "raw_value": original,
                        "value": numeric,
                        "unit": unit(field),
                        "status": "observed" if numeric is not None else "unknown",
                    }
                )
    if not artifacts or not any(a["table"] == "OpBasicInfo" for a in artifacts):
        raise ValueError("no unambiguous OpBasicInfo for requested kernel")
    return {
        "version": 1,
        "kernel": kernel,
        "performance_gate": False,
        "artifacts": artifacts,
        "observations": records,
        "limitations": [
            "Core rows and internal replay are not independent repetitions.",
            "Pipeline activity ratios do not establish a bottleneck or actual overlap.",
            "Missing/NA cells remain unknown; observed zero is not missing.",
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True)
    parser.add_argument("--kernel", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    value = parse(args.input, args.kernel)
    with Path(args.output).open("x") as stream:
        json.dump(value, stream, indent=2, allow_nan=False)
        stream.write("\n")
    print(
        json.dumps(
            {
                "output": str(Path(args.output).resolve()),
                "observations": len(value["observations"]),
            }
        )
    )


if __name__ == "__main__":
    main()

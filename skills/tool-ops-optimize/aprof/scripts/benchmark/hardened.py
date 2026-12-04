# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Read a controller-pinned single-task package without historical qualification."""

import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import tarfile

from .contract import identity, require, validate_task


def safe_name(name):
    path = PurePosixPath(name)
    require(
        bool(path.parts)
        and not path.is_absolute()
        and ".." not in path.parts
        and path.as_posix() == name
        and "\\" not in name,
        "unsafe package path",
    )
    require(
        ".git" not in path.parts and "__pycache__" not in path.parts,
        "nonpublic package path",
    )
    return path


def validate_contents(contents):
    manifest = json.loads(contents["manifest.json"])
    require(
        set(manifest) == {"version", "files"} and manifest["version"] == 1,
        "invalid package manifest",
    )
    expected = manifest["files"]
    require(
        set(contents) == set(expected) | {"manifest.json"}, "package roster mismatch"
    )
    for name, value in expected.items():
        safe_name(name)
        require(
            hashlib.sha256(contents[name]).hexdigest() == value, "package file changed"
        )
    package = json.loads(contents["package.json"])
    require(
        set(package) == {"version", "task_sha256", "source_sha256", "execution"}
        and package["version"] == 1,
        "legacy or unknown package identity fields",
    )
    task = validate_task(json.loads(contents["task.json"]))
    require(
        re.fullmatch(r"r[123]_task_\d{3}", task["id"]) is not None,
        "nonpublic task identity",
    )
    require(
        set(task)
        <= {
            "version",
            "round",
            "operator",
            "environment",
            "allowed_source_paths",
            "scope",
            "oracle",
            "resources",
            "measurement",
            "cegis",
            "input_domain",
            "contract_revision",
            "id",
            "title",
            "hints",
            "boundary_rules",
            "semantics",
            "admission_policy",
            "cases",
            "performance_cases",
            "performance_windows",
            "acceptance",
            "task_kind",
            "capability_criteria",
        },
        "unknown public task field",
    )
    require(
        task["admission_policy"] == "benchmark_capability_median_v2"
        and all(value == "" for value in task["hints"].values()),
        "non-hardened task",
    )
    require(identity(task) == package["task_sha256"], "public task changed")
    sources = {
        name[7:]: hashlib.sha256(data).hexdigest()
        for name, data in contents.items()
        if name.startswith("source/")
    }
    require(
        bool(sources) and identity(sources) == package["source_sha256"],
        "D_clean changed",
    )
    return {
        "public_id": task["id"],
        "benchmark_group": task["round"],
        "public_task_sha256": package["task_sha256"],
        "baseline_sha256": package["source_sha256"],
        "package_manifest_sha256": hashlib.sha256(
            contents["manifest.json"]
        ).hexdigest(),
    }


def validate_package(directory):
    directory = Path(directory)
    require(
        directory.is_dir() and not directory.is_symlink(), "invalid package directory"
    )
    contents = {}
    for path in directory.rglob("*"):
        require(not path.is_symlink(), "package symlink forbidden")
        if path.is_dir():
            continue
        require(path.is_file(), "nonregular package entry")
        name = path.relative_to(directory).as_posix()
        safe_name(name)
        contents[name] = path.read_bytes()
    return validate_contents(contents)


def export_package(archive, expected_sha256, output):
    """The expected archive digest must come from a trusted controller binding."""
    data = Path(archive).read_bytes()
    require(
        hashlib.sha256(data).hexdigest() == expected_sha256, "archive binding mismatch"
    )
    contents = {}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for member in tar:
            safe_name(member.name)
            require(
                member.isfile() and member.name not in contents,
                "nonregular or duplicate member",
            )
            contents[member.name] = tar.extractfile(member).read()
    binding = validate_contents(contents)
    output = Path(output)
    require(not output.exists() and not output.is_symlink(), "output already exists")
    # Validate the entire archive before creating output; never use tar extraction.
    output.mkdir(parents=True, exist_ok=False)
    for name, body in contents.items():
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as stream:
            stream.write(body)
    require(validate_package(output) == binding, "export changed")
    return {**binding, "archive_sha256": expected_sha256, "status": "exported"}

# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Tensor ABI builds, CPU preparation, native verification and paired admission."""

from __future__ import annotations

import ctypes
from datetime import datetime, timezone
import json
import os
import re
from pathlib import Path
import shutil
import shlex
import subprocess
import signal
import sys

from .contract import (
    DTYPES,
    checked,
    digest,
    identity,
    ram_path,
    read,
    ref,
    require,
    save,
    source_files,
    validate_task,
)
from .oracles import generate_inputs, oracle_identity, write_tensor
from .admission import build_sources, case_arguments, native_receipt

SCRIPTS = Path(__file__).resolve().parents[1]
PAIRED = SCRIPTS / "measurement/paired_task"


def source_policy(source):
    """Runner owns memory and streams; required initialization must be a named kernel."""
    files = source_files(source)
    forbidden = re.compile(
        r"\b(?:aclrt|rt)(?:Memset|Memcpy|Malloc|Free|CreateStream|DestroyStream|CreateContext|SetDevice|SetCurrentContext|Synchronize|EventSynchronize)\w*\s*\("
    )
    for name in files:
        if Path(name).suffix not in (".asc", ".h", ".hpp", ".cpp"):
            continue
        code = (Path(source) / name).read_text()
        code = re.sub(r"/\*.*?\*/|//[^\n]*", "", code, flags=re.S)
        require(
            not forbidden.search(code),
            "unaccounted runtime memory/stream work in candidate: " + name,
        )
        require(
            not re.search(r"\b(?:dlopen|dlsym|system|popen)\s*\(", code),
            "dynamic host dispatch outside ABI contract: " + name,
        )
    return files


def binary_policy(binary):
    symbols = subprocess.run(
        ["nm", "-D", binary], capture_output=True, text=True, timeout=30
    )
    require(
        symbols.returncode == 0
        and not re.search(r"\b(?:aclrt|rt)(?:Memset|Memcpy)\w*\b", symbols.stdout),
        "binary imports uncounted device memory work",
    )
    if re.search(r"\b(?:dlopen|dlsym)\b", symbols.stdout):
        # CANN 9 tilers load host logging and query the SoC through rtGetSocVersion.
        # Candidate-source loader calls remain forbidden; audit every actual caller.
        sdk_host_loaders = {
            "AscendC::UnifiedLog::LoggingSingleton::LoggingSingleton()",
            "platform_ascendc::PlatformAscendCManager::PlatformAscendCInit(char const*)",
        }
        code = subprocess.run(
            ["objdump", "-d", "--demangle", binary],
            capture_output=True,
            text=True,
            timeout=30,
        )
        require(code.returncode == 0, "cannot inspect dynamic loader callers")
        owner, callers = "", []
        for line in code.stdout.splitlines():
            label = re.match(r"^[0-9a-f]+ <(.*)>:$", line)
            if label:
                owner = label[1]
            if re.search(r"\b(?:b|bl)\s+[^<]*<(?:dlopen|dlsym)@plt>", line):
                callers.append(owner)
        require(
            callers and set(callers) <= sdk_host_loaders,
            "compiled dynamic dispatch outside audited CANN host initialization",
        )


def environment():
    sdk = Path(
        os.environ.get("ASCEND_HOME_PATH", "/usr/local/Ascend/cann-9.0.0")
    ).resolve()
    lib = ctypes.CDLL(str(sdk / "lib64/libascendcl.so"))
    lib.aclrtGetSocName.restype = ctypes.c_char_p
    soc = lib.aclrtGetSocName().decode()
    versions = {}
    for name in (
        "asc-devkit",
        "bisheng-compiler",
        "ops_math",
        "ops_nn",
        "ops_transformer",
    ):
        p = sdk / "share/info" / name / "version.info"
        versions[name] = {**ref(p), "content": p.read_text()}
    require(
        soc == "Ascend910_9392"
        and all("Version=9.0.0\n" in x["content"] for x in versions.values()),
        "environment outside qualified target",
    )
    compiler = sdk / "bin/bisheng"
    require(compiler.is_file(), "compiler identity unavailable")
    smi = subprocess.run(
        ["npu-smi", "info", "-t", "board", "-i", "0"],
        capture_output=True,
        text=True,
        timeout=30,
    )
    return {
        "soc": soc,
        "sdk": str(sdk),
        "versions": versions,
        "compiler": ref(compiler),
        "tools": {
            name: ref(shutil.which(name))
            for name in ("cmake", "make", "nm", "ldd", "objdump")
        },
        "python": ref(sys.executable),
        "python_version": sys.version,
        "environment_variables": {
            name: os.environ.get(name, "")
            for name in (
                "ASCEND_HOME_PATH",
                "LD_LIBRARY_PATH",
                "PATH",
                "PYTHONPATH",
                "CC",
                "CXX",
                "CFLAGS",
                "CXXFLAGS",
                "LDFLAGS",
            )
        },
        "driver_version": (
            Path("/usr/local/Ascend/driver/version.info").read_text()
            if Path("/usr/local/Ascend/driver/version.info").exists()
            else smi.stdout
        ),
        "npu_arch": "dav-2201",
    }


def logged(argv, directory, *, cwd=None, env=None, timeout=1800):
    directory = ram_path(directory)
    directory.mkdir(parents=True, exist_ok=False)
    environment = dict(os.environ, **(env or {}))
    scratch = {
        "TMPDIR": "tmp",
        "XDG_CACHE_HOME": "cache",
        "ASCEND_CACHE_PATH": "ascend-cache",
        "ASCEND_WORK_PATH": "ascend-work",
        "ASCEND_PROCESS_LOG_PATH": "ascend-logs",
    }
    for variable, relative in scratch.items():
        path = directory / relative
        path.mkdir()
        environment[variable] = str(path)
    environment["PYTHONDONTWRITEBYTECODE"] = "1"
    start = datetime.now(timezone.utc).isoformat()
    with (
        (directory / "stdout").open("w") as out,
        (directory / "stderr").open("w") as err,
    ):
        p = subprocess.Popen(
            [str(v) for v in argv],
            cwd=cwd,
            env=environment,
            stdout=out,
            stderr=err,
            start_new_session=True,
        )
        try:
            rc = p.wait(timeout=timeout)
        except BaseException as error:
            # Profilers and build launchers have children. Reap the launcher
            # and stop its process group before the caller releases its locks.
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            p.wait()
            if not isinstance(error, subprocess.TimeoutExpired):
                raise
            rc = -signal.SIGKILL
    receipt = {
        "argv": list(map(str, argv)),
        "returncode": rc,
        "started_at": start,
        "scratch_environment": {name: environment[name] for name in scratch},
        "stdout": ref(directory / "stdout"),
        "stderr": ref(directory / "stderr"),
    }
    save(directory / "execution.json", receipt)
    require(rc == 0, f"command failed ({rc}): {directory}")
    return receipt


def write_spec(case, inputs, task, path):
    def quote(x):
        return json.dumps(str(x), ensure_ascii=False)

    lines = [
        f"APROF_TENSORS_V3 {len(case['inputs'])} {len(case['outputs'])} {len(case['attrs'])} {task['resources']['max_workspace_bytes']} {task['resources']['max_snapshot_bytes']}"
    ]
    for t in case["inputs"] + case["outputs"]:
        lines.append(
            " ".join(
                map(
                    str,
                    [
                        DTYPES[t["dtype"]][0],
                        len(t["shape"]),
                        t["capacity_bytes"],
                        t["length_output"],
                        *t["shape"],
                        *t["strides"],
                    ],
                )
            )
        )
    for k, v in sorted(case["attrs"].items()):
        kind = 2 if isinstance(v, str) else 1 if isinstance(v, float) else 0
        lines.append(
            f"{quote(k)} {kind} {int(v) if kind == 0 else 0} {v if kind == 1 else 0} {quote(v if kind == 2 else '')}"
        )
    lines.extend(quote(i["path"]) for i in inputs)
    Path(path).write_text("\n".join(lines) + "\n")


def prepare(task_path, output):
    task = validate_task(read(task_path))
    output = ram_path(output)
    output.mkdir(parents=True, exist_ok=False)
    cases = []
    for case in task["cases"]:
        directory = output / case["id"]
        directory.mkdir()
        inputs = []
        for i, (array, spec) in enumerate(zip(generate_inputs(case), case["inputs"])):
            p = directory / f"input-{i}.bin"
            write_tensor(p, array, spec)
            inputs.append(ref(p))
        spec_path = directory / "case.txt"
        write_spec(case, inputs, task, spec_path)
        cases.append({"case": case, "inputs": inputs, "spec": ref(spec_path)})
    result = {
        "version": 1,
        "task": ref(task_path),
        "task_sha256": identity(task),
        "oracle": oracle_identity(),
        "cases": cases,
    }
    save(output / "prepared.json", result)
    return output / "prepared.json"


def _compiler_dependency_command(
    flags_text, recipe_text, source, compiler, destination
):
    variables = {}
    for line in flags_text.splitlines():
        match = re.fullmatch(r"(ASC_DEFINES|ASC_INCLUDES|ASC_FLAGS) = (.*)", line)
        if match:
            require(match[1] not in variables, "duplicate generated ASC variable")
            variables[match[1]] = match[2]
    require(
        set(variables) == {"ASC_DEFINES", "ASC_INCLUDES", "ASC_FLAGS"},
        "complete generated ASC flags",
    )
    commands = [
        line.strip()
        for line in recipe_text.splitlines()
        if line.startswith("\t") and " -c --asc-aicore-lang " in line
    ]
    require(len(commands) == 1, "one generated ASC compile command per target")
    command = commands[0]
    for name, value in variables.items():
        command = command.replace("$(" + name + ")", value)
    require("$" not in command, "unexpanded generated recipe variable")
    argv = shlex.split(command)
    require(
        not any(token in ("&&", "||", "|", ";", ">", "<") for token in argv),
        "direct compiler command without shell operators",
    )
    require(
        Path(argv[0]).resolve() == Path(compiler).resolve() and argv[-1] == str(source),
        "exact compiler and translation unit",
    )
    require(
        "--npu-arch=dav-2201" in argv and "--asc-aicore-lang" in argv,
        "same supported device architecture/language",
    )
    result = []
    removed = []
    index = 0
    while index < len(argv):
        token = argv[index]
        if token in ("-o", "-MF", "-MT"):
            require(index + 1 < len(argv) - 1, "compiler action flag argument exists")
            removed.append(token)
            index += 2
        elif token in ("-c", "-MD"):
            removed.append(token)
            index += 1
        else:
            require(
                token not in ("-M", "-MM", "-MMD", "-MP", "-MQ", "-E", "-S"),
                "unexpected competing compilation action",
            )
            result.append(token)
            index += 1
    require(
        sorted(removed) == sorted(["-o", "-MF", "-MT", "-c", "-MD"]),
        "exact original compile/dependency action flags",
    )
    return result + ["-M", "-MT", "aprof_device_dependencies", "-MF", str(destination)]


def _device_dependency_paths(path, directory):
    body = Path(path).read_text().replace("\\\n", " ")
    require(
        body.count(":") == 1
        and body.split(":", 1)[0].strip() == "aprof_device_dependencies",
        "one complete dependency rule",
    )
    tokens = shlex.split(body.split(":", 1)[1])
    require(tokens, "nonempty dependency list")
    return {
        (Path(token) if Path(token).is_absolute() else Path(directory) / token).resolve(
            strict=True
        )
        for token in tokens
    }


def _module_dependency_prefixes(sdk):
    """Directories a role module may include from, besides its own source.

    The toolkit root is the one actually in use (ASCEND_HOME_PATH via
    environment()), not a fixed install prefix, so a CANN installation outside
    the default location passes the same check as the default one. The
    standard /usr/local/Ascend remains allowed because the driver tree is
    installed separately from the toolkit and stays there.
    """
    sdk = Path(sdk).resolve()
    return [
        sdk,
        Path("/usr/local/Ascend"),
        Path("/usr/include"),
        Path("/usr/lib"),
        Path("/usr/local/include"),
    ]


def _check_module_dependencies(paths, output, role, sdk):
    if role is None:
        return
    prefixes = _module_dependency_prefixes(sdk)
    for path in paths:
        allowed = path.is_relative_to(output / f"source_{role}") or path in (
            output / f"role_{role}.asc",
            output / "module_api_v3.h",
        )
        allowed = allowed or any(path.is_relative_to(prefix) for prefix in prefixes)
        require(
            allowed,
            "module includes a dependency outside its own source and SDK: " + str(path),
        )


def _scan_device_dependencies(output, env):
    directory = output / "device-dependencies"
    directory.mkdir()
    dependencies = set()
    snapshots = {}
    units = []
    for target, filename, role in [
        ("paired", "runner_v3.asc", None),
        ("role_0", "role_0.asc", 0),
        ("role_1", "role_1.asc", 1),
    ]:
        recipe = output / "build/CMakeFiles" / (target + ".dir")
        flags, commands = recipe / "flags.make", recipe / "build.make"
        depfile = directory / (target + ".d")
        source = output / filename
        argv = _compiler_dependency_command(
            flags.read_text(),
            commands.read_text(),
            source,
            checked(env["compiler"]),
            depfile,
        )
        execution = logged(argv, directory / target, cwd=output / "build", timeout=30)
        require(
            "error:" not in checked(execution["stderr"]).read_text(),
            "device dependency preprocessing reported an error",
        )
        paths = _device_dependency_paths(depfile, output / "build")
        require(source in paths, "device dependencies omit their translation unit")
        _check_module_dependencies(paths, output, role, env["sdk"])
        for path in paths:
            if path not in snapshots:
                snapshots[path] = ref(path)
        dependencies.update(paths)
        units.append(
            {
                "target": target,
                "source": ref(source),
                "flags": ref(flags),
                "recipe": ref(commands),
                "depfile": ref(depfile),
                "execution": execution,
                "dependencies": [snapshots[path] for path in sorted(paths)],
            }
        )
    record = directory / "scan.json"
    save(
        record,
        {
            "policy": "actual_host_depfiles_plus_device_preprocessing_v1",
            "units": units,
            "scope": "Supplement compiler-emitted host depfiles. Default ASC -M alone omits host-only headers; it never replaces the host inventory.",
        },
    )
    return dependencies, list(snapshots.values()), ref(record)


def build(source_a, source_b, task_path, output, jobs=2):
    task = validate_task(read(task_path))
    output = ram_path(output)
    output.mkdir(parents=True, exist_ok=False)
    env = environment()
    for name in (
        "runner.asc",
        "runner_v3.asc",
        "module_api.h",
        "module_api_v3.h",
        "paired_task.h",
        "device_shared_timing.h",
        "device_task_profile.h",
    ):
        shutil.copy2(PAIRED / name, output / name)
    # Keep the actual oracle/validator code with the binaries used by the plan.
    runtime = output / "runtime"
    runtime.mkdir()
    shutil.copytree(
        SCRIPTS / "benchmark",
        runtime / "benchmark",
        ignore=shutil.ignore_patterns("__pycache__"),
    )
    shutil.copytree(
        SCRIPTS / "correctness/vendor",
        runtime / "correctness/vendor",
        ignore=shutil.ignore_patterns("__pycache__"),
    )
    manifest = {
        "module_api_version": 3,
        "adapter": "tensors-v3",
        "operator": task["operator"],
        "task": ref(task_path),
        "task_sha256": identity(task),
        "replicas": 8,
        "roles": [],
        "environment": env,
        "oracle": oracle_identity(),
        "runner_arguments": ["--action", "measure"],
    }
    cmake = [
        "cmake_minimum_required(VERSION 3.16)",
        "find_package(ASC REQUIRED)",
        "project(paired_v3 LANGUAGES ASC CXX)",
        "set(CMAKE_CXX_STANDARD 17)",
        "set(CMAKE_POSITION_INDEPENDENT_CODE ON)",
        "add_executable(paired runner_v3.asc)",
    ]
    for role, source in enumerate((source_a, source_b)):
        source = Path(source).resolve(strict=True)
        files = source_policy(source)
        require(
            "op_host/module.asc" in files, "ABI v3 source requires op_host/module.asc"
        )
        dest = output / f"source_{role}"
        shutil.copytree(source, dest)
        # Kernel symbols are distinct across A/B; replicas are separately loaded DSOs.
        wrapper = f"""#define PAIR_JOIN_INNER(a,b) a##b
#define PAIR_JOIN(a,b) PAIR_JOIN_INNER(a,b)
#define PAIR_KERNEL(name) PAIR_JOIN(pair_{role}_,name)
#define PAIR_STRING_INNER(x) #x
#define PAIR_STRING(x) PAIR_STRING_INNER(x)
#include "source_{role}/op_host/module.asc"
"""
        (output / f"role_{role}.asc").write_text(wrapper)
        cmake += [
            f"add_library(role_{role} SHARED role_{role}.asc)",
            f"target_include_directories(role_{role} PRIVATE . source_{role}/op_kernel source_{role}/op_host)",
            f'target_link_options(role_{role} PRIVATE "-Wl,-Bsymbolic")',
        ]
        manifest["roles"].append(
            {
                "source": str(source),
                "source_files": files,
                "source_sha256": identity(files),
                "binary": str(output / f"build/librole_{role}.so"),
            }
        )
    for target in ("paired", "role_0", "role_1"):
        cmake += [
            f"target_link_libraries({target} PRIVATE tiling_api register platform unified_dlog dl m graph_base ascendcl ascendc_runtime msprofiler)",
            f'target_link_directories({target} PRIVATE "$ENV{{ASCEND_HOME_PATH}}/lib64" "$ENV{{ASCEND_HOME_PATH}}/aarch64-linux/lib64")',
            f"target_compile_options({target} PRIVATE $<$<COMPILE_LANGUAGE:ASC>:--npu-arch=dav-2201>)",
        ]
    (output / "CMakeLists.txt").write_text("\n".join(cmake) + "\n")
    save(output / "build-intent.json", manifest)
    logged(
        [
            "cmake",
            "-S",
            output,
            "-B",
            output / "build",
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        ],
        output / "configure",
        cwd=output,
    )
    device_paths, device_bindings, device_scan = _scan_device_dependencies(output, env)
    logged(
        ["cmake", "--build", output / "build", "-j", str(jobs)],
        output / "compile",
        cwd=output,
    )
    for binding in device_bindings:
        checked(binding)
    for role in manifest["roles"]:
        binary_policy(role["binary"])
        role["binary_sha256"] = digest(role["binary"])
        role["copies"] = []
        for i in range(8):
            p = Path(role["binary"] + ".copy" + str(i))
            shutil.copy2(role["binary"], p)
            role["copies"].append(ref(p))
    manifest["binary"] = str(output / "build/paired")
    manifest["binary_sha256"] = digest(manifest["binary"])
    dependencies = set(device_paths)
    depfiles = sorted((output / "build").rglob("*.o.d"))
    require(len(depfiles) == 3, "compiler dependency closure missing")
    for depfile in depfiles:
        body = depfile.read_text().replace("\\\n", " ").split(":", 1)[1]
        for raw in shlex.split(body):
            path = Path(raw)
            if not path.is_absolute():
                path = output / "build" / path
            path = path.resolve(strict=True)
            role = next(
                (i for i in (0, 1) if depfile.name == f"role_{i}.asc.o.d"), None
            )
            _check_module_dependencies([path], output, role, env["sdk"])
            dependencies.add(path)
    for binary in [manifest["binary"]] + [r["binary"] for r in manifest["roles"]]:
        libraries = subprocess.run(
            ["ldd", binary], capture_output=True, text=True, timeout=30
        )
        require(
            libraries.returncode == 0 and "not found" not in libraries.stdout,
            "runtime dependency unresolved",
        )
        for line in libraries.stdout.splitlines():
            for word in line.split():
                if word.startswith("/") and Path(word).is_file():
                    dependencies.add(Path(word).resolve())
    dependencies.add(checked(env["compiler"]))
    dependencies.update(checked(item) for item in env["tools"].values())
    dependencies.add(checked(env["python"]))
    driver = Path("/usr/local/Ascend/driver/version.info")
    if driver.exists():
        dependencies.add(driver.resolve())
    manifest["dependency_closure"] = [ref(p) for p in sorted(dependencies)]
    manifest["dependency_collection"] = {
        "policy": "actual_host_depfiles_plus_device_preprocessing_v1",
        "device_scan": device_scan,
        "host_depfiles": [ref(p) for p in depfiles],
    }
    manifest["build_recipe"] = [
        ref(p)
        for p in sorted((output / "build").rglob("*"))
        if p.is_file()
        and p.name
        in (
            "flags.make",
            "build.make",
            "link.txt",
            "CMakeCache.txt",
            "compile_commands.json",
        )
    ]
    manifest["bindings"] = [
        ref(p)
        for p in sorted(output.rglob("*"))
        if p.is_file()
        and p.relative_to(output).parts[0] not in ("build", "configure", "compile")
    ]
    manifest["bindings"] += (
        [ref(manifest["binary"])]
        + [ref(r["binary"]) for r in manifest["roles"]]
        + [f for r in manifest["roles"] for f in r["copies"]]
    )
    manifest["bindings"] += [v for v in env["versions"].values()]
    manifest["bindings"] += (
        manifest["dependency_closure"]
        + manifest["build_recipe"]
        + manifest["dependency_collection"]["host_depfiles"]
    )
    save(output / "build-manifest.json", manifest)
    return output / "build-manifest.json"


def bindings(build_path, prepared_path):
    build_path, prepared_path = (
        Path(build_path).resolve(),
        Path(prepared_path).resolve(),
    )
    b, p = read(build_path), read(prepared_path)
    require(
        b["module_api_version"] == 3 and b["task_sha256"] == p["task_sha256"],
        "build/prepared task mismatch",
    )
    build_sources(b)
    task = validate_task(read(checked(p["task"])))
    require(
        identity(task) == b["task_sha256"]
        and p["oracle"] == b["oracle"] == oracle_identity(),
        "task/oracle identity mismatch",
    )
    require(
        [c["case"] for c in p["cases"]] == task["cases"],
        "prepared scope is not the full frozen task",
    )
    refs = b["bindings"] + [ref(build_path), ref(prepared_path), p["task"]]
    for item in p["cases"]:
        refs += item["inputs"] + [item["spec"]]
    for item in refs:
        checked(item)
    return b, p, task, refs


def cases_for(b, p, performance=False):
    roles = {c["case"]["id"]: c["case"]["role"] for c in p["cases"]}
    return [
        c
        for c in case_arguments(b, p)
        if not performance or roles[c["id"]] != "correctness"
    ]


def verifier_argv(build_path, prepared_path):
    script = Path(build_path).parent / "runtime/benchmark/verify_snapshots.py"
    return [
        str(Path(sys.executable).resolve()),
        str(script),
        "--build",
        str(build_path),
        "--prepared",
        str(prepared_path),
    ]


def native_verify(
    build_path,
    prepared_path,
    output,
    device=0,
    lock="/tmp/aprof-device-locks/device-0.lock",
    action="verify",
):
    b, p, task, refs = bindings(build_path, prepared_path)
    output = ram_path(output)
    output.mkdir(parents=True, exist_ok=False)
    cases = cases_for(b, p)
    tsv = output / "cases.tsv"
    tsv.write_text("".join("\t".join([c["id"]] + c["argv"]) + "\n" for c in cases))
    env = dict(
        os.environ,
        ASCEND_RT_VISIBLE_DEVICES=str(device),
        PYTHONDONTWRITEBYTECODE="1",
        TMPDIR=str(output),
        OMP_NUM_THREADS="1",
        MKL_NUM_THREADS="1",
    )
    import fcntl

    Path(lock).parent.mkdir(parents=True, exist_ok=True)
    with Path(lock).open("a") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        execution = logged(
            [b["binary"], "--device", "0", "--action", action, "--case-file", tsv],
            output / "native",
            cwd=output,
            env=env,
            timeout=task["resources"]["native_timeout_seconds"],
        )
    if action == "inspect":
        records = [
            json.loads(line.split(":", 1)[1])
            for line in checked(execution["stdout"]).read_text().splitlines()
            if line.startswith("PAIR_METADATA_JSON:")
        ]
        result = {
            "task_sha256": b["task_sha256"],
            "sources": [r["source_sha256"] for r in b["roles"]],
            "build": ref(build_path),
            "metadata": records,
            "execution": execution,
        }
    else:
        report = logged(
            verifier_argv(build_path, prepared_path)
            + ["--process-directory", str(output), "--native"],
            output / "oracle",
            env=env,
        )
        result = json.loads(checked(report["stdout"]).read_text())
        result.update(
            execution=execution,
            oracle_execution=report,
            build=ref(build_path),
            prepared=ref(prepared_path),
            producer="npu_abi_v3",
            full_scope=True,
        )
    save(
        output / ("metadata.json" if action == "inspect" else "correctness.json"),
        result,
    )
    return result


def paired_plan(
    build_path,
    prepared_path,
    receipts,
    device,
    lock,
    exporter,
    mode="lean",
    case_windows=None,
    *,
    performance_scope=None,
    comparison_kind="ds",
):
    b, p, task, refs = bindings(build_path, prepared_path)
    require(receipts, "full native correctness receipt required")
    metadata = None
    for path in receipts:
        receipt = read(path)
        observed = native_receipt(path, build_path, prepared_path, task)
        require(
            metadata is None or metadata == observed,
            "native kernel metadata differs between receipts",
        )
        metadata = observed
        for item in receipt["files"]:
            checked(item)
            refs.append(item)
        for item in (
            receipt["build"],
            receipt["prepared"],
            receipt["execution"]["stdout"],
            receipt["execution"]["stderr"],
        ):
            checked(item)
            refs.append(item)
        refs.append(ref(path))
    # Bind the interpreter and profiler entry together with its Python modules.
    refs.append(ref(sys.executable))
    exporter = Path(exporter).resolve(strict=True)
    refs += [ref(p) for p in sorted(exporter.parent.rglob("*.py"))]
    refs.append(ref(exporter))
    sys.path.insert(0, str(PAIRED))
    from plan import assemble_plan

    cases = cases_for(b, p, performance=True)
    if performance_scope is not None:
        from .evidence import frozen_performance_scope

        scope = frozen_performance_scope(task, performance_scope)
        require(
            mode == "lean" and comparison_kind in ("ds", "sc"),
            "lightweight performance comparison kind",
        )
        role_sources = [role["source_sha256"] for role in b["roles"]]
        if comparison_kind == "ds":
            require(
                role_sources
                in (
                    [scope["sources"]["D"], scope["sources"]["S"]],
                    [scope["sources"]["S"], scope["sources"]["D"]],
                ),
                "D/S plan source mismatch",
            )
        else:
            require(
                role_sources[0] == scope["sources"]["S"],
                "S/C plan requires S as physical A",
            )
        reverse = comparison_kind == "ds" and role_sources == [
            scope["sources"]["S"],
            scope["sources"]["D"],
        ]
        selected = set(scope["targets"] + scope["guards"])
        cases = [case for case in cases if case["id"] in selected]
        refs.append(performance_scope)
    for case in cases:
        case["kernel_names"] = [metadata[case["id"], r]["kernel_names"] for r in (0, 1)]
        case["kernel_counts"] = [len(names) for names in case["kernel_names"]]
        case["workspace_bytes"] = [
            metadata[case["id"], r]["workspace_bytes"] for r in (0, 1)
        ]
    choices = (
        case_windows
        if case_windows is not None
        else task["measurement"].get("case_windows")
    )
    if performance_scope is not None and choices is not None:
        require(
            set(choices) <= {case["id"] for case in task["cases"]},
            "window map contains unknown task cases",
        )
        choices = {key: value for key, value in choices.items() if key in selected}
    plan = assemble_plan(b, cases, refs, device, lock, exporter, mode, choices)
    for request in plan["requests"]:
        request["output_verifier"] = verifier_argv(build_path, prepared_path)
    if performance_scope is not None:
        plan["admission_policy"] = scope["admission_policy"]
        plan["performance_scope"] = performance_scope
        plan["performance_rules"] = {
            case["id"]: {
                "threshold": 1.10
                if comparison_kind == "ds"
                and case["id"] in scope["targets"]
                and scope.get("admission_basis") != "capability"
                else 1 / 1.10,
                "strict": comparison_kind == "ds"
                and case["id"] in scope["targets"]
                and scope.get("admission_basis") != "capability",
            }
            for case in cases
        }
        if reverse:
            plan["performance_rules"] = {
                case["id"]: {
                    "threshold": 1 / 1.10
                    if case["id"] in scope["targets"]
                    and scope.get("admission_basis") != "capability"
                    else 1.10,
                    "strict": case["id"] in scope["targets"]
                    and scope.get("admission_basis") != "capability",
                    "direction": "below",
                }
                for case in cases
            }
    from compare import validate, verify_bindings

    validate(plan)
    verify_bindings(plan)
    return plan

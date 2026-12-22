# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------
import os
import pty
import select
import shutil
import subprocess
import sys
import time
from pathlib import Path
import pytest

SKILL_ROOT = Path(__file__).resolve().parent.parent
INSTALLER = SKILL_ROOT / "scripts" / "install.sh"
EXPECTED_PURE_TOP = {"SKILL.md", "references", "schemas", "scripts", "evals"}
QUERIES = (
    "knowledge-query",
    "ascendc-api-knowledge-query",
    "runtime-api-knowledge-query",
)


def _run_installer(args, *, cwd, home, env_extra=None):
    env = {
        **os.environ,
        "HOME": str(home),
        "NO_COLOR": "1",
        "CANNBOT_PYTHON": sys.executable,
    }
    env.pop("CANNBOT_KNOWLEDGE_ROOT", None)
    env.pop("CLAUDE_CONFIG_DIR", None)
    if env_extra:
        env.update(env_extra)
    return subprocess.run(
        ["bash", str(INSTALLER), *args],
        cwd=str(cwd),
        env=env,
        text=True,
        capture_output=True,
    )


def _assert_pure_skill(skill_dir):
    assert skill_dir.is_dir() and not skill_dir.is_symlink()
    assert {p.name for p in skill_dir.iterdir()} == EXPECTED_PURE_TOP
    assert (skill_dir / "scripts" / "runtime_contract_lint.py").is_file()
    assert (skill_dir / "scripts" / "runtime_patch_guard.py").is_file()
    assert not (skill_dir / "scripts" / "install.sh").exists()
    assert not (skill_dir / "README.md").exists()
    assert not (skill_dir / "tests").exists()
    assert not any(p.name.startswith(".") for p in skill_dir.rglob("*"))


def _make_mock_knowledge(root):
    (root / "knowledge").mkdir(parents=True, exist_ok=True)
    (root / "knowledge" / "index.md").write_text("# index\n", encoding="utf-8")
    (root / "requirements.txt").write_text("", encoding="utf-8")
    (root / "governance" / "contracts").mkdir(parents=True, exist_ok=True)
    (root / "governance" / "contracts" / "knowledge.py").write_text(
        "", encoding="utf-8"
    )
    (root / "governance" / "schemas").mkdir(parents=True, exist_ok=True)
    (root / "governance" / "schemas" / "registries.yaml").write_text(
        "platforms:\n  ascend910b: {}\n",
        encoding="utf-8",
    )
    for name in QUERIES:
        skill_dir = root / ".agents" / "skills" / name
        skill_dir.mkdir(parents=True, exist_ok=True)
        (skill_dir / "SKILL.md").write_text(
            f"---\nname: {name}\n---\n", encoding="utf-8"
        )
    kq_scripts = root / ".agents" / "skills" / "knowledge-query" / "scripts"
    kq_scripts.mkdir(parents=True, exist_ok=True)
    (kq_scripts / "knowledge_index.py").write_text(
        "import sys; sys.exit(0)\n", encoding="utf-8"
    )
    (kq_scripts / "knowledge_query.py").write_text(
        "import sys; sys.exit(0)\n", encoding="utf-8"
    )
    api_scripts = (
        root / ".agents" / "skills" / "ascendc-api-knowledge-query" / "scripts"
    )
    api_scripts.mkdir(parents=True, exist_ok=True)
    (api_scripts / "resolve_resources.py").write_text(
        "import sys; sys.exit(0)\n", encoding="utf-8"
    )


def test_installer_syntax_and_help(tmp_path):
    syntax = subprocess.run(
        ["bash", "-n", str(INSTALLER)], text=True, capture_output=True
    )
    assert syntax.returncode == 0, syntax.stderr

    help_res = _run_installer(["--help"], cwd=tmp_path, home=tmp_path / "home")
    assert help_res.returncode == 0, help_res.stderr
    assert "tool-runtime-debug" in help_res.stdout
    assert "--skill-path" in help_res.stdout


def test_project_default_and_idempotent_rerun(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()

    res = _run_installer(
        ["--project", str(proj), "--without-knowledge"], cwd=tmp_path, home=home
    )
    assert res.returncode == 0, res.stderr + res.stdout
    installed = proj / ".agents" / "skills" / "tool-runtime-debug"
    _assert_pure_skill(installed)
    assert not (proj / ".claude").exists()

    rerun = _run_installer(
        ["--project", str(proj), "--without-knowledge"], cwd=tmp_path, home=home
    )
    assert rerun.returncode == 0, rerun.stderr + rerun.stdout
    _assert_pure_skill(installed)


def test_claude_only_and_all_clients_symlink(tmp_path):
    home = tmp_path / "home"
    home.mkdir()

    proj_claude = tmp_path / "proj_claude"
    proj_claude.mkdir()
    res_c = _run_installer(
        ["--project", str(proj_claude), "--clients", "claude", "--without-knowledge"],
        cwd=tmp_path,
        home=home,
    )
    assert res_c.returncode == 0, res_c.stderr + res_c.stdout
    _assert_pure_skill(proj_claude / ".claude" / "skills" / "tool-runtime-debug")
    assert not (proj_claude / ".agents").exists()

    proj_all = tmp_path / "proj_all"
    proj_all.mkdir()
    res_a = _run_installer(
        ["--project", str(proj_all), "--clients", "all", "--without-knowledge"],
        cwd=tmp_path,
        home=home,
    )
    assert res_a.returncode == 0, res_a.stderr + res_a.stdout
    primary = proj_all / ".agents" / "skills" / "tool-runtime-debug"
    claude_link = proj_all / ".claude" / "skills" / "tool-runtime-debug"
    _assert_pure_skill(primary)
    assert claude_link.is_symlink()
    assert not Path(os.readlink(claude_link)).is_absolute()
    assert claude_link.resolve() == primary.resolve()


def test_global_and_custom_target_install(tmp_path):
    home = tmp_path / "home"
    home.mkdir()

    res_g = _run_installer(["--global", "--without-knowledge"], cwd=tmp_path, home=home)
    assert res_g.returncode == 0, res_g.stderr + res_g.stdout
    _assert_pure_skill(home / ".agents" / "skills" / "tool-runtime-debug")

    custom = tmp_path / "custom_skills"
    res_t = _run_installer(
        ["--target", str(custom), "--without-knowledge"], cwd=tmp_path, home=home
    )
    assert res_t.returncode == 0, res_t.stderr + res_t.stdout
    _assert_pure_skill(custom / "tool-runtime-debug")


def test_conflict_protection_and_force_overwrite(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()

    first = _run_installer(
        ["--project", str(proj), "--without-knowledge"], cwd=tmp_path, home=home
    )
    assert first.returncode == 0, first.stderr

    skill_md = proj / ".agents" / "skills" / "tool-runtime-debug" / "SKILL.md"
    skill_md.write_text(
        skill_md.read_text(encoding="utf-8") + "\nlocal edit\n", encoding="utf-8"
    )

    blocked = _run_installer(
        ["--project", str(proj), "--without-knowledge"], cwd=tmp_path, home=home
    )
    assert blocked.returncode != 0
    assert "local edit" in skill_md.read_text(encoding="utf-8")

    forced = _run_installer(
        ["--project", str(proj), "--without-knowledge", "--force"],
        cwd=tmp_path,
        home=home,
    )
    assert forced.returncode == 0, forced.stderr
    assert "local edit" not in skill_md.read_text(encoding="utf-8")


def _load_installer_namespace():
    text = INSTALLER.read_text(encoding="utf-8")
    body = text.split("<<'PY'\n", 1)[1].rsplit("\ntry:\n    main()\n", 1)[0]
    namespace = {"__name__": "__main__", "__file__": str(INSTALLER)}
    exec(compile(body, str(INSTALLER), "exec"), namespace)
    return namespace


def test_baseline_state_preflight_blocks_partial_install_and_allows_retry(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    blocking_state = home / ".cannbot" / ".runtime-install-state.json"
    blocking_state.mkdir(parents=True)

    failed = _run_installer(
        [
            "--project",
            str(proj),
            "--clients",
            "all",
            "--knowledge-root",
            str(kb),
            "--offline",
        ],
        cwd=tmp_path,
        home=home,
    )
    assert failed.returncode != 0
    assert not (proj / ".agents" / "skills" / "tool-runtime-debug").exists()
    assert not (proj / ".claude").exists()
    assert not (proj / ".cannbot" / "knowledge.env").exists()

    blocking_state.rmdir()
    retried = _run_installer(
        [
            "--project",
            str(proj),
            "--clients",
            "all",
            "--knowledge-root",
            str(kb),
            "--offline",
        ],
        cwd=tmp_path,
        home=home,
    )
    assert retried.returncode == 0, retried.stderr + retried.stdout
    _assert_pure_skill(proj / ".agents" / "skills" / "tool-runtime-debug")

    if os.geteuid() != 0:
        home_ro = tmp_path / "home_ro"
        state_dir = home_ro / ".cannbot"
        state_dir.mkdir(parents=True)
        proj_ro = tmp_path / "proj_ro"
        proj_ro.mkdir()
        state_dir.chmod(0o500)
        try:
            denied = _run_installer(
                ["--project", str(proj_ro), "--without-knowledge"],
                cwd=tmp_path,
                home=home_ro,
            )
            assert denied.returncode != 0
            assert not (proj_ro / ".agents" / "skills" / "tool-runtime-debug").exists()
        finally:
            state_dir.chmod(0o700)

        recovered = _run_installer(
            ["--project", str(proj_ro), "--without-knowledge"],
            cwd=tmp_path,
            home=home_ro,
        )
        assert recovered.returncode == 0, recovered.stderr + recovered.stdout
        _assert_pure_skill(proj_ro / ".agents" / "skills" / "tool-runtime-debug")


def test_baseline_state_save_failure_rolls_back_fresh_install(tmp_path, monkeypatch):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    ns = _load_installer_namespace()

    def _boom(_user_directory, _target, _digest):
        raise OSError("simulated baseline state write failure")

    ns["save_baseline_digest"] = _boom
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("NO_COLOR", "1")
    monkeypatch.delenv("CANNBOT_KNOWLEDGE_ROOT", raising=False)
    monkeypatch.delenv("CLAUDE_CONFIG_DIR", raising=False)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "install.sh",
            str(INSTALLER),
            "--project",
            str(proj),
            "--clients",
            "all",
            "--knowledge-root",
            str(kb),
            "--offline",
        ],
    )

    with pytest.raises(OSError, match="simulated baseline state write failure"):
        ns["main"]()

    skill_path = proj / ".agents" / "skills" / "tool-runtime-debug"
    claude_skill_path = proj / ".claude" / "skills" / "tool-runtime-debug"
    assert not skill_path.exists() and not skill_path.is_symlink()
    assert not claude_skill_path.exists() and not claude_skill_path.is_symlink()
    for q in QUERIES:
        q_link = proj / ".agents" / "skills" / q
        c_link = proj / ".claude" / "skills" / q
        assert not q_link.exists() and not q_link.is_symlink()
        assert not c_link.exists() and not c_link.is_symlink()
    assert not (proj / ".cannbot" / "knowledge.env").exists()

    retried = _run_installer(
        [
            "--project",
            str(proj),
            "--clients",
            "all",
            "--knowledge-root",
            str(kb),
            "--offline",
        ],
        cwd=tmp_path,
        home=home,
    )
    assert retried.returncode == 0, retried.stderr + retried.stdout
    _assert_pure_skill(proj / ".agents" / "skills" / "tool-runtime-debug")


def test_baseline_state_save_failure_restores_previous_managed_install(
    tmp_path, monkeypatch
):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb_v1 = tmp_path / "kb_v1"
    kb_v2 = tmp_path / "kb_v2"
    _make_mock_knowledge(kb_v1)
    _make_mock_knowledge(kb_v2)

    pkg_v1 = tmp_path / "pkg_v1"
    pkg_v2 = tmp_path / "pkg_v2"
    shutil.copytree(SKILL_ROOT, pkg_v1)
    shutil.copytree(SKILL_ROOT, pkg_v2)
    v2_skill_md = pkg_v2 / "SKILL.md"
    v2_skill_md.write_text(
        v2_skill_md.read_text(encoding="utf-8") + "\n# upgraded v2\n",
        encoding="utf-8",
    )

    initial = _run_installer(
        [
            "--project",
            str(proj),
            "--clients",
            "all",
            "--package-root",
            str(pkg_v1),
            "--knowledge-root",
            str(kb_v1),
            "--offline",
        ],
        cwd=tmp_path,
        home=home,
    )
    assert initial.returncode == 0, initial.stderr + initial.stdout

    installed_skill = proj / ".agents" / "skills" / "tool-runtime-debug"
    env_file = proj / ".cannbot" / "knowledge.env"
    original_env_bytes = env_file.read_bytes()

    ns = _load_installer_namespace()

    def _boom(_user_directory, _target, _digest):
        raise OSError("simulated baseline state write failure")

    ns["save_baseline_digest"] = _boom
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("NO_COLOR", "1")
    monkeypatch.delenv("CANNBOT_KNOWLEDGE_ROOT", raising=False)
    monkeypatch.delenv("CLAUDE_CONFIG_DIR", raising=False)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "install.sh",
            str(INSTALLER),
            "--project",
            str(proj),
            "--clients",
            "all",
            "--package-root",
            str(pkg_v2),
            "--knowledge-root",
            str(kb_v1),
            "--platform",
            "ascend910b",
            "--offline",
        ],
    )

    with pytest.raises(OSError, match="simulated baseline state write failure"):
        ns["main"]()

    _assert_pure_skill(installed_skill)
    assert "# upgraded v2" not in (installed_skill / "SKILL.md").read_text(
        encoding="utf-8"
    )
    assert (proj / ".claude" / "skills" / "tool-runtime-debug").is_symlink()
    for q in QUERIES:
        q_link = proj / ".agents" / "skills" / q
        c_link = proj / ".claude" / "skills" / q
        assert q_link.is_symlink()
        assert q_link.resolve() == (kb_v1 / ".agents" / "skills" / q).resolve()
        assert c_link.is_symlink()
        assert c_link.resolve() == q_link.resolve()
    assert env_file.read_bytes() == original_env_bytes

    monkeypatch.setattr(
        sys,
        "argv",
        [
            "install.sh",
            str(INSTALLER),
            "--project",
            str(proj),
            "--clients",
            "all",
            "--package-root",
            str(pkg_v2),
            "--knowledge-root",
            str(kb_v2),
            "--offline",
            "--force",
        ],
    )

    with pytest.raises(OSError, match="simulated baseline state write failure"):
        ns["main"]()

    _assert_pure_skill(installed_skill)
    assert "# upgraded v2" not in (installed_skill / "SKILL.md").read_text(
        encoding="utf-8"
    )
    for q in QUERIES:
        q_link = proj / ".agents" / "skills" / q
        c_link = proj / ".claude" / "skills" / q
        assert q_link.is_symlink()
        assert q_link.resolve() == (kb_v1 / ".agents" / "skills" / q).resolve()
        assert c_link.is_symlink()
        assert c_link.resolve() == q_link.resolve()
    assert env_file.read_bytes() == original_env_bytes

    upgraded = _run_installer(
        [
            "--project",
            str(proj),
            "--clients",
            "all",
            "--package-root",
            str(pkg_v2),
            "--knowledge-root",
            str(kb_v1),
            "--platform",
            "ascend910b",
            "--offline",
        ],
        cwd=tmp_path,
        home=home,
    )
    assert upgraded.returncode == 0, upgraded.stderr + upgraded.stdout
    assert "# upgraded v2" in (installed_skill / "SKILL.md").read_text(encoding="utf-8")
    assert "ascend910b" in env_file.read_text(encoding="utf-8")


def test_baseline_state_save_failure_restores_forced_existing_entries(
    tmp_path, monkeypatch
):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    existing_query_dir = proj / ".agents" / "skills" / QUERIES[0]
    existing_query_dir.mkdir(parents=True)
    (existing_query_dir / "keep.txt").write_text("user query dir", encoding="utf-8")

    existing_claude_file = proj / ".claude" / "skills" / QUERIES[1]
    existing_claude_file.parent.mkdir(parents=True)
    existing_claude_file.write_text("user claude file", encoding="utf-8")

    ns = _load_installer_namespace()

    def _boom(_user_directory, _target, _digest):
        raise OSError("simulated baseline state write failure")

    ns["save_baseline_digest"] = _boom
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("NO_COLOR", "1")
    monkeypatch.delenv("CANNBOT_KNOWLEDGE_ROOT", raising=False)
    monkeypatch.delenv("CLAUDE_CONFIG_DIR", raising=False)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "install.sh",
            str(INSTALLER),
            "--project",
            str(proj),
            "--clients",
            "all",
            "--knowledge-root",
            str(kb),
            "--offline",
            "--force",
        ],
    )

    with pytest.raises(OSError, match="simulated baseline state write failure"):
        ns["main"]()

    assert existing_query_dir.is_dir() and not existing_query_dir.is_symlink()
    assert (existing_query_dir / "keep.txt").read_text(encoding="utf-8") == (
        "user query dir"
    )
    assert existing_claude_file.is_file() and not existing_claude_file.is_symlink()
    assert existing_claude_file.read_text(encoding="utf-8") == "user claude file"
    skill_path = proj / ".agents" / "skills" / "tool-runtime-debug"
    assert not skill_path.exists() and not skill_path.is_symlink()


def test_symlink_escape_rejected(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    outside = tmp_path / "outside"
    outside.mkdir()
    (proj / ".agents").mkdir()
    (proj / ".agents" / "skills").symlink_to(outside, target_is_directory=True)

    res = _run_installer(
        ["--project", str(proj), "--without-knowledge"], cwd=tmp_path, home=home
    )
    assert res.returncode != 0
    assert not (outside / "tool-runtime-debug").exists()


def test_offline_with_mock_knowledge_creates_all_three_query_symlinks(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    res = _run_installer(
        [
            "--project",
            str(proj),
            "--clients",
            "all",
            "--knowledge-root",
            str(kb),
            "--offline",
        ],
        cwd=tmp_path,
        home=home,
    )
    assert res.returncode == 0, res.stderr + res.stdout
    _assert_pure_skill(proj / ".agents" / "skills" / "tool-runtime-debug")
    for q in QUERIES:
        q_link = proj / ".agents" / "skills" / q
        c_link = proj / ".claude" / "skills" / q
        assert q_link.is_symlink()
        assert q_link.resolve() == (kb / ".agents" / "skills" / q).resolve()
        assert c_link.is_symlink()
        assert c_link.resolve() == q_link.resolve()
    env_file = proj / ".cannbot" / "knowledge.env"
    assert env_file.is_file()
    assert str(kb.resolve()) in env_file.read_text(encoding="utf-8")


def _run_installer_in_pty(args, *, cwd, home, env_extra=None, inputs=b"", timeout=15.0):
    env = {
        **os.environ,
        "HOME": str(home),
        "CANNBOT_PYTHON": sys.executable,
        "TERM": "dumb",
    }
    env.pop("CANNBOT_KNOWLEDGE_ROOT", None)
    env.pop("CLAUDE_CONFIG_DIR", None)
    env.pop("NO_COLOR", None)
    if env_extra:
        env.update(env_extra)

    master_fd, slave_fd = pty.openpty()
    output = bytearray()
    try:
        proc = subprocess.Popen(
            ["bash", str(INSTALLER), *args],
            cwd=str(cwd),
            env=env,
            stdin=slave_fd,
            stdout=slave_fd,
            stderr=slave_fd,
            start_new_session=True,
            close_fds=True,
        )
        os.close(slave_fd)
        slave_fd = -1

        if inputs:
            os.write(master_fd, inputs)

        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                proc.kill()
                proc.wait()
                raise AssertionError(
                    f"PTY installer timed out; partial output: {output.decode('utf-8', errors='replace')}"
                )
            ready, _, _ = select.select([master_fd], [], [], min(0.1, remaining))
            if ready:
                try:
                    chunk = os.read(master_fd, 4096)
                except OSError:
                    chunk = b""
                if chunk:
                    output.extend(chunk)
                    continue
            if proc.poll() is not None:
                while True:
                    ready_after, _, _ = select.select([master_fd], [], [], 0.05)
                    if not ready_after:
                        break
                    try:
                        chunk = os.read(master_fd, 4096)
                    except OSError:
                        break
                    if not chunk:
                        break
                    output.extend(chunk)
                break
        return proc.returncode, output.decode("utf-8", errors="replace")
    finally:
        if slave_fd >= 0:
            os.close(slave_fd)
        os.close(master_fd)


def test_global_all_clients_same_claude_config_dir_avoids_self_symlink(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    env_extra = {"CLAUDE_CONFIG_DIR": str(home / ".agents")}
    res = _run_installer(
        ["--global", "--clients", "all", "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=env_extra,
    )
    assert res.returncode == 0, res.stderr + res.stdout
    installed = home / ".agents" / "skills" / "tool-runtime-debug"
    _assert_pure_skill(installed)
    for q in QUERIES:
        q_link = home / ".agents" / "skills" / q
        assert q_link.is_symlink()
        assert q_link.resolve() == (kb / ".agents" / "skills" / q).resolve()

    rerun = _run_installer(
        ["--global", "--clients", "all", "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=env_extra,
    )
    assert rerun.returncode == 0, rerun.stderr + rerun.stdout
    _assert_pure_skill(installed)


def test_knowledge_env_duplicate_keys_last_wins(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb_old = tmp_path / "kb_old"
    kb_new = tmp_path / "kb_new"
    _make_mock_knowledge(kb_old)
    _make_mock_knowledge(kb_new)

    env_file = proj / ".cannbot" / "knowledge.env"
    env_file.parent.mkdir(parents=True, exist_ok=True)
    env_file.write_text(
        f"CANNBOT_KNOWLEDGE_ROOT={kb_old}\nCANNBOT_KNOWLEDGE_ROOT={kb_new}\n",
        encoding="utf-8",
    )

    res = _run_installer(
        ["--project", str(proj), "--offline"],
        cwd=tmp_path,
        home=home,
    )
    assert res.returncode == 0, res.stderr + res.stdout
    for q in QUERIES:
        q_link = proj / ".agents" / "skills" / q
        assert q_link.is_symlink()
        assert q_link.resolve() == (kb_new / ".agents" / "skills" / q).resolve()
    env_text = env_file.read_text(encoding="utf-8")
    assert str(kb_new.resolve()) in env_text
    assert str(kb_old.resolve()) not in env_text


def test_interactive_global_rejects_platform(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    rc, output = _run_installer_in_pty(
        ["--platform", "ascend910b", "--knowledge-root", str(kb), "--offline"],
        cwd=proj,
        home=home,
        inputs=b"\n2\n",
    )
    assert rc != 0, output
    assert "--platform is a project setting" in output
    assert not (home / ".cannbot" / "knowledge.env").exists()


def test_non_utf8_subprocess_output_preserved_under_c_locale(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    c_locale_env = {"LC_ALL": "C", "LANG": "C", "PYTHONUTF8": "0"}
    query_script = (
        kb / ".agents" / "skills" / "knowledge-query" / "scripts" / "knowledge_query.py"
    )
    query_script.write_text(
        "import sys; sys.stderr.buffer.write(b'raw-query-failure-\\xff\\xfe-end\\n'); sys.exit(1)\n",
        encoding="utf-8",
    )
    res_run = _run_installer(
        ["--project", str(proj), "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=c_locale_env,
    )
    assert res_run.returncode != 0
    combined_run = res_run.stderr + res_run.stdout
    assert "UnicodeDecodeError" not in combined_run
    assert "raw-query-failure-" in combined_run
    assert "-end" in combined_run

    index_script = (
        kb / ".agents" / "skills" / "knowledge-query" / "scripts" / "knowledge_index.py"
    )
    index_script.write_text(
        "import sys\n"
        "if 'verify' in sys.argv:\n"
        "    sys.exit(1)\n"
        "sys.stderr.buffer.write(b'raw-build-failure-\\xff\\xfe-end\\n')\n"
        "sys.exit(1)\n",
        encoding="utf-8",
    )
    res_prog = _run_installer(
        ["--project", str(proj), "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=c_locale_env,
    )
    assert res_prog.returncode != 0
    combined_prog = res_prog.stderr + res_prog.stdout
    assert "UnicodeDecodeError" not in combined_prog
    assert "raw-build-failure-" in combined_prog
    assert "-end" in combined_prog

    rc_tty, out_tty = _run_installer_in_pty(
        ["--project", str(proj), "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=c_locale_env,
    )
    assert rc_tty != 0, out_tty
    assert "UnicodeDecodeError" not in out_tty
    assert "raw-build-failure-" in out_tty
    assert "-end" in out_tty


def test_hanging_subprocess_times_out(tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    proj = tmp_path / "proj"
    proj.mkdir()
    kb = tmp_path / "mock_kb"
    _make_mock_knowledge(kb)

    timeout_env = {"CANNBOT_INSTALL_TIMEOUT": "0.5"}
    query_script = (
        kb / ".agents" / "skills" / "knowledge-query" / "scripts" / "knowledge_query.py"
    )
    query_script.write_text("import time; time.sleep(30)\n", encoding="utf-8")

    t0 = time.monotonic()
    res_run = _run_installer(
        ["--project", str(proj), "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=timeout_env,
    )
    assert time.monotonic() - t0 < 10
    assert res_run.returncode != 0
    assert "timed out" in (res_run.stderr + res_run.stdout)

    index_script = (
        kb / ".agents" / "skills" / "knowledge-query" / "scripts" / "knowledge_index.py"
    )
    index_script.write_text(
        "import sys, time\nif 'verify' in sys.argv:\n    sys.exit(1)\ntime.sleep(30)\n",
        encoding="utf-8",
    )

    t1 = time.monotonic()
    res_prog = _run_installer(
        ["--project", str(proj), "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=timeout_env,
    )
    assert time.monotonic() - t1 < 10
    assert res_prog.returncode != 0
    assert "timed out" in (res_prog.stderr + res_prog.stdout)

    t2 = time.monotonic()
    rc_tty, out_tty = _run_installer_in_pty(
        ["--project", str(proj), "--knowledge-root", str(kb), "--offline"],
        cwd=tmp_path,
        home=home,
        env_extra=timeout_env,
    )
    assert time.monotonic() - t2 < 10
    assert rc_tty != 0, out_tty
    assert "timed out" in out_tty


def test_readme_references_count_matches_actual_files():
    readme = (SKILL_ROOT / "README.md").read_text(encoding="utf-8")
    actual_refs = sorted((SKILL_ROOT / "references").glob("*.md"))
    assert len(actual_refs) == 7
    assert "7 份" in readme
    assert "9 份" not in readme

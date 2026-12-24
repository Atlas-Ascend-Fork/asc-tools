# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------
from __future__ import annotations

from collections import deque
import errno
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath
from typing import Any, Iterable

PROJECT_ROOT = Path(__file__).resolve().parents[2]
# Short diagnostic commands have a finite default; callers may supply a budget.
DEFAULT_COMMAND_TIMEOUT_SECONDS = 30


def external_data_root() -> Path:
    """Locate generated data outside source and installation trees, without writes."""
    path = Path(
        os.environ.get(
            "ACD_DATA_ROOT",
            str(Path(tempfile.gettempdir()) / "ascendc-compile-doctor-data"),
        )
    ).resolve()
    if path == PROJECT_ROOT or path.is_relative_to(PROJECT_ROOT):
        raise ValueError(
            "ACD_DATA_ROOT must be outside the repository or installed engine"
        )
    return path


def force_utf8_stdio() -> None:
    """Configure UTF-8 stdout and stderr so structured diagnostics remain lossless on every supported console."""
    import sys

    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")  # type: ignore[attr-defined]
        except Exception:
            pass  # 非 TextIO（重定向到管道/已关闭）时静默——打印层故障不该致命


def read_text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except FileNotFoundError:
        return ""


def write_json(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # A killed writer must not turn a complete prior receipt into truncated JSON.
    fd, temporary = tempfile.mkstemp(prefix="." + path.name + ".", dir=path.parent)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            stream.write(json.dumps(data, ensure_ascii=False, indent=2) + "\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def error_payload(
    stage: str, exc: Exception | str, error_type: str | None = None, **details: Any
) -> dict[str, Any]:
    message = str(exc)
    payload: dict[str, Any] = {
        "type": error_type
        or (exc.__class__.__name__ if isinstance(exc, Exception) else "RuntimeError"),
        "message": message,
        "stage": stage,
        "summary": f"{error_type or (exc.__class__.__name__ if isinstance(exc, Exception) else 'RuntimeError')}: {message}",
    }
    if details:
        payload["details"] = details
    return {"error": payload}


def load_json(path: str | Path | None, default: Any = None) -> Any:
    if not path:
        return default
    p = Path(path)
    if not p.exists():
        return default
    try:
        return json.loads(p.read_text(encoding="utf-8"))
    except Exception:
        return default


def load_yaml(path: Path, default: Any = None) -> Any:
    try:
        import yaml
    except Exception:
        return default
    if not path.exists():
        return default
    try:
        return yaml.safe_load(path.read_text(encoding="utf-8")) or default
    except Exception:
        return default


def which(name: str) -> str | None:
    found = shutil.which(name)
    if found:
        return found
    candidates = [
        Path("/usr/local/Ascend/ascend-toolkit/latest/bin") / name,
        Path("/usr/local/Ascend/ascend-toolkit/latest/aarch64-linux/bin") / name,
        Path("/usr/local/Ascend/ascend-toolkit/latest/tools") / name,
        Path("/usr/local/Ascend/ascend-toolkit/latest/compiler/ccec_compiler/bin")
        / name,
    ]
    for candidate in candidates:
        if candidate.exists() and os.access(candidate, os.X_OK):
            return str(candidate)
    return None


def run_command(
    argv: list[str],
    cwd: Path | None = None,
    timeout: int = DEFAULT_COMMAND_TIMEOUT_SECONDS,
) -> dict[str, Any]:
    def _text_output(value: Any) -> str:
        if value is None:
            return ""
        if isinstance(value, bytes):
            return value.decode("utf-8", errors="replace")
        return str(value)

    try:
        proc = subprocess.run(
            argv,
            cwd=str(cwd) if cwd else None,
            text=True,
            encoding="utf-8",
            errors="replace",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout,
            check=False,
        )
        return {"returncode": proc.returncode, "output": proc.stdout}
    except FileNotFoundError as exc:
        return {"returncode": 127, "output": str(exc), "error": str(exc)}
    except OSError as exc:
        return {"returncode": 126, "output": str(exc), "error": str(exc)}
    except subprocess.TimeoutExpired as exc:
        return {
            "returncode": 124,
            "output": _text_output(exc.stdout or exc.output),
            "error": "timeout",
        }


def first_existing(paths: Iterable[str | Path]) -> Path | None:
    for path in paths:
        if not path:
            continue
        p = Path(path).expanduser()
        if p.exists():
            return p
    return None


def first_existing_dir(paths: Iterable[str | Path]) -> Path | None:
    """Return the canonical resolved path of the first existing directory in paths (ignoring regular files and invalid `..` traversals)."""
    for path in paths:
        if not path:
            continue
        try:
            raw_s = os.fspath(path)
            if not isinstance(raw_s, str) or "\x00" in raw_s:
                continue
            res = _safe_resolve_root(Path(raw_s).expanduser(), require_dir=True)
            if res is not None:
                return res
        except (OSError, RuntimeError, TypeError, ValueError):
            continue
    return None


def relpath(path: str | Path, base: str | Path) -> str:
    try:
        return str(Path(path).resolve().relative_to(Path(base).resolve()))
    except Exception:
        return str(path)


_ECHO_MAX_TREE_ENTRIES = 10_000
_ECHO_MAX_SOURCE_BYTES = 1_000_000
_ECHO_SOURCE_SUFFIXES = frozenset(
    {".asc", ".cce", ".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".hh"}
)

PROHIBITED_CASE_FILENAMES = frozenset(
    {
        "gold.json",
        "golden.diff",
        "golden.patch",
        "diagnosis.gold.json",
        "localization.gold.json",
        "meta.json",
        "case_source.json",
    }
)
PROHIBITED_CASE_DIRNAMES = frozenset(
    {
        "04-hidden-set",
        ".gold",
        "gold",
        "private",
    }
)
PROHIBITED_SDK_DIRNAMES = frozenset(
    {
        "op_impl",
        "vendors",
    }
)
_PROHIBITED_GOLD_NAME_RE = re.compile(
    r"^(?:gold\.json|golden\.(?:diff|patch|json|txt)|.+\.gold\.(?:json|diff|patch|yaml|yml|md))$",
    re.IGNORECASE,
)


def is_prohibited_case_path(parts: Iterable[str]) -> bool:
    """Return True if any path component names a restricted evaluation directory or answer artifact."""
    cleaned = [str(p) for p in parts if str(p) and str(p) != "."]
    if not cleaned:
        return False
    for part in cleaned:
        if part.lower() in PROHIBITED_CASE_DIRNAMES:
            return True
    leaf = cleaned[-1].lower()
    if leaf in PROHIBITED_CASE_FILENAMES or _PROHIBITED_GOLD_NAME_RE.match(leaf):
        return True
    return False


def _echo_visible_code(text: str) -> str:
    # Mask only to test relevance; the actual line comparison never changes
    # comments, literals, internal whitespace or punctuation.
    pattern = r'//[^\n]*|/\*[\s\S]*?(?:\*/|\Z)|"(?:\\[\s\S]|[^"\\])*"|\'(?:\\[\s\S]|[^\'\\])*\''
    return re.sub(
        pattern, lambda m: "".join("\n" if c == "\n" else " " for c in m.group()), text
    )


def _source_echo_has_anchor(echo: str, message: str, column: int | None = None) -> bool:
    if not isinstance(echo, str) or not isinstance(message, str) or not echo.strip():
        return False
    if any(c in echo for c in "\r\n\t") or re.search(r'\b(?:u8|u|U|L)?R"', echo):
        return False
    visible = _echo_visible_code(echo)
    # A quoted diagnostic identifier must occur in an expression, not just a
    # generic brace/template/return line or an identifier hidden in a literal.
    if not re.search(r"[=(\[.]|->", visible):
        return False
    symbols = re.findall(r"['‘]([A-Za-z_]\w*(?:::\w+)*)['’]", message)
    for symbol in symbols:
        for match in re.finditer(
            r"(?<![\w:])(?:[A-Za-z_]\w*::)*" + re.escape(symbol) + r"\b", visible
        ):
            if column is None or (
                isinstance(column, int) and match.start() <= column - 1 < match.end()
            ):
                return True
    return False


def is_link_or_junction(path: Path) -> bool:
    """Return True if path is a POSIX/Windows symlink or NTFS junction/name-surrogate reparse point (Python 3.10+ compatible via lstat)."""
    try:
        st = os.lstat(path)
    except FileNotFoundError:
        return False
    except OSError:
        return True
    if stat.S_ISLNK(st.st_mode):
        return True
    reparse_tag = getattr(st, "st_reparse_tag", 0)
    if reparse_tag:
        if reparse_tag in {
            getattr(stat, "IO_REPARSE_TAG_MOUNT_POINT", 0xA0000003),
            getattr(stat, "IO_REPARSE_TAG_SYMLINK", 0xA000000C),
        } or bool(reparse_tag & 0x20000000):
            return True
    else:
        file_attrs = getattr(st, "st_file_attributes", 0)
        if file_attrs & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400):
            return True
    try:
        if path.is_symlink():
            return True
        if hasattr(path, "is_junction") and path.is_junction():
            return True
    except OSError:
        return True
    return False


_MAX_SYMLINK_HOPS = 40
_PROC_MOUNTINFO_PATH = Path("/proc/self/mountinfo")
_PROC_FDINFO_DIR = Path("/proc/self/fdinfo")
_HAS_NATIVE_PROC_FDINFO = os.name == "posix" and _PROC_FDINFO_DIR.is_dir()
_MOUNTINFO_ESCAPE_RE = re.compile(r"\\([0-7]{3})")
_PSEUDO_FSTYPES = frozenset(
    {
        "autofs",
        "bpf",
        "cgroup",
        "cgroup2",
        "configfs",
        "debugfs",
        "devpts",
        "devtmpfs",
        "efivarfs",
        "fusectl",
        "hugetlbfs",
        "mqueue",
        "proc",
        "pstore",
        "securityfs",
        "sysfs",
        "tracefs",
    }
)
_POSIX_DIR_FD_SUPPORTED = (
    os.name == "posix"
    and os.open in getattr(os, "supports_dir_fd", set())
    and os.stat in getattr(os, "supports_dir_fd", set())
    and os.readlink in getattr(os, "supports_dir_fd", set())
    and hasattr(os, "O_DIRECTORY")
    and hasattr(os, "O_NOFOLLOW")
)
_DIR_OPEN_FLAGS = (
    getattr(os, "O_PATH", os.O_RDONLY)
    | getattr(os, "O_DIRECTORY", 0)
    | getattr(os, "O_NOFOLLOW", 0)
    | getattr(os, "O_CLOEXEC", 0)
)
_FILE_OPEN_FLAGS = (
    os.O_RDONLY
    | getattr(os, "O_BINARY", 0)
    | getattr(os, "O_NONBLOCK", 0)
    | getattr(os, "O_NOFOLLOW", 0)
    | getattr(os, "O_CLOEXEC", 0)
)


def _unescape_mountinfo_token(token: str) -> str:
    return _MOUNTINFO_ESCAPE_RE.sub(lambda m: chr(int(m.group(1), 8)), token)


def _load_linux_mountinfo(
    mountinfo_path: Path | None = None,
) -> dict[Path, dict[str, Any]]:
    """Parse Linux `/proc/self/mountinfo` to detect both cross-device mounts and same-device bind mounts."""
    target = _PROC_MOUNTINFO_PATH if mountinfo_path is None else mountinfo_path
    try:
        if not target.is_file():
            return {}
        raw_text = target.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return {}
    table: dict[Path, dict[str, Any]] = {}
    for line in raw_text.splitlines():
        parts = line.split()
        if len(parts) < 10 or "-" not in parts[6:]:
            continue
        sep_idx = parts.index("-", 6)
        if sep_idx + 2 >= len(parts):
            continue
        try:
            mount_id = int(parts[0])
            parent_id = int(parts[1])
        except ValueError:
            continue
        dev_id = parts[2]
        mount_root = _unescape_mountinfo_token(parts[3])
        mount_point_raw = _strip_nt_verbatim_prefix(_unescape_mountinfo_token(parts[4]))
        if not mount_point_raw or "\x00" in mount_point_raw:
            continue
        fstype = parts[sep_idx + 1]
        mount_source = parts[sep_idx + 2]
        mp_path = Path(mount_point_raw)
        table[mp_path] = {
            "mount_id": mount_id,
            "parent_id": parent_id,
            "dev_id": dev_id,
            "mount_root": mount_root,
            "mount_point": mp_path,
            "fstype": fstype,
            "mount_source": mount_source,
        }
    return table


def _read_linux_fd_mnt_id(fd: int) -> int | None:
    if fd < 0:
        return None
    if not _HAS_NATIVE_PROC_FDINFO and _PROC_FDINFO_DIR == Path("/proc/self/fdinfo"):
        return None
    try:
        raw = (_PROC_FDINFO_DIR / str(fd)).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    for line in raw.splitlines():
        if line.startswith("mnt_id:"):
            try:
                return int(line.split(":", 1)[1].strip())
            except ValueError:
                return None
    return None


def is_posix_mount_boundary(
    path: Path,
    *,
    parent_stat: os.stat_result | None = None,
    child_stat: os.stat_result | None = None,
    parent_mnt_id: int | None = None,
    child_mnt_id: int | None = None,
    mount_table: dict[Path, dict[str, Any]] | None = None,
) -> bool:
    """Return True if non-symlink `path` crosses a filesystem mount or Linux bind-mount boundary relative to its parent."""
    try:
        p = Path(_strip_nt_verbatim_prefix(os.fspath(path)))
    except (TypeError, ValueError):
        return True
    if p == Path(p.anchor):
        return False
    c_st = child_stat
    if c_st is None:
        try:
            c_st = p.lstat()
        except OSError:
            return False
    if stat.S_ISLNK(c_st.st_mode):
        return False
    p_st = parent_stat
    if p_st is None:
        try:
            p_st = p.parent.lstat()
        except OSError:
            p_st = None
    if p_st is not None and c_st.st_dev != p_st.st_dev:
        return True
    if (
        parent_mnt_id is not None
        and child_mnt_id is not None
        and child_mnt_id != parent_mnt_id
    ):
        return True
    tbl = _load_linux_mountinfo() if mount_table is None else mount_table
    return p in tbl


def _is_mount_crossing_allowed(
    *,
    parent_canonical: Path,
    child_canonical: Path,
    parent_stat: os.stat_result | None,
    child_stat: os.stat_result,
    parent_mnt_id: int | None,
    child_mnt_id: int | None,
    mount_table: dict[Path, dict[str, Any]],
    boundary_roots: set[Path],
    auth_mount_set: set[Path],
) -> bool:
    if not is_posix_mount_boundary(
        child_canonical,
        parent_stat=parent_stat,
        child_stat=child_stat,
        parent_mnt_id=parent_mnt_id,
        child_mnt_id=child_mnt_id,
        mount_table=mount_table,
    ):
        return True
    mnt_entry = mount_table.get(child_canonical)
    if mnt_entry is not None:
        mount_root = str(mnt_entry.get("mount_root") or "")
        mount_root_parts = [
            p for p in PurePosixPath(mount_root).parts if p not in ("", "/", ".")
        ]
        if any(p.lower() in {"04-hidden-set", ".gold"} for p in mount_root_parts):
            return False
        fstype = str(mnt_entry.get("fstype") or "").lower()
        if fstype in _PSEUDO_FSTYPES and child_canonical not in auth_mount_set:
            return False
    if _is_within_roots(parent_canonical, boundary_roots):
        return child_canonical in auth_mount_set
    return True


def _is_symlink_loop_error(exc: BaseException) -> bool:
    if isinstance(exc, RuntimeError):
        return True
    if isinstance(exc, OSError):
        if exc.errno == getattr(errno, "ELOOP", 40):
            return True
        if getattr(exc, "winerror", None) == 1921:
            return True
    return False


def _strip_nt_verbatim_prefix(raw_s: str) -> str:
    if os.name == "nt":
        if raw_s.startswith(("\\\\?\\UNC\\", "\\??\\UNC\\")):
            return "\\\\" + raw_s[8:]
        if (
            (raw_s.startswith("\\\\?\\") or raw_s.startswith("\\??\\"))
            and len(raw_s) >= 6
            and raw_s[5] == ":"
        ):
            return raw_s[4:]
    return raw_s


def _split_raw_segments(rest: str) -> list[str]:
    sep_chars = os.sep + (os.altsep or "")
    segs = [s for s in re.split(f"[{re.escape(sep_chars)}]+", rest) if s]
    if rest and rest[-1] in sep_chars and (not segs or segs[-1] != "."):
        segs.append(".")
    return segs


def _raw_anchor_and_segments(path: str | Path) -> tuple[Path, list[str]]:
    """Split path into root anchor and raw segments WITHOUT pre-collapsing `..` or dropping `.` / trailing slash directory constraints."""
    raw_s = _strip_nt_verbatim_prefix(os.fspath(path))
    p = Path(raw_s)
    if p.is_absolute():
        anchor = Path(p.anchor)
        rest = raw_s[len(p.anchor) :]
    elif p.root:
        # Windows root-relative path (`\foo\bar` without drive): anchored at current drive root.
        cwd = Path.cwd()
        anchor = Path(cwd.anchor)
        rest = raw_s[len(p.anchor) :]
    elif p.drive:
        # Windows drive-relative path (`C:foo\bar`): anchored at that drive's current working directory.
        drive_cwd = Path(os.path.abspath(f"{p.drive}."))
        anchor = Path(drive_cwd.anchor)
        drive_rest = os.fspath(drive_cwd)[len(drive_cwd.anchor) :]
        sub_raw = raw_s[len(p.drive) :]
        rest = f"{drive_rest}/{sub_raw}" if drive_rest else sub_raw
    else:
        cwd = Path.cwd()
        anchor = Path(cwd.anchor)
        cwd_rest = os.fspath(cwd)[len(cwd.anchor) :]
        rest = f"{cwd_rest}/{raw_s}" if cwd_rest else raw_s
    return anchor, _split_raw_segments(rest)


def _safe_resolve_root(
    root: str | Path,
    *,
    require_dir: bool = True,
) -> Path | None:
    """Strictly resolve an existing root segment-by-segment without folding `..` across missing or non-directory entries."""
    try:
        raw_s = os.fspath(root)
        if not isinstance(raw_s, str) or not raw_s or "\x00" in raw_s:
            return None
        cur, segs = _raw_anchor_and_segments(raw_s)
        cur = Path(_strip_nt_verbatim_prefix(os.fspath(cur.resolve(strict=True))))
        st_cur = cur.stat()
        if not stat.S_ISDIR(st_cur.st_mode):
            return None
        for seg in segs:
            if seg == "":
                continue
            if not stat.S_ISDIR(st_cur.st_mode):
                return None
            if seg == ".":
                continue
            if seg == "..":
                cur = Path(
                    _strip_nt_verbatim_prefix(
                        os.fspath(cur.resolve(strict=True).parent)
                    )
                )
                st_cur = cur.stat()
                continue
            nxt = cur / seg
            cur = Path(_strip_nt_verbatim_prefix(os.fspath(nxt.resolve(strict=True))))
            st_cur = cur.stat()
        if require_dir and not stat.S_ISDIR(st_cur.st_mode):
            return None
        return cur
    except (OSError, RuntimeError, TypeError, ValueError):
        return None


def _is_within_roots(real_path: Path, roots: set[Path]) -> bool:
    return bool(roots) and any(
        real_path == ar or real_path.is_relative_to(ar) for ar in roots
    )


def _expand_single_link_hop(
    cur: Path,
    link_path: Path,
    *,
    dir_fd: int | None = None,
    seg_name: str | None = None,
) -> tuple[Path, list[str]]:
    if (
        dir_fd is not None
        and dir_fd >= 0
        and seg_name is not None
        and _POSIX_DIR_FD_SUPPORTED
    ):
        raw_link = os.readlink(seg_name, dir_fd=dir_fd)
    else:
        raw_link = os.readlink(link_path)
    raw_target = _strip_nt_verbatim_prefix(raw_link)
    if not isinstance(raw_target, str) or not raw_target or "\x00" in raw_target:
        raise ValueError("invalid symlink target")
    tp = Path(raw_target)
    if tp.is_absolute():
        new_cur, hop_segs = _raw_anchor_and_segments(raw_target)
    elif tp.root and not tp.drive:
        new_cur = Path(cur.anchor)
        rest = raw_target[len(tp.root) :]
        hop_segs = _split_raw_segments(rest)
    elif tp.drive:
        new_cur, hop_segs = _raw_anchor_and_segments(raw_target)
    else:
        new_cur = cur
        hop_segs = _split_raw_segments(raw_target)
    return new_cur, hop_segs


def _segments_outside_authorized_ancestors(
    cand_anchor: Path,
    cand_segs: list[str],
    scope_roots: Iterable[Path],
) -> list[str]:
    """Strip the longest matching ancestor prefix of a valid existing scope root so host ancestor names (e.g. macOS `/private/var/...`) do not reject in-project files."""
    clean_cand = [s for s in cand_segs if s and s != "."]
    best_match = 0
    for root in scope_roots:
        if not root:
            continue
        variants: list[Path] = []
        try:
            raw_r = os.fspath(root)
            if not isinstance(raw_r, str) or "\x00" in raw_r:
                continue
            res_root = _safe_resolve_root(raw_r, require_dir=True)
            if res_root is None:
                continue
            variants.append(res_root)
            p_root = Path(_strip_nt_verbatim_prefix(raw_r))
            _, raw_r_segs = _raw_anchor_and_segments(raw_r)
            if ".." not in raw_r_segs and p_root != res_root:
                variants.append(p_root)
        except (OSError, RuntimeError, TypeError, ValueError):
            continue
        for variant in variants:
            r_anc, r_segs_raw = _raw_anchor_and_segments(variant)
            r_segs = [s for s in r_segs_raw if s and s != "."]
            if (
                r_anc == cand_anchor
                and len(clean_cand) >= len(r_segs)
                and clean_cand[: len(r_segs)] == r_segs
                and not any(s.lower() in {"04-hidden-set", ".gold"} for s in r_segs)
            ):
                best_match = max(best_match, len(r_segs))
    return clean_cand[best_match:]


def _has_prohibited_scoped_segments(
    cand_anchor: Path,
    cand_segs: list[str],
    scope_roots: Iterable[Path],
) -> bool:
    """Order-independent deny-wins prohibited-path check across all matching valid directory roots (or full path when outside all roots)."""
    clean_cand = [s for s in cand_segs if s and s != "."]
    matched_any_root = False
    for root in scope_roots:
        if not root:
            continue
        variants: list[Path] = []
        try:
            raw_r = os.fspath(root)
            if not isinstance(raw_r, str) or "\x00" in raw_r:
                continue
            res_root = _safe_resolve_root(raw_r, require_dir=True)
            if res_root is None:
                continue
            variants.append(res_root)
            p_root = Path(_strip_nt_verbatim_prefix(raw_r))
            _, raw_r_segs = _raw_anchor_and_segments(raw_r)
            if ".." not in raw_r_segs and p_root != res_root:
                variants.append(p_root)
        except (OSError, RuntimeError, TypeError, ValueError):
            continue
        for variant in variants:
            r_anc, r_segs_raw = _raw_anchor_and_segments(variant)
            r_segs = [s for s in r_segs_raw if s and s != "."]
            if (
                r_anc == cand_anchor
                and len(clean_cand) >= len(r_segs)
                and clean_cand[: len(r_segs)] == r_segs
                and not any(s.lower() in {"04-hidden-set", ".gold"} for s in r_segs)
            ):
                matched_any_root = True
                if is_prohibited_case_path(clean_cand[len(r_segs) :]):
                    return True
    if matched_any_root:
        return False
    check_segs = clean_cand
    if (
        sys.platform == "darwin"
        and cand_anchor == Path("/")
        and len(check_segs) >= 2
        and check_segs[0].lower() == "private"
        and check_segs[1].lower() in {"var", "tmp"}
    ):
        check_segs = check_segs[2:]
    return is_prohibited_case_path(check_segs)


def find_first_link_ancestor_top_down(
    path: str | Path,
    *,
    authorized_link_roots: Iterable[Path] = (),
    scope_roots: Iterable[Path] = (),
    authorized_mount_roots: Iterable[Path] = (),
) -> Path | None:
    """Inspect raw path segments from filesystem root downward via non-following lstat; reject unauthorized links, cross-boundary mounts/bind-mounts, and `..` after missing prefixes."""
    try:
        raw_check = os.fspath(path)
    except TypeError:
        return Path("?")
    if not isinstance(raw_check, str) or "\x00" in raw_check:
        return Path(str(raw_check).replace("\x00", "?"))

    authorized_roots_tuple = tuple(authorized_link_roots)
    scope_roots_tuple = tuple(scope_roots)
    authorized_mounts_tuple = tuple(authorized_mount_roots)
    auth_resolved: set[Path] = set()
    for r in authorized_roots_tuple:
        if not r:
            continue
        res_r = _safe_resolve_root(r)
        if res_r is not None:
            auth_resolved.add(res_r)
    resolved_scope: set[Path] = set()
    for sr in scope_roots_tuple:
        if not sr:
            continue
        res_sr = _safe_resolve_root(sr)
        if res_sr is not None:
            resolved_scope.add(res_sr)
    auth_mount_set: set[Path] = set()
    for mr in authorized_mounts_tuple:
        if not mr:
            continue
        res_mr = _safe_resolve_root(mr, require_dir=False)
        if res_mr is not None:
            auth_mount_set.add(res_mr)

    boundary_roots = resolved_scope | auth_resolved
    mount_table = _load_linux_mountinfo()

    cur, segs = _raw_anchor_and_segments(raw_check)
    inside_auth_root = False
    ever_entered_auth = False
    missing_depth = 0
    cur_is_dir = True
    symlink_hops = 0
    cur_stat: os.stat_result | None = None

    try:
        if auth_resolved or boundary_roots:
            cur = Path(_strip_nt_verbatim_prefix(os.fspath(cur.resolve(strict=True))))
        cur_stat = cur.lstat()
        inside_auth_root = _is_within_roots(cur, auth_resolved)
        ever_entered_auth = inside_auth_root
    except FileNotFoundError:
        missing_depth = 1
    except (OSError, RuntimeError, ValueError):
        if auth_resolved or boundary_roots:
            return cur

    pending: deque[tuple[str, Path | None]] = deque((s, None) for s in segs if s)
    while pending:
        seg, origin_link = pending.popleft()
        if seg == "":
            continue
        if seg == ".":
            if missing_depth == 0 and not cur_is_dir:
                return origin_link or (cur / ".")
            continue
        if seg == "..":
            if missing_depth > 0 or not cur_is_dir:
                return origin_link or (cur / "..")
            try:
                cur = Path(
                    _strip_nt_verbatim_prefix(
                        os.fspath(cur.resolve(strict=True).parent)
                    )
                )
                cur_stat = cur.lstat()
            except (OSError, RuntimeError, ValueError):
                return origin_link or (cur / "..")
            cur_is_dir = True
            inside_auth_root = _is_within_roots(cur, auth_resolved)
            if inside_auth_root:
                ever_entered_auth = True
            continue
        if missing_depth > 0:
            cur = cur / seg
            missing_depth += 1
            continue
        nxt = cur / seg
        try:
            st = nxt.lstat()
        except FileNotFoundError:
            if origin_link is not None:
                return origin_link
            cur = nxt
            missing_depth = 1
            continue
        except OSError:
            return origin_link or nxt
        if is_link_or_junction(nxt):
            if not inside_auth_root:
                if auth_resolved and origin_link is None and not ever_entered_auth:
                    try:
                        resolved_nxt = Path(
                            _strip_nt_verbatim_prefix(
                                os.fspath(nxt.resolve(strict=True))
                            )
                        )
                        if resolved_nxt in auth_resolved:
                            symlink_hops += 1
                            if symlink_hops > _MAX_SYMLINK_HOPS:
                                return nxt
                            st_res = resolved_nxt.stat()
                            cur = resolved_nxt
                            cur_stat = st_res
                            cur_is_dir = stat.S_ISDIR(st_res.st_mode)
                            inside_auth_root = cur_is_dir and _is_within_roots(
                                cur, auth_resolved
                            )
                            if inside_auth_root:
                                ever_entered_auth = True
                            continue
                    except (OSError, RuntimeError, ValueError):
                        return nxt
                return nxt
            symlink_hops += 1
            eff_origin = origin_link or nxt
            if symlink_hops > _MAX_SYMLINK_HOPS:
                return eff_origin
            try:
                new_cur, hop_segs = _expand_single_link_hop(cur, nxt)
                if new_cur != cur:
                    new_cur_real = Path(
                        _strip_nt_verbatim_prefix(
                            os.fspath(new_cur.resolve(strict=True))
                        )
                    )
                    st_nc = new_cur_real.stat()
                    cur = new_cur_real
                    cur_stat = st_nc
                    cur_is_dir = stat.S_ISDIR(st_nc.st_mode)
                inside_auth_root = _is_within_roots(cur, auth_resolved)
                if inside_auth_root:
                    ever_entered_auth = True
                for s in reversed(hop_segs):
                    pending.appendleft((s, eff_origin))
            except (OSError, RuntimeError, ValueError):
                return eff_origin
            continue
        next_canonical = nxt
        if auth_resolved or boundary_roots or mount_table:
            try:
                next_canonical = Path(
                    _strip_nt_verbatim_prefix(os.fspath(nxt.resolve(strict=True)))
                )
            except (OSError, RuntimeError, ValueError):
                return origin_link or nxt
        if not _is_mount_crossing_allowed(
            parent_canonical=cur,
            child_canonical=next_canonical,
            parent_stat=cur_stat,
            child_stat=st,
            parent_mnt_id=None,
            child_mnt_id=None,
            mount_table=mount_table,
            boundary_roots=boundary_roots,
            auth_mount_set=auth_mount_set,
        ):
            return origin_link or nxt
        cur = next_canonical
        cur_stat = st
        cur_is_dir = stat.S_ISDIR(st.st_mode)
        if auth_resolved:
            inside_auth_root = _is_within_roots(cur, auth_resolved)
            if inside_auth_root:
                ever_entered_auth = True
    return None


def file_sha256_streaming(
    path: Path | int,
    chunk_size: int = 262_144,
    *,
    close_fd: bool = False,
) -> str:
    """Stream SHA-256 of a Path or already-opened file descriptor in bounded chunks without reading multi-MiB files into RAM at once."""
    if (
        not isinstance(chunk_size, int)
        or isinstance(chunk_size, bool)
        or chunk_size <= 0
    ):
        raise ValueError("chunk_size must be a positive integer")
    h = hashlib.sha256()
    if isinstance(path, int) and not isinstance(path, bool):
        if path < 0:
            raise ValueError("file descriptor must be non-negative")
        try:
            try:
                os.lseek(path, 0, os.SEEK_SET)
            except OSError:
                pass
            while True:
                chunk = os.read(path, chunk_size)
                if not chunk:
                    break
                h.update(chunk)
        finally:
            if close_fd:
                try:
                    os.close(path)
                except OSError:
                    pass
        return h.hexdigest()
    with Path(path).open("rb") as fh:
        while True:
            chunk = fh.read(chunk_size)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _close_fd_quietly(fd: int) -> None:
    if fd >= 0:
        try:
            os.close(fd)
        except OSError:
            pass


def _open_canonical_dir_chain_posix(
    target_dir: Path,
    *,
    mount_table: dict[Path, dict[str, Any]],
    boundary_roots: set[Path],
    auth_mount_set: set[Path],
) -> tuple[
    str,
    int,
    os.stat_result | None,
    int | None,
    list[tuple[Path, os.stat_result, int | None]],
]:
    """Open canonical non-symlink directory `target_dir` step-by-step from root anchor via `openat(..., O_DIRECTORY | O_NOFOLLOW)`."""
    anc, raw_segs = _raw_anchor_and_segments(os.fspath(target_dir))
    segs = [s for s in raw_segs if s and s != "."]
    if ".." in segs:
        return "rejected", -1, None, None, []
    fd = -1
    next_fd = -1
    try:
        fd = os.open(os.fspath(anc), _DIR_OPEN_FLAGS)
        st_cur = os.fstat(fd)
        if not stat.S_ISDIR(st_cur.st_mode):
            _close_fd_quietly(fd)
            fd = -1
            return "rejected", -1, None, None, []
        cur_mnt = _read_linux_fd_mnt_id(fd)
        cur_path = Path(anc)
        history: list[tuple[Path, os.stat_result, int | None]] = [
            (cur_path, st_cur, cur_mnt)
        ]
        for seg in segs:
            nxt_path = cur_path / seg
            st_at = os.stat(seg, dir_fd=fd, follow_symlinks=False)
            if stat.S_ISLNK(st_at.st_mode):
                _close_fd_quietly(fd)
                fd = -1
                return "rejected", -1, None, None, []
            next_fd = os.open(seg, _DIR_OPEN_FLAGS, dir_fd=fd)
            st_next = os.fstat(next_fd)
            if not stat.S_ISDIR(st_next.st_mode) or (
                st_next.st_dev,
                st_next.st_ino,
            ) != (st_at.st_dev, st_at.st_ino):
                _close_fd_quietly(next_fd)
                next_fd = -1
                _close_fd_quietly(fd)
                fd = -1
                return "rejected", -1, None, None, []
            next_mnt = _read_linux_fd_mnt_id(next_fd)
            if not _is_mount_crossing_allowed(
                parent_canonical=cur_path,
                child_canonical=nxt_path,
                parent_stat=st_cur,
                child_stat=st_next,
                parent_mnt_id=cur_mnt,
                child_mnt_id=next_mnt,
                mount_table=mount_table,
                boundary_roots=boundary_roots,
                auth_mount_set=auth_mount_set,
            ):
                _close_fd_quietly(next_fd)
                next_fd = -1
                _close_fd_quietly(fd)
                fd = -1
                return "rejected", -1, None, None, []
            _close_fd_quietly(fd)
            fd = next_fd
            next_fd = -1
            cur_path = nxt_path
            st_cur = st_next
            cur_mnt = next_mnt
            history.append((cur_path, st_cur, cur_mnt))
        handed = fd
        fd = -1
        return "ok", handed, st_cur, cur_mnt, history
    except (FileNotFoundError, NotADirectoryError):
        return "absent", -1, None, None, []
    except OSError as exc:
        if _is_symlink_loop_error(exc) or exc.errno in {
            getattr(errno, "EMLINK", -1),
            getattr(errno, "EFTYPE", -1),
        }:
            return "rejected", -1, None, None, []
        return "inaccessible", -1, None, None, []
    finally:
        _close_fd_quietly(next_fd)
        _close_fd_quietly(fd)


def _probe_regular_file_readable_windows(real: Path) -> tuple[str, int]:
    """Open regular file `real` on platforms without `dir_fd` (`openat`) support and verify `fstat` regular-file identity."""
    fd = -1
    try:
        fd = os.open(real, _FILE_OPEN_FLAGS)
        st_fd = os.fstat(fd)
        if not stat.S_ISREG(st_fd.st_mode):
            return "rejected", -1
        handed = fd
        fd = -1
        return "admitted", handed
    except (FileNotFoundError, NotADirectoryError):
        return "absent", -1
    except IsADirectoryError:
        return "rejected", -1
    except OSError as exc:
        if _is_symlink_loop_error(exc) or exc.errno in {
            getattr(errno, "EMLINK", -1),
            getattr(errno, "EFTYPE", -1),
        }:
            return "rejected", -1
        return "inaccessible", -1
    finally:
        _close_fd_quietly(fd)


def _classify_and_open_readable_path(
    path: str | Path,
    *,
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
    keep_fd: bool = False,
) -> tuple[str, Path | None, int | None]:
    allowed_roots_tuple = tuple(allowed_roots)
    external_sdk_roots_tuple = tuple(external_sdk_roots)
    authorized_mounts_tuple = tuple(authorized_mount_roots)
    try:
        raw_s = os.fspath(path)
        if not isinstance(raw_s, str) or not raw_s or "\x00" in raw_s:
            return "rejected", None, None
        norm_raw_s = _strip_nt_verbatim_prefix(raw_s)
        raw = Path(norm_raw_s)
    except (TypeError, ValueError):
        return "rejected", None, None
    if not str(raw) or is_prohibited_case_path([raw.name]):
        return "rejected", None, None
    raw_anc, raw_segs = _raw_anchor_and_segments(norm_raw_s)
    if _has_prohibited_scoped_segments(
        raw_anc, raw_segs, (*allowed_roots_tuple, *external_sdk_roots_tuple)
    ):
        return "rejected", None, None

    resolved_allowed: list[Path] = []
    for root in allowed_roots_tuple:
        if not root:
            continue
        res_a = _safe_resolve_root(root, require_dir=True)
        if res_a is not None:
            resolved_allowed.append(res_a)
    resolved_sdk: list[Path] = []
    for sroot in external_sdk_roots_tuple:
        if not sroot:
            continue
        res_s = _safe_resolve_root(sroot, require_dir=True)
        if res_s is not None:
            resolved_sdk.append(res_s)
    auth_mount_set: set[Path] = set()
    for mroot in authorized_mounts_tuple:
        if not mroot:
            continue
        res_m = _safe_resolve_root(mroot, require_dir=False)
        if res_m is not None:
            auth_mount_set.add(res_m)

    auth_set = set(resolved_sdk)
    boundary_roots = set(resolved_allowed) | auth_set
    mount_table = _load_linux_mountinfo()
    use_dir_fd = _POSIX_DIR_FD_SUPPORTED

    cur = Path(raw_anc)
    cur_is_dir = True
    inside_auth_root = False
    ever_entered_auth = False
    symlink_hops = 0
    cur_dir_fd = -1
    cur_stat: os.stat_result | None = None
    cur_mnt_id: int | None = None
    history: list[tuple[Path, os.stat_result, int | None]] = []

    pinned_parent_fd = -1
    pinned_parent_canonical = cur
    pinned_parent_stat: os.stat_result | None = None
    pinned_parent_mnt_id: int | None = None
    pinned_leaf_name: str | None = None
    pinned_leaf_stat: os.stat_result | None = None
    leaf_fd = -1

    try:
        if auth_set or boundary_roots:
            try:
                cur = Path(
                    _strip_nt_verbatim_prefix(os.fspath(cur.resolve(strict=True)))
                )
            except (FileNotFoundError, NotADirectoryError):
                return "absent", None, None
            except (RuntimeError, ValueError):
                return "rejected", None, None
            except OSError as exc:
                if _is_symlink_loop_error(exc):
                    return "rejected", None, None
                return "inaccessible", None, None

        if use_dir_fd:
            st_init, fd_init, st_cur, mnt_cur, hist_init = (
                _open_canonical_dir_chain_posix(
                    cur,
                    mount_table=mount_table,
                    boundary_roots=boundary_roots,
                    auth_mount_set=auth_mount_set,
                )
            )
            if st_init != "ok":
                return st_init, None, None
            cur_dir_fd = fd_init
            cur_stat = st_cur
            cur_mnt_id = mnt_cur
            history = hist_init
        else:
            try:
                cur_stat = cur.lstat()
            except (FileNotFoundError, NotADirectoryError):
                return "absent", None, None
            except OSError as exc:
                if _is_symlink_loop_error(exc):
                    return "rejected", None, None
                return "inaccessible", None, None

        inside_auth_root = _is_within_roots(cur, auth_set)
        ever_entered_auth = inside_auth_root

        pending: deque[tuple[str, Path | None]] = deque(
            (s, None) for s in raw_segs if s
        )
        while pending:
            seg, origin_link = pending.popleft()
            if seg == "":
                continue
            if seg == ".":
                if not cur_is_dir:
                    return (
                        ("rejected", None, None)
                        if origin_link is not None
                        else ("absent", None, None)
                    )
                continue
            if not cur_is_dir:
                return (
                    ("rejected", None, None)
                    if origin_link is not None
                    else ("absent", None, None)
                )
            if seg == "..":
                if use_dir_fd:
                    p_fd = -1
                    try:
                        p_fd = os.open("..", _DIR_OPEN_FLAGS, dir_fd=cur_dir_fd)
                        st_p = os.fstat(p_fd)
                        if not stat.S_ISDIR(st_p.st_mode):
                            _close_fd_quietly(p_fd)
                            return "rejected", None, None
                        exp_idx = -2 if len(history) >= 2 else 0
                        exp_path, exp_st, _exp_mnt = history[exp_idx]
                        if (st_p.st_dev, st_p.st_ino) != (exp_st.st_dev, exp_st.st_ino):
                            _close_fd_quietly(p_fd)
                            return "rejected", None, None
                        p_mnt = _read_linux_fd_mnt_id(p_fd)
                        if len(history) >= 2:
                            history.pop()
                        _close_fd_quietly(cur_dir_fd)
                        cur_dir_fd = p_fd
                        p_fd = -1
                        cur = exp_path
                        cur_stat = st_p
                        cur_mnt_id = p_mnt
                        cur_is_dir = True
                    except (FileNotFoundError, NotADirectoryError):
                        _close_fd_quietly(p_fd)
                        return (
                            ("rejected", None, None)
                            if origin_link is not None
                            else ("absent", None, None)
                        )
                    except OSError as exc:
                        _close_fd_quietly(p_fd)
                        if _is_symlink_loop_error(exc):
                            return "rejected", None, None
                        return "inaccessible", None, None
                else:
                    try:
                        cur = Path(
                            _strip_nt_verbatim_prefix(
                                os.fspath(cur.resolve(strict=True).parent)
                            )
                        )
                        cur_stat = cur.lstat()
                        cur_is_dir = True
                    except (FileNotFoundError, NotADirectoryError):
                        return (
                            ("rejected", None, None)
                            if origin_link is not None
                            else ("absent", None, None)
                        )
                    except (RuntimeError, ValueError):
                        return "rejected", None, None
                    except OSError as exc:
                        if _is_symlink_loop_error(exc):
                            return "rejected", None, None
                        return "inaccessible", None, None
                inside_auth_root = _is_within_roots(cur, auth_set)
                if inside_auth_root:
                    ever_entered_auth = True
                continue

            nxt = cur / seg
            try:
                st_seg = nxt.lstat()
            except (FileNotFoundError, NotADirectoryError):
                return (
                    ("rejected", None, None)
                    if origin_link is not None
                    else ("absent", None, None)
                )
            except OSError as exc:
                if _is_symlink_loop_error(exc):
                    return "rejected", None, None
                return "inaccessible", None, None

            if stat.S_ISLNK(st_seg.st_mode) or is_link_or_junction(nxt):
                if not inside_auth_root:
                    if auth_set and origin_link is None and not ever_entered_auth:
                        try:
                            resolved_nxt = Path(
                                _strip_nt_verbatim_prefix(
                                    os.fspath(nxt.resolve(strict=True))
                                )
                            )
                            if resolved_nxt in auth_set:
                                symlink_hops += 1
                                if symlink_hops > _MAX_SYMLINK_HOPS:
                                    return "rejected", None, None
                                if use_dir_fd:
                                    _close_fd_quietly(cur_dir_fd)
                                    cur_dir_fd = -1
                                    st_re, fd_re, st_c_re, mnt_re, hist_re = (
                                        _open_canonical_dir_chain_posix(
                                            resolved_nxt,
                                            mount_table=mount_table,
                                            boundary_roots=boundary_roots,
                                            auth_mount_set=auth_mount_set,
                                        )
                                    )
                                    if st_re != "ok":
                                        return st_re, None, None
                                    cur_dir_fd = fd_re
                                    cur = resolved_nxt
                                    cur_stat = st_c_re
                                    cur_mnt_id = mnt_re
                                    history = hist_re
                                    cur_is_dir = True
                                else:
                                    st_res = resolved_nxt.stat()
                                    if not stat.S_ISDIR(st_res.st_mode):
                                        return "rejected", None, None
                                    cur = resolved_nxt
                                    cur_stat = st_res
                                    cur_is_dir = True
                                inside_auth_root = _is_within_roots(cur, auth_set)
                                if inside_auth_root:
                                    ever_entered_auth = True
                                continue
                        except (
                            FileNotFoundError,
                            NotADirectoryError,
                            RuntimeError,
                            ValueError,
                        ):
                            return "rejected", None, None
                        except OSError as exc:
                            if _is_symlink_loop_error(exc):
                                return "rejected", None, None
                            return "inaccessible", None, None
                    return "rejected", None, None

                symlink_hops += 1
                eff_origin = origin_link or nxt
                if symlink_hops > _MAX_SYMLINK_HOPS:
                    return "rejected", None, None
                try:
                    new_cur, hop_segs = _expand_single_link_hop(
                        cur,
                        nxt,
                        dir_fd=cur_dir_fd if use_dir_fd else None,
                        seg_name=seg,
                    )
                    if new_cur != cur:
                        new_cur_real = Path(
                            _strip_nt_verbatim_prefix(
                                os.fspath(new_cur.resolve(strict=True))
                            )
                        )
                        if use_dir_fd:
                            _close_fd_quietly(cur_dir_fd)
                            cur_dir_fd = -1
                            st_nc_res, fd_nc, st_nc_fd, mnt_nc, hist_nc = (
                                _open_canonical_dir_chain_posix(
                                    new_cur_real,
                                    mount_table=mount_table,
                                    boundary_roots=boundary_roots,
                                    auth_mount_set=auth_mount_set,
                                )
                            )
                            if st_nc_res != "ok":
                                return st_nc_res, None, None
                            cur_dir_fd = fd_nc
                            cur = new_cur_real
                            cur_stat = st_nc_fd
                            cur_mnt_id = mnt_nc
                            history = hist_nc
                            cur_is_dir = True
                        else:
                            st_nc = new_cur_real.stat()
                            cur = new_cur_real
                            cur_stat = st_nc
                            cur_is_dir = stat.S_ISDIR(st_nc.st_mode)
                    inside_auth_root = _is_within_roots(cur, auth_set)
                    if inside_auth_root:
                        ever_entered_auth = True
                    for s in reversed(hop_segs):
                        pending.appendleft((s, eff_origin))
                except (
                    FileNotFoundError,
                    NotADirectoryError,
                    RuntimeError,
                    ValueError,
                ):
                    return "rejected", None, None
                except OSError as exc:
                    if _is_symlink_loop_error(exc) or exc.errno == getattr(
                        errno, "EINVAL", 22
                    ):
                        return "rejected", None, None
                    return "inaccessible", None, None
                continue

            if use_dir_fd:
                try:
                    st_at = os.stat(seg, dir_fd=cur_dir_fd, follow_symlinks=False)
                except (FileNotFoundError, NotADirectoryError):
                    return (
                        ("rejected", None, None)
                        if origin_link is not None
                        else ("absent", None, None)
                    )
                except OSError as exc:
                    if _is_symlink_loop_error(exc):
                        return "rejected", None, None
                    return "inaccessible", None, None
                if stat.S_ISLNK(st_at.st_mode) or (
                    st_at.st_dev,
                    st_at.st_ino,
                ) != (st_seg.st_dev, st_seg.st_ino):
                    return "rejected", None, None

                next_canonical = cur / seg
                if stat.S_ISDIR(st_at.st_mode):
                    next_fd = -1
                    try:
                        next_fd = os.open(seg, _DIR_OPEN_FLAGS, dir_fd=cur_dir_fd)
                        st_fd = os.fstat(next_fd)
                    except (FileNotFoundError, NotADirectoryError):
                        _close_fd_quietly(next_fd)
                        return (
                            ("rejected", None, None)
                            if origin_link is not None
                            else ("absent", None, None)
                        )
                    except OSError as exc:
                        _close_fd_quietly(next_fd)
                        if _is_symlink_loop_error(exc) or exc.errno in {
                            getattr(errno, "EMLINK", -1),
                            getattr(errno, "EFTYPE", -1),
                        }:
                            return "rejected", None, None
                        return "inaccessible", None, None
                    if not stat.S_ISDIR(st_fd.st_mode) or (
                        st_fd.st_dev,
                        st_fd.st_ino,
                    ) != (st_at.st_dev, st_at.st_ino):
                        _close_fd_quietly(next_fd)
                        return "rejected", None, None
                    next_mnt = _read_linux_fd_mnt_id(next_fd)
                    if not _is_mount_crossing_allowed(
                        parent_canonical=cur,
                        child_canonical=next_canonical,
                        parent_stat=cur_stat,
                        child_stat=st_fd,
                        parent_mnt_id=cur_mnt_id,
                        child_mnt_id=next_mnt,
                        mount_table=mount_table,
                        boundary_roots=boundary_roots,
                        auth_mount_set=auth_mount_set,
                    ):
                        _close_fd_quietly(next_fd)
                        return "rejected", None, None
                    _close_fd_quietly(cur_dir_fd)
                    cur_dir_fd = next_fd
                    cur = next_canonical
                    cur_stat = st_fd
                    cur_mnt_id = next_mnt
                    cur_is_dir = True
                    history.append((cur, st_fd, next_mnt))
                else:
                    if not _is_mount_crossing_allowed(
                        parent_canonical=cur,
                        child_canonical=next_canonical,
                        parent_stat=cur_stat,
                        child_stat=st_at,
                        parent_mnt_id=cur_mnt_id,
                        child_mnt_id=None,
                        mount_table=mount_table,
                        boundary_roots=boundary_roots,
                        auth_mount_set=auth_mount_set,
                    ):
                        return "rejected", None, None
                    pinned_parent_fd = cur_dir_fd
                    cur_dir_fd = -1
                    pinned_parent_canonical = cur
                    pinned_parent_stat = cur_stat
                    pinned_parent_mnt_id = cur_mnt_id
                    pinned_leaf_name = seg
                    pinned_leaf_stat = st_at
                    cur = next_canonical
                    cur_stat = st_at
                    cur_is_dir = False
            else:
                next_canonical = nxt
                if auth_set or boundary_roots or mount_table:
                    try:
                        next_canonical = Path(
                            _strip_nt_verbatim_prefix(
                                os.fspath(nxt.resolve(strict=True))
                            )
                        )
                    except (FileNotFoundError, NotADirectoryError):
                        return (
                            ("rejected", None, None)
                            if origin_link is not None
                            else ("absent", None, None)
                        )
                    except (RuntimeError, ValueError):
                        return "rejected", None, None
                    except OSError as exc:
                        if _is_symlink_loop_error(exc):
                            return "rejected", None, None
                        return "inaccessible", None, None
                if not _is_mount_crossing_allowed(
                    parent_canonical=cur,
                    child_canonical=next_canonical,
                    parent_stat=cur_stat,
                    child_stat=st_seg,
                    parent_mnt_id=None,
                    child_mnt_id=None,
                    mount_table=mount_table,
                    boundary_roots=boundary_roots,
                    auth_mount_set=auth_mount_set,
                ):
                    return "rejected", None, None
                cur = next_canonical
                cur_stat = st_seg
                cur_is_dir = stat.S_ISDIR(st_seg.st_mode)

            if auth_set:
                inside_auth_root = _is_within_roots(cur, auth_set)
                if inside_auth_root:
                    ever_entered_auth = True

        if cur_is_dir or is_prohibited_case_path([cur.name]):
            return "rejected", None, None

        if use_dir_fd:
            if (
                pinned_parent_fd < 0
                or pinned_leaf_name is None
                or pinned_leaf_stat is None
                or not stat.S_ISREG(pinned_leaf_stat.st_mode)
            ):
                return "rejected", None, None
            try:
                real = Path(
                    _strip_nt_verbatim_prefix(os.fspath(cur.resolve(strict=True)))
                )
                st_real_lstat = real.lstat()
            except (FileNotFoundError, NotADirectoryError):
                return "absent", None, None
            except (RuntimeError, ValueError):
                return "rejected", None, None
            except OSError as exc:
                if _is_symlink_loop_error(exc):
                    return "rejected", None, None
                return "inaccessible", None, None
            if stat.S_ISLNK(st_real_lstat.st_mode) or (
                st_real_lstat.st_dev,
                st_real_lstat.st_ino,
            ) != (pinned_leaf_stat.st_dev, pinned_leaf_stat.st_ino):
                return "rejected", None, None
        else:
            try:
                real = Path(
                    _strip_nt_verbatim_prefix(os.fspath(cur.resolve(strict=True)))
                )
                st_real = real.stat()
            except (FileNotFoundError, NotADirectoryError):
                return "absent", None, None
            except (RuntimeError, ValueError):
                return "rejected", None, None
            except OSError as exc:
                if _is_symlink_loop_error(exc):
                    return "rejected", None, None
                return "inaccessible", None, None
            if not stat.S_ISREG(st_real.st_mode):
                return "rejected", None, None

        if is_prohibited_case_path([real.name]) or any(
            p.lower() in {"04-hidden-set", ".gold"} for p in real.parts
        ):
            return "rejected", None, None

        in_sdk_root = False
        for sroot in resolved_sdk:
            if real.is_relative_to(sroot):
                in_sdk_root = True
                rel_parts = real.relative_to(sroot).parts
                if is_prohibited_case_path(rel_parts) or any(
                    p.lower() in PROHIBITED_SDK_DIRNAMES for p in rel_parts
                ):
                    return "rejected", None, None

        matched_allowed = False
        for aroot in resolved_allowed:
            if real.is_relative_to(aroot):
                matched_allowed = True
                rel_parts = real.relative_to(aroot).parts
                if is_prohibited_case_path(rel_parts):
                    return "rejected", None, None

        in_scope = in_sdk_root or matched_allowed
        if not in_scope and allow_external_files:
            real_anc, real_segs = _raw_anchor_and_segments(os.fspath(real))
            if _has_prohibited_scoped_segments(
                real_anc, real_segs, (*resolved_allowed, *resolved_sdk)
            ) or any(p.lower() in PROHIBITED_SDK_DIRNAMES for p in real.parts):
                return "rejected", None, None
            in_scope = True

        if not in_scope:
            return "rejected", None, None

        if use_dir_fd:
            assert pinned_leaf_name is not None and pinned_leaf_stat is not None
            try:
                leaf_fd = os.open(
                    pinned_leaf_name,
                    _FILE_OPEN_FLAGS,
                    dir_fd=pinned_parent_fd,
                )
                st_leaf = os.fstat(leaf_fd)
            except (FileNotFoundError, NotADirectoryError):
                return "absent", None, None
            except IsADirectoryError:
                return "rejected", None, None
            except OSError as exc:
                if _is_symlink_loop_error(exc) or exc.errno in {
                    getattr(errno, "EMLINK", -1),
                    getattr(errno, "EFTYPE", -1),
                }:
                    return "rejected", None, None
                return "inaccessible", None, None
            if not stat.S_ISREG(st_leaf.st_mode) or (
                st_leaf.st_dev,
                st_leaf.st_ino,
            ) != (pinned_leaf_stat.st_dev, pinned_leaf_stat.st_ino):
                return "rejected", None, None
            leaf_mnt_id = _read_linux_fd_mnt_id(leaf_fd)
            if not _is_mount_crossing_allowed(
                parent_canonical=pinned_parent_canonical,
                child_canonical=real,
                parent_stat=pinned_parent_stat,
                child_stat=st_leaf,
                parent_mnt_id=pinned_parent_mnt_id,
                child_mnt_id=leaf_mnt_id,
                mount_table=mount_table,
                boundary_roots=boundary_roots,
                auth_mount_set=auth_mount_set,
            ):
                return "rejected", None, None
        else:
            probe_state, opened_fd = _probe_regular_file_readable_windows(real)
            if probe_state != "admitted":
                return probe_state, None, None
            leaf_fd = opened_fd

        if keep_fd:
            handed_fd = leaf_fd
            leaf_fd = -1
            return "admitted", real, handed_fd
        return "admitted", real, None
    finally:
        _close_fd_quietly(cur_dir_fd)
        _close_fd_quietly(pinned_parent_fd)
        _close_fd_quietly(leaf_fd)


def open_admitted_readable_fd(
    path: str | Path,
    *,
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
) -> tuple[str, Path | None, int | None]:
    """Race-free 4-state admission returning an already-opened regular-file fd (`('admitted', real, fd)`) pinned via step-by-step `openat` + `O_NOFOLLOW`."""
    return _classify_and_open_readable_path(
        path,
        allowed_roots=allowed_roots,
        external_sdk_roots=external_sdk_roots,
        allow_external_files=allow_external_files,
        authorized_mount_roots=authorized_mount_roots,
        keep_fd=True,
    )


def sha256_admitted_streaming(
    path: str | Path,
    *,
    chunk_size: int = 262_144,
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
) -> tuple[str, Path | None, str | None]:
    """Admit `path` and stream its SHA-256 directly from the admitted file descriptor without reopening the path."""
    if (
        not isinstance(chunk_size, int)
        or isinstance(chunk_size, bool)
        or chunk_size <= 0
    ):
        raise ValueError("chunk_size must be a positive integer")
    status, real, fd = open_admitted_readable_fd(
        path,
        allowed_roots=allowed_roots,
        external_sdk_roots=external_sdk_roots,
        allow_external_files=allow_external_files,
        authorized_mount_roots=authorized_mount_roots,
    )
    if status != "admitted" or real is None or fd is None:
        return status, None, None
    digest = file_sha256_streaming(fd, chunk_size=chunk_size, close_fd=True)
    return "admitted", real, digest


def read_admitted_bytes(
    path: str | Path,
    *,
    max_bytes: int | None = None,
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
) -> tuple[str, Path | None, bytes | None]:
    """Admit `path` and read its bytes directly from the admitted file descriptor without reopening the path."""
    if max_bytes is not None and (
        not isinstance(max_bytes, int) or isinstance(max_bytes, bool) or max_bytes < 0
    ):
        raise ValueError("max_bytes must be a non-negative integer or None")
    status, real, fd = open_admitted_readable_fd(
        path,
        allowed_roots=allowed_roots,
        external_sdk_roots=external_sdk_roots,
        allow_external_files=allow_external_files,
        authorized_mount_roots=authorized_mount_roots,
    )
    if status != "admitted" or real is None or fd is None:
        return status, None, None
    chunks: list[bytes] = []
    total = 0
    try:
        while True:
            step = 262_144 if max_bytes is None else min(262_144, max_bytes - total + 1)
            chunk = os.read(fd, max(step, 1))
            if not chunk:
                break
            total += len(chunk)
            if max_bytes is not None and total > max_bytes:
                return "rejected", None, None
            chunks.append(chunk)
    except OSError:
        return "inaccessible", None, None
    finally:
        _close_fd_quietly(fd)
    return "admitted", real, b"".join(chunks)


def read_admitted_text(
    path: str | Path,
    *,
    max_bytes: int | None = None,
    encoding: str = "utf-8",
    errors: str = "replace",
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
) -> tuple[str, Path | None, str | None]:
    """Admit `path` and decode text directly from the admitted file descriptor without reopening the path."""
    status, real, raw_bytes = read_admitted_bytes(
        path,
        max_bytes=max_bytes,
        allowed_roots=allowed_roots,
        external_sdk_roots=external_sdk_roots,
        allow_external_files=allow_external_files,
        authorized_mount_roots=authorized_mount_roots,
    )
    if status != "admitted" or real is None or raw_bytes is None:
        return status, None, None
    try:
        return "admitted", real, raw_bytes.decode(encoding, errors=errors)
    except UnicodeError:
        return "rejected", None, None


def classify_readable_path(
    path: str | Path,
    *,
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
) -> tuple[str, Path | None]:
    """4-state centralized file admission (`'admitted' | 'absent' | 'inaccessible' | 'rejected'`).

    Never invokes `os.path.lexists()`, which swallows `PermissionError` as `False`.
    """
    status, real, _ = _classify_and_open_readable_path(
        path,
        allowed_roots=allowed_roots,
        external_sdk_roots=external_sdk_roots,
        allow_external_files=allow_external_files,
        authorized_mount_roots=authorized_mount_roots,
        keep_fd=False,
    )
    return status, real


def admit_readable_path(
    path: str | Path,
    *,
    allowed_roots: Iterable[Path] = (),
    external_sdk_roots: Iterable[Path] = (),
    allow_external_files: bool = False,
    authorized_mount_roots: Iterable[Path] = (),
) -> Path | None:
    """Centralized admission gate before opening/hashing evidence, metadata, dependency, or auxiliary files."""
    status, real = classify_readable_path(
        path,
        allowed_roots=allowed_roots,
        external_sdk_roots=external_sdk_roots,
        allow_external_files=allow_external_files,
        authorized_mount_roots=authorized_mount_roots,
    )
    return real if status == "admitted" else None


def _source_echo_candidate(
    norm: str,
    project: Path,
    line: int | None,
    echo: str | None,
    message: str | None,
    evidence: dict[str, Any] | None,
) -> Path | None:
    if (
        not isinstance(line, int)
        or isinstance(line, bool)
        or line <= 0
        or not _source_echo_has_anchor(echo, message)
    ):
        return None
    filename = norm.rsplit("/", 1)[-1]
    if is_prohibited_case_path([filename]):
        return None
    if Path(filename).suffix.lower() not in _ECHO_SOURCE_SUFFIXES or any(
        c in norm for c in "<>\x00"
    ):
        return None
    if re.search(
        r"(?:^|/)(?:usr/local/Ascend|opt/[Aa]scend)(?:/|$)|/(?:tikcpp/tikcfw|asc/(?:include|impl))/",
        norm,
    ):
        return None
    try:
        raw_path = Path(norm)
        if "$" not in norm and any(
            p.is_symlink() or (hasattr(p, "is_junction") and p.is_junction())
            for p in (raw_path, *raw_path.parents)
        ):
            return None
        pending, visited, candidates = [(project, 0)], set(), set()
        entries = 0
        while pending:
            directory, depth = pending.pop()
            if depth > 64:
                return None
            real = directory.resolve(strict=True)
            if not real.is_relative_to(project) or real in visited:
                continue
            visited.add(real)
            # scandir failures are fatal to uniqueness; no ignored directory
            # lists or rglob permission-error suppression on this fallback.
            with os.scandir(real) as scan:
                for entry in scan:
                    entries += 1
                    if entries > _ECHO_MAX_TREE_ENTRIES:
                        return None
                    path = Path(entry.path).resolve(strict=True)
                    if not path.is_relative_to(project):
                        continue  # External aliases are outside the allowed scope.
                    if is_prohibited_case_path(path.relative_to(project).parts):
                        continue
                    if path.is_dir():
                        pending.append((path, depth + 1))
                    elif entry.name == filename and path.is_file():
                        candidates.add(
                            path
                        )  # Exact filename case; deduplicate aliases.
        matches = []
        for path in sorted(candidates):
            with path.open("rb") as stream:
                data = stream.read(_ECHO_MAX_SOURCE_BYTES + 1)
            if len(data) > _ECHO_MAX_SOURCE_BYTES or path.resolve(strict=True) != path:
                return None
            text = data.decode("utf-8").replace("\r\n", "\n").replace("\r", "\n")
            # Line splicing precedes C++ comment recognition. This fallback
            # deliberately declines such files instead of approximating a
            # preprocessor (including trigraph backslashes and spaced splices).
            if re.search(r"(?:\\|\?\?/)[ \t]*\n", text) or re.search(
                r'\b(?:u8|u|U|L)?R"', text
            ):
                return None
            visible_text = _echo_visible_code(text)
            if re.search(r"^\s*(?:#|%:)\s*(?:line\b|\d+\b)", visible_text, re.M):
                return None  # Includes comments in directives and the # digraph.
            # str.splitlines also splits VT/FF/NEL/Unicode separators, which
            # are not physical compiler line boundaries and can change after
            # comment masking. Both views must use the same physical LF lines.
            lines = text.split("\n")
            if line > len(lines) or lines[line - 1].strip(" \t") != echo.strip(" \t"):
                continue
            visible_line = visible_text.split("\n")[line - 1]
            if not _source_echo_has_anchor(visible_line, message):
                continue  # The apparent expression may be in a multiline comment.
            matches.append((path, data, text))
            if len(matches) > 1:
                return None
        if len(matches) == 1:
            path, data, text = matches[0]
            if evidence is not None:
                evidence.update(
                    source_sha256=hashlib.sha256(data).hexdigest(), source_text=text
                )
            return path
    except (OSError, RuntimeError, ValueError, UnicodeError):
        return None
    return None


def resolve_project_source(
    raw: str | Path,
    project: Path,
    *,
    reanchor: bool = False,
    external_roots: Iterable[str | Path] = (),
    source_line: int | None = None,
    source_echo: str | None = None,
    diagnostic_message: str | None = None,
    source_evidence: dict[str, Any] | None = None,
) -> Path | None:
    """Resolve a file owned by the explicit project, never a lexical escape.

    Relative paths may name a file below the project or include the explicit
    project directory name. Conflicting existing interpretations are ambiguous.
    Historical roots may be replaced using a unique directory suffix. A bare
    filename elsewhere in the tree cannot establish historical source identity.
    External declarations remain log evidence, but are not project-owned files.
    """
    try:
        raw_proj_s = os.fspath(project)
    except TypeError:
        return None
    if not isinstance(raw_proj_s, str) or "\x00" in raw_proj_s or "\x00" in str(raw):
        return None
    raw_project = Path(raw_proj_s)
    _, raw_proj_segs = _raw_anchor_and_segments(raw_proj_s)
    if any(p.lower() in {"04-hidden-set", ".gold"} for p in raw_proj_segs):
        return None
    resolved_project = _safe_resolve_root(raw_proj_s, require_dir=True)
    if resolved_project is None:
        return None
    project = resolved_project
    if any(p.lower() in {"04-hidden-set", ".gold"} for p in project.parts):
        return None
    norm = str(raw).replace("\\", "/").strip()
    if not norm:
        return None

    def owned(candidate: Path) -> Path | None:
        try:
            resolved = candidate.resolve(strict=True)
            if not (resolved.is_file() and resolved.is_relative_to(project)):
                return None
            if is_prohibited_case_path(resolved.relative_to(project).parts):
                return None
            return resolved
        except (OSError, RuntimeError, ValueError):
            return None

    path = Path(norm)
    parts = [part for part in norm.split("/") if part and part != "."]
    if path.is_absolute():
        p_anc, p_segs = _raw_anchor_and_segments(path)
        rel_parts = _segments_outside_authorized_ancestors(
            p_anc, p_segs, (raw_project, project)
        )
        if is_prohibited_case_path(rel_parts):
            return None
    elif is_prohibited_case_path(parts):
        return None
    candidate = path if path.is_absolute() else project / path
    direct = owned(candidate) if "$" not in norm else None
    if (
        not path.is_absolute()
        and len(parts) > 1
        and parts[0] == project.name
        and ".." not in parts
        and "$" not in norm
    ):
        # Logs produced from the project's parent commonly retain this prefix.
        # This is an explicit relative coordinate, not a historical suffix search.
        qualified_candidate = project.joinpath(*parts[1:])
        qualified = owned(qualified_candidate)
        try:
            direct_present = candidate.exists() or candidate.is_symlink()
            qualified_present = (
                qualified_candidate.exists() or qualified_candidate.is_symlink()
            )
        except (OSError, RuntimeError, ValueError):
            return None
        # An existing external link is a conflicting interpretation, not a
        # missing path that permits silently selecting the other local file.
        if (direct_present and direct is None) or (
            qualified_present and qualified is None
        ):
            return None
        if qualified is not None:
            if direct is not None and direct != qualified:
                return None
            return qualified
    if direct is not None:
        return direct
    # A known dependency root is external diagnostic evidence, even if a local
    # wrapper happens to have the same directory suffix. Do not guess SDK roots.
    for external in external_roots:
        if not external:
            continue
        # Linux log coordinates must retain their declared root even when an
        # offline Windows project and the current directory use different drives.
        # Native Path.resolve() would otherwise attach different drive letters.
        literal_root = PurePosixPath(str(external).replace("\\", "/"))
        literal_source = PurePosixPath(norm)
        if (
            literal_source.is_absolute()
            and literal_root.is_absolute()
            and literal_source.is_relative_to(literal_root)
        ):
            return None
        try:
            ext_res = _safe_resolve_root(external, require_dir=True)
            if ext_res is not None and candidate.resolve().is_relative_to(ext_res):
                return None
        except (OSError, RuntimeError, ValueError):
            continue
    if not parts or any(character in parts[-1] for character in "*?[]"):
        return None
    # An in-project link that resolves outside, or a parent traversal that did
    # not resolve inside, must not be retried as some unrelated suffix.
    try:
        lexical_inside = candidate.absolute().is_relative_to(project)
    except (OSError, RuntimeError, ValueError):
        lexical_inside = False
    if not reanchor or ".." in parts or (lexical_inside and "$" not in norm):
        return None
    # Match directory + filename (or a longer suffix), and require uniqueness
    # across the whole current tree rather than selecting the first basename.
    # The explicit project directory is part of this inferred identity too:
    # root-level files otherwise lose their only directory component. Never
    # include the current machine's absolute parent directories in the match.
    try:
        files = [
            (file, [project.name, *file.relative_to(project).as_posix().split("/")])
            for file in project.rglob(parts[-1])
            if file.is_file() and owned(file) is not None
        ]
    except (OSError, RuntimeError, ValueError, IndexError):
        return None
    for width in range(len(parts), 1, -1):
        suffix = parts[-width:]
        matches = {
            owned(file) for file, relative in files if relative[-width:] == suffix
        }
        matches.discard(None)
        if matches:
            return next(iter(matches)) if len(matches) == 1 else None
    return _source_echo_candidate(
        norm, project, source_line, source_echo, diagnostic_message, source_evidence
    )


def classify_source_path(path: str) -> str:
    lower = path.lower()
    if "op_host" in lower or lower.endswith("_host.cpp"):
        return "host"
    if "op_kernel" in lower or lower.endswith(".asc") or "kernel" in lower:
        return "kernel"
    return "unknown"


def guess_phase_from_file(path: str, fallback: str = "unknown_compile") -> str:
    kind = classify_source_path(path)
    if kind == "host":
        return "host_compile"
    if kind == "kernel":
        return "kernel_compile"
    return fallback


def redact_path(value: str) -> str:
    home = str(Path.home())
    project_root = str(PROJECT_ROOT)
    redacted = value.replace(home, "$HOME")
    redacted = redacted.replace(project_root, "$PROJECT_ROOT")
    return redacted


def line_number_for(text: str, pattern: str, regex: bool = False) -> int | None:
    for i, line in enumerate(text.splitlines(), 1):
        if re.search(pattern, line) if regex else pattern in line:
            return i
    return None


def file_snippet(path: Path, max_bytes: int = 200_000) -> str:
    try:
        data = path.read_bytes()
    except Exception:
        return ""
    if len(data) > max_bytes:
        data = data[:max_bytes]
    return data.decode("utf-8", errors="replace")

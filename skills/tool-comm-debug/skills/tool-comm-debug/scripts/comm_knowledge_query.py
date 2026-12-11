#!/usr/bin/env python3
# -*- coding: UTF-8 -*-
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

import argparse
import json
import os
import re
import shlex
import sys
from pathlib import Path, PureWindowsPath

sys.dont_write_bytecode = True

OFFLINE = (
    "NO_EXTERNAL_KNOWLEDGE_MOUNTED: no external cannbot-knowledge found; "
    "proceed with local $ASCEND_HOME_PATH headers, logs, and built-in references."
)
ROOT = "CANNBOT_KNOWLEDGE_ROOT"
PLATFORM = "CANNBOT_KNOWLEDGE_PLATFORM"
CORE = (
    "ops/ascendc/guides/communications/",
    "ops/ascendc/guides/shmem/",
    "ops/ascendc/guides/moe/",
    "common/platforms/concepts/",
    "runtime/",
    "graph/",
)
MODEL = re.compile(
    "comm|hccl|hcomm|shmem|hybm|hixl|urma|roce|mc2|moe|all_gather|reduce_scatter|"
    "all_to_all|all_reduce|p2p|ccu|stream|950|910|gloo|ring_attention|kv_transfer"
)
API = re.compile(
    "hccl|shmem|comm|sync|event|notify|barrier|distribute|all_gather|gather_matmul|"
    "reduce_scatter|all_to_all|all_reduce|moe|datacopypad|data_copy|"
    "ccu|ub_ctp|ubc_tp|nhr|omnipipe|microcode|aclgraph"
)
NOISE = "contrib/ascendc/optimizations/controlled_code_perturbation/"
LISTS = {"tags", "platforms", "sources", "cann_versions"}


def scalar(value):
    value = value.strip()
    if len(value) >= 2 and value[0] == value[-1]:
        if value[0] == "'":
            return value[1:-1].replace("''", "'")
        if value[0] == '"':
            return re.sub(r'\\(["\\])', r"\1", value[1:-1])
    return value


def _is_file(path):
    try:
        return path.is_file()
    except OSError:
        return False


def _is_dir(path):
    try:
        return path.is_dir()
    except OSError:
        return False


def settings(directory):
    file = directory / ".cannbot/knowledge.env"
    values = {}
    if _is_file(file):
        try:
            text = file.read_text(encoding="utf-8-sig")
        except (OSError, UnicodeDecodeError):
            return values
        for line in text.splitlines():
            try:
                tokens = shlex.split(line, comments=True)
            except ValueError:
                continue
            if tokens[:1] == ["export"]:
                tokens = tokens[1:]
            if len(tokens) == 1 and "=" in tokens[0]:
                key, value = tokens[0].split("=", 1)
                if key in (ROOT, PLATFORM):
                    values[key] = value
    return values


def bundle(path):
    base = Path(path).expanduser()
    for candidate in (base / "knowledge", base):
        if _is_file(candidate / "index.md"):
            return candidate.resolve()
    return None


def resolve_knowledge_root(explicit_root=None, cwd=None):
    start = Path(cwd or Path.cwd()).resolve()
    configured = explicit_root or os.environ.get(ROOT)
    if configured:
        return bundle(start / Path(configured).expanduser())
    ancestors = (start, *start.parents)
    for parent in ancestors:
        value = settings(parent).get(ROOT)
        if value:
            root = bundle(parent / Path(value).expanduser())
            if root:
                return root
        root = bundle(parent / ".cannbot/cannbot-knowledge")
        if root:
            return root
    for parent in ancestors:
        candidate = parent / "knowledge"
        if _is_file(candidate / "index.md") and any(
            _is_dir(candidate / name)
            for name in ("ops", "common", "model", "runtime", "graph")
        ):
            return candidate.resolve()
    home = Path.home()
    home_root = settings(home).get(ROOT)
    if home_root:
        root = bundle(home / Path(home_root).expanduser())
        if root:
            return root
    return bundle(home / ".cannbot/cannbot-knowledge")


def chip(value):
    name = value.strip().lower().removeprefix("ascend").lstrip(" _-")
    for prefix in ("910b", "950", "910c", "310p"):
        if name.startswith(prefix):
            return prefix
    if name.startswith(("910_95", "a5")):
        return "950"
    if name.startswith("a2"):
        return "910b"
    if name.startswith(("910_93", "a3")):
        return "910c"
    return name


def preferred_platform():
    configured = os.environ.get(PLATFORM)
    if configured:
        return configured
    start = Path.cwd().resolve()
    for parent in (start, *start.parents):
        value = settings(parent).get(PLATFORM)
        if value:
            return value
    return os.environ.get("CASE_SOC_TYPE", "")


def _strip_comment(value):
    quote = ""
    escaped = False
    for index, ch in enumerate(value):
        if escaped:
            escaped = False
        elif quote == '"' and ch == "\\":
            escaped = True
        elif quote:
            if ch == quote:
                quote = ""
        elif ch in ("'", '"') and (index == 0 or value[index - 1] in " \t[,"):
            quote = ch
        elif ch == "#" and (index == 0 or value[index - 1].isspace()):
            return value[:index].strip()
    return value.strip()


def frontmatter(text):
    match = re.match(
        r"\A---[ \t]*\r?\n(.*?)^---[ \t]*\r?$(?:\r?\n)?", text, re.M | re.S
    )
    if not match:
        return {}, text, 1
    fields = {}
    key = ""
    for line in match[1].splitlines():
        item = line.strip()
        if not item or item.startswith("#"):
            continue
        if item.startswith("- ") and key in LISTS:
            value = _strip_comment(item[2:])
            if key == "sources" and ": " in value:
                name, value = value.split(": ", 1)
                fields[key].append({name.strip(): scalar(_strip_comment(value))})
            else:
                fields[key].append(scalar(value))
        elif line[:1].isspace() and key:
            if (
                key == "sources"
                and fields.get(key)
                and isinstance(fields[key][-1], dict)
            ):
                name, sep, value = item.partition(": ")
                if sep:
                    fields[key][-1][name.strip()] = scalar(_strip_comment(value))
            elif key not in LISTS:
                prev = fields.get(key, "")
                fields[key] = f"{prev} {item}".strip() if prev else item
        elif ":" in line:
            key, raw_value = line.split(":", 1)
            key = key.strip()
            value = _strip_comment(raw_value)
            if key in LISTS:
                if value.startswith("[") and value.endswith("]"):
                    items = re.findall(
                        r"""\s*("(?:\\.|[^"\\])*"|'(?:''|[^'])*'|[^,]+?)\s*(?:,|$)""",
                        value[1:-1],
                    )
                    fields[key] = [scalar(v) for v in items if v.strip()]
                else:
                    fields[key] = [scalar(value)] if value else []
            elif value in (">", ">-", "|", "|-"):
                fields[key] = ""
            else:
                fields[key] = scalar(value)
    return fields, text[match.end() :], text.count("\n", 0, match.end()) + 1


def markdown(root, prefix="", *, skipped=None):
    try:
        with os.scandir(root) as entries:
            items = list(entries)
    except OSError:
        if skipped is not None:
            skipped.append(prefix.rstrip("/") or ".")
        return
    for entry in items:
        path = prefix + entry.name
        try:
            is_dir = entry.is_dir(follow_symlinks=False)
            is_file = (
                not is_dir
                and entry.name.lower().endswith(".md")
                and entry.is_file(follow_symlinks=False)
            )
        except OSError:
            if skipped is not None:
                skipped.append(path)
            continue
        if is_dir:
            if entry.name != ".git":
                yield from markdown(entry.path, path + "/", skipped=skipped)
        elif is_file:
            yield path


_LEFT_BOUNDARY = (
    r"(?:(?<![A-Za-z0-9])|(?<=[a-z0-9])(?=[A-Z])"
    r"|(?<=[A-Z])(?=[A-Z][a-z])|(?<=[A-Za-z])(?=[0-9]))"
)
_RIGHT_BOUNDARY = (
    r"(?:(?![A-Za-z0-9])|(?=[A-Z][a-z])"
    r"|(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Za-z])(?=[0-9]))"
)


def _term_pattern(term):
    escaped = re.escape(term)
    left = _LEFT_BOUNDARY if term[0].isascii() and term[0].isalnum() else ""
    right = _RIGHT_BOUNDARY if term[-1].isascii() and term[-1].isalnum() else ""
    if left or right:
        return re.compile(rf"{left}(?i:{escaped}){right}")
    return re.compile(escaped, re.IGNORECASE)


def _phrase_pattern(words):
    if len(words) == 1:
        return _term_pattern(words[0])
    body = r"[\s_-]*".join(re.escape(word) for word in words)
    left = _LEFT_BOUNDARY if words[0][0].isascii() and words[0][0].isalnum() else ""
    right = (
        _RIGHT_BOUNDARY if words[-1][-1].isascii() and words[-1][-1].isalnum() else ""
    )
    if left or right:
        return re.compile(rf"{left}(?i:{body}){right}")
    return re.compile(body, re.IGNORECASE)


def query_terms(query):
    split = re.sub(r"([A-Z])([A-Z][a-z])", r"\1_\2", query)
    split = re.sub(r"([a-z0-9])([A-Z])", r"\1_\2", split)
    split = re.sub(r"(?i)(?<![a-z])allto(?=_?all(?![a-z]))", "all_to", split)
    words = re.findall(r"[^\W_]+", split.lower())
    if not words:
        raise ValueError("query needs at least one word")
    unique_words = list(dict.fromkeys(words))
    raw_query = query.strip().lower()
    phrases = {
        raw_query,
        "-".join(words),
        "_".join(words),
        "".join(words),
        "".join(words[:-1]) + "_" + words[-1] if len(words) > 1 else words[0],
    }
    tokens = phrases | set(unique_words) | set(re.findall(r"\w+", query.lower()))
    word_patterns = [_term_pattern(word) for word in unique_words]
    phrase_patterns = [_phrase_pattern(words)]
    if not phrase_patterns[0].fullmatch(raw_query):
        phrase_patterns.append(_term_pattern(raw_query))
    return unique_words, phrases, tokens, word_patterns, phrase_patterns


def tier(path, tokens, phrases):
    stem = path.rsplit("/", 1)[-1][:-3]
    if stem in phrases:
        return (
            2 if path.startswith(("ops/ascendc/operators/", "ops/ascendc/apis/")) else 1
        )
    if path.startswith(CORE) or (
        MODEL.search(path)
        and path.startswith(
            (
                "model/inference/",
                "model/training/",
                "ops/ascendc/guides/",
                "ops/ascendc/runbooks/",
                "ops/shared/",
            )
        )
    ):
        return 1
    if path.startswith(("ops/ascendc/operators/", "ops/ascendc/apis/")):
        if API.search(path) or any(t in path for t in tokens):
            return 2
    return 3


def rank_card(
    root,
    path,
    level,
    platform,
    words,
    word_patterns,
    phrase_patterns,
    needles,
    *,
    require_phrase=False,
    is_fallback=False,
    skipped=None,
):
    try:
        with open(os.path.join(root, path), "rb") as file:
            raw = file.read()
    except OSError:
        if skipped is not None:
            skipped.append(path)
        return None
    if needles:
        folded = raw.lower()
        path_bytes = path.lower().encode()
        if not all(n in folded or n in path_bytes for n in needles):
            return None
    try:
        decoded = raw.decode("utf-8-sig")
    except UnicodeDecodeError:
        if skipped is not None:
            skipped.append(path)
        return None
    meta, body, first = frontmatter(decoded)
    stem = path.rsplit("/", 1)[-1][:-3]
    title = meta.get("title", stem)
    description = meta.get("description", "")
    header_fields = [title, description, *meta.get("tags", [])]
    header = " ".join(header_fields)
    stem_match = any(p.search(stem) for p in phrase_patterns)
    title_match = any(p.search(title) for p in phrase_patterns)
    header_phrase = any(
        p.search(field) for field in header_fields for p in phrase_patterns
    )
    body_phrase = any(p.search(body) for p in phrase_patterns)
    phrase_hit = stem_match or header_phrase or body_phrase
    header_hits = sum(bool(p.search(header)) for p in word_patterns)
    body_hits = sum(bool(p.search(body)) for p in word_patterns)
    all_words_hit = (
        False
        if require_phrase
        else all(
            bool(p.search(stem) or p.search(header) or p.search(body))
            for p in word_patterns
        )
    )
    if not (phrase_hit or all_words_hit):
        return None
    coverage = header_hits / len(words)
    text_score = 12 * (int(stem_match) + int(title_match)) + 6 * coverage
    if body_hits or body_phrase:
        text_score += 4 if body_phrase else 1 + 2 * body_hits / len(words)
    score = text_score
    platforms = meta.get("platforms", [])
    if platform:
        norm = [chip(p) for p in platforms]
        if platform in norm:
            score += 3.5
        elif not norm or "agnostic" in norm:
            score += 1.5
        else:
            score -= 6.0
    status = meta.get("status", "")
    updated = meta.get("updated_at", "")
    # ISO date digits preserve chronological order within the fractional bonus.
    digits = "".join(re.findall(r"\d", updated))[:14]
    score += float("0." + (digits or "0"))
    score += 4 * (level == 1) - 2 * int(is_fallback) + 1.5 * (status == "stable")
    if path.lower().startswith(NOISE) and score > 0:
        score *= 0.15
    snippets = []
    snippet_patterns = [*phrase_patterns, *word_patterns]
    for number, line in enumerate(body.splitlines(), first):
        if any(p.search(line) for p in snippet_patterns):
            snippets.append(f"L{number}: {line.strip()[:200]}")
            if len(snippets) == 2:
                break
    return (
        dict(
            path=path,
            title=title,
            description=description,
            type=meta.get("type", ""),
            status=status,
            updated_at=updated,
            platforms=platforms,
            snippets=snippets,
            score=score,
            fallback=is_fallback,
        ),
        text_score,
    )


def search(root, query, platform, k, scope, *, skipped=None):
    words, phrases, tokens, word_patterns, phrase_patterns = query_terms(query)
    require_phrase = not re.search(r"\s", query.strip())
    needles = [w.encode() for w in words] if all(w.isascii() for w in words) else []
    hits = []
    strong_primary = 0
    fallback = []
    for path in markdown(root, skipped=skipped):
        lower_path = path.lower()
        if lower_path.rsplit("/", 1)[-1] == "index.md":
            continue
        if scope == "comm" and lower_path.startswith(NOISE):
            continue
        level = tier(lower_path, tokens, phrases)
        if level == 3 and scope == "comm":
            fallback.append(path)
        else:
            ranked = rank_card(
                root,
                path,
                level,
                platform,
                words,
                word_patterns,
                phrase_patterns,
                needles,
                require_phrase=require_phrase,
                skipped=skipped,
            )
            if ranked:
                hit, text_score = ranked
                hits.append(hit)
                if text_score >= 6 and hit["score"] >= 6:
                    strong_primary += 1
    if scope == "comm" and strong_primary < k:
        for path in fallback:
            ranked = rank_card(
                root,
                path,
                3,
                platform,
                words,
                word_patterns,
                phrase_patterns,
                needles,
                require_phrase=require_phrase,
                is_fallback=True,
                skipped=skipped,
            )
            if ranked:
                hits.append(ranked[0])
    return sorted(hits, key=lambda hit: (-hit["score"], hit["fallback"], hit["path"]))[
        :k
    ]


def positive(value):
    n = int(value)
    if n < 1:
        raise argparse.ArgumentTypeError("expected a positive integer")
    return n


def main():
    parser = argparse.ArgumentParser(
        description="Query an external CANN knowledge bundle."
    )
    commands = parser.add_subparsers(dest="command", required=True)
    discover = commands.add_parser("discover")
    find = commands.add_parser("search")
    read = commands.add_parser("read")
    for command in (discover, find, read):
        command.add_argument("--knowledge-root")
        command.add_argument("--json", action="store_true")
    find.add_argument("--query", required=True)
    find.add_argument("--platform")
    find.add_argument("-k", type=positive, default=4)
    find.add_argument("--scope", choices=("comm", "all"), default="comm")
    read.add_argument("--card", required=True)
    read.add_argument("--start-line", type=positive, default=1)
    read.add_argument("--max-lines", type=positive, default=120)
    args = parser.parse_args()
    root = resolve_knowledge_root(args.knowledge_root)
    if root is None:
        result = dict(mounted=False, message=OFFLINE)
        plain = OFFLINE
    elif args.command == "discover":
        paths = list(markdown(root))
        count = sum(p.rsplit("/", 1)[-1].lower() != "index.md" for p in paths)
        result = dict(
            mounted=True,
            knowledge_root=str(root),
            markdown_count=len(paths),
            card_count=count,
        )
        plain = f"{root}\n{len(paths)} Markdown files, {count} cards"
    elif args.command == "search":
        platform = chip(args.platform or preferred_platform())
        skipped = []
        try:
            hits = search(
                root, args.query, platform, args.k, args.scope, skipped=skipped
            )
        except ValueError as exc:
            parser.error(str(exc))
        result = dict(
            mounted=True, platform=platform, results=hits, skipped=len(skipped)
        )
        lines = []
        for hit in hits:
            meta_line = (
                f"type={hit['type']}  status={hit['status']}"
                f"  platforms={hit['platforms']}  updated_at={hit['updated_at']}"
            )
            if hit.get("fallback"):
                meta_line += "  match=fallback"
            lines.extend(
                [
                    hit["path"],
                    hit["title"],
                    meta_line,
                    hit["description"],
                    *hit["snippets"],
                    "",
                ]
            )
        if skipped:
            notice = f"(skipped {len(skipped)} unreadable path(s))"
            plain = (
                "\n".join([*lines, notice]) if hits else f"No matching cards. {notice}"
            )
        else:
            plain = "\n".join(lines) if hits else "No matching cards."
    else:
        relative = Path(args.card)
        if (
            relative.anchor
            or PureWindowsPath(args.card).anchor
            or ".." in relative.parts
        ):
            parser.error("expected a bundle-relative card path")
        try:
            file = (root / relative).resolve(strict=True)
            if (
                not file.is_relative_to(root)
                or file.suffix.lower() != ".md"
                or not file.is_file()
            ):
                parser.error("expected a Markdown file inside the bundle")
            with file.open(encoding="utf-8-sig", newline=None) as stream:
                lines = []
                total_lines = 0
                for number, line in enumerate(stream, 1):
                    total_lines = number
                    if number >= args.start_line and len(lines) < args.max_lines:
                        lines.append(line.rstrip("\r\n"))
        except (OSError, RuntimeError, ValueError) as exc:
            parser.error(str(exc))
        end_line = args.start_line + len(lines) - 1 if lines else args.start_line - 1
        result = dict(
            mounted=True,
            path=relative.as_posix(),
            start_line=args.start_line,
            total_lines=total_lines,
            truncated=(end_line < total_lines),
            lines=lines,
        )
        plain_lines = [f"L{n}: {line}" for n, line in enumerate(lines, args.start_line)]
        if end_line < total_lines:
            plain_lines.append(
                f"(showing lines {args.start_line}..{end_line} of {total_lines})"
            )
        plain = "\n".join(plain_lines)
    print(json.dumps(result, ensure_ascii=True) if args.json else plain)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()

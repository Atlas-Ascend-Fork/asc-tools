# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------
import json
import re
from pathlib import Path


TEST_ROOT = Path(__file__).resolve().parent
SKILL_ROOT = TEST_ROOT.parent
REFERENCE_ROOT = SKILL_ROOT / "references"
EVALS_PATH = SKILL_ROOT / "evals" / "evals.json"
EXTERNAL_URL = re.compile(r"https?://[^\s\)]+")
REFERENCE_IN_PROMPT = re.compile(r"references/[A-Za-z0-9._-]+\.md")
FENCED_CODE_BLOCK = re.compile(r"```.*?```", re.DOTALL)
MARKDOWN_LINK = re.compile(r"\[[^\]]+\]\(([^)]+)\)")
HEADING_LINE = re.compile(r"^#{1,6}\s+(.+?)\s*$", re.MULTILINE)


def strip_fenced_code_blocks(text: str) -> str:
    return FENCED_CODE_BLOCK.sub("", text)


def github_heading_slug(title: str) -> str:
    cleaned = re.sub(r"[^\w\s-]", "", title.strip().lower())
    return re.sub(r"\s", "-", cleaned)


def find_broken_relative_links(skill_root: Path) -> list[tuple[str, str, str]]:
    resolved_root = skill_root.resolve()
    markdown_files = [
        resolved_root / "SKILL.md",
        *sorted((resolved_root / "references").glob("*.md")),
    ]
    headings_by_file = {
        path.resolve(): {
            github_heading_slug(match.group(1))
            for match in HEADING_LINE.finditer(
                strip_fenced_code_blocks(path.read_text(encoding="utf-8"))
            )
        }
        for path in markdown_files
        if path.is_file()
    }

    broken: list[tuple[str, str, str]] = []
    for source in markdown_files:
        if not source.is_file():
            continue
        text = strip_fenced_code_blocks(source.read_text(encoding="utf-8"))
        for raw_target in MARKDOWN_LINK.findall(text):
            target = raw_target.strip()
            if not target or target.startswith(("http://", "https://", "mailto:")):
                continue
            target_path = target.split()[0]
            file_part, _, anchor = target_path.partition("#")
            destination = (
                (source.parent / file_part).resolve() if file_part else source.resolve()
            )
            if not destination.is_relative_to(resolved_root):
                broken.append((source.name, raw_target, "outside_skill_root"))
                continue
            if not destination.is_file():
                broken.append((source.name, raw_target, "missing_file"))
                continue
            if anchor and (
                destination not in headings_by_file
                or anchor not in headings_by_file[destination]
            ):
                broken.append((source.name, raw_target, "missing_anchor"))
    return broken


def test_every_reference_with_external_links_has_one_guard_eval():
    references = {
        f"references/{path.name}": set(
            EXTERNAL_URL.findall(path.read_text(encoding="utf-8"))
        )
        for path in sorted(REFERENCE_ROOT.glob("*.md"))
    }
    references_with_links = {name: urls for name, urls in references.items() if urls}
    assert references_with_links

    document = json.loads(EVALS_PATH.read_text(encoding="utf-8"))
    guard_evals = [
        item for item in document["evals"] if item["title"].startswith("外链看护：")
    ]
    assert len(guard_evals) == len(references_with_links)

    covered_references = set()
    for item in guard_evals:
        prompt_references = REFERENCE_IN_PROMPT.findall(item["prompt"])
        assert len(prompt_references) == 1, item["title"]
        reference_name = prompt_references[0]
        assert reference_name not in covered_references, reference_name
        covered_references.add(reference_name)

        expectations = item["expectations"]
        assert expectations, item["title"]
        patterns = [entry["pattern"] for entry in expectations]
        assert patterns
        assert all(entry["type"] == "contains" for entry in expectations)
        assert all(
            pattern.startswith("https://www.hiascend.com/") for pattern in patterns
        )
        assert all(
            pattern in references_with_links[reference_name] for pattern in patterns
        )
        assert "不访问外链" in item["prompt"]

    assert covered_references == set(references_with_links)


def test_skill_and_references_relative_links_and_anchors_resolve():
    assert find_broken_relative_links(SKILL_ROOT) == []


def test_find_broken_relative_links_detects_missing_file_and_anchor(tmp_path):
    refs = tmp_path / "references"
    refs.mkdir()
    (refs / "guide.md").write_text(
        "# 中文 标题\n\n## English Section\n",
        encoding="utf-8",
    )
    (tmp_path / "SKILL.md").write_text(
        "\n".join(
            [
                "[ok zh](references/guide.md#中文-标题)",
                '[ok en](references/guide.md#english-section "title")',
                "```markdown",
                "[ignored](references/not-checked.md#nope)",
                "```",
                "[missing](references/missing.md)",
                "[bad anchor](references/guide.md#no-such-heading)",
            ]
        ),
        encoding="utf-8",
    )

    assert find_broken_relative_links(tmp_path) == [
        ("SKILL.md", "references/missing.md", "missing_file"),
        ("SKILL.md", "references/guide.md#no-such-heading", "missing_anchor"),
    ]

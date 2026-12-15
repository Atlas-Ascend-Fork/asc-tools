#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# ----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------------------------------------
"""run_evals.py — tool-perf-analysis executable regression

The case groups cover the diagnosis chain and the report cache, asserting the
facts / verdict / report products:
  A. verify_pipeline_pm.npu-rep (950 npu-compute, Pipeline+PcSampling only -- L0 path)
  B. result.npu-rep (950 npu-compute, all CSVs -- L1/L2 path)
  K. explicit kernel selection across partial metric tables (no fixture needed)
  C. msopprof_abs/ (A2 msopprof source, --soc a2 -- source B path)
  D. msopprof without --soc -> fail-loud guard
  E. unpack cache regression for generated REP containers (no device needed)
  F. non-finite CSV metrics stay missing and the facts JSON stays standard

Fixture policy (the repository forbids committing binary files):
  - .npu-rep files are binary collection products and are not committed.
    Cases A/B look for them locally and SKIP when absent:
      1. the directory named by TOOL_PERF_ANALYSIS_FIXTURES_DIR;
      2. TOOL_PERF_ANALYSIS_FIXTURE_VERIFY_PIPELINE_PM /
        TOOL_PERF_ANALYSIS_FIXTURE_RESULT pointing straight at a file;
      3. the local evals/fixtures/ directory (developer-provided, *.npu-rep is
        not tracked by git);
      4. the user cache directory ~/.cache/tool-perf-analysis/ (same names).
  - Case C ships plain-text CSV fixtures in the repository; K, D, E and F need
    no .npu-rep fixture.
  - When a fixture is missing, cases A/B are skipped (counted as SKIP, not as a
    failure); the other cases still run.

Exit code 0 = all green (SKIP is not a failure); non-zero = an assertion failed
(run this regression before delivering any script change).
"""

from __future__ import annotations

import csv
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
SKILL = HERE.parent

# .npu-rep fixture lookup table (the repository forbids binary files; no remote
# download). Environment variable -> expected filename:
# TOOL_PERF_ANALYSIS_FIXTURE_<KEY> points straight at a file.
FIXTURE_ENV_KEYS = {
    "verify_pipeline_pm.npu-rep": "VERIFY_PIPELINE_PM",
    "result.npu-rep": "RESULT",
}
# Lookup order: env single file > env directory > local evals/fixtures/ > user cache
FIXTURE_SEARCH_DIRS = (
    Path(__file__).resolve().parent / "fixtures",
    Path.home() / ".cache" / "tool-perf-analysis",
)

PASS, FAIL, SKIP = 0, 0, 0


def fetch_fixture(filename: str) -> Path | None:
    """Locate a local .npu-rep fixture; return None when absent (caller SKIPs).

    Lookup order (all local paths; no network requests):
      1. the file path named by TOOL_PERF_ANALYSIS_FIXTURE_<KEY>;
      2. the file of the same name under TOOL_PERF_ANALYSIS_FIXTURES_DIR;
      3. evals/fixtures/ (developer-provided; git does not track *.npu-rep);
      4. ~/.cache/tool-perf-analysis/.
    """
    import os

    env_key = FIXTURE_ENV_KEYS.get(filename)
    if env_key:
        direct = os.environ.get(f"TOOL_PERF_ANALYSIS_FIXTURE_{env_key}")
        if direct and Path(direct).is_file():
            return Path(direct)
    env_dir = os.environ.get("TOOL_PERF_ANALYSIS_FIXTURES_DIR")
    search = ([Path(env_dir)] if env_dir else []) + list(FIXTURE_SEARCH_DIRS)
    for d in search:
        cand = Path(d) / filename
        if cand.is_file() and cand.stat().st_size > 0:
            return cand
    return None


OPS_TUNE = sys.argv[1] if len(sys.argv) > 1 else None
if not OPS_TUNE:
    # Probe order matches diagnose.py: suite form (ops-verdict + ops-mechanism
    # under one root) and flat form (ops-* installed separately under
    # ~/.claude/skills/)
    for cand in (
        Path.home() / ".claude" / "skills" / "tool-ops-tune",
        SKILL.parent / "tool-ops-tune",
        SKILL.parent,  # flat form: skill directory siblings
        Path.home() / ".claude" / "skills",  # flat form: user skill directory
        *sorted(SKILL.parent.glob("asc-tools*/skills/tool-ops-tune")),
    ):
        if (cand / "ops-verdict").is_dir() and (cand / "ops-mechanism").is_dir():
            OPS_TUNE = str(cand)
            break
if not OPS_TUNE:
    print(
        "ERROR: tool-ops-tune not found (pass its path as the 1st argument)",
        file=sys.stderr,
    )
    sys.exit(2)


def check(name: str, cond: bool, detail: str = ""):
    global PASS, FAIL
    mark = "PASS" if cond else "FAIL"
    print(f"  [{mark}] {name}" + (f" - {detail}" if detail and not cond else ""))
    if cond:
        PASS += 1
    else:
        FAIL += 1


def skip_case(case_id: str, why: str) -> None:
    """Skip a whole case for an environment reason (e.g. no fixture): SKIP, not FAIL."""
    global SKIP
    SKIP += 1
    print(f"== {case_id}: SKIP - {why}")


def run_case(case_id: str, argv: list[str]) -> dict:
    outdir = Path(tempfile.mkdtemp(prefix=f"evals-{case_id}-"))
    cmd = [
        sys.executable,
        str(SKILL / "scripts" / "diagnose.py"),
        "--ops-tune",
        OPS_TUNE,
        "-o",
        str(outdir),
    ] + argv
    r = subprocess.run(cmd, capture_output=True, text=True)
    check(
        f"{case_id}: diagnose.py exit 0",
        r.returncode == 0,
        r.stdout[-300:] + r.stderr[-300:],
    )
    if r.returncode != 0:
        return {}
    facts = json.loads((outdir / "facts.json").read_text(encoding="utf-8"))
    verdict = json.loads((outdir / "verdict.json").read_text(encoding="utf-8"))
    md = (outdir / "report.md").read_text(encoding="utf-8")
    html = (outdir / "report.html").read_text(encoding="utf-8")
    check(f"{case_id}: report.md generated", len(md) > 500)
    check(f"{case_id}: report.html generated", len(html) > 2000)
    # Zero external dependencies: no outbound URLs, no external resource
    # attributes or rules (explicit conjunction; no and/or precedence surprise)
    html_nolink = html.replace(
        "https://gitcode.com/cann/asc-tools", ""
    )  # the report body may cite this URL as text
    no_url = (
        ("http://" not in html_nolink)
        and ("https://" not in html_nolink)
        and ("//" not in html_nolink.replace("\\", ""))
    )
    no_ext_ref = all(
        tok not in html.lower()
        for tok in (
            "src=",
            "href=",
            "url(",
            "@import",
            "<script",
            "<link",
            "<img",
            "<iframe",
        )
    )
    check(f"{case_id}: HTML has no external dependency", no_url and no_ext_ref)
    sections = (
        "## 1. 基本信息",
        "## 2. 瓶颈判定（问题）",
        "## 3. 证据（关键指标）",
        "## 4. 优化候选方案（机制路由）",
        "## 5. 数据缺口与补采建议",
    )
    for index, sec in enumerate(sections, start=1):
        # The check name stays English; the heading itself is report prose.
        check(f"{case_id}: md has the fixed section {index}", sec in md)
    return {"facts": facts, "verdict": verdict, "md": md, "html": html}


def case_a() -> None:
    print("== A. verify_pipeline_pm.npu-rep (950, Pipeline+PcSampling, L0 path) ==")
    rep = fetch_fixture("verify_pipeline_pm.npu-rep")
    if rep is None:
        skip_case(
            "A",
            "verify_pipeline_pm.npu-rep not found "
            "(place it in evals/fixtures/ or set TOOL_PERF_ANALYSIS_FIXTURES_DIR)",
        )
        return
    r = run_case("A", ["--rep", str(rep)])
    if not r:
        return
    f, v, md = r["facts"], r["verdict"], r["md"]
    check("A: soc detected as a5", f.get("soc") == "a5")
    check("A: chip 950PR_9599", "9599" in (f.get("chip") or ""))
    check(
        "A: operator gather_2d_custom",
        "gather_2d_custom" in ((f.get("op") or {}).get("Op Name") or ""),
    )
    check(
        "A: Task Duration 80.572",
        abs((f["scalars"].get("task_duration_us") or 0) - 80.572) < 0.01,
    )
    check(
        "A: top_stall_pct produced",
        abs((f["scalars"].get("top_stall_pct") or 0) - 98.73) < 0.1,
    )
    check(
        "A: PcSampling scoreboard_not_ready",
        (f.get("pcsampling") or {}).get("top_stall") == "scoreboard_not_ready",
    )
    hits = [x for x in v.get("findings", []) if x.get("status") == "HIT"]
    check(
        "A: verdict hits L0_STALL_DOMINANT",
        any(x["rule_id"] == "L0_STALL_DOMINANT" for x in hits),
    )
    check("A: report shows the human-readable stall name", "访存依赖等待" in md)
    check(
        "A: mechanism cards routed (pipeline/data-copy)",
        "pipeline" in md and "data-copy" in md and "tool-ops-tune" in md,
    )
    check(
        "A: data gap reported (PipeUtilization missing)",
        any(
            m.get("metric") == "block_stats"
            and "PipeUtilization.csv" in (m.get("reason") or "")
            for m in f.get("missing") or []
        ),
    )
    check("A: single-shot marked", "single-shot" in md)
    check("A: trace summary (VECTOR busy)", "VECTOR" in md)
    # This operator shows no MC2 evidence, so the verdict must not route any
    # mc2 mechanism card. Assert on verdict data rather than a constant.
    check(
        "A: no mc2 mechanism card (none is the correct outcome here)",
        not any(
            "mc2" in ref.lower()
            for hit in hits
            for ref in (hit.get("mechanism_refs") or [])
        ),
    )


def case_b() -> None:
    print("== B. result.npu-rep (950, all CSVs, L1/L2 path, AdaLayerNormV2) ==")
    rep = fetch_fixture("result.npu-rep")
    if rep is None:
        skip_case(
            "B",
            "result.npu-rep not found "
            "(place it in evals/fixtures/ or set TOOL_PERF_ANALYSIS_FIXTURES_DIR)",
        )
        return
    r = run_case("B", ["--rep", str(rep)])
    if not r:
        return
    f, v, md = r["facts"], r["verdict"], r["md"]
    check("B: soc a5", f.get("soc") == "a5")
    check(
        "B: operator AdaLayerNormV2",
        "AdaLayerNormV2" in ((f.get("op") or {}).get("Op Name") or ""),
    )
    s = f.get("block_stats") or {}
    check("B: 8 blocks", s.get("blocks") == 8)
    check("B: dominant pipe scalar", s.get("max_pipe") == "scalar")
    check(
        "B: scalar_ratio~61.7",
        abs(s.get("scalar_ratio_pct", {}).get("mean", 0) - 61.66) < 0.5,
    )
    check("B: aic all NA -> no cube_ratio (Vector core)", "cube_ratio_pct" not in s)
    check("B: no Task Log annotation", "无有效 Task Log" in md)
    hits = [x for x in v.get("findings", []) if x.get("status") == "HIT"]
    ids = {x["rule_id"] for x in hits}
    check("B: hits L2_UNDERUTILIZATION", "L2_UNDERUTILIZATION" in ids)
    check(
        "B: physical_cores=56 (HardwareInfo measured, 957b)",
        f["scalars"].get("physical_cores") == 56,
    )
    check("B: mechanism card embedded (ascendc-tiling)", "ascendc-tiling.md" in md)
    check(
        "B: gain discipline (typical gain, not a prediction for this operator)",
        "非本算子预测" in md,
    )
    check(
        "B: GM bandwidth 0.10% (rules out the memory-bound evidence)",
        (
            f["scalars"].get("gm_bw_usage_rate") is not None
            and f["scalars"]["gm_bw_usage_rate"] < 1
        ),
    )


def case_kernel_selection() -> None:
    """Use complete CLIs to keep every named CSV bound to the requested kernel."""
    print("== K. Explicit kernel selection across partial metric tables ==")
    fixture = HERE / "fixtures" / "msopprof_abs"
    with (fixture / "OpBasicInfo.csv").open() as stream:
        reader = csv.DictReader(stream)
        op_fields, op_rows = reader.fieldnames, list(reader)
    with (fixture / "PipeUtilization.csv").open() as stream:
        reader = csv.DictReader(stream)
        pipe_fields, pipe_rows = reader.fieldnames, list(reader)
    cases = [
        ("single-match", ["target_A"], ["target_A"], "target_A", "target_A", 40, 21, 0),
        (
            "named-with-empty-rows",
            ["target_A"],
            ["target_A", ""],
            "target_A",
            "target_A",
            40,
            21,
            0,
        ),
        (
            "multi-match",
            ["target_A", "other_B"],
            ["target_A", "other_B"],
            "target_A",
            "target_A",
            40,
            21,
            0,
        ),
        (
            "foreign-only-metrics",
            ["target_A", "other_B"],
            ["other_B"],
            "target_A",
            "target_A",
            0,
            None,
            4,
        ),
        ("absent-target", ["other_B"], ["other_B"], "target_A", None, 0, None, 4),
        ("no-selector-single", ["other_B"], ["other_B"], None, "other_B", 40, 91, 0),
        ("legacy-unnamed-pipe", ["target_A"], None, "target_A", "target_A", 40, 21, 0),
        (
            "no-selector-multi",
            ["target_A", "other_B"],
            ["target_A", "other_B"],
            None,
            None,
            80,
            None,
            4,
        ),
        (
            "multi-prefix-mismatch",
            ["target_A", "other_B"],
            ["target_A", "other_B"],
            "target_",
            None,
            80,
            None,
            4,
        ),
    ]
    cases.extend(
        [
            (
                "legacy-empty-name",
                ["target_A"],
                [""],
                "target_A",
                "target_A",
                40,
                91,
                0,
            ),
            (
                "legacy-whitespace-name",
                ["target_A"],
                [" \t "],
                "target_A",
                "target_A",
                40,
                91,
                0,
            ),
        ]
    )
    with tempfile.TemporaryDirectory(prefix="kernel-selection-") as temporary:
        root = Path(temporary)
        for (
            name,
            op_names,
            metric_names,
            selector,
            expected_op,
            blocks,
            hit,
            verdict_exit,
        ) in cases:
            if hit is not None:
                hit /= 100
            folder = root / name
            folder.mkdir()

            def write_csv(filename, fields, rows):
                with (folder / filename).open("w", newline="") as stream:
                    writer = csv.DictWriter(stream, fieldnames=fields)
                    writer.writeheader()
                    writer.writerows(rows)

            write_csv(
                "OpBasicInfo.csv",
                op_fields,
                [{**op_rows[0], "Op Name": kernel} for kernel in op_names],
            )
            if metric_names is None:
                write_csv("PipeUtilization.csv", pipe_fields, pipe_rows)
            else:
                write_csv(
                    "PipeUtilization.csv",
                    pipe_fields + ["Op Name"],
                    [
                        {**row, "Op Name": kernel}
                        for kernel in metric_names
                        for row in pipe_rows
                    ],
                )
            write_csv(
                "L2Cache.csv",
                ["Op Name", "aiv_total_hit_rate(%)"],
                [
                    {
                        "Op Name": kernel,
                        "aiv_total_hit_rate(%)": 21 if kernel == "target_A" else 91,
                    }
                    for kernel in (metric_names or ["target_A"])
                ],
            )
            write_csv(
                "ResourceConflictRatio.csv",
                [
                    "Op Name",
                    "aiv_vec_stu_cflt_ratio",
                    "aiv_vec_ldu_cflt_ratio",
                    "aiv_vec_sfu_cflt_ratio",
                ],
                [
                    {
                        "Op Name": kernel,
                        "aiv_vec_stu_cflt_ratio": 0.1,
                        "aiv_vec_ldu_cflt_ratio": 0.2,
                        "aiv_vec_sfu_cflt_ratio": 0.3,
                    }
                    for kernel in (metric_names or ["target_A"])
                ],
            )
            selected = ["--kernel-name", selector] if selector else []
            facts_path = folder / "facts.json"
            facts_run = subprocess.run(
                [
                    sys.executable,
                    str(SKILL / "scripts" / "extract_facts.py"),
                    "--prof",
                    str(folder),
                    "--soc",
                    "a2",
                    "-o",
                    str(facts_path),
                    *selected,
                ],
                capture_output=True,
                text=True,
                timeout=30,
            )
            check(
                f"K/{name}: complete facts CLI",
                facts_run.returncode == 0,
                facts_run.stderr[-300:],
            )
            if facts_run.returncode:
                continue
            facts = json.loads(facts_path.read_text(encoding="utf-8"))
            scalars = facts["scalars"]
            check(
                f"K/{name}: operator identity",
                (facts.get("op") or {}).get("Op Name") == expected_op,
            )
            check(
                f"K/{name}: block identity",
                facts["block_stats"].get("blocks") == blocks,
            )
            check(f"K/{name}: L2 identity", scalars.get("l2_hit_rate") == hit)
            if name in {"foreign-only-metrics", "absent-target"}:
                check(
                    f"K/{name}: foreign scalars absent",
                    not {
                        "icache_miss_rate",
                        "mte2_active_bw_pct_of_peak",
                        "l2_hit_rate",
                    }.intersection(scalars),
                )
                check(
                    f"K/{name}: missing metrics retained",
                    any(item["metric"] == "l2_hit_rate" for item in facts["missing"]),
                )
            if name in {"foreign-only-metrics", "absent-target"}:
                missing = {item["metric"]: item["reason"] for item in facts["missing"]}
                for metric in ("icache_miss_rate", "l2_hit_rate", "block_stats"):
                    reason = missing.get(metric, "")
                    check(
                        f"K/{name}: {metric} missing identity",
                        "target_A" in reason and "other_B" in reason,
                    )
                if name == "absent-target":
                    check(
                        f"K/{name}: missing operator identity",
                        "target_A" in missing.get("op_info", ""),
                    )
            for source in ("msprof", "npu-compute"):
                if source == "npu-compute":
                    write_csv(
                        "L2Cache.csv",
                        ["Op Name", "aiv_read_hit_rate"],
                        [
                            {
                                "Op Name": kernel,
                                "aiv_read_hit_rate": 0.21
                                if kernel == "target_A"
                                else 0.91,
                            }
                            for kernel in (metric_names or ["target_A"])
                        ],
                    )
                bridge_path = folder / f"bridge-{source}.json"
                bridge = subprocess.run(
                    [
                        sys.executable,
                        str(
                            Path(OPS_TUNE)
                            / "ops-collect"
                            / "scripts"
                            / "facts_bridge.py"
                        ),
                        "--manifest",
                        str(folder),
                        "--soc",
                        "a2",
                        "--source",
                        source,
                        "--no-db",
                        "--output",
                        str(bridge_path),
                        *selected,
                    ],
                    capture_output=True,
                    text=True,
                    timeout=30,
                )
                check(
                    f"K/{name}/{source}: complete facts bridge CLI",
                    bridge.returncode == 0,
                    bridge.stderr[-300:],
                )
                if bridge.returncode:
                    continue
                bridged = json.loads(bridge_path.read_text(encoding="utf-8"))
                check(
                    f"K/{name}/{source}: bridge L2 identity",
                    bridged["scalars"].get("l2_hit_rate") == hit,
                )
                if source == "npu-compute":
                    check(
                        f"K/{name}/{source}: bridge component identity",
                        bridged["scalars"].get("vec_total_cflt_ratio")
                        == (60 if hit is not None else None),
                    )
                if name in {"foreign-only-metrics", "absent-target"}:
                    bridge_missing = {
                        item["metric"]: item["reason"] for item in bridged["missing"]
                    }
                    metrics = ["l2_hit_rate"]
                    if source == "npu-compute":
                        metrics.append("vec_total_cflt_ratio")
                    for metric in metrics:
                        reason = bridge_missing.get(metric, "")
                        check(
                            f"K/{name}/{source}: {metric} missing identity",
                            "target_A" in reason and "other_B" in reason,
                        )
            verdict_path = folder / "direct-verdict.json"
            verdict_run = subprocess.run(
                [
                    sys.executable,
                    str(Path(OPS_TUNE) / "ops-verdict" / "scripts" / "verdict.py"),
                    "--rules",
                    str(
                        Path(OPS_TUNE) / "ops-verdict" / "rules" / "L1-single-core.yaml"
                    ),
                    "--csv",
                    str(folder / "PipeUtilization.csv"),
                    "--soc",
                    "a2",
                    "-o",
                    str(verdict_path),
                    *selected,
                ],
                capture_output=True,
                text=True,
                timeout=30,
            )
            check(
                f"K/{name}: complete verdict CLI",
                verdict_run.returncode == verdict_exit,
                verdict_run.stderr[-300:],
            )
            diagnosed = folder / "diagnosed"
            diagnose_run = subprocess.run(
                [
                    sys.executable,
                    str(SKILL / "scripts" / "diagnose.py"),
                    "--ops-tune",
                    OPS_TUNE,
                    "--prof",
                    str(folder),
                    "--soc",
                    "a2",
                    "-o",
                    str(diagnosed),
                    *selected,
                ],
                capture_output=True,
                text=True,
                timeout=30,
            )
            check(
                f"K/{name}: complete diagnosis status",
                (diagnose_run.returncode == 0) == (verdict_exit == 0),
                diagnose_run.stderr[-300:],
            )
            check(
                f"K/{name}: report publication",
                (diagnosed / "report.md").exists() == (verdict_exit == 0),
            )


def case_c() -> None:
    print("== C. msopprof_abs (A2 msopprof source, --soc a2 path) ==")
    r = run_case(
        "C", ["--prof", str(HERE / "fixtures" / "msopprof_abs"), "--soc", "a2"]
    )
    if not r:
        return
    f, v, md = r["facts"], r["verdict"], r["md"]
    check("C: source_tool msopprof", f.get("source_tool") == "msopprof")
    check("C: soc a2 (explicit)", f.get("soc") == "a2")
    check(
        "C: OpBasicInfo stands in for OpInfoSummary (abs_kernel / 5.8us / blockDim 40)",
        (f.get("op") or {}).get("Op Name") == "abs_kernel"
        and abs((f["scalars"].get("task_duration_us") or 0) - 5.8) < 0.01
        and f["scalars"].get("block_dim") == 40,
    )
    hits = [x for x in v.get("findings", []) if x.get("status") == "HIT"]
    ids = {x["rule_id"] for x in hits}
    check("C: hits L1_SCALAR_BOUND (scalar 94%)", "L1_SCALAR_BOUND" in ids)
    check(
        "C: hits L2_CORE_TAIL / IMBALANCE",
        "L2_CORE_TAIL" in ids or "L2_IMBALANCE_SEVERE" in ids,
    )
    s = f.get("block_stats") or {}
    check(
        "C: pipe sum >115% (SIMT parallel-scale reading)",
        (s.get("pipe_sum_mean_pct") or 0) > 115,
    )
    check("C: parallel-scale note present in report", "多 pipe 并行" in md)
    check(
        "C: same mechanism card expanded only once (ascendc-tiling)",
        md.count("机制卡正文：ascendc-tiling.md") == 1,
    )
    check(
        "C: msopprof re-collection command", "msopprof" in md and "--aic-metrics" in md
    )
    check("C: L2 hit gap reported", "l2_hit_rate" in md)


def case_d() -> None:
    """D. msopprof source without --soc -> fail loud (no silent A2/A5 scale mix-up)."""
    print("== D. msopprof without --soc (fail-loud guard) ==")
    cmd = [
        sys.executable,
        str(SKILL / "scripts" / "diagnose.py"),
        "--ops-tune",
        OPS_TUNE,
        "--prof",
        str(HERE / "fixtures" / "msopprof_abs"),
        "-o",
        "/tmp/evals-nosoc",
    ]
    r = subprocess.run(cmd, capture_output=True, text=True)
    check("D: missing --soc exits non-zero", r.returncode != 0)
    check("D: error message points at --soc", "--soc" in (r.stderr + r.stdout))


def case_e() -> None:
    """Run the generated-report cache regressions through this eval entry."""
    print("== E. unpack cache regressions ==")
    r = subprocess.run(
        [sys.executable, str(SKILL / "tests" / "test_unpack_cache.py")],
        capture_output=True,
        text=True,
        timeout=180,
    )
    print(r.stdout, end="")
    if r.returncode:
        print(r.stderr, file=sys.stderr)
    check("E: generated-report cache regressions", r.returncode == 0)


def case_f():
    print("== F. non-finite CSV metrics stay missing and facts stay standard JSON ==")
    fixture = HERE / "fixtures" / "msopprof_abs"
    variants = [
        ("5.8", 5.8),
        ("0", 0.0),
        ("1e-3", 0.001),
        ("nan", None),
        ("NaN", None),
        ("NAN", None),
        ("+nan", None),
        ("-NaN", None),
        ("inf", None),
        ("+inf", None),
        ("-inf", None),
        ("Infinity", None),
        ("+Infinity", None),
        ("-Infinity", None),
        ("1e309", None),
        ("-1e309", None),
        ("NA", None),
        ("N/A", None),
        ("", None),
    ]

    def reject_constant(value):
        raise ValueError(f"non-finite JSON constant: {value}")

    baseline = None
    with tempfile.TemporaryDirectory(prefix="evals-finite-") as temporary:
        root = Path(temporary)
        for index, (token, expected) in enumerate(variants):
            prof = root / f"prof-{index}"
            shutil.copytree(fixture, prof)
            opinfo = prof / "OpBasicInfo.csv"
            with opinfo.open(encoding="utf-8", newline="") as stream:
                reader = csv.DictReader(stream)
                fields, rows = reader.fieldnames, list(reader)
            for row in rows:
                row["Task Duration(us)"] = token
            with opinfo.open("w", encoding="utf-8", newline="") as stream:
                writer = csv.DictWriter(stream, fieldnames=fields)
                writer.writeheader()
                writer.writerows(rows)
            output = root / f"facts-{index}.json"
            result = subprocess.run(
                [
                    sys.executable,
                    str(SKILL / "scripts" / "extract_facts.py"),
                    "--prof",
                    str(prof),
                    "--soc",
                    "a2",
                    "-o",
                    str(output),
                ],
                capture_output=True,
                text=True,
            )
            facts, detail = None, result.stderr[-300:]
            try:
                facts = json.loads(
                    output.read_text(encoding="utf-8"),
                    parse_constant=reject_constant,
                )
            except (OSError, ValueError) as error:
                detail = str(error)
            if index == 0 and facts is not None:
                baseline = facts["scalars"]
            wanted = dict(baseline or {})
            if expected is None:
                wanted.pop("task_duration_us", None)
            else:
                wanted["task_duration_us"] = expected
            check(
                f"F: {token!r} standard JSON and finite/missing scalars",
                result.returncode == 0
                and baseline is not None
                and facts is not None
                and facts["scalars"] == wanted,
                detail,
            )


def main() -> int:
    print(f"tool-perf-analysis evals (ops-tune = {OPS_TUNE})")
    case_a()
    case_b()
    case_kernel_selection()
    case_c()
    case_d()
    case_e()
    case_f()
    print(
        f"\n{'=' * 50}\nPASS {PASS} / FAIL {FAIL}" + (f" / SKIP {SKIP}" if SKIP else "")
    )
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

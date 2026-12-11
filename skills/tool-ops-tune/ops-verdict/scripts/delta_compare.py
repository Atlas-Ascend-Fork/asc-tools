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
"""delta_compare.py — 前后对比硬校验（口径一致性 + 精度门禁 + 噪声带三段结论）

设计对齐（docs/ops-tune-design.md §6 数据契约体系）：
  - HARD_KEYS 口径不一致 → exit 2 拒绝比较（性能数字在口径漂移下无意义）。
  - MECHANISM_KEYS（tiling_key/block_dim）默认 WARN 写入报告；--strict 恢复禁比
    （分核/tiling 类优化本身就会改变这两个字段——这是对优化本质的建模）。
  - 精度门禁（第三道，脚本化，三态）：precision 枚举外取值（含键缺失 None）→ exit 2
    （fail-closed 值域校验——precision 直读边界外 result.json，非法值不得静默放行）；
    == fail → exit 2；unverified（collect 侧占位哨兵，精度未验证）→ 结论降级 PROVISIONAL + WARN。
  - 噪声带三段结论（实测纪律）：±5% 内不判收益也不判劣化 → 加采样轮次。

用法：
  python3 delta_compare.py --baseline baseline/result.json --after round-01/result.json \
      --output comparison.md
"""

from __future__ import annotations

import argparse
import datetime
import json
import sys
from pathlib import Path

HARD_KEYS = (
    "op",
    "soc",
    "mode",
    "timing_method",
    "baseline_kind",
    "cann_version",
    "device_id",
    "shape",
    "dtype",
    "format",
    "warmup",
    "repeat",
)
MECHANISM_KEYS = ("tiling_key", "block_dim")
NOISE_BAND = 0.05  # ±5%：噪声带内不归因（run 间噪声 >5% 时小于噪声的收益不得宣称）

# 精度三态口径（pass / fail / unverified）与 PROVISIONAL 前缀契约：
# prov_mark 产出行形态为 f"**{prov_mark}结论词...**"（见下方 md 列表 f"**{conclusion}**"），
# batch_pipeline.parse_conclusion / render_html.conclusion_of 按同一 PROV_MARK 剥离前缀——
# 三处必须同步，改措辞须连同消费方一起改（跨文件契约）。
PRECISION_STATES = ("pass", "fail", "unverified")
PRECISION_UNVERIFIED = "unverified"
PROV_MARK = "PROVISIONAL (precision unverified): "  # 结论行前缀（不含 **；行首 ** 由 md 模板加）


def load(p: str) -> dict:
    return json.loads(Path(p).read_text(encoding="utf-8"))


def fmt_speedup(b, a):
    if b and a and a > 0:
        return b / a
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description="前后对比硬校验")
    ap.add_argument(
        "--baseline", required=True, help="snapshot.py 产出的基线 result.json"
    )
    ap.add_argument("--after", required=True, help="优化后 result.json（同口径）")
    ap.add_argument("--output", required=True, help="comparison.md 输出")
    ap.add_argument(
        "--strict",
        action="store_true",
        help="机制变量（tiling_key/block_dim）差异也算口径不一致",
    )
    ap.add_argument("--noise-band", type=float, default=NOISE_BAND)
    args = ap.parse_args()
    if not 0 <= args.noise_band < 1:
        ap.error(
            "--noise-band must be a finite non-negative number below 1 (0 <= noise-band < 1)"
        )

    base, after = load(args.baseline), load(args.after)

    # ---- 门禁 1：口径硬校验 ----
    hard = tuple(HARD_KEYS) + (MECHANISM_KEYS if args.strict else ())
    diffs = [
        f"{k}: {base.get(k)!r} != {after.get(k)!r}"
        for k in hard
        if base.get(k) is not None
        and after.get(k) is not None
        and base.get(k) != after.get(k)
    ]
    if diffs:
        print(
            "ERROR: baseline and after calibers disagree; comparison forbidden:\n  "
            + "\n  ".join(diffs),
            file=sys.stderr,
        )
        print(
            "Any caliber field change requires rebuilding the baseline (cross-caliber comparison ban).",
            file=sys.stderr,
        )
        return 2
    # 口径键缺失留痕（issue #308）：任一侧缺失的 HARD 键跳过比对，但口径
    # 不完整必须可见——不静默放行后直接产出 KEEP/REVERT 结论（snapshot 的
    # HARD 字段缺省即 None，直连路径下两侧均缺会被整体吞掉）。
    missing_side = [
        (
            k,
            "missing on both sides"
            if (base.get(k) is None and after.get(k) is None)
            else "missing on one side",
            f"baseline={'missing' if base.get(k) is None else base.get(k)!r}"
            f" / after={'missing' if after.get(k) is None else after.get(k)!r}",
        )
        for k in hard
        if base.get(k) is None or after.get(k) is None
    ]
    if missing_side:
        print(
            "WARN: caliber keys missing (missing keys are excluded from the hard check; this conclusion rests on"
            " incomplete caliber data; fill them in on the snapshot side and re-compare):\n"
            + "\n".join(
                f"  {k} [{which}]: {detail}" for k, which, detail in missing_side
            ),
            file=sys.stderr,
        )

    # ---- 门禁 2：精度门禁（第三道）----
    # unverified 哨兵（collect_cases 占位产出）：精度未测过 ≠ 精度通过——
    # 此前空精度被上游补成 pass，本门禁永真放行（伪 Green：--from-collect
    # 直连链路可产出 KEEP 归档而精度从未验证）。unverified 不阻断（采集期
    # 精度本就未跑），但结论降级 PROVISIONAL 并 stderr WARN——填真值
    # （pass/fail）重比后才升级正式结论。
    # 值域校验（fail-closed）：precision 直读边界外 result.json（--snapshots
    # 手工对/文件被改/旧工具产出），键缺失（None）或枚举外取值（拼写错误）
    # 必须显式拒绝——只拦 fail 的黑名单形态会让非法值静默当作已验证放行，
    # 在伪 Green 防护位上开新后门。
    precision_states = (base.get("precision"), after.get("precision"))
    unverified_side = [
        n
        for n, s in (("baseline", base), ("after", after))
        if s.get("precision") == PRECISION_UNVERIFIED
    ]
    # 白名单判定（检视 P1，fail-closed）：缺失/未知值与 fail 同判 exit 2——
    # 黑名单（仅拒 fail）会把缺 precision 的手写/旧版 result.json 静默放行为
    # 正式结论，比修复前的「非 pass 即拒绝」更宽松（伪 Green 换入口复现）。
    # 合法三态走 PRECISION_STATES 单点定义。
    if any(s not in PRECISION_STATES for s in precision_states):
        print(
            "ERROR: illegal precision value; must be pass/fail/unverified (unverified"
            " is the only sentinel and downgrades to PROVISIONAL) "
            f"(baseline={base.get('precision')!r}, after={after.get('precision')!r})",
            file=sys.stderr,
        )
        return 2
    if any(s == "fail" for s in precision_states):
        print(
            "ERROR: precision gate failed (results with precision=fail must not yield performance conclusions) "
            f"(baseline={base.get('precision')}, after={after.get('precision')}); "
            "unverified is not rejected but downgrades to PROVISIONAL",
            file=sys.stderr,
        )
        return 2
    if unverified_side:
        print(
            "WARN: precision unverified ("
            + "/".join(unverified_side)
            + " side(s) have precision=unverified): "
            "conclusion downgraded to PROVISIONAL -- fill in the real Phase 4 precision values"
            " (edit perf_data.csv and rerun this comparison) before it can serve as a formal archive basis",
            file=sys.stderr,
        )

    # 机制变量 WARN ----
    mech_warns = [
        f"{k}: {base.get(k)!r} -> {after.get(k)!r}"
        for k in MECHANISM_KEYS
        if base.get(k) is not None
        and after.get(k) is not None
        and base.get(k) != after.get(k)
    ]

    b_us, a_us = base.get("kernel_avg_us"), after.get("kernel_avg_us")
    speedup = fmt_speedup(b_us, a_us)

    # ---- 三段结论 ----
    provisional = bool(unverified_side)
    prov_mark = PROV_MARK if provisional else ""
    if speedup is None:
        conclusion = (
            f"{prov_mark}UNRESOLVED: no comparable kernel_avg_us"
            " (or marked partial/dry_run)"
        )
        action = (
            "Fill in the performance data or switch timing caliber, then re-compare"
        )
    elif speedup > 1 + args.noise_band:
        conclusion = (
            f"{prov_mark}KEEP: speedup={speedup:.3f}x"
            f" (>{1 + args.noise_band:.2f}, beyond the noise band)"
        )
        action = (
            "KEEP: retain this round and proceed to the next single-variable iteration"
        )
    elif speedup < 1 - args.noise_band:
        conclusion = (
            f"{prov_mark}REVERT: speedup={speedup:.3f}x (<{1 - args.noise_band:.2f})"
        )
        action = (
            "REVERT: roll back this round's changes; after rolling back, rerun to confirm the"
            " baseline level before the next round"
        )
    else:
        conclusion = (
            f"{prov_mark}NOISE: {speedup:.3f}x,"
            f" within ±{args.noise_band * 100:.0f}%: neither a gain nor a regression"
        )
        # F9：repeat 是 HARD key——翻倍复测必须「以新 repeat 同步重采基线与优化侧、
        # 重建快照（新目录）后再比」，直接翻倍 after 会被口径硬校验 exit 2 拒绝
        action = (
            "Re-measure with more sampling rounds (double repeat): with the new repeat, **re-collect both the"
            " baseline and the optimized side** and rebuild both snapshots in a new directory before comparing"
            " (repeat is part of the caliber fingerprint; doubling only one side is rejected by the HARD check);"
            " if it still falls inside the band, treat it as having no stable gain"
        )

    # 误差指纹对照（精度数字必须同量级）
    err_lines = []
    for k in ("mismatch", "max_abs_err", "max_rel_err"):
        bv, av = base.get(k), after.get(k)
        if bv is not None or av is not None:
            err_lines.append(f"| {k} | {bv} | {av} |")

    # ---- 抖动诊断段（分布字段存在时输出；缺失时向后兼容不输出）----
    jitter_lines = []
    for k in ("kernel_p50_us", "kernel_p95_us", "kernel_max_us"):
        bv, av = base.get(k), after.get(k)
        if bv is not None or av is not None:
            jitter_lines.append(f"| {k} | {bv} | {av} |")
    jitter_notes = []
    for side_name, snap in (("baseline", base), ("after", after)):
        p50, p95, avg = (
            snap.get("kernel_p50_us"),
            snap.get("kernel_p95_us"),
            snap.get("kernel_avg_us"),
        )
        if p50 is not None and p95 is not None and avg:
            if p50 * 2 < p95:
                jitter_notes.append(
                    f"{side_name}: p95（{p95}）> 2×p50（{p50}）——疑似双峰分布，"
                    "先查是否有两种稳态（如 DVFS 档位 / 缓存对齐边界）再下结论"
                )
            elif p95 / avg > 1.5:
                jitter_notes.append(
                    f"{side_name}: p95 偏离均值 {p95 / avg:.2f}x——长尾显著，"
                    "单均值口径下噪声带结论的置信度不足"
                )
    b_p50, b_p95 = base.get("kernel_p50_us"), base.get("kernel_p95_us")
    a_p50, a_p95 = after.get("kernel_p50_us"), after.get("kernel_p95_us")
    if b_p50 and b_p95 and a_p50 and a_p95:
        if (b_p95 / b_p50) < (a_p95 / a_p50) * 0.5:
            jitter_notes.append(
                "优化侧 p95/p50 比值显著大于基线（≥2x）——收益集中在快轮次、"
                "长尾反而恶化时，geomean/avg 口径可能掩盖劣化"
            )

    md = [
        f"# 前后对比：{base.get('op')} — {after.get('variant', 'optimized')}",
        "",
        f"- 生成时间：{datetime.datetime.now().isoformat(timespec='seconds')}",
        f"- 口径：{base.get('soc')} / CANN {base.get('cann_version')} / device {base.get('device_id')}"
        f" / timing={base.get('timing_method')} / warmup={base.get('warmup')} repeat={base.get('repeat')}",
        f"- 精度：baseline={base.get('precision')}  after={after.get('precision')}"
        f"（工程现有测试口径；unverified=未验证，结论 PROVISIONAL）",
        "",
        "## 结论",
        "",
        f"**{conclusion}**",
        "",
        f"处置：{action}",
        "",
        "## 数据",
        "",
        "| 项 | baseline | after |",
        "|---|---|---|",
        f"| kernel_avg_us | {b_us} | {a_us} |",
        f"| speedup | — | {speedup if speedup is None else round(speedup, 3)} |",
        f"| status | {base.get('status')} | {after.get('status')} |",
        *err_lines,
    ]
    if missing_side:
        # 审计留痕进 comparison.md（与终端 WARN 同源）：报告消费方沿口径链回溯时
        # 可见「结论建立在口径不完整数据上」，不依赖翻终端日志
        md += [
            "",
            "## 口径完整性",
            "",
            *[
                f"- ⚠ {k} [{which}]：{detail}——缺失键未参与硬校验，建议补齐后重比"
                for k, which, detail in missing_side
            ],
        ]
    if mech_warns:
        md += [
            "",
            "## 机制变量（预期内变化，WARN 记录）",
            "",
            *[f"- {w}" for w in mech_warns],
        ]
    if jitter_lines:
        md += [
            "",
            "## 抖动诊断（分布字段）",
            "",
            "| 项 | baseline | after |",
            "|---|---|---|",
            *jitter_lines,
        ]
        if jitter_notes:
            md += ["", *[f"- ⚠ {n}" for n in jitter_notes]]
    if base.get("verdict_file") or after.get("verdict_file"):
        md += [
            "",
            "## 关联判定书",
            "",
            f"- baseline verdict: {base.get('verdict_file')}",
            f"- after verdict: {after.get('verdict_file')}",
        ]

    out = Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"conclusion: {conclusion}")
    print(f"action: {action}")
    if mech_warns:
        print("WARN mechanism variable change (expected): " + "; ".join(mech_warns))
    print(f"-> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

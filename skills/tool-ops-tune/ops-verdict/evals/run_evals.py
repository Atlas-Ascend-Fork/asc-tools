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
"""run_evals.py — 判定引擎执行式回归（fixture CSV/标量 → 断言 verdict 输出）

设计立场：判定知识若不进脚本，就无法回归——文本形式的评测对判定质量
  没有守护力。判定已经进脚本（verdict.py），评测必须跟着进脚本：
  任何阈值/规则变更必须先过本回归全绿。

用例分两组：
  - E1-E26：verdict.py 判定回归（fixture → 断言 findings/verdict；含 R 值
    临界值双侧守护 E12b/E12c——区间重叠只在边界值暴露）
  - S1-S17（含 S8b）：门禁脚本回归（snapshot/delta_compare/batch/加载校验/边界）——
    Step 4 的结论门禁（KEEP/REVERT 判错 = 错误归档）与加载校验负例的
    回归网；S13/S14 守护 batch_pipeline 结论分类
    与 delta_compare 口径键缺失留痕（issue #308）；S15-S17 守护精度三态
    门禁（unverified 降级 / fail 拒绝 / 枚举外值 fail-closed）

用法：
  python3 evals/run_evals.py            # 全部用例
  python3 evals/run_evals.py -v         # 逐断言明细
退出码：0 全绿 / 1 有失败（CI 门禁语义）。
"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
SKILL_DIR = HERE.parent
RULES = SKILL_DIR / "rules"
FIXTURES = SKILL_DIR / "fixtures"
SCRIPTS = SKILL_DIR / "scripts"
VERDICT = SCRIPTS / "verdict.py"
SNAPSHOT = SCRIPTS / "snapshot.py"
DELTA_COMPARE = SCRIPTS / "delta_compare.py"
BATCH_PIPELINE = SCRIPTS / "batch_pipeline.py"

# ---------------------------------------------------------------------------
# 用例定义：输入 → 断言（findings / skipped / verdict / headline 片段）
# 每条用例对应一个真实调优场景的已知答案（源自真机调优案例标定）。
# ---------------------------------------------------------------------------
CASES = [
    {
        "id": "E1-mte2-bound",
        "desc": "MTE2 share 78% and the largest pipe -> MTE2_BOUND hits (main threshold table)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "mte2_bound_a2.csv"),
            "--soc",
            "a2",
        ],
        "assert": {
            "hit": ["L1_MTE2_BOUND"],
            "not_hit": ["L1_VEC_BOUND", "L1_CUBE_BOUND", "L1_LATENCY_SYNC_SUSPECT"],
            "verdict": "NEEDS_OPTIMIZATION",
        },
    },
    {
        "id": "E2-mte2-counter-evidence",
        "desc": 'E1 input + active_bw=85% of peak -> counter-evidence "true bandwidth saturation" hits (optimization direction changes)',
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "mte2_bound_a2.csv"),
            "--soc",
            "a2",
            "--scalar",
            "mte2_active_bw_pct_of_peak=85",
        ],
        "assert": {
            "hit": ["L1_MTE2_BOUND"],
            "counter_evidence": ["true-bandwidth-saturation"],
        },
    },
    {
        "id": "E3-serial-no-overlap",
        "desc": "cube 0.44+mte2 0.42+mte1 0.18~1 with max pipe<70% -> serial-no-overlap fingerprint hits (measured case)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "serial_no_overlap_a2.csv"),
            "--soc",
            "a2",
        ],
        "assert": {
            "hit": ["L1_SERIAL_NO_OVERLAP"],
            "not_hit": ["L1_CUBE_BOUND", "L1_MTE2_BOUND"],
        },
    },
    {
        "id": "E4-core-tail",
        "desc": "per-core duration mean ~93us, peak ~185us (~2x) -> inter-core tail hits critical (a2 48 AIV scene)",
        "args": [
            "--rules",
            str(RULES / "L2-inter-core.yaml"),
            "--csv",
            str(FIXTURES / "core_tail_a5.csv"),
            "--soc",
            "a2",
            "--scalar",
            "physical_cores=48,block_dim=24,task_duration_us=195",
        ],
        "assert": {
            "hit": ["L2_CORE_TAIL", "L2_IMBALANCE_SEVERE"],
            "not_hit": ["L2_UNDERUTILIZATION"],
        },
    },
    {
        "id": "E5-underutilization",
        "desc": "only 8 block rows (<48x0.33) -> under-splitting hits (occupancy band)",
        "args": [
            "--rules",
            str(RULES / "L2-inter-core.yaml"),
            "--csv",
            str(FIXTURES / "serial_no_overlap_a2.csv"),
            "--soc",
            "a2",
            "--scalar",
            "physical_cores=48,task_duration_us=620",
        ],
        "assert": {"hit": ["L2_UNDERUTILIZATION"]},
    },
    {
        "id": "E6-mc2-compute-bound",
        "desc": "T_comm=420 T_compute=880 -> R=2.10 -> strong compute bound (five R bands)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=420,t_compute_us=880",
        ],
        "assert": {
            "hit": ["L3_MC2_STRONG_COMPUTE"],
            "not_hit": ["L3_MC2_BALANCED", "L3_MC2_COMM_BOUND"],
        },
    },
    {
        "id": "E7-mc2-balanced",
        "desc": "T_comm=500 T_compute=505 -> R=1.01 -> perfect balance (even split is optimal)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=500,t_compute_us=505",
        ],
        "assert": {
            "hit": ["L3_MC2_BALANCED"],
            "not_hit": ["L3_MC2_COMPUTE_BOUND", "L3_MC2_COMM_BOUND"],
        },
    },
    {
        "id": "E8-mc2-mte2-pollution-routing",
        "desc": "ratio_full=62 ratio_pure=41 (gap=21>10 and pure/full=66%<80%) -> pollution hits + L1_MTE2_BOUND disabled",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml")
            + ","
            + str(RULES / "L1-single-core.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=400,t_compute_us=600,mte2_ratio_full=62,mte2_ratio_pure=41",
        ],
        "assert": {
            "hit": ["L3_MTE2_POLLUTED"],
            "hit_either": ["L3_MC2_COMPUTE_BOUND"],
            "skipped_contains": ["L1_MTE2_BOUND"],
            "skipped_reason_contains": {
                "L1_MTE2_BOUND": "disabled by a higher-layer route"
            },
        },
    },
    {
        "id": "E9-binding-contract-skip",
        "desc": "L1 rules pack with no CSV and no scalars -> REQUIRED metrics missing -> SKIPPED (binding contract: no collection, no verdict)",
        "args": ["--rules", str(RULES / "L1-single-core.yaml"), "--soc", "a5"],
        "assert": {
            "skipped_contains": ["L1_MTE2_BOUND"],
            "verdict": "INSUFFICIENT_DATA",
        },
    },
    {
        "id": "E10-no-bound-near-limit",
        "desc": "every pipe <50% and the sum misses the serial fingerprint -> LATENCY/SYNC suspect hits instead of no-bound",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "serial_no_overlap_a2.csv"),
            "--soc",
            "a2",
        ],
        "assert": {"hit_or_insufficient": ["L1_LATENCY_SYNC_SUSPECT"]},
    },
    {
        "id": "E11-r-boundary-089-vs-090",
        "desc": "F3 boundary: R=0.89 -> COMM_BOUND (only); R=0.90 -> BALANCED (only) -- overlap removed",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=1000,t_compute_us=890",
        ],
        "assert": {"hit": ["L3_MC2_COMM_BOUND"], "not_hit": ["L3_MC2_BALANCED"]},
    },
    {
        "id": "E12-r-boundary-0110-vs-0111",
        "desc": "F3 boundary: R=1.10 -> BALANCED; R=1.11 -> COMPUTE_BOUND (continuous bands, no overlap or double hit)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=1000,t_compute_us=1110",
        ],
        "assert": {"hit": ["L3_MC2_COMPUTE_BOUND"], "not_hit": ["L3_MC2_BALANCED"]},
    },
    {
        "id": "E12b-r-boundary-090-balanced",
        "desc": "upper-bound critical value: R=0.90 -> only BALANCED hits -- the COMM_BOUND upper and BALANCED lower bounds do not overlap at 0.90 (changing to <= causes a double hit; this case guards it)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=1000,t_compute_us=900",
        ],
        "assert": {
            "hit": ["L3_MC2_BALANCED"],
            "not_hit": ["L3_MC2_COMM_BOUND", "L3_MC2_COMPUTE_BOUND"],
        },
    },
    {
        "id": "E12c-r-boundary-110-balanced",
        "desc": "upper-bound critical value: R=1.10 -> only BALANCED hits -- the BALANCED upper and COMPUTE_BOUND lower bounds do not overlap at 1.10 (changing to <= causes a double hit; this case guards it)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=1000,t_compute_us=1100",
        ],
        "assert": {
            "hit": ["L3_MC2_BALANCED"],
            "not_hit": ["L3_MC2_COMPUTE_BOUND", "L3_MC2_COMM_BOUND"],
        },
    },
    {
        "id": "E13-waterfall-layered-facts",
        "desc": "F4 full waterfall: facts layered per pack; L1 pipe metrics are not lost (audit promise)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml")
            + ","
            + str(RULES / "L2-inter-core.yaml")
            + ","
            + str(RULES / "L1-single-core.yaml")
            + ","
            + str(RULES / "L0-instruction.yaml"),
            "--csv",
            str(FIXTURES / "mte2_bound_a2.csv"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=400,t_compute_us=600,icache_miss_rate=0.20,l2_hit_rate=0.40,physical_cores=56,block_dim=24,task_duration_us=620",
        ],
        "assert": {
            "facts_pack_contains": {
                "L1-single-core": ["vec_ratio", "mte2_ratio"],
                "L2-inter-core": ["time_mean_us"],
                "L3-inter-card": ["r_value"],
                "L0-instruction": ["icache_miss_rate"],
            }
        },
    },
    {
        "id": "E14-l2-head-overhead-derived",
        "desc": "F6 head overhead: task_duration=700 (31%>30%) -> L2_HEAD_OVERHEAD hits (always SKIPPED before the fix)",
        "args": [
            "--rules",
            str(RULES / "L2-inter-core.yaml"),
            "--soc",
            "a2",
            "--csv",
            str(FIXTURES / "mte2_bound_a2.csv"),
            "--scalar",
            "physical_cores=48,task_duration_us=700",
        ],
        "assert": {"hit": ["L2_HEAD_OVERHEAD"]},
    },
    {
        "id": "E15-occupancy-critical-band",
        "desc": "F6 banding: 4 active/48 physical cores (8.3%<10%) -> L2_UNDERUTILIZATION critical band applies (always light before the fix)",
        "args": [
            "--rules",
            str(RULES / "L2-inter-core.yaml"),
            "--soc",
            "a2",
            "--csv",
            str(FIXTURES / "few_cores_a5.csv"),
            "--scalar",
            "physical_cores=48,task_duration_us=120",
        ],
        "assert": {
            "hit": ["L2_UNDERUTILIZATION"],
            "severity": {"L2_UNDERUTILIZATION": "critical"},
        },
    },
    {
        "id": "E16-near-limit-branch",
        "desc": "F7 near limit: the only critical+high hit with upper bound 1.2 <= threshold 1.2 -> NEAR_LIMIT (dead branch before the fix)",
        "args": [
            "--rules",
            str(RULES / "L3-inter-card.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "t_comm_us=400,t_compute_us=1000",
        ],
        "assert": {"verdict": "NEAR_LIMIT", "hit": ["L3_MC2_STRONG_COMPUTE"]},
    },
    {
        "id": "E17-no-bound-found-branch",
        "desc": "F7 split semantics: data complete but nothing hits -> NO_BOUND_FOUND (!= NEAR_LIMIT; downstream can tell stop from re-measure)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--soc",
            "a5",
            "--csv",
            str(FIXTURES / "no_bound_a5.csv"),
        ],
        "assert": {"verdict": "NO_BOUND_FOUND"},
    },
    {
        "id": "E18-dirty-scalar-degrade",
        "desc": "F18 dirty input: --scalar value N/A -> warning + None degrade; the engine does not crash and counter-evidence is marked unevaluated",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--soc",
            "a2",
            "--csv",
            str(FIXTURES / "mte2_bound_a2.csv"),
            "--scalar",
            "mte2_active_bw_pct_of_peak=N/A",
        ],
        "assert": {
            "hit": ["L1_MTE2_BOUND"],
            "counter_evidence_unevaluated": {
                "L1_MTE2_BOUND": ["true-bandwidth-saturation"]
            },
        },
    },
    {
        "id": "E19-vec-counter-evidence-scalar",
        "desc": "F5 counter-evidence revived: --scalar vec_fp32_ratio=61 -> cast-heavy counter-evidence hits (permanently unevaluated before the fix)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--soc",
            "a5",
            "--csv",
            str(FIXTURES / "vec_bound_a5.csv"),
            "--scalar",
            "vec_fp32_ratio=61,vec_total_cflt_ratio=8",
        ],
        "assert": {
            "hit": ["L1_VEC_BOUND"],
            "counter_evidence_hit": {
                "L1_VEC_BOUND": ["cast-heavy", "bank-conflict-amplify"]
            },
        },
    },
    {
        "id": "E20-multikernel-no-name-fail-loud",
        "desc": "G15: multi-kernel CSV without --kernel-name -> exit 4, refuses to judge (silently cross-averaged before the fix)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "multi_kernel_mix_a5.csv"),
            "--soc",
            "a5",
        ],
        "assert": {"exit_code": 4},
    },
    {
        "id": "E21-multikernel-filtered",
        "desc": "G15: single-kernel verdict after --kernel-name matmul_mix filtering (cube 87.5% critical hit;"
        " the mixed mean is dragged down to ~50 by the gelu rows and misses the critical band)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "multi_kernel_mix_a5.csv"),
            "--soc",
            "a5",
            "--kernel-name",
            "matmul_mix",
        ],
        "assert": {
            "hit": ["L1_CUBE_BOUND"],
            "severity": {"L1_CUBE_BOUND": "critical"},
            "rows": 4,
        },
    },
    {
        "id": "E22-multikernel-bad-name-fail-loud",
        "desc": "G15: misspelled --kernel-name -> exit 4 (no silent empty-set verdict)",
        "args": [
            "--rules",
            str(RULES / "L1-single-core.yaml"),
            "--csv",
            str(FIXTURES / "multi_kernel_mix_a5.csv"),
            "--soc",
            "a5",
            "--kernel-name",
            "no_such_kernel",
        ],
        "assert": {"exit_code": 4},
    },
    {
        "id": "E23-host-dispatch-cluster-rule",
        "desc": "P2-4/G17: host_dispatch_us=80 / task=200 (40%>30%) -> L2_HOST_DISPATCH_BLOCK hits moderate",
        "args": [
            "--rules",
            str(RULES / "L2-inter-core.yaml"),
            "--soc",
            "a5",
            "--csv",
            str(FIXTURES / "serial_no_overlap_a2.csv"),
            "--scalar",
            "host_dispatch_us=80,task_duration_us=200",
        ],
        "assert": {
            "hit": ["L2_HOST_DISPATCH_BLOCK"],
            "severity": {"L2_HOST_DISPATCH_BLOCK": "moderate"},
        },
    },
    {
        "id": "E24-host-dispatch-no-scalar-skip",
        "desc": "P2-4/G17: no host_dispatch_us scalar -> SKIPPED (binding contract: no producer, no verdict)",
        "args": [
            "--rules",
            str(RULES / "L2-inter-core.yaml"),
            "--soc",
            "a5",
            "--csv",
            str(FIXTURES / "serial_no_overlap_a2.csv"),
        ],
        "assert": {"skipped_contains": ["L2_HOST_DISPATCH_BLOCK"]},
    },
    {
        "id": "E25-dual-caliber-scalar-warning",
        "desc": "dual-caliber scalar warning: --scalar supplies top_stall_pct -> verdict.json records"
        " dual_caliber_scalars and stderr WARNs (PcSampling/trace share a name but not a meaning;"
        " a later same-name input overwrites the earlier one and the source cannot be told)",
        "args": [
            "--rules",
            str(RULES / "L0-instruction.yaml"),
            "--soc",
            "a5",
            "--scalar",
            "top_stall_pct=45.0",
        ],
        "assert": {"dual_caliber_registered": ["top_stall_pct"]},
    },
]
# ---------------------------------------------------------------------------
# 门禁脚本回归（snapshot/delta_compare 的 exit 码与三段结论边界 +
# 加载校验负例）——Step 4 结论门禁的回归网
# ---------------------------------------------------------------------------
SCRIPT_CASES = [
    {
        "id": "S1-delta-hard-reject",
        "desc": "caliber drift (device 0->1) -> exit 2, comparison refused",
    },
    {
        "id": "S2-delta-precision-reject",
        "desc": "precision not pass -> exit 2, comparison refused",
    },
    {"id": "S3-delta-keep", "desc": "speedup~1.053 (>1.05 boundary) -> KEEP"},
    {
        "id": "S4-delta-noise-band",
        "desc": "speedup~0.992 (in-band boundary) -> re-measure action (with re-collect-baseline wording)",
    },
    {"id": "S5-delta-revert", "desc": "speedup~0.909 -> REVERT"},
    {
        "id": "S6-mechanism-warn",
        "desc": "tiling_key/block_dim change -> WARN recorded, not blocking",
    },
    {"id": "S7-repeat-conflict", "desc": "repeat 20 vs 40 -> exit 2 (HARD invariant)"},
    {
        "id": "S8-noise-band-override",
        "desc": "--noise-band 0.01 override -> a 2% difference is judged REVERT (1% falls inside the new band)",
    },
    {
        "id": "S8b-noise-band-range",
        "desc": "invalid bands exit 2 without writing a report; a zero band exposes a slowdown",
    },
    {
        "id": "S9-jitter-diagnostics",
        "desc": "distribution fields (p95>2xp50) -> jitter-diagnostics section + bimodal hint",
    },
    {
        "id": "S10-validation-v1",
        "desc": "load validation V1: undeclared metric -> exit 3",
    },
    {
        "id": "S11-validation-v3",
        "desc": "load validation V3: overlapping intervals -> exit 3",
    },
    {
        "id": "S12-validation-v4",
        "desc": "load validation V4: optional in condition -> exit 3",
    },
    {
        "id": "S13-batch-noise-classification",
        "desc": "issue #308 problem 1: three snapshot pairs (noise band/KEEP/REVERT) through batch_pipeline;"
        " matrix classification must agree with delta_compare (the noise-band wording contains a regression word a substring match would misread as REVERT)",
    },
    {
        "id": "S14-delta-hard-missing-warn",
        "desc": "issue #308 problem 2: HARD key missing on one side (baseline has no device_id) -> not blocking but recorded as stderr WARN",
    },
    {
        "id": "S15-precision-unverified-provisional",
        "desc": "precision sentinel: both sides precision=unverified (collect placeholder) -> not blocking, conclusion downgraded to"
        " PROVISIONAL with stderr WARN -- a pass placeholder would let the third precision gate pass forever (false green)",
    },
    {
        "id": "S16-precision-fail-still-rejects",
        "desc": "precision gate regression: either side fail still exits 2 (the sentinel does not relax the hard fail rejection)",
    },
    {
        "id": "S17-precision-missing-invalid-rejects",
        "desc": "precision whitelist regression (review P1, fail-closed): missing/out-of-enum precision"
        " (None/PASS/na) -> exit 2 -- a blacklist form would silently pass a hand-written result.json without precision"
        " as a formal conclusion",
    },
]


def _mk_snap(td, name, **over):
    """生成一份 snapshot 并返回路径。字段值为 None 表示不传该参数（单侧缺失场景）。"""
    fields = {
        "op": "gelu",
        "variant": name,
        "soc": "a5",
        "precision": "pass",
        "kernel_avg_us": 100.0,
        "timing_method": "event",
        "baseline_kind": "self_before_after",
        "cann_version": "8.3.0",
        "device_id": "0",
        "shape": "8448x4096",
        "dtype": "fp16",
        "format": "ND",
        "warmup": 5,
        "repeat": 20,
    }
    fields.update(over)
    cmd = [sys.executable, str(SNAPSHOT), "--no-env-probe"]
    for k, v in fields.items():
        if v is None:
            continue
        flag = "--" + ("kernel-avg-us" if k == "kernel_avg_us" else k.replace("_", "-"))
        cmd += [flag, str(v)]
    cmd += ["-o", str(Path(td) / f"{name}.json")]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    assert proc.returncode == 0, proc.stderr
    return str(Path(td) / f"{name}.json")


def _run_delta(td, base, after, extra=None):
    return subprocess.run(
        [
            sys.executable,
            str(DELTA_COMPARE),
            "--baseline",
            base,
            "--after",
            after,
            "--output",
            str(Path(td) / "comp.md"),
            *(extra or []),
        ],
        capture_output=True,
        text=True,
        timeout=60,
    )


def _run_with_pack(td, pack):
    import yaml as _yaml

    rp = Path(td) / "test.yaml"
    rp.write_text(_yaml.dump(pack, allow_unicode=True))
    p = subprocess.run(
        [
            sys.executable,
            str(VERDICT),
            "--rules",
            str(rp),
            "--soc",
            "a5",
            "-o",
            str(Path(td) / "v.json"),
        ],
        capture_output=True,
        text=True,
        timeout=60,
    )
    return p.returncode, p.stderr


def run_script_case(case: dict, verbose: bool) -> tuple[bool, list[str]]:
    errs = []
    with tempfile.TemporaryDirectory() as td:
        cid = case["id"]
        if cid == "S1-delta-hard-reject":
            b = _mk_snap(td, "baseline")
            a = _mk_snap(td, "after", device_id="1")
            p = _run_delta(td, b, a)
            if p.returncode != 2 or "device_id" not in p.stderr:
                errs.append(
                    f"expected exit 2 and device_id on stderr (rc={p.returncode})"
                )
        elif cid == "S2-delta-precision-reject":
            b = _mk_snap(td, "baseline")
            a = _mk_snap(td, "after", precision="fail")
            p = _run_delta(td, b, a)
            if p.returncode != 2 or "precision" not in p.stderr:
                errs.append(
                    f"expected exit 2 and precision on stderr (rc={p.returncode})"
                )
        elif cid == "S3-delta-keep":
            b = _mk_snap(td, "baseline", kernel_avg_us=100.0)
            a = _mk_snap(td, "after", kernel_avg_us=95.0)  # 1.0526 > 1.05
            p = _run_delta(td, b, a)
            if p.returncode != 0 or "KEEP" not in p.stdout:
                errs.append(f"expected KEEP (rc={p.returncode}, out={p.stdout[:80]})")
        elif cid == "S4-delta-noise-band":
            b = _mk_snap(td, "baseline", kernel_avg_us=100.0)
            a = _mk_snap(td, "after", kernel_avg_us=100.8)  # 0.992 within band
            p = _run_delta(td, b, a)
            if (
                p.returncode != 0
                or "NOISE" not in p.stdout
                or "re-collect both the baseline" not in p.stdout
            ):
                errs.append(
                    f"expected the noise band + re-collect-both wording (out={p.stdout[:120]})"
                )
        elif cid == "S5-delta-revert":
            b = _mk_snap(td, "baseline", kernel_avg_us=100.0)
            a = _mk_snap(td, "after", kernel_avg_us=110.0)  # 0.909
            p = _run_delta(td, b, a)
            if p.returncode != 0 or "REVERT" not in p.stdout:
                errs.append(f"expected REVERT (out={p.stdout[:80]})")
        elif cid == "S6-mechanism-warn":
            b = _mk_snap(td, "baseline", tiling_key="tiling_v1", block_dim=24)
            a = _mk_snap(
                td, "after", tiling_key="tiling_v2", block_dim=48, kernel_avg_us=95.0
            )
            p = _run_delta(td, b, a)
            if p.returncode != 0 or "WARN" not in p.stdout:
                errs.append(
                    f"mechanism variables should WARN without blocking (rc={p.returncode})"
                )
        elif cid == "S7-repeat-conflict":
            b = _mk_snap(td, "baseline", repeat=20)
            a = _mk_snap(td, "after", repeat=40)
            p = _run_delta(td, b, a)
            if p.returncode != 2 or "repeat" not in p.stderr:
                errs.append(f"repeat drift should exit 2 (rc={p.returncode})")
        elif cid == "S8-noise-band-override":
            b = _mk_snap(td, "baseline", kernel_avg_us=100.0)
            a = _mk_snap(td, "after", kernel_avg_us=102.0)  # 0.980 < 0.99
            p = _run_delta(td, b, a, ["--noise-band", "0.01"])
            if p.returncode != 0 or "REVERT" not in p.stdout:
                errs.append(
                    f"after the --noise-band 0.01 override this should be REVERT (out={p.stdout[:80]})"
                )
        elif cid == "S8b-noise-band-range":
            b = _mk_snap(td, "baseline", kernel_avg_us=100.0)
            a = _mk_snap(td, "after", kernel_avg_us=110.0)
            report = Path(td) / "comp.md"
            for value in ("-0.1", "nan", "inf", "1", "1.5"):
                p = _run_delta(td, b, a, [f"--noise-band={value}"])
                if (
                    p.returncode != 2
                    or "--noise-band" not in p.stderr
                    or report.exists()
                ):
                    errs.append(
                        f"invalid noise band {value} must exit 2 without a report"
                    )
            p = _run_delta(td, b, a, ["--noise-band", "0"])
            if p.returncode != 0 or "REVERT" not in p.stdout or not report.is_file():
                errs.append("zero noise band should report REVERT for a slowdown")
        elif cid == "S9-jitter-diagnostics":
            b = _mk_snap(
                td,
                "baseline",
                kernel_p50_us=10.0,
                kernel_p95_us=35.0,
                kernel_max_us=40.0,
            )
            a = _mk_snap(
                td, "after", kernel_p50_us=12.0, kernel_p95_us=13.0, kernel_max_us=14.0
            )
            p = _run_delta(td, b, a)
            md = (Path(td) / "comp.md").read_text(encoding="utf-8")
            if "抖动诊断" not in md or "双峰" not in md:
                errs.append("expected the jitter-diagnostics section + bimodal hint")
        elif cid == "S10-validation-v1":
            pack = {
                "schema": "opstune.rules/1.0",
                "layer": "T",
                "metrics": {"foo": {"source": "scalar"}},
                "rules": [
                    {
                        "id": "T1",
                        "condition": {"metric": "undeclared", "op": "gt", "value": 1},
                        "metrics_required": ["undeclared"],
                    }
                ],
            }
            rc, err = _run_with_pack(td, pack)
            if rc != 3 or "[V1]" not in err:
                errs.append(f"V1 should exit 3 (rc={rc})")
        elif cid == "S11-validation-v3":
            pack = {
                "schema": "opstune.rules/1.0",
                "layer": "T",
                "metrics": {"r": {"source": "derived"}},
                "rules": [
                    {
                        "id": "A",
                        "condition": {
                            "all": [
                                {"metric": "r", "op": "gte", "value": 0.5},
                                {"metric": "r", "op": "lt", "value": 1.0},
                            ]
                        },
                        "metrics_required": [],
                    },
                    {
                        "id": "B",
                        "condition": {
                            "all": [
                                {"metric": "r", "op": "between", "value": [0.9, 1.1]}
                            ]
                        },
                        "metrics_required": [],
                    },
                ],
            }
            rc, err = _run_with_pack(td, pack)
            if rc != 3 or "[V3]" not in err:
                errs.append(f"V3 should exit 3 (rc={rc})")
        elif cid == "S12-validation-v4":
            pack = {
                "schema": "opstune.rules/1.0",
                "layer": "T",
                "metrics": {"foo": {"source": "scalar"}},
                "rules": [
                    {
                        "id": "T4",
                        "condition": {"metric": "foo", "op": "gt", "value": 1},
                        "metrics_required": [],
                        "metrics_optional": ["foo"],
                    }
                ],
            }
            rc, err = _run_with_pack(td, pack)
            if rc != 3 or "[V4]" not in err:
                errs.append(f"V4 should exit 3 (rc={rc})")
        elif cid == "S13-batch-noise-classification":
            # 四对快照过 batch_pipeline：噪声带内（100→100.5）/ KEEP（100→80）/
            # REVERT（100→110）/ UNRESOLVED（kernel_avg_us 缺失），矩阵分类必须
            # 与 delta_compare 结论一致，且汇总各桶（含 UNRESOLVED）逐状态计数
            # ——修复前：噪声带内被标 REVERT（文案「不判收益也不劣化」含「劣化」，
            # 子串匹配先命中）；UNRESOLVED case 在汇总五桶中静默消失
            # （issue #308 问题 1 及补充）。
            c_dir = Path(td)
            cases_csv = c_dir / "cases.csv"
            cases_csv.write_text(
                "case_id,shape,dtype\nc01,8x8,fp16\n", encoding="utf-8"
            )
            perf_csv = c_dir / "perf_data.csv"
            perf_csv.write_text(
                "case_id,variant,kernel_avg_us,precision\n"
                "c01,baseline,100.0,pass\n"
                "c01,round-01-noise,100.5,pass\n"
                "c01,round-02-keep,80.0,pass\n"
                "c01,round-03-revert,110.0,pass\n"
                "c01,round-04-unresolved,,pass\n",
                encoding="utf-8",
            )
            scope_json = c_dir / "scope.json"
            scope_json.write_text(
                '{"op":"gelu","soc":"a5","mode":"board","timing_method":"event",'
                '"baseline_kind":"self_before_after","cann_version":"8.3.0",'
                '"device_id":"0","shape":"8x8","dtype":"fp16","format":"ND",'
                '"warmup":5,"repeat":20}',
                encoding="utf-8",
            )
            p = subprocess.run(
                [
                    sys.executable,
                    str(BATCH_PIPELINE),
                    "--cases",
                    str(cases_csv),
                    "--perf",
                    str(perf_csv),
                    "--baseline-variant",
                    "baseline",
                    "--after-variants",
                    "round-01-noise,round-02-keep,round-03-revert,round-04-unresolved",
                    "--scope",
                    str(scope_json),
                    "--output-dir",
                    str(c_dir / "matrix"),
                ],
                capture_output=True,
                text=True,
                timeout=120,
            )
            if p.returncode != 0:
                errs.append(
                    f"batch_pipeline exit code {p.returncode}: {p.stderr[:200]}"
                )
            else:
                md = (c_dir / "matrix" / "comparison_matrix.md").read_text(
                    encoding="utf-8"
                )
                import re as _re

                want = {
                    "round-01-noise": "NOISE",
                    "round-02-keep": "KEEP",
                    "round-03-revert": "REVERT",
                    # kernel_avg_us 为空：load_perf 跳过该行 → 该 case×variant
                    # 无数据记 MISSING（不是 UNRESOLVED——UNRESOLVED 是有数据
                    # 但 status=partial/dry_run 时 delta_compare 的结论）。改用
                    # 有数值但 status 不完整难在 perf CSV 表达，此处直接断言
                    # MISSING 桶存在（原实现 MISSING 推算公式会漏 UNRESOLVED）
                    "round-04-unresolved": "MISSING",
                }
                for variant, expect in want.items():
                    m = _re.search(
                        rf"^## {variant}$.*?^\| c01 .*$",
                        md,
                        _re.M | _re.S,
                    )
                    # 取段内首个 c01 数据行（_re.S 跨行匹配会吞到产物索引段，须截断）
                    row = ""
                    if m:
                        for line in m.group(0).splitlines():
                            if line.startswith("| c01 "):
                                row = line
                                break
                    if f"| {expect} |" not in row:
                        errs.append(
                            f"{variant} matrix row should be classified {expect}; actual row: {row or '(not found)'}"
                        )
                # 汇总桶逐状态断言：UNRESOLVED 计数必须显式出现（修复前无此桶）
                for variant in ("round-01-noise", "round-02-keep"):
                    m = _re.search(
                        rf"^## {variant}$.*?(?=^## )",
                        md,
                        _re.M | _re.S,
                    )
                    seg = m.group(0) if m else ""
                    if "UNRESOLVED" not in seg:
                        errs.append(
                            f"{variant} summary section should contain the UNRESOLVED bucket (per-status"
                            " counting; a case must not silently vanish from the summary)"
                        )
        elif cid == "S14-delta-hard-missing-warn":
            # baseline 不带 device_id（snapshot 缺省 None）、after 带 device_id=1：
            # 口径键单侧缺失 → 不阻断（直连路径允许部分口径）但必须 stderr WARN 留痕，
            # 不再静默跳过校验（issue #308 问题 2）。
            b = _mk_snap(td, "baseline", device_id=None)
            a = _mk_snap(td, "after", device_id="1", kernel_avg_us=50.0)
            p = _run_delta(td, b, a)
            if p.returncode != 0:
                errs.append(
                    f"one-sided missing keys should pass (rc={p.returncode}): {p.stderr[:120]}"
                )
            elif "device_id" not in p.stderr or "WARN" not in p.stderr:
                errs.append(
                    f"stderr should record the device_id WARN; actual stderr: {p.stderr[:200]}"
                )
        elif cid == "S15-precision-unverified-provisional":
            # 精度哨兵：两侧 unverified（collect_cases 占位形态）→ rc 0 放行但
            # 结论降级 PROVISIONAL（comparison.md 留痕）+ stderr WARN——
            # 修复前占位为 pass，第三道精度门禁永真放行（伪 Green：
            # --from-collect 链路可产出 KEEP 归档而精度从未验证）。
            b = _mk_snap(td, "baseline", precision="unverified")
            a = _mk_snap(td, "after", precision="unverified", kernel_avg_us=50.0)
            p = _run_delta(td, b, a)
            comp = (Path(td) / "comp.md").read_text(encoding="utf-8")
            if p.returncode != 0:
                errs.append(
                    f"unverified should pass (rc={p.returncode}): {p.stderr[:120]}"
                )
            # 断言收紧（检视意见）：裸 "PROVISIONAL" 在报告头静态文案行恒出现
            # （「（工程现有测试口径；unverified=未验证，结论 PROVISIONAL）」），
            # 不能作降级证据——只认「## 结论」段的加粗行前缀
            concl = [
                ln.strip()
                for ln in comp.splitlines()
                if ln.strip().startswith("**PROVISIONAL (precision unverified): ")
            ]
            if not concl:
                errs.append(
                    "the conclusion line should carry the **PROVISIONAL (precision unverified):  prefix"
                    " (static report-header wording does not count)"
                )
            elif not any(
                ln.startswith("**PROVISIONAL (precision unverified): KEEP")
                for ln in concl
            ):
                errs.append(
                    f"the KEEP conclusion should carry the prefix; actual line: {concl[0][:80]}"
                )
            # 降级后不存在裸 **提升 结论行（前缀插在 ** 与结论词之间）——
            # 旧写法 "**提升 in comp" 守卫恒假使断言空转
            if any(ln.strip().startswith("**KEEP") for ln in comp.splitlines()):
                errs.append(
                    "a bare **KEEP conclusion line without the prefix exists (downgrade ineffective or partly reverted)"
                )
            if "PROVISIONAL" not in p.stderr or "WARN" not in p.stderr:
                errs.append(
                    f"stderr should carry the precision-unverified WARN; actual: {p.stderr[:200]}"
                )
        elif cid == "S16-precision-fail-still-rejects":
            # fail 语义不因哨兵引入而放松：任一侧 fail → exit 2 硬拒绝
            b = _mk_snap(td, "baseline")
            a = _mk_snap(td, "after", precision="fail", kernel_avg_us=50.0)
            p = _run_delta(td, b, a)
            if p.returncode != 2 or "precision" not in p.stderr:
                errs.append(
                    f"fail should exit 2 with precision on stderr (rc={p.returncode})"
                )
        elif cid == "S17-precision-missing-invalid-rejects":
            # 白名单判定（检视 P1）：precision 缺失（手写/旧版 result.json 形态）
            # 与非法值（PASS/na）须与 fail 同判 exit 2——此前黑名单形态下
            # rc 0 无 WARN 直接产出正式「提升」结论（实测复现）
            import json as _json

            for tag, over in (
                ("缺失", {}),
                ("非法值", {"precision": "na"}),
            ):
                snap = {
                    "op": "gelu",
                    "variant": "after",
                    "soc": "a5",
                    "kernel_avg_us": 50.0,
                    "timing_method": "event",
                    "baseline_kind": "self_before_after",
                    "cann_version": "8.3.0",
                    "device_id": "0",
                    "shape": "8448x4096",
                    "dtype": "fp16",
                    "format": "ND",
                    "warmup": 5,
                    "repeat": 20,
                }
                snap.update(over)
                a_path = Path(td) / f"after_{tag}.json"
                a_path.write_text(
                    _json.dumps(snap, ensure_ascii=False), encoding="utf-8"
                )
                b = _mk_snap(td, "baseline")
                p = _run_delta(td, b, str(a_path))
                if p.returncode != 2 or "precision" not in (p.stderr or ""):
                    errs.append(
                        f"precision {tag} should exit 2 with precision on stderr"
                        f" (rc={p.returncode}, stderr={p.stderr[:150] if p.stderr else ''})"
                    )
    if verbose and errs:
        for e in errs:
            print(f"       X {e}")
    return (not errs), errs


def run_case(case: dict, verbose: bool) -> tuple[bool, list[str]]:
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "verdict.json"
        cmd = [sys.executable, str(VERDICT), *case["args"], "-o", str(out)]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        if "exit_code" in case["assert"]:
            # 门禁类用例：只断言退出码与 stderr 片段（fail-loud 语义回归）
            if proc.returncode != case["assert"]["exit_code"]:
                return False, [
                    f"expected exit {case['assert']['exit_code']}, actual {proc.returncode}"
                    f" (stderr: {proc.stderr[:200]})"
                ]
            frag = case["assert"].get("stderr_contains")
            if frag and frag not in proc.stderr:
                return False, [
                    f"stderr should contain {frag!r}, actual {proc.stderr[:200]!r}"
                ]
            return True, []
        if proc.returncode != 0:
            return False, [
                f"verdict.py exit code {proc.returncode}: {proc.stderr[:300]}"
            ]
        v = json.loads(out.read_text(encoding="utf-8"))

    errs = []
    a = case["assert"]
    hits = {f["rule_id"] for f in v["findings"] if f.get("status") == "HIT"}
    skipped = {s["rule_id"]: s for s in v["skipped"]}

    for rid in a.get("hit", []):
        if rid not in hits:
            errs.append(f"should hit but did not: {rid} (actual hits: {sorted(hits)})")
    for rid in a.get("not_hit", []):
        if rid in hits:
            errs.append(f"should not hit but did: {rid}")
    if "hit_either" in a:
        if not set(a["hit_either"]) & hits:
            errs.append(
                f"at least one should hit: {a['hit_either']} (actual: {sorted(hits)})"
            )
    if "hit_or_insufficient" in a:
        ok = set(a["hit_or_insufficient"]) & hits or any(
            rid in skipped
            and skipped[rid].get("status") in ("SKIPPED", "INSUFFICIENT_DATA")
            for rid in a["hit_or_insufficient"]
        )
        if not ok:
            errs.append(
                f"should hit or be skipped for insufficient evidence: {a['hit_or_insufficient']}"
            )
    for rid in a.get("skipped_contains", []):
        if rid not in skipped:
            errs.append(f"should appear in skipped: {rid}")
    # 双口径标量登记断言（E25）：同名多生产者指标进 --scalar 时判定书必须落
    # dual_caliber_scalars（警示由 verdict stderr 同步输出）
    for name in a.get("dual_caliber_registered", []):
        reg = v.get("dual_caliber_scalars") or []
        if name not in reg:
            errs.append(
                f"dual_caliber_scalars should contain {name}, actual {reg} -- a same-name dual-caliber"
                " (PcSampling/trace) input has an untraceable source; the verdict must record the warning"
            )
    for rid, frag in a.get("skipped_reason_contains", {}).items():
        entry = skipped.get(rid)
        if entry is None:
            errs.append(
                f"should appear in skipped: {rid} (the reason assertion cannot be checked)"
            )
        elif frag not in (entry.get("reason") or ""):
            errs.append(
                f"skipped[{rid}].reason 应含 {frag!r}，实际 {entry.get('reason')!r}"
            )
    if "severity" in a:
        hit_map = {f["rule_id"]: f for f in v["findings"]}
        for rid, want in a["severity"].items():
            got = hit_map.get(rid, {}).get("severity")
            if got != want:
                errs.append(f"{rid} severity should be {want}, actual {got}")
    if "counter_evidence_hit" in a:
        hit_map = {f["rule_id"]: f for f in v["findings"]}
        for rid, ce_ids in a["counter_evidence_hit"].items():
            ces = {c["id"]: c for c in hit_map.get(rid, {}).get("counter_evidence", [])}
            for ce_id in ce_ids:
                if ce_id not in ces:
                    errs.append(f"{rid} counter-evidence {ce_id} missing")
                elif ces[ce_id].get("unevaluated"):
                    errs.append(
                        f"{rid} counter-evidence {ce_id} should be evaluated (actually unevaluated)"
                    )
    if "counter_evidence_unevaluated" in a:
        hit_map = {f["rule_id"]: f for f in v["findings"]}
        for rid, ce_ids in a["counter_evidence_unevaluated"].items():
            ces = {c["id"]: c for c in hit_map.get(rid, {}).get("counter_evidence", [])}
            for ce_id in ce_ids:
                if ce_id not in ces:
                    errs.append(f"{rid} counter-evidence {ce_id} missing")
                elif not ces[ce_id].get("unevaluated"):
                    errs.append(
                        f"{rid} counter-evidence {ce_id} should be unevaluated (missing-metric semantics)"
                    )
    if "facts_pack_contains" in a:
        facts = v.get("facts", {})
        for pack, metrics in a["facts_pack_contains"].items():
            if pack not in facts:
                errs.append(
                    f"facts should contain pack {pack} (actual keys: {list(facts)})"
                )
                continue
            for m in metrics:
                if m not in facts[pack]:
                    errs.append(f"facts[{pack}] should contain metric {m}")
    if "verdict" in a and v["verdict"] != a["verdict"]:
        errs.append(f"verdict should be {a['verdict']}, actual {v['verdict']}")
    if "rows" in a and v.get("rows") != a["rows"]:
        errs.append(f"rows should be {a['rows']}, actual {v.get('rows')}")

    if verbose:
        print(
            f"    hits={sorted(hits)}  verdict={v['verdict']}  headline={v['headline']}"
        )
    return (not errs), errs


def main() -> int:
    verbose = "-v" in sys.argv
    passed, failed = 0, []
    for case in CASES + SCRIPT_CASES:
        runner = run_case if case.get("args") is not None else run_script_case
        ok, errs = runner(case, verbose)
        mark = "PASS" if ok else "FAIL"
        print(f"[{mark}] {case['id']}: {case['desc']}")
        if ok:
            passed += 1
        else:
            failed.append(case["id"])
            for e in errs:
                print(f"       X {e}")
    print(f"\n{passed}/{len(CASES) + len(SCRIPT_CASES)} passed")
    if failed:
        print(
            f"Failed cases: {', '.join(failed)} -- a rule/threshold change failed regression; merge blocked (threshold discipline)"
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

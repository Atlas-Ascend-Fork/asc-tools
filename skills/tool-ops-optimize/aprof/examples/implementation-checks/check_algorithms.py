#!/usr/bin/env python3
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""CPU algorithm checks, not a device emulator or an operator performance test."""

import math
import random
import unittest


def signed_digit_order(a, b):
    """An exact int64 comparison route using only exactly representable FP32 keys."""
    equal, greater = True, False
    for index in (3, 2, 1, 0):

        def key(value):
            digit = (value >> (16 * index)) & 65535
            signed = digit if digit < 32768 else digit - 65536
            converted = float(signed)  # all int16 are exact in FP32 as well
            return converted if index == 3 or signed >= 0 else converted + 65536.0

        ka, kb = key(a), key(b)
        greater = greater or (equal and ka > kb)
        equal = equal and ka == kb
    return greater


def online_state(scores, values, valid, partitions):
    width = len(values[0]) if values else 3
    m, total, acc, seen = -math.inf, 0.0, [0.0] * width, False
    start = 0
    for size in partitions:
        indices = [i for i in range(start, start + size) if valid[i]]
        start += size
        if not indices:
            continue
        block_max = max(scores[i] for i in indices)
        new_m = max(m, block_max)
        alpha = math.exp(m - new_m) if seen else 0.0
        probabilities = [(i, math.exp(scores[i] - new_m)) for i in indices]
        acc = [
            alpha * acc[j] + sum(p * values[i][j] for i, p in probabilities)
            for j in range(width)
        ]
        total = alpha * total + sum(p for _, p in probabilities)
        m, seen = new_m, True
    assert start == len(scores)
    return m, total, acc, seen


def merge_states(states):
    width = len(states[0][2])
    active = [s for s in states if s[3]]
    if not active:
        return [0.0] * width  # this example's all-masked contract
    maximum = max(s[0] for s in active)
    weighted = [(math.exp(s[0] - maximum), s) for s in active]
    denominator = sum(w * s[1] for w, s in weighted)
    return [sum(w * s[2][j] for w, s in weighted) / denominator for j in range(width)]


def dense_attention(scores, values, valid):
    indices = [i for i in range(len(scores)) if valid[i]]
    if not indices:
        return [0.0] * (len(values[0]) if values else 3)
    maximum = max(scores[i] for i in indices)
    z = math.fsum(math.exp(scores[i] - maximum) for i in indices)
    return [
        math.fsum(math.exp(scores[i] - maximum) * values[i][j] for i in indices) / z
        for j in range(len(values[0]))
    ]


class AlgorithmTests(unittest.TestCase):
    def test_full_int64_order(self):
        bounds = [
            -(1 << 63),
            -(1 << 63) + 1,
            -65536,
            -32769,
            -32768,
            -1,
            0,
            1,
            32767,
            32768,
            65535,
            65536,
            (1 << 24),
            (1 << 24) + 1,
            (1 << 32) - 1,
            1 << 32,
            (1 << 63) - 2,
            (1 << 63) - 1,
        ]
        for a in bounds:
            for b in bounds:
                self.assertEqual(signed_digit_order(a, b), a > b)
        rng = random.Random(370)
        for _ in range(20000):
            a, b = [rng.randrange(-(1 << 63), 1 << 63) for _ in range(2)]
            self.assertEqual(signed_digit_order(a, b), a > b)

    def test_attention_partition_and_empty_split(self):
        rng = random.Random(371)
        for n in (0, 1, 2, 7, 31, 65):
            scores = [rng.uniform(-1000, 1000) for _ in range(n)]
            values = [[rng.uniform(-5, 5) for _ in range(3)] for _ in range(n)]
            for valid in ([False] * n, [True] * n, [i % 3 != 0 for i in range(n)]):
                expected = dense_attention(scores, values, valid)
                for block in (1, 3, 16):
                    parts = [min(block, n - i) for i in range(0, n, block)]
                    state = online_state(scores, values, valid, parts)
                    for a, b in zip(merge_states([state]), expected):
                        self.assertAlmostEqual(a, b, places=11)
                split = n // 2
                states = [
                    online_state(
                        scores[:split], values[:split], valid[:split], [split]
                    ),
                    online_state([], [], [], []),
                    online_state(
                        scores[split:], values[split:], valid[split:], [n - split]
                    ),
                ]
                for a, b in zip(merge_states(states), expected):
                    self.assertAlmostEqual(a, b, places=11)

    def test_splitk_finalization(self):
        # Exact integers make bias duplication/nonlinearity placement observable.
        a, b, bias = [2, -4, 7, 1, -3], [1, 3, 2, -5, 2], 9
        expected = max(0, sum(x * y for x, y in zip(a, b)) + bias)
        partials = [
            sum(a[i] * b[i] for i in indices) for indices in ([0, 1], [2, 3], [4], [])
        ]
        self.assertEqual(max(0, sum(partials) + bias), expected)
        self.assertNotEqual(sum(max(0, p + bias) for p in partials), expected)


if __name__ == "__main__":
    unittest.main()

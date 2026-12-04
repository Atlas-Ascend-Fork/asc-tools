# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""CPU address/ownership checks and source-work ledger; no Ascend execution or timing."""

import json


def align32(n):
    return (n + 31) // 32 * 32


def descriptor(rows, cols, elem_bytes, src_pitch, dst_pitch):
    """Ordinary DataCopyPad GM->UB->GM, no explicit left/right padding."""
    if not (1 <= rows <= 4095 and elem_bytes in (1, 2, 4, 8)):
        raise ValueError("invalid row count or element width")
    size = cols * elem_bytes
    if not (cols > 0 and size <= 2097151 and src_pitch >= cols and dst_pitch >= cols):
        raise ValueError("invalid length or pitch")
    gaps = tuple(
        (p - cols) * elem_bytes if rows > 1 else 0 for p in (src_pitch, dst_pitch)
    )
    if any(g > (1 << 32) - 1 for g in gaps):
        raise ValueError("GM gap does not fit dav_c220 Ext stride")
    ub_pitch = align32(size)
    return {
        "count": rows,
        "bytes": size,
        "src_gap": gaps[0],
        "dst_gap": gaps[1],
        "ub_pitch": ub_pitch,
        "ub_bytes": rows * ub_pitch,
    }


def tiles(rows, cols, height, width, owners):
    """Block-cyclic ownership; this is a selectable schedule, not a tuning policy."""
    if min(rows, cols) < 0 or min(height, width, owners) <= 0:
        raise ValueError("invalid domain, tile or owner count")
    job = 0
    for row in range(0, rows, height):
        for col in range(0, cols, width):
            yield (
                job % owners,
                row,
                col,
                min(height, rows - row),
                min(width, cols - col),
            )
            job += 1


def ledger(rows, cols, height, width, owners, elem_bytes=2):
    """Counts source work; ub_row_bytes is neither GM traffic nor elapsed time."""
    result = [
        dict(
            jobs=0,
            payload_bytes=0,
            ub_row_bytes=0,
            source_dma_calls=0,
            full_tiles=0,
            tail_tiles=0,
        )
        for _ in range(owners)
    ]
    for owner, _, _, h, w in tiles(rows, cols, height, width, owners):
        d = result[owner]
        d["jobs"] += 1
        d["payload_bytes"] += h * w * elem_bytes
        d["ub_row_bytes"] += h * align32(w * elem_bytes)
        d["source_dma_calls"] += 2
        d["full_tiles" if (h, w) == (height, width) else "tail_tiles"] += 1
    return result


def self_check():
    checked = 0
    # Deliberately synthetic small domains: independent pitches, byte widths and tails.
    for rows, cols in ((1, 1), (3, 17), (19, 5), (17, 33), (0, 7)):
        for height, width in ((1, 1), (4, 9), (16, 16), (32, 48)):
            for owners in (1, 3, 8):
                for size in (1, 2, 4, 8):
                    sp, dp = cols + 3, cols + 7
                    source = bytearray(
                        (i * 37 + 11) % 256 for i in range(rows * sp * size)
                    )
                    output = bytearray([205] * (rows * dp * size + 32))
                    expected = output[:]
                    coverage = [0] * (rows * cols)
                    for r in range(rows):
                        expected[r * dp * size : (r * dp + cols) * size] = source[
                            r * sp * size : (r * sp + cols) * size
                        ]
                    jobs = list(tiles(rows, cols, height, width, owners))
                    for owner in reversed(range(owners)):
                        for k, r, c, h, w in jobs:
                            if k != owner:
                                continue
                            d = descriptor(h, w, size, sp, dp)
                            ub = bytearray([171] * d["ub_bytes"])
                            for rr in range(h):
                                src = ((r + rr) * sp + c) * size
                                local = rr * d["ub_pitch"]
                                ub[local : local + d["bytes"]] = source[
                                    src : src + d["bytes"]
                                ]
                            for rr in range(h):
                                local = rr * d["ub_pitch"]
                                dst = ((r + rr) * dp + c) * size
                                output[dst : dst + d["bytes"]] = ub[
                                    local : local + d["bytes"]
                                ]
                                for cc in range(w):
                                    coverage[(r + rr) * cols + c + cc] += 1
                    assert output == expected
                    assert all(n == 1 for n in coverage)
                    counts = ledger(rows, cols, height, width, owners, size)
                    assert sum(x["payload_bytes"] for x in counts) == rows * cols * size
                    assert sum(x["source_dma_calls"] for x in counts) == 2 * len(jobs)
                    checked += 1
    # Validate b16 logical transpose with independent aligned pitches and sentinel gaps.
    for sp, dp in ((16, 16), (32, 48)):
        source = list(range(16 * sp))
        output = [-1] * (16 * dp)
        for i in range(16):
            for j in range(16):
                output[j * dp + i] = source[i * sp + j]
        assert all(
            output[j * dp + i] == i * sp + j for i in range(16) for j in range(16)
        )
        assert all(output[j * dp + i] == -1 for j in range(16) for i in range(16, dp))
    for bad in (
        (4096, 1, 2, 1, 1),
        (1, 1048576, 2, 1048576, 1048576),
        (2, 3, 2, 2, 3),
        (2, 1, 2, 1 << 32, 1),
    ):
        try:
            descriptor(*bad)
        except ValueError:
            pass
        else:
            raise AssertionError(("accepted invalid descriptor", bad))
    print(
        json.dumps(
            {
                "geometry_cases": checked,
                "transpose_address_cases": 2,
                "invalid_descriptors_rejected": 4,
                "scope": "CPU model only; no compiled AscendC or native timing",
            }
        )
    )


if __name__ == "__main__":
    self_check()

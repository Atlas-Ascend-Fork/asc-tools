// Copyright (c) 2026 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

// Original teaching code using public AscendC APIs; see references/vector-layout-examples.md.
// Source and license: this repository's skills/tool-ops-optimize/aprof; provenance lists are not shipped.
#pragma once
#include "kernel_operator.h"

namespace AprofExamples {

// Host checks dimensions, pitches, allocation extents and UB budget before Init/Copy.
// Pure out-of-place rectangle copy of uint16_t payloads. No numeric conversion.
class RectCopy16 {
public:
    __aicore__ inline void Init(GM_ADDR src, GM_ADDR dst, uint32_t maxRows, uint32_t maxCols, uint8_t slots = 1)
    {
        src_.SetGlobalBuffer(reinterpret_cast<__gm__ uint16_t*>(src));
        dst_.SetGlobalBuffer(reinterpret_cast<__gm__ uint16_t*>(dst));
        const uint32_t rowBytes = (maxCols * 2 + 31) / 32 * 32;
        pipe_.InitBuffer(queue_, slots, maxRows * rowBytes);
    }

    __aicore__ inline void Copy(
        uint64_t srcOffset, uint64_t dstOffset, uint16_t rows, uint32_t cols, uint64_t srcPitch, uint64_t dstPitch)
    {
        if (rows == 0 || cols == 0) {
            return;
        }
        const uint32_t bytes = cols * 2;
        const uint32_t srcGap = rows == 1 ? 0 : static_cast<uint32_t>((srcPitch - cols) * 2);
        const uint32_t dstGap = rows == 1 ? 0 : static_cast<uint32_t>((dstPitch - cols) * 2);
        AscendC::DataCopyExtParams load{rows, bytes, srcGap, 0, 0};
        AscendC::DataCopyExtParams store{rows, bytes, 0, dstGap, 0};
        AscendC::DataCopyPadExtParams<uint16_t> pad{false, 0, 0, 0};
        auto tile = queue_.AllocTensor<uint16_t>();
        AscendC::DataCopyPad(tile, src_[srcOffset], load, pad);
        queue_.EnQue(tile);
        tile = queue_.DeQue<uint16_t>();
        AscendC::DataCopyPad(dst_[dstOffset], tile, store);
        queue_.FreeTensor(tile);
    }

private:
    AscendC::TPipe pipe_;
    AscendC::TQueBind<AscendC::TPosition::VECIN, AscendC::TPosition::VECOUT, 1> queue_;
    AscendC::GlobalTensor<uint16_t> src_;
    AscendC::GlobalTensor<uint16_t> dst_;
};

// Both UB regions must be disjoint, 32B aligned, and contain all 16 rows.
// Pitch is in uint16_t elements, at least 16 and a multiple of 16.
// Caller supplies MTE2->V readiness, V->MTE3 completion and reuse dependencies.
__aicore__ inline void Transpose16Local(
    const AscendC::LocalTensor<uint16_t>& dst, const AscendC::LocalTensor<uint16_t>& src, uint32_t dstPitch,
    uint32_t srcPitch)
{
    if (dstPitch == 16 && srcPitch == 16) {
        AscendC::Transpose(dst, src);
        return;
    }
    AscendC::LocalTensor<uint16_t> srcRows[16];
    AscendC::LocalTensor<uint16_t> dstRows[16];
    for (uint32_t row = 0; row < 16; ++row) {
        srcRows[row] = src[row * srcPitch];
        dstRows[row] = dst[row * dstPitch];
    }
    AscendC::TransDataTo5HDParams params{false, false, 1, 0, 0};
    AscendC::TransDataTo5HD(dstRows, srcRows, params);
}

// Minimal full-tile queue integration; deliberately one tile, with no performance claim.
// This copies a 16x16 input tile into UB, transposes it, and writes a 16x16 tile.
// Source/destination GM pitches are independent, in elements; GM regions must not overlap.
class Transpose16Tile {
public:
    __aicore__ inline void Init(GM_ADDR src, GM_ADDR dst, uint32_t srcUbPitch = 16, uint32_t dstUbPitch = 16)
    {
        src_.SetGlobalBuffer(reinterpret_cast<__gm__ uint16_t*>(src));
        dst_.SetGlobalBuffer(reinterpret_cast<__gm__ uint16_t*>(dst));
        srcUbPitch_ = srcUbPitch;
        dstUbPitch_ = dstUbPitch;
        pipe_.InitBuffer(in_, 1, 16 * srcUbPitch_ * 2);
        pipe_.InitBuffer(out_, 1, 16 * dstUbPitch_ * 2);
    }

    __aicore__ inline void Run(uint64_t srcOffset, uint64_t dstOffset, uint64_t srcPitch, uint64_t dstPitch)
    {
        AscendC::DataCopyExtParams load{16, 32, static_cast<uint32_t>((srcPitch - 16) * 2), (srcUbPitch_ - 16) / 16, 0};
        AscendC::DataCopyExtParams store{
            16, 32, (dstUbPitch_ - 16) / 16, static_cast<uint32_t>((dstPitch - 16) * 2), 0};
        auto x = in_.AllocTensor<uint16_t>();
        AscendC::DataCopyPad(x, src_[srcOffset], load, {false, 0, 0, 0});
        in_.EnQue(x);
        x = in_.DeQue<uint16_t>();
        auto y = out_.AllocTensor<uint16_t>();
        Transpose16Local(y, x, dstUbPitch_, srcUbPitch_);
        out_.EnQue(y);
        in_.FreeTensor(x);
        y = out_.DeQue<uint16_t>();
        AscendC::DataCopyPad(dst_[dstOffset], y, store);
        out_.FreeTensor(y);
    }

private:
    AscendC::TPipe pipe_;
    uint32_t srcUbPitch_;
    uint32_t dstUbPitch_;
    AscendC::TQue<AscendC::TPosition::VECIN, 1> in_;
    AscendC::TQue<AscendC::TPosition::VECOUT, 1> out_;
    AscendC::GlobalTensor<uint16_t> src_;
    AscendC::GlobalTensor<uint16_t> dst_;
};
} // namespace AprofExamples

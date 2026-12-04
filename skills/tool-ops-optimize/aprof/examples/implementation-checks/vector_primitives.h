// Copyright (c) 2026 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#pragma once
#include "kernel_operator.h"

namespace AprofExample {
// A2/A3, float, 8 initialized source values and 64 destination values.
// Both tensors start at 32B-aligned, disjoint UB addresses. Caller owns
// MTE2 -> V and V -> consumer dependencies; no allocation/queue ownership here.
__aicore__ inline void BroadcastEightRows(AscendC::LocalTensor<float> dst, AscendC::LocalTensor<float> src)
{
    AscendC::Brcb(dst, src, 1, AscendC::BrcbRepeatParams{1, 8});
}

// Implements ordered a > b ? a : b using the supported float APIs.
// n > 0, c = ceil(n/64)*64. Caller initializes BOTH inputs through c, allocates
// output through c and predicate through align_up(ceil(c/8),32), disjoint.
// Reserve the documented 8KiB Select temporary UB in the complete kernel budget.
// Caller establishes input-ready and output-last-reader dependencies.
// This does not define an arbitrary NaN payload/bitwise preservation contract.
__aicore__ inline void ChooseGreater(
    AscendC::LocalTensor<float> out, AscendC::LocalTensor<uint8_t> predicate, AscendC::LocalTensor<float> a,
    AscendC::LocalTensor<float> b, uint32_t n)
{
    const uint32_t c = ((n + 63) / 64) * 64; // caller checks arithmetic/capacity
    AscendC::Compare(predicate, a, b, AscendC::CMPMODE::GT, c);
    AscendC::PipeBarrier<PIPE_V>();
    AscendC::Select(out, predicate, a, b, AscendC::SELMODE::VSEL_TENSOR_TENSOR_MODE, n);
}
} // namespace AprofExample

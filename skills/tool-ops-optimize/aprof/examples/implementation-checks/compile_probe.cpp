// Copyright (c) 2026 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

// Compilation probe only. No host launcher or performance claims.
// Brcb input/output allocations: 8 / 64 floats.
// Select input allocations: 128 initialized floats each; output at least n.
#include "vector_primitives.h"

extern "C" __global__ __aicore__ void aprof_brcb_probe(GM_ADDR input, GM_ADDR output)
{
    AscendC::TPipe pipe;
    AscendC::TQue<AscendC::TPosition::VECIN, 1> in;
    AscendC::TQue<AscendC::TPosition::VECOUT, 1> out;
    pipe.InitBuffer(in, 1, 32);
    pipe.InitBuffer(out, 1, 256);
    AscendC::GlobalTensor<float> x, y;
    x.SetGlobalBuffer(reinterpret_cast<__gm__ float*>(input), 8);
    y.SetGlobalBuffer(reinterpret_cast<__gm__ float*>(output), 64);
    x.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_NORMAL);
    auto src = in.AllocTensor<float>();
    AscendC::DataCopy(src, x, 8);
    in.EnQue(src);
    src = in.DeQue<float>();
    auto dst = out.AllocTensor<float>();
    AprofExample::BroadcastEightRows(dst, src);
    out.EnQue(dst);
    in.FreeTensor(src);
    dst = out.DeQue<float>();
    AscendC::DataCopy(y, dst, 64);
    out.FreeTensor(dst);
}

extern "C" __global__ __aicore__ void aprof_select_probe(GM_ADDR input_a, GM_ADDR input_b, GM_ADDR output, uint32_t n)
{
    if (n == 0 || n > 128)
        return;
    AscendC::TPipe pipe;
    AscendC::TQue<AscendC::TPosition::VECIN, 1> in_a, in_b;
    AscendC::TQue<AscendC::TPosition::VECOUT, 1> out;
    AscendC::TBuf<AscendC::TPosition::VECCALC> mask;
    pipe.InitBuffer(in_a, 1, 512);
    pipe.InitBuffer(in_b, 1, 512);
    pipe.InitBuffer(out, 1, 512);
    pipe.InitBuffer(mask, 32);
    AscendC::GlobalTensor<float> x, z, y;
    x.SetGlobalBuffer(reinterpret_cast<__gm__ float*>(input_a), 128);
    z.SetGlobalBuffer(reinterpret_cast<__gm__ float*>(input_b), 128);
    y.SetGlobalBuffer(reinterpret_cast<__gm__ float*>(output), n);
    x.SetL2CacheHint(AscendC::CacheMode::CACHE_MODE_DISABLE);
    const uint32_t c = ((n + 63) / 64) * 64;
    auto a = in_a.AllocTensor<float>();
    auto b = in_b.AllocTensor<float>();
    AscendC::DataCopy(a, x, c);
    AscendC::DataCopy(b, z, c);
    in_a.EnQue(a);
    in_b.EnQue(b);
    a = in_a.DeQue<float>();
    b = in_b.DeQue<float>();
    auto dst = out.AllocTensor<float>();
    AprofExample::ChooseGreater(dst, mask.Get<uint8_t>(), a, b, n);
    out.EnQue(dst);
    in_a.FreeTensor(a);
    in_b.FreeTensor(b);
    dst = out.DeQue<float>();
    AscendC::DataCopyExtParams params{1, static_cast<uint32_t>(n * sizeof(float)), 0, 0, 0};
    AscendC::DataCopyPad(y, dst, params);
    out.FreeTensor(dst);
}

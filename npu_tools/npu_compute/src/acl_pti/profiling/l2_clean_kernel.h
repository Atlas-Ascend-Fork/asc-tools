/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_L2_CLEAN_KERNEL_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_L2_CLEAN_KERNEL_H

#include <acl/acl_platform.h>
#include <cstdint>
#include <map>

namespace aclpti::profiling {
inline std::uint32_t GetL2CleanTileBytes(std::int64_t arch)
{
    constexpr std::int64_t ASCEND_960_DT_ARCH = 9201;
    static const std::map<std::int64_t, std::uint32_t> ubBytesByArch = {
        {DAV_3510, 256U * 1024U},
        {ASCEND_960_DT_ARCH, 384U * 1024U},
    };
    // Reserve half of the nominal UB capacity.
    const auto it = ubBytesByArch.find(arch);
    return it == ubBytesByArch.end() ? 0U : it->second / 2U;
}

inline constexpr char L2_CLEAN_SOURCE[] = R"ASC(
#include "c_api/asc_simd.h"

extern "C" __global__ __vector__ void L2CacheClean(__gm__ uint8_t* addr, uint64_t bytes)
{
    asc_init();
    constexpr uint32_t tileBytes = L2_CLEAN_TILE_BYTES;
    __ubuf__ uint8_t tile[tileBytes];
    const uint64_t blocks = block_num;
    const uint64_t index = block_idx;
    const uint64_t bytesPerBlock = bytes / blocks;
    const uint64_t extra = bytes % blocks;
    // Give one extra byte to each of the first extra blocks.
    uint64_t offset = index * bytesPerBlock + (index < extra ? index : extra);
    uint64_t remaining = bytesPerBlock + (index < extra ? 1U : 0U);
    while (remaining != 0) {
        const uint32_t length = remaining < tileBytes ? static_cast<uint32_t>(remaining) : tileBytes;
        asc_copy_gm2ub_align(
            tile, addr + offset, 1, length, 0, 0, false, asc_load_l2_cache_mode::NORMAL_FIRST_VICTIM, 0, 0);
        asc_sync_pipe(PIPE_MTE2);
        offset += length;
        remaining -= length;
    }
}
)ASC";
} // namespace aclpti::profiling

#endif

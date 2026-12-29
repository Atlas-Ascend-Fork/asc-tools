/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_COMPUTE_COMMON_HARDWARE_PROFILE_H
#define NPU_COMPUTE_COMMON_HARDWARE_PROFILE_H

#include <cstdint>
#include <string_view>

namespace npucompute {
inline constexpr std::int64_t DAV_3510_ARCH = 3510;
inline constexpr std::int64_t DAV_9201_ARCH = 9201;

struct ArchitectureProfile {
    std::int64_t id;
    const char* kernelEndTarget;
    const char* simtStartTarget;
    std::uint32_t fallbackMhz;
};

inline const ArchitectureProfile* FindArchitecture(std::int64_t id)
{
    static constexpr ArchitectureProfile profiles[] = {
        {DAV_3510_ARCH, "--npu-arch=dav-3510", "--cce-aicore-arch=dav-c310-vec", 1650},
        {DAV_9201_ARCH, "--npu-arch=dav-9201", nullptr, 1800},
    };
    for (const auto& profile : profiles) {
        if (profile.id == id) {
            return &profile;
        }
    }
    return nullptr;
}

struct BandwidthLimits {
    double gmToL1;
    double l0cToL1;
    double l0cToGm;
    double gmToUb;
    double ubToGm;
};

struct ProductProfile {
    BandwidthLimits channels;
    double gmGbps;
    double simtGbps;
    double cubeOpsPerCycle;
    double vectorOpsPerCycle;
};

inline constexpr std::uint32_t A5_DEFAULT_FREQUENCY_MHZ = 1650;
inline constexpr std::uint32_t A5_HIGH_FREQUENCY_MHZ = 1800;
inline constexpr std::uint32_t A6_DEFAULT_FREQUENCY_MHZ = 1800;
inline constexpr std::uint32_t A6_LOW_FREQUENCY_MHZ = 1400;
inline constexpr std::uint32_t A6_HIGH_FREQUENCY_MHZ = 1900;
inline constexpr std::uint32_t A6_MAX_FREQUENCY_MHZ = 2000;

inline constexpr double A6_GM_TO_L1_BYTES_PER_CYCLE = 256.0;
inline constexpr double A6_L0C_TO_L1_BYTES_PER_CYCLE = 128.0;
inline constexpr double A6_L0C_TO_GM_BYTES_PER_CYCLE = 128.0;
inline constexpr double A6_GM_TO_UB_BYTES_PER_CYCLE = 256.0;
inline constexpr double A6_UB_TO_GM_BYTES_PER_CYCLE = 128.0;
inline constexpr double A6_SIMT_BYTES_PER_CYCLE = 64.0;
inline constexpr double BYTES_PER_CYCLE_MHZ_TO_GIB_PER_SECOND = 1.0 / 1073.741824;
inline constexpr double A6_GM_GBPS = 1600.0;
inline constexpr double A6_CUBE_OPS_PER_CYCLE = 8192.0;
inline constexpr double A6_VECTOR_OPS_PER_CYCLE = 256.0;

constexpr ProductProfile A6Profile(std::uint32_t frequencyMhz)
{
    const double scale = static_cast<double>(frequencyMhz) * BYTES_PER_CYCLE_MHZ_TO_GIB_PER_SECOND;
    return ProductProfile{
        {A6_GM_TO_L1_BYTES_PER_CYCLE * scale, A6_L0C_TO_L1_BYTES_PER_CYCLE * scale,
         A6_L0C_TO_GM_BYTES_PER_CYCLE * scale, A6_GM_TO_UB_BYTES_PER_CYCLE * scale,
         A6_UB_TO_GM_BYTES_PER_CYCLE * scale},
        A6_GM_GBPS,
        A6_SIMT_BYTES_PER_CYCLE * scale,
        A6_CUBE_OPS_PER_CYCLE,
        A6_VECTOR_OPS_PER_CYCLE};
}

inline bool IsA6Product(std::string_view soc)
{
    return soc.find("Ascend960DT") == 0 || soc.find("Ascend960") == 0 || soc.find("960") == 0;
}

inline bool IsA5Product(std::string_view soc)
{
    return soc.find("Ascend950PR") == 0 || soc.find("Ascend950DT") == 0 || soc.find("950") == 0;
}

inline std::uint32_t FindA6FrequencyMhz(std::string_view soc)
{
    struct Entry {
        const char* sku;
        std::uint32_t frequencyMhz;
    };
    static constexpr Entry entries[] = {
        {"961BY", A6_LOW_FREQUENCY_MHZ}, {"969Aw", A6_HIGH_FREQUENCY_MHZ}, {"969A5", A6_MAX_FREQUENCY_MHZ},
        {"969A6", A6_MAX_FREQUENCY_MHZ}, {"969Av", A6_MAX_FREQUENCY_MHZ},  {"969Ax", A6_MAX_FREQUENCY_MHZ},
        {"969B1", A6_MAX_FREQUENCY_MHZ}, {"969B5", A6_MAX_FREQUENCY_MHZ},  {"969Bd", A6_MAX_FREQUENCY_MHZ},
        {"969Be", A6_MAX_FREQUENCY_MHZ}, {"969C5", A6_MAX_FREQUENCY_MHZ},  {"969C6", A6_MAX_FREQUENCY_MHZ},
        {"969Cd", A6_MAX_FREQUENCY_MHZ}, {"969Ce", A6_MAX_FREQUENCY_MHZ},
    };
    for (const auto& entry : entries) {
        if (soc.find(entry.sku) != std::string_view::npos) {
            return entry.frequencyMhz;
        }
    }
    return A6_DEFAULT_FREQUENCY_MHZ;
}

inline std::uint32_t FindA5FrequencyMhz(std::string_view soc)
{
    return soc.find("959") != std::string_view::npos || soc.find("95A") != std::string_view::npos ?
               A5_HIGH_FREQUENCY_MHZ :
               A5_DEFAULT_FREQUENCY_MHZ;
}

inline std::uint32_t FindSocFrequencyMhz(std::string_view soc, std::int64_t architecture)
{
    if (architecture == DAV_9201_ARCH || IsA6Product(soc)) {
        return FindA6FrequencyMhz(soc);
    }
    if (architecture == DAV_3510_ARCH) {
        return FindA5FrequencyMhz(soc);
    }
    return 0;
}

inline const ProductProfile* FindProduct(std::string_view soc)
{
    static constexpr ProductProfile regular{{162.77, 377.80, 130.21, 163.13, 131.76}, 1600, 800, 8192, 256};
    static constexpr ProductProfile high{{177.57, 412.15, 142.05, 177.96, 143.74}, 1600, 800, 8192, 256};
    // Match the family before the SKU. Unknown products must not inherit its peaks.
    if (IsA6Product(soc)) {
        switch (FindA6FrequencyMhz(soc)) {
            case A6_LOW_FREQUENCY_MHZ: {
                static constexpr ProductProfile profile = A6Profile(A6_LOW_FREQUENCY_MHZ);
                return &profile;
            }
            case A6_HIGH_FREQUENCY_MHZ: {
                static constexpr ProductProfile profile = A6Profile(A6_HIGH_FREQUENCY_MHZ);
                return &profile;
            }
            case A6_MAX_FREQUENCY_MHZ: {
                static constexpr ProductProfile profile = A6Profile(A6_MAX_FREQUENCY_MHZ);
                return &profile;
            }
            default: {
                static constexpr ProductProfile profile = A6Profile(A6_DEFAULT_FREQUENCY_MHZ);
                return &profile;
            }
        }
    }
    if (IsA5Product(soc)) {
        return FindA5FrequencyMhz(soc) == A5_HIGH_FREQUENCY_MHZ ? &high : &regular;
    }
    return nullptr;
}

} // namespace npucompute
#endif

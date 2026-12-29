/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_PMU_ARCHITECTURE_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_PMU_ARCHITECTURE_H

#include "injection/injection_hook.h"
#include <acl/acl_platform.h>
#include <cstdint>

namespace aclpti::profiling {

// Query the architecture of the collection device through the original runtime API.
// A zero result means the query failed and the caller must retain its legacy A5 fallback.
inline std::int64_t DetectPmuArchitecture(std::int32_t deviceId)
{
    const auto getInfo =
        reinterpret_cast<aclrtGetDeviceInfoFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtGetDeviceInfo));
    std::int64_t architecture = 0;
    const auto device = static_cast<std::uint32_t>(deviceId);
    if (getInfo == nullptr || getInfo(device, ACL_DEV_ATTR_NPU_ARCH, &architecture) != ACL_SUCCESS) {
        return 0;
    }
    return architecture;
}

} // namespace aclpti::profiling

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_PMU_ARCHITECTURE_H

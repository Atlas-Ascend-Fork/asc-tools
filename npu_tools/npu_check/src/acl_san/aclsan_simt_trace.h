/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_ACLSAN_SIMT_TRACE_H
#define NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_ACLSAN_SIMT_TRACE_H

#include "aclsan_trace_buffer.h"

#include <cstdint>
#include <optional>

namespace aclsan {

constexpr bool IsGridSyncCounterAccess(uint64_t parameterBase, uint64_t address, uint64_t bytes) noexcept
{
    constexpr uint64_t offset = 32U;
    constexpr uint64_t counterBytes = sizeof(uint64_t);
    if (parameterBase < offset || parameterBase % counterBytes != 0U || bytes == 0U) {
        return false;
    }
    const uint64_t counter = parameterBase - offset;
    return address >= counter && address - counter < counterBytes && bytes <= counterBytes - (address - counter);
}

AclsanDeviceSimtSyncData TranslateSimtCall(const ParsedTraceRecord& parsed) noexcept;
AclsanDeviceSimtSyncData TranslateSimtBarrier(const ParsedSimtTraceRecord& parsed) noexcept;
std::optional<AclsanDeviceMemoryAccessData> TranslateSimtTraceRecord(const ParsedSimtTraceRecord& parsed) noexcept;

} // namespace aclsan

#endif // NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_ACLSAN_SIMT_TRACE_H

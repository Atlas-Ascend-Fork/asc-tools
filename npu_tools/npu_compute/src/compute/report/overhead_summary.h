/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_REPORT_OVERHEAD_SUMMARY_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_REPORT_OVERHEAD_SUMMARY_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "aclpti/aclpti_data.h"

namespace npucompute {

struct OverheadDiagnostics {
    std::string_view reason;
    std::optional<uint16_t> taskId;
    std::optional<uint16_t> rtStreamId;
    std::optional<aclptiBlockKey> selectedBlock;
    std::size_t pmuCount = 0;
    std::size_t traceCount = 0;
    std::size_t zeroCount = 0;
    std::size_t invalidCount = 0;
    std::size_t invalidPmuCount = 0;
    std::size_t unmatchedCount = 0;
    std::size_t ambiguousCount = 0;
    std::size_t conflictCount = 0;
    std::size_t matchedCount = 0;
};

struct OverheadSummary {
    std::optional<uint64_t> taskStart;
    std::optional<uint64_t> blockStart;
    std::optional<uint64_t> kernelStart;
    std::optional<uint64_t> firstInstrStart;
    bool degraded = false;
    OverheadDiagnostics diagnostics;
};

OverheadSummary BuildOverheadSummary(const aclptiProfilingDataResult& result);

} // namespace npucompute

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_REPORT_OVERHEAD_SUMMARY_H

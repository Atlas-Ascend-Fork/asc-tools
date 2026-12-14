/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_SHARED_REPORT_COUNTS_H
#define NPU_TOOLS_NPU_CHECK_SRC_SHARED_REPORT_COUNTS_H

#include <cstdint>
#include <map>
#include <string>

namespace npucheck {

enum class ReportTool {
    MEMCHECK = 1,
    INITCHECK = 2,
    RACECHECK = 3,
    SYNCCHECK = 4,
    SOCCHECK = 5,
};

struct ToolSummary {
    std::uint64_t errors = 0;
    std::uint64_t warnings = 0;
    std::uint64_t infos = 0;
    std::uint64_t leaks = 0;
    std::uint64_t unused = 0;
    std::uint64_t hazards = 0;
    std::uint64_t deadlocks = 0;

    ToolSummary& operator+=(const ToolSummary& other)
    {
        errors += other.errors;
        warnings += other.warnings;
        infos += other.infos;
        leaks += other.leaks;
        unused += other.unused;
        hazards += other.hazards;
        deadlocks += other.deadlocks;
        return *this;
    }

    bool HasDiagnostics() const { return errors != 0 || warnings != 0 || infos != 0; }
};

using Summaries = std::map<ReportTool, ToolSummary>;
void AppendReportSummaries(const Summaries& summaries, std::string* out);

} // namespace npucheck

#endif // NPU_TOOLS_NPU_CHECK_SRC_SHARED_REPORT_COUNTS_H

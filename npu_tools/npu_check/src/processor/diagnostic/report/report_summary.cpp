/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "diagnostic/report/report_summary.h"

namespace npucheck::detail {
namespace {

using SummaryCounter = std::uint64_t ToolSummary::*;

struct PatternCounter {
    ReportTool tool;
    const char* pattern;
    SummaryCounter counter;
};

// Reports use this table both during execution and from the service destructor.
constexpr PatternCounter kPatternCounters[] = {
    {ReportTool::MEMCHECK, "leak", &ToolSummary::leaks},
    {ReportTool::INITCHECK, "unused_memory", &ToolSummary::unused},
    {ReportTool::RACECHECK, "hazard_raw", &ToolSummary::hazards},
    {ReportTool::RACECHECK, "hazard_war", &ToolSummary::hazards},
    {ReportTool::RACECHECK, "hazard_waw", &ToolSummary::hazards},
    {ReportTool::RACECHECK, "atomic_semantic", &ToolSummary::hazards},
    {ReportTool::SYNCCHECK, "deadlock", &ToolSummary::deadlocks},
};

void IncrementPatternMetric(const ReportTemplateKey& key, ToolSummary* summary)
{
    for (const auto& entry : kPatternCounters) {
        if (entry.tool == key.tool && key.pattern == entry.pattern) {
            ++(summary->*(entry.counter));
            return;
        }
    }
}

void AccumulateSummary(const ReportRecord& record, Summaries* summaries)
{
    ToolSummary& summary = (*summaries)[record.key.tool];
    if (record.severity == ReportSeverity::ERROR) {
        ++summary.errors;
    } else if (record.severity == ReportSeverity::WARNING) {
        ++summary.warnings;
    } else if (record.severity == ReportSeverity::INFO) {
        ++summary.infos;
    }
    IncrementPatternMetric(record.key, &summary);
}

} // namespace

Summaries CountReportRecords(const std::vector<ReportRecord>& records)
{
    Summaries summaries;
    for (const auto& record : records) {
        AccumulateSummary(record, &summaries);
    }
    return summaries;
}

void AppendReportSummaries(const std::vector<ReportRecord>& records, std::string* out)
{
    npucheck::AppendReportSummaries(CountReportRecords(records), out);
}

} // namespace npucheck::detail

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_CLI_LAUNCH_SUMMARY_H
#define NPU_TOOLS_NPU_CHECK_SRC_CLI_LAUNCH_SUMMARY_H

#include "wire_protocol.h"
#include <algorithm>
#include <map>
#include <string>
#include <sys/types.h>
#include <tuple>
#include <vector>

namespace npucheck {
struct LaunchCheckCounts {
    size_t complete = 0;
    size_t incomplete = 0;
};

using LaunchCounts = std::map<ReportTool, LaunchCheckCounts>;

class LaunchSummary {
public:
    void AddProcess(pid_t pid, const ipc::ConfigureRequest& config, const LaunchCounts& checks, const Summaries& totals)
    {
        for (const auto id : config.tools) {
            const auto tool = ipc::ToReportTool(id);
            const auto found = checks.find(tool);
            const auto count = found == checks.end() ? LaunchCheckCounts{} : found->second;
            const auto summary = totals.find(tool);
            const auto diagnostics = summary == totals.end() ? ToolSummary{} : summary->second;
            processes_.push_back(
                {std::to_string(pid), ipc::ToolName(id), std::to_string(count.complete),
                 std::to_string(count.incomplete), std::to_string(diagnostics.errors),
                 std::to_string(diagnostics.warnings)});
        }
    }

    void AddIncomplete(
        pid_t pid, const ipc::LaunchReport& launch, const std::string& stage, const std::string& reason,
        const std::string& checkers)
    {
        if (launch.launchId != 0) {
            failures_[{pid, stage, reason, checkers}].try_emplace(launch.launchId, launch.kernelName);
        }
    }

    void Append(bool grouped, std::string& text) const
    {
        if (grouped) {
            AppendTable("PROCESS SUMMARY", processes_, text);
        }
        if (failures_.empty()) {
            return;
        }
        Table rows{{"STAGE", "REASON", "CHECKER", "COUNT", "LAUNCH IDS"}};
        if (grouped) {
            rows.front().insert(rows.front().begin(), "PID");
        }
        for (const auto& [key, ids] : failures_) {
            const auto& [pid, stage, reason, checkers] = key;
            Row row{stage, reason, checkers.empty() ? "-" : checkers, std::to_string(ids.size()), FormatIds(ids)};
            if (grouped) {
                row.insert(row.begin(), std::to_string(pid));
            }
            rows.push_back(std::move(row));
        }
        AppendTable("INCOMPLETE SUMMARY", rows, text);
    }

private:
    using Row = std::vector<std::string>;
    using Table = std::vector<Row>;
    using FailureKey = std::tuple<pid_t, std::string, std::string, std::string>;
    Table processes_{{"PID", "CHECKER", "COMPLETE", "INCOMPLETE", "ERRORS", "WARNINGS"}};
    using LaunchNames = std::map<uint64_t, std::string>;
    std::map<FailureKey, LaunchNames> failures_;

    static std::string FormatIds(const LaunchNames& ids)
    {
        constexpr size_t maxDisplayed = 5;
        size_t shown = 0;
        std::string result;
        std::string names;
        for (const auto& [id, name] : ids) {
            if (shown == maxDisplayed) {
                result += ",... (+" + std::to_string(ids.size() - shown) + ")";
                break;
            }
            if (!result.empty()) {
                result += ',';
            }
            result += std::to_string(id);
            if (!name.empty()) {
                names += "\n         launch " + std::to_string(id) + ": " + name;
            }
            ++shown;
        }
        return result + names;
    }

    static void AppendTable(const std::string& title, const Table& rows, std::string& text)
    {
        std::vector<size_t> widths(rows.front().size());
        for (const auto& row : rows) {
            for (size_t i = 0; i < row.size(); ++i) {
                widths[i] = std::max(widths[i], row[i].size());
            }
        }
        text += "\n========= " + title + " =========\n";
        for (const auto& row : rows) {
            for (size_t i = 0; i < row.size(); ++i) {
                text += row[i];
                if (i + 1 < row.size()) {
                    text.append(widths[i] - row[i].size(), ' ');
                    text += "    ";
                }
            }
            text += '\n';
        }
        text += '\n';
    }
};
} // namespace npucheck
#endif // NPU_TOOLS_NPU_CHECK_SRC_CLI_LAUNCH_SUMMARY_H

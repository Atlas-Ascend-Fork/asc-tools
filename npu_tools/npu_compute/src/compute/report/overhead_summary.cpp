/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "report/overhead_summary.h"

#include <algorithm>
#include <limits>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include "acl_pti/data/data_types.h"

namespace npucompute {
namespace {

using TaskKey = std::pair<uint16_t, uint16_t>;
using CoreKey = std::pair<aclptiCoreType, uint8_t>;
using BlockIdentity = std::tuple<uint16_t, uint16_t, aclptiCoreType>;
using TraceTimes = std::pair<uint64_t, uint64_t>;

struct TaskBoundary {
    std::optional<uint64_t> counter;
    bool conflict = false;

    void Add(uint64_t value)
    {
        if (counter && *counter != value) {
            conflict = true;
        } else {
            counter = value;
        }
    }
};

struct TaskWindow {
    TaskKey key;
    TaskBoundary start;
    TaskBoundary end;
    std::optional<uint8_t> sqeType;
    bool sqeConflict = false;
};

struct BlockWindow {
    aclptiBlockKey key;
    uint64_t start;
    uint64_t end;
    uint64_t prefixMaxEnd = 0;
    std::optional<TraceTimes> traceTimes;
    bool traceConflict = false;
};

using CoreWindows = std::map<CoreKey, std::vector<BlockWindow>>;

void Degrade(OverheadSummary& summary, std::string_view reason)
{
    summary.degraded = true;
    if (summary.diagnostics.reason.empty()) {
        summary.diagnostics.reason = reason;
    }
}

bool IsKernelTaskLog(const aclptiTaskLogRow& log, uint64_t replayId)
{
    if (log.replayId != replayId ||
        (log.funcType != aclpti::data::kTaskStartFunctionType && log.funcType != aclpti::data::kTaskEndFunctionType)) {
        return false;
    }
    return log.sqeType == static_cast<uint8_t>(aclptiDavidSqeType::Aic) ||
           log.sqeType == static_cast<uint8_t>(aclptiDavidSqeType::Aiv) ||
           log.sqeType == static_cast<uint8_t>(aclptiDavidSqeType::Fusion);
}

std::optional<TaskWindow> FindTask(const aclptiReplayData& replay, uint64_t replayId)
{
    std::optional<TaskWindow> task;
    for (const auto& log : replay.taskLogs) {
        if (!IsKernelTaskLog(log, replayId)) {
            continue;
        }
        const TaskKey key{log.taskId, log.rtStreamId};
        if (task && task->key != key) {
            return std::nullopt;
        }
        if (!task) {
            task.emplace();
            task->key = key;
        }
        auto& boundary = log.funcType == aclpti::data::kTaskStartFunctionType ? task->start : task->end;
        boundary.Add(log.systemCounter);
        task->sqeConflict = task->sqeConflict || (task->sqeType && *task->sqeType != log.sqeType);
        task->sqeType = log.sqeType;
    }
    return task;
}

bool HasConflictingBoundaries(const TaskWindow& task)
{
    return task.start.conflict || task.end.conflict || task.sqeConflict ||
           (task.start.counter && task.end.counter && *task.start.counter > *task.end.counter);
}

bool Incomplete(const aclptiReplayData& replay)
{
    const auto& stats = replay.stats;
    return replay.status != ACLPTI_SUCCESS || stats.failedRecordCount != 0 || stats.rejectedChunkCount != 0 ||
           stats.receivedBytes != stats.acceptedBytes;
}

bool ValidPmuWindow(const aclptiPmuIdentity& pmu, const TaskWindow& task)
{
    return (pmu.coreType == ACLPTI_CORE_TYPE_AIC || pmu.coreType == ACLPTI_CORE_TYPE_AIV) &&
           pmu.taskStartSystemCounter <= pmu.taskEndSystemCounter &&
           (!task.start.counter || pmu.taskStartSystemCounter >= *task.start.counter) &&
           (!task.end.counter || pmu.taskEndSystemCounter <= *task.end.counter);
}

CoreWindows IndexPmuWindows(const aclptiReplayData& replay, const TaskWindow& task, OverheadSummary& summary)
{
    std::map<BlockIdentity, const aclptiPmuIdentity*> blocks;
    for (const auto& pmu : replay.pmuRecords) {
        if (pmu.funcType != aclpti::data::kBlockPmuFunctionType || TaskKey{pmu.taskId, pmu.rtStreamId} != task.key) {
            continue;
        }
        ++summary.diagnostics.pmuCount;
        auto [block, inserted] = blocks.try_emplace({pmu.blockId, pmu.subBlockId, pmu.coreType}, &pmu);
        if (!inserted && block->second &&
            std::tie(
                block->second->coreId, block->second->taskStartSystemCounter, block->second->taskEndSystemCounter) !=
                std::tie(pmu.coreId, pmu.taskStartSystemCounter, pmu.taskEndSystemCounter)) {
            block->second = nullptr;
            ++summary.diagnostics.conflictCount;
            Degrade(summary, "Conflicting PMU block windows");
        }
    }
    CoreWindows byCore;
    for (const auto& entry : blocks) {
        const auto* pmu = entry.second;
        if (pmu == nullptr) {
            continue;
        }
        if (!ValidPmuWindow(*pmu, task)) {
            ++summary.diagnostics.invalidPmuCount;
            Degrade(summary, "Invalid PMU block window");
            continue;
        }
        const aclptiBlockKey key{pmu->blockId, pmu->subBlockId, pmu->coreType, pmu->coreId};
        const auto start = pmu->taskStartSystemCounter;
        if (!summary.blockStart || start < *summary.blockStart) {
            summary.blockStart = start;
        }
        byCore[{pmu->coreType, pmu->coreId}].push_back({key, start, pmu->taskEndSystemCounter, 0, std::nullopt, false});
    }
    return byCore;
}

std::optional<CoreKey> ExecutionCore(const aclptiOverheadRecord& record)
{
    enum class Subcore : uint8_t { Vec0 = 0, Vec1 = 1, Cube = 2 };
    const auto subcore = static_cast<Subcore>(record.subcoreType);
    if (subcore == Subcore::Cube) {
        return CoreKey{ACLPTI_CORE_TYPE_AIC, record.aicoreId};
    }
    if (subcore != Subcore::Vec0 && subcore != Subcore::Vec1) {
        return std::nullopt;
    }
    // SDK core IDs already include the die offset. PMU vector IDs enumerate two subcores per core.
    constexpr uint32_t vectorSubcoresPerCore = 2;
    const uint32_t coreId = vectorSubcoresPerCore * record.aicoreId + record.subcoreType;
    if (coreId > std::numeric_limits<uint8_t>::max()) {
        return std::nullopt;
    }
    return CoreKey{ACLPTI_CORE_TYPE_AIV, static_cast<uint8_t>(coreId)};
}

void SortWindows(CoreWindows& byCore)
{
    for (auto& entry : byCore) {
        auto& windows = entry.second;
        std::sort(windows.begin(), windows.end(), [](const BlockWindow& left, const BlockWindow& right) {
            return left.start < right.start;
        });
        uint64_t maxEnd = 0;
        for (auto& window : windows) {
            maxEnd = std::max(maxEnd, window.end);
            window.prefixMaxEnd = maxEnd;
        }
    }
}

BlockWindow* FindUniqueWindow(std::vector<BlockWindow>& windows, const TraceTimes& times, bool& ambiguous)
{
    auto next = std::upper_bound(
        windows.begin(), windows.end(), times.first,
        [](uint64_t start, const BlockWindow& window) { return start < window.start; });
    BlockWindow* match = nullptr;
    // Earlier windows can contain the record even when the nearest start does not.
    while (next != windows.begin()) {
        --next;
        if (next->prefixMaxEnd < times.second) {
            break;
        }
        if (next->end < times.second) {
            continue;
        }
        if (match != nullptr) {
            ambiguous = true;
            return nullptr;
        }
        match = &*next;
    }
    return match;
}

void AssociateTrace(const aclptiOverheadRecord& record, CoreWindows& byCore, OverheadSummary& summary)
{
    auto& diagnostics = summary.diagnostics;
    if (record.firstInstrStart == 0) {
        ++diagnostics.zeroCount;
        return;
    }
    const auto core = ExecutionCore(record);
    if (!core || record.kernelStart == 0 || record.kernelStart > record.firstInstrStart) {
        ++diagnostics.invalidCount;
        Degrade(summary, "Invalid trace core or timestamp");
        return;
    }
    const TraceTimes times{record.kernelStart, record.firstInstrStart};
    const auto found = byCore.find(*core);
    bool ambiguous = false;
    auto* window = found == byCore.end() ? nullptr : FindUniqueWindow(found->second, times, ambiguous);
    if (window == nullptr) {
        if (ambiguous) {
            ++diagnostics.ambiguousCount;
            Degrade(summary, "Trace matches multiple PMU block windows");
        } else {
            ++diagnostics.unmatchedCount;
            Degrade(summary, "Trace has no matching PMU block window");
        }
        return;
    }
    if (!window->traceTimes) {
        window->traceTimes = times;
    } else if (*window->traceTimes != times && !window->traceConflict) {
        window->traceConflict = true;
        ++diagnostics.conflictCount;
        Degrade(summary, "Conflicting trace timestamps for one block");
    }
}

void SelectBest(const CoreWindows& byCore, OverheadSummary& summary)
{
    const auto rank = [](const BlockWindow& window) {
        return std::tie(
            window.start, *window.traceTimes, window.key.coreType, window.key.coreId, window.key.blockId,
            window.key.subBlockId);
    };
    const BlockWindow* best = nullptr;
    for (const auto& entry : byCore) {
        for (const auto& window : entry.second) {
            if (!window.traceTimes || window.traceConflict) {
                continue;
            }
            ++summary.diagnostics.matchedCount;
            if (best == nullptr || rank(window) < rank(*best)) {
                best = &window;
            }
        }
    }
    if (best != nullptr) {
        summary.blockStart = best->start;
        summary.kernelStart = best->traceTimes->first;
        summary.firstInstrStart = best->traceTimes->second;
        summary.diagnostics.selectedBlock = best->key;
    }
}

void MatchReplay(const aclptiOverheadData& overhead, const aclptiReplayData& replay, OverheadSummary& summary)
{
    const auto task = FindTask(replay, overhead.replayId);
    if (!task) {
        Degrade(summary, "Target task cannot be uniquely identified");
        return;
    }
    summary.diagnostics.taskId = task->key.first;
    summary.diagnostics.rtStreamId = task->key.second;
    if (!task->start.conflict && !task->sqeConflict) {
        summary.taskStart = task->start.counter;
    }
    if (HasConflictingBoundaries(*task) || Incomplete(replay)) {
        Degrade(summary, "Overhead replay is incomplete or task boundaries conflict");
        return;
    }

    auto byCore = IndexPmuWindows(replay, *task, summary);
    if (!task->start.counter || !task->end.counter) {
        Degrade(summary, "Task boundary missing");
    } else if (byCore.empty()) {
        Degrade(summary, "No credible block PMU windows");
    } else if (overhead.status != ACLPTI_SUCCESS) {
        Degrade(summary, "Overhead trace collection failed");
    } else if (overhead.records.empty()) {
        Degrade(summary, "Overhead trace is empty");
    } else {
        SortWindows(byCore);
        for (const auto& record : overhead.records) {
            AssociateTrace(record, byCore, summary);
        }
        SelectBest(byCore, summary);
    }
}

} // namespace

OverheadSummary BuildOverheadSummary(const aclptiProfilingDataResult& result)
{
    OverheadSummary summary;
    if (!result.overheadData) {
        Degrade(summary, "Overhead data missing");
        return summary;
    }
    const auto& overhead = *result.overheadData;
    summary.diagnostics.traceCount = overhead.records.size();
    const auto replay = result.replayData.find(overhead.replayId);
    if (replay == result.replayData.end() || replay->second.kind != aclptiReplayKind::AiCoreOverhead ||
        overhead.deviceId < 0 || replay->second.deviceId != overhead.deviceId) {
        Degrade(summary, "Overhead replay missing or belongs to another device or replay kind");
        return summary;
    }
    MatchReplay(overhead, replay->second, summary);
    return summary;
}

} // namespace npucompute

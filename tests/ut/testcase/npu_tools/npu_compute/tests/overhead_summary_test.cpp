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
#include <gtest/gtest.h>

#include "acl_pti/data/data_types.h"

namespace npucompute {
namespace {

using namespace aclpti::data;

class OverheadSummaryTest : public testing::Test {
protected:
    static constexpr uint64_t kReplayId = 7;
    static constexpr int32_t kDeviceId = 1;
    static constexpr uint16_t kTaskId = 8;
    static constexpr uint16_t kStreamId = 9;
    static constexpr uint8_t kVec0 = 0;
    static constexpr uint8_t kVec1 = 1;
    static constexpr uint8_t kCube = 2;

    void SetUp() override
    {
        result.overheadData.emplace();
        result.overheadData->replayId = kReplayId;
        result.overheadData->deviceId = kDeviceId;
        result.overheadData->status = ACLPTI_SUCCESS;
        Replay().kind = aclptiReplayKind::AiCoreOverhead;
        Replay().deviceId = kDeviceId;
        constexpr auto sqe = static_cast<uint8_t>(aclptiDavidSqeType::Aiv);
        Replay().taskLogs = {
            {kReplayId, kTaskStartFunctionType, kTaskId, kStreamId, 100, 0, 0, ACLPTI_CORE_TYPE_AIV, 0, sqe},
            {kReplayId, kTaskEndFunctionType, kTaskId, kStreamId, 300, 0, 0, ACLPTI_CORE_TYPE_AIV, 0, sqe}};
    }

    aclptiReplayData& Replay() { return result.replayData[kReplayId]; }

    void Pmu(
        uint8_t coreId, uint16_t blockId, uint64_t start, uint64_t end = 250,
        aclptiCoreType coreType = ACLPTI_CORE_TYPE_AIV, uint16_t subBlockId = 0)
    {
        Replay().pmuRecords.push_back(
            {kBlockPmuFunctionType, kTaskId, kStreamId, coreType, coreId, blockId, subBlockId, start, end});
    }

    void Trace(uint8_t aicore, uint8_t subcore, uint64_t start, uint64_t first)
    {
        result.overheadData->records.push_back({aicore, subcore, start, first});
    }

    void ExpectSummary(
        std::optional<uint64_t> taskStart, std::optional<uint64_t> blockStart,
        std::optional<uint64_t> kernelStart = std::nullopt, std::optional<uint64_t> firstStart = std::nullopt,
        bool degraded = false) const
    {
        const auto summary = BuildOverheadSummary(result);
        EXPECT_EQ(summary.taskStart, taskStart);
        EXPECT_EQ(summary.blockStart, blockStart);
        EXPECT_EQ(summary.kernelStart, kernelStart);
        EXPECT_EQ(summary.firstInstrStart, firstStart);
        EXPECT_EQ(summary.degraded, degraded);
    }

    aclptiProfilingDataResult result;
};

TEST_F(OverheadSummaryTest, OnlyKernelSqeTypesProvideTaskTimestamps)
{
    Pmu(0, 1, 110);
    Trace(0, kVec0, 130, 150);
    for (const auto type : {aclptiDavidSqeType::Aic, aclptiDavidSqeType::Aiv, aclptiDavidSqeType::Fusion}) {
        for (auto& log : Replay().taskLogs) {
            log.sqeType = static_cast<uint8_t>(type);
        }
        ExpectSummary(100, 110, 130, 150);
    }
    Replay().taskLogs.front().sqeType = ACLPTI_SQE_TYPE_UNAVAILABLE;
    ExpectSummary(std::nullopt, 110, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, ChoosesOneBlockAndUsesAllTimestampTieBreaks)
{
    Pmu(0, 1, 110);
    Pmu(1, 2, 111);
    Pmu(2, 3, 110);
    Pmu(3, 4, 110);
    Pmu(4, 5, 110);
    Trace(0, kVec0, 140, 180);
    Trace(0, kVec1, 115, 130);
    Trace(1, kVec0, 130, 160);
    Trace(1, kVec1, 120, 170);
    Trace(2, kVec0, 120, 150);
    ExpectSummary(100, 110, 120, 150);
    std::reverse(Replay().pmuRecords.begin(), Replay().pmuRecords.end());
    std::reverse(result.overheadData->records.begin(), result.overheadData->records.end());
    ExpectSummary(100, 110, 120, 150);
}

TEST_F(OverheadSummaryTest, SkipsZeroAndMatchesLaterExecutionOnSameCore)
{
    Pmu(0, 1, 110, 140);
    Pmu(0, 54, 150, 210);
    Trace(0, kVec0, 115, 0);
    Trace(0, kVec0, 160, 180);
    ExpectSummary(100, 150, 160, 180);
    EXPECT_EQ(BuildOverheadSummary(result).diagnostics.zeroCount, 1);
}

TEST_F(OverheadSummaryTest, AllZeroIsNormalButEmptyTraceDegrades)
{
    Pmu(0, 1, 110);
    Pmu(1, 2, 115);
    Trace(0, kVec0, 120, 0);
    Trace(0, kVec1, 125, 0);
    ExpectSummary(100, 110);
    result.overheadData->records.clear();
    ExpectSummary(100, 110, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, RejectsOverlapAndSharedEndpoint)
{
    Pmu(0, 1, 110, 160);
    Pmu(0, 2, 150, 210);
    Trace(0, kVec0, 150, 155);
    ExpectSummary(100, 110, std::nullopt, std::nullopt, true);
    EXPECT_EQ(BuildOverheadSummary(result).diagnostics.ambiguousCount, 1);
    Replay().pmuRecords.front().taskEndSystemCounter = 150;
    result.overheadData->records.front().firstInstrStart = 150;
    ExpectSummary(100, 110, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, SearchesEarlierWindowAndAcceptsInclusiveLimits)
{
    Pmu(0, 1, 110, 180);
    Pmu(0, 2, 120, 150);
    Trace(0, kVec0, 120, 180);
    ExpectSummary(100, 110, 120, 180);
    result.overheadData->records.front().kernelStart = 110;
    ExpectSummary(100, 110, 110, 180);
    result.overheadData->records.front().firstInstrStart = 181;
    ExpectSummary(100, 110, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, UsesOnlyTargetReplayTaskAndBlockPmu)
{
    Pmu(0, 1, 120);
    Pmu(0, 2, 105);
    Pmu(0, 3, 106);
    Replay().pmuRecords[1].rtStreamId++;
    Replay().pmuRecords[2].funcType = kTaskPmuFunctionType;
    auto& other = result.replayData[kReplayId + 1];
    other = Replay();
    other.deviceId++;
    other.pmuRecords.front().taskStartSystemCounter = 101;
    Trace(0, kVec0, 130, 150);
    ExpectSummary(100, 120, 130, 150);
    Replay().deviceId++;
    ExpectSummary(std::nullopt, std::nullopt, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, MapsCubeAndBothVectorSubcoresWithDieOffsetAlreadyApplied)
{
    Pmu(18, 16, 110, 200, ACLPTI_CORE_TYPE_AIC);
    Pmu(36, 16, 120, 200);
    Pmu(37, 16, 130, 200, ACLPTI_CORE_TYPE_AIV, 1);
    Trace(18, kCube, 131, 150);
    ExpectSummary(100, 110, 131, 150);
    result.overheadData->records.front().subcoreType = kVec0;
    ExpectSummary(100, 120, 131, 150);
    result.overheadData->records.front().subcoreType = kVec1;
    ExpectSummary(100, 130, 131, 150);
}

TEST_F(OverheadSummaryTest, RejectsInvalidDataAndKeepsOtherValidBlocks)
{
    Pmu(0, 1, 99);
    Pmu(1, 2, 110);
    Trace(0, 3, 130, 150);
    Trace(128, kVec1, 130, 150);
    Trace(0, kVec1, 0, 150);
    Trace(0, kVec1, 150, 130);
    Trace(0, kVec1, 130, 150);
    ExpectSummary(100, 110, 130, 150, true);
    const auto diagnostics = BuildOverheadSummary(result).diagnostics;
    EXPECT_EQ(diagnostics.invalidCount, 4);
    EXPECT_EQ(diagnostics.invalidPmuCount, 1);
}

TEST_F(OverheadSummaryTest, DeduplicatesAndRejectsConflictsForTheSameBlock)
{
    Pmu(0, 1, 110);
    Pmu(0, 1, 110);
    Pmu(1, 2, 120);
    Trace(0, kVec0, 130, 150);
    Trace(0, kVec0, 130, 150);
    Trace(0, kVec1, 133, 153);
    ExpectSummary(100, 110, 130, 150);
    result.overheadData->records[1].firstInstrStart = 151;
    ExpectSummary(100, 120, 133, 153, true);
    result.overheadData->records[1].firstInstrStart = 150;
    Replay().pmuRecords[1].taskStartSystemCounter = 115;
    ExpectSummary(100, 120, 133, 153, true);
}

TEST_F(OverheadSummaryTest, PartialOrConflictingBlockLogsDoNotExcludeEarliestPmuBlock)
{
    Pmu(36, 16, 120, 250);
    Pmu(37, 17, 110, 250);
    Replay().blockLogs = {
        {kReplayId, kBlockStartFunction, kTaskId, kStreamId, 105, 16, 0, ACLPTI_CORE_TYPE_AIV, 1},
        {kReplayId, kBlockStartFunction, kTaskId, kStreamId, 104, 17, 0, ACLPTI_CORE_TYPE_AIC, 1}};
    Trace(18, kVec0, 130, 150);
    Trace(18, kVec1, 135, 155);
    ExpectSummary(100, 110, 135, 155);
    Replay().blockLogs.pop_back();
    ExpectSummary(100, 110, 135, 155);
}

TEST_F(OverheadSummaryTest, PreservesLargeUnsignedCounters)
{
    constexpr uint64_t kOffset = 9007199254740993ULL;
    Replay().taskLogs.front().systemCounter += kOffset;
    Replay().taskLogs.back().systemCounter += kOffset;
    Pmu(0, 1, 110 + kOffset, 250 + kOffset);
    Trace(0, kVec0, 120 + kOffset, 130 + kOffset);
    ExpectSummary(100 + kOffset, 110 + kOffset, 120 + kOffset, 130 + kOffset);
}

TEST_F(OverheadSummaryTest, RetainsTrustedValuesWithMissingBoundariesOrReadbackFailure)
{
    Pmu(0, 1, 110);
    Trace(0, kVec0, 130, 150);
    result.overheadData->status = ACLPTI_ERROR_PROFILING_FAILED;
    ExpectSummary(100, 110, std::nullopt, std::nullopt, true);
    result.overheadData->status = ACLPTI_SUCCESS;
    Replay().taskLogs.pop_back();
    ExpectSummary(100, 110, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, RequiresKernelTaskLogEvenWithUniqueBlockPmu)
{
    Pmu(0, 1, 110);
    Trace(0, kVec0, 130, 150);
    for (auto& log : Replay().taskLogs) {
        log.sqeType = ACLPTI_SQE_TYPE_UNAVAILABLE;
    }
    ExpectSummary(std::nullopt, std::nullopt, std::nullopt, std::nullopt, true);
    Replay().taskLogs.clear();
    ExpectSummary(std::nullopt, std::nullopt, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, FailedOrIncompleteReplayKeepsOnlyIndependentTaskStart)
{
    Pmu(0, 1, 110);
    Trace(0, kVec0, 130, 150);
    Replay().stats.rejectedChunkCount = 1;
    ExpectSummary(100, std::nullopt, std::nullopt, std::nullopt, true);
    Replay().stats.rejectedChunkCount = 0;
    Replay().status = ACLPTI_ERROR_PROFILING_FAILED;
    ExpectSummary(100, std::nullopt, std::nullopt, std::nullopt, true);
    Replay().status = ACLPTI_SUCCESS;
    auto conflictingEnd = Replay().taskLogs.back();
    conflictingEnd.systemCounter++;
    Replay().taskLogs.push_back(conflictingEnd);
    ExpectSummary(100, std::nullopt, std::nullopt, std::nullopt, true);
}

TEST_F(OverheadSummaryTest, RequiresAnUnambiguousTaskAndUsesNoTaskPmuAsBlockFallback)
{
    Pmu(0, 1, 110);
    Replay().pmuRecords.front().funcType = kTaskPmuFunctionType;
    Trace(0, kVec0, 130, 150);
    ExpectSummary(100, std::nullopt, std::nullopt, std::nullopt, true);
    auto otherStart = Replay().taskLogs.front();
    otherStart.rtStreamId++;
    Replay().taskLogs.push_back(otherStart);
    ExpectSummary(std::nullopt, std::nullopt, std::nullopt, std::nullopt, true);
    result.overheadData.reset();
    ExpectSummary(std::nullopt, std::nullopt, std::nullopt, std::nullopt, true);
}

} // namespace
} // namespace npucompute

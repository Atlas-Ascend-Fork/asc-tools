/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include <gtest/gtest.h>

#include "biu/biu_pipeline.h"

#include <boost/filesystem.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <tuple>
#include <string>
#include <vector>

namespace {

uint32_t Stamp(uint16_t value, uint8_t blockByte = 0)
{
    return 0xe0000000U | (static_cast<uint32_t>(blockByte) << 16U) | value;
}

std::vector<uint32_t> TraceWords(uint64_t timestamp, uint16_t blockId, uint16_t busyCycles)
{
    return {
        Stamp(static_cast<uint16_t>(timestamp), static_cast<uint8_t>(blockId)),
        Stamp(static_cast<uint16_t>(timestamp >> 16U), static_cast<uint8_t>(blockId >> 8U)),
        Stamp(static_cast<uint16_t>(timestamp >> 32U)),
        Stamp(static_cast<uint16_t>(timestamp >> 48U)),
        0xf0000000U,
        0xf001000aU,
        0x00030005U,
        0xf0000000U | busyCycles,
        0xefffffffU,
        0xddddddddU,
    };
}

uint32_t EventWord(uint8_t ctrl, uint16_t event, uint16_t cycles)
{
    return (static_cast<uint32_t>(ctrl & 0xfU) << 28U) | (static_cast<uint32_t>(event & 0xfffU) << 16U) | cycles;
}

uint32_t DfxWord(uint8_t ctrl, uint16_t regionId, uint16_t cycles)
{
    return (static_cast<uint32_t>(ctrl & 0xfU) << 28U) | (static_cast<uint32_t>(regionId & 0xfffU) << 16U) | cycles;
}

uint32_t StampWord(uint32_t value) { return 0xe0000000U | value; }

TEST(NpuComputeBiuPipeline, ParseIntervals)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = TraceWords(1000, 4, 15);
    replay.channels[{2, aclptiBiuCoreKind::Aiv0}] = TraceWords(1100, 9, 4);

    npucompute::BiuClockConfig clocks{100000000.0, 1000000000.0, 2000000000.0, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> intervals;
    const aclptiResult status = npucompute::ParsePipelineReplay(
        7, replay, clocks,
        [&intervals](const npucompute::BiuTraceEvent& interval) {
            intervals.push_back(interval);
            return ACLPTI_SUCCESS;
        },
        &stats);

    ASSERT_TRUE(status == ACLPTI_SUCCESS);
    std::vector<npucompute::BiuTraceEvent> busyIntervals;
    std::copy_if(intervals.begin(), intervals.end(), std::back_inserter(busyIntervals), [](const auto& event) {
        return !event.isDfx;
    });
    ASSERT_TRUE(busyIntervals.size() == 2);
    ASSERT_TRUE(busyIntervals[0].channel.groupId == 0);
    ASSERT_TRUE(busyIntervals[0].channel.coreKind == aclptiBiuCoreKind::Aic);
    ASSERT_TRUE(busyIntervals[0].name == "SCALAR");
    ASSERT_TRUE(busyIntervals[0].blockId == 4);
    ASSERT_TRUE(std::abs(busyIntervals[0].startUs) < 1e-12);
    ASSERT_TRUE(std::abs(busyIntervals[0].durationUs - 0.02) < 1e-12);
    ASSERT_TRUE(busyIntervals[1].channel.groupId == 2);
    ASSERT_TRUE(std::abs(busyIntervals[1].startUs - 0.9995) < 1e-12);
    ASSERT_TRUE(std::abs(busyIntervals[1].durationUs - 0.0045) < 1e-12);
    ASSERT_TRUE(stats.payloadBytes == 80);
    ASSERT_TRUE(stats.paddingBytes == 8);
    ASSERT_TRUE(stats.intervalCount == 2);
}

TEST(NpuComputeBiuPipeline, ParsesReplayLargerThan64MiB)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = TraceWords(1000, 4, 15);
    constexpr size_t payloadBytes = 64U * 1024U * 1024U + sizeof(uint32_t);
    words.resize(payloadBytes / sizeof(uint32_t), 0xddddddddU);

    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    size_t scalarEvents = 0;
    const auto status = npucompute::ParsePipelineReplay(
        1, replay, clocks,
        [&scalarEvents](const auto& event) {
            scalarEvents += !event.isDfx && event.pipe == npucompute::BiuPipe::Scalar;
            return ACLPTI_SUCCESS;
        },
        &stats);
    EXPECT_EQ(status, ACLPTI_SUCCESS);
    EXPECT_EQ(stats.payloadBytes, payloadBytes);
    EXPECT_EQ(scalarEvents, 1U);
}

TEST(NpuComputeBiuPipeline, IncompleteIntervalsAreSkipped)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    // vector_add: unknown initial SCALAR start, complete MTE2, unclosed SCALAR tail.
    for (const auto core : {aclptiBiuCoreKind::Aiv0, aclptiBiuCoreKind::Aiv1}) {
        replay.channels[{0, core}] = {Stamp(1000), Stamp(0),    Stamp(0),    Stamp(0),
                                      0xf0010014U, 0xf01001b0U, 0xf00004daU, 0xf0010004U};
    }
    npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    const auto parse = [&]() {
        return npucompute::ParsePipelineReplay(1, replay, clocks, [](const auto&) { return ACLPTI_SUCCESS; }, &stats);
    };
    ASSERT_TRUE(parse() == ACLPTI_SUCCESS);
    ASSERT_TRUE(stats.intervalCount == 2);
    ASSERT_TRUE(stats.incompleteIntervalCount == 4);
    // A new anchor also ends an unclosed interval without losing later data.
    auto& words = replay.channels.begin()->second;
    const auto next = words;
    words.insert(words.end(), next.begin(), next.end());
    ASSERT_TRUE(parse() == ACLPTI_SUCCESS);
    ASSERT_TRUE(stats.intervalCount == 3);
    ASSERT_TRUE(stats.incompleteIntervalCount == 6);
    // A valid stream with only incomplete intervals still permits an empty trace.
    replay.channels.clear();
    replay.channels[{0, aclptiBiuCoreKind::Aiv0}] = {Stamp(1000), Stamp(0), Stamp(0), Stamp(0), 0xf0010014U};
    ASSERT_TRUE(parse() == ACLPTI_SUCCESS);
    ASSERT_TRUE(stats.intervalCount == 0);
    ASSERT_TRUE(stats.incompleteIntervalCount == 1);
}

TEST(NpuComputeBiuPipeline, KeepsValidEventsBeforeBadChannelDataAndContinuesOtherChannels)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = TraceWords(1000, 1, 10);
    auto& damaged = replay.channels[{0, aclptiBiuCoreKind::Aiv0}];
    damaged = TraceWords(1100, 2, 11);
    damaged.push_back(0x70000000U);
    const auto afterError = TraceWords(1200, 9, 12);
    damaged.insert(damaged.end(), afterError.begin(), afterError.end());
    replay.channels[{0, aclptiBiuCoreKind::Aiv1}] = TraceWords(1300, 3, 13);

    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    const auto status = npucompute::ParsePipelineReplay(
        7, replay, clocks,
        [&events](const auto& event) {
            events.push_back(event);
            return ACLPTI_SUCCESS;
        },
        &stats);
    ASSERT_EQ(status, ACLPTI_SUCCESS);
    std::vector<uint16_t> scalarBlocks;
    for (const auto& event : events) {
        if (!event.isDfx && event.pipe == npucompute::BiuPipe::Scalar) {
            scalarBlocks.push_back(event.blockId);
        }
    }
    EXPECT_EQ(scalarBlocks, (std::vector<uint16_t>{1, 2, 3}));
    EXPECT_EQ(stats.invalidRecordCount, 1U);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().key.groupId, 0U);
    EXPECT_EQ(stats.channelFailures.front().key.coreKind, aclptiBiuCoreKind::Aiv0);
    EXPECT_EQ(stats.channelFailures.front().status, ACLPTI_ERROR_DECODE);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, 10U);
    EXPECT_GT(stats.channelFailures.front().retainedEvents, 0U);
}

TEST(NpuComputeBiuPipeline, KeepsValidPrefixWhenOnlyChannelHasDecodeError)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = TraceWords(1000, 4, 15);
    words.push_back(0x70000000U);
    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    const auto status = npucompute::ParsePipelineReplay(
        7, replay, clocks,
        [&events](const auto& event) {
            events.push_back(event);
            return ACLPTI_SUCCESS;
        },
        &stats);
    EXPECT_EQ(status, ACLPTI_SUCCESS);
    EXPECT_NE(
        std::find_if(
            events.begin(), events.end(),
            [](const auto& event) {
                return event.blockId == 4 && event.pipe == npucompute::BiuPipe::Scalar && !event.isDfx;
            }),
        events.end());
    EXPECT_EQ(stats.invalidRecordCount, 1U);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().key.coreKind, aclptiBiuCoreKind::Aic);
    EXPECT_EQ(stats.channelFailures.front().status, ACLPTI_ERROR_DECODE);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, 10U);
    EXPECT_GT(stats.channelFailures.front().retainedEvents, 0U);
}

TEST(NpuComputeBiuPipeline, FindsOriginInHealthyChannelAfterFirstChannelFails)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = {0x70000000U};
    replay.channels[{0, aclptiBiuCoreKind::Aiv0}] = TraceWords(1000, 8, 15);
    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            7, replay, clocks,
            [&events](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().status, ACLPTI_ERROR_DECODE);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, 0U);
    EXPECT_EQ(stats.channelFailures.front().retainedEvents, 0U);
    EXPECT_NE(
        std::find_if(
            events.begin(), events.end(), [](const auto& event) { return event.blockId == 8 && !event.isDfx; }),
        events.end());
}

TEST(NpuComputeBiuPipeline, KeepsEventsWhenFinalTimestampIsTruncated)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = TraceWords(1000, 4, 15);
    words.push_back(Stamp(2000));
    words.push_back(Stamp(0));
    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            7, replay, clocks,
            [&events](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().status, ACLPTI_ERROR_TRACE_INCOMPLETE);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, words.size());
    EXPECT_NE(
        std::find_if(
            events.begin(), events.end(), [](const auto& event) { return event.blockId == 4 && !event.isDfx; }),
        events.end());
}

TEST(NpuComputeBiuPipeline, KeepsPrefixAfterErrorFoundDuringEventAssembly)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = TraceWords(1000, 4, 15);
    words.push_back(0xf0000000U); // A pipe word after the end marker has no timestamp anchor.
    replay.channels[{0, aclptiBiuCoreKind::Aiv0}] = TraceWords(1100, 8, 15);
    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            7, replay, clocks,
            [&events](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().status, ACLPTI_ERROR_ASSEMBLE);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, 10U);
    for (uint16_t block : {4, 8}) {
        EXPECT_NE(
            std::find_if(
                events.begin(), events.end(),
                [block](const auto& event) { return event.blockId == block && !event.isDfx; }),
            events.end());
    }
}

TEST(NpuComputeBiuPipeline, KeepsUsableChannelsWhenOneCoreClockIsInvalid)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = TraceWords(1000, 4, 15);
    replay.channels[{0, aclptiBiuCoreKind::Aiv0}] = TraceWords(900, 8, 15);
    const npucompute::BiuClockConfig clocks{1e9, 1e9, 0, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            7, replay, clocks,
            [&events](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().key.coreKind, aclptiBiuCoreKind::Aiv0);
    EXPECT_EQ(stats.channelFailures.front().status, ACLPTI_ERROR_RESULT_UNRELIABLE);
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.front().blockId, 4U);
    EXPECT_LT(events.front().startUs, 0.1);
}

TEST(NpuComputeBiuPipeline, ReportsOutputFailureAfterPartialDecode)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = TraceWords(1000, 4, 15);
    words.push_back(0x70000000U);
    const npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    EXPECT_EQ(
        npucompute::ParsePipelineReplay(
            7, replay, clocks, [](const auto&) { return ACLPTI_ERROR_TRACE_WRITE; }, &stats),
        ACLPTI_ERROR_TRACE_WRITE);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
}

TEST(NpuComputeBiuPipeline, ResumesOnlyAtOrderedAbsoluteStampAndDropsOpenIntervals)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = {0xe0000064U,         0xe1000000U,         0xe2000000U,         0xe3000000U,          DfxWord(0, 0x401, 1),
             EventWord(15, 0, 1), EventWord(15, 1, 1), 0x70000000U,         0xe0000010U,          0xe2000000U,
             0xe1000000U,         0xe3000000U,         DfxWord(0, 7, 1),    0xe00000c8U,          0xe1000000U,
             0xe2000000U,         0xe3000000U,         EventWord(15, 1, 1), DfxWord(0, 0xc01, 1), EventWord(15, 0, 1),
             EventWord(15, 1, 1), EventWord(15, 0, 2)};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, 7U);
    EXPECT_EQ(stats.channelFailures.front().resumeWordOffset, 13U);
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0].name, "id:1");
    EXPECT_EQ(events[1].name, "id:1");
    EXPECT_EQ(events[2].name, "SCALAR");
    EXPECT_DOUBLE_EQ(events[2].startUs, 93.0);
    EXPECT_DOUBLE_EQ(events[2].durationUs, 2.0);
}

TEST(NpuComputeBiuPipeline, FindsFirstTimeBaseAfterDamagedPrefix)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = {0x70000000U, 0xe0000001U, 0xe1000000U,
                                                    0xe2000000U, 0xe3000000U, DfxWord(0, 7, 3)};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(events.size(), 1U);
    EXPECT_DOUBLE_EQ(events.front().startUs, 3.0);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().resumeWordOffset, 1U);
}

TEST(NpuComputeBiuPipeline, TransportBoundaryCannotCompleteStampOrOpenIntervals)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    const aclptiPipelineKey key{0, aclptiBiuCoreKind::Aic};
    replay.channels[key] = {0xe0000064U,         0xe1000000U,          0xe2000000U,          0xe3000000U,
                            EventWord(15, 0, 1), EventWord(15, 1, 1),  DfxWord(0, 0x401, 1), 0xe0000010U,
                            0xe1000000U,         0xe2000000U,          0xe3000000U,          DfxWord(0, 7, 1),
                            0xe00000c8U,         0xe1000000U,          0xe2000000U,          0xe3000000U,
                            EventWord(15, 1, 1), DfxWord(0, 0xc01, 1), EventWord(15, 0, 1),  EventWord(15, 1, 1),
                            EventWord(15, 0, 2)};
    replay.channelBreaks[key] = {8};
    std::vector<npucompute::BiuTraceEvent> events;
    npucompute::BiuParseStats stats;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&events](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0].name, "id:1");
    EXPECT_EQ(events[1].name, "id:1");
    EXPECT_EQ(events[2].name, "SCALAR");
    EXPECT_DOUBLE_EQ(events[2].startUs, 93.0);
    EXPECT_DOUBLE_EQ(events[2].durationUs, 2.0);
    EXPECT_FALSE(stats.channelFailures.empty());
}

TEST(NpuComputeBiuPipeline, UsesRecoveredStampForReplayOriginAfterUnanchoredData)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    // The stray E word belongs to the damaged prefix, not the 4-word stamp at offset 2.
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = {0xf0000000U, 0xe4000000U, 0xe0000064U,     0xe1000000U,
                                                    0xe2000000U, 0xe3000000U, DfxWord(0, 7, 1)};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&events](const auto& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events.front().name, "MarkStamp7");
    EXPECT_DOUBLE_EQ(events.front().startUs, 1.0);
    EXPECT_DOUBLE_EQ(events.front().durationUs, 1.0);
    ASSERT_EQ(stats.channelFailures.size(), 1U);
    EXPECT_EQ(stats.channelFailures.front().wordOffset, 0U);
    EXPECT_EQ(stats.channelFailures.front().resumeWordOffset, 2U);
}

TEST(NpuComputeBiuPipeline, DecodeFailures)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = {Stamp(1), Stamp(2)};
    npucompute::BiuClockConfig clocks{100000000.0, 1000000000.0, 1000000000.0, "unit-test"};
    npucompute::BiuParseStats stats;
    ASSERT_TRUE(
        npucompute::ParsePipelineReplay(
            1, replay, clocks, [](const auto&) { return ACLPTI_SUCCESS; }, &stats) == ACLPTI_ERROR_TRACE_INCOMPLETE);

    replay.channels[{0, aclptiBiuCoreKind::Aic}] = {0x70000000U};
    ASSERT_TRUE(
        npucompute::ParsePipelineReplay(
            1, replay, clocks, [](const auto&) { return ACLPTI_SUCCESS; }, &stats) == ACLPTI_ERROR_DECODE);
}

TEST(NpuComputeBiuPipeline, DfxEventsAndChip6Fixp)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto words = std::vector<uint32_t>{StampWord(0), StampWord(0), StampWord(0), StampWord(0)};
    // DFX trace start/end for region 7 on VECTOR.
    words.push_back(DfxWord(1, 0x407, 10));
    words.push_back(DfxWord(1, 0xc07, 15));
    // The profiler encodes FIXP DFX events with ctrl=10 (not Chip6 state bit 6).
    words.push_back(DfxWord(10, 0x40b, 10));
    words.push_back(DfxWord(10, 0xc0b, 15));
    words.push_back(0xefffffffU);
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = words;

    auto markerWords = std::vector<uint32_t>{StampWord(0), StampWord(0), StampWord(0), StampWord(0)};
    // A user DFX mark before the internal tail sequence must remain visible.
    markerWords.push_back(DfxWord(2, 13, 1));
    for (const uint16_t marker : {0xd88, 0xd99, 0xdaa, 0xdbb, 0xdcc, 0xddd, 0xdee, 0xdff}) {
        markerWords.push_back(DfxWord(0, marker, 1));
    }
    // Kernel-end probe repeats the last marker after its drain delay to validate the sequence.
    markerWords.push_back(DfxWord(0, 0xdff, 3500));
    markerWords.push_back(0xefffffffU);
    replay.channels[{1, aclptiBiuCoreKind::Aic}] = markerWords;

    npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    const auto status = npucompute::ParsePipelineReplay(
        4, replay, clocks,
        [&events](const npucompute::BiuTraceEvent& event) {
            events.push_back(event);
            return ACLPTI_SUCCESS;
        },
        &stats);
    ASSERT_TRUE(status == ACLPTI_SUCCESS);
    ASSERT_TRUE(stats.intervalCount == 0);
    ASSERT_TRUE(stats.dfxEventCount == 7);
    ASSERT_TRUE(events.size() == 7);
    std::vector<std::string> names;
    for (const auto& event : events) {
        names.push_back(event.name);
    }
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp1031") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp3079") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "Region7") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp1035") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp3083") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "Region11") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp13") != names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp3464") == names.end());
    ASSERT_TRUE(std::find(names.begin(), names.end(), "MarkStamp3479") == names.end());
    const auto mark =
        std::find_if(events.begin(), events.end(), [](const auto& event) { return event.name == "MarkStamp1031"; });
    ASSERT_TRUE(mark != events.end());
    ASSERT_TRUE(mark->pipe == npucompute::BiuPipe::Vector);
    ASSERT_TRUE(std::abs(mark->durationUs - 0.001) < 1e-12);
    const auto region =
        std::find_if(events.begin(), events.end(), [](const auto& event) { return event.name == "Region7"; });
    ASSERT_TRUE(region != events.end());
    ASSERT_TRUE(region->pipe == npucompute::BiuPipe::Vector);
    ASSERT_TRUE(std::abs(region->durationUs - 0.015) < 1e-12);
    const auto fixpDfxMark =
        std::find_if(events.begin(), events.end(), [](const auto& event) { return event.name == "MarkStamp1035"; });
    ASSERT_TRUE(fixpDfxMark != events.end());
    ASSERT_TRUE(fixpDfxMark->pipe == npucompute::BiuPipe::Fixp);
    const auto fixpDfxRegion =
        std::find_if(events.begin(), events.end(), [](const auto& event) { return event.name == "Region11"; });
    ASSERT_TRUE(fixpDfxRegion != events.end());
    ASSERT_TRUE(fixpDfxRegion->pipe == npucompute::BiuPipe::Fixp);
    ASSERT_TRUE(std::abs(fixpDfxRegion->durationUs - 0.015) < 1e-12);
}

TEST(NpuComputeBiuPipeline, IncompleteEndMarkSequenceKeepsDfxEvents)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto words = std::vector<uint32_t>{StampWord(0), StampWord(0), StampWord(0), StampWord(0)};
    words.push_back(DfxWord(0, 0xd88, 1));
    words.push_back(DfxWord(0, 0xd99, 1));
    // A normal user mark invalidates the candidate end-mark sequence.
    words.push_back(DfxWord(1, 27, 1));
    words.push_back(0xefffffffU);
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = words;

    npucompute::BiuClockConfig clocks{1e9, 1e9, 1e9, "unit-test"};
    npucompute::BiuParseStats stats;
    std::vector<npucompute::BiuTraceEvent> events;
    ASSERT_TRUE(
        npucompute::ParsePipelineReplay(
            5, replay, clocks,
            [&events](const npucompute::BiuTraceEvent& event) {
                events.push_back(event);
                return ACLPTI_SUCCESS;
            },
            &stats) == ACLPTI_SUCCESS);
    ASSERT_TRUE(stats.dfxEventCount == 3);
    ASSERT_TRUE(events.size() == 3);
    ASSERT_TRUE(std::find_if(events.begin(), events.end(), [](const auto& event) {
                    return event.name == "id:392";
                }) != events.end());
    ASSERT_TRUE(std::find_if(events.begin(), events.end(), [](const auto& event) {
                    return event.name == "id:409";
                }) != events.end());
    ASSERT_TRUE(std::find_if(events.begin(), events.end(), [](const auto& event) {
                    return event.name == "MarkStamp27";
                }) != events.end());
}

TEST(NpuComputeBiuPipeline, LabelsUnpairedBoundariesWithoutChangingPairsOrOrdinaryMarks)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    const std::string escapedName = "tile\"\\\n";
    replay.traceRegionNames = std::make_shared<const aclptiTraceRegionNames>(
        aclptiTraceRegionNames{{{aclptiBiuPipe::Vector, 7}, "MarkStamp865"}, {{aclptiBiuPipe::Mte2, 7}, escapedName}});
    // Both VECTOR starts have the same timestamp. Only the second is paired.
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = {
        Stamp(0),
        Stamp(0),
        Stamp(0),
        Stamp(0),
        DfxWord(1, 0x407, 1),
        DfxWord(4, 0x407, 0),
        DfxWord(1, 0x407, 0),
        DfxWord(1, 0x361, 1),
        DfxWord(1, 0xc07, 2),
        DfxWord(1, 0xc07, 1),
        DfxWord(4, 0xc07, 2),
        DfxWord(2, 0x407, 1),
        DfxWord(2, 0xc07, 3),
        DfxWord(4, 0x368, 1),
        DfxWord(4, 0x407, 1)};
    const auto path = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("biu-names-%%%%.json");
    npucompute::PipeTraceWriter writer;
    ASSERT_EQ(writer.Begin(path), ACLPTI_SUCCESS);
    npucompute::BiuParseStats stats;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"}, [&writer](const auto& event) { return writer.Append(event); }, &stats),
        ACLPTI_SUCCESS);
    ASSERT_EQ(writer.Commit(), ACLPTI_SUCCESS);
    boost::property_tree::ptree trace;
    boost::property_tree::read_json(path.string(), trace);
    boost::filesystem::remove(path);

    using Row = std::tuple<std::string, std::string, double, double, int, std::string>;
    std::multiset<Row> rows;
    std::multiset<std::pair<int, std::string>> boundaries;
    for (const auto& entry : trace.get_child("traceEvents")) {
        const auto& event = entry.second;
        if (const auto mark = event.get_optional<int>("args.markstamp")) {
            boundaries.emplace(*mark, event.get<std::string>("args.trace_type"));
            EXPECT_EQ(event.get<std::string>("args.trace_name"), event.get<std::string>("name"));
        }
        rows.emplace(
            event.get<std::string>("tid"), event.get<std::string>("name"), event.get<double>("ts"),
            event.get<double>("dur"), event.get<int>("args.trace_id", -1),
            event.get<std::string>("args.pipe_type", ""));
    }
    const std::multiset<Row> expected{
        {"VECTOR", "MarkStamp865", 1, 1, 7, "PIPE_V"}, {"VECTOR", "MarkStamp865", 2, 1, -1, ""},
        {"VECTOR", "MarkStamp865", 1, 3, 7, "PIPE_V"}, {"VECTOR", "MarkStamp865", 5, 1, 7, "PIPE_V"},
        {"MTE2", escapedName, 1, 6, 7, "PIPE_MTE2"},   {"CUBE", "MarkStamp1031", 8, 1, -1, ""},
        {"CUBE", "MarkStamp3079", 11, 1, -1, ""},      {"CUBE", "Region7", 8, 3, -1, ""},
        {"MTE2", "MarkStamp872", 12, 1, -1, ""},       {"MTE2", escapedName, 13, 1, 7, "PIPE_MTE2"}};
    EXPECT_EQ(rows, expected);
    const std::multiset<std::pair<int, std::string>> expectedBoundaries{
        {1031, "START"}, {1031, "START"}, {3079, "STOP"}};
    EXPECT_EQ(boundaries, expectedBoundaries);
    EXPECT_EQ(stats.dfxEventCount, expected.size());
}

TEST(NpuComputeBiuPipeline, PreservesUserStopWhoseIdAlsoStartsTheKernelEndProbe)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.traceRegionNames = std::make_shared<const aclptiTraceRegionNames>(
        aclptiTraceRegionNames{{{aclptiBiuPipe::Scalar, 0x188}, "tail ID"}});
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = {Stamp(0), Stamp(0), Stamp(0), Stamp(0), DfxWord(0, 0x588, 1), DfxWord(0, 0xd88, 2)};
    std::vector<std::string> names;
    npucompute::BiuParseStats stats;
    const auto parse = [&]() {
        names.clear();
        return npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&names](const auto& event) {
                names.push_back(event.name);
                return ACLPTI_SUCCESS;
            },
            &stats);
    };
    ASSERT_EQ(parse(), ACLPTI_SUCCESS);
    EXPECT_EQ(names, (std::vector<std::string>{"tail ID"}));

    // A real probe sequence must not consume the preceding unpaired user start.
    for (uint16_t marker : {0xd99, 0xdaa, 0xdbb, 0xdcc, 0xddd, 0xdee, 0xdff, 0xdff}) {
        words.push_back(DfxWord(0, marker, 1));
    }
    ASSERT_EQ(parse(), ACLPTI_SUCCESS);
    EXPECT_EQ(names, (std::vector<std::string>{"tail ID"}));
}

using BlockEvent = std::tuple<uint16_t, std::string, double, double>;

std::multiset<BlockEvent> ParseBlockEvents(const std::vector<uint32_t>& words)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.traceRegionNames = std::make_shared<const aclptiTraceRegionNames>(aclptiTraceRegionNames{
        {{aclptiBiuPipe::Vector, 7}, "vector tile"}, {{aclptiBiuPipe::Scalar, 0x188}, "tail ID"}});
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = words;
    std::multiset<BlockEvent> rows;
    npucompute::BiuParseStats stats;
    EXPECT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&rows](const auto& event) {
                rows.emplace(event.blockId, event.name, event.startUs, event.durationUs);
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    return rows;
}

TEST(NpuComputeBiuPipeline, ShiftsAllBusyPipesButKeepsDfxTimestamps)
{
    // At 1 MHz the raw Busy interval is [20, 30], and the named region is [9, 19].
    const auto rows = ParseBlockEvents(
        {Stamp(0, 1), Stamp(0), Stamp(0), Stamp(0), EventWord(15, 0, 0), DfxWord(1, 0x407, 9), DfxWord(0, 7, 5),
         DfxWord(1, 0xc07, 5), EventWord(15, 0x7f, 1), EventWord(15, 0, 10)});
    std::multiset<BlockEvent> expected{{1, "vector tile", 9, 10}, {1, "MarkStamp7", 14, 1}};
    for (const auto* pipe : {"SCALAR", "VECTOR", "CUBE", "MTE1", "MTE2", "MTE3", "FIXP"}) {
        expected.emplace(1, pipe, 9, 10);
    }
    EXPECT_EQ(rows, expected);
}

TEST(NpuComputeBiuPipeline, PairsRegionsAcrossAnchorsOnlyOnTheSameBlock)
{
    // Blocks 1 and 257 differ in the high byte of the anchor. They interleave with and without END.
    const auto rows = ParseBlockEvents(
        {Stamp(0, 1),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0x407, 1),
         Stamp(2, 1),
         Stamp(0, 1),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0xc07, 1),
         DfxWord(1, 0x407, 1),
         0xefffffffU,
         0xddddddddU,
         Stamp(5, 1),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0xc07, 1),
         DfxWord(2, 0x408, 1),
         Stamp(8, 1),
         Stamp(0, 1),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0xc07, 1),
         DfxWord(2, 0xc08, 1),
         Stamp(11, 1),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(2, 0xc08, 1)});
    const std::multiset<BlockEvent> expected{
        {1, "vector tile", 1, 5}, {257, "vector tile", 3, 1},  {257, "vector tile", 4, 5}, {1, "MarkStamp1032", 7, 1},
        {257, "id:8", 10, 1},     {1, "MarkStamp3080", 12, 1}, {1, "Region8", 7, 5}};
    EXPECT_EQ(rows, expected);
}

TEST(NpuComputeBiuPipeline, PartialProbesFromDifferentBlocksStayVisible)
{
    const auto rows = ParseBlockEvents(
        {Stamp(0, 1), Stamp(0), Stamp(0), Stamp(0), DfxWord(0, 0xd88, 1), DfxWord(0, 0xd99, 1), DfxWord(0, 0xdaa, 1),
         DfxWord(0, 0xdbb, 1), 0xefffffffU, Stamp(5, 2), Stamp(0), Stamp(0), Stamp(0), DfxWord(0, 0xdcc, 1),
         DfxWord(0, 0xddd, 1), DfxWord(0, 0xdee, 1), DfxWord(0, 0xdff, 1)});
    EXPECT_EQ(rows.size(), 8U);
    EXPECT_EQ(rows.count({1, "tail ID", 1, 1}), 1U);
    EXPECT_EQ(rows.count({2, "id:511", 9, 1}), 1U);
}

TEST(NpuComputeBiuPipeline, CompleteProbeTrimsOnlyItsOwnBlock)
{
    const auto rows = ParseBlockEvents(
        {Stamp(0, 1),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0x361, 1),
         DfxWord(0, 0xd88, 1),
         DfxWord(0, 0xd99, 1),
         DfxWord(0, 0xdaa, 1),
         Stamp(5, 2),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0x407, 1),
         Stamp(7, 1),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(0, 0xdbb, 1),
         DfxWord(0, 0xdcc, 1),
         DfxWord(0, 0xddd, 1),
         DfxWord(0, 0xdee, 1),
         DfxWord(0, 0xdff, 1),
         DfxWord(0, 0xdff, 1),
         EventWord(15, 0, 1),
         EventWord(15, 1, 1),
         EventWord(15, 0, 1),
         Stamp(20, 2),
         Stamp(0),
         Stamp(0),
         Stamp(0),
         DfxWord(1, 0xc07, 1),
         EventWord(15, 0, 1),
         EventWord(15, 1, 1),
         EventWord(15, 0, 2)});
    const std::multiset<BlockEvent> expected{
        {1, "MarkStamp865", 1, 1}, {2, "vector tile", 6, 15}, {2, "SCALAR", 12, 2}};
    EXPECT_EQ(rows, expected);
}

TEST(NpuComputeBiuPipeline, EachCompleteBlockProbeLeavesItsUserStartUnpaired)
{
    std::vector<uint32_t> words;
    for (uint8_t blockId : {1, 2}) {
        words.insert(words.end(), {Stamp(0, blockId), Stamp(0), Stamp(0), Stamp(0), DfxWord(0, 0x588, 1)});
        for (uint16_t marker : {0xd88, 0xd99, 0xdaa, 0xdbb, 0xdcc, 0xddd, 0xdee, 0xdff, 0xdff}) {
            words.push_back(DfxWord(0, marker, 1));
        }
        words.push_back(0xefffffffU);
    }
    const std::multiset<BlockEvent> expected{{1, "tail ID", 1, 1}, {2, "tail ID", 1, 1}};
    EXPECT_EQ(ParseBlockEvents(words), expected);
}

TEST(NpuComputeBiuPipeline, EmitsChromeReservedColorsForPipeAndRegionEvents)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    auto& words = replay.channels[{0, aclptiBiuCoreKind::Aic}];
    words = {Stamp(0), Stamp(0), Stamp(0), Stamp(0), EventWord(15, 0, 1), EventWord(15, 0x7f, 1), EventWord(15, 0, 1)};
    for (uint16_t id = 0; id < 12; ++id) {
        words.push_back(DfxWord(1, 0x400U | id, 1));
        words.push_back(DfxWord(1, 0xc00U | id, 1));
    }
    // Chrome trace-viewer's reserved color scheme shared across versions.
    const std::set<std::string> chromeColors{
        "thread_state_uninterruptible",
        "thread_state_iowait",
        "thread_state_running",
        "thread_state_runnable",
        "thread_state_sleeping",
        "thread_state_unknown",
        "background_memory_dump",
        "light_memory_dump",
        "detailed_memory_dump",
        "good",
        "bad",
        "terrible",
        "rail_response",
        "rail_animation",
        "rail_idle",
        "rail_load",
        "startup",
        "heap_dump_object_type",
        "cq_build_attempt_passed"};
    npucompute::BiuParseStats stats;
    ASSERT_EQ(
        npucompute::ParsePipelineReplay(
            1, replay, {1e6, 1e6, 1e6, "test"},
            [&chromeColors](const auto& event) {
                EXPECT_TRUE(event.color.empty() || chromeColors.count(event.color) != 0) << event.color;
                return ACLPTI_SUCCESS;
            },
            &stats),
        ACLPTI_SUCCESS);
    EXPECT_EQ(stats.intervalCount, 7U);
}

TEST(NpuComputeBiuPipeline, OnlyRequiresUsedCoreClock)
{
    npucompute::BiuPipelineReplay replay;
    replay.deviceId = 0;
    replay.format = aclptiBiuFormat::Chip6;
    replay.channels[{0, aclptiBiuCoreKind::Aic}] = TraceWords(1000, 4, 15);

    npucompute::BiuClockConfig clocks{100000000.0, 1000000000.0, 0.0, "unit-test"};
    npucompute::BiuParseStats stats;
    ASSERT_TRUE(
        npucompute::ParsePipelineReplay(
            1, replay, clocks, [](const auto&) { return ACLPTI_SUCCESS; }, &stats) == ACLPTI_SUCCESS);

    replay.channels.clear();
    replay.channels[{0, aclptiBiuCoreKind::Aiv0}] = TraceWords(1000, 4, 15);
    ASSERT_TRUE(
        npucompute::ParsePipelineReplay(
            1, replay, clocks, [](const auto&) { return ACLPTI_SUCCESS; }, &stats) == ACLPTI_ERROR_RESULT_UNRELIABLE);
}

TEST(NpuComputeBiuPipeline, PipeTraceWriter)
{
    const boost::filesystem::path directory =
        boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("npu-compute-biu-%%%%-%%%%");
    ASSERT_TRUE(boost::filesystem::create_directory(directory));

    npucompute::PipeTraceWriter writer;
    std::string error;
    const aclptiResult beginStatus = writer.Begin(directory / "PipeTrace.json", &error);
    if (beginStatus != ACLPTI_SUCCESS) {
        std::fprintf(stderr, "PipeTraceWriter::Begin failed: %d %s\n", beginStatus, error.c_str());
    }
    ASSERT_TRUE(beginStatus == ACLPTI_SUCCESS);
    npucompute::BiuTraceEvent event{
        {7, 0, 3, aclptiBiuCoreKind::Aiv1}, npucompute::BiuPipe::Vector, 5, "VECTOR", "rail_idle", 1.25, 0.5, false};
    ASSERT_TRUE(writer.Append(event) == ACLPTI_SUCCESS);
    ASSERT_TRUE(writer.Commit() == ACLPTI_SUCCESS);

    std::ifstream input((directory / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    ASSERT_TRUE(json.find("\"displayTimeUnit\":\"ns\"") != std::string::npos);
    ASSERT_TRUE(json.find("\"name\":\"VECTOR\"") != std::string::npos);
    ASSERT_TRUE(json.find("\"pid\":\"group3.veccore1\"") != std::string::npos);
    ASSERT_TRUE(json.find("\"tid\":\"VECTOR\"") != std::string::npos);
    ASSERT_TRUE(json.find("\"ph\":\"X\"") != std::string::npos);

    npucompute::PipeTraceWriter regionWriter;
    ASSERT_TRUE(regionWriter.Begin(directory / "region.json", &error) == ACLPTI_SUCCESS);
    npucompute::BiuTraceEvent regionEvent{
        {7, 0, 3, aclptiBiuCoreKind::Aiv1}, npucompute::BiuPipe::Vector, 5, "Region10", "good", 1.25, 0.5, true};
    ASSERT_TRUE(regionWriter.Append(regionEvent) == ACLPTI_SUCCESS);
    ASSERT_TRUE(regionWriter.Commit() == ACLPTI_SUCCESS);
    std::ifstream regionInput((directory / "region.json").string());
    const std::string regionJson((std::istreambuf_iterator<char>(regionInput)), std::istreambuf_iterator<char>());
    ASSERT_TRUE(regionJson.find("\"cname\":\"good\"") != std::string::npos);
    ASSERT_TRUE(regionJson.find("\"cname\":\"orange\"") == std::string::npos);

    npucompute::PipeTraceWriter emptyWriter;
    ASSERT_TRUE(emptyWriter.Begin(directory / "empty.json", &error) == ACLPTI_SUCCESS);
    ASSERT_TRUE(emptyWriter.Commit() == ACLPTI_SUCCESS);
    boost::system::error_code ignored;
    boost::filesystem::remove_all(directory, ignored);
}

TEST(NpuComputeBiuPipeline, TraceWriterPreservesWrapperEscapingPrecisionAndEmptyArray)
{
    const auto directory = boost::filesystem::temp_directory_path() / "communication-profiling" /
                           boost::filesystem::unique_path("trace-reuse-ut-%%%%-%%%%");
    ASSERT_TRUE(boost::filesystem::create_directories(directory));
    npucompute::PipeTraceWriter writer;
    ASSERT_EQ(writer.Begin(directory / "PipeTrace.json"), ACLPTI_SUCCESS);
    npucompute::BiuTraceEvent event{{7, 0, 3, aclptiBiuCoreKind::Aiv1},
                                    npucompute::BiuPipe::Vector,
                                    5,
                                    "Region\"\\\n\t",
                                    "good",
                                    1.0 / 3.0,
                                    0.1,
                                    true};
    ASSERT_EQ(writer.Append(event), ACLPTI_SUCCESS);
    ASSERT_EQ(writer.Append(event), ACLPTI_SUCCESS);
    ASSERT_EQ(writer.EventCount(), 2);
    ASSERT_EQ(writer.Commit(), ACLPTI_SUCCESS);
    std::ifstream input((directory / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const std::string eventJson =
        R"({"cname":"good","dur":0.10000000000000001,"name":"Region\"\\\n\t","ph":"X","pid":"group3.veccore1","tid":"VECTOR","ts":0.33333333333333331})";
    const std::string header = R"({"displayTimeUnit":"ns","profilingType":"op","schemaVersion":1,"traceEvents":[)";
    EXPECT_EQ(json, header + eventJson + "," + eventJson + "]}\n");
    npucompute::PipeTraceWriter empty;
    ASSERT_EQ(empty.Begin(directory / "empty.json"), ACLPTI_SUCCESS);
    ASSERT_EQ(empty.Commit(), ACLPTI_SUCCESS);
    std::ifstream emptyInput((directory / "empty.json").string());
    const std::string emptyJson((std::istreambuf_iterator<char>(emptyInput)), std::istreambuf_iterator<char>());
    EXPECT_EQ(emptyJson, header + "]}\n");
    {
        npucompute::PipeTraceWriter abandoned;
        ASSERT_EQ(abandoned.Begin(directory / "abandoned.json"), ACLPTI_SUCCESS);
        ASSERT_EQ(abandoned.Append(event), ACLPTI_SUCCESS);
    }
    EXPECT_FALSE(boost::filesystem::exists(directory / "abandoned.json"));
    EXPECT_EQ(
        std::distance(boost::filesystem::directory_iterator(directory), boost::filesystem::directory_iterator()), 2);
}

TEST(NpuComputeBiuPipeline, ManifestUsesSharedEscapingAndAtomicReplacement)
{
    const auto directory = boost::filesystem::temp_directory_path() / "communication-profiling" /
                           boost::filesystem::unique_path("manifest-reuse-ut-%%%%-%%%%");
    ASSERT_TRUE(boost::filesystem::create_directories(directory));
    ASSERT_EQ(npucompute::WritePipeTraceManifest(directory, "collecting", ACLPTI_SUCCESS, {}), ACLPTI_SUCCESS);
    const std::string diagnostic = "failure\n\t\b\f" + std::string(1, '\1') + "\"\\";
    ASSERT_EQ(
        npucompute::WritePipeTraceManifest(directory, "failed", ACLPTI_ERROR_TRACE_WRITE, {}, diagnostic),
        ACLPTI_SUCCESS);
    boost::property_tree::ptree manifest;
    boost::property_tree::read_json((directory / "manifest.json").string(), manifest);
    EXPECT_EQ(manifest.get<std::string>("state"), "failed");
    EXPECT_EQ(manifest.get<std::string>("error"), diagnostic);
    EXPECT_EQ(
        std::distance(boost::filesystem::directory_iterator(directory), boost::filesystem::directory_iterator()), 1);
}

} // namespace

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "artifact_sink.h"
#include "common/hardware_profile.h"
#include "report_test_sink.h"
#include "report/report_writer.h"
#include <boost/json.hpp>
#include <gtest/gtest.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <sstream>
#include <unistd.h>
#include <vector>

namespace {
using npucompute::ArtifactSink;
using npucompute::KernelKind;
using npucompute::KernelMetadata;
using npucompute::ReportConfig;
using npucompute::WriteSummaryJsonl;
class MetricsSink final : public ArtifactSink {
public:
    void Begin(const std::string& name) override
    {
        names.push_back(name);
        content.clear();
    }
    void Write(std::string_view bytes) override { content.append(bytes); }
    void Commit(uint64_t count) override { rows = count; }
    void Abort() noexcept override {}
    std::string content;
    std::vector<std::string> names;
    uint64_t rows = 0;
};
struct SummaryOutput {
    std::vector<boost::json::object> records;
    std::string text;
    uint64_t rows;
};
SummaryOutput Render(
    const aclptiProfilingDataResult& result, const KernelMetadata& metadata,
    const std::vector<std::string>& sections = {}, const ReportConfig& config = {})
{
    MetricsSink sink;
    EXPECT_EQ(WriteSummaryJsonl(result, sections, config, metadata, sink), ACLPTI_SUCCESS);
    SummaryOutput out{{}, sink.content, sink.rows};
    std::istringstream stream(sink.content);
    std::string line;
    while (std::getline(stream, line)) {
        out.records.push_back(boost::json::parse(line).as_object());
    }
    return out;
}
KernelMetadata Metadata(KernelKind kind, uint64_t blocks, uint64_t mixed = 0)
{
    KernelMetadata metadata;
    metadata.kind = kind;
    metadata.blockDim = blocks;
    metadata.mixBlockDim = mixed;
    metadata.hardware.collected = true;
    metadata.hardware.socName = "950X";
    metadata.hardware.currentAicFrequencyMhz = 1000;
    metadata.hardware.currentAivFrequencyMhz = 1000;
    metadata.hardware.cubeCoreCount = 24;
    metadata.hardware.vectorCoreCount = 48;
    return metadata;
}
void Duration(aclptiProfilingDataResult& result, double us = 10)
{
    result.taskLogs[1] = {
        {0, 0, 1, 0, 100, 0, 0, ACLPTI_CORE_TYPE_AIC, 0, 0},
        {0, 1, 1, 0, 100 + static_cast<uint64_t>(us * 1000), 0, 0, ACLPTI_CORE_TYPE_AIC, 0, 0}};
}
void Row(
    aclptiProfilingDataResult& result, uint16_t block, uint16_t sub, aclptiCoreType side, double cycles,
    uint8_t physical = 0)
{
    aclptiPmuDataRow row{};
    row.coreType = side;
    row.totalCycles = cycles;
    result.pmuLogs.emplace(aclptiBlockKey{block, sub, side, physical}, row);
}
void Near(const boost::json::object& object, const char* name, double expected)
{
    const auto& value = object.at(name);
    ASSERT_TRUE(value.is_number()) << name << ": " << value;
    EXPECT_NEAR(value.to_number<double>(), expected, 0.000001) << name;
}
void Na(const boost::json::object& object, const char* name)
{
    ASSERT_TRUE(object.at(name).is_string()) << name << ": " << object.at(name);
    EXPECT_EQ(object.at(name).as_string(), "NA");
}
TEST(SummaryMetrics, MissingRooflineDataDoesNotSuppressOtherSections)
{
    aclptiProfilingDataResult result;
    MetricsSink sink;
    bool degraded = false;
    ASSERT_EQ(
        WriteSummaryJsonl(result, {"Memory", "Roofline"}, {}, Metadata(KernelKind::Vector, 1), sink, {}, &degraded),
        ACLPTI_SUCCESS);
    EXPECT_NE(sink.content.find("\"category\":\"Memory\""), std::string::npos);
    EXPECT_NE(sink.content.find("\"category\":\"Roofline\""), std::string::npos);
    EXPECT_TRUE(degraded);
    const auto roofline = Render(result, Metadata(KernelKind::Vector, 1), {"Roofline"}).records.front();
    EXPECT_EQ(roofline.size(), 1);
    EXPECT_EQ(sink.rows, 4);
}

TEST(SummaryMetrics, SelectedOverheadWithoutCaptureWritesOneDegradedRowAndNoCsv)
{
    aclptiProfilingDataResult result;
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 1000);
    MetricsSink sink;
    bool degraded = false;
    ASSERT_EQ(
        npucompute::WritePmuReport(result, {"OverheadStat", "OverheadStat"}, {}, {}, sink, {}, &degraded),
        ACLPTI_SUCCESS);
    EXPECT_TRUE(degraded);
    EXPECT_EQ(sink.names, std::vector<std::string>{"summary.jsonl"});
    const auto& summary = sink.content;
    const std::string overhead = "{\"category\":\"OpOverhead\",\"Task Start(ns)\":\"NA\",\"Block Start(ns)\":\"NA\","
                                 "\"Kernel Start(ns)\":\"NA\",\"MTE2/VF_SIMT Start(ns)\":\"NA\"}\n";
    EXPECT_EQ(summary.find(overhead), 0U);
    EXPECT_EQ(summary.find("OpOverhead", overhead.size()), std::string::npos);
    EXPECT_NE(summary.find("\"category\":\"PerformanceHints\""), std::string::npos);
    EXPECT_NE(summary.find("\"category\":\"OpInfoSummary\""), std::string::npos);
}

TEST(SummaryMetrics, OverheadUsesRelativeNanosecondsAndRespectsPerReportSelection)
{
    constexpr uint64_t taskStart = 9223372036854775809ULL;
    constexpr uint64_t replayId = 3;
    constexpr int32_t deviceId = 0;
    constexpr uint16_t taskId = 4;
    constexpr uint16_t streamId = 5;
    aclptiProfilingDataResult result;
    auto& replay = result.replayData[replayId];
    replay.deviceId = deviceId;
    replay.kind = aclptiReplayKind::AiCoreOverhead;
    constexpr auto sqe = static_cast<uint8_t>(aclptiDavidSqeType::Aic);
    replay.taskLogs = {
        {replayId, 0, taskId, streamId, taskStart, 0, 0, ACLPTI_CORE_TYPE_AIC, 0, sqe},
        {replayId, 1, taskId, streamId, taskStart + 50, 0, 0, ACLPTI_CORE_TYPE_AIC, 0, sqe},
    };
    replay.pmuRecords = {
        {0x29, taskId, streamId, ACLPTI_CORE_TYPE_AIC, 0, 0, 0, taskStart + 10, taskStart + 40},
    };
    result.overheadData.emplace();
    result.overheadData->replayId = replayId;
    result.overheadData->deviceId = deviceId;
    result.overheadData->records = {{0, 2, taskStart + 20, taskStart + 30}};
    ReportConfig config;
    config.syscntFrequencyHz = 400'000'000.0;
    const auto summary = Render(result, {}, {"OverheadStat"}, config);
    ASSERT_EQ(summary.records.size(), 3U);
    const auto& overhead = summary.records.front();
    EXPECT_EQ(overhead.size(), 5U);
    EXPECT_EQ(overhead.at("category").as_string(), "OpOverhead");
    EXPECT_EQ(overhead.at("Task Start(ns)").as_int64(), 0);
    EXPECT_EQ(overhead.at("Block Start(ns)").as_int64(), 25);
    EXPECT_EQ(overhead.at("Kernel Start(ns)").as_int64(), 50);
    EXPECT_EQ(overhead.at("MTE2/VF_SIMT Start(ns)").as_int64(), 75);
    const auto unavailable = Render(result, {}, {"OverheadStat"}).records.front();
    EXPECT_EQ(unavailable.at("Task Start(ns)").as_int64(), 0);
    EXPECT_EQ(unavailable.at("Block Start(ns)").as_string(), "NA");
    EXPECT_EQ(unavailable.at("Kernel Start(ns)").as_string(), "NA");
    EXPECT_EQ(unavailable.at("MTE2/VF_SIMT Start(ns)").as_string(), "NA");
    replay.taskLogs.erase(replay.taskLogs.begin());
    const auto missingStart = Render(result, {}, {"OverheadStat"}, config).records.front();
    EXPECT_EQ(missingStart.at("Task Start(ns)").as_string(), "NA");
    EXPECT_EQ(missingStart.at("Block Start(ns)").as_string(), "NA");
    EXPECT_EQ(Render(result, {}, {"Memory"}).text.find("OpOverhead"), std::string::npos);
}

TEST(SummaryMetrics, RooflineUsesItsOwnReplayTaskDurationAndWholeKernelBytes)
{
    aclptiProfilingDataResult result;
    result.rooflineData.emplace();
    result.rooflineData->status = ACLPTI_SUCCESS;
    result.rooflineData->gmBytes = 4096;
    result.rooflineData->work = {
        {aclptiRooflineChannel::Simd, 16, 768},
        {aclptiRooflineChannel::Simt, 16, 256},
        {aclptiRooflineChannel::Cube, 8, 65536},
        {aclptiRooflineChannel::Cube, 16, 32768}};
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 50000);
    Row(result, 1, 0, ACLPTI_CORE_TYPE_AIV, 60000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 80000);
    result.pmuLogs.at({0, 0, ACLPTI_CORE_TYPE_AIV, 0}).values[0x501] = 100;
    result.pmuLogs.at({1, 0, ACLPTI_CORE_TYPE_AIV, 0}).values[0x501] = 200;
    result.pmuLogs.at({0, 0, ACLPTI_CORE_TYPE_AIC, 0}).values[810] = 400;
    Duration(result, 10);
    result.rooflineReplayId = 7;
    auto& logs = result.taskLogs[2];
    logs = {{7, 0, 2, 0, 100, 0, 0, ACLPTI_CORE_TYPE_AIC, 0, 0}, {7, 1, 2, 0, 2600, 0, 0, ACLPTI_CORE_TYPE_AIC, 0, 0}};
    const auto output = Render(result, Metadata(KernelKind::Mix, 2, 2), {"Roofline"});
    const auto& roofline = output.records.front();
    EXPECT_EQ(roofline.at("category").as_string(), "Roofline");
    EXPECT_EQ(roofline.size(), 5);
    const auto& aiv = roofline.at("aiv_simd_b16").as_object();
    const auto& aic = roofline.at("aic_b8").as_object();
    Near(aiv, "p_peak", 48.0 * 128 * 2 * 1000 * 1e6);
    Near(aic, "p_peak", 24.0 * 16384 * 1000 * 1e6);
    Near(aiv, "b_peak", 1600);
    Near(aiv, "w", 768);
    Near(aic, "w", 65536);
    Near(roofline.at("aiv_simt_b16").as_object(), "w", 256);
    Near(roofline.at("aic_b16").as_object(), "w", 32768);
    for (const auto* point : {&aiv, &aic}) {
        EXPECT_EQ(point->size(), 5);
        for (const char* field : {"p_peak", "b_peak", "w", "t", "q"}) {
            EXPECT_TRUE(point->contains(field));
        }
        Near(*point, "q", 4096);
    }
    for (const char* name : {"aiv_simd_b16", "aiv_simt_b16", "aic_b8", "aic_b16"}) {
        EXPECT_DOUBLE_EQ(roofline.at(name).as_object().at("t").to_number<double>(), 2.5 / 1e6);
    }
    Near(output.records.back(), "Task Duration(us)", 10);
    EXPECT_FALSE(roofline.contains("aiv"));
    EXPECT_FALSE(roofline.contains("aic"));
}

TEST(SummaryMetrics, RooflineFrequencyFallbackAndMissingInputsRemainVisible)
{
    aclptiProfilingDataResult result;
    result.rooflineData.emplace();
    result.rooflineData->status = ACLPTI_SUCCESS;
    result.rooflineData->gmBytes = 0;
    result.rooflineData->work = {{aclptiRooflineChannel::Simd, 32, 128}};
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 9000);
    auto& row = result.pmuLogs.begin()->second;
    row.values[0x501] = 165;
    Duration(result, 0.25);
    result.rooflineReplayId = 0;
    auto metadata = Metadata(KernelKind::Vector, 1);
    metadata.hardware.currentAivFrequencyMhz.reset();
    auto roofline = Render(result, metadata, {"Roofline"}).records.front();
    auto point = roofline.at("aiv_simd_b32").as_object();
    Na(point, "p_peak");
    ReportConfig config;
    config.aivFrequencyMhz = 1650;
    point = Render(result, metadata, {"Roofline"}, config).records.front().at("aiv_simd_b32").as_object();
    Near(point, "p_peak", 48.0 * 64 * 2 * 1650 * 1e6);
    EXPECT_DOUBLE_EQ(point.at("t").to_number<double>(), 0.25 / 1e6);
    metadata.hardware.ratedAivFrequencyMhz = 1500;
    point = Render(result, metadata, {"Roofline"}).records.front().at("aiv_simd_b32").as_object();
    Near(point, "p_peak", 48.0 * 64 * 2 * 1500 * 1e6);
    EXPECT_DOUBLE_EQ(point.at("t").to_number<double>(), 0.25 / 1e6);
    row.overflow = true;
    metadata.hardware.vectorCoreCount.reset();
    result.rooflineReplayId.reset();
    roofline = Render(result, metadata, {"Roofline"}).records.front();
    EXPECT_EQ(roofline.size(), 2);
    point = roofline.at("aiv_simd_b32").as_object();
    Na(point, "p_peak");
    Na(point, "t");
    result.rooflineReplayId = 9;
    point = Render(result, metadata, {"Roofline"}).records.front().at("aiv_simd_b32").as_object();
    Na(point, "t");
}

TEST(SummaryMetrics, MixUsesEveryLogicalObjectAndTaskDuration)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 6000);
    Row(result, 0, 1, ACLPTI_CORE_TYPE_AIV, 4000);
    const auto info = Render(result, Metadata(KernelKind::Mix, 1, 2)).records.back();
    Near(info, "aicore_parallel_utilization", 0.6);
    Near(info, "aicore_parallel_balance", 0.75);
}
TEST(SummaryMetrics, VectorBalanceAndUtilizationAreRatios)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 2000);
    Row(result, 1, 0, ACLPTI_CORE_TYPE_AIV, 4000);
    const auto info = Render(result, Metadata(KernelKind::Vector, 2)).records.back();
    Near(info, "aicore_parallel_utilization", 0.3);
    Near(info, "aicore_parallel_balance", 0.75);
    result.taskLogs.clear();
    const auto noDuration = Render(result, Metadata(KernelKind::Vector, 2)).records.back();
    Na(noDuration, "aicore_parallel_utilization");
    Near(noDuration, "aicore_parallel_balance", 0.75);
}
TEST(SummaryMetrics, MixedFourObjectBalanceUsesMeanOverMaximum)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    Row(result, 1, 0, ACLPTI_CORE_TYPE_AIC, 4000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 6000);
    Row(result, 1, 0, ACLPTI_CORE_TYPE_AIV, 2000);
    Near(Render(result, Metadata(KernelKind::Mix, 2, 2)).records.back(), "aicore_parallel_balance", 0.625);
}
TEST(SummaryMetrics, CompletenessCannotComeFromObservedOrHardwareCounts)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 4000);
    auto metadata = Metadata(KernelKind::Vector, 2);
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
    metadata.blockDim.reset();
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
    metadata.blockDim = 1;
    metadata.kind.reset();
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
}
TEST(SummaryMetrics, MixRejectsMissingSidesAndInvalidSubblocks)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 6000);
    auto metadata = Metadata(KernelKind::Mix, 1, 2);
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
    Row(result, 0, 2, ACLPTI_CORE_TYPE_AIV, 4000);
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
    result.pmuLogs.clear();
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 6000);
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
}
TEST(SummaryMetrics, RejectsUnsupportedMixedVectorRatio)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 6000);
    Row(result, 0, 1, ACLPTI_CORE_TYPE_AIV, 4000);
    Row(result, 0, 2, ACLPTI_CORE_TYPE_AIV, 2000);
    Na(Render(result, Metadata(KernelKind::Mix, 1, 3)).records.back(), "aicore_parallel_balance");
}
TEST(SummaryMetrics, PhysicalReplaysDoNotAddObjectsAndConflictsInvalidate)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 2000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 2000, 7);
    Row(result, 1, 0, ACLPTI_CORE_TYPE_AIV, 4000);
    auto metadata = Metadata(KernelKind::Vector, 2);
    Near(Render(result, metadata).records.back(), "aicore_parallel_utilization", 0.3);
    result.pmuLogs.at({0, 0, ACLPTI_CORE_TYPE_AIV, 7}).totalCycles = 3000;
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
}
TEST(SummaryMetrics, LegacyFrequencyRequiresExplicitSideOrRatedMetadata)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    KernelMetadata metadata;
    metadata.kind = KernelKind::Cube;
    metadata.blockDim = 1;
    const auto unavailable = Render(result, metadata, {"ArithmeticUtilization"}).records.back();
    Na(unavailable, "Current Freq");
    Na(unavailable, "aicore_parallel_utilization");
    Na(unavailable, "aicore_parallel_balance");
    ReportConfig config;
    config.frequencyMhz = 1700;
    Na(Render(result, metadata, {}, config).records.back(), "Current Freq");
    config.aicFrequencyMhz = 1000;
    const auto explicitSide = Render(result, metadata, {}, config).records.back();
    Near(explicitSide, "Current Freq", 1000);
    Near(explicitSide, "aicore_parallel_utilization", 0.8);
    metadata.ratedAicFrequencyMhz = 2000;
    const auto rated = Render(result, metadata).records.back();
    Near(rated, "Current Freq", 2000);
    Near(rated, "aicore_parallel_utilization", 0.4);
}
TEST(SummaryMetrics, ZeroAndInvalidFrequenciesKeepAvailabilityDistinct)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 0);
    auto metadata = Metadata(KernelKind::Cube, 1);
    auto info = Render(result, metadata).records.back();
    Near(info, "aicore_parallel_utilization", 0);
    Na(info, "aicore_parallel_balance");
    for (double frequency :
         {0.0, -1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        metadata.hardware.currentAicFrequencyMhz = frequency;
        Na(Render(result, metadata).records.back(), "aicore_parallel_utilization");
    }
    metadata.hardware.ratedAicFrequencyMhz = 1000;
    Near(Render(result, metadata).records.back(), "aicore_parallel_utilization", 0);
}
TEST(SummaryMetrics, FlopsUseTaskCountersWithoutLaunchDimensionAndIgnoreBlockRows)
{
    aclptiProfilingDataResult result;
    Duration(result);
    aclptiPmuDataRow aic{};
    aic.coreType = ACLPTI_CORE_TYPE_AIC;
    aic.totalCycles = 2000;
    aic.values = {{808, 1000}, {810, 1800}};
    result.taskPmuData.aic = aclptiTaskPmuCoreData{aic.totalCycles, false, aic.values};
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 99999);
    result.pmuLogs.begin()->second.values[808] = 99999;
    auto metadata = Metadata(KernelKind::Cube, 100);
    auto info = Render(result, metadata).records.back();
    Near(info, "aic_flops", 0.8192);
    Na(info, "aiv_flops");
    metadata.blockDim = 1;
    Near(Render(result, metadata).records.back(), "aic_flops", 0.8192);
    result.taskPmuData.aic->values.clear();
    Na(Render(result, metadata).records.back(), "aic_flops");
    result.taskPmuData = {};
    Na(Render(result, metadata).records.back(), "aic_flops");
}
TEST(SummaryMetrics, FlopsKeepZeroAndRejectInvalidSamples)
{
    aclptiProfilingDataResult result;
    Duration(result);
    aclptiPmuDataRow row{};
    row.coreType = ACLPTI_CORE_TYPE_AIV;
    row.totalCycles = 1000;
    row.values = {{1281, 0}};
    result.taskPmuData.aiv = aclptiTaskPmuCoreData{row.totalCycles, row.overflow, row.values};
    auto metadata = Metadata(KernelKind::Vector, 1);
    Near(Render(result, metadata).records.back(), "aiv_flops", 0);
    Na(Render(result, metadata).records.back(), "aic_flops");
    for (double invalid : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        result.taskPmuData.aiv->values[1281] = invalid;
        Na(Render(result, metadata).records.back(), "aiv_flops");
    }
}
TEST(SummaryMetrics, EstimatesAndRatiosUseRawTaskValuesWithoutFrequency)
{
    aclptiProfilingDataResult result;
    Duration(result);
    aclptiPmuDataRow row{};
    row.coreType = ACLPTI_CORE_TYPE_AIC;
    row.totalCycles = 3000000;
    row.values = {{808, 1000000}, {810, 2000000}};
    result.taskPmuData.aic = aclptiTaskPmuCoreData{row.totalCycles, row.overflow, row.values};
    auto metadata = Metadata(KernelKind::Cube, 1);
    metadata.hardware.currentAicFrequencyMhz.reset();
    metadata.hardware.currentAivFrequencyMhz.reset();
    const auto output = Render(result, metadata, {"ArithmeticUtilization"});
    Near(output.records.back(), "aic_flops", 819.2);
    Na(output.records[0], "aic_time(us)");
    Near(output.records[0], "aic_cube_fp_ratio", 0.333333);
    EXPECT_TRUE(output.records[0].at("aic_total_cycles").is_int64());
    result.taskLogs.clear();
    Na(Render(result, metadata).records.back(), "aic_flops");
}
TEST(SummaryMetrics, TheoreticalFlopsUseDeviceCountsAndEffectiveFrequency)
{
    auto metadata = Metadata(KernelKind::Vector, 1);
    metadata.hardware.currentAicFrequencyMhz = 2475;
    metadata.hardware.currentAivFrequencyMhz = 2475;
    auto output = Render({}, metadata);
    Near(output.records.back(), "aic_flops_theoretical", 486.60);
    Near(output.records.back(), "aiv_flops_theoretical", 30.41);
    EXPECT_NE(output.text.find("\"aic_flops_theoretical\":486.60"), std::string::npos);
    metadata.hardware.cubeCoreCount.reset();
    Na(Render({}, metadata).records.back(), "aic_flops_theoretical");
}
TEST(SummaryMetrics, SortsDeduplicatesSelectionsAndPreservesJsonTypes)
{
    const std::vector<std::string> sections = {
        "ResourceConflictRatio", "PipeUtilization", "MemoryUB", "MemoryL0", "Memory", "L2Cache",
        "ArithmeticUtilization", "Memory"};
    const auto output = Render({}, Metadata(KernelKind::Cube, 3), sections);
    const std::vector<std::string> sorted = {
        "ArithmeticUtilization", "L2Cache",          "Memory",       "MemoryL0", "MemoryUB", "PipeUtilization",
        "ResourceConflictRatio", "PerformanceHints", "OpInfoSummary"};
    ASSERT_EQ(output.records.size(), sorted.size());
    EXPECT_EQ(output.rows, sorted.size());
    for (size_t i = 0; i < sorted.size(); ++i) {
        EXPECT_EQ(output.records[i].at("category").as_string(), sorted[i]);
    }
    const auto& info = output.records.back();
    EXPECT_EQ(info.size(), 20U);
    EXPECT_TRUE(info.at("Block Dim").is_int64() || info.at("Block Dim").is_uint64());
    Na(info, "Op Name");
    Na(Render({}, {}).records.back(), "Op Type");
    const auto subset = Render({}, {}, {"MemoryUB", "ArithmeticUtilization", "MemoryUB"});
    ASSERT_EQ(subset.records.size(), 4U);
    EXPECT_EQ(subset.records[0].at("category").as_string(), "ArithmeticUtilization");
    EXPECT_EQ(subset.records[1].at("category").as_string(), "MemoryUB");
    EXPECT_EQ(subset.rows, 4U);
    const auto empty = Render({}, {});
    EXPECT_EQ(empty.records.size(), 2U);
    EXPECT_EQ(empty.rows, 2U);
}
TEST(SummaryMetrics, PerformanceHintsUsesTaskValuesAndPrecedesOpInfo)
{
    aclptiProfilingDataResult result;
    aclptiPmuDataRow row{};
    row.coreType = ACLPTI_CORE_TYPE_AIV;
    row.totalCycles = 1000;
    row.values = {{0x501, 800}, {0x1, 100}, {0x202, 200}, {0x203, 100}};
    result.taskPmuData.aiv = aclptiTaskPmuCoreData{row.totalCycles, row.overflow, row.values};
    row.values[0x501] = 100;
    result.pmuLogs.emplace(aclptiBlockKey{0, 0, ACLPTI_CORE_TYPE_AIV, 0}, row);
    const auto output = Render(result, Metadata(KernelKind::Vector, 1), {"PipeUtilization"});
    ASSERT_EQ(output.records.size(), 3U);
    EXPECT_EQ(output.rows, 3U);
    EXPECT_EQ(output.records[1].at("category").as_string(), "PerformanceHints");
    const auto& hints = output.records[1].at("hints").as_array();
    ASSERT_EQ(hints.size(), 1U);
    EXPECT_NE(hints[0].as_string().find("[PH01][AIV]"), boost::json::string::npos);
    EXPECT_NE(hints[0].as_string().find("80%"), boost::json::string::npos);
    EXPECT_EQ(output.records.back().at("category").as_string(), "OpInfoSummary");
}
TEST(SummaryMetrics, MixTaskUsesBothSidesAndSumsMainMemoryTraffic)
{
    aclptiProfilingDataResult result;
    result.taskPmuData.aic = aclptiTaskPmuCoreData{1000, false, {{0x422, 8}, {0x423, 4}}};
    result.taskPmuData.aiv = aclptiTaskPmuCoreData{2000, false, {{0x422, 16}, {0x423, 8}}};
    const auto metadata = Metadata(KernelKind::Mix, 1, 2);
    const auto memory = Render(result, metadata, {"Memory"}).records.front();
    Near(memory, "read_main_memory_datas(KB)", 3);
    Near(memory, "write_main_memory_datas(KB)", 1.5);
    Near(memory, "GM_to_L1_datas(KB)", 1);
    EXPECT_FALSE(memory.contains("block_id"));
    EXPECT_FALSE(memory.contains("sub_block_id"));

    result.taskPmuData.aiv->values.erase(0x422);
    const auto missing = Render(result, metadata, {"Memory"}).records.front();
    Na(missing, "read_main_memory_datas(KB)");
    Near(missing, "GM_to_L1_datas(KB)", 1);
    result.taskPmuData.aiv.reset();
    result.taskPmuData.aic->values[0x422] = 0;
    Near(Render(result, metadata, {"Memory"}).records.front(), "read_main_memory_datas(KB)", 0);
}

TEST(SummaryMetrics, TransferHintDividesTaskDataByInstructionCount)
{
    aclptiProfilingDataResult result;
    result.taskPmuData.aiv = aclptiTaskPmuCoreData{1000, false, {{0x422, 8192}, {0x57f, 0}, {0x580, 0}, {0x200, 80}}};
    const auto output = Render(result, Metadata(KernelKind::Vector, 2), {"Memory"});
    const auto& hints = output.records[1].at("hints").as_array();
    ASSERT_EQ(hints.size(), 1U);
    EXPECT_NE(hints[0].as_string().find("[PH04][AIV]"), boost::json::string::npos);
    EXPECT_NE(hints[0].as_string().find("12.8 KB/指令"), boost::json::string::npos);
}
TEST(SummaryMetrics, HintThresholdUsesRawValuesBeforeSummaryRounding)
{
    aclptiProfilingDataResult result;
    aclptiPmuDataRow row{};
    row.coreType = ACLPTI_CORE_TYPE_AIV;
    row.totalCycles = 1000;
    row.values = {{0x501, 500.0001}, {0x1, 100}, {0x202, 200}, {0x203, 100}};
    result.taskPmuData.aiv = aclptiTaskPmuCoreData{row.totalCycles, row.overflow, row.values};
    const auto output = Render(result, Metadata(KernelKind::Vector, 1), {"PipeUtilization"});
    Near(output.records[0], "aiv_vec_ratio", .5);
    const auto& hints = output.records[1].at("hints").as_array();
    ASSERT_EQ(hints.size(), 1U);
    EXPECT_NE(hints[0].as_string().find("[PH01][AIV]"), boost::json::string::npos);
    EXPECT_EQ(hints[0].as_string().find("为 50%，"), boost::json::string::npos);
}
TEST(SummaryMetrics, SupportsActual950ProductNames)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    auto metadata = Metadata(KernelKind::Cube, 1);
    for (const auto* product : {"Ascend950PR_9599", "Ascend950DT_9599"}) {
        metadata.hardware.socName = product;
        auto info = Render(result, metadata).records.back();
        Near(info, "aicore_parallel_utilization", 0.8);
        Near(info, "aic_flops_theoretical", 196.61);
    }
    metadata.hardware.socName = "Ascend910B1";
    Na(Render(result, metadata).records.back(), "aic_flops_theoretical");
}
TEST(SummaryMetrics, A6PeaksFollowSocFrequency)
{
    const auto* low = npucompute::FindProduct("Ascend960DT_961BY");
    const auto* defaultProfile = npucompute::FindProduct("Ascend960DT_968B7");
    const auto* high = npucompute::FindProduct("Ascend960DT_969Aw");
    const auto* maximum = npucompute::FindProduct("Ascend960DT_969A5");
    ASSERT_NE(low, nullptr);
    ASSERT_NE(defaultProfile, nullptr);
    ASSERT_NE(high, nullptr);
    ASSERT_NE(maximum, nullptr);
    EXPECT_NEAR(low->channels.gmToL1, 333.7860, 0.0001);
    EXPECT_NEAR(defaultProfile->channels.gmToL1, 429.1534, 0.0001);
    EXPECT_NEAR(high->channels.gmToL1, 452.9953, 0.0001);
    EXPECT_NEAR(maximum->channels.gmToL1, 476.8372, 0.0001);
    EXPECT_EQ(npucompute::FindSocFrequencyMhz("", npucompute::DAV_9201_ARCH), 1800U);
    EXPECT_EQ(npucompute::FindSocFrequencyMhz("Ascend960DT_969Aw", 0), 1900U);
    EXPECT_EQ(npucompute::FindSocFrequencyMhz("Ascend950PR_9599", npucompute::DAV_3510_ARCH), 1800U);
    EXPECT_EQ(npucompute::FindSocFrequencyMhz("Ascend950PR_9500", npucompute::DAV_3510_ARCH), 1650U);
}

TEST(SummaryMetrics, Ascend960DtUsesA6Peaks)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 8000);
    auto metadata = Metadata(KernelKind::Vector, 1);
    metadata.hardware.socName = "Ascend960DT";
    const auto info = Render(result, metadata, {"Memory"}).records.back();
    Near(info, "aicore_parallel_utilization", 0.8);
    Near(info, "aiv_flops_theoretical", 12.29);
    Near(info, "aicore_gm_bw_theoretical(GB/s)", 1600.0);
}

TEST(SummaryMetrics, FixedMetricsAreIndependentOfSelectedSections)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    auto metadata = Metadata(KernelKind::Cube, 1);
    const auto noSections = Render(result, metadata).records.back();
    const auto selected = Render(result, metadata, {"Memory"}).records.back();
    Near(noSections, "aicore_parallel_utilization", 0.8);
    EXPECT_EQ(noSections.at("aicore_parallel_utilization"), selected.at("aicore_parallel_utilization"));
    EXPECT_EQ(noSections.at("aic_flops_theoretical"), selected.at("aic_flops_theoretical"));
}
TEST(SummaryMetrics, AivTaskCountersRemainIndependentOfMixRatioAndBlockInputs)
{
    aclptiProfilingDataResult result;
    Duration(result);
    aclptiPmuDataRow row{};
    row.coreType = ACLPTI_CORE_TYPE_AIV;
    row.totalCycles = 3000;
    row.values = {{1281, 1950}};
    result.taskPmuData.aiv = aclptiTaskPmuCoreData{row.totalCycles, false, row.values};
    auto metadata = Metadata(KernelKind::Mix, 1, 1);
    const auto first = Render(result, metadata, {"ArithmeticUtilization"});
    Near(first.records.front(), "aiv_total_cycles", 3000);
    Near(first.records.front(), "aiv_vec_ratio", 0.65);
    Near(first.records.back(), "aiv_flops", 0.049920);
    metadata.mixBlockDim = 2;
    metadata.hardware.currentAicFrequencyMhz = 2000;
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 99999);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 11111);
    Near(Render(result, metadata).records.back(), "aiv_flops", 0.049920);
    result.taskPmuData = {};
    Na(Render(result, metadata).records.back(), "aiv_flops");
}
TEST(SummaryMetrics, UsesSideFrequenciesAndRejectsInvalidBlockTimesOrIdentities)
{
    aclptiProfilingDataResult result;
    Duration(result);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 4000);
    auto metadata = Metadata(KernelKind::Mix, 1, 1);
    metadata.hardware.currentAicFrequencyMhz = 2000;
    auto info = Render(result, metadata).records.back();
    Near(info, "aicore_parallel_utilization", 0.4);
    Near(info, "aicore_parallel_balance", 1);
    Na(info, "Current Freq");
    for (double invalid : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        result.pmuLogs.at({0, 0, ACLPTI_CORE_TYPE_AIV, 0}).totalCycles = invalid;
        Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
    }
    result.pmuLogs.clear();
    Row(result, 1, 0, ACLPTI_CORE_TYPE_AIC, 8000);
    Row(result, 0, 0, ACLPTI_CORE_TYPE_AIV, 4000);
    Na(Render(result, metadata).records.back(), "aicore_parallel_balance");
}
TEST(SummaryMetrics, LocalAndSinkPayloadsMatchAndFailedSinkAborts)
{
    char directory[] = "/tmp/npu-summary-payload-XXXXXX";
    ASSERT_NE(::mkdtemp(directory), nullptr);
    npucompute::test::ReportFileConfig config;
    config.outputDirectory = directory;
    const auto metadata = Metadata(KernelKind::Vector, 2);
    const auto expected = Render({}, metadata, {"Memory", "ArithmeticUtilization"}, config);
    ASSERT_EQ(WriteSummaryJsonl({}, {"Memory", "ArithmeticUtilization"}, config, metadata), ACLPTI_SUCCESS);
    std::ifstream file(std::string(directory) + "/summary.jsonl");
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(file), {}), expected.text);
    EXPECT_EQ(expected.text.back(), '\n');
    std::filesystem::remove_all(directory);
    class FailedSink final : public ArtifactSink {
    public:
        void Begin(const std::string&) override {}
        void Write(std::string_view) override { throw std::runtime_error("write failure"); }
        void Commit(uint64_t) override { committed = true; }
        void Abort() noexcept override { aborted = true; }
        bool committed = false;
        bool aborted = false;
    } sink;
    EXPECT_EQ(WriteSummaryJsonl({}, {}, config, metadata, sink), ACLPTI_ERROR_INTERNAL);
    EXPECT_TRUE(sink.aborted);
    EXPECT_FALSE(sink.committed);
}
} // namespace

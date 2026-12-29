/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "common/hardware_profile.h"
#include "pmu/pmu_metric_builder.h"

#include "acl_pti/data/data_types.h"
#include "acl_pti/data/pmu_events.h"
#include "npu_compute_log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace npucompute {
namespace {

namespace pmu = aclpti::data::pmu;

using Metric = std::optional<double>;

constexpr double BYTES_PER_GB = 1024.0 * 1024.0 * 1024.0;

constexpr int METRIC_DECIMAL_PLACES = 6;
// SIMT VF IPC normalizes the summed EXU/DVG/DCU instruction issue counts by four.
constexpr double SIMT_VF_IPC_INSTRUCTION_SCALE = 0.25;
constexpr double MICROSECONDS_PER_SECOND = 1000000.0;
// Byte scale used by the GM and L0C transfer counters below.
constexpr double MEMORY_EVENT_UNIT_BYTES = 128.0;
constexpr double L1_READ_BYTES_PER_EVENT = 256.0;
constexpr double UB_TRANSFER_BYTES_PER_EVENT = 256.0;

constexpr double BYTES_PER_KB = 1024.0;
constexpr double A5_TASK_SCHEDULER_FREQUENCY_KHZ = 1000000.0;
// Block-level rows start with block_id and sub_block_id; task-level rows omit both.
constexpr std::size_t BLOCK_IDENTITY_COLUMN_COUNT = 2;

struct TypeMetrics {
    bool present = false;
    double totalCycles = 0.0;
    bool overflow = false;
    std::map<uint32_t, double> values;
    std::int64_t architecture = 0;

    double Cycles() const { return totalCycles; }

    Metric Value(uint32_t eventId) const
    {
        // Rows are keyed by the physical ID sent to Msprof. Translate logical keys only here.
        const auto value = values.find(pmu::ResolvePmuEventId(architecture, eventId));
        if (value == values.end()) {
            return std::nullopt;
        }
        return value->second;
    }
};

struct RowMetrics {
    std::optional<aclptiBlockKey> key;
    TypeMetrics aic;
    TypeMetrics aiv;
};

using CsvCell = PmuMetricField;
using CsvRow = PmuMetricRow;
using CsvFields = std::map<std::string, CsvCell>;

const char* MissingReasonName(MissingReason reason)
{
    switch (reason) {
        case MissingReason::None:
            return "None";
        case MissingReason::Unknown:
            return "Unknown";
        case MissingReason::CoreTypeNotApplicable:
            return "CoreTypeNotApplicable";
        case MissingReason::EventMissing:
            return "EventMissing";
        case MissingReason::InvalidDenominator:
            return "InvalidDenominator";
        case MissingReason::InvalidFrequencyOrDuration:
            return "InvalidFrequencyOrDuration";
        case MissingReason::DbiUnavailable:
            return "DbiUnavailable";
        case MissingReason::UnsupportedSocBandwidth:
            return "UnsupportedSocBandwidth";
        case MissingReason::RowSizeMismatch:
            return "RowSizeMismatch";
    }
    return "Unknown";
}

std::string Number(double value)
{
    if (!std::isfinite(value)) {
        return "NA";
    }
    std::ostringstream output;
    output << std::fixed << std::setprecision(METRIC_DECIMAL_PLACES) << value;
    return output.str();
}

std::string Integer(uint16_t value) { return std::to_string(value); }

std::string Counter(double value)
{
    if (!std::isfinite(value) || value < 0.0) {
        return "NA";
    }
    std::ostringstream output;
    output << std::fixed << std::setprecision(0) << value;
    return output.str();
}

CsvCell ValueCell(std::string value) { return CsvCell{std::move(value), MissingReason::None, std::nullopt, false}; }

CsvCell MissingCell(MissingReason reason)
{
    return CsvCell{"NA", reason == MissingReason::None ? MissingReason::Unknown : reason, std::nullopt, false};
}

CsvCell MetricCell(const Metric& value, MissingReason missingReason)
{
    return value.has_value() && std::isfinite(*value) ? CsvCell{Number(*value), MissingReason::None, value, false} :
                                                        MissingCell(missingReason);
}

CsvCell MetricCell(double value) { return CsvCell{Number(value), MissingReason::None, value, false}; }

CsvCell MissingMetricCell(MissingReason reason) { return CsvCell{"NA", reason, std::nullopt, false}; }

CsvCell CounterCell(const Metric& value, MissingReason missingReason)
{
    return value.has_value() && std::isfinite(*value) && *value >= 0.0 ?
               CsvCell{Counter(*value), MissingReason::None, value, true} :
               MissingCell(missingReason);
}

bool HasEvent(const TypeMetrics& metrics, uint32_t eventId) { return metrics.Value(eventId).has_value(); }

bool HasEvents(const TypeMetrics& metrics, std::initializer_list<uint32_t> events)
{
    for (const uint32_t event : events) {
        if (!HasEvent(metrics, event)) {
            return false;
        }
    }
    return true;
}

MissingReason ValidDenominatorReason(std::initializer_list<double> paras)
{
    for (const double& para : paras) {
        if (para <= 0.0 || !std::isfinite(para)) {
            return MissingReason::InvalidDenominator;
        }
    }
    return MissingReason::Unknown;
}

MissingReason EventReason(const TypeMetrics& metrics, std::initializer_list<uint32_t> events)
{
    if (!metrics.present) {
        return MissingReason::CoreTypeNotApplicable;
    }
    return HasEvents(metrics, events) ? MissingReason::Unknown : MissingReason::EventMissing;
}

MissingReason TimeReason(const TypeMetrics& metrics, double frequencyMhz)
{
    if (!metrics.present) {
        return MissingReason::CoreTypeNotApplicable;
    }
    return frequencyMhz <= 0.0 || !std::isfinite(frequencyMhz) ? MissingReason::InvalidFrequencyOrDuration :
                                                                 MissingReason::Unknown;
}

MissingReason RatioReason(const TypeMetrics& metrics, std::initializer_list<uint32_t> events)
{
    const MissingReason eventReason = EventReason(metrics, events);
    if (eventReason != MissingReason::Unknown) {
        return eventReason;
    }
    return std::fpclassify(metrics.Cycles()) == FP_ZERO ? MissingReason::InvalidDenominator : MissingReason::Unknown;
}

MissingReason EventBandwidthReason(
    const TypeMetrics& metrics, std::initializer_list<uint32_t> events, double frequencyMhz,
    Metric operationDurationUs = std::nullopt)
{
    const MissingReason eventReason = EventReason(metrics, events);
    if (eventReason != MissingReason::Unknown) {
        return eventReason;
    }
    if (operationDurationUs.has_value()) {
        return MissingReason::Unknown;
    }
    const MissingReason timeReason = TimeReason(metrics, frequencyMhz);
    if (timeReason == MissingReason::Unknown && std::fpclassify(metrics.Cycles()) == FP_ZERO) {
        return MissingReason::InvalidFrequencyOrDuration;
    }
    return timeReason;
}

MissingReason UsageRateReason(MissingReason bandwidthReason, double maxBandwidth)
{
    if (maxBandwidth <= 0.0) {
        return MissingReason::UnsupportedSocBandwidth;
    }
    return bandwidthReason == MissingReason::None ? MissingReason::Unknown : bandwidthReason;
}

std::string CoreSubBlockLabel(const aclptiBlockKey& key)
{
    std::ostringstream output;
    output << (key.coreType == ACLPTI_CORE_TYPE_AIC ? "cube" : "vector") << key.subBlockId;
    return output.str();
}

void AddCore(TypeMetrics& metrics, const aclptiPmuDataRow::CoreData& core)
{
    metrics.present = true;
    metrics.totalCycles = core.totalCycles;
    metrics.overflow = metrics.overflow || core.overflow;
    for (const auto& [eventId, value] : core.values) {
        metrics.values.emplace(eventId, value);
    }
}

RowMetrics MakeRowMetrics(aclptiBlockKey key, const aclptiPmuDataRow& row, const ReportConfig& config)
{
    RowMetrics metrics;
    metrics.key = key;
    if (!row.coreData.empty()) {
        metrics.aic.architecture = config.architecture;
        metrics.aiv.architecture = config.architecture;
        for (const auto& core : row.coreData) {
            if (core.coreType == key.coreType) {
                AddCore(key.coreType == ACLPTI_CORE_TYPE_AIC ? metrics.aic : metrics.aiv, core);
            }
        }
        return metrics;
    }

    (row.coreType == ACLPTI_CORE_TYPE_AIC ? metrics.aic : metrics.aiv) =
        TypeMetrics{true, row.totalCycles, row.overflow, row.values, config.architecture};
    return metrics;
}

std::optional<double> Ratio(double numerator, double denominator)
{
    if (std::fpclassify(denominator) == FP_ZERO) {
        return std::nullopt;
    }
    return numerator / denominator;
}

std::optional<double> Time(const TypeMetrics& metrics, double frequencyMhz)
{
    if (!metrics.present || frequencyMhz <= 0.0) {
        return std::nullopt;
    }
    return metrics.Cycles() / frequencyMhz;
}

struct TaskLogCounterPair {
    bool invalid = false;
    std::optional<uint64_t> start;
    std::optional<uint64_t> end;
};

// {taskId, rtStreamId, sqeType}. On Ascend 950 the first two key fields are the high/low halves of taskSn.
using TaskLogKey = std::tuple<uint16_t, uint16_t, uint8_t>;
using TaskLogPairsByReplay = std::map<uint64_t, std::map<TaskLogKey, TaskLogCounterPair>>;

TaskLogPairsByReplay PairTaskLogCounters(const aclptiProfilingDataResult& result, std::optional<uint64_t> replayId)
{
    TaskLogPairsByReplay pairs;
    for (const auto& taskLogs : result.taskLogs) {
        for (const aclptiTaskLogRow& log : taskLogs.second) {
            if (replayId && log.replayId != *replayId) {
                continue;
            }
            const bool isStart = log.funcType == aclpti::data::kTaskStartFunctionType;
            if ((!isStart && log.funcType != aclpti::data::kTaskEndFunctionType) ||
                log.sqeType == static_cast<uint8_t>(aclptiDavidSqeType::Placeholder)) {
                continue;
            }
            auto& pair = pairs[log.replayId][{log.taskId, log.rtStreamId, log.sqeType}];
            auto& counter = isStart ? pair.start : pair.end;
            if (counter.has_value()) {
                pair.invalid = true;
            } else {
                counter = log.systemCounter;
            }
        }
    }
    return pairs;
}

Metric TaskLogDurationUs(const aclptiProfilingDataResult& result, std::optional<uint64_t> selectedReplay = std::nullopt)
{
    auto pairs = PairTaskLogCounters(result, selectedReplay);
    // The extra Roofline replay must not change other sections' duration statistics.
    if (!selectedReplay && result.rooflineReplayId && pairs.size() > 1) {
        pairs.erase(*result.rooflineReplayId);
    }
    std::vector<double> durations;
    constexpr double kMicrosecondsPerMillisecond = 1000.0;
    for (const auto& [replayId, tasks] : pairs) {
        std::optional<double> replayDuration;
        std::size_t validTasks = 0;
        for (const auto& [key, pair] : tasks) {
            static_cast<void>(key);
            if (pair.invalid || !pair.start.has_value() || !pair.end.has_value() || *pair.end <= *pair.start) {
                continue;
            }
            const double durationUs = static_cast<double>(*pair.end - *pair.start) * kMicrosecondsPerMillisecond /
                                      A5_TASK_SCHEDULER_FREQUENCY_KHZ;
            if (std::isfinite(durationUs) && durationUs > 0.0) {
                ++validTasks;
                replayDuration = durationUs;
            }
        }
        if (validTasks > 1U) {
            ASCTOOL_WARNING(
                "[npu-compute] Task Duration unavailable: replay=%llu has %zu valid non-placeholder tasks",
                static_cast<unsigned long long>(replayId), validTasks);
            return std::nullopt;
        }
        if (replayDuration.has_value()) {
            durations.push_back(*replayDuration);
        }
    }
    if (durations.empty()) {
        return std::nullopt;
    }
    std::sort(durations.begin(), durations.end());
    constexpr std::size_t kMedianDivisor = 2;
    const std::size_t middle = durations.size() / kMedianDivisor;
    return durations.size() % kMedianDivisor == 0U ? (durations[middle - 1] + durations[middle]) / kMedianDivisor :
                                                     durations[middle];
}

std::optional<double> ValueRatio(const TypeMetrics& metrics, uint32_t eventId)
{
    const auto value = metrics.Value(eventId);
    if (!metrics.present || !value.has_value()) {
        return std::nullopt;
    }
    return Ratio(*value, metrics.Cycles());
}

std::optional<double> IcacheMissRate(const TypeMetrics& metrics)
{
    const auto numerator = metrics.Value(pmu::ICACHE_MISS_EVENT);
    const auto denominator = metrics.Value(pmu::ICACHE_ACCESS_EVENT);
    if (!metrics.present || !numerator.has_value() || !denominator.has_value()) {
        return std::nullopt;
    }
    return Ratio(*numerator, *denominator);
}

std::optional<double> EventTime(const TypeMetrics& metrics, uint32_t eventId, double frequencyMhz)
{
    const auto value = metrics.Value(eventId);
    if (!metrics.present || !value.has_value() || frequencyMhz <= 0.0) {
        return std::nullopt;
    }
    return *value / frequencyMhz;
}

std::optional<double> Bandwidth(double bytes, double durationUs)
{
    if (durationUs <= 0.0) {
        return std::nullopt;
    }
    return bytes * MICROSECONDS_PER_SECOND / BYTES_PER_GB / durationUs;
}

std::optional<double> EventBandwidth(
    const TypeMetrics& metrics, uint32_t eventId, double bytesPerEvent, double frequencyMhz,
    Metric operationDurationUs = std::nullopt)
{
    const auto value = metrics.Value(eventId);
    const auto duration = operationDurationUs.has_value() ? operationDurationUs : Time(metrics, frequencyMhz);
    if (!value.has_value() || !duration.has_value()) {
        return std::nullopt;
    }
    return Bandwidth(*value * bytesPerEvent, *duration);
}

std::optional<double> ActiveBandwidth(double bytes, double activeCycles, double frequencyMhz)
{
    if (frequencyMhz <= 0.0 || activeCycles <= 0.0) {
        return std::nullopt;
    }
    return Bandwidth(bytes, activeCycles / frequencyMhz);
}

Metric SumEvents(const TypeMetrics& metrics, std::initializer_list<uint32_t> events)
{
    double sum = 0.0;
    for (const uint32_t event : events) {
        const auto value = metrics.Value(event);
        if (!value.has_value()) {
            return std::nullopt;
        }
        sum += *value;
    }
    return sum;
}

Metric NonNegativeDifference(const TypeMetrics& metrics, uint32_t minuend, std::initializer_list<uint32_t> subtrahends)
{
    const auto first = metrics.Value(minuend);
    if (!first.has_value()) {
        return std::nullopt;
    }
    double result = *first;
    for (const uint32_t event : subtrahends) {
        const auto value = metrics.Value(event);
        if (!value.has_value()) {
            return std::nullopt;
        }
        result -= *value;
    }
    return std::max(0.0, result);
}

Metric Scale(const Metric& value, double factor) { return value.has_value() ? Metric(*value * factor) : std::nullopt; }

Metric ActiveBandwidthMetric(const Metric& bytes, const Metric& activeCycles, double frequencyMhz)
{
    if (!bytes.has_value() || !activeCycles.has_value()) {
        return std::nullopt;
    }
    return ActiveBandwidth(*bytes, *activeCycles, frequencyMhz);
}

std::optional<double> UsageRate(const std::optional<double>& bandwidth, double maxBandwidth)
{
    if (!bandwidth.has_value() || maxBandwidth <= 0.0) {
        return std::nullopt;
    }
    return std::min(*bandwidth, maxBandwidth) / maxBandwidth;
}

double AicFrequencyMhz(const ReportConfig& config)
{
    return config.aicFrequencyMhz > 0.0 ? config.aicFrequencyMhz : config.frequencyMhz;
}

double AivFrequencyMhz(const ReportConfig& config)
{
    return config.aivFrequencyMhz > 0.0 ? config.aivFrequencyMhz : config.frequencyMhz;
}

double MaxBandwidth(std::string_view soc, std::string_view kind)
{
    const auto* product = FindProduct(soc);
    if (!product) {
        return 0.0; // UsageRate treats a missing denominator as unavailable.
    }
    const auto& limits = product->channels;
    if (kind == "GM_TO_L1") {
        return limits.gmToL1;
    }
    if (kind == "L0C_TO_L1") {
        return limits.l0cToL1;
    }
    if (kind == "L0C_TO_GM") {
        return limits.l0cToGm;
    }
    if (kind == "GM_TO_UB") {
        return limits.gmToUb;
    }
    if (kind == "UB_TO_GM") {
        return limits.ubToGm;
    }
    return 0.0;
}

void SetMetric(CsvFields& fields, std::string name, const Metric& metric, MissingReason missingReason)
{
    fields.emplace(std::move(name), MetricCell(metric, missingReason));
}

void SetEvent(CsvFields& fields, std::string name, const TypeMetrics& metrics, uint32_t eventId)
{
    fields.emplace(std::move(name), CounterCell(metrics.Value(eventId), EventReason(metrics, {eventId})));
}

CsvFields CommonFields(const RowMetrics& row, const ReportConfig& config)
{
    CsvFields fields;
    if (row.key) {
        fields.emplace("block_id", ValueCell(Integer(row.key->blockId)));
        fields.emplace("sub_block_id", ValueCell(CoreSubBlockLabel(*row.key)));
    }
    const double aicFrequencyMhz = AicFrequencyMhz(config);
    const double aivFrequencyMhz = AivFrequencyMhz(config);
    SetMetric(fields, "aic_time(us)", Time(row.aic, aicFrequencyMhz), TimeReason(row.aic, aicFrequencyMhz));
    fields.emplace(
        "aic_total_cycles", row.aic.present ? CounterCell(row.aic.Cycles(), MissingReason::Unknown) :
                                              MissingCell(MissingReason::CoreTypeNotApplicable));
    SetMetric(fields, "aiv_time(us)", Time(row.aiv, aivFrequencyMhz), TimeReason(row.aiv, aivFrequencyMhz));
    fields.emplace(
        "aiv_total_cycles", row.aiv.present ? CounterCell(row.aiv.Cycles(), MissingReason::Unknown) :
                                              MissingCell(MissingReason::CoreTypeNotApplicable));
    return fields;
}

CsvRow BuildRow(const std::vector<std::string>& header, const CsvFields& fields)
{
    CsvRow row;
    row.reserve(header.size());
    for (const auto& name : header) {
        const auto value = fields.find(name);
        row.push_back(value == fields.end() ? MissingCell(MissingReason::CoreTypeNotApplicable) : value->second);
    }
    return row;
}

std::vector<std::string> L2Header()
{
    const std::vector<std::string> suffixes = {
        "read_close_hit",  "read_close_miss", "read_close_victim", "read_far_hit",     "read_far_miss",
        "read_far_victim", "read_hit_rate",   "write_close_hit",   "write_close_miss", "write_close_victim",
        "write_far_hit",   "write_far_miss",  "write_far_victim",  "write_hit_rate"};
    std::vector<std::string> header = {"block_id", "sub_block_id"};
    for (const char* prefix : {"aic_", "aiv_"}) {
        header.emplace_back(std::string(prefix) + "time(us)");
        header.emplace_back(std::string(prefix) + "total_cycles");
        for (const auto& suffix : suffixes) {
            header.emplace_back(std::string(prefix) + suffix);
        }
    }
    return header;
}

CsvRow L2Row(const RowMetrics& row, const ReportConfig& config)
{
    CsvFields fields = CommonFields(row, config);
    for (const auto& [prefix, metrics] :
         {std::pair<const char*, const TypeMetrics*>{"aic_", &row.aic}, {"aiv_", &row.aiv}}) {
        if (!metrics->present) {
            continue;
        }
        const std::vector<std::string> names = {"read_close_hit", "read_close_miss", "read_close_victim",
                                                "read_far_hit",   "read_far_miss",   "read_far_victim"};
        std::size_t index = 0;
        for (const uint32_t event : {0x424U, 0x425U, 0x426U, 0x427U, 0x428U, 0x429U}) {
            SetEvent(fields, std::string(prefix) + names[index++], *metrics, event);
        }
        const auto readHit = SumEvents(*metrics, {0x424U, 0x427U});
        const auto readTotal = SumEvents(*metrics, {0x424U, 0x425U, 0x426U, 0x427U, 0x428U, 0x429U});
        SetMetric(
            fields, std::string(prefix) + "read_hit_rate",
            !readHit.has_value() || !readTotal.has_value() ? std::nullopt :
            std::fpclassify(*readTotal) == FP_ZERO         ? Metric(0.0) :
                                                             Metric(*readHit / *readTotal),
            EventReason(*metrics, {0x424U, 0x425U, 0x426U, 0x427U, 0x428U, 0x429U}));
        const std::vector<std::string> writeNames = {"write_close_hit", "write_close_miss", "write_close_victim",
                                                     "write_far_hit",   "write_far_miss",   "write_far_victim"};
        index = 0;
        for (const uint32_t event : {0x42aU, 0x42bU, 0x42cU, 0x42dU, 0x42eU, 0x42fU}) {
            SetEvent(fields, std::string(prefix) + writeNames[index++], *metrics, event);
        }
        const auto writeHit = SumEvents(*metrics, {0x42aU, 0x42dU});
        const auto writeTotal = SumEvents(*metrics, {0x42aU, 0x42bU, 0x42cU, 0x42dU, 0x42eU, 0x42fU});
        Metric writeHitRate = std::nullopt;
        if (writeHit.has_value() && writeTotal.has_value()) {
            const double writeHitCount = writeHit.value();
            const double writeTotalCount = writeTotal.value();
            writeHitRate = std::fpclassify(writeTotalCount) == FP_ZERO ? 0.0 : writeHitCount / writeTotalCount;
        }
        SetMetric(
            fields, std::string(prefix) + "write_hit_rate", writeHitRate,
            EventReason(*metrics, {0x42aU, 0x42bU, 0x42cU, 0x42dU, 0x42eU, 0x42fU}));
    }
    return BuildRow(L2Header(), fields);
}

std::vector<std::string> MemoryHeader()
{
    return {
        "block_id",
        "sub_block_id",
        "aic_time(us)",
        "aic_total_cycles",
        "aic_l1_read_bw(GB/s)",
        "aic_l1_write_bw(GB/s)",
        "aic_main_mem_read_bw(GB/s)",
        "aic_main_mem_write_bw(GB/s)",
        "aic_mte1_instructions",
        "aic_mte1_ratio",
        "aic_mte2_instructions",
        "aic_mte2_ratio",
        "aic_mte3_instructions",
        "aic_mte3_ratio",
        "aiv_time(us)",
        "aiv_total_cycles",
        "aiv_ub_to_gm_bw(GB/s)",
        "aiv_gm_to_ub_bw(GB/s)",
        "aiv_main_mem_read_bw(GB/s)",
        "aiv_main_mem_write_bw(GB/s)",
        "aiv_mte2_instructions",
        "aiv_mte2_ratio",
        "aiv_mte3_instructions",
        "aiv_mte3_ratio",
        "read_main_memory_datas(KB)",
        "write_main_memory_datas(KB)",
        "GM_to_L1_datas(KB)",
        "GM_to_L1_bw_usage_rate",
        "L0C_to_L1_datas(KB)",
        "L0C_to_L1_bw_usage_rate",
        "L0C_to_GM_datas(KB)",
        "L0C_to_GM_bw_usage_rate",
        "GM_to_UB_datas(KB)",
        "GM_to_UB_bw_usage_rate",
        "UB_to_GM_datas(KB)",
        "UB_to_GM_bw_usage_rate"};
}

void SetAicMemoryFields(
    CsvFields& fields, const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    const double aicFrequencyMhz = AicFrequencyMhz(config);
    SetMetric(
        fields, "aic_l1_read_bw(GB/s)",
        EventBandwidth(row.aic, pmu::L1_READ_EVENT, L1_READ_BYTES_PER_EVENT, aicFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aic, {pmu::L1_READ_EVENT}, aicFrequencyMhz, operationDurationUs));
    SetMetric(
        fields, "aic_l1_write_bw(GB/s)",
        EventBandwidth(row.aic, pmu::L1_WRITE_EVENT, MEMORY_EVENT_UNIT_BYTES, aicFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aic, {pmu::L1_WRITE_EVENT}, aicFrequencyMhz, operationDurationUs));
    SetMetric(
        fields, "aic_main_mem_read_bw(GB/s)",
        EventBandwidth(row.aic, pmu::GM_TO_L1_EVENT, MEMORY_EVENT_UNIT_BYTES, aicFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aic, {pmu::GM_TO_L1_EVENT}, aicFrequencyMhz, operationDurationUs));
    SetMetric(
        fields, "aic_main_mem_write_bw(GB/s)",
        EventBandwidth(row.aic, pmu::L0C_TO_GM_EVENT, MEMORY_EVENT_UNIT_BYTES, aicFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aic, {pmu::L0C_TO_GM_EVENT}, aicFrequencyMhz, operationDurationUs));
    SetEvent(fields, "aic_mte1_instructions", row.aic, pmu::MTE1_INSTRUCTION_EVENT);
    SetMetric(
        fields, "aic_mte1_ratio", ValueRatio(row.aic, pmu::MTE1_ACTIVE_CYCLES_EVENT),
        RatioReason(row.aic, {pmu::MTE1_ACTIVE_CYCLES_EVENT}));
    SetEvent(fields, "aic_mte2_instructions", row.aic, pmu::MTE2_INSTRUCTION_EVENT);
    SetMetric(
        fields, "aic_mte2_ratio", ValueRatio(row.aic, pmu::MTE2_ACTIVE_CYCLES_EVENT),
        RatioReason(row.aic, {pmu::MTE2_ACTIVE_CYCLES_EVENT}));
    SetEvent(fields, "aic_mte3_instructions", row.aic, pmu::MTE3_INSTRUCTION_EVENT);
    SetMetric(
        fields, "aic_mte3_ratio", ValueRatio(row.aic, pmu::MTE3_ACTIVE_CYCLES_EVENT),
        RatioReason(row.aic, {pmu::MTE3_ACTIVE_CYCLES_EVENT}));
}

void SetAivMemoryFields(
    CsvFields& fields, const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    const double aivFrequencyMhz = AivFrequencyMhz(config);
    const auto duration = operationDurationUs.has_value() ? operationDurationUs : Time(row.aiv, aivFrequencyMhz);
    const auto xgu =
        NonNegativeDifference(row.aiv, pmu::GM_TO_L1_EVENT, {pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT});
    const MissingReason xguReason = EventBandwidthReason(
        row.aiv, {pmu::GM_TO_L1_EVENT, pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT}, aivFrequencyMhz,
        operationDurationUs);
    SetMetric(
        fields, "aiv_ub_to_gm_bw(GB/s)", std::nullopt,
        row.aiv.present ? MissingReason::DbiUnavailable : MissingReason::CoreTypeNotApplicable);
    SetMetric(
        fields, "aiv_gm_to_ub_bw(GB/s)",
        xgu.has_value() && duration.has_value() ? Bandwidth(*xgu * MEMORY_EVENT_UNIT_BYTES, *duration) : std::nullopt,
        xguReason);
    SetMetric(
        fields, "aiv_main_mem_read_bw(GB/s)",
        EventBandwidth(row.aiv, pmu::GM_TO_L1_EVENT, MEMORY_EVENT_UNIT_BYTES, aivFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aiv, {pmu::GM_TO_L1_EVENT}, aivFrequencyMhz, operationDurationUs));
    SetMetric(
        fields, "aiv_main_mem_write_bw(GB/s)",
        EventBandwidth(row.aiv, pmu::L0C_TO_GM_EVENT, MEMORY_EVENT_UNIT_BYTES, aivFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aiv, {pmu::L0C_TO_GM_EVENT}, aivFrequencyMhz, operationDurationUs));
    SetEvent(fields, "aiv_mte2_instructions", row.aiv, pmu::MTE2_INSTRUCTION_EVENT);
    SetMetric(
        fields, "aiv_mte2_ratio", ValueRatio(row.aiv, pmu::MTE2_ACTIVE_CYCLES_EVENT),
        RatioReason(row.aiv, {pmu::MTE2_ACTIVE_CYCLES_EVENT}));
    SetEvent(fields, "aiv_mte3_instructions", row.aiv, pmu::MTE3_INSTRUCTION_EVENT);
    SetMetric(
        fields, "aiv_mte3_ratio", ValueRatio(row.aiv, pmu::MTE3_ACTIVE_CYCLES_EVENT),
        RatioReason(row.aiv, {pmu::MTE3_ACTIVE_CYCLES_EVENT}));
}

void SetMainMemoryTraffic(CsvFields& fields, const RowMetrics& row)
{
    // Block rows report the current core's traffic; Task rows sum AIC and AIV traffic.
    // An absent side contributes zero, but a present side missing the event makes the total unavailable.
    const auto mainMemoryTraffic = [&row](uint32_t event) -> Metric {
        if (row.key) {
            const auto& current = row.key->coreType == ACLPTI_CORE_TYPE_AIC ? row.aic : row.aiv;
            return Scale(current.Value(event), MEMORY_EVENT_UNIT_BYTES / BYTES_PER_KB);
        }
        if (!row.aic.present && !row.aiv.present) {
            return std::nullopt;
        }
        const auto aic = row.aic.present ? row.aic.Value(event) : Metric(0);
        const auto aiv = row.aiv.present ? row.aiv.Value(event) : Metric(0);
        return aic && aiv ? Metric((*aic + *aiv) * MEMORY_EVENT_UNIT_BYTES / BYTES_PER_KB) : std::nullopt;
    };
    const auto trafficReason = [&row](uint32_t event) {
        if (row.key) {
            const auto& current = row.key->coreType == ACLPTI_CORE_TYPE_AIC ? row.aic : row.aiv;
            return EventReason(current, {event});
        }
        // SetMetric uses this reason only when the computed traffic is unavailable.
        return row.aic.present || row.aiv.present ? MissingReason::EventMissing : MissingReason::CoreTypeNotApplicable;
    };
    SetMetric(
        fields, "read_main_memory_datas(KB)", mainMemoryTraffic(pmu::GM_TO_L1_EVENT),
        trafficReason(pmu::GM_TO_L1_EVENT));
    SetMetric(
        fields, "write_main_memory_datas(KB)", mainMemoryTraffic(pmu::L0C_TO_GM_EVENT),
        trafficReason(pmu::L0C_TO_GM_EVENT));
}

void SetDirectionalMemoryTraffic(CsvFields& fields, const RowMetrics& row)
{
    const auto xgu =
        NonNegativeDifference(row.aiv, pmu::GM_TO_L1_EVENT, {pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT});
    // Directional transfers retain their core ownership at both levels:
    // GM/L0C to L1 and L0C to GM use AIC; GM to UB and UB to GM use AIV.
    SetMetric(
        fields, "GM_to_L1_datas(KB)", Scale(row.aic.Value(pmu::GM_TO_L1_EVENT), MEMORY_EVENT_UNIT_BYTES / BYTES_PER_KB),
        EventReason(row.aic, {pmu::GM_TO_L1_EVENT}));
    SetMetric(
        fields, "L0C_to_L1_datas(KB)",
        Scale(row.aic.Value(pmu::L0C_TO_L1_EVENT), MEMORY_EVENT_UNIT_BYTES / BYTES_PER_KB),
        EventReason(row.aic, {pmu::L0C_TO_L1_EVENT}));
    SetMetric(
        fields, "L0C_to_GM_datas(KB)",
        Scale(row.aic.Value(pmu::L0C_TO_GM_EVENT), MEMORY_EVENT_UNIT_BYTES / BYTES_PER_KB),
        EventReason(row.aic, {pmu::L0C_TO_GM_EVENT}));
    SetMetric(
        fields, "GM_to_UB_datas(KB)", Scale(xgu, MEMORY_EVENT_UNIT_BYTES / BYTES_PER_KB),
        EventReason(row.aiv, {pmu::GM_TO_L1_EVENT, pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT}));
    SetMetric(
        fields, "UB_to_GM_datas(KB)", std::nullopt,
        row.aiv.present ? MissingReason::DbiUnavailable : MissingReason::CoreTypeNotApplicable);
}

void SetAicMemoryUsage(CsvFields& fields, const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    const double aicFrequencyMhz = AicFrequencyMhz(config);
    const double gmToL1Max = MaxBandwidth(config.socName, "GM_TO_L1");
    const double l0cToL1Max = MaxBandwidth(config.socName, "L0C_TO_L1");
    const double l0cToGmMax = MaxBandwidth(config.socName, "L0C_TO_GM");
    SetMetric(
        fields, "GM_to_L1_bw_usage_rate",
        UsageRate(
            EventBandwidth(row.aic, pmu::GM_TO_L1_EVENT, MEMORY_EVENT_UNIT_BYTES, aicFrequencyMhz, operationDurationUs),
            gmToL1Max),
        UsageRateReason(
            EventBandwidthReason(row.aic, {pmu::GM_TO_L1_EVENT}, aicFrequencyMhz, operationDurationUs), gmToL1Max));
    SetMetric(
        fields, "L0C_to_L1_bw_usage_rate",
        UsageRate(
            EventBandwidth(
                row.aic, pmu::L0C_TO_L1_EVENT, MEMORY_EVENT_UNIT_BYTES, aicFrequencyMhz, operationDurationUs),
            l0cToL1Max),
        UsageRateReason(
            EventBandwidthReason(row.aic, {pmu::L0C_TO_L1_EVENT}, aicFrequencyMhz, operationDurationUs), l0cToL1Max));
    SetMetric(
        fields, "L0C_to_GM_bw_usage_rate",
        UsageRate(
            EventBandwidth(
                row.aic, pmu::L0C_TO_GM_EVENT, MEMORY_EVENT_UNIT_BYTES, aicFrequencyMhz, operationDurationUs),
            l0cToGmMax),
        UsageRateReason(
            EventBandwidthReason(row.aic, {pmu::L0C_TO_GM_EVENT}, aicFrequencyMhz, operationDurationUs), l0cToGmMax));
}

void SetAivMemoryUsage(CsvFields& fields, const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    const double aivFrequencyMhz = AivFrequencyMhz(config);
    const auto duration = operationDurationUs.has_value() ? operationDurationUs : Time(row.aiv, aivFrequencyMhz);
    const auto xgu =
        NonNegativeDifference(row.aiv, pmu::GM_TO_L1_EVENT, {pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT});
    const MissingReason xguReason = EventBandwidthReason(
        row.aiv, {pmu::GM_TO_L1_EVENT, pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT}, aivFrequencyMhz,
        operationDurationUs);
    const double gmToUbMax = MaxBandwidth(config.socName, "GM_TO_UB");
    SetMetric(
        fields, "GM_to_UB_bw_usage_rate",
        UsageRate(
            xgu.has_value() && duration.has_value() ? Bandwidth(*xgu * MEMORY_EVENT_UNIT_BYTES, *duration) :
                                                      std::nullopt,
            gmToUbMax),
        UsageRateReason(xguReason, gmToUbMax));
    SetMetric(
        fields, "UB_to_GM_bw_usage_rate", std::nullopt,
        row.aiv.present ? MissingReason::DbiUnavailable : MissingReason::CoreTypeNotApplicable);
}

CsvRow MemoryRow(const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    CsvFields fields = CommonFields(row, config);
    SetAivMemoryFields(fields, row, config, operationDurationUs);
    SetAicMemoryFields(fields, row, config, operationDurationUs);
    SetMainMemoryTraffic(fields, row);
    SetDirectionalMemoryTraffic(fields, row);
    SetAicMemoryUsage(fields, row, config, operationDurationUs);
    SetAivMemoryUsage(fields, row, config, operationDurationUs);
    return BuildRow(MemoryHeader(), fields);
}

std::vector<std::string> MemoryL0Header()
{
    return {
        "block_id",
        "sub_block_id",
        "aic_time(us)",
        "aic_total_cycles",
        "aic_l0a_read_bw(GB/s)",
        "aic_l0a_write_bw(GB/s)",
        "aic_l0b_read_bw(GB/s)",
        "aic_l0b_write_bw(GB/s)",
        "aic_l0c_read_bw_cube(GB/s)",
        "aic_l0c_write_bw_cube(GB/s)",
        "aiv_time(us)",
        "aiv_total_cycles"};
}

CsvRow MemoryL0Row(const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    CsvFields fields = CommonFields(row, config);
    const double aicFrequencyMhz = AicFrequencyMhz(config);
    const std::vector<std::string> names = {"aic_l0a_read_bw(GB/s)",      "aic_l0a_write_bw(GB/s)",
                                            "aic_l0b_read_bw(GB/s)",      "aic_l0b_write_bw(GB/s)",
                                            "aic_l0c_read_bw_cube(GB/s)", "aic_l0c_write_bw_cube(GB/s)"};
    std::size_t index = 0;
    for (const auto& [event, bytes] : std::initializer_list<std::pair<uint32_t, double>>{
             {pmu::L0A_READ_EVENT, 64.0},
             {pmu::L0A_WRITE_EVENT, 256.0},
             {pmu::L0B_READ_EVENT, 256.0},
             {pmu::L0B_WRITE_EVENT, 256.0},
             {pmu::L0C_READ_EVENT, 1024.0},
             {pmu::L0C_WRITE_EVENT, 1024.0}}) {
        if (event == pmu::L0C_WRITE_EVENT && pmu::IsA6Architecture(config.architecture)) {
            SetMetric(fields, names[index++], std::nullopt, MissingReason::EventMissing);
            continue;
        }
        SetMetric(
            fields, names[index++], EventBandwidth(row.aic, event, bytes, aicFrequencyMhz, operationDurationUs),
            EventBandwidthReason(row.aic, {event}, aicFrequencyMhz, operationDurationUs));
    }
    return BuildRow(MemoryL0Header(), fields);
}

std::vector<std::string> MemoryUBHeader()
{
    return {
        "block_id",
        "sub_block_id",
        "aic_time(us)",
        "aic_total_cycles",
        "aiv_time(us)",
        "aiv_total_cycles",
        "aiv_ub_read_bw_vector(GB/s)",
        "aiv_ub_write_bw_vector(GB/s)",
        "aiv_ub_read_bw_gm(GB/s)",
        "aiv_ub_write_bw_gm(GB/s)"};
}

CsvRow MemoryUBRow(const RowMetrics& row, const ReportConfig& config, Metric operationDurationUs)
{
    CsvFields fields = CommonFields(row, config);
    const double aivFrequencyMhz = AivFrequencyMhz(config);
    SetMetric(
        fields, "aiv_ub_read_bw_vector(GB/s)",
        EventBandwidth(row.aiv, pmu::UB_READ_EVENT, UB_TRANSFER_BYTES_PER_EVENT, aivFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aiv, {pmu::UB_READ_EVENT}, aivFrequencyMhz, operationDurationUs));
    SetMetric(
        fields, "aiv_ub_write_bw_vector(GB/s)",
        EventBandwidth(row.aiv, pmu::UB_WRITE_EVENT, UB_TRANSFER_BYTES_PER_EVENT, aivFrequencyMhz, operationDurationUs),
        EventBandwidthReason(row.aiv, {pmu::UB_WRITE_EVENT}, aivFrequencyMhz, operationDurationUs));
    const auto xgu =
        NonNegativeDifference(row.aiv, pmu::GM_TO_L1_EVENT, {pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT});
    const auto duration = operationDurationUs.has_value() ? operationDurationUs : Time(row.aiv, aivFrequencyMhz);
    SetMetric(
        fields, "aiv_ub_read_bw_gm(GB/s)", std::nullopt,
        row.aiv.present ? MissingReason::DbiUnavailable : MissingReason::CoreTypeNotApplicable);
    SetMetric(
        fields, "aiv_ub_write_bw_gm(GB/s)",
        xgu.has_value() && duration.has_value() ? Bandwidth(*xgu * MEMORY_EVENT_UNIT_BYTES, *duration) : std::nullopt,
        EventBandwidthReason(
            row.aiv, {pmu::GM_TO_L1_EVENT, pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT}, aivFrequencyMhz,
            operationDurationUs));
    return BuildRow(MemoryUBHeader(), fields);
}

std::vector<std::string> PipeHeader()
{
    return {
        "block_id",
        "sub_block_id",
        "aic_time(us)",
        "aic_total_cycles",
        "aic_cube_time(us)",
        "aic_cube_ratio",
        "aic_scalar_time(us)",
        "aic_scalar_ratio",
        "aic_mte1_time(us)",
        "aic_mte1_ratio",
        "aic_mte1_active_bw(GB/s)",
        "aic_mte2_time(us)",
        "aic_mte2_ratio",
        "aic_mte2_active_bw(GB/s)",
        "aic_mte3_time(us)",
        "aic_mte3_ratio",
        "aic_mte3_active_bw(GB/s)",
        "aic_fixpipe_time(us)",
        "aic_fixpipe_ratio",
        "aic_fixpipe_active_bw(GB/s)",
        "aic_icache_miss_rate",
        "aiv_time(us)",
        "aiv_total_cycles",
        "aiv_vec_time(us)",
        "aiv_vec_ratio",
        "aiv_scalar_time(us)",
        "aiv_scalar_ratio",
        "aiv_mte2_time(us)",
        "aiv_mte2_ratio",
        "aiv_mte2_active_bw(GB/s)",
        "aiv_mte3_time(us)",
        "aiv_mte3_ratio",
        "aiv_mte3_active_bw(GB/s)",
        "aiv_icache_miss_rate",
    };
}

void SetPipeTimes(CsvFields& fields, const RowMetrics& row, const ReportConfig& config)
{
    const double aicFrequencyMhz = AicFrequencyMhz(config);
    const double aivFrequencyMhz = AivFrequencyMhz(config);
    const auto setPipePair = [&fields](
                                 const char* timeName, const char* ratioName, const TypeMetrics& metrics,
                                 uint32_t eventId, double frequencyMhz) {
        SetMetric(
            fields, timeName, EventTime(metrics, eventId, frequencyMhz),
            EventBandwidthReason(metrics, {eventId}, frequencyMhz));
        SetMetric(fields, ratioName, ValueRatio(metrics, eventId), RatioReason(metrics, {eventId}));
    };
    setPipePair("aic_cube_time(us)", "aic_cube_ratio", row.aic, pmu::CUBE_ACTIVE_CYCLES_EVENT, aicFrequencyMhz);
    setPipePair("aic_scalar_time(us)", "aic_scalar_ratio", row.aic, 0x1U, aicFrequencyMhz);
    setPipePair("aic_mte1_time(us)", "aic_mte1_ratio", row.aic, pmu::MTE1_ACTIVE_CYCLES_EVENT, aicFrequencyMhz);
    setPipePair("aic_mte2_time(us)", "aic_mte2_ratio", row.aic, pmu::MTE2_ACTIVE_CYCLES_EVENT, aicFrequencyMhz);
    setPipePair("aic_mte3_time(us)", "aic_mte3_ratio", row.aic, pmu::MTE3_ACTIVE_CYCLES_EVENT, aicFrequencyMhz);
    setPipePair(
        "aic_fixpipe_time(us)", "aic_fixpipe_ratio", row.aic, pmu::FIXPIPE_ACTIVE_CYCLES_EVENT, aicFrequencyMhz);
    SetMetric(
        fields, "aic_icache_miss_rate", IcacheMissRate(row.aic),
        EventReason(row.aic, {pmu::ICACHE_ACCESS_EVENT, pmu::ICACHE_MISS_EVENT}));
    setPipePair("aiv_vec_time(us)", "aiv_vec_ratio", row.aiv, pmu::VECTOR_ACTIVE_CYCLES_EVENT, aivFrequencyMhz);
    setPipePair("aiv_scalar_time(us)", "aiv_scalar_ratio", row.aiv, 0x1U, aivFrequencyMhz);
    setPipePair("aiv_mte2_time(us)", "aiv_mte2_ratio", row.aiv, pmu::MTE2_ACTIVE_CYCLES_EVENT, aivFrequencyMhz);
    setPipePair("aiv_mte3_time(us)", "aiv_mte3_ratio", row.aiv, pmu::MTE3_ACTIVE_CYCLES_EVENT, aivFrequencyMhz);
    SetMetric(
        fields, "aiv_icache_miss_rate", IcacheMissRate(row.aiv),
        EventReason(row.aiv, {pmu::ICACHE_ACCESS_EVENT, pmu::ICACHE_MISS_EVENT}));
}

void SetAicReadBandwidths(CsvFields& fields, const TypeMetrics& metrics, double frequencyMhz)
{
    SetMetric(
        fields, "aic_mte1_active_bw(GB/s)",
        ActiveBandwidthMetric(
            Scale(metrics.Value(pmu::L1_READ_EVENT), L1_READ_BYTES_PER_EVENT),
            metrics.Value(pmu::MTE1_ACTIVE_CYCLES_EVENT), frequencyMhz),
        EventBandwidthReason(metrics, {pmu::L1_READ_EVENT, pmu::MTE1_ACTIVE_CYCLES_EVENT}, frequencyMhz));
    SetMetric(
        fields, "aic_mte2_active_bw(GB/s)",
        ActiveBandwidthMetric(
            Scale(metrics.Value(pmu::GM_TO_L1_EVENT), MEMORY_EVENT_UNIT_BYTES),
            metrics.Value(pmu::MTE2_ACTIVE_CYCLES_EVENT), frequencyMhz),
        EventBandwidthReason(metrics, {pmu::GM_TO_L1_EVENT, pmu::MTE2_ACTIVE_CYCLES_EVENT}, frequencyMhz));
}

CsvRow PipeRow(const RowMetrics& row, const ReportConfig& config)
{
    CsvFields fields = CommonFields(row, config);
    const double aicFrequencyMhz = AicFrequencyMhz(config);
    const double aivFrequencyMhz = AivFrequencyMhz(config);
    SetPipeTimes(fields, row, config);
    const auto xgu =
        NonNegativeDifference(row.aiv, pmu::GM_TO_L1_EVENT, {pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT});
    const auto xulBase = NonNegativeDifference(row.aic, pmu::L1_WRITE_EVENT, {pmu::L0C_TO_L1_EVENT});
    const auto aicMainRead = row.aic.Value(pmu::GM_TO_L1_EVENT);
    const auto xul = xulBase.has_value() && aicMainRead.has_value() ?
                         Metric(std::max(0.0, *xulBase - std::floor(*aicMainRead / 2.0))) :
                         std::nullopt;
    const auto xfp = SumEvents(
        row.aic, {pmu::FIXPIPE_WRITE_EVENT, pmu::L0C_TO_L1_EVENT, pmu::FIXPIPE_TRANSFER_EVENT, pmu::L0C_TO_GM_EVENT});
    SetMetric(
        fields, "aic_mte3_active_bw(GB/s)",
        ActiveBandwidthMetric(
            Scale(xul, UB_TRANSFER_BYTES_PER_EVENT), row.aic.Value(pmu::MTE3_ACTIVE_CYCLES_EVENT), aicFrequencyMhz),
        EventBandwidthReason(
            row.aic, {pmu::L1_WRITE_EVENT, pmu::L0C_TO_L1_EVENT, pmu::GM_TO_L1_EVENT, pmu::MTE3_ACTIVE_CYCLES_EVENT},
            aicFrequencyMhz));
    SetMetric(
        fields, "aiv_mte3_active_bw(GB/s)", std::nullopt,
        row.aiv.present ? MissingReason::DbiUnavailable : MissingReason::CoreTypeNotApplicable);
    SetMetric(
        fields, "aic_fixpipe_active_bw(GB/s)",
        ActiveBandwidthMetric(
            Scale(xfp, MEMORY_EVENT_UNIT_BYTES), row.aic.Value(pmu::FIXPIPE_ACTIVE_CYCLES_EVENT), aicFrequencyMhz),
        EventBandwidthReason(
            row.aic,
            {pmu::FIXPIPE_WRITE_EVENT, pmu::L0C_TO_L1_EVENT, pmu::FIXPIPE_TRANSFER_EVENT, pmu::L0C_TO_GM_EVENT,
             pmu::FIXPIPE_ACTIVE_CYCLES_EVENT},
            aicFrequencyMhz));
    SetMetric(
        fields, "aiv_mte2_active_bw(GB/s)",
        ActiveBandwidthMetric(
            Scale(xgu, MEMORY_EVENT_UNIT_BYTES), row.aiv.Value(pmu::MTE2_ACTIVE_CYCLES_EVENT), aivFrequencyMhz),
        EventBandwidthReason(
            row.aiv, {pmu::GM_TO_L1_EVENT, pmu::UB_TO_GM_EVENT, pmu::UB_TO_GM_ALT_EVENT, pmu::MTE2_ACTIVE_CYCLES_EVENT},
            aivFrequencyMhz));
    SetAicReadBandwidths(fields, row.aic, aicFrequencyMhz);
    return BuildRow(PipeHeader(), fields);
}

std::vector<std::string> ArithmeticHeader()
{
    return {
        "block_id",
        "sub_block_id",
        "aic_time(us)",
        "aic_total_cycles",
        "aic_cube_ratio",
        "aic_cube_fp_ratio",
        "aic_cube_int_ratio",
        "aic_cube_total_instr_number",
        "aic_cube_fp_instr_number",
        "aic_cube_int_instr_number",
        "aiv_time(us)",
        "aiv_total_cycles",
        "aiv_vec_ratio",
        "aiv_simd_vf_ratio",
        "aiv_vec_sfu_ratio",
        "aiv_simt_vf_ratio",
        "aiv_simd_vf_time",
        "aiv_simd_vf_ipc",
        "aiv_simt_vf_time",
        "aiv_simt_vf_ipc"};
}

CsvCell ComputeVfTime(const TypeMetrics& aiv, uint32_t cycleEvent, double frequencyMhz)
{
    MissingReason eventReason = EventReason(aiv, {cycleEvent});
    if (eventReason != MissingReason::Unknown) {
        return MissingMetricCell(eventReason);
    }

    eventReason = TimeReason(aiv, frequencyMhz);
    if (eventReason != MissingReason::Unknown) {
        return MissingMetricCell(eventReason);
    }

    const double cycles = *aiv.Value(cycleEvent);
    const double value = cycles / frequencyMhz;
    if (!std::isfinite(value)) {
        return MissingMetricCell(MissingReason::Unknown);
    }
    return MetricCell(value);
}

CsvCell ComputeVfIpc(const TypeMetrics& aiv, uint32_t cycleEvent, Metric count)
{
    MissingReason eventReason = EventReason(aiv, {cycleEvent});
    if (eventReason != MissingReason::Unknown) {
        return MissingMetricCell(eventReason);
    }

    if (!count) {
        return MissingMetricCell(MissingReason::EventMissing);
    }

    const Metric cycles = aiv.Value(cycleEvent);
    eventReason = ValidDenominatorReason({*cycles});
    if (eventReason != MissingReason::Unknown) {
        return MissingMetricCell(eventReason);
    }
    const double value = *count / *cycles;
    if (!std::isfinite(value)) {
        return MissingMetricCell(MissingReason::Unknown);
    }
    return MetricCell(value);
}

CsvCell ComputeSimtVfIpc(const TypeMetrics& aiv)
{
    return ComputeVfIpc(
        aiv, pmu::SIMT_VF_ISSUE_CYCLES_EVENT,
        Scale(
            SumEvents(
                aiv, {pmu::SIMT_EXU_INSTRUCTION_ISSUE_EVENT, pmu::SIMT_DVG_INSTRUCTION_ISSUE_EVENT,
                      pmu::SIMT_DCU_INSTRUCTION_ISSUE_EVENT}),
            SIMT_VF_IPC_INSTRUCTION_SCALE));
}

CsvRow ArithmeticRow(const RowMetrics& row, const ReportConfig& config)
{
    CsvFields fields = CommonFields(row, config);
    for (const auto& [name, event] : std::initializer_list<std::pair<const char*, uint32_t>>{
             {"aic_cube_ratio", pmu::CUBE_ACTIVE_CYCLES_EVENT},
             {"aic_cube_fp_ratio", pmu::CUBE_FP_ACTIVE_CYCLES_EVENT},
             {"aic_cube_int_ratio", pmu::CUBE_INT_ACTIVE_CYCLES_EVENT}}) {
        SetMetric(fields, name, ValueRatio(row.aic, event), RatioReason(row.aic, {event}));
    }
    SetEvent(fields, "aic_cube_total_instr_number", row.aic, pmu::CUBE_TOTAL_INSTRUCTION_EVENT);
    SetEvent(fields, "aic_cube_fp_instr_number", row.aic, pmu::CUBE_FP_INSTRUCTION_EVENT);
    SetEvent(fields, "aic_cube_int_instr_number", row.aic, pmu::CUBE_INT_INSTRUCTION_EVENT);
    for (const auto& [name, event] : std::initializer_list<std::pair<const char*, uint32_t>>{
             {"aiv_vec_ratio", pmu::VECTOR_ACTIVE_CYCLES_EVENT},
             {"aiv_simd_vf_ratio", pmu::SIMD_VF_ISSUE_CYCLES_EVENT},
             {"aiv_vec_sfu_ratio", pmu::VECTOR_SFU_ACTIVE_CYCLES_EVENT},
             {"aiv_simt_vf_ratio", pmu::SIMT_VF_ISSUE_CYCLES_EVENT}}) {
        SetMetric(fields, name, ValueRatio(row.aiv, event), RatioReason(row.aiv, {event}));
    }
    const double frequencyMhz = AivFrequencyMhz(config);
    fields.emplace("aiv_simd_vf_time", ComputeVfTime(row.aiv, pmu::SIMD_VF_ISSUE_CYCLES_EVENT, frequencyMhz));
    fields.emplace(
        "aiv_simd_vf_ipc",
        ComputeVfIpc(row.aiv, pmu::SIMD_VF_ISSUE_CYCLES_EVENT, row.aiv.Value(pmu::SIMD_INSTRUCTION_ISSUE_EVENT)));
    fields.emplace("aiv_simt_vf_time", ComputeVfTime(row.aiv, pmu::SIMT_VF_ISSUE_CYCLES_EVENT, frequencyMhz));
    fields.emplace("aiv_simt_vf_ipc", ComputeSimtVfIpc(row.aiv));
    return BuildRow(ArithmeticHeader(), fields);
}

std::vector<std::string> ResourceConflictHeader()
{
    return {
        "block_id",
        "sub_block_id",
        "aic_time(us)",
        "aic_total_cycles",
        "aic_cube_wait_ratio",
        "aic_mte1_wait_ratio",
        "aic_mte2_wait_ratio",
        "aic_mte3_wait_ratio",
        "aiv_time(us)",
        "aiv_total_cycles",
        "aiv_vec_stu_cflt_ratio",
        "aiv_vec_ldu_cflt_ratio",
        "aiv_vec_sfu_cflt_ratio",
        "aiv_vec_wait_ratio",
        "aiv_mte2_wait_ratio",
        "aiv_mte3_wait_ratio"};
}

CsvRow ResourceConflictRow(const RowMetrics& row, const ReportConfig& config)
{
    CsvFields fields = CommonFields(row, config);
    for (const auto& [name, event] : std::initializer_list<std::pair<const char*, uint32_t>>{
             {"aic_cube_wait_ratio", pmu::AIC_CUBE_WAIT_EVENT},
             {"aic_mte1_wait_ratio", pmu::MTE1_WAIT_EVENT},
             {"aic_mte2_wait_ratio", pmu::MTE2_WAIT_EVENT},
             {"aic_mte3_wait_ratio", pmu::MTE3_WAIT_EVENT}}) {
        if (event == pmu::MTE3_WAIT_EVENT && pmu::IsA6Architecture(config.architecture)) {
            SetMetric(fields, name, std::nullopt, MissingReason::EventMissing);
            continue;
        }
        SetMetric(fields, name, ValueRatio(row.aic, event), RatioReason(row.aic, {event}));
    }
    for (const auto& [name, event] : std::initializer_list<std::pair<const char*, uint32_t>>{
             {"aiv_vec_stu_cflt_ratio", pmu::STU_UB_CONFLICT_EVENT},
             {"aiv_vec_ldu_cflt_ratio", pmu::LDU_UB_CONFLICT_EVENT},
             {"aiv_vec_wait_ratio", pmu::AIV_VEC_WAIT_EVENT},
             {"aiv_mte2_wait_ratio", pmu::MTE2_WAIT_EVENT},
             {"aiv_mte3_wait_ratio", pmu::MTE3_WAIT_EVENT}}) {
        SetMetric(fields, name, ValueRatio(row.aiv, event), RatioReason(row.aiv, {event}));
    }
    const std::initializer_list<uint32_t> sfuEvents = {
        pmu::SFU_RW_CONFLICT_EVENT, pmu::SFU_RR_CONFLICT_EVENT, pmu::SFU_WW_CONFLICT_EVENT, pmu::SFU_RMW_EVENT};
    const auto sfu = SumEvents(row.aiv, sfuEvents);
    SetMetric(
        fields, "aiv_vec_sfu_cflt_ratio", sfu.has_value() ? Ratio(*sfu, row.aiv.Cycles()) : std::nullopt,
        RatioReason(row.aiv, sfuEvents));
    return BuildRow(ResourceConflictHeader(), fields);
}

struct SectionWriter {
    std::string_view section;
    std::vector<std::string> (*header)();
    CsvRow (*row)(const RowMetrics&, const ReportConfig&, Metric);
};

constexpr std::array<SectionWriter, 7> SECTION_WRITERS{{
    {"ArithmeticUtilization", &ArithmeticHeader,
     [](const RowMetrics& row, const ReportConfig& config, Metric) { return ArithmeticRow(row, config); }},
    {"ResourceConflictRatio", &ResourceConflictHeader,
     [](const RowMetrics& row, const ReportConfig& config, Metric) { return ResourceConflictRow(row, config); }},
    {"L2Cache", &L2Header,
     [](const RowMetrics& row, const ReportConfig& config, Metric) { return L2Row(row, config); }},
    {"Memory", &MemoryHeader, &MemoryRow},
    {"MemoryL0", &MemoryL0Header, &MemoryL0Row},
    {"MemoryUB", &MemoryUBHeader, &MemoryUBRow},
    {"PipeUtilization", &PipeHeader,
     [](const RowMetrics& row, const ReportConfig& config, Metric) { return PipeRow(row, config); }},
}};

const SectionWriter* FindWriter(std::string_view section)
{
    const auto it = std::find_if(
        SECTION_WRITERS.begin(), SECTION_WRITERS.end(),
        [section](const SectionWriter& writer) { return writer.section == section; });
    return it == SECTION_WRITERS.end() ? nullptr : &*it;
}

} // namespace

std::vector<std::string> PmuMetricBuilder::Header(std::string_view section, PmuDataLevel level)
{
    const auto* writer = FindWriter(section);
    auto header = writer == nullptr ? std::vector<std::string>{} : writer->header();
    if (level == PmuDataLevel::Task && header.size() >= BLOCK_IDENTITY_COLUMN_COUNT) {
        header.erase(header.begin(), header.begin() + BLOCK_IDENTITY_COLUMN_COUNT);
    }
    ASCTOOL_DEBUG(
        "[npu-compute diagnostic] metric_header: section=%.*s level=%d writer_found=%d fields=%zu",
        static_cast<int>(section.size()), section.data(), static_cast<int>(level), writer != nullptr, header.size());
    return header;
}

PmuMetricRow PmuMetricBuilder::BuildBlock(
    std::string_view section, const aclptiBlockKey& key, const aclptiPmuDataRow& row, const ReportConfig& config,
    std::optional<double> duration)
{
    const auto* writer = FindWriter(section);
    return writer == nullptr ? PmuMetricRow{} : writer->row(MakeRowMetrics(key, row, config), config, duration);
}

PmuMetricRow PmuMetricBuilder::BuildTask(
    std::string_view section, const aclptiTaskPmuData& taskPmuData, const ReportConfig& config,
    std::optional<double> duration)
{
    const auto* writer = FindWriter(section);
    ASCTOOL_DEBUG(
        "[npu-compute diagnostic] metric_task begin: section=%.*s writer_found=%d "
        "task_aic=%d task_aiv=%d",
        static_cast<int>(section.size()), section.data(), writer != nullptr, taskPmuData.aic.has_value(),
        taskPmuData.aiv.has_value());
    if (writer == nullptr) {
        return {};
    }
    // Reuse the Section writer with both Task sides and no Block identity.
    RowMetrics metrics;
    const auto assignCoreMetrics = [&config](
                                       TypeMetrics& coreMetrics, const std::optional<aclptiTaskPmuCoreData>& coreData) {
        if (coreData) {
            coreMetrics =
                TypeMetrics{true, coreData->totalCycles, coreData->overflow, coreData->values, config.architecture};
        }
    };
    assignCoreMetrics(metrics.aic, taskPmuData.aic);
    assignCoreMetrics(metrics.aiv, taskPmuData.aiv);
    auto fields = writer->row(metrics, config, duration);
    ASCTOOL_DEBUG(
        "[npu-compute diagnostic] metric_task built: section=%.*s fields_before_identity_removal=%zu",
        static_cast<int>(section.size()), section.data(), fields.size());
    fields.erase(fields.begin(), fields.begin() + BLOCK_IDENTITY_COLUMN_COUNT);
    return fields;
}

std::optional<double> PmuMetricBuilder::TaskDuration(const aclptiProfilingDataResult& result)
{
    return TaskLogDurationUs(result);
}

std::optional<double> PmuMetricBuilder::TaskDuration(const aclptiProfilingDataResult& result, uint64_t replayId)
{
    return TaskLogDurationUs(result, replayId);
}

std::optional<double> PmuMetricBuilder::OperationDuration(const aclptiProfilingDataResult& result, PmuDataLevel level)
{
    if (level == PmuDataLevel::Task) {
        return result.taskPmuData.aic && result.taskPmuData.aiv ? TaskDuration(result) : std::nullopt;
    }
    bool hasAic = false;
    bool hasAiv = false;
    for (const auto& entry : result.pmuLogs) {
        const auto& key = entry.first;
        hasAic = hasAic || key.coreType == ACLPTI_CORE_TYPE_AIC;
        hasAiv = hasAiv || key.coreType == ACLPTI_CORE_TYPE_AIV;
    }
    return hasAic && hasAiv ? TaskDuration(result) : std::nullopt;
}

const char* PmuMetricBuilder::ReasonName(MissingReason reason) { return MissingReasonName(reason); }

} // namespace npucompute

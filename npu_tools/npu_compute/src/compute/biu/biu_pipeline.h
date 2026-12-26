/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_BIU_BIU_PIPELINE_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_BIU_BIU_PIPELINE_H

#include "aclpti/aclpti_data.h"
#include "common/trace_writer.h"

#include <boost/filesystem/path.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace npucompute {

struct BiuChannelKey {
    uint64_t replayId = 0;
    int32_t deviceId = -1;
    uint8_t groupId = 0;
    aclptiBiuCoreKind coreKind = aclptiBiuCoreKind::Aic;
};

struct BiuClockConfig {
    double syscntFrequencyHz = 0.0;
    double aicFrequencyHz = 0.0;
    double aivFrequencyHz = 0.0;
    std::string source;
};

using BiuPipe = aclptiBiuPipe;

struct BiuTraceEvent {
    BiuChannelKey channel;
    BiuPipe pipe = BiuPipe::Scalar;
    uint16_t blockId = 0;
    std::string name;
    std::string color;
    double startUs = 0.0;
    double durationUs = 0.0;
    bool isDfx = false;
    std::optional<uint16_t> traceId{};
    std::optional<uint16_t> markStamp{}; // Raw START/STOP retained only for unmatched boundaries.
};

using BiuTraceEventSink = std::function<aclptiResult(const BiuTraceEvent&)>;

// On a framing error, the channel resumes at resumeWordOffset if an independent stamp is available.
struct BiuChannelFailure {
    aclptiPipelineKey key;
    aclptiResult status = ACLPTI_SUCCESS;
    std::size_t wordOffset = 0;
    std::size_t retainedEvents = 0;
    std::optional<std::size_t> resumeWordOffset = std::nullopt;
};

struct BiuInvalidEventTimes {
    std::size_t firstWordOffset = 0;
    uint64_t count = 0;
};

struct BiuParseStats {
    uint64_t payloadBytes = 0;
    uint64_t paddingBytes = 0;
    uint64_t intervalCount = 0;
    uint64_t dfxEventCount = 0;
    uint64_t invalidRecordCount = 0;
    uint64_t incompleteIntervalCount = 0;
    std::vector<BiuChannelFailure> channelFailures;
    std::map<aclptiPipelineKey, BiuInvalidEventTimes> invalidEventTimes;
};

// Decoded words for a single replay, kept separate from the collection callback data.
struct BiuPipelineReplay {
    int32_t deviceId = -1;
    aclptiResult status = ACLPTI_SUCCESS;
    aclptiBiuFormat format = aclptiBiuFormat::Unknown;
    std::map<aclptiPipelineKey, std::vector<uint32_t>> channels;
    std::shared_ptr<const aclptiTraceRegionNames> traceRegionNames{};
    // Word positions that cannot be crossed by a record, clock or open event state.
    std::map<aclptiPipelineKey, std::vector<std::size_t>> channelBreaks;
};

// Return size if no complete ordered stamp exists. A transport gap can change the byte phase.
std::size_t FindIndependentBiuStamp(const uint8_t* bytes, std::size_t size);

aclptiResult ParsePipelineReplay(
    uint64_t replayId, const BiuPipelineReplay& replay, const BiuClockConfig& clocks, const BiuTraceEventSink& sink,
    BiuParseStats* stats);

// Trace fields shared by the writer and CLI finalizer.
bool ValidBiuEventTime(double startUs, double durationUs);
std::string BiuTraceProcessId(const BiuChannelKey& channel);
const char* BiuTracePipeName(BiuPipe pipe);
std::optional<std::string> BiuTraceArgs(const BiuTraceEvent& event);
const char* BiuTracePipeColor(BiuPipe pipe);

class PipeTraceWriter {
public:
    PipeTraceWriter() = default;
    ~PipeTraceWriter();

    PipeTraceWriter(const PipeTraceWriter&) = delete;
    PipeTraceWriter& operator=(const PipeTraceWriter&) = delete;

    aclptiResult Begin(const boost::filesystem::path& outputPath, std::string* error = nullptr);
    aclptiResult Append(const BiuTraceEvent& event);
    aclptiResult Commit();
    void Abort() noexcept;
    uint64_t EventCount() const;

private:
    enum class State { Created, Writing, Committed, Failed };

    State state_ = State::Created;
    std::unique_ptr<TraceFileOutput> output_;
    std::unique_ptr<TraceWriter> trace_;
    uint64_t eventCount_ = 0;
};

// A raw BIU artifact stores each callback fragment with a little-endian uint16_t length prefix.
inline constexpr size_t BIU_FRAGMENT_HEADER_BYTES = sizeof(uint16_t);
inline constexpr int BIU_MANIFEST_VERSION_BASE = 1;
inline constexpr int BIU_MANIFEST_VERSION_WITH_GAPS = 2;
struct BiuRawChannelInfo {
    aclptiPipelineKey key;
    uint64_t bytes = 0;
    uint64_t fragmentCount = 0;
    std::vector<uint64_t> gapBeforeFragments;
};

struct PipeTraceFragmentInfo {
    uint64_t resultSequence = 0;
    uint64_t replayId = 0;
    int32_t deviceId = -1;
    std::string file;
    BiuClockConfig clocks;
    std::vector<BiuRawChannelInfo> channels;
    std::shared_ptr<const aclptiTraceRegionNames> traceRegionNames{};
};

aclptiResult CreatePipeTraceProcessStaging(
    const boost::filesystem::path& collectionDirectory, boost::filesystem::path* processDirectory,
    std::string* error = nullptr);

aclptiResult WritePipeTraceManifest(
    const boost::filesystem::path& processDirectory, const std::string& state, aclptiResult status,
    const std::vector<PipeTraceFragmentInfo>& fragments, const std::string& failureMessage = {});

} // namespace npucompute

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_BIU_BIU_PIPELINE_H

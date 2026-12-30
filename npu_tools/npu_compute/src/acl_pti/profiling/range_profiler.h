/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
/**
 * @file range_profiler.h
 * @brief Configures PMU sections and coordinates profiled kernel replay rounds.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_RANGE_PROFILER_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_RANGE_PROFILER_H

#include "aclpti/aclpti_range_profiler.h"
#include "acl_pti/data/profiling_data_manager.h"
#include "injection/injection_hook.h"
#include "replay_memory.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

struct MsprofConfig;
struct MsprofConfigAttr;

namespace aclpti::profiling {

class NpubitCompanionBinaries;

class BinaryRegistry;

using ReplayLaunchFunction = std::function<aclError(aclrtFuncHandle, bool)>;
using SamplingOffsetReader = std::function<aclptiResult(aclrtFuncHandle, std::uint64_t&)>;
using SourceCounterSynchronize = std::function<aclError(aclrtStream)>;

class RangeProfiler {
public:
    /// Initializes raw profiling data collection and uploader callbacks.
    explicit RangeProfiler(data::ProfilingDataManager& manager) : dataManager_(manager) {}
    RangeProfiler() : RangeProfiler(data::ProfilingDataManager::Instance()) {}
    aclptiResult Initialize(
        data::ProfilingDataManager::BorrowedResultCallback onData = nullptr,
        MsprofRawDataCallback processorUploader = nullptr);

    /// Validates and stores the requested PMU and instruction collection configuration.
    aclptiResult SetConfig(const aclptiRangeProfilerSetConfigParams* params);

    void SetCacheControl(aclptiCacheControl mode) { cacheControl_ = mode; }

    bool CollectSourceCounter() const { return collectSourceCounter_; }
    bool CollectPipeline() const { return collectPipeline_; }
    bool CollectPcSampling() const { return collectPcSampling_; }
    bool CollectRoofline() const { return collectRoofline_; }
    bool CollectSimtWarp() const { return collectSimtWarp_; }
    bool CollectOverhead() const { return collectOverhead_; }

    /// Replays a kernel and distinguishes profiling-only failures from unreliable device results.
    aclptiResult ReplayKernel(
        const ReplayMemory& replayMemory, const BinaryRegistry& binaryRegistry, aclrtFuncHandle originalFunction,
        const ReplayLaunchFunction& launchFunction, aclrtStream stream,
        const SamplingOffsetReader& readSamplingOffset = {},
        const SourceCounterSynchronize& synchronizeSourceCounter = {}, bool originalSynchronized = false,
        NpubitCompanionBinaries* companions = nullptr);

    /// Drains raw profiling data and stops the data module.
    aclptiResult Shutdown();
    aclptiResult PublishKernelResult() { return dataManager_.PublishKernelResult(); }

private:
    struct ReplayRound;
    struct ProfilingRoundConfig;

    /// Resolves replay dependencies and synchronizes the stream before profiling starts.
    aclptiResult PrepareReplayEnvironment(
        const ReplayLaunchFunction& launchFunction, aclrtStream stream, std::int32_t* deviceId,
        aclrtSynchronizeStreamFunc* synchronizeFunction, const SourceCounterSynchronize& synchronizeSourceCounter,
        bool originalSynchronized) const;

    /// Expands the logical collection request into deterministic PMU and instruction rounds.
    std::vector<ReplayRound> BuildReplayRounds(std::int64_t architecture) const;

    /// Builds the Msprof and data-module configuration owned by one replay round.
    void ConfigureProfilingRound(
        const ReplayRound& round, std::size_t roundId, std::int32_t deviceId, ProfilingRoundConfig* config) const;

    /// Warms the sampling companion outside the profiling session, restoring inputs before each launch.
    aclptiResult WarmupSamplingCompanion(
        const ReplayMemory& replayMemory, aclrtFuncHandle function, const ReplayLaunchFunction& launchFunction,
        aclrtSynchronizeStreamFunc synchronizeFunction, aclrtStream stream) const;

    /// Prepares raw-data collection and starts Msprof for one profiling round.
    aclptiResult StartProfilingRound(
        const ReplayRound& round, std::size_t roundId, std::int32_t deviceId, const ProfilingRoundConfig& config);

    /// Stops Msprof after synchronization, records its data, and releases the round.
    aclptiResult FinishProfilingRound(
        std::size_t round, const ProfilingRoundConfig& config, aclError launchStatus, aclError syncResult,
        const std::function<aclptiResult()>& readSamplingOffset = {});

    /// Maps launch, synchronization, collection, recording, and release results to an ACL PTI status.
    aclptiResult ResolveProfilingRoundStatus(
        std::size_t round, aclError launchStatus, aclError synchronizeStatus, std::int32_t stopStatus,
        const data::ReplayResult& replayResult, aclptiResult releaseStatus) const;

    struct ReplayInvocation;
    aclptiResult ReplayRounds(const ReplayInvocation& invocation, const std::vector<ReplayRound>& rounds);
    aclptiResult ReplaySourceCounter(const ReplayInvocation& invocation, std::size_t firstRound);
    aclptiResult ReplayRoofline(const ReplayInvocation& invocation, std::size_t firstRound);
    aclptiResult ReplaySimtWarp(const ReplayInvocation& invocation);
    bool PrepareSamplingContext(const ReplayInvocation& invocation, ProfilingRoundConfig& config) const;
    aclptiResult SkipUnmappedSamplingRound(std::size_t round, const ProfilingRoundConfig& config);
    aclptiResult RecordWarmupFailure(std::size_t round, const ProfilingRoundConfig& config, aclptiResult status);
    aclptiResult ReplayProfilingRound(
        const ReplayInvocation& invocation, const ReplayRound& replayRound, std::size_t round);
    aclptiResult ReplayOverheadRound(
        const ReplayInvocation& invocation, const ReplayRound& replayRound, const ProfilingRoundConfig& config);
    aclptiResult RestoreReplayInputs(const ReplayInvocation& invocation, std::size_t round) const;
    aclptiResult LaunchProfilingRound(
        const ReplayInvocation& invocation, std::size_t round, const ProfilingRoundConfig& config,
        aclrtFuncHandle function, bool pcSampling, bool pipeline, bool samplingInstrumented);

    aclptiCacheControl cacheControl_ = ACLPTI_CACHE_CONTROL_NONE;
    // Logical section keys. Never replace these with the physical IDs of a particular device.
    std::vector<uint32_t> pmuEvents_;
    aclptiBlockResultMode blockResult_ = ACLPTI_BLOCK_RESULT_DISABLED;
    bool collectSourceCounter_ = false;
    bool collectPipeline_ = false;
    bool collectSimtWarp_ = false;
    bool collectPcSampling_ = false;
    bool collectRoofline_ = false;
    bool collectOverhead_ = false;
    data::ProfilingDataManager& dataManager_;
    bool managedSession_ = false;
};

} // namespace aclpti::profiling

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_RANGE_PROFILER_H

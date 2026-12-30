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
 * @file replay_runtime.h
 * @brief Owns replay memory and range-profiling state used by runtime API handlers.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_REPLAY_RUNTIME_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_REPLAY_RUNTIME_H

#include "range_profiler.h"
#include "replay_memory.h"
#include "binary_registry.h"
#include "acl_pti/initialization.h"

#include <atomic>
#include <mutex>
#include <optional>
#include <regex>
#include <shared_mutex>
#include <vector>
#include <utility>

namespace aclpti::profiling {

class ReplayRuntime {
public:
    /// Initializes the range profiler once while preserving its failure result.
    ReplayRuntime() = default;
    explicit ReplayRuntime(data::ProfilingDataManager& manager) : rangeProfiler_(manager) {}
    aclptiResult Initialize(
        data::ProfilingDataManager::BorrowedResultCallback onData = nullptr,
        MsprofRawDataCallback processorUploader = nullptr);
    aclptiResult ShutdownLocal();
    void ConfigureKernelCollection(
        const initialization::KernelCollectionConfig& config, initialization::KernelCollectedCallback onCollected);
    uint64_t KernelLaunchCount() const { return launchCount_.load(std::memory_order_relaxed); }

    /// Applies the requested profiling collection configuration.
    aclptiResult SetConfig(const aclptiRangeProfilerSetConfigParams* params);

    bool CollectSourceCounter() const { return rangeProfiler_.CollectSourceCounter(); }
    bool CollectPipeline() const { return rangeProfiler_.CollectPipeline(); }
    bool CollectPcSampling() const { return rangeProfiler_.CollectPcSampling(); }
    bool CollectRoofline() const { return rangeProfiler_.CollectRoofline(); }
    bool GetPmSamplingSnapshot(aclrtFuncHandle function, PmSamplingBinarySnapshot& snapshot)
    {
        return binaryRegistry_.GetPmSamplingSnapshot(function, snapshot);
    }
    bool CollectSimtWarp() const { return rangeProfiler_.CollectSimtWarp(); }
    bool CollectOverhead() const { return rangeProfiler_.CollectOverhead(); }
    bool GetInstrumentedTraceArgumentOffset(aclrtFuncHandle function, std::uint32_t& offset)
    {
        return binaryRegistry_.GetInstrumentedTraceArgumentOffset(function, offset);
    }
    /// Allocates the hidden GM buffer required by a SIMT PmSampling start probe.
    aclptiResult PreparePmSamplingProbeBuffer(aclrtFuncHandle function, void** buffer);
    aclptiResult RegisterBinary(
        const void* data, std::size_t size, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary);
    aclptiResult RegisterBinaryFromFile(const char* path, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary);
    aclptiResult RegisterBinaryFunction(aclrtBinHandle binary, const char* name, aclrtFuncHandle function);
    aclptiResult RegisterBinaryFunction(aclrtBinHandle binary, std::uint64_t entry, aclrtFuncHandle function);
    aclptiResult RegisterEnumeratedFunctions(
        aclrtBinHandle binary, const aclrtFuncHandle* functions, std::uint32_t count);
    aclptiResult RegisterSymbolFunction(aclrtFuncHandle function);
    aclptiResult PrepareBinaryUnload(aclrtBinHandle binary, BinaryRegistry::UnloadContext& context);
    aclptiResult CompleteBinaryUnload(BinaryRegistry::UnloadContext& context);

    aclptiResult StopStandaloneProfiling();

    aclError Submit(const std::function<aclError()>& operation);
    aclError Allocate(void** address, std::size_t size, const std::function<aclError(void**)>& allocate);
    aclError Free(void* address, aclrtFreeFunc release);
    aclError ResetDevice(std::int32_t deviceId, const std::function<aclError()>& reset);
    aclError Launch(initialization::KernelLaunchInfo launch, const ReplayLaunchFunction& launchFunction);

private:
    struct DeviceReplay {
        std::shared_timed_mutex submissions;
        std::mutex contextsMutex;
        std::map<aclrtContext, ReplayMemory> contexts;
        bool replayAvailable = true;
        bool allocationTrackingFailed = false;
    };

    DeviceReplay& GetDeviceReplay(std::int32_t deviceId);
    DeviceReplay* CurrentDeviceReplay(aclrtContext& context, std::int32_t& deviceId);
    bool SelectKernel(initialization::KernelLaunchInfo& launch);
    aclError RunIsolated(
        ReplayMemory& memory, aclrtFuncHandle originalFunction, const ReplayLaunchFunction& launchFunction,
        aclrtStream stream, aclptiResult& status);
    void ReleaseSnapshots();

    bool NeedsOriginalBinary() const { return CollectSourceCounter() || CollectRoofline() || CollectOverhead(); }
    bool NeedsBinaryRegistration() const;

    /// Reports whether new profiling work may be started.
    bool ProfilingAvailable() const;

    /// Stops profiling after a failed optional operation and preserves its root status.
    aclptiResult HandleProfilingResult(aclptiResult status);
    aclptiResult HandleBinaryResult(aclptiResult status);

    /// Frees launch-owned SIMT probe buffers after replay has completed.
    aclptiResult ReleasePmSamplingProbeBuffers();

    aclptiResult ReadPmSamplingOffset(aclrtFuncHandle function, std::uint64_t& offset);

    bool initialized_ = false;
    bool configured_ = false;
    std::atomic<bool> profilingAvailable_{true};
    initialization::KernelCollectedCallback onCollected_ = nullptr;
    initialization::KernelCollectionConfig kernelCollection_;
    std::optional<std::regex> kernelPattern_;
    std::mutex launchFilterMutex_;
    std::atomic<uint64_t> launchCount_{0};
    std::atomic<uint64_t> matchedLaunchCount_{0};
    std::atomic<uint64_t> kernelCount_{0};
    std::mutex replayMutex_;
    std::mutex devicesMutex_;
    std::map<std::int32_t, DeviceReplay> devices_;
    std::atomic<bool> deviceTrackingFailed_{false};
    std::mutex allocationOwnersMutex_;
    std::map<void*, std::pair<DeviceReplay*, aclrtContext>> allocationOwners_;
    BinaryRegistry binaryRegistry_;
    RangeProfiler rangeProfiler_;
    std::mutex probeBufferMutex_;
    std::vector<std::pair<aclrtFuncHandle, void*>> probeBuffers_;
};

/// Returns the process-wide replay runtime.
ReplayRuntime& GetReplayRuntime();
void BindReplayRuntime(ReplayRuntime* runtime) noexcept;

} // namespace aclpti::profiling

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_REPLAY_RUNTIME_H

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "npu_compute_log.h"
#include "acl_pti/initialization.h"
#include "replay_runtime.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>

namespace aclpti::profiling {
namespace {
constexpr std::size_t kPmSamplingProbeBufferBytes = 32;
constexpr int kDecimalBase = 10;
std::atomic<ReplayRuntime*> activeRuntime{nullptr};

void ReportStoppedReplay()
{
    constexpr char message[] = "Profiling has stopped. Only one kernel launch is supported per kernel replay session. "
                               "Profile each kernel launch separately.";
    ASCTOOL_ERROR(
        "[aclpti] npu-compute: %s code=%u", message,
        static_cast<unsigned>(static_cast<uint32_t>(ACLPTI_ERROR_PROFILING_FAILED)));
    if (std::fprintf(stderr, "[ERROR] npu-compute: %s\n", message) < 0) {
        ASCTOOL_WARNING("[aclpti] Failed to write the kernel replay diagnostic to stderr.");
    }
}
} // namespace

std::int32_t ReplayRuntime::ReadSourceCounterSyncTimeoutMs()
{
    const char* configuredValue = std::getenv("NPU_COMPUTE_SOURCE_COUNTER_SYNC_TIMEOUT_MS");
    if (configuredValue == nullptr) {
        return kDefaultSourceCounterSyncTimeoutMs;
    }
    const std::string configured(configuredValue);
    std::size_t parsedChars = 0;
    std::int64_t timeoutMs = 0;
    try {
        timeoutMs = std::stoll(configured, &parsedChars, kDecimalBase);
    } catch (...) {
        parsedChars = 0;
    }
    if (parsedChars != configured.size() || timeoutMs <= 0 || timeoutMs > std::numeric_limits<std::int32_t>::max()) {
        ASCTOOL_WARNING(
            "[aclpti] invalid NPU_COMPUTE_SOURCE_COUNTER_SYNC_TIMEOUT_MS: valueLength=%zu parsedChars=%zu "
            "parsedTimeoutMs=%lld expectedRangeMs=[1, %d]; using %d ms",
            configured.size(), parsedChars, static_cast<long long>(timeoutMs), std::numeric_limits<std::int32_t>::max(),
            kDefaultSourceCounterSyncTimeoutMs);
        return kDefaultSourceCounterSyncTimeoutMs;
    }
    return static_cast<std::int32_t>(timeoutMs);
}

aclptiResult ReplayRuntime::Initialize(
    data::ProfilingDataManager::BorrowedResultCallback onData, MsprofRawDataCallback processorUploader)
{
    if (initialized_) {
        ASCTOOL_DEBUG("[aclpti] replay runtime already initialized");
        return ACLPTI_SUCCESS;
    }
    const aclptiResult result = rangeProfiler_.Initialize(onData, processorUploader);
    if (result != ACLPTI_SUCCESS) {
        ASCTOOL_ERROR(
            "[aclpti] replay runtime initialization failed"
            " code=%u",
            static_cast<unsigned>(static_cast<uint32_t>(result)));
        return result;
    }
    initialized_ = true;
    managedSession_ = processorUploader != nullptr;
    ASCTOOL_DEBUG("[aclpti] replay runtime initialized");
    return ACLPTI_SUCCESS;
}

aclptiResult ReplayRuntime::SetConfig(const aclptiRangeProfilerSetConfigParams* params)
{
    if (params == nullptr ||
        (params->cacheControl != ACLPTI_CACHE_CONTROL_ALL && params->cacheControl != ACLPTI_CACHE_CONTROL_NONE)) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    const aclptiResult status = rangeProfiler_.SetConfig(params);
    if (status != ACLPTI_SUCCESS) {
        return status;
    }
    rangeProfiler_.SetCacheControl(params->cacheControl);
    if (CollectSourceCounter()) {
        sourceCounterSyncTimeoutMs_ = ReadSourceCounterSyncTimeoutMs();
    }
    return ACLPTI_SUCCESS;
}

aclptiResult ReplayRuntime::RegisterBinary(
    const void* data, std::size_t size, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary)
{
    if ((!CollectPipeline() && !CollectPcSampling() && !CollectSourceCounter() && !CollectRoofline() &&
         !CollectSimtWarp()) ||
        !ProfilingAvailable()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinary(
        data, size, options, binary, CollectPcSampling(), CollectPipeline(),
        CollectSourceCounter() || CollectRoofline(), CollectSimtWarp()));
}

aclptiResult ReplayRuntime::RegisterBinaryFromFile(
    const char* path, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary)
{
    if ((!CollectPipeline() && !CollectPcSampling() && !CollectSourceCounter() && !CollectRoofline() &&
         !CollectSimtWarp()) ||
        !ProfilingAvailable()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinaryFromFile(
        path, options, binary, CollectPcSampling(), CollectPipeline(), CollectSourceCounter() || CollectRoofline(),
        CollectSimtWarp()));
}

aclptiResult ReplayRuntime::RegisterBinaryFunction(aclrtBinHandle binary, const char* name, aclrtFuncHandle function)
{
    if ((!CollectPipeline() && !CollectPcSampling() && !CollectSourceCounter() && !CollectRoofline() &&
         !CollectSimtWarp()) ||
        !ProfilingAvailable()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinaryFunction(binary, name, function));
}

aclptiResult ReplayRuntime::RegisterBinaryFunction(aclrtBinHandle binary, std::uint64_t entry, aclrtFuncHandle function)
{
    if ((!CollectPipeline() && !CollectPcSampling() && !CollectSourceCounter() && !CollectRoofline() &&
         !CollectSimtWarp()) ||
        !ProfilingAvailable()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinaryFunction(binary, entry, function));
}

aclptiResult ReplayRuntime::RegisterSymbolFunction(aclrtFuncHandle function)
{
    if ((!CollectPipeline() && !CollectPcSampling() && !CollectSourceCounter() && !CollectRoofline() &&
         !CollectSimtWarp()) ||
        !ProfilingAvailable()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterSymbolFunction(
        function, CollectPcSampling(), CollectPipeline(), CollectSourceCounter() || CollectRoofline()));
}

aclptiResult ReplayRuntime::PrepareBinaryUnload(aclrtBinHandle binary, BinaryRegistry::UnloadContext& context)
{
    // Cleanup must remain available after profiling has stopped.
    return HandleProfilingResult(binaryRegistry_.PrepareBinaryUnload(binary, context));
}

aclptiResult ReplayRuntime::CompleteBinaryUnload(BinaryRegistry::UnloadContext& context)
{
    return HandleProfilingResult(binaryRegistry_.CompleteBinaryUnload(context));
}

aclptiResult ReplayRuntime::MirrorMalloc(
    void** devPtr, std::size_t size, aclrtMemMallocPolicy policy, aclrtApiId api, aclrtMallocConfig* cfg)
{
    if (!ProfilingAvailable()) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    return HandleProfilingResult(replayMemory_.MirrorMalloc(devPtr, size, policy, api, cfg));
}

aclptiResult ReplayRuntime::MirrorFree(void* devPtr) { return HandleProfilingResult(replayMemory_.MirrorFree(devPtr)); }

aclptiResult ReplayRuntime::MirrorMemcpy(
    void* destination, std::size_t destinationSize, const void* source, std::size_t count, aclrtMemcpyKind kind)
{
    if (count == 0 || (kind != ACL_MEMCPY_DEVICE_TO_DEVICE && kind != ACL_MEMCPY_HOST_TO_DEVICE)) {
        return ACLPTI_SUCCESS;
    }
    if (!ProfilingAvailable()) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    return HandleProfilingResult(replayMemory_.MirrorMemcpy(destination, destinationSize, source, count, kind));
}

aclptiResult ReplayRuntime::MirrorMemset(void* devPtr, std::size_t maxCount, std::int32_t value, std::size_t count)
{
    if (count == 0) {
        return ACLPTI_SUCCESS;
    }
    if (!ProfilingAvailable()) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    return HandleProfilingResult(replayMemory_.MirrorMemset(devPtr, maxCount, value, count));
}

aclptiResult ReplayRuntime::ReplayKernel(
    aclrtFuncHandle originalFunction, const ReplayLaunchFunction& launchFunction, aclrtStream stream)
{
    if (!ProfilingAvailable()) {
        ReportStoppedReplay();
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    const aclptiResult status = rangeProfiler_.ReplayKernel(
        replayMemory_, binaryRegistry_, originalFunction, launchFunction, stream,
        [this](aclrtFuncHandle function, std::uint64_t& offset) { return ReadPmSamplingOffset(function, offset); },
        [this](aclrtStream replayStream) { return SynchronizeSourceCounterStreamWithTimeout(replayStream); });
    // RangeProfiler captured the symbolization context before the final stream
    // synchronization. Release this binary's companions on the launch thread.
    auto collectionStatus = status;
    if (managedSession_ && status == ACLPTI_SUCCESS) {
        collectionStatus = binaryRegistry_.ReleaseReplayedCompanions(originalFunction);
    }
    // One original launch owns all rounds above and exactly one complete result publication.
    const aclptiResult shutdownStatus = StopProfiling(collectionStatus);
    ASCTOOL_DEBUG(
        "[aclpti] replay runtime result original=%p replay_status=%d shutdown_status=%d", originalFunction,
        static_cast<int>(status), static_cast<int>(shutdownStatus));
    if (status == ACLPTI_SUCCESS) {
        return shutdownStatus;
    }
    return status;
}

bool ReplayRuntime::IsSourceCounterStreamAbandoned(const void* stream) const
{
    std::lock_guard<std::mutex> lock(sourceCounterStreamMutex_);
    return sourceCounterStreamAbandoned_ && abandonedSourceCounterStream_ == stream;
}

aclError ReplayRuntime::SynchronizeSourceCounterStreamWithTimeout(aclrtStream stream)
{
    const auto synchronize = reinterpret_cast<aclrtSynchronizeStreamWithTimeoutFunc>(
        acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSynchronizeStreamWithTimeout));
    const aclError status =
        synchronize != nullptr ? synchronize(stream, sourceCounterSyncTimeoutMs_) : ACL_ERROR_FEATURE_UNSUPPORTED;
    std::lock_guard<std::mutex> lock(sourceCounterStreamMutex_);
    if (status != ACL_SUCCESS) {
        abandonedSourceCounterStream_ = stream;
        sourceCounterStreamAbandoned_ = true;
    } else if (abandonedSourceCounterStream_ == stream) {
        abandonedSourceCounterStream_ = nullptr;
        sourceCounterStreamAbandoned_ = false;
    }
    return status;
}

bool ReplayRuntime::ProfilingAvailable() const { return profilingAvailable_.load(std::memory_order_acquire); }

aclptiResult ReplayRuntime::HandleBinaryResult(aclptiResult status)
{
    if (CollectPipeline() || CollectPcSampling() || (CollectRoofline() && !CollectSourceCounter())) {
        return HandleProfilingResult(status);
    }
    if (status != ACLPTI_SUCCESS) {
        ASCTOOL_WARNING("[aclpti] original binary capture failed: status=%d", status);
    }
    return ACLPTI_SUCCESS;
}

aclptiResult ReplayRuntime::HandleProfilingResult(aclptiResult status)
{
    if (status != ACLPTI_SUCCESS) {
        (void)StopProfiling(status);
    }
    return status;
}

aclptiResult ReplayRuntime::PreparePmSamplingProbeBuffer(aclrtFuncHandle function, void** buffer)
{
    if (buffer == nullptr) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    *buffer = nullptr;
    if (!binaryRegistry_.NeedsPmSamplingProbeBuffer(function)) {
        return ACLPTI_SUCCESS;
    }
    const auto allocate = reinterpret_cast<aclrtMallocFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMalloc));
    if (allocate == nullptr) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    void* deviceBuffer = nullptr;
    if (allocate(&deviceBuffer, kPmSamplingProbeBufferBytes, ACL_MEM_MALLOC_NORMAL_ONLY) != ACL_SUCCESS ||
        deviceBuffer == nullptr) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    const auto initialize = reinterpret_cast<aclrtMemsetFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMemset));
    if (initialize == nullptr ||
        initialize(deviceBuffer, kPmSamplingProbeBufferBytes, 0, kPmSamplingProbeBufferBytes) != ACL_SUCCESS) {
        const auto release = reinterpret_cast<aclrtFreeFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFree));
        if (release != nullptr) {
            (void)release(deviceBuffer);
        }
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    try {
        std::lock_guard<std::mutex> lock(probeBufferMutex_);
        probeBuffers_.emplace_back(function, deviceBuffer);
    } catch (const std::bad_alloc&) {
        const auto release = reinterpret_cast<aclrtFreeFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFree));
        if (release != nullptr) {
            (void)release(deviceBuffer);
        }
        return ACLPTI_ERROR_OUT_OF_MEMORY;
    }
    *buffer = deviceBuffer;
    return ACLPTI_SUCCESS;
}

aclptiResult ReplayRuntime::ReadPmSamplingOffset(aclrtFuncHandle function, std::uint64_t& offset)
{
    const auto copy = reinterpret_cast<aclrtMemcpyFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMemcpy));
    if (copy == nullptr) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    std::lock_guard<std::mutex> lock(probeBufferMutex_);
    for (auto it = probeBuffers_.rbegin(); it != probeBuffers_.rend(); ++it) {
        if (it->first == function) {
            if (copy(&offset, sizeof(offset), it->second, sizeof(offset), ACL_MEMCPY_DEVICE_TO_HOST) != ACL_SUCCESS) {
                return ACLPTI_ERROR_PROFILING_FAILED;
            }
            ASCTOOL_DEBUG(
                "PmSampling probe offset function=%p pcOffset=0x%llx", function,
                static_cast<unsigned long long>(offset));
            return ACLPTI_SUCCESS;
        }
    }
    return ACLPTI_ERROR_PROFILING_FAILED;
}

aclptiResult ReplayRuntime::ReleasePmSamplingProbeBuffers()
{
    const auto release = reinterpret_cast<aclrtFreeFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFree));
    if (release == nullptr) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    std::vector<std::pair<aclrtFuncHandle, void*>> buffers;
    {
        std::lock_guard<std::mutex> lock(probeBufferMutex_);
        buffers.swap(probeBuffers_);
    }
    aclptiResult result = ACLPTI_SUCCESS;
    for (const auto& buffer : buffers) {
        if (release(buffer.second) != ACL_SUCCESS && result == ACLPTI_SUCCESS) {
            result = ACLPTI_ERROR_PROFILING_FAILED;
        }
    }
    return result;
}

aclptiResult ReplayRuntime::StopProfiling(aclptiResult reason)
{
    bool expected = true;
    if (!profilingAvailable_.compare_exchange_strong(
            expected, false, std::memory_order_acq_rel, std::memory_order_acquire)) {
        return ACLPTI_SUCCESS;
    }
    try {
        const aclptiResult shutdownStatus = rangeProfiler_.Shutdown();
        const aclptiResult bufferStatus = ReleasePmSamplingProbeBuffers();
        const auto result = shutdownStatus != ACLPTI_SUCCESS ? shutdownStatus : bufferStatus;
        initialization::NoteKernelCompletion(reason == ACLPTI_SUCCESS ? result : reason);
        return result;
    } catch (const std::bad_alloc&) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=profiling_shutdown status=%d"
            " code=%u",
            ACLPTI_ERROR_OUT_OF_MEMORY, static_cast<unsigned>(static_cast<uint32_t>(ACLPTI_ERROR_OUT_OF_MEMORY)));
        initialization::NoteKernelCompletion(ACLPTI_ERROR_OUT_OF_MEMORY);
        return ACLPTI_ERROR_OUT_OF_MEMORY;
    }
}

aclptiResult ReplayRuntime::ShutdownLocal()
{
    profilingAvailable_.store(false, std::memory_order_release);
    return rangeProfiler_.Shutdown();
}

ReplayRuntime& GetReplayRuntime()
{
    if (auto* runtime = activeRuntime.load(std::memory_order_acquire)) {
        return *runtime;
    }
    static ReplayRuntime standaloneRuntime;
    return standaloneRuntime;
}

void BindReplayRuntime(ReplayRuntime* runtime) noexcept { activeRuntime.store(runtime, std::memory_order_release); }

} // namespace aclpti::profiling

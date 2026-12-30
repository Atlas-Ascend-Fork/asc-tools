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
#include "npubit_companion_binaries.h"
#include "replay_runtime.h"

#include <cstddef>
#include <cstdint>
#include <array>
#include <cstring>
#include <new>
#include <string>
#include <string_view>

namespace aclpti::profiling {
namespace {
constexpr std::size_t kPmSamplingProbeBufferBytes = 32;
constexpr std::size_t kFunctionNameCapacity = 4096;
constexpr std::int32_t kReplayCleanupTimeoutMs = 1000;
std::atomic<ReplayRuntime*> activeRuntime{nullptr};
} // namespace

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
    configured_ = true;
    return ACLPTI_SUCCESS;
}

void ReplayRuntime::ConfigureKernelCollection(
    const initialization::KernelCollectionConfig& config, initialization::KernelCollectedCallback onCollected)
{
    kernelCollection_ = config;
    constexpr std::string_view regexPrefix = "regex:";
    if (config.kernelName.compare(0, regexPrefix.size(), regexPrefix) == 0) {
        kernelPattern_.emplace(config.kernelName.substr(regexPrefix.size()));
    }
    onCollected_ = onCollected;
}

bool ReplayRuntime::SelectKernel(initialization::KernelLaunchInfo& launch)
{
    std::lock_guard<std::mutex> lock(launchFilterMutex_);
    launch.launchId = launchCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    std::array<char, kFunctionNameCapacity> name{};
    if (aclrtGetFunctionName(launch.function, name.size(), name.data()) == ACL_SUCCESS) {
        launch.name.assign(name.data(), strnlen(name.data(), name.size()));
    } else if (!kernelCollection_.kernelName.empty()) {
        ASCTOOL_WARNING(
            "[aclpti] runtime kernel name unavailable for launch %llu",
            static_cast<unsigned long long>(launch.launchId));
        return false;
    }
    if (kernelPattern_ ? !std::regex_match(launch.name, *kernelPattern_) :
                         !kernelCollection_.kernelName.empty() && launch.name != kernelCollection_.kernelName) {
        return false;
    }
    const uint64_t matchedLaunchId = matchedLaunchCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (matchedLaunchId <= kernelCollection_.launchSkip ||
        (kernelCollection_.launchCount != 0 &&
         matchedLaunchId - kernelCollection_.launchSkip > kernelCollection_.launchCount)) {
        return false;
    }
    launch.kernelId = kernelCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    return true;
}

aclptiResult ReplayRuntime::RegisterBinary(
    const void* data, std::size_t size, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary)
{
    if (!NeedsBinaryRegistration()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinary(
        data, size, options, binary, CollectPcSampling(), CollectPipeline(), NeedsOriginalBinary(), CollectSimtWarp()));
}

aclptiResult ReplayRuntime::RegisterBinaryFromFile(
    const char* path, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary)
{
    if (!NeedsBinaryRegistration()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinaryFromFile(
        path, options, binary, CollectPcSampling(), CollectPipeline(), NeedsOriginalBinary(), CollectSimtWarp()));
}

aclptiResult ReplayRuntime::RegisterBinaryFunction(aclrtBinHandle binary, const char* name, aclrtFuncHandle function)
{
    if (!NeedsBinaryRegistration()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinaryFunction(binary, name, function));
}

aclptiResult ReplayRuntime::RegisterBinaryFunction(aclrtBinHandle binary, std::uint64_t entry, aclrtFuncHandle function)
{
    if (!NeedsBinaryRegistration()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterBinaryFunction(binary, entry, function));
}

aclptiResult ReplayRuntime::RegisterEnumeratedFunctions(
    aclrtBinHandle binary, const aclrtFuncHandle* functions, std::uint32_t count)
{
    if (!NeedsBinaryRegistration()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterEnumeratedFunctions(binary, functions, count));
}

aclptiResult ReplayRuntime::RegisterSymbolFunction(aclrtFuncHandle function)
{
    if (!NeedsBinaryRegistration()) {
        return ACLPTI_SUCCESS;
    }
    return HandleBinaryResult(binaryRegistry_.RegisterSymbolFunction(
        function, CollectPcSampling(), CollectPipeline(), NeedsOriginalBinary()));
}

bool ReplayRuntime::NeedsBinaryRegistration() const
{
    return ProfilingAvailable() &&
           (CollectPipeline() || CollectPcSampling() || NeedsOriginalBinary() || CollectSimtWarp());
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

ReplayRuntime::DeviceReplay& ReplayRuntime::GetDeviceReplay(std::int32_t deviceId)
{
    std::lock_guard<std::mutex> lock(devicesMutex_);
    try {
        return devices_[deviceId];
    } catch (const std::bad_alloc&) {
        deviceTrackingFailed_ = true;
        throw;
    }
}

ReplayRuntime::DeviceReplay* ReplayRuntime::CurrentDeviceReplay(aclrtContext& context, std::int32_t& deviceId)
{
    if (aclrtGetCurrentContext(&context) != ACL_SUCCESS || aclrtGetDevice(&deviceId) != ACL_SUCCESS) {
        return nullptr;
    }
    return &GetDeviceReplay(deviceId);
}

aclError ReplayRuntime::Submit(const std::function<aclError()>& operation)
{
    std::shared_lock<std::shared_timed_mutex> access;
    try {
        aclrtContext context = nullptr;
        std::int32_t deviceId = -1;
        if (auto* device = CurrentDeviceReplay(context, deviceId)) {
            access = std::shared_lock<std::shared_timed_mutex>(device->submissions);
            std::lock_guard<std::mutex> lock(device->contextsMutex);
            device->contexts.try_emplace(context);
        }
    } catch (const std::bad_alloc&) {
        (void)StopStandaloneProfiling();
    }
    return operation();
}

aclError ReplayRuntime::Allocate(void** address, std::size_t size, const std::function<aclError(void**)>& allocate)
{
    aclrtContext context = nullptr;
    std::int32_t deviceId = -1;
    DeviceReplay* device = nullptr;
    try {
        device = CurrentDeviceReplay(context, deviceId);
    } catch (const std::bad_alloc&) {
        const auto status = allocate(address);
        ASCTOOL_WARNING("[aclpti] replay device metadata allocation failed device=%d", deviceId);
        (void)StopStandaloneProfiling();
        return status;
    }
    if (device == nullptr) {
        return allocate(address);
    }
    aclError status;
    {
        std::shared_lock<std::shared_timed_mutex> access(device->submissions);
        std::lock_guard<std::mutex> allocations(device->contextsMutex);
        status = allocate(address);
        if (status != ACL_SUCCESS || *address == nullptr) {
            return status;
        }
        try {
            auto& memory = device->contexts[context];
            {
                std::lock_guard<std::mutex> owners(allocationOwnersMutex_);
                allocationOwners_.insert_or_assign(*address, std::make_pair(device, context));
            }
            memory.Track(*address, size, allocate);
            return status;
        } catch (const std::bad_alloc&) {
            device->allocationTrackingFailed = true;
        }
    }
    ASCTOOL_WARNING("[aclpti] snapshot metadata allocation failed address=%p size=%zu", *address, size);
    (void)StopStandaloneProfiling();
    return status;
}

aclError ReplayRuntime::Free(void* address, aclrtFreeFunc release)
{
    std::pair<DeviceReplay*, aclrtContext> owner{};
    {
        std::lock_guard<std::mutex> owners(allocationOwnersMutex_);
        const auto entry = allocationOwners_.find(address);
        if (entry != allocationOwners_.end()) {
            owner = entry->second;
        }
    }
    if (owner.first == nullptr) {
        return Submit([&] { return release(address); });
    }
    auto& device = *owner.first;
    std::shared_lock<std::shared_timed_mutex> access(device.submissions);
    std::lock_guard<std::mutex> allocations(device.contextsMutex);
    const auto status = release(address);
    if (status == ACL_SUCCESS) {
        const auto memory = device.contexts.find(owner.second);
        if (memory != device.contexts.end()) {
            memory->second.Release(address);
        }
        std::lock_guard<std::mutex> owners(allocationOwnersMutex_);
        const auto entry = allocationOwners_.find(address);
        if (entry != allocationOwners_.end() && entry->second == owner) {
            allocationOwners_.erase(entry);
        }
    }
    return status;
}

aclError ReplayRuntime::ResetDevice(std::int32_t deviceId, const std::function<aclError()>& reset)
{
    auto& device = GetDeviceReplay(deviceId);
    std::unique_lock<std::shared_timed_mutex> access(device.submissions);
    const aclError status = reset();
    std::uint32_t flags = 0;
    std::int32_t active = 0;
    if (status == ACL_SUCCESS && aclrtGetPrimaryCtxState(deviceId, &flags, &active) == ACL_SUCCESS && active == 0) {
        std::lock_guard<std::mutex> owners(allocationOwnersMutex_);
        for (auto entry = allocationOwners_.begin(); entry != allocationOwners_.end();) {
            entry = entry->second.first == &device ? allocationOwners_.erase(entry) : std::next(entry);
        }
        device.contexts.clear();
        device.replayAvailable = true;
        device.allocationTrackingFailed = false;
    }
    return status;
}

aclError ReplayRuntime::Launch(initialization::KernelLaunchInfo launch, const ReplayLaunchFunction& launchFunction)
{
    const auto forward = [&] { return launchFunction(launch.function, false); };
    if (!configured_ || !ProfilingAvailable() || (onCollected_ != nullptr && !SelectKernel(launch))) {
        return Submit(forward);
    }
    std::unique_lock<std::mutex> profiling(replayMutex_, std::defer_lock);
    if (onCollected_ != nullptr) {
        profiling.lock();
    } else if (!profiling.try_lock() || !ProfilingAvailable()) {
        return Submit(forward);
    }
    aclrtContext context = nullptr;
    auto* device = deviceTrackingFailed_ ? nullptr : CurrentDeviceReplay(context, launch.deviceId);
    if (device != nullptr) {
        std::unique_lock<std::shared_timed_mutex> access(device->submissions, std::defer_lock);
        access.lock();
        const auto synchronizeDevice = reinterpret_cast<aclrtSynchronizeDeviceFunc>(
            acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSynchronizeDevice));
        if (device->replayAvailable && !deviceTrackingFailed_ && !device->allocationTrackingFailed) {
            auto& memory = device->contexts[context];
            if (device->contexts.size() == 1 && synchronizeDevice != nullptr && synchronizeDevice() == ACL_SUCCESS &&
                memory.CaptureBefore() == ACLPTI_SUCCESS) {
                aclptiResult status = ACLPTI_SUCCESS;
                const aclError business = RunIsolated(memory, launch.function, launchFunction, launch.stream, status);
                if (onCollected_ != nullptr) {
                    if (status == ACLPTI_ERROR_RESULT_UNRELIABLE && business != ACL_SUCCESS) {
                        device->replayAvailable = false;
                        binaryRegistry_.RetainActiveCompanions(launch.function);
                        std::lock_guard<std::mutex> lock(probeBufferMutex_);
                        probeBuffers_.clear();
                    } else {
                        const auto probeStatus = ReleasePmSamplingProbeBuffers();
                        if (status == ACLPTI_SUCCESS) {
                            status = probeStatus;
                        }
                    }
                    access.unlock();
                    const auto publishStatus = rangeProfiler_.PublishKernelResult();
                    onCollected_(launch, status == ACLPTI_SUCCESS ? publishStatus : status);
                    return business;
                }
                const auto shutdownStatus = StopStandaloneProfiling();
                if (business != ACL_SUCCESS) {
                    return business;
                }
                if (status == ACLPTI_ERROR_RESULT_UNRELIABLE) {
                    return ACL_ERROR_INTERNAL_ERROR;
                }
                return status == ACLPTI_SUCCESS && shutdownStatus == ACLPTI_SUCCESS ? ACL_SUCCESS :
                                                                                      ACL_ERROR_PROFILING_FAILURE;
            }
        }
    }
    ASCTOOL_WARNING("[aclpti] kernel replay skipped: input snapshot unavailable stream=%p", launch.stream);
    if (onCollected_ == nullptr) {
        (void)StopStandaloneProfiling();
        profiling.unlock();
        return Submit(forward);
    }
    onCollected_(launch, ACLPTI_ERROR_PROFILING_FAILED);
    profiling.unlock();
    return Submit(forward);
}

aclError ReplayRuntime::RunIsolated(
    ReplayMemory& memory, aclrtFuncHandle originalFunction, const ReplayLaunchFunction& launchFunction,
    aclrtStream stream, aclptiResult& status)
{
    const auto synchronize =
        reinterpret_cast<aclrtSynchronizeStreamFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSynchronizeStream));
    const aclError launchStatus = launchFunction(originalFunction, false);
    if (launchStatus != ACL_SUCCESS) {
        status = ACLPTI_ERROR_PROFILING_FAILED;
        return launchStatus;
    }
    const aclError syncStatus = synchronize == nullptr ? ACL_ERROR_INTERNAL_ERROR : synchronize(stream);
    if (syncStatus != ACL_SUCCESS) {
        ASCTOOL_ERROR("[aclpti] original launch synchronization failed stream=%p status=%d", stream, syncStatus);
        status = ACLPTI_ERROR_PROFILING_FAILED;
        return syncStatus;
    }
    NpubitCompanionBinaries companions;
    status = rangeProfiler_.ReplayKernel(
        memory, binaryRegistry_, originalFunction, launchFunction, stream,
        [this](aclrtFuncHandle function, std::uint64_t& offset) { return ReadPmSamplingOffset(function, offset); },
        [synchronize](aclrtStream replayStream) {
            return synchronize == nullptr ? ACL_ERROR_INTERNAL_ERROR : synchronize(replayStream);
        },
        true, onCollected_ != nullptr ? &companions : nullptr);
    if (status == ACLPTI_ERROR_RESULT_UNRELIABLE ||
        (status != ACLPTI_SUCCESS && (!memory.Empty() || !companions.Empty()))) {
        const auto wait = reinterpret_cast<aclrtSynchronizeStreamWithTimeoutFunc>(
            acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSynchronizeStreamWithTimeout));
        const aclError completion =
            wait != nullptr ? wait(stream, kReplayCleanupTimeoutMs) : ACL_ERROR_FEATURE_UNSUPPORTED;
        if (completion != ACL_SUCCESS) {
            status = ACLPTI_ERROR_RESULT_UNRELIABLE;
            return completion;
        }
    }
    const auto unloaded = companions.Unload();
    if (status == ACLPTI_SUCCESS) {
        status = unloaded;
    }
    return ACL_SUCCESS;
}

bool ReplayRuntime::ProfilingAvailable() const { return profilingAvailable_.load(std::memory_order_acquire); }

aclptiResult ReplayRuntime::HandleBinaryResult(aclptiResult status)
{
    if (onCollected_ == nullptr &&
        (CollectPipeline() || CollectPcSampling() || (CollectRoofline() && !CollectSourceCounter()))) {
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
        (void)StopStandaloneProfiling();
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
            const aclError copyStatus =
                copy(&offset, sizeof(offset), it->second, sizeof(offset), ACL_MEMCPY_DEVICE_TO_HOST);
            if (copyStatus != ACL_SUCCESS) {
                ASCTOOL_ERROR(
                    "[aclpti] error operation=read_pm_sampling_probe_offset api=aclrtMemcpy function=%p status=%d"
                    " code=%u",
                    function, copyStatus, static_cast<unsigned>(static_cast<std::uint32_t>(copyStatus)));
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

aclptiResult ReplayRuntime::StopStandaloneProfiling()
{
    if (onCollected_ != nullptr) {
        return ACLPTI_SUCCESS;
    }
    bool expected = true;
    if (!profilingAvailable_.compare_exchange_strong(
            expected, false, std::memory_order_acq_rel, std::memory_order_acquire)) {
        return ACLPTI_SUCCESS;
    }
    try {
        const aclptiResult shutdownStatus = rangeProfiler_.Shutdown();
        const aclptiResult bufferStatus = ReleasePmSamplingProbeBuffers();
        return shutdownStatus != ACLPTI_SUCCESS ? shutdownStatus : bufferStatus;
    } catch (const std::bad_alloc&) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=profiling_shutdown status=%d"
            " code=%u",
            ACLPTI_ERROR_OUT_OF_MEMORY, static_cast<unsigned>(static_cast<uint32_t>(ACLPTI_ERROR_OUT_OF_MEMORY)));
        return ACLPTI_ERROR_OUT_OF_MEMORY;
    }
}

aclptiResult ReplayRuntime::ShutdownLocal()
{
    profilingAvailable_.store(false, std::memory_order_release);
    ReleaseSnapshots();
    const auto result = rangeProfiler_.Shutdown();
    const auto released = binaryRegistry_.ReleaseAllCompanions();
    return result == ACLPTI_SUCCESS ? released : result;
}

void ReplayRuntime::ReleaseSnapshots()
{
    aclrtContext previous = nullptr;
    (void)aclrtGetCurrentContext(&previous);
    aclrtContext current = previous;
    for (auto& device : devices_) {
        if (!device.second.replayAvailable) {
            continue;
        }
        for (auto& [context, memory] : device.second.contexts) {
            if (memory.Empty()) {
                continue;
            }
            if (current != context && aclrtSetCurrentContext(context) != ACL_SUCCESS) {
                continue;
            }
            current = context;
            memory.ReleaseAll();
        }
    }
    if (previous != nullptr && previous != current) {
        (void)aclrtSetCurrentContext(previous);
    }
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

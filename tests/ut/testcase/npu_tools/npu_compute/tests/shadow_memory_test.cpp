/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "isolated_gtest.h"

#include "aclpti/aclpti.h"
#include "acl_pti/initialization.h"
#include "acl_pti/profiling/npubit_companion_binaries.h"
#include "injection/runtime_stub_api.h"
#include "profiling/prof_api.h"

#include <acl/acl_platform.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct KernelArgs {
    uint8_t* values;
    std::size_t count;
};

std::size_t gLaunchCalls = 0;
std::size_t gStartCalls = 0;
std::size_t gAllocationCalls = 0;
std::size_t gFreeCalls = 0;
std::size_t gDeviceCopyCalls = 0;
std::size_t gFailedAllocation = 0;
std::vector<std::array<uint8_t, 2>> gInputs;
std::function<aclError()> gPendingCopy;
std::vector<std::pair<aclpti::initialization::KernelLaunchInfo, aclptiResult>> gCollected;
thread_local bool gHasContext = true;
const aclrtBinaryLoadOptions* gLastCompanionOptions = nullptr;

aclError LoadCompanionImage(
    const void* image, std::size_t, const aclrtBinaryLoadOptions* options, aclrtBinHandle* binary)
{
    gLastCompanionOptions = options;
    *binary = const_cast<void*>(image);
    return ACL_SUCCESS;
}

constexpr std::size_t kCleanerWorkspaceBytes = 512ULL * 1024ULL * 1024ULL;
std::uint8_t g_workspace = 0;
std::size_t g_cleaner_launches = 0;

aclError CleanerDeviceInfo(uint32_t, aclrtDevAttr attr, int64_t* value)
{
    if (value == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    if (attr == ACL_DEV_ATTR_NPU_ARCH) {
        *value = DAV_3510;
    } else if (attr == ACL_DEV_ATTR_VECTOR_CORE_NUM) {
        *value = 72;
    } else {
        return ACL_ERROR_INVALID_PARAM;
    }
    return ACL_SUCCESS;
}

aclError LaunchCleaner(void*, uint32_t, aclrtStream, aclrtLaunchKernelCfg*, void**)
{
    ++g_cleaner_launches;
    return ACL_SUCCESS;
}

int RealMalloc(void** pointer, std::size_t size, aclrtMemMallocPolicy)
{
    if (++gAllocationCalls == gFailedAllocation) {
        return ACL_ERROR_BAD_ALLOC;
    }
    *pointer = size == kCleanerWorkspaceBytes ? static_cast<void*>(&g_workspace) : std::malloc(size);
    return *pointer == nullptr ? -1 : 0;
}

int RealFree(void* pointer)
{
    ++gFreeCalls;
    if (pointer != &g_workspace) {
        std::free(pointer);
    }
    return 0;
}

int RealMemcpy(
    void* destination, std::size_t destinationSize, const void* source, std::size_t count, aclrtMemcpyKind kind)
{
    if (destination == nullptr || source == nullptr || count > destinationSize) {
        return -1;
    }
    if (kind == ACL_MEMCPY_DEVICE_TO_DEVICE) {
        ++gDeviceCopyCalls;
    }
    std::memmove(destination, source, count);
    return 0;
}

aclError QueueCopy(
    void* destination, std::size_t destinationSize, const void* source, std::size_t count, aclrtMemcpyKind kind,
    aclrtStream)
{
    gPendingCopy = [=] { return RealMemcpy(destination, destinationSize, source, count, kind); };
    return ACL_SUCCESS;
}

aclError DrainDevice()
{
    auto pending = std::exchange(gPendingCopy, {});
    return pending ? pending() : ACL_SUCCESS;
}

int RealMemset(void* destination, std::size_t destinationSize, int value, std::size_t count)
{
    if (destination == nullptr || count > destinationSize) {
        return -1;
    }
    std::memset(destination, value, count);
    return 0;
}

int RealLaunch(void*, uint32_t, const void* argsData, std::size_t argsSize, void*)
{
    ++gLaunchCalls;
    if (argsData == nullptr || argsSize != sizeof(KernelArgs)) {
        return -1;
    }
    const auto* args = static_cast<const KernelArgs*>(argsData);
    const uint8_t second = args->count == 2 ? args->values[1] : 0;
    gInputs.push_back({args->values[0], second});
    for (std::size_t index = 0; index < args->count; ++index) {
        args->values[index] += static_cast<uint8_t>(gLaunchCalls);
    }
    return 0;
}

int RealSynchronize(void*) { return 0; }
int ProfilerStart(uint32_t, const void*, uint32_t length)
{
    ++gStartCalls;
    return length == sizeof(MsprofConfig) ? 0 : -1;
}
int ProfilerStop(uint32_t, const void*, uint32_t length) { return length == sizeof(MsprofConfig) ? 0 : -1; }
int RegisterRawData(uint32_t, MsprofRawDataCallback callback) { return callback == nullptr ? -1 : 0; }

} // namespace

extern "C" aclError aclrtGetCurrentContext(aclrtContext* context)
{
    static int contextToken;
    if (!gHasContext) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *context = &contextToken;
    return ACL_SUCCESS;
}

std::int32_t MsprofStart(uint32_t dataType, const void* config, uint32_t length)
{
    return ProfilerStart(dataType, config, length);
}

std::int32_t MsprofStop(uint32_t dataType, const void* config, uint32_t length)
{
    return ProfilerStop(dataType, config, length);
}

std::int32_t MsprofRegisterDataCallback(uint32_t type, void* function)
{
    return RegisterRawData(type, reinterpret_cast<MsprofRawDataCallback>(function));
}

class NpuComputeShadowMemory : public testing::TestWithParam<bool> {};

TEST_P(NpuComputeShadowMemory, SnapshotsInputsAndKeepsLastReplayOutput)
{
    NPU_COMPUTE_ISOLATE_TEST();
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtGetDeviceInfo", &CleanerDeviceInfo), 0);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtLaunchKernelWithArgsArray", &LaunchCleaner), 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMalloc", &RealMalloc) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtFree", &RealFree) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMemcpy", &RealMemcpy) == 0);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMemcpyAsync", &QueueCopy), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeDevice", &DrainDevice), ACL_SUCCESS);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMemset", &RealMemset) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtLaunchKernel", &RealLaunch) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtSynchronizeStream", &RealSynchronize) == 0);
    aclptiSubscribeHandle subscriber = nullptr;
    ASSERT_TRUE(aclptiSubscribe(&subscriber, nullptr, nullptr, nullptr) == ACLPTI_SUCCESS);
    ASSERT_TRUE(aclrtSetDevice(0) == ACL_SUCCESS);
    const char* sections[] = {"PipeUtilization", "ResourceConflictRatio"};
    aclptiRangeProfilerSetConfigParams config{sections, 2};
    config.cacheControl = GetParam() ? ACLPTI_CACHE_CONTROL_NONE : ACLPTI_CACHE_CONTROL_ALL;
    ASSERT_TRUE(aclptiRangeProfilerSetConfig(&config) == ACLPTI_SUCCESS);

    void* source = nullptr;
    void* destination = nullptr;
    ASSERT_TRUE(aclrtMalloc(&source, 4, ACL_MEM_MALLOC_HUGE_FIRST) == 0);
    ASSERT_TRUE(aclrtMalloc(&destination, 4, ACL_MEM_MALLOC_HUGE_FIRST) == 0);
    EXPECT_EQ(gAllocationCalls, 4U);
    const std::array<uint8_t, 4> sourceData{1, 2, 3, 4};
    ASSERT_TRUE(aclrtMemcpy(source, 4, sourceData.data(), sourceData.size(), ACL_MEMCPY_HOST_TO_DEVICE) == 0);
    ASSERT_TRUE(aclrtMemset(destination, 4, 0, 4) == 0);
    ASSERT_TRUE(
        aclrtMemcpy(
            static_cast<uint8_t*>(destination) + 2, 2, static_cast<uint8_t*>(source) + 1, 2,
            ACL_MEMCPY_DEVICE_TO_DEVICE) == 0);
    const std::array<uint8_t, 2> updatedData{6, 7};
    int producerStream = 0;
    int kernelStream = 0;
    KernelArgs offsetArgs{static_cast<uint8_t*>(destination) + 2, 2};
    ASSERT_EQ(
        aclrtMemcpyAsync(offsetArgs.values, 2, updatedData.data(), 2, ACL_MEMCPY_HOST_TO_DEVICE, &producerStream),
        ACL_SUCCESS);
    const auto copiesBeforeLaunch = gDeviceCopyCalls;
    ASSERT_EQ(aclrtLaunchKernel(nullptr, 1, &offsetArgs, sizeof(offsetArgs), &kernelStream), ACL_SUCCESS);
    EXPECT_FALSE(gPendingCopy);
    ASSERT_EQ(g_cleaner_launches, GetParam() ? 0U : 3U);
    ASSERT_EQ(gLaunchCalls, 4U);
    ASSERT_TRUE((gInputs == std::vector<std::array<uint8_t, 2>>{{6, 7}, {6, 7}, {6, 7}, {6, 7}}));
    const auto expectedAllocations = GetParam() ? 4U : 5U;
    EXPECT_EQ(gAllocationCalls, expectedAllocations);
    EXPECT_EQ(gDeviceCopyCalls - copiesBeforeLaunch, 8U);
    EXPECT_EQ(offsetArgs.values[0], 10);
    EXPECT_EQ(offsetArgs.values[1], 11);
    ASSERT_TRUE(aclrtFree(source) == 0);
    ASSERT_TRUE(aclrtFree(destination) == 0);
    EXPECT_EQ(gFreeCalls, expectedAllocations);
}

TEST(NpuComputeShadowMemory, ForwardsBusinessWhenSnapshotAllocationFails)
{
    NPU_COMPUTE_ISOLATE_TEST();
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMalloc", &RealMalloc), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtFree", &RealFree), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtLaunchKernel", &RealLaunch), ACL_SUCCESS);
    aclptiSubscribeHandle subscriber = nullptr;
    ASSERT_EQ(aclptiSubscribe(&subscriber, nullptr, nullptr, nullptr), ACLPTI_SUCCESS);
    ASSERT_EQ(aclrtSetDevice(0), ACL_SUCCESS);
    const char* sections[] = {"PipeUtilization"};
    aclptiRangeProfilerSetConfigParams config{sections, 1};
    ASSERT_EQ(aclptiRangeProfilerSetConfig(&config), ACLPTI_SUCCESS);

    gFailedAllocation = 2;
    void* address = nullptr;
    ASSERT_EQ(aclrtMalloc(&address, 1, ACL_MEM_MALLOC_HUGE_FIRST), ACL_SUCCESS);
    EXPECT_EQ(gFreeCalls, 0U);
    KernelArgs args{static_cast<uint8_t*>(address), 1};
    args.values[0] = 5;
    EXPECT_EQ(aclrtLaunchKernel(nullptr, 1, &args, sizeof(args), nullptr), ACL_SUCCESS);
    EXPECT_EQ(gLaunchCalls, 1U);
    EXPECT_EQ(gStartCalls, 0U);
    EXPECT_EQ(args.values[0], 6);
    EXPECT_EQ(aclrtFree(address), ACL_SUCCESS);
    EXPECT_EQ(gFreeCalls, 1U);
}

TEST(NpuComputeShadowMemory, ForwardsBusinessWhenDeviceDrainFails)
{
    NPU_COMPUTE_ISOLATE_TEST();
    const auto drainFailure = +[]() -> aclError { return ACL_ERROR_RT_STREAM_SYNC_TIMEOUT; };
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeDevice", drainFailure), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtLaunchKernel", &RealLaunch), ACL_SUCCESS);
    aclptiSubscribeHandle subscriber = nullptr;
    ASSERT_EQ(aclptiSubscribe(&subscriber, nullptr, nullptr, nullptr), ACLPTI_SUCCESS);
    ASSERT_EQ(aclrtSetDevice(0), ACL_SUCCESS);
    const char* sections[] = {"PipeUtilization"};
    aclptiRangeProfilerSetConfigParams config{sections, 1};
    ASSERT_EQ(aclptiRangeProfilerSetConfig(&config), ACLPTI_SUCCESS);

    uint8_t value = 5;
    KernelArgs args{&value, 1};
    EXPECT_EQ(aclrtLaunchKernel(nullptr, 1, &args, sizeof(args), nullptr), ACL_SUCCESS);
    EXPECT_EQ(gLaunchCalls, 1U);
    EXPECT_EQ(gStartCalls, 0U);
    EXPECT_EQ(value, 6);
}

TEST(NpuComputeShadowMemory, CountsBusinessLaunchesAndContinuesAfterFailedMatch)
{
    NPU_COMPUTE_ISOLATE_TEST();
    const auto getName = +[](aclrtFuncHandle function, uint32_t size, char* name) -> aclError {
        const char* registered = function == nullptr ? "AddCustom_hash_2" : "AddCustom_hash_1_suffix";
        return static_cast<uint32_t>(std::snprintf(name, size, "%s", registered)) < size ? ACL_SUCCESS :
                                                                                           ACL_ERROR_INVALID_PARAM;
    };
    const auto drain = +[]() -> aclError {
        static size_t attempts = 0;
        return ++attempts == 1 ? ACL_ERROR_RT_STREAM_SYNC_TIMEOUT : ACL_SUCCESS;
    };
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtGetFunctionName", getName), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeDevice", drain), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMalloc", &RealMalloc), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtFree", &RealFree), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMemcpy", &RealMemcpy), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtLaunchKernel", &RealLaunch), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeStream", &RealSynchronize), ACL_SUCCESS);
    using namespace aclpti::initialization;
    ASSERT_EQ(
        PrepareKernelCollection(
            {1, 7, "regex:AddCustom_hash_[12]"}, +[](const aclptiProfilingDataResult&) {},
            +[](const KernelLaunchInfo& launch, aclptiResult result) noexcept {
                gCollected.emplace_back(launch, result);
            }),
        ACLPTI_SUCCESS);
    ASSERT_EQ(aclrtSetDevice(0), ACL_SUCCESS);
    const char* sections[] = {"PipeUtilization"};
    aclptiRangeProfilerSetConfigParams config{sections, 1};
    ASSERT_EQ(aclptiRangeProfilerSetConfig(&config), ACLPTI_SUCCESS);
    ActivateProcessorSession();

    void* allocation = nullptr;
    ASSERT_EQ(aclrtMalloc(&allocation, 1, ACL_MEM_MALLOC_HUGE_FIRST), ACL_SUCCESS);
    KernelArgs args{static_cast<uint8_t*>(allocation), 1};
    args.values[0] = 10;
    int otherFunction = 0;
    for (uint32_t position = 1; position <= 8; ++position) {
        const auto function = position % 2 == 0 ? &otherFunction : nullptr;
        ASSERT_EQ(aclrtLaunchKernel(function, position, &args, sizeof(args), nullptr), ACL_SUCCESS);
    }
    EXPECT_EQ(args.values[0], 58);
    EXPECT_EQ(aclrtFree(allocation), ACL_SUCCESS);
    uint64_t total = 0;
    EXPECT_EQ(ShutdownProcessorSession(aclpti::profiling::ApplicationEndReason::LocalShutdown, &total), ACLPTI_SUCCESS);
    EXPECT_EQ(total, 8U);
    ASSERT_EQ(gCollected.size(), 3U);
    EXPECT_EQ(gCollected[0].first.kernelId, 1U);
    EXPECT_EQ(gCollected[0].first.launchId, 3U);
    EXPECT_EQ(gCollected[0].second, ACLPTI_ERROR_PROFILING_FAILED);
    EXPECT_EQ(gCollected[1].first.kernelId, 2U);
    EXPECT_EQ(gCollected[1].first.launchId, 5U);
    EXPECT_EQ(gCollected[1].first.name, "AddCustom_hash_2");
    EXPECT_EQ(gCollected[1].first.blockDim, 5U);
    EXPECT_EQ(gCollected[2].first.launchId, 7U);
    EXPECT_EQ(gStartCalls, 4U);
    EXPECT_EQ(gLaunchCalls, 8U + gStartCalls);
    EXPECT_EQ(
        gInputs, (std::vector<std::array<uint8_t, 2>>{
                     {10, 0},
                     {11, 0},
                     {13, 0},
                     {16, 0},
                     {20, 0},
                     {20, 0},
                     {20, 0},
                     {27, 0},
                     {35, 0},
                     {35, 0},
                     {35, 0},
                     {46, 0}}));
}

TEST(NpuComputeNpubitCompanions, UnloadsOnlyTheCompletedCollection)
{
    NPU_COMPUTE_ISOLATE_TEST();
    static std::vector<char> unloaded;
    const auto unload = +[](aclrtBinHandle binary) -> aclError {
        unloaded.push_back(*static_cast<const char*>(binary));
        return ACL_SUCCESS;
    };
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtBinaryUnLoad", unload), ACL_SUCCESS);
    ASSERT_EQ(acltoolHookInit(), 0);

    const aclrtBinaryLoadOptions options{};
    aclpti::profiling::NpubitCompanionBinaries completed;
    for (const char id : {'A', 'B'}) {
        aclrtBinHandle binary = nullptr;
        ASSERT_EQ(
            completed.Load(&LoadCompanionImage, std::make_unique<std::vector<char>>(1, id), options, binary),
            ACL_SUCCESS);
    }
    {
        aclpti::profiling::NpubitCompanionBinaries undrained;
        aclrtBinHandle binary = nullptr;
        ASSERT_EQ(
            undrained.Load(&LoadCompanionImage, std::make_unique<std::vector<char>>(1, 'C'), options, binary),
            ACL_SUCCESS);
    }
    EXPECT_TRUE(unloaded.empty());
    EXPECT_EQ(completed.Unload(), ACLPTI_SUCCESS);
    EXPECT_EQ(unloaded, (std::vector<char>{'A', 'B'}));
}

TEST(NpuComputeNpubitCompanions, PassesNullOptionsWhenNoOptionsWereCaptured)
{
    NPU_COMPUTE_ISOLATE_TEST();
    gLastCompanionOptions = reinterpret_cast<const aclrtBinaryLoadOptions*>(1);
    const aclrtBinaryLoadOptions options{};
    aclpti::profiling::NpubitCompanionBinaries companions;
    aclrtBinHandle binary = nullptr;

    ASSERT_EQ(
        companions.Load(&LoadCompanionImage, std::make_unique<std::vector<char>>(1, 'A'), options, binary),
        ACL_SUCCESS);
    EXPECT_EQ(gLastCompanionOptions, nullptr);
}

TEST(NpuComputeNpubitCompanions, ContinuesUnloadingAfterOneFailure)
{
    NPU_COMPUTE_ISOLATE_TEST();
    static std::vector<char> attempts;
    const auto unload = +[](aclrtBinHandle binary) -> aclError {
        const auto id = *static_cast<const char*>(binary);
        attempts.push_back(id);
        return id == 'A' ? ACL_ERROR_INTERNAL_ERROR : ACL_SUCCESS;
    };
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtBinaryUnLoad", unload), ACL_SUCCESS);
    ASSERT_EQ(acltoolHookInit(), 0);

    const aclrtBinaryLoadOptions options{};
    aclpti::profiling::NpubitCompanionBinaries companions;
    for (const char id : {'A', 'B'}) {
        aclrtBinHandle binary = nullptr;
        ASSERT_EQ(
            companions.Load(&LoadCompanionImage, std::make_unique<std::vector<char>>(1, id), options, binary),
            ACL_SUCCESS);
    }
    EXPECT_EQ(companions.Unload(), ACLPTI_ERROR_PROFILING_FAILED);
    EXPECT_EQ(attempts, (std::vector<char>{'A', 'B'}));
}

TEST(NpuComputeShadowMemory, FreesTrackedAllocationFromThreadWithoutContext)
{
    NPU_COMPUTE_ISOLATE_TEST();
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMalloc", &RealMalloc), ACL_SUCCESS);
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtFree", &RealFree), ACL_SUCCESS);
    aclptiSubscribeHandle subscriber = nullptr;
    ASSERT_EQ(aclptiSubscribe(&subscriber, nullptr, nullptr, nullptr), ACLPTI_SUCCESS);
    ASSERT_EQ(aclrtSetDevice(0), ACL_SUCCESS);
    void* allocation = nullptr;
    ASSERT_EQ(aclrtMalloc(&allocation, 8, ACL_MEM_MALLOC_HUGE_FIRST), ACL_SUCCESS);
    ASSERT_EQ(gAllocationCalls, 2U);
    std::thread releasing([&] {
        gHasContext = false;
        EXPECT_EQ(aclrtFree(allocation), ACL_SUCCESS);
    });
    releasing.join();
    EXPECT_EQ(gFreeCalls, 2U);
}

INSTANTIATE_TEST_SUITE_P(Modes, NpuComputeShadowMemory, testing::Bool());

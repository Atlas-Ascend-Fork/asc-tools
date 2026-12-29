/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "plog_capture.h"
#include "isolated_gtest.h"

#include "aclpti/aclpti.h"
#include <acl/acl_platform.h>
#include "acl_pti/initialization.h"
#include "injection/injection_hook.h"
#include "injection/runtime_stub_api.h"
#include "profiling/prof_api.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <functional>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

constexpr aclptiCacheControl kInvalidCacheControl = static_cast<aclptiCacheControl>(2);

using npu_compute_test::CapturePlog;

struct KernelArgs {
    uint8_t* value;
};

struct ObservedConfig {
    std::uint32_t devNums;
    std::uint32_t deviceId;
    std::uint64_t profSwitch;
    std::uint32_t primaryAttr;
    std::uint32_t instrMode;
    std::uint32_t blockMode;
    std::array<std::uint32_t, COMPUTE_AICORE_METRICS_NUM> pmuEvents;
};

std::size_t g_flush_calls = 0;
bool g_start_failure = false;
std::size_t g_restore_calls = 0;
constexpr std::uint32_t kVectorCoreCount = 72U;
constexpr std::uint64_t kCleanerWorkspaceBytes = 512ULL * 1024ULL * 1024ULL;
std::string g_cleaner_mode;
std::size_t g_cleaner_launches = 0;
std::uint8_t g_workspace = 0;
int g_cleaner_function = 0;

aclError LaunchCleaner(void* function, uint32_t blocks, aclrtStream, aclrtLaunchKernelCfg*, void** args)
{
    ++g_cleaner_launches;
    EXPECT_EQ(function, &g_cleaner_function);
    EXPECT_EQ(blocks, kVectorCoreCount);
    if (args == nullptr || args[0] == nullptr || args[1] == nullptr) {
        ADD_FAILURE() << "missing cleaner argument";
        return ACL_ERROR_INVALID_PARAM;
    }
    EXPECT_EQ(*static_cast<void**>(args[0]), &g_workspace);
    EXPECT_EQ(*static_cast<std::uint64_t*>(args[1]), kCleanerWorkspaceBytes);
    return g_cleaner_mode == "cleaner_sync_failure" ? ACL_SUCCESS : ACL_ERROR_RT_FAILURE;
}

int RealFlush(void*)
{
    ++g_flush_calls;
    return ACL_SUCCESS;
}

aclError CleanerDeviceInfo(uint32_t, aclrtDevAttr attr, int64_t* value)
{
    constexpr std::int64_t kAscend960DtArch = 9201;
    constexpr std::int64_t kAscend960PrArch = 9202;
    if (value == nullptr || g_cleaner_mode == "device_query_failure") {
        return ACL_ERROR_RT_FAILURE;
    }
    if (attr == ACL_DEV_ATTR_NPU_ARCH) {
        if (g_cleaner_mode == "unsupported_arch") {
            *value = DAV_2201;
        } else if (g_cleaner_mode == "cleaner_960dt_failure") {
            *value = kAscend960DtArch;
        } else if (g_cleaner_mode == "unsupported_960pr") {
            *value = kAscend960PrArch;
        } else {
            *value = DAV_3510;
        }
        return ACL_SUCCESS;
    }
    if (attr != ACL_DEV_ATTR_VECTOR_CORE_NUM) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *value = g_cleaner_mode == "zero_cores" ? 0U : kVectorCoreCount;
    return ACL_SUCCESS;
}

std::size_t g_malloc_calls = 0;
std::size_t g_free_calls = 0;
std::size_t g_memcpy_calls = 0;
std::size_t g_launch_calls = 0;
std::size_t g_launch_with_host_args_calls = 0;
bool g_extended_host_args = false;
bool g_host_placeholders = false;
aclrtPlaceHolderInfo* g_empty_host_placeholders = nullptr;
std::size_t g_sync_calls = 0;
std::size_t g_set_device_calls = 0;
std::size_t g_reset_device_calls = 0;
std::size_t g_get_device_calls = 0;
std::int32_t g_current_device = -1;
constexpr int32_t kVisibleUserDevice = 1;
constexpr int32_t kMappedLogicDevice = 3;
std::size_t g_soc_name_calls = 0;
std::size_t g_start_calls = 0;
std::size_t g_stop_calls = 0;
uint32_t g_start_data_type = 0;
uint32_t g_stop_data_type = 0;
uint32_t g_callback_type = 0;
std::vector<uint8_t> g_kernel_inputs;
std::vector<void*> g_launch_handles;
std::size_t g_binary_loads = 0;
std::vector<void*> g_unloaded_binaries;
int g_binary_tokens[8];
int g_function_tokens[8];

int RealBinaryLoad(const void* image, std::size_t size, const aclrtBinaryLoadOptions*, aclrtBinHandle* binary)
{
    if (image == nullptr || binary == nullptr || g_binary_loads >= std::size(g_binary_tokens)) {
        return ACL_ERROR_INVALID_PARAM;
    }
    if (size == sizeof("--npu-arch=dav-3510")) {
        const char* target = g_cleaner_mode == "cleaner_960dt_failure" ? "--npu-arch=dav-9201" : "--npu-arch=dav-3510";
        EXPECT_EQ(std::memcmp(image, target, size), 0);
    }
    *binary = &g_binary_tokens[g_binary_loads++];
    return ACL_SUCCESS;
}

int RealBinaryFunction(aclrtBinHandle binary, const char* name, aclrtFuncHandle* function)
{
    if (std::strcmp(name, "L2CacheClean") == 0) {
        *function = &g_cleaner_function;
        return ACL_SUCCESS;
    }
    if (std::strcmp(name, "sample") != 0) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *function = &g_function_tokens[static_cast<int*>(binary) - g_binary_tokens];
    return ACL_SUCCESS;
}

int RealBinaryEntry(aclrtBinHandle binary, std::uint64_t entry, aclrtFuncHandle* function)
{
    if (entry != 42) {
        return ACL_ERROR_INVALID_PARAM;
    }
    return RealBinaryFunction(binary, "sample", function);
}

int RealBinaryUnload(aclrtBinHandle binary)
{
    g_unloaded_binaries.push_back(binary);
    return ACL_SUCCESS;
}
std::vector<ObservedConfig> g_configs;
const void* g_expected_args_data = nullptr;
const void* g_started_config = nullptr;
MsprofRawDataCallback g_registered_callback = nullptr;

int RealMalloc(void** pointer, std::size_t size, aclrtMemMallocPolicy)
{
    ++g_malloc_calls;
    *pointer = size == kCleanerWorkspaceBytes ? static_cast<void*>(&g_workspace) : std::malloc(size);
    return *pointer == nullptr ? -1 : 0;
}

int RealFree(void* pointer)
{
    ++g_free_calls;
    if (pointer != &g_workspace) {
        std::free(pointer);
    }
    return 0;
}

int RealMemcpy(
    void* destination, std::size_t destination_size, const void* source, std::size_t count, aclrtMemcpyKind kind)
{
    if (kind == ACL_MEMCPY_DEVICE_TO_DEVICE) {
        ++g_restore_calls;
    }
    ++g_memcpy_calls;
    if (destination == nullptr || source == nullptr || count > destination_size) {
        return -1;
    }
    const auto* first = static_cast<const unsigned char*>(source);
    auto* output = static_cast<unsigned char*>(destination);
    if (std::less<const void*>{}(source, destination)) {
        std::copy_backward(first, first + count, output + count);
    } else {
        std::copy_n(first, count, output);
    }
    return 0;
}

int RealMemset(void* destination, std::size_t destination_size, int value, std::size_t count)
{
    if (destination == nullptr || count > destination_size) {
        return -1;
    }
    std::fill_n(static_cast<unsigned char*>(destination), count, static_cast<unsigned char>(value));
    return 0;
}

std::size_t g_parameter_query_calls = 0;
std::size_t g_instrumented_launch_calls = 0;

aclError MissingParameterCount(const void*, std::size_t*)
{
    ++g_parameter_query_calls;
    return 107000; // Runtime rejects legacy kernels without parameter layout metadata.
}

aclError MissingParameterInfo(const void*, std::size_t, std::size_t*, std::size_t*)
{
    ++g_parameter_query_calls;
    return 107000;
}

int RealLaunch(void* function, uint32_t, const void* args_data, std::size_t args_size, void*)
{
    ++g_launch_calls;
    g_launch_handles.push_back(function);
    if (args_data == nullptr) {
        return -1;
    }
    const bool instrumented = function == &g_function_tokens[1] || function == &g_function_tokens[2] ||
                              function == &g_function_tokens[4] || function == &g_function_tokens[5];
    if (instrumented) {
        // The instrumentation stub places the hidden pointer at byte 56, independent of argsSize.
        if (args_size != 56 + sizeof(void*) || args_data == g_expected_args_data ||
            std::memcmp(args_data, g_expected_args_data, sizeof(KernelArgs)) != 0) {
            return -1;
        }
        const auto* bytes = static_cast<const unsigned char*>(args_data);
        if (!std::all_of(bytes + sizeof(KernelArgs), bytes + 56, [](unsigned char byte) { return byte == 0; })) {
            return -1;
        }
        void* hidden = reinterpret_cast<void*>(1);
        std::copy_n(
            reinterpret_cast<const unsigned char*>(bytes + 56), sizeof(hidden),
            reinterpret_cast<unsigned char*>(&hidden));
        const bool sampling = function == &g_function_tokens[1] || function == &g_function_tokens[4];
        if ((hidden != nullptr) != sampling) {
            return -1;
        }
        ++g_instrumented_launch_calls;
    } else if (args_data != g_expected_args_data || args_size != sizeof(KernelArgs)) {
        return -1;
    }
    KernelArgs args{};
    std::copy_n(
        reinterpret_cast<const unsigned char*>(args_data), sizeof(args), reinterpret_cast<unsigned char*>(&args));
    g_kernel_inputs.push_back(*args.value);
    ++*args.value;
    return 0;
}

int RealLaunchWithHostArgs(
    aclrtFuncHandle function, uint32_t blocks, aclrtStream stream, aclrtLaunchKernelCfg*, void* args, std::size_t size,
    aclrtPlaceHolderInfo* placeholders, std::size_t placeholderCount)
{
    ++g_launch_with_host_args_calls;
    if (!g_host_placeholders && (placeholders != g_empty_host_placeholders || placeholderCount != 0)) {
        return -1;
    }
    if (args != nullptr) {
        if (g_extended_host_args) {
            const bool instrumented = function == &g_function_tokens[1] || function == &g_function_tokens[2] ||
                                      function == &g_function_tokens[4] || function == &g_function_tokens[5];
            const auto* bytes = static_cast<const unsigned char*>(args);
            const auto* original = static_cast<const unsigned char*>(g_expected_args_data);
            if (size != (instrumented ? 112U : 104U) ||
                std::memcmp(bytes + (instrumented ? 64 : 56), original + 56, 48) != 0) {
                return -1;
            }
            if (g_host_placeholders &&
                (placeholderCount != 2 || placeholders == nullptr || placeholders[0].addrOffset != 0 ||
                 placeholders[0].dataOffset != 8 || placeholders[1].addrOffset != (instrumented ? 88U : 80U) ||
                 placeholders[1].dataOffset != (instrumented ? 104U : 96U))) {
                return -1;
            }
            // Validate the hidden slot and exercise replay using the original kernel arguments.
            return RealLaunch(function, blocks, args, instrumented ? 64 : sizeof(KernelArgs), stream);
        }
        return RealLaunch(function, blocks, args, size, stream);
    }
    return 0;
}

int RealSynchronize(void*)
{
    ++g_sync_calls;
    return g_cleaner_mode == "cleaner_sync_failure" && g_cleaner_launches != 0 ? ACL_ERROR_RT_FAILURE : ACL_SUCCESS;
}

int RealSetDevice(std::int32_t deviceId)
{
    ++g_set_device_calls;
    if (deviceId < 0) {
        return -1;
    }
    g_current_device = deviceId;
    return 0;
}

int RealResetDevice(std::int32_t deviceId)
{
    ++g_reset_device_calls;
    if (deviceId < 0 || deviceId != g_current_device) {
        return -1;
    }
    g_current_device = -1;
    return 0;
}

struct ManagedReplayProbe {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<unsigned> starts{0};
    bool failSecond = false;
    bool blocked = false;
    bool released = false;
    aclptiProfilingDataResult result;
    aclptiResult completion = ACLPTI_ERROR_INTERNAL;
    unsigned dataCalls = 0;
    unsigned completionCalls = 0;
};
ManagedReplayProbe* g_managed_replay = nullptr;

void PauseFirstDecode(int32_t, int32_t, const char* format, ...)
{
    char line[4096]{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (std::strstr(line, "decode replay=0 record=0") == nullptr) {
        return;
    }
    auto& probe = *g_managed_replay;
    std::unique_lock<std::mutex> lock(probe.mutex);
    probe.blocked = true;
    probe.changed.notify_all();
    probe.changed.wait(lock, [&] { return probe.released; });
}

int ProfilerStart(uint32_t, const void* config, uint32_t length)
{
    ++g_start_calls;
    if (g_start_failure) {
        return -1;
    }
    if (g_flush_calls != 0) {
        return -1;
    }
    if (config == nullptr || length != sizeof(MsprofConfig)) {
        return -1;
    }
    const auto* msprofConfig = static_cast<const MsprofConfig*>(config);
    const bool pipeline = msprofConfig->configInfo.attrs != nullptr &&
                          msprofConfig->configInfo.attrs[0].id == PROF_CONFIG_ATTR_INSTR &&
                          msprofConfig->configInfo.attrs[0].value.instrMode == PROF_COMPUTE_BIU_PERF;
    if (msprofConfig->configInfo.attrs == nullptr || msprofConfig->configInfo.numAttrs != (pipeline ? 1U : 2U) ||
        (!pipeline && msprofConfig->configInfo.attrs[1].id != PROF_CONFIG_ATTR_TASK_BLOCK)) {
        return -1;
    }
    ObservedConfig observed{
        msprofConfig->devNums,
        msprofConfig->devIdList[0],
        msprofConfig->profSwitch,
        msprofConfig->configInfo.attrs[0].id,
        0,
        pipeline ? 0 : msprofConfig->configInfo.attrs[1].value.taskBlockMode,
        {},
    };
    if (observed.primaryAttr == PROF_CONFIG_ATTR_AICORE_METRICS) {
        std::copy_n(
            reinterpret_cast<const unsigned char*>(msprofConfig->configInfo.attrs[0].value.aicoreMetrics),
            sizeof(observed.pmuEvents), reinterpret_cast<unsigned char*>(observed.pmuEvents.data()));
    } else if (observed.primaryAttr == PROF_CONFIG_ATTR_INSTR) {
        observed.instrMode = msprofConfig->configInfo.attrs[0].value.instrMode;
    } else {
        return -1;
    }
    g_configs.push_back(observed);
    if (g_managed_replay != nullptr) {
        ++g_managed_replay->starts;
    }
    g_started_config = config;
    return 0;
}

int ProfilerStop(uint32_t, const void* config, uint32_t length)
{
    ++g_stop_calls;
    if (config == nullptr || config != g_started_config || length != sizeof(MsprofConfig)) {
        return -1;
    }
    g_started_config = nullptr;
    if (g_managed_replay != nullptr) {
        MsprofRawData raw{};
        raw.type = PMU_DATA_TYPE;
        raw.deviceId = g_current_device;
        raw.chunkSize = 128;
        raw.isLastChunk = true;
        raw.chunk[0] = g_stop_calls == 2 && g_managed_replay->failSecond ? 0xff : 0x2a;
        raw.chunk[2] = 0xd3;
        raw.chunk[3] = 0x6b;
        raw.chunk[8] = 100;
        raw.chunk[32] = static_cast<uint8_t>(g_stop_calls);
        return g_registered_callback(&raw);
    }
    return 0;
}

int RegisterRawData(uint32_t, MsprofRawDataCallback callback)
{
    g_registered_callback = callback;
    return callback == nullptr ? -1 : 0;
}

std::array<uint32_t, COMPUTE_AICORE_METRICS_NUM> ExpectedPmus(std::initializer_list<uint32_t> events)
{
    std::array<uint32_t, COMPUTE_AICORE_METRICS_NUM> result{};
    result.fill(MSPROF_INVALID_AICORE_METRIC);
    std::copy(events.begin(), events.end(), result.begin());
    return result;
}

} // namespace

std::int32_t MsprofStart(uint32_t data_type, const void* config, uint32_t length)
{
    g_start_data_type = data_type;
    return ProfilerStart(data_type, config, length);
}

std::int32_t MsprofStop(uint32_t data_type, const void* config, uint32_t length)
{
    g_stop_data_type = data_type;
    return ProfilerStop(data_type, config, length);
}

std::int32_t MsprofRegisterDataCallback(uint32_t type, void* function)
{
    g_callback_type = type;
    return RegisterRawData(type, reinterpret_cast<MsprofRawDataCallback>(function));
}

extern "C" aclError aclrtGetDevice(std::int32_t* deviceId)
{
    ++g_get_device_calls;
    if (deviceId == nullptr || g_current_device < 0) {
        return ACL_ERROR_RT_CONTEXT_NULL;
    }
    *deviceId = g_current_device;
    return ACL_SUCCESS;
}

static aclError GetMappedDeviceId(int32_t userDeviceId, int32_t* logicDeviceId)
{
    EXPECT_EQ(userDeviceId, kVisibleUserDevice);
    *logicDeviceId = kMappedLogicDevice;
    return ACL_SUCCESS;
}

extern "C" aclError ReplayTestFunctionGetBinary(aclrtFuncHandle function, aclrtBinHandle* binary) __asm__(
    "aclrtFunctionGetBinary");

extern "C" aclError ReplayTestFunctionGetBinary(aclrtFuncHandle function, aclrtBinHandle* binary)
{
    if (function != &g_function_tokens[0])
        return ACL_ERROR_INVALID_PARAM;
    *binary = &g_binary_tokens[0];
    return ACL_SUCCESS;
}

extern "C" aclError ReplayTestGetFunctionName(aclrtFuncHandle, uint32_t, char*) __asm__("aclrtGetFunctionName");

extern "C" aclError ReplayTestGetFunctionName(aclrtFuncHandle, uint32_t, char* name)
{
    constexpr char kSampleName[] = "sample";
    std::copy_n(kSampleName, sizeof(kSampleName), name);
    return ACL_SUCCESS;
}

extern "C" aclError ReplayTestGetFunctionAddr(const void*, void**, void**) __asm__("aclrtGetFunctionAddr");
extern "C" aclError ReplayTestGetFunctionAddr(const void*, void** aic, void** aiv)
{
    *aic = nullptr;
    *aiv = reinterpret_cast<void*>(0x100100);
    return ACL_SUCCESS;
}

class NpuComputeReplay : public testing::TestWithParam<std::string> {};

TEST_P(NpuComputeReplay, ReplaysAndShortCircuitsFailure)
{
    NPU_COMPUTE_ISOLATE_TEST();
    const auto& mode = GetParam();
    const bool hasVisibleDevices = mode == "visible_devices";
    if (hasVisibleDevices) {
        ASSERT_EQ(setenv("ASCEND_RT_VISIBLE_DEVICES", "2,3", 1), 0);
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtGetLogicDevIdByUserDevId", &GetMappedDeviceId), ACL_SUCCESS);
    }
    const int32_t userDeviceId = hasVisibleDevices ? kVisibleUserDevice : 7;
    const uint32_t logicDeviceId = hasVisibleDevices ? kMappedLogicDevice : 7;
    const bool useShrinkBlock = mode == "shrink";
    const bool useDebugLog = mode == "debug";
    const bool useHostArgs =
        mode == "host" || mode == "host_tail" || mode == "host_placeholders" || mode == "host_empty_placeholders";
    g_host_placeholders = mode == "host_placeholders";
    g_extended_host_args = mode == "host_tail" || g_host_placeholders;
    const bool useSymbol = mode == "symbol";
    g_start_failure = mode == "start_failure";
    const bool prepareFailure = mode == "device_query_failure" || mode == "unsupported_arch" ||
                                mode == "unsupported_960pr" || mode == "zero_cores";
    const bool executionFailure =
        mode == "cleaner_launch_failure" || mode == "cleaner_sync_failure" || mode == "cleaner_960dt_failure";
    if (prepareFailure || executionFailure) {
        g_cleaner_mode = mode;
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtLaunchKernelWithArgsArray", &LaunchCleaner), 0);
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtGetDeviceInfo", &CleanerDeviceInfo), 0);
    }
    if (useDebugLog) {
        ASSERT_TRUE(setenv("NPU_COMPUTE_DEBUG", "1", 1) == 0);
    } else {
        ASSERT_TRUE(unsetenv("NPU_COMPUTE_DEBUG") == 0);
    }
    const aclptiBlockResultMode blockResult = useShrinkBlock ? ACLPTI_BLOCK_RESULT_SHRINK : ACLPTI_BLOCK_RESULT_ALL;
    const std::uint32_t expectedBlockMode = useShrinkBlock ? PROF_COMPUTE_BLOCK_SHRINK : PROF_COMPUTE_ALL_BLOCK;
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtDeviceL2CacheFlush", &RealFlush) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMalloc", &RealMalloc) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMallocAlign32", &RealMalloc) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtFree", &RealFree) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMemcpy", &RealMemcpy) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtMemset", &RealMemset) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtLaunchKernel", &RealLaunch) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtBinaryLoadFromData", &RealBinaryLoad) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtBinaryGetFunction", &RealBinaryFunction) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtBinaryGetFunctionByEntry", &RealBinaryEntry) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtBinaryUnLoad", &RealBinaryUnload) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtLaunchKernelWithHostArgs", &RealLaunchWithHostArgs) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtFunctionGetParamCount", &MissingParameterCount) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtFunctionGetParamInfo", &MissingParameterInfo) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtSetDevice", &RealSetDevice) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtResetDevice", &RealResetDevice) == 0);
    ASSERT_TRUE(RuntimeStubSetOriginFunction("aclrtSynchronizeStream", &RealSynchronize) == 0);

    aclptiSubscribeHandle subscriber = nullptr;
    ASSERT_TRUE(aclptiSubscribe(&subscriber, nullptr, nullptr, nullptr) == ACLPTI_SUCCESS);
    ASSERT_TRUE(subscriber != nullptr);
    ASSERT_TRUE(g_registered_callback != nullptr);
    ASSERT_TRUE(g_callback_type == 0);
    ASSERT_TRUE(reinterpret_cast<aclrtMallocFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMalloc)) == &RealMalloc);
    ASSERT_TRUE(
        reinterpret_cast<aclrtMallocAlign32Func>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMallocAlign32)) ==
        &RealMalloc);
    ASSERT_TRUE(reinterpret_cast<aclrtFreeFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFree)) == &RealFree);
    ASSERT_TRUE(reinterpret_cast<aclrtMemcpyFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMemcpy)) == &RealMemcpy);
    ASSERT_TRUE(reinterpret_cast<aclrtMemsetFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMemset)) == &RealMemset);
    ASSERT_TRUE(
        reinterpret_cast<aclrtLaunchKernelFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtLaunchKernel)) ==
        &RealLaunch);
    ASSERT_TRUE(
        reinterpret_cast<aclrtLaunchKernelWithHostArgsFunc>(
            acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtLaunchKernelWithHostArgs)) == &RealLaunchWithHostArgs);
    ASSERT_TRUE(
        reinterpret_cast<aclrtSynchronizeStreamFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSynchronizeStream)) ==
        &RealSynchronize);
    ASSERT_TRUE(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSetDevice) != nullptr);
    ASSERT_TRUE(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtLaunchKernelWithHostArgs) != nullptr);

    aclptiSubscribeHandle repeated_subscriber = nullptr;
    ASSERT_TRUE(aclptiSubscribe(&repeated_subscriber, nullptr, nullptr, nullptr) == ACLPTI_SUCCESS);
    ASSERT_TRUE(repeated_subscriber == subscriber);

    ASSERT_TRUE(aclptiActivityEnable(subscriber, ACLPTI_ACTIVITY_KIND_FULL, nullptr) == ACLPTI_SUCCESS);
    ASSERT_TRUE(aclptiActivityEnable(subscriber, ACLPTI_ACTIVITY_KIND_FULL, nullptr) == ACLPTI_SUCCESS);
    ASSERT_TRUE(
        aclptiActivityEnable(subscriber, ACLPTI_ACTIVITY_KIND_INVALID, nullptr) == ACLPTI_ERROR_INVALID_PARAMETER);
    aclptiActivityConfig invalid_activity_config{1};
    ASSERT_TRUE(
        aclptiActivityEnable(subscriber, ACLPTI_ACTIVITY_KIND_FULL, &invalid_activity_config) ==
        ACLPTI_ERROR_INVALID_PARAMETER);
    ASSERT_TRUE(aclptiActivityDisable(subscriber, ACLPTI_ACTIVITY_KIND_FULL, nullptr) == ACLPTI_SUCCESS);
    ASSERT_TRUE(aclptiActivityDisable(subscriber, ACLPTI_ACTIVITY_KIND_FULL, nullptr) == ACLPTI_SUCCESS);
    const char* sections[] = {"PipeUtilization", "ResourceConflictRatio"};
    aclptiRangeProfilerSetConfigParams config{sections, std::size(sections), blockResult, true, true};
    auto invalidCacheConfig = config;
    invalidCacheConfig.cacheControl = kInvalidCacheControl;
    ASSERT_TRUE(aclptiRangeProfilerSetConfig(&invalidCacheConfig) == ACLPTI_ERROR_INVALID_PARAMETER);
    if (prepareFailure || executionFailure) {
        config.cacheControl = ACLPTI_CACHE_CONTROL_ALL;
    }
    ASSERT_TRUE(aclptiRangeProfilerSetConfig(&config) == ACLPTI_SUCCESS);
    aclptiRangeProfilerSetConfigParams invalidConfig{nullptr, 0, ACLPTI_BLOCK_RESULT_ALL, false, false};
    ASSERT_TRUE(aclptiRangeProfilerSetConfig(&invalidConfig) == ACLPTI_ERROR_INVALID_PARAMETER);

    const char binaryImage[] = "sample ELF (toolchain stub input)";
    aclrtBinHandle binary = nullptr;
    ASSERT_TRUE(aclrtBinaryLoadFromData(binaryImage, sizeof(binaryImage), nullptr, &binary) == ACL_SUCCESS);
    ASSERT_TRUE(binary == &g_binary_tokens[0]);
    ASSERT_TRUE(g_binary_loads == 3);
    aclrtFuncHandle namedFunction = nullptr;
    if (useSymbol) {
        // Like Bisheng's generated host stub: symbol lookup is the only function query.
        ASSERT_TRUE(aclrtGetFuncBySymbol(&g_function_tokens[0], &namedFunction) == ACL_SUCCESS);
    } else {
        ASSERT_TRUE(aclrtBinaryGetFunction(binary, "sample", &namedFunction) == ACL_SUCCESS);
    }
    ASSERT_TRUE(namedFunction == &g_function_tokens[0]);
    // The second binary deliberately reuses Entry 42; it must retain its own mapping.
    aclrtBinHandle entryBinary = nullptr;
    ASSERT_TRUE(aclrtBinaryLoadFromData(binaryImage, sizeof(binaryImage), nullptr, &entryBinary) == ACL_SUCCESS);
    aclrtFuncHandle entryFunction = nullptr;
    ASSERT_TRUE(aclrtBinaryGetFunctionByEntry(entryBinary, 42, &entryFunction) == ACL_SUCCESS);
    ASSERT_TRUE(entryFunction == &g_function_tokens[3]);

    void* alignedAllocation = nullptr;
    ASSERT_TRUE(aclrtMallocAlign32(&alignedAllocation, 1, ACL_MEM_MALLOC_HUGE_FIRST) == 0);
    uint8_t alignedValue = 3;
    ASSERT_TRUE(aclrtMemcpy(alignedAllocation, 1, &alignedValue, 1, ACL_MEMCPY_HOST_TO_DEVICE) == 0);
    ASSERT_TRUE(aclrtFree(alignedAllocation) == 0);

    ASSERT_TRUE(aclptiRangeProfilerSetConfig(&config) == ACLPTI_SUCCESS);
    void* allocation = nullptr;
    ASSERT_TRUE(aclrtMalloc(&allocation, 1, ACL_MEM_MALLOC_HUGE_FIRST) == 0);
    uint8_t initial_value = 5;
    ASSERT_TRUE(aclrtMemcpy(allocation, 1, &initial_value, 1, ACL_MEMCPY_HOST_TO_DEVICE) == 0);

    KernelArgs args{static_cast<uint8_t*>(allocation)};
    std::array<unsigned char, 104> hostArgs{};
    std::memcpy(hostArgs.data(), &args, sizeof(args));
    std::fill(hostArgs.begin() + 56, hostArgs.end(), 0xa5);
    aclrtPlaceHolderInfo placeholders[2]{};
    placeholders[0].addrOffset = 0;
    placeholders[0].dataOffset = 8;
    placeholders[1].addrOffset = 80;
    placeholders[1].dataOffset = 96;
    g_empty_host_placeholders = mode == "host_empty_placeholders" ? placeholders : nullptr;
    g_expected_args_data = g_extended_host_args ? static_cast<void*>(hostArgs.data()) : &args;

    ASSERT_TRUE(aclrtSetDevice(userDeviceId) == 0);
    ASSERT_TRUE(g_set_device_calls == 1);
    std::string profilingLog;
    aclError firstLaunchStatus = ACL_ERROR_RT_FAILURE;
    ASSERT_TRUE(CapturePlog(
        [&] {
            auto function = useShrinkBlock ? entryFunction : namedFunction;
            firstLaunchStatus = useHostArgs ? aclrtLaunchKernelWithHostArgs(
                                                  function, 1, nullptr, nullptr,
                                                  g_extended_host_args ? static_cast<void*>(hostArgs.data()) : &args,
                                                  g_extended_host_args ? hostArgs.size() : sizeof(args),
                                                  g_host_placeholders ? placeholders : g_empty_host_placeholders,
                                                  g_host_placeholders ? 2 : 0) :
                                              aclrtLaunchKernel(function, 1, &args, sizeof(args), nullptr);
        },
        &profilingLog, useDebugLog ? DLOG_DEBUG : DLOG_WARN));
    g_expected_args_data = &args;
    g_extended_host_args = false;
    g_host_placeholders = false;
    g_empty_host_placeholders = nullptr;
    ASSERT_EQ(g_flush_calls, 0U);
    if (executionFailure) {
        ASSERT_EQ(firstLaunchStatus, ACL_ERROR_INTERNAL_ERROR);
        EXPECT_EQ(g_cleaner_launches, 1U);
        EXPECT_EQ(g_start_calls, 0U);
        EXPECT_EQ(g_launch_calls, 1U);
        EXPECT_EQ(g_sync_calls, 2U);
        EXPECT_NE(profilingLog.find("stopping collection"), std::string::npos) << profilingLog;
        EXPECT_EQ(
            profilingLog.find("retaining L2 device resources") != std::string::npos, mode == "cleaner_sync_failure");
        ASSERT_EQ(aclrtFree(allocation), ACL_SUCCESS);
        return;
    }
    if (prepareFailure) {
        ASSERT_EQ(firstLaunchStatus, ACL_ERROR_PROFILING_FAILURE);
        EXPECT_EQ(*args.value, 6U);
        EXPECT_EQ(g_cleaner_launches, 0U);
        EXPECT_EQ(g_restore_calls, 0U);
        EXPECT_EQ(g_start_calls, 0U);
        EXPECT_EQ(g_stop_calls, 0U);
        EXPECT_EQ(g_launch_calls, 1U);
        EXPECT_NE(profilingLog.find("L2 cleaner preparation failed"), std::string::npos) << profilingLog;
        EXPECT_NE(profilingLog.find("stopping collection"), std::string::npos);
        const char* reason = mode == "device_query_failure" ? "ACL_DEV_ATTR_NPU_ARCH" :
                             mode == "zero_cores"           ? "invalid vector core count" :
                                                              "unsupported NPU arch";
        EXPECT_NE(profilingLog.find(reason), std::string::npos);
        if (mode == "unsupported_960pr") {
            EXPECT_NE(profilingLog.find("unsupported NPU arch=9202"), std::string::npos);
        }
        ASSERT_EQ(aclrtLaunchKernel(namedFunction, 1, &args, sizeof(args), nullptr), ACL_ERROR_PROFILING_FAILURE);
        EXPECT_EQ(g_launch_calls, 2U);
        EXPECT_EQ(g_sync_calls, 1U);
        EXPECT_EQ(*args.value, 7U);
        EXPECT_EQ(g_restore_calls, 0U);
        EXPECT_EQ(g_start_calls, 0U);
        EXPECT_EQ(g_flush_calls, 0U);
        ASSERT_EQ(aclrtFree(allocation), ACL_SUCCESS);
        return;
    }
    ASSERT_EQ(profilingLog.find("L2 cleaner"), std::string::npos);
    if (g_start_failure) {
        ASSERT_TRUE(firstLaunchStatus != ACL_SUCCESS);
        ASSERT_TRUE(g_start_calls == 1 && g_launch_calls == 1 && g_stop_calls == 0);
        ASSERT_TRUE(profilingLog.find("cache-control") == std::string::npos);
        ASSERT_TRUE(aclrtFree(allocation) == ACL_SUCCESS);
        return;
    }
    ASSERT_TRUE(firstLaunchStatus == ACL_SUCCESS);
    ASSERT_TRUE(g_parameter_query_calls == 0);
    ASSERT_TRUE(g_instrumented_launch_calls == 7);
    ASSERT_TRUE(g_start_calls == 5);
    ASSERT_TRUE(g_stop_calls == 5);
    ASSERT_TRUE(g_start_data_type == 8);
    ASSERT_TRUE(g_stop_data_type == 8);
    ASSERT_TRUE(g_launch_calls == 11);
    void* expectedOriginal = useShrinkBlock ? &g_function_tokens[3] : &g_function_tokens[0];
    void* expectedSampling = useShrinkBlock ? &g_function_tokens[4] : &g_function_tokens[1];
    void* expectedPipeline = useShrinkBlock ? &g_function_tokens[5] : &g_function_tokens[2];
    ASSERT_TRUE(
        (g_launch_handles == std::vector<void*>{
                                 expectedOriginal, expectedOriginal, expectedOriginal, expectedOriginal,
                                 expectedPipeline, expectedSampling, expectedSampling, expectedSampling,
                                 expectedSampling, expectedSampling, expectedSampling}));
    ASSERT_TRUE(aclrtBinaryGetFunctionByEntry(entryBinary, 43, &entryFunction) == ACL_ERROR_INVALID_PARAM);
    ASSERT_TRUE(aclrtBinaryUnLoad(binary) == ACL_SUCCESS);
    ASSERT_TRUE(aclrtBinaryUnLoad(entryBinary) == ACL_SUCCESS);
    ASSERT_TRUE(g_unloaded_binaries.size() == 6);
    ASSERT_TRUE(g_sync_calls == 11);
    ASSERT_TRUE(g_get_device_calls == 1);
    ASSERT_TRUE(g_soc_name_calls == 0);
    ASSERT_TRUE((g_kernel_inputs == std::vector<std::uint8_t>(11, 5)));
    ASSERT_TRUE(*static_cast<std::uint8_t*>(allocation) == 6);

    ASSERT_TRUE(g_configs.size() == 5);
    // Each PMU replay uses all ten hardware slots before starting the next round.
    const auto expected_first = ExpectedPmus({0, 1, 10, 36, 52, 53, 514, 515, 810, 1281});
    const auto expected_second = ExpectedPmus({1794, 1812, 1813, 11, 12, 13, 14, 15, 1344, 1366});
    const auto expected_third = ExpectedPmus({1376, 1377, 1378, 1379});
    ASSERT_TRUE(g_configs[0].pmuEvents == expected_first);
    ASSERT_TRUE(g_configs[0].pmuEvents[0] == 0);
    ASSERT_TRUE(g_configs[0].pmuEvents[COMPUTE_AICORE_METRICS_NUM - 1] == 1281);
    ASSERT_TRUE(g_configs[0].profSwitch == (PROF_TASK_TIME_MASK | PROF_AICORE_METRICS_MASK));
    ASSERT_TRUE(g_configs[0].primaryAttr == PROF_CONFIG_ATTR_AICORE_METRICS);
    ASSERT_TRUE(g_configs[0].blockMode == expectedBlockMode);
    ASSERT_TRUE(g_configs[0].devNums == 1);
    ASSERT_TRUE(g_configs[0].deviceId == logicDeviceId);
    ASSERT_TRUE(g_configs[1].pmuEvents == expected_second);
    ASSERT_TRUE(g_configs[1].pmuEvents[0] == 1794);
    ASSERT_TRUE(g_configs[1].pmuEvents[COMPUTE_AICORE_METRICS_NUM - 1] == 1366);
    ASSERT_TRUE(g_configs[1].profSwitch == (PROF_TASK_TIME_MASK | PROF_AICORE_METRICS_MASK));
    ASSERT_TRUE(g_configs[1].primaryAttr == PROF_CONFIG_ATTR_AICORE_METRICS);
    ASSERT_TRUE(g_configs[1].blockMode == expectedBlockMode);
    ASSERT_TRUE(g_configs[1].devNums == 1);
    ASSERT_TRUE(g_configs[1].deviceId == logicDeviceId);
    ASSERT_TRUE(g_configs[2].pmuEvents == expected_third);
    ASSERT_TRUE(g_configs[2].pmuEvents[0] == 1376);
    ASSERT_TRUE(g_configs[2].pmuEvents[4] == MSPROF_INVALID_AICORE_METRIC);
    ASSERT_TRUE(g_configs[2].profSwitch == (PROF_TASK_TIME_MASK | PROF_AICORE_METRICS_MASK));
    ASSERT_TRUE(g_configs[2].primaryAttr == PROF_CONFIG_ATTR_AICORE_METRICS);
    ASSERT_TRUE(g_configs[2].blockMode == expectedBlockMode);
    ASSERT_TRUE(g_configs[2].devNums == 1);
    ASSERT_TRUE(g_configs[2].deviceId == logicDeviceId);
    ASSERT_TRUE(g_configs[3].profSwitch == (PROF_TASK_TIME_MASK | PROF_INSTR_MASK));
    ASSERT_TRUE(g_configs[3].primaryAttr == PROF_CONFIG_ATTR_INSTR);
    ASSERT_TRUE(g_configs[3].instrMode == PROF_COMPUTE_BIU_PERF);
    ASSERT_TRUE(g_configs[3].blockMode == 0);
    ASSERT_TRUE(g_configs[4].profSwitch == (PROF_TASK_TIME_MASK | PROF_INSTR_MASK));
    ASSERT_TRUE(g_configs[4].primaryAttr == PROF_CONFIG_ATTR_INSTR);
    ASSERT_TRUE(g_configs[4].instrMode == PROF_COMPUTE_PC_SAMPLING);
    ASSERT_TRUE(g_configs[4].blockMode == expectedBlockMode);

    if (useDebugLog) {
        ASSERT_TRUE(profilingLog.find("[aclpti] msprof config round=0 collectionType=8") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("profSwitch=0x804") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("devNums=1") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("devId[0]=7") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("dumpPath=\"\" dumpPathLength=0") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("sampleConfig=\"\" sampleConfigLength=0") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("configInfo.attrs=") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("configInfo.numAttrs=2") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("attr[0] id=0 aicoreMetrics[0]=0") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("aicoreMetrics[9]=1281") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("round=1 attr[0] id=0 aicoreMetrics[0]=1794") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("attr[1] id=2 taskBlockMode=1") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("attr[0] id=1 instrMode=1") != std::string::npos);
        ASSERT_TRUE(profilingLog.find("attr[0] id=1 instrMode=2") != std::string::npos);
    } else {
        ASSERT_TRUE(profilingLog.find("msprof config round=") == std::string::npos);
    }

    const std::size_t starts_after_first_launch = g_start_calls;
    const std::size_t syncs_after_first_launch = g_sync_calls;
    initial_value = 10;
    ASSERT_TRUE(
        aclrtMemcpy(allocation, 1, &initial_value, 1, ACL_MEMCPY_HOST_TO_DEVICE) == ACL_ERROR_PROFILING_FAILURE);
    ASSERT_TRUE(aclrtLaunchKernel(nullptr, 1, &args, sizeof(args), nullptr) == ACL_ERROR_PROFILING_FAILURE);
    ASSERT_TRUE(g_start_calls == starts_after_first_launch);
    ASSERT_TRUE(g_sync_calls == syncs_after_first_launch);
    ASSERT_TRUE(g_launch_calls == 12);
    ASSERT_TRUE(g_get_device_calls == 1);
    ASSERT_TRUE(g_kernel_inputs.back() == 10);
    ASSERT_TRUE(*static_cast<std::uint8_t*>(allocation) == 11);

    const std::size_t starts_before_host_args = g_start_calls;
    const std::size_t syncs_before_host_args = g_sync_calls;
    ASSERT_TRUE(
        aclrtLaunchKernelWithHostArgs(nullptr, 1, nullptr, nullptr, nullptr, 0, nullptr, 0) ==
        ACL_ERROR_PROFILING_FAILURE);
    ASSERT_TRUE(g_launch_with_host_args_calls == (useHostArgs ? 12U : 1U));
    ASSERT_TRUE(g_get_device_calls == 1);
    ASSERT_TRUE(g_start_calls == starts_before_host_args);
    ASSERT_TRUE(g_sync_calls == syncs_before_host_args);

    ASSERT_TRUE(aclrtResetDevice(userDeviceId) == 0);
    ASSERT_TRUE(g_reset_device_calls == 1);
    ASSERT_TRUE(aclrtLaunchKernel(nullptr, 1, &args, sizeof(args), nullptr) == ACL_ERROR_PROFILING_FAILURE);
    ASSERT_TRUE(g_get_device_calls == 1);
    ASSERT_TRUE(g_start_calls == starts_before_host_args);
    ASSERT_TRUE(g_sync_calls == syncs_before_host_args);
    ASSERT_TRUE(aclrtFree(allocation) == 0);
    ASSERT_TRUE(g_malloc_calls == (g_start_failure ? 4U : 10U));
    ASSERT_TRUE(g_free_calls == (g_start_failure ? 4U : 10U));
}

INSTANTIATE_TEST_SUITE_P(
    Modes, NpuComputeReplay,
    testing::Values(
        "Default", "symbol", "debug", "shrink", "host", "host_tail", "host_placeholders", "host_empty_placeholders",
        "device_query_failure", "unsupported_arch", "zero_cores", "cleaner_launch_failure", "cleaner_sync_failure",
        "cleaner_960dt_failure", "unsupported_960pr", "none", "start_failure", "visible_devices"),
    [](const testing::TestParamInfo<std::string>& info) { return info.param; });

static void PrepareManagedReplay(ManagedReplayProbe& probe)
{
    using namespace aclpti::initialization;
    g_managed_replay = &probe;
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeStream", &RealSynchronize), ACL_SUCCESS);
    g_current_device = 0;
    ASSERT_EQ(
        PrepareKernelSession(
            +[](const aclptiProfilingDataResult& result) {
                g_managed_replay->result = result;
                ++g_managed_replay->dataCalls;
            },
            +[](aclptiResult status) {
                g_managed_replay->completion = status;
                ++g_managed_replay->completionCalls;
            }),
        ACLPTI_SUCCESS);
}

TEST(NpuComputeManagedReplayEvents, Ascend960DtResolvesMemoryUbAfterSetConfig)
{
    NPU_COMPUTE_ISOLATE_TEST();
    using namespace aclpti::initialization;
    ManagedReplayProbe probe;
    ASSERT_NO_FATAL_FAILURE(PrepareManagedReplay(probe));
    const char* sections[] = {"MemoryUB"};
    aclptiRangeProfilerSetConfigParams config{sections, std::size(sections), ACLPTI_BLOCK_RESULT_ALL};
    config.cacheControl = ACLPTI_CACHE_CONTROL_NONE;
    ASSERT_EQ(aclptiRangeProfilerSetConfig(&config), ACLPTI_SUCCESS);
    // Only expose the target architecture once the application is ready to launch.
    const auto getInfo = +[](uint32_t, aclrtDevAttr attr, int64_t* value) -> aclError {
        if (attr != ACL_DEV_ATTR_NPU_ARCH || value == nullptr) {
            return ACL_ERROR_INVALID_PARAM;
        }
        *value = 9201;
        return ACL_SUCCESS;
    };
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtGetDeviceInfo", getInfo), ACL_SUCCESS);
    ActivateProcessorSession();
    EXPECT_EQ(
        aclrtLaunchKernelWithHostArgs(
            &g_function_tokens[0], 1, reinterpret_cast<aclrtStream>(0x1234), nullptr, nullptr, 0, nullptr, 0),
        ACL_SUCCESS);
    EXPECT_EQ(ShutdownProcessorSession(aclpti::profiling::ApplicationEndReason::ProcessExit), ACLPTI_SUCCESS);
    g_managed_replay = nullptr;
    ASSERT_EQ(g_configs.size(), 1U);
    EXPECT_EQ(g_configs.front().pmuEvents, ExpectedPmus({0x422, 0x423, 0x57E, 0x57F, 0x582, 0x583, 0x58C, 0x58D}));
    ASSERT_TRUE(probe.result.taskPmuData.aic);
    const auto& values = probe.result.taskPmuData.aic->values;
    EXPECT_EQ(values.count(0x571), 0U);
    EXPECT_EQ(values.count(0x57F), 1U);
    EXPECT_EQ(values.count(0x58C), 1U);
    EXPECT_EQ(values.count(0x58D), 1U);
}

class NpuComputeManagedReplay : public testing::TestWithParam<bool> {};

TEST_P(NpuComputeManagedReplay, DrainsEachRoundAndMergesOnlySuccessfulPmu)
{
    NPU_COMPUTE_ISOLATE_TEST();
    using namespace aclpti::initialization;
    using namespace std::chrono_literals;
    ManagedReplayProbe probe;
    probe.failSecond = GetParam();
    ASSERT_NO_FATAL_FAILURE(PrepareManagedReplay(probe));
    const char* sections[] = {"PipeUtilization", "ResourceConflictRatio"};
    aclptiRangeProfilerSetConfigParams config{sections, std::size(sections), ACLPTI_BLOCK_RESULT_ALL};
    config.cacheControl = ACLPTI_CACHE_CONTROL_NONE;
    ASSERT_EQ(aclptiRangeProfilerSetConfig(&config), ACLPTI_SUCCESS);
    ActivateProcessorSession();
    const auto previous = plog_test::SetApi({+[](int32_t, int32_t) -> int32_t { return 1; }, &PauseFirstDecode});
    aclError launchStatus = ACL_ERROR_INTERNAL_ERROR;
    std::thread launch([&] {
        launchStatus = aclrtLaunchKernelWithHostArgs(
            &g_function_tokens[0], 1, reinterpret_cast<aclrtStream>(0x1234), nullptr, nullptr, 0, nullptr, 0);
    });
    {
        std::unique_lock<std::mutex> lock(probe.mutex);
        EXPECT_TRUE(probe.changed.wait_for(lock, 2s, [&] { return probe.blocked; }));
        EXPECT_EQ(probe.starts, 1U);
        probe.released = true;
    }
    probe.changed.notify_all();
    launch.join();
    plog_test::SetApi(previous);
    EXPECT_EQ(probe.starts, probe.failSecond ? 2U : 3U);
    EXPECT_EQ(probe.dataCalls, 1U);
    EXPECT_EQ(probe.completionCalls, 1U);
    EXPECT_EQ(probe.completion, probe.failSecond ? ACLPTI_ERROR_PROFILING_FAILED : ACLPTI_SUCCESS);
    EXPECT_EQ(launchStatus, probe.failSecond ? ACL_ERROR_PROFILING_FAILURE : ACL_SUCCESS);
    ASSERT_TRUE(probe.result.taskPmuData.aic.has_value());
    EXPECT_EQ(probe.result.taskPmuData.aic->values.at(0), 1.0);
    EXPECT_EQ(probe.result.taskPmuData.aic->values.count(1281), 1U);
    EXPECT_EQ(probe.result.taskPmuData.aic->values.count(1794), probe.failSecond ? 0U : 1U);
    EXPECT_EQ(probe.result.taskPmuData.aic->values.count(1376), probe.failSecond ? 0U : 1U);
    if (probe.failSecond) {
        EXPECT_EQ(probe.result.errorStats.failedRecordCountByReplay.at(1), 1U);
    }
    EXPECT_EQ(ShutdownProcessorSession(aclpti::profiling::ApplicationEndReason::ProcessExit), ACLPTI_SUCCESS);
    MsprofRawData late{};
    EXPECT_EQ(g_registered_callback(&late), ACLPTI_ERROR_NOT_INITIALIZED);
    EXPECT_EQ(probe.completionCalls, 1U);
    g_managed_replay = nullptr;
}

TEST(NpuComputeManagedReplayExit, NoLaunchReleasesWorkerAndRejectsLateRawData)
{
    NPU_COMPUTE_ISOLATE_TEST();
    using namespace aclpti::initialization;
    EXPECT_EQ(
        PrepareKernelSession(
            +[](const aclptiProfilingDataResult&) { ADD_FAILURE() << "unexpected data"; },
            +[](aclptiResult) { ADD_FAILURE() << "unexpected completion"; }),
        ACLPTI_SUCCESS);
    ASSERT_NE(g_registered_callback, nullptr);
    ActivateProcessorSession();
    EXPECT_EQ(ShutdownProcessorSession(aclpti::profiling::ApplicationEndReason::ProcessExit), ACLPTI_SUCCESS);
    EXPECT_EQ(g_start_calls, 0U);
    EXPECT_EQ(g_stop_calls, 0U);
    EXPECT_EQ(g_get_device_calls, 0U);
    MsprofRawData late{};
    EXPECT_EQ(g_registered_callback(&late), ACLPTI_ERROR_NOT_INITIALIZED);
}

INSTANTIATE_TEST_SUITE_P(Decode, NpuComputeManagedReplay, testing::Bool());

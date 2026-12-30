/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "acl/acl_rt.h"
#include "acl/acl.h"

#include "npu_compute_log.h"
#include "injection/prof_api_stub.h"
#include "injection/runtime_stub_api.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string_view>
#include <vector>

namespace {

constexpr std::size_t kRuntimeApiCount = 44;
constexpr std::size_t kSocNameCapacity = 64;
constexpr char kDefaultSocName[] = "Ascend950PR_9599";

struct KernelArgs {
    uint8_t* value;
};

std::atomic<std::int32_t> g_currentDevice{-1};
std::array<char, kSocNameCapacity> g_socName{"Ascend950PR_9599"};
std::mutex g_deviceStateMutex;
aclrtDeviceStateCallback g_deviceStateCallback = nullptr;
void* g_deviceStateArgs = nullptr;
std::mutex g_finalizeMutex;
std::vector<std::pair<aclFinalizeCallbackFunc, void*>> g_finalizeCallbacks;
aclError g_finalizeRegistrationStatus = ACL_SUCCESS;
std::recursive_mutex g_aclInitMutex;
std::vector<std::pair<aclInitCallbackFunc, void*>> g_initCallbacks;
uint64_t g_aclReferences = 0;

aclError RealAclrtLaunchKernelWithHostArgs(
    aclrtFuncHandle, uint32_t, aclrtStream, aclrtLaunchKernelCfg*, void*, std::size_t, aclrtPlaceHolderInfo*,
    std::size_t)
{
    return ACL_SUCCESS;
}

aclError RealAclrtLaunchSIMTKernelWithHostArgs(
    void*, dim3, dim3, std::size_t, aclrtStream, aclrtLaunchKernelCfg*, void*, std::size_t, aclrtPlaceHolderInfo*,
    std::size_t)
{
    return ACL_SUCCESS;
}

aclError RealAclrtLaunchKernelWithArgsArray(void*, uint32_t, aclrtStream, aclrtLaunchKernelCfg*, void**)
{
    return ACL_SUCCESS;
}

aclError RealAclrtLaunchKernelWithConfig(
    aclrtFuncHandle, uint32_t, aclrtStream, aclrtLaunchKernelCfg*, aclrtArgsHandle, void*)
{
    return ACL_SUCCESS;
}

aclError RealAclrtLaunchSIMTKernelWithArgsArray(
    void*, dim3, dim3, std::size_t, aclrtStream, aclrtLaunchKernelCfg*, void**)
{
    return ACL_SUCCESS;
}

aclError RealAclrtMemcpy(void* dst, std::size_t destMax, const void* src, std::size_t count, aclrtMemcpyKind)
{
    if (dst == nullptr || src == nullptr || count > destMax) {
        return ACL_ERROR_INVALID_PARAM;
    }
    std::memmove(dst, src, count);
    return ACL_SUCCESS;
}

aclError RealAclrtBinaryLoadFromData(const void*, std::size_t, const aclrtBinaryLoadOptions*, aclrtBinHandle* binHandle)
{
    if (binHandle == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *binHandle = reinterpret_cast<aclrtBinHandle>(1);
    return ACL_SUCCESS;
}

aclError RealAclrtBinaryGetFunction(const aclrtBinHandle, const char*, aclrtFuncHandle* funcHandle)
{
    if (funcHandle == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *funcHandle = reinterpret_cast<aclrtFuncHandle>(1);
    return ACL_SUCCESS;
}

aclError RealAclrtMalloc(void** devPtr, std::size_t size, aclrtMemMallocPolicy)
{
    if (devPtr == nullptr || size == 0) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *devPtr = std::malloc(size);
    return *devPtr == nullptr ? ACL_ERROR_BAD_ALLOC : ACL_SUCCESS;
}

aclError RealAclrtDeviceL2CacheFlush(void*) { return ACL_SUCCESS; }

aclError RealAclrtMallocWithCfg(void** ptr, size_t size, aclrtMemMallocPolicy policy, aclrtMallocConfig*)
{
    return RealAclrtMalloc(ptr, size, policy);
}

aclError RealAclrtBinaryLoadFromFile(const char*, aclrtBinaryLoadOptions*, aclrtBinHandle* binary)
{
    return RealAclrtBinaryLoadFromData(nullptr, 0, nullptr, binary);
}

aclError RealAclrtMemset(void* devPtr, std::size_t maxCount, std::int32_t value, std::size_t count)
{
    if (devPtr == nullptr || count > maxCount) {
        return ACL_ERROR_INVALID_PARAM;
    }
    std::memset(devPtr, value, count);
    return ACL_SUCCESS;
}

aclError RealAclrtFree(void* devPtr)
{
    std::free(devPtr);
    return ACL_SUCCESS;
}

aclError RealAclrtCreateStream(aclrtStream* stream)
{
    if (stream == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *stream = reinterpret_cast<aclrtStream>(1);
    return ACL_SUCCESS;
}

aclError RealAclrtDestroyStream(aclrtStream) { return ACL_SUCCESS; }

aclError RealAclrtSetDevice(std::int32_t deviceId)
{
    g_currentDevice.store(deviceId, std::memory_order_relaxed);
    return ACL_SUCCESS;
}

aclError RealAclrtGetDevice(std::int32_t* deviceId)
{
    if (deviceId == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    const std::int32_t currentDevice = g_currentDevice.load(std::memory_order_relaxed);
    if (currentDevice < 0) {
        return ACL_ERROR_RT_CONTEXT_NULL;
    }
    *deviceId = currentDevice;
    return ACL_SUCCESS;
}

aclError RealAclrtGetDeviceInfo(uint32_t, aclrtDevAttr attr, int64_t* value)
{
    if (value == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    if (attr == ACL_DEV_ATTR_CUBE_CORE_NUM) {
        *value = 36;
        return ACL_SUCCESS;
    }
    if (attr == ACL_DEV_ATTR_VECTOR_CORE_NUM) {
        *value = 72;
        return ACL_SUCCESS;
    }
    return ACL_ERROR_INVALID_PARAM;
}

aclError RealAclrtResetDevice(std::int32_t deviceId)
{
    RuntimeStubEmitDeviceState(deviceId, ACL_RT_DEVICE_STATE_RESET_PRE);
    std::int32_t expectedDevice = deviceId;
    g_currentDevice.compare_exchange_strong(expectedDevice, -1, std::memory_order_relaxed);
    RuntimeStubEmitDeviceState(deviceId, ACL_RT_DEVICE_STATE_RESET_POST);
    return ACL_SUCCESS;
}

aclError RealAclrtSynchronizeDevice() { return ACL_SUCCESS; }
aclError RealAclrtSynchronizeDeviceWithTimeout(std::int32_t) { return ACL_SUCCESS; }

aclError RealAclrtSynchronizeStream(aclrtStream) { return ACL_SUCCESS; }

aclError RealAclrtSynchronizeStreamWithTimeout(aclrtStream, std::int32_t) { return ACL_SUCCESS; }

aclError RealAclrtMemsetAsync(void* dst, std::size_t maxCount, std::int32_t value, std::size_t count, aclrtStream)
{
    return RealAclrtMemset(dst, maxCount, value, count);
}

aclError RealAclrtBinaryEnumerateFunctions(const aclrtBinHandle, aclrtFuncHandle* funcHandles, uint32_t numFunctions)
{
    return numFunctions != 0U && funcHandles == nullptr ? ACL_ERROR_INVALID_PARAM : ACL_SUCCESS;
}

aclError RealAclrtBinaryGetFunctionByEntry(aclrtBinHandle, uint64_t, aclrtFuncHandle* funcHandle)
{
    if (funcHandle == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *funcHandle = reinterpret_cast<aclrtFuncHandle>(1);
    return ACL_SUCCESS;
}

aclError RealAclrtLaunchKernel(aclrtFuncHandle, uint32_t, const void* argsData, std::size_t argsSize, aclrtStream)
{
    if (argsData == nullptr || argsSize != sizeof(KernelArgs)) {
        return ACL_ERROR_INVALID_PARAM;
    }
    const auto* args = static_cast<const KernelArgs*>(argsData);
    if (args->value == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    ++*args->value;
    return ACL_SUCCESS;
}

aclError RealAclrtGetFuncBySymbol(const void* symbol, aclrtFuncHandle* funcHandle)
{
    if (symbol == nullptr || funcHandle == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *funcHandle = const_cast<void*>(symbol);
    return ACL_SUCCESS;
}

aclError RealAclrtBinaryUnLoad(aclrtBinHandle binHandle)
{
    return binHandle == nullptr ? ACL_ERROR_INVALID_PARAM : ACL_SUCCESS;
}

aclError RealAclrtBinaryGetGlobal(aclrtBinHandle, const char*, void** address, std::size_t* bytes)
{
    static std::uint64_t global = 0;
    if (address == nullptr || bytes == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *address = &global;
    *bytes = sizeof(global);
    return ACL_SUCCESS;
}

aclError RealAclrtGetFunctionAttribute(aclrtFuncHandle, aclrtFuncAttribute, std::int64_t* attrValue)
{
    if (attrValue == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *attrValue = 0;
    return ACL_SUCCESS;
}

aclError RealAclrtFunctionGetParamCount(const void*, size_t* count)
{
    if (count == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    *count = 0;
    return ACL_SUCCESS;
}

aclError RealAclrtFunctionGetParamInfo(const void*, size_t, size_t*, size_t*) { return ACL_ERROR_INVALID_PARAM; }

aclError RealAclrtGetFunctionName(aclrtFuncHandle, uint32_t, char*) { return ACL_ERROR_INVALID_PARAM; }

const char* RealAclrtGetSocName() { return g_socName.data(); }

template <typename Function>
aclrtApiFunc ToGenericFunction(Function function)
{
    return reinterpret_cast<aclrtApiFunc>(function);
}

struct RuntimeEntry {
    const char* name;
    aclrtApiFunc origin;
    aclrtApiFunc current;
};

aclError RealAclrtRecordEvent(aclrtEvent, aclrtStream) { return ACL_SUCCESS; }
aclError RealAclrtStreamWaitEvent(aclrtStream, aclrtEvent) { return ACL_SUCCESS; }
aclError RealAclrtDestroyEvent(aclrtEvent) { return ACL_SUCCESS; }
aclError RealAclrtResetEvent(aclrtEvent, aclrtStream) { return ACL_SUCCESS; }

aclError RealAclrtMemcpyAsync(
    void* dst, std::size_t destMax, const void* src, std::size_t count, aclrtMemcpyKind kind, aclrtStream stream);

std::array<RuntimeEntry, kRuntimeApiCount> g_runtimeEntries = {{
    {"aclrtRecordEvent", ToGenericFunction(&RealAclrtRecordEvent), ToGenericFunction(&RealAclrtRecordEvent)},
    {"aclrtStreamWaitEvent", ToGenericFunction(&RealAclrtStreamWaitEvent),
     ToGenericFunction(&RealAclrtStreamWaitEvent)},
    {"aclrtDestroyEvent", ToGenericFunction(&RealAclrtDestroyEvent), ToGenericFunction(&RealAclrtDestroyEvent)},
    {"aclrtResetEvent", ToGenericFunction(&RealAclrtResetEvent), ToGenericFunction(&RealAclrtResetEvent)},
    {"aclrtMemcpyAsync", ToGenericFunction(&RealAclrtMemcpyAsync), ToGenericFunction(&RealAclrtMemcpyAsync)},
    {"aclrtLaunchKernelWithHostArgs", ToGenericFunction(&RealAclrtLaunchKernelWithHostArgs),
     ToGenericFunction(&RealAclrtLaunchKernelWithHostArgs)},
    {"aclrtMemcpy", ToGenericFunction(&RealAclrtMemcpy), ToGenericFunction(&RealAclrtMemcpy)},
    {"aclrtBinaryLoadFromData", ToGenericFunction(&RealAclrtBinaryLoadFromData),
     ToGenericFunction(&RealAclrtBinaryLoadFromData)},
    {"aclrtBinaryGetFunction", ToGenericFunction(&RealAclrtBinaryGetFunction),
     ToGenericFunction(&RealAclrtBinaryGetFunction)},
    {"aclrtMalloc", ToGenericFunction(&RealAclrtMalloc), ToGenericFunction(&RealAclrtMalloc)},
    {"aclrtMemset", ToGenericFunction(&RealAclrtMemset), ToGenericFunction(&RealAclrtMemset)},
    {"aclrtFree", ToGenericFunction(&RealAclrtFree), ToGenericFunction(&RealAclrtFree)},
    {"aclrtCreateStream", ToGenericFunction(&RealAclrtCreateStream), ToGenericFunction(&RealAclrtCreateStream)},
    {"aclrtDestroyStream", ToGenericFunction(&RealAclrtDestroyStream), ToGenericFunction(&RealAclrtDestroyStream)},
    {"aclrtSetDevice", ToGenericFunction(&RealAclrtSetDevice), ToGenericFunction(&RealAclrtSetDevice)},
    {"aclrtResetDevice", ToGenericFunction(&RealAclrtResetDevice), ToGenericFunction(&RealAclrtResetDevice)},
    {"aclrtSynchronizeDevice", ToGenericFunction(&RealAclrtSynchronizeDevice),
     ToGenericFunction(&RealAclrtSynchronizeDevice)},
    {"aclrtSynchronizeStream", ToGenericFunction(&RealAclrtSynchronizeStream),
     ToGenericFunction(&RealAclrtSynchronizeStream)},
    {"aclrtBinaryGetFunctionByEntry", ToGenericFunction(&RealAclrtBinaryGetFunctionByEntry),
     ToGenericFunction(&RealAclrtBinaryGetFunctionByEntry)},
    {"aclrtLaunchKernel", ToGenericFunction(&RealAclrtLaunchKernel), ToGenericFunction(&RealAclrtLaunchKernel)},
    {"aclrtGetFuncBySymbol", ToGenericFunction(&RealAclrtGetFuncBySymbol),
     ToGenericFunction(&RealAclrtGetFuncBySymbol)},
    {"aclrtBinaryUnLoad", ToGenericFunction(&RealAclrtBinaryUnLoad), ToGenericFunction(&RealAclrtBinaryUnLoad)},
    {"aclrtSynchronizeStreamWithTimeout", ToGenericFunction(&RealAclrtSynchronizeStreamWithTimeout),
     ToGenericFunction(&RealAclrtSynchronizeStreamWithTimeout)},
    {"aclrtGetDevice", ToGenericFunction(&RealAclrtGetDevice), ToGenericFunction(&RealAclrtGetDevice)},
    {"aclrtBinaryGetGlobal", ToGenericFunction(&RealAclrtBinaryGetGlobal),
     ToGenericFunction(&RealAclrtBinaryGetGlobal)},
    {"aclrtGetFunctionAttribute", ToGenericFunction(&RealAclrtGetFunctionAttribute),
     ToGenericFunction(&RealAclrtGetFunctionAttribute)},
    {"aclrtGetSocName", ToGenericFunction(&RealAclrtGetSocName), ToGenericFunction(&RealAclrtGetSocName)},
    {"aclrtGetDeviceInfo", ToGenericFunction(&RealAclrtGetDeviceInfo), ToGenericFunction(&RealAclrtGetDeviceInfo)},
    {"aclrtLaunchSIMTKernelWithHostArgs", ToGenericFunction(&RealAclrtLaunchSIMTKernelWithHostArgs),
     ToGenericFunction(&RealAclrtLaunchSIMTKernelWithHostArgs)},
    {"aclrtLaunchKernelWithArgsArray", ToGenericFunction(&RealAclrtLaunchKernelWithArgsArray),
     ToGenericFunction(&RealAclrtLaunchKernelWithArgsArray)},
    {"aclrtLaunchSIMTKernelWithArgsArray", ToGenericFunction(&RealAclrtLaunchSIMTKernelWithArgsArray),
     ToGenericFunction(&RealAclrtLaunchSIMTKernelWithArgsArray)},
    {"aclrtMallocAlign32", ToGenericFunction(&RealAclrtMalloc), ToGenericFunction(&RealAclrtMalloc)},
    {"aclrtFunctionGetParamCount", ToGenericFunction(&RealAclrtFunctionGetParamCount),
     ToGenericFunction(&RealAclrtFunctionGetParamCount)},
    {"aclrtFunctionGetParamInfo", ToGenericFunction(&RealAclrtFunctionGetParamInfo),
     ToGenericFunction(&RealAclrtFunctionGetParamInfo)},
    {"aclrtMallocWithCfg", ToGenericFunction(&RealAclrtMallocWithCfg), ToGenericFunction(&RealAclrtMallocWithCfg)},
    {"aclrtBinaryLoadFromFile", ToGenericFunction(&RealAclrtBinaryLoadFromFile),
     ToGenericFunction(&RealAclrtBinaryLoadFromFile)},
    {"aclrtResetDeviceForce", ToGenericFunction(&RealAclrtResetDevice), ToGenericFunction(&RealAclrtResetDevice)},
    {"aclrtLaunchKernelWithConfig", ToGenericFunction(&RealAclrtLaunchKernelWithConfig),
     ToGenericFunction(&RealAclrtLaunchKernelWithConfig)},
    {"aclrtDeviceL2CacheFlush", ToGenericFunction(&RealAclrtDeviceL2CacheFlush),
     ToGenericFunction(&RealAclrtDeviceL2CacheFlush)},
    {"aclrtGetLogicDevIdByUserDevId", nullptr, nullptr},
    {"aclrtGetFunctionName", ToGenericFunction(&RealAclrtGetFunctionName),
     ToGenericFunction(&RealAclrtGetFunctionName)},
    {"aclrtSynchronizeDeviceWithTimeout", ToGenericFunction(&RealAclrtSynchronizeDeviceWithTimeout),
     ToGenericFunction(&RealAclrtSynchronizeDeviceWithTimeout)},
    {"aclrtMemsetAsync", ToGenericFunction(&RealAclrtMemsetAsync), ToGenericFunction(&RealAclrtMemsetAsync)},
    {"aclrtBinaryEnumerateFunctions", ToGenericFunction(&RealAclrtBinaryEnumerateFunctions),
     ToGenericFunction(&RealAclrtBinaryEnumerateFunctions)},
}};

std::mutex g_runtimeMutex;

using EmitCallbackEvent = int (*)(uint32_t, uint32_t, std::int32_t);
constexpr uint32_t kRuntimeCallbackMalloc = 4;
constexpr uint32_t kRuntimeCallbackLaunchKernel = 13;
constexpr uint32_t kCallbackEnter = 0;
constexpr uint32_t kCallbackExit = 1;

void EmitTestCallbackEvent(uint32_t cbid, uint32_t site, aclError retval)
{
    const char* enabled = std::getenv("INJECTION_TEST_CALLBACK_EVENTS");
    if (enabled == nullptr || std::string_view(enabled) != "1") {
        return;
    }
    auto emit = reinterpret_cast<EmitCallbackEvent>(::dlsym(RTLD_DEFAULT, "AclPtiCallbackStubEmitRuntimeEvent"));
    if (emit != nullptr) {
        emit(cbid, site, static_cast<std::int32_t>(retval));
    }
}

RuntimeEntry* FindEntry(const char* name)
{
    if (name == nullptr) {
        return nullptr;
    }
    for (auto& entry : g_runtimeEntries) {
        if (std::string_view(entry.name) == name) {
            return &entry;
        }
    }
    return nullptr;
}

template <typename Function, typename... Args>
aclError CallCurrent(const char* name, Args... args)
{
    Function current = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtimeMutex);
        RuntimeEntry* entry = FindEntry(name);
        if (entry != nullptr) {
            current = reinterpret_cast<Function>(entry->current);
        }
    }
    return current == nullptr ? ACL_ERROR_UNINITIALIZE : current(args...);
}

aclError RealAclrtMemcpyAsync(
    void* dst, std::size_t destMax, const void* src, std::size_t count, aclrtMemcpyKind kind, aclrtStream stream)
{
    if (stream == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    // Trace copies bypass application hooks but still use the configured transfer backend.
    decltype(&RealAclrtMemcpy) copy = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtimeMutex);
        const auto* entry = FindEntry("aclrtMemcpy");
        if (entry != nullptr) {
            copy = reinterpret_cast<decltype(copy)>(entry->origin);
        }
    }
    return copy == nullptr ? ACL_ERROR_UNINITIALIZE : copy(dst, destMax, src, count, kind);
}

} // namespace

extern "C" ACL_TOOL_INJECTION_EXPORT aclError RuntimeStubSetOrigin(const char* name, aclrtApiFunc function)
{
    if (function == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    std::lock_guard<std::mutex> lock(g_runtimeMutex);
    RuntimeEntry* entry = FindEntry(name);
    if (entry == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    entry->origin = function;
    entry->current = function;
    return ACL_SUCCESS;
}

extern "C" ACL_TOOL_INJECTION_EXPORT aclError RuntimeStubClearOrigin(const char* name)
{
    std::lock_guard<std::mutex> lock(g_runtimeMutex);
    RuntimeEntry* entry = FindEntry(name);
    if (entry == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    entry->origin = nullptr;
    return ACL_SUCCESS;
}

extern "C" ACL_TOOL_INJECTION_EXPORT aclError RuntimeStubSetSocName(const char* socName)
{
    if (socName == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    const size_t socNameLength = std::strlen(socName);
    if (socNameLength >= g_socName.size()) {
        return ACL_ERROR_INVALID_PARAM;
    }
    std::lock_guard<std::mutex> lock(g_runtimeMutex);
    std::memcpy(g_socName.data(), socName, socNameLength + 1U);
    return ACL_SUCCESS;
}

extern "C" ACL_TOOL_INJECTION_EXPORT void RuntimeStubReset()
{
    std::lock_guard<std::mutex> lock(g_runtimeMutex);
    for (auto& entry : g_runtimeEntries) {
        entry.current = entry.origin;
    }
    g_currentDevice.store(-1, std::memory_order_relaxed);
    std::memcpy(g_socName.data(), kDefaultSocName, sizeof(kDefaultSocName));
}

extern "C" ACL_TOOL_INJECTION_EXPORT void RuntimeStubEmitDeviceState(int32_t deviceId, aclrtDeviceState state)
{
    aclrtDeviceStateCallback callback = nullptr;
    void* args = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_deviceStateMutex);
        callback = g_deviceStateCallback;
        args = g_deviceStateArgs;
    }
    if (callback != nullptr) {
        callback(deviceId, state, args);
    }
}

extern "C" aclError aclrtRegDeviceStateCallback(const char*, aclrtDeviceStateCallback callback, void* args)
{
    std::lock_guard<std::mutex> lock(g_deviceStateMutex);
    if (callback != nullptr && g_deviceStateCallback != nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    g_deviceStateCallback = callback;
    g_deviceStateArgs = args;
    return ACL_SUCCESS;
}

extern "C" aclError aclrtApiInjectionGetFunc(const char* name, aclrtApiFunc* originFunc, aclrtApiFunc* currentFunc)
{
    if (originFunc == nullptr && currentFunc == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    std::lock_guard<std::mutex> lock(g_runtimeMutex);
    RuntimeEntry* entry = FindEntry(name);
    if (entry == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    if (originFunc != nullptr) {
        *originFunc = entry->origin;
    }
    if (currentFunc != nullptr) {
        *currentFunc = entry->current;
    }
    return ACL_SUCCESS;
}

extern "C" aclError aclrtApiInjectionSetFunc(const char* name, aclrtApiFunc func)
{
    if (func == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    std::lock_guard<std::mutex> lock(g_runtimeMutex);
    RuntimeEntry* entry = FindEntry(name);
    if (entry == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    entry->current = func;
    return ACL_SUCCESS;
}

extern "C" int aclrtInit() { return ProfApiLoadApiInjectionFromEnv(); }

extern "C" aclError aclInit(const char* configPath)
{
    std::lock_guard<std::recursive_mutex> lock(g_aclInitMutex);
    if (g_aclReferences > 0) {
        ++g_aclReferences;
        return ACL_ERROR_REPEAT_INITIALIZE;
    }
    if (aclrtInit() != 0) {
        return ACL_ERROR_FAILURE;
    }
    const auto callbacks = g_initCallbacks;
    const char* config = configPath != nullptr ? configPath : "";
    for (const auto& item : callbacks) {
        const auto result = item.first(config, std::strlen(config), item.second);
        if (result != ACL_SUCCESS) {
            return result;
        }
    }
    g_aclReferences = 1;
    return ACL_SUCCESS;
}

extern "C" aclError aclInitCallbackRegister(aclRegisterCallbackType type, aclInitCallbackFunc callback, void* args)
{
    std::lock_guard<std::recursive_mutex> lock(g_aclInitMutex);
    if (type != ACL_REG_TYPE_OTHER || callback == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    g_initCallbacks.emplace_back(callback, args);
    if (g_aclReferences > 0) {
        (void)callback("", 0, args);
    }
    return ACL_SUCCESS;
}

extern "C" aclError aclFinalize()
{
    std::lock_guard<std::recursive_mutex> lifecycle(g_aclInitMutex);
    // Mirror ACL's public ordering: flush profiling first, then notify OTHER callbacks.
    const auto finalize = reinterpret_cast<int32_t (*)()>(dlsym(RTLD_DEFAULT, "MsprofFinalize"));
    if (finalize != nullptr) {
        (void)finalize();
    }
    std::vector<std::pair<aclFinalizeCallbackFunc, void*>> callbacks;
    {
        std::lock_guard<std::mutex> lock(g_finalizeMutex);
        callbacks = g_finalizeCallbacks;
    }
    for (const auto& item : callbacks) {
        const auto result = item.first(item.second);
        if (result != ACL_SUCCESS) {
            return result;
        }
    }
    // Keep injection DSOs loaded: they may own process-exit callbacks.
    RuntimeStubReset();
    g_aclReferences = 0;
    return ACL_SUCCESS;
}

extern "C" aclError aclFinalizeReference(uint64_t* refCount)
{
    std::lock_guard<std::recursive_mutex> lifecycle(g_aclInitMutex);
    aclError result = ACL_SUCCESS;
    if (g_aclReferences > 1) {
        --g_aclReferences;
    } else {
        result = g_aclReferences == 0 ? ACL_ERROR_REPEAT_FINALIZE : aclFinalize();
    }
    if (refCount != nullptr) {
        *refCount = g_aclReferences;
    }
    return result;
}

extern "C" aclError aclFinalizeCallbackRegister(
    aclRegisterCallbackType type, aclFinalizeCallbackFunc callback, void* args)
{
    std::lock_guard<std::mutex> lock(g_finalizeMutex);
    if (g_finalizeRegistrationStatus != ACL_SUCCESS) {
        return g_finalizeRegistrationStatus;
    }
    if (type != ACL_REG_TYPE_OTHER || callback == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    g_finalizeCallbacks.emplace_back(callback, args);
    return ACL_SUCCESS;
}

extern "C" aclError aclFinalizeCallbackUnRegister(aclRegisterCallbackType type, aclFinalizeCallbackFunc callback)
{
    std::lock_guard<std::mutex> lock(g_finalizeMutex);
    if (type != ACL_REG_TYPE_OTHER || callback == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    const auto entry = std::find_if(
        g_finalizeCallbacks.begin(), g_finalizeCallbacks.end(),
        [callback](const auto& value) { return value.first == callback; });
    if (entry == g_finalizeCallbacks.end()) {
        return ACL_ERROR_INVALID_PARAM;
    }
    g_finalizeCallbacks.erase(entry);
    return ACL_SUCCESS;
}

extern "C" ACL_TOOL_INJECTION_EXPORT void RuntimeStubSetFinalizeRegistrationStatus(aclError status)
{
    std::lock_guard<std::mutex> lock(g_finalizeMutex);
    g_finalizeRegistrationStatus = status;
}

extern "C" aclError aclrtSetDevice(std::int32_t deviceId)
{
    const aclError result = CallCurrent<aclError (*)(std::int32_t)>("aclrtSetDevice", deviceId);
    if (result == ACL_SUCCESS) {
        g_currentDevice.store(deviceId, std::memory_order_relaxed);
    }
    return result;
}

extern "C" aclError aclrtGetDevice(std::int32_t* deviceId)
{
    return CallCurrent<aclError (*)(std::int32_t*)>("aclrtGetDevice", deviceId);
}

extern "C" aclError aclrtGetPrimaryCtxState(std::int32_t deviceId, std::uint32_t* flags, std::int32_t* active)
{
    *flags = 0;
    *active = g_currentDevice.load(std::memory_order_relaxed) == deviceId;
    return ACL_SUCCESS;
}

extern "C" aclError aclrtGetDeviceInfo(uint32_t deviceId, aclrtDevAttr attr, int64_t* value)
{
    return CallCurrent<aclError (*)(uint32_t, aclrtDevAttr, int64_t*)>("aclrtGetDeviceInfo", deviceId, attr, value);
}

extern "C" aclError aclrtResetDevice(std::int32_t deviceId)
{
    const aclError result = CallCurrent<aclError (*)(std::int32_t)>("aclrtResetDevice", deviceId);
    if (result == ACL_SUCCESS) {
        std::int32_t expectedDevice = deviceId;
        g_currentDevice.compare_exchange_strong(expectedDevice, -1, std::memory_order_relaxed);
    }
    return result;
}

extern "C" __attribute__((weak)) aclError aclrtGetCurrentContext(aclrtContext* context)
{
    if (context == nullptr) {
        return ACL_ERROR_INVALID_PARAM;
    }
    static int contextToken;
    *context = &contextToken;
    return ACL_SUCCESS;
}

extern "C" aclError aclrtSetCurrentContext(aclrtContext context)
{
    return context != nullptr ? ACL_SUCCESS : ACL_ERROR_INVALID_PARAM;
}

extern "C" aclError aclrtMemcpyAsync(
    void* dst, std::size_t destMax, const void* src, std::size_t count, aclrtMemcpyKind kind, aclrtStream stream)
{
    return CallCurrent<decltype(&RealAclrtMemcpyAsync)>("aclrtMemcpyAsync", dst, destMax, src, count, kind, stream);
}

extern "C" aclError aclrtMemsetAsync(
    void* dst, std::size_t maxCount, std::int32_t value, std::size_t count, aclrtStream stream)
{
    return CallCurrent<decltype(&RealAclrtMemsetAsync)>("aclrtMemsetAsync", dst, maxCount, value, count, stream);
}

extern "C" aclError aclrtRecordEvent(aclrtEvent event, aclrtStream stream)
{
    return CallCurrent<decltype(&RealAclrtRecordEvent)>("aclrtRecordEvent", event, stream);
}

extern "C" aclError aclrtStreamWaitEvent(aclrtStream stream, aclrtEvent event)
{
    return CallCurrent<decltype(&RealAclrtStreamWaitEvent)>("aclrtStreamWaitEvent", stream, event);
}

extern "C" aclError aclrtSynchronizeDeviceWithTimeout(std::int32_t timeout)
{
    return CallCurrent<decltype(&RealAclrtSynchronizeDeviceWithTimeout)>("aclrtSynchronizeDeviceWithTimeout", timeout);
}

extern "C" aclError aclrtCreateStream(aclrtStream* stream)
{
    return CallCurrent<aclError (*)(aclrtStream*)>("aclrtCreateStream", stream);
}

extern "C" aclError aclrtDestroyStream(aclrtStream stream)
{
    return CallCurrent<aclError (*)(aclrtStream)>("aclrtDestroyStream", stream);
}

extern "C" aclError aclrtMalloc(void** devPtr, std::size_t size, aclrtMemMallocPolicy policy)
{
    EmitTestCallbackEvent(kRuntimeCallbackMalloc, kCallbackEnter, ACL_SUCCESS);
    const aclError result =
        CallCurrent<aclError (*)(void**, std::size_t, aclrtMemMallocPolicy)>("aclrtMalloc", devPtr, size, policy);
    EmitTestCallbackEvent(kRuntimeCallbackMalloc, kCallbackExit, result);
    return result;
}

extern "C" aclError aclrtMallocAlign32(void** devPtr, std::size_t size, aclrtMemMallocPolicy policy)
{
    return CallCurrent<aclError (*)(void**, std::size_t, aclrtMemMallocPolicy)>(
        "aclrtMallocAlign32", devPtr, size, policy);
}

extern "C" aclError aclrtFree(void* devPtr) { return CallCurrent<aclError (*)(void*)>("aclrtFree", devPtr); }

extern "C" aclError aclrtMemcpy(
    void* dst, std::size_t destMax, const void* src, std::size_t count, aclrtMemcpyKind kind)
{
    return CallCurrent<aclError (*)(void*, std::size_t, const void*, std::size_t, aclrtMemcpyKind)>(
        "aclrtMemcpy", dst, destMax, src, count, kind);
}

extern "C" aclError aclrtMemset(void* devPtr, std::size_t maxCount, std::int32_t value, std::size_t count)
{
    return CallCurrent<aclError (*)(void*, std::size_t, std::int32_t, std::size_t)>(
        "aclrtMemset", devPtr, maxCount, value, count);
}

extern "C" aclError aclrtSynchronizeStream(aclrtStream stream)
{
    return CallCurrent<aclError (*)(aclrtStream)>("aclrtSynchronizeStream", stream);
}

extern "C" aclError aclrtSynchronizeStreamWithTimeout(aclrtStream stream, std::int32_t timeout)
{
    return CallCurrent<aclError (*)(aclrtStream, std::int32_t)>("aclrtSynchronizeStreamWithTimeout", stream, timeout);
}

extern "C" aclError aclrtBinaryLoadFromData(
    const void* data, std::size_t length, const aclrtBinaryLoadOptions* options, aclrtBinHandle* binHandle)
{
    return CallCurrent<aclError (*)(const void*, std::size_t, const aclrtBinaryLoadOptions*, aclrtBinHandle*)>(
        "aclrtBinaryLoadFromData", data, length, options, binHandle);
}

extern "C" aclError aclrtBinaryGetFunction(
    aclrtBinHandle binHandle, const char* kernelName, aclrtFuncHandle* funcHandle)
{
    return CallCurrent<aclError (*)(aclrtBinHandle, const char*, aclrtFuncHandle*)>(
        "aclrtBinaryGetFunction", binHandle, kernelName, funcHandle);
}

extern "C" aclError aclrtBinaryLoadFromFile(const char* path, aclrtBinaryLoadOptions* options, aclrtBinHandle* binary)
{
    return CallCurrent<aclError (*)(const char*, aclrtBinaryLoadOptions*, aclrtBinHandle*)>(
        "aclrtBinaryLoadFromFile", path, options, binary);
}

extern "C" aclError RuntimeStubFunctionGetBinary(aclrtFuncHandle, aclrtBinHandle*) __asm__("aclrtFunctionGetBinary");

extern "C" aclError RuntimeStubFunctionGetBinary(aclrtFuncHandle, aclrtBinHandle*) { return ACL_ERROR_INVALID_PARAM; }

extern "C" aclError RuntimeStubGetFunctionName(aclrtFuncHandle, uint32_t, char*) __asm__("aclrtGetFunctionName");

extern "C" aclError RuntimeStubGetFunctionName(aclrtFuncHandle function, uint32_t bytes, char* name)
{
    return CallCurrent<aclError (*)(aclrtFuncHandle, uint32_t, char*)>("aclrtGetFunctionName", function, bytes, name);
}

extern "C" aclError aclrtBinaryGetFunctionByEntry(aclrtBinHandle binary, uint64_t entry, aclrtFuncHandle* function)
{
    return CallCurrent<aclError (*)(aclrtBinHandle, uint64_t, aclrtFuncHandle*)>(
        "aclrtBinaryGetFunctionByEntry", binary, entry, function);
}

extern "C" aclError aclrtMallocWithCfg(void** ptr, size_t bytes, aclrtMemMallocPolicy policy, aclrtMallocConfig* cfg)
{
    return CallCurrent<aclError (*)(void**, size_t, aclrtMemMallocPolicy, aclrtMallocConfig*)>(
        "aclrtMallocWithCfg", ptr, bytes, policy, cfg);
}

extern "C" aclError aclrtGetFuncBySymbol(const void* symbol, aclrtFuncHandle* funcHandle)
{
    return CallCurrent<aclError (*)(const void*, aclrtFuncHandle*)>("aclrtGetFuncBySymbol", symbol, funcHandle);
}

extern "C" aclError aclrtBinaryUnLoad(aclrtBinHandle binHandle)
{
    return CallCurrent<aclError (*)(aclrtBinHandle)>("aclrtBinaryUnLoad", binHandle);
}

extern "C" aclError aclrtBinaryGetGlobal(aclrtBinHandle binHandle, const char* name, void** address, std::size_t* bytes)
{
    return CallCurrent<aclError (*)(aclrtBinHandle, const char*, void**, std::size_t*)>(
        "aclrtBinaryGetGlobal", binHandle, name, address, bytes);
}

extern "C" aclError RuntimeStubGetFunctionAttribute(
    aclrtFuncHandle funcHandle, aclrtFuncAttribute attrType,
    std::int64_t* attrValue) __asm__("aclrtGetFunctionAttribute");

extern "C" aclError RuntimeStubGetFunctionAttribute(
    aclrtFuncHandle funcHandle, aclrtFuncAttribute attrType, std::int64_t* attrValue)
{
    return CallCurrent<aclError (*)(aclrtFuncHandle, aclrtFuncAttribute, std::int64_t*)>(
        "aclrtGetFunctionAttribute", funcHandle, attrType, attrValue);
}

extern "C" const char* aclrtGetSocName()
{
    using Function = const char* (*)();
    Function current = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtimeMutex);
        RuntimeEntry* entry = FindEntry("aclrtGetSocName");
        if (entry != nullptr) {
            current = reinterpret_cast<Function>(entry->current);
        }
    }
    return current == nullptr ? nullptr : current();
}

extern "C" aclError aclrtLaunchKernelWithHostArgs(
    aclrtFuncHandle funcHandle, uint32_t numBlocks, aclrtStream stream, aclrtLaunchKernelCfg* cfg, void* hostArgs,
    std::size_t argsSize, aclrtPlaceHolderInfo* placeHolderArray, std::size_t placeHolderNum)
{
    return CallCurrent<aclError (*)(
        aclrtFuncHandle, uint32_t, aclrtStream, aclrtLaunchKernelCfg*, void*, std::size_t, aclrtPlaceHolderInfo*,
        std::size_t)>(
        "aclrtLaunchKernelWithHostArgs", funcHandle, numBlocks, stream, cfg, hostArgs, argsSize, placeHolderArray,
        placeHolderNum);
}

extern "C" aclError aclrtLaunchSIMTKernelWithHostArgs(
    void* func, dim3 gridDim, dim3 blockDim, std::size_t dynUbufSize, aclrtStream stream, aclrtLaunchKernelCfg* cfg,
    void* hostArgs, std::size_t argsSize, aclrtPlaceHolderInfo* placeHolderArray, std::size_t placeHolderNum)
{
    return CallCurrent<aclError (*)(
        void*, dim3, dim3, std::size_t, aclrtStream, aclrtLaunchKernelCfg*, void*, std::size_t, aclrtPlaceHolderInfo*,
        std::size_t)>(
        "aclrtLaunchSIMTKernelWithHostArgs", func, gridDim, blockDim, dynUbufSize, stream, cfg, hostArgs, argsSize,
        placeHolderArray, placeHolderNum);
}

extern "C" aclError aclrtLaunchKernelWithArgsArray(
    void* func, uint32_t numBlocks, aclrtStream stream, aclrtLaunchKernelCfg* cfg, void** args)
{
    return CallCurrent<aclError (*)(void*, uint32_t, aclrtStream, aclrtLaunchKernelCfg*, void**)>(
        "aclrtLaunchKernelWithArgsArray", func, numBlocks, stream, cfg, args);
}

extern "C" aclError aclrtLaunchSIMTKernelWithArgsArray(
    void* func, dim3 gridDim, dim3 blockDim, std::size_t dynUbufSize, aclrtStream stream, aclrtLaunchKernelCfg* cfg,
    void** args)
{
    return CallCurrent<aclError (*)(void*, dim3, dim3, std::size_t, aclrtStream, aclrtLaunchKernelCfg*, void**)>(
        "aclrtLaunchSIMTKernelWithArgsArray", func, gridDim, blockDim, dynUbufSize, stream, cfg, args);
}

extern "C" aclError aclrtLaunchKernel(
    aclrtFuncHandle funcHandle, uint32_t numBlocks, const void* argsData, std::size_t argsSize, aclrtStream stream)
{
    EmitTestCallbackEvent(kRuntimeCallbackLaunchKernel, kCallbackEnter, ACL_SUCCESS);
    const aclError result = CallCurrent<aclError (*)(aclrtFuncHandle, uint32_t, const void*, std::size_t, aclrtStream)>(
        "aclrtLaunchKernel", funcHandle, numBlocks, argsData, argsSize, stream);
    EmitTestCallbackEvent(kRuntimeCallbackLaunchKernel, kCallbackExit, result);
    return result;
}

extern "C" aclError aclrtLaunchKernelWithConfig(
    aclrtFuncHandle function, uint32_t blocks, aclrtStream stream, aclrtLaunchKernelCfg* cfg, aclrtArgsHandle args,
    void* reserve)
{
    return CallCurrent<decltype(&aclrtLaunchKernelWithConfig)>(
        "aclrtLaunchKernelWithConfig", function, blocks, stream, cfg, args, reserve);
}

extern "C" aclError aclrtFunctionGetParamCount(const void* func, size_t* count)
{
    return CallCurrent<aclError (*)(const void*, size_t*)>("aclrtFunctionGetParamCount", func, count);
}

extern "C" aclError aclrtFunctionGetParamInfo(const void* func, size_t index, size_t* offset, size_t* size)
{
    return CallCurrent<aclError (*)(const void*, size_t, size_t*, size_t*)>(
        "aclrtFunctionGetParamInfo", func, index, offset, size);
}

extern "C" aclError aclrtResetDeviceForce(int32_t deviceId)
{
    return CallCurrent<aclError (*)(int32_t)>("aclrtResetDeviceForce", deviceId);
}

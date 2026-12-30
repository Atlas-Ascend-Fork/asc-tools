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
#include "runtime_api_handlers.h"
#include "runtime_api_forwarding.h"
#include "securec.h"

#include "acl_pti/callback/dispatcher.h"
#include "acl_pti/profiling/replay_runtime.h"
#include "injection/injection_hook.h"

#include "aclpti/aclpti_runtime_api.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>
#include <utility>

namespace aclpti::handler {
namespace {
// Host kernel argument slots use eight-byte alignment in the runtime ABI.
constexpr std::size_t kHostArgumentAlignment = 8;
constexpr std::size_t kHostArgumentAlignmentMask = kHostArgumentAlignment - 1;
constexpr std::size_t kMaxPlaceholderOffset = std::numeric_limits<std::uint32_t>::max();
static_assert(
    std::numeric_limits<std::size_t>::max() - sizeof(void*) >= kMaxPlaceholderOffset,
    "The host layout must fit a 32-bit trace offset followed by a pointer");

aclError MapProfilingResult(aclptiResult status)
{
    if (status == ACLPTI_SUCCESS) {
        return ACL_SUCCESS;
    }
    return status == ACLPTI_ERROR_RESULT_UNRELIABLE ? ACL_ERROR_INTERNAL_ERROR : ACL_ERROR_PROFILING_FAILURE;
}

struct ReplayLaunchArguments {
    ReplayLaunchArguments() = default;
    // ArgsArray entries can point to hiddenArgument in this object.
    ReplayLaunchArguments(const ReplayLaunchArguments&) = delete;
    ReplayLaunchArguments& operator=(const ReplayLaunchArguments&) = delete;

    aclError PrepareHostArgs(
        aclrtFuncHandle function, bool instrumented, const void* originalArgs, std::size_t originalSize,
        aclrtPlaceHolderInfo* originalPlaceholders = nullptr, std::size_t originalPlaceholderCount = 0);
    aclError PrepareArgsArray(aclrtFuncHandle function, bool instrumented, void** originalArgs);

    std::size_t argsSize = 0;
    aclrtPlaceHolderInfo* placeHolderArray = nullptr;
    std::size_t placeHolderNum = 0;
    void** args = nullptr;

    // Pipeline probes leave this pointer null. SIMT PmSampling probes receive a device GM
    // buffer allocated for the duration of the replay launch.
    void* hiddenArgument = nullptr;
    std::vector<std::uint8_t> hostArguments;
    std::vector<void*> argumentPointers;
    std::vector<aclrtPlaceHolderInfo> placeholders;
};

struct HostArgumentLayout {
    std::size_t hiddenOffset = 0;
    std::size_t insertionOffset = 0;
    std::size_t paddingBytes = 0;
    std::size_t expandedSize = 0;
};

aclError ReadHiddenParameterInfo(
    aclrtFuncHandle function, aclrtFunctionGetParamInfoFunc getInfo, std::size_t parameterCount,
    std::size_t& hiddenOffset, std::size_t& hiddenSize)
{
    const std::size_t hiddenParameterIndex = parameterCount - 1;
    const aclError infoStatus = getInfo(function, hiddenParameterIndex, &hiddenOffset, &hiddenSize);
    if (infoStatus != ACL_SUCCESS || hiddenSize != sizeof(void*)) {
        const aclError code = infoStatus != ACL_SUCCESS ? infoStatus : ACL_ERROR_FEATURE_UNSUPPORTED;
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_param_info function=%p api=aclrtFunctionGetParamInfo status=%d "
            "param_count=%zu param_index=%zu param_offset=%zu param_size=%zu expected_size=%zu"
            " code=%u",
            function, infoStatus, parameterCount, hiddenParameterIndex, hiddenOffset, hiddenSize, sizeof(void*),
            static_cast<unsigned>(static_cast<uint32_t>(code)));
        return ACL_ERROR_FEATURE_UNSUPPORTED;
    }
    ASCTOOL_DEBUG(
        "[aclpti] instrumented hidden parameter metadata function=%p param_count=%zu param_index=%zu param_offset=%zu "
        "param_size=%zu",
        function, parameterCount, hiddenParameterIndex, hiddenOffset, hiddenSize);
    return ACL_SUCCESS;
}

aclError GetHiddenParameterInfo(
    aclrtFuncHandle function, std::size_t& parameterCount, std::size_t& hiddenOffset, std::size_t& hiddenSize)
{
    if (function == nullptr) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_param_metadata status=%d function=null"
            " code=%u",
            ACL_ERROR_INVALID_PARAM, static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
        return ACL_ERROR_INVALID_PARAM;
    }
    const auto getCount = reinterpret_cast<aclrtFunctionGetParamCountFunc>(
        acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFunctionGetParamCount));
    const auto getInfo = reinterpret_cast<aclrtFunctionGetParamInfoFunc>(
        acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFunctionGetParamInfo));
    if (getCount == nullptr || getInfo == nullptr) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_param_api_lookup function=%p get_count=%p get_info=%p status=%d"
            " code=%u",
            function, reinterpret_cast<void*>(getCount), reinterpret_cast<void*>(getInfo), ACL_ERROR_INTERNAL_ERROR,
            static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INTERNAL_ERROR)));
        return ACL_ERROR_INTERNAL_ERROR;
    }
    const aclError countStatus = getCount(function, &parameterCount);
    if (countStatus != ACL_SUCCESS || parameterCount == 0) {
        const aclError code = countStatus != ACL_SUCCESS ? countStatus : ACL_ERROR_FEATURE_UNSUPPORTED;
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_param_count function=%p api=aclrtFunctionGetParamCount status=%d "
            "param_count=%zu"
            " code=%u",
            function, countStatus, parameterCount, static_cast<unsigned>(static_cast<uint32_t>(code)));
        return ACL_ERROR_FEATURE_UNSUPPORTED;
    }
    return ReadHiddenParameterInfo(function, getInfo, parameterCount, hiddenOffset, hiddenSize);
}

aclError BuildInstrumentedReplayArgsArray(
    aclrtFuncHandle function, void* const* originalArgs, ReplayLaunchArguments& prepared)
{
    std::size_t parameterCount = 0;
    std::size_t hiddenOffset = 0;
    std::size_t hiddenSize = 0;
    const aclError status = GetHiddenParameterInfo(function, parameterCount, hiddenOffset, hiddenSize);
    if (status != ACL_SUCCESS) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_replay_args_array status=%d function=%p original_args=%p"
            " code=%u",
            status, function, originalArgs, static_cast<unsigned>(static_cast<uint32_t>(status)));
        return status;
    }
    std::uint32_t traceArgumentOffset = 0;
    if (!profiling::GetReplayRuntime().GetInstrumentedTraceArgumentOffset(function, traceArgumentOffset) ||
        hiddenOffset != traceArgumentOffset) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_replay_args_array function=%p hidden_offset=%zu trace_offset=%u"
            " code=%u",
            function, hiddenOffset, traceArgumentOffset, NPU_COMPUTE_LOG_CODE_UNSPECIFIED);
        return ACL_ERROR_FEATURE_UNSUPPORTED;
    }
    const aclptiResult probeStatus =
        profiling::GetReplayRuntime().PreparePmSamplingProbeBuffer(function, &prepared.hiddenArgument);
    if (probeStatus != ACLPTI_SUCCESS) {
        return MapProfilingResult(probeStatus);
    }
    const std::size_t originalCount = parameterCount - 1;
    if (originalCount != 0 && originalArgs == nullptr) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_replay_args_array status=%d function=%p param_count=%zu "
            "original_args=null"
            " code=%u",
            ACL_ERROR_INVALID_PARAM, function, parameterCount,
            static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
        return ACL_ERROR_INVALID_PARAM;
    }
    prepared.argumentPointers.reserve(parameterCount);
    for (std::size_t index = 0; index < originalCount; ++index) {
        prepared.argumentPointers.push_back(originalArgs[index]);
    }
    prepared.argumentPointers.push_back(&prepared.hiddenArgument);
    return ACL_SUCCESS;
}

aclError ResolveHostArgumentLayout(
    aclrtFuncHandle function, std::size_t argsSize, const aclrtPlaceHolderInfo* originalPlaceholders,
    std::size_t placeholderCount, HostArgumentLayout& layout);
aclError CopyHostArgumentPayload(
    const void* originalArgs, std::size_t argsSize, const HostArgumentLayout& layout, ReplayLaunchArguments& prepared);
aclError RelocateHostArgumentPlaceholders(
    const void* function, const aclrtPlaceHolderInfo* originalPlaceholders, std::size_t placeholderCount,
    const HostArgumentLayout& layout, ReplayLaunchArguments& prepared);

aclError ValidateHostArguments(
    const void* function, const void* originalArgs, std::size_t argsSize,
    const aclrtPlaceHolderInfo* originalPlaceholders, std::size_t placeholderCount)
{
    if ((argsSize != 0 && originalArgs == nullptr) || (placeholderCount != 0 && originalPlaceholders == nullptr)) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_replay_host_args status=%d function=%p args=%p args_size=%zu "
            "placeholders=%p placeholder_count=%zu"
            " code=%u",
            ACL_ERROR_INVALID_PARAM, function, originalArgs, argsSize, originalPlaceholders, placeholderCount,
            static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
        return ACL_ERROR_INVALID_PARAM;
    }
    return ACL_SUCCESS;
}

aclError PrepareReplayHostProbe(
    aclrtFuncHandle function, std::size_t argsSize, ReplayLaunchArguments& prepared, std::size_t& hiddenOffset)
{
    std::uint32_t traceArgumentOffset = 0;
    if (!profiling::GetReplayRuntime().GetInstrumentedTraceArgumentOffset(function, traceArgumentOffset)) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_trace_offset function=%p args_size=%zu"
            " code=%u",
            function, argsSize, NPU_COMPUTE_LOG_CODE_UNSPECIFIED);
        return ACL_ERROR_PROFILING_FAILURE;
    }
    const aclptiResult probeStatus =
        profiling::GetReplayRuntime().PreparePmSamplingProbeBuffer(function, &prepared.hiddenArgument);
    if (probeStatus != ACLPTI_SUCCESS) {
        return MapProfilingResult(probeStatus);
    }
    hiddenOffset = traceArgumentOffset;
    ASCTOOL_DEBUG(
        "[aclpti] instrumented host args function=%p source=binary_registry trace_offset=%u args_size=%zu", function,
        traceArgumentOffset, argsSize);
    return ACL_SUCCESS;
}

aclError BuildInstrumentedReplayHostArgs(
    aclrtFuncHandle function, const void* originalArgs, std::size_t argsSize,
    const aclrtPlaceHolderInfo* originalPlaceholders, std::size_t placeholderCount, ReplayLaunchArguments& prepared)
{
    const auto inputStatus =
        ValidateHostArguments(function, originalArgs, argsSize, originalPlaceholders, placeholderCount);
    if (inputStatus != ACL_SUCCESS) {
        return inputStatus;
    }
    HostArgumentLayout layout;
    const auto probeStatus = PrepareReplayHostProbe(function, argsSize, prepared, layout.hiddenOffset);
    if (probeStatus != ACL_SUCCESS) {
        return probeStatus;
    }
    constexpr std::size_t hiddenSize = sizeof(void*);
    auto status = ResolveHostArgumentLayout(function, argsSize, originalPlaceholders, placeholderCount, layout);
    if (status != ACL_SUCCESS) {
        return status;
    }
    status = CopyHostArgumentPayload(originalArgs, argsSize, layout, prepared);
    if (status != ACL_SUCCESS) {
        return status;
    }
    status = RelocateHostArgumentPlaceholders(function, originalPlaceholders, placeholderCount, layout, prepared);
    if (status != ACL_SUCCESS) {
        return status;
    }
    if (memcpy_s(
            prepared.hostArguments.data() + layout.hiddenOffset, prepared.hostArguments.size() - layout.hiddenOffset,
            &prepared.hiddenArgument, hiddenSize) != EOK) {
        return ACL_ERROR_INVALID_PARAM;
    }
    return ACL_SUCCESS;
}
aclError ResolveHostArgumentInsertion(
    const void* function, std::size_t argsSize, const aclrtPlaceHolderInfo* originalPlaceholders,
    std::size_t placeholderCount, std::size_t& insertionOffset)
{
    if (placeholderCount != 0) {
        constexpr std::size_t kMaxLastAddressOffset = kMaxPlaceholderOffset - sizeof(void*);
        std::uint32_t lastAddressOffset = 0;
        for (std::size_t index = 0; index < placeholderCount; ++index) {
            lastAddressOffset = std::max(lastAddressOffset, originalPlaceholders[index].addrOffset);
        }
        if (lastAddressOffset > kMaxLastAddressOffset) {
            ASCTOOL_ERROR(
                "[aclpti] error operation=instrumented_replay_host_args status=%d function=%p "
                "reason=placeholder_offset_overflow "
                "last_address_offset=%u max_last_address_offset=%zu args_size=%zu"
                " code=%u",
                ACL_ERROR_INVALID_PARAM, function, lastAddressOffset, kMaxLastAddressOffset, argsSize,
                static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
            return ACL_ERROR_INVALID_PARAM;
        }
        insertionOffset = static_cast<std::size_t>(lastAddressOffset) + sizeof(void*);
        if (insertionOffset > argsSize) {
            ASCTOOL_ERROR(
                "[aclpti] error operation=instrumented_replay_host_args status=%d function=%p "
                "reason=insertion_after_args "
                "insertion_offset=%zu args_size=%zu"
                " code=%u",
                ACL_ERROR_INVALID_PARAM, function, insertionOffset, argsSize,
                static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
            return ACL_ERROR_INVALID_PARAM;
        }
    } else {
        constexpr std::size_t kMaxAlignableArgsSize =
            std::numeric_limits<std::size_t>::max() - kHostArgumentAlignmentMask;
        if (argsSize > kMaxAlignableArgsSize) {
            ASCTOOL_ERROR(
                "[aclpti] error operation=instrumented_replay_host_args status=%d function=%p "
                "reason=alignment_overflow "
                "args_size=%zu max_args_size=%zu"
                " code=%u",
                ACL_ERROR_INVALID_PARAM, function, argsSize, kMaxAlignableArgsSize,
                static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));

            return ACL_ERROR_INVALID_PARAM;
        }
        insertionOffset = (argsSize + kHostArgumentAlignmentMask) & ~kHostArgumentAlignmentMask;
    }
    return ACL_SUCCESS;
}

aclError ResolveHostArgumentLayout(
    aclrtFuncHandle function, std::size_t argsSize, const aclrtPlaceHolderInfo* originalPlaceholders,
    std::size_t placeholderCount, HostArgumentLayout& layout)
{
    constexpr std::size_t hiddenSize = sizeof(void*);
    constexpr std::size_t kMaxExpandedSize = std::numeric_limits<std::size_t>::max();
    const auto status = ResolveHostArgumentInsertion(
        function, argsSize, originalPlaceholders, placeholderCount, layout.insertionOffset);
    if (status != ACL_SUCCESS) {
        return status;
    }
    // HostArgs may include tiling and host-memory payload after the device
    // kernel argument area. The hidden trace pointer belongs at the instrumented
    // device offset; move the tail instead of rejecting a larger HostArgs block.
    layout.insertionOffset = std::min(layout.insertionOffset, layout.hiddenOffset);
    layout.paddingBytes = layout.hiddenOffset - layout.insertionOffset;
    const auto prefixSize = std::max(argsSize, layout.insertionOffset);
    if (prefixSize > kMaxExpandedSize - layout.paddingBytes ||
        prefixSize + layout.paddingBytes > kMaxExpandedSize - hiddenSize) {
        ASCTOOL_ERROR(
            "[aclpti] error operation=instrumented_replay_host_args status=%d function=%p "
            "reason=expanded_size_overflow "
            "prefix_size=%zu padding_bytes=%zu hidden_size=%zu max_expanded_size=%zu"
            " code=%u",
            ACL_ERROR_INVALID_PARAM, function, prefixSize, layout.paddingBytes, hiddenSize, kMaxExpandedSize,
            static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
        return ACL_ERROR_INVALID_PARAM;
    }
    layout.expandedSize = prefixSize + layout.paddingBytes + hiddenSize;
    return ACL_SUCCESS;
}

aclError CopyHostArgumentPayload(
    const void* originalArgs, std::size_t argsSize, const HostArgumentLayout& layout, ReplayLaunchArguments& prepared)
{
    constexpr std::size_t hiddenSize = sizeof(void*);
    prepared.hostArguments.assign(layout.expandedSize, 0);
    if (layout.insertionOffset != 0 && argsSize != 0) {
        if (memcpy_s(
                prepared.hostArguments.data(), prepared.hostArguments.size(), originalArgs,
                std::min(argsSize, layout.insertionOffset)) != EOK) {
            return ACL_ERROR_INVALID_PARAM;
        }
    }
    if (argsSize > layout.insertionOffset) {
        if (memcpy_s(
                prepared.hostArguments.data() + layout.hiddenOffset + hiddenSize,
                prepared.hostArguments.size() - layout.hiddenOffset - hiddenSize,
                static_cast<const std::uint8_t*>(originalArgs) + layout.insertionOffset,
                argsSize - layout.insertionOffset) != EOK) {
            return ACL_ERROR_INVALID_PARAM;
        }
    }
    return ACL_SUCCESS;
}

aclError RelocateHostArgumentPlaceholders(
    const void* function, const aclrtPlaceHolderInfo* originalPlaceholders, std::size_t placeholderCount,
    const HostArgumentLayout& layout, ReplayLaunchArguments& prepared)
{
    constexpr std::size_t hiddenSize = sizeof(void*);
    if (placeholderCount == 0) {
        return ACL_SUCCESS;
    }
    prepared.placeholders.assign(originalPlaceholders, originalPlaceholders + placeholderCount);
    for (aclrtPlaceHolderInfo& placeholder : prepared.placeholders) {
        for (auto* offset : {&placeholder.addrOffset, &placeholder.dataOffset}) {
            if (*offset < layout.insertionOffset) {
                continue;
            }
            if (layout.paddingBytes > kMaxPlaceholderOffset - hiddenSize ||
                *offset > kMaxPlaceholderOffset - (layout.paddingBytes + hiddenSize)) {
                ASCTOOL_ERROR(
                    "[aclpti] error operation=instrumented_replay_host_args status=%d function=%p "
                    "reason=placeholder_offset_overflow offset=%u padding_bytes=%zu hidden_size=%zu "
                    "max_relocated_offset=%zu"
                    " code=%u",
                    ACL_ERROR_INVALID_PARAM, function, *offset, layout.paddingBytes, hiddenSize, kMaxPlaceholderOffset,
                    static_cast<unsigned>(static_cast<uint32_t>(ACL_ERROR_INVALID_PARAM)));
                return ACL_ERROR_INVALID_PARAM;
            }
            *offset += static_cast<std::uint32_t>(layout.paddingBytes + hiddenSize);
        }
    }
    return ACL_SUCCESS;
}

aclError ReplayLaunchArguments::PrepareHostArgs(
    aclrtFuncHandle function, bool instrumented, const void* originalArgs, std::size_t originalSize,
    aclrtPlaceHolderInfo* originalPlaceholders, std::size_t originalPlaceholderCount)
{
    argsSize = originalSize;
    placeHolderArray = originalPlaceholders;
    placeHolderNum = originalPlaceholderCount;
    if (!instrumented) {
        return ACL_SUCCESS;
    }
    const auto status = BuildInstrumentedReplayHostArgs(
        function, originalArgs, originalSize, originalPlaceholders, originalPlaceholderCount, *this);
    if (status != ACL_SUCCESS) {
        return status;
    }
    argsSize = hostArguments.size();
    placeHolderArray = placeholders.empty() ? originalPlaceholders : placeholders.data();
    placeHolderNum = placeholders.size();
    return ACL_SUCCESS;
}

aclError ReplayLaunchArguments::PrepareArgsArray(aclrtFuncHandle function, bool instrumented, void** originalArgs)
{
    args = originalArgs;
    if (!instrumented) {
        return ACL_SUCCESS;
    }
    const auto status = BuildInstrumentedReplayArgsArray(function, originalArgs, *this);
    if (status == ACL_SUCCESS) {
        args = argumentPointers.data();
    }
    return status;
}

struct KernelCallPolicy {
    static void Complete(aclError result)
    {
        if (result != ACL_SUCCESS) {
            (void)profiling::GetReplayRuntime().StopStandaloneProfiling();
        }
    }
};

template <typename Function, typename Params, typename Operation, typename Record>
aclError InvokeRuntimeAndRecord(
    aclptiCallbackId cbid, aclrtApiId apiId, const char* apiName, Params& params, Operation&& operation,
    Record&& record)
{
    return InvokeRuntimeApi<KernelCallPolicy, Function>(
        cbid, apiId, apiName, params, [&operation, &record](Function original) {
            const aclError status = std::forward<Operation>(operation)(original);
            return status == ACL_SUCCESS ? MapProfilingResult(std::forward<Record>(record)()) : status;
        });
}

template <typename Function, typename Params, typename Operation>
aclError InvokeDeviceApi(
    aclptiCallbackId cbid, aclrtApiId apiId, const char* apiName, Params& params, Operation operation)
{
    return InvokeRuntimeApi<KernelCallPolicy, Function>(cbid, apiId, apiName, params, [&](Function original) {
        return profiling::GetReplayRuntime().Submit([&] { return operation(original); });
    });
}

template <typename Function, typename Params>
aclError InvokeAllocation(aclptiCallbackId cbid, aclrtApiId apiId, const char* apiName, Params& params)
{
    return InvokeRuntimeApi<KernelCallPolicy, Function>(cbid, apiId, apiName, params, [&](Function original) {
        const auto allocate = [&](void** address) {
            if constexpr (std::is_same_v<Params, aclptiAclrtMallocWithCfgParams>) {
                return original(address, params.size, params.policy, params.cfg);
            } else {
                return original(address, params.size, params.policy);
            }
        };
        return profiling::GetReplayRuntime().Allocate(params.devPtr, params.size, allocate);
    });
}

template <aclrtApiId Api, typename Function, typename... Args>
aclError SubmitDeviceApi(Args... args)
{
    const auto original = reinterpret_cast<Function>(acltoolGetOriginalRuntimeApi(Api));
    return original == nullptr ? ACL_ERROR_INTERNAL_ERROR :
                                 profiling::GetReplayRuntime().Submit([&] { return original(args...); });
}

aclError AclrtMemcpyAsyncHandler(
    void* dst, std::size_t destMax, const void* src, std::size_t count, aclrtMemcpyKind kind, aclrtStream stream)
{
    return SubmitDeviceApi<ACL_RT_API_aclrtMemcpyAsync, aclrtMemcpyAsyncFunc>(dst, destMax, src, count, kind, stream);
}

aclError AclrtMemsetAsyncHandler(
    void* dst, std::size_t maxCount, std::int32_t value, std::size_t count, aclrtStream stream)
{
    return SubmitDeviceApi<ACL_RT_API_aclrtMemsetAsync, aclrtMemsetAsyncFunc>(dst, maxCount, value, count, stream);
}

aclError AclrtRecordEventHandler(aclrtEvent event, aclrtStream stream)
{
    return SubmitDeviceApi<ACL_RT_API_aclrtRecordEvent, aclrtRecordEventFunc>(event, stream);
}

aclError AclrtStreamWaitEventHandler(aclrtStream stream, aclrtEvent event)
{
    return SubmitDeviceApi<ACL_RT_API_aclrtStreamWaitEvent, aclrtStreamWaitEventFunc>(stream, event);
}

template <typename Function, typename Params, typename Launch>
aclError InvokeLaunch(
    aclptiCallbackId cbid, aclrtApiId apiId, const char* apiName, Params& params,
    aclrtFuncHandle Params::*functionMember, std::optional<uint64_t> blockDim, Launch launch)
{
    return InvokeRuntimeApi<KernelCallPolicy, Function>(
        cbid, apiId, apiName, params,
        [&params, functionMember, blockDim, launch, apiName](Function original) -> aclError {
            const auto function = params.*functionMember;
            const auto invoke = [&original, &launch, apiName, function](
                                    aclrtFuncHandle selectedFunction, bool instrumented) {
                const aclError launchStatus = launch(original, selectedFunction, instrumented);
                if (instrumented) {
                    ASCTOOL_DEBUG(
                        "[aclpti] pipeline replay launch api=%s instrumented=%d original=%p selected=%p status=%d",
                        apiName, static_cast<int>(instrumented), function, selectedFunction, launchStatus);
                }
                return launchStatus;
            };
            return profiling::GetReplayRuntime().Launch({function, blockDim, params.stream, 0, 0, -1, {}}, invoke);
        });
}

std::optional<uint64_t> GridSize(const dim3& grid)
{
    const uint64_t plane = static_cast<uint64_t>(grid.x) * grid.y;
    return grid.z != 0 && plane > std::numeric_limits<uint64_t>::max() / grid.z ?
               std::nullopt :
               std::optional<uint64_t>(plane * grid.z);
}

aclError AclrtLaunchKernelWithHostArgsHandler(
    aclrtFuncHandle funcHandle, std::uint32_t numBlocks, aclrtStream stream, aclrtLaunchKernelCfg* cfg, void* hostArgs,
    std::size_t argsSize, aclrtPlaceHolderInfo* placeHolderArray, std::size_t placeHolderNum)
{
    aclptiAclrtLaunchKernelWithHostArgsParams params{funcHandle, numBlocks, stream,           cfg,
                                                     hostArgs,   argsSize,  placeHolderArray, placeHolderNum};
    return InvokeLaunch<aclrtLaunchKernelWithHostArgsFunc>(
        ACLPTI_RUNTIME_CBID_aclrtLaunchKernelWithHostArgs, ACL_RT_API_aclrtLaunchKernelWithHostArgs,
        "aclrtLaunchKernelWithHostArgs", params, &aclptiAclrtLaunchKernelWithHostArgsParams::funcHandle, numBlocks,
        [&params](auto launch, aclrtFuncHandle function, bool instrumented) {
            ReplayLaunchArguments prepared;
            const auto status = prepared.PrepareHostArgs(
                function, instrumented, params.hostArgs, params.argsSize, params.placeHolderArray,
                params.placeHolderNum);
            if (status != ACL_SUCCESS) {
                return status;
            }
            void* hostArgs = instrumented ? prepared.hostArguments.data() : params.hostArgs;
            return launch(
                function, params.numBlocks, params.stream, params.cfg, hostArgs, prepared.argsSize,
                prepared.placeHolderArray, prepared.placeHolderNum);
        });
}

aclError AclrtLaunchSIMTKernelWithHostArgsHandler(
    void* func, dim3 gridDim, dim3 blockDim, std::size_t dynUbufSize, aclrtStream stream, aclrtLaunchKernelCfg* cfg,
    void* hostArgs, std::size_t argsSize, aclrtPlaceHolderInfo* placeHolderArray, std::size_t placeHolderNum)
{
    aclptiAclrtLaunchSIMTKernelWithHostArgsParams params{func, gridDim,  blockDim, dynUbufSize,      stream,
                                                         cfg,  hostArgs, argsSize, placeHolderArray, placeHolderNum};
    return InvokeLaunch<aclrtLaunchSIMTKernelWithHostArgsFunc>(
        ACLPTI_RUNTIME_CBID_aclrtLaunchSIMTKernelWithHostArgs, ACL_RT_API_aclrtLaunchSIMTKernelWithHostArgs,
        "aclrtLaunchSIMTKernelWithHostArgs", params, &aclptiAclrtLaunchSIMTKernelWithHostArgsParams::func,
        GridSize(gridDim), [&params](auto launch, aclrtFuncHandle function, bool instrumented) {
            ReplayLaunchArguments prepared;
            const auto status = prepared.PrepareHostArgs(
                function, instrumented, params.hostArgs, params.argsSize, params.placeHolderArray,
                params.placeHolderNum);
            if (status != ACL_SUCCESS) {
                return status;
            }
            void* hostArgs = instrumented ? prepared.hostArguments.data() : params.hostArgs;
            return launch(
                function, params.gridDim, params.blockDim, params.dynUbufSize, params.stream, params.cfg, hostArgs,
                prepared.argsSize, prepared.placeHolderArray, prepared.placeHolderNum);
        });
}

aclError AclrtLaunchKernelWithArgsArrayHandler(
    void* func, std::uint32_t numBlocks, aclrtStream stream, aclrtLaunchKernelCfg* cfg, void** args)
{
    aclptiAclrtLaunchKernelWithArgsArrayParams params{func, numBlocks, stream, cfg, args};
    return InvokeLaunch<aclrtLaunchKernelWithArgsArrayFunc>(
        ACLPTI_RUNTIME_CBID_aclrtLaunchKernelWithArgsArray, ACL_RT_API_aclrtLaunchKernelWithArgsArray,
        "aclrtLaunchKernelWithArgsArray", params, &aclptiAclrtLaunchKernelWithArgsArrayParams::func, numBlocks,
        [&params](auto launch, aclrtFuncHandle function, bool instrumented) {
            ReplayLaunchArguments prepared;
            const auto status = prepared.PrepareArgsArray(function, instrumented, params.args);
            if (status != ACL_SUCCESS) {
                return status;
            }
            return launch(function, params.numBlocks, params.stream, params.cfg, prepared.args);
        });
}

aclError AclrtLaunchSIMTKernelWithArgsArrayHandler(
    void* func, dim3 gridDim, dim3 blockDim, std::size_t dynUbufSize, aclrtStream stream, aclrtLaunchKernelCfg* cfg,
    void** args)
{
    aclptiAclrtLaunchSIMTKernelWithArgsArrayParams params{func, gridDim, blockDim, dynUbufSize, stream, cfg, args};
    return InvokeLaunch<aclrtLaunchSIMTKernelWithArgsArrayFunc>(
        ACLPTI_RUNTIME_CBID_aclrtLaunchSIMTKernelWithArgsArray, ACL_RT_API_aclrtLaunchSIMTKernelWithArgsArray,
        "aclrtLaunchSIMTKernelWithArgsArray", params, &aclptiAclrtLaunchSIMTKernelWithArgsArrayParams::func,
        GridSize(gridDim), [&params](auto launch, aclrtFuncHandle function, bool instrumented) {
            ReplayLaunchArguments prepared;
            const auto status = prepared.PrepareArgsArray(function, instrumented, params.args);
            if (status != ACL_SUCCESS) {
                return status;
            }
            return launch(
                function, params.gridDim, params.blockDim, params.dynUbufSize, params.stream, params.cfg,
                prepared.args);
        });
}

aclError AclrtMemcpyHandler(
    void* destination, std::size_t destinationSize, const void* source, std::size_t count, aclrtMemcpyKind kind)
{
    aclptiAclrtMemcpyParams params{destination, destinationSize, source, count, kind};
    return InvokeDeviceApi<aclrtMemcpyFunc>(
        ACLPTI_RUNTIME_CBID_aclrtMemcpy, ACL_RT_API_aclrtMemcpy, "aclrtMemcpy", params,
        [&params](aclrtMemcpyFunc function) {
            return function(params.dst, params.destMax, params.src, params.count, params.kind);
        });
}

aclError AclrtBinaryLoadFromDataHandler(
    const void* data, std::size_t length, const aclrtBinaryLoadOptions* options, aclrtBinHandle* binHandle)
{
    aclptiAclrtBinaryLoadFromDataParams params{data, length, options, binHandle};
    return InvokeRuntimeAndRecord<aclrtBinaryLoadFromDataFunc>(
        ACLPTI_RUNTIME_CBID_aclrtBinaryLoadFromData, ACL_RT_API_aclrtBinaryLoadFromData, "aclrtBinaryLoadFromData",
        params,
        [&params](aclrtBinaryLoadFromDataFunc original) {
            return original(params.data, params.length, params.options, params.binHandle);
        },
        [&params] {
            return profiling::GetReplayRuntime().RegisterBinary(
                params.data, params.length, params.options, *params.binHandle);
        });
}

aclError AclrtBinaryLoadFromFileHandler(const char* path, aclrtBinaryLoadOptions* options, aclrtBinHandle* binHandle)
{
    aclptiAclrtBinaryLoadFromFileParams params{path, options, binHandle};
    return InvokeRuntimeAndRecord<aclrtBinaryLoadFromFileFunc>(
        ACLPTI_RUNTIME_CBID_aclrtBinaryLoadFromFile, ACL_RT_API_aclrtBinaryLoadFromFile, "aclrtBinaryLoadFromFile",
        params,
        [&params](aclrtBinaryLoadFromFileFunc original) {
            return original(params.path, params.options, params.binHandle);
        },
        [&params] {
            return profiling::GetReplayRuntime().RegisterBinaryFromFile(params.path, params.options, *params.binHandle);
        });
}

aclError AclrtBinaryGetFunctionHandler(
    const aclrtBinHandle binHandle, const char* kernelName, aclrtFuncHandle* funcHandle)
{
    aclptiAclrtBinaryGetFunctionParams params{binHandle, kernelName, funcHandle};
    return InvokeRuntimeAndRecord<aclrtBinaryGetFunctionFunc>(
        ACLPTI_RUNTIME_CBID_aclrtBinaryGetFunction, ACL_RT_API_aclrtBinaryGetFunction, "aclrtBinaryGetFunction", params,
        [&params](aclrtBinaryGetFunctionFunc original) {
            return original(params.binHandle, params.kernelName, params.funcHandle);
        },
        [&params] {
            return profiling::GetReplayRuntime().RegisterBinaryFunction(
                params.binHandle, params.kernelName, *params.funcHandle);
        });
}

aclError AclrtBinaryEnumerateFunctionsHandler(
    const aclrtBinHandle binHandle, aclrtFuncHandle* funcHandles, std::uint32_t numFunctions)
{
    aclptiAclrtBinaryEnumerateFunctionsParams params{binHandle, funcHandles, numFunctions};
    return InvokeRuntimeAndRecord<aclrtBinaryEnumerateFunctionsFunc>(
        ACLPTI_RUNTIME_CBID_aclrtBinaryEnumerateFunctions, ACL_RT_API_aclrtBinaryEnumerateFunctions,
        "aclrtBinaryEnumerateFunctions", params,
        [&params](aclrtBinaryEnumerateFunctionsFunc original) {
            return original(params.binHandle, params.funcHandles, params.numFunctions);
        },
        [&params] {
            return profiling::GetReplayRuntime().RegisterEnumeratedFunctions(
                params.binHandle, params.funcHandles, params.numFunctions);
        });
}

aclError AclrtMallocHandler(void** devPtr, std::size_t size, aclrtMemMallocPolicy policy)
{
    aclptiAclrtMallocParams params{devPtr, size, policy};
    return InvokeAllocation<aclrtMallocFunc>(
        ACLPTI_RUNTIME_CBID_aclrtMalloc, ACL_RT_API_aclrtMalloc, "aclrtMalloc", params);
}

aclError AclrtMallocAlign32Handler(void** devPtr, std::size_t size, aclrtMemMallocPolicy policy)
{
    aclptiAclrtMallocAlign32Params params{devPtr, size, policy};
    return InvokeAllocation<aclrtMallocAlign32Func>(
        ACLPTI_RUNTIME_CBID_aclrtMallocAlign32, ACL_RT_API_aclrtMallocAlign32, "aclrtMallocAlign32", params);
}

aclError AclrtMallocWithCfgHandler(void** devPtr, std::size_t size, aclrtMemMallocPolicy policy, aclrtMallocConfig* cfg)
{
    aclptiAclrtMallocWithCfgParams params{devPtr, size, policy, cfg};
    return InvokeAllocation<aclrtMallocWithCfgFunc>(
        ACLPTI_RUNTIME_CBID_aclrtMallocWithCfg, ACL_RT_API_aclrtMallocWithCfg, "aclrtMallocWithCfg", params);
}

aclError AclrtMemsetHandler(void* devPtr, std::size_t maxCount, std::int32_t value, std::size_t count)
{
    aclptiAclrtMemsetParams params{devPtr, maxCount, value, count};
    return InvokeDeviceApi<aclrtMemsetFunc>(
        ACLPTI_RUNTIME_CBID_aclrtMemset, ACL_RT_API_aclrtMemset, "aclrtMemset", params,
        [&params](aclrtMemsetFunc function) {
            return function(params.devPtr, params.maxCount, params.value, params.count);
        });
}

aclError AclrtFreeHandler(void* devPtr)
{
    aclptiAclrtFreeParams params{devPtr};
    return InvokeRuntimeApi<KernelCallPolicy, aclrtFreeFunc>(
        ACLPTI_RUNTIME_CBID_aclrtFree, ACL_RT_API_aclrtFree, "aclrtFree", params,
        [&params](aclrtFreeFunc function) { return profiling::GetReplayRuntime().Free(params.devPtr, function); });
}

aclError AclrtResetDeviceHandler(std::int32_t deviceId)
{
    aclptiAclrtResetDeviceParams params{deviceId};
    return InvokeRuntimeApi<KernelCallPolicy, aclrtResetDeviceFunc>(
        ACLPTI_RUNTIME_CBID_aclrtResetDevice, ACL_RT_API_aclrtResetDevice, "aclrtResetDevice", params,
        [&](aclrtResetDeviceFunc original) {
            return profiling::GetReplayRuntime().ResetDevice(
                params.deviceId, [&] { return original(params.deviceId); });
        });
}

aclError AclrtResetDeviceForceHandler(std::int32_t deviceId)
{
    const auto original =
        reinterpret_cast<aclrtResetDeviceForceFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtResetDeviceForce));
    return original == nullptr ?
               ACL_ERROR_INTERNAL_ERROR :
               profiling::GetReplayRuntime().ResetDevice(deviceId, [&] { return original(deviceId); });
}

aclError AclrtBinaryGetFunctionByEntryHandler(
    aclrtBinHandle binHandle, std::uint64_t funcEntry, aclrtFuncHandle* funcHandle)
{
    aclptiAclrtBinaryGetFunctionByEntryParams params{binHandle, funcEntry, funcHandle};
    return InvokeRuntimeAndRecord<aclrtBinaryGetFunctionByEntryFunc>(
        ACLPTI_RUNTIME_CBID_aclrtBinaryGetFunctionByEntry, ACL_RT_API_aclrtBinaryGetFunctionByEntry,
        "aclrtBinaryGetFunctionByEntry", params,
        [&params](aclrtBinaryGetFunctionByEntryFunc original) {
            return original(params.binHandle, params.funcEntry, params.funcHandle);
        },
        [&params] {
            return profiling::GetReplayRuntime().RegisterBinaryFunction(
                params.binHandle, params.funcEntry, *params.funcHandle);
        });
}

aclError AclrtLaunchKernelHandler(
    aclrtFuncHandle function, std::uint32_t blockCount, const void* argsData, std::size_t argsSize, aclrtStream stream)
{
    aclptiAclrtLaunchKernelParams params{function, blockCount, argsData, argsSize, stream};
    return InvokeLaunch<aclrtLaunchKernelFunc>(
        ACLPTI_RUNTIME_CBID_aclrtLaunchKernel, ACL_RT_API_aclrtLaunchKernel, "aclrtLaunchKernel", params,
        &aclptiAclrtLaunchKernelParams::funcHandle, blockCount,
        [&params](auto launch, aclrtFuncHandle function, bool instrumented) {
            ReplayLaunchArguments prepared;
            const auto status = prepared.PrepareHostArgs(function, instrumented, params.argsData, params.argsSize);
            if (status != ACL_SUCCESS) {
                return status;
            }
            const void* argsData = instrumented ? prepared.hostArguments.data() : params.argsData;
            return launch(function, params.numBlocks, argsData, prepared.argsSize, params.stream);
        });
}

aclError AclrtLaunchKernelWithConfigHandler(
    aclrtFuncHandle function, uint32_t numBlocks, aclrtStream stream, aclrtLaunchKernelCfg* config,
    aclrtArgsHandle args, void* reserve)
{
    aclptiAclrtLaunchKernelWithConfigParams params{function, numBlocks, stream, config, args, reserve};
    return InvokeLaunch<aclrtLaunchKernelWithConfigFunc>(
        ACLPTI_RUNTIME_CBID_aclrtLaunchKernelWithConfig, ACL_RT_API_aclrtLaunchKernelWithConfig,
        "aclrtLaunchKernelWithConfig", params, &aclptiAclrtLaunchKernelWithConfigParams::funcHandle, numBlocks,
        [&params](auto launch, aclrtFuncHandle selected, bool instrumented) {
            return instrumented ?
                       ACL_ERROR_FEATURE_UNSUPPORTED :
                       launch(selected, params.numBlocks, params.stream, params.cfg, params.argsHandle, params.reserve);
        });
}

aclError AclrtGetFuncBySymbolHandler(const void* symbol, aclrtFuncHandle* funcHandle)
{
    aclptiAclrtGetFuncBySymbolParams params{symbol, funcHandle};
    return InvokeRuntimeAndRecord<aclrtGetFuncBySymbolFunc>(
        ACLPTI_RUNTIME_CBID_aclrtGetFuncBySymbol, ACL_RT_API_aclrtGetFuncBySymbol, "aclrtGetFuncBySymbol", params,
        [&params](aclrtGetFuncBySymbolFunc original) { return original(params.symbol, params.funcHandle); },
        [&params] { return profiling::GetReplayRuntime().RegisterSymbolFunction(*params.funcHandle); });
}

aclError AclrtBinaryUnLoadHandler(aclrtBinHandle binHandle)
{
    aclptiAclrtBinaryUnLoadParams params{binHandle};
    return InvokeRuntimeApi<KernelCallPolicy, aclrtBinaryUnLoadFunc>(
        ACLPTI_RUNTIME_CBID_aclrtBinaryUnLoad, ACL_RT_API_aclrtBinaryUnLoad, "aclrtBinaryUnLoad", params,
        [&params](aclrtBinaryUnLoadFunc original) -> aclError {
            auto& runtime = profiling::GetReplayRuntime();
            profiling::BinaryRegistry::UnloadContext context;
            const auto prepareStatus = runtime.PrepareBinaryUnload(params.binHandle, context);
            if (prepareStatus != ACLPTI_SUCCESS) {
                return MapProfilingResult(prepareStatus);
            }
            const aclError status = original(params.binHandle);
            if (status != ACL_SUCCESS) {
                return status; // The context releases the lock and retains the record for retry.
            }
            return MapProfilingResult(runtime.CompleteBinaryUnload(context));
        });
}

aclError AclrtSynchronizeStreamHandler(aclrtStream stream)
{
    aclptiAclrtSynchronizeStreamParams params{stream};
    return InvokeRuntimeApi<KernelCallPolicy, aclrtSynchronizeStreamFunc>(
        ACLPTI_RUNTIME_CBID_aclrtSynchronizeStream, ACL_RT_API_aclrtSynchronizeStream, "aclrtSynchronizeStream", params,
        [&params](aclrtSynchronizeStreamFunc function) { return function(params.stream); });
}

} // namespace

RuntimeHandlerSet BuildKernelRuntimeHandlers()
{
    auto handlers = MakeForwardingHandlers<KernelCallPolicy>();
    handlers.synchronizeStream = &AclrtSynchronizeStreamHandler;
    handlers.launchKernelWithHostArgs = &AclrtLaunchKernelWithHostArgsHandler;
    handlers.launchSIMTKernelWithHostArgs = &AclrtLaunchSIMTKernelWithHostArgsHandler;
    handlers.launchKernelWithArgsArray = &AclrtLaunchKernelWithArgsArrayHandler;
    handlers.launchSIMTKernelWithArgsArray = &AclrtLaunchSIMTKernelWithArgsArrayHandler;
    handlers.memoryCopyHandler = &AclrtMemcpyHandler;
    handlers.binaryLoadFromData = &AclrtBinaryLoadFromDataHandler;
    handlers.binaryLoadFromFile = &AclrtBinaryLoadFromFileHandler;
    handlers.binaryGetFunction = &AclrtBinaryGetFunctionHandler;
    handlers.binaryEnumerateFunctions = &AclrtBinaryEnumerateFunctionsHandler;
    handlers.malloc = &AclrtMallocHandler;
    handlers.mallocAlign32 = &AclrtMallocAlign32Handler;
    handlers.mallocWithCfg = &AclrtMallocWithCfgHandler;
    handlers.memorySetHandler = &AclrtMemsetHandler;
    handlers.free = &AclrtFreeHandler;
    handlers.resetDevice = &AclrtResetDeviceHandler;
    handlers.resetDeviceForce = &AclrtResetDeviceForceHandler;
    handlers.memcpyAsync = &AclrtMemcpyAsyncHandler;
    handlers.memsetAsync = &AclrtMemsetAsyncHandler;
    handlers.recordEvent = &AclrtRecordEventHandler;
    handlers.streamWaitEvent = &AclrtStreamWaitEventHandler;
    handlers.binaryGetFunctionByEntry = &AclrtBinaryGetFunctionByEntryHandler;
    handlers.launchKernel = &AclrtLaunchKernelHandler;
    handlers.launchKernelWithConfig = &AclrtLaunchKernelWithConfigHandler;
    handlers.getFuncBySymbol = &AclrtGetFuncBySymbolHandler;
    handlers.binaryUnLoad = &AclrtBinaryUnLoadHandler;
    return handlers;
}
} // namespace aclpti::handler

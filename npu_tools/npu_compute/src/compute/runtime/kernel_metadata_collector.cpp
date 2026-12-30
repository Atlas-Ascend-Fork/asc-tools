/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "runtime/kernel_metadata_collector.h"
#include "acl_pti/initialization.h"
#include "file_io.h"

#include <array>
#include <limits>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fstream>
#include <string_view>

namespace npucompute {
namespace {

constexpr uint32_t KERNEL_TYPE_METADATA_TAG = 1U;
constexpr uint32_t MIX_RATIO_METADATA_TAG = 3U;
constexpr uint32_t CUBE_KERNEL_TYPE = 2U;
constexpr uint32_t VECTOR_KERNEL_TYPE = 3U;
constexpr uint32_t MIX_CUBE_MAIN_KERNEL_TYPE = 4U;
constexpr uint32_t MIX_VECTOR_MAIN_KERNEL_TYPE = 5U;
constexpr uint32_t CUBE_ROLLBACK_KERNEL_TYPE = 6U;
constexpr uint32_t VECTOR_ROLLBACK_KERNEL_TYPE = 7U;
constexpr std::size_t SOC_NAME_PREFIX_BYTES = 11U;
constexpr std::size_t MIX_RATIO_COUNT = 2U;
constexpr uint16_t PURE_KERNEL_RATIO = 1U;
constexpr uint16_t DISABLED_KERNEL_RATIO = 0U;
constexpr uint16_t MIX_VECTOR_RATIO = 2U;

template <typename Value>
bool ReadElfValue(std::ifstream& input, uint64_t offset, uint64_t fileSize, Value& value)
{
    if (offset > fileSize || sizeof(value) > fileSize - offset) {
        return false;
    }
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset));
    return static_cast<bool>(input.read(reinterpret_cast<char*>(&value), sizeof(value)));
}

bool ReadElfHeader(std::ifstream& input, uint64_t fileSize, Elf64_Ehdr& header)
{
    return ReadElfValue(input, 0, fileSize, header) && std::memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 &&
           header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_ident[EI_DATA] == ELFDATA2LSB &&
           header.e_shentsize == sizeof(Elf64_Shdr) && (header.e_type == ET_DYN || header.e_type == ET_EXEC) &&
           header.e_shoff <= fileSize && header.e_shnum <= (fileSize - header.e_shoff) / sizeof(Elf64_Shdr);
}

bool IsSymbolTable(const Elf64_Shdr& section, uint64_t fileSize)
{
    return (section.sh_type == SHT_SYMTAB || section.sh_type == SHT_DYNSYM) &&
           section.sh_entsize == sizeof(Elf64_Sym) && section.sh_offset <= fileSize &&
           section.sh_size <= fileSize - section.sh_offset;
}

bool ReadStringTable(
    std::ifstream& input, const Elf64_Ehdr& header, uint64_t fileSize, const Elf64_Shdr& section, Elf64_Shdr& strings)
{
    return section.sh_link < header.e_shnum &&
           ReadElfValue(input, header.e_shoff + section.sh_link * sizeof(strings), fileSize, strings) &&
           strings.sh_type == SHT_STRTAB && strings.sh_offset <= fileSize &&
           strings.sh_size <= fileSize - strings.sh_offset;
}

bool ReadFunctionName(std::ifstream& input, const Elf64_Shdr& strings, uint32_t nameOffset, std::string& name)
{
    input.seekg(static_cast<std::streamoff>(strings.sh_offset + nameOffset));
    for (uint64_t remaining = strings.sh_size - nameOffset; remaining > 0; --remaining) {
        char character = 0;
        if (!input.get(character)) {
            break;
        }
        if (character == '\0') {
            return true;
        }
        name += character;
    }
    return false;
}

bool FindFunctionInTable(
    std::ifstream& input, uint64_t fileSize, const Elf64_Ehdr& header, uint64_t address, const Elf64_Shdr& section,
    std::string& name)
{
    if (!IsSymbolTable(section, fileSize)) {
        return false;
    }
    Elf64_Shdr strings{};
    if (!ReadStringTable(input, header, fileSize, section, strings)) {
        return false;
    }
    for (uint64_t index = 0; index < section.sh_size / sizeof(Elf64_Sym); ++index) {
        Elf64_Sym entry{};
        if (!ReadElfValue(input, section.sh_offset + index * sizeof(entry), fileSize, entry) ||
            entry.st_value != address || ELF64_ST_TYPE(entry.st_info) != STT_FUNC || entry.st_shndx == SHN_UNDEF ||
            entry.st_name >= strings.sh_size) {
            continue;
        }
        name.clear();
        if (ReadFunctionName(input, strings, entry.st_name, name)) {
            return true;
        }
    }
    return false;
}

std::string ResolveSymbolName(const void* symbol)
{
    Dl_info info{};
    if (symbol == nullptr || ::dladdr(symbol, &info) == 0) {
        return {};
    }
    if (info.dli_saddr == symbol && info.dli_sname != nullptr) {
        return info.dli_sname;
    }
    if (info.dli_fname == nullptr) {
        return {};
    }
    if (!asctools::security::ValidatePath(info.dli_fname, asctools::security::PathKind::ExistingFile)) {
        return {};
    }
    std::ifstream input(info.dli_fname, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() < 0) {
        return {};
    }
    const auto fileSize = static_cast<uint64_t>(input.tellg());
    Elf64_Ehdr header{};
    if (!ReadElfHeader(input, fileSize, header)) {
        return {};
    }
    const uint64_t address = reinterpret_cast<uintptr_t>(symbol) -
                             (header.e_type == ET_DYN ? reinterpret_cast<uintptr_t>(info.dli_fbase) : 0);
    for (uint16_t sectionIndex = 0; sectionIndex < header.e_shnum; ++sectionIndex) {
        Elf64_Shdr section{};
        if (ReadElfValue(input, header.e_shoff + sectionIndex * sizeof(section), fileSize, section)) {
            std::string name;
            if (FindFunctionInTable(input, fileSize, header, address, section, name)) {
                return name;
            }
        }
    }
    return {};
}

std::optional<uint64_t> GridSize(const dim3& grid)
{
    uint64_t size = grid.x;
    for (const uint64_t dimension : {static_cast<uint64_t>(grid.y), static_cast<uint64_t>(grid.z)}) {
        if (dimension != 0 && size > std::numeric_limits<uint64_t>::max() / dimension) {
            return std::nullopt;
        }
        size *= dimension;
    }
    return size;
}

std::optional<std::string> ResolveRuntimeFunctionName(aclrtFuncHandle function)
{
    constexpr std::size_t kFunctionNameCapacity = 4096;
    std::array<char, kFunctionNameCapacity> name{};
    const aclError status = aclrtGetFunctionName(function, static_cast<uint32_t>(name.size()), name.data());
    if (status != ACL_SUCCESS || name.front() == '\0' || name.back() != '\0') {
        return std::nullopt;
    }
    return std::string(name.data());
}

template <typename Function>
Function OriginalRuntimeFunction(const std::string& name)
{
    aclrtApiFunc original = nullptr;
    if (aclrtApiInjectionGetFunc(name.c_str(), &original, nullptr) != ACL_SUCCESS) {
        return nullptr;
    }
    return reinterpret_cast<Function>(reinterpret_cast<void*>(original));
}

// rtFunctionMetaType and payloads from CANN rt_external_base.h and kernel metadata:
// tag 1 is a uint32 kernel type; tag 3 is uint16 AIC ratio followed by uint16 AIV ratio.
template <typename Value>
std::optional<Value> FunctionMetadata(aclrtFuncHandle function, uint32_t tag)
{
    using GetSize = int32_t (*)(const void*, uint32_t, std::size_t*);
    using GetData = int32_t (*)(const void*, uint32_t, void*, uint32_t);
    const auto getSize = reinterpret_cast<GetSize>(::dlsym(RTLD_DEFAULT, "rtFunctionGetMetaInfoSize"));
    const auto getData = reinterpret_cast<GetData>(::dlsym(RTLD_DEFAULT, "rtFunctionGetMetaInfo"));
    std::size_t size = 0;
    Value value{};
    if (getSize == nullptr || getData == nullptr || getSize(function, tag, &size) != 0 || size != sizeof(Value) ||
        getData(function, tag, &value, sizeof(Value)) != 0) {
        return std::nullopt;
    }
    return value;
}

bool SupportsMixDimension(std::string_view soc)
{
    return soc.compare(0, SOC_NAME_PREFIX_BYTES, "Ascend950PR") == 0 ||
           soc.compare(0, SOC_NAME_PREFIX_BYTES, "Ascend950DT") == 0;
}

std::optional<uint64_t> MixDimension(uint64_t blocks, uint16_t aivRatio)
{
    if (blocks == 0 || aivRatio == 0 || blocks > std::numeric_limits<uint64_t>::max() / aivRatio) {
        return std::nullopt;
    }
    return blocks * aivRatio;
}

std::optional<KernelKind> RuntimeKernelKind(int64_t type)
{
    switch (type) {
        case ACL_KERNEL_TYPE_CUBE:
            return KernelKind::Cube;
        case ACL_KERNEL_TYPE_VECTOR:
            return KernelKind::Vector;
        case ACL_KERNEL_TYPE_MIX:
            return KernelKind::Mix;
        default:
            return std::nullopt;
    }
}

std::optional<KernelKind> MetadataKernelKind(uint32_t type)
{
    switch (type) {
        case CUBE_KERNEL_TYPE:
        case CUBE_ROLLBACK_KERNEL_TYPE:
            return KernelKind::Cube;
        case VECTOR_KERNEL_TYPE:
        case VECTOR_ROLLBACK_KERNEL_TYPE:
            return KernelKind::Vector;
        case MIX_CUBE_MAIN_KERNEL_TYPE:
        case MIX_VECTOR_MAIN_KERNEL_TYPE:
            return KernelKind::Mix;
        default:
            return std::nullopt;
    }
}

void ApplyKernelRatio(const std::array<uint16_t, MIX_RATIO_COUNT>& ratio, KernelMetadata& metadata)
{
    const uint16_t aicRatio = ratio[0];
    const uint16_t aivRatio = ratio[1];
    // The supported 950 ratios are {1,0}, {0,1}, {1,1} and {1,2}.
    // Pure kernels keep their launch Block Dim; only MIX has an additional AIV dimension.
    if (aicRatio == PURE_KERNEL_RATIO && aivRatio == DISABLED_KERNEL_RATIO) {
        metadata.kind = KernelKind::Cube;
    } else if (aicRatio == DISABLED_KERNEL_RATIO && aivRatio == PURE_KERNEL_RATIO) {
        metadata.kind = KernelKind::Vector;
    } else if (aicRatio == PURE_KERNEL_RATIO && (aivRatio == PURE_KERNEL_RATIO || aivRatio == MIX_VECTOR_RATIO)) {
        metadata.kind = KernelKind::Mix;
        if (metadata.blockDim) {
            metadata.mixBlockDim = MixDimension(*metadata.blockDim, aivRatio);
        }
    }
}

struct FunctionLookupData {
    aclrtBinHandle binHandle = nullptr;
    aclrtFuncHandle* funcHandle = nullptr;
    std::string kernelName;
    bool hasKernelName = false;
};

bool ReadFunctionLookup(aclptiCallbackId cbid, const aclptiCallbackData& data, FunctionLookupData& lookup)
{
    if (cbid == ACLPTI_RUNTIME_CBID_aclrtBinaryGetFunction) {
        const auto& params = *static_cast<const aclptiAclrtBinaryGetFunctionParams*>(data.functionParams);
        lookup.binHandle = params.binHandle;
        lookup.hasKernelName = params.kernelName != nullptr;
        if (lookup.hasKernelName) {
            lookup.kernelName = params.kernelName;
        }
        lookup.funcHandle = params.funcHandle;
        return true;
    }
    if (cbid == ACLPTI_RUNTIME_CBID_aclrtBinaryGetFunctionByEntry) {
        const auto& params = *static_cast<const aclptiAclrtBinaryGetFunctionByEntryParams*>(data.functionParams);
        lookup.binHandle = params.binHandle;
        lookup.funcHandle = params.funcHandle;
        if (data.callbackSite == ACLPTI_API_ENTER) {
            // Entry lookup has no kernel name parameter; keep a stable diagnostic name for OpInfoSummary.
            lookup.kernelName = "entry_" + std::to_string(params.funcEntry);
            lookup.hasKernelName = true;
        }
        return true;
    }
    if (cbid == ACLPTI_RUNTIME_CBID_aclrtGetFuncBySymbol) {
        const auto& params = *static_cast<const aclptiAclrtGetFuncBySymbolParams*>(data.functionParams);
        lookup.funcHandle = params.funcHandle;
        if (data.callbackSite == ACLPTI_API_ENTER) {
            lookup.kernelName = ResolveSymbolName(params.symbol);
            lookup.hasKernelName = !lookup.kernelName.empty();
        }
        return true;
    }
    return false;
}

bool HandleEnumeratedFunctions(
    aclptiCallbackId cbid, const aclptiCallbackData& data,
    std::map<aclrtFuncHandle, std::pair<aclrtBinHandle, std::string>>& names)
{
    if (cbid != ACLPTI_RUNTIME_CBID_aclrtBinaryEnumerateFunctions) {
        return false;
    }
    if (data.callbackSite != ACLPTI_API_EXIT || data.retval != ACL_SUCCESS) {
        return true;
    }
    const auto& params = *static_cast<const aclptiAclrtBinaryEnumerateFunctionsParams*>(data.functionParams);
    if (params.funcHandles == nullptr) {
        return true;
    }
    for (uint32_t index = 0; index < params.numFunctions; ++index) {
        const auto function = params.funcHandles[index];
        if (function == nullptr) {
            continue;
        }
        const auto name = ResolveRuntimeFunctionName(function);
        if (name.has_value()) {
            names[function] = {params.binHandle, *name};
        }
    }
    return true;
}

bool ReadLaunchMetadata(
    aclptiCallbackId cbid, const aclptiCallbackData& data, aclrtFuncHandle* handle, KernelMetadata* candidate)
{
    switch (cbid) {
        case ACLPTI_RUNTIME_CBID_aclrtLaunchKernel: {
            const auto& params = *static_cast<const aclptiAclrtLaunchKernelParams*>(data.functionParams);
            *handle = params.funcHandle;
            candidate->blockDim = params.numBlocks;
            return true;
        }
        case ACLPTI_RUNTIME_CBID_aclrtLaunchKernelWithConfig: {
            const auto& params = *static_cast<const aclptiAclrtLaunchKernelWithConfigParams*>(data.functionParams);
            *handle = params.funcHandle;
            candidate->blockDim = params.numBlocks;
            return true;
        }
        case ACLPTI_RUNTIME_CBID_aclrtLaunchKernelWithHostArgs: {
            const auto& params = *static_cast<const aclptiAclrtLaunchKernelWithHostArgsParams*>(data.functionParams);
            *handle = params.funcHandle;
            candidate->blockDim = params.numBlocks;
            return true;
        }
        case ACLPTI_RUNTIME_CBID_aclrtLaunchKernelWithArgsArray: {
            const auto& params = *static_cast<const aclptiAclrtLaunchKernelWithArgsArrayParams*>(data.functionParams);
            *handle = static_cast<aclrtFuncHandle>(params.func);
            candidate->blockDim = params.numBlocks;
            return true;
        }
        case ACLPTI_RUNTIME_CBID_aclrtLaunchSIMTKernelWithHostArgs: {
            const auto& params =
                *static_cast<const aclptiAclrtLaunchSIMTKernelWithHostArgsParams*>(data.functionParams);
            *handle = static_cast<aclrtFuncHandle>(params.func);
            candidate->blockDim = GridSize(params.gridDim);
            return true;
        }
        case ACLPTI_RUNTIME_CBID_aclrtLaunchSIMTKernelWithArgsArray: {
            const auto& params =
                *static_cast<const aclptiAclrtLaunchSIMTKernelWithArgsArrayParams*>(data.functionParams);
            *handle = static_cast<aclrtFuncHandle>(params.func);
            candidate->blockDim = GridSize(params.gridDim);
            return true;
        }
        default:
            return false;
    }
}

void CollectExecutionMetadata(aclrtFuncHandle function, KernelMetadata& metadata)
{
    if (function == nullptr) {
        return;
    }
    using GetAttribute = aclError (*)(const void*, aclrtFuncAttribute, int64_t*);
    const auto getAttribute = OriginalRuntimeFunction<GetAttribute>("aclrtGetFunctionAttribute");
    int64_t type = -1;
    if (getAttribute != nullptr && getAttribute(function, ACL_FUNC_ATTR_KERNEL_TYPE, &type) == ACL_SUCCESS) {
        const auto kind = RuntimeKernelKind(type);
        if (kind) {
            metadata.kind = kind;
        }
    }
    const auto rawType = FunctionMetadata<uint32_t>(function, KERNEL_TYPE_METADATA_TAG);
    const auto rawKind = rawType ? MetadataKernelKind(*rawType) : std::nullopt;
    if (!metadata.kind) {
        metadata.kind = rawKind;
    }
    // Pure kernels need not contain MIX_TASK_RATION. Querying this absent tag
    // produces an EE1014 runtime error even though the kernel itself is valid.
    if (rawKind && *rawKind != KernelKind::Mix) {
        return;
    }
    using GetSoc = const char* (*)();
    const auto getSoc = OriginalRuntimeFunction<GetSoc>("aclrtGetSocName");
    const auto* socName = getSoc != nullptr ? getSoc() : nullptr;
    const std::string soc = socName == nullptr ? "" : socName;
    if (!SupportsMixDimension(soc)) {
        return;
    }
    // npu-compute supports 950 only; ACL_FUNC_ATTR_KERNEL_RATIO is unsupported on this product.
    const auto rawRatio = FunctionMetadata<std::array<uint16_t, MIX_RATIO_COUNT>>(function, MIX_RATIO_METADATA_TAG);
    if (!rawRatio) {
        return;
    }
    ApplyKernelRatio(*rawRatio, metadata);
}

} // namespace

void KernelMetadataCollector::OnCallback(aclptiCallbackId cbid, const aclptiCallbackData& data)
{
    if (data.functionParams == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (frozen_) {
        return;
    }
    if (HandleEnumeratedFunctions(cbid, data, names_)) {
        return;
    }
    if (HandleFunctionLookupCallback(cbid, data)) {
        return;
    }
    if (data.callbackSite == ACLPTI_API_EXIT) {
        HandleCallbackExit(cbid, data);
        return;
    }
    if (data.callbackSite != ACLPTI_API_ENTER) {
        return;
    }
    HandleKernelLaunchCallback(cbid, data);
}

bool KernelMetadataCollector::HandleFunctionLookupCallback(aclptiCallbackId cbid, const aclptiCallbackData& data)
{
    FunctionLookupData lookup;
    if (!ReadFunctionLookup(cbid, data, lookup)) {
        return false;
    }
    if (lookup.funcHandle == nullptr) {
        return true;
    }
    if (data.callbackSite == ACLPTI_API_ENTER) {
        pendingNames_.erase(lookup.funcHandle);
        if (lookup.hasKernelName) {
            pendingNames_[lookup.funcHandle] = {lookup.binHandle, std::move(lookup.kernelName)};
        }
    } else if (data.callbackSite == ACLPTI_API_EXIT) {
        const auto pending = pendingNames_.find(lookup.funcHandle);
        if (pending != pendingNames_.end()) {
            if (data.retval == ACL_SUCCESS && *lookup.funcHandle != nullptr) {
                auto resolved = pending->second;
                if (cbid == ACLPTI_RUNTIME_CBID_aclrtBinaryGetFunctionByEntry) {
                    const auto runtimeName = ResolveRuntimeFunctionName(*lookup.funcHandle);
                    if (runtimeName.has_value()) {
                        resolved.second = *runtimeName;
                    }
                }
                names_[*lookup.funcHandle] = std::move(resolved);
            }
            pendingNames_.erase(pending);
        }
    }
    return true;
}

void KernelMetadataCollector::HandleCallbackExit(aclptiCallbackId cbid, const aclptiCallbackData& data)
{
    if (launchPending_ && cbid == pendingLaunchCbid_) {
        if (data.retval == ACL_SUCCESS) {
            frozen_ = true;
        } else {
            metadata_ = {};
        }
        launchPending_ = false;
    }
    if (data.retval != ACL_SUCCESS || cbid != ACLPTI_RUNTIME_CBID_aclrtBinaryUnLoad) {
        return;
    }
    const auto& params = *static_cast<const aclptiAclrtBinaryUnLoadParams*>(data.functionParams);
    for (auto iterator = names_.begin(); iterator != names_.end();) {
        if (iterator->second.first == params.binHandle) {
            iterator = names_.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

std::optional<KernelMetadataCollector::LaunchObservation> KernelMetadataCollector::ObserveLaunch(
    aclptiCallbackId cbid, const aclptiCallbackData& data)
{
    if (data.functionParams == nullptr) {
        return std::nullopt;
    }
    aclrtFuncHandle handle = nullptr;
    LaunchObservation observation;
    bool launched = false;
    if (data.callbackSite == ACLPTI_API_EXIT && data.retval == ACL_SUCCESS) {
        launched = ReadLaunchMetadata(cbid, data, &handle, &observation.metadata);
    }
    // Query the thread's last task before any other Runtime query can replace its identity.
    if (launched) {
        using GetTask = decltype(&aclrtGetThreadLastTaskIdAndStreamId);
        static const auto getTask =
            reinterpret_cast<GetTask>(::dlsym(RTLD_DEFAULT, "aclrtGetThreadLastTaskIdAndStreamId"));
        uint32_t task = 0;
        uint32_t stream = 0;
        if (getTask != nullptr && getTask(&task, &stream) == ACL_SUCCESS) {
            observation.taskId = task;
            observation.streamId = stream;
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (HandleEnumeratedFunctions(cbid, data, names_)) {
        return std::nullopt;
    }
    if (HandleFunctionLookupCallback(cbid, data) || data.callbackSite != ACLPTI_API_EXIT) {
        return std::nullopt;
    }
    HandleCallbackExit(cbid, data);
    if (!launched) {
        return std::nullopt;
    }
    CollectLaunchMetadata(handle, observation.metadata, true);
    return observation;
}

void KernelMetadataCollector::CollectLaunchMetadata(aclrtFuncHandle handle, KernelMetadata& candidate, bool resolveName)
{
    int32_t deviceId = 0;
    if (aclrtGetDevice(&deviceId) == ACL_SUCCESS) {
        candidate.deviceId = deviceId;
    }
    const auto found = names_.find(handle);
    if (found != names_.end()) {
        candidate.name = found->second.second;
    } else if (resolveName && handle != nullptr) {
        candidate.name = ResolveRuntimeFunctionName(handle);
    }
    CollectExecutionMetadata(handle, candidate);
}

void KernelMetadataCollector::HandleKernelLaunchCallback(aclptiCallbackId cbid, const aclptiCallbackData& data)
{
    aclrtFuncHandle handle = nullptr;
    KernelMetadata candidate;
    if (!ReadLaunchMetadata(cbid, data, &handle, &candidate)) {
        return;
    }
    CollectLaunchMetadata(handle, candidate, false);
    metadata_ = std::move(candidate);
    pendingLaunchCbid_ = cbid;
    launchPending_ = true;
}

KernelMetadata KernelMetadataCollector::Snapshot()
{
    std::lock_guard<std::mutex> lock(mutex_);
    frozen_ = true;
    return metadata_;
}

KernelMetadata KernelMetadataCollector::CaptureKernel(const aclpti::initialization::KernelLaunchInfo& launch)
{
    KernelMetadata metadata;
    if (!launch.name.empty()) {
        metadata.name = launch.name;
    }
    metadata.blockDim = launch.blockDim;
    metadata.deviceId = launch.deviceId;
    metadata.kernelId = launch.kernelId;
    metadata.launchId = launch.launchId;
    using GetStreamId = aclError (*)(aclrtStream, int32_t*);
    static const auto getStreamId = reinterpret_cast<GetStreamId>(::dlsym(RTLD_DEFAULT, "aclrtStreamGetId"));
    static const auto getLegacyStreamId = reinterpret_cast<GetStreamId>(::dlsym(RTLD_DEFAULT, "rtGetStreamId"));
    int32_t streamId = -1;
    if ((getStreamId != nullptr && getStreamId(launch.stream, &streamId) == ACL_SUCCESS && streamId >= 0) ||
        (getLegacyStreamId != nullptr && getLegacyStreamId(launch.stream, &streamId) == ACL_SUCCESS && streamId >= 0)) {
        metadata.streamId = streamId;
    }
    CollectExecutionMetadata(launch.function, metadata);
    return metadata;
}

} // namespace npucompute

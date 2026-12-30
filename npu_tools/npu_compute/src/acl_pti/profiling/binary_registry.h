/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_BINARY_REGISTRY_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_BINARY_REGISTRY_H

#include "injection/injection_hook.h"
#include "simt_warp_source_registry.h"
#include "aclpti/aclpti_data.h"
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <memory>
#include <optional>
#include <string>
#include "pm_sampling_instruction_map.h"
#include <unordered_map>
#include <vector>

namespace aclpti::profiling {

struct PmSamplingBinaryImage {
    std::vector<char> originalElf;
    std::vector<char> companionElf;
    PmSamplingInstructionMap instructions;
    std::string companionError;
};

struct PmSamplingBinarySnapshot {
    std::shared_ptr<const PmSamplingBinaryImage> image;
    std::uint64_t elfEntry = 0;
    std::uint64_t originalEntry = 0;
    std::uint64_t aicRuntimeEntry = 0;
    std::uint64_t aivRuntimeEntry = 0;
    std::string kernelName;
    std::string error;
    std::string companionError;
};

// Original image and launch locator; capturing this does not require a device/context.
struct BinarySource {
    std::shared_ptr<const std::vector<char>> image;
    std::vector<aclrtBinaryLoadOption> options;
    std::string name;
    std::optional<std::uint64_t> entry;
};

class BinaryRegistry {
public:
    // Holds the registry lock through the original Runtime unload. Destroy without
    // completing on original failure; complete only after original unload succeeds.
    class UnloadContext {
        friend class BinaryRegistry;
        std::unique_lock<std::mutex> lock_;
        aclrtBinHandle binary_ = nullptr;
    };
    aclptiResult RegisterBinary(
        const void* data, std::size_t size, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary,
        bool pmSampling = false, bool pipeline = true, bool sourceCounter = false, bool captureForWarp = false);
    aclptiResult RegisterBinaryFromFile(
        const char* path, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary, bool pmSampling = false,
        bool pipeline = true, bool sourceCounter = false, bool captureForWarp = false);
    aclptiResult RegisterBinaryFunction(aclrtBinHandle binary, const char* name, aclrtFuncHandle function);
    aclptiResult RegisterBinaryFunction(aclrtBinHandle binary, std::uint64_t entry, aclrtFuncHandle function);
    aclptiResult RegisterEnumeratedFunctions(
        aclrtBinHandle binary, const aclrtFuncHandle* functions, std::uint32_t count);
    aclptiResult RegisterSymbolFunction(
        aclrtFuncHandle function, bool pmSampling = false, bool pipeline = true, bool sourceCounter = false);
    aclptiResult PrepareBinaryUnload(aclrtBinHandle binary, UnloadContext& context);
    aclptiResult CompleteBinaryUnload(UnloadContext& context);
    void RetainActiveCompanions(aclrtFuncHandle original);
    aclptiResult ReleaseAllCompanions();
    // Capture while Runtime handles are valid. Shared immutable images outlive binary unload.
    bool GetSource(aclrtFuncHandle original, BinarySource& source, bool requireName = true) const;
    bool GetPmSamplingSnapshot(aclrtFuncHandle original, PmSamplingBinarySnapshot& snapshot) const;
    bool GetSimtWarpSource(aclrtFuncHandle function, SimtWarpBinarySource& source) const;
    // Null means the function was not loaded with instrumentation enabled.
    aclrtFuncHandle FindInstrumentedFunction(
        aclrtFuncHandle original, std::shared_ptr<const aclptiTraceRegionNames>* traceRegionNames = nullptr) const;
    // Returns the independent sampling companion, or the original for a non-SIMT kernel.
    aclrtFuncHandle FindPmSamplingFunction(aclrtFuncHandle original) const;
    bool NeedsPmSamplingProbeBuffer(aclrtFuncHandle function) const;
    // Lookup by companion function; valid only while its instrumented binary is registered.
    bool GetInstrumentedTraceArgumentOffset(aclrtFuncHandle function, std::uint32_t& offset);

private:
    struct Binary {
        std::unique_ptr<Binary> pipeline;
        aclrtBinHandle companion = nullptr;
        bool keepCompanions = false;
        std::unordered_map<aclrtFuncHandle, aclrtFuncHandle> functions;
        // Runtime may retain the image pointer; keep it alive through companion unload.
        std::shared_ptr<const std::vector<char>> instrumentedImage;
        std::shared_ptr<const PmSamplingBinaryImage> pmSamplingImage;
        std::unordered_map<aclrtFuncHandle, std::uint64_t> elfEntries;
        std::uint32_t traceArgumentOffset = 0;
        BinarySource source;
        std::shared_ptr<const aclptiTraceRegionNames> traceRegionNames;
        std::unordered_map<aclrtFuncHandle, std::string> names;
        std::unordered_map<aclrtFuncHandle, std::uint64_t> originalEntries;
    };
    template <typename Function, typename Key>
    aclptiResult ResolveBinaryFunction(aclrtApiId id, aclrtBinHandle binary, Key key, aclrtFuncHandle function);
    template <typename Function, typename Key>
    static aclptiResult ResolveFunctionState(
        aclrtApiId id, aclrtBinHandle binary, Binary& state, Key key, aclrtFuncHandle function);
    aclptiResult EnsureBinaryRegistered(aclrtBinHandle binary, bool pmSampling, bool pipeline, bool sourceCounter);
    aclptiResult RegisterInstrumentedBinary(
        const void* data, std::size_t size, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary,
        bool pmSampling = false, bool pipeline = false, bool sourceCounter = false);
    aclptiResult RegisterNewBinary(
        const void* data, std::size_t size, const aclrtBinaryLoadOptions* options, aclrtBinHandle binary,
        bool pmSampling, bool pipeline, bool sourceCounter, aclrtBinaryLoadFromDataFunc load);
    bool ExistingBinaryReady(const Binary& state, bool pmSampling, bool pipeline, bool sourceCounter) const;
    static bool BuildInstrumentedBinaryState(
        Binary& state, const void* data, std::size_t size, bool pmSampling, bool pipeline);
    template <typename Key>
    static aclptiResult ResolveCompanionKey(
        Binary& state, Key key, aclrtFuncHandle function, Key& companionKey, Key& elfLookupKey, bool& unavailable);
    template <typename Key>
    static aclptiResult RecordCompanionFunction(
        aclrtBinHandle binary, Binary& state, Key elfLookupKey, aclrtFuncHandle function, aclrtFuncHandle companion,
        const std::string& mixedAlias);
    static aclptiResult LoadCompanions(
        Binary& state, const aclrtBinaryLoadOptions* options, aclrtBinaryLoadFromDataFunc load);
    static aclptiResult ReleaseCompanions(Binary& binary);
    static void BuildSamplingBinaryState(Binary& state, const void* data, std::size_t size);
    static void BuildSamplingCompanion(
        Binary& state, const std::shared_ptr<PmSamplingBinaryImage>& image, const void* data, std::size_t size);
    static bool BuildPipelineBinaryState(Binary& state, const void* data, std::size_t size, bool pmSampling);
    SimtWarpSourceRegistry simtWarpSources_;
    mutable std::mutex mutex_;
    std::unordered_map<aclrtBinHandle, Binary> binaries_;
    std::vector<Binary> retainedBinaries_;
};

} // namespace aclpti::profiling

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_BINARY_REGISTRY_H

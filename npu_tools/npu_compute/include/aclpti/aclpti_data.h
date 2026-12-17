/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_INCLUDE_ACLPTI_ACLPTI_DATA_H
#define NPU_TOOLS_NPU_COMPUTE_INCLUDE_ACLPTI_ACLPTI_DATA_H

#include "aclpti/aclpti_export.h"
#include "aclpti/aclpti_types.h"

#ifdef __cplusplus

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <set>
#include <string>
#include <utility>
#include <vector>

enum aclptiCoreType : uint8_t {
    ACLPTI_CORE_TYPE_AIC = 0,
    ACLPTI_CORE_TYPE_AIV = 1,
};

struct aclptiTaskPmuCoreData {
    double totalCycles = 0;
    bool overflow = false;
    std::map<uint32_t, double> values;
};

// One original Task, with independent AIC/AIV counters merged across successful replays.
struct aclptiTaskPmuData {
    std::optional<aclptiTaskPmuCoreData> aic;
    std::optional<aclptiTaskPmuCoreData> aiv;
};

struct aclptiPmuDataRow {
    struct SystemCounter {
        uint64_t taskStartSystemCounter;
        uint64_t taskEndSystemCounter;
    };

    struct CoreInfo {
        aclptiCoreType coreType;
        uint8_t coreId;
        uint64_t count;
    };

    struct CoreData {
        aclptiCoreType coreType;
        uint8_t coreId;
        uint64_t sampleCount = 0;
        double totalCycles = 0.0;
        bool overflow = false;
        std::map<uint32_t, double> values;
        std::map<uint32_t, uint64_t> valueCounts;
        std::vector<SystemCounter> systemCounters;
    };

    uint16_t blockId;
    uint16_t subBlockId;
    aclptiCoreType coreType;
    uint8_t coreId;
    std::vector<CoreInfo> coreInfos;
    double totalCycles = 0.0;
    bool overflow = false;
    std::map<uint32_t, double> values;
    std::vector<CoreData> coreData;
    std::vector<SystemCounter> systemCounters;
};

struct aclptiBlockKey {
    uint16_t blockId = 0;
    uint16_t subBlockId = 0;
    aclptiCoreType coreType = ACLPTI_CORE_TYPE_AIC;
    uint8_t coreId = 0;

    bool operator<(const aclptiBlockKey& other) const
    {
        if (blockId != other.blockId) {
            return blockId < other.blockId;
        }
        if (subBlockId != other.subBlockId) {
            return subBlockId < other.subBlockId;
        }
        if (coreType != other.coreType) {
            return coreType < other.coreType;
        }
        return coreId < other.coreId;
    }

    bool operator==(const aclptiBlockKey& other) const
    {
        return blockId == other.blockId && subBlockId == other.subBlockId && coreType == other.coreType &&
               coreId == other.coreId;
    }
};

// Hardware SQE values from runtime rtDavidStarsSqeType (stars_david.hpp).
enum class aclptiDavidSqeType : uint8_t {
    Aic = 0U,
    Aiv = 1U,
    Fusion = 2U,
    Placeholder = 3U,
    AicpuH = 4U,
    AicpuD = 5U,
    NotifyRecord = 6U,
    NotifyWait = 7U,
    WriteValue = 8U,
    Ubdma = 9U,
    AsyncDma = 10U,
    Sdma = 11U,
    Vpc = 12U,
    Jpege = 13U,
    Jpegd = 14U,
    Cmo = 15U,
    Ccu = 16U,
    Nsc = 18U,
    Dss = 19U,
    Cond = 20U,
    End = 21U,
    Invalid = 63U,
};

inline constexpr uint8_t ACLPTI_SQE_TYPE_UNAVAILABLE = 0xffU;

struct aclptiTaskLogRow {
    uint64_t replayId;
    uint8_t funcType;
    uint16_t taskId;
    uint16_t rtStreamId;
    uint64_t systemCounter;
    uint16_t blockId;
    uint16_t subBlockId;
    aclptiCoreType coreType;
    uint8_t coreTypeId;
    // Task-log header bits [15:10]; see aclptiDavidSqeType.
    uint8_t sqeType = ACLPTI_SQE_TYPE_UNAVAILABLE;
};

struct aclptiRawDataChunk {
    uint64_t replayId;
    int32_t deviceId;
    int32_t chunkModule;
    size_t offset;
    bool isLastChunk;
    std::vector<uint8_t> bytes;
};

enum class aclptiBiuCoreKind : uint8_t { Aic, Aiv0, Aiv1 };
enum class aclptiBiuPipe : uint8_t { Scalar, Vector, Cube, Mte1, Mte2, Mte3, Fixp };
using aclptiTraceRegionNames = std::map<std::pair<aclptiBiuPipe, uint16_t>, std::string>;

enum class aclptiBiuFormat : uint8_t { Unknown = 0, Chip6 = 1 };

struct aclptiPipelineKey {
    uint8_t groupId = 0;
    aclptiBiuCoreKind coreKind = aclptiBiuCoreKind::Aic;

    bool operator<(const aclptiPipelineKey& other) const
    {
        return std::tie(groupId, coreKind) < std::tie(other.groupId, other.coreKind);
    }
};

struct aclptiReplayStats {
    uint64_t receivedBytes = 0;
    uint64_t acceptedBytes = 0;
    uint64_t rejectedChunkCount = 0;
    uint64_t failedRecordCount = 0;
};

// Unmerged 128-byte record identity; counters remain in original system-counter ticks.
struct aclptiPmuIdentity {
    uint8_t funcType = 0;
    uint16_t taskId = 0;
    uint16_t rtStreamId = 0;
    aclptiCoreType coreType = ACLPTI_CORE_TYPE_AIC;
    uint8_t coreId = 0;
    uint16_t blockId = 0;
    uint16_t subBlockId = 0;
    uint64_t taskStartSystemCounter = 0;
    uint64_t taskEndSystemCounter = 0;
    uint64_t totalCycles = 0;
    bool overflow = false;
};

enum class aclptiReplayKind { Pmu, Pipeline, PcSampling, RooflinePmu, AiCoreOverhead };

// Preserved before cross-replay metric aggregation, including unsuccessful replay diagnostics.
struct aclptiReplayData {
    int32_t deviceId = -1;
    aclptiReplayKind kind = aclptiReplayKind::Pmu;
    aclptiResult status = ACLPTI_SUCCESS;
    aclptiReplayStats stats;
    std::vector<aclptiTaskLogRow> taskLogs;
    std::vector<aclptiTaskLogRow> blockLogs;
    std::vector<aclptiPmuIdentity> pmuRecords;
};

struct aclptiBiuChunk {
    std::vector<uint8_t> bytes;
    bool discontinuity = false; // A missing, repeated or reordered offset precedes this fragment.
};

// Each channel owns its original callback fragments and transport boundaries in arrival order.
using aclptiBiuChannelChunks = std::map<aclptiPipelineKey, std::vector<aclptiBiuChunk>>;

// One BIU capture stream; replay ID is the key in the complete profiling result.
struct aclptiPipelineData {
    int32_t deviceId = -1;
    aclptiResult status = ACLPTI_SUCCESS;
    aclptiReplayStats stats;
    aclptiBiuFormat format = aclptiBiuFormat::Unknown;
    aclptiBiuChannelChunks channels;
    std::shared_ptr<const aclptiTraceRegionNames> traceRegionNames{};
};

// The probe displacement is filled after stream synchronization, before result delivery.
// Aliasing shared pointers retain ELF bytes and original instruction tables after binary unload.
struct aclptiPmSamplingContext {
    std::shared_ptr<const std::vector<char>> originalElf;
    std::shared_ptr<const std::vector<char>> companionElf;
    std::shared_ptr<const std::map<uint64_t, uint64_t>> businessInstructions;
    std::shared_ptr<const std::set<uint64_t>> simtInstructions;
    std::string instructionMapError;
    std::string kernelName;
    int32_t deviceId = -1;
    uint64_t elfEntry = 0; // Companion ELF address of the launched function.
    uint64_t aicRuntimeEntry = 0;
    uint64_t aivRuntimeEntry = 0;
    uint64_t originalEntry = 0;
    uint64_t pcOffset = 0; // Probe-reported displacement from sampled code to the original kernel.
};

// Independent of NPUbit's ABI and allocation lifetime. GM totals retain sample weights.
struct aclptiSourceCounterRow {
    uint64_t memorySampleCount = 0;
    double cacheLinesTotal = 0;
    double cacheLineUtilizationTotal = 0; // Sum of per-sample percentages, in [0, 100].
    std::optional<uint64_t> ubBankConflict;
    std::optional<uint64_t> instructionsExecuted = std::nullopt;
    std::optional<uint64_t> activeThreads = std::nullopt;
};

struct aclptiSourceCounterData {
    std::shared_ptr<const std::vector<char>> originalElf;
    aclptiResult status = ACLPTI_ERROR_NOT_SUPPORTED;
    // Entries may repeat across cores/subcores; the report merges them by original ELF address.
    std::vector<std::pair<uint64_t, aclptiSourceCounterRow>> rows;
    std::vector<std::string> errors;
    std::string originalDisassembly; // llvm-objdump -d -l -S output for originalElf.
};

enum class aclptiRooflineChannel : uint8_t { Simd, Simt, Cube };

// Owned npubit analysis, independent of the library's record layout and buffer lifetime.
struct aclptiRooflineWork {
    aclptiRooflineChannel channel;
    uint32_t bitWidth;
    double operations; // OP, summed over all cores; vector coefficients already include x2.
};

struct aclptiRooflineData {
    aclptiResult status = ACLPTI_ERROR_NOT_SUPPORTED;
    std::vector<aclptiRooflineWork> work;
    std::optional<double> gmBytes; // Whole-kernel logical GM read + write bytes, shared by all points.
    std::vector<std::string> errors;
};

struct aclptiSimtWarpRecord {
    std::string functionName;
    uint8_t aicoreId = 0;
    uint8_t subcoreId = 0;
    uint32_t vfInstrAddress = 0;
    uint32_t warpId = 0;
    uint32_t startTime = 0;
    uint32_t endTime = 0;
    uint32_t duration = 0;
};
enum class aclptiSimtVfKind : uint8_t { Unknown, Simd, Simt };

struct aclptiSimtVfAnchor {
    uint8_t aicoreId = 0;
    uint8_t subcoreId = 0;
    uint64_t vfInstrAddress = 0;
    uint64_t startSyscnt = 0;
    uint64_t endSyscnt = 0;
    aclptiSimtVfKind kind = aclptiSimtVfKind::Unknown;
};

struct aclptiSimtWarpData {
    aclptiResult status = ACLPTI_SUCCESS;
    std::vector<aclptiSimtWarpRecord> records;
    std::vector<std::string> errors;
    int32_t deviceId = -1;
    std::vector<aclptiSimtVfAnchor> vfAnchors;
    std::string alignmentError;
};

// Device timestamps belong to one instrumented launch, identified by replayId.
struct aclptiOverheadRecord {
    uint8_t aicoreId = 0;
    uint8_t subcoreType = 0;
    uint64_t kernelStart = 0;
    uint64_t firstInstrStart = 0;
};

struct aclptiOverheadData {
    uint64_t replayId = 0;
    int32_t deviceId = -1;
    aclptiResult status = ACLPTI_SUCCESS;
    std::vector<aclptiOverheadRecord> records;
};

// Complete collection for one original launch, including all of its profiling replays.
// PMU events are merged before delivery; distinct original launches must never share a result.
struct aclptiProfilingDataResult {
    aclptiResult status = ACLPTI_SUCCESS;
    std::map<uint16_t, std::vector<aclptiTaskLogRow>> taskLogs;
    std::map<aclptiBlockKey, std::vector<aclptiTaskLogRow>> blockLogs;
    std::map<aclptiBlockKey, aclptiPmuDataRow> pmuLogs;
    aclptiTaskPmuData taskPmuData;
    std::optional<aclptiSourceCounterData> sourceCounterData;
    std::optional<aclptiRooflineData> rooflineData;
    std::optional<uint64_t> rooflineReplayId;
    std::map<uint64_t, aclptiPipelineData> pipelineData;
    std::vector<aclptiRawDataChunk> pcSamplingData;
    std::map<uint64_t, std::shared_ptr<const aclptiPmSamplingContext>> pmSamplingContexts;
    aclptiReplayStats stats; // Totals across the complete profiling collection.
    struct ErrorStats {
        uint64_t failedRecordCount = 0;
        std::map<uint64_t, uint64_t> failedRecordCountByReplay;
    } errorStats;
    // Appended to retain offsets of existing callback fields; rebuild consumers using this expanded result.
    std::map<uint64_t, aclptiReplayData> replayData;
    std::shared_ptr<const aclptiSimtWarpData> simtWarpData;
    std::optional<aclptiOverheadData> overheadData;
};

using aclptiProfilingDataCallback = std::function<aclptiResult(std::shared_ptr<const aclptiProfilingDataResult>)>;

ACLPTI_EXPORT aclptiResult aclptiRegisterProfilingDataCallback(aclptiProfilingDataCallback callback);

using aclptiDataModuleShutdownCallback = aclptiResult (*)(void* userData);

extern "C" ACLPTI_EXPORT aclptiResult
aclptiRegisterDataModuleShutdownCallback(aclptiDataModuleShutdownCallback callback, void* userData);

#endif // __cplusplus

#endif // NPU_TOOLS_NPU_COMPUTE_INCLUDE_ACLPTI_ACLPTI_DATA_H

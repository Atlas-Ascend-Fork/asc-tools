/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_DBI_TRACE_BUFFER_ABI_H
#define NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_DBI_TRACE_BUFFER_ABI_H

#include <cstddef>
#include <cstdint>

namespace aclsan {

// args[3] carries SYS_VA_BASE when args[4] carries this protocol marker.
constexpr uint64_t ASCSAN_SCALAR_ADDRESS_CONTEXT_V1 = 0x5343414C41520001ULL;
constexpr uint32_t DAV3510_UB_CAPACITY_BYTES = 256U * 1024U;
constexpr uint32_t DAV3510_UB_DEFAULT_RESERVED_BYTES = 8U * 1024U;
// SSBUF begins at the 0x40000 offset in the SYS_VA window and is 3 KiB.
constexpr uint32_t DAV3510_SSBUF_BASE_OFFSET = 0x40000U;
constexpr uint32_t DAV3510_SSBUF_CAPACITY_BYTES = 3U * 1024U;
// ATOM/RED records carry the SYS_VA_BASE window in atomicMetadata.
constexpr uint32_t ASCSAN_SCALAR_SYS_VA_WINDOW_SHIFT = 25U;
constexpr uint32_t ASCSAN_SCALAR_SYS_VA_WINDOW_MASK = 0xFFFFFFU;

constexpr uint64_t ASCSAN_TRACE_BUFFER_MAGIC = 0x41534353414E303AULL;
constexpr uint32_t ASCSAN_TRACE_RECORDS_PER_CORE = 13107U;
// dav-3510 的 108 个物理核槽位均分到两个 die，每个 die 有 108 / 2 = 54 个槽位。
// 每个 die 内 AIC:AIV = 1:2，前 54 / (1 + 2) = 18 个槽位为 AIC，后 36 个为 AIV。
// 全局物理 ID 分布：die 0 为 AIC [0, 17]、AIV [18, 53]；
//                    die 1 为 AIC [54, 71]、AIV [72, 107]。
// dav-3510 因核禁用导致的可用核数变化不影响物理 ID 和拓扑布局；
// 禁用核对应的槽位保留为空洞，不重新编号或调整分区边界。
constexpr uint32_t ASCSAN_PHYSICAL_CORE_SLOT_COUNT = 108U;
constexpr uint32_t ASCSAN_PHYSICAL_CORE_PART_COUNT = 2U;
constexpr uint32_t ASCSAN_AIC_CORE_RATIO_DENOMINATOR = 3U;
constexpr uint32_t ASCSAN_CORES_PER_DIE = ASCSAN_PHYSICAL_CORE_SLOT_COUNT / ASCSAN_PHYSICAL_CORE_PART_COUNT;
constexpr uint32_t ASCSAN_AIC_CORES_PER_DIE = ASCSAN_CORES_PER_DIE / ASCSAN_AIC_CORE_RATIO_DENOMINATOR;
constexpr uint32_t ASCSAN_PHYSICAL_CORE_TOPOLOGY_UNIT =
    ASCSAN_PHYSICAL_CORE_PART_COUNT * ASCSAN_AIC_CORE_RATIO_DENOMINATOR;

enum class DeviceInstructionCategory : uint16_t {
    Invalid = 0,
    MemoryAccess,
    Synchronization,
    RegisterState,
};

constexpr bool IsAicPhysicalCore(uint32_t phyCoreId)
{
    if (phyCoreId >= ASCSAN_PHYSICAL_CORE_SLOT_COUNT) {
        return false;
    }
    const uint32_t dieLocalCoreId = phyCoreId % ASCSAN_CORES_PER_DIE;
    return dieLocalCoreId < ASCSAN_AIC_CORES_PER_DIE;
}

// dav-3510 maps each AIC to two adjacent AIVs in the same die partition.
// Return UINT32_MAX when the core ID or selector is invalid.
constexpr uint32_t AivPhysicalCoreForAic(uint32_t aicPhyCoreId, uint32_t subBlockId)
{
    if (subBlockId > 1U || !IsAicPhysicalCore(aicPhyCoreId)) {
        return UINT32_MAX;
    }
    const uint32_t dieBase = (aicPhyCoreId / ASCSAN_CORES_PER_DIE) * ASCSAN_CORES_PER_DIE;
    const uint32_t aicLocal = aicPhyCoreId % ASCSAN_CORES_PER_DIE;
    return dieBase + ASCSAN_AIC_CORES_PER_DIE + 2U * aicLocal + subBlockId;
}

constexpr uint32_t AicPhysicalCoreForAiv(uint32_t aivPhyCoreId)
{
    if (aivPhyCoreId >= ASCSAN_PHYSICAL_CORE_SLOT_COUNT) {
        return UINT32_MAX;
    }
    const uint32_t dieBase = (aivPhyCoreId / ASCSAN_CORES_PER_DIE) * ASCSAN_CORES_PER_DIE;
    const uint32_t aivLocal = aivPhyCoreId % ASCSAN_CORES_PER_DIE;
    if (aivLocal < ASCSAN_AIC_CORES_PER_DIE) {
        return UINT32_MAX;
    }
    return dieBase + (aivLocal - ASCSAN_AIC_CORES_PER_DIE) / 2U;
}

constexpr uint32_t AivBlockIdForAic(uint32_t aicBlockId, uint32_t subBlockId)
{
    return subBlockId <= 1U && aicBlockId <= (UINT32_MAX - subBlockId) / 2U ? 2U * aicBlockId + subBlockId : UINT32_MAX;
}

constexpr bool IsTraceBlockIdValid(uint64_t blockId, bool isAic, uint32_t blockCount)
{
    if (blockCount == 0U || blockId > UINT32_MAX) {
        return false;
    }
    const uint64_t blockLimit = isAic ? static_cast<uint64_t>(blockCount) : 2ULL * blockCount;
    return blockId < blockLimit;
}

constexpr size_t ASCSAN_TRACE_CACHE_LINE_BYTES = 64U;

// SIMD starts with interleaved device- and host-owned cache lines.
struct alignas(ASCSAN_TRACE_CACHE_LINE_BYTES) AclsanTraceBufferHeader {
    uint64_t magic;
    uint64_t launchId;
    uint64_t segmentBytes;
    uint32_t blockCount;
    uint32_t physicalCoreCount;
    uint64_t simdSegmentOffset;
    uint64_t simdSegmentBytes;
    uint64_t simtSegmentOffset;
    uint64_t simtSegmentBytes;
};

struct alignas(ASCSAN_TRACE_CACHE_LINE_BYTES) AclsanTraceWriteLine {
    uint32_t writeSequence;
    uint32_t droppedCount;
    uint8_t reserved[56];
};

struct alignas(ASCSAN_TRACE_CACHE_LINE_BYTES) AclsanTraceReadLine {
    uint32_t readSequence;
    uint8_t reserved[60];
};

struct alignas(ASCSAN_TRACE_CACHE_LINE_BYTES) AclsanTraceControl {
    AclsanTraceWriteLine write;
    AclsanTraceReadLine read;
};

struct AclsanRawTraceRecord {
    uint64_t pc;
    uint64_t args[5];
    uint32_t instrId;
    uint32_t siteId;
    DeviceInstructionCategory category;
    uint16_t pipeline;
    uint32_t blockId;
    uint32_t atomicMetadata;
    uint32_t padding;
    uint64_t parameterBase;
};

constexpr size_t TraceWriteControlOffset(uint32_t slot)
{
    return slot < ASCSAN_PHYSICAL_CORE_SLOT_COUNT ?
               sizeof(AclsanTraceBufferHeader) + static_cast<size_t>(slot) * sizeof(AclsanTraceControl) :
               SIZE_MAX;
}

constexpr size_t TraceReadControlOffset(uint32_t slot)
{
    return slot < ASCSAN_PHYSICAL_CORE_SLOT_COUNT ? TraceWriteControlOffset(slot) + sizeof(AclsanTraceWriteLine) :
                                                    SIZE_MAX;
}

constexpr size_t TraceRecordOffset(uint32_t slot, uint32_t sequence)
{
    if (slot >= ASCSAN_PHYSICAL_CORE_SLOT_COUNT) {
        return SIZE_MAX;
    }
    return sizeof(AclsanTraceBufferHeader) +
           static_cast<size_t>(ASCSAN_PHYSICAL_CORE_SLOT_COUNT) * sizeof(AclsanTraceControl) +
           (static_cast<size_t>(slot) * ASCSAN_TRACE_RECORDS_PER_CORE + sequence % ASCSAN_TRACE_RECORDS_PER_CORE) *
               sizeof(AclsanRawTraceRecord);
}

constexpr size_t ASCSAN_SIMD_SEGMENT_BYTES =
    static_cast<size_t>(ASCSAN_PHYSICAL_CORE_SLOT_COUNT) *
    (sizeof(AclsanTraceControl) + ASCSAN_TRACE_RECORDS_PER_CORE * sizeof(AclsanRawTraceRecord));
constexpr size_t ASCSAN_SIMD_TRACE_END = sizeof(AclsanTraceBufferHeader) + ASCSAN_SIMD_SEGMENT_BYTES;

constexpr bool TraceBufferBytes(uint32_t physicalCoreCount, size_t* bytes)
{
    if (bytes == nullptr || physicalCoreCount != ASCSAN_PHYSICAL_CORE_SLOT_COUNT) {
        return false;
    }
    *bytes = ASCSAN_SIMD_TRACE_END;
    return true;
}

static_assert(sizeof(AclsanTraceBufferHeader) == 64U && alignof(AclsanTraceBufferHeader) == 64U);
static_assert(
    offsetof(AclsanTraceBufferHeader, blockCount) == 24U &&
    offsetof(AclsanTraceBufferHeader, physicalCoreCount) == 28U);
static_assert(
    offsetof(AclsanTraceBufferHeader, simdSegmentOffset) == 32U &&
    offsetof(AclsanTraceBufferHeader, simdSegmentBytes) == 40U &&
    offsetof(AclsanTraceBufferHeader, simtSegmentOffset) == 48U &&
    offsetof(AclsanTraceBufferHeader, simtSegmentBytes) == 56U);
static_assert(sizeof(AclsanTraceWriteLine) == 64U && sizeof(AclsanTraceReadLine) == 64U);
static_assert(sizeof(AclsanTraceControl) == 128U && offsetof(AclsanTraceControl, read) == 64U);
static_assert(
    sizeof(AclsanRawTraceRecord) == 80U && offsetof(AclsanRawTraceRecord, atomicMetadata) == 64U &&
    offsetof(AclsanRawTraceRecord, padding) == 68U && offsetof(AclsanRawTraceRecord, parameterBase) == 72U);
static_assert(TraceRecordOffset(0U, 0U) == 13888U);

// Optional SIMT sidecar follows the unchanged scalar segment. Each physical
// core and linear thread owns a fixed partition; no lane shares a write cursor.
constexpr uint64_t ASCSAN_SIMT_TRACE_MAGIC = 0x53494D5454524331ULL;
constexpr uint32_t ASCSAN_SIMT_TRACE_VERSION = 3U;
// FIFO lanes carry the invocation number. Scalar records carry the call site.
constexpr uint32_t ASCSAN_SIMT_FIFO_VERSION = 11U;
constexpr uint32_t ASCSAN_SIMT_BARRIER_INSTRUCTION_ID = 436U; // TRI THREAD_BLOCK_BARRIER.
constexpr uint32_t ASCSAN_SIMT_START_INSTRUCTION_ID = 476U;   // TRI SIMT_START.
constexpr uint32_t ASCSAN_SIMT_END_INSTRUCTION_ID = 477U;     // TRI SIMT_END.
constexpr uint32_t ASCSAN_SIMT_THREADS_PER_CORE = 2048U;
constexpr size_t ASCSAN_SIMT_CORE_BYTES = 24U * 1024U * 1024U;
constexpr size_t ASCSAN_SIMT_THREAD_BYTES = ASCSAN_SIMT_CORE_BYTES / ASCSAN_SIMT_THREADS_PER_CORE;
constexpr uint32_t ASCSAN_SIMT_COMPLETION_BITS = 64U;
constexpr uint32_t ASCSAN_SIMT_COVERAGE_INCOMPLETE = 1U << 0U;
constexpr size_t SimtTraceOffset(size_t scalarBytes)
{
    return (scalarBytes + ASCSAN_TRACE_CACHE_LINE_BYTES - 1U) / ASCSAN_TRACE_CACHE_LINE_BYTES *
           ASCSAN_TRACE_CACHE_LINE_BYTES;
}

enum class SimtFifoLoss : uint32_t {
    BeginTimeout = 1U << 0U,
    MemoryTimeout = 1U << 1U,
    EndTimeout = 1U << 2U,
    OwnerConflict = 1U << 3U,
    InvalidContext = 1U << 4U,
    InvalidCursor = 1U << 5U,
    BarrierTimeout = 1U << 6U,
};
constexpr uint32_t SIMT_FIFO_LOSS_FLAG_COUNT = 7U;
constexpr uint32_t SIMT_FIFO_LOSS_FLAGS = (1U << SIMT_FIFO_LOSS_FLAG_COUNT) - 1U;
constexpr uint32_t SIMT_FIFO_FIRST_LOSS_WRITING = 1U;
constexpr uint32_t SIMT_FIFO_FIRST_LOSS_READY = 2U;

struct SimtFifoFirstLoss {
    uint32_t state;
    uint32_t reason;
    uint32_t core;
    uint32_t slot;
    uint32_t writeSequence;
    uint32_t ack;
};

struct AclsanSimtTraceHeader {
    uint64_t magic;
    uint64_t bytes;
    uint32_t version;
    uint32_t physicalCoreCount;
    uint32_t threadsPerCore;
    uint32_t recordsPerThread;
    SimtFifoFirstLoss firstLoss;
    uint32_t collectGm;   // Forward generic global accesses for Memcheck.
    uint32_t shadowCount; // Zero disables Racecheck. A full set uses physical AIV indexing.
};

struct AclsanSimtCoreHeader {
    uint64_t invocationId; // Scalar SIMT_CALL increments this; pure SIMT initializes its first value lazily.
    uint64_t scalarPc;
    uint32_t flags; // Scalar-only sticky coverage flags.
    uint32_t reserved;
    uint64_t cacheLinePadding[5];
};
static_assert(
    sizeof(AclsanSimtTraceHeader) == ASCSAN_TRACE_CACHE_LINE_BYTES, "SIMT sidecar header must occupy one cache line");
static_assert(
    sizeof(AclsanSimtCoreHeader) == ASCSAN_TRACE_CACHE_LINE_BYTES,
    "Scalar SIMT context must not share a cache line with lane state");

struct AclsanSimtThreadHeader {
    uint32_t recordCount;
    uint32_t overflowCount;
    uint64_t lastInvocation;
    uint64_t completedInvocation;
    uint64_t completedInvocations; // END bitmap for invocations 1..64.
    uint32_t invalidContext;       // Sticky flag: all writers only store 1.
    uint32_t reserved;
};

struct AclsanSimtRawTraceRecord {
    uint64_t pc;
    uint64_t base;
    int64_t offset;
    uint64_t invocationId;
    uint64_t scalarPc;
    uint32_t instructionId;
    uint32_t blockId;
    uint16_t threadX;
    uint16_t threadY;
    uint16_t threadZ;
    uint16_t blockDimX;
    uint16_t blockDimY;
    uint16_t blockDimZ;
    uint32_t reserved;
};
static_assert(sizeof(AclsanSimtRawTraceRecord) == 64U, "SIMT trace wire size must remain stable");
static_assert(
    offsetof(AclsanSimtRawTraceRecord, instructionId) == 40U && offsetof(AclsanSimtRawTraceRecord, threadX) == 48U &&
    offsetof(AclsanSimtRawTraceRecord, blockDimY) == 56U && offsetof(AclsanSimtRawTraceRecord, reserved) == 60U);

// In every slot the lane cursor starts one cache line in. In slot zero
// that first line holds the scalar core context, inside the per-core budget.
static_assert(
    ASCSAN_SIMT_THREAD_BYTES * ASCSAN_SIMT_THREADS_PER_CORE == ASCSAN_SIMT_CORE_BYTES &&
        ASCSAN_SIMT_THREAD_BYTES % ASCSAN_TRACE_CACHE_LINE_BYTES == 0 &&
        sizeof(AclsanSimtCoreHeader) + sizeof(AclsanSimtThreadHeader) + sizeof(AclsanSimtRawTraceRecord) <=
            ASCSAN_SIMT_THREAD_BYTES,
    "SIMT slots must partition the core into whole cache lines");
constexpr uint32_t ASCSAN_SIMT_RECORDS_PER_THREAD = static_cast<uint32_t>(
    (ASCSAN_SIMT_THREAD_BYTES - sizeof(AclsanSimtThreadHeader) - sizeof(AclsanSimtCoreHeader)) /
    sizeof(AclsanSimtRawTraceRecord));

enum class AclsanSimtRecordKind : uint32_t { Memory = 0, Begin, End, Barrier, Summary, Conflict };
enum class AclsanSimtRecordAddressSpace : uint32_t { Unspecified = 0, UB = 1 };

constexpr uint32_t SIMT_RECORD_KIND_MASK = 0x7U;
constexpr uint32_t SIMT_RECORD_ADDRESS_SPACE_SHIFT = 3U;
constexpr uint32_t SIMT_RECORD_ADDRESS_SPACE_MASK = 0x3U << SIMT_RECORD_ADDRESS_SPACE_SHIFT;
static_assert((SIMT_RECORD_KIND_MASK & SIMT_RECORD_ADDRESS_SPACE_MASK) == 0U);

#if defined(__NPU_ARCH__)
#define ACLSAN_DEVICE_INLINE __simt_callee__ __aicore__ inline
#else
#define ACLSAN_DEVICE_INLINE inline
#endif

ACLSAN_DEVICE_INLINE uint32_t MakeSimtRecordReserved(
    AclsanSimtRecordKind kind, AclsanSimtRecordAddressSpace space = AclsanSimtRecordAddressSpace::Unspecified) noexcept
{
    return (static_cast<uint32_t>(kind) & SIMT_RECORD_KIND_MASK) |
           ((static_cast<uint32_t>(space) << SIMT_RECORD_ADDRESS_SPACE_SHIFT) & SIMT_RECORD_ADDRESS_SPACE_MASK);
}

ACLSAN_DEVICE_INLINE AclsanSimtRecordKind SimtRecordKind(uint32_t reserved) noexcept
{
    return static_cast<AclsanSimtRecordKind>(reserved & SIMT_RECORD_KIND_MASK);
}

ACLSAN_DEVICE_INLINE AclsanSimtRecordAddressSpace SimtRecordAddressSpace(uint32_t reserved) noexcept
{
    return static_cast<AclsanSimtRecordAddressSpace>(
        (reserved & SIMT_RECORD_ADDRESS_SPACE_MASK) >> SIMT_RECORD_ADDRESS_SPACE_SHIFT);
}

ACLSAN_DEVICE_INLINE bool IsValidSimtRecordReserved(uint32_t reserved) noexcept
{
    if ((reserved & ~(SIMT_RECORD_KIND_MASK | SIMT_RECORD_ADDRESS_SPACE_MASK)) != 0U) {
        return false;
    }
    const auto kind = SimtRecordKind(reserved);
    const auto space = SimtRecordAddressSpace(reserved);
    if (static_cast<uint32_t>(kind) > static_cast<uint32_t>(AclsanSimtRecordKind::Conflict) ||
        (space != AclsanSimtRecordAddressSpace::Unspecified && space != AclsanSimtRecordAddressSpace::UB)) {
        return false;
    }
    return kind == AclsanSimtRecordKind::Memory || space == AclsanSimtRecordAddressSpace::Unspecified;
}

constexpr uint32_t SIMT_UB_BYTES = 256U * 1024U;
constexpr uint32_t SIMT_REGION_BYTES = 256U;
constexpr uint32_t SIMT_BITMAP_BITS = 32U;
constexpr uint32_t SIMT_BITMAP_WORDS = SIMT_UB_BYTES / SIMT_REGION_BYTES / SIMT_BITMAP_BITS;
constexpr uint32_t SIMT_ACCESS_BITMAP_WORDS = SIMT_UB_BYTES / SIMT_BITMAP_BITS;
constexpr uint32_t SIMT_AIV_PER_DIE = ASCSAN_CORES_PER_DIE - ASCSAN_AIC_CORES_PER_DIE;
constexpr uint32_t SIMT_AIV_COUNT = SIMT_AIV_PER_DIE * ASCSAN_PHYSICAL_CORE_PART_COUNT;
constexpr uint32_t SIMT_LD_FIRST = 95U;
constexpr uint32_t SIMT_LD_LAST = 99U;
constexpr uint32_t SIMT_ST_FIRST = 112U;
constexpr uint32_t SIMT_ST_LAST = 114U;
constexpr uint32_t SIMT_LDS_FIRST = 335U;
constexpr uint32_t SIMT_STS_FIRST = 342U;
constexpr uint32_t SIMT_STS_LAST = 346U;
constexpr uint64_t SIMT_SHARED_BASE_OFFSET = 0x80000U;
constexpr uint64_t SIMT_SHARED_WINDOW_BYTES = 512U * 1024U;

#if defined(__CCE__)
#define ACLSAN_SIMT_ACCESS_FUNCTION __simt_callee__ __aicore__
#else
#define ACLSAN_SIMT_ACCESS_FUNCTION
#endif

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtGenericMemoryInstruction(uint32_t instructionId) noexcept;

ACLSAN_SIMT_ACCESS_FUNCTION inline bool ResolveSimtEffectiveAddress(
    uint64_t base, int64_t offset, uint32_t elementBytes, uint64_t& address) noexcept;

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtLdsStsInstruction(uint32_t instructionId) noexcept;

constexpr uint32_t SIMT_RED_FIRST = 350U;
constexpr uint32_t SIMT_RED_LAST = 354U;
constexpr uint32_t SIMT_ATOM_FIRST = 362U;
constexpr uint32_t SIMT_ATOM_LAST = 369U;

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtUbAtomicInstruction(uint32_t id) noexcept;

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtRaceMemoryInstruction(uint32_t id) noexcept;

// The FIFO witness uses the same mode values as AclsanDeviceMemoryAccessMode.
enum class SimtAccess : uint32_t { None, Read, Write, Add, Min, Max, Exch, Cas };

ACLSAN_SIMT_ACCESS_FUNCTION constexpr SimtAccess SimtAccessMode(uint32_t id) noexcept;

struct SimtTidState {
    uint32_t lock : 1;
    uint32_t resv : 1;      // Reserved for warp synchronization.
    uint32_t multiWarp : 1; // Both records expire at the block barrier.
    uint32_t accessType : 3;
    uint32_t secondType : 3;
    uint32_t firstTid : 11;
    uint32_t secondTid : 11;
};

// A plain write supersedes both records and can only occupy the first slot.
constexpr SimtAccess SIMT_REPORTED = SimtAccess::Write;

struct TrackingEntry {
    uint32_t pc;
    uint32_t state;
    uint32_t secondPc;
};

ACLSAN_SIMT_ACCESS_FUNCTION constexpr uint32_t SimtScheduler(uint32_t tid);

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool SimtConflicts(
    SimtAccess prior, uint32_t priorTid, SimtAccess mode, uint32_t tid);

enum class SimtAction { Keep, First, Second, ConflictFirst, ConflictSecond };

ACLSAN_SIMT_ACCESS_FUNCTION constexpr SimtAction TrackSimtAccess(SimtTidState& state, uint32_t tid, SimtAccess mode);

#include "simt_access.inl"

ACLSAN_SIMT_ACCESS_FUNCTION inline bool ResolveSimtUbOffset(
    uint64_t base, int64_t offset, uint32_t elementBytes, uint64_t sysVaBase, uint64_t& ubOffset) noexcept
{
    uint64_t address = 0U;
    if (!ResolveSimtEffectiveAddress(base, offset, elementBytes, address) ||
        sysVaBase > UINT64_MAX - SIMT_SHARED_BASE_OFFSET) {
        return false;
    }
    const uint64_t sharedBase = sysVaBase + SIMT_SHARED_BASE_OFFSET;
    if (address < sharedBase) {
        return false;
    }
    ubOffset = address - sharedBase;
    return ubOffset < SIMT_SHARED_WINDOW_BYTES;
}

#undef ACLSAN_SIMT_ACCESS_FUNCTION
#undef ACLSAN_DEVICE_INLINE

static_assert(sizeof(TrackingEntry) == 12U && sizeof(SimtTidState) == sizeof(uint32_t));

struct alignas(ASCSAN_TRACE_CACHE_LINE_BYTES) SimtRaceShadow {
    uint32_t arrivals;
    uint32_t phase;
    uint32_t barrierPc[ASCSAN_SIMT_THREADS_PER_CORE];
    uint32_t round[ASCSAN_SIMT_THREADS_PER_CORE];
    uint32_t active[SIMT_BITMAP_WORDS];
    uint32_t touched[SIMT_BITMAP_WORDS];
    uint32_t readSummary[SIMT_ACCESS_BITMAP_WORDS];
    uint32_t writeSummary[SIMT_ACCESS_BITMAP_WORDS];
    TrackingEntry entries[SIMT_UB_BYTES];
};

struct AclsanSimtFifoWriteControl {
    uint32_t writeSequence;
    uint32_t lossFlags;
};

struct AclsanSimtFifoLane {
    uint64_t invocationId;
    uint32_t blockId;
    uint32_t owner;
    uint32_t hasParent; // Distinguishes VF calls from pure SIMT launches.
};

// A core keeps compact D2H write controls and H2D ACKs separate from device-owned lane state.
struct alignas(ASCSAN_TRACE_CACHE_LINE_BYTES) SimtFifoCompletion {
    uint32_t endedThreads; // Includes lanes whose BEGIN timed out, once their END executes.
    uint32_t completedCalls;
    uint32_t invalidContext; // Sticky for this core when a lane cannot be attributed to a call.
};

static_assert(
    sizeof(SimtFifoCompletion) == ASCSAN_TRACE_CACHE_LINE_BYTES, "SIMT completion state must occupy one cache line");

constexpr size_t SimtFifoWriteOffset = sizeof(AclsanSimtCoreHeader) + sizeof(SimtFifoCompletion);
constexpr size_t SimtFifoReadOffset =
    SimtFifoWriteOffset + ASCSAN_SIMT_THREADS_PER_CORE * sizeof(AclsanSimtFifoWriteControl);
constexpr size_t SimtFifoLaneOffset = SimtFifoReadOffset + ASCSAN_SIMT_THREADS_PER_CORE * sizeof(uint32_t);
constexpr size_t SimtFifoRecordsOffset = SimtFifoLaneOffset + ASCSAN_SIMT_THREADS_PER_CORE * sizeof(AclsanSimtFifoLane);
constexpr uint32_t ASCSAN_SIMT_FIFO_CAPACITY = static_cast<uint32_t>(
    (ASCSAN_SIMT_CORE_BYTES - SimtFifoRecordsOffset) /
    (ASCSAN_SIMT_THREADS_PER_CORE * sizeof(AclsanSimtRawTraceRecord)));
static_assert(ASCSAN_SIMT_FIFO_CAPACITY > 0U && SimtFifoRecordsOffset % ASCSAN_TRACE_CACHE_LINE_BYTES == 0U);

constexpr uint32_t SimtFifoLaneSlot(uint32_t blockId, uint32_t lanes, uint32_t lane) noexcept
{
    return (static_cast<uint64_t>(blockId) * lanes + lane) % ASCSAN_SIMT_THREADS_PER_CORE;
}

constexpr size_t SimtFifoRecordOffset(uint32_t slot, uint32_t sequence) noexcept
{
    return SimtFifoRecordsOffset +
           (static_cast<size_t>(slot) * ASCSAN_SIMT_FIFO_CAPACITY + sequence % ASCSAN_SIMT_FIFO_CAPACITY) *
               sizeof(AclsanSimtRawTraceRecord);
}

constexpr size_t SimtTraceBytes(uint32_t physicalCoreCount)
{
    return sizeof(AclsanSimtTraceHeader) + static_cast<size_t>(physicalCoreCount) * ASCSAN_SIMT_CORE_BYTES;
}

constexpr size_t ASCSAN_SIMT_SEGMENT_OFFSET = SimtTraceOffset(ASCSAN_SIMD_TRACE_END);
constexpr size_t ASCSAN_SIMT_SEGMENT_BYTES = SimtTraceBytes(ASCSAN_PHYSICAL_CORE_SLOT_COUNT);
constexpr size_t ASCSAN_TRACE_END_WITH_SIMT = ASCSAN_SIMT_SEGMENT_OFFSET + ASCSAN_SIMT_SEGMENT_BYTES;

constexpr bool TraceSegmentSizesMatch(
    uint64_t segmentBytes, uint64_t simtSegmentOffset, uint64_t simtSegmentBytes, size_t simdEnd)
{
    if (simtSegmentBytes == 0U) {
        return simtSegmentOffset == 0U && segmentBytes == simdEnd;
    }
    return simtSegmentOffset == SimtTraceOffset(simdEnd) &&
           simtSegmentBytes == SimtTraceBytes(ASCSAN_PHYSICAL_CORE_SLOT_COUNT) &&
           segmentBytes == simtSegmentOffset + simtSegmentBytes;
}

} // namespace aclsan

#endif // NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_DBI_TRACE_BUFFER_ABI_H

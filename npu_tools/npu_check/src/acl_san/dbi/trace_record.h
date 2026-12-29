/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_DBI_TRACE_RECORD_H
#define NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_DBI_TRACE_RECORD_H

#include "kernel_operator.h"
#include "trace_buffer_abi.h"
#if defined(NPU_CHECK_SIMT_PROBE) && defined(__NPU_ARCH__) && __NPU_ARCH__ == 3510 && defined(__DAV_VEC__)
#include "__clang_cce_simt_atomic.h"
#endif

#define BUILD_DYNAMIC_PROBE 1

namespace aclsan {

constexpr uint32_t ASCSAN_TRACE_WAIT_ROUNDS = 15U;
constexpr uint64_t ASCSAN_TRACE_WAIT_CYCLES = 300000000ULL;

__aicore__ inline uint32_t CaptureScalarAtomRedSysVaWindow()
{
    const uint64_t sysVaBase = static_cast<uint64_t>(__cce_scalar::get_sys_va_base());
    return static_cast<uint32_t>((sysVaBase >> ASCSAN_SCALAR_SYS_VA_WINDOW_SHIFT) & ASCSAN_SCALAR_SYS_VA_WINDOW_MASK);
}

__aicore__ inline void PublishTraceWriteControl(__gm__ AclsanTraceWriteLine* info)
{
    dcci(info, cache_line_t::ENTIRE_DATA_CACHE, dcci_dst_t::CACHELINE_OUT);
    AscendC::DataSyncBarrier<AscendC::MemDsbT::DDR>();
}

__aicore__ inline void DropTraceRecord(__gm__ AclsanTraceWriteLine* info)
{
    if (info->droppedCount != UINT32_MAX) {
        info->droppedCount = info->droppedCount + 1U;
    }
    PublishTraceWriteControl(info);
}

__aicore__ inline bool WaitForTraceSpace(__gm__ AclsanTraceReadLine* readControl, uint32_t sequence)
{
    for (uint32_t round = 0; round <= ASCSAN_TRACE_WAIT_ROUNDS; ++round) {
        const uint32_t readSequence = AscendC::ReadGmBypassDCache<uint32_t>(&readControl->readSequence);
        if (readSequence > sequence || sequence - readSequence > ASCSAN_TRACE_RECORDS_PER_CORE) {
            return false;
        }
        if (sequence - readSequence < ASCSAN_TRACE_RECORDS_PER_CORE) {
            return true;
        }
        if (round == ASCSAN_TRACE_WAIT_ROUNDS) {
            return false;
        }
        const uint64_t start = get_sys_cnt();
        while (static_cast<uint64_t>(get_sys_cnt() - start) < ASCSAN_TRACE_WAIT_CYCLES) {
        }
    }
    return false;
}

__aicore__ inline bool IsTraceSegmentValid(__gm__ AclsanTraceBufferHeader* header, uint32_t phyCoreId)
{
    constexpr uint64_t slots = ASCSAN_PHYSICAL_CORE_SLOT_COUNT;
    const bool validTail = header->simtSegmentBytes == 0U ?
                               header->simtSegmentOffset == 0U && header->segmentBytes == ASCSAN_SIMD_TRACE_END :
                               header->simtSegmentOffset == ASCSAN_SIMT_SEGMENT_OFFSET &&
                                   header->simtSegmentBytes == ASCSAN_SIMT_SEGMENT_BYTES &&
                                   header->segmentBytes == ASCSAN_TRACE_END_WITH_SIMT;
    return header->magic == ASCSAN_TRACE_BUFFER_MAGIC && header->launchId != 0U && header->physicalCoreCount == slots &&
           phyCoreId < slots && header->blockCount != 0U &&
           header->simdSegmentOffset == sizeof(AclsanTraceBufferHeader) &&
           header->simdSegmentBytes == ASCSAN_SIMD_SEGMENT_BYTES && validTail;
}

__aicore__ inline void PublishTraceRecord(
    __gm__ AclsanRawTraceRecord* record, __gm__ AclsanTraceWriteLine* writeControl, uint32_t sequence)
{
    // ENTIRE_DATA_CACHE covers every line of an 80-byte record; E7 validates visibility on hardware.
    dcci(record, cache_line_t::ENTIRE_DATA_CACHE, dcci_dst_t::CACHELINE_OUT);
    AscendC::DataSyncBarrier<AscendC::MemDsbT::DDR>();
    writeControl->writeSequence = sequence + 1U;
    PublishTraceWriteControl(writeControl);
}

__aicore__ inline void WriteTracePayload(
    __gm__ AclsanRawTraceRecord* record, int64_t pc, uint16_t apiId, DeviceInstructionCategory category,
    uint16_t pipeline, uint32_t blockId, uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4,
    uint32_t atomicMetadata = 0U)
{
    record->pc = static_cast<uint64_t>(pc);
    record->args[0] = arg0;
    record->args[1] = arg1;
    record->args[2] = arg2;
    record->args[3] = arg3;
    record->args[4] = arg4;
    record->instrId = apiId;
    record->siteId = 0U;
    record->category = category;
    record->pipeline = pipeline;
    record->blockId = blockId;
    record->atomicMetadata = atomicMetadata;
    record->padding = 0U;
    record->parameterBase = static_cast<uint64_t>(get_para_base());
}

// memInfo is the launch-owned segment passed through the hidden probe argument.
__aicore__ inline void WriteTraceRecord(
    __gm__ uint8_t* memInfo, int64_t pc, uint32_t bid, DeviceInstructionCategory category, uint16_t pipeline,
    uint16_t apiId, uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4,
    uint32_t atomicMetadata = 0U)
{
    if (memInfo == nullptr) {
        return;
    }
    (void)bid;
    __gm__ AclsanTraceBufferHeader* header = reinterpret_cast<__gm__ AclsanTraceBufferHeader*>(memInfo);
    const uint32_t phyCoreId = static_cast<uint32_t>(get_coreid());
    const uint32_t blockCount = header->blockCount;
    constexpr uint64_t slots = ASCSAN_PHYSICAL_CORE_SLOT_COUNT;
    constexpr uint64_t controlBytes = slots * sizeof(AclsanTraceControl);
    if (!IsTraceSegmentValid(header, phyCoreId)) {
        return;
    }
    const uint32_t blockId = static_cast<uint32_t>(AscendC::GetBlockIdx());
    const bool isAic = phyCoreId % ASCSAN_CORES_PER_DIE < ASCSAN_AIC_CORES_PER_DIE;
    const uint64_t blockLimit = isAic ? static_cast<uint64_t>(blockCount) : 2ULL * blockCount;
    if (static_cast<uint64_t>(blockId) >= blockLimit) {
        return;
    }
    __gm__ uint8_t* control =
        memInfo + sizeof(AclsanTraceBufferHeader) + static_cast<uint64_t>(phyCoreId) * sizeof(AclsanTraceControl);
    __gm__ AclsanTraceWriteLine* writeControl = reinterpret_cast<__gm__ AclsanTraceWriteLine*>(control);
    __gm__ AclsanTraceReadLine* readControl =
        reinterpret_cast<__gm__ AclsanTraceReadLine*>(control + sizeof(AclsanTraceWriteLine));
    const uint32_t sequence = writeControl->writeSequence;
    if (sequence == UINT32_MAX || !WaitForTraceSpace(readControl, sequence)) {
        DropTraceRecord(writeControl);
        return;
    }
    __gm__ uint8_t* ringAddress =
        memInfo + sizeof(AclsanTraceBufferHeader) + controlBytes +
        static_cast<uint64_t>(phyCoreId) * ASCSAN_TRACE_RECORDS_PER_CORE * sizeof(AclsanRawTraceRecord);
    __gm__ AclsanRawTraceRecord* record =
        reinterpret_cast<__gm__ AclsanRawTraceRecord*>(ringAddress) + sequence % ASCSAN_TRACE_RECORDS_PER_CORE;
    WriteTracePayload(record, pc, apiId, category, pipeline, blockId, arg0, arg1, arg2, arg3, arg4, atomicMetadata);
    PublishTraceRecord(record, writeControl, sequence);
}

// A scalar caller normally updates invocation state before the SIMT function.
// Pure SIMT kernels can establish their first invocation lazily in the lane
// writer below, so they do not depend on an application-side scalar call.
__aicore__ inline uint64_t WriteSimtCallContext(__gm__ uint8_t* memInfo, int64_t pc)
{
    if (memInfo == nullptr) {
        return 0U;
    }
    auto* trace = reinterpret_cast<__gm__ AclsanTraceBufferHeader*>(memInfo);
    const uint32_t coreId = static_cast<uint32_t>(get_coreid());
    if (!IsTraceSegmentValid(trace, coreId) || trace->simtSegmentBytes != ASCSAN_SIMT_SEGMENT_BYTES) {
        return 0U;
    }
    auto* sidecar = reinterpret_cast<__gm__ const AclsanSimtTraceHeader*>(memInfo + ASCSAN_SIMT_SEGMENT_OFFSET);
    const bool fifo = sidecar->version == ASCSAN_SIMT_FIFO_VERSION;
    if (sidecar->magic != ASCSAN_SIMT_TRACE_MAGIC || (!fifo && sidecar->version != ASCSAN_SIMT_TRACE_VERSION) ||
        sidecar->bytes != ASCSAN_SIMT_SEGMENT_BYTES || sidecar->physicalCoreCount != ASCSAN_PHYSICAL_CORE_SLOT_COUNT ||
        sidecar->threadsPerCore != ASCSAN_SIMT_THREADS_PER_CORE ||
        sidecar->recordsPerThread != (fifo ? ASCSAN_SIMT_FIFO_CAPACITY : ASCSAN_SIMT_RECORDS_PER_THREAD)) {
        return 0U;
    }
    auto* core = reinterpret_cast<__gm__ AclsanSimtCoreHeader*>(
        memInfo + ASCSAN_SIMT_SEGMENT_OFFSET + sizeof(AclsanSimtTraceHeader) +
        static_cast<uint64_t>(coreId) * ASCSAN_SIMT_CORE_BYTES);
    if (core->invocationId == UINT64_MAX || (!fifo && core->invocationId >= ASCSAN_SIMT_COMPLETION_BITS)) {
        core->flags = ASCSAN_SIMT_COVERAGE_INCOMPLETE;
        dcci(core, cache_line_t::ENTIRE_DATA_CACHE, dcci_dst_t::CACHELINE_OUT);
        return 0U;
    }
    const uint64_t invocation = core->invocationId + 1U;
    core->invocationId = invocation;
    if (!fifo) {
        core->scalarPc = static_cast<uint64_t>(pc);
    }
    dcci(core, cache_line_t::ENTIRE_DATA_CACHE, dcci_dst_t::CACHELINE_OUT);
    return fifo ? invocation : 0U;
}

#if defined(NPU_CHECK_SIMT_PROBE) && defined(__NPU_ARCH__) && __NPU_ARCH__ == 3510 && defined(__DAV_VEC__)
constexpr uint32_t SIMT_FIFO_LANE_ACTIVE = 1U;
constexpr uint32_t SIMT_FIFO_LANE_COLLIDED = 2U;
constexpr uint32_t SIMT_FIFO_LANE_SUPPRESSED = 3U;

__simt_callee__ __aicore__ inline uint32_t LoadSimtControl(const __gm__ uint32_t* value)
{
    return static_cast<uint32_t>(__builtin_cce_ldg_uncache_s32(
        reinterpret_cast<__gm__ int32_t*>(const_cast<__gm__ uint32_t*>(value)),
        static_cast<uint32_t>(LD_L2CacheType::L2_CACHE_HINT_NOTALLOC_KEEP)));
}

// A hot lane must give the independent host copy stream a chance to ACK.
// Bound the wait: a missing consumer must still become an incomplete trace,
// rather than hang the application or silently overwrite unread records.
__simt_callee__ __aicore__ inline bool WaitForSimtFifoSpace(
    const __gm__ uint32_t* read, uint32_t sequence, uint32_t& ack)
{
    ack = LoadSimtControl(read);
    if (sequence == UINT32_MAX || ack > sequence) {
        return false;
    }
    if (sequence - ack < ASCSAN_SIMT_FIFO_CAPACITY) {
        return true;
    }
    for (uint32_t round = 0; round <= ASCSAN_TRACE_WAIT_ROUNDS; ++round) {
        const uint64_t start = static_cast<uint64_t>(__cce_simt_get_CLOCK64());
        do {
            ack = LoadSimtControl(read);
            if (ack > sequence) {
                return false;
            }
            if (sequence - ack < ASCSAN_SIMT_FIFO_CAPACITY) {
                return true;
            }
        } while (static_cast<uint64_t>(__cce_simt_get_CLOCK64()) - start < ASCSAN_TRACE_WAIT_CYCLES);
    }
    return false;
}

__simt_callee__ __aicore__ inline void StoreSimtControl(__gm__ uint32_t* value, uint32_t data)
{
    __builtin_cce_stg_uncache_b32(
        reinterpret_cast<__gm__ int32_t*>(value), static_cast<int32_t>(data),
        static_cast<uint32_t>(ST_L2CacheType::L2_CACHE_HINT_WTS_FV));
}

__simt_callee__ __aicore__ inline void MarkSimtFifoLoss(
    __gm__ AclsanSimtFifoWriteControl* write, __gm__ SimtFifoFirstLoss* firstLoss, SimtFifoLoss reason, uint32_t core,
    uint32_t slot, uint32_t sequence, uint32_t ack)
{
    constexpr auto shared = ST_L2CacheType::L2_CACHE_HINT_WTS_FV;
    const auto flag = static_cast<uint32_t>(reason);
    if ((LoadSimtControl(&write->lossFlags) & flag) != 0U) {
        return;
    }
    if (LoadSimtControl(&firstLoss->state) == 0U &&
        atomicCAS<shared>(&firstLoss->state, 0U, SIMT_FIFO_FIRST_LOSS_WRITING) == 0U) {
        StoreSimtControl(&firstLoss->reason, flag);
        StoreSimtControl(&firstLoss->core, core);
        StoreSimtControl(&firstLoss->slot, slot);
        StoreSimtControl(&firstLoss->writeSequence, sequence);
        StoreSimtControl(&firstLoss->ack, ack);
        __threadfence();
        StoreSimtControl(&firstLoss->state, SIMT_FIFO_FIRST_LOSS_READY);
    }
    atomicOr<shared>(&write->lossFlags, flag);
}

__simt_callee__ __aicore__ inline void StoreSimtFifoPayload(
    __gm__ AclsanSimtRawTraceRecord* record, const AclsanSimtRawTraceRecord& data)
{
    // Non-cacheable, write-through stores allow the DMA consumer to read the payload after publication.
    auto* words = reinterpret_cast<__gm__ int64_t*>(record);
    constexpr auto shared = static_cast<uint32_t>(ST_L2CacheType::L2_CACHE_HINT_WTS_FV);
    __builtin_cce_stg_uncache_b64(words, static_cast<int64_t>(data.pc), shared);
    __builtin_cce_stg_uncache_b64(words + 1, static_cast<int64_t>(data.base), shared);
    __builtin_cce_stg_uncache_b64(words + 2, data.offset, shared);
    __builtin_cce_stg_uncache_b64(words + 3, static_cast<int64_t>(data.invocationId), shared);
    __builtin_cce_stg_uncache_b64(words + 4, static_cast<int64_t>(data.scalarPc), shared);
    const uint64_t instructionAndBlock = data.instructionId | (static_cast<uint64_t>(data.blockId) << 32U);
    const uint64_t lane = data.threadX | (static_cast<uint64_t>(data.threadY) << 16U) |
                          (static_cast<uint64_t>(data.threadZ) << 32U) | (static_cast<uint64_t>(data.blockDimX) << 48U);
    const uint64_t dimensionsAndKind =
        data.blockDimY | (static_cast<uint64_t>(data.blockDimZ) << 16U) | (static_cast<uint64_t>(data.reserved) << 32U);
    __builtin_cce_stg_uncache_b64(words + 5, static_cast<int64_t>(instructionAndBlock), shared);
    __builtin_cce_stg_uncache_b64(words + 6, static_cast<int64_t>(lane), shared);
    __builtin_cce_stg_uncache_b64(words + 7, static_cast<int64_t>(dimensionsAndKind), shared);
}

constexpr auto SIMT_SHARED = ST_L2CacheType::L2_CACHE_HINT_WTS_FV;
constexpr uint64_t SIMT_UB_VA_WINDOW_OFFSET = 0x80000U;

__simt_callee__ __aicore__ inline bool ResolveSimtGenericUbAddress(
    uint64_t base, int64_t offset, uint32_t bytes, uint64_t& ubOffset)
{
    if (bytes == 0U) {
        return false;
    }
    uint64_t effectiveAddress = 0U;
    if (!ResolveSimtEffectiveAddress(base, offset, bytes, effectiveAddress)) {
        return false;
    }
    const uint64_t sharedBase = static_cast<uint64_t>(__cce_scalar::get_sys_va_base()) + SIMT_UB_VA_WINDOW_OFFSET;
    if (effectiveAddress < sharedBase) {
        return false;
    }
    ubOffset = effectiveAddress - sharedBase;
    return ubOffset < SIMT_UB_BYTES && bytes <= SIMT_UB_BYTES - ubOffset;
}

__simt_callee__ __aicore__ inline void ResetSimtRegion(__gm__ SimtRaceShadow* shadow, uint32_t begin, bool finish)
{
    // Keep the marker aligned with SimtTidState::multiWarp. TrackSimtAccess
    // lazily clears this phase-local state on the first access after a barrier.
    constexpr uint32_t SIMT_SYNCED = 1U << 2U;
    for (uint32_t i = begin; i < begin + SIMT_REGION_BYTES; ++i) {
        auto* state = &shadow->entries[i].state;
        const auto value = LoadSimtControl(state);
        if (value != 0U) {
            StoreSimtControl(state, finish ? 0U : value | SIMT_SYNCED);
        }
    }
    if (finish) {
        const uint32_t summaryBegin = begin / SIMT_BITMAP_BITS;
        constexpr uint32_t summaryWords = SIMT_REGION_BYTES / SIMT_BITMAP_BITS;
        for (uint32_t word = 0; word < summaryWords; ++word) {
            StoreSimtControl(&shadow->readSummary[summaryBegin + word], 0U);
            StoreSimtControl(&shadow->writeSummary[summaryBegin + word], 0U);
        }
    }
}

__simt_callee__ __aicore__ inline void ResetSimtRegions(__gm__ SimtRaceShadow* shadow, bool finish)
{
    for (uint32_t word = 0; word < SIMT_BITMAP_WORDS; ++word) {
        uint32_t mask = LoadSimtControl(&shadow->active[word]);
        if (finish) {
            mask |= LoadSimtControl(&shadow->touched[word]);
        }
        if (mask == 0U) {
            continue;
        }
        StoreSimtControl(&shadow->active[word], 0U);
        StoreSimtControl(&shadow->touched[word], finish ? 0U : LoadSimtControl(&shadow->touched[word]) | mask);
        for (uint32_t bit = 0; mask != 0U; ++bit, mask >>= 1U) {
            if ((mask & 1U) != 0U) {
                ResetSimtRegion(shadow, (word * SIMT_BITMAP_BITS + bit) * SIMT_REGION_BYTES, finish);
            }
        }
    }
    __threadfence();
}

// A thread cannot reach its next probe until the original block barrier releases it.
__simt_callee__ __aicore__ inline void ObserveSimtBarrier(
    __gm__ SimtRaceShadow* shadow, uint32_t tid, uint32_t lanes, uint32_t pc)
{
    StoreSimtControl(&shadow->barrierPc[tid], pc);
    StoreSimtControl(&shadow->round[tid], LoadSimtControl(&shadow->round[tid]) + 1U);
    __threadfence();
    if (atomicAdd<SIMT_SHARED>(&shadow->arrivals, 1U) != lanes - 1U) {
        return;
    }
    StoreSimtControl(&shadow->arrivals, 0U);
    const uint32_t round = LoadSimtControl(&shadow->phase) + 1U;
    for (uint32_t i = 0; i < lanes; ++i) {
        if (LoadSimtControl(&shadow->round[i]) != round || LoadSimtControl(&shadow->barrierPc[i]) != pc) {
            return;
        }
    }
    // This probe runs immediately before the user's block barrier. Non-leader lanes
    // remain in that barrier, so no next-phase access can race with the reset below.
    ResetSimtRegions(shadow, false);
    StoreSimtControl(&shadow->phase, round);
    __threadfence();
}

struct SimtRaceWriter {
    __gm__ uint8_t* coreAddress;
    __gm__ SimtFifoFirstLoss* loss;
    uint32_t core;
    uint32_t slot;
};

__simt_callee__ __aicore__ inline void EmitSimtRace(
    const SimtRaceWriter& writer, AclsanSimtRawTraceRecord payload, uint32_t address, uint32_t bytes, uint32_t phase,
    uint64_t previous)
{
    auto* write =
        reinterpret_cast<__gm__ AclsanSimtFifoWriteControl*>(writer.coreAddress + SimtFifoWriteOffset) + writer.slot;
    auto* read = reinterpret_cast<__gm__ const uint32_t*>(writer.coreAddress + SimtFifoReadOffset) + writer.slot;
    const uint32_t sequence = LoadSimtControl(&write->writeSequence);
    uint32_t ack = 0;
    if (!WaitForSimtFifoSpace(read, sequence, ack)) {
        MarkSimtFifoLoss(write, writer.loss, SimtFifoLoss::MemoryTimeout, writer.core, writer.slot, sequence, ack);
        return;
    }
    // Reuse the FIFO address words for the resolved range, phase and previous accessor.
    payload.base = address | (static_cast<uint64_t>(bytes) << 32U);
    payload.offset = static_cast<int64_t>(previous);
    payload.scalarPc |= static_cast<uint64_t>(phase) << 32U;
    payload.reserved = static_cast<uint32_t>(previous ? AclsanSimtRecordKind::Conflict : AclsanSimtRecordKind::Summary);
    auto* records = reinterpret_cast<__gm__ AclsanSimtRawTraceRecord*>(writer.coreAddress + SimtFifoRecordsOffset);
    StoreSimtFifoPayload(
        records + writer.slot * ASCSAN_SIMT_FIFO_CAPACITY + sequence % ASCSAN_SIMT_FIFO_CAPACITY, payload);
    __threadfence();
    StoreSimtControl(&write->writeSequence, sequence + 1U);
}

__simt_callee__ __aicore__ inline uint64_t SimtWitness(uint32_t pc, uint32_t tid, SimtAccess mode)
{
    return pc | (static_cast<uint64_t>(tid + 1U) << 32U) | (static_cast<uint64_t>(mode) << 48U);
}

__simt_callee__ __aicore__ inline uint64_t UpdateSimtByte(
    __gm__ TrackingEntry* entry, uint32_t old, uint32_t pc, uint32_t tid, SimtAccess mode)
{
    SimtTidState state = __builtin_bit_cast(SimtTidState, old);
    uint64_t previous = 0U;
    switch (TrackSimtAccess(state, tid, mode)) {
        case SimtAction::ConflictFirst:
            previous = SimtWitness(LoadSimtControl(&entry->pc), state.firstTid, DecodeSimtAccess(state.accessType));
            state.secondType = static_cast<uint32_t>(SIMT_REPORTED);
            break;
        case SimtAction::ConflictSecond:
            previous =
                SimtWitness(LoadSimtControl(&entry->secondPc), state.secondTid, DecodeSimtAccess(state.secondType));
            state.secondType = static_cast<uint32_t>(SIMT_REPORTED);
            break;
        case SimtAction::First:
            StoreSimtControl(&entry->pc, pc);
            break;
        case SimtAction::Second:
            StoreSimtControl(&entry->secondPc, pc);
            break;
        case SimtAction::Keep:
            break;
    }
    __threadfence();
    atomicExch<SIMT_SHARED>(&entry->state, __builtin_bit_cast(uint32_t, state));
    return previous;
}

__simt_callee__ __aicore__ inline bool MarkSimtSummary(__gm__ SimtRaceShadow* shadow, uint32_t address, SimtAccess mode)
{
    auto* summary = mode == SimtAccess::Read ? shadow->readSummary : shadow->writeSummary;
    const uint32_t wordIndex = address / SIMT_BITMAP_BITS;
    const uint32_t mask = 1U << (address % SIMT_BITMAP_BITS);
    auto* word = &summary[wordIndex];
    uint32_t old = LoadSimtControl(word);
    while ((old & mask) == 0U) {
        const uint32_t updated = old | mask;
        const uint32_t observed = atomicCAS<SIMT_SHARED>(word, old, updated);
        if (observed == old) {
            return true;
        }
        old = observed;
    }
    return false;
}

__simt_callee__ __aicore__ inline uint64_t CheckSimtByte(
    __gm__ SimtRaceShadow* shadow, uint32_t address, uint32_t pc, uint32_t tid, SimtAccess mode, bool& first)
{
    constexpr uint32_t SIMT_LOCK = 1U;
    auto* entry = &shadow->entries[address];
    // Release inside the successful branch so other lanes in this warp can retry.
    for (;;) {
        const uint32_t old = LoadSimtControl(&entry->state);
        if ((old & SIMT_LOCK) == 0U && atomicCAS<SIMT_SHARED>(&entry->state, old, old | SIMT_LOCK) == old) {
            first = MarkSimtSummary(shadow, address, mode);
            return UpdateSimtByte(entry, old, pc, tid, mode);
        }
    }
}

__simt_callee__ __aicore__ inline void CheckSimtAccess(
    __gm__ SimtRaceShadow* shadow, const SimtRaceWriter& writer, AclsanSimtRawTraceRecord payload, uint32_t tid,
    uint32_t bytes)
{
    uint64_t begin = 0U;
    if (!ResolveSimtEffectiveAddress(payload.base, payload.offset, bytes, begin) || begin >= SIMT_UB_BYTES) {
        return;
    }
    const auto mode = SimtAccessMode(payload.instructionId);
    const auto phase = LoadSimtControl(&shadow->phase);
    // Only a SIMT_CALL with a parent supplies cross-pipeline summaries.
    const bool emitSummary = payload.scalarPc != 0U;
    uint64_t witness = 0U;
    uint32_t start = begin;
    uint32_t first = begin;
    uint32_t i = begin;
    for (; i < begin + bytes && i < SIMT_UB_BYTES; ++i) {
        if (i == begin || i % SIMT_REGION_BYTES == 0U) {
            const uint32_t region = i / SIMT_REGION_BYTES;
            atomicOr<SIMT_SHARED>(&shadow->active[region / SIMT_BITMAP_BITS], 1U << (region % SIMT_BITMAP_BITS));
        }
        bool initial = false;
        const auto conflict = CheckSimtByte(shadow, i, static_cast<uint32_t>(payload.pc), tid, mode, initial);
        if (conflict != witness) {
            if (witness) {
                EmitSimtRace(writer, payload, start, i - start, phase, witness);
            }
            start = i;
            witness = conflict;
        }
        if (!initial) {
            if (emitSummary && i > first) {
                EmitSimtRace(writer, payload, first, i - first, phase, 0U);
            }
            first = i + 1U;
        }
    }
    if (witness) {
        EmitSimtRace(writer, payload, start, i - start, phase, witness);
    }
    if (emitSummary && i > first) {
        EmitSimtRace(writer, payload, first, i - first, phase, 0U);
    }
}

__simt_callee__ __aicore__ inline uint64_t LoadSimtControl64(__gm__ uint64_t* value)
{
    return static_cast<uint64_t>(__builtin_cce_ldg_uncache_s64(
        reinterpret_cast<__gm__ int64_t*>(value), static_cast<uint32_t>(LD_L2CacheType::L2_CACHE_HINT_NOTALLOC_KEEP)));
}

// END completes a lane even when its BEGIN could not be published. Only the owner can count it once.
__simt_callee__ __aicore__ inline void CompleteSimtFifoLane(
    __gm__ AclsanSimtFifoLane* lane, __gm__ SimtFifoCompletion* completion, uint32_t owner, uint32_t lanes,
    __gm__ SimtRaceShadow* shadow)
{
    constexpr auto shared = ST_L2CacheType::L2_CACHE_HINT_WTS_FV;
    const uint32_t invocation = static_cast<uint32_t>(lane->invocationId);
    __threadfence();
    if (atomicCAS<shared>(&lane->owner, owner, 0U) != owner) {
        StoreSimtControl(&completion->invalidContext, 1U);
        return;
    }
    if (atomicAdd<shared>(&completion->endedThreads, 1U) == lanes - 1U) {
        if (shadow != nullptr) {
            ResetSimtRegions(shadow, true);
            StoreSimtControl(&shadow->phase, 0U);
            StoreSimtControl(&shadow->arrivals, 0U);
        }
        StoreSimtControl(&completion->endedThreads, 0U);
        // Make the reset visible before publishing completion to the next invocation.
        __threadfence();
        StoreSimtControl(&completion->completedCalls, invocation);
        __threadfence();
    }
}

__simt_callee__ __aicore__ inline void WriteSimtFifoRecord(
    __gm__ uint8_t* coreAddress, __gm__ SimtFifoFirstLoss* firstLoss, uint32_t core, AclsanSimtRawTraceRecord payload,
    uint32_t elementBytes, bool ubAccess = false, __gm__ SimtRaceShadow* shadow = nullptr)
{
    const uint32_t lanes = static_cast<uint32_t>(payload.blockDimX) * payload.blockDimY * payload.blockDimZ;
    const uint32_t linear =
        payload.threadX + static_cast<uint32_t>(payload.blockDimX) *
                              (payload.threadY + static_cast<uint32_t>(payload.blockDimY) * payload.threadZ);
    const uint32_t slot = (static_cast<uint64_t>(payload.blockId) * lanes + linear) % ASCSAN_SIMT_THREADS_PER_CORE;
    auto* write = reinterpret_cast<__gm__ AclsanSimtFifoWriteControl*>(coreAddress + SimtFifoWriteOffset) + slot;
    auto* read = reinterpret_cast<__gm__ const uint32_t*>(coreAddress + SimtFifoReadOffset) + slot;
    auto* lane = reinterpret_cast<__gm__ AclsanSimtFifoLane*>(coreAddress + SimtFifoLaneOffset) + slot;
    auto* completion = reinterpret_cast<__gm__ SimtFifoCompletion*>(coreAddress + sizeof(AclsanSimtCoreHeader));
    const bool begin = payload.instructionId == ASCSAN_SIMT_START_INSTRUCTION_ID;
    const bool end = payload.instructionId == ASCSAN_SIMT_END_INSTRUCTION_ID;
    const bool barrier = payload.instructionId == ASCSAN_SIMT_BARRIER_INSTRUCTION_ID;
    constexpr auto shared = ST_L2CacheType::L2_CACHE_HINT_WTS_FV;
    if (begin) {
        if (atomicCAS<shared>(&lane->owner, 0U, SIMT_FIFO_LANE_ACTIVE) != 0U) {
            // Without an unambiguous owner, discard later records from this slot.
            StoreSimtControl(&completion->invalidContext, 1U);
            atomicExch<shared>(&lane->owner, SIMT_FIFO_LANE_COLLIDED);
            MarkSimtFifoLoss(
                write, firstLoss, SimtFifoLoss::OwnerConflict, core, slot, LoadSimtControl(&write->writeSequence),
                LoadSimtControl(read));
            return;
        }
        auto* context = reinterpret_cast<__gm__ AclsanSimtCoreHeader*>(coreAddress);
        // Scalar can issue ahead. Number invocations in SIMT execution order.
        const uint64_t issued = LoadSimtControl64(&context->invocationId);
        const uint32_t completed = issued == 0U ? 0U : LoadSimtControl(&completion->completedCalls);
        const bool invalidCall = issued != 0U && issued <= completed;
        if (LoadSimtControl(&completion->invalidContext) != 0U || LoadSimtControl(&context->flags) != 0U ||
            invalidCall) {
            StoreSimtControl(&completion->invalidContext, 1U);
            atomicExch<shared>(&lane->owner, SIMT_FIFO_LANE_COLLIDED);
            MarkSimtFifoLoss(
                write, firstLoss, SimtFifoLoss::InvalidContext, core, slot, LoadSimtControl(&write->writeSequence),
                LoadSimtControl(read));
            return;
        }
        if (shadow != nullptr) {
            StoreSimtControl(&shadow->round[linear], 0U);
            lane->hasParent = issued != 0U;
        }
        lane->invocationId = static_cast<uint64_t>(completed) + 1U;
        lane->blockId = payload.blockId;
    } else {
        const uint32_t owner = LoadSimtControl(&lane->owner);
        if (owner == SIMT_FIFO_LANE_SUPPRESSED && lane->blockId == payload.blockId) {
            if (end) {
                CompleteSimtFifoLane(lane, completion, SIMT_FIFO_LANE_SUPPRESSED, lanes, shadow);
            }
            return;
        }
        if (owner != SIMT_FIFO_LANE_ACTIVE || lane->blockId != payload.blockId ||
            (!end && !barrier && elementBytes == 0U)) {
            if (end) {
                // An unmatched END must not advance a different invocation's cursor.
                StoreSimtControl(&completion->invalidContext, 1U);
            }
            MarkSimtFifoLoss(
                write, firstLoss, SimtFifoLoss::InvalidContext, core, slot, LoadSimtControl(&write->writeSequence),
                LoadSimtControl(read));
            return;
        }
    }

    if (shadow != nullptr && barrier) {
        ObserveSimtBarrier(shadow, linear, lanes, static_cast<uint32_t>(payload.pc));
    }
    if (shadow != nullptr &&
        (IsSimtLdsStsInstruction(payload.instructionId) || IsSimtUbAtomicInstruction(payload.instructionId) ||
         (ubAccess && IsSimtGenericMemoryInstruction(payload.instructionId)))) {
        payload.invocationId = lane->invocationId;
        payload.scalarPc = lane->hasParent;
        SimtRaceWriter writer{coreAddress, firstLoss, core, slot};
        CheckSimtAccess(shadow, writer, payload, linear, elementBytes);
        return;
    }
    const uint32_t sequence = LoadSimtControl(&write->writeSequence);
    uint32_t ack = 0U;
    if (!WaitForSimtFifoSpace(read, sequence, ack)) {
        if (begin) {
            // Keep the slot reserved until END. Host dispatch requires a published BEGIN.
            __threadfence();
            atomicCAS<shared>(&lane->owner, SIMT_FIFO_LANE_ACTIVE, SIMT_FIFO_LANE_SUPPRESSED);
        }
        auto reason = begin   ? SimtFifoLoss::BeginTimeout :
                      end     ? SimtFifoLoss::EndTimeout :
                      barrier ? SimtFifoLoss::BarrierTimeout :
                                SimtFifoLoss::MemoryTimeout;
        if (sequence == UINT32_MAX || ack > sequence) {
            reason = SimtFifoLoss::InvalidCursor;
        }
        MarkSimtFifoLoss(write, firstLoss, reason, core, slot, sequence, ack);
    } else {
        payload.invocationId = lane->invocationId;
        const auto kind = begin   ? AclsanSimtRecordKind::Begin :
                          end     ? AclsanSimtRecordKind::End :
                          barrier ? AclsanSimtRecordKind::Barrier :
                                    AclsanSimtRecordKind::Memory;
        payload.reserved = MakeSimtRecordReserved(kind, SimtRecordAddressSpace(payload.reserved));
        auto* record = reinterpret_cast<__gm__ AclsanSimtRawTraceRecord*>(coreAddress + SimtFifoRecordsOffset) +
                       slot * ASCSAN_SIMT_FIFO_CAPACITY + sequence % ASCSAN_SIMT_FIFO_CAPACITY;
        StoreSimtFifoPayload(record, payload);
        __threadfence();
        StoreSimtControl(&write->writeSequence, sequence + 1U);
    }
    if (end) {
        CompleteSimtFifoLane(lane, completion, SIMT_FIFO_LANE_ACTIVE, lanes, shadow);
    }
}

// SIMT helpers must use the same execution mode as the injected callee. All
// stores are lane-private; the scalar writer and its cache intrinsics are not
// called from this path.
__simt_callee__ __aicore__ inline void WriteSimtTraceRecord(
    __gm__ uint8_t* memInfo, int64_t pc, uint32_t bid, uint32_t instructionId, uint64_t base, int64_t offset,
    uint32_t elementBytes)
{
    (void)bid;
    if (memInfo == nullptr) {
        return;
    }
    auto* trace = reinterpret_cast<__gm__ const AclsanTraceBufferHeader*>(memInfo);
    const uint32_t coreId = __cce_simt_get_COREID();
    // The SIMT callee cannot call the scalar layout validator.
    if (trace->magic != ASCSAN_TRACE_BUFFER_MAGIC || trace->launchId == 0U || trace->blockCount == 0U ||
        trace->physicalCoreCount != ASCSAN_PHYSICAL_CORE_SLOT_COUNT || coreId >= ASCSAN_PHYSICAL_CORE_SLOT_COUNT ||
        trace->simdSegmentOffset != sizeof(AclsanTraceBufferHeader) ||
        trace->simdSegmentBytes != ASCSAN_SIMD_SEGMENT_BYTES ||
        trace->simtSegmentOffset != ASCSAN_SIMT_SEGMENT_OFFSET ||
        trace->simtSegmentBytes != ASCSAN_SIMT_SEGMENT_BYTES || trace->segmentBytes != ASCSAN_TRACE_END_WITH_SIMT) {
        return;
    }
    auto* sidecar = reinterpret_cast<__gm__ AclsanSimtTraceHeader*>(memInfo + ASCSAN_SIMT_SEGMENT_OFFSET);
    const bool fifo = sidecar->version == ASCSAN_SIMT_FIFO_VERSION;
    if (sidecar->magic != ASCSAN_SIMT_TRACE_MAGIC || (!fifo && sidecar->version != ASCSAN_SIMT_TRACE_VERSION) ||
        sidecar->bytes != ASCSAN_SIMT_SEGMENT_BYTES || sidecar->physicalCoreCount != ASCSAN_PHYSICAL_CORE_SLOT_COUNT ||
        sidecar->threadsPerCore != ASCSAN_SIMT_THREADS_PER_CORE ||
        sidecar->recordsPerThread != (fifo ? ASCSAN_SIMT_FIFO_CAPACITY : ASCSAN_SIMT_RECORDS_PER_THREAD)) {
        return;
    }
    const uint32_t x = __cce_simt_get_TID_X();
    const uint32_t y = __cce_simt_get_TID_Y();
    const uint32_t z = __cce_simt_get_TID_Z();
    const uint32_t dimX = __cce_simt_get_BLOCK_DIM_X();
    const uint32_t dimY = __cce_simt_get_BLOCK_DIM_Y();
    const uint32_t dimZ = __cce_simt_get_BLOCK_DIM_Z();
    const uint64_t linear = x + static_cast<uint64_t>(dimX) * (y + static_cast<uint64_t>(dimY) * z);
    auto* coreAddress = memInfo + ASCSAN_SIMT_SEGMENT_OFFSET + sizeof(AclsanSimtTraceHeader) +
                        static_cast<uint64_t>(coreId) * ASCSAN_SIMT_CORE_BYTES;
    // Generic LD/ST uses a SYS_VA aperture for both GM and UB. Resolve that
    // aperture before selecting the FIFO or legacy trace format so both paths
    // classify the same access consistently.
    const bool genericLoad = instructionId >= SIMT_LD_FIRST && instructionId <= SIMT_LD_LAST;
    const bool genericStore = instructionId >= SIMT_ST_FIRST && instructionId <= SIMT_ST_LAST;
    auto addressSpace = AclsanSimtRecordAddressSpace::Unspecified;
    uint64_t memcheckUbOffset = 0U;
    bool genericUbForMemcheck = false;
    if ((genericLoad || genericStore) && sidecar->shadowCount == 0U) {
        const uint64_t sysVaBase = static_cast<uint64_t>(__cce_scalar::get_sys_va_base());
        if (ResolveSimtUbOffset(base, offset, elementBytes, sysVaBase, memcheckUbOffset)) {
            // UB memcheck currently reports writes. A UB load must not be
            // misrouted to the GM checker, while a store is normalized to the
            // physical UB offset and retains its original opcode.
            genericUbForMemcheck = true;
            addressSpace = AclsanSimtRecordAddressSpace::UB;
            if (genericLoad) {
                return;
            }
        }
    }
    if (fifo) {
        bool ubAccess = false;
        if (sidecar->shadowCount != 0U && IsSimtGenericMemoryInstruction(instructionId)) {
            uint64_t ubOffset = 0U;
            if (ResolveSimtGenericUbAddress(base, offset, elementBytes, ubOffset)) {
                base = ubOffset;
                offset = 0;
                ubAccess = true;
            } else if (!sidecar->collectGm) {
                return;
            }
        } else if (genericUbForMemcheck) {
            base = memcheckUbOffset;
            offset = 0;
        }
        const uint32_t blockId = static_cast<uint32_t>(__cce_simt_get_BLOCKID());
        const uint32_t aiv = sidecar->shadowCount == SIMT_AIV_COUNT ?
                                 coreId - (coreId / ASCSAN_CORES_PER_DIE + 1U) * ASCSAN_AIC_CORES_PER_DIE :
                                 blockId;
        if ((sidecar->shadowCount != 0U && aiv >= sidecar->shadowCount) || dimX == 0U || dimY == 0U || dimZ == 0U ||
            x >= dimX || y >= dimY || z >= dimZ ||
            static_cast<uint64_t>(dimX) * dimY * dimZ > ASCSAN_SIMT_THREADS_PER_CORE) {
            auto* control = reinterpret_cast<__gm__ AclsanSimtFifoWriteControl*>(coreAddress + SimtFifoWriteOffset);
            auto* read = reinterpret_cast<__gm__ const uint32_t*>(coreAddress + SimtFifoReadOffset);
            MarkSimtFifoLoss(
                control, &sidecar->firstLoss, SimtFifoLoss::InvalidContext, coreId, 0U,
                LoadSimtControl(&control->writeSequence), LoadSimtControl(read));
            return;
        }
        AclsanSimtRawTraceRecord payload{
            static_cast<uint64_t>(pc),
            base,
            offset,
            0U,
            0U,
            instructionId,
            blockId,
            static_cast<uint16_t>(x),
            static_cast<uint16_t>(y),
            static_cast<uint16_t>(z),
            static_cast<uint16_t>(dimX),
            static_cast<uint16_t>(dimY),
            static_cast<uint16_t>(dimZ),
            MakeSimtRecordReserved(AclsanSimtRecordKind::Memory, addressSpace)};
        if (instructionId == ASCSAN_SIMT_START_INSTRUCTION_ID) {
            payload.base = static_cast<uint64_t>(__cce_simt_get_para_base_imp());
        }
        __gm__ SimtRaceShadow* shadow = nullptr;
        if (sidecar->shadowCount != 0U) {
            shadow = reinterpret_cast<__gm__ SimtRaceShadow*>(memInfo + ASCSAN_TRACE_END_WITH_SIMT) + aiv;
        }
        WriteSimtFifoRecord(coreAddress, &sidecar->firstLoss, coreId, payload, elementBytes, ubAccess, shadow);
        return;
    }
    if (instructionId == ASCSAN_SIMT_START_INSTRUCTION_ID || instructionId == ASCSAN_SIMT_BARRIER_INSTRUCTION_ID) {
        return;
    }
    auto* core = reinterpret_cast<__gm__ AclsanSimtCoreHeader*>(coreAddress);
    // Out-of-budget lanes only set an idempotent sticky flag in partition 0.
    // They never modify its cursor or overwrite another lane's access records.
    auto* thread = reinterpret_cast<__gm__ AclsanSimtThreadHeader*>(
        coreAddress + sizeof(AclsanSimtCoreHeader) +
        (linear < ASCSAN_SIMT_THREADS_PER_CORE ? linear : 0U) * ASCSAN_SIMT_THREAD_BYTES);
    if (linear >= ASCSAN_SIMT_THREADS_PER_CORE || dimX == 0 || dimY == 0 || dimZ == 0 || dimX > UINT16_MAX ||
        dimY > UINT16_MAX || dimZ > UINT16_MAX) {
        thread->invalidContext = 1U;
        return;
    }
    if (core->invocationId == 0) {
        // All lanes store the same first invocation value. This is the pure
        // SIMT kernel-entry path; a scalar SIMT_CALL has already initialized
        // the field for hybrid launches.
        core->invocationId = 1U;
        core->scalarPc = 0U;
    }
    const uint64_t invocation = core->invocationId;
    if (invocation > ASCSAN_SIMT_COMPLETION_BITS) {
        thread->invalidContext = 1U;
        return;
    }
    if (thread->lastInvocation != invocation && thread->lastInvocation > thread->completedInvocation) {
        thread->invalidContext = 1U;
    }
    thread->lastInvocation = invocation;
    if (instructionId == ASCSAN_SIMT_END_INSTRUCTION_ID) {
        thread->completedInvocation = invocation;
        thread->completedInvocations |= 1ULL << (invocation - 1U);
        return;
    }
    if (elementBytes == 0) {
        thread->invalidContext = 1U; // Executed GM-capable instruction outside this phase's coverage.
        return;
    }
    const uint32_t index = thread->recordCount;
    if (index >= ASCSAN_SIMT_RECORDS_PER_THREAD) {
        if (thread->overflowCount != UINT32_MAX) {
            thread->overflowCount = thread->overflowCount + 1U;
        }
        return;
    }
    auto* record = reinterpret_cast<__gm__ AclsanSimtRawTraceRecord*>(
                       reinterpret_cast<__gm__ uint8_t*>(thread) + sizeof(AclsanSimtThreadHeader)) +
                   index;
    record->pc = static_cast<uint64_t>(pc);
    record->base = base;
    record->offset = offset;
    record->invocationId = invocation;
    record->scalarPc = core->scalarPc;
    record->instructionId = instructionId;
    record->blockId = __cce_simt_get_BLOCKID();
    record->threadX = x;
    record->threadY = y;
    record->threadZ = z;
    record->blockDimX = dimX;
    record->blockDimY = dimY;
    record->blockDimZ = dimZ;
    record->reserved = MakeSimtRecordReserved(AclsanSimtRecordKind::Memory, addressSpace);
    // Host consumes this sidecar only after successful stream synchronization.
    thread->recordCount = index + 1U;
}
#endif

} // namespace aclsan

#endif // NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_DBI_TRACE_RECORD_H

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtGenericMemoryInstruction(uint32_t instructionId) noexcept
{
    return (instructionId >= SIMT_LD_FIRST && instructionId <= SIMT_LD_LAST) ||
           (instructionId >= SIMT_ST_FIRST && instructionId <= SIMT_ST_LAST);
}

ACLSAN_SIMT_ACCESS_FUNCTION inline bool ResolveSimtEffectiveAddress(
    uint64_t base, int64_t offset, uint32_t elementBytes, uint64_t& address) noexcept
{
    if (elementBytes == 0U) {
        return false;
    }
    if (offset >= 0) {
        const uint64_t count = static_cast<uint64_t>(offset);
        if (count > UINT64_MAX / elementBytes) {
            return false;
        }
        const uint64_t delta = count * elementBytes;
        if (base > UINT64_MAX - delta) {
            return false;
        }
        address = base + delta;
        return true;
    }
    const uint64_t count = static_cast<uint64_t>(-(offset + 1)) + 1U;
    if (count > UINT64_MAX / elementBytes) {
        return false;
    }
    const uint64_t delta = count * elementBytes;
    if (delta > base) {
        return false;
    }
    address = base - delta;
    return true;
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtLdsStsInstruction(uint32_t instructionId) noexcept
{
    return instructionId >= SIMT_LDS_FIRST && instructionId <= SIMT_STS_LAST;
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtUbAtomicInstruction(uint32_t id) noexcept
{
    return (id >= SIMT_RED_FIRST && id <= SIMT_RED_LAST) || (id >= SIMT_ATOM_FIRST && id <= SIMT_ATOM_LAST);
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool IsSimtRaceMemoryInstruction(uint32_t id) noexcept
{
    return IsSimtGenericMemoryInstruction(id) || IsSimtLdsStsInstruction(id) || IsSimtUbAtomicInstruction(id);
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr SimtAccess SimtAccessMode(uint32_t id) noexcept
{
    if (id >= SIMT_RED_FIRST && id <= SIMT_RED_LAST) {
        return SimtAccess::Add;
    }
    switch (id) {
        case 362U:
        case 369U:
            return SimtAccess::Max;
        case 363U:
        case 367U:
            return SimtAccess::Min;
        case 364U:
        case 365U:
            return SimtAccess::Add;
        case 366U:
            return SimtAccess::Exch;
        case 368U:
            return SimtAccess::Cas;
        default:
            return (id >= SIMT_ST_FIRST && id <= SIMT_ST_LAST) || (id >= SIMT_STS_FIRST && id <= SIMT_STS_LAST) ?
                       SimtAccess::Write :
                       SimtAccess::Read;
    }
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr uint32_t SimtScheduler(uint32_t tid) { return (tid / 32U) % 4U; }

ACLSAN_SIMT_ACCESS_FUNCTION constexpr bool SimtConflicts(
    SimtAccess prior, uint32_t priorTid, SimtAccess mode, uint32_t tid)
{
    return prior != SimtAccess::None && SimtScheduler(priorTid) != SimtScheduler(tid) &&
           (prior != mode || mode == SimtAccess::Write);
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr SimtAccess DecodeSimtAccess(uint32_t value) noexcept
{
    return static_cast<SimtAccess>(value);
}

ACLSAN_SIMT_ACCESS_FUNCTION constexpr SimtAction TrackSimtAccess(SimtTidState& state, uint32_t tid, SimtAccess mode)
{
    if (state.multiWarp) {
        state.multiWarp = 0U;
        state.accessType = state.secondType = static_cast<uint32_t>(SimtAccess::None);
    }
    if (DecodeSimtAccess(state.secondType) == SIMT_REPORTED) {
        return SimtAction::Keep;
    }
    if (SimtConflicts(DecodeSimtAccess(state.accessType), state.firstTid, mode, tid)) {
        return SimtAction::ConflictFirst;
    }
    if (SimtConflicts(DecodeSimtAccess(state.secondType), state.secondTid, mode, tid)) {
        return SimtAction::ConflictSecond;
    }
    if (mode == SimtAccess::Write || DecodeSimtAccess(state.accessType) == SimtAccess::None) {
        state.accessType = static_cast<uint32_t>(mode);
        state.firstTid = tid;
        state.secondType = static_cast<uint32_t>(SimtAccess::None);
        return SimtAction::First;
    }
    if (DecodeSimtAccess(state.accessType) == SimtAccess::Write) {
        return SimtAction::Keep;
    }
    if (DecodeSimtAccess(state.accessType) == mode && SimtScheduler(state.firstTid) == SimtScheduler(tid)) {
        state.firstTid = tid;
        return SimtAction::First;
    }
    // Keep two schedulers with compatible accesses, or two distinct modes from one scheduler.
    if (DecodeSimtAccess(state.secondType) == SimtAccess::None ||
        (DecodeSimtAccess(state.secondType) == mode && SimtScheduler(state.secondTid) == SimtScheduler(tid))) {
        state.secondType = static_cast<uint32_t>(mode);
        state.secondTid = tid;
        return SimtAction::Second;
    }
    return SimtAction::Keep;
}

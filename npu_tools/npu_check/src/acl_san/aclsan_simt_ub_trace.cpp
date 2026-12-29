/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "aclsan_simt_ub_trace.h"
#include "acl_san/aclsan_api.h"
#include "dbi/ctrlbin/ctrlbin_bindings.h"
#include <limits>

namespace aclsan {
namespace {
static_assert(SIMT_LD_FIRST == static_cast<uint32_t>(InstrType::SIMT_LD_U8));
static_assert(SIMT_LD_LAST == static_cast<uint32_t>(InstrType::SIMT_LD_B32));
static_assert(SIMT_ST_FIRST == static_cast<uint32_t>(InstrType::SIMT_ST_B8));
static_assert(SIMT_ST_LAST == static_cast<uint32_t>(InstrType::SIMT_ST_B32));
static_assert(SIMT_STS_FIRST == static_cast<uint32_t>(InstrType::SIMT_STS_B8));

uint32_t WriteBytes(InstrType instruction)
{
    constexpr uint32_t byteStoreBytes = sizeof(uint8_t);
    constexpr uint32_t halfwordStoreBytes = sizeof(uint16_t);
    constexpr uint32_t wordStoreBytes = sizeof(uint32_t);
    constexpr uint32_t doublewordStoreBytes = sizeof(uint64_t);
    constexpr uint32_t quadwordStoreBytes = 2U * sizeof(uint64_t);
    constexpr uint32_t unsupportedWriteBytes = 0U;
    switch (instruction) {
        case InstrType::SIMT_STS_B8:
        case InstrType::SIMT_ST_B8:
            return byteStoreBytes;
        case InstrType::SIMT_STS_B16:
        case InstrType::SIMT_ST_B16:
        case InstrType::RED_S_BF16:
        case InstrType::RED_S_FP16:
            return halfwordStoreBytes;
        case InstrType::SIMT_STS_B64:
            return doublewordStoreBytes;
        case InstrType::SIMT_STS_B128:
            return quadwordStoreBytes;
        case InstrType::SIMT_STS_B32:
        case InstrType::SIMT_ST_B32:
        case InstrType::RED_S_U32:
        case InstrType::RED_S_S32:
        case InstrType::RED_S_FP32:
        case InstrType::ATOM_MAX_S_S32:
        case InstrType::ATOM_MIN_S_S32:
        case InstrType::ATOM_ADD_S_S32:
        case InstrType::ATOM_ADD_S_U32:
        case InstrType::ATOM_EXCH_S_U32:
        case InstrType::ATOM_MIN_S_U32:
        case InstrType::ATOM_CAS_S_U32:
        case InstrType::ATOM_MAX_S_U32:
            return wordStoreBytes;
        default:
            return unsupportedWriteBytes;
    }
}
uint32_t WriteMode(InstrType instruction)
{
    switch (instruction) {
        case InstrType::SIMT_ST_B8:
        case InstrType::SIMT_ST_B16:
        case InstrType::SIMT_ST_B32:
        case InstrType::SIMT_STS_B8:
        case InstrType::SIMT_STS_B16:
        case InstrType::SIMT_STS_B32:
        case InstrType::SIMT_STS_B64:
        case InstrType::SIMT_STS_B128:
            return ACLSAN_DEVICE_MEMORY_ACCESS_WRITE;
        case InstrType::ATOM_ADD_S_S32:
        case InstrType::ATOM_ADD_S_U32:
            return ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD;
        case InstrType::ATOM_MIN_S_S32:
        case InstrType::ATOM_MIN_S_U32:
            return ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MIN;
        case InstrType::ATOM_MAX_S_S32:
        case InstrType::ATOM_MAX_S_U32:
            return ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MAX;
        default:
            return ACLSAN_DEVICE_MEMORY_ACCESS_WRITE;
    }
}
void SetSimtUbExecutionContext(const ParsedSimtTraceRecord& parsed, uint32_t bytes, AclsanSimtUbMemoryAccessData& data)
{
    constexpr uint32_t invocationIdBits = std::numeric_limits<uint32_t>::digits;
    const auto& raw = parsed.record;
    data.header.version = ACLSAN_API_VERSION;
    data.header.size = sizeof(data);
    data.header.launchId = parsed.launchId;
    data.header.pc = raw.pc;
    data.header.instrExecId = parsed.instrExecId;
    data.header.deviceId = parsed.deviceId;
    data.header.sourceKind = ACLSAN_DEVICE_SOURCE_VECTOR;
    data.header.executor.phyCoreId = parsed.phyCoreId;
    data.header.executor.blockId = raw.blockId;
    data.header.executor.blockType = ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR;
    data.header.pipeline = ACLSAN_DEVICE_PIPE_VECTOR;
    data.header.flags =
        static_cast<uint32_t>(ACLSAN_DEVICE_EVENT_FLAG_EXACT) | static_cast<uint32_t>(ACLSAN_DEVICE_EVENT_FLAG_SIMT_UB);
    data.simt.invocationId = (static_cast<uint64_t>(parsed.phyCoreId) << invocationIdBits) | raw.invocationId;
    data.simt.scalarPc = raw.scalarPc;
    data.simt.threadX = raw.threadX;
    data.simt.threadY = raw.threadY;
    data.simt.threadZ = raw.threadZ;
    data.simt.blockDimX = raw.blockDimX;
    data.simt.blockDimY = raw.blockDimY;
    data.simt.blockDimZ = raw.blockDimZ;
    data.simt.base = raw.base;
    data.simt.offset = raw.offset;
    data.simt.elementBytes = bytes;
    data.simt.validFlags =
        static_cast<uint32_t>(ACLSAN_SIMT_CONTEXT_INVOCATION) | static_cast<uint32_t>(ACLSAN_SIMT_CONTEXT_THREAD) |
        static_cast<uint32_t>(ACLSAN_SIMT_CONTEXT_BLOCK_DIM) | static_cast<uint32_t>(ACLSAN_SIMT_CONTEXT_ADDRESS);
}

// Evaluate the addressing expression before narrowing, so overflowing a 64-bit
// base cannot wrap an invalid UB address back into a valid region.
uint64_t SimtUbAccessAddress(const AclsanSimtRawTraceRecord& raw, uint32_t bytes)
{
    const __int128 address = static_cast<__int128>(raw.base) + static_cast<__int128>(raw.offset) * bytes;
    return address < 0 || address > std::numeric_limits<uint64_t>::max() ? std::numeric_limits<uint64_t>::max() :
                                                                           static_cast<uint64_t>(address);
}
} // namespace

AclsanDeviceSimtUbRaceAccessData TranslateSimtUbRaceAccessCall(const ParsedTraceRecord& parsed) noexcept
{
    AclsanDeviceSimtUbRaceAccessData event{};
    auto& header = event.access.header;
    header.version = ACLSAN_API_VERSION;
    header.size = sizeof(event);
    header.launchId = parsed.launchId;
    header.deviceId = parsed.deviceId;
    header.executor = {parsed.phyCoreId, parsed.blockId, parsed.blockType};
    header.pc = parsed.record.pc;
    header.instrExecId = parsed.instrExecId;
    header.sourceKind = ACLSAN_DEVICE_SOURCE_SCALAR;
    header.pipeline = ACLSAN_DEVICE_PIPE_SCALAR;
    header.flags = ACLSAN_DEVICE_EVENT_FLAG_EXACT;
    event.access.simt.invocationId = parsed.record.args[0];
    event.access.simt.validFlags = ACLSAN_SIMT_CONTEXT_INVOCATION;
    return event;
}

AclsanDeviceSimtUbRaceAccessData TranslateSimtUbRaceAccess(const ParsedSimtTraceRecord& parsed) noexcept
{
    static_assert(SIMT_LD_FIRST == static_cast<uint32_t>(InstrType::SIMT_LD_U8));
    static_assert(SIMT_LD_LAST == static_cast<uint32_t>(InstrType::SIMT_LD_B32));
    static_assert(SIMT_ST_FIRST == static_cast<uint32_t>(InstrType::SIMT_ST_B8));
    static_assert(SIMT_ST_LAST == static_cast<uint32_t>(InstrType::SIMT_ST_B32));
    static_assert(SIMT_LDS_FIRST == static_cast<uint32_t>(InstrType::SIMT_LDS_U8));
    static_assert(SIMT_STS_FIRST == static_cast<uint32_t>(InstrType::SIMT_STS_B8));
    static_assert(SIMT_STS_LAST == static_cast<uint32_t>(InstrType::SIMT_STS_B128));
    static_assert(SIMT_RED_FIRST == static_cast<uint32_t>(InstrType::RED_S_U32));
    static_assert(SIMT_RED_LAST == static_cast<uint32_t>(InstrType::RED_S_FP32));
    static_assert(SIMT_ATOM_FIRST == static_cast<uint32_t>(InstrType::ATOM_MAX_S_S32));
    static_assert(SIMT_ATOM_LAST == static_cast<uint32_t>(InstrType::ATOM_MAX_S_U32));
    const auto& raw = parsed.record;
    const auto bytes = static_cast<uint32_t>(raw.base >> 32U);
    AclsanDeviceSimtUbRaceAccessData result{};
    AclsanSimtUbMemoryAccessData ub{};
    SetSimtUbExecutionContext(parsed, bytes, ub);
    auto& access = result.access;
    access.header = ub.header;
    access.header.size = sizeof(result);
    access.header.flags = ACLSAN_DEVICE_EVENT_FLAG_EXACT;
    access.simt = ub.simt;
    // The low word tags scalar calls. Host resolves their identity after both FIFOs drain.
    if (static_cast<uint32_t>(raw.scalarPc) != 0U) {
        access.simt.invocationId = raw.invocationId;
    } else {
        // Direct launches retain the FIFO instruction identity and have no scalar call.
        access.simt.invocationId = 0;
        access.simt.validFlags &= ~static_cast<uint32_t>(ACLSAN_SIMT_CONTEXT_INVOCATION);
    }
    access.simt.scalarPc = 0;
    access.address = static_cast<uint32_t>(raw.base);
    access.simt.base = access.address;
    access.simt.offset = 0;
    access.memoryOwner = access.header.executor;
    access.memorySpace = ACLSAN_DEVICE_MEMORY_SPACE_UB;
    access.accessCount = 1U;
    access.dataBits = bytes * 8U;
    access.layoutKind = ACLSAN_MEM_LAYOUT_RANGE;
    access.layout.range.bytes = bytes;
    access.accessMode = static_cast<uint32_t>(SimtAccessMode(raw.instructionId));
    access.instructionId = raw.instructionId;
    result.phase = raw.scalarPc >> 32U;
    if (raw.reserved == static_cast<uint32_t>(AclsanSimtRecordKind::Conflict)) {
        const auto previous = static_cast<uint64_t>(raw.offset);
        result.previousPc = static_cast<uint32_t>(previous);
        result.previousTid = static_cast<uint16_t>(previous >> 32U) - 1U;
        result.previousMode = static_cast<uint32_t>(previous >> 48U);
    }
    return result;
}

bool IsSimtUbTraceRecord(const ParsedSimtTraceRecord& parsed) noexcept
{
    const auto& raw = parsed.record;
    if (!IsValidSimtRecordReserved(raw.reserved) || SimtRecordKind(raw.reserved) != AclsanSimtRecordKind::Memory) {
        return false;
    }
    const auto instruction = static_cast<InstrType>(raw.instructionId);
    if (WriteBytes(instruction) == 0) {
        return false;
    }
    return SimtRecordAddressSpace(raw.reserved) == AclsanSimtRecordAddressSpace::UB ||
           (instruction != InstrType::SIMT_ST_B8 && instruction != InstrType::SIMT_ST_B16 &&
            instruction != InstrType::SIMT_ST_B32);
}

std::optional<AclsanSimtUbMemoryAccessData> TranslateSimtUbTraceRecord(
    const ParsedSimtTraceRecord& parsed, const AclsanUbLayout& layout) noexcept
{
    const auto& raw = parsed.record;
    const auto instruction = static_cast<InstrType>(raw.instructionId);
    const uint32_t bytes = WriteBytes(instruction);
    if (bytes == 0 || !IsValidSimtRecordReserved(raw.reserved) ||
        SimtRecordKind(raw.reserved) != AclsanSimtRecordKind::Memory || raw.blockDimX == 0 || raw.blockDimY == 0 ||
        raw.blockDimZ == 0 || raw.threadX >= raw.blockDimX || raw.threadY >= raw.blockDimY ||
        raw.threadZ >= raw.blockDimZ) {
        return std::nullopt;
    }
    const uint64_t ubAddress = SimtUbAccessAddress(raw, bytes);
    AclsanSimtUbMemoryAccessData data{};
    SetSimtUbExecutionContext(parsed, bytes, data);
    data.address = ubAddress;
    data.memorySpace = ACLSAN_DEVICE_MEMORY_SPACE_UB;
    data.memoryOwner = data.header.executor;
    data.accessMode = WriteMode(instruction);
    data.accessCount = 1;
    data.dataBits = bytes * std::numeric_limits<uint8_t>::digits;
    data.layoutKind = ACLSAN_MEM_LAYOUT_RANGE;
    data.layout.range.bytes = bytes;
    data.instructionId = raw.instructionId;
    data.ubLayout = layout;
    return data;
}
} // namespace aclsan

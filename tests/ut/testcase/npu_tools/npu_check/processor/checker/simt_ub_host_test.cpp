/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "aclsan_ub_layout_builder.h"
#include "aclsan_simt_ub_trace.h"
#include "dbi/ctrlbin/ctrlbin_bindings.h"
#include "dbi/simt_instruction_widths.h"
#include <gtest/gtest.h>
#include <limits>

namespace {
using namespace aclsan;
AclsanUbLaunchMetadata Metadata(uint64_t dynamic = 0x10001)
{
    return {0x5000, 0x3000, dynamic, 3, ACLSAN_UB_METADATA_COMPILER | ACLSAN_UB_METADATA_STATIC};
}
TEST(SimtUbHostTest, LayoutCalculatesCacheAndKeepsAlignmentPadding)
{
    AclsanUbLayout layout{};
    ASSERT_TRUE(BuildSimtUbLayout(SocVersion::DAV_3510, Metadata(), layout));
    EXPECT_EQ(layout.valid, 1U);
    EXPECT_EQ(layout.regions[0].end, 0x3000U);
    EXPECT_EQ(layout.regions[1].begin, 0x3000U);
    EXPECT_EQ(layout.regions[1].end, 0x13080U);
    EXPECT_EQ(layout.regions[2].begin, 0x13080U);
    EXPECT_EQ(layout.regions[2].end, 0x15080U);
    EXPECT_EQ(layout.regions[3].begin, 0x20000U);
    EXPECT_EQ(layout.regions[3].end, 0x40000U);
    ASSERT_TRUE(BuildSimtUbLayout(SocVersion::DAV_3510, Metadata(0x1b000), layout));
    EXPECT_EQ(layout.regions[2].end, layout.regions[3].begin);
}
TEST(SimtUbHostTest, CacheShrinksToRemainingSpaceAndRejectsLessThan32KiB)
{
    AclsanUbLayout layout{};
    auto metadata = Metadata(208895U);
    metadata.kernelVfType = 4;
    ASSERT_TRUE(BuildSimtUbLayout(SocVersion::DAV_3510, metadata, layout));
    EXPECT_EQ(layout.regions[1].end, 0x36000U);
    EXPECT_EQ(layout.regions[2].end, 0x38000U);
    EXPECT_EQ(layout.regions[3].begin, 0x38000U);
    EXPECT_EQ(layout.regions[3].end, 0x40000U);
    EXPECT_FALSE(BuildSimtUbLayout(SocVersion::DAV_3510, Metadata(208897U), layout));
    EXPECT_EQ(layout.valid, 0U);
    EXPECT_FALSE(BuildSimtUbLayout(SocVersion::DAV_3510, Metadata(UINT64_MAX), layout));
}
TEST(SimtUbHostTest, MissingOrInconsistentMetadataCannotBecomeValidLayouts)
{
    AclsanUbLayout layout{};
    auto metadata = Metadata();
    metadata.flags = 0;
    EXPECT_FALSE(BuildSimtUbLayout(SocVersion::DAV_3510, metadata, layout));
    metadata = Metadata();
    metadata.kernelVfType = 2;
    EXPECT_FALSE(BuildSimtUbLayout(SocVersion::DAV_3510, metadata, layout));
    metadata = Metadata();
    metadata.compilerAllocatedBytes += 8192;
    EXPECT_FALSE(BuildSimtUbLayout(SocVersion::DAV_3510, metadata, layout));
    metadata = Metadata();
    metadata.userStaticBytes = UINT64_MAX;
    EXPECT_FALSE(BuildSimtUbLayout(SocVersion::DAV_3510, metadata, layout));
    EXPECT_FALSE(BuildSimtUbLayout(static_cast<SocVersion>(255), Metadata(), layout));
    EXPECT_EQ(layout.valid, 0U);
    metadata = {8192, 0, 0, 3, ACLSAN_UB_METADATA_COMPILER | ACLSAN_UB_METADATA_STATIC};
    ASSERT_TRUE(BuildSimtUbLayout(SocVersion::DAV_3510, metadata, layout));
    EXPECT_EQ(layout.regions[0].begin, layout.regions[0].end);
    EXPECT_EQ(layout.regions[1].begin, layout.regions[1].end);
    EXPECT_EQ(layout.regions[2].begin, 0U);
    EXPECT_EQ(layout.regions[2].end, 8192U);
}
ParsedSimtTraceRecord Record(InstrType instruction)
{
    ParsedSimtTraceRecord parsed{};
    parsed.launchId = 17;
    parsed.deviceId = 2;
    parsed.phyCoreId = 36;
    parsed.instrExecId = 42;
    auto& raw = parsed.record;
    raw.instructionId = static_cast<uint32_t>(instruction);
    raw.base = 0x13078;
    raw.pc = 0x456;
    raw.scalarPc = 0x123;
    raw.invocationId = 3;
    raw.blockDimX = 32;
    raw.blockDimY = raw.blockDimZ = 1;
    raw.threadX = 7;
    return parsed;
}
TEST(SimtUbHostTest, SimtCallCarriesScalarIdentityBeyond64Calls)
{
    ParsedTraceRecord parsed{};
    parsed.phyCoreId = 36;
    parsed.instrExecId = (36ULL << 32U) | 900U;
    parsed.record.args[0] = 129;
    const auto event = TranslateSimtUbRaceAccessCall(parsed);
    EXPECT_EQ(event.access.header.sourceKind, ACLSAN_DEVICE_SOURCE_SCALAR);
    EXPECT_EQ(event.access.header.executor.phyCoreId, 36U);
    EXPECT_EQ(event.access.header.instrExecId, parsed.instrExecId);
    EXPECT_EQ(event.access.simt.invocationId, 129U);
}

TEST(SimtUbHostTest, RaceRecordPreservesCallPhaseAndOverlappingBytes)
{
    auto parsed = Record(InstrType::SIMT_LDS_B32);
    auto& raw = parsed.record;
    raw.reserved = static_cast<uint32_t>(AclsanSimtRecordKind::Conflict);
    raw.base = (2ULL << 32U) | 0x102U;
    raw.scalarPc = (4ULL << 32U) | 1U;
    raw.offset = (static_cast<uint64_t>(SimtAccess::Write) << 48U) | (33ULL << 32U) | 0x210U;
    auto event = TranslateSimtUbRaceAccess(parsed);
    EXPECT_EQ(event.access.header.instrExecId, parsed.instrExecId);
    EXPECT_EQ(event.access.simt.invocationId, 3U);
    EXPECT_EQ(event.access.simt.threadX, 7U);
    EXPECT_EQ(event.access.address, 0x102U);
    EXPECT_EQ(event.access.layout.range.bytes, 2U);
    EXPECT_EQ(event.phase, 4U);
    EXPECT_EQ(event.previousPc, 0x210U);
    EXPECT_EQ(event.previousTid, 32U);
    EXPECT_EQ(event.previousMode, ACLSAN_DEVICE_MEMORY_ACCESS_WRITE);
}

TEST(SimtUbHostTest, AtomicAndReductionRecordsPreserveOpcodeModeAndWidth)
{
    struct Operation {
        InstrType instruction;
        uint32_t bytes;
        uint32_t mode;
    };
    const Operation operations[] = {
        {InstrType::RED_S_U32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::RED_S_S32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::RED_S_FP32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::RED_S_FP16, 2, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::RED_S_BF16, 2, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::ATOM_ADD_S_U32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::ATOM_ADD_S_S32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD},
        {InstrType::ATOM_MIN_S_U32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MIN},
        {InstrType::ATOM_MIN_S_S32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MIN},
        {InstrType::ATOM_MAX_S_U32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MAX},
        {InstrType::ATOM_MAX_S_S32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MAX},
        {InstrType::ATOM_EXCH_S_U32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_EXCH},
        {InstrType::ATOM_CAS_S_U32, 4, ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_CAS},
    };
    for (const auto& op : operations) {
        auto parsed = Record(op.instruction);
        auto& raw = parsed.record;
        EXPECT_TRUE(IsSimtRaceMemoryInstruction(raw.instructionId));
        EXPECT_EQ(SimtInstructionElementBytes(raw.instructionId), op.bytes);
        raw.reserved = static_cast<uint32_t>(AclsanSimtRecordKind::Conflict);
        raw.base = (static_cast<uint64_t>(op.bytes) << 32U) | 0x100U;
        raw.offset = (static_cast<uint64_t>(op.mode) << 48U) | (33ULL << 32U) | 0x210U;
        const auto event = TranslateSimtUbRaceAccess(parsed);
        EXPECT_EQ(event.access.instructionId, raw.instructionId);
        EXPECT_EQ(event.access.accessMode, op.mode);
        EXPECT_EQ(event.previousMode, op.mode);
        EXPECT_EQ(event.previousTid, 32U);
    }
    EXPECT_FALSE(IsSimtRaceMemoryInstruction(static_cast<uint32_t>(InstrType::RED_G_U32)));
    EXPECT_FALSE(IsSimtRaceMemoryInstruction(static_cast<uint32_t>(InstrType::ATOM_ADD_G_U32)));
}

TEST(SimtUbHostTest, CompatibleAtomicsKeepTwoSchedulersAndResetAtBarrier)
{
    SimtTidState state{};
    EXPECT_EQ(TrackSimtAccess(state, 0, SimtAccess::Add), SimtAction::First);
    EXPECT_EQ(TrackSimtAccess(state, 32, SimtAccess::Add), SimtAction::Second);
    EXPECT_EQ(TrackSimtAccess(state, 64, SimtAccess::Add), SimtAction::Keep);
    EXPECT_EQ(TrackSimtAccess(state, 0, SimtAccess::Read), SimtAction::ConflictSecond);
    EXPECT_EQ(TrackSimtAccess(state, 32, SimtAccess::Min), SimtAction::ConflictFirst);
    state.secondType = static_cast<uint32_t>(SIMT_REPORTED);
    EXPECT_EQ(TrackSimtAccess(state, 32, SimtAccess::Write), SimtAction::Keep);
    state.multiWarp = 1;
    EXPECT_EQ(TrackSimtAccess(state, 32, SimtAccess::Read), SimtAction::First);
    EXPECT_EQ(TrackSimtAccess(state, 160, SimtAccess::Add), SimtAction::Second);
    EXPECT_EQ(TrackSimtAccess(state, 0, SimtAccess::Add), SimtAction::ConflictFirst);
    EXPECT_EQ(TrackSimtAccess(state, 0, SimtAccess::Read), SimtAction::ConflictSecond);
}

TEST(SimtUbHostTest, BarrierMarkerClearsPreviousPhaseAccesses)
{
    SimtTidState state{};
    EXPECT_EQ(TrackSimtAccess(state, 0, SimtAccess::Write), SimtAction::First);
    state.multiWarp = 1U;
    EXPECT_EQ(TrackSimtAccess(state, 32, SimtAccess::Read), SimtAction::First);
    EXPECT_EQ(state.multiWarp, 0U);
    EXPECT_EQ(state.accessType, static_cast<uint32_t>(SimtAccess::Read));
    EXPECT_EQ(state.firstTid, 32U);
}

TEST(SimtUbHostTest, DirectLaunchKeepsFifoIdentityWithoutScalarCall)
{
    auto parsed = Record(InstrType::SIMT_STS_B32);
    parsed.phyCoreId = 0;
    parsed.record.blockId = 73;
    parsed.record.scalarPc = 2ULL << 32U;
    parsed.record.reserved = static_cast<uint32_t>(AclsanSimtRecordKind::Conflict);
    parsed.record.base = 4ULL << 32U;
    parsed.record.offset = (static_cast<uint64_t>(SimtAccess::Write) << 48U) | (1ULL << 32U) | 0x210U;
    const auto event = TranslateSimtUbRaceAccess(parsed);
    EXPECT_EQ(event.access.header.instrExecId, parsed.instrExecId);
    EXPECT_EQ(event.access.header.executor.blockId, 73U);
    EXPECT_EQ(event.access.simt.invocationId, 0U);
    EXPECT_EQ(event.access.simt.validFlags & ACLSAN_SIMT_CONTEXT_INVOCATION, 0U);
    EXPECT_EQ(event.phase, 2U);
}

TEST(SimtUbHostTest, StoresAtomicsAndReductionsPreserveThreadAndLaunchContext)
{
    AclsanUbLayout layout{};
    ASSERT_TRUE(BuildSimtUbLayout(SocVersion::DAV_3510, Metadata(), layout));
    for (const auto instruction :
         {InstrType::SIMT_STS_B8, InstrType::SIMT_STS_B16, InstrType::SIMT_STS_B32, InstrType::SIMT_STS_B64,
          InstrType::SIMT_STS_B128, InstrType::ATOM_ADD_S_U32, InstrType::ATOM_CAS_S_U32, InstrType::RED_S_BF16,
          InstrType::RED_S_FP32}) {
        auto parsed = Record(instruction);
        EXPECT_TRUE(IsSimtUbTraceRecord(parsed));
        const auto data = TranslateSimtUbTraceRecord(parsed, layout);
        ASSERT_TRUE(data.has_value());
        EXPECT_EQ(data->header.launchId, 17U);
        EXPECT_EQ(data->header.pc, 0x456U);
        EXPECT_EQ(data->header.instrExecId, 42U);
        EXPECT_EQ(data->simt.threadX, 7U);
        EXPECT_EQ(data->memorySpace, ACLSAN_DEVICE_MEMORY_SPACE_UB);
        EXPECT_NE(data->header.flags & ACLSAN_DEVICE_EVENT_FLAG_SIMT_UB, 0U);
        EXPECT_EQ(data->ubLayout.regions[1].end, 0x13080U);
    }
    auto parsed = Record(InstrType::SIMT_ST_B32);
    EXPECT_FALSE(IsSimtUbTraceRecord(parsed));                           // Opcode alone cannot establish UB.
    EXPECT_TRUE(TranslateSimtUbTraceRecord(parsed, layout).has_value()); // Collector established UB.
    EXPECT_FALSE(TranslateSimtUbTraceRecord(Record(InstrType::SIMT_LDG_B32), layout));
}
TEST(SimtUbHostTest, GenericStKeepsOpcodeWhenAddressSpaceIsTaggedAsUb)
{
    AclsanUbLayout layout{};
    ASSERT_TRUE(BuildSimtUbLayout(SocVersion::DAV_3510, Metadata(), layout));
    for (const auto instruction : {InstrType::SIMT_ST_B8, InstrType::SIMT_ST_B16, InstrType::SIMT_ST_B32}) {
        auto parsed = Record(instruction);
        parsed.record.offset = 0;
        EXPECT_FALSE(IsSimtUbTraceRecord(parsed)); // Without a space tag, generic ST stays on the GM path.
        parsed.record.reserved = MakeSimtRecordReserved(AclsanSimtRecordKind::Memory, AclsanSimtRecordAddressSpace::UB);
        EXPECT_TRUE(IsSimtUbTraceRecord(parsed));
        const auto data = TranslateSimtUbTraceRecord(parsed, layout);
        ASSERT_TRUE(data);
        EXPECT_EQ(data->instructionId, static_cast<uint32_t>(instruction));
        EXPECT_EQ(data->memorySpace, ACLSAN_DEVICE_MEMORY_SPACE_UB);
        EXPECT_EQ(data->address, 0x13078U);
        const uint32_t expectedBytes = instruction == InstrType::SIMT_ST_B8  ? 1U :
                                       instruction == InstrType::SIMT_ST_B16 ? 2U :
                                                                               4U;
        EXPECT_EQ(data->layout.range.bytes, expectedBytes);
    }
    auto invalid = Record(InstrType::SIMT_ST_B32);
    invalid.record.reserved =
        MakeSimtRecordReserved(AclsanSimtRecordKind::Memory, AclsanSimtRecordAddressSpace::UB) | 0x10U;
    EXPECT_FALSE(IsSimtUbTraceRecord(invalid));
    EXPECT_FALSE(TranslateSimtUbTraceRecord(invalid, layout));
}
TEST(SimtUbHostTest, UbMemoryOwnerMatchesTheExecutingVectorCoreAndBlock)
{
    for (const auto instruction : {InstrType::SIMT_STS_B32, InstrType::ATOM_CAS_S_U32, InstrType::RED_S_FP32}) {
        for (uint32_t index = 0; index < 2; ++index) {
            auto parsed = Record(instruction);
            parsed.phyCoreId = ASCSAN_AIC_CORES_PER_DIE + index;
            parsed.record.blockId = 3 + index;
            const auto data = TranslateSimtUbTraceRecord(parsed, {});
            ASSERT_TRUE(data.has_value());
            EXPECT_EQ(data->header.executor.phyCoreId, parsed.phyCoreId);
            EXPECT_EQ(data->header.executor.blockId, parsed.record.blockId);
            EXPECT_EQ(data->header.executor.blockType, ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR);
            EXPECT_EQ(data->memoryOwner.phyCoreId, parsed.phyCoreId);
            EXPECT_EQ(data->memoryOwner.blockId, parsed.record.blockId);
            EXPECT_EQ(data->memoryOwner.blockType, ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR);
        }
    }
}
TEST(SimtUbHostTest, AddressExpressionOverflowCannotWrapIntoAllocatedUb)
{
    auto parsed = Record(InstrType::SIMT_STS_B32);
    parsed.record.base = UINT64_MAX - 3;
    parsed.record.offset = 1;
    auto data = TranslateSimtUbTraceRecord(parsed, {});
    ASSERT_TRUE(data);
    EXPECT_EQ(data->address, UINT64_MAX);
    parsed.record.base = 0;
    parsed.record.offset = -1;
    data = TranslateSimtUbTraceRecord(parsed, {});
    ASSERT_TRUE(data);
    EXPECT_EQ(data->address, UINT64_MAX);
    parsed.record.base = 8;
    parsed.record.offset = -1;
    data = TranslateSimtUbTraceRecord(parsed, {});
    ASSERT_TRUE(data);
    EXPECT_EQ(data->address, 4U);
    parsed.record.reserved = 1;
    EXPECT_FALSE(TranslateSimtUbTraceRecord(parsed, {}));
    parsed.record.reserved =
        MakeSimtRecordReserved(AclsanSimtRecordKind::Memory, AclsanSimtRecordAddressSpace::UB) | 0x10U;
    EXPECT_FALSE(TranslateSimtUbTraceRecord(parsed, {}));
    parsed.record.reserved = 0;
    parsed.record.threadX = 32;
    EXPECT_FALSE(TranslateSimtUbTraceRecord(parsed, {}));
}
} // namespace

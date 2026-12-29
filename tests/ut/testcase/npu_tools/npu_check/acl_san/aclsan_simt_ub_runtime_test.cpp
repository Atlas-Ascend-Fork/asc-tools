/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "aclsan_trace_runtime.h"
#include "aclsan_simt_trace.h"
#include "aclsan_trace_buffer.h"
#include "aclsan_ub_layout_builder.h"
#include "aclsan_simt_ub_access.h"
#include "dbi/ctrlbin/ctrlbin_bindings.h"
#include "dbi/kernel_argument_elf_fixture.h"
#include "acl_san/aclsan_api.h"
#include "acl_san/aclsan_cbdata_device.h"
#include "injection/injection_hook.h"
#include "injection/runtime_stub_api.h"
#include "securec.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <set>
#include <tuple>
#include <vector>

namespace {
std::vector<uint64_t> dropped;
std::vector<AclsanSimtUbMemoryAccessData> writes;
std::vector<AclsanSimtUbMemoryAccessData> failures;
size_t ordinaryWrites = 0;
std::vector<AclsanDeviceMemoryAccessData> gmAccesses;
std::vector<AclsanDeviceSimtSyncData> barriers;
std::atomic<bool> failCopy{false};
std::atomic<size_t> failedCopies{0};
void Callback(void*, AclsanCallbackDomain, AclsanCallbackId cbid, const void* raw)
{
    const auto& h = *static_cast<const AclsanDeviceEventHeader*>(raw);
    if (cbid == ACLSAN_CBID_DEVICE_SIMT_SYNC) {
        barriers.push_back(*static_cast<const AclsanDeviceSimtSyncData*>(raw));
        return;
    }
    if (cbid == ACLSAN_CBID_DEVICE_MEMORY_ACCESS)
        ++ordinaryWrites;
    if (cbid == ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS && h.size == sizeof(AclsanDeviceMemoryAccessData)) {
        gmAccesses.push_back(*static_cast<const AclsanDeviceMemoryAccessData*>(raw));
    }
    if (IsSimtUbMemcheckCallback(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, cbid, raw)) {
        auto& events = (h.flags & ACLSAN_DEVICE_EVENT_FLAG_ESTIMATED) != 0 ? failures : writes;
        events.push_back(*static_cast<const AclsanSimtUbMemoryAccessData*>(raw));
        if ((h.flags & ACLSAN_DEVICE_EVENT_FLAG_DROPPED_PRIOR) != 0)
            dropped.push_back(h.launchId);
    }
}
aclError Copy(void* dst, size_t maximum, const void* src, size_t size, aclrtMemcpyKind)
{
    if (failCopy || size > maximum || (size != 0U && (dst == nullptr || src == nullptr))) {
        ++failedCopies;
        return ACL_ERROR_FAILURE;
    }
    // The runtime stub copies trace buffers larger than the per-call Secure C limit.
    constexpr size_t secureCopyLimit = SECUREC_MEM_MAX_LEN;
    auto* destination = static_cast<uint8_t*>(dst);
    const auto* source = static_cast<const uint8_t*>(src);
    for (size_t offset = 0; offset < size;) {
        const size_t capacity = std::min(maximum - offset, secureCopyLimit);
        const size_t count = std::min(size - offset, capacity);
        if (memcpy_s(destination + offset, capacity, source + offset, count) != EOK) {
            ++failedCopies;
            return ACL_ERROR_FAILURE;
        }
        offset += count;
    }
    return ACL_SUCCESS;
}
aclError Free(void* pointer)
{
    std::free(pointer);
    return ACL_SUCCESS;
}
// PrepareTraceLaunch may keep only the upload prefix on the host. Check the allocation we actually write.
thread_local void* lastAllocation = nullptr;
thread_local size_t lastAllocationBytes = 0;
aclError Allocate(void** pointer, size_t bytes, aclrtMemMallocPolicy)
{
    if (posix_memalign(pointer, alignof(aclsan::AclsanTraceBufferHeader), bytes) != 0) {
        return ACL_ERROR_BAD_ALLOC;
    }
    lastAllocation = *pointer;
    lastAllocationBytes = bytes;
    return ACL_SUCCESS;
}

class PreparedTestLaunch {
public:
    PreparedTestLaunch(aclsan::PreparedTraceLaunch& prepared, aclrtFuncHandle function)
        : prepared_(prepared), function_(function)
    {}

    PreparedTestLaunch(const PreparedTestLaunch&) = delete;
    PreparedTestLaunch& operator=(const PreparedTestLaunch&) = delete;

    ~PreparedTestLaunch()
    {
        if (!completed_) {
            aclsan::CompleteTraceLaunch(std::move(prepared_), function_, nullptr, ACL_ERROR_FAILURE);
        }
    }

    void Complete()
    {
        aclsan::CompleteTraceLaunch(std::move(prepared_), function_, nullptr, ACL_SUCCESS);
        completed_ = true;
    }

private:
    aclsan::PreparedTraceLaunch& prepared_;
    aclrtFuncHandle function_;
    bool completed_ = false;
};

class SimtUbRuntimeTest : public testing::Test {
protected:
    AclsanSubscriberHandle subscriber = nullptr;
    void* lastBuffer = nullptr;
    uint64_t firstLaunchId = 0;
    uint64_t LaunchId(uint64_t ordinal) const { return firstLaunchId + ordinal - 1U; }
    void SetUp() override
    {
        aclsan::ResetTraceRuntimeState();
        dropped.clear();
        writes.clear();
        failures.clear();
        ordinaryWrites = 0;
        gmAccesses.clear();
        barriers.clear();
        failCopy = false;
        failedCopies = 0;
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMemcpy", &Copy), ACL_SUCCESS);
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtFree", &Free), ACL_SUCCESS);
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMalloc", &Allocate), ACL_SUCCESS);
        ASSERT_EQ(acltoolHookInit(), ACL_SUCCESS);
        ASSERT_EQ(aclrtSetDevice(0), ACL_SUCCESS);
        ASSERT_EQ(aclsanSubscribe(&subscriber, &Callback, nullptr), ACLSAN_STATUS_SUCCESS);
        ASSERT_EQ(
            aclsanEnableCallback(
                1, subscriber, ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS),
            ACLSAN_STATUS_SUCCESS);
        ASSERT_EQ(
            aclsanEnableCallback(1, subscriber, ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_MEMORY_ACCESS),
            ACLSAN_STATUS_SUCCESS);
    }
    void TearDown() override
    {
        EXPECT_EQ(aclsanUnsubscribe(subscriber), ACLSAN_STATUS_SUCCESS);
        aclsan::ResetTraceRuntimeState();
    }
    void Launch(
        uint64_t id, uint64_t dynamic = 0x10001, uint32_t vfType = 3, bool metadataValid = true, bool ubRecord = false,
        uint32_t blockCount = 1, bool failAfterUpload = false)
    {
        aclsan::PreparedTraceLaunch prepared{};
        const auto binary = reinterpret_cast<aclrtBinHandle>(0x100);
        const auto function = reinterpret_cast<aclrtFuncHandle>(0x200);
        aclsan::RecordTraceBinaryLoadFromData(binary, true, sizeof(void*), nullptr, 0);
        aclsan::RecordTraceBinaryFunctionLookup(binary, function, "SimtUbTest");
        ASSERT_EQ(
            aclsan::PrepareTraceLaunch(
                function, blockCount, nullptr, 0, nullptr, 0, aclsan::TraceArgumentMode::HOST_ARGS, prepared),
            ACL_SUCCESS);
        PreparedTestLaunch launch(prepared, function);
        ASSERT_TRUE(prepared.instrumented);
        if (firstLaunchId == 0)
            firstLaunchId = prepared.launchId;
        ASSERT_EQ(prepared.launchId, LaunchId(id));
        prepared.ubMetadata = {
            0x5000, 0x3000, dynamic, vfType, ACLSAN_UB_METADATA_COMPILER | ACLSAN_UB_METADATA_STATIC};
        if (!metadataValid)
            prepared.ubMetadata.flags = 0;
        (void)aclsan::BuildSimtUbLayout(aclsan::SocVersion::DAV_3510, prepared.ubMetadata, prepared.ubLayout);
        ASSERT_NE(prepared.deviceBuffer, nullptr);
        auto* bytes = static_cast<uint8_t*>(prepared.deviceBuffer);
        // One ordinary scalar record, no UB records: missing layout still matters.
        auto* control = reinterpret_cast<aclsan::AclsanTraceControl*>(bytes + aclsan::TraceWriteControlOffset(0));
        control->write.writeSequence = 1;
        auto* record = reinterpret_cast<aclsan::AclsanRawTraceRecord*>(bytes + aclsan::TraceRecordOffset(0, 0));
        record->category = aclsan::DeviceInstructionCategory::Synchronization;
        record->instrId = 440;
        record->blockId = 0;
        if (ubRecord) {
            constexpr size_t coreOffset = aclsan::ASCSAN_SIMT_SEGMENT_OFFSET + sizeof(aclsan::AclsanSimtTraceHeader) +
                                          aclsan::ASCSAN_AIC_CORES_PER_DIE * aclsan::ASCSAN_SIMT_CORE_BYTES;
            ASSERT_EQ(prepared.deviceBuffer, lastAllocation);
            ASSERT_GE(lastAllocationBytes, coreOffset + aclsan::ASCSAN_SIMT_CORE_BYTES);
            auto* core = reinterpret_cast<aclsan::AclsanSimtCoreHeader*>(bytes + coreOffset);
            core->invocationId = 1;
            auto* lane = reinterpret_cast<aclsan::AclsanSimtThreadHeader*>(core + 1);
            lane->recordCount = 1;
            lane->lastInvocation = lane->completedInvocation = 1;
            lane->completedInvocations = 1;
            auto* raw = reinterpret_cast<aclsan::AclsanSimtRawTraceRecord*>(lane + 1);
            raw->pc = 0x1234;
            raw->base = 0x13078;
            raw->invocationId = 1;
            raw->instructionId = static_cast<uint32_t>(InstrType::SIMT_STS_B128);
            raw->blockDimX = raw->blockDimY = raw->blockDimZ = 1;
        }
        lastBuffer = prepared.deviceBuffer;
        failCopy = failAfterUpload;
        launch.Complete();
    }
};
// Exercise the real FIFO dispatch, including BEGIN-derived parameter context.
class GridCounterRuntimeTest : public SimtUbRuntimeTest, public testing::WithParamInterface<uint64_t> {};
TEST_P(GridCounterRuntimeTest, OnlyFullyContainedCurrentCounterAccessesAreInternal)
{
    aclsan::PreparedTraceLaunch prepared{};
    const auto binary = reinterpret_cast<aclrtBinHandle>(0x100);
    const auto function = reinterpret_cast<aclrtFuncHandle>(0x200);
    aclsan::RecordTraceBinaryLoadFromData(binary, true, sizeof(void*), nullptr, 0);
    aclsan::RecordTraceBinaryFunctionLookup(binary, function, "GridCounterTest");
    ASSERT_EQ(
        aclsan::PrepareTraceLaunch(
            function, 1, nullptr, 0, nullptr, 0, aclsan::TraceArgumentMode::HOST_ARGS, prepared, nullptr, true),
        ACL_SUCCESS);
    PreparedTestLaunch launch(prepared, function);
    prepared.ubMetadata = {0x5000, 0x3000, 0, 3, ACLSAN_UB_METADATA_COMPILER | ACLSAN_UB_METADATA_STATIC};
    ASSERT_TRUE(aclsan::BuildSimtUbLayout(aclsan::SocVersion::DAV_3510, prepared.ubMetadata, prepared.ubLayout));
    constexpr size_t coreOffset = aclsan::ASCSAN_SIMT_SEGMENT_OFFSET + sizeof(aclsan::AclsanSimtTraceHeader) +
                                  aclsan::ASCSAN_AIC_CORES_PER_DIE * aclsan::ASCSAN_SIMT_CORE_BYTES;
    ASSERT_NE(prepared.deviceBuffer, nullptr);
    ASSERT_EQ(prepared.deviceBuffer, lastAllocation);
    ASSERT_GE(lastAllocationBytes, coreOffset + aclsan::ASCSAN_SIMT_CORE_BYTES);
    auto* core = static_cast<uint8_t*>(prepared.deviceBuffer) + coreOffset;
    constexpr uint64_t parameter = 0x120000200020ULL;
    constexpr uint64_t counter = parameter - 32U;
    const uint64_t addresses[] = {GetParam(),  counter,     counter + 4, counter, counter - 4,
                                  counter + 8, counter + 4, counter,     0};
    for (uint32_t i = 0; i < 9; ++i) {
        auto* record = reinterpret_cast<aclsan::AclsanSimtRawTraceRecord*>(core + aclsan::SimtFifoRecordOffset(0, i));
        *record = {};
        record->pc = 0x100 + 8 * i;
        record->base = addresses[i];
        record->invocationId = 1;
        record->blockDimX = record->blockDimY = record->blockDimZ = 1;
        record->instructionId = static_cast<uint32_t>(InstrType::SIMT_LD_B32);
        record->reserved = static_cast<uint32_t>(aclsan::AclsanSimtRecordKind::Memory);
        if (i == 0 || i == 8) {
            record->instructionId =
                i == 0 ? aclsan::ASCSAN_SIMT_START_INSTRUCTION_ID : aclsan::ASCSAN_SIMT_END_INSTRUCTION_ID;
            record->reserved =
                static_cast<uint32_t>(i == 0 ? aclsan::AclsanSimtRecordKind::Begin : aclsan::AclsanSimtRecordKind::End);
        } else if (i == 3) {
            record->instructionId = static_cast<uint32_t>(InstrType::ATOM_ADD_G_U64);
        } else if (i == 6 || i == 7) {
            record->instructionId = static_cast<uint32_t>(i == 6 ? InstrType::SIMT_LDG_B64 : InstrType::SIMT_LDG_B128);
        }
    }
    auto* control = reinterpret_cast<aclsan::AclsanSimtFifoWriteControl*>(core + aclsan::SimtFifoWriteOffset);
    control->writeSequence = 9;
    launch.Complete();
    EXPECT_TRUE(aclsan::CollectTraceStream(nullptr).Complete());
    const size_t firstUser = GetParam() == parameter ? 0U : 3U;
    ASSERT_EQ(gmAccesses.size(), firstUser + 4U);
    EXPECT_EQ(gmAccesses[firstUser].address, counter - 4);
    EXPECT_EQ(gmAccesses[firstUser + 1].address, counter + 8);
    EXPECT_EQ(gmAccesses[firstUser + 2].address, counter + 4);
    EXPECT_EQ(gmAccesses[firstUser + 3].layout.range.bytes, 16U);
}
INSTANTIATE_TEST_SUITE_P(
    ParameterBases, GridCounterRuntimeTest,
    testing::Values(0x120000200020ULL, 0ULL, 16ULL, 0x120000200021ULL, 0x120000204020ULL));

constexpr uint32_t fifoCapacity = aclsan::ASCSAN_SIMT_FIFO_CAPACITY;
constexpr uint32_t firstAck = fifoCapacity - 1U;
constexpr uint32_t fifoLanes = 3U;
constexpr size_t fifoRecordBytes = sizeof(aclsan::AclsanSimtRawTraceRecord);
constexpr uint32_t fifoBatchLanes = 256U; // Runtime staging batch width.
constexpr size_t fifoStagingBytes = fifoBatchLanes * fifoCapacity * fifoRecordBytes;
constexpr size_t fifoAckBytes = aclsan::ASCSAN_SIMT_THREADS_PER_CORE * sizeof(uint32_t);
constexpr std::array<uint32_t, fifoLanes> fifoFinalSequences{
    firstAck + fifoCapacity, firstAck + fifoCapacity, firstAck + 3U};

bool ReadSimtHeader(
    const std::vector<uint8_t>& buffer, aclsan::AclsanTraceBufferHeader& header, aclsan::AclsanSimtTraceHeader& simt)
{
    if (buffer.size() < sizeof(header) || memcpy_s(&header, sizeof(header), buffer.data(), sizeof(header)) != EOK) {
        return false;
    }
    if (header.simtSegmentOffset < sizeof(header) || header.simtSegmentOffset > buffer.size() ||
        sizeof(simt) > buffer.size() - header.simtSegmentOffset) {
        return false;
    }
    return memcpy_s(&simt, sizeof(simt), buffer.data() + header.simtSegmentOffset, sizeof(simt)) == EOK;
}

uint64_t FifoAccessAddress(uint32_t lane, uint32_t sequence)
{
    return 0x20000U + (lane * 2U * fifoCapacity + sequence) * sizeof(uint32_t);
}

bool PublishFifoRecords(uint8_t* core, size_t coreBytes, uint32_t first, bool final, uint32_t lossFlags = 0U)
{
    for (uint32_t lane = 0; lane < fifoLanes; ++lane) {
        const uint32_t end = final ? fifoFinalSequences[lane] : firstAck;
        for (uint32_t sequence = first; sequence < end; ++sequence) {
            aclsan::AclsanSimtRawTraceRecord record{};
            record.pc = 0x100U + sequence * 8U;
            record.base = FifoAccessAddress(lane, sequence);
            record.invocationId = 1;
            record.blockDimX = fifoLanes;
            record.blockDimY = record.blockDimZ = 1;
            record.threadX = lane;
            record.instructionId = static_cast<uint32_t>(InstrType::SIMT_LD_B32);
            if (sequence == 0U) {
                record.instructionId = aclsan::ASCSAN_SIMT_START_INSTRUCTION_ID;
                record.reserved = static_cast<uint32_t>(aclsan::AclsanSimtRecordKind::Begin);
            } else if (final && sequence + 1U == end) {
                record.instructionId = aclsan::ASCSAN_SIMT_END_INSTRUCTION_ID;
                record.reserved = static_cast<uint32_t>(aclsan::AclsanSimtRecordKind::End);
            }
            const size_t offset = aclsan::SimtFifoRecordOffset(lane, sequence);
            if (offset > coreBytes || sizeof(record) > coreBytes - offset) {
                return false;
            }
            if (memcpy_s(core + offset, coreBytes - offset, &record, sizeof(record)) != EOK) {
                return false;
            }
        }
        const aclsan::AclsanSimtFifoWriteControl control{end, lane == 0U ? lossFlags : 0U};
        const size_t offset = aclsan::SimtFifoWriteOffset + lane * sizeof(control);
        if (offset > coreBytes || sizeof(control) > coreBytes - offset) {
            return false;
        }
        if (memcpy_s(core + offset, coreBytes - offset, &control, sizeof(control)) != EOK) {
            return false;
        }
    }
    return true;
}

enum class FifoTransfer { Payload, RejectedPayload, Sync, Ack, OtherCopyBeforePayloadSync };
using FifoCopyEvent = std::tuple<FifoTransfer, size_t, size_t, size_t>;
struct FifoCopyState {
    uint8_t* core = nullptr;
    bool rejectWrappedCopy = false;
    bool payloadEnqueued = false;
    uint32_t lossFlags = 0U;
    std::vector<FifoCopyEvent> events;
    std::vector<std::array<uint32_t, fifoLanes>> acks;
};
std::mutex fifoCopyMutex;
std::condition_variable fifoAcked;
FifoCopyState fifoCopy;

aclError CopyFifo(void* dst, size_t maximum, const void* src, size_t size, aclrtMemcpyKind kind)
{
    std::lock_guard<std::mutex> lock(fifoCopyMutex);
    const auto core = reinterpret_cast<uintptr_t>(fifoCopy.core);
    const auto source = reinterpret_cast<uintptr_t>(src);
    if (fifoCopy.core != nullptr && !fifoCopy.acks.empty() && kind == ACL_MEMCPY_DEVICE_TO_HOST &&
        source >= core + aclsan::SimtFifoRecordsOffset && source < core + aclsan::ASCSAN_SIMT_CORE_BYTES) {
        const size_t offset = source - core;
        if (fifoCopy.rejectWrappedCopy && offset == aclsan::SimtFifoRecordOffset(2U, firstAck)) {
            fifoCopy.rejectWrappedCopy = false;
            fifoCopy.events.emplace_back(FifoTransfer::RejectedPayload, offset, size, maximum);
            return ACL_ERROR_FAILURE;
        }
        fifoCopy.events.emplace_back(FifoTransfer::Payload, offset, size, maximum);
        fifoCopy.payloadEnqueued = true;
    } else if (fifoCopy.payloadEnqueued && kind == ACL_MEMCPY_DEVICE_TO_HOST) {
        // A synchronization from the next control read cannot complete the failed payload round in time.
        fifoCopy.events.emplace_back(FifoTransfer::OtherCopyBeforePayloadSync, 0U, size, maximum);
    }
    const auto status = Copy(dst, maximum, src, size, kind);
    if (status == ACL_SUCCESS && fifoCopy.core != nullptr && kind == ACL_MEMCPY_HOST_TO_DEVICE &&
        reinterpret_cast<uintptr_t>(dst) == core + aclsan::SimtFifoReadOffset && size == fifoAckBytes) {
        std::array<uint32_t, fifoLanes> sequences{};
        const size_t sequenceBytes = sequences.size() * sizeof(uint32_t);
        if (memcpy_s(sequences.data(), sequenceBytes, dst, sequenceBytes) != EOK) {
            return ACL_ERROR_FAILURE;
        }
        const bool firstWindow = fifoCopy.acks.empty();
        // Simulate the producer reusing the ring only after the host acknowledges the first records.
        if (firstWindow) {
            if (!PublishFifoRecords(
                    fifoCopy.core, aclsan::ASCSAN_SIMT_CORE_BYTES, firstAck, true, fifoCopy.lossFlags)) {
                return ACL_ERROR_FAILURE;
            }
        }
        fifoCopy.acks.push_back(sequences);
        if (firstWindow) {
            fifoAcked.notify_all();
        } else {
            fifoCopy.events.emplace_back(FifoTransfer::Ack, aclsan::SimtFifoReadOffset, size, maximum);
        }
    }
    return status;
}

aclError SynchronizeFifoCopy(aclrtStream, int32_t)
{
    std::lock_guard<std::mutex> lock(fifoCopyMutex);
    if (fifoCopy.payloadEnqueued) {
        fifoCopy.payloadEnqueued = false;
        fifoCopy.events.emplace_back(FifoTransfer::Sync, 0U, 0U, 0U);
    }
    return ACL_SUCCESS;
}

class SimtFifoRuntimeTest : public SimtUbRuntimeTest {
protected:
    aclrtSynchronizeStreamWithTimeoutFunc originalSync = nullptr;
    void SetUp() override
    {
        SimtUbRuntimeTest::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        originalSync = reinterpret_cast<aclrtSynchronizeStreamWithTimeoutFunc>(
            acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtSynchronizeStreamWithTimeout));
        ASSERT_NE(originalSync, nullptr);
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeStreamWithTimeout", &SynchronizeFifoCopy), ACL_SUCCESS);
        ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMemcpy", &CopyFifo), ACL_SUCCESS);
    }
    void TearDown() override
    {
        SimtUbRuntimeTest::TearDown();
        {
            std::lock_guard<std::mutex> lock(fifoCopyMutex);
            fifoCopy = {};
        }
        EXPECT_EQ(RuntimeStubSetOriginFunction("aclrtMemcpy", &Copy), ACL_SUCCESS);
        if (originalSync != nullptr) {
            EXPECT_EQ(RuntimeStubSetOriginFunction("aclrtSynchronizeStreamWithTimeout", originalSync), ACL_SUCCESS);
        }
    }
    static aclrtFuncHandle RegisterFifoFunction(uint32_t vfType)
    {
        const auto binary = reinterpret_cast<aclrtBinHandle>(0x100);
        const auto function = reinterpret_cast<aclrtFuncHandle>(0x200);
        if (vfType == ACLSAN_KERNEL_VF_TYPE_UNKNOWN) {
            aclsan::RecordTraceBinaryLoadFromData(binary, true, sizeof(void*), nullptr, 0);
            aclsan::RecordTraceBinaryFunctionLookup(binary, function, "SimtFifoTest");
        } else {
            // HiBit decodes the entire text as SIMT for a SIMT-only VF. Use a dav-3510 SIMT RET.
            constexpr std::array<uint8_t, sizeof(uint64_t)> simtRet{0x5c, 0x3e, 0x26, 0x06, 0x00, 0x00, 0x00, 0x00};
            const auto image = vfType == ACLSAN_KERNEL_VF_TYPE_SIMT_VF_ONLY ?
                                   aclsan::test::MakeKernelArgumentSizeElf(sizeof(void*), vfType, simtRet) :
                                   aclsan::test::MakeKernelArgumentSizeElf(sizeof(void*), vfType);
            if (image.empty()) {
                return nullptr;
            }
            aclsan::RecordTraceBinaryLoadFromData(binary, true, sizeof(void*), image.data(), image.size());
            aclsan::RecordTraceBinaryFunctionLookup(binary, function, "FullFlowKernel");
        }
        return function;
    }
    static void PublishKernelBoundaries(aclsan::PreparedTraceLaunch& prepared, uint8_t* bytes)
    {
        constexpr uint32_t vectorCore = aclsan::ASCSAN_AIC_CORES_PER_DIE;
        // The ordinary scalar trace still marks kernel completion in a mixed launch.
        prepared.kernelEndExpectation = aclsan::MakeTraceKernelCoreExpectation(aclsan::TraceKernelCoreType::Aiv, 1);
        auto* control =
            reinterpret_cast<aclsan::AclsanTraceControl*>(bytes + aclsan::TraceWriteControlOffset(vectorCore));
        auto* begin = reinterpret_cast<aclsan::AclsanRawTraceRecord*>(bytes + aclsan::TraceRecordOffset(vectorCore, 0));
        auto* end = reinterpret_cast<aclsan::AclsanRawTraceRecord*>(bytes + aclsan::TraceRecordOffset(vectorCore, 1));
        begin->category = end->category = aclsan::DeviceInstructionCategory::Synchronization;
        begin->instrId = static_cast<uint32_t>(InstrType::BEFORE_KERNEL_STACK_FRAME);
        end->instrId = static_cast<uint32_t>(InstrType::BEFORE_KERNEL_END);
        control->write.writeSequence = 2;
    }

    void StartWrappedFifo(
        bool rejectWrappedCopy, uint32_t lossFlags = 0U, uint32_t vfType = ACLSAN_KERNEL_VF_TYPE_UNKNOWN)
    {
        aclsan::PreparedTraceLaunch prepared{};
        const auto function = RegisterFifoFunction(vfType);
        ASSERT_NE(function, nullptr);
        const bool pureSimt = vfType == ACLSAN_KERNEL_VF_TYPE_UNKNOWN;
        ASSERT_EQ(
            aclsan::PrepareTraceLaunch(
                function, 1, nullptr, 0, nullptr, 0, aclsan::TraceArgumentMode::HOST_ARGS, prepared, nullptr, pureSimt),
            ACL_SUCCESS);
        PreparedTestLaunch launch(prepared, function);
        aclsan::AclsanTraceBufferHeader header{};
        aclsan::AclsanSimtTraceHeader simtHeader{};
        ASSERT_TRUE(ReadSimtHeader(prepared.hostBuffer, header, simtHeader));
        ASSERT_EQ(simtHeader.version, aclsan::ASCSAN_SIMT_FIFO_VERSION);
        constexpr size_t coreBytes = aclsan::ASCSAN_SIMT_CORE_BYTES;
        constexpr uint32_t vectorCore = aclsan::ASCSAN_AIC_CORES_PER_DIE;
        constexpr size_t coreOffsetInSegment = sizeof(simtHeader) + vectorCore * coreBytes;
        ASSERT_EQ(prepared.deviceBuffer, lastAllocation);
        ASSERT_EQ(lastAllocationBytes, header.segmentBytes);
        ASSERT_LE(header.simtSegmentOffset, lastAllocationBytes);
        ASSERT_LE(coreOffsetInSegment + coreBytes, lastAllocationBytes - header.simtSegmentOffset);
        const size_t coreOffset = header.simtSegmentOffset + coreOffsetInSegment;
        ASSERT_NE(prepared.deviceBuffer, nullptr);
        auto* bytes = static_cast<uint8_t*>(prepared.deviceBuffer);
        if (pureSimt) {
            prepared.ubMetadata = {
                0x5000, 0x3000, 0, ACLSAN_KERNEL_VF_TYPE_SIMT_VF_ONLY,
                ACLSAN_UB_METADATA_COMPILER | ACLSAN_UB_METADATA_STATIC};
        } else {
            EXPECT_EQ(prepared.ubMetadata.kernelVfType, vfType);
            constexpr size_t expectedCoreBytes = 24U * 1024U * 1024U;
            constexpr uint32_t expectedRecordsPerLane = 191U;
            EXPECT_EQ(
                simtHeader.bytes, sizeof(simtHeader) + aclsan::ASCSAN_PHYSICAL_CORE_SLOT_COUNT * expectedCoreBytes);
            EXPECT_EQ(simtHeader.recordsPerThread, expectedRecordsPerLane);
            PublishKernelBoundaries(prepared, bytes);
        }
        ASSERT_TRUE(aclsan::BuildSimtUbLayout(aclsan::SocVersion::DAV_3510, prepared.ubMetadata, prepared.ubLayout));
        ASSERT_TRUE(PublishFifoRecords(bytes + coreOffset, coreBytes, 0U, false));
        {
            std::lock_guard<std::mutex> lock(fifoCopyMutex);
            fifoCopy.core = bytes + coreOffset;
            fifoCopy.rejectWrappedCopy = rejectWrappedCopy;
            fifoCopy.lossFlags = lossFlags;
        }
        launch.Complete();
    }
    void CollectWrappedFifo(bool rejectWrappedCopy, uint32_t vfType = ACLSAN_KERNEL_VF_TYPE_UNKNOWN)
    {
        ASSERT_NO_FATAL_FAILURE(StartWrappedFifo(rejectWrappedCopy, 0U, vfType));
        bool firstWindowAcked = false;
        {
            std::unique_lock<std::mutex> lock(fifoCopyMutex);
            firstWindowAcked = fifoAcked.wait_for(lock, std::chrono::seconds(5), [] { return !fifoCopy.acks.empty(); });
        }
        const auto result = aclsan::CollectTraceStream(nullptr);
        EXPECT_TRUE(firstWindowAcked);
        ASSERT_TRUE(result.Complete());
        {
            std::lock_guard<std::mutex> lock(fifoCopyMutex);
            const std::vector<std::array<uint32_t, fifoLanes>> expectedAcks{
                {firstAck, firstAck, firstAck}, fifoFinalSequences};
            EXPECT_EQ(fifoCopy.acks, expectedAcks);
        }
        std::array<std::vector<uint64_t>, fifoLanes> addresses;
        for (const auto& access : gmAccesses) {
            ASSERT_GE(access.address, FifoAccessAddress(0U, 0U));
            const auto lane =
                (access.address - FifoAccessAddress(0U, 0U)) / (FifoAccessAddress(1U, 0U) - FifoAccessAddress(0U, 0U));
            ASSERT_LT(lane, fifoLanes);
            addresses[lane].push_back(access.address);
        }
        for (uint32_t lane = 0; lane < fifoLanes; ++lane) {
            std::vector<uint64_t> expected;
            for (uint32_t sequence = 1U; sequence + 1U < fifoFinalSequences[lane]; ++sequence) {
                expected.push_back(FifoAccessAddress(lane, sequence));
            }
            EXPECT_EQ(addresses[lane], expected) << "lane " << lane;
        }
    }

    void CheckSyncOnlyLaunch(uint32_t vfType);
};

TEST_F(SimtFifoRuntimeTest, SyncOnlyDispatchesBarrierWithoutMemoryOrUbLayout)
{
    CheckSyncOnlyLaunch(ACLSAN_KERNEL_VF_TYPE_SIMT_VF_ONLY);
}

TEST_F(SimtFifoRuntimeTest, SyncOnlyDispatchesBarriersWithoutMetadata)
{
    CheckSyncOnlyLaunch(ACLSAN_KERNEL_VF_TYPE_UNKNOWN);
}

TEST_F(SimtFifoRuntimeTest, SyncOnlySkipsFifoForKnownSimdLaunch)
{
    CheckSyncOnlyLaunch(ACLSAN_KERNEL_VF_TYPE_SIMD_VF_ONLY);
}

void SimtFifoRuntimeTest::CheckSyncOnlyLaunch(uint32_t vfType)
{
    const auto domain = ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION;
    ASSERT_EQ(
        aclsanEnableCallback(0, subscriber, domain, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS), ACLSAN_STATUS_SUCCESS);
    ASSERT_EQ(aclsanEnableCallback(0, subscriber, domain, ACLSAN_CBID_DEVICE_MEMORY_ACCESS), ACLSAN_STATUS_SUCCESS);
    ASSERT_EQ(aclsanEnableCallback(1, subscriber, domain, ACLSAN_CBID_DEVICE_SIMT_SYNC), ACLSAN_STATUS_SUCCESS);
    const auto function = RegisterFifoFunction(vfType);
    ASSERT_NE(function, nullptr);
    aclsan::PreparedTraceLaunch prepared{};
    ASSERT_EQ(
        aclsan::PrepareTraceLaunch(function, 1, nullptr, 0, nullptr, 0, aclsan::TraceArgumentMode::HOST_ARGS, prepared),
        ACL_SUCCESS);
    PreparedTestLaunch launch(prepared, function);
    ASSERT_FALSE(prepared.pureSimt);
    ASSERT_EQ(prepared.ubMetadata.kernelVfType, vfType);
    if (vfType == ACLSAN_KERNEL_VF_TYPE_UNKNOWN) {
        ASSERT_NE(prepared.ubMetadata.flags & ACLSAN_UB_METADATA_UNAVAILABLE, 0U);
    }
    aclsan::AclsanTraceBufferHeader header{};
    aclsan::AclsanSimtTraceHeader simtHeader{};
    if (vfType == ACLSAN_KERNEL_VF_TYPE_SIMD_VF_ONLY) {
        ASSERT_GE(prepared.hostBuffer.size(), sizeof(header));
        ASSERT_EQ(memcpy_s(&header, sizeof(header), prepared.hostBuffer.data(), sizeof(header)), EOK);
        EXPECT_EQ(header.simtSegmentOffset, 0U);
        EXPECT_EQ(header.simtSegmentBytes, 0U);
        return;
    }
    ASSERT_TRUE(ReadSimtHeader(prepared.hostBuffer, header, simtHeader));
    ASSERT_EQ(simtHeader.version, aclsan::ASCSAN_SIMT_FIFO_VERSION);
    prepared.ubLayout = {};
    constexpr uint32_t core = aclsan::ASCSAN_AIC_CORES_PER_DIE;
    auto* bytes = static_cast<uint8_t*>(prepared.deviceBuffer);
    PublishKernelBoundaries(prepared, bytes);
    auto* fifo = bytes + header.simtSegmentOffset + sizeof(simtHeader) + core * aclsan::ASCSAN_SIMT_CORE_BYTES;
    auto* records = reinterpret_cast<aclsan::AclsanSimtRawTraceRecord*>(fifo + aclsan::SimtFifoRecordOffset(0, 0));
    const auto publish = [records](uint32_t index, aclsan::AclsanSimtRecordKind kind, uint32_t instruction) {
        auto& record = records[index];
        record.invocationId = index / 3 + 1;
        record.blockDimX = record.blockDimY = record.blockDimZ = 1;
        record.instructionId = instruction;
        record.reserved = static_cast<uint32_t>(kind);
    };
    for (uint32_t first : {0U, 3U}) {
        publish(first, aclsan::AclsanSimtRecordKind::Begin, aclsan::ASCSAN_SIMT_START_INSTRUCTION_ID);
        publish(first + 1, aclsan::AclsanSimtRecordKind::Barrier, aclsan::ASCSAN_SIMT_BARRIER_INSTRUCTION_ID);
        records[first + 1].pc = 0x168;
        publish(first + 2, aclsan::AclsanSimtRecordKind::End, aclsan::ASCSAN_SIMT_END_INSTRUCTION_ID);
    }
    reinterpret_cast<aclsan::AclsanSimtFifoWriteControl*>(fifo + aclsan::SimtFifoWriteOffset)->writeSequence = 6;
    // A later memory subscription must not require a UB layout for this sync-only launch.
    ASSERT_EQ(
        aclsanEnableCallback(1, subscriber, domain, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS), ACLSAN_STATUS_SUCCESS);
    launch.Complete();
    EXPECT_TRUE(aclsan::CollectTraceStream(nullptr).Complete());
    ASSERT_EQ(barriers.size(), 2U);
    for (const auto& barrier : barriers) {
        EXPECT_EQ(barrier.header.size, sizeof(AclsanDeviceSimtSyncData));
        EXPECT_NE(barrier.header.flags & ACLSAN_DEVICE_EVENT_FLAG_SIMT_CALL_EXPECTED, 0U);
        EXPECT_EQ(barrier.syncKind, ACLSAN_SIMT_SYNC_THREAD_BLOCK_BARRIER);
        EXPECT_EQ(barrier.reserved, 0U);
    }
    EXPECT_EQ(barriers.front().header.pc, 0x168U);
    EXPECT_EQ(barriers.front().header.executor.phyCoreId, core);
    EXPECT_EQ(barriers.front().simt.invocationId, 1U);
    EXPECT_EQ(barriers.back().simt.invocationId, 2U);
    EXPECT_EQ(barriers.front().simt.scalarPc, 0U);
}

TEST_F(SimtFifoRuntimeTest, SelectsOnlineFifoForSimtOnlyVf)
{
    // Only the host header is inspected, so skip the full trace buffer upload.
    const auto skipUpload = +[](void*, size_t, const void*, size_t, aclrtMemcpyKind kind) -> aclError {
        return kind == ACL_MEMCPY_HOST_TO_DEVICE ? ACL_SUCCESS : ACL_ERROR_FAILURE;
    };
    ASSERT_EQ(RuntimeStubSetOriginFunction("aclrtMemcpy", skipUpload), ACL_SUCCESS);
    const auto function = RegisterFifoFunction(ACLSAN_KERNEL_VF_TYPE_SIMT_VF_ONLY);
    ASSERT_NE(function, nullptr);
    aclsan::PreparedTraceLaunch prepared{};
    ASSERT_EQ(
        aclsan::PrepareTraceLaunch(function, 1, nullptr, 0, nullptr, 0, aclsan::TraceArgumentMode::HOST_ARGS, prepared),
        ACL_SUCCESS);
    EXPECT_EQ(prepared.ubMetadata.kernelVfType, ACLSAN_KERNEL_VF_TYPE_SIMT_VF_ONLY);
    aclsan::AclsanTraceBufferHeader header{};
    aclsan::AclsanSimtTraceHeader simtHeader{};
    const bool hasSimtHeader = ReadSimtHeader(prepared.hostBuffer, header, simtHeader);
    aclsan::CompleteTraceLaunch(std::move(prepared), function, nullptr, ACL_ERROR_FAILURE);
    ASSERT_TRUE(hasSimtHeader);
    EXPECT_EQ(simtHeader.version, aclsan::ASCSAN_SIMT_FIFO_VERSION);
}

TEST_F(SimtFifoRuntimeTest, PureSimtDynamicUbSizeReachesTheUbLayout)
{
    constexpr std::array<uint8_t, sizeof(uint64_t)> simtRet{0x5c, 0x3e, 0x26, 0x06, 0x00, 0x00, 0x00, 0x00};
    const auto image =
        aclsan::test::MakeKernelArgumentSizeElf(sizeof(void*), ACLSAN_KERNEL_VF_TYPE_SIMT_VF_ONLY, simtRet);
    ASSERT_FALSE(image.empty());
    const auto binary = reinterpret_cast<aclrtBinHandle>(0x100);
    const auto function = reinterpret_cast<aclrtFuncHandle>(0x200);
    aclsan::RecordTraceBinaryLoadFromData(binary, true, sizeof(void*), image.data(), image.size());
    aclsan::RecordTraceBinaryFunctionLookup(binary, function, "FullFlowKernel");
    aclsan::PreparedTraceLaunch prepared{};
    constexpr uint64_t dynamicBytes = 0x10001U;
    ASSERT_EQ(
        aclsan::PrepareTraceLaunch(
            function, 1, nullptr, 0, nullptr, 0, aclsan::TraceArgumentMode::HOST_ARGS, prepared, nullptr, true,
            dynamicBytes),
        ACL_SUCCESS);
    PreparedTestLaunch launch(prepared, function);
    EXPECT_EQ(prepared.ubMetadata.dynamicBytes, dynamicBytes);
    ASSERT_TRUE(aclsan::BuildSimtUbLayout(aclsan::SocVersion::DAV_3510, prepared.ubMetadata, prepared.ubLayout));
    EXPECT_EQ(prepared.ubLayout.regions[ACLSAN_UB_REGION_STATIC].begin, 0U);
    EXPECT_EQ(prepared.ubLayout.regions[ACLSAN_UB_REGION_STATIC].end, 0x3000U);
    EXPECT_EQ(prepared.ubLayout.regions[ACLSAN_UB_REGION_DYNAMIC].begin, 0x3000U);
    EXPECT_EQ(prepared.ubLayout.regions[ACLSAN_UB_REGION_DYNAMIC].end, 0x13080U);
}

TEST_F(SimtFifoRuntimeTest, CoalescesMixedVfLanesAndDispatchesWrappedRecordsInOrder)
{
    ASSERT_NO_FATAL_FAILURE(CollectWrappedFifo(false, ACLSAN_KERNEL_VF_TYPE_SIMD_SIMT_MIX_VF));
    const std::vector<FifoCopyEvent> expected{
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(0U, 0U), 2U * fifoCapacity * fifoRecordBytes,
         fifoStagingBytes},
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(2U, firstAck), fifoRecordBytes, 3U * fifoRecordBytes},
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(2U, 0U), 2U * fifoRecordBytes, 2U * fifoRecordBytes},
        {FifoTransfer::Sync, 0U, 0U, 0U},
        {FifoTransfer::Ack, aclsan::SimtFifoReadOffset, fifoAckBytes, fifoAckBytes},
    };
    std::lock_guard<std::mutex> lock(fifoCopyMutex);
    EXPECT_EQ(fifoCopy.events, expected);
}

TEST_F(SimtFifoRuntimeTest, SynchronizesPartialEnqueueBeforeRetryAndAck)
{
    ASSERT_NO_FATAL_FAILURE(CollectWrappedFifo(true));
    const std::vector<FifoCopyEvent> expected{
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(0U, 0U), 2U * fifoCapacity * fifoRecordBytes,
         fifoStagingBytes},
        {FifoTransfer::RejectedPayload, aclsan::SimtFifoRecordOffset(2U, firstAck), fifoRecordBytes,
         3U * fifoRecordBytes},
        {FifoTransfer::Sync, 0U, 0U, 0U},
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(0U, 0U), 2U * fifoCapacity * fifoRecordBytes,
         fifoStagingBytes},
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(2U, firstAck), fifoRecordBytes, 3U * fifoRecordBytes},
        {FifoTransfer::Payload, aclsan::SimtFifoRecordOffset(2U, 0U), 2U * fifoRecordBytes, 2U * fifoRecordBytes},
        {FifoTransfer::Sync, 0U, 0U, 0U},
        {FifoTransfer::Ack, aclsan::SimtFifoReadOffset, fifoAckBytes, fifoAckBytes},
    };
    std::lock_guard<std::mutex> lock(fifoCopyMutex);
    EXPECT_EQ(fifoCopy.events, expected);
}

TEST(SimtTraceTest, TranslatesScalarCallWithInvocationAndExecutionId)
{
    aclsan::ParsedTraceRecord parsed{};
    parsed.launchId = 7;
    parsed.phyCoreId = 18;
    parsed.instrExecId = (18ULL << 32U) | 512U;
    parsed.record.pc = 0x180;
    parsed.record.args[0] = 257;
    const auto call = aclsan::TranslateSimtCall(parsed);
    EXPECT_EQ(call.syncKind, ACLSAN_SIMT_SYNC_CALL);
    EXPECT_EQ(call.header.launchId, 7U);
    EXPECT_EQ(call.header.executor.phyCoreId, 18U);
    EXPECT_EQ(call.header.pc, 0x180U);
    EXPECT_EQ(call.header.instrExecId, parsed.instrExecId);
    EXPECT_EQ(call.simt.invocationId, 257U);
}

TEST_F(SimtFifoRuntimeTest, CountsOneLostSlotWhenItReportsMultipleReasons)
{
    const uint32_t flags = static_cast<uint32_t>(aclsan::SimtFifoLoss::BeginTimeout) |
                           static_cast<uint32_t>(aclsan::SimtFifoLoss::EndTimeout);
    ASSERT_NO_FATAL_FAILURE(StartWrappedFifo(false, flags));
    bool firstWindowAcked = false;
    {
        std::unique_lock<std::mutex> lock(fifoCopyMutex);
        firstWindowAcked = fifoAcked.wait_for(lock, std::chrono::seconds(5), [] { return !fifoCopy.acks.empty(); });
    }
    const auto result = aclsan::CollectTraceStream(nullptr);
    EXPECT_TRUE(firstWindowAcked);
    EXPECT_FALSE(result.Complete());
    EXPECT_EQ(result.droppedRecordCount, 1U);
    std::lock_guard<std::mutex> lock(fifoCopyMutex);
    const std::vector<std::array<uint32_t, fifoLanes>> expectedAcks{{firstAck, firstAck, firstAck}, fifoFinalSequences};
    EXPECT_EQ(fifoCopy.acks, expectedAcks);
}

TEST(SimtTraceTest, ShadowCountUsesLogicalAivBlocksUpToPhysicalCapacity)
{
    using aclsan::MakeTraceKernelCoreExpectation;
    using aclsan::SimtShadowCount;
    using aclsan::TraceKernelCoreType;
    EXPECT_EQ(SimtShadowCount(MakeTraceKernelCoreExpectation(TraceKernelCoreType::Aiv, 1)), 1U);
    EXPECT_EQ(SimtShadowCount(MakeTraceKernelCoreExpectation(TraceKernelCoreType::MixCubeMain, 8, 1, 2)), 16U);
    EXPECT_EQ(SimtShadowCount(MakeTraceKernelCoreExpectation(TraceKernelCoreType::MixVectorMain, 8, 1, 1)), 8U);
    EXPECT_EQ(SimtShadowCount(MakeTraceKernelCoreExpectation(TraceKernelCoreType::Aiv, 72)), 72U);
    EXPECT_EQ(SimtShadowCount(MakeTraceKernelCoreExpectation(TraceKernelCoreType::Aiv, 144)), 72U);
    EXPECT_EQ(SimtShadowCount({}), 72U);
}

TEST(SimtTraceTest, GridSyncCounterRangeIsStrictlyBounded)
{
    constexpr uint64_t parameter = 0x120000200020ULL;
    constexpr uint64_t counter = parameter - 32U;
    EXPECT_TRUE(aclsan::IsGridSyncCounterAccess(parameter, counter, 8U));
    EXPECT_TRUE(aclsan::IsGridSyncCounterAccess(parameter, counter + 4U, 4U));
    EXPECT_FALSE(aclsan::IsGridSyncCounterAccess(parameter, counter - 4U, 4U));
    EXPECT_FALSE(aclsan::IsGridSyncCounterAccess(parameter, counter + 4U, 8U));
    EXPECT_FALSE(aclsan::IsGridSyncCounterAccess(parameter + 1U, counter, 8U));
    EXPECT_FALSE(aclsan::IsGridSyncCounterAccess(0U, counter, 8U));
}

TEST_F(SimtUbRuntimeTest, MissingMetadataOnSimtLaunchMarksIncompleteWithoutUbRecords)
{
    Launch(1, 0x10001, 3, false);
    const auto result = aclsan::CollectTraceStream(nullptr);
    EXPECT_FALSE(result.Complete());
    EXPECT_GT(result.droppedRecordCount, 0U);
    ASSERT_EQ(dropped.size(), 1U);
    EXPECT_EQ(dropped[0], LaunchId(1));
    EXPECT_TRUE(writes.empty());
    ASSERT_EQ(failures.size(), 1U);
    EXPECT_TRUE(IsSimtUbMemcheckCallback(
        ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS, &failures[0]));
    EXPECT_EQ(ordinaryWrites, 0U);
}
TEST_F(SimtUbRuntimeTest, LaunchLayoutsAreCalculatedIndependently)
{
    Launch(1);
    Launch(2, 0x1b000);
    const auto result = aclsan::CollectTraceStream(nullptr);
    EXPECT_EQ(result.completeLaunchCount, 2U);
    EXPECT_TRUE(result.Complete());
    EXPECT_TRUE(dropped.empty());
}
TEST_F(SimtUbRuntimeTest, RepeatedUbWritesKeepBlockAndInvocationIdentityWithoutDuplicates)
{
    ASSERT_NO_FATAL_FAILURE(Launch(1, 0x10001, 3, true, true, 2));
    auto* buffer = static_cast<uint8_t*>(lastBuffer);
    ASSERT_NE(buffer, nullptr);
    const auto& header = *reinterpret_cast<const aclsan::AclsanTraceBufferHeader*>(buffer);
    ASSERT_EQ(header.simtSegmentOffset, aclsan::ASCSAN_SIMT_SEGMENT_OFFSET);
    ASSERT_EQ(lastAllocationBytes, header.segmentBytes);
    ASSERT_GE(lastAllocationBytes, aclsan::ASCSAN_SIMT_SEGMENT_OFFSET + aclsan::ASCSAN_SIMT_SEGMENT_BYTES);
    for (uint32_t block = 0; block < 2; ++block) {
        const uint32_t coreId = aclsan::ASCSAN_AIC_CORES_PER_DIE + block;
        auto* core = reinterpret_cast<aclsan::AclsanSimtCoreHeader*>(
            buffer + header.simtSegmentOffset + sizeof(aclsan::AclsanSimtTraceHeader) +
            coreId * aclsan::ASCSAN_SIMT_CORE_BYTES);
        core->invocationId = 2;
        auto* lane = reinterpret_cast<aclsan::AclsanSimtThreadHeader*>(core + 1);
        lane->recordCount = 4;
        lane->lastInvocation = lane->completedInvocation = 2;
        lane->completedInvocations = 3;
        auto* records = reinterpret_cast<aclsan::AclsanSimtRawTraceRecord*>(lane + 1);
        for (uint32_t index = 0; index < 4; ++index) {
            records[index] = {};
            records[index].pc = 0x1234;
            records[index].base = 0x15080;
            records[index].invocationId = 1 + index / 2;
            records[index].blockId = block;
            records[index].instructionId = static_cast<uint32_t>(InstrType::SIMT_STS_B32);
            records[index].blockDimX = records[index].blockDimY = records[index].blockDimZ = 1;
        }
    }
    EXPECT_FALSE(aclsan::CollectTraceStream(nullptr, false).Complete());
    ASSERT_EQ(writes.size(), 8U);
    std::set<uint64_t> ids;
    size_t counts[2][2]{};
    for (const auto& access : writes) {
        ids.insert(access.header.instrExecId);
        ASSERT_LT(access.header.executor.blockId, 2U);
        const uint32_t invocation = static_cast<uint32_t>(access.simt.invocationId);
        ASSERT_GE(invocation, 1U);
        ASSERT_LE(invocation, 2U);
        ++counts[access.header.executor.blockId][invocation - 1];
        EXPECT_EQ(access.header.pc, 0x1234U);
    }
    EXPECT_EQ(ids.size(), 8U);
    for (const auto& block : counts)
        for (size_t count : block)
            EXPECT_EQ(count, 2U);
    EXPECT_FALSE(aclsan::CollectTraceStream(nullptr, false).Complete());
    EXPECT_EQ(writes.size(), 8U);
    EXPECT_TRUE(aclsan::CollectTraceStream(nullptr).Complete());
    EXPECT_EQ(writes.size(), 8U);
    EXPECT_TRUE(failures.empty());
}
TEST_F(SimtUbRuntimeTest, DisablingMemoryDoesNotHideMissingLayoutForPendingLaunch)
{
    Launch(1, UINT64_MAX);
    ASSERT_EQ(
        aclsanEnableCallback(0, subscriber, ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS),
        ACLSAN_STATUS_SUCCESS);
    EXPECT_FALSE(aclsan::CollectTraceStream(nullptr).Complete());
}

TEST_F(SimtUbRuntimeTest, InvalidDynamicSizeMarksOnlyItsOwnLaunchIncomplete)
{
    Launch(1);
    Launch(2, UINT64_MAX);
    const auto result = aclsan::CollectTraceStream(nullptr);
    EXPECT_EQ(result.completeLaunchCount, 1U);
    EXPECT_FALSE(result.Complete());
    ASSERT_EQ(dropped.size(), 1U);
    EXPECT_EQ(dropped[0], LaunchId(2));
}
TEST_F(SimtUbRuntimeTest, NonSimtLaunchDoesNotRequireCacheBounds)
{
    Launch(1, 0, 2);
    EXPECT_TRUE(aclsan::CollectTraceStream(nullptr).Complete());
    EXPECT_TRUE(dropped.empty());
}
TEST_F(SimtUbRuntimeTest, UbWritesRetainLayoutsAcrossInterleavedLaunches)
{
    Launch(1, 0x10001, 3, true, true);
    Launch(2, 0x1b000, 3, true, true);
    EXPECT_TRUE(aclsan::CollectTraceStream(nullptr).Complete());
    ASSERT_EQ(writes.size(), 2U);
    EXPECT_EQ(ordinaryWrites, 0U);
    EXPECT_EQ(writes[0].header.launchId, LaunchId(1));
    EXPECT_EQ(writes[0].ubLayout.regions[1].end, 0x13080U);
    EXPECT_EQ(writes[1].header.launchId, LaunchId(2));
    EXPECT_EQ(writes[1].ubLayout.regions[1].end, 0x1e000U);
    EXPECT_EQ(writes[0].simt.threadX, 0U);
    EXPECT_EQ(writes[0].address, 0x13078U);
    EXPECT_EQ(writes[0].layout.range.bytes, 16U);
    EXPECT_TRUE(dropped.empty());
}
TEST_F(SimtUbRuntimeTest, FailedDeviceCopyMarksCollectionIncomplete)
{
    // Inject before the worker can drain the launch. A failed scalar-header
    // transfer stops collection before any UB-specific marker can be emitted.
    Launch(1, 0x10001, 3, true, false, 1, true);
    EXPECT_FALSE(aclsan::CollectTraceStream(nullptr).Complete());
    EXPECT_GT(failedCopies.load(), 0U);
}
} // namespace

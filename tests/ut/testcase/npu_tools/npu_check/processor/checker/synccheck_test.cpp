// Copyright (c) 2025 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#include "checker/synccheck.h"
#include "../../shared/plog_capture.h"
#include "acl_san/aclsan_cbdata_operator.h"

#include <gtest/gtest.h>
#include "acl/acl.h"

namespace npucheck {
namespace {

AclsanDeviceSyncData MakeSyncEvent(
    uint32_t syncKind, uint32_t action, uint64_t objectId = 7, uint32_t dstPipe = ACLSAN_DEVICE_PIPE_MTE2,
    uint32_t mode = 0, uint64_t launchId = 0)
{
    AclsanDeviceSyncData data{};
    data.header.launchId = launchId;
    data.header.executor.phyCoreId = 3;
    data.header.executor.blockId = 5;
    data.syncKind = syncKind;
    data.action = action;
    data.scope = syncKind == ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG ? ACLSAN_DEVICE_SYNC_SCOPE_BLOCK :
                                                                     ACLSAN_DEVICE_SYNC_SCOPE_PIPE;
    data.srcPipe = syncKind == ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG ? ACLSAN_DEVICE_PIPE_VECTOR : 0;
    data.dstPipe = dstPipe;
    data.mode = mode;
    data.objectId = objectId;
    return data;
}

class SimtSynccheckTest : public testing::Test {
protected:
    void SetUp() override
    {
        checker.OnKernelLaunch(7, {});
        event.header.version = ACLSAN_API_VERSION;
        event.header.size = sizeof(event);
        event.header.launchId = 7;
        event.header.executor.phyCoreId = 2;
        event.simt.invocationId = 1;
        event.syncKind = ACLSAN_SIMT_SYNC_THREAD_BLOCK_BARRIER;
        event.simt.blockDimX = 64;
        event.simt.blockDimY = 1;
        event.simt.blockDimZ = 1;
    }

    void Call(uint32_t core, uint64_t invocation, uint64_t pc)
    {
        AclsanDeviceSimtSyncData call{};
        call.header = event.header;
        call.header.executor.phyCoreId = core;
        call.header.pc = pc;
        call.header.instrExecId = (static_cast<uint64_t>(core) << 32U) | invocation;
        call.simt.invocationId = invocation;
        call.syncKind = ACLSAN_SIMT_SYNC_CALL;
        ASSERT_TRUE(
            checker.OnCallback(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC, &call, reports));
    }

    void Arrive(uint32_t tid, uint64_t pc = 0x120, uint32_t count = 1)
    {
        event.header.pc = pc;
        event.simt.threadX = tid % event.simt.blockDimX;
        event.simt.threadY = tid / event.simt.blockDimX % event.simt.blockDimY;
        event.simt.threadZ = tid / event.simt.blockDimX / event.simt.blockDimY;
        for (uint32_t i = 0; i < count; ++i) {
            ++event.header.instrExecId;
            ASSERT_TRUE(
                checker.OnCallback(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC, &event, reports));
        }
        EXPECT_TRUE(reports.empty());
    }

    void Complete(uint32_t flags = 0, int result = 0)
    {
        AclsanOperatorExecutionData complete{};
        complete.common.version = ACLSAN_API_VERSION;
        complete.common.size = sizeof(complete);
        complete.common.result = result;
        complete.launchId = event.header.launchId;
        complete.flags = flags;
        ASSERT_TRUE(checker.OnCallback(
            ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &complete, reports));
    }

    std::string Render(size_t index = 0)
    {
        const auto& report = std::get<NpuCheckSynccheckReport>(reports.at(index));
        std::string text;
        EXPECT_EQ(
            RenderNpuCheckReportRecord(NpuCheckReportRecord::From(report), {}, &text), ReportRenderStatus::SUCCESS);
        return text;
    }

    Synccheck checker;
    CheckerReportList reports;
    AclsanDeviceSimtSyncData event{};
};

TEST_F(SimtSynccheckTest, ManagedBarrierIsCountedOnceAndDoesNotInvalidateMemoryGraph)
{
    auto analysis = std::make_shared<MemoryAnalysis>(true);
    Synccheck managed(analysis);
    const auto launchId = event.header.launchId;
    analysis->Get(launchId).registered = true;
    managed.OnKernelLaunch(launchId, {});
    const auto dispatch = [&](AclsanCallbackDomain domain, AclsanCallbackId id, const void* data) {
        ASSERT_TRUE(analysis->BeginCallback(domain, id, data));
        EXPECT_TRUE(managed.OnCallback(domain, id, data, reports));
        analysis->EndCallback();
    };
    event.header.pc = 0x120;
    event.header.instrExecId = 1;
    dispatch(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC, &event);
    EXPECT_EQ(managed.Stats().simtBarriers, 1U);
    EXPECT_TRUE(analysis->Get(launchId).sync.empty());

    AclsanOperatorExecutionData complete{};
    complete.common.version = ACLSAN_API_VERSION;
    complete.common.size = sizeof(complete);
    complete.launchId = launchId;
    dispatch(ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &complete);
    EXPECT_EQ(reports.size(), 1U);
    EXPECT_EQ(managed.Stats().simtBarrierMismatches, 1U);
    EXPECT_FALSE(analysis->HasInvalidSynchronization(launchId));
}

TEST_F(SimtSynccheckTest, IgnoresNonBarrierSyncKinds)
{
    event.syncKind = ACLSAN_SIMT_SYNC_UNKNOWN;
    Arrive(0);
    event.syncKind = UINT32_MAX;
    Arrive(1);
    EXPECT_EQ(checker.Stats().simtBarriers, 0U);
    event.syncKind = ACLSAN_SIMT_SYNC_THREAD_BLOCK_BARRIER;
    for (uint32_t tid = 0; tid < 64; ++tid) {
        Arrive(tid);
    }
    Complete();
    EXPECT_EQ(checker.Stats().simtBarriers, 64U);
    EXPECT_TRUE(reports.empty());
    EXPECT_TRUE(checker.AnalysisComplete());
}

TEST_F(SimtSynccheckTest, RejectsTruncatedSyncData)
{
    event.header.size = sizeof(event) - 1;
    EXPECT_FALSE(
        checker.OnCallback(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC, &event, reports));
    EXPECT_EQ(checker.Stats().simtBarriers, 0U);
    EXPECT_FALSE(checker.AnalysisComplete());
}

TEST_F(SimtSynccheckTest, MissingCallPcPreservesBarrierAndNextInvocation)
{
    PlogCapture capture;
    event.header.flags |= ACLSAN_DEVICE_EVENT_FLAG_SIMT_CALL_EXPECTED;
    Arrive(0);
    event.simt.invocationId = 2;
    Arrive(32);
    Call(2, 2, 0x180);
    Arrive(0);
    Complete();
    EXPECT_NE(capture.Text().find("launch=7 core=2 block=0 invocation=1 missing_blocks=1"), std::string::npos);
    ASSERT_EQ(reports.size(), 2U);
    EXPECT_TRUE(checker.AnalysisComplete());
    const auto text = Render(0) + Render(1);
    EXPECT_NE(text.find("SIMT invocation: 1    Call PC: unknown    Barrier PC: 0x120"), std::string::npos);
    EXPECT_NE(text.find("SIMT invocation: 2    Call PC: 0x180    Barrier PC: 0x120"), std::string::npos);
}

TEST_F(SimtSynccheckTest, MissingCallPcCountsBalancedBlocksOnce)
{
    PlogCapture capture;
    event.simt.blockDimX = 1;
    event.header.flags |= ACLSAN_DEVICE_EVENT_FLAG_SIMT_CALL_EXPECTED;
    for (uint32_t i = 1; i <= 3; ++i) {
        event.simt.invocationId = i;
        Arrive(0);
        Arrive(0, 0x168);
    }
    Call(2, 2, 0x180);
    Complete();
    EXPECT_TRUE(reports.empty());
    EXPECT_TRUE(checker.AnalysisComplete());
    const auto text = capture.Text();
    const auto first = text.find("SIMT Call PC unavailable");
    ASSERT_NE(first, std::string::npos);
    EXPECT_EQ(text.find("SIMT Call PC unavailable", first + 1), std::string::npos);
    EXPECT_NE(text.find("missing_blocks=2"), std::string::npos);
}

TEST_F(SimtSynccheckTest, NoMissingPcWhenNoScalarCallIsExpected)
{
    PlogCapture capture;
    Arrive(0);
    Complete();
    EXPECT_EQ(capture.Text().find("SIMT Call PC unavailable"), std::string::npos);
}

TEST_F(SimtSynccheckTest, MatchesCallSitesAcrossCoresAndIndependentDelivery)
{
    for (uint64_t i = 1; i <= 258; ++i) {
        Call(3, i, 0x3000 + i);
    }
    for (uint32_t core : {2U, 3U}) {
        event.header.executor.phyCoreId = core;
        for (uint64_t i : {1U, 64U, 65U, 128U, 129U, 256U, 258U}) {
            event.simt.invocationId = i;
            Arrive(0);
        }
    }
    for (uint64_t i = 1; i <= 258; ++i) {
        Call(2, i, 0x2000 + i);
    }
    Complete();
    ASSERT_EQ(reports.size(), 14U);
    size_t index = 0;
    for (uint64_t core : {2U, 3U}) {
        for (uint64_t i : {1U, 64U, 65U, 128U, 129U, 256U, 258U}) {
            const auto& report = std::get<NpuCheckSynccheckReport>(reports.at(index++));
            EXPECT_EQ(report.relatedPoint.exec.pc, core * 0x1000 + i);
            EXPECT_EQ(report.relatedPoint.exec.instrExecId, (core << 32U) | i);
        }
    }
}

TEST_F(SimtSynccheckTest, ReportsDisjointMissingRanges)
{
    Call(2, 1, 0x80);
    Arrive(32);
    Arrive(0);
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_TRUE(checker.HasErrors());
    EXPECT_TRUE(checker.AnalysisComplete());
    const auto text = Render();
    EXPECT_NE(text.find("Inconsistent thread block barrier execution count"), std::string::npos);
    EXPECT_NE(text.find("Launch: 7    Core: 2    Block: 0"), std::string::npos);
    EXPECT_NE(text.find("SIMT invocation: 1    Call PC: 0x80    Barrier PC: 0x120"), std::string::npos);
    EXPECT_NE(text.find("Threads 0, 32: executed thread block barrier 1 time"), std::string::npos);
    EXPECT_NE(text.find("Threads 1-31, 33-63: executed thread block barrier 0 times"), std::string::npos);
}

TEST_F(SimtSynccheckTest, CountsDistinctBranchPcsIndependently)
{
    for (uint32_t tid = 0; tid < 64; ++tid) {
        Arrive(tid, tid < 32 ? 0x120 : 0x168);
    }
    Complete();
    ASSERT_EQ(reports.size(), 2U);
    EXPECT_NE(Render(0).find("Threads 32-63: executed thread block barrier 0 times"), std::string::npos);
    EXPECT_NE(Render(1).find("Threads 0-31: executed thread block barrier 0 times"), std::string::npos);
}

TEST_F(SimtSynccheckTest, ReportsOppositeOrderWithEqualCounts)
{
    for (uint32_t tid = 0; tid < 64; ++tid) {
        Arrive(tid, tid < 32 ? 0x120 : 0x168);
        Arrive(tid, tid < 32 ? 0x168 : 0x120);
    }
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_TRUE(checker.HasErrors());
    EXPECT_TRUE(checker.AnalysisComplete());
    const auto text = Render();
    EXPECT_NE(text.find("Inconsistent thread block barrier execution order"), std::string::npos);
    EXPECT_EQ(text.find("same number of times"), std::string::npos);
    EXPECT_NE(text.find("First divergent round: 1"), std::string::npos);
    EXPECT_NE(text.find("Threads 0-31: Barrier PC 0x120"), std::string::npos);
    EXPECT_NE(text.find("Threads 32-63: Barrier PC 0x168"), std::string::npos);
}

TEST_F(SimtSynccheckTest, ComparesThreadOrderAcrossInterleavedInvocations)
{
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t tid = (i * 17) % 64;
        event.simt.invocationId = 1;
        Arrive(tid, 0x120, 192);
        Arrive(tid, 0x168);
        event.simt.invocationId = 2;
        Arrive(tid, 0x168, 192);
        Arrive(tid, tid == 63 ? 0x168 : 0x120);
        Arrive(tid, tid == 63 ? 0x120 : 0x168);
    }
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    const auto text = Render();
    EXPECT_NE(text.find("SIMT invocation: 2"), std::string::npos);
    EXPECT_NE(text.find("First divergent round: 193"), std::string::npos);
    EXPECT_NE(text.find("Threads 63: Barrier PC 0x168"), std::string::npos);
}

TEST_F(SimtSynccheckTest, LateLaneRevealsEarlierDivergence)
{
    event.simt.blockDimX = 4;
    for (uint64_t pc : {0x120, 0x140, 0x168}) {
        Arrive(0, pc);
    }
    for (uint64_t pc : {0x120, 0x168, 0x140}) {
        Arrive(1, pc);
    }
    for (uint64_t pc : {0x140, 0x120, 0x168}) {
        Arrive(2, pc);
    }
    for (uint64_t pc : {0x168, 0x120, 0x140}) {
        Arrive(3, pc);
    }
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    const auto text = Render();
    EXPECT_NE(text.find("First divergent round: 1"), std::string::npos);
    EXPECT_NE(text.find("Threads 0-1: Barrier PC 0x120"), std::string::npos);
    EXPECT_NE(text.find("Threads 2: Barrier PC 0x140"), std::string::npos);
    EXPECT_NE(text.find("Threads 3: Barrier PC 0x168"), std::string::npos);
}

TEST_F(SimtSynccheckTest, AcceptsSkewedArrivalAcrossManyWarps)
{
    event.simt.blockDimX = 1024;
    for (uint32_t tid = 0; tid < 1024; ++tid) {
        Arrive(tid, 0x120);
        if (tid % 2 == 0) {
            Arrive(tid, 0x168);
        }
    }
    for (uint32_t tid = 1024; tid-- > 0;) {
        if (tid % 2 != 0) {
            Arrive(tid, 0x168);
        }
        Arrive(tid, 0x120);
    }
    Complete();
    EXPECT_TRUE(reports.empty());
    EXPECT_FALSE(checker.HasErrors());
    EXPECT_TRUE(checker.AnalysisComplete());
}

TEST_F(SimtSynccheckTest, CountsLoopIterationsAcrossThreeDimensions)
{
    event.simt.blockDimX = 8;
    event.simt.blockDimY = 4;
    event.simt.blockDimZ = 2;
    for (uint32_t tid = 0; tid < 64; ++tid) {
        Arrive(tid, 0x120, 3);
        Arrive(tid, 0x168, tid < 32 ? 3 : 2);
    }
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    const auto text = Render();
    EXPECT_NE(text.find("Barrier PC: 0x168"), std::string::npos);
    EXPECT_EQ(text.find("Maximum count"), std::string::npos);
    EXPECT_NE(
        text.find("All threads in the block must execute this barrier the same number of times."), std::string::npos);
    EXPECT_NE(text.find("Block dimensions: (8, 4, 2)"), std::string::npos);
    EXPECT_NE(text.find("Threads 0-31: executed thread block barrier 3 times"), std::string::npos);
    EXPECT_NE(text.find("Threads 32-63: executed thread block barrier 2 times"), std::string::npos);
}

TEST_F(SimtSynccheckTest, SeparatesInvocationsCoresAndBlocks)
{
    for (uint32_t tid = 0; tid < 64; ++tid) {
        event.header.executor.phyCoreId = 2;
        event.header.executor.blockId = 0;
        event.simt.invocationId = 1;
        Arrive(tid);
        event.simt.invocationId = 2;
        if (tid != 0) {
            Arrive(tid);
        }
        event.header.executor.phyCoreId = 3;
        Arrive(tid, 0x120, 2);
        event.header.executor.phyCoreId = 2;
        event.header.executor.blockId = 1;
        Arrive(tid, 0x120, 3);
    }
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    const auto text = Render();
    EXPECT_NE(text.find("SIMT invocation: 2"), std::string::npos);
    EXPECT_NE(text.find("Threads 1-63: executed thread block barrier 1 time"), std::string::npos);
    EXPECT_NE(text.find("Threads 0: executed thread block barrier 0 times"), std::string::npos);
}

TEST_F(SimtSynccheckTest, AcceptsUniformCountsAcrossCoresAndBlocks)
{
    for (uint32_t core : {1U, 2U}) {
        event.header.executor.phyCoreId = core;
        for (uint32_t block : {0U, 1U}) {
            event.header.executor.blockId = block;
            for (uint32_t tid = 0; tid < 64; ++tid) {
                Arrive(tid, 0x120, core + block);
            }
        }
    }
    Complete();
    EXPECT_TRUE(reports.empty());
    EXPECT_TRUE(checker.AnalysisComplete());
    EXPECT_FALSE(checker.HasErrors());
    EXPECT_NE(checker.Summary().find("simt_barriers=512"), std::string::npos);
}

TEST_F(SimtSynccheckTest, SuppressesIncompleteLaunchOnly)
{
    Arrive(0);
    Complete(ACLSAN_OPERATOR_EXECUTION_FLAG_DROPPED);
    EXPECT_TRUE(checker.TakeLaunchIncomplete(7));
    checker.OnKernelLaunch(++event.header.launchId, {});
    Arrive(0);
    Complete(ACLSAN_OPERATOR_EXECUTION_FLAG_INCOMPLETE);
    EXPECT_TRUE(checker.TakeLaunchIncomplete(8));
    checker.OnKernelLaunch(++event.header.launchId, {});
    Arrive(0);
    Complete(0, 1);
    EXPECT_TRUE(checker.TakeLaunchIncomplete(9));
    EXPECT_TRUE(reports.empty());
    EXPECT_FALSE(checker.HasErrors());
    EXPECT_FALSE(checker.AnalysisComplete());
    checker.OnKernelLaunch(++event.header.launchId, {});
    Arrive(0);
    Arrive(1, 0x120, 2);
    Complete();
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_NE(Render().find("Threads 1: executed thread block barrier 2 times"), std::string::npos);
    EXPECT_NE(Render().find("Threads 2-63: executed thread block barrier 0 times"), std::string::npos);
    EXPECT_NE(Render().find("Threads 0: executed thread block barrier 1 time"), std::string::npos);
}

TEST(SynccheckTest, TracksFlagAndSyncBufStatesIndependently)
{
    Synccheck synccheck;
    synccheck.OnKernelLaunch(0, {});

    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_SET));
    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET));
    EXPECT_EQ(synccheck.Stats().pendingOpens, 2U);

    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_WAIT));
    EXPECT_EQ(synccheck.Stats().pendingOpens, 1U);

    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_RELEASE));
    const SynccheckStats stats = synccheck.Stats();
    EXPECT_EQ(stats.pendingOpens, 0U);
    EXPECT_EQ(stats.matchedPairs, 2U);
}

TEST(SynccheckTest, SynchronizationReportsPendingFlagAndSyncBuf)
{
    Synccheck synccheck;
    synccheck.OnKernelLaunch(0, {});
    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_SET));
    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET));

    const auto reports = synccheck.OnSynchronization();

    EXPECT_EQ(reports.size(), 2U);
    const SynccheckStats stats = synccheck.Stats();
    EXPECT_EQ(stats.unconsumedOpens, 2U);
    EXPECT_EQ(stats.pendingOpens, 0U);
}

TEST(SynccheckTest, SynchronizationClearsAllReportedLaunches)
{
    Synccheck synccheck;
    synccheck.OnKernelLaunch(1, {});
    synccheck.OnKernelLaunch(2, {});
    synccheck.OnDeviceSync(MakeSyncEvent(
        ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_SET, 7, ACLSAN_DEVICE_PIPE_MTE2, 0, 1));
    synccheck.OnDeviceSync(MakeSyncEvent(
        ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_SET, 7, ACLSAN_DEVICE_PIPE_MTE2, 0, 2));

    const auto reports = synccheck.OnSynchronization();

    EXPECT_EQ(reports.size(), 2U);
    EXPECT_EQ(synccheck.Stats().unconsumedOpens, 2U);
    EXPECT_EQ(synccheck.Stats().pendingOpens, 0U);
}

TEST(SynccheckTest, DetectsDuplicateGetAcrossDifferentExactKeys)
{
    Synccheck synccheck;
    synccheck.OnKernelLaunch(0, {});
    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET));

    synccheck.OnDeviceSync(MakeSyncEvent(
        ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET, 7, ACLSAN_DEVICE_PIPE_MTE3, 1));
    const SynccheckStats stats = synccheck.Stats();
    EXPECT_EQ(stats.duplicateOpens, 1U);
    EXPECT_EQ(stats.pendingOpens, 1U);
}

TEST(SynccheckTest, DefersImmediateMismatchesUntilSynchronization)
{
    Synccheck synccheck;
    synccheck.OnKernelLaunch(0, {});
    synccheck.OnDeviceSync(MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET));

    synccheck.OnDeviceSync(MakeSyncEvent(
        ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET, 7, ACLSAN_DEVICE_PIPE_MTE3, 1));

    const auto synchronizationReports = synccheck.OnSynchronization();
    ASSERT_EQ(synchronizationReports.size(), 2U);
    EXPECT_EQ(synccheck.Stats().duplicateOpens, 1U);
    EXPECT_EQ(synccheck.Stats().unconsumedOpens, 1U);
}

TEST(SynccheckTest, PreservesDeviceBlockTypeInReport)
{
    Synccheck synccheck;
    synccheck.OnKernelLaunch(0, {});
    AclsanDeviceSyncData data = MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_WAIT);
    data.header.executor.blockType = ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR;

    synccheck.OnDeviceSync(data);
    const auto reports = synccheck.OnSynchronization();

    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports.front().triggerPoint.exec.blockType, ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR);
}

TEST(SynccheckTest, PreservesDeviceIdInUnconsumedSyncBufReport)
{
    for (uint32_t deviceId : {0U, 3U}) {
        SCOPED_TRACE(deviceId);
        Synccheck synccheck;
        synccheck.OnKernelLaunch(0, {});
        auto data = MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET);
        data.header.deviceId = deviceId;

        synccheck.OnDeviceSync(data);
        const auto reports = synccheck.OnSynchronization();

        ASSERT_EQ(reports.size(), 1U);
        const auto& report = reports.front();
        EXPECT_EQ(report.common.pattern, NpuCheckReportPattern::SYNCCHECK_PAIRING_MISMATCH);
        EXPECT_EQ(
            std::get<NpuCheckSyncPairingError>(report.detail).reason, NpuCheckSyncMismatchReason::UNCONSUMED_OPEN);
        EXPECT_EQ(report.common.exec.deviceId, deviceId);
        EXPECT_EQ(report.triggerPoint.exec.deviceId, deviceId);
    }
}

TEST(SynccheckTest, PreservesDeviceIdInDuplicateSyncBufReport)
{
    for (uint32_t deviceId : {0U, 3U}) {
        SCOPED_TRACE(deviceId);
        Synccheck synccheck;
        synccheck.OnKernelLaunch(0, {});
        auto data = MakeSyncEvent(ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF, ACLSAN_DEVICE_SYNC_ACTION_GET);
        data.header.deviceId = deviceId;

        synccheck.OnDeviceSync(data);
        synccheck.OnDeviceSync(data);
        data.action = ACLSAN_DEVICE_SYNC_ACTION_RELEASE;
        synccheck.OnDeviceSync(data);
        const auto reports = synccheck.OnSynchronization();

        ASSERT_EQ(reports.size(), 1U);
        const auto& report = reports.front();
        EXPECT_EQ(report.common.pattern, NpuCheckReportPattern::SYNCCHECK_PAIRING_MISMATCH);
        EXPECT_EQ(std::get<NpuCheckSyncPairingError>(report.detail).reason, NpuCheckSyncMismatchReason::DUPLICATE_OPEN);
        EXPECT_EQ(report.common.exec.deviceId, deviceId);
        EXPECT_EQ(report.triggerPoint.exec.deviceId, deviceId);
        ASSERT_TRUE(report.hasRelatedPoint);
        ASSERT_TRUE(report.relatedPoint.hasExecContext);
        EXPECT_EQ(report.relatedPoint.exec.deviceId, deviceId);
    }
}

LaunchTopology MakeTopology(uint32_t kernelType, uint32_t groups = 1, uint16_t aivs = 2)
{
    LaunchTopology topology;
    topology.kernelType = kernelType; // Runtime types: CUBE=1, VECTOR=2, MIX=3.
    topology.kernelTypeValid = true;
    topology.aicRatio = 1;
    topology.aivRatio = aivs;
    topology.ratioValid = true;
    topology.groupCount = groups;
    topology.groupCountValid = true;
    return topology;
}

AclsanDeviceSyncData MakeCrossEvent(
    uint32_t mode, uint32_t action, bool cube, uint32_t block = 0, uint64_t flag = 3, uint64_t launch = 1)
{
    auto data = MakeSyncEvent(
        mode == 4 ? ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK : ACLSAN_DEVICE_SYNC_KIND_CROSS_CORE, action, flag,
        ACLSAN_DEVICE_PIPE_MTE2, mode, launch);
    data.header.executor.blockType =
        cube ? ACLSAN_DEVICE_BLOCK_TYPE_AICORE_CUBE : ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR;
    data.header.executor.blockId = block;
    return data;
}

TEST(SynccheckCrossCoreTest, NormalizesPureAndMixedLaunchTopologies)
{
    for (uint32_t kernelType : {1U, 2U, 3U}) {
        for (uint16_t aivs : {1, 2}) {
            Synccheck checker;
            checker.OnKernelLaunch(1, MakeTopology(kernelType, 3, aivs));
            const auto topology = checker.TopologyForLaunch(1);
            ASSERT_TRUE(topology.has_value());
            EXPECT_EQ(topology->expectedAicCount, kernelType == 2 ? 0U : 3U);
            EXPECT_EQ(topology->expectedAivCount, kernelType == 1 ? 0U : kernelType == 2 ? 3U : 3U * aivs);
        }
    }
}

TEST(SynccheckCrossCoreTest, ModeZeroRequiresAllPeersAndDefersEarlyWaits)
{
    for (bool cube : {false, true}) {
        Synccheck checker;
        checker.OnKernelLaunch(1, MakeTopology(cube ? 1 : 2, 2));
        checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_WAIT, cube, 0));
        checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, cube, 0));
        EXPECT_EQ(checker.Stats().producedCrossTokens, 0U);
        EXPECT_EQ(checker.Stats().waitWithoutSyncTokens, 0U);
        checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, cube, 1));
        EXPECT_EQ(checker.Stats().producedCrossTokens, 2U);
        EXPECT_EQ(checker.Stats().consumedCrossTokens, 1U);
        checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_WAIT, cube, 1));
        EXPECT_TRUE(checker.OnSynchronization().empty());
        EXPECT_EQ(checker.Stats().consumedCrossTokens, 2U);
    }
}

TEST(SynccheckCrossCoreTest, ModeOneAggregatesOnlyVectorsInTheSameGroup)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(3, 2));
    checker.OnDeviceSync(MakeCrossEvent(1, ACLSAN_DEVICE_SYNC_ACTION_SET, false, 2));
    EXPECT_EQ(checker.Stats().producedCrossTokens, 0U);
    checker.OnDeviceSync(MakeCrossEvent(1, ACLSAN_DEVICE_SYNC_ACTION_SET, false, 3));
    EXPECT_EQ(checker.CrossCounterValue(1, 1, ParticipantRole::AIV0, 3), 1U);
    EXPECT_EQ(checker.CrossCounterValue(1, 1, ParticipantRole::AIV1, 3), 1U);
    checker.OnDeviceSync(MakeCrossEvent(1, ACLSAN_DEVICE_SYNC_ACTION_WAIT, false, 2));
    checker.OnDeviceSync(MakeCrossEvent(1, ACLSAN_DEVICE_SYNC_ACTION_WAIT, false, 3));
    EXPECT_TRUE(checker.OnSynchronization().empty());
}

TEST(SynccheckCrossCoreTest, ModeTwoSupportsBothMixedRatiosAndBothDirections)
{
    for (uint16_t aivs : {1, 2}) {
        Synccheck checker;
        checker.OnKernelLaunch(1, MakeTopology(3, 1, aivs));
        checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_WAIT, true));
        for (uint32_t block = 0; block < aivs; ++block) {
            checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_WAIT, false, block));
            checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_SET, false, block));
        }
        checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_SET, true));
        EXPECT_EQ(checker.Stats().consumedCrossTokens, 1U + aivs);
        EXPECT_TRUE(checker.OnSynchronization().empty());
    }
}

TEST(SynccheckCrossCoreTest, ModeFourRoutesSelectedVectorAndItsCubeCounterBank)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(3));
    for (uint32_t block : {0U, 1U}) {
        const uint64_t cubeFlag = 3 + 16 * block;
        checker.OnDeviceSync(MakeCrossEvent(4, ACLSAN_DEVICE_SYNC_ACTION_SET, true, 0, cubeFlag));
        EXPECT_EQ(checker.CrossCounterValue(1, 0, block ? ParticipantRole::AIV1 : ParticipantRole::AIV0, 3), 1U);
        checker.OnDeviceSync(MakeCrossEvent(4, ACLSAN_DEVICE_SYNC_ACTION_WAIT, false, block));
        checker.OnDeviceSync(MakeCrossEvent(4, ACLSAN_DEVICE_SYNC_ACTION_SET, false, block));
        EXPECT_EQ(checker.CrossCounterValue(1, 0, ParticipantRole::AIC, cubeFlag), 1U);
        checker.OnDeviceSync(MakeCrossEvent(4, ACLSAN_DEVICE_SYNC_ACTION_WAIT, true, 0, cubeFlag));
    }
    EXPECT_TRUE(checker.OnSynchronization().empty());
    EXPECT_EQ(checker.Stats().consumedCrossTokens, 4U);
}

TEST(SynccheckCrossCoreTest, PairsAllNotificationsWhenCallbacksArriveByCore)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(3, 1, 1));
    constexpr uint32_t rounds = 16;
    for (uint32_t i = 0; i < rounds; ++i) {
        checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_SET, true));
    }
    for (uint32_t i = 0; i < rounds; ++i) {
        checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_WAIT, false));
    }
    EXPECT_TRUE(checker.OnSynchronization().empty());
    EXPECT_EQ(checker.Stats().producedCrossTokens, rounds);
    EXPECT_EQ(checker.Stats().consumedCrossTokens, rounds);
}

TEST(SynccheckCrossCoreTest, UnconsumedCountsAreAggregatedIntoOneReportPerCounter)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(1));
    for (unsigned i = 0; i < 3; ++i) {
        checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true));
    }
    EXPECT_EQ(checker.OnSynchronization().size(), 1U);
    EXPECT_EQ(checker.Stats().unconsumedSyncTokens, 3U);
    EXPECT_EQ(checker.Stats().unconsumedSyncTokenReports, 1U);
}

TEST(SynccheckCrossCoreTest, CrossCoreWaitCannotConsumeAnIntraBlockToken)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(3));
    checker.OnDeviceSync(MakeCrossEvent(4, ACLSAN_DEVICE_SYNC_ACTION_SET, true));
    checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_WAIT, false));
    EXPECT_EQ(checker.Stats().consumedCrossTokens, 0U);
    EXPECT_EQ(checker.OnSynchronization().size(), 2U);
    EXPECT_EQ(checker.Stats().unconsumedSyncTokens, 1U);
    EXPECT_EQ(checker.Stats().waitWithoutSyncTokens, 1U);
}

TEST(SynccheckCrossCoreTest, IncompleteRoundReportsMissingParticipantsWithoutProducingTokens)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(3));
    checker.OnDeviceSync(MakeCrossEvent(2, ACLSAN_DEVICE_SYNC_ACTION_SET, false));
    EXPECT_EQ(checker.PendingCrossSetRoundCount(1), 1U);
    EXPECT_EQ(checker.Stats().producedCrossTokens, 0U);
    EXPECT_EQ(checker.OnSynchronization().size(), 1U);
    EXPECT_EQ(checker.Stats().participantMismatches, 1U);
}

TEST(SynccheckCrossCoreTest, UnfulfilledWaitIsReportedOnlyAtSynchronization)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(1));
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_WAIT, true));
    EXPECT_EQ(checker.Stats().waitWithoutSyncTokens, 0U);
    EXPECT_EQ(checker.OnSynchronization().size(), 1U);
    EXPECT_EQ(checker.Stats().waitWithoutSyncTokens, 1U);
    EXPECT_TRUE(checker.OnSynchronization().empty());
}

TEST(SynccheckCrossCoreTest, StreamSynchronizationRetainsOtherLaunchAndRejectsLateEvents)
{
    Synccheck checker;
    int firstStream = 0;
    int secondStream = 0;
    checker.OnKernelLaunch(1, MakeTopology(1), &firstStream);
    checker.OnKernelLaunch(2, MakeTopology(1), &secondStream);
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true, 0, 3, 1));
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true, 0, 3, 2));
    EXPECT_EQ(checker.OnSynchronization(&firstStream).size(), 1U);
    EXPECT_FALSE(checker.TopologyForLaunch(1).has_value());
    EXPECT_TRUE(checker.TopologyForLaunch(2).has_value());
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_WAIT, true, 0, 3, 2));
    EXPECT_TRUE(checker.OnSynchronization(&secondStream).empty());
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true, 0, 3, 1));
    EXPECT_EQ(checker.Stats().invalidArguments, 1U);
    EXPECT_EQ(checker.OnSynchronization().size(), 1U);
}

TEST(SynccheckCrossCoreTest, RejectsUnknownLaunchAndUnsupportedTopology)
{
    Synccheck checker;
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true));
    checker.OnKernelLaunch(2, {});
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true, 0, 3, 2));
    checker.OnKernelLaunch(3, MakeTopology(3, 1, 1));
    checker.OnDeviceSync(MakeCrossEvent(4, ACLSAN_DEVICE_SYNC_ACTION_SET, true, 0, 3, 3));
    EXPECT_EQ(checker.Stats().invalidArguments, 3U);
    EXPECT_EQ(checker.OnSynchronization().size(), 3U);
}

TEST(SynccheckCrossCoreTest, SynchronizationTimeoutLeavesLaunchPendingUntilOperatorCompletion)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(1));
    checker.OnDeviceSync(MakeCrossEvent(0, ACLSAN_DEVICE_SYNC_ACTION_SET, true));
    AclsanSynchronizeData synchronization{};
    synchronization.common.version = ACLSAN_API_VERSION;
    synchronization.common.size = sizeof(synchronization);
    synchronization.common.result = ACL_ERROR_RT_STREAM_SYNC_TIMEOUT;
    CheckerReportList reports;
    ASSERT_TRUE(checker.OnCallback(
        ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END, &synchronization, reports));
    EXPECT_TRUE(reports.empty());
    EXPECT_TRUE(checker.TopologyForLaunch(1).has_value());
    AclsanOperatorExecutionData completion{};
    completion.common = {ACLSAN_API_VERSION, sizeof(completion), nullptr, 0, 1};
    completion.launchId = 1;
    ASSERT_TRUE(checker.OnCallback(
        ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &completion, reports));
    EXPECT_EQ(reports.size(), 1U);
    EXPECT_FALSE(checker.TopologyForLaunch(1).has_value());
    EXPECT_FALSE(checker.AnalysisComplete());
    EXPECT_EQ(checker.Stats().unconsumedSyncTokens, 1U);
    EXPECT_EQ(checker.Stats().invalidArguments, 0U);
}

TEST(SynccheckCrossCoreTest, AnalysisCompleteTracksPendingFlagOperations)
{
    Synccheck checker;
    checker.OnKernelLaunch(1, MakeTopology(3));
    EXPECT_FALSE(checker.AnalysisComplete());
    checker.OnDeviceSync(MakeSyncEvent(
        ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_SET, 7, ACLSAN_DEVICE_PIPE_MTE2, 0, 1));
    EXPECT_FALSE(checker.AnalysisComplete());
    checker.OnDeviceSync(MakeSyncEvent(
        ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG, ACLSAN_DEVICE_SYNC_ACTION_WAIT, 7, ACLSAN_DEVICE_PIPE_MTE2, 0, 1));
    EXPECT_EQ(checker.Stats().pendingOpens, 0U);
    EXPECT_FALSE(checker.AnalysisComplete());
    EXPECT_TRUE(checker.OnSynchronization().empty());
    EXPECT_TRUE(checker.AnalysisComplete());
}

} // namespace
} // namespace npucheck

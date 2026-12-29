// Copyright (c) 2025 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#include "acl_san/aclsan_api.h"
#include "acl_san/aclsan_cbdata_operator.h"
#include "tool_manager/tool_manager.h"
#include "checker/memory_analysis.h"
#include "aclsan_simt_ub_access.h"
#include "options.h"
#include "uds_client.h"
#include "acl/acl_rt.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <cstdlib>
#include <functional>
#include <set>
#include <thread>
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <unistd.h>

namespace {
AclsanCallbackFunc callback = nullptr;
void* userdata = nullptr;
std::set<std::pair<AclsanCallbackDomain, AclsanCallbackId>> enabled;
size_t enableCalls = 0;
std::vector<uint32_t> timeoutValues;
aclError timeoutLookupStatus = ACL_SUCCESS;
aclError timeoutSetStatus = ACL_SUCCESS;
bool timeoutApiAvailable = true;
AclsanStatus unsubscribeStatus = ACLSAN_STATUS_SUCCESS;
AclsanStatus filterStatus = ACLSAN_STATUS_SUCCESS;
bool unsupportedMatch = false;
std::vector<std::string> filterNames;
uint32_t filterMode = ACLSAN_LAUNCH_MATCH_ANY;

aclError SetOpExecuteTimeout(uint32_t seconds)
{
    timeoutValues.push_back(seconds);
    return timeoutSetStatus;
}

void Emit(AclsanCallbackDomain domain, AclsanCallbackId id, const void* data)
{
    if (enabled.count({domain, id}) != 0)
        callback(userdata, domain, id, data);
}

TEST(NpuCheckOptionsTest, ParsesOperatorExecutionTimeoutInSeconds)
{
    std::vector<std::string> args = {"npu-check", "--deadlock-timeout", "5", "/bin/true"};
    std::vector<char*> argv;
    for (auto& arg : args) {
        argv.push_back(arg.data());
    }
    npucheck::Options options;
    std::string error;
    ASSERT_TRUE(npucheck::ParseOptions(static_cast<int>(argv.size()), argv.data(), options, error)) << error;
    ASSERT_TRUE(options.opExecuteTimeoutSec.has_value());
    EXPECT_EQ(*options.opExecuteTimeoutSec, 5U);
}

TEST(NpuCheckOptionsTest, RejectsZeroOperatorExecutionTimeout)
{
    std::vector<std::string> args = {"npu-check", "--deadlock-timeout", "0", "/bin/true"};
    std::vector<char*> argv;
    for (auto& arg : args) {
        argv.push_back(arg.data());
    }
    npucheck::Options options;
    std::string error;
    EXPECT_FALSE(npucheck::ParseOptions(static_cast<int>(argv.size()), argv.data(), options, error));
    EXPECT_NE(error.find("positive"), std::string::npos);
}

struct Session {
    std::vector<uint8_t> matches;
    std::string text;
    std::string error;
    uint16_t flags = 0;
    int initialized = -1;
};

Session RunSession(
    std::vector<std::string> args, bool memoryError, bool syncError, bool failSync = false, bool nullCallback = false,
    bool initError = false, bool race = false, const std::function<void()>& onReady = {})
{
    enabled.clear();
    enableCalls = 0;
    std::vector<char*> argv;
    for (auto& arg : args)
        argv.push_back(arg.data());
    npucheck::Options options;
    Session result;
    if (!npucheck::ParseOptions(argv.size(), argv.data(), options, result.error))
        return result;
    const auto name = "@npu-check-manager-" + std::to_string(getpid());
    constexpr uint64_t sessionId = 93091;
    setenv(npucheck::ipc::UDS_NAME_ENV, name.c_str(), 1);
    setenv(npucheck::ipc::SESSION_ID_ENV, "93091", 1);
    setenv(npucheck::ipc::CLI_PID_ENV, std::to_string(getpid()).c_str(), 1);
    setenv(npucheck::ipc::HANDSHAKE_TIMEOUT_ENV, "5000", 1);
    npucheck::ipc::ConfigureRequest config;
    config.tools = options.tools;
    config.filter = options.filter;
    config.opExecuteTimeoutSec = options.opExecuteTimeoutSec;
    namespace ipc = npucheck::ipc;
    sockaddr_un address{};
    socklen_t addressSize = 0;
    if (!ipc::BuildAbstractAddress(name, address, addressSize, result.error)) {
        return result;
    }
    const int listener = ipc::CreateSeqpacketSocket(result.error);
    if (listener < 0) {
        return result;
    }
    if (bind(listener, reinterpret_cast<const sockaddr*>(&address), addressSize) != 0 || listen(listener, 1) != 0) {
        close(listener);
        result.error = "cannot start test listener";
        return result;
    }
    std::thread client([&] {
        const auto deadline = ipc::DeadlineAfterMs(5000);
        if (ipc::WaitFor(listener, POLLIN, deadline, result.error) != ipc::IoStatus::OK) {
            return;
        }
        ipc::UdsClient transport;
        constexpr auto acceptFlags = static_cast<unsigned>(SOCK_NONBLOCK) | static_cast<unsigned>(SOCK_CLOEXEC);
        const int peer = accept4(listener, nullptr, nullptr, static_cast<int>(acceptFlags));
        if (peer < 0 || !transport.ConfigureAccepted(peer, sessionId, getpid(), deadline, config, result.error)) {
            return;
        }
        bool orderUncertain = false;
        std::vector<ipc::LaunchReport> reports;
        std::string payload;
        while (true) {
            ipc::Frame frame;
            if (transport.Receive(frame, ipc::DeadlineAfterMs(5000), result.error, true) != ipc::IoStatus::OK) {
                return;
            }
            if (frame.type == ipc::MessageType::KERNEL_MATCHES) {
                result.matches = frame.payload;
                continue;
            }
            payload.append(frame.payload.begin(), frame.payload.end());
            if (ipc::HasFrameFlag(frame.flags, ipc::FLAG_MORE)) {
                continue;
            }
            if (frame.type == ipc::MessageType::SESSION_STATS) {
                npucheck::Summaries counts;
                for (auto& report : reports) {
                    if (orderUncertain) {
                        ipc::ApplyInitcheckOrderUncertainty(report);
                    }
                    if (report.counts.HasDiagnostics()) {
                        counts[report.tool] += report.counts;
                    }
                    result.text += report.diagnostics;
                }
                npucheck::AppendReportSummaries(counts, &result.text);
                result.text += payload;
                result.flags = frame.flags;
                return;
            }
            if (frame.type != ipc::MessageType::LAUNCH_REPORT ||
                !ipc::DecodeLaunchReport(payload, reports.emplace_back())) {
                result.error = "expected a checker report";
                return;
            }
            orderUncertain = orderUncertain || ipc::HasFrameFlag(frame.flags, ipc::FLAG_INITCHECK_ORDER_UNCERTAIN);
            payload.clear();
        }
    });
    npucheck::ToolManager manager;
    result.initialized = manager.Initialize();
    if (result.initialized == 0) {
        if (onReady) {
            onReady();
        }
        if (nullCallback) {
            Emit(ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END, nullptr);
        }
        AclsanResourceData allocation{};
        allocation.common.version = ACLSAN_API_VERSION;
        allocation.common.size = sizeof(allocation);
        allocation.ptr = reinterpret_cast<void*>(0x1000);
        allocation.bytes = 32;
        allocation.memorySpace = ACLSAN_MEMORY_SPACE_DEVICE;
        allocation.resourceId = 1;
        Emit(ACLSAN_CB_DOMAIN_RESOURCE, ACLSAN_CBID_RESOURCE_MEMORY_ALLOC, &allocation);
        {
            AclsanLaunchData launch{};
            launch.common.version = ACLSAN_API_VERSION;
            launch.common.size = sizeof(launch);
            launch.launchId = 1;
            Emit(ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL, &launch);
        }
        AclsanDeviceMemoryAccessData memory{};
        memory.header.version = ACLSAN_API_VERSION;
        memory.header.size = sizeof(memory);
        memory.header.pc = 0x170;
        memory.header.launchId = 1;
        memory.header.instrExecId = 1;
        memory.header.flags = ACLSAN_DEVICE_EVENT_FLAG_EXACT;
        memory.address = memoryError ? 0x1018 : 0x1000;
        memory.memorySpace = ACLSAN_DEVICE_MEMORY_SPACE_GM;
        memory.memoryOwner =
            memory.memorySpace == ACLSAN_DEVICE_MEMORY_SPACE_GM ? AclsanCoreInfo{} : memory.header.executor;
        memory.accessMode = ACLSAN_DEVICE_MEMORY_ACCESS_READ;
        memory.accessCount = 1;
        memory.layoutKind = ACLSAN_MEM_LAYOUT_RANGE;
        memory.layout.range.bytes = 16;
        if (initError) {
            memory.header.instrExecId = 1;
            memory.instructionId = 72;
            memory.regDependencyMask0 = UINT64_C(1) << ACLSAN_DEVICE_REGISTER_MTE2_SOURCE;
        }
        if (race) {
            memory.header.launchId = 1;
            memory.header.instrExecId = 1;
            memory.header.flags = ACLSAN_DEVICE_EVENT_FLAG_EXACT;
            memory.header.pipeline = ACLSAN_DEVICE_PIPE_MTE2;
            memory.accessMode = ACLSAN_DEVICE_MEMORY_ACCESS_WRITE;
        }
        if (!race && options.tools.size() == 1 && options.tools.front() == npucheck::ipc::ToolId::RACECHECK)
            memory.header.size = sizeof(AclsanDeviceEventHeader);
        Emit(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_MEMORY_ACCESS, &memory);
        if (race) {
            memory.header.instrExecId = 2;
            memory.header.pc = 0x180;
            memory.header.pipeline = ACLSAN_DEVICE_PIPE_VECTOR;
            memory.accessMode = ACLSAN_DEVICE_MEMORY_ACCESS_READ;
            Emit(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_MEMORY_ACCESS, &memory);
        }
        if (syncError) {
            AclsanDeviceSyncData sync{};
            sync.header.version = ACLSAN_API_VERSION;
            sync.header.size = sizeof(sync);
            sync.header.pc = 0x180;
            sync.header.launchId = 1;
            sync.header.instrExecId = 2;
            sync.syncKind = ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG;
            sync.action = ACLSAN_DEVICE_SYNC_ACTION_WAIT;
            sync.scope = ACLSAN_DEVICE_SYNC_SCOPE_BLOCK;
            sync.srcPipe = ACLSAN_DEVICE_PIPE_VECTOR;
            sync.dstPipe = ACLSAN_DEVICE_PIPE_MTE2;
            sync.objectId = 7;
            Emit(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SYNC, &sync);
        }
        if (!failSync) {
            AclsanOperatorExecutionData completion{};
            completion.common.version = ACLSAN_API_VERSION;
            completion.common.size = sizeof(completion);
            completion.launchId = 1;
            Emit(ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &completion);
        }
        AclsanSynchronizeData sync{};
        sync.common.version = ACLSAN_API_VERSION;
        sync.common.size = sizeof(sync);
        sync.common.result = failSync ? 1 : 0;
        sync.common.correlationId = 1;
        Emit(ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END, &sync);
        Emit(ACLSAN_CB_DOMAIN_RESOURCE, ACLSAN_CBID_RESOURCE_MEMORY_FREE, &allocation);
        manager.Finalize();
    }
    client.join();
    close(listener);
    unsetenv(npucheck::ipc::UDS_NAME_ENV);
    unsetenv(npucheck::ipc::SESSION_ID_ENV);
    unsetenv(npucheck::ipc::CLI_PID_ENV);
    unsetenv(npucheck::ipc::HANDSHAKE_TIMEOUT_ENV);
    return result;
}
} // namespace

extern "C" aclError aclrtApiInjectionGetFunc(const char* name, aclrtApiFunc* origin, aclrtApiFunc*)
{
    if (std::string(name) != "aclrtSetOpExecuteTimeOut") {
        return ACL_ERROR_INVALID_PARAM;
    }
    *origin = timeoutApiAvailable ? reinterpret_cast<aclrtApiFunc>(&SetOpExecuteTimeout) : nullptr;
    return timeoutLookupStatus;
}

// Mock only the public sanitizer boundary; the CLI parser, UDS exchange,
// ToolManager, checkers and reporter all run their production implementations.
extern "C" AclsanStatus aclsanSubscribe(AclsanSubscriberHandle* handle, AclsanCallbackFunc cb, void* data)
{
    callback = cb;
    userdata = data;
    *handle = reinterpret_cast<AclsanSubscriberHandle>(0x1);
    return ACLSAN_STATUS_SUCCESS;
}
extern "C" AclsanStatus aclsanUnsubscribe(AclsanSubscriberHandle)
{
    callback = nullptr;
    return unsubscribeStatus;
}
extern "C" AclsanStatus aclsanSetLaunchFilter(AclsanSubscriberHandle handle, const AclsanLaunchFilterConfig* config)
{
    EXPECT_NE(handle, nullptr);
    EXPECT_NE(callback, nullptr);
    EXPECT_TRUE(enabled.empty());
    filterMode = config->matchMode;
    filterNames.clear();
    for (uint32_t index = 0; index < config->nameCount; ++index) {
        filterNames.emplace_back(config->names[index]);
    }
    return filterStatus;
}
extern "C" AclsanStatus aclsanUnsubscribeWithLaunchFilterStats(
    AclsanSubscriberHandle handle, AclsanLaunchFilterStats* stats)
{
    EXPECT_EQ(stats->version, ACLSAN_API_VERSION);
    EXPECT_EQ(stats->size, sizeof(*stats));
    if (stats->matchedFlags) {
        EXPECT_EQ(stats->matchedFlagsCapacity, filterNames.size());
        std::fill_n(stats->matchedFlags, stats->matchedFlagsCapacity, 0);
        if (unsupportedMatch) {
            stats->matchedFlags[0] = 1;
            stats->selectedLaunches = 1;
            stats->incomplete = 1;
        }
    }
    return aclsanUnsubscribe(handle);
}
extern "C" AclsanStatus aclsanEnableCallback(
    uint32_t, AclsanSubscriberHandle, AclsanCallbackDomain domain, AclsanCallbackId id)
{
    ++enableCalls;
    enabled.insert({domain, id});
    return ACLSAN_STATUS_SUCCESS;
}
extern "C" AclsanStatus aclsanGetDeviceCallStack(uint64_t, AclsanDeviceCallStack*)
{
    return ACLSAN_STATUS_ERROR_INVALID_STATE;
}

TEST(ToolManagerTest, SendsOneMatchFlagPerDistinctExactName)
{
    const auto result = RunSession({"npu-check", "-k", "a,b,a,c", "/bin/true"}, false, false);
    ASSERT_EQ(result.initialized, 0) << result.error;
    EXPECT_EQ(filterMode, ACLSAN_LAUNCH_MATCH_EXACT_LIST);
    EXPECT_EQ(filterNames, std::vector<std::string>({"a", "b", "c"}));
    EXPECT_EQ(result.matches, std::vector<uint8_t>({0, 0, 0}));
    EXPECT_TRUE(result.flags & npucheck::ipc::FLAG_SESSION_FILTER_EMPTY);
}

TEST(ToolManagerTest, PreservesNameMatchesWhenIsolationIsUnsupported)
{
    unsupportedMatch = true;
    const auto result =
        RunSession({"npu-check", "--tool", "racecheck", "-k", "op_mix_aic,sub,mul", "/bin/true"}, false, false);
    unsupportedMatch = false;
    ASSERT_TRUE(result.error.empty()) << result.error;
    EXPECT_EQ(result.matches, std::vector<uint8_t>({1, 0, 0}));
    EXPECT_TRUE(result.flags & npucheck::ipc::FLAG_SESSION_FILTER_FAILED);
    EXPECT_TRUE(result.flags & npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE);
    EXPECT_FALSE(result.flags & npucheck::ipc::FLAG_SESSION_FILTER_EMPTY);
}

TEST(ToolManagerTest, FailedFilterSetupRollsBackBeforeEnablingCallbacks)
{
    filterStatus = ACLSAN_STATUS_ERROR_OUT_OF_MEMORY;
    const auto result = RunSession({"npu-check", "-k", "target", "/bin/true"}, false, false);
    filterStatus = ACLSAN_STATUS_SUCCESS;
    EXPECT_EQ(result.initialized, 1);
    EXPECT_EQ(callback, nullptr);
    EXPECT_EQ(enableCalls, 0U);
}

TEST(ToolManagerTest, RegexWithCommaIsOneExpression)
{
    const auto result = RunSession({"npu-check", "-k", "regex:a{1,3}", "/bin/true"}, false, false);
    ASSERT_EQ(result.initialized, 0) << result.error;
    EXPECT_EQ(filterMode, ACLSAN_LAUNCH_MATCH_REGEX);
    EXPECT_EQ(filterNames, std::vector<std::string>({"a{1,3}"}));
    EXPECT_TRUE(result.matches.empty());
}

TEST(ToolManagerTest, ExplicitZeroSkipReportsEmptySelectionOnlyForFilteredSession)
{
    const auto filtered =
        RunSession({"npu-check", "--tool", "memcheck", "--tool", "synccheck", "-s", "0", "/bin/true"}, false, false);
    ASSERT_EQ(filtered.initialized, 0) << filtered.error;
    EXPECT_TRUE(filtered.flags & npucheck::ipc::FLAG_SESSION_FILTER_EMPTY);
    EXPECT_FALSE(filtered.flags & (npucheck::ipc::FLAG_HAS_ERRORS | npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE));
    const auto unfiltered = RunSession({"npu-check", "/bin/true"}, false, false);
    ASSERT_EQ(unfiltered.initialized, 0) << unfiltered.error;
    EXPECT_FALSE(unfiltered.flags & npucheck::ipc::FLAG_SESSION_FILTER_EMPTY);
}

TEST(ToolManagerTest, CombinedToolsReportBothAndSubscribeSharedCallbackOnce)
{
    const auto result = RunSession(
        {"npu-check", "--tool", "synccheck", "--tool", "memcheck", "--tool", "memcheck", "/bin/true"}, true, true);
    ASSERT_EQ(result.initialized, 0);
    ASSERT_TRUE(result.error.empty()) << result.error;
    EXPECT_EQ(enableCalls, 12U);
    EXPECT_EQ(enabled.size(), 12U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS}), 1U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC}), 1U);
    EXPECT_NE(result.text.find("tool=memcheck"), std::string::npos);
    EXPECT_NE(result.text.find("tool=synccheck"), std::string::npos);
    EXPECT_NE(result.text.find("status=complete"), std::string::npos);
    EXPECT_NE(result.text.find("Line information unavailable."), std::string::npos);
    EXPECT_EQ(result.text.find("api_status_"), std::string::npos);
    EXPECT_EQ(result.text.find("[CALL-STACK] pc="), std::string::npos);
    EXPECT_NE(result.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
}

TEST(ToolManagerTest, RacecheckConfigurationReachesGraphAndRejectsMalformedObservation)
{
    const auto session = RunSession({"npu-check", "--tool", "racecheck", "/bin/true"}, false, false);
    ASSERT_EQ(session.initialized, 0);
    ASSERT_TRUE(session.error.empty()) << session.error;
    EXPECT_EQ(enabled.size(), 13U);
    EXPECT_EQ(enableCalls, 13U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS}), 1U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC}), 1U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_UB_RACE_ACCESS}), 1U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_MEMORY, ACLSAN_CBID_MEMORY_WRITE_END}), 0U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_MEMORY, ACLSAN_CBID_MEMORY_TRANSFER_END}), 0U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_RESOURCE, ACLSAN_CBID_RESOURCE_MEMORY_ALLOC}), 1U);
    EXPECT_EQ(enabled.count({ACLSAN_CB_DOMAIN_RESOURCE, ACLSAN_CBID_RESOURCE_MEMORY_FREE}), 1U);
    EXPECT_NE(session.text.find("tool=racecheck"), std::string::npos);
    EXPECT_NE(session.text.find("malformed_callbacks=1"), std::string::npos);
    EXPECT_NE(session.text.find("status=incomplete"), std::string::npos);
    EXPECT_NE(session.text.find("analysis_complete=false"), std::string::npos);
    EXPECT_EQ(session.text.find("WARNING:[RACECHECK]"), std::string::npos);
}

TEST(ToolManagerTest, RacecheckGraphPublishesMemstateEvidenceThroughCliSession)
{
    const auto session =
        RunSession({"npu-check", "--tool", "racecheck", "/bin/true"}, false, false, false, false, false, true);
    ASSERT_EQ(session.initialized, 0);
    ASSERT_TRUE(session.error.empty()) << session.error;
    EXPECT_NE(session.text.find("WARNING:[RACECHECK]"), std::string::npos);
    EXPECT_NE(session.text.find("RAW"), std::string::npos);
    EXPECT_NE(session.text.find("analysis_complete=true"), std::string::npos);
    EXPECT_NE(session.text.find("malformed_callbacks=0"), std::string::npos);
    EXPECT_NE(session.text.find("raw=1"), std::string::npos);
    EXPECT_NE(session.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
}

TEST(ToolManagerTest, RacecheckDoesNotSuppressOtherToolsReports)
{
    const auto session =
        RunSession({"npu-check", "--tool", "racecheck", "--tool", "memcheck", "/bin/true"}, true, false);
    ASSERT_EQ(session.initialized, 0);
    ASSERT_TRUE(session.error.empty()) << session.error;
    EXPECT_EQ(enabled.size(), 15U);
    EXPECT_NE(session.text.find("MEMCHECK SUMMARY: 1 errors"), std::string::npos);
    EXPECT_NE(session.text.find("tool=racecheck"), std::string::npos);
    EXPECT_NE(session.text.find("analysis_complete=true"), std::string::npos);
    EXPECT_NE(session.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
}

TEST(ToolManagerTest, ThreeToolsReportIndependentlyAndShareCallbacks)
{
    const auto result = RunSession(
        {"npu-check", "--tool", "memcheck", "--tool", "synccheck", "--tool", "initcheck", "/bin/true"}, false, false,
        false, false, true);
    ASSERT_EQ(result.initialized, 0);
    ASSERT_TRUE(result.error.empty()) << result.error;
    const decltype(enabled) expected{
        {ACLSAN_CB_DOMAIN_RESOURCE, ACLSAN_CBID_RESOURCE_MEMORY_ALLOC},
        {ACLSAN_CB_DOMAIN_RESOURCE, ACLSAN_CBID_RESOURCE_MEMORY_FREE},
        {ACLSAN_CB_DOMAIN_MEMORY, ACLSAN_CBID_MEMORY_WRITE_END},
        {ACLSAN_CB_DOMAIN_MEMORY, ACLSAN_CBID_MEMORY_TRANSFER_END},
        {ACLSAN_CB_DOMAIN_MEMORY, ACLSAN_CBID_MEMORY_ASYNC_WRITE},
        {ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_EVENT},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SYNC},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_PIPE_BARRIER},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_STATE},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_VF},
        {ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_MEMORY_ACCESS},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC},
        {ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL},
        {ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END}};
    EXPECT_EQ(enabled, expected);
    EXPECT_EQ(enableCalls, expected.size());
    EXPECT_NE(result.text.find("tool=memcheck"), std::string::npos);
    EXPECT_NE(result.text.find("tool=synccheck"), std::string::npos);
    EXPECT_NE(result.text.find("tool=initcheck"), std::string::npos);
    EXPECT_NE(result.text.find("ERROR:[INITCHECK] Register mte2_source"), std::string::npos);
    EXPECT_EQ(result.flags & npucheck::ipc::FLAG_ANALYSIS_NOTICE, 0U);
    EXPECT_NE(result.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
}

TEST(ToolManagerTest, InitcheckDowngradesEarlierReportsWhenInitializationOrderIsUnknown)
{
    const auto session =
        RunSession({"npu-check", "--tool", "initcheck", "/bin/true"}, false, false, false, false, false, true, [] {
            AclsanLaunchData launch{};
            launch.common.version = ACLSAN_API_VERSION;
            launch.common.size = sizeof(launch);
            launch.launchId = 2;
            Emit(ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL, &launch);

            AclsanDeviceMemoryAccessData memory{};
            memory.header.version = ACLSAN_API_VERSION;
            memory.header.size = sizeof(memory);
            memory.header.launchId = launch.launchId;
            memory.header.instrExecId = 1;
            memory.header.flags = ACLSAN_DEVICE_EVENT_FLAG_EXACT;
            memory.instructionId = 72;
            memory.regDependencyMask0 = UINT64_C(1) << ACLSAN_DEVICE_REGISTER_MTE2_SOURCE;
            Emit(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_MEMORY_ACCESS, &memory);

            AclsanOperatorExecutionData completion{};
            completion.common.version = ACLSAN_API_VERSION;
            completion.common.size = sizeof(completion);
            completion.launchId = launch.launchId;
            Emit(ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &completion);
        });
    ASSERT_EQ(session.initialized, 0);
    ASSERT_TRUE(session.error.empty()) << session.error;
    ASSERT_NE(session.text.find("unordered_initialization=1"), std::string::npos) << session.text;
    EXPECT_NE(session.text.find("WARNING:[INITCHECK] Register mte2_source"), std::string::npos);
    EXPECT_EQ(session.text.find("ERROR:[INITCHECK]"), std::string::npos);
    EXPECT_NE(session.text.find("INITCHECK SUMMARY: 0 errors, 1 warnings"), std::string::npos);
    EXPECT_NE(session.text.find("ERROR SUMMARY: 0 errors"), std::string::npos);
    EXPECT_NE(session.text.find("tool=initcheck errors=0 warnings=1 analysis_complete=false"), std::string::npos);
    const std::string expectedNotice =
        "npu_check WARNING: Initcheck analysis is incomplete because it could not determine the order of memory "
        "reads and writes. Results may be inaccurate. "
        "Rerun with \"--tool racecheck\" to check for data races.\n";
    const auto noticePos = session.text.find(expectedNotice);
    ASSERT_NE(noticePos, std::string::npos);
    EXPECT_EQ(session.text.find(expectedNotice, noticePos + expectedNotice.size()), std::string::npos);
    EXPECT_EQ(
        session.text.find("Could not determine whether an initialization write precedes its read."), std::string::npos);
    EXPECT_EQ(session.text.find("Initcheck analysis incomplete."), std::string::npos);
    EXPECT_EQ(session.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
    EXPECT_NE(session.flags & npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE, 0U);
    EXPECT_NE(session.flags & npucheck::ipc::FLAG_ANALYSIS_NOTICE, 0U);
}

TEST(ToolManagerTest, ErrorFlagAggregatesEitherTool)
{
    for (auto errors : {std::pair{false, false}, std::pair{true, false}, std::pair{false, true}}) {
        const auto result = RunSession(
            {"npu-check", "--tool", "memcheck", "--tool", "synccheck", "/bin/true"}, errors.first, errors.second);
        ASSERT_EQ(result.initialized, 0);
        ASSERT_TRUE(result.error.empty()) << result.error;
        EXPECT_EQ((result.flags & npucheck::ipc::FLAG_HAS_ERRORS) != 0, errors.first || errors.second);
        EXPECT_NE(result.text.find("status=complete"), std::string::npos);
    }
}

TEST(ToolManagerTest, SingleCheckerAndFailedSyncRetainIndependentState)
{
    const auto single = RunSession({"npu-check", "--tool", "synccheck", "/bin/true"}, true, true);
    ASSERT_TRUE(single.error.empty()) << single.error;
    EXPECT_EQ(enableCalls, 5U);
    EXPECT_EQ(single.text.find("tool=memcheck"), std::string::npos);
    EXPECT_NE(single.text.find("tool=synccheck"), std::string::npos);
    const auto incomplete =
        RunSession({"npu-check", "--tool", "memcheck", "--tool", "synccheck", "/bin/true"}, true, true, true);
    ASSERT_TRUE(incomplete.error.empty()) << incomplete.error;
    EXPECT_NE(incomplete.text.find("status=incomplete"), std::string::npos);
    EXPECT_NE(incomplete.text.find("pending_device_operations=0"), std::string::npos);
    EXPECT_NE(incomplete.text.find("failed_synchronizations=1"), std::string::npos);
    EXPECT_NE(incomplete.text.find("unconfirmed_launches=true"), std::string::npos);
    EXPECT_EQ(incomplete.text.find("ERROR:[MEMCHECK]"), std::string::npos);
    EXPECT_NE(incomplete.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
    EXPECT_NE(incomplete.flags & npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE, 0U);
}

TEST(ToolManagerTest, NullCallbackIsCountedOnceAndDoesNotReachCheckers)
{
    const auto session =
        RunSession({"npu-check", "--tool", "memcheck", "--tool", "synccheck", "/bin/true"}, false, false, false, true);
    ASSERT_TRUE(session.error.empty()) << session.error;
    EXPECT_NE(session.text.find("malformed_callbacks=0 framework_errors=1"), std::string::npos);
    EXPECT_NE(session.text.find("status=incomplete"), std::string::npos);
    EXPECT_NE(session.text.find("pending_device_operations=0"), std::string::npos);
    EXPECT_EQ(session.flags & npucheck::ipc::FLAG_HAS_ERRORS, 0U);
    EXPECT_NE(session.flags & npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE, 0U);
}

TEST(ToolManagerTest, UnsubscribeFailureMarksFinalResultIncomplete)
{
    unsubscribeStatus = ACLSAN_STATUS_ERROR_INTERNAL;
    const auto session = RunSession({"npu-check", "--tool", "memcheck", "/bin/true"}, false, false);
    unsubscribeStatus = ACLSAN_STATUS_SUCCESS;

    ASSERT_TRUE(session.error.empty()) << session.error;
    const auto status = session.text.find("status=incomplete");
    ASSERT_NE(status, std::string::npos);
    EXPECT_NE(session.text.find("analysis_complete=false", status), std::string::npos);
    EXPECT_NE(session.flags & npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE, 0U);
}

TEST(ToolManagerTest, BishengFailureMarksSummaryOnlyWhenThereAreNoDiagnostics)
{
    const auto reportBishengFailure = [] {
        const AclsanCallbackCommonData failure{
            ACLSAN_API_VERSION, sizeof(AclsanCallbackCommonData), nullptr, ACL_ERROR_FAILURE, 0U};
        callback(userdata, ACLSAN_CB_DOMAIN_ERROR, ACLSAN_CBID_ERROR_BISHENG_INSTRUMENTATION_FAILED, &failure);
    };
    for (bool memoryError : {false, true}) {
        const auto session = RunSession(
            {"npu-check", "--tool", "memcheck", "/bin/true"}, memoryError, false, false, false, false, false,
            reportBishengFailure);
        ASSERT_TRUE(session.error.empty()) << session.error;
        EXPECT_NE(session.flags & npucheck::ipc::FLAG_INSTRUMENTATION_FAILED, 0U);
        EXPECT_NE(session.flags & npucheck::ipc::FLAG_ANALYSIS_INCOMPLETE, 0U);
        EXPECT_EQ((session.flags & npucheck::ipc::FLAG_HAS_ERRORS) != 0U, memoryError);
        EXPECT_EQ((session.flags & npucheck::ipc::FLAG_SUMMARY_ONLY) != 0U, !memoryError);
        EXPECT_NE(session.text.find("===== NPU-CHECK SUMMARY ====="), std::string::npos);
    }
}

TEST(ToolManagerTest, AppliesConfiguredTimeoutBeforeEveryLaunch)
{
    timeoutValues.clear();
    timeoutLookupStatus = ACL_SUCCESS;
    timeoutSetStatus = ACL_SUCCESS;
    timeoutApiAvailable = true;
    const auto session =
        RunSession({"npu-check", "--deadlock-timeout", "5", "/bin/true"}, false, false, false, false, false, false, [] {
            for (uint64_t id : {1U, 2U}) {
                AclsanLaunchData launch{};
                launch.common.version = ACLSAN_API_VERSION;
                launch.common.size = sizeof(launch);
                launch.launchId = id;
                Emit(ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL_BEFORE, &launch);
                EXPECT_EQ(launch.common.result, ACL_SUCCESS);
            }
        });
    ASSERT_EQ(session.initialized, 0);
    ASSERT_TRUE(session.error.empty()) << session.error;
    EXPECT_EQ(timeoutValues, (std::vector<uint32_t>{5, 5}));
}

TEST(ToolManagerTest, TimeoutSetupAndLookupFailuresLeaveLaunchResultUnchanged)
{
    for (int scenario = 0; scenario < 3; ++scenario) {
        timeoutValues.clear();
        timeoutLookupStatus = scenario == 0 ? ACL_ERROR_INVALID_PARAM : ACL_SUCCESS;
        timeoutApiAvailable = scenario != 1;
        timeoutSetStatus = ACL_ERROR_RT_FEATURE_NOT_SUPPORT;
        const auto session = RunSession(
            {"npu-check", "--deadlock-timeout", "5", "/bin/true"}, false, false, false, false, false, false, [&] {
                AclsanLaunchData launch{};
                launch.common.version = ACLSAN_API_VERSION;
                launch.common.size = sizeof(launch);
                Emit(ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL_BEFORE, &launch);
                EXPECT_EQ(launch.common.result, ACL_SUCCESS);
            });
        ASSERT_EQ(session.initialized, 0);
        ASSERT_TRUE(session.error.empty()) << session.error;
        EXPECT_EQ(timeoutValues.size(), scenario == 2 ? 1U : 0U);
    }
}

TEST(ToolManagerTest, StreamSyncTimeoutStillAllowsFinalResult)
{
    ::testing::GTEST_FLAG(death_test_style) = "threadsafe";
    EXPECT_EXIT(
        {
            const auto session = RunSession(
                {"npu-check", "--tool", "synccheck", "--deadlock-timeout", "5", "/bin/true"}, false, false, false,
                false, false, false, [] {
                    AclsanSynchronizeData sync{};
                    sync.common.version = ACLSAN_API_VERSION;
                    sync.common.size = sizeof(sync);
                    sync.common.result = ACL_ERROR_RT_STREAM_SYNC_TIMEOUT;
                    Emit(ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END, &sync);
                });
            _exit(session.initialized == 0 && session.error.empty() && !session.text.empty() ? 0 : 1);
        },
        testing::ExitedWithCode(0), "");
}

TEST(ToolManagerTest, SimtUbEventsOnlyReachMemcheckAndRequireRegisteredLaunches)
{
    const std::vector<std::string> args{"npu-check", "--tool", "memcheck", "--tool", "racecheck", "/bin/true"};
    for (int scenario = 0; scenario < 4; ++scenario) {
        const bool invalid = (scenario & 1) != 0;
        const bool orphan = (scenario & 2) != 0;
        const auto session = RunSession(args, false, false, false, false, false, false, [&] {
            AclsanLaunchData launch{};
            launch.common.version = ACLSAN_API_VERSION;
            launch.common.size = sizeof(launch);
            launch.launchId = 2;
            if (!orphan) {
                Emit(ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL, &launch);
            }
            AclsanSimtUbMemoryAccessData access{};
            access.header.version = ACLSAN_API_VERSION;
            access.header.size = sizeof(access);
            access.header.launchId = launch.launchId;
            access.header.instrExecId = 2;
            access.header.pc = 0x321;
            access.header.flags = ACLSAN_DEVICE_EVENT_FLAG_EXACT | ACLSAN_DEVICE_EVENT_FLAG_SIMT_UB;
            access.memorySpace = ACLSAN_DEVICE_MEMORY_SPACE_UB;
            access.accessMode = ACLSAN_DEVICE_MEMORY_ACCESS_WRITE;
            access.address = invalid ? 0x15080 : 0x3000;
            access.layoutKind = ACLSAN_MEM_LAYOUT_RANGE;
            access.layout.range.bytes = 4;
            access.simt.blockDimX = access.simt.blockDimY = access.simt.blockDimZ = 1;
            access.simt.validFlags =
                ACLSAN_SIMT_CONTEXT_THREAD | ACLSAN_SIMT_CONTEXT_BLOCK_DIM | ACLSAN_SIMT_CONTEXT_ADDRESS;
            access.ubLayout = {0x40000, {{0, 0x3000}, {0x3000, 0x13080}, {0x13080, 0x15080}, {0x20000, 0x40000}}, 1, 0};
            Emit(ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS, &access);
            AclsanOperatorExecutionData completion{};
            completion.common.version = ACLSAN_API_VERSION;
            completion.common.size = sizeof(completion);
            completion.launchId = launch.launchId;
            if (!orphan) {
                Emit(ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &completion);
            }
        });
        ASSERT_EQ(session.initialized, 0);
        ASSERT_TRUE(session.error.empty()) << session.error;
        EXPECT_NE(session.text.find(orphan ? "analysis_complete=false" : "analysis_complete=true"), std::string::npos)
            << session.text;
        EXPECT_EQ(session.text.find("owner_mapping_unknown"), std::string::npos);
        EXPECT_EQ(session.text.find("SIMT thread: 0") != std::string::npos, invalid);
    }
}

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_TOOL_MANAGER_TOOL_MANAGER_H
#define NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_TOOL_MANAGER_TOOL_MANAGER_H

#include "acl_san/aclsan_api.h"
#include "acl_san/aclsan_cbdata_operator.h"
#include "acl_san/aclsan_cbdata_synchronize.h"
#include "checker/checker.h"
#include "diagnostic/report_renderer.h"
#include "diagnostic/report_buffer.h"
#include "ipc/uds_server.h"
#include "wire_protocol.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace npucheck {

class ToolManager {
public:
    ToolManager() = default;
    ~ToolManager() noexcept;
    ToolManager(const ToolManager&) = delete;
    ToolManager& operator=(const ToolManager&) = delete;

    int Initialize();
    void Finalize();
    bool IsInitialized() const;

private:
    friend struct ToolManagerTestAccess;
    class ActiveCallbackGuard {
    public:
        explicit ActiveCallbackGuard(ToolManager& service) noexcept : service_(service) {}
        ~ActiveCallbackGuard() noexcept;
        ActiveCallbackGuard(const ActiveCallbackGuard&) = delete;
        ActiveCallbackGuard& operator=(const ActiveCallbackGuard&) = delete;

    private:
        ToolManager& service_;
    };

    static void Callback(
        void* userdata, AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata) noexcept;
    void OnCallback(AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata);
    void OnCallbackException(const char* reason) noexcept;
    bool EnterCallback(AclsanCallbackDomain domain);
    void LeaveCallback();
    void QueueSynchronization(const void* cbdata) noexcept;
    void DrainSynchronizations(CheckerReportList& reports);
    void WaitForSynchronizationAnalysis(const void* cbdata);
    void CountDeviceCallbackLocked(AclsanCallbackId cbid, const void* cbdata);
    bool ProcessCallbackLocked(
        AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata, CheckerReportList& reports,
        bool* launchIncomplete = nullptr);
    void NotifyCheckersLocked(
        AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata, CheckerReportList& reports);
    struct LaunchCompletion {
        uint64_t id;
        void* stream;
        uint32_t deviceId;
        std::map<ReportTool, bool> checks;
        std::string initcheckUncertainty;
        std::string failureReason;
        bool internalFailure = false;
        std::map<ReportTool, std::string> checkerFailures;
        std::map<ReportTool, std::set<std::string>> reasons{};
    };
    void CompleteOperatorLocked(
        const AclsanOperatorExecutionData& event, CheckerReportList& reports,
        std::vector<LaunchCompletion>& completions);
    void CollectVerdicts(LaunchCompletion& completion);
    void ReleasePendingVerdict(std::vector<LaunchCompletion>& completions);
    std::map<uint64_t, LaunchCompletion> pendingVerdicts_;
    void WaitForVerdicts(std::unique_lock<std::mutex>& lock, const AclsanSynchronizeData& sync, bool reset);
    void DrainOperatorExecutions(CheckerReportList& reports, std::vector<LaunchCompletion>& completions);
    bool DeferOperatorCompletionLocked(AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata);
    void FinalizeCheckers();
    bool RenderSessionReport(std::string& analysisNotice, bool& hasDiagnosticRecords);
    ipc::ReportStatus BuildSessionStatus(AclsanStatus unsubscribeStatus, bool& hasFrameworkDiagnostics);
    void AppendFrameworkErrors(std::ostream& report);
    bool FinalizeSessionReport(
        AclsanStatus unsubscribeStatus, bool filterEmpty, bool filterFailed, std::vector<uint8_t> kernelMatches);
    void HandleLaunchLifecycleCallback(AclsanCallbackId cbid, const AclsanCallbackCommonData& error);
    void HandleErrorCallback(AclsanCallbackId cbid, const AclsanCallbackCommonData& common);
    uint64_t PublishCommonLaunch(
        uint64_t launchId, std::optional<bool> complete, const std::string& reason, bool internalFailure);
    void PublishFailedLaunch(uint64_t launchId, const char* reason);
    static void SetLaunchTimeout(uint32_t timeoutSeconds);
    bool ConfigureSanitizer(std::string& error);
    bool ConfigureLaunchFilter(bool allowSingleSide, std::string& error);
    bool EnableCallbacks(std::string& error);
    void RollbackSanitizer();
    static void LogHandshakeFailure(const std::string& reason) noexcept;
    std::string KernelLine(uint64_t launchId) const;
    void StoreReportsLocked(CheckerReportList& reports);
    uint64_t PublishCheckerReport(
        uint64_t launchId, ReportTool tool, const ToolSummary& counts, std::string diagnostics,
        const LaunchCompletion& completion);
    bool PublishReports(
        uint64_t launchId, const std::vector<ReportRecord>& records, const ReportTemplateOverrides& templates,
        uint64_t& ticket, const LaunchCompletion& completion);
    void PublishLaunchReportsLocked(const std::vector<LaunchCompletion>& completions);
    void LogMalformed(AclsanCallbackDomain domain, AclsanCallbackId cbid, const char* reason);
    void LogCallback(AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata);
    std::string BuildToolNames() const;
    std::string BuildAndLogSummaryMessage() const;
    // 本次检查是否检出问题，对应 Result 末帧的 FLAG_HAS_ERRORS。
    bool HasDetectedErrors() const;

    mutable std::mutex lifecycleMutex_;
    std::mutex callbackMutex_;
    std::condition_variable callbacksDrained_;
    mutable std::mutex stateMutex_;
    std::condition_variable launchAnalysisFinished_;
    struct DeferredSynchronization {
        AclsanStreamSyncData data;
        std::thread::id thread;
    };
    std::mutex synchronizationMutex_;
    std::vector<DeferredSynchronization> synchronizations_;
    std::vector<AclsanOperatorExecutionData> deferredOperators_;
    std::atomic<bool> synchronizationLost_{false};
    uint64_t activeCallbacks_ = 0;
    bool stopping_ = false;
    bool callbacksClosed_ = false;
    bool initialized_ = false;
    bool subscribed_ = false;
    bool bishengInstrumentationFailed_ = false;
    bool reportDeliveryFailed_ = false;

    // 本次会话启用的工具及其子选项，按 toolId 升序。多个工具可以同时启用。
    npucheck::ipc::ConfigureRequest configure_{};
    std::vector<uint8_t> kernelMatches_;
    // 工作目录：probe 缓存的落点，由环境变量传入（Configure 只承载
    // 工具与子选项，不承载路径）。
    std::string workDir_;
    ipc::UdsServer server_{};
    // 权威报告的聚合缓冲。Finalize 一次性写入已渲染的完整 bundle 后取走发出。
    diagnostic::ReportBuffer report_{};
    std::unordered_map<uint64_t, std::string> kernelNames_;
    std::vector<ReportRecord> sessionRecords_;
    std::unordered_map<uint64_t, std::vector<ReportRecord>> launchRecords_;
    std::unordered_map<uint64_t, std::map<ReportTool, std::string>> checkerFailures_;
    struct LaunchDelivery {
        void* stream;
        uint32_t deviceId;
        uint64_t ticket;
        bool failed;
    };
    std::map<uint64_t, LaunchDelivery> completedLaunches_;
    AclsanSubscriberHandle subscriber_ = nullptr;
    std::shared_ptr<MemoryAnalysis> memoryAnalysis_;
    std::vector<std::unique_ptr<Checker>> checkers_;
    std::atomic<uint64_t> callbackCount_{0};
    uint64_t deviceOperations_ = 0;
    uint64_t memoryEvents_ = 0;
    uint64_t syncEvents_ = 0;
    uint64_t simdVfMemEvents_ = 0;
    uint64_t simdVfSyncEvents_ = 0;
    uint64_t simtVfMemEvents_ = 0;
    uint64_t malformedCallbacks_ = 0;
    uint64_t frameworkErrors_ = 0;
    std::vector<std::string> frameworkErrorReasons_;
};

} // namespace npucheck

#endif // NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_TOOL_MANAGER_TOOL_MANAGER_H

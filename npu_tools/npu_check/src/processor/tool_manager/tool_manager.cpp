/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "diagnostic/report/report_summary.h"
#include "tool_manager/tool_manager.h"
#include "wire_protocol.h"
#include <sstream>
#include <unistd.h>
#include "checker/memory_analysis.h"
#include "acl_san/aclsan_cbdata_common.h"
#include "aclsan_simt_ub_access.h"

#include "diagnostic/report/report_assembler.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <cstdlib>
#include "npu_tool_log.h"
#include <memory>
#include <sstream>
#include <unistd.h>
#include "acl/acl_rt.h"

namespace npucheck {
namespace {

constexpr size_t MAX_DEFERRED_SYNCHRONIZATIONS = SIZE_MAX;
constexpr size_t MAX_DEFERRED_OPERATORS = SIZE_MAX;

uint64_t CallbackLaunchId(AclsanCallbackDomain domain, const void* data)
{
    if (domain == ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION) {
        const auto& header = *static_cast<const AclsanDeviceEventHeader*>(data);
        return header.version == ACLSAN_API_VERSION && header.size >= sizeof(header) ? header.launchId : 0;
    }
    const auto& common = *static_cast<const AclsanCallbackCommonData*>(data);
    if (common.version != ACLSAN_API_VERSION) {
        return 0;
    }
    if (domain == ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION && common.size >= sizeof(AclsanOperatorExecutionData)) {
        return static_cast<const AclsanOperatorExecutionData*>(data)->launchId;
    }
    if (domain == ACLSAN_CB_DOMAIN_LAUNCH && common.size >= sizeof(AclsanLaunchData)) {
        return static_cast<const AclsanLaunchData*>(data)->launchId;
    }
    return 0;
}

std::string StatusMessage(const char* operation, AclsanStatus status)
{
    std::ostringstream output;
    output << operation << " failed with AclsanStatus=" << static_cast<int>(status);
    return output.str();
}

} // namespace

ToolManager::~ToolManager() noexcept
{
    try {
        Finalize();
    } catch (...) {
        // Destruction runs at process exit and must not cross the C injection boundary.
        return;
    }
}

ToolManager::ActiveCallbackGuard::~ActiveCallbackGuard() noexcept { service_.LeaveCallback(); }

int ToolManager::Initialize()
{
    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
    if (initialized_) {
        return 0;
    }

    {
        std::lock_guard<std::mutex> callbackLock(callbackMutex_);
        stopping_ = false;
        callbacksClosed_ = false;
    }
    std::string error;
    if (!server_.StartAndHandshake(configure_, error)) {
        LogHandshakeFailure(error);
        server_.Shutdown();
        return 1;
    }
    const char* workDir = std::getenv(npucheck::ipc::WORK_DIR_ENV);
    workDir_ = workDir != nullptr ? workDir : "";
    ASCTOOL_INFO(
        "UDS handshake completed session=%llu negotiated_minor=%u",
        static_cast<unsigned long long>(server_.SessionId()), static_cast<unsigned>(server_.NegotiatedMinor()));
    std::ostringstream configMessage;
    for (const auto toolId : configure_.tools) {
        configMessage << " tool=" << npucheck::ipc::ToolName(toolId);
    }
    ASCTOOL_INFO(
        "tool configuration work_dir=%s tool_count=%zu%s", workDir_.c_str(), configure_.tools.size(),
        configMessage.str().c_str());
    if (!ConfigureSanitizer(error)) {
        ASCTOOL_ERROR("sanitizer initialization failed: %s", error.c_str());
        server_.SendInitializationError(
            npucheck::ipc::ErrorDomain::CONFIGURATION, npucheck::ipc::error_code::TOOL_INITIALIZATION_FAILED, error);
        RollbackSanitizer();
        server_.Shutdown();
        return 1;
    }
    // Ready 不带 payload，会话细节只写 plog。
    ASCTOOL_INFO(
        "session=%llu api_version=%u tools=%s work_dir=%s", static_cast<unsigned long long>(server_.SessionId()),
        static_cast<unsigned>(ACLSAN_API_VERSION), BuildToolNames().c_str(), workDir_.c_str());
    if (!server_.SendReady(error)) {
        ASCTOOL_ERROR("failed to send UDS ready notification: %s", error.c_str());
        RollbackSanitizer();
        server_.Shutdown();
        return 1;
    }
    initialized_ = true;
    ASCTOOL_INFO("npu_check initialization completed");
    return 0;
}

void ToolManager::LogHandshakeFailure(const std::string& reason) noexcept
{
    try {
        ASCTOOL_ERROR("UDS handshake failed: %s", reason.c_str());
    } catch (...) {
        return;
    }
}

bool ToolManager::ConfigureSanitizer(std::string& error)
{
    if (configure_.tools.empty()) {
        error = "configure enabled no tool";
        return false;
    }
    deviceOperations_ = 0;
    memoryEvents_ = 0;
    syncEvents_ = 0;
    simdVfMemEvents_ = 0;
    simdVfSyncEvents_ = 0;
    simtVfMemEvents_ = 0;
    const bool checkHostAccesses =
        std::find(configure_.tools.begin(), configure_.tools.end(), npucheck::ipc::ToolId::MEMCHECK) !=
        configure_.tools.end();
    memoryAnalysis_ = std::make_shared<MemoryAnalysis>(true, race::Limits{}, checkHostAccesses);
    for (const auto toolId : configure_.tools) {
        auto checker = CreateChecker(toolId, memoryAnalysis_);
        if (!checker) {
            error = std::string("unsupported tool '") + npucheck::ipc::ToolName(toolId) + "'";
            return false;
        }
        checkers_.push_back(std::move(checker));
    }
    AclsanStatus status = aclsanSubscribe(&subscriber_, &ToolManager::Callback, this);
    if (status != ACLSAN_STATUS_SUCCESS) {
        error = StatusMessage("aclsanSubscribe", status);
        return false;
    }
    subscribed_ = true;
    ASCTOOL_INFO("sanitizer callback subscriber registered");
    return ConfigureLaunchFilter(configure_.tools.size() == 1 && checkHostAccesses, error) && EnableCallbacks(error);
}

bool ToolManager::ConfigureLaunchFilter(bool allowSingleSide, std::string& error)
{
    const auto& filter = configure_.filter;
    kernelMatches_.clear();
    if (!filter.Enabled()) {
        return true;
    }
    AclsanLaunchFilterConfig config{};
    config.version = ACLSAN_API_VERSION;
    config.size = sizeof(config);
    config.matchMode = ACLSAN_LAUNCH_MATCH_ANY;
    config.flags = allowSingleSide ? ACLSAN_LAUNCH_FILTER_FLAG_ALLOW_SINGLE_SIDE : ACLSAN_LAUNCH_FILTER_FLAG_NONE;
    config.skip = filter.skip.value_or(0);
    config.count = filter.count.value_or(0);
    std::vector<std::string> names;
    std::vector<const char*> pointers;
    if (filter.name && filter.name->compare(0, 6, "regex:") == 0) {
        config.matchMode = ACLSAN_LAUNCH_MATCH_REGEX;
        pointers.push_back(filter.name->c_str() + 6);
    } else if (filter.name) {
        config.matchMode = ACLSAN_LAUNCH_MATCH_EXACT_LIST;
        names = ipc::SplitKernelNames(*filter.name);
        for (const auto& name : names) {
            pointers.push_back(name.c_str());
        }
        if (filter.HasList()) {
            kernelMatches_.resize(names.size());
        }
    }
    config.names = pointers.empty() ? nullptr : pointers.data();
    config.nameCount = static_cast<uint32_t>(pointers.size());
    const auto status = aclsanSetLaunchFilter(subscriber_, &config);
    if (status != ACLSAN_STATUS_SUCCESS) {
        error = StatusMessage("aclsanSetLaunchFilter", status);
        return false;
    }
    return true;
}

bool ToolManager::EnableCallbacks(std::string& error)
{
    auto required = RequiredCallbacks(checkers_);
    if (configure_.opExecuteTimeoutSec.has_value()) {
        required.emplace_back(ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL_BEFORE);
    }

    for (const auto& [domain, cbid] : required) {
        const AclsanStatus status = aclsanEnableCallback(1, subscriber_, domain, cbid);
        if (status != ACLSAN_STATUS_SUCCESS) {
            // 旧注入库没有完成事件时保留兼容，但不能将未完成的 launch 标为完整。
            const bool optionalBoundary =
                domain == ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION && cbid == ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE;
            if (optionalBoundary) {
                ASCTOOL_WARNING(
                    "acl_san operator completion callback unavailable; pending launches will remain incomplete: "
                    "domain=%u cbid=%u status=%u",
                    static_cast<unsigned>(domain), static_cast<unsigned>(cbid), static_cast<unsigned>(status));
                continue;
            }
            error = StatusMessage("aclsanEnableCallback", status);
            return false;
        }
        ASCTOOL_DEBUG("callback enabled domain=%u cbid=%u", static_cast<unsigned>(domain), static_cast<unsigned>(cbid));
    }
    return true;
}

void ToolManager::RollbackSanitizer()
{
    {
        std::lock_guard<std::mutex> callbackLock(callbackMutex_);
        stopping_ = true;
    }
    if (subscribed_) {
        (void)aclsanUnsubscribe(subscriber_);
        subscribed_ = false;
        subscriber_ = nullptr;
    }
    {
        std::unique_lock<std::mutex> callbackLock(callbackMutex_);
        callbacksDrained_.wait(callbackLock, [this] { return activeCallbacks_ == 0; });
        callbacksClosed_ = true;
    }
    checkers_.clear();
    memoryAnalysis_.reset();
}

void ToolManager::FinalizeCheckers()
{
    CheckerReportList finalReports;
    std::vector<LaunchCompletion> completions;
    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        DrainSynchronizations(finalReports);
        DrainOperatorExecutions(finalReports, completions);
        if (!deferredOperators_.empty()) {
            ++frameworkErrors_;
            ASCTOOL_ERROR("operator completion dependencies unresolved: count=%zu", deferredOperators_.size());
            deferredOperators_.clear();
        }
        for (auto& checker : checkers_) {
            try {
                checker->Finalize(finalReports);
            } catch (...) {
                ++frameworkErrors_;
            }
        }
        ReleasePendingVerdict(completions);
        StoreReportsLocked(finalReports);
        PublishLaunchReportsLocked(completions);
    }
}

bool ToolManager::RenderSessionReport(std::string& analysisNotice, bool& hasDiagnosticRecords)
{
    std::vector<npucheck::ReportRecord> reportRecords;
    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        reportRecords.swap(sessionRecords_);
        for (auto& entry : launchRecords_) {
            for (auto& record : entry.second) {
                reportRecords.push_back(std::move(record));
            }
        }
        for (auto& checker : checkers_) {
            analysisNotice += checker->FinalizeReport(reportRecords);
        }
    }
    npucheck::ReportTemplateOverrides templates;
    for (const auto toolId : configure_.tools) {
        if (toolId != npucheck::ipc::ToolId::INITCHECK && toolId != npucheck::ipc::ToolId::RACECHECK) {
            continue;
        }
        const bool init = toolId == npucheck::ipc::ToolId::INITCHECK;
        const npucheck::ReportTemplateKey key{
            init ? npucheck::ReportTool::INITCHECK : npucheck::ReportTool::RACECHECK, "ambiguous_cross_core_pairing"};
        templates[key].text = "========= {{Severity}}:[{{checker}}] Cross-core SET/WAIT pairing is ambiguous for flag "
                              "{{flag}}. Notification order cannot be determined. {{sites}}";
        for (const auto& sites : memoryAnalysis_->Ambiguities()) {
            reportRecords.push_back(
                {key,
                 npucheck::ReportSeverity::WARNING,
                 {{"Severity", "WARNING"},
                  {"checker", init ? "INITCHECK" : "RACECHECK"},
                  {"flag", std::to_string(sites.flag)},
                  {"sites", sites.locations}},
                 {}});
        }
    }
    hasDiagnosticRecords = !reportRecords.empty();
    uint64_t ticket = 0;
    return PublishReports(0, reportRecords, templates, ticket, {});
}

void ToolManager::Finalize()
{
    std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
    if (!initialized_ && !subscribed_) {
        return;
    }
    AclsanStatus unsubscribeStatus = ACLSAN_STATUS_SUCCESS;
    AclsanLaunchFilterStats stats{
        ACLSAN_API_VERSION,
        sizeof(stats),
        0,
        kernelMatches_.empty() ? nullptr : kernelMatches_.data(),
        static_cast<uint32_t>(kernelMatches_.size()),
        0};
    const bool filtered = subscribed_ && configure_.filter.Enabled();
    if (subscribed_) {
        unsubscribeStatus =
            filtered ? aclsanUnsubscribeWithLaunchFilterStats(subscriber_, &stats) : aclsanUnsubscribe(subscriber_);
        if (filtered && (unsubscribeStatus == ACLSAN_STATUS_ERROR_INVALID_PARAMETER ||
                         unsubscribeStatus == ACLSAN_STATUS_ERROR_VERSION_MISMATCH ||
                         unsubscribeStatus == ACLSAN_STATUS_ERROR_INVALID_STATE)) {
            (void)aclsanUnsubscribe(subscriber_);
        }
        subscribed_ = false;
        subscriber_ = nullptr;
    }
    {
        std::unique_lock<std::mutex> callbackLock(callbackMutex_);
        stopping_ = true;
        callbacksDrained_.wait(callbackLock, [this] { return activeCallbacks_ == 0; });
        callbacksClosed_ = true;
    }

    bool filterEmpty = false;
    bool filterFailed = false;
    if (filtered) {
        if (unsubscribeStatus != ACLSAN_STATUS_SUCCESS || stats.incomplete != 0) {
            filterFailed = true;
            if (unsubscribeStatus != ACLSAN_STATUS_SUCCESS) {
                kernelMatches_.clear();
            }
            ++frameworkErrors_;
            frameworkErrorReasons_.emplace_back("kernel_filter_incomplete");
        } else {
            filterEmpty = stats.selectedLaunches == 0;
        }
    }
    bool reportAvailable = false;
    try {
        FinalizeCheckers();
        reportAvailable =
            FinalizeSessionReport(unsubscribeStatus, filterEmpty, filterFailed, std::move(kernelMatches_));
    } catch (const std::exception& error) {
        ASCTOOL_ERROR("failed to finalize the session report: %s", error.what());
    } catch (...) {
        ASCTOOL_ERROR("failed to finalize the session report");
    }
    if (!reportAvailable) {
        server_.SendError(
            npucheck::ipc::ErrorDomain::INTERNAL, npucheck::ipc::error_code::REPORT_UNAVAILABLE,
            "npu_check cannot produce the session report");
    }
    server_.Shutdown();
    checkers_.clear();
    memoryAnalysis_.reset();
    initialized_ = false;
}

ipc::ReportStatus ToolManager::BuildSessionStatus(AclsanStatus unsubscribeStatus, bool& hasFrameworkDiagnostics)
{
    // 多工具时取"全部工具都分析完整"，任一工具留有在途或被丢弃的事件，整份报告就
    // 不能声称完整 —— 这里必须是与，不是二选一。
    ipc::ReportStatus status;
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    status.instrumentationFailed = bishengInstrumentationFailed_;
    status.reportDeliveryFailed = reportDeliveryFailed_;
    hasFrameworkDiagnostics = malformedCallbacks_ != 0 || frameworkErrors_ != 0;
    const bool toolsComplete = std::all_of(
        checkers_.begin(), checkers_.end(), [](const auto& checker) { return checker->AnalysisComplete(); });
    status.analysisComplete = unsubscribeStatus == ACLSAN_STATUS_SUCCESS && toolsComplete &&
                              memoryAnalysis_->Complete() && !hasFrameworkDiagnostics && !status.instrumentationFailed;
    return status;
}

void ToolManager::AppendFrameworkErrors(std::ostream& report)
{
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    for (const auto& reason : frameworkErrorReasons_) {
        report << "framework error: " << reason << '\n';
    }
}

bool ToolManager::FinalizeSessionReport(
    AclsanStatus unsubscribeStatus, bool filterEmpty, bool filterFailed, std::vector<uint8_t> kernelMatches)
{
    std::string analysisNotice;
    bool hasDiagnosticRecords = false;
    if (!RenderSessionReport(analysisNotice, hasDiagnosticRecords) || report_.Failed()) {
        return false;
    }

    server_.StopPublisher();
    const std::string summary = BuildAndLogSummaryMessage();
    bool hasFrameworkDiagnostics = false;
    auto status = BuildSessionStatus(unsubscribeStatus, hasFrameworkDiagnostics);
    status.filterEmpty = filterEmpty;
    status.filterFailed = filterFailed;
    status.kernelMatches = std::move(kernelMatches);
    std::ostringstream sessionEnd;
    const bool transportComplete = server_.TransportComplete() && server_.DroppedMessages() == 0;
    const char* completionStatus = transportComplete && status.analysisComplete ? "complete" : "incomplete";
    const auto droppedMessages = server_.DroppedMessages();
    sessionEnd << "status=" << completionStatus << " aclsan_unsubscribe=" << static_cast<int>(unsubscribeStatus)
               << " dropped_messages=" << droppedMessages
               << " analysis_complete=" << (status.analysisComplete ? "true" : "false")
               << " report_truncated=" << (report_.Truncated() ? "true" : "false");

    // 汇总与完整性信息进报告正文，而不是单独的消息类型：CLI 不解析报告内容，能不能
    // 信任这份结论由 Result 末帧的标志位表达，正文只负责让人读懂发生了什么。
    std::ostringstream trailer;
    trailer << "===== NPU-CHECK SUMMARY =====\n" << summary << '\n' << sessionEnd.str() << '\n';
    AppendFrameworkErrors(trailer);
    trailer << analysisNotice;
    status.hasAnalysisNotice = report_.Append(trailer.str()) && !analysisNotice.empty();
    status.truncated = report_.Truncated();

    if (report_.Failed()) {
        return false;
    }
    status.hasErrors = HasDetectedErrors();
    // A summary-only fallback needs just the instrumentation error on the console.
    status.summaryOnly = status.instrumentationFailed && unsubscribeStatus == ACLSAN_STATUS_SUCCESS &&
                         !hasDiagnosticRecords && !hasFrameworkDiagnostics && analysisNotice.empty() &&
                         transportComplete && !status.truncated && !status.hasErrors;
    const std::string reportText = report_.Take();
    std::string sendError;
    if (!server_.SendSessionStats(reportText, status, sendError)) {
        ASCTOOL_ERROR("failed to deliver the session report: %s", sendError.c_str());
    }
    ASCTOOL_INFO(
        "status=%s aclsan_unsubscribe=%d dropped_messages=%llu analysis_complete=%s report_truncated=%s",
        completionStatus, static_cast<int>(unsubscribeStatus), static_cast<unsigned long long>(droppedMessages),
        status.analysisComplete ? "true" : "false", status.truncated ? "true" : "false");
    return true;
}

bool ToolManager::HasDetectedErrors() const
{
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    return std::any_of(checkers_.begin(), checkers_.end(), [](const auto& checker) { return checker->HasErrors(); });
}

bool ToolManager::IsInitialized() const
{
    std::lock_guard<std::mutex> lock(lifecycleMutex_);
    return initialized_;
}

void ToolManager::Callback(
    void* userdata, AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata) noexcept
{
    auto* service = static_cast<ToolManager*>(userdata);
    if (service == nullptr) {
        return;
    }
    if (!service->EnterCallback(domain)) {
        return;
    }
    ActiveCallbackGuard callbackGuard(*service);
    try {
        service->OnCallback(domain, cbid, cbdata);
    } catch (const std::exception& exception) {
        service->OnCallbackException(exception.what());
    } catch (...) {
        service->OnCallbackException("unknown exception");
    }
}

bool ToolManager::EnterCallback(AclsanCallbackDomain domain)
{
    std::lock_guard<std::mutex> lock(callbackMutex_);
    // Unsubscribe may deliver a final framework ERROR after normal callbacks stop.
    if (callbacksClosed_ || (stopping_ && domain != ACLSAN_CB_DOMAIN_ERROR)) {
        return false;
    }
    ++activeCallbacks_;
    return true;
}

void ToolManager::LeaveCallback()
{
    std::lock_guard<std::mutex> lock(callbackMutex_);
    if (activeCallbacks_ != 0) {
        --activeCallbacks_;
    }
    if (activeCallbacks_ == 0) {
        callbacksDrained_.notify_all();
    }
}

void ToolManager::QueueSynchronization(const void* cbdata) noexcept
{
    try {
        if (cbdata == nullptr) {
            synchronizationLost_.store(true);
            return;
        }
        const auto& common = *static_cast<const AclsanCallbackCommonData*>(cbdata);
        if (common.version != ACLSAN_API_VERSION || common.size < sizeof(AclsanSynchronizeData)) {
            synchronizationLost_.store(true);
            return;
        }
        AclsanStreamSyncData data{*static_cast<const AclsanSynchronizeData*>(cbdata), 0};
        if (common.size >= sizeof(data)) {
            data.asyncWriteFrontier = static_cast<const AclsanStreamSyncData*>(cbdata)->asyncWriteFrontier;
        }
        data.sync.common.apiName = nullptr;
        std::lock_guard<std::mutex> lock(synchronizationMutex_);
        if (synchronizations_.size() >= MAX_DEFERRED_SYNCHRONIZATIONS) {
            synchronizationLost_.store(true);
            return;
        }
        synchronizations_.push_back({data, std::this_thread::get_id()});
    } catch (...) {
        synchronizationLost_.store(true);
    }
}

void ToolManager::WaitForVerdicts(std::unique_lock<std::mutex>& lock, const AclsanSynchronizeData& sync, bool reset)
{
    const auto covered = [&sync, reset](const auto& item) {
        return reset ? item.second.deviceId == sync.common.correlationId - 1 :
                       item.first <= sync.common.correlationId && item.second.stream == sync.stream;
    };
    // Peer completion may require future application work. Never wait indefinitely for its evidence.
    constexpr auto evidenceTimeout = std::chrono::milliseconds(1000);
    if (launchAnalysisFinished_.wait_for(lock, evidenceTimeout, [&] {
            return std::none_of(pendingVerdicts_.begin(), pendingVerdicts_.end(), covered);
        })) {
        return;
    }
    for (const auto& item : pendingVerdicts_) {
        if (covered(item)) {
            ASCTOOL_WARNING("verdict timeout: launch=%llu", static_cast<unsigned long long>(item.first));
            for (auto& checker : checkers_) {
                checker->ExpireVerdict(item.first);
            }
        }
    }
    std::vector<LaunchCompletion> ready;
    ReleasePendingVerdict(ready);
    PublishLaunchReportsLocked(ready);
    launchAnalysisFinished_.notify_all();
}

void ToolManager::WaitForSynchronizationAnalysis(const void* cbdata)
{
    if (cbdata == nullptr) {
        return;
    }
    const auto& common = *static_cast<const AclsanCallbackCommonData*>(cbdata);
    if (common.version != ACLSAN_API_VERSION || common.size < sizeof(AclsanSynchronizeData) ||
        common.result != ACL_SUCCESS || common.correlationId == 0) {
        return;
    }
    const auto& sync = *static_cast<const AclsanSynchronizeData*>(cbdata);
    const bool reset = common.apiName != nullptr && std::string_view(common.apiName) == "aclrtResetDevice";
    std::unique_lock<std::mutex> lock(stateMutex_);
    launchAnalysisFinished_.wait(lock, [this, &sync, reset] {
        if (!reset) {
            return !memoryAnalysis_->HasPendingLaunches(sync.stream, sync.common.correlationId);
        }
        return std::none_of(deferredOperators_.begin(), deferredOperators_.end(), [&sync](const auto& event) {
            return event.deviceId == sync.common.correlationId - 1;
        });
    });
    WaitForVerdicts(lock, sync, reset);
    uint64_t ticket = 0;
    bool failed = false;
    const auto end = reset ? completedLaunches_.end() : completedLaunches_.upper_bound(common.correlationId);
    for (auto it = completedLaunches_.begin(); it != end; ++it) {
        const auto& delivery = it->second;
        const bool covered = reset ? delivery.deviceId == common.correlationId - 1 : delivery.stream == sync.stream;
        if (covered) {
            ticket = std::max(ticket, delivery.ticket);
            failed = failed || delivery.failed;
        }
    }
    lock.unlock();
    if (!server_.WaitForLaunchReportWrites(ticket) || failed) {
        lock.lock();
        ++frameworkErrors_;
        reportDeliveryFailed_ = true;
        frameworkErrorReasons_.emplace_back("synchronization_report_write_incomplete");
        ASCTOOL_ERROR("failed to deliver reports covered by synchronization");
    }
}

void ToolManager::DrainSynchronizations(CheckerReportList& reports)
{
    std::vector<DeferredSynchronization> pending;
    {
        std::lock_guard<std::mutex> lock(synchronizationMutex_);
        pending.swap(synchronizations_);
    }
    if (synchronizationLost_.exchange(false)) {
        ++frameworkErrors_;
        ASCTOOL_ERROR("stream synchronization observation was lost");
    }
    for (const auto& sync : pending) {
        if (!memoryAnalysis_->RecordSynchronization(sync.data.sync, sync.thread)) {
            ++malformedCallbacks_;
            continue;
        }
        NotifyCheckersLocked(
            ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END, &sync.data.sync, reports);
    }
}

void ToolManager::CompleteOperatorLocked(
    const AclsanOperatorExecutionData& event, CheckerReportList& reports, std::vector<LaunchCompletion>& completions)
{
    bool ingressIncomplete = false;
    if (ProcessCallbackLocked(
            ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE, &event, reports,
            &ingressIncomplete)) {
        LaunchCompletion completion{event.launchId, event.stream, event.deviceId, {}, {}, {}, false, {}};
        if (ingressIncomplete || event.common.result != ACL_SUCCESS ||
            event.flags != ACLSAN_OPERATOR_EXECUTION_FLAG_NONE) {
            completion.failureReason =
                ingressIncomplete ?
                    "invalid_trace_record" :
                    (event.common.apiName == nullptr ? "trace_collection_incomplete" : event.common.apiName);
            completion.internalFailure = event.common.result == ACL_ERROR_FAILURE;
        }
        auto failures = checkerFailures_.extract(event.launchId);
        if (!failures.empty()) {
            completion.checkerFailures = std::move(failures.mapped());
        }
        ReleasePendingVerdict(completions);
        CollectVerdicts(completion);
        if (completion.checks.size() < checkers_.size()) {
            pendingVerdicts_.emplace(event.launchId, std::move(completion));
            return;
        }
        completions.push_back(std::move(completion));
    }
}

void ToolManager::ReleasePendingVerdict(std::vector<LaunchCompletion>& completions)
{
    for (auto it = pendingVerdicts_.begin(); it != pendingVerdicts_.end();) {
        CollectVerdicts(it->second);
        if (it->second.checks.size() < checkers_.size()) {
            ++it;
            continue;
        }
        completions.push_back(std::move(it->second));
        it = pendingVerdicts_.erase(it);
    }
}

void ToolManager::CollectVerdicts(LaunchCompletion& completion)
{
    // Snapshot each ready checker in its own completion callback, even when Initcheck needs a peer.
    for (size_t index = 0; index < checkers_.size(); ++index) {
        const auto tool = configure_.tools[index];
        const auto reportTool = ipc::ToReportTool(tool);
        auto& checker = *checkers_[index];
        if (completion.checks.count(reportTool) != 0 || checker.VerdictPending(completion.id)) {
            continue;
        }
        const bool incomplete =
            checker.TakeLaunchIncomplete(completion.id) || completion.checkerFailures.count(reportTool) != 0;
        completion.checks.emplace(reportTool, completion.failureReason.empty() && !incomplete);
        if (tool == ipc::ToolId::INITCHECK) {
            completion.initcheckUncertainty = checker.TakeLaunchUncertainty(completion.id);
        }
        if (!incomplete) {
            continue;
        }
        if (completion.failureReason.empty()) {
            completion.checkerFailures.emplace(reportTool, "checker_analysis_incomplete");
        }
        auto reasons = checker.TakeLaunchReasons(completion.id);
        const auto failure = completion.checkerFailures.find(reportTool);
        if (failure != completion.checkerFailures.end() && failure->second != "checker_analysis_incomplete") {
            reasons.insert(failure->second);
        }
        completion.reasons.emplace(reportTool, std::move(reasons));
    }
}

void ToolManager::DrainOperatorExecutions(CheckerReportList& reports, std::vector<LaunchCompletion>& completions)
{
    bool progressed = true;
    while (progressed) {
        progressed = false;
        for (size_t index = 0; index < deferredOperators_.size(); ++index) {
            if (memoryAnalysis_->HasUnfinishedPredecessor(deferredOperators_[index].launchId))
                continue;
            const auto data = deferredOperators_[index];
            deferredOperators_.erase(deferredOperators_.begin() + static_cast<std::ptrdiff_t>(index));
            CompleteOperatorLocked(data, reports, completions);
            progressed = true;
            break;
        }
    }
}

void ToolManager::CountDeviceCallbackLocked(AclsanCallbackId cbid, const void* cbdata)
{
    if (cbid == ACLSAN_CBID_DEVICE_VF) {
        return; // VF lifecycle markers are not device instructions.
    }
    ++deviceOperations_;
    switch (cbid) {
        case ACLSAN_CBID_DEVICE_MEMORY_ACCESS:
            ++memoryEvents_;
            if (static_cast<const AclsanDeviceMemoryAccessData*>(cbdata)->vfInstrValid != 0U) {
                ++simdVfMemEvents_;
            }
            break;
        case ACLSAN_CBID_DEVICE_SIMT_UB_RACE_ACCESS:
            if (static_cast<const AclsanDeviceEventHeader*>(cbdata)->sourceKind == ACLSAN_DEVICE_SOURCE_SCALAR) {
                break;
            }
            [[fallthrough]];
        case ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS:
            ++memoryEvents_;
            // Launch-level loss markers have no instruction identity.
            if (static_cast<const AclsanDeviceEventHeader*>(cbdata)->instrExecId != 0U) {
                ++simtVfMemEvents_;
            }
            break;
        case ACLSAN_CBID_DEVICE_SIMT_SYNC:
            if (static_cast<const AclsanDeviceSimtSyncData*>(cbdata)->syncKind == ACLSAN_SIMT_SYNC_CALL) {
                break;
            }
            [[fallthrough]];
        case ACLSAN_CBID_DEVICE_SYNC:
            ++syncEvents_;
            break;
        case ACLSAN_CBID_DEVICE_PIPE_BARRIER:
            ++syncEvents_;
            if (static_cast<const AclsanDeviceBarrierData*>(cbdata)->barrierKind == ACLSAN_DEVICE_BARRIER_LOCAL_MEM) {
                ++simdVfSyncEvents_;
            }
            break;
        default:
            break;
    }
}

bool ToolManager::ProcessCallbackLocked(
    AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata, CheckerReportList& reports,
    bool* launchIncomplete)
{
    if (domain == ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION) {
        // Count arrivals before analysis or fan-out. Rejected records are also reported as malformed.
        CountDeviceCallbackLocked(cbid, cbdata);
    }
    if (IsSimtUbMemcheckCallback(domain, cbid, cbdata)) {
        NotifyCheckersLocked(domain, cbid, cbdata, reports);
        return true;
    }
    struct EventGuard {
        MemoryAnalysis& analysis;
        ~EventGuard() { analysis.EndCallback(); }
    } eventGuard{*memoryAnalysis_};
    if (!memoryAnalysis_->BeginCallback(domain, cbid, cbdata)) {
        ++malformedCallbacks_;
        return false;
    }
    NotifyCheckersLocked(domain, cbid, cbdata, reports);
    if (launchIncomplete != nullptr && !memoryAnalysis_->Closing().empty()) {
        const auto& launch = memoryAnalysis_->Get(*memoryAnalysis_->Closing().begin());
        *launchIncomplete = launch.ingressIncomplete;
    }
    return domain != ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION || !memoryAnalysis_->Closing().empty();
}

void ToolManager::NotifyCheckersLocked(
    AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata, CheckerReportList& reports)
{
    for (size_t index = 0; index < checkers_.size(); ++index) {
        const auto& checker = checkers_[index];
        if (!checker->IsSubscribed(domain, cbid)) {
            continue;
        }
        const char* failure = nullptr;
        try {
            if (!checker->OnCallback(domain, cbid, cbdata, reports)) {
                ++malformedCallbacks_;
                failure = "checker_callback_rejected";
            }
        } catch (const std::exception& error) {
            ++frameworkErrors_;
            failure = "checker_callback_failed";
            ASCTOOL_ERROR("checker callback failed: %s", error.what());
        } catch (...) {
            ++frameworkErrors_;
            failure = "checker_callback_failed";
            ASCTOOL_ERROR("checker callback failed");
        }
        if (failure != nullptr) {
            const auto launchId = CallbackLaunchId(domain, cbdata);
            if (launchId != 0 && completedLaunches_.count(launchId) == 0) {
                checkerFailures_[launchId].try_emplace(ipc::ToReportTool(configure_.tools[index]), failure);
            }
        }
    }
}

bool ToolManager::DeferOperatorCompletionLocked(AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata)
{
    if (domain != ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION || cbid != ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE) {
        return false;
    }
    const auto& common = *static_cast<const AclsanCallbackCommonData*>(cbdata);
    if (common.version != ACLSAN_API_VERSION || common.size < sizeof(AclsanOperatorExecutionData)) {
        return false;
    }
    auto event = *static_cast<const AclsanOperatorExecutionData*>(cbdata);
    if (!memoryAnalysis_->HasUnfinishedPredecessor(event.launchId)) {
        return false;
    }
    const bool duplicate = std::any_of(
        deferredOperators_.begin(), deferredOperators_.end(),
        [launchId = event.launchId](const auto& pending) { return pending.launchId == launchId; });
    if (duplicate) {
        ++malformedCallbacks_;
    } else if (deferredOperators_.size() >= MAX_DEFERRED_OPERATORS) {
        ++frameworkErrors_;
        ASCTOOL_ERROR(
            "operator completion queue capacity exceeded: launch=%llu size=%zu limit=%zu",
            static_cast<unsigned long long>(event.launchId), deferredOperators_.size(), MAX_DEFERRED_OPERATORS);
    } else {
        event.common.apiName = nullptr;
        deferredOperators_.push_back(event);
    }
    return true;
}

uint64_t ToolManager::PublishCommonLaunch(
    uint64_t launchId, std::optional<bool> complete, const std::string& reason, bool internalFailure)
{
    uint16_t flags = ipc::FLAG_LAUNCH_COMMON;
    if (complete.has_value()) {
        flags |= ipc::FLAG_LAUNCH_CHECK_STATUS;
        if (!*complete) {
            flags |= ipc::FLAG_ANALYSIS_INCOMPLETE;
        }
    }
    if (internalFailure) {
        flags |= ipc::FLAG_LAUNCH_INTERNAL_ERROR;
    }
    const auto ticket =
        server_.PublishLaunchReport(ipc::EncodeLaunchReport({launchId, ReportTool::MEMCHECK, {}, reason, {}}), flags);
    reportDeliveryFailed_ = reportDeliveryFailed_ || ticket == 0;
    return ticket;
}

void ToolManager::PublishFailedLaunch(uint64_t launchId, const char* reason)
{
    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (completedLaunches_.count(launchId) != 0) {
            return;
        }
        checkerFailures_.erase(launchId);
        ticket = PublishCommonLaunch(launchId, false, reason, true);
        completedLaunches_.emplace(launchId, LaunchDelivery{nullptr, 0, ticket, ticket == 0});
    }
    if (std::string_view(reason) == "jti_unsupported" && !server_.WaitForLaunchReportWrites(ticket)) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        reportDeliveryFailed_ = true;
    }
}

void ToolManager::HandleErrorCallback(AclsanCallbackId cbid, const AclsanCallbackCommonData& common)
{
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    if (common.version != ACLSAN_API_VERSION || common.size < sizeof(common)) {
        ++malformedCallbacks_;
        LogMalformed(ACLSAN_CB_DOMAIN_ERROR, cbid, "invalid error callback data");
        return;
    }
    if (cbid == ACLSAN_CBID_ERROR_BISHENG_INSTRUMENTATION_FAILED) {
        bishengInstrumentationFailed_ = true;
        return;
    }
    ++frameworkErrors_;
    frameworkErrorReasons_.emplace_back(common.apiName != nullptr ? common.apiName : "unspecified");
    ASCTOOL_ERROR("framework error: %s result=%d", frameworkErrorReasons_.back().c_str(), common.result);
}

void ToolManager::SetLaunchTimeout(uint32_t timeoutSeconds)
{
    using SetOpExecuteTimeout = aclError (*)(uint32_t);
    aclrtApiFunc original = nullptr;
    aclError status = aclrtApiInjectionGetFunc("aclrtSetOpExecuteTimeOut", &original, nullptr);
    if (status == ACL_SUCCESS) {
        const auto setTimeout = reinterpret_cast<SetOpExecuteTimeout>(reinterpret_cast<void*>(original));
        status = setTimeout != nullptr ? setTimeout(timeoutSeconds) : ACL_ERROR_UNINITIALIZE;
    }
    if (status != ACL_SUCCESS) {
        ASCTOOL_ERROR("operator execution timeout setup failed: timeout_sec=%u result=%d", timeoutSeconds, status);
    } else {
        ASCTOOL_DEBUG("operator execution timeout set: timeout_sec=%u", timeoutSeconds);
    }
}

void ToolManager::HandleLaunchLifecycleCallback(AclsanCallbackId cbid, const AclsanCallbackCommonData& error)
{
    if (error.version == ACLSAN_API_VERSION && error.size >= sizeof(error) && error.correlationId != 0 &&
        error.result == ACL_SUCCESS) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        std::string name = error.apiName == nullptr ? "" : error.apiName;
        if (name == "<unknown>" || name.find_first_of("\r\n") != std::string::npos) {
            name.clear();
        }
        if (!name.empty()) {
            kernelNames_.emplace(error.correlationId, name);
        }
        if (server_.NegotiatedMinor() < ipc::LAUNCH_NAME_MINOR) {
            name.clear();
        }
        (void)PublishCommonLaunch(error.correlationId, std::nullopt, name, false);
        return;
    }
    HandleErrorCallback(cbid, error);
    if (error.version == ACLSAN_API_VERSION && error.size >= sizeof(error) && error.correlationId != 0 &&
        error.result != ACL_SUCCESS) {
        PublishFailedLaunch(error.correlationId, error.apiName == nullptr ? "internal_error" : error.apiName);
    }
}

void ToolManager::OnCallback(AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata)
{
    LogCallback(domain, cbid, cbdata);
    if (domain == ACLSAN_CB_DOMAIN_SYNCHRONIZE && cbid == ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END) {
        const auto* common = static_cast<const AclsanCallbackCommonData*>(cbdata);
        if (common == nullptr || common->apiName == nullptr ||
            std::string_view(common->apiName) != "aclrtResetDevice") {
            QueueSynchronization(cbdata);
        }
        WaitForSynchronizationAnalysis(cbdata);
        return;
    }
    if (cbdata == nullptr) {
        LogMalformed(domain, cbid, "null callback data");
        {
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            ++malformedCallbacks_;
        }
        return;
    }
    if (domain == ACLSAN_CB_DOMAIN_ERROR) {
        HandleLaunchLifecycleCallback(cbid, *static_cast<const AclsanCallbackCommonData*>(cbdata));
        return;
    }
    if (domain == ACLSAN_CB_DOMAIN_LAUNCH && cbid == ACLSAN_CBID_LAUNCH_KERNEL_BEFORE &&
        configure_.opExecuteTimeoutSec.has_value()) {
        SetLaunchTimeout(*configure_.opExecuteTimeoutSec);
        return;
    }
    CheckerReportList reports;
    std::vector<LaunchCompletion> completions;
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    DrainSynchronizations(reports);
    if (!DeferOperatorCompletionLocked(domain, cbid, cbdata)) {
        const auto& common = *static_cast<const AclsanCallbackCommonData*>(cbdata);
        if (domain == ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION && cbid == ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE &&
            common.size >= sizeof(AclsanOperatorExecutionData)) {
            CompleteOperatorLocked(*static_cast<const AclsanOperatorExecutionData*>(cbdata), reports, completions);
        } else {
            ProcessCallbackLocked(domain, cbid, cbdata, reports);
        }
    }
    DrainOperatorExecutions(reports, completions);
    ReleasePendingVerdict(completions);
    StoreReportsLocked(reports);
    PublishLaunchReportsLocked(completions);
    if (domain == ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION || !completions.empty()) {
        launchAnalysisFinished_.notify_all();
    }
}

void ToolManager::OnCallbackException(const char* reason) noexcept
{
    try {
        {
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            ++frameworkErrors_;
        }
        ASCTOOL_ERROR("npu_check callback failed: %s", reason != nullptr ? reason : "unspecified exception");
    } catch (...) {
        // Error reporting is best effort inside a noexcept runtime callback.
        return;
    }
}

std::string ToolManager::KernelLine(uint64_t launchId) const
{
    const auto found = kernelNames_.find(launchId);
    return found == kernelNames_.end() ? "" : "=========     Kernel: " + found->second + '\n';
}

void ToolManager::StoreReportsLocked(CheckerReportList& reports)
{
    for (auto& report : reports) {
        auto result = AssembleReport(report);
        if (result.status != ReportRenderStatus::SUCCESS) {
            ++frameworkErrors_;
            ASCTOOL_ERROR(
                "checker report normalization failed report_id=%llu status=%d",
                static_cast<unsigned long long>(result.reportId), static_cast<int>(result.status));
            continue;
        }
        const auto* race = std::get_if<NpuCheckRacecheckReport>(&report);
        if (race == nullptr) {
            result.record.fields["kernelLine"] = KernelLine(result.launchId);
        } else {
            if (!race->currentHost) {
                result.record.fields["currentKernelLine"] = KernelLine(race->current.header.launchId);
            }
            if (!race->previousHost) {
                result.record.fields["previousKernelLine"] = KernelLine(race->previous.header.launchId);
            }
        }
        if (result.launchId == 0 || completedLaunches_.count(result.launchId) != 0) {
            sessionRecords_.push_back(std::move(result.record));
        } else {
            launchRecords_[result.launchId].push_back(std::move(result.record));
        }
    }
}

uint64_t ToolManager::PublishCheckerReport(
    uint64_t launchId, ReportTool tool, const ToolSummary& counts, std::string diagnostics,
    const LaunchCompletion& completion)
{
    const auto& checks = completion.checks;
    const auto& initcheckUncertainty = completion.initcheckUncertainty;
    const auto& checkerFailures = completion.checkerFailures;
    uint32_t flags = counts.errors != 0 || counts.hazards != 0 ? ipc::FLAG_HAS_ERRORS : 0u;
    const auto check = checks.find(tool);
    if (check != checks.end()) {
        flags |= static_cast<uint32_t>(ipc::FLAG_LAUNCH_CHECK_STATUS);
        if (!check->second) {
            flags |= static_cast<uint32_t>(ipc::FLAG_ANALYSIS_INCOMPLETE);
        }
    }
    if (tool == ReportTool::INITCHECK && !initcheckUncertainty.empty()) {
        flags |= static_cast<uint32_t>(ipc::FLAG_INITCHECK_ORDER_UNCERTAIN);
        diagnostics += "npu_check: Initcheck analysis incomplete for launch " + std::to_string(launchId) + ":" +
                       initcheckUncertainty + '\n' + KernelLine(launchId);
    }
    const auto failure = checkerFailures.find(tool);
    if (failure != checkerFailures.end()) {
        diagnostics += "========= INCOMPLETE: pid=" + std::to_string(getpid()) +
                       " launch_id=" + std::to_string(launchId) + " checker=" + ipc::CheckerName(tool) +
                       " stage=checker_analysis reason=" + failure->second + '\n' + KernelLine(launchId);
    }
    ipc::LaunchReport report{launchId, tool, counts, std::move(diagnostics), {}};
    const auto reasons = completion.reasons.find(tool);
    if (reasons != completion.reasons.end() && server_.NegotiatedMinor() >= ipc::LAUNCH_REASONS_MINOR) {
        report.incompleteReasons = reasons->second;
    }
    auto payload = ipc::EncodeLaunchReport(report);
    if (payload.empty()) {
        return 0;
    }
    return server_.PublishLaunchReport(std::move(payload), static_cast<uint16_t>(flags));
}

bool ToolManager::PublishReports(
    uint64_t launchId, const std::vector<ReportRecord>& records, const ReportTemplateOverrides& templates,
    uint64_t& ticket, const LaunchCompletion& completion)
{
    auto summaries = detail::CountReportRecords(records);
    for (const auto& check : completion.checks) {
        summaries.try_emplace(check.first);
    }
    std::map<ReportTool, std::string> diagnostics;
    for (const auto& record : records) {
        std::string rendered;
        if (RenderReportRecord(record, templates, &rendered) != ReportRenderStatus::SUCCESS) {
            ASCTOOL_ERROR("failed to render report for launch=%llu", static_cast<unsigned long long>(launchId));
            return false;
        }
        while (!rendered.empty() && std::char_traits<char>::eq(rendered.back(), '\n')) {
            rendered.pop_back();
        }
        diagnostics[record.key.tool] += rendered + "\n\n";
    }
    for (const auto& [tool, counts] : summaries) {
        const auto queued = PublishCheckerReport(launchId, tool, counts, std::move(diagnostics[tool]), completion);
        if (queued == 0) {
            return false;
        }
        ticket = queued;
    }
    return true;
}

void ToolManager::PublishLaunchReportsLocked(const std::vector<LaunchCompletion>& completions)
{
    for (const auto& launch : completions) {
        if (completedLaunches_.count(launch.id) != 0) {
            continue;
        }
        auto records = launchRecords_.extract(launch.id);
        uint64_t ticket =
            PublishCommonLaunch(launch.id, launch.failureReason.empty(), launch.failureReason, launch.internalFailure);
        const std::vector<ReportRecord> empty;
        const bool failed = !PublishReports(launch.id, records.empty() ? empty : records.mapped(), {}, ticket, launch);
        completedLaunches_.insert_or_assign(launch.id, LaunchDelivery{launch.stream, launch.deviceId, ticket, failed});
        if (failed) {
            reportDeliveryFailed_ = true;
            ++frameworkErrors_;
        }
    }
}

void ToolManager::LogMalformed(AclsanCallbackDomain domain, AclsanCallbackId cbid, const char* reason)
{
    ASCTOOL_ERROR(
        "[NPU-CHECK-MALFORMED-CALLBACK]count=%llu domain=%u cbid=%u reason=%s",
        static_cast<unsigned long long>(callbackCount_.load()), static_cast<unsigned>(domain),
        static_cast<unsigned>(cbid), reason);
}

void ToolManager::LogCallback(AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* cbdata)
{
    const uint64_t count = ++callbackCount_;
    ASCTOOL_DEBUG(
        "cbdata received count=%llu domain=%u cbid=%u address=%p", static_cast<unsigned long long>(count),
        static_cast<unsigned>(domain), static_cast<unsigned>(cbid), cbdata);
}

std::string ToolManager::BuildToolNames() const
{
    std::ostringstream output;
    for (size_t index = 0; index < configure_.tools.size(); ++index) {
        output << (index == 0 ? "" : ",") << npucheck::ipc::ToolName(configure_.tools[index]);
    }
    return output.str();
}

std::string ToolManager::BuildAndLogSummaryMessage() const
{
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    std::ostringstream output;
    for (const auto& checker : checkers_) {
        output << checker->Summary() << '\n';
    }
    if (memoryAnalysis_) {
        output << "memory_resource_scans=" << memoryAnalysis_->ResourceRecordsScanned()
               << " initialization_candidates=" << memoryAnalysis_->InitializationCandidates() << '\n';
    }
    const auto callbackCount = callbackCount_.load();
    const auto droppedMessages = server_.DroppedMessages();
    output << "callbacks=" << callbackCount << " malformed_callbacks=" << malformedCallbacks_
           << " framework_errors=" << frameworkErrors_ << " dropped_messages=" << droppedMessages
           << " device_operations=" << deviceOperations_ << " memory_events=" << memoryEvents_
           << " sync_events=" << syncEvents_ << " simd_vf_mem_event=" << simdVfMemEvents_
           << " simd_vf_sync_event=" << simdVfSyncEvents_ << " simt_vf_mem_event=" << simtVfMemEvents_;
    ASCTOOL_INFO("session summary: %s", output.str().c_str());
    return output.str();
}

} // namespace npucheck

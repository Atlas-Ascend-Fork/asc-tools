/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "checker/sync_ledger.h"
#include "acl_san/aclsan_cbdata_operator.h"
#include "tool_manager/kernel_attributes.h"
#include "npu_tool_log.h"
#include <algorithm>
#include <sstream>

namespace npucheck {
const std::vector<npucheck::CallbackSpec>& SyncLedger::GetSubscribedID() const
{
    static const std::vector<npucheck::CallbackSpec> callbacks{
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SYNC},
        {ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION, ACLSAN_CBID_DEVICE_SIMT_SYNC},
        {ACLSAN_CB_DOMAIN_SYNCHRONIZE, ACLSAN_CBID_SYNCHRONIZE_STREAM_SYNC_END},
        {ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION, ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE},
        {ACLSAN_CB_DOMAIN_LAUNCH, ACLSAN_CBID_LAUNCH_KERNEL}};
    return callbacks;
}
bool SyncLedger::HandleOperatorCompletion(const AclsanOperatorExecutionData& event, CheckerReportList& reports)
{
    const auto state = launchStates_.find(event.launchId);
    lastOperatorIncomplete_ = true;
    if (event.launchId == 0 || (state != launchStates_.end() && state->second.stream != event.stream)) {
        observationComplete_ = false;
        ++stats_.invalidArguments;
        return false;
    }
    lastOperatorIncomplete_ = event.common.result != 0 || event.flags != ACLSAN_OPERATOR_EXECUTION_FLAG_NONE ||
                              state == launchStates_.end() || state->second.simtIncomplete ||
                              std::any_of(orphanReports_.begin(), orphanReports_.end(), [&event](const auto& report) {
                                  return report.common.exec.launchId == event.launchId;
                              });
    if (event.common.result != 0 || event.flags != ACLSAN_OPERATOR_EXECUTION_FLAG_NONE)
        observationComplete_ = false;
    auto completed = OnOperatorComplete(event.launchId, !lastOperatorIncomplete_);
    AppendCheckerReports(std::move(completed), reports);
    return true;
}

bool SyncLedger::OnCallback(
    AclsanCallbackDomain domain, AclsanCallbackId cbid, const void* data, npucheck::CheckerReportList& reports)
{
    if (data == nullptr) {
        observationComplete_ = false;
        return false;
    }
    if (domain != ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION) {
        const auto& common = *static_cast<const AclsanCallbackCommonData*>(data);
        const size_t required = domain == ACLSAN_CB_DOMAIN_LAUNCH             ? sizeof(AclsanLaunchData) :
                                domain == ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION ? sizeof(AclsanOperatorExecutionData) :
                                                                                sizeof(AclsanSynchronizeData);
        if (common.version != ACLSAN_API_VERSION || common.size < required) {
            observationComplete_ = false;
            return false;
        }
        if (common.result != 0 && domain == ACLSAN_CB_DOMAIN_LAUNCH)
            return true;
        // A stream callback records Host ordering; device settlement is driven
        // by the corresponding operator-complete event.
    }
    if (domain == ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION) {
        const auto& header = *static_cast<const AclsanDeviceEventHeader*>(data);
        const bool simt = cbid == ACLSAN_CBID_DEVICE_SIMT_SYNC;
        const size_t required = simt ? sizeof(AclsanDeviceSimtSyncData) : sizeof(AclsanDeviceSyncData);
        if (header.version != ACLSAN_API_VERSION || header.size < required ||
            (!simt && cbid != ACLSAN_CBID_DEVICE_SYNC)) {
            observationComplete_ = false;
            return false;
        }
        if (simt) {
            const auto& event = *static_cast<const AclsanDeviceSimtSyncData*>(data);
            if (event.syncKind != ACLSAN_SIMT_SYNC_THREAD_BLOCK_BARRIER && event.syncKind != ACLSAN_SIMT_SYNC_CALL) {
                return true;
            }
            return OnSimtSync(event);
        }
        OnDeviceSync(*static_cast<const AclsanDeviceSyncData*>(data));
    } else if (domain == ACLSAN_CB_DOMAIN_SYNCHRONIZE) {
        const auto* syncData = static_cast<const AclsanSynchronizeData*>(data);
        ++stats_.synchronizationEvents;
        if (syncData->common.result != 0)
            observationComplete_ = false;
    } else if (domain == ACLSAN_CB_DOMAIN_OPERATOR_EXECUTION && cbid == ACLSAN_CBID_OPERATOR_EXECUTION_COMPLETE) {
        return HandleOperatorCompletion(*static_cast<const AclsanOperatorExecutionData*>(data), reports);
    } else if (domain == ACLSAN_CB_DOMAIN_LAUNCH) {
        const auto* launchData = static_cast<const AclsanLaunchData*>(data);
        const npucheck::KernelAttributes attributes = npucheck::QueryKernelAttributes(launchData->function);
        npucheck::LaunchTopology topology;
        topology.kernelType = static_cast<uint32_t>(attributes.kernelType);
        topology.aicRatio = attributes.aicRatio;
        topology.aivRatio = attributes.aivRatio;
        topology.groupCount = launchData->numBlocks;
        topology.schedMode = static_cast<uint32_t>(attributes.kernelSchedMode);
        topology.kernelTypeValid = attributes.kernelTypeStatus == ACL_SUCCESS;
        topology.ratioValid = attributes.kernelRatioStatus == ACL_SUCCESS;
        topology.groupCountValid = launchData->numBlocks != 0;
        OnKernelLaunch(launchData->launchId, topology, launchData->stream);

        const char* functionName = launchData->functionName == nullptr ? "<unknown>" : launchData->functionName;
        launchStates_.at(launchData->launchId).kernelName = functionName;
        ASCTOOL_DEBUG(
            "kernel attributes launch=%llu function=%p function_name=%s num_blocks=%u "
            "kernel_type=%lld kernel_type_status=%d aic_ratio=%u aiv_ratio=%u kernel_ratio_status=%d "
            "kernel_sched_mode=%lld kernel_sched_mode_status=%d launch_result=%d",
            static_cast<unsigned long long>(launchData->launchId), launchData->function, functionName,
            static_cast<unsigned>(launchData->numBlocks), static_cast<long long>(attributes.kernelType),
            attributes.kernelTypeStatus, static_cast<unsigned>(attributes.aicRatio),
            static_cast<unsigned>(attributes.aivRatio), attributes.kernelRatioStatus,
            static_cast<long long>(attributes.kernelSchedMode), attributes.kernelSchedModeStatus,
            launchData->common.result);

        const auto logFailure = [launchData, functionName](const char* attribute, aclError status) {
            if (status == ACL_SUCCESS) {
                return;
            }
            ASCTOOL_WARNING(
                "kernel attribute query failed launch=%llu function=%p function_name=%s attribute=%s result=%d",
                static_cast<unsigned long long>(launchData->launchId), launchData->function, functionName, attribute,
                status);
        };
        logFailure("ACL_FUNC_ATTR_KERNEL_TYPE", attributes.kernelTypeStatus);
        logFailure("ACL_FUNC_ATTR_KERNEL_RATIO", attributes.kernelRatioStatus);
        logFailure("ACL_FUNC_ATTR_KERNEL_SCHED_MODE", attributes.kernelSchedModeStatus);
    }
    return true;
}
bool SyncLedger::HasErrors() const
{
    const auto stats = Stats();
    return stats.simtBarrierMismatches != 0 || stats.duplicateOpens != 0 || stats.unmatchedCloses != 0 ||
           stats.unconsumedOpens != 0 || stats.participantMismatches != 0 || stats.sequenceMismatches != 0 ||
           stats.invalidArguments != 0 || stats.unconsumedSyncTokens != 0 || stats.waitWithoutSyncTokens != 0;
}
bool SyncLedger::AnalysisComplete() const
{
    return observationComplete_ && Stats().pendingOpens == 0 && launchStates_.empty() && orphanReports_.empty();
}
std::string SyncLedger::Summary() const
{
    const auto stats = Stats();
    const uint64_t errors = stats.simtBarrierMismatches + stats.duplicateOpens + stats.unmatchedCloses +
                            stats.unconsumedOpens + stats.participantMismatches + stats.sequenceMismatches +
                            stats.invalidArguments + stats.unconsumedSyncTokenReports + stats.waitWithoutSyncTokens;
    std::ostringstream output;
    output << "tool=synccheck errors=" << errors << " warnings=0"
           << " analysis_complete=" << (AnalysisComplete() ? "true" : "false")
           << " matched_pairs=" << stats.matchedPairs << " duplicate_opens=" << stats.duplicateOpens
           << " unmatched_closes=" << stats.unmatchedCloses << " unconsumed_opens=" << stats.unconsumedOpens
           << " pending_opens=" << stats.pendingOpens << " matched_cross_rounds=" << stats.matchedCrossRounds
           << " produced_cross_tokens=" << stats.producedCrossTokens
           << " consumed_cross_tokens=" << stats.consumedCrossTokens
           << " unconsumed_sync_tokens=" << stats.unconsumedSyncTokens
           << " wait_without_sync_tokens=" << stats.waitWithoutSyncTokens
           << " participant_mismatches=" << stats.participantMismatches
           << " sequence_mismatches=" << stats.sequenceMismatches << " invalid_arguments=" << stats.invalidArguments;
    if (stats.simtBarriers != 0) {
        output << " simt_barriers=" << stats.simtBarriers << " simt_barrier_mismatches=" << stats.simtBarrierMismatches;
    }
    return output.str();
}
} // namespace npucheck

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "diagnostic/report/synccheck_adapter.h"

#include "diagnostic/pipeline_name.h"
#include "diagnostic/report/report_catalog.h"
#include "diagnostic/report/report_fields.h"

#include <map>
#include <sstream>

namespace npucheck::detail {
namespace {
void PutSyncPointFields(
    const NpuCheckReportCommon& common, const NpuCheckSyncPoint& point, const std::string& prefix, ReportFields* fields)
{
    PutPrefixedExecFields(point.exec, prefix, fields);
    (*fields)[prefix + "LaunchContext"] = LaunchContext(point.exec.launchId);
    (*fields)[prefix + "Operation"] = OrUnknown(point.operation);
    if (point.stackRole != ReportStackRole::NONE) {
        if (const ReportFrame* frame = FirstStructuredFrame(common, point.stackRole)) {
            PutFrameLocationFields(*frame, prefix, fields);
        }
    }
}

bool ExecContextsEqual(const NpuCheckReportExecContext& lhs, const NpuCheckReportExecContext& rhs)
{
    return lhs.launchId == rhs.launchId && lhs.binaryId == rhs.binaryId && lhs.functionId == rhs.functionId &&
           lhs.instrExecId == rhs.instrExecId && lhs.serialNo == rhs.serialNo && lhs.pc == rhs.pc &&
           lhs.offset == rhs.offset && lhs.deviceId == rhs.deviceId && lhs.phyCoreId == rhs.phyCoreId &&
           lhs.blockId == rhs.blockId && lhs.blockType == rhs.blockType && lhs.pipeId == rhs.pipeId &&
           lhs.siteId == rhs.siteId && lhs.line == rhs.line && lhs.column == rhs.column &&
           lhs.function == rhs.function && lhs.file == rhs.file && lhs.pipeName == rhs.pipeName &&
           lhs.kernelName == rhs.kernelName;
}

bool HasStackRole(const NpuCheckReportCommon& common, ReportStackRole role)
{
    return FindStackByRole(common, role) != nullptr;
}

bool ValidatePointStackReference(
    const NpuCheckReportCommon& common, const NpuCheckSyncPoint& point, ReportStackRole expectedRole)
{
    const bool hasStack = HasStackRole(common, expectedRole);
    if (point.stackRole == ReportStackRole::NONE) {
        return !hasStack;
    }
    if (!point.hasExecContext || point.stackRole != expectedRole || !hasStack) {
        return false;
    }
    const ReportFrame* frame = FirstStructuredFrame(common, expectedRole);
    return frame == nullptr || frame->pc == 0 || point.exec.pc == 0 || frame->pc == point.exec.pc;
}

bool IsExpectedPoint(const NpuCheckSyncPoint& point)
{
    return !point.hasExecContext && point.stackRole == ReportStackRole::NONE && !point.operation.empty() &&
           ExecContextsEqual(point.exec, NpuCheckReportExecContext{});
}

bool IsActualPoint(const NpuCheckSyncPoint& point) { return point.hasExecContext && !point.operation.empty(); }

bool IsEmptyPoint(const NpuCheckSyncPoint& point)
{
    return !point.hasExecContext && point.operation.empty() && point.stackRole == ReportStackRole::NONE &&
           ExecContextsEqual(point.exec, NpuCheckReportExecContext{});
}

const char* PairKindName(NpuCheckSyncPairKind pairKind)
{
    switch (pairKind) {
        case NpuCheckSyncPairKind::SET_WAIT_FLAG:
            return "SET_WAIT_FLAG";
        case NpuCheckSyncPairKind::GET_RLS_BUF:
            return "GET_RLS_BUF";
        case NpuCheckSyncPairKind::CROSS_CORE_TOKEN:
            return "CROSS_CORE_TOKEN";
        case NpuCheckSyncPairKind::UNKNOWN:
            return "UNKNOWN";
    }
    return "UNKNOWN";
}

const char* PrimitiveKindName(NpuCheckSyncPrimitiveKind primitiveKind)
{
    switch (primitiveKind) {
        case NpuCheckSyncPrimitiveKind::BARRIER:
            return "BARRIER";
        case NpuCheckSyncPrimitiveKind::SET_WAIT_FLAG:
            return "SET_WAIT_FLAG";
        case NpuCheckSyncPrimitiveKind::GET_RLS_BUF:
            return "GET_RLS_BUF";
        case NpuCheckSyncPrimitiveKind::INSTRUCTION_SEQUENCE:
            return "INSTRUCTION_SEQUENCE";
        case NpuCheckSyncPrimitiveKind::SYNC_OBJECT:
            return "SYNC_OBJECT";
        case NpuCheckSyncPrimitiveKind::UNKNOWN:
            return "UNKNOWN";
    }
    return "UNKNOWN";
}

bool IsValidPrimitiveKind(NpuCheckSyncPrimitiveKind primitiveKind)
{
    const int value = static_cast<int>(primitiveKind);
    return value >= static_cast<int>(NpuCheckSyncPrimitiveKind::BARRIER) &&
           value <= static_cast<int>(NpuCheckSyncPrimitiveKind::SYNC_OBJECT);
}

const char* OpenOperation(NpuCheckSyncPairKind pairKind)
{
    if (pairKind == NpuCheckSyncPairKind::SET_WAIT_FLAG)
        return "SET_FLAG";
    if (pairKind == NpuCheckSyncPairKind::CROSS_CORE_TOKEN)
        return "CROSS_CORE_SET";
    return "GET_BUF";
}

const char* CloseOperation(NpuCheckSyncPairKind pairKind)
{
    if (pairKind == NpuCheckSyncPairKind::SET_WAIT_FLAG)
        return "WAIT_FLAG";
    if (pairKind == NpuCheckSyncPairKind::CROSS_CORE_TOKEN)
        return "CROSS_CORE_WAIT";
    return "RLS_BUF";
}

bool IsCrossOpenOperation(const std::string& operation)
{
    return operation == "FFTS_CROSS_CORE_SYNC" || operation == "SET_INTRA_BLOCK";
}

bool IsCrossCloseOperation(const std::string& operation)
{
    return operation == "WAIT_FLAG_DEV" || operation == "WAIT_INTRA_BLOCK";
}

bool IsMatchingCrossInstructionFamily(const std::string& open, const std::string& close)
{
    return (open == "FFTS_CROSS_CORE_SYNC" && close == "WAIT_FLAG_DEV") ||
           (open == "SET_INTRA_BLOCK" && close == "WAIT_INTRA_BLOCK");
}

struct PairingReasonRule {
    NpuCheckSyncMismatchReason reason; // 1. 重复set 2. wait没有set 3. set没有wait
    bool triggerIsOpen;                // 是否为SET_FLAG / GET_BUF
    bool relatedIsOpen;
    bool relatedIsActual; // 关联点是否为实际执行过的操作。true表示前一次实际操作，false表示报告期望出现的操作
    const char* missingPointText; // 期望操作未出现时的补充说明。DUPLICATE_OPEN报expected xx before another xx
    bool emitExpectedCloseBeforeOpen; // 是否额外提示 再次set前应该先wait
};

const PairingReasonRule* FindPairingReasonRule(NpuCheckSyncMismatchReason reason)
{
    static constexpr PairingReasonRule rules[] = {
        {NpuCheckSyncMismatchReason::DUPLICATE_OPEN, true, true, true, "", true},
        {NpuCheckSyncMismatchReason::UNMATCHED_CLOSE, false, true, false,
         "but no matching point was found for this pair key", false},
        {NpuCheckSyncMismatchReason::UNCONSUMED_OPEN, true, false, false,
         "but no matching point was found for this pair key", false},
    };
    for (const PairingReasonRule& rule : rules) {
        if (rule.reason == reason) {
            return &rule;
        }
    }
    return nullptr;
}

bool ValidatePairingKey(const NpuCheckSyncPairKey& key, NpuCheckSyncPrimitiveKind primitiveKind)
{
    switch (key.pairKind) {
        case NpuCheckSyncPairKind::SET_WAIT_FLAG:
            return key.mode == 0 && primitiveKind == NpuCheckSyncPrimitiveKind::SET_WAIT_FLAG;
        case NpuCheckSyncPairKind::GET_RLS_BUF:
            return key.srcPipe == 0 && primitiveKind == NpuCheckSyncPrimitiveKind::GET_RLS_BUF;
        case NpuCheckSyncPairKind::CROSS_CORE_TOKEN:
            return key.srcPipe == 0 && key.dstPipe == 0 && primitiveKind == NpuCheckSyncPrimitiveKind::SYNC_OBJECT;
        default:
            return false;
    }
}

bool ValidatePairingReport(const NpuCheckSynccheckReport& report, const NpuCheckSyncPairingError& detail)
{
    const PairingReasonRule* rule = FindPairingReasonRule(detail.reason);
    if (!report.hasRelatedPoint || rule == nullptr || !ValidatePairingKey(detail.key, report.primitiveKind)) {
        return false;
    }

    const char* open = OpenOperation(detail.key.pairKind);
    const char* close = CloseOperation(detail.key.pairKind);
    const char* triggerOperation = rule->triggerIsOpen ? open : close;
    const char* relatedOperation = rule->relatedIsOpen ? open : close;
    const bool relatedKindMatches =
        rule->relatedIsActual ? IsActualPoint(report.relatedPoint) : IsExpectedPoint(report.relatedPoint);
    if (detail.key.pairKind == NpuCheckSyncPairKind::CROSS_CORE_TOKEN) {
        const std::string& openOperation =
            rule->triggerIsOpen ? report.triggerPoint.operation : report.relatedPoint.operation;
        const std::string& closeOperation =
            rule->triggerIsOpen ? report.relatedPoint.operation : report.triggerPoint.operation;
        return relatedKindMatches && IsCrossOpenOperation(openOperation) && IsCrossCloseOperation(closeOperation) &&
               IsMatchingCrossInstructionFamily(openOperation, closeOperation);
    }
    return relatedKindMatches && report.triggerPoint.operation == triggerOperation &&
           report.relatedPoint.operation == relatedOperation;
}

bool ValidateSyncReportContext(const NpuCheckSynccheckReport& report)
{
    if ((report.common.flags & kNpuCheckReportCommonHasExecContext) == 0 || !IsActualPoint(report.triggerPoint) ||
        !ExecContextsEqual(report.common.exec, report.triggerPoint.exec) ||
        !ValidatePointStackReference(report.common, report.triggerPoint, ReportStackRole::SYNC_TRIGGER) ||
        !ValidatePointStackReference(report.common, report.relatedPoint, ReportStackRole::SYNC_RELATED)) {
        return false;
    }
    if ((!report.hasRelatedPoint && !IsEmptyPoint(report.relatedPoint)) ||
        (report.hasRelatedPoint && report.relatedPoint.operation.empty())) {
        return false;
    }

    for (std::uint32_t i = 0; i < report.common.stackCount; ++i) {
        const ReportStackRole role = report.common.stacks[i].role;
        if (role == ReportStackRole::SYNC_PRODUCER || role == ReportStackRole::SYNC_CONSUMER) {
            return false;
        }
    }

    return true;
}

bool HasValidRelatedPoint(const NpuCheckSynccheckReport& report)
{
    return IsActualPoint(report.relatedPoint) || IsExpectedPoint(report.relatedPoint);
}

bool ValidateBarrierDetail(const NpuCheckSynccheckReport& report)
{
    if (report.detailKind != NpuCheckSyncDetailKind::BARRIER ||
        report.primitiveKind != NpuCheckSyncPrimitiveKind::BARRIER ||
        !std::holds_alternative<NpuCheckSyncBarrierError>(report.detail)) {
        return false;
    }
    if (report.common.pattern == NpuCheckReportPattern::SYNCCHECK_INTRA_CORE_DIVERGENT) {
        return !report.hasRelatedPoint;
    }
    return !report.hasRelatedPoint || HasValidRelatedPoint(report);
}

bool ValidateObjectDetail(const NpuCheckSynccheckReport& report)
{
    if (report.detailKind != NpuCheckSyncDetailKind::OBJECT || !IsValidPrimitiveKind(report.primitiveKind) ||
        !std::holds_alternative<NpuCheckSyncObjectError>(report.detail)) {
        return false;
    }
    return !report.hasRelatedPoint ||
           (report.common.pattern == NpuCheckReportPattern::SYNCCHECK_DEADLOCK && HasValidRelatedPoint(report));
}

bool ValidateSyncReportDetail(const NpuCheckSynccheckReport& report)
{
    switch (report.common.pattern) {
        case NpuCheckReportPattern::SYNCCHECK_SIMT_BARRIER_MISMATCH:
            return report.detailKind == NpuCheckSyncDetailKind::SIMT_BARRIER &&
                   report.primitiveKind == NpuCheckSyncPrimitiveKind::BARRIER && report.hasRelatedPoint &&
                   IsActualPoint(report.relatedPoint) &&
                   std::holds_alternative<NpuCheckSimtBarrierError>(report.detail);
        case NpuCheckReportPattern::SYNCCHECK_INTRA_CORE_DIVERGENT:
        case NpuCheckReportPattern::SYNCCHECK_INTER_CORE_DIVERGENT:
        case NpuCheckReportPattern::SYNCCHECK_PARTICIPANT_MISMATCH:
            return ValidateBarrierDetail(report);
        case NpuCheckReportPattern::SYNCCHECK_INVALID_ARGUMENT:
        case NpuCheckReportPattern::SYNCCHECK_OBJECT_NOT_INITIALIZED:
        case NpuCheckReportPattern::SYNCCHECK_DEADLOCK:
            return ValidateObjectDetail(report);
        case NpuCheckReportPattern::SYNCCHECK_PAIRING_MISMATCH:
            return report.detailKind == NpuCheckSyncDetailKind::PAIRING &&
                   std::holds_alternative<NpuCheckSyncPairingError>(report.detail) &&
                   ValidatePairingReport(report, std::get<NpuCheckSyncPairingError>(report.detail));
        case NpuCheckReportPattern::SYNCCHECK_INSTRUCTION_SEQUENCE_MISMATCH:
            return report.detailKind == NpuCheckSyncDetailKind::SEQUENCE && report.hasRelatedPoint &&
                   report.primitiveKind == NpuCheckSyncPrimitiveKind::INSTRUCTION_SEQUENCE &&
                   std::holds_alternative<NpuCheckSyncSequenceError>(report.detail) && HasValidRelatedPoint(report);
        default:
            return false;
    }
}

bool ValidateSynccheckReport(const NpuCheckSynccheckReport& report)
{
    return ValidateSyncReportContext(report) && ValidateSyncReportDetail(report);
}

std::string FormatPairKey(const NpuCheckSyncPairKey& key)
{
    std::ostringstream os;
    if (key.pairKind == NpuCheckSyncPairKind::SET_WAIT_FLAG) {
        os << "srcPipe=" << DevicePipelineName(key.srcPipe) << ", dstPipe=" << DevicePipelineName(key.dstPipe)
           << ", id=" << key.id;
    } else if (key.pairKind == NpuCheckSyncPairKind::CROSS_CORE_TOKEN) {
        const char* role = key.participantRole == 1 ? "AIC" :
                           key.participantRole == 2 ? "AIV0" :
                           key.participantRole == 3 ? "AIV1" :
                                                      "UNKNOWN";
        os << "participant=group" << key.groupId << '/' << role << ", flagId=" << key.id << ", mode=" << key.mode
           << ", tokens=" << key.tokenCount;
    } else {
        os << "pipe=" << DevicePipelineName(key.dstPipe) << ", id=" << key.id << ", mode=" << key.mode;
    }
    return os.str();
}

std::string SyncObjectLine(std::uint64_t objectId, std::uint64_t address)
{
    if (objectId == 0 && address == 0) {
        return "";
    }
    std::ostringstream os;
    os << "=========     sync object";
    if (objectId != 0) {
        os << " 0x" << Hex(objectId);
    }
    if (address != 0) {
        os << (objectId == 0 ? " address" : ", address") << " 0x" << Hex(address);
    }
    os << '\n';
    return os.str();
}

std::string ActualRelatedPointLine(const NpuCheckSyncPoint& point, const ReportFields& fields)
{
    std::ostringstream os;
    os << "=========     related point: " << OrUnknown(point.operation) << " by aicore ("
       << FieldOr(fields, "relatedCoreId", "<unknown>") << ") type (" << FieldOr(fields, "relatedType", "UNKNOWN")
       << ") block (" << FieldOr(fields, "relatedBlock", "0") << ") pipe ("
       << FieldOr(fields, "relatedPipe", "<unknown>") << ") at "
       << FieldOr(fields, "relatedLocation", "pc 0x0 in <unknown>") << LaunchContext(point.exec.launchId) << '\n';
    return os.str();
}

std::string SimtThreadLines(const NpuCheckSimtBarrierError& detail)
{
    const bool order = detail.divergentRound != 0;
    const auto& values = order ? detail.divergentPcs : detail.counts;
    const auto compare = [order](uint64_t a, uint64_t b) { return order ? a < b : a > b; };
    std::map<uint64_t, std::vector<size_t>, decltype(compare)> groups(compare);
    for (size_t tid = 0; tid < values.size(); ++tid) {
        groups[values[tid]].push_back(tid);
    }

    std::ostringstream lines;
    for (const auto& [value, threads] : groups) {
        lines << "=========     Threads ";
        for (size_t i = 0; i < threads.size(); ++i) {
            const auto start = threads[i];
            lines << (i == 0 ? "" : ", ") << start;
            while (i + 1 < threads.size() && threads[i + 1] == threads[i] + 1) {
                ++i;
            }
            if (threads[i] != start) {
                lines << '-' << threads[i];
            }
        }
        if (order) {
            lines << ": Barrier PC 0x" << Hex(value) << '\n';
        } else {
            lines << ": executed thread block barrier " << value << (value == 1 ? " time\n" : " times\n");
        }
    }
    if (!order) {
        lines << "=========     All threads in the block must execute this barrier the same number of times.\n";
    }
    return lines.str();
}

ReportRecord ToReportRecord(const NpuCheckSynccheckReport& report)
{
    ReportFields fields;
    PutExecFields(report.common.exec, &fields);
    PutSyncPointFields(report.common, report.triggerPoint, "trigger", &fields);
    PutSyncPointFields(report.common, report.relatedPoint, "related", &fields);
    fields["primitiveKind"] = PrimitiveKindName(report.primitiveKind);
    fields["relatedPointLine"] = "";
    fields["expectedOperationLine"] = "";
    fields["objectLine"] = "";
    if (report.hasRelatedPoint && report.relatedPoint.hasExecContext) {
        fields["relatedPointLine"] = ActualRelatedPointLine(report.relatedPoint, fields);
    } else if (report.hasRelatedPoint) {
        fields["relatedPointLine"] = "=========     related point: expected " +
                                     OrUnknown(report.relatedPoint.operation) + ", but no runtime point was observed\n";
    }

    switch (report.detailKind) {
        case NpuCheckSyncDetailKind::SIMT_BARRIER: {
            const auto& detail = std::get<NpuCheckSimtBarrierError>(report.detail);
            fields["invocationId"] = std::to_string(detail.invocationId);
            fields["simtCallPc"] =
                report.relatedPoint.exec.pc == 0U ? "unknown" : "0x" + Hex(report.relatedPoint.exec.pc);
            fields["dimensions"] = std::to_string(detail.blockDimX) + ", " + std::to_string(detail.blockDimY) + ", " +
                                   std::to_string(detail.blockDimZ);
            const bool order = detail.divergentRound != 0;
            fields["mismatch"] = order ? "order" : "count";
            fields["comparison"] = order ? "    First divergent round: " + std::to_string(detail.divergentRound) : "";
            fields["threadLines"] = SimtThreadLines(detail);
            break;
        }
        case NpuCheckSyncDetailKind::BARRIER: {
            const auto& detail = std::get<NpuCheckSyncBarrierError>(report.detail);
            fields["reason"] = OrUnknown(detail.reason);
            fields["scope"] = OrUnknown(detail.scope);
            fields["activeMask"] = Hex(detail.activeMask);
            fields["expectedMask"] = Hex(detail.expectedMask);
            fields["objectLine"] = SyncObjectLine(detail.objectId, 0);
            break;
        }
        case NpuCheckSyncDetailKind::PAIRING: {
            const auto& detail = std::get<NpuCheckSyncPairingError>(report.detail);
            const PairingReasonRule& rule = *FindPairingReasonRule(detail.reason);
            fields["pairKind"] = PairKindName(detail.key.pairKind);
            fields["pairKey"] = FormatPairKey(detail.key);
            const char* open = OpenOperation(detail.key.pairKind);
            const char* close = CloseOperation(detail.key.pairKind);
            fields["reasonText"] = rule.relatedIsActual ? "duplicate " + std::string(open) :
                                                          report.triggerPoint.operation + " without matching " +
                                                              report.relatedPoint.operation;
            if (detail.key.pairKind == NpuCheckSyncPairKind::CROSS_CORE_TOKEN) {
                fields["reasonText"] = detail.reason == NpuCheckSyncMismatchReason::UNCONSUMED_OPEN ?
                                           "remaining counter token" :
                                           "wait without sync token";
            }
            if (rule.relatedIsActual) {
                fields["relatedPointLine"] = "=========     related point: previous " + report.relatedPoint.operation +
                                             " at " + fields["relatedLocation"] + " is still pending\n";
            } else {
                fields["relatedPointLine"] = "=========     related point: expected " + report.relatedPoint.operation +
                                             ", " + rule.missingPointText + "\n";
            }
            if (rule.emitExpectedCloseBeforeOpen) {
                fields["expectedOperationLine"] =
                    "=========     expected " + std::string(close) + " before another " + open + "\n";
            }
            break;
        }
        case NpuCheckSyncDetailKind::SEQUENCE: {
            const auto& detail = std::get<NpuCheckSyncSequenceError>(report.detail);
            fields["reason"] = OrUnknown(detail.reason);
            fields["sequenceIndex"] = std::to_string(detail.sequenceIndex);
            fields["activeMask"] = Hex(detail.activeMask);
            break;
        }
        case NpuCheckSyncDetailKind::OBJECT: {
            const auto& detail = std::get<NpuCheckSyncObjectError>(report.detail);
            fields["reason"] = OrUnknown(detail.reason);
            fields["waitingMask"] = Hex(detail.waitingMask);
            fields["timeoutNs"] = std::to_string(detail.timeoutNs);
            fields["objectLine"] = SyncObjectLine(detail.objectId, detail.address);
            break;
        }
    }
    return ReportRecord{
        {ReportTool::SYNCCHECK, PatternName(ReportTool::SYNCCHECK, report.common.pattern)},
        report.common.severity,
        fields,
        ActiveCallStacks(report.common)};
}

} // namespace

ReportRenderStatus NormalizeSynccheckReport(const NpuCheckSynccheckReport& report, ReportRecord* out)
{
    if (out == nullptr || !ValidateSynccheckReport(report)) {
        return ReportRenderStatus::INVALID_ARGUMENT;
    }
    *out = ToReportRecord(report);
    return ReportRenderStatus::SUCCESS;
}

} // namespace npucheck::detail

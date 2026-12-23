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
#include "npu_tool_log.h"
#include "dbi/trace_buffer_abi.h"
#include "diagnostic/pipeline_name.h"

#include <algorithm>
#include <functional>
#include <sstream>
#include <tuple>
#include <utility>

namespace npucheck {
namespace {
constexpr uint32_t MIX_1_2_AIV_COUNT = 2;

enum class AclKernelType : uint32_t {
    AICORE = 0,
    CUBE = 1,
    VECTOR = 2,
    MIX = 3,
};

bool IsCrossCoreSyncKind(uint32_t syncKind)
{
    return syncKind == ACLSAN_DEVICE_SYNC_KIND_CROSS_CORE || syncKind == ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK;
}

const char* CrossInstructionName(uint32_t syncKind, uint32_t action)
{
    if (syncKind == ACLSAN_DEVICE_SYNC_KIND_CROSS_CORE) {
        return action == ACLSAN_DEVICE_SYNC_ACTION_SET ? "FFTS_CROSS_CORE_SYNC" : "WAIT_FLAG_DEV";
    }
    if (syncKind == ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK) {
        return action == ACLSAN_DEVICE_SYNC_ACTION_SET ? "SET_INTRA_BLOCK" : "WAIT_INTRA_BLOCK";
    }
    return nullptr;
}

const char* OperationName(const AclsanDeviceSyncData& data)
{
    if (data.syncKind == ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG) {
        return data.action == ACLSAN_DEVICE_SYNC_ACTION_SET ? "SET_FLAG" : "WAIT_FLAG";
    }
    if (data.syncKind == ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF) {
        return data.action == ACLSAN_DEVICE_SYNC_ACTION_GET ? "GET_BUF" : "RLS_BUF";
    }
    if (IsCrossCoreSyncKind(data.syncKind)) {
        const char* instruction = CrossInstructionName(data.syncKind, data.action);
        return instruction == nullptr ?
                   (data.action == ACLSAN_DEVICE_SYNC_ACTION_SET ? "CROSS_CORE_SET" : "CROSS_CORE_WAIT") :
                   instruction;
    }
    return "UNKNOWN_SYNC";
}

const char* ExpectedOperation(const AclsanDeviceSyncData& data, uint32_t reason)
{
    const bool unmatched = reason == static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNMATCHED_CLOSE);
    if (data.syncKind == ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG) {
        return unmatched ? "SET_FLAG" : "WAIT_FLAG";
    }
    if (IsCrossCoreSyncKind(data.syncKind)) {
        const uint32_t expectedAction = unmatched ? ACLSAN_DEVICE_SYNC_ACTION_SET : ACLSAN_DEVICE_SYNC_ACTION_WAIT;
        const char* instruction = CrossInstructionName(data.syncKind, expectedAction);
        return instruction == nullptr ? (unmatched ? "CROSS_CORE_SET" : "CROSS_CORE_WAIT") : instruction;
    }
    return unmatched ? "GET_BUF" : "RLS_BUF";
}

NpuCheckReportExecContext ExecContext(const AclsanDeviceEventHeader& header)
{
    NpuCheckReportExecContext exec{};
    exec.launchId = header.launchId;
    exec.instrExecId = header.instrExecId;
    exec.pc = header.pc;
    exec.deviceId = header.deviceId;
    exec.phyCoreId = header.executor.phyCoreId;
    exec.blockId = header.executor.blockId;
    exec.blockType = header.executor.blockType;
    exec.pipeId = header.pipeline;
    exec.pipeName = detail::DevicePipelineName(header.pipeline);
    return exec;
}

NpuCheckReportExecContext ExecContext(const AclsanDeviceSyncData& data)
{
    auto exec = ExecContext(data.header);
    // Sync instructions execute on PIPE_S independently of their srcPipe/dstPipe pairing arguments.
    exec.pipeId = 0;
    exec.pipeName = detail::DevicePipelineName(ACLSAN_DEVICE_PIPE_SCALAR);
    return exec;
}

template <typename Set>
bool SetEquals(const Set& left, const Set& right)
{
    return left.size() == right.size() &&
           std::all_of(left.begin(), left.end(), [&right](const auto& value) { return right.count(value) != 0; });
}

bool IsMode4WaitInstruction(const AclsanDeviceSyncData& data)
{
    return data.syncKind == ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK && data.action == ACLSAN_DEVICE_SYNC_ACTION_WAIT;
}

const char* KernelMixTypeName(KernelMixType mixType)
{
    switch (mixType) {
        case KernelMixType::AIC_ONLY:
            return "AIC_ONLY";
        case KernelMixType::AIV_ONLY:
            return "AIV_ONLY";
        case KernelMixType::MIX_1_1:
            return "MIX_1_1";
        case KernelMixType::MIX_1_2:
            return "MIX_1_2";
        default:
            return "UNKNOWN";
    }
}

} // namespace

void SyncLedger::HashCombine(size_t& seed, uint64_t value) noexcept
{
    seed ^= std::hash<uint64_t>{}(value) + static_cast<size_t>(0x9e3779b9U) + (seed << 6U) + (seed >> 2U);
}

SyncLedger::FlagPairKey SyncLedger::FlagPairKey::FromCbdata(const AclsanDeviceSyncData& data) noexcept
{
    return {data.objectId, data.header.executor.blockType, data.header.executor.blockId, data.srcPipe, data.dstPipe};
}

bool SyncLedger::FlagPairKey::operator==(const FlagPairKey& other) const noexcept
{
    return objectId == other.objectId && blockType == other.blockType && blockId == other.blockId &&
           srcPipe == other.srcPipe && dstPipe == other.dstPipe;
}

size_t SyncLedger::FlagPairKeyHash::operator()(const FlagPairKey& key) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, key.objectId);
    HashCombine(seed, key.blockType);
    HashCombine(seed, key.blockId);
    HashCombine(seed, key.srcPipe);
    HashCombine(seed, key.dstPipe);
    return seed;
}

SyncLedger::SyncBufPairKey SyncLedger::SyncBufPairKey::FromCbdata(const AclsanDeviceSyncData& data) noexcept
{
    return {data.objectId, data.header.executor.blockType, data.header.executor.blockId, data.dstPipe, data.mode};
}

bool SyncLedger::SyncBufPairKey::operator==(const SyncBufPairKey& other) const noexcept
{
    return objectId == other.objectId && blockType == other.blockType && blockId == other.blockId &&
           pipe == other.pipe && mode == other.mode;
}

size_t SyncLedger::SyncBufPairKeyHash::operator()(const SyncBufPairKey& key) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, key.objectId);
    HashCombine(seed, key.blockType);
    HashCombine(seed, key.blockId);
    HashCombine(seed, key.pipe);
    HashCombine(seed, key.mode);
    return seed;
}

bool SyncLedger::SyncBufOccupancyKey::operator==(const SyncBufOccupancyKey& other) const noexcept
{
    return objectId == other.objectId && phyCoreId == other.phyCoreId;
}

size_t SyncLedger::SyncBufOccupancyKeyHash::operator()(const SyncBufOccupancyKey& key) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, key.objectId);
    HashCombine(seed, key.phyCoreId);
    return seed;
}

bool SyncLedger::ParticipantKey::operator==(const ParticipantKey& other) const noexcept
{
    return groupId == other.groupId && role == other.role;
}

size_t SyncLedger::ParticipantKeyHash::operator()(const ParticipantKey& key) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, key.groupId);
    HashCombine(seed, static_cast<uint32_t>(key.role));
    return seed;
}

bool SyncLedger::CounterKey::operator==(const CounterKey& other) const noexcept
{
    return target == other.target && flagId == other.flagId && space == other.space;
}

size_t SyncLedger::CounterKeyHash::operator()(const CounterKey& key) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, key.target.groupId);
    HashCombine(seed, static_cast<uint32_t>(key.target.role));
    HashCombine(seed, key.flagId);
    HashCombine(seed, static_cast<uint32_t>(key.space));
    return seed;
}

bool SyncLedger::SetChannelKey::operator==(const SetChannelKey& other) const noexcept
{
    return mode == other.mode && flagId == other.flagId && sourceFlagId == other.sourceFlagId &&
           groupId == other.groupId && direction == other.direction && target == other.target;
}

size_t SyncLedger::SetChannelKeyHash::operator()(const SetChannelKey& key) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, key.mode);
    HashCombine(seed, key.flagId);
    HashCombine(seed, key.sourceFlagId);
    HashCombine(seed, key.groupId);
    HashCombine(seed, static_cast<uint32_t>(key.direction));
    HashCombine(seed, key.target.groupId);
    HashCombine(seed, static_cast<uint32_t>(key.target.role));
    return seed;
}

SyncLedger::CounterSpace SyncLedger::SetCounterSpace(uint32_t mode)
{
    return mode == ACLSAN_DEVICE_SYNC_MODE_SINGLE_AIV ? CounterSpace::INTRA_BLOCK : CounterSpace::FFTS;
}

LaunchTopology SyncLedger::NormalizeTopology(const LaunchTopology& input)
{
    LaunchTopology topology = input;
    topology.mixType = KernelMixType::UNKNOWN;
    topology.aicPerGroup = 0;
    topology.aivPerGroup = 0;
    const auto kernelType = static_cast<AclKernelType>(topology.kernelType);
    if (topology.kernelTypeValid && kernelType == AclKernelType::CUBE) {
        topology.mixType = KernelMixType::AIC_ONLY;
        topology.aicPerGroup = 1;
    } else if (topology.kernelTypeValid && kernelType == AclKernelType::VECTOR) {
        topology.mixType = KernelMixType::AIV_ONLY;
        topology.aivPerGroup = 1;
    } else if (topology.kernelTypeValid && kernelType == AclKernelType::MIX && topology.ratioValid) {
        if (topology.aicRatio == 1 && topology.aivRatio == 1) {
            topology.mixType = KernelMixType::MIX_1_1;
            topology.aicPerGroup = 1;
            topology.aivPerGroup = 1;
        } else if (topology.aicRatio == 1 && topology.aivRatio == MIX_1_2_AIV_COUNT) {
            topology.mixType = KernelMixType::MIX_1_2;
            topology.aicPerGroup = 1;
            topology.aivPerGroup = MIX_1_2_AIV_COUNT;
        } else if (topology.aicRatio == 1 && topology.aivRatio == 0) {
            topology.mixType = KernelMixType::AIC_ONLY;
            topology.aicPerGroup = 1;
        } else if (topology.aicRatio == 0 && topology.aivRatio == 1) {
            topology.mixType = KernelMixType::AIV_ONLY;
            topology.aivPerGroup = 1;
        }
    }
    topology.expectedAicCount = topology.groupCountValid ? topology.groupCount * topology.aicPerGroup : 0;
    topology.expectedAivCount = topology.groupCountValid ? topology.groupCount * topology.aivPerGroup : 0;
    return topology;
}

void SyncLedger::OnKernelLaunch(uint64_t launchId, const LaunchTopology& topology, void* stream)
{
    finalizedLaunches_.erase(launchId);
    LaunchSyncState state;
    state.launchId = launchId;
    state.stream = stream;
    state.topology = NormalizeTopology(topology);
    launchStates_.insert_or_assign(launchId, std::move(state));
}

SyncLedger::SyncBufOccupancyKey SyncLedger::BuildSyncBufOccupancyKey(const AclsanDeviceSyncData& data)
{
    return {data.objectId, data.header.executor.phyCoreId};
}

bool SyncLedger::ResolveParticipant(
    const LaunchTopology& topology, const AclsanDeviceSyncData& data, ParticipantKey& participant, std::string& error)
{
    if (!topology.groupCountValid || topology.mixType == KernelMixType::UNKNOWN) {
        error = "cross-core topology is incomplete";
        return false;
    }
    if (data.header.executor.blockType == ACLSAN_DEVICE_BLOCK_TYPE_AICORE_CUBE) {
        if (data.header.executor.blockId >= topology.groupCount || topology.aicPerGroup == 0) {
            error = "AIC blockId is outside launch topology";
            return false;
        }
        participant = {data.header.executor.blockId, ParticipantRole::AIC};
        return true;
    }
    if (data.header.executor.blockType != ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR || topology.aivPerGroup == 0 ||
        data.header.executor.blockId >= topology.expectedAivCount) {
        error = "AIV blockId or blockType is outside launch topology";
        return false;
    }
    participant.groupId = data.header.executor.blockId / topology.aivPerGroup;
    participant.role =
        topology.aivPerGroup == MIX_1_2_AIV_COUNT && data.header.executor.blockId % topology.aivPerGroup != 0 ?
            ParticipantRole::AIV1 :
            ParticipantRole::AIV0;
    return true;
}

SyncLedger::CanonicalCrossFlag SyncLedger::CanonicalizeMode4SetFlag(
    const ParticipantKey& participant, uint64_t rawFlagId)
{
    if (participant.role == ParticipantRole::AIC) {
        const uint32_t sourceFlagId = static_cast<uint32_t>(rawFlagId & 0x1fU);
        return {sourceFlagId, sourceFlagId & 0xfU, sourceFlagId >> 4U};
    }
    const uint32_t sourceFlagId = static_cast<uint32_t>(rawFlagId & 0xfU);
    const uint32_t aivIndex = participant.role == ParticipantRole::AIV1 ? 1U : 0U;
    return {sourceFlagId, sourceFlagId + 16U * aivIndex, aivIndex};
}

uint32_t SyncLedger::CanonicalizeLocalWaitFlag(const ParticipantKey& participant, uint32_t syncKind, uint64_t rawFlagId)
{
    if (syncKind == ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK && participant.role == ParticipantRole::AIC) {
        return static_cast<uint32_t>(rawFlagId & 0x1fU);
    }
    return static_cast<uint32_t>(rawFlagId & 0xfU);
}

bool SyncLedger::ValidateCrossInstruction(const AclsanDeviceSyncData& data, std::string& error)
{
    const bool isWait = data.action == ACLSAN_DEVICE_SYNC_ACTION_WAIT;
    const bool validCrossCoreSet =
        data.syncKind == ACLSAN_DEVICE_SYNC_KIND_CROSS_CORE && data.action == ACLSAN_DEVICE_SYNC_ACTION_SET &&
        (data.mode == ACLSAN_DEVICE_SYNC_MODE_GLOBAL || data.mode == ACLSAN_DEVICE_SYNC_MODE_GROUP_AIV ||
         data.mode == ACLSAN_DEVICE_SYNC_MODE_GROUP_AIC_AIV);
    const bool validIntraBlockSet = data.syncKind == ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK &&
                                    data.action == ACLSAN_DEVICE_SYNC_ACTION_SET &&
                                    data.mode == ACLSAN_DEVICE_SYNC_MODE_SINGLE_AIV;
    const bool valid = (IsCrossCoreSyncKind(data.syncKind) && isWait) || validCrossCoreSet || validIntraBlockSet;
    if (!valid) {
        error = "cross-core instruction/action/mode combination is inconsistent";
    }
    return valid;
}

void SyncLedger::AddGroupAivs(const LaunchTopology& topology, ParticipantSet& participants, uint32_t groupId)
{
    participants.insert({groupId, ParticipantRole::AIV0});
    if (topology.aivPerGroup == MIX_1_2_AIV_COUNT) {
        participants.insert({groupId, ParticipantRole::AIV1});
    }
}

bool SyncLedger::BuildGlobalCounterContributions(
    const LaunchTopology& topology, const ParticipantKey& participant, uint32_t sourceFlagId, uint32_t targetFlagId,
    std::vector<CounterContribution>& contributions, std::string& error)
{
    ParticipantSet required;
    constexpr auto mode = ACLSAN_DEVICE_SYNC_MODE_GLOBAL;
    if (participant.role == ParticipantRole::AIC && topology.aicPerGroup != 0U) {
        for (uint32_t group = 0; group < topology.groupCount; ++group) {
            required.insert({group, ParticipantRole::AIC});
        }
        for (uint32_t group = 0; group < topology.groupCount; ++group) {
            contributions.push_back(
                {{{group, ParticipantRole::AIC}, targetFlagId},
                 required,
                 sourceFlagId,
                 mode,
                 kGlobalGroup,
                 CrossDirection::ALL_AIC});
        }
    } else if (participant.role != ParticipantRole::AIC && topology.aivPerGroup != 0U) {
        for (uint32_t group = 0; group < topology.groupCount; ++group) {
            AddGroupAivs(topology, required, group);
        }
        for (const ParticipantKey& target : required) {
            contributions.push_back(
                {{target, targetFlagId}, required, sourceFlagId, mode, kGlobalGroup, CrossDirection::ALL_AIV});
        }
    } else {
        error = "mode0 participant class is incompatible with topology";
        return false;
    }
    return !contributions.empty();
}

std::string SyncLedger::DescribeUnsupportedCounterMode(
    const LaunchTopology& topology, const ParticipantKey& participant, uint32_t mode)
{
    std::ostringstream reason;
    switch (mode) {
        case ACLSAN_DEVICE_SYNC_MODE_GROUP_AIV:
            reason << "cross-core mode1 only synchronizes AIV participants within a MIX1:1 or MIX1:2 group; observed "
                   << "topology=" << KernelMixTypeName(topology.mixType)
                   << " and source=" << ParticipantSetText(ParticipantSet{participant});
            break;
        case ACLSAN_DEVICE_SYNC_MODE_GROUP_AIC_AIV:
            reason
                << "cross-core mode2 requires MIX1:1 or MIX1:2 topology for AIC-to-all-AIV synchronization; observed "
                << "topology=" << KernelMixTypeName(topology.mixType);
            break;
        case ACLSAN_DEVICE_SYNC_MODE_SINGLE_AIV:
            reason << "cross-core mode4 only supports MIX1:2 topology (__mix__(1, 2) / KERNEL_TYPE_MIX_AIC_1_2) "
                   << "for synchronization between one AIC and one selected AIV; observed topology="
                   << KernelMixTypeName(topology.mixType) << ". On the AIC side flagId 0-15 selects AIV0 and 16-31 "
                   << "selects AIV1; on the AIV side flagId must be 0-15";
            break;
        default:
            reason << "unsupported cross-core mode=" << mode << "; supported mode values are 0, 1, 2, and 4";
            break;
    }
    return reason.str();
}

bool SyncLedger::BuildCounterContributions(
    const LaunchSyncState& state, const ParticipantKey& participant, uint32_t mode, uint32_t sourceFlagId,
    uint32_t targetFlagId, uint32_t aivIndex, std::vector<CounterContribution>& contributions, std::string& error)
{
    const LaunchTopology& topology = state.topology;
    if (!topology.groupCountValid || topology.mixType == KernelMixType::UNKNOWN) {
        error = "cross-core topology is incomplete";
        return false;
    }
    const auto append = [&contributions, sourceFlagId, targetFlagId, mode](
                            const ParticipantKey& target, const ParticipantSet& required, uint32_t groupId,
                            CrossDirection direction) {
        CounterContribution contribution;
        contribution.targetCounter = {target, targetFlagId, SetCounterSpace(mode)};
        contribution.requiredSetParticipants = required;
        contribution.sourceFlagId = sourceFlagId;
        contribution.mode = mode;
        contribution.groupId = groupId;
        contribution.direction = direction;
        contributions.push_back(std::move(contribution));
    };
    const uint32_t groupId = participant.groupId;
    const bool isMixedGroup = topology.mixType == KernelMixType::MIX_1_1 || topology.mixType == KernelMixType::MIX_1_2;
    if (mode == ACLSAN_DEVICE_SYNC_MODE_GLOBAL) {
        return BuildGlobalCounterContributions(topology, participant, sourceFlagId, targetFlagId, contributions, error);
    }
    if (groupId >= topology.groupCount) {
        error = "cross-core groupId is outside launch topology";
        return false;
    } else if (mode == ACLSAN_DEVICE_SYNC_MODE_GROUP_AIV && isMixedGroup && participant.role != ParticipantRole::AIC) {
        ParticipantSet required;
        AddGroupAivs(topology, required, groupId);
        for (const ParticipantKey& target : required) {
            append(target, required, groupId, CrossDirection::AIV_TO_AIV);
        }
    } else if (mode == ACLSAN_DEVICE_SYNC_MODE_GROUP_AIC_AIV && isMixedGroup) {
        ParticipantSet required;
        if (participant.role == ParticipantRole::AIC) {
            required.insert(participant);
            ParticipantSet targets;
            AddGroupAivs(topology, targets, groupId);
            for (const ParticipantKey& target : targets) {
                append(target, required, groupId, CrossDirection::AIC_TO_AIV);
            }
        } else {
            AddGroupAivs(topology, required, groupId);
            append({groupId, ParticipantRole::AIC}, required, groupId, CrossDirection::AIV_TO_AIC);
        }
    } else if (
        mode == ACLSAN_DEVICE_SYNC_MODE_SINGLE_AIV && topology.mixType == KernelMixType::MIX_1_2 &&
        aivIndex < MIX_1_2_AIV_COUNT) {
        const ParticipantKey aiv{groupId, aivIndex == 0 ? ParticipantRole::AIV0 : ParticipantRole::AIV1};
        const ParticipantKey aic{groupId, ParticipantRole::AIC};
        ParticipantSet required;
        if (participant.role == ParticipantRole::AIC) {
            required.insert(aic);
            append(aiv, required, groupId, CrossDirection::AIC_TO_AIV);
        } else if (participant == aiv) {
            required.insert(aiv);
            append(aic, required, groupId, CrossDirection::AIV_TO_AIC);
        } else {
            error = "mode4 flag selects a different AIV participant";
            return false;
        }
    } else {
        error = DescribeUnsupportedCounterMode(topology, participant, mode);
        return false;
    }
    return !contributions.empty();
}

const char* SyncLedger::DirectionName(CrossDirection direction)
{
    switch (direction) {
        case CrossDirection::ALL_AIC:
            return "ALL_AIC";
        case CrossDirection::ALL_AIV:
            return "ALL_AIV";
        case CrossDirection::AIV_TO_AIV:
            return "AIV_TO_AIV";
        case CrossDirection::AIC_TO_AIV:
            return "AIC_TO_AIV";
        case CrossDirection::AIV_TO_AIC:
            return "AIV_TO_AIC";
        default:
            return "UNKNOWN";
    }
}

std::string SyncLedger::ParticipantSetText(const ParticipantSet& participants)
{
    std::vector<std::pair<uint32_t, ParticipantRole>> sorted;
    for (const auto& participant : participants) {
        sorted.emplace_back(participant.groupId, participant.role);
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& left, const auto& right) {
        return std::tie(left.first, left.second) < std::tie(right.first, right.second);
    });
    std::ostringstream output;
    output << '{';
    for (size_t index = 0; index < sorted.size(); ++index) {
        if (index != 0) {
            output << ',';
        }
        const char* role = sorted[index].second == ParticipantRole::AIC  ? "AIC" :
                           sorted[index].second == ParticipantRole::AIV0 ? "AIV0" :
                           sorted[index].second == ParticipantRole::AIV1 ? "AIV1" :
                                                                           "UNKNOWN";
        output << "group" << sorted[index].first << '/' << role;
    }
    output << '}';
    return output.str();
}

void SyncLedger::HandleFlagEvent(
    FlagState& state, const AclsanDeviceSyncData& data, const FlagPairKey& key, Reports& reports)
{
    if (data.action == ACLSAN_DEVICE_SYNC_ACTION_SET) {
        const auto [open, inserted] = state.pending.emplace(key, data);
        if (!inserted) {
            ++stats_.duplicateOpens;
            reports.push_back(BuildMismatch(
                data, &open->second, static_cast<uint32_t>(NpuCheckSyncMismatchReason::DUPLICATE_OPEN), key));
        } else {
            ++stats_.pendingOpens;
        }
        return;
    }
    const auto open = state.pending.find(key);
    if (data.action != ACLSAN_DEVICE_SYNC_ACTION_WAIT || open == state.pending.end()) {
        ++stats_.unmatchedCloses;
        reports.push_back(
            BuildMismatch(data, nullptr, static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNMATCHED_CLOSE), key));
    } else {
        state.pending.erase(open);
        ++stats_.matchedPairs;
        --stats_.pendingOpens;
    }
}

void SyncLedger::HandleSyncBufEvent(
    SyncBufState& state, const AclsanDeviceSyncData& data, const SyncBufPairKey& key, Reports& reports)
{
    if (data.action == ACLSAN_DEVICE_SYNC_ACTION_GET) {
        const SyncBufOccupancyKey occupancyKey = BuildSyncBufOccupancyKey(data);
        const auto active = state.activeSyncBufs.find(occupancyKey);
        if (active != state.activeSyncBufs.end()) {
            ++stats_.duplicateOpens;
            const auto& open = state.pending.at(active->second);
            reports.push_back(
                BuildMismatch(data, &open, static_cast<uint32_t>(NpuCheckSyncMismatchReason::DUPLICATE_OPEN), key));
        } else {
            state.pending.emplace(key, data);
            state.activeSyncBufs.emplace(occupancyKey, key);
            ++stats_.pendingOpens;
        }
        return;
    }
    const auto open = state.pending.find(key);
    if (data.action != ACLSAN_DEVICE_SYNC_ACTION_RELEASE || open == state.pending.end()) {
        ++stats_.unmatchedCloses;
        reports.push_back(
            BuildMismatch(data, nullptr, static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNMATCHED_CLOSE), key));
    } else {
        state.activeSyncBufs.erase(BuildSyncBufOccupancyKey(data));
        state.pending.erase(open);
        ++stats_.matchedPairs;
        --stats_.pendingOpens;
    }
}

bool SyncLedger::ValidateFlagMode(
    LaunchSyncState& state, const FlagUsageKey& key, uint32_t mode, const AclsanDeviceSyncData& trigger)
{
    if (mode == ACLSAN_DEVICE_SYNC_MODE_UNKNOWN) {
        return true;
    }
    CleanupFlagUsage(state, key);
    const auto usage = state.crossCore.flagUsage.find(key);
    if (usage == state.crossCore.flagUsage.end() || usage->second.activeMode == mode) {
        return true;
    }
    ++stats_.sequenceMismatches;
    std::ostringstream reason;
    const auto counter = state.crossCore.counters.find(key);
    const uint32_t counterValue = counter == state.crossCore.counters.end() ? 0U : counter->second.value;
    reason << "FLAG_MODE_SWITCH_BEFORE_COMPLETION participant=" << ParticipantSetText(ParticipantSet{key.target})
           << " flagId=" << key.flagId << " activeMode=" << usage->second.activeMode << " newMode=" << mode
           << " pendingSetRounds=" << usage->second.pendingSetRoundRefs << " remainingCount=" << counterValue
           << "; complete all SET aggregation and consume the remaining counter count before changing mode";
    state.reports.push_back(BuildSequence(trigger, reason.str()));
    return false;
}

void SyncLedger::CleanupFlagUsage(LaunchSyncState& state, const FlagUsageKey& key)
{
    const auto usage = state.crossCore.flagUsage.find(key);
    if (usage == state.crossCore.flagUsage.end() || usage->second.pendingSetRoundRefs != 0) {
        return;
    }
    const auto counter = state.crossCore.counters.find(key);
    if (counter == state.crossCore.counters.end() || counter->second.value == 0) {
        state.crossCore.flagUsage.erase(usage);
    }
}

void SyncLedger::ActivateSetRoundUsage(LaunchSyncState& state, const SetChannelKey& key, const SetRound& round)
{
    const CounterSpace space = SetCounterSpace(key.mode);
    std::unordered_set<FlagUsageKey, FlagUsageKeyHash> usageKeys;
    for (const ParticipantKey& participant : round.expectedSet) {
        usageKeys.insert({participant, key.sourceFlagId, space});
    }
    usageKeys.insert({key.target, key.flagId, space});
    for (const FlagUsageKey& usageKey : usageKeys) {
        FlagUsageState& usage = state.crossCore.flagUsage[usageKey];
        usage.activeMode = key.mode;
        ++usage.pendingSetRoundRefs;
    }
}

void SyncLedger::ReleaseSetRoundUsage(LaunchSyncState& state, const SetChannelKey& key, const SetRound& round)
{
    const CounterSpace space = SetCounterSpace(key.mode);
    std::unordered_set<FlagUsageKey, FlagUsageKeyHash> usageKeys;
    for (const ParticipantKey& participant : round.expectedSet) {
        usageKeys.insert({participant, key.sourceFlagId, space});
    }
    usageKeys.insert({key.target, key.flagId, space});
    for (const FlagUsageKey& usageKey : usageKeys) {
        auto usage = state.crossCore.flagUsage.find(usageKey);
        if (usage != state.crossCore.flagUsage.end() && usage->second.pendingSetRoundRefs != 0) {
            --usage->second.pendingSetRoundRefs;
        }
        CleanupFlagUsage(state, usageKey);
    }
}

void SyncLedger::ProduceCounterToken(
    LaunchSyncState& state, const CounterContribution& contribution, const AclsanDeviceSyncData& trigger)
{
    CounterState& counter = state.crossCore.counters[contribution.targetCounter];
    ++stats_.producedCrossTokens;
    if (!counter.pendingWaits.empty()) {
        counter.pendingWaits.pop_front();
        ++stats_.consumedCrossTokens;
        return;
    }
    counter.lastProducer = trigger;
    // Per-core trace delivery can put SET callbacks ahead of earlier peer WAITs.
    // Keep every token for pairing regardless of the hardware counter limit.
    ++counter.value;
    FlagUsageState& usage = state.crossCore.flagUsage[contribution.targetCounter];
    usage.activeMode = contribution.mode;
}

void SyncLedger::ProcessCrossSet(
    LaunchSyncState& state, const ParticipantKey& participant, const AclsanDeviceSyncData& data,
    const CanonicalCrossFlag& flag)
{
    std::vector<CounterContribution> contributions;
    std::string error;
    if (!BuildCounterContributions(
            state, participant, data.mode, flag.sourceFlagId, flag.targetFlagId, flag.aivIndex, contributions, error)) {
        ++stats_.invalidArguments;
        state.reports.push_back(BuildInvalid(data, error));
        return;
    }

    std::unordered_set<FlagUsageKey, FlagUsageKeyHash> affectedUsage;
    for (const CounterContribution& contribution : contributions) {
        affectedUsage.insert(contribution.targetCounter);
        for (const ParticipantKey& source : contribution.requiredSetParticipants) {
            affectedUsage.insert({source, contribution.sourceFlagId, contribution.targetCounter.space});
        }
    }
    for (const FlagUsageKey& usageKey : affectedUsage) {
        if (!ValidateFlagMode(state, usageKey, data.mode, data)) {
            return;
        }
    }

    for (const CounterContribution& contribution : contributions) {
        const SetChannelKey key{contribution.mode,         contribution.targetCounter.flagId,
                                contribution.sourceFlagId, contribution.groupId,
                                contribution.direction,    contribution.targetCounter.target};
        SetChannelState& channel = state.crossCore.pendingSetRounds[key];
        const uint64_t roundId = channel.setOccurrences[participant]++;
        auto [roundIt, inserted] = channel.pendingRounds.try_emplace(roundId);
        SetRound& round = roundIt->second;
        if (inserted) {
            round.expectedSet = contribution.requiredSetParticipants;
            round.firstEvent = data;
            ActivateSetRoundUsage(state, key, round);
        }
        round.actualSet.insert(participant);
        if (!SetEquals(round.expectedSet, round.actualSet)) {
            continue;
        }
        SetRound completed = std::move(round);
        channel.pendingRounds.erase(roundIt);
        ReleaseSetRoundUsage(state, key, completed);
        ProduceCounterToken(state, contribution, data);
        ++stats_.matchedCrossRounds;
    }
}

void SyncLedger::ProcessCrossWait(
    LaunchSyncState& state, const ParticipantKey& participant, const AclsanDeviceSyncData& data, uint32_t flagId)
{
    const CounterSpace space = IsMode4WaitInstruction(data) ? CounterSpace::INTRA_BLOCK : CounterSpace::FFTS;
    const CounterKey key{participant, flagId, space};
    CounterState& counter = state.crossCore.counters[key];
    if (counter.value != 0) {
        --counter.value;
        ++stats_.consumedCrossTokens;
        CleanupFlagUsage(state, key);
        return;
    }

    // Device trace records are drained per physical-core slice, so a peer SET may be delivered later.
    // This queue is only a deferred debit on this local counter; it is not a WAIT participant round.
    counter.pendingWaits.push_back(data);
}

void SyncLedger::HandleCrossCoreEvent(LaunchSyncState& state, const AclsanDeviceSyncData& data)
{
    ParticipantKey participant;
    std::string error;
    if (!ResolveParticipant(state.topology, data, participant, error)) {
        ++stats_.invalidArguments;
        state.reports.push_back(BuildInvalid(data, error));
        return;
    }
    if (!ValidateCrossInstruction(data, error)) {
        ++stats_.invalidArguments;
        state.reports.push_back(BuildInvalid(data, error));
        return;
    }
    if (data.action == ACLSAN_DEVICE_SYNC_ACTION_SET) {
        const CanonicalCrossFlag flag = data.mode == ACLSAN_DEVICE_SYNC_MODE_SINGLE_AIV ?
                                            CanonicalizeMode4SetFlag(participant, data.objectId) :
                                            CanonicalCrossFlag{
                                                static_cast<uint32_t>(data.objectId & 0xfU),
                                                static_cast<uint32_t>(data.objectId & 0xfU), kInvalidAivIndex};
        ProcessCrossSet(state, participant, data, flag);
    } else {
        ProcessCrossWait(
            state, participant, data, CanonicalizeLocalWaitFlag(participant, data.syncKind, data.objectId));
    }
}

void SyncLedger::ProcessSyncEvent(LaunchSyncState& state, const AclsanDeviceSyncData& data)
{
    switch (data.syncKind) {
        case ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG:
            HandleFlagEvent(state.flags, data, FlagPairKey::FromCbdata(data), state.reports);
            break;
        case ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF:
            HandleSyncBufEvent(state.syncBufs, data, SyncBufPairKey::FromCbdata(data), state.reports);
            break;
        case ACLSAN_DEVICE_SYNC_KIND_CROSS_CORE:
        case ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK:
            HandleCrossCoreEvent(state, data);
            break;
        default:
            ++stats_.invalidArguments;
            state.reports.push_back(BuildInvalid(data, "unknown synchronization kind"));
            break;
    }
}

void SyncLedger::OnDeviceSync(const AclsanDeviceSyncData& data)
{
    ++stats_.syncEvents;
    const auto state = launchStates_.find(data.header.launchId);
    if (state == launchStates_.end()) {
        observationComplete_ = false;
        ++stats_.invalidArguments;
        orphanReports_.push_back(BuildInvalid(
            data, finalizedLaunches_.count(data.header.launchId) != 0 ?
                      "DEVICE_SYNC arrived after launch finalization" :
                      "DEVICE_SYNC arrived before launch callback"));
        return;
    }
    ProcessSyncEvent(state->second, data);
}

void SyncLedger::SimtBlock::ObserveOrder(uint32_t tid, uint64_t pc)
{
    // Each lane FIFO preserves its own order. Keep one reference PC per round across all lanes.
    const size_t round = nextRound[tid]++;
    if (round == roundPcs.size() && divergentPcs.empty()) {
        roundPcs.push_back(pc);
    } else if (round < roundPcs.size() && roundPcs[round] != pc) {
        // A slower lane may reveal an earlier divergence. All prior arrivals there agreed.
        divergentPcs.assign(nextRound.size(), roundPcs[round]);
        roundPcs.resize(round);
        divergentPcs[tid] = pc;
    } else if (!divergentPcs.empty() && round == roundPcs.size()) {
        divergentPcs[tid] = pc;
    }
}

bool SyncLedger::LaunchSyncState::RecordCall(const AclsanDeviceSimtSyncData& event)
{
    const auto core = event.header.executor.phyCoreId;
    const auto invocation = event.simt.invocationId;
    // The low word counts all scalar records on this core, including every SIMT_CALL.
    const auto sequence = static_cast<uint32_t>(event.header.instrExecId);
    if (core >= aclsan::ASCSAN_PHYSICAL_CORE_SLOT_COUNT || invocation == 0 || invocation > sequence) {
        return false;
    }
    if (simtCalls.empty()) {
        simtCalls.resize(aclsan::ASCSAN_PHYSICAL_CORE_SLOT_COUNT);
    }
    auto& calls = simtCalls[core];
    if (calls.size() < invocation) {
        calls.resize(invocation);
    }
    calls[invocation - 1] = {event.header.pc, event.header.instrExecId};
    return true;
}

SyncLedger::SimtCallInfo SyncLedger::LaunchSyncState::FindCall(const AclsanDeviceSimtSyncData& event) const
{
    const auto core = event.header.executor.phyCoreId;
    const auto invocation = event.simt.invocationId;
    if (core >= simtCalls.size() || invocation == 0 || invocation > simtCalls[core].size()) {
        return {};
    }
    return simtCalls[core][invocation - 1];
}

bool SyncLedger::OnSimtSync(const AclsanDeviceSimtSyncData& data)
{
    const auto launch = launchStates_.find(data.header.launchId);
    if (launch == launchStates_.end()) {
        observationComplete_ = false;
        ++stats_.invalidArguments;
        return false;
    }
    auto& state = launch->second;
    if (data.syncKind == ACLSAN_SIMT_SYNC_CALL) {
        if (!state.RecordCall(data)) {
            ++stats_.invalidArguments;
            return false;
        }
        return true;
    }
    const auto& simt = data.simt;
    const auto& core = data.header.executor;
    auto& block = state.simtBlocks[{core.phyCoreId, simt.invocationId, core.blockId}];
    const auto& first = block.barriers.empty() ? simt : block.barriers.begin()->second.firstEvent.simt;
    const uint64_t xy = static_cast<uint64_t>(simt.blockDimX) * simt.blockDimY;
    if (simt.threadX >= simt.blockDimX || simt.threadY >= simt.blockDimY || simt.threadZ >= simt.blockDimZ ||
        xy > aclsan::ASCSAN_SIMT_THREADS_PER_CORE / simt.blockDimZ || first.blockDimX != simt.blockDimX ||
        first.blockDimY != simt.blockDimY || first.blockDimZ != simt.blockDimZ) {
        state.simtIncomplete = true;
        observationComplete_ = false;
        ++stats_.invalidArguments;
        return false;
    }
    if (block.nextRound.empty()) {
        block.nextRound.resize(xy * simt.blockDimZ);
    }
    auto& barrier = block.barriers[data.header.pc];
    if (barrier.counts.empty()) {
        barrier.firstEvent = data;
        barrier.counts.resize(xy * simt.blockDimZ);
    }
    const uint32_t tid = simt.threadX + simt.blockDimX * (simt.threadY + simt.blockDimY * simt.threadZ);
    ++barrier.counts[tid];
    block.ObserveOrder(tid, data.header.pc);
    ++stats_.simtBarriers;
    return true;
}

void SyncLedger::FinalizeSimtBarriers(LaunchSyncState& state, Reports& reports)
{
    const auto emit = [&](const AclsanDeviceSimtSyncData& event, NpuCheckSimtBarrierError detail) {
        const auto& simt = event.simt;
        NpuCheckSyncPoint trigger{};
        trigger.operation = "thread block barrier";
        trigger.hasExecContext = true;
        trigger.exec = ExecContext(event.header);
        trigger.exec.kernelName = state.kernelName;
        Report report = BuildReportBase(
            std::move(trigger), NpuCheckReportPattern::SYNCCHECK_SIMT_BARRIER_MISMATCH,
            NpuCheckSyncPrimitiveKind::BARRIER, NpuCheckSyncDetailKind::SIMT_BARRIER);
        report.hasRelatedPoint = true;
        report.relatedPoint.operation = "SIMT_CALL";
        report.relatedPoint.hasExecContext = true;
        report.relatedPoint.exec = report.common.exec;
        // Scalar and SIMT records drain independently. Resolve the site only when reporting.
        const auto call = state.FindCall(event);
        report.relatedPoint.exec.pc = call.pc;
        report.relatedPoint.exec.instrExecId = call.instrExecId;
        report.relatedPoint.exec.pipeId = ACLSAN_DEVICE_PIPE_SCALAR;
        report.relatedPoint.exec.pipeName = detail::DevicePipelineName(ACLSAN_DEVICE_PIPE_SCALAR);
        detail.invocationId = simt.invocationId;
        detail.blockDimX = simt.blockDimX;
        detail.blockDimY = simt.blockDimY;
        detail.blockDimZ = simt.blockDimZ;
        report.detail = std::move(detail);
        reports.push_back(std::move(report));
        ++stats_.simtBarrierMismatches;
    };
    for (auto& [key, block] : state.simtBlocks) {
        const auto before = reports.size();
        for (auto& [pc, barrier] : block.barriers) {
            if (std::adjacent_find(barrier.counts.begin(), barrier.counts.end(), std::not_equal_to<>()) !=
                barrier.counts.end()) {
                NpuCheckSimtBarrierError detail;
                detail.counts = std::move(barrier.counts);
                emit(barrier.firstEvent, std::move(detail));
            }
        }
        if (reports.size() == before && !block.divergentPcs.empty()) {
            const auto& event = block.barriers.at(block.divergentPcs.front()).firstEvent;
            NpuCheckSimtBarrierError detail;
            detail.divergentRound = block.roundPcs.size() + 1;
            detail.divergentPcs = std::move(block.divergentPcs);
            emit(event, std::move(detail));
        }
    }
}

void SyncLedger::FinalizeCrossCore(LaunchSyncState& state, Reports& reports)
{
    for (const auto& channelEntry : state.crossCore.pendingSetRounds) {
        for (const auto& roundEntry : channelEntry.second.pendingRounds) {
            ++stats_.participantMismatches;
            reports.push_back(BuildParticipantMismatch(
                channelEntry.first, roundEntry.first, roundEntry.second, roundEntry.second.firstEvent));
        }
    }
    for (const auto& counterEntry : state.crossCore.counters) {
        const CounterKey& key = counterEntry.first;
        const CounterState& counter = counterEntry.second;
        if (counter.value != 0) {
            stats_.unconsumedSyncTokens += counter.value;
            ++stats_.unconsumedSyncTokenReports;
            reports.push_back(BuildCrossTokenMismatch(
                key, counter, counter.lastProducer, static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNCONSUMED_OPEN),
                counter.value));
        }
        for (const AclsanDeviceSyncData& wait : counter.pendingWaits) {
            ++stats_.waitWithoutSyncTokens;
            reports.push_back(BuildCrossTokenMismatch(
                key, counter, wait, static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNMATCHED_CLOSE), 0));
        }
    }
}

std::vector<SyncLedger::Report> SyncLedger::OnSynchronization() { return FinalizeLaunches(nullptr, false); }

std::vector<SyncLedger::Report> SyncLedger::OnSynchronization(void* stream) { return FinalizeLaunches(stream, true); }

void SyncLedger::FinalizeLaunch(LaunchSyncState& state, Reports& reports)
{
    // Both streams have finished. Count missing sites even for balanced barriers or an incomplete launch.
    uint64_t missing = 0;
    const AclsanDeviceSimtSyncData* firstMissing = nullptr;
    for (const auto& entry : state.simtBlocks) {
        const auto& barriers = entry.second.barriers;
        if (barriers.empty()) {
            continue;
        }
        const auto& event = barriers.begin()->second.firstEvent;
        if ((event.header.flags & ACLSAN_DEVICE_EVENT_FLAG_SIMT_CALL_EXPECTED) != 0U &&
            state.FindCall(event).pc == 0U) {
            if (firstMissing == nullptr) {
                firstMissing = &event;
            }
            ++missing;
        }
    }
    if (firstMissing != nullptr) {
        ASCTOOL_WARNING(
            "SIMT Call PC unavailable: launch=%llu core=%u block=%u invocation=%llu missing_blocks=%llu",
            static_cast<unsigned long long>(state.launchId), firstMissing->header.executor.phyCoreId,
            firstMissing->header.executor.blockId, static_cast<unsigned long long>(firstMissing->simt.invocationId),
            static_cast<unsigned long long>(missing));
    }
    for (Report& report : state.reports)
        reports.push_back(std::move(report));
    const auto reportPending = [this, &reports](const auto& pending) {
        for (const auto& entry : pending) {
            ++stats_.unconsumedOpens;
            reports.push_back(BuildMismatch(
                entry.second, nullptr, static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNCONSUMED_OPEN),
                entry.first));
        }
    };
    reportPending(state.flags.pending);
    reportPending(state.syncBufs.pending);
    FinalizeCrossCore(state, reports);
    stats_.pendingOpens -= state.flags.pending.size() + state.syncBufs.pending.size();
    finalizedLaunches_.insert(state.launchId);
}

std::vector<SyncLedger::Report> SyncLedger::OnOperatorComplete(uint64_t launchId, bool complete)
{
    Reports reports;
    auto retained = orphanReports_.begin();
    for (auto item = orphanReports_.begin(); item != orphanReports_.end(); ++item) {
        if (item->common.exec.launchId == launchId) {
            reports.push_back(std::move(*item));
        } else {
            if (retained != item) {
                *retained = std::move(*item);
            }
            ++retained;
        }
    }
    orphanReports_.erase(retained, orphanReports_.end());
    const auto state = launchStates_.find(launchId);
    if (state != launchStates_.end()) {
        if (complete && !state->second.simtIncomplete) {
            FinalizeSimtBarriers(state->second, reports);
        }
        FinalizeLaunch(state->second, reports);
        launchStates_.erase(state);
    } else if (finalizedLaunches_.count(launchId) == 0) {
        observationComplete_ = false;
        ++stats_.invalidArguments;
    }
    return reports;
}

std::vector<SyncLedger::Report> SyncLedger::FinalizeLaunches(void* stream, bool filterByStream)
{
    ++stats_.synchronizationEvents;
    Reports reports = std::move(orphanReports_);
    orphanReports_.clear();
    for (auto stateEntry = launchStates_.begin(); stateEntry != launchStates_.end();) {
        LaunchSyncState& state = stateEntry->second;
        if (filterByStream && state.stream != stream) {
            ++stateEntry;
            continue;
        }
        FinalizeLaunch(state, reports);
        stateEntry = launchStates_.erase(stateEntry);
    }
    return reports;
}

SynccheckStats SyncLedger::Stats() const { return stats_; }

std::optional<LaunchTopology> SyncLedger::TopologyForLaunch(uint64_t launchId) const
{
    const auto state = launchStates_.find(launchId);
    if (state == launchStates_.end()) {
        return std::nullopt;
    }
    return state->second.topology;
}

std::optional<uint32_t> SyncLedger::CrossCounterValue(
    uint64_t launchId, uint32_t groupId, ParticipantRole role, uint32_t flagId) const
{
    const auto state = launchStates_.find(launchId);
    if (state == launchStates_.end()) {
        return std::nullopt;
    }
    uint32_t value = 0;
    const auto& counters = state->second.crossCore.counters;
    for (const auto space : {CounterSpace::FFTS, CounterSpace::INTRA_BLOCK}) {
        const auto counter = counters.find({{groupId, role}, flagId, space});
        if (counter != counters.end()) {
            value += counter->second.value;
        }
    }
    return value;
}

size_t SyncLedger::PendingCrossSetRoundCount(uint64_t launchId) const
{
    const auto state = launchStates_.find(launchId);
    if (state == launchStates_.end()) {
        return 0;
    }
    size_t count = 0;
    for (const auto& channel : state->second.crossCore.pendingSetRounds) {
        count += channel.second.pendingRounds.size();
    }
    return count;
}

NpuCheckSyncPoint SyncLedger::ActualPoint(const AclsanDeviceSyncData& data)
{
    NpuCheckSyncPoint point{};
    point.operation = OperationName(data);
    point.hasExecContext = true;
    point.exec = ExecContext(data);
    return point;
}

NpuCheckSyncPoint SyncLedger::ExpectedPoint(const AclsanDeviceSyncData& data, uint32_t reason)
{
    NpuCheckSyncPoint point{};
    point.operation = ExpectedOperation(data, reason);
    return point;
}

SyncLedger::Report SyncLedger::BuildReportBase(
    NpuCheckSyncPoint trigger, NpuCheckReportPattern pattern, NpuCheckSyncPrimitiveKind primitiveKind,
    NpuCheckSyncDetailKind detailKind)
{
    Report report{};
    report.common.tool = ReportTool::SYNCCHECK;
    report.common.severity = ReportSeverity::ERROR;
    report.common.pattern = pattern;
    report.common.flags = kNpuCheckReportCommonHasExecContext;
    report.primitiveKind = primitiveKind;
    report.detailKind = detailKind;
    report.triggerPoint = std::move(trigger);
    report.common.exec = report.triggerPoint.exec;
    return report;
}

SyncLedger::Report SyncLedger::BuildMismatchBase(
    const AclsanDeviceSyncData& trigger, const AclsanDeviceSyncData* related, uint32_t reason)
{
    const NpuCheckSyncPrimitiveKind primitiveKind =
        trigger.syncKind == ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG ? NpuCheckSyncPrimitiveKind::SET_WAIT_FLAG :
        IsCrossCoreSyncKind(trigger.syncKind)                     ? NpuCheckSyncPrimitiveKind::SYNC_OBJECT :
                                                                    NpuCheckSyncPrimitiveKind::GET_RLS_BUF;
    Report report = BuildReportBase(
        ActualPoint(trigger), NpuCheckReportPattern::SYNCCHECK_PAIRING_MISMATCH, primitiveKind,
        NpuCheckSyncDetailKind::PAIRING);
    report.hasRelatedPoint = true;
    report.relatedPoint = related == nullptr ? ExpectedPoint(trigger, reason) : ActualPoint(*related);
    return report;
}

SyncLedger::Report SyncLedger::BuildMismatch(
    const AclsanDeviceSyncData& trigger, const AclsanDeviceSyncData* related, uint32_t reason, const FlagPairKey& key)
{
    Report report = BuildMismatchBase(trigger, related, reason);
    NpuCheckSyncPairingError detail{};
    detail.reason = static_cast<NpuCheckSyncMismatchReason>(reason);
    detail.key.pairKind = NpuCheckSyncPairKind::SET_WAIT_FLAG;
    detail.key.srcPipe = key.srcPipe;
    detail.key.dstPipe = key.dstPipe;
    detail.key.id = key.objectId;
    report.detail = detail;
    return report;
}

SyncLedger::Report SyncLedger::BuildMismatch(
    const AclsanDeviceSyncData& trigger, const AclsanDeviceSyncData* related, uint32_t reason,
    const SyncBufPairKey& key)
{
    Report report = BuildMismatchBase(trigger, related, reason);
    NpuCheckSyncPairingError detail{};
    detail.reason = static_cast<NpuCheckSyncMismatchReason>(reason);
    detail.key.pairKind = NpuCheckSyncPairKind::GET_RLS_BUF;
    detail.key.dstPipe = key.pipe;
    detail.key.mode = key.mode;
    detail.key.id = key.objectId;
    report.detail = detail;
    return report;
}

SyncLedger::Report SyncLedger::BuildInvalid(const AclsanDeviceSyncData& trigger, const std::string& reason)
{
    const NpuCheckSyncPrimitiveKind primitiveKind = IsCrossCoreSyncKind(trigger.syncKind) ?
                                                        NpuCheckSyncPrimitiveKind::BARRIER :
                                                        NpuCheckSyncPrimitiveKind::SYNC_OBJECT;
    Report report = BuildReportBase(
        ActualPoint(trigger), NpuCheckReportPattern::SYNCCHECK_INVALID_ARGUMENT, primitiveKind,
        NpuCheckSyncDetailKind::OBJECT);
    NpuCheckSyncObjectError detail{};
    detail.reason = reason;
    detail.objectId = trigger.objectId;
    report.detail = std::move(detail);
    return report;
}

SyncLedger::Report SyncLedger::BuildSequence(const AclsanDeviceSyncData& trigger, const std::string& reason)
{
    Report report = BuildReportBase(
        ActualPoint(trigger), NpuCheckReportPattern::SYNCCHECK_INSTRUCTION_SEQUENCE_MISMATCH,
        NpuCheckSyncPrimitiveKind::INSTRUCTION_SEQUENCE, NpuCheckSyncDetailKind::SEQUENCE);
    report.hasRelatedPoint = true;
    report.relatedPoint.operation = "CROSS_CORE_PEER";
    NpuCheckSyncSequenceError detail{};
    detail.reason = reason;
    report.detail = std::move(detail);
    return report;
}

SyncLedger::Report SyncLedger::BuildParticipantMismatch(
    const SetChannelKey& key, uint64_t roundId, const SetRound& round, const AclsanDeviceSyncData& trigger)
{
    ParticipantSet missingSet;
    for (const ParticipantKey& participant : round.expectedSet) {
        if (round.actualSet.count(participant) == 0) {
            missingSet.insert(participant);
        }
    }
    std::ostringstream reason;
    reason << "mode=" << key.mode << " flagId=" << key.flagId << " groupId=" << key.groupId << " roundId=" << roundId
           << " direction=" << DirectionName(key.direction)
           << " target=" << ParticipantSetText(ParticipantSet{key.target})
           << " expectedSet=" << ParticipantSetText(round.expectedSet)
           << " actualSet=" << ParticipantSetText(round.actualSet) << " missingSet=" << ParticipantSetText(missingSet);

    Report report = BuildReportBase(
        ActualPoint(trigger), NpuCheckReportPattern::SYNCCHECK_PARTICIPANT_MISMATCH, NpuCheckSyncPrimitiveKind::BARRIER,
        NpuCheckSyncDetailKind::BARRIER);
    NpuCheckSyncBarrierError detail{};
    detail.reason = reason.str();
    detail.scope = DirectionName(key.direction);
    detail.objectId = key.flagId;
    report.detail = std::move(detail);
    return report;
}

SyncLedger::Report SyncLedger::BuildCrossTokenMismatch(
    const CounterKey& key, const CounterState& counter, const AclsanDeviceSyncData& trigger, uint32_t reason,
    uint32_t tokenCount)
{
    Report report = BuildMismatchBase(trigger, nullptr, reason);
    NpuCheckSyncPairingError detail{};
    detail.reason = static_cast<NpuCheckSyncMismatchReason>(reason);
    detail.key.pairKind = NpuCheckSyncPairKind::CROSS_CORE_TOKEN;
    detail.key.mode = reason == static_cast<uint32_t>(NpuCheckSyncMismatchReason::UNMATCHED_CLOSE) ?
                          trigger.mode :
                          counter.lastProducer.mode;
    detail.key.id = key.flagId;
    detail.key.groupId = key.target.groupId;
    detail.key.participantRole = static_cast<uint32_t>(key.target.role);
    detail.key.tokenCount = tokenCount;
    report.detail = detail;
    return report;
}

} // namespace npucheck

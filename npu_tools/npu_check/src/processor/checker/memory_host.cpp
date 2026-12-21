/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "checker/memory_analysis.h"
#include <cstring>
#include <iterator>

namespace npucheck {
bool MemoryAnalysis::SubmitH2D(const AclsanMemoryAsyncWriteData& data)
{
    if (data.bytes == 0) {
        return true;
    }
    const auto address = reinterpret_cast<uintptr_t>(data.destination);
    const auto resource = Classify(0, {data.deviceId, address, data.bytes});
    if (data.common.correlationId == 0 || data.bytes > UINT64_MAX - address || resource.status != RangeStatus::VALID ||
        !resource.allocation) {
        complete_ = false;
        incompleteReasons_.insert("async_h2d_destination_unknown");
        return true;
    }
    const auto stream = order_.StreamActor(data.stream);
    order_.JoinNode(stream, currentHostNode_);
    const auto node = order_.Issue(stream);
    if (!order_.Complete() || initializationCount_ >= limits_.InitializationRecordBudget()) {
        complete_ = false;
        incompleteReasons_.insert("async_h2d_history_capacity");
        return true;
    }
    auto& nodes = h2dNodes_[data.stream];
    if (!nodes.empty() && nodes.rbegin()->first >= data.common.correlationId) {
        complete_ = false;
        incompleteReasons_.insert("async_h2d_order_unknown");
        return true;
    }
    nodes.emplace(data.common.correlationId, node);
    AddInitialization(data.deviceId, {address, address + data.bytes}, node, resource.allocation->allocSequence);
    return true;
}

void MemoryAnalysis::JoinH2D(const AclsanSynchronizeData& sync, HostOrder::ActorId actor)
{
    if (sync.common.size < sizeof(AclsanStreamSyncData)) {
        return;
    }
    const auto found = h2dNodes_.find(sync.stream);
    if (found == h2dNodes_.end()) {
        return;
    }
    const auto frontier = reinterpret_cast<const AclsanStreamSyncData*>(&sync)->asyncWriteFrontier;
    const auto& nodes = found->second;
    const auto end = nodes.upper_bound(frontier);
    if (end != nodes.begin()) {
        order_.JoinNode(actor, std::prev(end)->second);
    }
}

bool MemoryAnalysis::IsLegacyMemcpy(AclsanCallbackId id, const AclsanCallbackCommonData& common) const
{
    return managed_ && id == ACLSAN_CBID_MEMORY_WRITE_END && common.apiName != nullptr &&
           std::strcmp(common.apiName, "aclrtMemcpy") == 0;
}

void MemoryAnalysis::HostOperand(uint32_t device, uint64_t address, uint64_t bytes, uint32_t mode, const char* apiName)
{
    HostAccess access{
        {device, address, bytes, mode, currentHostNode_, apiName != nullptr ? apiName : "host memory operation"},
        Classify(0, {device, address, bytes})};
    if (mode == ACLSAN_DEVICE_MEMORY_ACCESS_WRITE && bytes != 0 && access.resource.status == RangeStatus::VALID &&
        access.resource.allocation) {
        AddInitialization(
            device, {address, address + bytes}, currentHostNode_, access.resource.allocation->allocSequence);
    }
    if (!checkHostAccesses_) {
        return;
    }
    // Runtime may infer memcpy direction from the pointers and ignore kind.
    // An untracked operand is not proof that a host pointer is invalid GM.
    if (access.resource.status == RangeStatus::UNKNOWN)
        access.resource.status = RangeStatus::AMBIGUOUS;
    hostOperations_.push_back(std::move(access));
}

bool MemoryAnalysis::HostTransfer(const AclsanMemoryTransferData& transfer)
{
    if (transfer.common.size < sizeof(transfer) || transfer.kind < ACLSAN_MEMORY_TRANSFER_HOST_TO_DEVICE ||
        transfer.kind > ACLSAN_MEMORY_TRANSFER_DEVICE_TO_DEVICE)
        return false;
    if (checkHostAccesses_ && transfer.kind != ACLSAN_MEMORY_TRANSFER_HOST_TO_DEVICE)
        HostOperand(
            transfer.deviceId, reinterpret_cast<uintptr_t>(transfer.source), transfer.bytes,
            ACLSAN_DEVICE_MEMORY_ACCESS_READ, transfer.common.apiName);
    if (transfer.kind != ACLSAN_MEMORY_TRANSFER_DEVICE_TO_HOST)
        HostOperand(
            transfer.deviceId, reinterpret_cast<uintptr_t>(transfer.destination), transfer.bytes,
            ACLSAN_DEVICE_MEMORY_ACCESS_WRITE, transfer.common.apiName);
    return true;
}
} // namespace npucheck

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

namespace npucheck {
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

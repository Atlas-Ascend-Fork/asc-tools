/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "npu_compute_log.h"
#include "replay_memory.h"

namespace aclpti::profiling {

void ReplayMemory::Track(void* address, std::size_t size, const std::function<aclError(void**)>& allocate)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto& buffer = buffers_.emplace(address, ShadowBuffer{nullptr, size}).first->second;
    if (acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFree) == nullptr) {
        return;
    }
    const auto status = allocate(&buffer.before);
    if (status != ACL_SUCCESS) {
        buffer.before = nullptr;
        ASCTOOL_WARNING("[aclpti] snapshot allocation failed address=%p size=%zu status=%d", address, size, status);
    }
}

void ReplayMemory::ReleaseBuffer(const ShadowBuffer& buffer)
{
    const auto release = reinterpret_cast<aclrtFreeFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtFree));
    if (release == nullptr || buffer.before == nullptr) {
        return;
    }
    const aclError status = release(buffer.before);
    if (status != ACL_SUCCESS) {
        ASCTOOL_WARNING("[aclpti] snapshot free failed address=%p status=%d", buffer.before, status);
    }
}

void ReplayMemory::Release(void* address)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entry = buffers_.find(address);
    if (entry != buffers_.end()) {
        ReleaseBuffer(entry->second);
        buffers_.erase(entry);
    }
}

void ReplayMemory::ReleaseAll()
{
    for (const auto& entry : buffers_) {
        ReleaseBuffer(entry.second);
    }
    buffers_.clear();
}

aclptiResult ReplayMemory::CopySnapshot(bool capture) const
{
    const auto copy = reinterpret_cast<aclrtMemcpyFunc>(acltoolGetOriginalRuntimeApi(ACL_RT_API_aclrtMemcpy));
    if (copy == nullptr) {
        return ACLPTI_ERROR_PROFILING_FAILED;
    }
    for (const auto& [origin, buffer] : buffers_) {
        if (buffer.before == nullptr) {
            return ACLPTI_ERROR_PROFILING_FAILED;
        }
        void* destination = capture ? buffer.before : origin;
        const void* source = capture ? origin : buffer.before;
        const aclError status = copy(destination, buffer.size, source, buffer.size, ACL_MEMCPY_DEVICE_TO_DEVICE);
        if (status != ACL_SUCCESS) {
            ASCTOOL_ERROR("[aclpti] snapshot copy failed address=%p capture=%d status=%d", origin, capture, status);
            return ACLPTI_ERROR_PROFILING_FAILED;
        }
    }
    return ACLPTI_SUCCESS;
}

aclptiResult ReplayMemory::CaptureBefore() const { return CopySnapshot(true); }
aclptiResult ReplayMemory::Restore() const { return CopySnapshot(false); }

} // namespace aclpti::profiling

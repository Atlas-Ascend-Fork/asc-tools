/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
/**
 * @file replay_memory.h
 * @brief Captures and restores device allocations around kernel replay.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_REPLAY_MEMORY_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_REPLAY_MEMORY_H

#include "aclpti/aclpti_types.h"
#include "injection/injection_hook.h"

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>

namespace aclpti::profiling {

class ReplayMemory {
public:
    void Track(void* address, std::size_t size, const std::function<aclError(void**)>& allocate);
    void Release(void* address);
    void ReleaseAll();
    bool Empty() const { return buffers_.empty(); }
    aclptiResult CaptureBefore() const;
    aclptiResult Restore() const;

private:
    struct ShadowBuffer {
        void* before = nullptr;
        std::size_t size;
    };

    static void ReleaseBuffer(const ShadowBuffer& buffer);
    aclptiResult CopySnapshot(bool capture) const;

    std::mutex mutex_;
    std::map<void*, ShadowBuffer> buffers_;
};

} // namespace aclpti::profiling

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_REPLAY_MEMORY_H

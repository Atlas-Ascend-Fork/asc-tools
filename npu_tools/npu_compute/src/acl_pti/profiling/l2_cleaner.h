/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_L2_CLEANER_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_L2_CLEANER_H

#include "injection/injection_hook.h"
#include <cstdint>
#include <vector>

namespace aclpti::profiling {
// One instance per original launch. Never share Runtime handles across contexts.
class L2Cleaner final {
public:
    L2Cleaner() = default;
    ~L2Cleaner();
    L2Cleaner(const L2Cleaner&) = delete;
    L2Cleaner& operator=(const L2Cleaner&) = delete;

    bool Prepare(std::int32_t device);
    bool Run(aclrtStream stream, aclrtSynchronizeStreamFunc synchronize);

private:
    static constexpr std::uint64_t WORKSPACE_BYTES = 512ULL * 1024ULL * 1024ULL;
    bool Initialize(std::int32_t device);
    bool attempted_ = false;
    bool ready_ = false;
    bool inFlight_ = false;
    std::uint32_t blocks_ = 0;
    std::vector<char> image_;
    aclrtBinHandle binary_ = nullptr;
    aclrtFuncHandle function_ = nullptr;
    void* workspace_ = nullptr;
    aclrtLaunchKernelWithArgsArrayFunc launch_ = nullptr;
    aclrtBinaryUnLoadFunc unload_ = nullptr;
    aclrtFreeFunc free_ = nullptr;
};
} // namespace aclpti::profiling

#endif

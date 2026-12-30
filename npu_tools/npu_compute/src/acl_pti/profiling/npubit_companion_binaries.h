/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_NPUBIT_COMPANION_BINARIES_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_NPUBIT_COMPANION_BINARIES_H

#include "aclpti/aclpti_types.h"
#include "injection/injection_hook.h"

#include <list>
#include <memory>
#include <vector>

namespace aclpti::profiling {

class NpubitCompanionBinaries {
public:
    ~NpubitCompanionBinaries();

    aclError Load(
        aclrtBinaryLoadFromDataFunc load, std::unique_ptr<std::vector<char>> image,
        const aclrtBinaryLoadOptions& options, aclrtBinHandle& binary);
    bool Empty() const { return binaries_.empty(); }
    aclptiResult Unload();

private:
    struct Companion {
        std::unique_ptr<std::vector<char>> image;
        aclrtBinHandle binary = nullptr;
    };
    std::list<Companion> binaries_;
};

} // namespace aclpti::profiling

#endif

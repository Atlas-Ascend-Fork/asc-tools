/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include <acl/acl.h>
#include <algorithm>
#include <cstring>

namespace {
using AclrtcProg = void*;
constexpr std::size_t kTargetBytes = sizeof("--npu-arch=dav-3510");
} // namespace

extern "C" aclError aclrtcCreateProg(AclrtcProg* program, const char*, const char*, int, const char**, const char**)
{
    static thread_local char target[kTargetBytes]{};
    if (program == nullptr) {
        return 1;
    }
    *program = target;
    return 0;
}

extern "C" aclError aclrtcCompileProg(AclrtcProg program, int count, const char** options)
{
    if (program == nullptr || count != 2 || options == nullptr || options[0] == nullptr || options[1] == nullptr ||
        strnlen(options[0], kTargetBytes) != kTargetBytes - 1) {
        return 1;
    }
    const bool is960Dt = std::strcmp(options[0], "--npu-arch=dav-9201") == 0;
    const char* expectedTile = is960Dt ? "-DL2_CLEAN_TILE_BYTES=196608" : "-DL2_CLEAN_TILE_BYTES=131072";
    if (std::strcmp(options[1], expectedTile) != 0) {
        return 1;
    }
    // Expose the actual target to the mock binary loader.
    std::copy_n(options[0], kTargetBytes, static_cast<char*>(program));
    return 0;
}

extern "C" aclError aclrtcGetBinDataSize(AclrtcProg, size_t* bytes)
{
    if (bytes == nullptr) {
        return 1;
    }
    *bytes = kTargetBytes;
    return 0;
}

extern "C" aclError aclrtcGetBinData(AclrtcProg program, char* image)
{
    if (program == nullptr || image == nullptr) {
        return 1;
    }
    std::copy_n(static_cast<const char*>(program), kTargetBytes, image);
    return 0;
}

extern "C" aclError aclrtcDestroyProg(AclrtcProg* program)
{
    if (program == nullptr) {
        return 1;
    }
    *program = nullptr;
    return 0;
}

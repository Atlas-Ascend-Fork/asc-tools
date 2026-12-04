// Copyright (c) 2026 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#pragma once
#include <cstddef>
#include <cstdint>

// Narrow adapter ABI: the runner owns all device memory and the sole ACL session.
// Metadata and parameter bytes stay valid until destroy. No device allocation,
// initialization, profiling or synchronization is allowed inside a role module.
struct PairMetadata {
    size_t input_count; // ABI v2: one or two read-only inputs; unused input_bytes[1] is zero.
    size_t input_bytes[2], output_bytes, parameter_bytes, workspace_bytes;
    const void* parameters;
    size_t kernel_count;
    const char* const* kernel_names;
};
struct PairModuleAPI {
    uint32_t version;
    int (*prepare)(int argc, char** argv, int64_t cores, void** state);
    const PairMetadata* (*metadata)(void* state);
    int (*launch)(void* state, void* stream, void* x0, void* x1, void* output, void* parameters, void* workspace);
    void (*destroy)(void* state);
    const char* (*error)();
};
using PairGetAPI = const PairModuleAPI* (*)();

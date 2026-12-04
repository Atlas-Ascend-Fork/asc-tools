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

// No input data, file names, oracle data or case IDs enter prepare().
struct PairTensorV3 {
    uint32_t dtype, rank; // 0=f32, 1=f16, 2=i32, 3=i64, 4=bool, 5=i8
    uint64_t shape[8], strides[8], capacity_bytes;
    int32_t length_output; // -1: fixed; otherwise index of an int64[1] output
};
struct PairAttrV3 {
    const char* name;
    uint32_t kind; // 0=integer/bool, 1=real, 2=text
    int64_t integer;
    double real;
    const char* text;
};
struct PairCaseV3 {
    size_t input_count, output_count, attr_count;
    const PairTensorV3 *inputs, *outputs;
    const PairAttrV3* attrs;
};
struct PairPlatformV3 {
    int64_t vector_cores, cube_cores;
    uint64_t ub_bytes, l1_bytes;
};
struct PairBoundaryV3 {
    const char* parameter; // parameter name in the task's case factory
    uint64_t value;
    const char* basis; // actual tile/capacity/dispatch expression
};
struct PairMetadataV3 {
    size_t parameter_bytes, workspace_bytes;
    const void* parameters;
    size_t kernel_count;
    const char* const* kernel_names;
    size_t boundary_count;
    const PairBoundaryV3* boundaries;
};
struct PairModuleAPIV3 {
    uint32_t version;
    int (*prepare)(const PairCaseV3*, const PairPlatformV3*, void** state);
    const PairMetadataV3* (*metadata)(void* state);
    int (*launch)(
        void* state, void* stream, void* const* inputs, void* const* outputs, void* parameters, void* workspace);
    void (*destroy)(void* state);
    const char* (*error)();
};
using PairGetAPIV3 = const PairModuleAPIV3* (*)();

// The runner owns allocation, stream/context, synchronization and validation.
// launch includes every required initialization and device computation.

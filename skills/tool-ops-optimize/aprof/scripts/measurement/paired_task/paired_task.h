// Copyright (c) 2026 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#pragma once
#include "device_shared_timing.h"
#include "device_task_profile.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <random>

namespace aprof {
struct PairedTaskPlan {
    unsigned seed = 0;
    int warmup_calls = 100;
    int calls_per_block = 5;
    int settle_calls = 2;
    int comparison_quartets = 16;
    int control_quartets = 16;
    int replicas = 8;
    bool process_profile = false;
};

// Both implementations use the same IO and parameter addresses. Prepare changes
// role-specific parameter bytes outside the measured calls, then synchronizes.
// Inputs must be read-only and each complete call must fully define its outputs.
// In-place/stateful operations require a separate reviewed restoration adapter.
template <class Prepare, class Launch, class Evict, class Snapshot>
void RunPairedTask(
    aclrtStream stream, const SharedBuffers& buffers, const std::array<std::vector<std::string>, 2>& kernels,
    size_t l2_bytes, size_t eviction_bytes, const PairedTaskPlan& plan, Prepare prepare, Launch launch, Evict evict,
    Snapshot snapshot)
{
    using namespace shared_detail;
    ValidateBuffers(buffers);
    if (!stream || !l2_bytes || eviction_bytes <= l2_bytes || kernels[0].empty() || kernels[1].empty() ||
        plan.warmup_calls < 0 || plan.warmup_calls > 10000 || plan.calls_per_block < 3 || plan.calls_per_block > 100 ||
        plan.settle_calls < 0 || plan.settle_calls > 100 || plan.comparison_quartets < 2 ||
        plan.comparison_quartets % 2 || plan.control_quartets < 0 || plan.control_quartets % 2)
        throw std::invalid_argument("invalid paired Task plan");
    if (plan.replicas < 2 || plan.replicas > 32 || plan.comparison_quartets % (2 * plan.replicas) ||
        plan.control_quartets % (2 * plan.replicas))
        throw std::invalid_argument("each replica requires balanced ABBA and BAAB quartets");
    Identity identity;
    std::vector<std::vector<unsigned char>> input_before;
    for (const auto& span : buffers.inputs) {
        input_before.emplace_back(span.bytes);
        Check(
            aclrtMemcpy(input_before.back().data(), span.bytes, span.data, span.bytes, ACL_MEMCPY_DEVICE_TO_HOST),
            "paired input snapshot");
    }
    auto ready = [&](int implementation, int replica) {
        prepare(implementation, replica, stream, buffers);
        Check(aclrtSynchronizeStream(stream), "paired prepare sync");
        identity.Verify();
    };
    auto invoke = [&](int implementation, int replica) {
        evict(stream);
        launch(implementation, replica, stream, buffers);
        Check(aclrtSynchronizeStream(stream), "paired complete call sync");
    };
    // Verify each prepared implementation before collecting performance evidence.
    for (int implementation = 0; implementation < 2; ++implementation)
        for (int replica = 0; replica < plan.replicas; ++replica) {
            ready(implementation, replica);
            invoke(implementation, replica);
            snapshot(implementation, "before", stream, buffers);
        }
    struct Block {
        int phase, quartet, position, role, implementation, replica;
    };
    std::vector<Block> blocks;
    std::mt19937 random(plan.seed);
    for (int phase = 0; phase < 3; ++phase) {
        int n = phase == 1 ? plan.comparison_quartets : plan.control_quartets;
        std::vector<std::pair<int, int>> assignments;
        for (int q = 0; q < n; ++q)
            assignments.push_back({(q / plan.replicas) % 2, q % plan.replicas});
        std::shuffle(assignments.begin(), assignments.end(), random);
        for (int q = 0; q < n; ++q)
            for (int position = 0; position < 4; ++position) {
                int role = ((position == 1 || position == 2) ? 1 : 0) ^ assignments[q].first;
                // Controls compare distinct copies in a balanced cycle. Comparison
                // uses each A/B copy equally often in both temporal directions.
                int replica = (assignments[q].second + (phase == 1 ? 0 : role)) % plan.replicas;
                blocks.push_back({phase, q, position, role, phase == 0 ? 0 : (phase == 2 ? 1 : role), replica});
            }
    }
    std::vector<int> warmup;
    std::vector<int> warmup_replicas;
    warmup.reserve(plan.warmup_calls);
    for (int i = 0; i < plan.warmup_calls; ++i) {
        warmup.push_back(i % 2);
        warmup_replicas.push_back((i / 2) % plan.replicas);
    }
    // The process-wide session also records the correctness calls above. Its
    // replay consumes those explicitly before each case's warmup and blocks.
    std::unique_ptr<TaskProfile> profile;
    const uint64_t profile_begin = Now();
    if (!plan.process_profile) {
        profile = std::make_unique<TaskProfile>();
        profile->Start(static_cast<uint32_t>(identity.device));
    }
    const uint64_t collection_begin = Now();
    for (size_t i = 0; i < warmup.size(); ++i) {
        ready(warmup[i], warmup_replicas[i]);
        invoke(warmup[i], warmup_replicas[i]);
    }
    const uint64_t warmup_end = Now();
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        ready(b.implementation, b.replica);
        for (int j = 0; j < plan.settle_calls + plan.calls_per_block; ++j)
            invoke(b.implementation, b.replica);
        if (i + 1 == blocks.size() || blocks[i + 1].phase != b.phase)
            snapshot(
                b.implementation, b.phase == 0 ? "aa_before" : (b.phase == 1 ? "ab" : "bb_after"), stream, buffers);
    }
    const uint64_t collection_end = Now();
    if (profile)
        profile->Finish();
    const uint64_t profile_end = Now();
    identity.Verify();
    for (size_t i = 0; i < buffers.inputs.size(); ++i) {
        const auto& span = buffers.inputs[i];
        std::vector<unsigned char> after(span.bytes);
        Check(
            aclrtMemcpy(after.data(), span.bytes, span.data, span.bytes, ACL_MEMCPY_DEVICE_TO_HOST),
            "paired input recheck");
        if (after != input_before[i])
            throw std::runtime_error("paired read-only input was modified");
    }
    // No console/file I/O occurs between individual measured calls or role blocks.
    std::cout << "PAIRED_TASK_JSON:{\"protocol\":"
              << Quote(plan.process_profile ? "paired_complete_task_replicas_v3" : "paired_complete_task_replicas_v2")
              << ",\"pid\":" << identity.pid
              << ",\"case_id\":" << Quote(std::getenv("PAIR_CASE_ID") ? std::getenv("PAIR_CASE_ID") : "")
              << ",\"device\":" << identity.device << ",\"context\":" << Address(identity.context)
              << ",\"stream\":" << Address(stream) << ",\"seed\":" << plan.seed
              << ",\"calls_per_block\":" << plan.calls_per_block << ",\"replicas\":" << plan.replicas
              << ",\"settle_calls\":" << plan.settle_calls << ",\"l2_bytes\":" << l2_bytes
              << ",\"eviction_bytes\":" << eviction_bytes
              << ",\"input_unchanged\":true,\"output_checks_passed\":true,\"buffers\":{\"inputs\":";
    Spans(std::cout, buffers.inputs);
    std::cout << ",\"outputs\":";
    Spans(std::cout, buffers.outputs);
    std::cout << ",\"workspaces\":";
    Spans(std::cout, buffers.workspaces);
    std::cout << "},\"kernel_names\":[";
    for (int i = 0; i < 2; ++i) {
        if (i)
            std::cout << ',';
        std::cout << '[';
        for (size_t k = 0; k < kernels[i].size(); ++k) {
            if (k)
                std::cout << ',';
            std::cout << Quote(kernels[i][k]);
        }
        std::cout << ']';
    }
    std::cout << "],\"precheck_implementations\":[";
    if (plan.process_profile)
        for (int i = 0; i < 2 * plan.replicas; ++i) {
            if (i)
                std::cout << ',';
            std::cout << i / plan.replicas;
        }
    std::cout << "],\"startup_implementations\":[";
    for (size_t i = 0; i < warmup.size(); ++i) {
        if (i)
            std::cout << ',';
        std::cout << warmup[i];
    }
    std::cout << "],\"startup_replicas\":[";
    for (size_t i = 0; i < warmup_replicas.size(); ++i) {
        if (i)
            std::cout << ',';
        std::cout << warmup_replicas[i];
    }
    std::cout << "],\"blocks\":[";
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        if (i)
            std::cout << ',';
        std::cout << "{\"phase\":" << b.phase << ",\"quartet\":" << b.quartet << ",\"position\":" << b.position
                  << ",\"role\":" << b.role << ",\"implementation\":" << b.implementation
                  << ",\"replica\":" << b.replica << '}';
    }
    std::cout << "],\"cost_ns\":{\"profile_start\":" << collection_begin - profile_begin
              << ",\"startup\":" << warmup_end - collection_begin << ",\"blocks\":" << collection_end - warmup_end
              << ",\"profile_finish\":" << profile_end - collection_end << "}}" << std::endl;
    if (!std::cout)
        throw std::runtime_error("paired timing output failed");
}
} // namespace aprof

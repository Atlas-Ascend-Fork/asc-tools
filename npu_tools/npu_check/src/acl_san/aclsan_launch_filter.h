/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#pragma once

#include "acl_san/aclsan_api.h"
#include "dbi/kernel_param_metadata.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <string_view>
#include <vector>

namespace aclsan {

bool LaunchFilterEnabled() noexcept;
struct LaunchSelection {
    std::shared_ptr<const void> generation;
    std::string symbol;
    bool singleSide = false;
};

enum class EntryMatch { Miss, Selected, Unresolved, Unsupported };
using KernelTargets = std::map<std::string, size_t>;
struct MatchedEntries {
    const KernelTargets::value_type* first = nullptr;
    const KernelTargets::value_type* second = nullptr;
};
EntryMatch MatchKernelEntry(
    const KernelEntries& entries, std::optional<uint64_t> entry, const std::string& registered,
    const KernelTargets& targets, MatchedEntries& matched);
EntryMatch ResolveExactLaunch(
    const void* function, int32_t device, const KernelTargets& targets, bool allowSingleSide, MatchedEntries& matched,
    LaunchSelection& result);
bool ShouldCheckLaunch(const void* function, LaunchSelection& result) noexcept;

class LaunchFilter {
public:
    explicit LaunchFilter(const AclsanLaunchFilterConfig& config);
    uint64_t Next() { return ++ordinal_; }
    bool InRange(uint64_t ordinal) const;
    bool MatchesRegex(std::string_view name) const;
    bool Decide(const void* function, LaunchSelection& result) noexcept;
    size_t TargetCount() const noexcept { return matches_.size(); }
    void Finish(AclsanLaunchFilterStats& stats) const noexcept;

private:
    std::string name_;
    std::optional<std::regex> expression_;
    KernelTargets targets_;
    std::mutex matchesMutex_;
    std::vector<uint8_t> matches_;
    uint64_t skip_;
    uint64_t count_;
    bool numbered_;
    bool allowSingleSide_;
    std::atomic<uint64_t> ordinal_{0};
    std::atomic<uint64_t> matchedLaunches_{0};
    std::atomic<uint8_t> incomplete_{0};
};

class LaunchFilterSession {
public:
    AclsanStatus Configure(const AclsanLaunchFilterConfig& config) noexcept;
    AclsanStatus ValidateStats(const AclsanLaunchFilterStats& stats) const noexcept;
    bool Enabled() const noexcept { return enabled_.load(); }
    bool ShouldCheck(const void* function, LaunchSelection& result) noexcept;
    void Drain() noexcept;
    void Reset(AclsanLaunchFilterStats* stats) noexcept;

private:
    std::mutex mutex_;
    std::condition_variable drained_;
    std::unique_ptr<LaunchFilter> filter_;
    std::atomic<bool> enabled_{false};
    bool closing_ = false;
    size_t active_ = 0;
};

} // namespace aclsan

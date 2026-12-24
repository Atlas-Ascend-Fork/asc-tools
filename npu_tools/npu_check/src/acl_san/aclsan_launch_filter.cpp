/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "aclsan_launch_filter.h"
#include "aclsan_trace_runtime.h"
#include "npu_tool_log.h"

#include <algorithm>
#include <stdexcept>

namespace aclsan {

LaunchFilter::LaunchFilter(const AclsanLaunchFilterConfig& config)
    : skip_(config.skip),
      count_(config.count),
      numbered_(skip_ != 0 || count_ != 0),
      allowSingleSide_((config.flags & ACLSAN_LAUNCH_FILTER_FLAG_ALLOW_SINGLE_SIDE) != 0)
{
    if (config.matchMode == ACLSAN_LAUNCH_MATCH_REGEX) {
        name_ = config.names[0];
        expression_.emplace(name_, std::regex_constants::ECMAScript);
    } else if (config.matchMode == ACLSAN_LAUNCH_MATCH_EXACT_LIST) {
        for (uint32_t index = 0; index < config.nameCount; ++index) {
            if (!targets_.emplace(config.names[index], index).second) {
                throw std::invalid_argument("duplicate kernel name");
            }
        }
        name_ = config.names[0];
        matches_.resize(config.nameCount);
    }
}

bool LaunchFilter::InRange(uint64_t ordinal) const
{
    return ordinal > skip_ && (count_ == 0 || ordinal - skip_ <= count_);
}

bool LaunchFilter::MatchesRegex(std::string_view name) const
{
    return !name.empty() && std::regex_search(name.begin(), name.end(), *expression_);
}

EntryMatch MatchKernelEntry(
    const KernelEntries& entries, std::optional<uint64_t> entry, const std::string& registered,
    const KernelTargets& targets, MatchedEntries& matched)
{
    matched = {};
    std::string group;
    bool mixed = false;
    size_t count = 0;
    for (const auto& [symbol, info] : entries) {
        constexpr size_t suffix = sizeof("_mix_aic") - 1;
        const bool member = info.Mixed() && symbol.size() > suffix &&
                            (symbol.compare(symbol.size() - suffix, suffix, "_mix_aic") == 0 ||
                             symbol.compare(symbol.size() - suffix, suffix, "_mix_aiv") == 0);
        const auto base = member ? symbol.substr(0, symbol.size() - suffix) : symbol;
        if (registered.empty() ? (!entry || info.entry != entry) : (registered != base && registered != symbol)) {
            continue;
        }
        if (entry && info.entry && entry != info.entry) {
            return EntryMatch::Unresolved;
        }
        if (count != 0 && (group != base || !mixed || !member)) {
            return EntryMatch::Unresolved;
        }
        group = base;
        mixed = member;
        const auto target = targets.find(symbol);
        if (target != targets.end()) {
            (matched.first ? matched.second : matched.first) = &*target;
        }
        ++count;
    }
    if (count == 0) {
        return EntryMatch::Unresolved;
    }
    if (!matched.first) {
        return EntryMatch::Miss;
    }
    return EntryMatch::Selected;
}

bool LaunchFilter::Decide(const void* function, LaunchSelection& result) noexcept
{
    try {
        const uint64_t ordinal = numbered_ ? Next() : 0;
        const bool inRange = !numbered_ || InRange(ordinal);
        const char* nameSource = "not_queried";
        std::string name;
        bool selected = inRange;
        if (inRange && expression_) {
            name = ResolveLaunchName(function, TraceCurrentDeviceId(), nameSource);
            selected = MatchesRegex(name);
        } else if (inRange && !targets_.empty()) {
            MatchedEntries matched;
            const auto match =
                ResolveExactLaunch(function, TraceCurrentDeviceId(), targets_, allowSingleSide_, matched, result);
            nameSource = "device_elf";
            selected = match == EntryMatch::Selected;
            if ((selected || match == EntryMatch::Unsupported) && matched.first && !matches_.empty()) {
                std::lock_guard<std::mutex> lock(matchesMutex_);
                matches_[matched.first->second] = 1;
                if (matched.second) {
                    matches_[matched.second->second] = 1;
                }
            }
            if (ASCTOOL_DEBUG_ENABLED()) {
                name = selected ? result.symbol : name_;
            }
            if (match == EntryMatch::Unsupported || match == EntryMatch::Unresolved) {
                incomplete_ = 1;
                if (match == EntryMatch::Unsupported) {
                    // Unsupported is still a filter hit, but the original launch is not checked.
                    ++matchedLaunches_;
                }
            }
        }
        if (selected) {
            ++matchedLaunches_;
        }
        if (ASCTOOL_DEBUG_ENABLED()) {
            ASCTOOL_DEBUG(
                "kernel filter ordinal=%s name=%s name_source=%s in_range=%d selected=%d",
                numbered_ ? std::to_string(ordinal).c_str() : "not_queried", name.empty() ? nameSource : name.c_str(),
                nameSource, inRange, selected);
        }
        return selected;
    } catch (...) {
        ASCTOOL_ERROR(
            "kernel filter function=%p symbol=%s stage=selection: unexpected exception", function, name_.c_str());
        incomplete_ = 1;
        return false;
    }
}

void LaunchFilter::Finish(AclsanLaunchFilterStats& stats) const noexcept
{
    stats.selectedLaunches = matchedLaunches_.load();
    stats.incomplete = incomplete_.load();
    if (stats.matchedFlags && !matches_.empty()) {
        std::copy(matches_.begin(), matches_.end(), stats.matchedFlags);
    }
}

static bool ValidNames(const AclsanLaunchFilterConfig& config) noexcept
{
    if (config.matchMode == ACLSAN_LAUNCH_MATCH_ANY) {
        return config.nameCount == 0;
    }
    const bool regex = config.matchMode == ACLSAN_LAUNCH_MATCH_REGEX && config.nameCount == 1;
    const bool exact = config.matchMode == ACLSAN_LAUNCH_MATCH_EXACT_LIST && config.nameCount != 0;
    if (!config.names || (!regex && !exact)) {
        return false;
    }
    for (uint32_t index = 0; index < config.nameCount; ++index) {
        if (!config.names[index] || !config.names[index][0]) {
            return false;
        }
    }
    return true;
}

AclsanStatus LaunchFilterSession::Configure(const AclsanLaunchFilterConfig& config) noexcept
{
    if (Enabled()) {
        return ACLSAN_STATUS_ERROR_INVALID_STATE;
    }
    if (config.version != ACLSAN_API_VERSION) {
        return ACLSAN_STATUS_ERROR_VERSION_MISMATCH;
    }
    if (config.size != sizeof(config) || config.reserved != 0 ||
        (config.flags & ~ACLSAN_LAUNCH_FILTER_FLAG_ALLOW_SINGLE_SIDE) != 0 || !ValidNames(config)) {
        return ACLSAN_STATUS_ERROR_INVALID_PARAMETER;
    }
    try {
        auto filter = std::make_unique<LaunchFilter>(config);
        std::lock_guard<std::mutex> lock(mutex_);
        filter_ = std::move(filter);
        enabled_ = true;
        return ACLSAN_STATUS_SUCCESS;
    } catch (const std::bad_alloc&) {
        return ACLSAN_STATUS_ERROR_OUT_OF_MEMORY;
    } catch (const std::regex_error&) {
        return ACLSAN_STATUS_ERROR_INVALID_PARAMETER;
    } catch (const std::invalid_argument&) {
        return ACLSAN_STATUS_ERROR_INVALID_PARAMETER;
    } catch (...) {
        return ACLSAN_STATUS_ERROR_INTERNAL;
    }
}

AclsanStatus LaunchFilterSession::ValidateStats(const AclsanLaunchFilterStats& stats) const noexcept
{
    if (!filter_) {
        return ACLSAN_STATUS_ERROR_INVALID_STATE;
    }
    if (stats.version != ACLSAN_API_VERSION) {
        return ACLSAN_STATUS_ERROR_VERSION_MISMATCH;
    }
    if (stats.size != sizeof(stats) || (stats.matchedFlags && stats.matchedFlagsCapacity < filter_->TargetCount())) {
        return ACLSAN_STATUS_ERROR_INVALID_PARAMETER;
    }
    return ACLSAN_STATUS_SUCCESS;
}

bool LaunchFilterSession::ShouldCheck(const void* function, LaunchSelection& result) noexcept
{
    if (!Enabled()) {
        return true;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (closing_ || !filter_) {
        return false;
    }
    ++active_;
    lock.unlock();
    const bool selected = filter_->Decide(function, result);
    lock.lock();
    if (--active_ == 0) {
        drained_.notify_all();
    }
    return selected;
}

void LaunchFilterSession::Drain() noexcept
{
    std::unique_lock<std::mutex> lock(mutex_);
    closing_ = true;
    drained_.wait(lock, [this] { return active_ == 0; });
}

void LaunchFilterSession::Reset(AclsanLaunchFilterStats* stats) noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (stats) {
        filter_->Finish(*stats);
    }
    filter_.reset();
    enabled_ = false;
    closing_ = false;
}

} // namespace aclsan

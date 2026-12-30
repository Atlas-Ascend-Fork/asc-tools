/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SOURCE_COUNTER_ACCUMULATOR_H
#define NPU_TOOLS_NPU_COMPUTE_SOURCE_COUNTER_ACCUMULATOR_H

#include "aclpti/aclpti_data.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aclpti::profiling {

class SourceCounterAccumulator {
public:
    using Row = std::pair<uint64_t, aclptiSourceCounterRow>;

    void Add(uint64_t address, const aclptiSourceCounterRow& sample)
    {
        if (sample.memorySampleCount == 0 && !sample.ubBankConflict && !sample.instructionsExecuted &&
            !sample.activeThreads) {
            return;
        }
        const auto [position, inserted] = indexes_.try_emplace(address, rows_.size());
        if (inserted) {
            aclptiSourceCounterRow row = sample;
            if (row.memorySampleCount == 0) {
                row.cacheLinesTotal = 0;
                row.cacheLineUtilizationTotal = 0;
            }
            rows_.emplace_back(address, row);
            return;
        }
        MergeSample(rows_[position->second].second, sample);
    }

    void Merge(const SourceCounterAccumulator& other)
    {
        for (const auto& [address, sample] : other.rows_) {
            Add(address, sample);
        }
    }

    const std::vector<Row>& Rows() const { return rows_; }

    std::vector<Row> TakeRows()
    {
        std::sort(
            rows_.begin(), rows_.end(), [](const Row& left, const Row& right) { return left.first < right.first; });
        return std::move(rows_);
    }

private:
    static void MergeSample(aclptiSourceCounterRow& row, const aclptiSourceCounterRow& sample)
    {
        if (sample.memorySampleCount != 0) {
            row.memorySampleCount += sample.memorySampleCount;
            row.cacheLinesTotal += sample.cacheLinesTotal;
            row.cacheLineUtilizationTotal += sample.cacheLineUtilizationTotal;
        }
        if (sample.ubBankConflict) {
            row.ubBankConflict =
                row.ubBankConflict ? std::max(*row.ubBankConflict, *sample.ubBankConflict) : sample.ubBankConflict;
        }
        if (sample.instructionsExecuted) {
            row.instructionsExecuted = row.instructionsExecuted.value_or(0) + *sample.instructionsExecuted;
        }
        if (sample.activeThreads) {
            row.activeThreads = row.activeThreads.value_or(0) + *sample.activeThreads;
        }
    }

    std::vector<Row> rows_;
    std::unordered_map<uint64_t, std::size_t> indexes_;
};

} // namespace aclpti::profiling

#endif

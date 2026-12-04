/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_CHECKER_RACECHECK_DEPENDENCY_GRAPH_H
#define NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_CHECKER_RACECHECK_DEPENDENCY_GRAPH_H

#include "checker/racecheck/happens_before_graph.h"
#include "checker/racecheck/types.h"
#include "checker/racecheck/shared_ranges.h"

#include <map>
#include <set>
#include <vector>

namespace npucheck::race {
struct DependencyGraph {
    struct Access {
        const AclsanDeviceMemoryAccessData& data;
        size_t node;
        SharedRanges ranges;
    };

    explicit DependencyGraph(const Limits& limits = {}, std::shared_ptr<RangeStorageBudget> budget = {})
        : rangeStorage(limits, std::move(budget)),
          graph(limits.GraphEdgeBudget(), limits.ReachabilityQueryWorkBudget(), limits.ReachabilityCacheEntryBudget())
    {}

    uint32_t expectedAicCount = 0;
    uint32_t expectedAivCount = 0;
    struct AmbiguousNotification {
        uint64_t flag = 0;
        std::set<uint64_t> sets;
        std::set<uint64_t> waits;
        std::vector<std::pair<uint64_t, uint64_t>> assumedPairs;
        std::string locations;
    };
    std::vector<AmbiguousNotification> ambiguities;
    uint64_t warnings = 0;
    RangeStoragePool rangeStorage;
    HappensBeforeGraph graph;
    std::vector<Access> accesses;
    struct VfBoundary {
        size_t entry;
        size_t completion;
    };
    std::map<VfKey, VfBoundary> vfBoundaries;
};

void BuildDependencyGraph(
    std::vector<AclsanDeviceMemoryAccessData>& memory, std::vector<AclsanDeviceSyncData>& sync,
    const std::map<Instruction, std::set<uint32_t>>& skippedFragments, const Limits& limits,
    std::set<std::string>& reasons, DependencyGraph& output,
    const std::vector<AclsanDeviceRegisterStateData>& registers, std::vector<AclsanDeviceVfData>& vfs,
    const std::vector<AclsanDeviceBarrierData>& localBarriers);
} // namespace npucheck::race

#endif // NPU_TOOLS_NPU_CHECK_SRC_PROCESSOR_CHECKER_RACECHECK_DEPENDENCY_GRAPH_H

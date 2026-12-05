/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_ACLSAN_ACTIVE_PROBE_PLAN_H
#define NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_ACLSAN_ACTIVE_PROBE_PLAN_H

#include "acl_san/aclsan_api.h"
#include "dbi/dbi_pipeline.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <shared_mutex>

namespace aclsan {

uint32_t ProbeGroupMaskForCallback(AclsanCallbackDomain domain, AclsanCallbackId id) noexcept;
std::shared_mutex& ActiveProbePlanMutex() noexcept;
void CommitActiveProbePlan(uint32_t probeGroupMask) noexcept;
uint32_t SnapshotActiveProbePlan() noexcept;

struct InstrumentationSession;

struct InstrumentationDrainResult {
    bool complete = true;
    bool bishengFailed = false;
};

bool StartInstrumentationSession() noexcept;
InstrumentationDrainResult DrainInstrumentationSession(std::chrono::milliseconds timeout) noexcept;

class InstrumentationAttempt {
public:
    InstrumentationAttempt() noexcept;
    ~InstrumentationAttempt() noexcept;
    InstrumentationAttempt(const InstrumentationAttempt&) = delete;
    InstrumentationAttempt& operator=(const InstrumentationAttempt&) = delete;

    uint32_t ProbePlan() const noexcept { return probePlan_; }
    void ReportBishengFailure() const noexcept;

private:
    uint32_t probePlan_ = 0;
    std::shared_ptr<InstrumentationSession> session_;
};

} // namespace aclsan

#endif // NPU_TOOLS_NPU_CHECK_SRC_ACL_SAN_ACLSAN_ACTIVE_PROBE_PLAN_H

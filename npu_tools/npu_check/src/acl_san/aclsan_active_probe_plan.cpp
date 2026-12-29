/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "aclsan_active_probe_plan.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <new>
#include <utility>

namespace aclsan {

struct InstrumentationSession {
    std::mutex mutex;
    std::condition_variable drained;
    size_t activeAttempts = 0;
    bool bishengFailed = false;
};

namespace {

std::atomic<uint32_t> g_activeProbeGroupMask{0};
std::shared_mutex g_activeProbePlanMutex;
// The plan lock serializes session changes with registration of new attempts.
std::shared_ptr<InstrumentationSession> g_instrumentationSession;

} // namespace

uint32_t ProbeGroupMaskForCallback(AclsanCallbackDomain domain, AclsanCallbackId id) noexcept
{
    if (domain != ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION) {
        return 0;
    }
    if (id == ACLSAN_CBID_DEVICE_MEMORY_ACCESS) {
        return PROBE_GROUP_MTE1 | PROBE_GROUP_MTE2 | PROBE_GROUP_MTE3 | PROBE_GROUP_FIXPIPE | PROBE_GROUP_SCALAR |
               PROBE_GROUP_MATRIX | PROBE_GROUP_VECTOR;
    }
    if (id == ACLSAN_CBID_DEVICE_VF) {
        return PROBE_GROUP_VECTOR | PROBE_GROUP_SCALAR;
    }
    if (id == ACLSAN_CBID_DEVICE_SIMT_MEMORY_ACCESS) {
        return PROBE_GROUP_SIMT_MEMORY | PROBE_GROUP_SIMT_UB_ATOMIC_REDUCE | PROBE_GROUP_SIMT_CONTEXT;
    }
    if (id == ACLSAN_CBID_DEVICE_SIMT_UB_RACE_ACCESS) {
        return PROBE_GROUP_SIMT_MEMORY | PROBE_GROUP_SIMT_UB_ATOMIC_REDUCE | PROBE_GROUP_SIMT_CONTEXT |
               PROBE_GROUP_SIMT_SYNC | PROBE_GROUP_SIMT_RACE_SHADOW;
    }
    if (id == ACLSAN_CBID_DEVICE_SIMT_SYNC) {
        return PROBE_GROUP_SIMT_CONTEXT | PROBE_GROUP_SIMT_SYNC;
    }
    if (id == ACLSAN_CBID_DEVICE_STATE) {
        return PROBE_GROUP_MTE1 | PROBE_GROUP_MTE2 | PROBE_GROUP_MTE3 | PROBE_GROUP_FIXPIPE | PROBE_GROUP_SCALAR |
               PROBE_GROUP_VECTOR;
    }
    if (id == ACLSAN_CBID_DEVICE_SYNC || id == ACLSAN_CBID_DEVICE_PIPE_BARRIER) {
        return PROBE_GROUP_SYNC;
    }
    return 0;
}

std::shared_mutex& ActiveProbePlanMutex() noexcept { return g_activeProbePlanMutex; }

void CommitActiveProbePlan(uint32_t probeGroupMask) noexcept
{
    g_activeProbeGroupMask.store(probeGroupMask, std::memory_order_release);
}

uint32_t SnapshotActiveProbePlan() noexcept { return g_activeProbeGroupMask.load(std::memory_order_acquire); }

bool StartInstrumentationSession() noexcept
{
    try {
        std::unique_lock<std::shared_mutex> lock(ActiveProbePlanMutex());
        g_instrumentationSession = std::make_shared<InstrumentationSession>();
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

InstrumentationDrainResult DrainInstrumentationSession(std::chrono::milliseconds timeout) noexcept
{
    std::shared_ptr<InstrumentationSession> session;
    {
        std::unique_lock<std::shared_mutex> lock(ActiveProbePlanMutex());
        session = std::move(g_instrumentationSession);
    }
    if (!session) {
        return {};
    }
    std::unique_lock<std::mutex> lock(session->mutex);
    const bool complete = session->drained.wait_for(lock, timeout, [&session] { return session->activeAttempts == 0; });
    return {complete, session->bishengFailed};
}

InstrumentationAttempt::InstrumentationAttempt() noexcept
{
    const std::shared_lock<std::shared_mutex> planLock(ActiveProbePlanMutex());
    probePlan_ = SnapshotActiveProbePlan();
    if (probePlan_ == 0 || !g_instrumentationSession) {
        return;
    }
    session_ = g_instrumentationSession;
    const std::lock_guard<std::mutex> lock(session_->mutex);
    ++session_->activeAttempts;
}

InstrumentationAttempt::~InstrumentationAttempt() noexcept
{
    if (!session_) {
        return;
    }
    const std::lock_guard<std::mutex> lock(session_->mutex);
    --session_->activeAttempts;
    if (session_->activeAttempts == 0) {
        session_->drained.notify_all();
    }
}

void InstrumentationAttempt::ReportBishengFailure() const noexcept
{
    if (session_) {
        const std::lock_guard<std::mutex> lock(session_->mutex);
        session_->bishengFailed = true;
    }
}

} // namespace aclsan

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_INCLUDE_ACL_SAN_ACLSAN_CBDATA_SYNCHRONIZE_H
#define NPU_TOOLS_NPU_CHECK_INCLUDE_ACL_SAN_ACLSAN_CBDATA_SYNCHRONIZE_H

#include "acl_san/aclsan_cbdata_common.h"

typedef struct AclsanSynchronizeData {
    // For a stream synchronization, correlationId is the last known launch submitted
    // before the synchronization call, or zero when no launch was observed.
    AclsanCallbackCommonData common;
    void* stream; // 对应aclrtStream
} AclsanSynchronizeData;

// Stream sync callbacks with common.size >= sizeof(AclsanStreamSyncData) include
// the async write sequence sampled before entering Runtime. Only the synchronized stream
// is covered on success. The launch correlationId retains its original meaning.
typedef struct AclsanStreamSyncData {
    AclsanSynchronizeData sync;
    uint64_t asyncWriteFrontier;
} AclsanStreamSyncData;

// Stream dependencies are submitted asynchronously. Invalidation covers reset and destruction.
typedef enum AclsanEventAction {
    ACLSAN_EVENT_RECORD = 1,
    ACLSAN_EVENT_WAIT = 2,
    ACLSAN_EVENT_INVALIDATE = 3
} AclsanEventAction;

typedef struct AclsanEventData {
    AclsanCallbackCommonData common;
    void* stream;
    void* event;
    AclsanEventAction action;
} AclsanEventData;

#endif // NPU_TOOLS_NPU_CHECK_INCLUDE_ACL_SAN_ACLSAN_CBDATA_SYNCHRONIZE_H

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_INCLUDE_ACL_SAN_ACLSAN_CBDATA_DEVICE_H
#define NPU_TOOLS_NPU_CHECK_INCLUDE_ACL_SAN_ACLSAN_CBDATA_DEVICE_H

#include "acl_san/aclsan_cbdata_common.h"

#define ACLSAN_RAW_ARG_MAX 6

// 映射cce侧的PIPE_X值
typedef enum AclsanDevicePipeline {
    ACLSAN_DEVICE_PIPE_SCALAR = 0,
    ACLSAN_DEVICE_PIPE_VECTOR = 1,
    ACLSAN_DEVICE_PIPE_MATRIX = 2,
    ACLSAN_DEVICE_PIPE_MTE1 = 3,
    ACLSAN_DEVICE_PIPE_MTE2 = 4,
    ACLSAN_DEVICE_PIPE_MTE3 = 5,
    ACLSAN_DEVICE_PIPE_ALL = 6, // TODO: 暂定留着
    ACLSAN_DEVICE_PIPE_FIXPIPE = 10,
    ACLSAN_DEVICE_PIPE_INVALID = 100,
} AclsanDevicePipeline;

typedef enum AclsanDeviceBlockType {
    ACLSAN_DEVICE_BLOCK_TYPE_AICORE = 0,
    ACLSAN_DEVICE_BLOCK_TYPE_AICORE_VECTOR = 1,
    ACLSAN_DEVICE_BLOCK_TYPE_AICORE_CUBE = 2,
} AclsanDeviceBlockType;

// TODO: 目前暂时没地方用到，需要看看能不能删掉
// TODO: 后续看怎么分合理。
typedef enum AclsanDeviceSourceKind {
    ACLSAN_DEVICE_SOURCE_UNKNOWN = 0,
    ACLSAN_DEVICE_SOURCE_MTE2 = 1,
    ACLSAN_DEVICE_SOURCE_MTE3 = 2,
    ACLSAN_DEVICE_SOURCE_FIXPIPE = 3,
    ACLSAN_DEVICE_SOURCE_SET_WAIT_FLAG = 4,
    ACLSAN_DEVICE_SOURCE_GET_RLS_BUF = 5,
    ACLSAN_DEVICE_SOURCE_LD = 6,
    ACLSAN_DEVICE_SOURCE_ST = 7,
    ACLSAN_DEVICE_SOURCE_VECTOR = 8,
    ACLSAN_DEVICE_SOURCE_CUBE = 9,
    ACLSAN_DEVICE_SOURCE_SCALAR = 10,
    ACLSAN_DEVICE_SOURCE_CROSS_CORE_SYNC = 11
} AclsanDeviceSourceKind;

// device对应的物理位置
typedef enum AclsanDeviceMemorySpace {
    ACLSAN_DEVICE_MEMORY_SPACE_UNKNOWN = 0,
    ACLSAN_DEVICE_MEMORY_SPACE_GM = 1,
    ACLSAN_DEVICE_MEMORY_SPACE_UB = 2,
    ACLSAN_DEVICE_MEMORY_SPACE_L1 = 3,
    ACLSAN_DEVICE_MEMORY_SPACE_L0A = 4,
    ACLSAN_DEVICE_MEMORY_SPACE_L0B = 5,
    ACLSAN_DEVICE_MEMORY_SPACE_L0C = 6,
    ACLSAN_DEVICE_MEMORY_SPACE_BT = 7,
    ACLSAN_DEVICE_MEMORY_SPACE_FB = 8,
    // Independent Cube scale buffers.
    ACLSAN_DEVICE_MEMORY_SPACE_L0A_MX = 9,
    ACLSAN_DEVICE_MEMORY_SPACE_L0B_MX = 10,
    ACLSAN_DEVICE_MEMORY_SPACE_SSBUF = 11
} AclsanDeviceMemorySpace;

typedef enum AclsanDeviceMemoryAccessMode {
    ACLSAN_DEVICE_MEMORY_ACCESS_READ = 1,
    ACLSAN_DEVICE_MEMORY_ACCESS_WRITE = 2,
    ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_ADD = 3,
    ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MIN = 4,
    ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_MAX = 5,
    ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_EXCH = 6,
    ACLSAN_DEVICE_MEMORY_ACCESS_ATOMIC_WRITE_CAS = 7,
    ACLSAN_DEVICE_MEMORY_ACCESS_VF_VECTOR_READ = 8,
    ACLSAN_DEVICE_MEMORY_ACCESS_VF_VECTOR_WRITE = 9,
    ACLSAN_DEVICE_MEMORY_ACCESS_VF_SCALAR_READ = 10,
    ACLSAN_DEVICE_MEMORY_ACCESS_VF_SCALAR_WRITE = 11
} AclsanDeviceMemoryAccessMode;

// Initcheck replay proof: all missing bytes are ignored padding. A rounded
// instruction shape alone is not sufficient to set this flag.
typedef enum AclsanDeviceMemoryFlags { ACLSAN_DEVICE_MEMORY_FLAG_HARDWARE_PADDING = 1u << 1u } AclsanDeviceMemoryFlags;

// TODO: 先留着，不确定可靠性有没有必要
typedef enum AclsanDeviceEventFlags {
    ACLSAN_DEVICE_EVENT_FLAG_NONE = 0,
    ACLSAN_DEVICE_EVENT_FLAG_EXACT = 1u << 0u,
    ACLSAN_DEVICE_EVENT_FLAG_ESTIMATED = 1u << 1u,
    ACLSAN_DEVICE_EVENT_FLAG_TRUNCATED = 1u << 2u,
    ACLSAN_DEVICE_EVENT_FLAG_PREDICATED = 1u << 3u,
    ACLSAN_DEVICE_EVENT_FLAG_DROPPED_PRIOR = 1u << 4u,
    // 地址和布局已知，原子配置或子操作码缺失；READ/WRITE 供 Memcheck 检查边界，不能据此推断原子子类型。
    ACLSAN_DEVICE_EVENT_FLAG_ATOMIC_CONFIG_UNKNOWN = 1u << 5u,
    // SIMT UB memcheck callbacks carry the private AclsanSimtUbMemoryAccessData payload.
    ACLSAN_DEVICE_EVENT_FLAG_SIMT_UB = 1u << 6u,
    ACLSAN_DEVICE_EVENT_FLAG_SIMT_CALL_EXPECTED = 1u << 7u // Barrier has a corresponding scalar SIMT_CALL.
} AclsanDeviceEventFlags;

typedef struct AclsanCoreInfo {
    uint32_t phyCoreId; // 物理核id
    uint32_t blockId;   // 逻辑核id
    uint32_t blockType; // AclsanDeviceBlockType
} AclsanCoreInfo;

typedef struct AclsanDeviceEventHeader {
    uint32_t version;
    uint32_t size;
    uint64_t launchId;
    uint64_t pc;
    uint32_t siteId;     // 插桩id
    uint32_t sourceKind; // AclsanDeviceSourceKind
    // 外层动态指令 ID 在 launch 内唯一。同一个 VF 内部的所有指令共享父 VF 的 instrExecId，
    // 通过 vfInstrExecSeq 区分内部动态指令；racecheck 按该序号建立 VF 内访存的完成顺序。
    // 当前 trace 的 ID 由物理核 slice 和记录位置生成，同一物理核的 ID 按记录顺序递增。
    uint64_t instrExecId;
    uint64_t serialNo; //       例如：指令DataCopy中的第一(read) / 第二条 (write)
    uint32_t deviceId;
    AclsanCoreInfo executor; // 发射指令的核，例如说AIC发射L1->UB的搬运指令，那么对应的是AIC的信息
    uint32_t pipeline;       // AclsanDevicePipeline
    uint32_t flags;          // AclsanDeviceEventFlags
} AclsanDeviceEventHeader;

typedef enum AclsanDeviceBarrierKind {
    ACLSAN_DEVICE_BARRIER_PIPE = 0,
    ACLSAN_DEVICE_BARRIER_LOCAL_MEM = 1
} AclsanDeviceBarrierKind;

// LocalMemBar selectors describe VF-internal UB access pipelines, not PIPE_S/PIPE_V.
// These values are callback ABI values; translate the device encoding explicitly.
typedef enum AclsanDeviceLocalMemType {
    ACLSAN_DEVICE_LOCAL_MEM_NONE = 0,
    ACLSAN_DEVICE_LOCAL_MEM_VEC_LOAD = 1u << 0u,
    ACLSAN_DEVICE_LOCAL_MEM_VEC_STORE = 1u << 1u,
    ACLSAN_DEVICE_LOCAL_MEM_SCALAR_LOAD = 1u << 2u,
    ACLSAN_DEVICE_LOCAL_MEM_SCALAR_STORE = 1u << 3u,
    ACLSAN_DEVICE_LOCAL_MEM_VEC_ALL = ACLSAN_DEVICE_LOCAL_MEM_VEC_LOAD | ACLSAN_DEVICE_LOCAL_MEM_VEC_STORE,
    ACLSAN_DEVICE_LOCAL_MEM_SCALAR_ALL = ACLSAN_DEVICE_LOCAL_MEM_SCALAR_LOAD | ACLSAN_DEVICE_LOCAL_MEM_SCALAR_STORE
} AclsanDeviceLocalMemType;

// Delivered only through ACLSAN_CB_DOMAIN_DEVICE_INSTRUCTION.
typedef struct AclsanDeviceBarrierData {
    AclsanDeviceEventHeader header;
    uint32_t pipe;           // PIPE target; header.pipeline is the issuing pipeline. INVALID for LOCAL_MEM.
    uint32_t barrierKind;    // AclsanDeviceBarrierKind; former reserved slot, zero means PIPE.
    uint32_t srcMemType;     // AclsanDeviceLocalMemType; NONE for PIPE.
    uint32_t dstMemType;     // LOCAL_MEM waits for prior src accesses before subsequent dst accesses.
    uint64_t vfInstrExecSeq; // 仅用于 LOCAL_MEM：HiBit 内部指令序号，可为 0，不保证连续。
} AclsanDeviceBarrierData;

// ==========================================
// ===========      MEM CHECK      ==========
// ==========================================
// 内存访问模板: 单点访问 / 连续范围 / stride跳跃 / 多维
typedef enum AclsanMemLayoutKind {
    ACLSAN_MEM_LAYOUT_SCALAR = 1,
    ACLSAN_MEM_LAYOUT_RANGE = 2,
    ACLSAN_MEM_LAYOUT_BLOCK_REPEAT = 3,
    ACLSAN_MEM_LAYOUT_ND_AFFINE = 4
} AclsanMemLayoutKind;

typedef struct AclsanMemScalarLayout {
    uint32_t bytes;
    uint32_t reserved;
} AclsanMemScalarLayout;

typedef struct AclsanMemRangeLayout {
    uint64_t bytes;
} AclsanMemRangeLayout;

typedef struct AclsanMemBlockRepeatLayout {
    uint32_t blockNum;
    uint32_t blockSize;
    int64_t blockStride; // 前一个block的头 到 下一个block的头，单位为1 Byte
    uint32_t repeatTimes;
    uint32_t reserved;
    int64_t repeatStride;
} AclsanMemBlockRepeatLayout;

typedef struct AclsanMemNdAffineLayout {
    uint32_t rank;
    uint32_t elementBytes;
    uint64_t dims[5];
    int64_t strides[5];
} AclsanMemNdAffineLayout;

// Optional valid-data footprint inside an Nz read (Zn is Nz after transposing
// the logical axes). Zero rowBytes means no padding evidence. This metadata
// never changes the physical access or initializes padding bytes.
typedef struct AclsanMemValidNzLayout {
    uint64_t rows;
    uint64_t rowDataBytes;
    uint64_t blockStride;
    uint32_t rowBytes;
    uint32_t reserved;
    uint64_t baseAddress; // Original Nz origin, preserved when reads are split.
} AclsanMemValidNzLayout;
// Shared SIMT context. Memory probes retain the base/offset pair so
// host-side checking can report the original lane addressing expression.
typedef struct AclsanSimtAccessContext {
    // SIMT memory callbacks encode (phyCoreId << 32) | core-local invocation number.
    // SIMT sync and race callbacks carry the core-local number. The event header identifies the core.
    // Race callbacks without a scalar parent clear the invocation flag and use zero.
    uint64_t invocationId;
    uint64_t scalarPc;
    uint32_t threadX;
    uint32_t threadY;
    uint32_t threadZ;
    uint32_t blockDimX;
    uint32_t blockDimY;
    uint32_t blockDimZ;
    uint64_t base;
    int64_t offset;
    uint32_t elementBytes;
    uint32_t validFlags;
} AclsanSimtAccessContext;

typedef enum AclsanSimtSyncKind {
    ACLSAN_SIMT_SYNC_UNKNOWN = 0,
    ACLSAN_SIMT_SYNC_THREAD_BLOCK_BARRIER = 1,
    ACLSAN_SIMT_SYNC_CALL = 2 // Scalar call site for the corresponding SIMT invocation.
} AclsanSimtSyncKind;

typedef struct AclsanDeviceSimtSyncData {
    AclsanDeviceEventHeader header;
    AclsanSimtAccessContext simt;
    uint32_t syncKind; // AclsanSimtSyncKind
    uint32_t reserved;
} AclsanDeviceSimtSyncData;

typedef enum AclsanSimtAccessContextFlags {
    ACLSAN_SIMT_CONTEXT_INVOCATION = 1u << 0u,
    ACLSAN_SIMT_CONTEXT_THREAD = 1u << 1u,
    ACLSAN_SIMT_CONTEXT_BLOCK_DIM = 1u << 2u,
    ACLSAN_SIMT_CONTEXT_ADDRESS = 1u << 3u
} AclsanSimtAccessContextFlags;

typedef struct AclsanDeviceMemoryAccessData {
    AclsanDeviceEventHeader header;
    uint64_t address;
    uint32_t memorySpace; // AclsanDeviceMemorySpace
    uint32_t accessMode;  // AclsanDeviceMemoryAccessMode
    uint32_t accessIndex; // Range index within one dynamic instruction, or one VF-internal execution.
    uint32_t accessCount; // Total memory ranges for that dynamic instruction or VF-internal execution.
    uint32_t dataBits;    // TODO: 看能否去掉
    uint32_t alignSize;
    uint64_t vectorMask0;
    uint64_t vectorMask1;
    uint64_t predicateMask0;
    uint64_t predicateMask1;
    uint32_t layoutKind;
    uint32_t memoryFlags;
    union {
        AclsanMemScalarLayout scalar;
        AclsanMemRangeLayout range;
        AclsanMemBlockRepeatLayout blockRepeat;
        AclsanMemNdAffineLayout ndAffine;
    } layout;
    uint32_t instructionId;
    uint32_t unitFlag; // Former reserved slot: 0=disabled, 2=keep, 3=update L0C unit flag.
    uint64_t regDependencyMask0;
    uint64_t regDependencyMask1;
    // vfInstrValid 为 1 时，vfInstrExecSeq 是 HiBit 返回的 VF 内部指令序号，
    // racecheck 假定较小序号的访存先完成。
    // 序号可以为 0，也不保证连续；同次执行的多个访存片段共享序号，以 accessIndex 区分。
    uint64_t vfInstrExecSeq;
    uint8_t vfInstrValid;
    // Optional 3DV2 matrix source layout for Initcheck's L1 tail inference.
    uint8_t l1PaddingRowAlignment; // Zero when the source layout does not support inference.
    uint16_t l1PaddingSourceRows;  // Row pitch per C0 in L1.
    uint32_t l1PaddingSourceBase;  // L1 origin before expanding the instruction into fragments.
    // Local-memory storage owner; ignored for GM.
    AclsanCoreInfo memoryOwner;
    AclsanMemValidNzLayout validNz;
    AclsanSimtAccessContext simt;
} AclsanDeviceMemoryAccessData;

// This callback carries UB accesses used by race analysis, SIMT_CALL parents, and device summary/conflict records.
// It is not limited to confirmed race reports. SCALAR identifies a SIMT_CALL parent. VECTOR carries a UB access.
typedef struct AclsanDeviceSimtUbRaceAccessData {
    AclsanDeviceMemoryAccessData access;
    // Race-shadow phase for associating conflict events from the same SIMT access round.
    uint32_t phase;
    // PC of the prior access recorded by the device-side race shadow. Valid when previousMode is non-zero.
    uint32_t previousPc;
    // Linear SIMT thread ID of the prior access. Valid when previousMode is non-zero.
    uint32_t previousTid;
    // Access mode of the prior access. Zero means no prior conflict witness. Non-zero identifies a conflict.
    uint32_t previousMode;
} AclsanDeviceSimtUbRaceAccessData;

typedef enum AclsanDeviceVfStatus {
    ACLSAN_DEVICE_VF_SUCCESS = 0,       // VF 展开完成，包括没有 UB 访问的情况。
    ACLSAN_DEVICE_VF_QUERY_FAILED = 1,  // HiBit 查询、返回数据转换或展开过程失败。
    ACLSAN_DEVICE_VF_UNSUPPORTED = 2,   // HiBit 返回的数据不支持提取有效的内部指令执行序号。
    ACLSAN_DEVICE_VF_INPUT_MISSING = 3, // 缺少有效 PB 状态或 HiBit handle，或 VF 指令数为 0。
} AclsanDeviceVfStatus;

typedef enum AclsanDeviceVfWarning { ACLSAN_DEVICE_VF_MASK_NOT_REFRESHED = 1u << 0u } AclsanDeviceVfWarning;

// One completion record per observed VF, even when no memory callback is emitted.
// header describes the parent VF and retains its original core/block identity.
typedef struct AclsanDeviceVfData {
    AclsanDeviceEventHeader header;
    uint32_t status;
    uint32_t accessCount;
    uint32_t eventCount;    // Emitted memory + local-barrier callbacks, excluding this record.
    uint32_t rawEventCount; // Vendor positions, including filtered zero-byte accesses.
    uint32_t warningFlags;
    uint32_t reserved;
} AclsanDeviceVfData;

typedef enum AclsanDeviceRegisterId {
    ACLSAN_DEVICE_REGISTER_VECTOR_MASK = 0,
    ACLSAN_DEVICE_REGISTER_MTE2_SOURCE = 1,
    ACLSAN_DEVICE_REGISTER_NDDMA_PAD_COUNT = 2,
    ACLSAN_DEVICE_REGISTER_NDDMA_LOOP0_STRIDE = 3,
    ACLSAN_DEVICE_REGISTER_NDDMA_LOOP1_STRIDE = 4,
    ACLSAN_DEVICE_REGISTER_NDDMA_LOOP2_STRIDE = 5,
    ACLSAN_DEVICE_REGISTER_NDDMA_LOOP3_STRIDE = 6,
    ACLSAN_DEVICE_REGISTER_NDDMA_LOOP4_STRIDE = 7,
    ACLSAN_DEVICE_REGISTER_MTE2_NZ = 8,
    ACLSAN_DEVICE_REGISTER_LOOP3 = 9,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP_SIZE_UBUF_TO_GM = 10,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP_SIZE_GM_TO_UBUF = 11,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP_SIZE_GM_TO_CBUF = 12,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP1_STRIDE_UBUF_TO_GM = 13,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP2_STRIDE_UBUF_TO_GM = 14,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP1_STRIDE_GM_TO_UBUF = 15,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP2_STRIDE_GM_TO_UBUF = 16,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP1_STRIDE_GM_TO_CBUF = 17,
    ACLSAN_DEVICE_REGISTER_DMA_LOOP2_STRIDE_GM_TO_CBUF = 18,
    ACLSAN_DEVICE_REGISTER_SET_PADDING = 19,
    ACLSAN_DEVICE_REGISTER_SET_PADDING_B = 20,
    ACLSAN_DEVICE_REGISTER_CTRL = 21,
    ACLSAN_DEVICE_REGISTER_CHANNEL_PARA = 22,
    ACLSAN_DEVICE_REGISTER_FPC = 23,
    ACLSAN_DEVICE_REGISTER_FMATRIX = 24,
    ACLSAN_DEVICE_REGISTER_FMATRIX_B = 25,
    ACLSAN_DEVICE_REGISTER_L3D_RPT = 26,
    ACLSAN_DEVICE_REGISTER_L3D_RPT_B = 27,
    ACLSAN_DEVICE_REGISTER_COUNT = 28
} AclsanDeviceRegisterId;

typedef struct AclsanDeviceRegisterStateData {
    AclsanDeviceEventHeader header;
    uint32_t regId;    // AclsanDeviceRegisterId
    uint32_t regIndex; // VECTOR_MASK: 0=MASK0, 1=MASK1; zero for other registers. Former reserved slot.
    uint64_t value;
} AclsanDeviceRegisterStateData;

// ==========================================
// ===========     SYNC CHECK      ==========
// ==========================================

// TODO: 源神想想synckind + action + scope如何保留信息
typedef enum AclsanDeviceSyncKind {
    ACLSAN_DEVICE_SYNC_KIND_UNKNOWN = 0,
    ACLSAN_DEVICE_SYNC_KIND_SET_WAIT_FLAG = 1,
    ACLSAN_DEVICE_SYNC_KIND_GET_RLS_BUF = 2,
    ACLSAN_DEVICE_SYNC_KIND_CROSS_CORE = 3,
    ACLSAN_DEVICE_SYNC_KIND_INTRA_BLOCK = 4
} AclsanDeviceSyncKind;

// Cross-core synchronization participant selection mode.
typedef enum AclsanDeviceSyncMode {
    ACLSAN_DEVICE_SYNC_MODE_GLOBAL = 0,        // All groups participate.
    ACLSAN_DEVICE_SYNC_MODE_GROUP_AIV = 1,     // AIV cores in the current group participate.
    ACLSAN_DEVICE_SYNC_MODE_GROUP_AIC_AIV = 2, // AIC and AIV cores in the current group participate.
    ACLSAN_DEVICE_SYNC_MODE_SINGLE_AIV = 4,    // AIC and one designated AIV core participate.
    ACLSAN_DEVICE_SYNC_MODE_UNKNOWN = 0xffffffffU
} AclsanDeviceSyncMode;

// TODO: 看SET / GET能否合并   OPEN / CLOSE ?
typedef enum AclsanDeviceSyncAction {
    ACLSAN_DEVICE_SYNC_ACTION_UNKNOWN = 0,
    ACLSAN_DEVICE_SYNC_ACTION_SET = 1, // set / wait flag
    ACLSAN_DEVICE_SYNC_ACTION_WAIT = 2,
    ACLSAN_DEVICE_SYNC_ACTION_GET = 3, // get / rls buf
    ACLSAN_DEVICE_SYNC_ACTION_RELEASE = 4
} AclsanDeviceSyncAction;

// TODO: 需要写出每个scope对应哪些指令
typedef enum AclsanDeviceSyncScope {
    ACLSAN_DEVICE_SYNC_SCOPE_UNKNOWN = 0,
    ACLSAN_DEVICE_SYNC_SCOPE_PIPE = 1, // 流水内 / 流水间有没有办法区分
    ACLSAN_DEVICE_SYNC_SCOPE_BLOCK = 2,
    ACLSAN_DEVICE_SYNC_SCOPE_CORE = 3,
    ACLSAN_DEVICE_SYNC_SCOPE_CLUSTER = 4,
    ACLSAN_DEVICE_SYNC_SCOPE_DEVICE = 5,
    ACLSAN_DEVICE_SYNC_SCOPE_SOC = 6
} AclsanDeviceSyncScope;

typedef struct AclsanDeviceSyncData {
    AclsanDeviceEventHeader header;
    uint32_t syncKind; // AclsanDeviceSyncKind
    uint32_t action;   // AclsanDeviceSyncAction
    uint32_t scope;    // AclsanDeviceSyncScope
    uint32_t srcPipe;
    uint32_t dstPipe;  // GET_BUF的pipe直接写dstPipe
    uint32_t mode;     // mode for GET/RLS or cross-core SET; UNKNOWN for cross-core WAIT
    uint64_t objectId; // event id, buffer id, or cross-core flag id
    uint32_t reserved[2];
} AclsanDeviceSyncData;

#endif // NPU_TOOLS_NPU_CHECK_INCLUDE_ACL_SAN_ACLSAN_CBDATA_DEVICE_H

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_COMPUTE_ACL_PTI_DATA_PMU_EVENTS_H
#define NPU_COMPUTE_ACL_PTI_DATA_PMU_EVENTS_H

#include "common/hardware_profile.h"
#include <array>
#include <cstdint>

namespace aclpti::data::pmu {

// PMU event numbers are 12-bit Event offsets: bits [11:8] select the unit (SU=0, FIXP=1,
// MTE=2, CUBE=3, BIF=4, VEC=5, L1=7) and bits [7:0] are the unit-local event ID. The block-select
// logic decides which signal set a unit-local ID refers to, so the same number can mean different
// signals across blocks and architectures.
//
// The constants below are the *logical* event identifiers used by collection and reporting. They
// happen to be written in the Ascend950 (A5) numbering, but they are only keys: every architecture
// resolves a key through its own table (kA5PmuEvents / kA6PmuEvents) below.

// Hardware event IDs shared by ArithmeticUtilization collection and metric calculation.
inline constexpr uint32_t CUBE_TOTAL_INSTRUCTION_EVENT = 768;
inline constexpr uint32_t CUBE_FP_INSTRUCTION_EVENT = 789;
inline constexpr uint32_t CUBE_INT_INSTRUCTION_EVENT = 790;
inline constexpr uint32_t CUBE_FP_ACTIVE_CYCLES_EVENT = 808;
inline constexpr uint32_t CUBE_INT_ACTIVE_CYCLES_EVENT = 809;
inline constexpr uint32_t CUBE_ACTIVE_CYCLES_EVENT = 810;
inline constexpr uint32_t VECTOR_ACTIVE_CYCLES_EVENT = 1281;
inline constexpr uint32_t SIMD_VF_ISSUE_CYCLES_EVENT = 1282;
inline constexpr uint32_t VECTOR_SFU_ACTIVE_CYCLES_EVENT = 1283;
inline constexpr uint32_t SIMT_VF_ISSUE_CYCLES_EVENT = 1284;
inline constexpr uint32_t SIMD_INSTRUCTION_ISSUE_EVENT = 1320;
inline constexpr uint32_t SIMT_EXU_INSTRUCTION_ISSUE_EVENT = 1466;
inline constexpr uint32_t SIMT_DVG_INSTRUCTION_ISSUE_EVENT = 1467;
inline constexpr uint32_t SIMT_DCU_INSTRUCTION_ISSUE_EVENT = 1468;

// Memory and pipeline event IDs used by the report metrics.
inline constexpr uint32_t SCALAR_ACTIVE_CYCLES_EVENT = 0x001U;
inline constexpr uint32_t ICACHE_MISS_EVENT = 0x035U;
inline constexpr uint32_t ICACHE_ACCESS_EVENT = 0x034U;
inline constexpr uint32_t L0A_READ_EVENT = 0x304U;
inline constexpr uint32_t L0A_WRITE_EVENT = 0x703U;
inline constexpr uint32_t L0B_READ_EVENT = 0x306U;
inline constexpr uint32_t L0B_WRITE_EVENT = 0x705U;
inline constexpr uint32_t L0C_WRITE_EVENT = 0x308U;
inline constexpr uint32_t L0C_READ_EVENT = 0x30AU;
inline constexpr uint32_t GM_TO_L1_EVENT = 0x422U;
inline constexpr uint32_t L0C_TO_GM_EVENT = 0x423U;
inline constexpr uint32_t L0A_READ_HIT_EVENT = 0x424U;
inline constexpr uint32_t L0A_READ_MISS_EVENT = 0x425U;
inline constexpr uint32_t L0A_READ_OTHER_EVENT = 0x426U;
inline constexpr uint32_t L0A_READ_HIT_ALT_EVENT = 0x427U;
inline constexpr uint32_t L0A_READ_MISS_ALT_EVENT = 0x428U;
inline constexpr uint32_t L0A_READ_OTHER_ALT_EVENT = 0x429U;
inline constexpr uint32_t L0A_WRITE_HIT_EVENT = 0x42AU;
inline constexpr uint32_t L0A_WRITE_MISS_EVENT = 0x42BU;
inline constexpr uint32_t L0A_WRITE_OTHER_EVENT = 0x42CU;
inline constexpr uint32_t L0A_WRITE_HIT_ALT_EVENT = 0x42DU;
inline constexpr uint32_t L0A_WRITE_MISS_ALT_EVENT = 0x42EU;
inline constexpr uint32_t L0A_WRITE_OTHER_ALT_EVENT = 0x42FU;
inline constexpr uint32_t UB_TO_GM_EVENT = 0x57FU;
inline constexpr uint32_t UB_TO_GM_ALT_EVENT = 0x580U;
inline constexpr uint32_t MTE2_INSTRUCTION_EVENT = 0x200U;
inline constexpr uint32_t MTE3_INSTRUCTION_EVENT = 0x201U;
inline constexpr uint32_t MTE2_ACTIVE_CYCLES_EVENT = 0x202U;
inline constexpr uint32_t MTE3_ACTIVE_CYCLES_EVENT = 0x203U;
inline constexpr uint32_t MTE1_INSTRUCTION_EVENT = 0x700U;
inline constexpr uint32_t MTE1_ACTIVE_CYCLES_EVENT = 0x702U;
inline constexpr uint32_t L1_READ_EVENT = 0x707U;
inline constexpr uint32_t L1_WRITE_EVENT = 0x709U;
inline constexpr uint32_t L0C_TO_L1_EVENT = 0x70EU;
inline constexpr uint32_t FIXPIPE_ACTIVE_CYCLES_EVENT = 0x714U;
inline constexpr uint32_t FIXPIPE_TRANSFER_EVENT = 0x717U;
inline constexpr uint32_t FIXPIPE_WRITE_EVENT = 0x70CU;
inline constexpr uint32_t UB_READ_EVENT = 0x571U;
inline constexpr uint32_t UB_WRITE_EVENT = 0x572U;
inline constexpr uint32_t LDU_UB_CONFLICT_EVENT = 0x540U;         // LDU UB conflict
inline constexpr uint32_t STU_UB_CONFLICT_EVENT = 0x556U;         // STU UB conflict
inline constexpr uint32_t SFU_RW_CONFLICT_EVENT = 0x560U;         // SFU RW conflict
inline constexpr uint32_t SFU_RR_CONFLICT_EVENT = 0x561U;         // SFU RR conflict
inline constexpr uint32_t SFU_WW_CONFLICT_EVENT = 0x562U;         // SFU WW conflict
inline constexpr uint32_t SFU_RMW_EVENT = 0x563U;                 // SFU RMW
inline constexpr uint32_t UB_EXT_READ_INSTRUCTION_EVENT = 0x56FU; // external UB read instruction

inline constexpr uint32_t LDG_EVENT = 0x573U;
inline constexpr uint32_t LDK_EVENT = 0x574U;
inline constexpr uint32_t STG_EVENT = 0x575U;
inline constexpr uint32_t STK_EVENT = 0x576U;
inline constexpr uint32_t RED_GM_EVENT = 0x578U;
inline constexpr uint32_t ATOM_GM_EVENT = 0x57CU;

// SU-local wait counters (unit 0), used by the ResourceConflict section.
inline constexpr uint32_t AIC_CUBE_WAIT_EVENT = 11;
inline constexpr uint32_t AIV_VEC_WAIT_EVENT = 12;
inline constexpr uint32_t MTE1_WAIT_EVENT = 13;
inline constexpr uint32_t MTE2_WAIT_EVENT = 14;
inline constexpr uint32_t MTE3_WAIT_EVENT = 15;

// NPU architectures with distinct PMU event numbering.
inline constexpr std::int64_t DAV_3510_ARCH = npucompute::DAV_3510_ARCH;
inline constexpr std::int64_t DAV_9201_ARCH = npucompute::DAV_9201_ARCH;

inline constexpr bool IsA6Architecture(std::int64_t architecture) { return architecture == DAV_9201_ARCH; }

struct PmuEventEntry {
    uint32_t logicalId;
    uint32_t eventId;
};

// Ascend950 (A5, dav-3510). The A5 hardware numbering is the logical numbering, so this table is
// the identity mapping; it is kept explicit so that each architecture owns a complete table.
inline constexpr PmuEventEntry kA5PmuEvents[] = {
    // CUBE (unit 3)
    {CUBE_TOTAL_INSTRUCTION_EVENT, 0x300U},
    {CUBE_FP_INSTRUCTION_EVENT, 0x315U},
    {CUBE_INT_INSTRUCTION_EVENT, 0x316U},
    {CUBE_FP_ACTIVE_CYCLES_EVENT, 0x328U},
    {CUBE_INT_ACTIVE_CYCLES_EVENT, 0x329U},
    {CUBE_ACTIVE_CYCLES_EVENT, 0x32AU},
    {L0A_READ_EVENT, 0x304U},
    {L0A_WRITE_EVENT, 0x703U},
    {L0B_READ_EVENT, 0x306U},
    {L0B_WRITE_EVENT, 0x705U},
    {L0C_WRITE_EVENT, 0x308U},
    {L0C_READ_EVENT, 0x30AU},
    // SU (unit 0)
    {SCALAR_ACTIVE_CYCLES_EVENT, 0x001U},
    {ICACHE_ACCESS_EVENT, 0x034U},
    {ICACHE_MISS_EVENT, 0x035U},
    {AIC_CUBE_WAIT_EVENT, 0x00BU},
    {AIV_VEC_WAIT_EVENT, 0x00CU},
    {MTE1_WAIT_EVENT, 0x00DU},
    {MTE2_WAIT_EVENT, 0x00EU},
    {MTE3_WAIT_EVENT, 0x00FU},
    // BIF (unit 4)
    {GM_TO_L1_EVENT, 0x422U},
    {L0C_TO_GM_EVENT, 0x423U},
    {L0A_READ_HIT_EVENT, 0x424U},
    {L0A_READ_MISS_EVENT, 0x425U},
    {L0A_READ_OTHER_EVENT, 0x426U},
    {L0A_READ_HIT_ALT_EVENT, 0x427U},
    {L0A_READ_MISS_ALT_EVENT, 0x428U},
    {L0A_READ_OTHER_ALT_EVENT, 0x429U},
    {L0A_WRITE_HIT_EVENT, 0x42AU},
    {L0A_WRITE_MISS_EVENT, 0x42BU},
    {L0A_WRITE_OTHER_EVENT, 0x42CU},
    {L0A_WRITE_HIT_ALT_EVENT, 0x42DU},
    {L0A_WRITE_MISS_ALT_EVENT, 0x42EU},
    {L0A_WRITE_OTHER_ALT_EVENT, 0x42FU},
    // VEC (unit 5)
    {VECTOR_ACTIVE_CYCLES_EVENT, 0x501U},
    {SIMD_VF_ISSUE_CYCLES_EVENT, 0x502U},
    {VECTOR_SFU_ACTIVE_CYCLES_EVENT, 0x503U},
    {SIMT_VF_ISSUE_CYCLES_EVENT, 0x504U},
    {SIMD_INSTRUCTION_ISSUE_EVENT, 0x528U},
    {LDU_UB_CONFLICT_EVENT, 0x540U},
    {STU_UB_CONFLICT_EVENT, 0x556U},
    {SFU_RW_CONFLICT_EVENT, 0x560U},
    {SFU_RR_CONFLICT_EVENT, 0x561U},
    {SFU_WW_CONFLICT_EVENT, 0x562U},
    {SFU_RMW_EVENT, 0x563U},
    {UB_EXT_READ_INSTRUCTION_EVENT, 0x56FU},
    {UB_READ_EVENT, 0x571U},
    {UB_WRITE_EVENT, 0x572U},
    {LDG_EVENT, 0x573U},          // LDG
    {LDK_EVENT, 0x574U},          // LDK
    {STG_EVENT, 0x575U},          // STG
    {STK_EVENT, 0x576U},          // STK
    {RED_GM_EVENT, 0x578U},       // RED GM
    {ATOM_GM_EVENT, 0x57CU},      // ATOM GM
    {UB_TO_GM_EVENT, 0x57FU},     // LDG miss
    {UB_TO_GM_ALT_EVENT, 0x580U}, // LDK miss
    {SIMT_EXU_INSTRUCTION_ISSUE_EVENT, 0x5BAU},
    {SIMT_DVG_INSTRUCTION_ISSUE_EVENT, 0x5BBU},
    {SIMT_DCU_INSTRUCTION_ISSUE_EVENT, 0x5BCU},
    // MTE (unit 2)
    {MTE2_INSTRUCTION_EVENT, 0x200U},
    {MTE3_INSTRUCTION_EVENT, 0x201U},
    {MTE2_ACTIVE_CYCLES_EVENT, 0x202U},
    {MTE3_ACTIVE_CYCLES_EVENT, 0x203U},
    // L1 / FIXP (unit 7)
    {MTE1_INSTRUCTION_EVENT, 0x700U},
    {MTE1_ACTIVE_CYCLES_EVENT, 0x702U},
    {L1_READ_EVENT, 0x707U},
    {L1_WRITE_EVENT, 0x709U},
    {L0C_TO_L1_EVENT, 0x70EU},
    {FIXPIPE_ACTIVE_CYCLES_EVENT, 0x714U},
    {FIXPIPE_TRANSFER_EVENT, 0x717U},
    {FIXPIPE_WRITE_EVENT, 0x70CU},
};

// Ascend960DT (A6, dav-9201). The VEC bank is renumbered from unit-local id 0x28 onwards; events
// whose A6 unit-local id differs from A5 are listed with the A6 value. All other banks keep the
// A5 numbering. Derived from Davinci V920 PMU DS (DavidV121 AIC/AIV columns).
inline constexpr PmuEventEntry kA6PmuEvents[] = {
    // CUBE (unit 3)
    {CUBE_TOTAL_INSTRUCTION_EVENT, 0x300U},
    {CUBE_FP_INSTRUCTION_EVENT, 0x315U},
    {CUBE_INT_INSTRUCTION_EVENT, 0x316U},
    {CUBE_FP_ACTIVE_CYCLES_EVENT, 0x328U},
    {CUBE_INT_ACTIVE_CYCLES_EVENT, 0x329U},
    {CUBE_ACTIVE_CYCLES_EVENT, 0x32AU},
    {L0A_READ_EVENT, 0x304U},
    {L0A_WRITE_EVENT, 0x703U},
    {L0B_READ_EVENT, 0x306U},
    {L0B_WRITE_EVENT, 0x705U},
    {L0C_WRITE_EVENT, 0x308U},
    {L0C_READ_EVENT, 0x30AU},
    // SU (unit 0)
    {SCALAR_ACTIVE_CYCLES_EVENT, 0x001U},
    {ICACHE_ACCESS_EVENT, 0x034U},
    {ICACHE_MISS_EVENT, 0x035U},
    {AIC_CUBE_WAIT_EVENT, 0x00BU},
    {AIV_VEC_WAIT_EVENT, 0x00CU},
    {MTE1_WAIT_EVENT, 0x00DU},
    {MTE2_WAIT_EVENT, 0x00EU},
    {MTE3_WAIT_EVENT, 0x00FU},
    // BIF (unit 4)
    {GM_TO_L1_EVENT, 0x422U},
    {L0C_TO_GM_EVENT, 0x423U},
    {L0A_READ_HIT_EVENT, 0x424U},
    {L0A_READ_MISS_EVENT, 0x425U},
    {L0A_READ_OTHER_EVENT, 0x426U},
    {L0A_READ_HIT_ALT_EVENT, 0x427U},
    {L0A_READ_MISS_ALT_EVENT, 0x428U},
    {L0A_READ_OTHER_ALT_EVENT, 0x429U},
    {L0A_WRITE_HIT_EVENT, 0x42AU},
    {L0A_WRITE_MISS_EVENT, 0x42BU},
    {L0A_WRITE_OTHER_EVENT, 0x42CU},
    {L0A_WRITE_HIT_ALT_EVENT, 0x42DU},
    {L0A_WRITE_MISS_ALT_EVENT, 0x42EU},
    {L0A_WRITE_OTHER_ALT_EVENT, 0x42FU},
    // VEC (unit 5): renumbered from unit-local 0x28 (idu_pmu_ins_iss_cnt -> 0x2B).
    {VECTOR_ACTIVE_CYCLES_EVENT, 0x501U},
    {SIMD_VF_ISSUE_CYCLES_EVENT, 0x502U},
    {VECTOR_SFU_ACTIVE_CYCLES_EVENT, 0x503U},
    {SIMT_VF_ISSUE_CYCLES_EVENT, 0x504U},
    {SIMD_INSTRUCTION_ISSUE_EVENT, 0x52BU},
    {LDU_UB_CONFLICT_EVENT, 0x54DU},
    {STU_UB_CONFLICT_EVENT, 0x563U},
    {SFU_RW_CONFLICT_EVENT, 0x56DU},
    {SFU_RR_CONFLICT_EVENT, 0x56EU},
    {SFU_WW_CONFLICT_EVENT, 0x56FU},
    {SFU_RMW_EVENT, 0x570U},
    {UB_EXT_READ_INSTRUCTION_EVENT, 0x57CU},
    {UB_READ_EVENT, 0x57EU},
    {UB_WRITE_EVENT, 0x57FU},
    {LDG_EVENT, 0x580U},          // LDG
    {LDK_EVENT, 0x581U},          // LDK
    {STG_EVENT, 0x582U},          // STG
    {STK_EVENT, 0x583U},          // STK
    {RED_GM_EVENT, 0x585U},       // RED GM
    {ATOM_GM_EVENT, 0x589U},      // ATOM GM
    {UB_TO_GM_EVENT, 0x58CU},     // LDG miss
    {UB_TO_GM_ALT_EVENT, 0x58DU}, // LDK miss
    {SIMT_EXU_INSTRUCTION_ISSUE_EVENT, 0x5C9U},
    {SIMT_DVG_INSTRUCTION_ISSUE_EVENT, 0x5CAU},
    {SIMT_DCU_INSTRUCTION_ISSUE_EVENT, 0x5CBU},
    // MTE (unit 2)
    {MTE2_INSTRUCTION_EVENT, 0x200U},
    {MTE3_INSTRUCTION_EVENT, 0x201U},
    {MTE2_ACTIVE_CYCLES_EVENT, 0x202U},
    {MTE3_ACTIVE_CYCLES_EVENT, 0x203U},
    // L1 / FIXP (unit 7)
    {MTE1_INSTRUCTION_EVENT, 0x700U},
    {MTE1_ACTIVE_CYCLES_EVENT, 0x702U},
    {L1_READ_EVENT, 0x707U},
    {L1_WRITE_EVENT, 0x709U},
    {L0C_TO_L1_EVENT, 0x70EU},
    {FIXPIPE_ACTIVE_CYCLES_EVENT, 0x714U},
    {FIXPIPE_TRANSFER_EVENT, 0x717U},
    {FIXPIPE_WRITE_EVENT, 0x70CU},
};

// Build the 12-bit lookup once at compile time. Every metric may read multiple events per block.
// Unlisted IDs keep their original value.
inline constexpr std::size_t PMU_EVENT_COUNT = 1U << 12U;
template <std::size_t N>
constexpr auto BuildPmuLookup(const PmuEventEntry (&entries)[N])
{
    std::array<std::uint16_t, PMU_EVENT_COUNT> ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        ids[i] = static_cast<std::uint16_t>(i);
    }
    for (const auto& entry : entries) {
        ids[entry.logicalId] = static_cast<std::uint16_t>(entry.eventId);
    }
    return ids;
}

inline constexpr auto kA5PmuLookup = BuildPmuLookup(kA5PmuEvents);
inline constexpr auto kA6PmuLookup = BuildPmuLookup(kA6PmuEvents);

inline constexpr uint32_t ResolvePmuEventId(std::int64_t architecture, uint32_t eventId)
{
    if (eventId >= PMU_EVENT_COUNT) {
        return eventId;
    }
    return IsA6Architecture(architecture) ? kA6PmuLookup[eventId] : kA5PmuLookup[eventId];
}

} // namespace aclpti::data::pmu

#endif // NPU_COMPUTE_ACL_PTI_DATA_PMU_EVENTS_H

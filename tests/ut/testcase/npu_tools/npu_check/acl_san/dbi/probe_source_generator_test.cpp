// Copyright (c) 2026 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#include <gtest/gtest.h>

#include "dbi/probe_source_generator.h"
#include "dbi/ctrlbin_generator.h"
#include "dbi/embedded_probe_resources.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <unistd.h>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aclsan {
namespace {

#define CHECK(condition)                                                                 \
    do {                                                                                 \
        if (!(condition)) {                                                              \
            std::cerr << "check failed at line " << __LINE__ << ": " #condition << '\n'; \
            return false;                                                                \
        }                                                                                \
    } while (false)

std::string_view FindProbeDefinition(std::string_view source, std::string_view symbol);

bool GeneratesCompleteDeterministicGroupSources()
{
    for (const auto group : AllProbeGroups()) {
        const GeneratedProbeSource first = GenerateProbeSource("dav-3510", group);
        const GeneratedProbeSource second = GenerateProbeSource("dav-3510", group);
        CHECK(first.success);
        CHECK(first.diagnostic.empty());
        CHECK(!first.symbols.empty());
        for (const auto& symbol : first.symbols) {
            const auto definition = FindProbeDefinition(first.source, symbol + "(");
            CHECK(!definition.empty());
            const bool simtCallee = IsSimtProbeGroup(group) && symbol != "__npu_check_probe_simt_call";
            CHECK(
                definition.find(
                    "extern __attribute__((noinline)) __attribute__((weak)) " +
                    std::string(simtCallee ? "__simt_callee__ " : "") + "__aicore__ void " + symbol + "(") !=
                std::string_view::npos);
        }
        CHECK(!first.source.empty());
        CHECK(!first.sourceMap.empty());
        CHECK(first.identity.size() == 16U);
        CHECK(first.source == second.source);
        CHECK(first.sourceMap == second.sourceMap);
        CHECK(first.identity == second.identity);
    }
    return true;
}

bool RendersNewPipelineDefinitions()
{
    const GeneratedProbeSource matrix = GenerateProbeSource("dav-3510", ProbeGroup::Matrix);
    CHECK(matrix.success);
    CHECK(matrix.source.find("__npu_check_probe_mad_mx_e5m2_e5m2") != std::string::npos);
    CHECK(matrix.source.find("static_cast<uint16_t>(PIPE_M), 415") != std::string::npos);
    CHECK(matrix.sourceMap.find("apiId=400 symbol=__npu_check_probe_mad_s8") != std::string::npos);

    const GeneratedProbeSource vector = GenerateProbeSource("dav-3510", ProbeGroup::Vector);
    CHECK(vector.success);
    CHECK(vector.source.find("__npu_check_probe_scatter_vnchwconv_b8") != std::string::npos);
    CHECK(vector.source.find("static_cast<uint16_t>(PIPE_V), 177") != std::string::npos);
    CHECK(vector.source.find("config, dstHighHalf, srcHighHalf") != std::string::npos);

    const GeneratedProbeSource scalar = GenerateProbeSource("dav-3510", ProbeGroup::Scalar);
    CHECK(scalar.success);
    CHECK(scalar.source.find("__npu_check_probe_st_atomic_b8") != std::string::npos);
    CHECK(scalar.source.find("__npu_check_probe_st_b64_imm") != std::string::npos);
    CHECK(scalar.source.find("__npu_check_probe_stp_b8") != std::string::npos);
    CHECK(scalar.source.find("__npu_check_probe_ldp_b64") != std::string::npos);
    CHECK(
        scalar.source.find("addr, static_cast<uint64_t>(offset), post, __cce_scalar::get_sys_va_base(), "
                           "0UL") != std::string::npos);
    const std::string_view stp = FindProbeDefinition(scalar.source, "__npu_check_probe_stp_b64");
    CHECK(stp.find("uint64_t addr, int64_t offset)") != std::string_view::npos);
    CHECK(stp.find("uint64_t post") == std::string_view::npos);
    CHECK(
        stp.find("addr, static_cast<uint64_t>(offset), 0UL, __cce_scalar::get_sys_va_base(), ") !=
        std::string_view::npos);
    const std::string_view ldp = FindProbeDefinition(scalar.source, "__npu_check_probe_ldp_b64");
    CHECK(ldp.find("uint64_t addr, int64_t offset)") != std::string_view::npos);
    CHECK(ldp.find("uint64_t post") == std::string_view::npos);
    const std::string_view mte2Nz = FindProbeDefinition(scalar.source, "__npu_check_probe_set_mte2_nz_para");
    CHECK(!mte2Nz.empty());
    CHECK(mte2Nz.find("config, 0UL, 0UL, 0UL, 0UL") != std::string_view::npos);

    const GeneratedProbeSource sync = GenerateProbeSource("dav-3510", ProbeGroup::Sync);
    CHECK(sync.success);
    CHECK(sync.source.find("__npu_check_probe_pipe_barrier") != std::string::npos);
    CHECK(sync.source.find("static_cast<uint16_t>(PIPE_S), 439") != std::string::npos);
    const GeneratedProbeSource simtContext = GenerateProbeSource("dav-3510", ProbeGroup::SimtContext);
    CHECK(simtContext.success);
    const auto call = FindProbeDefinition(simtContext.source, "__npu_check_probe_simt_call");
    CHECK(call.find("invocation = aclsan::WriteSimtCallContext(memInfo, pc)") != std::string_view::npos);
    const GeneratedProbeSource simt = GenerateProbeSource("dav-3510", ProbeGroup::SimtMemory);
    CHECK(simt.success);
    CHECK(simt.source.find("__npu_check_probe_simt_ldg_b128") != std::string::npos);
    CHECK(simt.source.find("__npu_check_probe_simt_stg_b128") != std::string::npos);
    CHECK(simt.source.find("__npu_check_probe_simt_lds_b128") != std::string::npos);
    CHECK(simt.source.find("__npu_check_probe_simt_sts_b128") != std::string::npos);
    CHECK(simt.source.find("aclsan::WriteSimtTraceRecord") != std::string::npos);
    const std::string_view genericLoad = FindProbeDefinition(simt.source, "__npu_check_probe_simt_ld_u8");
    CHECK(genericLoad.find("uint64_t base, int64_t offset") != std::string_view::npos);
    CHECK(genericLoad.find("WriteSimtTraceRecord(memInfo, pc, bid, 95, base, offset, 1U)") != std::string_view::npos);
    const std::string_view atomicAdd = FindProbeDefinition(simt.source, "__npu_check_probe_atom_add_g_u64");
    CHECK(atomicAdd.find("uint64_t base)") != std::string_view::npos);
    CHECK(atomicAdd.find("WriteSimtTraceRecord(memInfo, pc, bid, 372, base, 0, 8U)") != std::string_view::npos);
    const std::string_view reduce = FindProbeDefinition(simt.source, "__npu_check_probe_red_g_u32");
    CHECK(reduce.find("uint64_t base)") != std::string_view::npos);
    CHECK(reduce.find("WriteSimtTraceRecord(memInfo, pc, bid, 356, base, 0, 4U)") != std::string_view::npos);
    const std::string_view ubStore = FindProbeDefinition(simt.source, "__npu_check_probe_simt_sts_b32");
    CHECK(ubStore.find("WriteSimtTraceRecord(memInfo, pc, bid, 344, base, offset, 4U)") != std::string_view::npos);
    const GeneratedProbeSource simtUbAtomicReduce = GenerateProbeSource("dav-3510", ProbeGroup::SimtUbAtomicReduce);
    CHECK(simtUbAtomicReduce.success);
    const std::string_view ubAtomicAdd =
        FindProbeDefinition(simtUbAtomicReduce.source, "__npu_check_probe_atom_add_s_u32");
    CHECK(ubAtomicAdd.find("WriteSimtTraceRecord(memInfo, pc, bid, 365, base, 0, 4U)") != std::string_view::npos);
    const std::string_view ubReduce = FindProbeDefinition(simtUbAtomicReduce.source, "__npu_check_probe_red_s_u32");
    CHECK(ubReduce.find("WriteSimtTraceRecord(memInfo, pc, bid, 350, base, 0, 4U)") != std::string_view::npos);
    const std::string_view ubReduceHalf =
        FindProbeDefinition(simtUbAtomicReduce.source, "__npu_check_probe_red_s_fp16");
    CHECK(ubReduceHalf.find("WriteSimtTraceRecord(memInfo, pc, bid, 353, base, 0, 2U)") != std::string_view::npos);
    return true;
}

TEST(ProbeSourceGeneratorSimt, SyncOnlyRecordsBarriers)
{
    const auto generated = GenerateProbeSource("dav-3510", ProbeGroup::SimtSync);
    ASSERT_TRUE(generated.success) << generated.diagnostic;
    const auto bindings = BindingSymbols({ProbeGroup::SimtSync});
    const auto mixed = BindingSymbols({ProbeGroup::Vector, ProbeGroup::SimtContext, ProbeGroup::SimtSync});
    ASSERT_EQ(bindings.size(), 1U);
    ASSERT_EQ(generated.symbols.size(), 1U);
    for (const auto* symbol : {"__npu_check_probe_simt_barrier"}) {
        EXPECT_EQ(std::count(bindings.begin(), bindings.end(), symbol), 1) << symbol;
        EXPECT_EQ(std::count(generated.symbols.begin(), generated.symbols.end(), symbol), 1) << symbol;
        EXPECT_EQ(std::count(mixed.begin(), mixed.end(), symbol), 1) << symbol;
    }
    const auto barrier = FindProbeDefinition(generated.source, "__npu_check_probe_simt_barrier");
    EXPECT_NE(barrier.find("WriteSimtTraceRecord(memInfo, pc, bid, 436, 0UL, 0LL, 0U)"), std::string_view::npos);
    const auto memory = BindingSymbols({ProbeGroup::SimtMemory, ProbeGroup::Sync});
    EXPECT_EQ(std::count(memory.begin(), memory.end(), "__npu_check_probe_simt_barrier"), 0);
}

TEST(ProbeSourceGeneratorSimt, EmitsLaneEntryAndExitMarkers)
{
    const auto generated = GenerateProbeSource("dav-3510", ProbeGroup::SimtContext);
    ASSERT_TRUE(generated.success) << generated.diagnostic;
    const auto bindings = BindingSymbols({ProbeGroup::SimtContext});
    for (const auto* symbol : {"__npu_check_probe_simt_start", "__npu_check_probe_simt_end"}) {
        EXPECT_NE(std::find(bindings.begin(), bindings.end(), symbol), bindings.end());
        const auto definition = FindProbeDefinition(generated.source, symbol);
        EXPECT_NE(definition.find("__simt_callee__"), std::string_view::npos);
    }
    EXPECT_NE(generated.sourceMap.find("apiId=476 symbol=__npu_check_probe_simt_start"), std::string::npos);
    EXPECT_NE(generated.sourceMap.find("apiId=477 symbol=__npu_check_probe_simt_end"), std::string::npos);
}

bool RendersControlledMte2Definition()
{
    const GeneratedProbeSource generated = GenerateProbeSource("dav-3510", ProbeGroup::Mte2);
    CHECK(generated.success);
    CHECK(generated.source.find("#include \"trace_record.h\"") != std::string::npos);
    CHECK(generated.source.find("NPU_CHECK_PROBE_CUBE_ONLY") != std::string::npos);
    CHECK(generated.source.find("NPU_CHECK_PROBE_VECTOR_ONLY") != std::string::npos);
    CHECK(generated.source.find("defined(__DAV_CUBE__)") != std::string::npos);
    CHECK(generated.source.find("defined(__DAV_VEC__)") != std::string::npos);
    CHECK(generated.source.find("__npu_check_probe_copy_gm_to_cbuf_align_v2_b8") != std::string::npos);
    CHECK(generated.source.find("static_cast<uint16_t>(PIPE_MTE2), 74") != std::string::npos);
    CHECK(generated.source.find("// probe-definition: 0074") != std::string::npos);
    CHECK(generated.sourceMap.find("apiId=74") != std::string::npos);
    return true;
}

std::string_view FindProbeDefinition(std::string_view source, std::string_view symbol)
{
    const std::size_t symbolPosition = source.find(symbol);
    if (symbolPosition == std::string_view::npos) {
        return {};
    }
    const std::size_t definitionPosition = source.rfind("// probe-definition:", symbolPosition);
    if (definitionPosition == std::string_view::npos) {
        return {};
    }
    const std::size_t nextDefinition = source.find("// probe-definition:", symbolPosition);
    return source.substr(definitionPosition, nextDefinition - definitionPosition);
}

bool RendersNormalizedVectorSyncDefinitions()
{
    const GeneratedProbeSource generated = GenerateProbeSource("dav-3510", ProbeGroup::Sync);
    CHECK(generated.success);

    const std::vector<std::pair<std::string_view, std::string_view>> expected{
        {"__npu_check_probe_set_flag_v",
         "static_cast<uint64_t>(PIPE_V), static_cast<uint64_t>(dstPipe), eventId, 0UL, 0UL"},
        {"__npu_check_probe_set_flagi_v",
         "static_cast<uint64_t>(PIPE_V), static_cast<uint64_t>(dstPipe), eventId, 0UL, 0UL"},
        {"__npu_check_probe_wait_flag_v",
         "static_cast<uint64_t>(srcPipe), static_cast<uint64_t>(PIPE_V), eventId, 0UL, 0UL"},
        {"__npu_check_probe_wait_flagi_v",
         "static_cast<uint64_t>(srcPipe), static_cast<uint64_t>(PIPE_V), eventId, 0UL, 0UL"},
        {"__npu_check_probe_get_buf_v",
         "static_cast<uint64_t>(PIPE_V), static_cast<uint64_t>(bufId), static_cast<uint64_t>(mode), 0UL, 0UL"},
        {"__npu_check_probe_get_bufi_v", "static_cast<uint64_t>(PIPE_V), bufId, static_cast<uint64_t>(mode), 0UL, 0UL"},
        {"__npu_check_probe_rls_buf_v",
         "static_cast<uint64_t>(PIPE_V), static_cast<uint64_t>(bufId), static_cast<uint64_t>(mode), 0UL, 0UL"},
        {"__npu_check_probe_rls_bufi_v", "static_cast<uint64_t>(PIPE_V), bufId, static_cast<uint64_t>(mode), 0UL, 0UL"},
    };
    for (const auto& [symbol, arguments] : expected) {
        const std::string_view definition = FindProbeDefinition(generated.source, symbol);
        CHECK(!definition.empty());
        CHECK(definition.find(arguments) != std::string_view::npos);
    }
    return true;
}

bool RejectsUnsupportedRequests()
{
    CHECK(!GenerateProbeSource("dav-unknown", ProbeGroup::Mte2).success);
    CHECK(!GenerateProbeSource("dav-3510", static_cast<ProbeGroup>(255)).success);
    CHECK(ProbeGeneratorIdentity().size() == 16U);
    return true;
}

bool EmbedsPrivateProbeHeaders()
{
    CHECK(!EmbeddedTraceRecordHeader().empty());
    CHECK(!EmbeddedTraceBufferAbiHeader().empty());
    CHECK(EmbeddedTraceRecordHeader().find("WriteTraceRecord") != std::string_view::npos);
    CHECK(EmbeddedTraceBufferAbiHeader().find("AclsanRawTraceRecord") != std::string_view::npos);
    CHECK(EmbeddedProbeResourceIdentity().size() == 64U);
    CHECK(EmbeddedCtrlBinImplementationIdentity().size() == 64U);
    return true;
}

} // namespace
} // namespace aclsan

TEST(ProbeSourceGenerator, Main)
{
    ASSERT_TRUE(aclsan::GeneratesCompleteDeterministicGroupSources());
    ASSERT_TRUE(aclsan::RendersControlledMte2Definition());
    ASSERT_TRUE(aclsan::RendersNewPipelineDefinitions());
    ASSERT_TRUE(aclsan::RendersNormalizedVectorSyncDefinitions());
    ASSERT_TRUE(aclsan::RejectsUnsupportedRequests());
    ASSERT_TRUE(aclsan::EmbedsPrivateProbeHeaders());
}

namespace {
struct IntraBlockProbeCase {
    uint16_t instruction;
    const char* symbol;
    const char* operands;
    const char* recordArguments;
};

class IntraBlockProbeTest : public ::testing::TestWithParam<IntraBlockProbeCase> {};

TEST_P(IntraBlockProbeTest, PreservesPipeAndFlagLayout)
{
    const auto& expected = GetParam();
    SCOPED_TRACE(expected.symbol);
    const auto generated = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::Sync);
    ASSERT_TRUE(generated.success) << generated.diagnostic;
    const auto definition = aclsan::FindProbeDefinition(generated.source, std::string(expected.symbol) + "(");
    ASSERT_FALSE(definition.empty());
    EXPECT_NE(definition.find(std::string("uint32_t bid, ") + expected.operands + ")"), std::string_view::npos);
    EXPECT_NE(
        definition.find("static_cast<uint16_t>(PIPE_S), " + std::to_string(expected.instruction) + ","),
        std::string_view::npos);
    EXPECT_NE(definition.find(expected.recordArguments), std::string_view::npos);
}

INSTANTIATE_TEST_SUITE_P(
    Mode4Forms, IntraBlockProbeTest,
    ::testing::Values(
        IntraBlockProbeCase{
            464, "__npu_check_probe_set_intra_block_v", "uint64_t syncId",
            "static_cast<uint64_t>(PIPE_V), syncId, 0UL, 0UL, 0UL"},
        IntraBlockProbeCase{
            465, "__npu_check_probe_set_intra_blocki_v", "uint8_t syncId",
            "static_cast<uint64_t>(PIPE_V), static_cast<uint64_t>(syncId), 0UL, 0UL, 0UL"},
        IntraBlockProbeCase{
            466, "__npu_check_probe_wait_intra_block_v", "uint64_t syncId",
            "static_cast<uint64_t>(PIPE_V), syncId, 0UL, 0UL, 0UL"},
        IntraBlockProbeCase{
            467, "__npu_check_probe_wait_intra_blocki_v", "uint8_t syncId",
            "static_cast<uint64_t>(PIPE_V), static_cast<uint64_t>(syncId), 0UL, 0UL, 0UL"}));
} // namespace

TEST(ProbeSourceGenerator, VectorGroupIncludesUbufTransfer)
{
    const auto generated = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::Vector);
    ASSERT_TRUE(generated.success) << generated.diagnostic;
    EXPECT_EQ(generated.symbols.size(), 15U);
    const auto bindings = aclsan::BindingSymbols({aclsan::ProbeGroup::Vector});
    EXPECT_TRUE(
        std::is_permutation(generated.symbols.begin(), generated.symbols.end(), bindings.begin(), bindings.end()));
    EXPECT_NE(
        std::find(generated.symbols.begin(), generated.symbols.end(), "__npu_check_probe_copy_ubuf_to_ubuf"),
        generated.symbols.end());
    EXPECT_NE(generated.source.find("static_cast<uint16_t>(PIPE_V), 174"), std::string::npos);
    EXPECT_NE(generated.source.find("__npu_check_probe_vtranspose"), std::string::npos);
    EXPECT_NE(generated.source.find("__npu_check_probe_ldva"), std::string::npos);
    EXPECT_NE(generated.source.find("__npu_check_probe_simt_call"), std::string::npos);
    const auto call = aclsan::FindProbeDefinition(generated.source, "__npu_check_probe_simt_call");
    EXPECT_NE(call.find("invocation = aclsan::WriteSimtCallContext(memInfo, pc)"), std::string_view::npos);
    EXPECT_NE(call.find("invocation, 0UL, 0UL, 0UL, 0UL"), std::string_view::npos);
    EXPECT_NE(call.find("aclsan::WriteTraceRecord"), std::string_view::npos);
    const auto simt = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::SimtContext);
    ASSERT_TRUE(simt.success) << simt.diagnostic;
    EXPECT_EQ(call, aclsan::FindProbeDefinition(simt.source, "__npu_check_probe_simt_call"));
}

TEST(ProbeSourceGeneratorScalarDev, IncludesAllWidthsAndByteOffsets)
{
    const auto generated = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::Scalar);
    ASSERT_TRUE(generated.success);
    const auto bindings = aclsan::BindingSymbols({aclsan::ProbeGroup::Scalar});
    uint32_t id = 64;
    for (const char* op : {"st", "ld"}) {
        for (uint32_t bits : {64U, 32U, 16U, 8U}) {
            const std::string symbol = std::string("__npu_check_probe_") + op + "_dev_b" + std::to_string(bits);
            SCOPED_TRACE(symbol);
            EXPECT_NE(std::find(bindings.begin(), bindings.end(), symbol), bindings.end());
            EXPECT_NE(
                generated.sourceMap.find("apiId=" + std::to_string(id++) + " symbol=" + symbol), std::string::npos);
            const auto start = generated.source.find(symbol + "(");
            ASSERT_NE(start, std::string::npos);
            const auto definition = generated.source.substr(start, generated.source.find("\n}", start) - start);
            EXPECT_NE(definition.find("uint64_t addr, int64_t offset)"), std::string::npos);
            EXPECT_NE(definition.find("addr, static_cast<uint64_t>(offset), 0UL, 0UL, 0UL"), std::string::npos);
            EXPECT_NE(definition.find("PIPE_S"), std::string::npos);
        }
    }
}

TEST(ProbeSourceGeneratorCtrl, CapturesFullCtrlOperandForScalarAndDmaGroups)
{
    using namespace aclsan;
    for (const auto group : {ProbeGroup::Scalar, ProbeGroup::Mte3, ProbeGroup::Fixpipe}) {
        const auto bindings = BindingSymbols({group});
        EXPECT_NE(std::find(bindings.begin(), bindings.end(), "__npu_check_probe_set_ctrl"), bindings.end());
    }
    const auto generated = GenerateProbeSource("dav-3510", ProbeGroup::Scalar);
    ASSERT_TRUE(generated.success);
    const auto definition = FindProbeDefinition(generated.source, "__npu_check_probe_set_ctrl");
    ASSERT_FALSE(definition.empty());
    EXPECT_NE(definition.find("uint64_t config)"), std::string_view::npos);
    EXPECT_NE(definition.find("DeviceInstructionCategory::RegisterState"), std::string_view::npos);
    EXPECT_NE(definition.find("static_cast<uint16_t>(PIPE_S), 159,"), std::string_view::npos);
    EXPECT_NE(definition.find("config, 0UL, 0UL, 0UL, 0UL"), std::string_view::npos);
    EXPECT_NE(generated.sourceMap.find("apiId=159 symbol=__npu_check_probe_set_ctrl"), std::string::npos);
}

TEST(ProbeSourceGeneratorImg2Col, UsesMatchingL0ATunerAndTraceIds)
{
    struct TempFile {
        char path[64] = "/tmp/aclsan-img2col-XXXXXX";
        ~TempFile() { std::remove(path); }
    } file;
    const int fd = mkstemp(file.path);
    ASSERT_GE(fd, 0);
    close(fd);

    using namespace aclsan;
    std::string diagnostic;
    ASSERT_TRUE(GenerateCtrlBin(file.path, {ProbeGroup::Mte1}, diagnostic)) << diagnostic;
    std::ifstream input(file.path, std::ios::binary);
    const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    ASSERT_GE(bytes.size(), 12U);
    const auto read16 = [&bytes](size_t offset) -> uint16_t {
        return static_cast<uint16_t>(bytes.at(offset) | (static_cast<uint16_t>(bytes.at(offset + 1)) << 8U));
    };
    const size_t bindingsEnd = 12U + read16(6);
    ASSERT_LE(bindingsEnd + 4U, bytes.size());
    const std::string names(bytes.begin() + bindingsEnd + 4U, bytes.end());
    std::vector<std::string> symbols;
    for (size_t begin = 0, end = 0; end < names.size(); ++end) {
        if (names[end] == '\f' || names[end] == '\0') {
            symbols.push_back(names.substr(begin, end - begin));
            begin = end + 1;
        }
    }

    const auto generated = GenerateProbeSource("dav-3510", ProbeGroup::Mte1);
    ASSERT_TRUE(generated.success);
    unsigned found = 0;
    for (size_t offset = 12U; offset < bindingsEnd;) {
        ASSERT_LE(offset + 6U, bindingsEnd);
        const uint16_t id = read16(offset);
        if (id == 153 || id == 154) {
            const uint16_t functionId = read16(offset + 2U);
            ASSERT_LT(functionId, symbols.size());
            const std::string symbol =
                id == 153 ? "__npu_check_probe_img2colv2_cbuf_to_ca_b8" : "__npu_check_probe_img2colv2_cbuf_to_ca_b16";
            const std::string traceId = id == 153 ? "153" : "154";
            EXPECT_EQ(symbols[functionId], symbol);
            const auto definition = FindProbeDefinition(generated.source, symbol);
            EXPECT_NE(definition.find("PIPE_MTE1), " + traceId + ","), std::string_view::npos);
            ++found;
        }
        offset += 6U + 2U * read16(offset + 4U);
        ASSERT_LE(offset, bindingsEnd);
    }
    EXPECT_EQ(found, 2U);
}

TEST(ProbeSourceGeneratorScalarAtomic, IncludesAllWidthsAndPostArgument)
{
    const auto generated = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::Scalar);
    ASSERT_TRUE(generated.success);
    const auto bindings = aclsan::BindingSymbols({aclsan::ProbeGroup::Scalar});
    struct Case {
        uint32_t id;
        const char* symbol;
    };
    const Case cases[] = {
        {56, "__npu_check_probe_st_atomic_b32"},  {57, "__npu_check_probe_st_atomic_b16"},
        {58, "__npu_check_probe_st_atomic_b8"},   {59, "__npu_check_probe_sti_atomic_b32"},
        {60, "__npu_check_probe_sti_atomic_b16"}, {61, "__npu_check_probe_sti_atomic_b8"},
    };
    for (const auto& test : cases) {
        SCOPED_TRACE(test.symbol);
        EXPECT_NE(std::find(bindings.begin(), bindings.end(), test.symbol), bindings.end());
        EXPECT_NE(
            generated.sourceMap.find("apiId=" + std::to_string(test.id) + " symbol=" + test.symbol), std::string::npos);
        const auto start = generated.source.find(std::string(test.symbol) + "(");
        ASSERT_NE(start, std::string::npos);
        const auto definition = generated.source.substr(start, generated.source.find("\n}", start) - start);
        EXPECT_NE(definition.find("uint64_t addr, int64_t offset, uint64_t post)"), std::string::npos);
        EXPECT_NE(
            definition.find("addr, static_cast<uint64_t>(offset), post, __cce_scalar::get_sys_va_base(), "
                            "0UL, static_cast<uint32_t>(get_st_atomic_cfg())"),
            std::string::npos);
        EXPECT_NE(definition.find("PIPE_S"), std::string::npos);
    }
}

TEST(ProbeSourceGeneratorScalarAtomic, SerializesIdsAndAddressOperands)
{
    struct TempFile {
        char path[64] = "/tmp/aclsan-scalar-atomic-XXXXXX";
        ~TempFile() { std::remove(path); }
    } file;
    const int fd = mkstemp(file.path);
    ASSERT_GE(fd, 0);
    close(fd);
    std::string diagnostic;
    ASSERT_TRUE(aclsan::GenerateCtrlBin(file.path, {aclsan::ProbeGroup::Scalar}, diagnostic)) << diagnostic;
    std::ifstream input(file.path, std::ios::binary);
    const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    ASSERT_GE(bytes.size(), 12U);
    const auto read16 = [&](size_t offset) -> uint16_t {
        return static_cast<uint16_t>(bytes.at(offset) | (static_cast<uint16_t>(bytes.at(offset + 1)) << 8U));
    };
    // ctrl.bin has a 12-byte header, followed by variable-length instruction bindings.
    const size_t bindingsEnd = 12U + read16(6);
    ASSERT_LE(bindingsEnd + 4, bytes.size());
    const std::string names(bytes.begin() + bindingsEnd + 4, bytes.end());
    std::vector<std::string> symbols;
    for (size_t begin = 0, end = 0; end < names.size(); ++end) {
        if (names[end] == '\f' || names[end] == '\0') {
            symbols.push_back(names.substr(begin, end - begin));
            begin = end + 1;
        }
    }
    const char* atomRedTypes[] = {"atom_u32", "atom_s32", "atom_u64", "atom_s64", "red_u32",
                                  "red_s32",  "red_f16",  "red_bf16", "red_f32"};
    unsigned found = 0;
    unsigned foundAtomRed = 0;
    for (size_t offset = 12; offset < bindingsEnd;) {
        ASSERT_LE(offset + 6, bindingsEnd);
        const uint16_t id = read16(offset);
        const uint16_t functionId = read16(offset + 2);
        const uint16_t count = read16(offset + 4);
        ASSERT_LE(offset + 6U + 2U * count, bindingsEnd);
        if (id >= 56 && id <= 61) {
            ++found;
            ASSERT_LT(functionId, symbols.size());
            const std::string width = std::to_string(32U >> ((id - 56) % 3));
            EXPECT_EQ(
                symbols[functionId], "__npu_check_probe_" + std::string(id <= 58 ? "st" : "sti") + "_atomic_b" + width);
            ASSERT_EQ(count, 3U);
            EXPECT_EQ(read16(offset + 6), 1U);  // Address (operand 0 is the stored value).
            EXPECT_EQ(read16(offset + 8), 2U);  // Signed offset.
            EXPECT_EQ(read16(offset + 10), 3U); // Post-update selector.
        }
        if (id >= 427 && id <= 435) {
            ++foundAtomRed;
            ASSERT_LT(functionId, symbols.size());
            EXPECT_EQ(symbols[functionId], "__npu_check_probe_scalar_" + std::string(atomRedTypes[id - 427]));
            ASSERT_EQ(count, id <= 430 ? 5U : 3U);
            for (uint16_t i = 0; i < count - 1; ++i) {
                EXPECT_EQ(read16(offset + 6U + 2U * i), i);
            }
            EXPECT_EQ(read16(offset + 6U + 2U * (count - 1)), UINT16_MAX);
        }
        offset += 6U + 2U * count;
    }
    EXPECT_EQ(found, 6U);
    EXPECT_EQ(foundAtomRed, 9U);
}

TEST(ProbeSourceGeneratorScalarAtomic, IncludesScalarAtomAndRed)
{
    const auto generated = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::Scalar);
    ASSERT_TRUE(generated.success);
    const auto bindings = aclsan::BindingSymbols({aclsan::ProbeGroup::Scalar});
    const char* types[] = {"atom_u32", "atom_s32", "atom_u64", "atom_s64", "red_u32",
                           "red_s32",  "red_f16",  "red_bf16", "red_f32"};
    for (uint32_t i = 0; i < 9; ++i) {
        const auto symbol = "__npu_check_probe_scalar_" + std::string(types[i]);
        SCOPED_TRACE(symbol);
        EXPECT_NE(std::find(bindings.begin(), bindings.end(), symbol), bindings.end());
        EXPECT_NE(
            generated.sourceMap.find("apiId=" + std::to_string(427 + i) + " symbol=" + symbol), std::string::npos);
        const auto start = generated.source.find(symbol + "(");
        ASSERT_NE(start, std::string::npos);
        const auto definition = generated.source.substr(start, generated.source.find("\n}", start) - start);
        EXPECT_NE(definition.find("PIPE_S), " + std::to_string(427 + i) + ","), std::string::npos);
        const std::string operands =
            i < 4 ? "uint64_t xd, uint64_t xn, uint64_t xm, uint64_t xt" : "uint64_t xn, uint64_t xm";
        EXPECT_NE(definition.find(operands), std::string::npos);
        EXPECT_NE(definition.find("uint64_t atomicType)"), std::string::npos);
        EXPECT_NE(
            definition.find(i < 4 ? "xd, xn, xm, xt, atomicType" : "xn, xm, atomicType, 0UL, 0UL"), std::string::npos);
    }
}

TEST(ProbeSourceGenerator, CapturesPushPbAndVfOperands)
{
    const auto vector = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::Vector);
    ASSERT_TRUE(vector.success);
    EXPECT_NE(vector.source.find("__npu_check_probe_push_pb"), std::string::npos);
    EXPECT_NE(vector.source.find("PIPE_S), 482,"), std::string::npos);
    EXPECT_NE(vector.sourceMap.find("apiId=482 symbol=__npu_check_probe_push_pb"), std::string::npos);
    EXPECT_EQ(vector.sourceMap.find("apiId=480 symbol=__npu_check_probe_push_pb"), std::string::npos);
    EXPECT_NE(vector.source.find("x1, x2, x3, x4, 0UL"), std::string::npos);
    EXPECT_NE(vector.source.find("__npu_check_probe_vf"), std::string::npos);
    EXPECT_NE(vector.source.find("entryPc, instructionCount, 0UL, 0UL, 0UL"), std::string::npos);
}

TEST(ProbeSourceGenerator, IncludesMovemask93Binding)
{
    using namespace aclsan;
    const auto generated = GenerateProbeSource("dav-3510", ProbeGroup::Vector);
    ASSERT_TRUE(generated.success);
    const auto bindings = BindingSymbols({ProbeGroup::Vector});
    EXPECT_NE(std::find(bindings.begin(), bindings.end(), "__npu_check_probe_movemask"), bindings.end());
    EXPECT_NE(generated.sourceMap.find("apiId=93 symbol=__npu_check_probe_movemask\n"), std::string::npos);
    const auto definition = FindProbeDefinition(generated.source, "__npu_check_probe_movemask");
    ASSERT_FALSE(definition.empty());
    EXPECT_NE(definition.find("uint64_t maskIndex, uint64_t mask)"), std::string_view::npos);
    EXPECT_NE(definition.find("DeviceInstructionCategory::RegisterState"), std::string_view::npos);
    EXPECT_NE(definition.find("static_cast<uint16_t>(PIPE_S), 93,"), std::string_view::npos);
    EXPECT_NE(definition.find("maskIndex, mask, 0UL, 0UL, 0UL"), std::string_view::npos);
}

TEST(ProbeSourceGeneratorSimt, PreservesLoadStoreWidthsInLaneWriter)
{
    const auto generated = aclsan::GenerateProbeSource("dav-3510", aclsan::ProbeGroup::SimtMemory);
    ASSERT_TRUE(generated.success) << generated.diagnostic;
    for (const auto& item : std::vector<std::pair<std::string, unsigned>>{
             {"ldg_u8", 1},
             {"ldg_s8", 1},
             {"ldg_u16", 2},
             {"ldg_s16", 2},
             {"ldg_b32", 4},
             {"ldg_b64", 8},
             {"ldg_b128", 16},
             {"stg_b8", 1},
             {"stg_b16", 2},
             {"stg_b32", 4},
             {"stg_b64", 8},
             {"stg_b128", 16}}) {
        const auto definition = aclsan::FindProbeDefinition(generated.source, "__npu_check_probe_simt_" + item.first);
        EXPECT_NE(definition.find("base, offset, " + std::to_string(item.second) + "U"), std::string_view::npos)
            << item.first;
    }
}

// Copyright (c) 2025 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#include "dbi/dbi_pipeline.h"
#include "dbi/ctrlbin_generator.h"
#include "dbi/probe_source_generator.h"
#include "dbi/tool_runner.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace aclsan {
namespace {

TEST(DbiPipelineTest, NormalizesProbeGroupsAndRejectsDuplicates)
{
    const auto groups = NormalizeProbeGroups({ProbeGroup::Sync, ProbeGroup::Mte2, ProbeGroup::Sync});
    ASSERT_EQ(groups.size(), 3U);
    EXPECT_EQ(groups[0], ProbeGroup::Mte2);
    EXPECT_EQ(groups[1], ProbeGroup::Scalar);
    EXPECT_EQ(groups[2], ProbeGroup::Sync);
}

TEST(DbiPipelineTest, AddsScalarDependencyForEveryMemoryConsumerGroup)
{
    for (const ProbeGroup consumer : {ProbeGroup::Mte2, ProbeGroup::Mte3, ProbeGroup::Fixpipe}) {
        const auto groups = NormalizeProbeGroups({consumer});
        ASSERT_EQ(groups.size(), 2U) << ProbeGroupName(consumer);
        EXPECT_NE(std::find(groups.begin(), groups.end(), consumer), groups.end()) << ProbeGroupName(consumer);
        EXPECT_NE(std::find(groups.begin(), groups.end(), ProbeGroup::Scalar), groups.end())
            << ProbeGroupName(consumer);
    }
}

TEST(DbiPipelineTest, ObjectAndCtrlbinPlansAgreeForEveryProbeMask)
{
    const std::pair<uint32_t, ProbeGroup> groupBits[] = {
        {PROBE_GROUP_MTE1, ProbeGroup::Mte1},
        {PROBE_GROUP_MTE2, ProbeGroup::Mte2},
        {PROBE_GROUP_MTE3, ProbeGroup::Mte3},
        {PROBE_GROUP_FIXPIPE, ProbeGroup::Fixpipe},
        {PROBE_GROUP_SYNC, ProbeGroup::Sync},
        {PROBE_GROUP_SCALAR, ProbeGroup::Scalar},
        {PROBE_GROUP_MATRIX, ProbeGroup::Matrix},
        {PROBE_GROUP_VECTOR, ProbeGroup::Vector},
        {PROBE_GROUP_BOUNDARY, ProbeGroup::Boundary},
        {PROBE_GROUP_SIMT_MEMORY, ProbeGroup::SimtMemory},
        {PROBE_GROUP_SIMT_UB_ATOMIC_REDUCE, ProbeGroup::SimtUbAtomicReduce},
        {PROBE_GROUP_SIMT_CONTEXT, ProbeGroup::SimtContext},
        {PROBE_GROUP_SIMT_SYNC, ProbeGroup::SimtSync},
    };
    for (uint32_t mask = 0; mask <= PROBE_GROUP_ALL; ++mask) {
        std::vector<ProbeGroup> rawGroups;
        for (const auto& [bit, group] : groupBits) {
            if ((mask & bit) != 0U) {
                rawGroups.push_back(group);
            }
        }
        const auto normalized = NormalizeProbeGroups(rawGroups);
        EXPECT_EQ(ProbeGroupsFromMask(mask), normalized) << "mask=" << mask;
        EXPECT_EQ(BindingSymbols(rawGroups), BindingSymbols(normalized)) << "mask=" << mask;
    }
}

TEST(DbiPipelineTest, NamesNewPipelineGroups)
{
    EXPECT_EQ(ProbeGroupName(ProbeGroup::Matrix), "matrix");
    EXPECT_EQ(ProbeGroupName(ProbeGroup::Vector), "vector");
    EXPECT_EQ(ProbeGroupName(ProbeGroup::SimtMemory), "simt_memory");
    EXPECT_EQ(ProbeGroupName(ProbeGroup::SimtUbAtomicReduce), "simt_ub_atomic_reduce");
    EXPECT_EQ(ProbeGroupName(ProbeGroup::SimtContext), "simt_context");
    EXPECT_EQ(ProbeGroupName(ProbeGroup::SimtSync), "simt_sync");
    EXPECT_EQ(PROBE_GROUP_ALL & PROBE_GROUP_MATRIX, PROBE_GROUP_MATRIX);
    EXPECT_EQ(PROBE_GROUP_ALL & PROBE_GROUP_VECTOR, PROBE_GROUP_VECTOR);
}

TEST(DbiPipelineTest, SimtUbAtomicReduceSharesContextAndBarrierWithSync)
{
    const auto symbols = BindingSymbols(
        ProbeGroupsFromMask(PROBE_GROUP_SIMT_UB_ATOMIC_REDUCE | PROBE_GROUP_SIMT_CONTEXT | PROBE_GROUP_SIMT_SYNC));
    for (const auto* symbol :
         {"__npu_check_probe_simt_call", "__npu_check_probe_simt_barrier", "__npu_check_probe_atom_cas_s_u32",
          "__npu_check_probe_red_s_fp16"}) {
        EXPECT_EQ(std::count(symbols.begin(), symbols.end(), symbol), 1) << symbol;
    }
    EXPECT_EQ(std::count(symbols.begin(), symbols.end(), "__npu_check_probe_simt_lds_b32"), 0);
    EXPECT_EQ(std::count(symbols.begin(), symbols.end(), "__npu_check_probe_simt_sts_b128"), 0);
    EXPECT_EQ(std::count(symbols.begin(), symbols.end(), "__npu_check_probe_simt_ldg_b32"), 0);
}

TEST(DbiPipelineTest, GenericSimtMemoryIsBoundOnceForEachToolCombination)
{
    const auto raceSymbols = BindingSymbols(ProbeGroupsFromMask(PROBE_GROUP_SIMT_UB_ATOMIC_REDUCE));
    const auto memorySymbols = BindingSymbols(ProbeGroupsFromMask(PROBE_GROUP_SIMT_MEMORY));
    for (const auto* suffix : {"ld_u8", "ld_s8", "ld_u16", "ld_s16", "ld_b32", "st_b8", "st_b16", "st_b32"}) {
        const auto symbol = std::string("__npu_check_probe_simt_") + suffix;
        EXPECT_EQ(std::count(raceSymbols.begin(), raceSymbols.end(), symbol), 0) << symbol;
        EXPECT_EQ(std::count(memorySymbols.begin(), memorySymbols.end(), symbol), 1) << symbol;
    }
    for (const auto* suffix :
         {"lds_u8", "lds_s8", "lds_u16", "lds_s16", "lds_b32", "sts_b8", "sts_b16", "sts_b32", "sts_b64", "sts_b128"}) {
        const auto symbol = std::string("__npu_check_probe_simt_") + suffix;
        EXPECT_EQ(std::count(raceSymbols.begin(), raceSymbols.end(), symbol), 0) << symbol;
        EXPECT_EQ(std::count(memorySymbols.begin(), memorySymbols.end(), symbol), 1) << symbol;
    }
}

TEST(DbiPipelineTest, SimtContextOwnsCallAndThreadProbes)
{
    const auto groups = ProbeGroupsFromMask(PROBE_GROUP_SIMT_CONTEXT);
    ASSERT_EQ(groups.size(), 1U);
    const auto bindings = BindingSymbols(groups);
    for (const auto* symbol :
         {"__npu_check_probe_simt_call", "__npu_check_probe_simt_start", "__npu_check_probe_simt_end"}) {
        EXPECT_NE(std::find(bindings.begin(), bindings.end(), symbol), bindings.end()) << symbol;
    }
    const auto mixed = BindingSymbols({ProbeGroup::Vector, ProbeGroup::SimtContext});
    EXPECT_EQ(std::count(mixed.begin(), mixed.end(), "__npu_check_probe_simt_call"), 1);
}

TEST(DbiPipelineTest, ValidatesRequestFields)
{
    DbiRequest request{};
    request.inputKernel = "/tmp/input.o";
    request.outputKernel = "/tmp/output.o";
    request.arch = "dav-3510";
    request.probeGroups = {ProbeGroup::Mte2};
    EXPECT_TRUE(ValidateRequest(request).empty());

    request.arch.clear();
    EXPECT_EQ(ValidateRequest(request), "architecture is empty");
}

TEST(DbiPipelineTest, ResolvesToolchainFromExplicitRoot)
{
    const boost::filesystem::path root = boost::filesystem::temp_directory_path() / "dbi_toolchain_test";
    boost::filesystem::remove_all(root);
    boost::filesystem::create_directories(root / "tools/bisheng_compiler/bin");
    for (const char* name : {"bisheng", "bisheng-tune", "ld.lld", "llvm-objdump"}) {
        std::ofstream((root / "tools/bisheng_compiler/bin" / name).string()).put('\n');
    }

    const auto toolchain = ResolveToolchain(root.string());
    EXPECT_EQ(toolchain.bisheng, (root / "tools/bisheng_compiler/bin/bisheng").string());
    EXPECT_EQ(toolchain.bishengTune, (root / "tools/bisheng_compiler/bin/bisheng-tune").string());
    EXPECT_EQ(toolchain.ldLld, (root / "tools/bisheng_compiler/bin/ld.lld").string());
    EXPECT_EQ(toolchain.llvmObjdump, (root / "tools/bisheng_compiler/bin/llvm-objdump").string());
    EXPECT_FALSE(toolchain.Complete());
    for (const char* name : {"bisheng", "bisheng-tune", "ld.lld", "llvm-objdump"}) {
        ASSERT_EQ(chmod((root / "tools/bisheng_compiler/bin" / name).c_str(), 0755), 0);
    }
    EXPECT_TRUE(toolchain.Complete());
    boost::filesystem::remove_all(root);
}

TEST(DbiPipelineTest, ResolvesToolchainWithSymlinkedExecutable)
{
    const boost::filesystem::path root = boost::filesystem::temp_directory_path() / "dbi_toolchain_symlink_test";
    boost::filesystem::remove_all(root);
    const auto bin = root / "tools/bisheng_compiler/bin";
    boost::filesystem::create_directories(bin);
    for (const char* name : {"bisheng", "bisheng-tune", "lld", "llvm-objdump"}) {
        std::ofstream((bin / name).string()).put('\n');
        ASSERT_EQ(chmod((bin / name).c_str(), 0755), 0);
    }
    boost::filesystem::create_symlink("lld", bin / "ld.lld");

    const auto toolchain = ResolveToolchain(root.string());
    EXPECT_EQ(toolchain.ldLld, (bin / "ld.lld").string());
    EXPECT_TRUE(toolchain.Complete());
    boost::filesystem::remove_all(root);
}

TEST(DbiPipelineTest, DoesNotMixToolsFromDifferentRoots)
{
    const boost::filesystem::path root = boost::filesystem::temp_directory_path() / "dbi_toolchain_mixed_test";
    boost::filesystem::remove_all(root);
    const auto first = root / "first/tools/bisheng_compiler/bin";
    const auto second = root / "second";
    boost::filesystem::create_directories(first);
    boost::filesystem::create_directories(second);
    for (const char* name : {"bisheng", "bisheng-tune"}) {
        std::ofstream((first / name).string()).put('\n');
        ASSERT_EQ(chmod((first / name).c_str(), 0755), 0);
    }
    for (const char* name : {"ld.lld", "llvm-objdump"}) {
        std::ofstream((second / name).string()).put('\n');
        ASSERT_EQ(chmod((second / name).c_str(), 0755), 0);
    }

    const auto toolchain = ResolveToolchain((root / "first").string());
    EXPECT_FALSE(toolchain.Complete());
    boost::filesystem::remove_all(root);
}

TEST(DbiPipelineTest, RejectsWorldWritableToolchainExecutable)
{
    const boost::filesystem::path root = boost::filesystem::temp_directory_path() / "dbi_toolchain_permissions_test";
    boost::filesystem::remove_all(root);
    const auto bin = root / "tools/bisheng_compiler/bin";
    boost::filesystem::create_directories(bin);
    for (const char* name : {"bisheng", "bisheng-tune", "ld.lld", "llvm-objdump"}) {
        std::ofstream((bin / name).string()).put('\n');
        ASSERT_EQ(chmod((bin / name).c_str(), 0755), 0);
    }
    ASSERT_EQ(chmod((bin / "bisheng").c_str(), 0777), 0);

    EXPECT_FALSE(ResolveToolchain(root.string()).Complete());
    boost::filesystem::remove_all(root);
}

TEST(DbiPipelineTest, ResolvesCannRootFromLoadedRuntimeLibrary)
{
    const auto root = boost::filesystem::temp_directory_path() / "dbi-runtime-root-test";
    boost::filesystem::remove_all(root);
    const auto tools = root / "tools/bisheng_compiler/bin";
    const auto runtime = root / "x86_64-linux/lib64/libacl_rt.so";
    boost::filesystem::create_directories(tools);
    boost::filesystem::create_directories(runtime.parent_path());
    std::ofstream(runtime.string()).put('\n');
    for (const char* name : {"bisheng", "bisheng-tune", "ld.lld", "llvm-objdump"}) {
        std::ofstream((tools / name).string()).put('\n');
    }
    EXPECT_EQ(CannRootFromRuntimeLibrary(runtime.string()), root.string());
    EXPECT_TRUE(CannRootFromRuntimeLibrary("/usr/lib/libacl_rt.so").empty());
    boost::filesystem::remove_all(root);
}

TEST(DbiPipelineTest, CacheKeyChangesWithProbeSetAndObjectIdentity)
{
    const auto first = MakeCacheKey("dav-3510", {ProbeGroup::Mte2}, "objects-a");
    const auto second = MakeCacheKey("dav-3510", {ProbeGroup::Mte3}, "objects-a");
    const auto third = MakeCacheKey("dav-3510", {ProbeGroup::Mte2}, "objects-b");
    const auto aic = MakeCacheKey("dav-3510", {ProbeGroup::Mte2}, "objects-a", ProbeCoreType::Aic);
    const auto aiv = MakeCacheKey("dav-3510", {ProbeGroup::Mte2}, "objects-a", ProbeCoreType::Aiv);
    EXPECT_NE(first, second);
    EXPECT_NE(first, third);
    EXPECT_NE(aic, aiv);
}

TEST(DbiPipelineTest, DetectsProbeCoreTypeFromSelectedKernelAndPipeSymbols)
{
    EXPECT_EQ(DetectProbeCoreType("g_cubeTPipePtr\n", "Dn2nzCustom_0"), ProbeCoreType::Aic);
    EXPECT_EQ(DetectProbeCoreType("g_vecTPipePtr\n", "VectorCustom_0"), ProbeCoreType::Aiv);
    EXPECT_EQ(DetectProbeCoreType("g_cubeTPipePtr\ng_vecTPipePtr\n", "MixCustom_3_mix_aic"), ProbeCoreType::Mix);
    EXPECT_EQ(DetectProbeCoreType("", "Standalone_aic"), ProbeCoreType::Aic);
    EXPECT_EQ(DetectProbeCoreType("", "Standalone_aiv"), ProbeCoreType::Aiv);
    EXPECT_EQ(DetectProbeCoreType("", "UnknownCustom_0"), ProbeCoreType::Mix);
}

TEST(DbiPipelineTest, CompleteProbeSetCoversAicAndMixKernels)
{
    const std::vector<ProbeGroup> requested{ProbeGroup::Mte2};
    auto cubeGroups = AllProbeGroups();
    cubeGroups.erase(std::remove_if(cubeGroups.begin(), cubeGroups.end(), IsSimtProbeGroup), cubeGroups.end());
    EXPECT_EQ(ResolveProbeGroups(requested, ProbeCoreType::Aic, true), cubeGroups);
    EXPECT_EQ(ResolveProbeGroups(requested, ProbeCoreType::Mix, true), cubeGroups);
    auto memoryGroups = cubeGroups;
    memoryGroups.push_back(ProbeGroup::SimtMemory);
    EXPECT_EQ(ResolveProbeGroups({ProbeGroup::SimtMemory}, ProbeCoreType::Mix, true), memoryGroups);
    auto syncGroups = cubeGroups;
    syncGroups.push_back(ProbeGroup::SimtSync);
    EXPECT_EQ(ResolveProbeGroups({ProbeGroup::SimtSync}, ProbeCoreType::Mix, true), syncGroups);
    EXPECT_EQ(
        ResolveProbeGroups(
            {ProbeGroup::SimtMemory, ProbeGroup::SimtUbAtomicReduce, ProbeGroup::SimtContext, ProbeGroup::SimtSync},
            ProbeCoreType::Mix, true),
        AllProbeGroups());
    EXPECT_EQ(
        ResolveProbeGroups(requested, ProbeCoreType::Aiv, true),
        (std::vector<ProbeGroup>{ProbeGroup::Mte2, ProbeGroup::Scalar}));
    EXPECT_EQ(
        ResolveProbeGroups(requested, ProbeCoreType::Aic, false),
        (std::vector<ProbeGroup>{ProbeGroup::Mte2, ProbeGroup::Scalar}));
}

std::string ReadGeneratedFile(const boost::filesystem::path& path)
{
    std::ifstream input(path.string(), std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void ReadCtrlbinOperandMasks(const std::string& data, std::map<uint16_t, std::vector<uint16_t>>& masks)
{
    // ctrl.bin starts with a 12-byte CtrlInfo header; splitOffset1 is at byte 6.
    constexpr std::size_t kHeaderBytes = 12;
    constexpr std::size_t kSplitOffsetPosition = 6;
    constexpr std::size_t kBindingHeaderBytes = 3 * sizeof(uint16_t);
    ASSERT_GE(data.size(), kHeaderBytes);
    std::istringstream input(data, std::ios::in | std::ios::binary);
    const auto readWord = [&input]() {
        uint16_t value = 0;
        input.read(reinterpret_cast<char*>(&value), sizeof(value));
        EXPECT_TRUE(input.good()) << "truncated ctrl.bin";
        return value;
    };
    input.seekg(kSplitOffsetPosition);
    const std::size_t bindingBytes = readWord();
    ASSERT_LE(bindingBytes, data.size() - kHeaderBytes);
    input.seekg(kHeaderBytes);
    for (std::size_t offset = 0; offset < bindingBytes;) {
        ASSERT_GE(bindingBytes - offset, kBindingHeaderBytes);
        const uint16_t instruction = readWord();
        readWord(); // The injected symbol index does not affect operand positions.
        const uint16_t count = readWord();
        offset += kBindingHeaderBytes;
        ASSERT_LE(count, (bindingBytes - offset) / sizeof(uint16_t));
        std::vector<uint16_t> operands;
        for (uint16_t index = 0; index < count; ++index) {
            operands.push_back(readWord());
        }
        ASSERT_TRUE(masks.emplace(instruction, std::move(operands)).second) << instruction;
        offset += count * sizeof(uint16_t);
    }
}

TEST(CtrlbinGeneratorTest, SyncInstructionBindingsPreserveOperandPositions)
{
    const auto path =
        boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("sync-operands-%%%%-%%%%.ctrl.bin");
    std::string diagnostic;
    ASSERT_TRUE(GenerateCtrlBin(path.string(), {ProbeGroup::Sync}, diagnostic)) << diagnostic;
    const auto data = ReadGeneratedFile(path);
    boost::filesystem::remove(path);
    std::map<uint16_t, std::vector<uint16_t>> actual;
    ASSERT_NO_FATAL_FAILURE(ReadCtrlbinOperandMasks(data, actual));
    // Ordinary forms have explicit pipe/flag operands; V forms take only flag/config.
    const std::map<uint16_t, std::vector<uint16_t>> expected{
        {445, {0, 1}}, {446, {0, 1}}, {447, {0, 1}}, {452, {0, 1}}, {453, {0, 1}}, {454, {0, 1}}, {455, {0, 1}},
        {464, {0}},    {465, {0}},    {466, {0}},    {467, {0}},    {468, {0}},    {469, {0}},    {470, {0}},
    };
    for (const auto& [instruction, operands] : expected) {
        SCOPED_TRACE(instruction);
        const auto found = actual.find(instruction);
        ASSERT_NE(found, actual.end());
        EXPECT_EQ(found->second, operands);
    }
}

TEST(DbiPipelineTest, ScalarRegisterLoadsCapturePostIndexOperand)
{
    const auto path = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("ld-reg-%%%%-%%%%.bin");
    std::string diagnostic;
    ASSERT_TRUE(GenerateCtrlBin(path.string(), {ProbeGroup::Scalar}, diagnostic)) << diagnostic;
    const std::string bytes = ReadGeneratedFile(path);
    boost::filesystem::remove(path);
    ASSERT_GE(bytes.size(), 12U);
    const auto word = [&bytes](size_t offset) {
        return static_cast<uint16_t>(
            static_cast<uint8_t>(bytes.at(offset)) |
            (static_cast<uint16_t>(static_cast<uint8_t>(bytes.at(offset + 1))) << 8));
    };
    const size_t end = 12U + word(6);
    ASSERT_LE(end, bytes.size());
    size_t loads = 0;
    for (size_t offset = 12; offset < end;) {
        ASSERT_LE(offset + 6, end);
        const auto id = word(offset);
        const auto count = word(offset + 4);
        ASSERT_LE(offset + 6 + 2U * count, end);
        // ctrlbin LD_B64/B32/B16/B8_REG are IDs 48..51.
        if (id >= 48 && id <= 51) {
            ASSERT_EQ(count, 3U);
            EXPECT_EQ(word(offset + 6), 1U);
            EXPECT_EQ(word(offset + 8), 2U);
            EXPECT_EQ(word(offset + 10), 3U) << "LD_REG instruction " << id;
            ++loads;
        }
        offset += 6 + 2U * count;
    }
    EXPECT_EQ(loads, 4U);
}

TEST(CtrlbinGeneratorTest, RejectsEmbeddedNullAndSymbolicLinkOutputPaths)
{
    const auto root = boost::filesystem::temp_directory_path() / "ctrlbin-invalid-path-test";
    boost::filesystem::remove_all(root);
    boost::filesystem::create_directories(root);
    const auto target = root / "target.bin";
    {
        std::ofstream output(target.string());
        output << "original";
    }
    boost::filesystem::create_symlink(target, root / "link.bin");
    std::string diagnostic;
    EXPECT_FALSE(GenerateCtrlBin(target.string() + std::string("\0suffix", 7), {ProbeGroup::Mte2}, diagnostic));
    EXPECT_EQ(ReadGeneratedFile(target), "original");
    EXPECT_FALSE(GenerateCtrlBin((root / "link.bin").string(), {ProbeGroup::Mte2}, diagnostic));
    EXPECT_EQ(ReadGeneratedFile(target), "original");
    boost::filesystem::remove_all(root);
}

TEST(CtrlbinGeneratorTest, FiltersBindingsToSelectedProbeGroups)
{
    const auto symbols = BindingSymbols({ProbeGroup::Mte2});
    ASSERT_FALSE(symbols.empty());
    for (const auto& symbol : symbols) {
        EXPECT_EQ(symbol.rfind("__npu_check_probe_", 0), 0U);
    }

    const auto path = boost::filesystem::temp_directory_path() / "mte2-only.ctrl.bin";
    boost::filesystem::remove(path);
    std::string diagnostic;
    EXPECT_TRUE(GenerateCtrlBin(path.string(), {ProbeGroup::Mte2}, diagnostic)) << diagnostic;
    EXPECT_GT(boost::filesystem::file_size(path), 0U);
    boost::filesystem::remove(path);

    const auto mte1Symbols = BindingSymbols({ProbeGroup::Mte1});
    EXPECT_EQ(std::find(mte1Symbols.begin(), mte1Symbols.end(), "__npu_check_probe_set_padding"), mte1Symbols.end());

    const auto scalarSymbols = BindingSymbols({ProbeGroup::Scalar});
    ASSERT_FALSE(scalarSymbols.empty());
    EXPECT_NE(
        std::find(scalarSymbols.begin(), scalarSymbols.end(), "__npu_check_probe_set_padding"), scalarSymbols.end());
    EXPECT_NE(
        std::find(scalarSymbols.begin(), scalarSymbols.end(), "__npu_check_probe_set_pad_cnt_nddma"),
        scalarSymbols.end());
    EXPECT_EQ(
        std::find(scalarSymbols.begin(), scalarSymbols.end(), "__npu_check_probe_set_l1_2d_b16"), scalarSymbols.end());
    EXPECT_NE(std::find(symbols.begin(), symbols.end(), "__npu_check_probe_set_l1_2d_b16"), symbols.end());

    EXPECT_EQ(BindingSymbols({ProbeGroup::Matrix}).size(), 16U);
    const auto vectorSymbols = BindingSymbols({ProbeGroup::Vector});
    EXPECT_EQ(vectorSymbols.size(), 15U);
    EXPECT_NE(
        std::find(vectorSymbols.begin(), vectorSymbols.end(), "__npu_check_probe_simt_call"), vectorSymbols.end());
    EXPECT_NE(
        std::find(vectorSymbols.begin(), vectorSymbols.end(), "__npu_check_probe_copy_ubuf_to_ubuf"),
        vectorSymbols.end());
    EXPECT_NE(std::find(vectorSymbols.begin(), vectorSymbols.end(), "__npu_check_probe_ldva"), vectorSymbols.end());
    EXPECT_NE(std::find(vectorSymbols.begin(), vectorSymbols.end(), "__npu_check_probe_moveva"), vectorSymbols.end());
}

TEST(CtrlbinGeneratorTest, IncludesScalarStateBindingsForMte3AndFixpipeConsumers)
{
    const auto mte3Symbols = BindingSymbols({ProbeGroup::Mte3});
    EXPECT_NE(
        std::find(mte3Symbols.begin(), mte3Symbols.end(), "__npu_check_probe_set_loop_size_ubtoout"),
        mte3Symbols.end());

    const auto fixpipeSymbols = BindingSymbols({ProbeGroup::Fixpipe});
    EXPECT_NE(
        std::find(fixpipeSymbols.begin(), fixpipeSymbols.end(), "__npu_check_probe_set_loop3_para"),
        fixpipeSymbols.end());
}

TEST(CtrlbinGeneratorTest, ExposesStableBindingIdentity) { EXPECT_EQ(CtrlBinGeneratorIdentity().size(), 16U); }

TEST(CtrlbinGeneratorTest, GeneratedCatalogMatchesEveryBindingSymbol)
{
    std::vector<std::string> generatedSymbols;
    for (const ProbeGroup group : AllProbeGroups()) {
        const GeneratedProbeSource generated = GenerateProbeSource("dav-3510", group);
        ASSERT_TRUE(generated.success) << generated.diagnostic;
        for (const auto& symbol : generated.symbols) {
            // Count shared weak definitions once under their canonical SIMT group.
            if (symbol != "__npu_check_probe_simt_call" || group == ProbeGroup::SimtContext) {
                generatedSymbols.push_back(symbol);
            }
        }
    }
    auto bindingSymbols = BindingSymbols(AllProbeGroups());
    std::sort(generatedSymbols.begin(), generatedSymbols.end());
    std::sort(bindingSymbols.begin(), bindingSymbols.end());
    ASSERT_FALSE(bindingSymbols.empty());
    EXPECT_EQ(std::adjacent_find(generatedSymbols.begin(), generatedSymbols.end()), generatedSymbols.end())
        << "duplicate generated probe symbol";
    std::vector<std::string> missing, extra;
    std::set_difference(
        bindingSymbols.begin(), bindingSymbols.end(), generatedSymbols.begin(), generatedSymbols.end(),
        std::back_inserter(missing));
    std::set_difference(
        generatedSymbols.begin(), generatedSymbols.end(), bindingSymbols.begin(), bindingSymbols.end(),
        std::back_inserter(extra));
    EXPECT_TRUE(missing.empty()) << "Missing probe definitions: " << ::testing::PrintToString(missing);
    EXPECT_TRUE(extra.empty()) << "Probe definitions without bindings: " << ::testing::PrintToString(extra);
}

TEST(CtrlbinGeneratorTest, ConcurrentRequestsRemainIsolated)
{
    const auto root = boost::filesystem::temp_directory_path() / "ctrlbin_generator_concurrency";
    boost::filesystem::remove_all(root);
    boost::filesystem::create_directories(root);
    std::string diagnostic;
    ASSERT_TRUE(GenerateCtrlBin((root / "mte2-reference.bin").string(), {ProbeGroup::Mte2}, diagnostic));
    ASSERT_TRUE(GenerateCtrlBin((root / "sync-reference.bin").string(), {ProbeGroup::Sync}, diagnostic));
    const std::string expectedMte2 = ReadGeneratedFile(root / "mte2-reference.bin");
    const std::string expectedSync = ReadGeneratedFile(root / "sync-reference.bin");

    constexpr std::size_t kThreadCount = 24;
    std::atomic<std::size_t> ready{0};
    std::atomic<bool> start{false};
    std::vector<uint8_t> generated(kThreadCount, 0);
    std::vector<std::thread> workers;
    for (std::size_t index = 0; index < kThreadCount; ++index) {
        workers.emplace_back([&, index] {
            ++ready;
            while (!start.load()) {
                std::this_thread::yield();
            }
            const bool mte2 = index % 2 == 0;
            std::string error;
            const auto path = root / ("result-" + std::to_string(index) + ".bin");
            if (GenerateCtrlBin(path.string(), {mte2 ? ProbeGroup::Mte2 : ProbeGroup::Sync}, error)) {
                generated[index] = ReadGeneratedFile(path) == (mte2 ? expectedMte2 : expectedSync) ? 1U : 0U;
            }
        });
    }
    while (ready.load() != kThreadCount) {
        std::this_thread::yield();
    }
    start = true;
    for (auto& worker : workers) {
        worker.join();
    }
    for (std::size_t index = 0; index < kThreadCount; ++index) {
        EXPECT_TRUE(generated[index]) << "thread " << index << " produced a mixed control file";
    }
    boost::filesystem::remove_all(root);
}

TEST(ToolRunnerTest, CapturesStdoutStderrAndExitStatus)
{
    const auto result = RunTool({"/bin/sh", "-c", "printf stdout; printf stderr >&2; exit 7"});
    EXPECT_EQ(result.exitCode, 7);
    EXPECT_EQ(result.standardOutput, "stdout");
    EXPECT_EQ(result.standardError, "stderr");
}

TEST(ToolRunnerTest, ReportsExecFailure)
{
    const auto result = RunTool({"/definitely/missing/dbi-tool"});
    EXPECT_NE(result.exitCode, 0);
    EXPECT_FALSE(result.standardError.empty());
}

TEST(ToolRunnerTest, RemovesInjectionEnvironmentFromChild)
{
    ASSERT_EQ(setenv("ACL_API_INJECTION", "/tmp/libnpu_check_processor.so", 1), 0);
    ASSERT_EQ(setenv("LD_PRELOAD", "/lib/x86_64-linux-gnu/libm.so.6", 1), 0);

    const auto result = RunTool({"/bin/sh", "-c", "test -z \"$ACL_API_INJECTION\" && test -z \"$LD_PRELOAD\""});

    EXPECT_EQ(unsetenv("ACL_API_INJECTION"), 0);
    EXPECT_EQ(unsetenv("LD_PRELOAD"), 0);
    EXPECT_EQ(result.exitCode, 0) << result.standardError;
}

} // namespace
} // namespace aclsan

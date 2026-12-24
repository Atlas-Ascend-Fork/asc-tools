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
#include "aclsan_boundary_stub.h"
#include "dbi/kernel_argument_elf_fixture.h"
#include "dbi/kernel_param_metadata.h"

#include <gtest/gtest.h>
#include <future>
#include <thread>
#include <vector>

namespace aclsan {

static std::string MakeMixElf(const std::vector<uint64_t>& callers = {}, const std::string& helper = {})
{
    auto image = test::MakeKernelArgumentSizeElf<12>(16);
    Elf64_Ehdr header{};
    std::memcpy(&header, image.data(), sizeof(header));
    std::vector<Elf64_Shdr> sections(header.e_shnum);
    std::memcpy(sections.data(), image.data() + header.e_shoff, sections.size() * sizeof(Elf64_Shdr));
    std::vector<std::string> functions{"op_mix_aic", "op_mix_aiv"};
    if (!helper.empty()) {
        functions.push_back(helper);
    }
    test::AddEntrySymbols(image, sections, 5, functions);
    if (!helper.empty()) {
        image[sections[5].sh_offset + 3 * sizeof(Elf64_Sym) + offsetof(Elf64_Sym, st_info)] =
            ELF64_ST_INFO(STB_LOCAL, STT_FUNC);
    }
    constexpr char sectionNames[] = "\0.ascend.meta.op_mix_aic\0.ascend.meta.op_mix_aiv";
    const std::string names(sectionNames, sizeof(sectionNames));
    sections[1].sh_offset = image.size();
    sections[1].sh_size = names.size();
    image.insert(image.end(), names.begin(), names.end());
    for (auto& section : sections) {
        section.sh_name = 0;
    }
    sections[3].sh_name = 1;
    const uint32_t metadata[]{1U | (4U << 16), 4, 12U | (4U << 16), 1};
    std::memcpy(image.data() + sections[3].sh_offset, metadata, sizeof(metadata));
    sections.push_back(sections[3]);
    sections.back().sh_name = names.rfind(".ascend.meta.");
    if (!callers.empty()) {
        Elf64_Shdr relocations{};
        relocations.sh_type = SHT_RELA;
        relocations.sh_info = 6;
        relocations.sh_link = 5;
        relocations.sh_offset = image.size();
        relocations.sh_entsize = sizeof(Elf64_Rela);
        for (auto offset : callers) {
            for (uint32_t part = 0; part < 3; ++part) {
                const Elf64_Rela reference{offset + 4 * part, ELF64_R_INFO(3, 0x128 + part), 0};
                const auto* data = reinterpret_cast<const uint8_t*>(&reference);
                image.insert(image.end(), data, data + sizeof(reference));
            }
        }
        relocations.sh_size = image.size() - relocations.sh_offset;
        sections.push_back(relocations);
    }
    header.e_shoff = image.size();
    header.e_shnum = sections.size();
    const auto* bytes = reinterpret_cast<const uint8_t*>(sections.data());
    image.insert(image.end(), bytes, bytes + sections.size() * sizeof(Elf64_Shdr));
    std::memcpy(image.data(), &header, sizeof(header));
    return {image.begin(), image.end()};
}

TEST(LaunchFilterTest, OnlyUniquelyOwnedVectorFunctionsAllowIsolation)
{
    KernelEntries entries;
    std::string diagnostic;
    bool unsafe = false;
    ASSERT_TRUE(ReadKernelEntries(MakeMixElf({12}, "relu.vector.thread"), entries, diagnostic, &unsafe));
    EXPECT_FALSE(unsafe);
    EXPECT_EQ(entries.size(), 2U);
    for (const auto& image :
         {MakeMixElf({0, 12}, "shared.vector.thread"), MakeMixElf({}, "missing.vector.thread"),
          MakeMixElf({24}, "recursive.vector.thread"), MakeMixElf({12}, "unknown"),
          MakeMixElf({16}, "cross_boundary.vector.thread")}) {
        ASSERT_TRUE(ReadKernelEntries(image, entries, diagnostic, &unsafe));
        EXPECT_TRUE(unsafe);
    }
}

TEST(LaunchFilterTest, IsolationChecksBothEntryBodiesAfterRelocation)
{
    const auto original = MakeMixElf({12}, "relu.vector.thread");
    Elf64_Ehdr header{};
    std::memcpy(&header, original.data(), sizeof(header));
    std::vector<Elf64_Shdr> sections(header.e_shnum);
    std::memcpy(sections.data(), original.data() + header.e_shoff, sections.size() * sizeof(Elf64_Shdr));
    std::string tuned = original;
    const auto offset = sections[5].sh_offset + sizeof(Elf64_Sym);
    Elf64_Sym symbol{};
    std::memcpy(&symbol, tuned.data() + offset, sizeof(symbol));
    symbol.st_value = sections[6].sh_size;
    symbol.st_size = 16;
    std::memcpy(tuned.data() + offset, &symbol, sizeof(symbol));
    auto code = sections[6];
    code.sh_offset = tuned.size();
    code.sh_size += symbol.st_size;
    tuned.append(original, sections[6].sh_offset, sections[6].sh_size);
    tuned.append(symbol.st_size, 'X');
    std::memcpy(tuned.data() + header.e_shoff + 6 * sizeof(code), &code, sizeof(code));
    std::string diagnostic;
    EXPECT_TRUE(VerifyKernelIsolation(original, tuned, "op_mix_aic", diagnostic)) << diagnostic;
    EXPECT_FALSE(VerifyKernelIsolation(original, tuned, "op_mix_aiv", diagnostic));
    tuned[code.sh_offset + 24] ^= 1;
    EXPECT_FALSE(VerifyKernelIsolation(original, tuned, "op_mix_aic", diagnostic));
    tuned[code.sh_offset + 24] ^= 1;
    tuned[code.sh_offset + 12] ^= 1;
    EXPECT_FALSE(VerifyKernelIsolation(original, tuned, "op_mix_aic", diagnostic));
}

static EntryMatch MatchOne(
    const KernelEntries& entries, std::optional<uint64_t> entry, const std::string& registered,
    const std::string& target)
{
    MatchedEntries matched;
    return MatchKernelEntry(entries, entry, registered, {{target, 0}}, matched);
}

TEST(LaunchFilterTest, MixedMembersShareOneLookupButNotAnExactName)
{
    KernelEntries entries;
    entries["op_7_mix_aic"] = {1, 0, 16, 42, 4};
    entries["op_7_mix_aiv"] = {2, 0, 16, 42, 4};
    entries["op_42"] = {3, 0, 16, 7, 2};
    EXPECT_EQ(MatchOne(entries, 42, "", "op_7_mix_aic"), EntryMatch::Selected);
    EXPECT_EQ(MatchOne(entries, 42, "", "op_42"), EntryMatch::Miss);
    EXPECT_EQ(MatchOne(entries, 3, "op_42", "op_42"), EntryMatch::Unresolved);
    EXPECT_EQ(MatchOne(entries, {}, "op_7", "op_7_mix_aiv"), EntryMatch::Selected);
    EXPECT_EQ(MatchOne(entries, {}, "op_7", "op_7"), EntryMatch::Miss);
    const KernelTargets targets{{"op_7_mix_aic", 0}, {"op_7_mix_aiv", 1}, {"op_42", 2}};
    MatchedEntries matched;
    ASSERT_EQ(MatchKernelEntry(entries, 42, "", targets, matched), EntryMatch::Selected);
    ASSERT_NE(matched.first, nullptr);
    ASSERT_NE(matched.second, nullptr);
    EXPECT_EQ(matched.first->second, 0U);
    EXPECT_EQ(matched.second->second, 1U);
    entries.erase("op_7_mix_aiv");
    EXPECT_EQ(MatchOne(entries, {}, "op_7", "op_7_mix_aiv"), EntryMatch::Miss);
    entries["op_42"].entry = 42;
    EXPECT_EQ(MatchOne(entries, 42, "", "op_42"), EntryMatch::Unresolved);
}

TEST(LaunchFilterTest, ExactEntriesRequireDefinedSymbolsAndExplicitEntryMetadata)
{
    auto image = test::MakeKernelArgumentSizeElf(16);
    KernelEntries entries;
    std::string diagnostic;
    EXPECT_FALSE(ReadKernelEntries(std::string(image.begin(), image.end()), entries, diagnostic));
    Elf64_Ehdr header{};
    std::memcpy(&header, image.data(), sizeof(header));
    std::vector<Elf64_Shdr> sections(header.e_shnum);
    std::memcpy(sections.data(), image.data() + header.e_shoff, sections.size() * sizeof(Elf64_Shdr));
    test::AddEntrySymbols(image, sections, 5, {"helper", "FullFlowKernel"});
    std::memcpy(image.data() + header.e_shoff, sections.data(), sections.size() * sizeof(Elf64_Shdr));
    ASSERT_TRUE(ReadKernelEntries(std::string(image.begin(), image.end()), entries, diagnostic)) << diagnostic;
    ASSERT_EQ(entries.size(), 1U);
    EXPECT_FALSE(entries.at("FullFlowKernel").entry);
    EXPECT_EQ(entries.at("FullFlowKernel").offset, 4U);
    const uint32_t metadata[]{14U | (12U << 16), 0, 42, 0};
    std::memcpy(image.data() + sections[3].sh_offset, metadata, sizeof(metadata));
    ASSERT_TRUE(ReadKernelEntries(std::string(image.begin(), image.end()), entries, diagnostic)) << diagnostic;
    EXPECT_EQ(entries.at("FullFlowKernel").entry, 42U);
    image[sections[5].sh_offset + 2 * sizeof(Elf64_Sym) + offsetof(Elf64_Sym, st_shndx)] = SHN_UNDEF;
    EXPECT_FALSE(ReadKernelEntries(std::string(image.begin(), image.end()), entries, diagnostic));
}

static void FilterCallback(void*, AclsanCallbackDomain, AclsanCallbackId, const void*) {}

TEST(LaunchFilterTest, InvalidConfigurationAndStatsAllowRetry)
{
    AclsanSubscriberHandle subscriber{};
    const char* names[]{"(", "second"};
    AclsanLaunchFilterConfig config{
        ACLSAN_API_VERSION, sizeof(config), ACLSAN_LAUNCH_MATCH_REGEX, 0, names, 1, 0, 0, 0};
    EXPECT_EQ(aclsanSetLaunchFilter(nullptr, &config), ACLSAN_STATUS_ERROR_INVALID_PARAMETER);
    ASSERT_EQ(aclsanSubscribe(&subscriber, FilterCallback, nullptr), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, nullptr), ACLSAN_STATUS_ERROR_INVALID_PARAMETER);
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_ERROR_INVALID_PARAMETER);
    EXPECT_FALSE(LaunchFilterEnabled());
    config.matchMode = ACLSAN_LAUNCH_MATCH_EXACT_LIST;
    config.nameCount = 2;
    config.size--;
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_ERROR_INVALID_PARAMETER);
    config.size++;
    config.version++;
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_ERROR_VERSION_MISMATCH);
    config.version--;
    config.flags = UINT32_MAX;
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_ERROR_INVALID_PARAMETER);
    config.flags = 0;
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_ERROR_INVALID_STATE);
    uint8_t matches[]{9, 9};
    AclsanLaunchFilterStats stats{ACLSAN_API_VERSION, sizeof(stats), 0, matches, 1, 0};
    EXPECT_EQ(aclsanUnsubscribeWithLaunchFilterStats(subscriber, &stats), ACLSAN_STATUS_ERROR_INVALID_PARAMETER);
    EXPECT_TRUE(LaunchFilterEnabled());
    EXPECT_EQ(matches[0], 9);
    stats.version++;
    EXPECT_EQ(aclsanUnsubscribeWithLaunchFilterStats(subscriber, &stats), ACLSAN_STATUS_ERROR_VERSION_MISMATCH);
    stats.version--;
    stats.matchedFlagsCapacity = 2;
    EXPECT_EQ(aclsanUnsubscribeWithLaunchFilterStats(subscriber, &stats), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(matches[0], 0);
    EXPECT_EQ(matches[1], 0);
    EXPECT_FALSE(LaunchFilterEnabled());
}

TEST(LaunchFilterTest, ConfigurationFreezesUntilNextSubscription)
{
    AclsanSubscriberHandle subscriber{};
    AclsanLaunchFilterConfig config{
        ACLSAN_API_VERSION, sizeof(config), ACLSAN_LAUNCH_MATCH_ANY, 0, nullptr, 0, 0, 1, 2};
    ASSERT_EQ(aclsanSubscribe(&subscriber, FilterCallback, nullptr), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(aclsanEnableDomain(subscriber, ACLSAN_CB_DOMAIN_LAUNCH, 1), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(aclsanEnableDomain(subscriber, ACLSAN_CB_DOMAIN_LAUNCH, 0), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_ERROR_INVALID_STATE);
    EXPECT_EQ(aclsanUnsubscribe(subscriber), ACLSAN_STATUS_SUCCESS);
    for (bool collect : {false, true}) {
        ASSERT_EQ(aclsanSubscribe(&subscriber, FilterCallback, nullptr), ACLSAN_STATUS_SUCCESS);
        EXPECT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_SUCCESS);
        LaunchSelection selection;
        EXPECT_FALSE(ShouldCheckLaunch(nullptr, selection));
        EXPECT_TRUE(ShouldCheckLaunch(nullptr, selection));
        if (collect) {
            AclsanLaunchFilterStats stats{ACLSAN_API_VERSION, sizeof(stats), 0, nullptr, 0, 0};
            EXPECT_EQ(aclsanUnsubscribeWithLaunchFilterStats(subscriber, &stats), ACLSAN_STATUS_SUCCESS);
            EXPECT_EQ(stats.selectedLaunches, 1U);
        } else {
            EXPECT_EQ(aclsanUnsubscribe(subscriber), ACLSAN_STATUS_SUCCESS);
        }
        EXPECT_FALSE(LaunchFilterEnabled());
    }
}

TEST(LaunchFilterTest, UnsubscribeWaitsForPendingEntryResolution)
{
    using namespace std::chrono_literals;
    static std::promise<void> entered;
    static std::promise<void> release;
    static std::promise<void> hooksRemoved;
    entered = {};
    release = {};
    hooksRemoved = {};
    aclsan_test::Boundary boundary;
    boundary.getOriginalRuntimeApi = [](aclrtApiId id) -> void* {
        if (id == ACL_RT_API_aclrtGetDevice) {
            entered.set_value();
            release.get_future().wait();
        }
        return nullptr;
    };
    boundary.applyRuntimeHooks = [](const std::set<aclrtApiId>&) { hooksRemoved.set_value(); };
    const aclsan_test::BoundaryGuard guard{boundary};
    AclsanSubscriberHandle subscriber{};
    ASSERT_EQ(aclsanSubscribe(&subscriber, FilterCallback, nullptr), ACLSAN_STATUS_SUCCESS);
    const char* name = "missing";
    const AclsanLaunchFilterConfig config{
        ACLSAN_API_VERSION, sizeof(config), ACLSAN_LAUNCH_MATCH_EXACT_LIST, 0, &name, 1, 0, 0, 0};
    ASSERT_EQ(aclsanSetLaunchFilter(subscriber, &config), ACLSAN_STATUS_SUCCESS);
    auto decision = std::async(std::launch::async, [] {
        LaunchSelection selection;
        return ShouldCheckLaunch(nullptr, selection);
    });
    EXPECT_EQ(entered.get_future().wait_for(5s), std::future_status::ready);
    AclsanLaunchFilterStats stats{ACLSAN_API_VERSION, sizeof(stats), 0, nullptr, 0, 0};
    auto closing =
        std::async(std::launch::async, [&] { return aclsanUnsubscribeWithLaunchFilterStats(subscriber, &stats); });
    EXPECT_EQ(hooksRemoved.get_future().wait_for(5s), std::future_status::ready);
    EXPECT_EQ(closing.wait_for(20ms), std::future_status::timeout);
    release.set_value();
    EXPECT_FALSE(decision.get());
    EXPECT_EQ(closing.get(), ACLSAN_STATUS_SUCCESS);
    EXPECT_EQ(stats.incomplete, 1U);
}

TEST(LaunchFilterTest, LiteralMatchesOnlyFullDeviceSymbol)
{
    KernelEntries entries;
    const std::string target = "vectorAdd_10001";
    entries[target] = {1, 0, 16, 1, 2};
    EXPECT_EQ(MatchOne(entries, {}, target, target), EntryMatch::Selected);
    for (const auto* name :
         {"vectorAdd", "vectoradd_10001", "vectorAdd_10002", "vectorAdd_100010", "vectorAdd_10001_2"}) {
        entries[name] = {2, 0, 16, 2, 2};
        EXPECT_EQ(MatchOne(entries, {}, name, target), EntryMatch::Miss) << name;
    }
}

TEST(LaunchFilterTest, RegexSearchesOnlyFullRegisteredName)
{
    const auto makeRegex = [](const char* pattern) {
        return LaunchFilter(
            {ACLSAN_API_VERSION, sizeof(AclsanLaunchFilterConfig), ACLSAN_LAUNCH_MATCH_REGEX, 0, &pattern, 1, 0, 0, 0});
    };
    auto regex = makeRegex("^vectorAdd");
    EXPECT_TRUE(regex.MatchesRegex("vectorAdd_10001"));
    EXPECT_TRUE(regex.MatchesRegex("vectorAddV2"));
    EXPECT_FALSE(regex.MatchesRegex("myvectorAdd"));
    EXPECT_FALSE(makeRegex(".*").MatchesRegex(""));

    auto anchored = makeRegex("^vectorAdd$");
    EXPECT_TRUE(anchored.MatchesRegex("vectorAdd"));
    EXPECT_FALSE(anchored.MatchesRegex("vectorAdd_mix_aic"));
    EXPECT_FALSE(anchored.MatchesRegex("vectorAdd_10001"));

    auto tilingKey = makeRegex("^vectorAdd_10001$");
    EXPECT_TRUE(tilingKey.MatchesRegex("vectorAdd_10001"));
    EXPECT_FALSE(tilingKey.MatchesRegex("vectorAdd_10001_mix_aiv"));
    EXPECT_FALSE(tilingKey.MatchesRegex("vectorAdd_10002"));
}

TEST(LaunchFilterTest, ConcurrentNumberingAndLargeLimits)
{
    LaunchFilter filter(
        {ACLSAN_API_VERSION, sizeof(AclsanLaunchFilterConfig), ACLSAN_LAUNCH_MATCH_ANY, 0, nullptr, 0, 0, 1,
         UINT64_MAX});
    EXPECT_FALSE(filter.InRange(1));
    EXPECT_TRUE(filter.InRange(UINT64_MAX));
    std::vector<std::thread> workers;
    for (int index = 0; index < 4; ++index) {
        workers.emplace_back([&filter] {
            for (int launch = 0; launch < 100; ++launch) {
                filter.Next();
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    EXPECT_EQ(filter.Next(), 401U);
}

} // namespace aclsan

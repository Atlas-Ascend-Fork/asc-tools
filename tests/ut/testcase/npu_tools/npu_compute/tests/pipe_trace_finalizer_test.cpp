/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include <gtest/gtest.h>

#include "report/pipe_trace_finalizer.h"

#include <boost/filesystem.hpp>
#include <boost/json.hpp>
#include <boost/system/error_code.hpp>

#include <cstdint>
#include <initializer_list>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define CHECK(condition)                                      \
    do {                                                      \
        if (!(condition)) {                                   \
            ADD_FAILURE_AT(__FILE__, __LINE__) << #condition; \
            return 1;                                         \
        }                                                     \
    } while (false)

namespace {

class TestDirectory {
public:
    TestDirectory()
        : path_(boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("pipe-final-%%%%-%%%%"))
    {
        boost::filesystem::create_directories(path_);
    }

    ~TestDirectory()
    {
        boost::system::error_code ignored;
        boost::filesystem::remove_all(path_, ignored);
    }

    const boost::filesystem::path& Path() const { return path_; }

private:
    boost::filesystem::path path_;
};

bool Write(const boost::filesystem::path& path, const std::string& content)
{
    std::ofstream output(path.string(), std::ios::binary | std::ios::trunc);
    output << content;
    return output.good();
}

std::string Fragment(
    const std::string& pid, const std::string& name, const std::string& timestamp, const std::string& extra = {})
{
    return "{\"displayTimeUnit\":\"ns\",\"profilingType\":\"op\",\"schemaVersion\":1,\"traceEvents\":["
           "{\"cname\":\"startup\",\"dur\":0.5,\"name\":\"" +
           name + "\",\"ph\":\"X\",\"pid\":\"" + pid + "\",\"tid\":\"" + name + "\",\"ts\":" + timestamp + extra +
           "}]}\n";
}

int TestMultipleFragments()
{
    TestDirectory directory;
    const auto staging = directory.Path() / ".biu-staging";
    const auto process0 = staging / "process-aaaa";
    const auto process1 = staging / "process-bbbb";
    CHECK(boost::filesystem::create_directories(process0));
    CHECK(boost::filesystem::create_directories(process1));
    CHECK(Write(process0 / "a.json", Fragment("group0.cubecore", "SCALAR", "1.0")));
    CHECK(Write(
        process1 / "b.json",
        Fragment(
            "group2.veccore1", "VECTOR", "0.11764705882352941", R"(,"args":{"trace_id":9,"pipe_type":"PIPE_V"})")));
    CHECK(Write(
        process0 / "manifest.json",
        "{\"version\":1,\"state\":\"complete\",\"status\":0,\"fragments\":[{\"resultSequence\":\"0\","
        "\"replayId\":\"7\",\"deviceId\":0,\"file\":\"a.json\",\"eventCount\":\"1\"}]}\n"));
    CHECK(Write(
        process1 / "manifest.json",
        "{\"version\":1,\"state\":\"complete\",\"status\":0,\"fragments\":[{\"resultSequence\":\"3\","
        "\"replayId\":\"9\",\"deviceId\":1,\"file\":\"b.json\",\"eventCount\":\"1\"}]}\n"));

    std::string error;
    const bool finalized = npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error);
    if (!finalized) {
        std::fprintf(stderr, "FinalizePipeTrace failed: %s\n", error.c_str());
    }
    CHECK(finalized);
    CHECK(error.empty());
    CHECK(!boost::filesystem::exists(staging));
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    CHECK(json.find("process0.result0.device0.replay7.group0.cubecore") != std::string::npos);
    CHECK(json.find("process1.result3.device1.replay9.group2.veccore1") != std::string::npos);
    CHECK(json.find(R"("ts":0.11764705882352941)") != std::string::npos);
    CHECK(json.find(R"("trace_id":9)") != std::string::npos);
    CHECK(json.find(R"("pipe_type":"PIPE_V")") != std::string::npos);
    return 0;
}

int TestRejectsUnexpectedStaging()
{
    TestDirectory directory;
    CHECK(boost::filesystem::create_directory(directory.Path() / ".biu-staging"));
    std::string error;
    CHECK(!npucompute::cli::FinalizePipeTrace(directory.Path(), false, &error));
    CHECK(error.find("disabled") != std::string::npos);
    return 0;
}

} // namespace

static int RunSuiteMain()
{
    if (const int result = TestMultipleFragments(); result != 0) {
        return result;
    }
    return TestRejectsUnexpectedStaging();
    return 0;
}

TEST(NpuComputePipeTraceFinalizer, Main)
{
    ASSERT_EQ(RunSuiteMain(), 0) << "NpuComputePipeTraceFinalizer reported failure";
}

TEST(NpuComputePipeTraceFinalizer, KeepsCompletedFragmentFromFailedCollection)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    ASSERT_TRUE(Write(process / "good.json", Fragment("cube", "SCALAR", "1.0")));
    ASSERT_TRUE(Write(process / "bad.json", "{broken"));
    ASSERT_TRUE(Write(
        process / "manifest.json",
        R"({"version":1,"state":"failed","status":1,"fragments":[{"resultSequence":"0","replayId":"0","deviceId":0,"file":"good.json","eventCount":"1"},{"resultSequence":"1","replayId":"0","deviceId":0,"file":"bad.json","eventCount":"1"}]})"));
    std::string error;
    ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error)) << error;
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_NE(json.find("SCALAR"), std::string::npos);
    EXPECT_EQ(json.find("broken"), std::string::npos);
}

TEST(NpuComputePipeTraceFinalizer, KeepsEventsWithLegacyOrMissingChromeColors)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-legacy";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    ASSERT_TRUE(Write(
        process / "colors.json",
        R"({"displayTimeUnit":"ns","profilingType":"op","schemaVersion":1,"traceEvents":[)"
        R"({"cname":"red","dur":1,"name":"Region8","ph":"X","pid":"core","tid":"VECTOR","ts":1},)"
        R"({"dur":1,"name":"MarkStamp865","ph":"X","pid":"core","tid":"VECTOR","ts":2}]})"));
    ASSERT_TRUE(Write(
        process / "manifest.json",
        R"({"version":1,"state":"complete","status":0,"fragments":[{"resultSequence":"0","replayId":"0",)"
        R"("deviceId":0,"file":"colors.json","eventCount":"2"}]})"));
    std::string error;
    ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error)) << error;
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_NE(json.find("\"name\":\"Region8\""), std::string::npos);
    EXPECT_NE(json.find("\"name\":\"MarkStamp865\""), std::string::npos);
    EXPECT_EQ(json.find("\"cname\""), std::string::npos);
}

namespace {
std::string WordBytes(std::initializer_list<uint32_t> words)
{
    std::string bytes;
    for (const uint32_t word : words) {
        for (unsigned int shift = 0; shift < 32U; shift += 8U) {
            bytes.push_back(static_cast<char>((word >> shift) & 0xffU));
        }
    }
    return bytes;
}

std::string RawTraceBytes()
{
    return WordBytes(
        {0xe00003e8U, 0xe0000000U, 0xe0000000U, 0xe0000000U, 0xf0000000U, 0xf001000aU, 0xf0000014U, 0xf0010004U});
}

std::string RawFragment(const std::string& bytes)
{
    std::string header;
    header.push_back(static_cast<char>(bytes.size() & 0xffU));
    header.push_back(static_cast<char>(bytes.size() >> 8U));
    return header + bytes;
}

std::string RawManifest(size_t aicBytes, size_t aivBytes, size_t aicFragments)
{
    return R"({"version":1,"state":"complete","status":0,"fragments":[{"resultSequence":"0",)"
           R"("replayId":"7","deviceId":0,"file":"result-0.bin","biuRaw":{"syscntFrequencyHz":50000000,)"
           R"("aicFrequencyHz":1000000000,"aivFrequencyHz":1000000000,"channels":[)"
           R"({"groupId":0,"coreKind":0,"bytes":")" +
           std::to_string(aicBytes) + R"(","fragmentCount":")" + std::to_string(aicFragments) +
           R"("},{"groupId":0,"coreKind":1,"bytes":")" + std::to_string(aivBytes) + R"(","fragmentCount":"1"}]}}]})";
}
} // namespace

TEST(NpuComputePipeTraceFinalizer, DecodesRawChannelsAndWarnsOnceForRemainingBytes)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    const auto bytes = RawTraceBytes();
    // The first word spans two fragments and the last fragment in the first stream ends with a 2-byte tail.
    ASSERT_TRUE(Write(
        process / "result-0.bin", RawFragment(bytes.substr(0, 1)) + RawFragment(bytes.substr(1, 3)) +
                                      RawFragment(bytes.substr(4) + "\x11\x22") + RawFragment(bytes)));
    ASSERT_TRUE(Write(process / "manifest.json", RawManifest(bytes.size() + 2U, bytes.size(), 3)));
    std::string error;
    std::vector<std::string> issues;
    testing::internal::CaptureStderr();
    const bool ok = npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues);
    const auto warnings = testing::internal::GetCapturedStderr();
    ASSERT_TRUE(ok) << error;
    EXPECT_TRUE(issues.empty());
    EXPECT_NE(warnings.find("discarding 2 trailing bytes"), std::string::npos);
    EXPECT_EQ(warnings.find("discarding 2 trailing bytes"), warnings.rfind("discarding 2 trailing bytes"));
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_NE(json.find("group0.cubecore"), std::string::npos);
    EXPECT_NE(json.find("group0.veccore0"), std::string::npos);
}

TEST(NpuComputePipeTraceFinalizer, RejectsTruncatedRawArtifact)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    const auto bytes = RawTraceBytes();
    ASSERT_TRUE(Write(process / "result-0.bin", RawFragment(bytes)));
    ASSERT_TRUE(Write(process / "manifest.json", RawManifest(bytes.size(), bytes.size(), 1)));
    std::string error;
    std::vector<std::string> issues;
    EXPECT_FALSE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues));
    ASSERT_EQ(issues.size(), 1U);
    EXPECT_NE(issues.front().find("raw BIU artifact length mismatch"), std::string::npos);
    EXPECT_FALSE(boost::filesystem::exists(directory.Path() / "PipeTrace.json"));
}

TEST(NpuComputePipeTraceFinalizer, TransportGapResynchronizesEveryBytePhaseAndClearsRegions)
{
    for (const size_t phase : {0U, 1U, 2U, 3U}) {
        TestDirectory directory;
        const auto process = directory.Path() / ".biu-staging/process-uds";
        ASSERT_TRUE(boost::filesystem::create_directories(process));
        // Region1 starts before the gap; its stop after the gap must not close it.
        const auto prefix = WordBytes({0xe0000064U, 0xe1000000U, 0xe2000000U, 0xe3000000U, 0x04010001U});
        const auto suffix =
            std::string(phase, '\x55') +
            WordBytes({0xe00000c8U, 0xe1000000U, 0xe2000000U, 0xe3000000U, 0x0c010001U, 0x04020001U, 0x0c020002U});
        const auto healthy = RawTraceBytes();
        ASSERT_TRUE(Write(
            process / "result-0.bin", RawFragment(prefix + "\x11\x22") + RawFragment(suffix.substr(0, phase + 7U)) +
                                          RawFragment(suffix.substr(phase + 7U)) + RawFragment(healthy)));
        auto manifest = RawManifest(prefix.size() + 2U + suffix.size(), healthy.size(), 3);
        manifest.replace(manifest.find("\"version\":1"), 11, "\"version\":2");
        const auto index = manifest.find("\"coreKind\":0");
        manifest.insert(index, "\"gapBeforeFragments\":[\"1\"],");
        ASSERT_TRUE(Write(process / "manifest.json", manifest));
        std::string error;
        std::vector<std::string> issues;
        ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues)) << phase << error;
        EXPECT_FALSE(issues.empty());
        std::ifstream input((directory.Path() / "PipeTrace.json").string());
        const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        EXPECT_EQ(json.find("\"Region1\""), std::string::npos);
        EXPECT_NE(json.find("\"Region2\""), std::string::npos) << phase;
        EXPECT_NE(json.find("\"id:1\""), std::string::npos);
        EXPECT_NE(json.find("group0.veccore0"), std::string::npos);
    }
}

TEST(NpuComputePipeTraceFinalizer, PublishesValidPrefixAndOtherChannelsAfterBiuDecodeError)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    const auto healthy = RawTraceBytes();
    const auto damaged = healthy + std::string("\0\0\0\x70", 4);
    ASSERT_TRUE(Write(process / "result-0.bin", RawFragment(damaged) + RawFragment(healthy)));
    ASSERT_TRUE(Write(process / "manifest.json", RawManifest(damaged.size(), healthy.size(), 1)));
    std::string error;
    std::vector<std::string> issues;
    ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues)) << error;
    ASSERT_EQ(issues.size(), 1U);
    EXPECT_NE(issues[0].find("partial BIU trace"), std::string::npos);
    EXPECT_NE(issues[0].find("group=0 core=0 status=15 word_offset=8"), std::string::npos);
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_NE(json.find("group0.cubecore"), std::string::npos);
    EXPECT_NE(json.find("group0.veccore0"), std::string::npos);
}

TEST(NpuComputePipeTraceFinalizer, GapWithoutIndependentStampKeepsPrefixAndOtherChannel)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    const auto prefix = WordBytes({0xe0000064U, 0xe1000000U, 0xe2000000U, 0xe3000000U, 0x00010001U});
    const auto suffix = WordBytes({0xe00000c8U, 0xe0000000U, 0xe0000000U, 0xe0000000U, 0x00020001U});
    const auto healthy = RawTraceBytes();
    ASSERT_TRUE(Write(process / "result-0.bin", RawFragment(prefix) + RawFragment(suffix) + RawFragment(healthy)));
    auto manifest = RawManifest(prefix.size() + suffix.size(), healthy.size(), 2);
    manifest.replace(manifest.find("\"version\":1"), 11, "\"version\":2");
    manifest.insert(manifest.find("\"coreKind\":0"), "\"gapBeforeFragments\":[\"1\"],");
    ASSERT_TRUE(Write(process / "manifest.json", manifest));
    std::string error;
    std::vector<std::string> issues;
    ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues)) << error;
    ASSERT_FALSE(issues.empty());
    EXPECT_NE(issues.front().find("transport discontinuity"), std::string::npos);
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_NE(json.find("\"MarkStamp1\""), std::string::npos);
    EXPECT_EQ(json.find("\"MarkStamp2\""), std::string::npos);
    EXPECT_NE(json.find("group0.veccore0"), std::string::npos);
}

TEST(NpuComputePipeTraceFinalizer, RejectsOutOfRangeOrUnorderedTransportGapMetadata)
{
    for (const auto* gaps : {"[\"2\"]", "[\"1\",\"1\"]", "[\"1\",\"0\"]", "[\"-1\"]"}) {
        TestDirectory directory;
        const auto process = directory.Path() / ".biu-staging/process-uds";
        ASSERT_TRUE(boost::filesystem::create_directories(process));
        const auto bytes = RawTraceBytes();
        ASSERT_TRUE(Write(process / "result-0.bin", RawFragment(bytes) + RawFragment(bytes)));
        auto manifest = RawManifest(bytes.size(), bytes.size(), 1);
        manifest.replace(manifest.find("\"version\":1"), 11, "\"version\":2");
        manifest.insert(manifest.find("\"coreKind\":0"), std::string("\"gapBeforeFragments\":") + gaps + ",");
        ASSERT_TRUE(Write(process / "manifest.json", manifest));
        std::string error;
        std::vector<std::string> issues;
        EXPECT_FALSE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues)) << gaps;
        EXPECT_FALSE(boost::filesystem::exists(directory.Path() / "PipeTrace.json"));
    }
}

TEST(NpuComputePipeTraceFinalizer, WarnsWhenNoIssueCollectorIsProvided)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    const auto healthy = RawTraceBytes();
    const auto damaged = healthy + std::string("\0\0\0\x70", 4);
    ASSERT_TRUE(Write(process / "result-0.bin", RawFragment(damaged) + RawFragment(healthy)));
    ASSERT_TRUE(Write(process / "manifest.json", RawManifest(damaged.size(), healthy.size(), 1)));
    std::string error;
    testing::internal::CaptureStderr();
    const bool finalized = npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error);
    const std::string warnings = testing::internal::GetCapturedStderr();
    ASSERT_TRUE(finalized) << error;
    EXPECT_NE(warnings.find("retained_events=1\n"), std::string::npos);
}

TEST(NpuComputePipeTraceFinalizer, DropsBackwardRegionButPublishesBothMarksAndLaterIntervals)
{
    TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-uds";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    // Region1 opens at anchor 200, closes at 100; the extra stop must not reuse that start.
    const auto damaged = WordBytes(
        {0xe00000c8U, 0xe1000000U, 0xe2000000U, 0xe3000000U, 0x04010001U, 0xe0000064U, 0xe1000000U, 0xe2000000U,
         0xe3000000U, 0x0c010001U, 0x0c01ffffU, 0x04020001U, 0x0c020002U});
    const auto healthy = RawTraceBytes();
    ASSERT_TRUE(Write(process / "result-0.bin", RawFragment(damaged) + RawFragment(healthy)));
    ASSERT_TRUE(Write(process / "manifest.json", RawManifest(damaged.size(), healthy.size(), 1)));
    std::string error;
    std::vector<std::string> issues;
    ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error, &issues)) << error;
    EXPECT_EQ(issues.size(), 1U);
    if (!issues.empty()) {
        EXPECT_NE(issues.front().find("word_offset=9"), std::string::npos);
    }
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_EQ(json.find("\"Region1\""), std::string::npos);
    for (const char* name :
         {"id:1", "\"markstamp\":3073", "\"trace_type\":\"STOP\"", "\"trace_name\":\"id:1\"", "Region2",
          "group0.veccore0"}) {
        EXPECT_NE(json.find(name), std::string::npos) << name;
    }
}

TEST(NpuComputePipeTraceFinalizer, SeparatesMarksAndBusyWithoutBubbleTracks)
{
    const TestDirectory directory;
    const auto process = directory.Path() / ".biu-staging/process-tracks";
    ASSERT_TRUE(boost::filesystem::create_directories(process));
    ASSERT_TRUE(Write(
        process / "tracks.json",
        R"({"displayTimeUnit":"ns","profilingType":"op","schemaVersion":1,"traceEvents":[)"
        R"({"dur":6,"name":"MTE2","ph":"X","pid":"core","tid":"MTE2","ts":1},)"
        R"({"dur":2,"name":"VECTOR","ph":"X","pid":"core","tid":"VECTOR","ts":2.5},)"
        R"({"dur":2,"name":"inner","ph":"X","pid":"core","tid":"VECTOR","ts":1},)"
        R"({"dur":1,"name":"VECTOR","ph":"X","pid":"core","tid":"VECTOR","ts":2},)"
        R"({"dur":5,"name":"VECTOR","ph":"X","pid":"core","tid":"VECTOR","ts":1,"args":{"trace_id":0}},)"
        R"({"dur":2,"name":"later","ph":"X","pid":"core","tid":"VECTOR","ts":7},)"
        R"({"dur":0.001,"name":"MarkStamp1","ph":"X","pid":"core","tid":"SCALAR","ts":2},)"
        R"({"dur":0.001,"name":"MarkStamp2","ph":"X","pid":"core","tid":"SCALAR","ts":2.001}]})"));
    ASSERT_TRUE(Write(
        process / "manifest.json",
        R"({"version":1,"state":"complete","status":0,"fragments":[{"resultSequence":"0","replayId":"0",)"
        R"("deviceId":0,"file":"tracks.json","eventCount":"8"}]})"));
    std::string error;
    ASSERT_TRUE(npucompute::cli::FinalizePipeTrace(directory.Path(), true, &error)) << error;
    std::ifstream input((directory.Path() / "PipeTrace.json").string());
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const auto result = boost::json::parse(json);
    EXPECT_EQ(json.find("_BUBBLE"), std::string::npos);
    std::vector<double> busy;
    std::vector<std::string> marks;
    for (const auto& item : result.at("traceEvents").as_array()) {
        const auto& event = item.as_object();
        const auto& tid = event.at("tid").as_string();
        if (event.at("ph") == "M") {
            EXPECT_EQ(event.at("name"), "thread_sort_index");
        } else if (tid == "VECTOR_PIPE") {
            busy.push_back(event.at("ts").to_number<double>());
            busy.push_back(event.at("dur").to_number<double>());
        } else if (tid == "VECTOR_MARK") {
            marks.emplace_back(event.at("name").as_string());
        } else {
            EXPECT_TRUE(tid == "SCALAR_MARK" || tid == "MTE2_PIPE");
        }
    }
    EXPECT_EQ(busy, (std::vector<double>{2, 1, 2.5, 2}));
    EXPECT_EQ(marks, (std::vector<std::string>{"inner", "VECTOR", "later"}));
}

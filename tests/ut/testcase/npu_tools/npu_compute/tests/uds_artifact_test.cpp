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

#include "cli/ipc/artifact_receiver.h"
#include "cli/ipc/npu_compute_uds_client.h"
#include "compute/ipc/artifact_publisher.h"
#include "plog_capture.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <thread>
#include <stdexcept>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace npucompute::ipc;
using npucompute::ArtifactPublisher;
using npucompute::cli::ArtifactReceiver;
namespace fs = std::filesystem;

void Check(bool condition, const char* expression, const char* file, int line)
{
    if (!condition) {
        ADD_FAILURE_AT(file, line) << expression;
        throw std::runtime_error("UDS artifact test check failed");
    }
}
#define Check(expression) Check((expression), #expression, __FILE__, __LINE__)

void Reject(const std::function<void()>& operation)
{
    bool failed = false;
    try {
        operation();
    } catch (const std::runtime_error&) {
        failed = true;
    }
    Check(failed);
}
class TempDirectory {
public:
    TempDirectory()
    {
        auto path = (fs::temp_directory_path() / "npu-compute-artifact-test-XXXXXX").string();
        const auto created = mkdtemp(path.data());
        Check(created != nullptr);
        path_ = created;
    }
    ~TempDirectory()
    {
        std::error_code error;
        fs::remove_all(path_, error);
    }
    const std::string& Path() const { return path_; }

private:
    std::string path_;
};
std::string ReadFile(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    Check(input.is_open());
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}
void Begin(ArtifactReceiver& receiver, uint64_t id, const std::string& name)
{
    const auto kind = KindForName(name);
    receiver.Receive({Type::DataBegin, EncodeArtifactBegin({id, kind, name, ArtifactTypeForName(name)})});
}
void Chunk(ArtifactReceiver& receiver, uint64_t id, uint64_t offset, const std::string& data)
{
    receiver.Receive({Type::Pmu, EncodeArtifactChunk({id, offset, Bytes(data.begin(), data.end())})});
}
void HardwareChunk(ArtifactReceiver& receiver, uint64_t id, const std::string& data)
{
    receiver.Receive(
        {TypeForKind(DataKind::HardwareInfo), EncodeArtifactChunk({id, 0, Bytes(data.begin(), data.end())})});
}
void TypedChunk(ArtifactReceiver& receiver, uint64_t id, DataKind kind, const std::string& data)
{
    receiver.Receive({TypeForKind(kind), EncodeArtifactChunk({id, 0, Bytes(data.begin(), data.end())})});
}
void End(ArtifactReceiver& receiver, uint64_t id, uint64_t length)
{
    receiver.Receive({Type::DataEnd, EncodeArtifactEnd({id, length, 1})});
}
TEST(NpuComputeUdsArtifact, ReceiveCommitsArtifactOnDataEnd)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    EXPECT_EQ(receiver.Count(), 0U);
    receiver.Receive(
        {Type::DataBegin, EncodeArtifactBegin({1, DataKind::PmuCsv, "summary.jsonl", ArtifactType::Jsonl})});
    receiver.Receive({Type::Pmu, EncodeArtifactChunk({1, 0, Bytes{'{', '}', '\n'}})});
    EXPECT_EQ(receiver.Count(), 0U);
    receiver.Receive({Type::DataEnd, EncodeArtifactEnd({1, 3, 1})});
    EXPECT_EQ(ReadFile(fs::path(temporary.Path()) / "summary.jsonl"), "{}\n");
    EXPECT_EQ(receiver.Count(), 1U);
    receiver.Receive({Type::DataBegin, EncodeArtifactBegin({2, DataKind::PmuCsv, "Memory.csv", ArtifactType::Csv})});
    EXPECT_EQ(receiver.Count(), 1U);
}
TEST(NpuComputeUdsArtifact, RoundTripAndManifest)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    const std::string data("a,b\n1,2\n\0tail", 13);
    Begin(receiver, 1, "MemoryL0.csv");
    Chunk(receiver, 1, 0, data.substr(0, 3));
    Chunk(receiver, 1, 3, data.substr(3));
    End(receiver, 1, data.size());
    Check(ReadFile(fs::path(temporary.Path()) / "MemoryL0.csv") == data);
    Begin(receiver, 2, "HardwareInfo.jsonl");
    HardwareChunk(receiver, 2, "{}\n");
    End(receiver, 2, 3);
    Begin(receiver, 3, "summary.jsonl");
    TypedChunk(receiver, 3, DataKind::PmuCsv, "{}\n");
    End(receiver, 3, 3);
    Begin(receiver, 4, ".biu-staging/process-uds/manifest.json");
    TypedChunk(receiver, 4, DataKind::PipelineTrace, "{}\n");
    End(receiver, 4, 3);
    const std::string rawName = ".biu-staging/process-uds/result-0-device-0-replay-0.bin";
    const std::string rawBytes("\0\xe8\xff", 3);
    EXPECT_EQ(ArtifactTypeForName(rawName), ArtifactType::Binary);
    Begin(receiver, 5, rawName);
    TypedChunk(receiver, 5, DataKind::PipelineTrace, rawBytes);
    End(receiver, 5, rawBytes.size());
    EXPECT_EQ(ReadFile(fs::path(temporary.Path()) / rawName), rawBytes);
    Config config;
    config.sections = {"MemoryL0", "Pipeline"};
    Result result;
    result.sections = config.sections;
    result.manifest = {
        {1, "MemoryL0.csv", data.size()}, {2, "HardwareInfo.jsonl", 3},
        {3, "summary.jsonl", 3},          {4, ".biu-staging/process-uds/manifest.json", 3},
        {5, rawName, rawBytes.size()},
    };
    std::vector<std::string> issues;
    EXPECT_TRUE(receiver.Validate(result, config, &issues));
    EXPECT_TRUE(issues.empty());
    Begin(receiver, 6, "AiCoreOccupancy.json");
    TypedChunk(receiver, 6, DataKind::PmuCsv, "{}\n");
    End(receiver, 6, 3);
    result.manifest.push_back({6, "AiCoreOccupancy.json", 3});
    EXPECT_TRUE(receiver.Validate(result, config));
    auto broken = result;
    broken.manifest[0].bytes++;
    Reject([&] { receiver.Validate(broken, config); });
    broken = result;
    broken.manifest[0].id = 99;
    Reject([&] { receiver.Validate(broken, config); });
    broken = result;
    broken.manifest[0].name = "Memory.csv";
    Reject([&] { receiver.Validate(broken, config); });
    broken = result;
    broken.manifest.pop_back();
    Reject([&] { receiver.Validate(broken, config); });
    broken = result;
    broken.manifest[1] = broken.manifest[0];
    Reject([&] { receiver.Validate(broken, config); });
    broken = result;
    broken.complete = false;
    broken.status = broken.code = 1;
    Check(!receiver.Validate(broken, config));
    broken = result;
    broken.droppedCount = 1;
    Check(!receiver.Validate(broken, config));
    Reject([&] { Begin(receiver, 3, "MemoryL0.csv"); });
    Reject([&] { Begin(receiver, 1, "Memory.csv"); });

    const std::string secondaryOccupancy = "collection-p1-0001/AiCoreOccupancy.json";
    Begin(receiver, 7, secondaryOccupancy);
    Chunk(receiver, 7, 0, "{}\n");
    End(receiver, 7, 3);
    result.manifest.push_back({7, secondaryOccupancy, 3});
    EXPECT_FALSE(receiver.Validate(result, config));
}
TEST(NpuComputeUdsArtifact, OccupancyFileCreationFailureKeepsOtherArtifacts)
{
    TempDirectory temporary;
    const fs::path directory(temporary.Path());
    // A collision blocks only the receiver's temporary Occupancy file.
    const auto collision = directory / ".AiCoreOccupancy.json.1.tmp";
    ASSERT_TRUE(fs::create_directory(collision));
    ArtifactReceiver receiver(temporary.Path());
    Begin(receiver, 1, "AiCoreOccupancy.json");
    Chunk(receiver, 1, 0, "{}");
    Chunk(receiver, 1, 2, "\n");
    End(receiver, 1, 3);
    Begin(receiver, 2, "HardwareInfo.jsonl");
    HardwareChunk(receiver, 2, "{}\n");
    End(receiver, 2, 3);
    Begin(receiver, 3, "summary.jsonl");
    Chunk(receiver, 3, 0, "{}\n");
    End(receiver, 3, 3);

    Config config;
    config.sections = {"PmSampling"};
    Result result;
    result.sections = config.sections;
    result.manifest = {{1, "AiCoreOccupancy.json", 3}, {2, "HardwareInfo.jsonl", 3}, {3, "summary.jsonl", 3}};
    EXPECT_TRUE(receiver.Validate(result, config));
    EXPECT_FALSE(fs::exists(directory / "AiCoreOccupancy.json"));
    EXPECT_TRUE(fs::is_directory(collision));
    EXPECT_EQ(ReadFile(directory / "summary.jsonl"), "{}\n");
}

TEST(NpuComputeUdsArtifact, IncompleteOtherSectionKeepsCommittedOccupancy)
{
    TempDirectory temporary;
    const std::string data = "{\"status\":\"complete\",\"traceEvents\":[]}\n";
    {
        ArtifactReceiver receiver(temporary.Path());
        Begin(receiver, 1, "AiCoreOccupancy.json");
        TypedChunk(receiver, 1, DataKind::PmuCsv, data);
        End(receiver, 1, data.size());
        Config config;
        config.sections = {"Memory", "Pipeline", "PmSampling"};
        Result result;
        result.sections = config.sections;
        result.complete = false;
        result.status = result.code = 1;
        result.manifest = {{1, "AiCoreOccupancy.json", data.size()}};
        EXPECT_FALSE(receiver.Validate(result, config));
        EXPECT_EQ(ReadFile(fs::path(temporary.Path()) / "AiCoreOccupancy.json"), data);
        // Cleanup of an interrupted section must only remove that section's temporary artifact.
        Begin(receiver, 2, "Memory.csv");
        Chunk(receiver, 2, 0, "unfinished");
    }
    EXPECT_EQ(ReadFile(fs::path(temporary.Path()) / "AiCoreOccupancy.json"), data);
    EXPECT_FALSE(fs::exists(fs::path(temporary.Path()) / "Memory.csv"));
    for (const auto& entry : fs::directory_iterator(temporary.Path())) {
        EXPECT_EQ(entry.path().filename(), "AiCoreOccupancy.json");
    }
}
TEST(NpuComputeUdsArtifact, WarpArtifactManifest)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    const std::string csv = "{\"traceEvents\":[]}";
    Begin(receiver, 1, "SimtWarpOccupancy.json");
    TypedChunk(receiver, 1, DataKind::PipelineTrace, csv);
    End(receiver, 1, csv.size());
    Begin(receiver, 2, "HardwareInfo.jsonl");
    HardwareChunk(receiver, 2, "{}\n");
    End(receiver, 2, 3);
    Begin(receiver, 3, "summary.jsonl");
    TypedChunk(receiver, 3, DataKind::PmuCsv, "{}\n");
    End(receiver, 3, 3);
    Config config;
    config.sections = {"Occupancy"};
    Result result;
    result.sections = config.sections;
    result.manifest = {
        {1, "SimtWarpOccupancy.json", csv.size()}, {2, "HardwareInfo.jsonl", 3}, {3, "summary.jsonl", 3}};
    receiver.Validate(result, config);
    Check(ReadFile(fs::path(temporary.Path()) / "SimtWarpOccupancy.json") == csv);
    auto broken = result;
    broken.manifest.pop_back();
    Reject([&] { receiver.Validate(broken, config); });
}
TEST(NpuComputeUdsArtifact, ApplicationManifestMatchesReceivedArtifacts)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    Config config;
    config.sections = {"Communication"};
    config.replayMode = "application";
    Result result;
    result.sections = config.sections;
    result.manifest = {
        {1, "HardwareInfo.jsonl", 3},
        {2, ".communication-staging/process-uds/manifest.json", 3},
        {3, ".communication-staging/process-uds/task-tracks.jsonl", 3},
    };
    for (const auto& entry : result.manifest) {
        Begin(receiver, entry.id, entry.name);
        TypedChunk(receiver, entry.id, KindForName(entry.name), "{}\n");
        End(receiver, entry.id, 3);
    }
    EXPECT_TRUE(receiver.Validate(result, config));

    const std::vector<ManifestEntry> mismatches = {
        {99, "HardwareInfo.jsonl", 3},
        {1, "device0/op-x/0/summary.jsonl", 3},
        {1, "HardwareInfo.jsonl", 4},
    };
    for (const auto& entry : mismatches) {
        auto broken = result;
        broken.manifest.front() = entry;
        try {
            receiver.Validate(broken, config);
            FAIL() << "manifest mismatch was accepted: " << entry.id << '/' << entry.name << '/' << entry.bytes;
        } catch (const Exception& error) {
            EXPECT_EQ(error.Detail().code, 1U);
            EXPECT_EQ(error.Detail().domain, "ARTIFACT");
            EXPECT_EQ(error.Detail().phase, "receive");
            EXPECT_STREQ(error.what(), "ARTIFACT: manifest length mismatch");
        }
    }
}

TEST(NpuComputeUdsArtifact, MalformedAndCleanup)
{
    TempDirectory temporary;
    {
        ArtifactReceiver receiver(temporary.Path());
        auto payload = EncodeArtifactBegin({1, DataKind::PmuCsv, "MemoryL0.csv"});
        payload.back() = '/';
        Reject([&] { receiver.Receive({Type::DataBegin, payload}); });
        Reject([&] { Chunk(receiver, 1, 0, "abc"); });
        Begin(receiver, 1, "MemoryL0.csv");
        Reject([&] { Chunk(receiver, 1, 1, "abc"); });
        Check(fs::is_empty(temporary.Path()));
        Begin(receiver, 1, "MemoryL0.csv");
        Chunk(receiver, 1, 0, "abc");
        Reject([&] { End(receiver, 1, 4); });
        Check(fs::is_empty(temporary.Path()));
        Begin(receiver, 1, "MemoryL0.csv");
        Reject([&] { Chunk(receiver, 2, 0, "abc"); });
        Begin(receiver, 1, "MemoryL0.csv");
        Reject([&] { Begin(receiver, 2, "Memory.csv"); });
        Check(fs::is_empty(temporary.Path()));
        Begin(receiver, 1, "MemoryL0.csv");
        Chunk(receiver, 1, 0, "unfinished");
    }
    Check(fs::is_empty(temporary.Path()));
}
TEST(NpuComputeUdsArtifact, PipelineOnlySummary)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    const std::vector<std::string> names = {
        "HardwareInfo.jsonl", "summary.jsonl", "AiCoreOccupancy.json", ".biu-staging/process-uds/manifest.json",
        ".biu-staging/process-uds/result-0-device-0-replay-0.json"};
    const std::string summary = "{\"category\":\"OpInfoSummary\",\"aiv_flops\":\"NA\"}\n";
    Config config;
    config.sections = {"Pipeline"};
    Result result;
    result.sections = config.sections;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto id = i + 1;
        const auto data = names[i] == "summary.jsonl" ? summary : "{}\n";
        Begin(receiver, id, names[i]);
        TypedChunk(receiver, id, KindForName(names[i]), data);
        End(receiver, id, data.size());
        result.manifest.push_back({id, names[i], data.size()});
    }
    Check(receiver.Validate(result, config));
    Check(ReadFile(fs::path(temporary.Path()) / "summary.jsonl") == summary);
}
TEST(NpuComputeUdsArtifact, NoOverwrite)
{
    TempDirectory temporary;
    const fs::path root(temporary.Path());
    {
        std::ofstream sentinel(root / "sentinel");
        sentinel << "preserve";
    }
    fs::create_symlink(root / "sentinel", root / "MemoryL0.csv");
    {
        ArtifactReceiver receiver(temporary.Path());
        Begin(receiver, 1, "MemoryL0.csv");
        Chunk(receiver, 1, 0, "changed");
        Reject([&] { End(receiver, 1, 7); });
    }
    Check(ReadFile(root / "sentinel") == "preserve");
    Check(fs::is_symlink(root / "MemoryL0.csv"));
    Check(!fs::exists(root / ".MemoryL0.csv.1.tmp"));
    fs::remove(root / "MemoryL0.csv");
    {
        std::ofstream existing(root / "MemoryL0.csv");
        existing << "existing";
    }
    {
        ArtifactReceiver receiver(temporary.Path());
        Begin(receiver, 1, "MemoryL0.csv");
        Chunk(receiver, 1, 0, "changed");
        Reject([&] { End(receiver, 1, 7); });
    }
    Check(ReadFile(root / "MemoryL0.csv") == "existing");
    fs::create_directory_symlink(root, root / "alias");
    Reject([&] { ArtifactReceiver receiver((root / "alias").string()); });
    fs::create_symlink(root / "sentinel", root / ".Memory.csv.2.tmp");
    {
        ArtifactReceiver receiver(temporary.Path());
        Reject([&] { Begin(receiver, 2, "Memory.csv"); });
    }
    Check(ReadFile(root / "sentinel") == "preserve");
    Check(fs::is_symlink(root / ".Memory.csv.2.tmp"));
}
void TestDeferredPublisher(bool failStartup)
{
    const auto bootstrap = MakeBootstrap();
    Listener listener(bootstrap.name);
    const auto deadline = bootstrap.handshakeDeadline;
    auto connecting = std::async(std::launch::async, [&] {
        return Channel::Connect(bootstrap.name, bootstrap.session, getpid(), getuid(), deadline);
    });
    auto channel = listener.Accept(bootstrap.session, getpid(), getuid(), deadline);
    auto peer = connecting.get();
    ArtifactPublisher publisher;
    publisher.Attach(std::move(channel));
    pollfd input{peer.Fd(), POLLIN, 0};
    EXPECT_EQ(poll(&input, 1, 40), 0);

    if (failStartup) {
        publisher.FailStartup({8, "registration failed", "INJECTION", "initialize"});
        const auto frame = peer.Receive(deadline);
        ASSERT_EQ(frame.type, Type::Error);
        EXPECT_EQ(DecodeError(frame.payload).message, "registration failed");
        EXPECT_THROW(publisher.SendReady(deadline), std::runtime_error);
        return;
    }

    publisher.SendReady(deadline);
    const auto frame = peer.Receive(deadline);
    ASSERT_EQ(frame.type, Type::ConnectAck);
    EXPECT_EQ(DecodeReady(frame.payload).pid, static_cast<uint32_t>(getpid()));
    EXPECT_THROW(publisher.SendReady(deadline), std::runtime_error);
    EXPECT_EQ(poll(&input, 1, 40), 0);
}

TEST(NpuComputeUdsArtifact, DeferredPublisherSendsReadyOnce) { TestDeferredPublisher(false); }

TEST(NpuComputeUdsArtifact, DeferredPublisherSendsStartupError) { TestDeferredPublisher(true); }

TEST(NpuComputeUdsArtifact, PublisherReadyRespectsHandshakeDeadline)
{
    const auto bootstrap = MakeBootstrap();
    Listener listener(bootstrap.name);
    const auto deadline = bootstrap.handshakeDeadline;
    auto connecting = std::async(std::launch::async, [&] {
        return Channel::Connect(bootstrap.name, bootstrap.session, getpid(), getuid(), deadline);
    });
    ArtifactPublisher publisher;
    publisher.Attach(listener.Accept(bootstrap.session, getpid(), getuid(), deadline));
    auto peer = connecting.get();

    EXPECT_THROW(publisher.SendReady(std::chrono::steady_clock::now()), std::runtime_error);
    publisher.FailStartup({8, "READY failed", "INJECTION", "initialize"});
    const auto frame = peer.Receive(deadline);
    ASSERT_EQ(frame.type, Type::Error);
    EXPECT_EQ(DecodeError(frame.payload).phase, "deadline");
}

TEST(NpuComputeUdsArtifact, PublisherReadySendDetectsDisconnect)
{
    const auto bootstrap = MakeBootstrap();
    Listener listener(bootstrap.name);
    const auto deadline = bootstrap.handshakeDeadline;
    auto connecting = std::async(std::launch::async, [&] {
        return Channel::Connect(bootstrap.name, bootstrap.session, getpid(), getuid(), deadline);
    });
    auto channel = listener.Accept(bootstrap.session, getpid(), getuid(), deadline);
    auto peer = connecting.get();
    ArtifactPublisher publisher;
    publisher.Attach(std::move(channel));
    peer.Close();

    EXPECT_THROW(publisher.SendReady(deadline), std::runtime_error);
    publisher.FailStartup({8, "READY failed", "INJECTION", "initialize"});
    EXPECT_TRUE(publisher.Cancelled());
}

TEST(NpuComputeUdsArtifact, PublisherProcess)
{
    TempDirectory temporary;
    std::string data(2 * 1024 * 1024, '\0');
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<char>(i % 251);
    }
    const std::string occupancy = "{\"traceEvents\":[]}" + std::string(kChunkBytes * 2, ' ');
    const auto bootstrap = MakeBootstrap();
    const pid_t child = fork();
    Check(child >= 0);
    if (child == 0) {
        alarm(15);
        try {
            Listener listener(bootstrap.name);
            ArtifactPublisher publisher(
                listener.Accept(bootstrap.session, getppid(), getuid(), bootstrap.handshakeDeadline));
            publisher.Begin("MemoryL0.csv");
            publisher.Write(data);
            publisher.Commit(1234);
            publisher.PublishOptional("AiCoreOccupancy.json", occupancy, 1);
            publisher.Begin("HardwareInfo.jsonl");
            publisher.Write("{}\n");
            publisher.Commit(1);
            publisher.Begin("summary.jsonl");
            publisher.Write("{}\n");
            publisher.Commit(1);
            Result result;
            result.sections = {"MemoryL0"};
            result.rowCount = 1234;
            _exit(publisher.Finish(result) ? 0 : 11);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "publisher child: %s\n", error.what());
            _exit(12);
        }
    }
    try {
        auto client = Channel::Connect(bootstrap.name, bootstrap.session, child, getuid(), bootstrap.handshakeDeadline);
        ArtifactReceiver receiver(temporary.Path());
        Config config;
        config.sections = {"MemoryL0"};
        for (;;) {
            const auto frame = client.Receive(After(std::chrono::seconds(10)));
            if (frame.type == Type::Result) {
                const auto result = DecodeResult(frame.payload);
                Check(result.rowCount == 1234);
                receiver.Validate(result, config);
                Check(ReadFile(fs::path(temporary.Path()) / "MemoryL0.csv") == data);
                Check(ReadFile(fs::path(temporary.Path()) / "AiCoreOccupancy.json") == occupancy);
                Check(ReadFile(fs::path(temporary.Path()) / "HardwareInfo.jsonl") == "{}\n");
                Check(ReadFile(fs::path(temporary.Path()) / "summary.jsonl") == "{}\n");
                client.Send(Type::ResultAck, {}, After(std::chrono::seconds(1)));
                break;
            }
            receiver.Receive(frame);
        }
        int status = 0;
        Check(waitpid(child, &status, 0) == child);
        Check(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    } catch (...) {
        kill(child, SIGKILL);
        waitpid(child, nullptr, 0);
        throw;
    }
}
void TestPublisherControl(Type control, bool expectedSuccess, bool finalReply = false)
{
    const auto bootstrap = MakeBootstrap();
    int finishGate[2];
    Check(pipe(finishGate) == 0);
    const pid_t child = fork();
    Check(child >= 0);
    if (child == 0) {
        close(finishGate[1]);
        alarm(10);
        try {
            Listener listener(bootstrap.name);
            ArtifactPublisher publisher(
                listener.Accept(bootstrap.session, getppid(), getuid(), bootstrap.handshakeDeadline));
            publisher.Begin("Memory.csv");
            publisher.Write("header\nvalue\n");
            publisher.Commit(1);
            // For cancellation/error, finalize only after the receiver has seen
            // the worker's rejection. This tests Finish without racing Begin/Write.
            if (!expectedSuccess && !finalReply) {
                char token;
                if (read(finishGate[0], &token, 1) != 1) {
                    _exit(13);
                }
            }
            close(finishGate[0]);
            Result result;
            result.sections = {"Memory"};
            const bool success = publisher.Finish(result);
            _exit(success == expectedSuccess ? 0 : 11);
        } catch (...) {
            _exit(12);
        }
    }
    close(finishGate[0]);
    try {
        auto client = Channel::Connect(bootstrap.name, bootstrap.session, child, getuid(), bootstrap.handshakeDeadline);
        const Bytes payload =
            control == Type::Error ? EncodeError({9, "receiver rejected data", "ARTIFACT", "receive"}) : Bytes{};
        bool terminal = false;
        for (;;) {
            const auto frame = client.Receive(After(std::chrono::seconds(3)));
            if (frame.type == Type::DataEnd && !finalReply) {
                client.Send(control, payload, After(std::chrono::seconds(1)));
            }
            if (frame.type == Type::Error) {
                Check(!expectedSuccess);
                Check(!DecodeError(frame.payload).message.empty());
                terminal = true;
                break;
            }
            if (frame.type == Type::Result) {
                if (finalReply) {
                    client.Send(control, payload, After(std::chrono::seconds(1)));
                } else {
                    Check(expectedSuccess);
                    client.Send(Type::ResultAck, {}, After(std::chrono::seconds(1)));
                    terminal = true;
                    break;
                }
            }
        }
        Check(terminal);
        if (!expectedSuccess && !finalReply) {
            const char token = 1;
            Check(write(finishGate[1], &token, 1) == 1);
        }
        close(finishGate[1]);
        finishGate[1] = -1;
        int status = 0;
        Check(waitpid(child, &status, 0) == child);
        Check(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    } catch (...) {
        close(finishGate[1]);
        kill(child, SIGKILL);
        waitpid(child, nullptr, 0);
        throw;
    }
}
} // namespace

TEST(NpuComputeUdsArtifact, FlushPublishesResult) { TestPublisherControl(Type::Flush, true); }
TEST(NpuComputeUdsArtifact, InterruptAbortsPublication) { TestPublisherControl(Type::Interrupt, false); }
TEST(NpuComputeUdsArtifact, ErrorAbortsPublication) { TestPublisherControl(Type::Error, false); }
TEST(NpuComputeUdsArtifact, UnexpectedFinalReplyFails) { TestPublisherControl(Type::ConnectAck, false, true); }
TEST(NpuComputeUdsArtifact, InterruptAfterResultAbortsPublication)
{
    TestPublisherControl(Type::Interrupt, false, true);
}

namespace {
void CheckRemoteFailure(bool afterReady)
{
    TempDirectory temporary;
    const auto bootstrap = MakeBootstrap();
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        alarm(10);
        try {
            Listener listener(bootstrap.name);
            auto channel = listener.Accept(bootstrap.session, getppid(), getuid(), bootstrap.handshakeDeadline);
            (void)DecodeHello(channel.Receive(bootstrap.handshakeDeadline).payload);
            if (afterReady) {
                channel.Send(
                    Type::ConnectAck,
                    EncodeReady({static_cast<uint32_t>(getpid()), static_cast<uint32_t>(getuid()), 0}),
                    bootstrap.handshakeDeadline);
            }
            channel.Send(
                Type::Error,
                EncodeError(
                    {507035, "literal 100% SO failure", afterReady ? "runtime" : "INJECTION",
                     afterReady ? "launch" : "initialize"}),
                bootstrap.handshakeDeadline);
            (void)channel.Receive(bootstrap.handshakeDeadline);
            _exit(0);
        } catch (...) {
            _exit(12);
        }
    }
    Config config;
    config.sections = {"Memory"};
    const std::atomic<bool> childExited{false};
    const std::atomic<bool> cancelled{false};
    npucompute::cli::UdsClient client;
    std::string plog;
    std::string notice;
    testing::internal::CaptureStderr();
    npu_compute_test::CapturePlog(
        [&] {
            try {
                client.Run(bootstrap, child, config, temporary.Path(), childExited, cancelled);
                ADD_FAILURE() << "fatal SO error must fail collection";
            } catch (const std::runtime_error& error) {
                notice = error.what();
            }
        },
        &plog, DLOG_ERROR);
    const auto terminal = testing::internal::GetCapturedStderr();
    const std::string expected =
        afterReady ?
            "tool execution failed; check the plog for details" :
            "tool execution failed; check the plog for details. Check that you are using the latest CANN package "
            "and have sourced its set_env.sh in the current shell.";
    EXPECT_EQ(notice, expected);
    EXPECT_EQ(terminal.find("literal 100% SO failure"), std::string::npos);
    EXPECT_EQ(terminal.find("507035"), std::string::npos);
    EXPECT_TRUE(plog.empty()) << "CLI must not write PLOG";
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
} // namespace

TEST(NpuComputeUdsArtifact, InitializationErrorOnlyReturnsPublicNotice) { CheckRemoteFailure(false); }
TEST(NpuComputeUdsArtifact, CollectionErrorOnlyReturnsPublicNotice) { CheckRemoteFailure(true); }

TEST(NpuComputeUdsArtifact, OrdinarySoErrorDoesNotTerminatePublication)
{
    const auto bootstrap = MakeBootstrap();
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        alarm(10);
        try {
            Listener listener(bootstrap.name);
            ArtifactPublisher publisher(
                listener.Accept(bootstrap.session, getppid(), getuid(), bootstrap.handshakeDeadline),
                bootstrap.handshakeDeadline);
            std::string plog;
            npu_compute_test::CapturePlog(
                [&] { ASCTOOL_ERROR("optional diagnostic failed; collection can continue"); }, &plog, DLOG_ERROR);
            if (plog.find("optional diagnostic failed") == std::string::npos) {
                _exit(13);
            }
            Result result;
            result.sections = {"Memory"};
            _exit(publisher.Finish(result) ? 0 : 11);
        } catch (...) {
            _exit(12);
        }
    }
    auto client = Channel::Connect(bootstrap.name, bootstrap.session, child, getuid(), bootstrap.handshakeDeadline);
    EXPECT_EQ(client.Receive(bootstrap.handshakeDeadline).type, Type::ConnectAck);
    const auto frame = client.Receive(bootstrap.handshakeDeadline);
    EXPECT_EQ(frame.type, Type::Result);
    client.Send(Type::ResultAck, {}, bootstrap.handshakeDeadline);
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(NpuComputeUdsArtifact, RooflineUsesSummaryWithoutCsvArtifact)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    Config config;
    config.sections = {"Roofline"};
    Result result;
    result.sections = config.sections;
    const std::vector<std::string> names = {"HardwareInfo.jsonl", "summary.jsonl", "AiCoreOccupancy.json"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto id = i + 1;
        const std::string data = "{}\n";
        Begin(receiver, id, names[i]);
        TypedChunk(receiver, id, KindForName(names[i]), data);
        End(receiver, id, data.size());
        result.manifest.push_back({id, names[i], data.size()});
    }
    Check(receiver.Validate(result, config));
    Check(!fs::exists(fs::path(temporary.Path()) / "roofline.csv"));
}

TEST(NpuComputeUdsArtifact, OverheadStatUsesSummaryForEachProcessWithoutCsvArtifact)
{
    TempDirectory temporary;
    ArtifactReceiver receiver(temporary.Path());
    Config config;
    config.sections = {"OverheadStat"};
    Result result;
    result.sections = config.sections;
    const std::vector<std::string> names = {"HardwareInfo.jsonl", "summary.jsonl", "collection-p1-0001/summary.jsonl"};
    const std::string data = "{}\n";
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto id = i + 1;
        Begin(receiver, id, names[i]);
        TypedChunk(receiver, id, KindForName(names[i]), data);
        End(receiver, id, data.size());
        result.manifest.push_back({id, names[i], data.size()});
    }
    EXPECT_TRUE(receiver.Validate(result, config));
}

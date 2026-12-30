/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "npu_compute_uds_client.h"
#include "artifact_receiver.h"
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
namespace npucompute::cli {
namespace {
constexpr std::chrono::milliseconds kControlMessageTimeout{100};
// The SO owns detailed PLOG records. CLI validates the failure notification
// and surfaces only a public notice, without a PLOG dependency.
[[noreturn]] void ReportRemoteFailure(const ipc::Bytes& payload)
{
    const auto detail = ipc::DecodeError(payload);
    std::string notice = "tool execution failed; check the plog for details";
    if (detail.domain == "INJECTION" && detail.phase == "initialize") {
        notice += ". ";
        notice += kCannEnvironmentHint;
    }
    throw std::runtime_error(notice);
}
} // namespace
void UdsClient::Run(
    const ipc::Bootstrap& bootstrap, pid_t childPid, const ipc::Config& config, const std::string& directory,
    const std::atomic<bool>& childExited, const std::atomic<bool>& cancelled)
{
    ipc::Channel channel;
    try {
        const auto stopHandshake = [&childExited, &cancelled] { return childExited.load() || cancelled.load(); };
        // Scripts may compile or prepare inputs before a descendant loads the collector.
        channel = ipc::Channel::Connect(
            bootstrap.name, bootstrap.session, childPid, getuid(), ipc::Deadline::max(), stopHandshake, true);
    } catch (...) {
        if (childExited && !cancelled) {
            throw std::runtime_error(kCollectorNotConnected);
        }
        throw;
    }
    RunConnected(std::move(channel), bootstrap, config, directory, childExited, cancelled);
}

void UdsClient::RunConnected(
    ipc::Channel channel, const ipc::Bootstrap& bootstrap, const ipc::Config& config, const std::string& directory,
    const std::atomic<bool>& childExited, const std::atomic<bool>& cancelled)
{
    const char* debug = std::getenv("NPU_COMPUTE_DEBUG");
    if (debug != nullptr && std::strcmp(debug, "1") == 0) {
        std::fprintf(stderr, "[npu-compute ipc pid=%ld] phase=connect\n", static_cast<long>(getpid()));
    }
    const pid_t targetPid = channel.PeerPid();
    try {
        Handshake(channel, bootstrap, config, targetPid, childExited, cancelled);
        ready_ = true;
        ReceiveFrames(channel, config, directory, childExited, cancelled);
    } catch (const std::exception& error) {
        try {
            channel.Send(
                ipc::Type::Error,
                ipc::EncodeError(
                    dynamic_cast<const ipc::Exception*>(&error) ?
                        dynamic_cast<const ipc::Exception*>(&error)->Detail() :
                        ipc::Error{1, error.what(), "ARTIFACT", "receive"}),
                ipc::After(kControlMessageTimeout));
        } catch (...) {
        }
        throw;
    }
}

void UdsClient::Handshake(
    ipc::Channel& channel, const ipc::Bootstrap& bootstrap, const ipc::Config& config, pid_t targetPid,
    const std::atomic<bool>& childExited, const std::atomic<bool>& cancelled) const
{
    const auto stopHandshake = [&childExited, &cancelled] { return childExited.load() || cancelled.load(); };
    const auto deadline = ipc::After(std::chrono::milliseconds(bootstrap.timeoutMs));
    channel.Send(
        ipc::Type::Connect,
        ipc::EncodeHello({static_cast<uint32_t>(getpid()), static_cast<uint32_t>(getuid()), config}), deadline,
        stopHandshake);
    const auto frame = channel.Receive(deadline, stopHandshake);
    if (frame.type == ipc::Type::Error) {
        ReportRemoteFailure(frame.payload);
    }
    if (frame.type != ipc::Type::ConnectAck) {
        throw std::runtime_error("PROTOCOL: READY required");
    }
    const auto ready = ipc::DecodeReady(frame.payload);
    if (ready.pid != static_cast<uint32_t>(targetPid) || ready.uid != getuid() || ready.status != 0) {
        throw std::runtime_error("AUTHENTICATION: READY identity or status mismatch");
    }
}

void UdsClient::ReceiveFrames(
    ipc::Channel& channel, const ipc::Config& config, const std::string& directory,
    const std::atomic<bool>& childExited, const std::atomic<bool>& cancelled)
{
    ArtifactReceiver receiver(directory);
    std::vector<ipc::ManifestEntry> manifest;
    for (;;) {
        const auto frame = ReceiveNextFrame(channel, childExited, cancelled);
        if (frame.type == ipc::Type::DataBegin || frame.type == ipc::Type::DataEnd || frame.type == ipc::Type::Pmu ||
            frame.type == ipc::Type::Pipeline || frame.type == ipc::Type::Hardware ||
            frame.type == ipc::Type::PmSampling || frame.type == ipc::Type::Application ||
            frame.type == ipc::Type::Communication) {
            if (!manifest.empty()) {
                throw std::runtime_error("PROTOCOL: artifact after result manifest");
            }
            receiver.Receive(frame);
            artifact_count_ = receiver.Count();
        } else if (frame.type == ipc::Type::ResultManifest || frame.type == ipc::Type::Result) {
            auto result = ipc::DecodeResult(frame.payload);
            if (result.sections != config.sections || manifest.size() + result.manifest.size() > receiver.Count() ||
                (frame.type == ipc::Type::ResultManifest && result.manifest.empty())) {
                throw std::runtime_error("ARTIFACT: invalid result manifest continuation");
            }
            manifest.insert(manifest.end(), result.manifest.begin(), result.manifest.end());
            if (frame.type == ipc::Type::Result) {
                result.manifest = std::move(manifest);
                const bool complete = receiver.Validate(result, config, &issues_);
                kernel_launch_count_ = result.kernelLaunchCount;
                channel.Send(ipc::Type::ResultAck, {}, ipc::After(ipc::kIoTimeout));
                WaitForResultClose(channel, cancelled);
                complete_ = complete;
                return;
            }
        } else if (frame.type == ipc::Type::Error) {
            ReportRemoteFailure(frame.payload);
        } else {
            throw std::runtime_error("PROTOCOL: unexpected message after READY");
        }
    }
}

ipc::Frame UdsClient::ReceiveNextFrame(
    ipc::Channel& channel, const std::atomic<bool>& childExited, const std::atomic<bool>& cancelled)
{
    for (;;) {
        if (cancelled) {
            try {
                channel.Send(ipc::Type::Interrupt, {}, ipc::After(kControlMessageTimeout));
            } catch (...) {
                interrupt_attempted_ = true;
                throw;
            }
            interrupt_attempted_ = true;
            throw std::runtime_error("collection cancelled");
        }
        pollfd input{channel.Fd(), POLLIN, 0};
        const int count = poll(&input, 1, 20);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            throw std::runtime_error("UDS: poll failed");
        }
        if (count == 0 && childExited) {
            throw std::runtime_error("UDS: target exited before RESULT");
        }
        if (count > 0) {
            return channel.Receive(ipc::After(ipc::kIoTimeout));
        }
    }
}

void UdsClient::WaitForResultClose(ipc::Channel& channel, const std::atomic<bool>& cancelled) const
{
    const auto closeDeadline = ipc::After(ipc::kIoTimeout);
    for (;;) {
        pollfd closed{channel.Fd(), POLLIN, 0};
        const int events = poll(&closed, 1, 20);
        if (events < 0 && errno == EINTR) {
            continue;
        }
        if (events < 0 || cancelled || std::chrono::steady_clock::now() >= closeDeadline) {
            throw std::runtime_error("UDS: result close not confirmed");
        }
        if (events > 0) {
            char byte;
            const ssize_t count = recv(channel.Fd(), &byte, 1, MSG_PEEK | MSG_DONTWAIT);
            if (count == 0) {
                return;
            }
            if (count < 0 && (errno == EINTR || errno == EAGAIN)) {
                continue;
            }
            throw std::runtime_error("PROTOCOL: unexpected data after RESULT_ACK");
        }
    }
}
} // namespace npucompute::cli

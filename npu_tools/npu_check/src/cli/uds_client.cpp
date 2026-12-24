/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "uds_client.h"
#include "npu_tool_log.h"

#include "uds_transport.h"

#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

namespace npucheck::ipc {

UdsClient::~UdsClient() { Close(); }

bool UdsClient::Send(
    npucheck::ipc::MessageType type, const std::vector<uint8_t>& payload, npucheck::ipc::DeadlineMs deadline,
    std::string& error)
{
    npucheck::ipc::Frame frame{};
    frame.type = type;
    frame.minor = npucheck::ipc::PROTOCOL_MINOR;
    frame.sessionId = sessionId_;
    frame.sequence = sendSequence_++;
    frame.payload = payload;
    return npucheck::ipc::SendFrame(fd_, frame, deadline, error) == npucheck::ipc::IoStatus::OK;
}

bool UdsClient::CheckServerIdentity(uint32_t childPid, npucheck::ipc::DeadlineMs deadline, std::string& error)
{
    ucred peer{};
    socklen_t peerSize = sizeof(peer);
    if (getsockopt(fd_, SOL_SOCKET, SO_PEERCRED, &peer, &peerSize) != 0) {
        error = std::string("getsockopt(SO_PEERCRED): ") + std::strerror(errno);
        return false;
    }
    if (peerSize != sizeof(peer) || peer.uid != getuid() || peer.pid <= 0 ||
        static_cast<uint32_t>(peer.pid) != childPid) {
        error = "UDS server credentials do not match the child process";
        return false;
    }
    npucheck::ipc::Frame response{};
    if (Receive(response, deadline, error) != npucheck::ipc::IoStatus::OK) {
        return false;
    }
    if (response.type != npucheck::ipc::MessageType::SERVER_HELLO) {
        error = "invalid server hello frame";
        return false;
    }
    npucheck::ipc::HelloPayload hello{};
    if (!npucheck::ipc::DecodeHello(response.payload, hello, error)) {
        return false;
    }
    // 对端 minor 取自 ServerHello 的帧头，与本实现取较小值。收到更高的 minor 不是错误。
    negotiatedMinor_ = npucheck::ipc::NegotiateMinor(response.minor);
    // Hello 里的 pid/uid 必须与 SO_PEERCRED 的结果交叉比对：前者是对端自行声明的，
    // 后者由内核填写。两者不一致说明对端实现有问题或存在冒充，按协议错误断连。
    if (hello.pid != childPid || hello.uid != getuid()) {
        error = "server hello identity mismatch";
        return false;
    }
    return true;
}

bool UdsClient::ConfigureAccepted(
    int fd, uint64_t sessionId, uint32_t peerPid, DeadlineMs deadline, const ConfigureRequest& configure,
    std::string& error)
{
    Close();
    fd_ = fd;
    return ExchangeHandshake(sessionId, peerPid, deadline, configure, error);
}

bool UdsClient::ExchangeHandshake(
    uint64_t sessionId, uint32_t peerPid, DeadlineMs deadline, const ConfigureRequest& configure, std::string& error)
{
    sessionId_ = sessionId;
    sendSequence_ = 1;
    receiveSequence_ = 1;
    const DeadlineMs start = MonotonicNowMs();
    npucheck::ipc::HelloPayload hello{};
    hello.pid = static_cast<uint32_t>(getpid());
    hello.uid = static_cast<uint32_t>(getuid());
    if (!Send(npucheck::ipc::MessageType::CLIENT_HELLO, npucheck::ipc::EncodeHello(hello), deadline, error) ||
        !CheckServerIdentity(peerPid, deadline, error)) {
        ASCTOOL_DEBUG("[UDS] phase=handshake result=failed");
        return false;
    }
    ASCTOOL_DEBUG(
        "[UDS] phase=handshake peer_pid=%u peer_uid=%u cred_match=1 negotiated_minor=%u result=ok",
        static_cast<unsigned>(peerPid), static_cast<unsigned>(getuid()), static_cast<unsigned>(negotiatedMinor_));
    if (!ConfigureServer(deadline, configure, error) || !WaitReady(deadline, error)) {
        return false;
    }
    ASCTOOL_DEBUG(
        "[UDS] phase=wait_ready elapsed_ms=%lld result=ready", static_cast<long long>(MonotonicNowMs() - start));
    return true;
}

bool UdsClient::ConfigureServer(DeadlineMs deadline, const ConfigureRequest& configure, std::string& error)
{
    if (configure.filter.Enabled() && negotiatedMinor_ < configure.filter.RequiredMinor()) {
        error = "processor does not support kernel filters";
        return false;
    }
    const auto encodedConfig = npucheck::ipc::EncodeConfigure(configure);
    if (encodedConfig.empty()) {
        error = "cannot encode tool configuration";
        return false;
    }
    ASCTOOL_DEBUG(
        "[UDS] phase=configure tool_count=%zu length=%zu payload_size=%zu", configure.tools.size(),
        npucheck::ipc::WIRE_HEADER_SIZE + encodedConfig.size(), encodedConfig.size());
    return Send(npucheck::ipc::MessageType::CONFIGURE, encodedConfig, deadline, error);
}

bool UdsClient::WaitReady(DeadlineMs deadline, std::string& error)
{
    npucheck::ipc::Frame response{};
    if (Receive(response, deadline, error) != npucheck::ipc::IoStatus::OK) {
        return false;
    }
    if (response.type == npucheck::ipc::MessageType::ERROR) {
        npucheck::ipc::ErrorPayload failure{};
        std::string decodeError;
        if (!npucheck::ipc::DecodeError(response.payload, failure, decodeError)) {
            error = "injected library returned a malformed initialization error: " + decodeError;
            return false;
        }
        // domain/code 是稳定取值，进诊断文本的前缀；message 只原样转述，不参与任何判定。
        error =
            "injected library initialization failed (domain=" + std::to_string(static_cast<unsigned>(failure.domain)) +
            " code=" + std::to_string(failure.code) + "): " + failure.message;
        return false;
    }
    if (response.type != npucheck::ipc::MessageType::READY) {
        error = "expected READY frame";
        return false;
    }
    // Ready 的 payload 必须为空；非空说明对端实现与本协议版本不一致。
    if (!response.payload.empty()) {
        error = "READY frame carries an unexpected payload";
        return false;
    }
    return true;
}

npucheck::ipc::IoStatus UdsClient::Receive(
    npucheck::ipc::Frame& frame, npucheck::ipc::DeadlineMs deadline, std::string& error, bool includeOptional)
{
    while (true) {
        const npucheck::ipc::IoStatus status = npucheck::ipc::ReceiveFrame(fd_, frame, deadline, error);
        if (status != npucheck::ipc::IoStatus::OK) {
            return status;
        }
        if (frame.sessionId != sessionId_) {
            error = "received frame for another session";
            return npucheck::ipc::IoStatus::PROTOCOL_ERROR;
        }
        if (frame.sequence != receiveSequence_) {
            error = "non-contiguous server sequence";
            return npucheck::ipc::IoStatus::PROTOCOL_ERROR;
        }
        ++receiveSequence_;
        if (includeOptional || !npucheck::ipc::IsMustIgnoreType(static_cast<uint16_t>(frame.type))) {
            return npucheck::ipc::IoStatus::OK;
        }
    }
}

void UdsClient::Close()
{
    if (fd_ >= 0) {
        (void)close(fd_);
        fd_ = -1;
    }
}

} // namespace npucheck::ipc

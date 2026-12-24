/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "ipc/uds_server.h"
#include "npu_tool_log.h"

#include "uds_transport.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace npucheck::ipc {
namespace {

std::optional<uint64_t> ParseUnsigned(const char* text, uint64_t maximum)
{
    if (text == nullptr || text[0] == '\0') {
        return std::nullopt;
    }
    // CLI 使用 std::to_string 下发，拒绝符号、空白和未消费的后缀。
    constexpr uint64_t DECIMAL_BASE = 10;
    uint64_t parsed = 0;
    for (const char character : std::string_view(text)) {
        if (character < '0' || character > '9') {
            return std::nullopt;
        }
        const uint64_t digit = static_cast<uint64_t>(static_cast<int>(character) - static_cast<int>('0'));
        if (parsed > maximum / DECIMAL_BASE || (parsed == maximum / DECIMAL_BASE && digit > maximum % DECIMAL_BASE)) {
            return std::nullopt;
        }
        parsed = parsed * DECIMAL_BASE + digit;
    }
    return parsed;
}

std::string ErrnoMessage(const char* operation) { return std::string(operation) + ": " + std::strerror(errno); }

} // namespace

UdsServer::~UdsServer() { Shutdown(); }

bool UdsServer::LoadEnvironment(std::string& error)
{
    const char* udsName = std::getenv(npucheck::ipc::UDS_NAME_ENV);
    if (udsName == nullptr || udsName[0] == '\0') {
        error = "missing UDS address environment";
        return false;
    }
    const std::string address = udsName;
    const auto parsedSession =
        ParseUnsigned(std::getenv(npucheck::ipc::SESSION_ID_ENV), std::numeric_limits<uint64_t>::max());
    const auto parsedPid = ParseUnsigned(std::getenv(npucheck::ipc::CLI_PID_ENV), std::numeric_limits<uint32_t>::max());
    if (!parsedSession || *parsedSession == 0 || !parsedPid || *parsedPid == 0) {
        error = "invalid UDS session or CLI PID environment";
        return false;
    }
    udsName_ = address;
    sessionId_ = *parsedSession;
    expectedCliPid_ = static_cast<uint32_t>(*parsedPid);

    const char* timeout = std::getenv(npucheck::ipc::HANDSHAKE_TIMEOUT_ENV);
    if (timeout != nullptr) {
        const auto parsedTimeout = ParseUnsigned(timeout, MAX_HANDSHAKE_TIMEOUT_MS);
        if (!parsedTimeout || *parsedTimeout < MIN_HANDSHAKE_TIMEOUT_MS) {
            error = "invalid handshake timeout environment";
            return false;
        }
        handshakeTimeoutMs_ = static_cast<int>(*parsedTimeout);
    }
    return true;
}

bool UdsServer::CheckCliCredentials(int fd) const
{
    ucred peer{};
    socklen_t size = sizeof(peer);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && size == sizeof(peer) && peer.uid == getuid() &&
           peer.pid > 0 && static_cast<uint32_t>(peer.pid) == expectedCliPid_;
}

bool UdsServer::ConnectToCli(std::string& error)
{
    constexpr int CONNECT_RETRY_MS = 20;
    sockaddr_un address{};
    socklen_t size = 0;
    if (!BuildAbstractAddress(udsName_, address, size, error)) {
        return false;
    }
    handshakeDeadline_ = DeadlineAfterMs(handshakeTimeoutMs_);
    do {
        clientFd_ = CreateSeqpacketSocket(error);
        if (clientFd_ < 0) {
            return false;
        }
        if (connect(clientFd_, reinterpret_cast<const sockaddr*>(&address), size) == 0) {
            if (CheckCliCredentials(clientFd_)) {
                return true;
            }
            error = "UDS listener credentials do not match the npu_check client";
            break;
        }
        const int reason = errno;
        error = ErrnoMessage("connect to npu_check listener");
        CloseDescriptors();
        if (reason != EINTR && reason != EAGAIN) {
            return false;
        }
        const DeadlineMs remaining = handshakeDeadline_ - MonotonicNowMs();
        if (remaining <= 0) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<DeadlineMs>(remaining, CONNECT_RETRY_MS)));
    } while (MonotonicNowMs() < handshakeDeadline_);
    CloseDescriptors();
    return false;
}

bool UdsServer::ReceiveChecked(
    npucheck::ipc::Frame& frame, npucheck::ipc::MessageType expected, npucheck::ipc::DeadlineMs deadline,
    std::string& error)
{
    while (true) {
        if (npucheck::ipc::ReceiveFrame(clientFd_, frame, deadline, error) != npucheck::ipc::IoStatus::OK) {
            return false;
        }
        if (frame.sessionId != sessionId_) {
            error = "received frame for another session";
            return false;
        }
        // 来自 CLI 方向的第一帧必须为 1，其后严格 +1。原实现在各调用点硬编码判断
        // sequence == 1 / == 2，新增消息就会漏校验，这里统一到一处。
        //
        // 顺序很重要：sequence 计数的是"线路上流过的帧"，发送侧对每一帧都会自增，
        // 因此被跳过的帧同样要消耗一个序号。若把 must-ignore 的跳过放在这段校验之前，
        // 跳过一帧就会让本侧计数比对端少 1，紧随其后的下一帧必然被误判为不连续。
        if (frame.sequence != receiveSequence_) {
            error = "non-contiguous client sequence";
            return false;
        }
        ++receiveSequence_;
        // must-ignore 类型（最高位为 1）必须跳过并继续等，不能当成协议错误。握手阶段
        // 本不该收到这类帧，但规则要一致，否则将来 CLI 侧新增可选消息就会打挂握手。
        if (npucheck::ipc::IsMustIgnoreType(static_cast<uint16_t>(frame.type))) {
            continue;
        }
        if (frame.type != expected) {
            error = "unexpected message type during handshake";
            return false;
        }
        return true;
    }
}

bool UdsServer::ExchangeHandshake(npucheck::ipc::ConfigureRequest& configure, std::string& error)
{
    // 握手的每一步都复用建连时算出的同一个绝对 deadline。
    npucheck::ipc::Frame helloFrame{};
    if (!ReceiveChecked(helloFrame, npucheck::ipc::MessageType::CLIENT_HELLO, handshakeDeadline_, error)) {
        return false;
    }
    npucheck::ipc::HelloPayload hello{};
    if (!npucheck::ipc::DecodeHello(helloFrame.payload, hello, error)) {
        return false;
    }
    // 对端 minor 取自 Hello 的帧头，与本实现取较小值。收到更高的 minor 不是错误，
    // 详见 npucheck::ipc::NegotiateMinor 的说明。
    negotiatedMinor_ = npucheck::ipc::NegotiateMinor(helloFrame.minor);
    // Hello 携带的 pid/uid 与 accept 时读到的 SO_PEERCRED 交叉比对。后者来自内核、
    // 无法伪造，是权威来源；前者只是对端的自我声明，两者必须一致。
    if (hello.pid != expectedCliPid_ || hello.uid != getuid()) {
        error = "client hello identity mismatch";
        return false;
    }

    npucheck::ipc::HelloPayload serverHello{};
    serverHello.pid = static_cast<uint32_t>(getpid());
    serverHello.uid = static_cast<uint32_t>(getuid());
    if (!SendSynchronous(
            npucheck::ipc::MessageType::SERVER_HELLO, npucheck::ipc::EncodeHello(serverHello), 0, handshakeDeadline_,
            error)) {
        return false;
    }

    npucheck::ipc::Frame configFrame{};
    if (!ReceiveChecked(configFrame, npucheck::ipc::MessageType::CONFIGURE, handshakeDeadline_, error)) {
        return false;
    }
    if (!npucheck::ipc::DecodeConfigure(configFrame.payload, configure, error)) {
        return false;
    }
    if (configure.filter.Enabled() && negotiatedMinor_ < configure.filter.RequiredMinor()) {
        error = "kernel filters require a newer protocol";
        return false;
    }
    return true;
}

bool UdsServer::StartAndHandshake(npucheck::ipc::ConfigureRequest& configure, std::string& error)
{
    if (!LoadEnvironment(error)) {
        return false;
    }
    return ConnectToCli(error) && ExchangeHandshake(configure, error);
}

bool UdsServer::SendSynchronous(
    npucheck::ipc::MessageType type, const std::vector<uint8_t>& payload, uint16_t flags,
    npucheck::ipc::DeadlineMs deadline, std::string& error)
{
    {
        std::lock_guard<std::mutex> sendLock(sendMutex_);
        npucheck::ipc::Frame frame{};
        frame.type = type;
        frame.minor = npucheck::ipc::PROTOCOL_MINOR;
        frame.flags = flags;
        frame.sessionId = sessionId_;
        frame.sequence = sendSequence_;
        frame.payload = payload;
        if (npucheck::ipc::SendFrame(clientFd_, frame, deadline, error) == npucheck::ipc::IoStatus::OK) {
            ++sendSequence_;
            return true;
        }
    }
    if (type != MessageType::LAUNCH_REPORT) {
        std::lock_guard<std::mutex> lock(queueMutex_);
        transportComplete_ = false;
    }
    return false;
}

bool UdsServer::SendReady(std::string& error)
{
    // payload 恒为空：Ready 只表达"会话就绪"。
    if (!SendSynchronous(npucheck::ipc::MessageType::READY, {}, 0, handshakeDeadline_, error)) {
        return false;
    }
    // The handshake deadline ends at Ready.
    StartPublisher();
    return true;
}

void UdsServer::StartPublisher()
{
    std::lock_guard<std::mutex> lock(queueMutex_);
    if (publisherStarted_) {
        return;
    }
    publisherStarted_ = true;
    publisher_ = std::thread(&UdsServer::PublisherLoop, this);
}

bool UdsServer::Publish(npucheck::ipc::MessageType type, const std::string& message)
{
    auto payload = npucheck::ipc::EncodeText(message);
    if (payload.empty() && !message.empty()) {
        std::lock_guard<std::mutex> lock(queueMutex_);
        ++droppedMessages_;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (clientFd_ < 0 || closing_ || !transportComplete_ || queue_.size() >= MAX_QUEUED_MESSAGES) {
            ++droppedMessages_;
            return false;
        }
        queue_.push_back({type, std::move(payload), {}, 0});
    }
    queueReady_.notify_one();
    return true;
}

uint64_t UdsServer::PublishLaunchReport(std::string report, uint16_t flags)
{
    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (clientFd_ < 0 || closing_ || !transportComplete_ ||
            report.size() > MAX_QUEUED_LAUNCH_REPORT_BYTES - queuedLaunchReportBytes_) {
            ASCTOOL_ERROR("failed to enqueue a checker report");
            return 0;
        }
        queue_.push_back({MessageType::LAUNCH_REPORT, {}, std::move(report), flags});
        ticket = ++queuedLaunchReportTicket_;
        queue_.back().launchReportTicket = ticket;
        queuedLaunchReportBytes_ += queue_.back().report.size();
    }
    queueReady_.notify_one();
    return ticket;
}

bool UdsServer::WaitForLaunchReportWrites(uint64_t ticket)
{
    std::unique_lock<std::mutex> lock(queueMutex_);
    launchReportWritten_.wait(
        lock, [this, ticket] { return launchReportWriteFailed_ || writtenLaunchReportTicket_ >= ticket; });
    return writtenLaunchReportTicket_ >= ticket;
}

void UdsServer::PublisherLoop()
{
    while (true) {
        QueuedMessage message{};
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueReady_.wait(lock, [this] { return closing_ || !queue_.empty(); });
            if (queue_.empty() && closing_) {
                return;
            }
            message = std::move(queue_.front());
            queue_.pop_front();
            queuedLaunchReportBytes_ -= message.report.size();
        }
        std::string error;
        const bool sent = message.type == MessageType::LAUNCH_REPORT ?
                              SendReport(message.type, message.report, message.finalFlags, error) :
                              SendSynchronous(message.type, message.payload, 0, NO_DEADLINE, error);
        if (sent && message.launchReportTicket != 0) {
            std::lock_guard<std::mutex> lock(queueMutex_);
            writtenLaunchReportTicket_ = message.launchReportTicket;
            launchReportWritten_.notify_all();
        }
        if (!sent) {
            ASCTOOL_ERROR("failed to write the report: %s", error.c_str());
            // A failed launch report can leave a partial segment at the receiver.
            // Stop publishing before sending any other launch on this connection.
            std::lock_guard<std::mutex> lock(queueMutex_);
            droppedMessages_ += static_cast<uint64_t>(std::count_if(queue_.begin(), queue_.end(), [](const auto& item) {
                return item.type != MessageType::LAUNCH_REPORT;
            }));
            queue_.clear();
            queuedLaunchReportBytes_ = 0;
            closing_ = true;
            launchReportWriteFailed_ = true;
            launchReportWritten_.notify_all();
            return;
        }
    }
}

void UdsServer::SendInitializationError(npucheck::ipc::ErrorDomain domain, uint16_t code, const std::string& message)
{
    if (clientFd_ < 0) {
        return;
    }
    std::string ignored;
    (void)SendSynchronous(
        npucheck::ipc::MessageType::ERROR, npucheck::ipc::EncodeError({domain, code, message}), 0, handshakeDeadline_,
        ignored);
}

void UdsServer::SendError(npucheck::ipc::ErrorDomain domain, uint16_t code, std::string_view message) noexcept
{
    try {
        if (clientFd_ < 0) {
            return;
        }
        // Error 与 Result 互斥：走到这里说明报告已经不可能完整交付，所以同样要先把实时
        // 诊断队列排空，避免 Error 之后还有孤零零的诊断帧继续流出去。
        StopPublisher();
        std::string ignored;
        (void)SendSynchronous(
            npucheck::ipc::MessageType::ERROR, npucheck::ipc::EncodeError({domain, code, std::string(message)}), 0,
            NO_DEADLINE, ignored);
    } catch (...) {
        return;
    }
}

bool UdsServer::SendSessionStats(const std::string& report, const ReportStatus& status, std::string& error)
{
    // The final bundle follows every queued launch report on the same connection.
    StopPublisher();
    uint32_t flags = 0u;
    if (status.hasErrors) {
        flags |= static_cast<uint32_t>(FLAG_HAS_ERRORS);
    }
    if (status.truncated) {
        flags |= static_cast<uint32_t>(FLAG_TRUNCATED);
    }
    if (!status.analysisComplete) {
        flags |= static_cast<uint32_t>(FLAG_ANALYSIS_INCOMPLETE);
        if (status.hasAnalysisNotice) {
            flags |= static_cast<uint32_t>(FLAG_ANALYSIS_NOTICE);
        }
    }
    if (status.instrumentationFailed) {
        flags |= static_cast<uint32_t>(FLAG_INSTRUMENTATION_FAILED);
    }
    if (status.summaryOnly) {
        flags |= static_cast<uint32_t>(FLAG_SUMMARY_ONLY);
    }
    if (status.filterEmpty) {
        flags |= static_cast<uint32_t>(FLAG_SESSION_FILTER_EMPTY);
    }
    if (status.filterFailed) {
        flags |= static_cast<uint32_t>(FLAG_SESSION_FILTER_FAILED);
    }
    if (status.reportDeliveryFailed) {
        flags |= static_cast<uint32_t>(FLAG_REPORT_DELIVERY_FAILED);
    }
    if (!status.kernelMatches.empty() &&
        !SendSynchronous(MessageType::KERNEL_MATCHES, status.kernelMatches, 0, NO_DEADLINE, error)) {
        return false;
    }
    return SendReport(MessageType::SESSION_STATS, report, static_cast<uint16_t>(flags), error);
}

bool UdsServer::SendReport(MessageType type, const std::string& report, uint16_t finalFlags, std::string& error)
{
    if (clientFd_ < 0) {
        error = "no client connection for the result";
        return false;
    }
    if (report.size() > MAX_RESULT_BYTES) {
        error = "result exceeds the maximum report size";
        return false;
    }
    const auto deadline = NO_DEADLINE;
    size_t offset = 0;
    while (true) {
        const size_t chunk = std::min(MAX_PAYLOAD_SIZE, report.size() - offset);
        const bool isLast = offset + chunk == report.size();
        const auto begin = report.begin() + static_cast<std::ptrdiff_t>(offset);
        const std::vector<uint8_t> payload(begin, begin + static_cast<std::ptrdiff_t>(chunk));
        if (!SendSynchronous(type, payload, isLast ? finalFlags : FLAG_MORE, deadline, error)) {
            return false;
        }
        if (isLast) {
            return true;
        }
        offset += chunk;
    }
}

void UdsServer::StopPublisher()
{
    bool shouldJoin = false;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        closing_ = true;
        // publisherStopped_ 在锁内翻转，保证线程句柄只被处置一次：本函数在退出路径上
        // 会被 SendSessionStats / SendError / Shutdown 依次调用，重复 join 同一个 thread 是 UB。
        shouldJoin = !publisherStopped_ && publisher_.joinable();
        publisherStopped_ = true;
    }
    queueReady_.notify_all();
    if (shouldJoin) {
        publisher_.join();
    }
}

void UdsServer::Shutdown()
{
    StopPublisher();
    CloseDescriptors();
}

void UdsServer::CloseDescriptors()
{
    if (clientFd_ >= 0) {
        (void)close(clientFd_);
        clientFd_ = -1;
    }
    // 抽象命名空间没有 socket 文件，关闭 fd 即由内核回收地址，无需 unlink。
}

uint64_t UdsServer::SessionId() const { return sessionId_; }

uint16_t UdsServer::NegotiatedMinor() const { return negotiatedMinor_; }

uint64_t UdsServer::DroppedMessages() const
{
    std::lock_guard<std::mutex> lock(queueMutex_);
    return droppedMessages_;
}

bool UdsServer::TransportComplete() const
{
    std::lock_guard<std::mutex> lock(queueMutex_);
    return transportComplete_;
}

} // namespace npucheck::ipc

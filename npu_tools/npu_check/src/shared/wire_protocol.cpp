/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "wire_protocol.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

namespace npucheck::ipc {
namespace {

// Minor 2 reserves the high bit of the tool field for a length-prefixed reason list.
constexpr uint32_t HAS_LAUNCH_REASONS = 0x8000U;
constexpr size_t MAX_LAUNCH_REASONS = 256;
constexpr size_t MAX_REASON_BYTES = 1024;
constexpr unsigned BITS_PER_WIRE_BYTE = 8;
constexpr uint8_t TIMEOUT_PRESENT = 1;
constexpr uint8_t FILTER_PRESENT = 2;
constexpr uint8_t NAME_PRESENT = 1;
constexpr uint8_t SKIP_PRESENT = 2;
constexpr uint8_t COUNT_PRESENT = 4;

class Encoder {
public:
    void PutU8(uint8_t value) { data_.push_back(value); }

    void PutU16(uint16_t value)
    {
        data_.push_back(static_cast<uint8_t>(value >> BITS_PER_WIRE_BYTE));
        data_.push_back(static_cast<uint8_t>(value));
    }

    void PutU32(uint32_t value)
    {
        for (size_t remaining = sizeof(value); remaining > 0; --remaining) {
            data_.push_back(static_cast<uint8_t>(value >> ((remaining - 1) * BITS_PER_WIRE_BYTE)));
        }
    }

    void PutU64(uint64_t value)
    {
        for (size_t remaining = sizeof(value); remaining > 0; --remaining) {
            data_.push_back(static_cast<uint8_t>(value >> ((remaining - 1) * BITS_PER_WIRE_BYTE)));
        }
    }

    bool PutString(const std::string& value)
    {
        if (value.size() > std::numeric_limits<uint32_t>::max()) {
            return false;
        }
        PutU32(static_cast<uint32_t>(value.size()));
        data_.insert(data_.end(), value.begin(), value.end());
        return true;
    }

    std::vector<uint8_t> Take() { return std::move(data_); }

private:
    std::vector<uint8_t> data_;
};

class Decoder {
public:
    Decoder(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    bool GetU8(uint8_t& value)
    {
        if (!Need(1)) {
            return false;
        }
        value = data_[offset_++];
        return true;
    }

    bool GetU16(uint16_t& value)
    {
        if (!Need(sizeof(value))) {
            return false;
        }
        value = static_cast<uint16_t>(
            (static_cast<uint32_t>(data_[offset_]) << BITS_PER_WIRE_BYTE) | static_cast<uint32_t>(data_[offset_ + 1]));
        offset_ += sizeof(value);
        return true;
    }

    bool GetU32(uint32_t& value)
    {
        if (!Need(sizeof(value))) {
            return false;
        }
        uint32_t result = 0;
        for (size_t i = 0; i < sizeof(value); ++i) {
            result = (result << BITS_PER_WIRE_BYTE) | data_[offset_ + i];
        }
        offset_ += sizeof(value);
        value = result;
        return true;
    }

    bool GetU64(uint64_t& value)
    {
        if (!Need(sizeof(value))) {
            return false;
        }
        uint64_t result = 0;
        for (size_t i = 0; i < sizeof(value); ++i) {
            result = (result << BITS_PER_WIRE_BYTE) | data_[offset_ + i];
        }
        offset_ += sizeof(value);
        value = result;
        return true;
    }

    bool GetString(std::string& value, size_t maxSize)
    {
        uint32_t length = 0;
        if (!GetU32(length) || length > maxSize || !Need(length)) {
            return false;
        }
        value.assign(data_ + offset_, data_ + offset_ + length);
        offset_ += length;
        return true;
    }

    bool Done() const { return offset_ == size_; }
    size_t Offset() const { return offset_; }

private:
    bool Need(size_t bytes) const { return bytes <= size_ - offset_; }

    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t offset_ = 0;
};

bool Fail(std::string& error, const char* message)
{
    error = message;
    return false;
}

// 本实现认识的 must-understand 类型（最高位为 0 的那些）。收到不在此列的
// must-understand 类型必须判为协议错误，而不是跳过。
bool IsKnownMustUnderstandType(uint16_t type)
{
    switch (static_cast<MessageType>(type)) {
        case MessageType::CLIENT_HELLO:
        case MessageType::SERVER_HELLO:
        case MessageType::CONFIGURE:
        case MessageType::READY:
        case MessageType::RESULT:
        case MessageType::ERROR:
            return true;
        case MessageType::DIAGNOSTIC_STREAM:
        case MessageType::LAUNCH_REPORT:
        case MessageType::SESSION_STATS:
        case MessageType::KERNEL_MATCHES:
            // 归 must-ignore 区间管，走不到这里。
            return false;
    }
    return false;
}

} // namespace

std::vector<uint8_t> EncodeFrame(const Frame& frame)
{
    if (frame.payload.size() > MAX_PAYLOAD_SIZE) {
        return {};
    }
    // 帧头布局（偏移 / 字段 / 宽度）：
    //   0  magic        u32     4  major  u16     6  minor u16
    //   8  type         u16    10  flags  u16
    //  12  length       u32   —— 整帧字节数 = WIRE_HEADER_SIZE + payload_size
    //  16  payload_size u32
    //  20  session_id   u64    28  sequence u64    36  payload
    //
    // 注意 session_id 落在偏移 20、sequence 落在 28，都不在 8 字节边界上。这对线路格式
    // 没有影响（各字段连续写入、不含 padding），但实现必须逐字段读写，不得把帧头映射成
    // C 结构体再 memcpy。
    Encoder encoder;
    encoder.PutU32(PROTOCOL_MAGIC);
    encoder.PutU16(PROTOCOL_MAJOR);
    encoder.PutU16(frame.minor);
    encoder.PutU16(static_cast<uint16_t>(frame.type));
    encoder.PutU16(frame.flags);
    encoder.PutU32(static_cast<uint32_t>(WIRE_HEADER_SIZE + frame.payload.size()));
    encoder.PutU32(static_cast<uint32_t>(frame.payload.size()));
    encoder.PutU64(frame.sessionId);
    encoder.PutU64(frame.sequence);
    auto output = encoder.Take();
    output.insert(output.end(), frame.payload.begin(), frame.payload.end());
    return output;
}

bool DecodeFrame(const uint8_t* data, size_t size, Frame& frame, std::string& error)
{
    if (data == nullptr || size < WIRE_HEADER_SIZE) {
        return Fail(error, "short frame header");
    }
    Decoder decoder(data, WIRE_HEADER_SIZE);
    uint32_t magic = 0;
    uint16_t major = 0;
    uint16_t minor = 0;
    uint16_t type = 0;
    uint16_t flags = 0;
    uint32_t length = 0;
    uint32_t payloadSize = 0;
    uint64_t sessionId = 0;
    uint64_t sequence = 0;
    if (!decoder.GetU32(magic) || !decoder.GetU16(major) || !decoder.GetU16(minor) || !decoder.GetU16(type) ||
        !decoder.GetU16(flags) || !decoder.GetU32(length) || !decoder.GetU32(payloadSize) ||
        !decoder.GetU64(sessionId) || !decoder.GetU64(sequence)) {
        return Fail(error, "malformed frame header");
    }
    if (magic != PROTOCOL_MAGIC) {
        return Fail(error, "invalid protocol magic");
    }
    if (major != PROTOCOL_MAJOR) {
        return Fail(error, "incompatible protocol major version");
    }
    // minor 不参与拒绝判定：同一 major 下帧头格式稳定，收到比自己高的 minor 只说明对端
    // 更新，不说明这一帧无法解析。原样带回给上层去 NegotiateMinor，高位 minor 新增的
    // 消息类型和标志位分别由 must-ignore 规则兜住。
    // 曾经这里是 `minor > PROTOCOL_MINOR 即拒绝`，那会让新版本永远连不上旧版本。
    // length 与 payload_size 表达的是同一信息（相差常数 WIRE_HEADER_SIZE），任何一侧编码
    // 出错都会让它们矛盾，因此必须强制交叉校验。三条都在分配 payload 缓冲区之前执行。
    if (payloadSize > MAX_PAYLOAD_SIZE) {
        return Fail(error, "invalid frame payload size");
    }
    if (length != WIRE_HEADER_SIZE + payloadSize) {
        return Fail(error, "frame length does not match payload size");
    }
    // SOCK_SEQPACKET 保留消息边界，length 必然等于收到的数据报长度；不等说明对端实现
    // 有 bug，或者这根本不是一个完整的帧。
    if (size != length) {
        return Fail(error, "frame length does not match the received datagram");
    }
    // bit 4-7 是 must-understand 的保留位，非零即协议错误。bit 8-15 是 must-ignore 的
    // 保留位，这里不做任何校验，原样交给上层忽略。
    if ((flags & FLAGS_RESERVED_MUST_UNDERSTAND) != 0) {
        return Fail(error, "reserved must-understand flag bits are set");
    }
    // 未知类型的处理取决于最高位：must-understand 直接拒绝，must-ignore 照常解出来，
    // 由上层跳过。这样 minor 版本才可能在不破坏旧实现的前提下新增消息。
    if (!IsMustIgnoreType(type) && !IsKnownMustUnderstandType(type)) {
        return Fail(error, "unknown message type");
    }
    frame.type = static_cast<MessageType>(type);
    frame.flags = flags;
    frame.minor = minor;
    frame.sessionId = sessionId;
    frame.sequence = sequence;
    frame.payload.assign(data + WIRE_HEADER_SIZE, data + size);
    return true;
}

std::vector<uint8_t> EncodeHello(const HelloPayload& hello)
{
    // 固定 8 字节：pid u32 + uid u32。
    Encoder encoder;
    encoder.PutU32(hello.pid);
    encoder.PutU32(hello.uid);
    return encoder.Take();
}

bool DecodeHello(const std::vector<uint8_t>& payload, HelloPayload& hello, std::string& error)
{
    Decoder decoder(payload.data(), payload.size());
    // Done() 保证解码结束位置恰好等于 payload_size，不允许尾随字节。
    if (!decoder.GetU32(hello.pid) || !decoder.GetU32(hello.uid) || !decoder.Done()) {
        return Fail(error, "malformed hello payload");
    }
    return true;
}

std::vector<uint8_t> EncodeConfigure(const ConfigureRequest& request)
{
    // 布局：global_flags u16 / tool_count u16 / tool_ids u16[tool_count]
    if (request.tools.size() > std::numeric_limits<uint16_t>::max()) {
        return {};
    }
    Encoder encoder;
    encoder.PutU16(request.globalFlags);
    encoder.PutU16(static_cast<uint16_t>(request.tools.size()));
    for (const auto toolId : request.tools) {
        encoder.PutU16(static_cast<uint16_t>(toolId));
    }
    const auto& filter = request.filter;
    if (request.opExecuteTimeoutSec || filter.Enabled()) {
        encoder.PutU8((request.opExecuteTimeoutSec ? TIMEOUT_PRESENT : 0) | (filter.Enabled() ? FILTER_PRESENT : 0));
    }
    if (request.opExecuteTimeoutSec) {
        encoder.PutU32(*request.opExecuteTimeoutSec);
    }
    if (filter.Enabled()) {
        encoder.PutU8(
            (filter.name ? NAME_PRESENT : 0) | (filter.skip ? SKIP_PRESENT : 0) | (filter.count ? COUNT_PRESENT : 0));
        if (filter.name && !encoder.PutString(*filter.name)) {
            return {};
        }
        if (filter.skip) {
            encoder.PutU64(*filter.skip);
        }
        if (filter.count) {
            encoder.PutU64(*filter.count);
        }
    }
    auto payload = encoder.Take();
    return payload.size() <= MAX_PAYLOAD_SIZE ? payload : std::vector<uint8_t>{};
}

bool DecodeConfigure(const std::vector<uint8_t>& payload, ConfigureRequest& request, std::string& error)
{
    Decoder decoder(payload.data(), payload.size());
    uint16_t toolCount = 0;
    if (!decoder.GetU16(request.globalFlags) || !decoder.GetU16(toolCount)) {
        return Fail(error, "malformed configure header");
    }
    if (request.globalFlags != 0) {
        return Fail(error, "unsupported configure global flags");
    }
    request.tools.clear();
    request.opExecuteTimeoutSec.reset();
    request.filter = {};
    request.tools.reserve(toolCount);

    bool hasPreviousTool = false;
    uint16_t previousToolId = 0;
    for (uint16_t toolIndex = 0; toolIndex < toolCount; ++toolIndex) {
        uint16_t toolId = 0;
        if (!decoder.GetU16(toolId)) {
            return Fail(error, "malformed tool entry");
        }
        if (hasPreviousTool && toolId <= previousToolId) {
            return Fail(error, "configure tools are not sorted or contain duplicates");
        }
        if (!IsKnownTool(toolId)) {
            return Fail(error, "unknown tool id in configure");
        }
        hasPreviousTool = true;
        previousToolId = toolId;

        request.tools.push_back(static_cast<ToolId>(toolId));
    }
    if (decoder.Done()) {
        return true;
    }
    uint8_t extensions = 0;
    if (!decoder.GetU8(extensions) || !extensions || (extensions & ~(TIMEOUT_PRESENT | FILTER_PRESENT))) {
        return Fail(error, "invalid configure extensions");
    }
    if (extensions & TIMEOUT_PRESENT) {
        uint32_t timeoutSec = 0;
        if (!decoder.GetU32(timeoutSec)) {
            return Fail(error, "malformed op execute timeout");
        }
        if (timeoutSec == 0) {
            return Fail(error, "op execute timeout must be greater than zero");
        }
        request.opExecuteTimeoutSec = timeoutSec;
    }
    if (extensions & FILTER_PRESENT) {
        uint8_t fields = 0;
        auto& filter = request.filter;
        if (!decoder.GetU8(fields) || !fields || (fields & ~(NAME_PRESENT | SKIP_PRESENT | COUNT_PRESENT))) {
            return Fail(error, "invalid kernel filter fields");
        }
        if ((fields & NAME_PRESENT) &&
            (!decoder.GetString(filter.name.emplace(), MAX_PAYLOAD_SIZE) || filter.name->empty() ||
             *filter.name == "regex:" || filter.name->find('\0') != std::string::npos ||
             (filter.HasList() && SplitKernelNames(*filter.name).empty()))) {
            return Fail(error, "invalid kernel name");
        }
        if ((fields & SKIP_PRESENT) && !decoder.GetU64(filter.skip.emplace())) {
            return Fail(error, "invalid launch skip");
        }
        if ((fields & COUNT_PRESENT) && (!decoder.GetU64(filter.count.emplace()) || *filter.count == 0)) {
            return Fail(error, "invalid launch count");
        }
    }
    return decoder.Done() || Fail(error, "unexpected configure trailing bytes");
}

std::vector<uint8_t> EncodeError(const ErrorPayload& payload)
{
    // 布局：domain u16 / code u16 / message_size u16 / reserved u16 / message[message_size]
    //
    // 超长文案截断而不是整体失败：Error 本身就是"出事了"的通道，若因为文案太长而编不出
    // 帧，对端就只剩连接关闭可看，反而丢掉了最需要的那点信息。
    const size_t messageSize = std::min(payload.message.size(), MAX_ERROR_MESSAGE_SIZE);
    Encoder encoder;
    encoder.PutU16(static_cast<uint16_t>(payload.domain));
    encoder.PutU16(payload.code);
    encoder.PutU16(static_cast<uint16_t>(messageSize));
    encoder.PutU16(0); // reserved
    auto bytes = encoder.Take();
    bytes.insert(
        bytes.end(), payload.message.begin(), payload.message.begin() + static_cast<std::ptrdiff_t>(messageSize));
    return bytes;
}

bool DecodeError(const std::vector<uint8_t>& payload, ErrorPayload& decoded, std::string& error)
{
    Decoder decoder(payload.data(), payload.size());
    uint16_t domain = 0;
    uint16_t code = 0;
    uint16_t messageSize = 0;
    uint16_t reserved = 0;
    if (!decoder.GetU16(domain) || !decoder.GetU16(code) || !decoder.GetU16(messageSize) || !decoder.GetU16(reserved)) {
        return Fail(error, "short error payload");
    }
    if (reserved != 0) {
        return Fail(error, "reserved error field is not zero");
    }
    if (messageSize > MAX_ERROR_MESSAGE_SIZE) {
        return Fail(error, "error message exceeds the maximum size");
    }
    // 8 字节头之后必须恰好剩 message_size 字节，不允许尾随数据。
    if (payload.size() != ERROR_HEADER_SIZE + messageSize) {
        return Fail(error, "error payload length does not match the declared message size");
    }
    if (domain < static_cast<uint16_t>(ErrorDomain::INJECTION) ||
        domain > static_cast<uint16_t>(ErrorDomain::INTERNAL)) {
        return Fail(error, "unknown error domain");
    }
    decoded.domain = static_cast<ErrorDomain>(domain);
    decoded.code = code;
    decoded.message.assign(payload.begin() + static_cast<std::ptrdiff_t>(ERROR_HEADER_SIZE), payload.end());
    return true;
}

std::string EncodeLaunchReport(const LaunchReport& report)
{
    Encoder encoder;
    encoder.PutU64(report.launchId);
    const auto tool = static_cast<uint32_t>(report.tool);
    const auto& reasons = report.incompleteReasons;
    if (reasons.size() > MAX_LAUNCH_REASONS) {
        return {};
    }
    const uint32_t encodedTool = reasons.empty() ? tool : (tool | HAS_LAUNCH_REASONS);
    encoder.PutU16(static_cast<uint16_t>(encodedTool));
    encoder.PutU64(report.counts.errors);
    encoder.PutU64(report.counts.warnings);
    encoder.PutU64(report.counts.infos);
    encoder.PutU64(report.counts.leaks);
    encoder.PutU64(report.counts.unused);
    encoder.PutU64(report.counts.hazards);
    encoder.PutU64(report.counts.deadlocks);
    if (!reasons.empty()) {
        encoder.PutU16(static_cast<uint16_t>(reasons.size()));
        for (const auto& reason : reasons) {
            if (reason.empty() || reason.size() > MAX_REASON_BYTES || !encoder.PutString(reason)) {
                return {};
            }
        }
    }
    const auto header = encoder.Take();
    std::string payload(header.begin(), header.end());
    payload += report.diagnostics;
    return payload;
}

bool DecodeLaunchReport(std::string_view bytes, LaunchReport& report)
{
    const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
    Decoder decoder(data, bytes.size());
    uint16_t encodedTool = 0;
    auto& counts = report.counts;
    if (!decoder.GetU64(report.launchId) || !decoder.GetU16(encodedTool) || !decoder.GetU64(counts.errors) ||
        !decoder.GetU64(counts.warnings) || !decoder.GetU64(counts.infos) || !decoder.GetU64(counts.leaks) ||
        !decoder.GetU64(counts.unused) || !decoder.GetU64(counts.hazards) || !decoder.GetU64(counts.deadlocks)) {
        return false;
    }
    report.incompleteReasons.clear();
    uint32_t tool = encodedTool;
    if ((tool & HAS_LAUNCH_REASONS) != 0U) {
        tool ^= HAS_LAUNCH_REASONS;
        uint16_t count = 0;
        if (!decoder.GetU16(count) || count == 0 || count > MAX_LAUNCH_REASONS) {
            return false;
        }
        for (uint16_t i = 0; i < count; ++i) {
            std::string reason;
            if (!decoder.GetString(reason, MAX_REASON_BYTES) || reason.empty()) {
                return false;
            }
            report.incompleteReasons.insert(std::move(reason));
        }
    }
    report.tool = static_cast<ReportTool>(tool);
    report.diagnostics.assign(bytes.substr(decoder.Offset()));
    return true;
}

void ApplyInitcheckOrderUncertainty(LaunchReport& report)
{
    if (report.tool != ReportTool::INITCHECK || report.counts.errors == 0) {
        return;
    }
    report.counts.warnings += report.counts.errors;
    report.counts.errors = 0;
    constexpr std::string_view error = "========= ERROR:[INITCHECK]";
    constexpr std::string_view warning = "========= WARNING:[INITCHECK]";
    size_t pos = report.diagnostics.find(error);
    while (pos != std::string::npos) {
        if (pos == 0 || std::char_traits<char>::eq(report.diagnostics[pos - 1], '\n')) {
            report.diagnostics.replace(pos, error.size(), warning);
        }
        pos = report.diagnostics.find(error, pos + warning.size());
    }
}

std::vector<uint8_t> EncodeText(const std::string& text)
{
    if (text.size() > MAX_PAYLOAD_SIZE) {
        return {};
    }
    return std::vector<uint8_t>(text.begin(), text.end());
}

bool DecodeText(const std::vector<uint8_t>& payload, std::string& text, std::string& error)
{
    for (uint8_t value : payload) {
        if (value == 0) {
            return Fail(error, "text payload contains NUL");
        }
    }
    text.assign(payload.begin(), payload.end());
    return true;
}

const char* MessageTypeName(MessageType type)
{
    switch (type) {
        case MessageType::CLIENT_HELLO:
            return "CLIENT_HELLO";
        case MessageType::SERVER_HELLO:
            return "SERVER_HELLO";
        case MessageType::CONFIGURE:
            return "CONFIGURE";
        case MessageType::READY:
            return "READY";
        case MessageType::RESULT:
            return "RESULT";
        case MessageType::SESSION_STATS:
            return "SESSION_STATS";
        case MessageType::KERNEL_MATCHES:
            return "KERNEL_MATCHES";
        case MessageType::ERROR:
            return "ERROR";
        case MessageType::DIAGNOSTIC_STREAM:
            return "DIAGNOSTIC";
        case MessageType::LAUNCH_REPORT:
            return "LAUNCH_REPORT";
    }
    return "UNKNOWN";
}

// ---------------------------------------------------------------------------
// 选项注册表
// ---------------------------------------------------------------------------

const char* ToolName(ToolId id)
{
    switch (id) {
        case ToolId::MEMCHECK:
            return "memcheck";
        case ToolId::SYNCCHECK:
            return "synccheck";
        case ToolId::INITCHECK:
            return "initcheck";
        case ToolId::RACECHECK:
            return "racecheck";
    }
    return "unknown";
}

bool LookupTool(const std::string& name, ToolId& id)
{
    if (name == "memcheck") {
        id = ToolId::MEMCHECK;
        return true;
    }
    if (name == "synccheck") {
        id = ToolId::SYNCCHECK;
        return true;
    }
    if (name == "initcheck") {
        id = ToolId::INITCHECK;
        return true;
    }
    if (name == "racecheck") {
        id = ToolId::RACECHECK;
        return true;
    }
    return false;
}

bool IsKnownTool(uint16_t toolId)
{
    const auto tool = static_cast<ToolId>(toolId);
    return tool == ToolId::MEMCHECK || tool == ToolId::SYNCCHECK || tool == ToolId::INITCHECK ||
           tool == ToolId::RACECHECK;
}

} // namespace npucheck::ipc

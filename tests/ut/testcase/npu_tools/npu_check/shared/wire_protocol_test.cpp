// Copyright (c) 2025 Huawei Technologies Co., Ltd.
// This program is free software, you can redistribute it and/or modify it under the terms and conditions of
// CANN Open Software License Agreement Version 2.0 (the "License").
// Please refer to the License for details. You may not use this file except in compliance with the License.
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
// INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
// See LICENSE in the root of the software repository for the full text of the License.

#include "wire_protocol.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace npucheck::ipc {
namespace {

ConfigureRequest SampleConfigure()
{
    ConfigureRequest request;
    request.tools = {ToolId::MEMCHECK, ToolId::SYNCCHECK, ToolId::INITCHECK};
    return request;
}

TEST(WireProtocolTest, FilterCoexistsWithTimeoutAndRejectsMalformedFields)
{
    auto request = SampleConfigure();
    request.opExecuteTimeoutSec = 5;
    request.filter = {"regex:^vector", 0, UINT64_MAX};
    auto bytes = EncodeConfigure(request);
    ConfigureRequest decoded;
    std::string error;
    ASSERT_TRUE(DecodeConfigure(bytes, decoded, error)) << error;
    EXPECT_EQ(decoded.filter.name, request.filter.name);
    EXPECT_EQ(decoded.filter.skip, 0U);
    EXPECT_EQ(decoded.filter.count, UINT64_MAX);
    EXPECT_EQ(decoded.opExecuteTimeoutSec, 5U);
    bytes.pop_back();
    EXPECT_FALSE(DecodeConfigure(bytes, decoded, error));
    request.filter = {{}, 0, {}};
    bytes = EncodeConfigure(request);
    bytes[bytes.size() - sizeof(uint64_t) - 1] |= 0x80;
    EXPECT_FALSE(DecodeConfigure(bytes, decoded, error));
    ASSERT_TRUE(DecodeConfigure(EncodeConfigure(SampleConfigure()), decoded, error));
    EXPECT_FALSE(decoded.filter.Enabled());
}

TEST(WireProtocolTest, RoundTripsHelloAndToolConfiguration)
{
    HelloPayload hello{};
    hello.pid = 123;
    hello.uid = 456;
    HelloPayload decodedHello{};
    std::string error;
    // Hello 固定 8 字节，不再携带 nonce。
    EXPECT_EQ(EncodeHello(hello).size(), 8U);
    ASSERT_TRUE(DecodeHello(EncodeHello(hello), decodedHello, error)) << error;
    EXPECT_EQ(decodedHello.pid, hello.pid);
    EXPECT_EQ(decodedHello.uid, hello.uid);

    // 尾随字节必须被拒绝：解码结束位置要恰好等于 payload_size。
    auto trailing = EncodeHello(hello);
    trailing.push_back(0);
    HelloPayload ignored{};
    EXPECT_FALSE(DecodeHello(trailing, ignored, error));

    const ConfigureRequest request = SampleConfigure();
    const std::vector<uint8_t> expected{0x00, 0x00, 0x00, 0x03, 0x00, 0x01, 0x00, 0x02, 0x00, 0x03};
    EXPECT_EQ(EncodeConfigure(request), expected);

    ConfigureRequest decoded{};
    ASSERT_TRUE(DecodeConfigure(expected, decoded, error)) << error;
    EXPECT_EQ(decoded.tools, request.tools);
    EXPECT_EQ(decoded.globalFlags, 0U);
    EXPECT_FALSE(decoded.opExecuteTimeoutSec.has_value());
}

TEST(WireProtocolTest, RoundTripsOperatorExecutionTimeoutInSeconds)
{
    ConfigureRequest request = SampleConfigure();
    request.opExecuteTimeoutSec = 5;
    ConfigureRequest decoded{};
    std::string error;
    ASSERT_TRUE(DecodeConfigure(EncodeConfigure(request), decoded, error)) << error;
    EXPECT_EQ(decoded.tools, request.tools);
    ASSERT_TRUE(decoded.opExecuteTimeoutSec.has_value());
    EXPECT_EQ(*decoded.opExecuteTimeoutSec, 5U);
}

TEST(WireProtocolTest, RejectsZeroOperatorExecutionTimeout)
{
    ConfigureRequest request = SampleConfigure();
    request.opExecuteTimeoutSec = 0;
    ConfigureRequest decoded{};
    std::string error;
    EXPECT_FALSE(DecodeConfigure(EncodeConfigure(request), decoded, error));
}

TEST(WireProtocolTest, ResolvesInitcheckToolNameWithoutChangingExistingIds)
{
    EXPECT_EQ(static_cast<uint16_t>(ToolId::MEMCHECK), 1U);
    EXPECT_EQ(static_cast<uint16_t>(ToolId::SYNCCHECK), 2U);
    EXPECT_EQ(static_cast<uint16_t>(ToolId::INITCHECK), 3U);
    EXPECT_STREQ(ToolName(ToolId::INITCHECK), "initcheck");
    ToolId id = ToolId::MEMCHECK;
    ASSERT_TRUE(LookupTool("initcheck", id));
    EXPECT_EQ(id, ToolId::INITCHECK);
}

TEST(WireProtocolTest, ResolvesOnlyRacecheckWithStableId)
{
    const auto racecheck = ToolId::RACECHECK;
    EXPECT_EQ(static_cast<uint16_t>(racecheck), 4U);
    EXPECT_STREQ(ToolName(racecheck), "racecheck");
    EXPECT_TRUE(IsKnownTool(4));
    ToolId id = ToolId::MEMCHECK;
    ASSERT_TRUE(LookupTool("racecheck", id));
    EXPECT_EQ(id, racecheck);
    EXPECT_FALSE(LookupTool("race-check", id));
    EXPECT_FALSE(IsKnownTool(5));
}

TEST(WireProtocolTest, RoundTripsRacecheckAloneAndWithExistingTools)
{
    ConfigureRequest request;
    request.tools = {ToolId::RACECHECK};
    ConfigureRequest decoded;
    std::string error;
    ASSERT_TRUE(DecodeConfigure(EncodeConfigure(request), decoded, error)) << error;
    EXPECT_EQ(decoded.tools, request.tools);

    request = SampleConfigure();
    request.tools.push_back(ToolId::RACECHECK);
    ASSERT_TRUE(DecodeConfigure(EncodeConfigure(request), decoded, error)) << error;
    EXPECT_EQ(decoded.tools, request.tools);
}

TEST(WireProtocolTest, RejectsUnsortedOrDuplicateTools)
{
    ConfigureRequest request;
    ConfigureRequest decoded;
    std::string error;
    request.tools = {ToolId::RACECHECK, ToolId::MEMCHECK};
    EXPECT_FALSE(DecodeConfigure(EncodeConfigure(request), decoded, error));
    request.tools = {ToolId::RACECHECK, ToolId::RACECHECK};
    EXPECT_FALSE(DecodeConfigure(EncodeConfigure(request), decoded, error));
}

TEST(WireProtocolTest, RejectsInvalidConfigureContent)
{
    ConfigureRequest decoded{};
    std::string error;

    // global_flags 非 0。
    auto flagged = EncodeConfigure(SampleConfigure());
    flagged[1] = 1;
    EXPECT_FALSE(DecodeConfigure(flagged, decoded, error));

    // 未知 tool_id。
    ConfigureRequest unknownTool;
    unknownTool.tools = {static_cast<ToolId>(0x0fff)};
    EXPECT_FALSE(DecodeConfigure(EncodeConfigure(unknownTool), decoded, error));

    // 尾随字节。
    auto trailing = EncodeConfigure(SampleConfigure());
    trailing.push_back(0);
    EXPECT_FALSE(DecodeConfigure(trailing, decoded, error));
}

TEST(WireProtocolTest, PreservesBigEndianWireRepresentation)
{
    Frame frame{};
    frame.type = MessageType::RESULT;
    frame.flags = FLAG_HAS_ERRORS;
    frame.sessionId = 0x0123456789abcdefULL;
    frame.sequence = 0xfedcba9876543210ULL;
    frame.payload = {0x80, 0xff};
    const std::vector<uint8_t> expected = {0x4e, 0x53, 0x41, 0x4e, 0x00, 0x01, 0x00, 0x00, 0x00, 0x05, 0x00, 0x02, 0x00,
                                           0x00, 0x00, 0x26, 0x00, 0x00, 0x00, 0x02, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab,
                                           0xcd, 0xef, 0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10, 0x80, 0xff};
    EXPECT_EQ(EncodeFrame(frame), expected);
    Frame decoded{};
    std::string error;
    ASSERT_TRUE(DecodeFrame(expected.data(), expected.size(), decoded, error)) << error;
    EXPECT_EQ(decoded.flags, frame.flags);
    EXPECT_EQ(decoded.sessionId, frame.sessionId);
    EXPECT_EQ(decoded.sequence, frame.sequence);
    EXPECT_EQ(decoded.payload, frame.payload);
}

TEST(WireProtocolTest, RoundTripsFrame)
{
    Frame frame{};
    frame.type = MessageType::CONFIGURE;
    frame.flags = 3;
    frame.sessionId = 0x1020304050607080ULL;
    frame.sequence = 9;
    frame.payload = EncodeConfigure(SampleConfigure());

    const auto bytes = EncodeFrame(frame);
    Frame decoded{};
    std::string error;
    ASSERT_TRUE(DecodeFrame(bytes.data(), bytes.size(), decoded, error)) << error;
    EXPECT_EQ(decoded.type, frame.type);
    EXPECT_EQ(decoded.flags, frame.flags);
    EXPECT_EQ(decoded.sessionId, frame.sessionId);
    EXPECT_EQ(decoded.sequence, frame.sequence);
    EXPECT_EQ(decoded.payload, frame.payload);
}

TEST(WireProtocolTest, RejectsMalformedFramesAndText)
{
    Frame frame{};
    frame.type = MessageType::CONFIGURE;
    frame.sessionId = 1;
    frame.sequence = 1;
    const auto bytes = EncodeFrame(frame);
    Frame decoded{};
    std::string error;

    EXPECT_FALSE(DecodeFrame(bytes.data(), WIRE_HEADER_SIZE - 1, decoded, error));
    auto corrupt = bytes;
    corrupt[0] = 0;
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));
    // major 不匹配即拒绝（偏移 4）。
    corrupt = bytes;
    corrupt[4] = 0;
    corrupt[5] = 2;
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));
    corrupt = bytes;
    corrupt.push_back(0);
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));

    std::string text;
    ASSERT_TRUE(DecodeText(EncodeText("hello"), text, error)) << error;
    EXPECT_EQ(text, "hello");
    const std::vector<uint8_t> invalidText{'a', 0, 'b'};
    EXPECT_FALSE(DecodeText(invalidText, text, error));
}

// 帧头偏移常量，与 EncodeFrame 的布局一一对应。
constexpr size_t OFFSET_TYPE = 8;
constexpr size_t OFFSET_FLAGS = 10;
constexpr size_t OFFSET_LENGTH = 12;
constexpr size_t OFFSET_PAYLOAD_SIZE = 16;

void PutU16At(std::vector<uint8_t>& bytes, size_t offset, uint16_t value)
{
    bytes[offset] = static_cast<uint8_t>(value >> 8);
    bytes[offset + 1] = static_cast<uint8_t>(value & 0xffu);
}

void PutU32At(std::vector<uint8_t>& bytes, size_t offset, uint32_t value)
{
    for (size_t index = 0; index < 4; ++index) {
        bytes[offset + index] = static_cast<uint8_t>(value >> ((3 - index) * 8));
    }
}

std::vector<uint8_t> SampleFrame()
{
    Frame frame{};
    frame.type = MessageType::READY;
    frame.sessionId = 42;
    frame.sequence = 7;
    frame.payload = EncodeText("payload");
    return EncodeFrame(frame);
}

TEST(WireProtocolTest, HeaderIs36BytesAndCarriesLength)
{
    EXPECT_EQ(WIRE_HEADER_SIZE, 36U);
    const auto bytes = SampleFrame();
    Frame decoded{};
    std::string error;
    ASSERT_TRUE(DecodeFrame(bytes.data(), bytes.size(), decoded, error)) << error;
    // length 必须等于整帧长度，也就是 36 + payload_size。
    const size_t payloadSize = bytes.size() - WIRE_HEADER_SIZE;
    uint32_t length = 0;
    for (size_t index = 0; index < 4; ++index) {
        length = (length << 8) | bytes[OFFSET_LENGTH + index];
    }
    EXPECT_EQ(length, WIRE_HEADER_SIZE + payloadSize);
}

TEST(WireProtocolTest, RejectsInconsistentLength)
{
    std::string error;
    Frame decoded{};

    // length 与 payload_size 对不上。
    auto corrupt = SampleFrame();
    PutU32At(corrupt, OFFSET_LENGTH, static_cast<uint32_t>(corrupt.size() + 1));
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));

    // length 与实际收到的数据报长度对不上（两者都改，绕过上一条校验）。
    corrupt = SampleFrame();
    const uint32_t shorter = static_cast<uint32_t>(corrupt.size() - 1);
    PutU32At(corrupt, OFFSET_LENGTH, shorter);
    PutU32At(corrupt, OFFSET_PAYLOAD_SIZE, static_cast<uint32_t>(shorter - WIRE_HEADER_SIZE));
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));
}

TEST(WireProtocolTest, RejectsReservedMustUnderstandFlags)
{
    std::string error;
    Frame decoded{};

    // bit 3-7 任一置位即协议错误。
    auto corrupt = SampleFrame();
    PutU16At(corrupt, OFFSET_FLAGS, static_cast<uint16_t>(0x0010u));
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));
    corrupt = SampleFrame();
    PutU16At(corrupt, OFFSET_FLAGS, static_cast<uint16_t>(0x0080u));
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));

    // bit 8-15 是 must-ignore 的保留位，必须被忽略而不是报错。
    corrupt = SampleFrame();
    PutU16At(corrupt, OFFSET_FLAGS, static_cast<uint16_t>(FLAG_HAS_ERRORS | 0x0100u));
    ASSERT_TRUE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error)) << error;
    EXPECT_NE(decoded.flags & FLAG_HAS_ERRORS, 0);
}

// 收到比自己高的 minor 不是错误：同一 major 下帧头格式稳定，拒绝会让新版本永远
// 连不上旧版本。解码必须成功，并把对端 minor 原样带回给上层协商。
TEST(WireProtocolTest, RoundTripsErrorPayload)
{
    ErrorPayload payload{};
    payload.domain = ErrorDomain::CONFIGURATION;
    payload.code = error_code::CONFIGURE_MALFORMED;
    payload.message = "unsorted tool_id";

    const auto bytes = EncodeError(payload);
    ASSERT_EQ(bytes.size(), ERROR_HEADER_SIZE + payload.message.size());

    ErrorPayload decoded{};
    std::string error;
    ASSERT_TRUE(DecodeError(bytes, decoded, error)) << error;
    EXPECT_EQ(decoded.domain, ErrorDomain::CONFIGURATION);
    EXPECT_EQ(decoded.code, error_code::CONFIGURE_MALFORMED);
    EXPECT_EQ(decoded.message, "unsorted tool_id");
}

TEST(WireProtocolTest, RejectsMalformedErrorPayload)
{
    ErrorPayload decoded{};
    std::string error;

    // 短于 8 字节的固定头。
    EXPECT_FALSE(DecodeError(std::vector<uint8_t>(4, 0), decoded, error));

    auto valid = EncodeError({ErrorDomain::PROTOCOL, error_code::FRAME_REJECTED, "bad sequence"});
    // reserved 非零。
    auto reservedSet = valid;
    reservedSet[7] = 1;
    EXPECT_FALSE(DecodeError(reservedSet, decoded, error));

    // 声明长度与实际尾随字节不符。
    auto trailing = valid;
    trailing.push_back('x');
    EXPECT_FALSE(DecodeError(trailing, decoded, error));

    // 未知 domain。
    auto unknownDomain = valid;
    unknownDomain[1] = 9;
    EXPECT_FALSE(DecodeError(unknownDomain, decoded, error));
}

// 超长文案截断而不是整体失败：Error 是"出事了"的通道，编不出帧等于把最需要的信息丢掉。
TEST(WireProtocolTest, TruncatesOverlongErrorMessage)
{
    ErrorPayload payload{};
    payload.domain = ErrorDomain::INTERNAL;
    payload.message.assign(MAX_ERROR_MESSAGE_SIZE + 100, 'x');

    const auto bytes = EncodeError(payload);
    ErrorPayload decoded{};
    std::string error;
    ASSERT_TRUE(DecodeError(bytes, decoded, error)) << error;
    EXPECT_EQ(decoded.message.size(), MAX_ERROR_MESSAGE_SIZE);
}

TEST(WireProtocolTest, AppliesMustIgnoreRuleToUnknownTypes)
{
    std::string error;
    Frame decoded{};

    // 最高位为 0 的未知类型 → 协议错误。
    auto corrupt = SampleFrame();
    PutU16At(corrupt, OFFSET_TYPE, static_cast<uint16_t>(0x0055u));
    EXPECT_FALSE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error));

    // 最高位为 1 的未知类型 → 正常解出，交由上层跳过。
    corrupt = SampleFrame();
    PutU16At(corrupt, OFFSET_TYPE, static_cast<uint16_t>(0x80abu));
    ASSERT_TRUE(DecodeFrame(corrupt.data(), corrupt.size(), decoded, error)) << error;
    EXPECT_TRUE(IsMustIgnoreType(static_cast<uint16_t>(decoded.type)));

    // 我们自己定义的实时诊断类型也落在 must-ignore 区间。
    EXPECT_TRUE(IsMustIgnoreType(static_cast<uint16_t>(MessageType::DIAGNOSTIC_STREAM)));
    EXPECT_FALSE(IsMustIgnoreType(static_cast<uint16_t>(MessageType::READY)));
}

} // namespace
} // namespace npucheck::ipc

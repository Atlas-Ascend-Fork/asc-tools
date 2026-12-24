/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef NPU_TOOLS_NPU_CHECK_SRC_SHARED_WIRE_PROTOCOL_H
#define NPU_TOOLS_NPU_CHECK_SRC_SHARED_WIRE_PROTOCOL_H

#include "report_counts.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <optional>
#include <set>
#include <vector>

namespace npucheck::ipc {

constexpr uint32_t PROTOCOL_MAGIC = 0x4e53414eu;
constexpr uint16_t PROTOCOL_MAJOR = 1;
constexpr uint16_t LAUNCH_REPORT_MINOR = 1;
constexpr uint16_t LAUNCH_REASONS_MINOR = 2;
// Only non-terminal common frames carry the optional launch name in diagnostics.
constexpr uint16_t LAUNCH_NAME_MINOR = 3;
constexpr uint16_t KERNEL_FILTER_MINOR = 5;
constexpr uint16_t KERNEL_LIST_MINOR = 6;
constexpr uint16_t PROTOCOL_MINOR = KERNEL_LIST_MINOR;
// 帧头固定 36 字节，布局见下方 EncodeFrame。字段顺序、宽度与偏移属于 wire ABI，
// 增删字段或改变偏移都是 major 变更。
constexpr size_t WIRE_HEADER_SIZE = 36;
constexpr size_t MAX_PAYLOAD_SIZE = 64 * 1024;
constexpr size_t MAX_FRAME_SIZE = WIRE_HEADER_SIZE + MAX_PAYLOAD_SIZE; // 65572
// 单次会话的报告总长上限。两侧共用同一个常量：发送侧据此决定何时停止追加并置
// FLAG_TRUNCATED，接收侧据此拒绝超量的分片序列，避免对端异常时把 CLI 的内存吃光。
constexpr size_t MAX_RESULT_BYTES = SIZE_MAX;

// 帧头 flags 的位定义。
// bit 0-3 是 must-understand 的语义位，bit 4-7 保留且必须为 0（接收端发现非零即协议
// 错误），bit 8-15 用于可选的 must-ignore 标志（接收端必须忽略无法识别
// 的置位）。按位区分这两类，使得 minor 版本可以在不破坏旧实现的前提下新增标志。
constexpr uint16_t FLAG_MORE = 1u << 0;                // 仅 Result 有效：同一报告还有续帧
constexpr uint16_t FLAG_HAS_ERRORS = 1u << 1;          // 仅 Result 末帧有效：本次检查发现了问题
constexpr uint16_t FLAG_TRUNCATED = 1u << 2;           // 仅 Result 末帧有效：报告因触及总长上限被截断
constexpr uint16_t FLAG_ANALYSIS_INCOMPLETE = 1u << 3; // Result 末帧：检测覆盖不完整。
constexpr uint16_t FLAG_ANALYSIS_NOTICE = 1u << 8;     // Result 末帧：报告附有检测不完整的原因。
constexpr uint16_t FLAG_INSTRUMENTATION_FAILED = 1u << 9; // Result 末帧：Bisheng 编译器插桩失败。
constexpr uint16_t FLAG_SUMMARY_ONLY = 1u << 10;          // Result 末帧：正文仅含汇总统计。
constexpr unsigned INITCHECK_ORDER_UNCERTAIN_BIT = 11u;
constexpr unsigned REPORT_DELIVERY_FAILED_BIT = 12u;
constexpr uint16_t FLAG_INITCHECK_ORDER_UNCERTAIN = 1u << INITCHECK_ORDER_UNCERTAIN_BIT;
constexpr uint16_t FLAG_REPORT_DELIVERY_FAILED = 1u << REPORT_DELIVERY_FAILED_BIT;
constexpr unsigned LAUNCH_CHECK_STATUS_BIT = 13u;
constexpr uint16_t FLAG_LAUNCH_CHECK_STATUS = 1u << LAUNCH_CHECK_STATUS_BIT;
constexpr unsigned LAUNCH_INTERNAL_ERROR_BIT = 14u;
constexpr uint16_t FLAG_LAUNCH_INTERNAL_ERROR = 1u << LAUNCH_INTERNAL_ERROR_BIT;
constexpr unsigned LAUNCH_COMMON_BIT = 15u;
constexpr uint16_t FLAG_LAUNCH_COMMON = 1u << LAUNCH_COMMON_BIT;
constexpr uint16_t FLAG_SESSION_FILTER_EMPTY = 1u << 15;
constexpr uint16_t FLAG_SESSION_FILTER_FAILED = 1u << 14;
constexpr uint16_t FLAGS_RESERVED_MUST_UNDERSTAND = 0x00f0u; // bit 4-7
constexpr uint16_t FLAGS_RESERVED_MUST_IGNORE = 0xff00u;     // bit 8-15

constexpr bool HasFrameFlag(uint16_t flags, uint16_t mask)
{
    return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(mask)) != 0u;
}

// UDS 地址走 Linux 抽象命名空间，不在文件系统里创建 socket 文件，因此这里是"名字"
// 而不是"路径"。取值形如 @npu_check-<32 位十六进制随机数>：前导 '@' 只是便于人读，
// 也与 ss -x、/proc/net/unix 的显示一致，两端填充 sockaddr_un 时必须把它换成 '\0'。
// 具体填充与 addrLen 计算见 uds_transport.h 的 BuildAbstractAddress。
constexpr const char* UDS_NAME_ENV = "NPU_CHECK_UDS_NAME";
constexpr const char* SESSION_ID_ENV = "NPU_CHECK_SESSION_ID";
constexpr const char* CLI_PID_ENV = "NPU_CHECK_CLI_PID";
constexpr const char* HANDSHAKE_TIMEOUT_ENV = "NPU_CHECK_HANDSHAKE_TIMEOUT_MS";
constexpr int MIN_HANDSHAKE_TIMEOUT_MS = 100;
constexpr int MAX_HANDSHAKE_TIMEOUT_MS = 120000;
// probe 缓存目录由环境变量传递。
constexpr const char* WORK_DIR_ENV = "NPU_CHECK_WORK_DIR";
constexpr const char* SAVE_TEMPS_DIR_ENV = "NPU_CHECK_SAVE_TEMPS_DIR";

// 消息类型。
//
// 最高位（0x8000）表示该消息是否可选：置 0 为 must-understand，收到未知类型即协议
// 错误；置 1 为 must-ignore，收到未知类型必须跳过并继续。这条规则让 minor 版本可以
// 新增消息而不破坏旧实现。
enum class MessageType : uint16_t {
    CLIENT_HELLO = 0x0001,
    SERVER_HELLO = 0x0002,
    CONFIGURE = 0x0003,
    READY = 0x0004,
    RESULT = 0x0005, // Legacy wire value, reserved.
    ERROR = 0x00ff,

    // must-ignore 区间。
    DIAGNOSTIC_STREAM = 0x8001,
    // Report flags apply only to the last fragment.
    LAUNCH_REPORT = 0x8002,
    SESSION_STATS = 0x8003,
    KERNEL_MATCHES = 0x8004,
};

// 未知类型是否可以安全跳过。
constexpr bool IsMustIgnoreType(uint16_t type) { return (type & 0x8000u) != 0; }

struct Frame {
    MessageType type = MessageType::ERROR;
    uint16_t flags = 0;
    // 对端在帧头声明的 minor。直接构造 Frame 的调用方保留兼容默认值；发送入口写协议版本。
    uint16_t minor = 0;
    uint64_t sessionId = 0;
    uint64_t sequence = 0;
    std::vector<uint8_t> payload;
};

// 协商 minor 取双方较小值。
// 注意这里"不拒绝"比"取较小值"更重要：同一 major 下 Hello 的基础格式保持稳定，因此
// 收到比自己高的 minor 绝不能判为错误。一旦拒绝，新版本就永远无法与旧版本互通，minor
// 这个字段也就失去了存在意义 —— 它的全部用途就是让两端在不同版本下仍能谈拢一个共同
// 子集。高位 minor 新增的消息和标志位另有 must-ignore 规则兜底。
constexpr uint16_t NegotiateMinor(uint16_t peerMinor) { return std::min(peerMinor, PROTOCOL_MINOR); }

// Hello payload 固定 8 字节。这两个字段的唯一用途是与 SO_PEERCRED 的结果交叉比对；
// 会话归属由帧头的 session_id 承担，payload 不再携带任何会话秘密。
//
// 原先这里有一个 nonce，其职责"防止连到其它并发会话"已被两层挡死：抽象地址本身是
// getrandom 生成的唯一随机名，双方都只认自己环境变量里的那一个；SO_PEERCRED 又在两侧
// 把对端 pid 钉死，且来自内核无法伪造。而 session_id 是每帧校验，比 nonce 只在 Hello
// 校验一次覆盖得更早更全，因此 nonce 能挡的场景 session_id 全能挡，反之不成立。
struct HelloPayload {
    uint32_t pid = 0;
    uint32_t uid = 0;
};

// Error payload：8 字节固定头 + 变长 UTF-8 文本。
//
// domain/code 是给机器看的稳定取值，进 CLI 的结构化日志；message 只供人读，接收端
// 不得依赖它的内容做任何分支判断 —— 否则文案一改，判定逻辑就跟着坏。
enum class ErrorDomain : uint16_t {
    INJECTION = 1,     // 注入 / 初始化：环境变量、bind/listen、日志打开
    CONFIGURATION = 2, // 配置：Configure 解码、checker 构造
    PROTOCOL = 3,      // 协议：会话号、序号、长度交叉校验、消息顺序
    INTERNAL = 4,      // 库内部：报告不可用、回调框架异常
};

// 域内错误码，取值仅在所属 domain 内唯一。V1 只区分到"能让日志有稳定取值"的粒度，
// 具体原因由 message 承载。
namespace error_code {
// ErrorDomain::INJECTION
constexpr uint16_t ENVIRONMENT_INVALID = 1;
constexpr uint16_t LISTEN_FAILED = 2;
// Code 3 is reserved (removed file-logger initialization failure).
// ErrorDomain::CONFIGURATION
constexpr uint16_t TOOL_INITIALIZATION_FAILED = 1;
constexpr uint16_t CONFIGURE_MALFORMED = 2;
// ErrorDomain::PROTOCOL
constexpr uint16_t FRAME_REJECTED = 1;
// ErrorDomain::INTERNAL
constexpr uint16_t REPORT_UNAVAILABLE = 1;
} // namespace error_code

constexpr size_t ERROR_HEADER_SIZE = 8;
constexpr size_t MAX_ERROR_MESSAGE_SIZE = 1024;

struct ErrorPayload {
    ErrorDomain domain = ErrorDomain::INTERNAL;
    uint16_t code = 0;
    std::string message; // UTF-8，不以 NUL 结尾；超长时由编码器截断
};

enum class ToolId : uint16_t {
    MEMCHECK = 1,  // 内存访问与生命周期检查
    SYNCCHECK = 2, // 同步原语及 barrier 使用检查
    INITCHECK = 3, // 持久化寄存器首次使用前初始化检查
    RACECHECK = 4, // 无同步顺序保证的冲突内存访问检查
};

inline bool IsKernelList(std::string_view value)
{
    return value.substr(0, 6) != "regex:" && value.find(',') != std::string_view::npos;
}

inline std::vector<std::string> SplitKernelNames(std::string_view value)
{
    std::vector<std::string> names;
    std::set<std::string_view> seen;
    while (true) {
        const auto comma = value.find(',');
        const auto name = value.substr(0, comma);
        if (name.empty()) {
            return {};
        }
        if (seen.insert(name).second) {
            names.emplace_back(name);
        }
        if (comma == std::string_view::npos) {
            return names;
        }
        value.remove_prefix(comma + 1);
    }
}

struct KernelFilterOptions {
    std::optional<std::string> name;
    std::optional<uint64_t> skip;
    std::optional<uint64_t> count;

    bool Enabled() const { return name || skip || count; }
    bool HasList() const { return name && IsKernelList(*name); }
    uint16_t RequiredMinor() const { return HasList() ? KERNEL_LIST_MINOR : KERNEL_FILTER_MINOR; }
};

struct ConfigureRequest {
    uint16_t globalFlags = 0;  // 保留字段，必须为 0
    std::vector<ToolId> tools; // 工具 ID 必须严格递增
    // 算子执行超时，单位为秒；未设置表示沿用 Runtime 默认策略。
    std::optional<uint32_t> opExecuteTimeoutSec;
    KernelFilterOptions filter{};
};

// 工具名与 ToolId 的双向查找。未知工具名必须被拒绝，不能静默忽略。
const char* ToolName(ToolId id);

constexpr ReportTool ToReportTool(ToolId tool)
{
    switch (tool) {
        case ToolId::MEMCHECK:
            return ReportTool::MEMCHECK;
        case ToolId::SYNCCHECK:
            return ReportTool::SYNCCHECK;
        case ToolId::INITCHECK:
            return ReportTool::INITCHECK;
        case ToolId::RACECHECK:
            return ReportTool::RACECHECK;
    }
    return ReportTool::SOCCHECK;
}

constexpr const char* CheckerName(ReportTool tool)
{
    switch (tool) {
        case ReportTool::MEMCHECK:
            return "memcheck";
        case ReportTool::SYNCCHECK:
            return "synccheck";
        case ReportTool::INITCHECK:
            return "initcheck";
        case ReportTool::RACECHECK:
            return "racecheck";
        case ReportTool::SOCCHECK:
            return "soccheck";
    }
    return "unknown";
}

bool LookupTool(const std::string& name, ToolId& id);

// toolId 是否为本实现认识的工具。未知工具必须被拒绝，不能静默忽略。
bool IsKnownTool(uint16_t toolId);

std::vector<uint8_t> EncodeFrame(const Frame& frame);
bool DecodeFrame(const uint8_t* data, size_t size, Frame& frame, std::string& error);

std::vector<uint8_t> EncodeHello(const HelloPayload& hello);
bool DecodeHello(const std::vector<uint8_t>& payload, HelloPayload& hello, std::string& error);

std::vector<uint8_t> EncodeConfigure(const ConfigureRequest& request);
bool DecodeConfigure(const std::vector<uint8_t>& payload, ConfigureRequest& request, std::string& error);

std::vector<uint8_t> EncodeError(const ErrorPayload& payload);
bool DecodeError(const std::vector<uint8_t>& payload, ErrorPayload& decoded, std::string& error);

struct LaunchReport {
    uint64_t launchId = 0;
    ReportTool tool = ReportTool::MEMCHECK;
    ToolSummary counts;
    std::string diagnostics;
    std::optional<bool> analysisComplete;
    std::set<std::string> incompleteReasons{};
    std::string kernelName{}; // CLI retains the start metadata across the terminal frame.
};

std::string EncodeLaunchReport(const LaunchReport& report);
bool DecodeLaunchReport(std::string_view bytes, LaunchReport& report);
void ApplyInitcheckOrderUncertainty(LaunchReport& report);

std::vector<uint8_t> EncodeText(const std::string& text);
bool DecodeText(const std::vector<uint8_t>& payload, std::string& text, std::string& error);

const char* MessageTypeName(MessageType type);

} // namespace npucheck::ipc

#endif // NPU_TOOLS_NPU_CHECK_SRC_SHARED_WIRE_PROTOCOL_H

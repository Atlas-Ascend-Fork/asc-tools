/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "process_runner.h"

#include "uds_client.h"
#include "launch_summary.h"
#include "npu_tool_log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <system_error>
#include <string_view>
#include <thread>
#include <utility>
#include <unistd.h>
#include <vector>

namespace npucheck {

KernelMatchSummary::KernelMatchSummary(const std::string& names)
    : names_(ipc::SplitKernelNames(names)), matched_(names_.size())
{}

bool KernelMatchSummary::Merge(const std::vector<uint8_t>& matches)
{
    if (matches.size() != matched_.size() ||
        std::any_of(matches.begin(), matches.end(), [](uint8_t value) { return value > 1; })) {
        return false;
    }
    for (size_t index = 0; index < matches.size(); ++index) {
        matched_[index] |= matches[index];
    }
    return true;
}

std::string KernelMatchSummary::Warnings() const
{
    std::string warnings;
    for (size_t index = 0; index < names_.size(); ++index) {
        if (!matched_[index]) {
            warnings += "[WARNING] No kernel matched '" + names_[index] + "' in the selected launch range.\n";
        }
    }
    return warnings;
}

namespace {

constexpr std::string_view SIGNAL_EXIT_PREFIX = "signal:";

volatile sig_atomic_t g_childProcessGroup = -1;

class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) noexcept : fd_(fd) {}
    ~UniqueFd() { Reset(); }
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    UniqueFd(UniqueFd&& other) noexcept : fd_(other.Release()) {}

    UniqueFd& operator=(UniqueFd&& other) noexcept
    {
        if (this != &other) {
            Reset(other.Release());
        }
        return *this;
    }

    int Get() const noexcept { return fd_; }

    int Release() noexcept
    {
        const int fd = fd_;
        fd_ = -1;
        return fd;
    }

    void Reset(int fd = -1) noexcept
    {
        if (fd_ >= 0) {
            (void)close(fd_);
        }
        fd_ = fd;
    }

private:
    int fd_;
};

void ForwardSignal(int signalNumber)
{
    const int savedErrno = errno;
    const sig_atomic_t processGroup = g_childProcessGroup;
    if (processGroup > 0) {
        (void)kill(-static_cast<pid_t>(processGroup), signalNumber);
    }
    errno = savedErrno;
}

class SignalForwarder {
public:
    SignalForwarder(pid_t childProcessGroup, std::string& error)
    {
        struct sigaction action {};
        action.sa_handler = ForwardSignal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        g_childProcessGroup = static_cast<sig_atomic_t>(childProcessGroup);
        for (size_t index = 0; index < signals_.size(); ++index) {
            if (sigaction(signals_[index], &action, &previous_[index]) != 0) {
                error = std::string("sigaction: ") + std::strerror(errno);
                Restore();
                return;
            }
            ++installed_;
        }
        good_ = true;
    }

    ~SignalForwarder() { Restore(); }

    SignalForwarder(const SignalForwarder&) = delete;
    SignalForwarder& operator=(const SignalForwarder&) = delete;

    bool Good() const { return good_; }

private:
    void Restore()
    {
        while (installed_ != 0) {
            --installed_;
            (void)sigaction(signals_[installed_], &previous_[installed_], nullptr);
        }
        g_childProcessGroup = -1;
        good_ = false;
    }

    inline static constexpr std::array signals_{SIGINT, SIGTERM, SIGHUP};
    std::array<struct sigaction, signals_.size()> previous_{};
    size_t installed_ = 0;
    bool good_ = false;
};

class SignalBlocker {
public:
    explicit SignalBlocker(std::string& error)
    {
        sigemptyset(&blocked_);
        sigaddset(&blocked_, SIGINT);
        sigaddset(&blocked_, SIGTERM);
        sigaddset(&blocked_, SIGHUP);
        if (sigprocmask(SIG_BLOCK, &blocked_, &previous_) != 0) {
            error = std::string("sigprocmask(SIG_BLOCK): ") + std::strerror(errno);
            return;
        }
        active_ = true;
    }

    ~SignalBlocker() { (void)RestoreSignalMask(); }

    SignalBlocker(const SignalBlocker&) = delete;
    SignalBlocker& operator=(const SignalBlocker&) = delete;

    bool Good() const { return active_; }

    bool Restore() { return RestoreSignalMask() == 0; }

    bool Restore(std::string& error)
    {
        const int result = RestoreSignalMask();
        if (result != 0) {
            error = std::string("sigprocmask(SIG_SETMASK): ") + std::strerror(result);
        }
        return result == 0;
    }

private:
    int RestoreSignalMask() noexcept
    {
        if (!active_) {
            return 0;
        }
        if (sigprocmask(SIG_SETMASK, &previous_, nullptr) != 0) {
            return errno;
        }
        active_ = false;
        return 0;
    }

    sigset_t blocked_{};
    sigset_t previous_{};
    bool active_ = false;
};

// infra_failed 具体原因的统一落盘出口：不打屏。这类细节（握手缺失、报告不完整等）
// 只能说明流程断在哪一环，说不了根因是谁 —— 打在终端上容易被当成结论（例如目标程序
// 根本不是 ACL 应用、或应用自身中途被杀，都会表现为"工具侧失败"）。告知由 ScreenNotice
// 的通用提示承担，细节进 plog 与 --log-file 供排查。
void LogInfraDetail(const std::string& message) { ASCTOOL_ERROR("[INFRA] %s", message.c_str()); }

// 报告出口。四条流各有去向，但都必须串行化 —— 否则应用输出与工具消息会在字节级交错。
//
// --log-file 只收工具自身的输出（报告与工具消息），不转录应用输出：应用是子进程，
// 其打印直接写继承来的终端流
class OutputSink {
public:
    explicit OutputSink(const std::string& logPath) : logRequired_(!logPath.empty())
    {
        if (!logRequired_) {
            return;
        }

        boost::system::error_code ec;
        // 日志文件可能尚未创建，规范化已存在的路径部分后保留待创建的文件名。
        const auto normalizedPath = boost::filesystem::weakly_canonical(boost::filesystem::path(logPath), ec);
        if (ec) {
            LogInfraDetail("cannot normalize log file path: " + ec.message());
            return;
        }

        const std::string normalizedLogPath = normalizedPath.string();
        std::string error;
        if (!ValidateLogFilePath(normalizedLogPath, error)) {
            LogInfraDetail(error);
            return;
        }

        // 覆盖而非追加：同一路径重复跑时，上一次的报告必须被清掉，否则用户读到的是
        // 多次运行拼在一起的内容，很容易把上一轮的诊断当成本轮结论。
        log_.open(normalizedLogPath, std::ios::binary | std::ios::trunc);
    }

    bool Good() const { return !logRequired_ || log_.is_open(); }

    // 应用自身的 stdout/stderr：原样转发到终端，不加任何前缀，不改写。打屏行为不受
    // --log-file 影响，该文件也只收工具自身的输出。
    void Console(const char* data, size_t size)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        WriteFd(STDOUT_FILENO, data, size);
    }

    // 权威报告的输出通道：原样写出，不加 "npu_check: " 前缀，也不拆行。报告是给人读的
    // 多行文本，逐行加前缀只会破坏渲染器精心排好的版式。
    void Report(const std::string& text, bool showOnConsole)
    {
        if (text.empty()) {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        // 指定了 --log-file 时报告只入文件，不再打屏（2.3.5 报告出口表）。两处都写会让
        // 用户在终端和文件里各读到一份，重定向采集时还会重复计数。应用自身的
        // stdout/stderr 不受影响，仍照常转发。
        if (showOnConsole && !log_.is_open()) {
            WriteFd(STDOUT_FILENO, text.data(), text.size());
            if (text.back() != '\n') {
                const char newline = '\n';
                WriteFd(STDOUT_FILENO, &newline, 1);
            }
        }
        if (log_.is_open()) {
            log_.write(text.data(), static_cast<std::streamsize>(text.size()));
            if (text.back() != '\n') {
                log_.put('\n');
            }
            log_.flush();
        }
    }

    void Sanitizer(const std::string& message, bool error = false)
    {
        std::string line = "npu_check: " + message;
        if (line.back() != '\n') {
            line.push_back('\n');
        }
        std::lock_guard<std::mutex> lock(mutex_);
        WriteFd(error ? STDERR_FILENO : STDOUT_FILENO, line.data(), line.size());
        if (log_.is_open()) {
            log_.write(line.data(), static_cast<std::streamsize>(line.size()));
            log_.flush();
        }
    }

    // infra_failed 的具体原因：不进终端，只落 plog 与 --log-file（见 LogInfraDetail）。
    void Detail(const std::string& message)
    {
        LogInfraDetail(message);
        std::string line = "npu_check: " + message;
        if (line.back() != '\n') {
            line.push_back('\n');
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (log_.is_open()) {
            log_.write(line.data(), static_cast<std::streamsize>(line.size()));
            log_.flush();
        }
    }

private:
    static void WriteFd(int fd, const char* data, size_t size)
    {
        size_t offset = 0;
        while (offset < size) {
            const ssize_t result = write(fd, data + offset, size - offset);
            if (result < 0 && errno == EINTR) {
                continue;
            }
            if (result <= 0) {
                return;
            }
            offset += static_cast<size_t>(result);
        }
    }

    mutable std::mutex mutex_;
    std::ofstream log_;
    bool logRequired_ = false;
};

bool ReadRandomDevice(unsigned char* output, size_t size)
{
    int fd = -1;
    do {
        fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return false;
    }

    UniqueFd randomDevice(fd);
    size_t total = 0;
    while (total < size) {
        const ssize_t result = read(randomDevice.Get(), output + total, size - total);
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result <= 0) {
            return false;
        }
        total += static_cast<size_t>(result);
    }
    return true;
}

bool RandomBytes(void* output, size_t size)
{
    auto* cursor = static_cast<unsigned char*>(output);
    size_t total = 0;
#ifdef SYS_getrandom
    while (total < size) {
        const ssize_t result = syscall(SYS_getrandom, cursor + total, size - total, 0);
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result < 0 && errno == ENOSYS) {
            break;
        }
        if (result <= 0) {
            return false;
        }
        total += static_cast<size_t>(result);
    }
    if (total == size) {
        return true;
    }
#endif
    return ReadRandomDevice(cursor + total, size - total);
}

// 生成 32 个十六进制字符（16 字节随机数）。失败返回空串。
// 唯一用途是 UDS 抽象地址的随机段；会话 nonce 已随协议简化删除。
std::string HexRandom()
{
    constexpr size_t UDS_RANDOM_BYTES = 16;
    constexpr size_t HEX_DIGITS_PER_BYTE = 2;
    std::array<unsigned char, UDS_RANDOM_BYTES> bytes{};
    if (!RandomBytes(bytes.data(), bytes.size())) {
        return {};
    }
    constexpr char HEX_DIGITS[] = "0123456789abcdef";
    std::string text(bytes.size() * HEX_DIGITS_PER_BYTE, '0');
    for (size_t index = 0; index < bytes.size(); ++index) {
        text[index * HEX_DIGITS_PER_BYTE] = HEX_DIGITS[bytes[index] >> 4u];
        text[index * HEX_DIGITS_PER_BYTE + 1] = HEX_DIGITS[bytes[index] & 0x0fu];
    }
    return text;
}

bool CreateSessionDirectory(std::string& directory, std::string& error)
{
    std::string pattern = "/tmp/npu_check-XXXXXX";
    if (mkdtemp(pattern.data()) == nullptr) {
        error = std::string("mkdtemp: ") + std::strerror(errno);
        return false;
    }
    if (chmod(pattern.c_str(), S_IRWXU) != 0) {
        const int chmodError = errno;
        (void)rmdir(pattern.c_str());
        error = std::string("chmod session directory: ") + std::strerror(chmodError);
        return false;
    }
    directory = std::move(pattern);
    return true;
}

bool EnsureDirectory(const std::string& path, std::string& error)
{
    boost::system::error_code filesystemError;
    boost::filesystem::create_directories(path, filesystemError);
    if (filesystemError) {
        error = "cannot create directory '" + path + "': " + filesystemError.message();
        return false;
    }
    return true;
}

std::vector<char*> BuildArgv(std::vector<std::string>& arguments)
{
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (auto& argument : arguments) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);
    return argv;
}

int ChildTerminationSignal(int status)
{
    constexpr unsigned int SIGNAL_MASK = 0x7fU;
    return static_cast<int>(static_cast<unsigned int>(status) & SIGNAL_MASK);
}

bool IsChildSignaled(int status)
{
    // Linux wait 状态的低 7 位：0 表示正常退出，0x7f 表示停止状态。
    constexpr int STOPPED_STATUS = 0x7f;
    const int signal = ChildTerminationSignal(status);
    return (signal != 0) && (signal != STOPPED_STATUS);
}

bool IsChildExited(int status) { return ChildTerminationSignal(status) == 0; }

int ChildNormalExitCode(int status)
{
    // Linux wait 状态的第 8 至 15 位保存正常退出码。
    constexpr unsigned int EXIT_CODE_MASK = 0xff00U;
    constexpr unsigned int EXIT_CODE_SHIFT = 8U;
    return static_cast<int>((static_cast<unsigned int>(status) & EXIT_CODE_MASK) >> EXIT_CODE_SHIFT);
}

// 摘要行里的 child_exit 字段。被信号杀死与正常退出必须能区分开：两者映射到同一个
// 数值空间时，"退出码 137" 和 "被 SIGKILL 杀死" 就再也分不出来了。
std::string FormatChildExit(int status)
{
    if (IsChildSignaled(status)) {
        return std::string(SIGNAL_EXIT_PREFIX) + std::to_string(ChildTerminationSignal(status));
    }
    return IsChildExited(status) ? std::to_string(ChildNormalExitCode(status)) : "unknown";
}

// 把 Options 里的工具集合转成线路上的 Configure 请求。解析阶段已经保证了排序与去重，
// 这里只做搬运，不再重新规范化 —— 若两处各做一遍，规则一旦分叉就很难发现。
npucheck::ipc::ConfigureRequest BuildConfigureRequest(const Options& options)
{
    npucheck::ipc::ConfigureRequest request;
    request.globalFlags = 0;
    request.tools = options.tools;
    request.opExecuteTimeoutSec = options.opExecuteTimeoutSec;
    request.filter = options.filter;
    return request;
}

} // namespace

std::string FormatResultSummary(const ResultSummary& summary)
{
    const char* outcome = "infra_failed";
    switch (summary.outcome) {
        case Outcome::FORWARDED:
            outcome = "forwarded";
            break;
        case Outcome::CHECK_INCOMPLETE:
            outcome = "check_incomplete";
            break;
        case Outcome::APP_FAILED:
            outcome = "app_failed";
            break;
        case Outcome::INFRA_FAILED:
            outcome = "infra_failed";
            break;
    }
    std::string hasErrors = "unknown";
    if (summary.hasErrors == 0) {
        hasErrors = "0";
    } else if (summary.hasErrors > 0) {
        hasErrors = "1";
    }
    return std::string("[CLI] outcome=") + outcome + " has_errors=" + hasErrors +
           " truncated=" + (summary.truncated ? "1" : "0") + " child_exit=" + summary.childExit +
           " exit=" + std::to_string(summary.exit);
}

void LogResultSummary(const ResultSummary& summary)
{
    // 摘要行是给工具维护者看的机器格式，常态化落 plog；终端上只允许出现 ScreenNotice
    // 给出的人类可读提示，两套输出不得混用。
    const std::string line = FormatResultSummary(summary);
    switch (summary.outcome) {
        case Outcome::FORWARDED:
            ASCTOOL_INFO("%s", line.c_str());
            break;
        case Outcome::CHECK_INCOMPLETE:
        case Outcome::APP_FAILED:
            ASCTOOL_WARNING("%s", line.c_str());
            break;
        case Outcome::INFRA_FAILED:
            ASCTOOL_ERROR("%s", line.c_str());
            break;
    }
}

// 只有能给出明确说法的结果才允许打屏：infra_failed 告知工具侧失败并指向 plog，
// app_failed 告知应用退出状态。forwarded 一切正常，has_errors 的结论已随报告本身
// 输出，都不需要额外提示。
std::string ScreenNotice(const ResultSummary& summary)
{
    if (summary.instrumentationFailed) {
        const char* subject = summary.singleTool ? ipc::ToolName(*summary.singleTool) : "analysis";
        return std::string("npu_check: ERROR: ") + subject +
               " incomplete because the Bisheng compiler failed during kernel instrumentation.";
    }
    switch (summary.outcome) {
        case Outcome::INFRA_FAILED:
            return "npu_check: tool execution failed; check the plog for details";
        case Outcome::APP_FAILED:
            if (summary.childExit.compare(0, SIGNAL_EXIT_PREFIX.size(), SIGNAL_EXIT_PREFIX) == 0) {
                return "npu_check: application terminated by signal " +
                       summary.childExit.substr(SIGNAL_EXIT_PREFIX.size());
            }
            if (summary.childExit != "none" && summary.childExit != "unknown") {
                return "npu_check: application exited with non-zero status (exit=" + summary.childExit + ")";
            }
            return "npu_check: application exited with non-zero status";
        case Outcome::CHECK_INCOMPLETE: // Per-process warnings were already written to the console and log.
        case Outcome::FORWARDED:
            break;
    }
    return {};
}

namespace {

bool PrepareSession(
    const Options& options, std::string& sessionDirectory, uint64_t& sessionId, std::string& workDir,
    std::string& udsName, std::string& error)
{
    if (!CreateSessionDirectory(sessionDirectory, error)) {
        LogInfraDetail(error);
        return false;
    }

    // 会话标识：它在每一帧都被校验，覆盖面严格大于原先只在 Hello 校验一次的 nonce，
    // 因此 nonce 已删除（见 wire_protocol.h 的说明）。
    if (!RandomBytes(&sessionId, sizeof(sessionId)) || sessionId == 0) {
        LogInfraDetail("cannot generate session identity");
        return false;
    }

    // --work-dir 只控制 CLI 会话日志。DBI 使用自己管理的私有 runtime/cache 目录。
    workDir = options.workDir.empty() ? sessionDirectory : options.workDir;
    if (!EnsureDirectory(workDir, error)) {
        LogInfraDetail(error);
        return false;
    }

    const std::string& logPath = options.logFile;
    if (!logPath.empty() && !ValidateLogFilePath(logPath, error)) {
        LogInfraDetail(error);
        return false;
    }

    // UDS 地址走抽象命名空间，不在文件系统里创建 socket 文件。前导 '@' 是与注入库之间
    // 的书写约定，两端填 sockaddr_un 时会把它换成 '\0'（见 BuildAbstractAddress）。
    // 随机部分保证并发实例之间不撞车；它不是秘密 —— /proc/net/unix 任何 UID 都能读到，
    // 身份校验完全由 SO_PEERCRED 承担。
    const std::string udsSuffix = HexRandom();
    if (udsSuffix.empty()) {
        LogInfraDetail("cannot generate a UDS address");
        return false;
    }
    udsName = "@npu_check-" + udsSuffix;
    return true;
}

[[noreturn]] void ExecApplication(
    const Options& options, const std::string& libraryPath, const std::string& udsName, uint64_t sessionId,
    const std::string& workDir, SignalBlocker& signalBlocker, UniqueFd& consoleRead, UniqueFd& consoleWrite)
{
    constexpr int CHILD_SETUP_ERROR_EXIT_CODE = 127;
    if (setpgid(0, 0) != 0) {
        dprintf(STDERR_FILENO, "npu_check: setpgid failed: %s\n", std::strerror(errno));
        _exit(CHILD_SETUP_ERROR_EXIT_CODE);
    }
    if (!signalBlocker.Restore()) {
        dprintf(STDERR_FILENO, "npu_check: cannot restore child signal mask\n");
        _exit(CHILD_SETUP_ERROR_EXIT_CODE);
    }
    consoleRead.Reset();
    if (dup2(consoleWrite.Get(), STDOUT_FILENO) < 0 || dup2(consoleWrite.Get(), STDERR_FILENO) < 0) {
        _exit(CHILD_SETUP_ERROR_EXIT_CODE);
    }
    consoleWrite.Reset();
    const std::string sessionText = std::to_string(sessionId);
    const std::string parentText = std::to_string(getppid());
    const std::string timeoutText = std::to_string(options.handshakeTimeoutMs);
    (void)setenv("ACL_API_INJECTION", libraryPath.c_str(), 1);
    (void)setenv(npucheck::ipc::UDS_NAME_ENV, udsName.c_str(), 1);
    (void)setenv(npucheck::ipc::SESSION_ID_ENV, sessionText.c_str(), 1);
    (void)setenv(npucheck::ipc::CLI_PID_ENV, parentText.c_str(), 1);
    (void)setenv(npucheck::ipc::HANDSHAKE_TIMEOUT_ENV, timeoutText.c_str(), 1);
    // 工作目录经环境变量下发：Configure 改用注册表编码后只承载工具与子选项，
    // 路径这类与协议无关的部署信息不再占线路。
    (void)setenv(npucheck::ipc::WORK_DIR_ENV, workDir.c_str(), 1);
    (void)setenv(npucheck::ipc::SAVE_TEMPS_DIR_ENV, options.saveTempsDir.c_str(), 1);
    auto arguments = options.application;
    auto argv = BuildArgv(arguments);
    execvp(argv[0], argv.data());
    dprintf(STDERR_FILENO, "npu_check: execvp failed: %s\n", std::strerror(errno));
    _exit(CHILD_SETUP_ERROR_EXIT_CODE);
}

void ReadConsole(OutputSink& output, const std::atomic<bool>& childExited, const UniqueFd& fd)
{
    constexpr size_t CONSOLE_BUFFER_SIZE = 8192;
    constexpr int CONSOLE_POLL_INTERVAL_MS = 100;
    std::array<char, CONSOLE_BUFFER_SIZE> buffer{};
    std::chrono::steady_clock::time_point drainDeadline{};
    while (true) {
        pollfd descriptor{};
        descriptor.fd = fd.Get();
        descriptor.events = POLLIN;
        int pollResult = 0;
        do {
            pollResult = poll(&descriptor, 1, CONSOLE_POLL_INTERVAL_MS);
        } while (pollResult < 0 && errno == EINTR);
        if (pollResult < 0 || (static_cast<unsigned int>(descriptor.revents) &
                               (static_cast<unsigned int>(POLLERR) | static_cast<unsigned int>(POLLNVAL))) != 0) {
            break;
        }
        if ((static_cast<unsigned int>(descriptor.revents) & POLLIN) != 0) {
            const ssize_t bytes = read(fd.Get(), buffer.data(), buffer.size());
            if (bytes < 0 && errno == EINTR) {
                continue;
            }
            if (bytes <= 0) {
                break;
            }
            output.Console(buffer.data(), static_cast<size_t>(bytes));
        } else if ((static_cast<unsigned int>(descriptor.revents) & POLLHUP) != 0) {
            break;
        }
        if (!childExited.load()) {
            continue;
        }
        if (drainDeadline.time_since_epoch().count() == 0) {
            drainDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        } else if (std::chrono::steady_clock::now() >= drainDeadline) {
            break;
        }
    }
}

enum class ReportStatus { FAILED, CLOSED };

struct ReceivedReport {
    std::string result;
    ReportStatus status = ReportStatus::FAILED;
    bool receivedSessionStats = false;
    std::vector<uint8_t> kernelMatches;
    bool filterEmpty = false;
    bool filterFailed = false;
    bool initcheckOrderUncertain = false;
    bool resultTruncated = false;
    bool deliveryFailed = false;
    bool analysisIncomplete = false;
    bool hasAnalysisNotice = false;
    bool launchInternalError = false;
    bool instrumentationFailed = false;
    bool summaryOnly = false;
    std::string pendingLaunch;
    std::map<uint64_t, ipc::LaunchReport> commonLaunches;
    std::vector<ipc::LaunchReport> launchReports;
};

bool AppendReportText(const ipc::Frame& frame, OutputSink& output, std::string& text)
{
    std::string message;
    std::string error;
    if (!ipc::DecodeText(frame.payload, message, error)) {
        output.Detail("UDS payload failed: " + error);
        return false;
    }
    const size_t limit = std::min(text.max_size(), ipc::MAX_RESULT_BYTES);
    if (message.size() > limit - text.size()) {
        output.Detail(
            "result exceeds the maximum report size (bytes): accumulated=" + std::to_string(text.size()) +
            ", incoming=" + std::to_string(message.size()) + ", limit=" + std::to_string(limit));
        return false;
    }
    text.append(message);
    return true;
}

void MergeCommonLaunch(ipc::LaunchReport& common, ipc::LaunchReport launch)
{
    if (common.analysisComplete.has_value()) {
        return;
    }
    if (!launch.analysisComplete.has_value()) {
        launch.kernelName.swap(launch.diagnostics);
    } else {
        launch.kernelName = std::move(common.kernelName);
    }
    common = std::move(launch);
}

bool AppendLaunchReport(const ipc::Frame& frame, OutputSink& output, ReceivedReport& received)
{
    const size_t limit = received.pendingLaunch.max_size();
    if (frame.payload.size() > limit - received.pendingLaunch.size()) {
        output.Detail(
            "launch report exceeds the maximum report size (bytes): accumulated=" +
            std::to_string(received.pendingLaunch.size()) + ", incoming=" + std::to_string(frame.payload.size()) +
            ", limit=" + std::to_string(limit));
        return false;
    }
    received.pendingLaunch.append(frame.payload.begin(), frame.payload.end());
    if (!ipc::HasFrameFlag(frame.flags, ipc::FLAG_MORE)) {
        ipc::LaunchReport launch;
        if (!ipc::DecodeLaunchReport(received.pendingLaunch, launch)) {
            output.Detail("invalid launch report");
            return false;
        }
        if (ipc::HasFrameFlag(frame.flags, ipc::FLAG_LAUNCH_CHECK_STATUS)) {
            launch.analysisComplete = !ipc::HasFrameFlag(frame.flags, ipc::FLAG_ANALYSIS_INCOMPLETE);
        }
        received.initcheckOrderUncertain =
            received.initcheckOrderUncertain || (launch.tool == ReportTool::INITCHECK &&
                                                 ipc::HasFrameFlag(frame.flags, ipc::FLAG_INITCHECK_ORDER_UNCERTAIN));
        received.launchInternalError =
            received.launchInternalError || ipc::HasFrameFlag(frame.flags, ipc::FLAG_LAUNCH_INTERNAL_ERROR);
        received.pendingLaunch.clear();
        if (ipc::HasFrameFlag(frame.flags, ipc::FLAG_LAUNCH_COMMON)) {
            MergeCommonLaunch(received.commonLaunches[launch.launchId], std::move(launch));
        } else {
            received.launchReports.push_back(std::move(launch));
        }
    }
    return true;
}

bool AppendSessionStats(const ipc::Frame& frame, OutputSink& output, ReceivedReport& received)
{
    if (!AppendReportText(frame, output, received.result)) {
        return false;
    }
    if (ipc::HasFrameFlag(frame.flags, ipc::FLAG_MORE)) {
        return true;
    }
    // Only the final fragment carries authoritative flags.
    received.receivedSessionStats = true;
    received.filterEmpty = ipc::HasFrameFlag(frame.flags, ipc::FLAG_SESSION_FILTER_EMPTY);
    received.filterFailed = ipc::HasFrameFlag(frame.flags, ipc::FLAG_SESSION_FILTER_FAILED);
    received.resultTruncated = ipc::HasFrameFlag(frame.flags, ipc::FLAG_TRUNCATED);
    received.deliveryFailed = ipc::HasFrameFlag(frame.flags, ipc::FLAG_REPORT_DELIVERY_FAILED);
    received.analysisIncomplete = ipc::HasFrameFlag(frame.flags, ipc::FLAG_ANALYSIS_INCOMPLETE);
    received.hasAnalysisNotice = ipc::HasFrameFlag(frame.flags, ipc::FLAG_ANALYSIS_NOTICE);
    received.instrumentationFailed = ipc::HasFrameFlag(frame.flags, ipc::FLAG_INSTRUMENTATION_FAILED);
    received.summaryOnly = ipc::HasFrameFlag(frame.flags, ipc::FLAG_SUMMARY_ONLY);
    return true;
}

bool ForwardPeerMessage(const ipc::Frame& frame, OutputSink& output)
{
    std::string error;
    if (frame.type == ipc::MessageType::ERROR) {
        ipc::ErrorPayload failure{};
        if (!ipc::DecodeError(frame.payload, failure, error)) {
            output.Detail("ERROR malformed error payload: " + error);
            return false;
        }
        ASCTOOL_DEBUG(
            "[UDS] phase=error domain=%u code=%u", static_cast<unsigned>(failure.domain),
            static_cast<unsigned>(failure.code));
        output.Detail("ERROR " + failure.message);
        return false;
    }
    std::string message;
    if (!ipc::DecodeText(frame.payload, message, error)) {
        output.Sanitizer("UDS payload failed: " + error, true);
        return false;
    }
    output.Sanitizer(std::string(ipc::MessageTypeName(frame.type)) + " " + message, true);
    return true;
}

void ReceiveReport(ipc::UdsClient& client, OutputSink& output, ReceivedReport& received)
{
    // The peer can keep running after the direct child exits. Drain its socket through EOF.
    while (true) {
        ipc::Frame frame{};
        std::string error;
        const auto status = client.Receive(frame, ipc::NO_DEADLINE, error, true);
        if (status == ipc::IoStatus::CLOSED) {
            received.status = ReportStatus::CLOSED;
            return;
        }
        if (status != ipc::IoStatus::OK) {
            output.Detail("UDS receive failed: " + error);
            return;
        }
        if (frame.type == ipc::MessageType::KERNEL_MATCHES) {
            if (frame.payload.empty() || !received.kernelMatches.empty() || received.receivedSessionStats) {
                output.Detail("Invalid kernel match report");
                return;
            }
            received.kernelMatches = std::move(frame.payload);
            continue;
        }
        if (frame.type == ipc::MessageType::LAUNCH_REPORT) {
            if (!AppendLaunchReport(frame, output, received)) {
                return;
            }
            continue;
        }
        if (frame.type == ipc::MessageType::SESSION_STATS ? !AppendSessionStats(frame, output, received) :
                                                            !ForwardPeerMessage(frame, output)) {
            return;
        }
    }
}

UniqueFd OpenProcess(pid_t pid)
{
    if (pid <= 0) {
        return UniqueFd();
    }
    const std::string path = "/proc/" + std::to_string(pid);
    constexpr auto flags = static_cast<unsigned>(O_RDONLY) | static_cast<unsigned>(O_DIRECTORY) |
                           static_cast<unsigned>(O_CLOEXEC) | static_cast<unsigned>(O_NOFOLLOW);
    return UniqueFd(open(path.c_str(), static_cast<int>(flags)));
}

pid_t ReadParentPid(const UniqueFd& process)
{
    constexpr auto flags =
        static_cast<unsigned>(O_RDONLY) | static_cast<unsigned>(O_CLOEXEC) | static_cast<unsigned>(O_NOFOLLOW);
    UniqueFd fd(openat(process.Get(), "stat", static_cast<int>(flags)));
    if (fd.Get() < 0) {
        return -1;
    }
    constexpr size_t PROC_STAT_BYTES = 4096;
    std::array<char, PROC_STAT_BYTES> buffer{};
    ssize_t length = 0;
    do {
        length = read(fd.Get(), buffer.data(), buffer.size());
    } while (length < 0 && errno == EINTR);
    if (length <= 0 || static_cast<size_t>(length) == buffer.size()) {
        return -1;
    }
    const std::string_view stat(buffer.data(), static_cast<size_t>(length));
    // comm is parenthesized and can itself contain spaces, parentheses and newlines.
    const auto closeParen = stat.rfind(')');
    constexpr size_t PPID_OFFSET = sizeof(") S ") - 1;
    if (closeParen == std::string_view::npos || stat.size() - closeParen <= PPID_OFFSET ||
        !std::char_traits<char>::eq(stat[closeParen + 1], ' ') ||
        !std::char_traits<char>::eq(stat[closeParen + PPID_OFFSET - 1], ' ')) {
        return -1;
    }
    const auto field = stat.substr(closeParen + PPID_OFFSET);
    const auto delimiter = field.find(' ');
    if (delimiter == std::string_view::npos) {
        return -1;
    }
    auto digits = field.substr(0, delimiter);
    if (!digits.empty() && std::char_traits<char>::eq(digits.front(), '-')) {
        digits.remove_prefix(1);
    }
    if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) {
        return -1;
    }
    // The validated field ends at a space, and the backing buffer is NUL-terminated.
    constexpr int DECIMAL_BASE = 10;
    errno = 0;
    const long parent = std::strtol(field.data(), nullptr, DECIMAL_BASE);
    if (errno == ERANGE || parent < std::numeric_limits<pid_t>::min() || parent > std::numeric_limits<pid_t>::max()) {
        return -1;
    }
    return static_cast<pid_t>(parent);
}

bool IsDescendant(pid_t peer, pid_t child, const UniqueFd& worker)
{
    constexpr size_t MAX_ANCESTORS = 1024;
    std::array<pid_t, MAX_ANCESTORS> visited{};
    for (size_t depth = 0; peer > 0 && depth < visited.size(); ++depth) {
        if (peer == child) {
            return true;
        }
        const auto visitedEnd = visited.begin() + static_cast<std::ptrdiff_t>(depth);
        if (std::find(visited.begin(), visitedEnd, peer) != visitedEnd) {
            return false;
        }
        visited[depth] = peer;
        peer = depth == 0 ? ReadParentPid(worker) : ReadParentPid(OpenProcess(peer));
    }
    return false;
}

struct AcceptedPeer {
    UniqueFd connection;
    pid_t pid = 0;
};

class SessionListener {
public:
    bool Open(const std::string& name, std::string& error)
    {
        constexpr int BACKLOG = 128;
        sockaddr_un address{};
        socklen_t size = 0;
        if (!ipc::BuildAbstractAddress(name, address, size, error)) {
            return false;
        }
        fd_.Reset(ipc::CreateSeqpacketSocket(error));
        if (fd_.Get() < 0) {
            return false;
        }
        if (bind(fd_.Get(), reinterpret_cast<const sockaddr*>(&address), size) != 0 ||
            listen(fd_.Get(), BACKLOG) != 0) {
            error = std::string("UDS listener: ") + std::strerror(errno);
            return false;
        }
        return true;
    }

    bool Accept(pid_t child, ipc::DeadlineMs deadline, AcceptedPeer& accepted, std::string& error)
    {
        const auto status = ipc::WaitFor(fd_.Get(), POLLIN, deadline, error);
        if (status != ipc::IoStatus::OK) {
            return status == ipc::IoStatus::TIMEOUT;
        }
        constexpr auto flags = static_cast<unsigned>(SOCK_NONBLOCK) | static_cast<unsigned>(SOCK_CLOEXEC);
        const int candidate = accept4(fd_.Get(), nullptr, nullptr, static_cast<int>(flags));
        if (candidate < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                return true;
            }
            error = std::string("accept4: ") + std::strerror(errno);
            return false;
        }
        UniqueFd fd(candidate);
        ucred peer{};
        socklen_t size = sizeof(peer);
        if (getsockopt(candidate, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0 || size != sizeof(peer) ||
            peer.uid != getuid() || peer.pid <= 0) {
            ASCTOOL_DEBUG("[UDS] rejected connection: peer credential validation failed");
            return true;
        }
        if (peer.pid != child) {
            const auto worker = OpenProcess(peer.pid);
            if (worker.Get() < 0 || !IsDescendant(peer.pid, child, worker)) {
                ASCTOOL_DEBUG(
                    "[UDS] rejected connection: cannot verify ancestry for pid=%d", static_cast<int>(peer.pid));
                return true;
            }
        }
        accepted = {std::move(fd), peer.pid};
        return true;
    }

    void Close() { fd_.Reset(); }

private:
    UniqueFd fd_;
};

struct PeerReport {
    explicit PeerReport(pid_t peerPid) : pid(peerPid) {}

    ~PeerReport() { Join(); }
    void Join()
    {
        if (receiver.joinable()) {
            receiver.join();
        }
    }

    pid_t pid;
    std::atomic<bool> finished{false};
    std::atomic<bool> handshakeDone{false};
    bool ready = false;
    std::string failure;
    ReceivedReport report;
    std::thread receiver;
};

struct ReportState {
    bool failed = true;
    bool launchAnalysisIncomplete = false;
    bool hasErrors = false;
    bool truncated = false;
    bool analysisIncompleteWithoutNotice = false;
    bool instrumentationFailed = false;
};

std::string CommonFailureStage(std::string_view reason)
{
    if (reason == "jti_unsupported" || reason == "deferred_instrumentation_failed" ||
        reason == "bisheng_instrumentation_failed") {
        return "dbi";
    }
    if (reason == "invalid_trace_record") {
        return "cbdata";
    }
    if (reason == "missing_terminal_report") {
        return "common";
    }
    if (reason == "invalid_launch_arguments" || reason == "host_argument_materialization_failed" ||
        reason == "runtime_launch_failed" || reason == "instrumented_argument_preparation_failed") {
        return "launch";
    }
    return "trace_collection";
}

std::string IncompleteLaunchPrefix(pid_t pid, uint64_t launchId)
{
    return "========= INCOMPLETE: pid=" + std::to_string(pid) + " launch_id=" + std::to_string(launchId);
}

using CheckerTerminals = std::map<std::pair<uint64_t, ReportTool>, bool>;

struct SessionTotals {
    Summaries diagnostics;
    LaunchCounts checks;
    LaunchSummary summary;
    size_t commonFailures = 0;
    bool hasLaunch = false;
};

void CompleteMissingChecks(
    const PeerReport& peer, const ipc::ConfigureRequest& config, OutputSink& output, CheckerTerminals& checks,
    SessionTotals& totals)
{
    for (const auto& [id, common] : peer.report.commonLaunches) {
        const bool commonComplete = common.analysisComplete.value_or(false);
        const auto kernelLine = common.kernelName.empty() ? "" : "=========     Kernel: " + common.kernelName + '\n';
        std::string affected;
        for (const auto& checker : config.tools) {
            const auto key = std::make_pair(id, ipc::ToReportTool(checker));
            const auto [terminal, inserted] = checks.emplace(key, false);
            if (commonComplete && inserted) {
                totals.summary.AddIncomplete(
                    peer.pid, common, "checker_analysis", "missing_terminal_report", ipc::ToolName(checker));
                output.Report(
                    IncompleteLaunchPrefix(peer.pid, id) + " checker=" + ipc::ToolName(checker) +
                        " stage=checker_analysis reason=missing_terminal_report\n" + kernelLine,
                    true);
            } else if (!commonComplete && !terminal->second) {
                affected += affected.empty() ? "" : ",";
                affected += ipc::ToolName(checker);
            }
        }
        if (!commonComplete) {
            ++totals.commonFailures;
            const std::string reason = common.diagnostics.empty() ? "missing_terminal_report" : common.diagnostics;
            const auto stage = CommonFailureStage(reason);
            totals.summary.AddIncomplete(peer.pid, common, stage, reason, affected);
            output.Report(
                IncompleteLaunchPrefix(peer.pid, id) + " stage=" + stage + " reason=" + reason +
                    (affected.empty() ? "" : " affected_checkers=" + affected) + '\n' + kernelLine,
                true);
        }
    }
}

void AppendLaunchCheckCounts(
    const ipc::ConfigureRequest& config, const std::map<ReportTool, LaunchCheckCounts>& counts, std::string& text)
{
    constexpr std::array tools{
        std::pair{ipc::ToolId::MEMCHECK, ReportTool::MEMCHECK},
        std::pair{ipc::ToolId::INITCHECK, ReportTool::INITCHECK},
        std::pair{ipc::ToolId::RACECHECK, ReportTool::RACECHECK},
        std::pair{ipc::ToolId::SYNCCHECK, ReportTool::SYNCCHECK},
    };
    for (const auto& [id, tool] : tools) {
        if (std::none_of(
                config.tools.begin(), config.tools.end(), [id](const auto& request) { return request == id; })) {
            continue;
        }
        const auto found = counts.find(tool);
        const auto count = found == counts.end() ? LaunchCheckCounts{} : found->second;
        text += std::string("checker=") + ipc::ToolName(id) + " check_complete=" + std::to_string(count.complete) +
                " check_incomplete=" + std::to_string(count.incomplete) + '\n';
    }
}

class SessionReports {
public:
    SessionReports(OutputSink& output, uint64_t sessionId, const ipc::ConfigureRequest& configure)
        : output_(output), sessionId_(sessionId), configure_(configure)
    {}

    void Collect(SessionListener& listener, pid_t child, ipc::DeadlineMs firstDeadline, int timeoutMs)
    {
        std::string error;
        try {
            failed_ = !AcceptPeers(listener, child, firstDeadline, timeoutMs, error);
        } catch (const std::exception& exception) {
            failed_ = true;
            error = exception.what();
        }
        listener.Close();
        for (const auto& peer : peers_) {
            peer->Join();
        }
        if (!anyReady_.load()) {
            ASCTOOL_DEBUG("[UDS] phase=handshake result=failed");
            if (peers_.size() == 1 && !peers_.front()->failure.empty()) {
                error = peers_.front()->failure;
            }
            output_.Detail("handshake=missing reason=\"" + error + "\"");
        } else if (failed_) {
            output_.Detail("UDS collection failed: " + error);
        }
    }

    ReportState Emit(pid_t child) const
    {
        ReportState state;
        state.failed = !anyReady_.load() || failed_;
        bool filterFailed = false;
        SessionTotals totals;
        const bool grouped = std::any_of(
            peers_.begin(), peers_.end(), [child](const auto& peer) { return peer->pid != child && peer->ready; });
        const bool showSummary = std::any_of(
            peers_.begin(), peers_.end(), [](const auto& peer) { return peer->ready && !peer->report.summaryOnly; });
        if (showSummary) {
            output_.Report("========= NPU-CHECK\n", true);
        }
        for (const auto& peer : peers_) {
            EmitPeer(*peer, grouped);
            CollectTotals(*peer, grouped, totals);
            AccumulateReportState(*peer, state);
            filterFailed = filterFailed || peer->report.filterFailed;
        }
        const bool canReportNames = configure_.filter.HasList() && !state.failed;
        state.failed = state.failed || filterFailed;
        state.launchAnalysisIncomplete = totals.commonFailures != 0 ||
                                         std::any_of(totals.checks.begin(), totals.checks.end(), [](const auto& entry) {
                                             return entry.second.incomplete != 0;
                                         });
        if (anyReady_) {
            const bool filterEmpty = configure_.filter.Enabled() && !state.failed &&
                                     std::all_of(peers_.begin(), peers_.end(), [](const auto& peer) {
                                         return peer->report.receivedSessionStats && peer->report.filterEmpty;
                                     });
            if (canReportNames) {
                KernelMatchSummary summary(*configure_.filter.name);
                bool valid = true;
                for (const auto& peer : peers_) {
                    if (!peer->report.receivedSessionStats || !summary.Merge(peer->report.kernelMatches)) {
                        if (!filterFailed) {
                            output_.Detail("Missing or invalid kernel match report");
                        }
                        valid = false;
                        state.failed = true;
                        break;
                    }
                }
                if (valid) {
                    output_.Report(summary.Warnings(), true);
                }
            } else if (filterEmpty) {
                output_.Report(
                    "[WARNING] No kernels matched the specified filters. "
                    "No kernels were selected for correctness checking.\n",
                    true);
            }
            std::string text;
            if (!filterEmpty && !totals.hasLaunch && !state.failed && !state.instrumentationFailed &&
                !state.truncated) {
                text += "========= WARNING: No kernel launches were checked.\n"
                        "=========          The application may not have launched any kernels,\n"
                        "=========          or the launch path may not be supported by npu-check.\n\n";
            }
            totals.summary.Append(grouped, text);
            AppendReportSummaries(totals.diagnostics, &text);
            text += "common_stage_incomplete=" + std::to_string(totals.commonFailures) + '\n';
            AppendLaunchCheckCounts(configure_, totals.checks, text);
            output_.Report(text, showSummary);
            EmitAnalysisStatus(state.launchAnalysisIncomplete, grouped, showSummary);
        }
        return state;
    }

private:
    static void CollectReasons(const PeerReport& peer, const ipc::LaunchReport& launch, LaunchSummary& summary)
    {
        const auto common = peer.report.commonLaunches.find(launch.launchId);
        const bool commonFailed =
            common != peer.report.commonLaunches.end() && !common->second.analysisComplete.value_or(false);
        const auto& identity = common == peer.report.commonLaunches.end() ? launch : common->second;
        const auto checker = ipc::CheckerName(launch.tool);
        if (launch.incompleteReasons.empty() && !commonFailed) {
            summary.AddIncomplete(peer.pid, identity, "checker_analysis", "unknown", checker);
        }
        for (const auto& reason : launch.incompleteReasons) {
            summary.AddIncomplete(peer.pid, identity, "checker_analysis", reason, checker);
        }
    }

    void CollectTotals(const PeerReport& peer, bool grouped, SessionTotals& totals) const
    {
        CheckerTerminals terminals;
        Summaries diagnostics;
        totals.hasLaunch = totals.hasLaunch || !peer.report.commonLaunches.empty();
        for (const auto& launch : peer.report.launchReports) {
            totals.hasLaunch = totals.hasLaunch || launch.launchId != 0;
            if (launch.analysisComplete.has_value()) {
                const auto key = std::make_pair(launch.launchId, launch.tool);
                if (!terminals.emplace(key, *launch.analysisComplete).second) {
                    continue;
                }
                if (!*launch.analysisComplete) {
                    CollectReasons(peer, launch, totals.summary);
                }
            }
            if (launch.counts.HasDiagnostics()) {
                diagnostics[launch.tool] += launch.counts;
                totals.diagnostics[launch.tool] += launch.counts;
            }
        }
        CompleteMissingChecks(peer, configure_, output_, terminals, totals);
        LaunchCounts checks;
        for (const auto& [key, complete] : terminals) {
            auto& count = checks[key.second];
            auto& global = totals.checks[key.second];
            if (complete) {
                ++count.complete;
                ++global.complete;
            } else {
                ++count.incomplete;
                ++global.incomplete;
            }
        }
        if (grouped && peer.ready) {
            totals.summary.AddProcess(peer.pid, configure_, checks, diagnostics);
        }
    }

    void EmitAnalysisStatus(bool incomplete, bool grouped, bool showSummary) const
    {
        const std::string_view status =
            incomplete ? "status=incomplete analysis_complete=false" : "status=complete analysis_complete=true";
        if (grouped) {
            output_.Report(std::string(status) + '\n', showSummary);
            return;
        }
        if (peers_.size() != 1 || !peers_.front()->report.receivedSessionStats) {
            output_.Report(std::string(status) + '\n', showSummary);
            return;
        }
        const auto& report = peers_.front()->report;
        auto text = report.result;
        // Keep the final report's transport counters on the same line for report consumers.
        constexpr std::string_view completePrefix = "\nstatus=complete ";
        constexpr std::string_view incompletePrefix = "\nstatus=incomplete ";
        const auto completeStart = text.rfind(completePrefix);
        const auto start = completeStart == std::string::npos ? text.rfind(incompletePrefix) : completeStart;
        const auto lineEnd = start == std::string::npos ? start : text.find('\n', start + 1);
        constexpr std::string_view field = " analysis_complete=";
        const auto fieldStart = start == std::string::npos ? start : text.find(field, start);
        if (fieldStart != std::string::npos && fieldStart < lineEnd) {
            const auto fieldEnd = text.find_first_of(" \n", fieldStart + field.size());
            text.erase(fieldStart, fieldEnd == std::string::npos ? fieldEnd : fieldEnd - fieldStart);
            const auto statusEnd = text.find(' ', start + 1);
            text.replace(start + 1, statusEnd - start - 1, status);
        } else {
            text += std::string(status) + '\n';
        }
        output_.Report(text, !report.summaryOnly);
    }

    static void AccumulateReportState(const PeerReport& peer, ReportState& state)
    {
        state.failed = state.failed || peer.report.deliveryFailed || peer.report.launchInternalError ||
                       !peer.failure.empty() || peer.report.status != ReportStatus::CLOSED;
        state.hasErrors =
            state.hasErrors ||
            std::any_of(peer.report.launchReports.begin(), peer.report.launchReports.end(), [](const auto& launch) {
                return launch.counts.errors != 0 || launch.counts.hazards != 0;
            });
        state.truncated = state.truncated || peer.report.resultTruncated;
        state.analysisIncompleteWithoutNotice =
            state.analysisIncompleteWithoutNotice ||
            (peer.report.analysisIncomplete && !peer.report.hasAnalysisNotice && !peer.report.instrumentationFailed);
        state.instrumentationFailed = state.instrumentationFailed || peer.report.instrumentationFailed;
    }

    bool AcceptPeers(
        SessionListener& listener, pid_t child, ipc::DeadlineMs firstDeadline, int timeoutMs, std::string& error)
    {
        constexpr int CHILD_STATUS_POLL_MS = 20;
        constexpr auto waitOptions =
            static_cast<unsigned>(WEXITED) | static_cast<unsigned>(WNOHANG) | static_cast<unsigned>(WNOWAIT);
        while (true) {
            // Do not reap the root while authorizing connections against its PID.
            siginfo_t info{};
            if (waitid(P_PID, static_cast<id_t>(child), &info, static_cast<int>(waitOptions)) < 0) {
                if (errno == EINTR) {
                    continue;
                }
                error = "child exited before injection handshake";
                return true; // waitpid remains the authority for direct-child exit status.
            }
            if (info.si_pid == child) {
                error = "child exited before injection handshake";
                return true;
            }
            JoinFinishedPeers();
            const bool ready = anyReady_.load();
            if (!ready && ipc::MonotonicNowMs() >= firstDeadline) {
                // A receiver may already have read Ready before the deadline but still be publishing its state.
                // Drain only the outstanding handshakes; their I/O already has the original deadline.
                if (HandshakeInProgress()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(CHILD_STATUS_POLL_MS));
                    continue;
                }
                if (anyReady_) {
                    continue;
                }
                error = "no process completed the handshake before the deadline";
                return true;
            }
            const auto pollDeadline = ipc::DeadlineAfterMs(CHILD_STATUS_POLL_MS);
            AcceptedPeer accepted;
            if (!listener.Accept(
                    child, ready ? pollDeadline : std::min(pollDeadline, firstDeadline), accepted, error)) {
                return false;
            }
            if (accepted.connection.Get() >= 0) {
                StartPeer(std::move(accepted), ready ? ipc::DeadlineAfterMs(timeoutMs) : firstDeadline);
            }
        }
    }

    bool HandshakeInProgress() const
    {
        return std::any_of(peers_.begin(), peers_.end(), [](const auto& peer) { return !peer->handshakeDone.load(); });
    }

    void JoinFinishedPeers()
    {
        for (const auto& peer : peers_) {
            if (peer->finished) {
                peer->Join();
            }
        }
    }

    void StartPeer(AcceptedPeer accepted, ipc::DeadlineMs deadline)
    {
        peers_.push_back(std::make_unique<PeerReport>(accepted.pid));
        auto& peer = *peers_.back();
        peer.receiver = std::thread([this, &peer, accepted = std::move(accepted), deadline]() mutable {
            try {
                ReceivePeer(peer, std::move(accepted.connection), deadline);
            } catch (const std::exception& exception) {
                peer.failure = exception.what();
            }
            peer.handshakeDone = true;
            peer.finished = true;
        });
    }

    void ReceivePeer(PeerReport& peer, UniqueFd fd, ipc::DeadlineMs deadline)
    {
        ipc::UdsClient client;
        if (!client.ConfigureAccepted(
                fd.Release(), sessionId_, static_cast<uint32_t>(peer.pid), deadline, configure_, peer.failure)) {
            return;
        }
        peer.ready = true;
        anyReady_ = true;
        peer.handshakeDone = true;
        ReceiveReport(client, output_, peer.report);
        if (peer.report.initcheckOrderUncertain) {
            for (auto& launch : peer.report.launchReports) {
                ipc::ApplyInitcheckOrderUncertainty(launch);
            }
        }
    }

    void EmitPeer(const PeerReport& peer, bool grouped) const
    {
        if (!peer.ready) {
            return;
        }
        const auto& report = peer.report;
        const std::string pid = std::to_string(peer.pid);
        if (grouped) {
            output_.Report(
                "==================== BEGIN NPU-CHECK REPORT | PID " + pid + " ====================\n", true);
        }
        CheckerTerminals terminals;
        for (const auto& launch : report.launchReports) {
            if (launch.analysisComplete.has_value() &&
                !terminals.emplace(std::make_pair(launch.launchId, launch.tool), *launch.analysisComplete).second) {
                continue;
            }
            if (!launch.diagnostics.empty()) {
                output_.Report(launch.diagnostics, true);
            }
        }
        if (grouped) {
            output_.Report(
                "===================== END NPU-CHECK REPORT | PID " + pid + " =====================\n", true);
        }
    }

    OutputSink& output_;
    uint64_t sessionId_;
    const ipc::ConfigureRequest& configure_;
    std::atomic<bool> anyReady_{false};
    bool failed_ = false;
    std::vector<std::unique_ptr<PeerReport>> peers_;
};

void KillProcessGroupAndWait(pid_t child)
{
    if (kill(-child, SIGKILL) != 0) {
        (void)kill(child, SIGKILL);
    }
    (void)waitpid(child, nullptr, 0);
}

int FinishApplication(
    const Options& options, OutputSink& output, const ReportState& report, int childStatus, bool childStatusAvailable,
    ResultSummary& summary)
{
    if (report.truncated) {
        output.Sanitizer("report truncated: the diagnostic buffer reached its size limit", true);
    }
    if (report.analysisIncompleteWithoutNotice) {
        output.Sanitizer("analysis incomplete: some device accesses could not be checked", true);
    }
    summary.truncated = report.truncated;
    summary.instrumentationFailed = report.instrumentationFailed;
    if (options.tools.size() == 1) {
        summary.singleTool = options.tools.front();
    }
    summary.childExit = childStatusAvailable ? FormatChildExit(childStatus) : "unknown";
    if (report.failed || report.instrumentationFailed || !childStatusAvailable) {
        summary.outcome = Outcome::INFRA_FAILED;
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    summary.hasErrors = report.hasErrors ? 1 : 0;
    summary.outcome = report.launchAnalysisIncomplete ? Outcome::CHECK_INCOMPLETE : Outcome::FORWARDED;
    return summary.exit = 0;
}

bool WaitForChild(pid_t child, OutputSink& output, int& childStatus)
{
    while (waitpid(child, &childStatus, 0) < 0) {
        if (errno != EINTR) {
            output.Detail(std::string("waitpid: ") + std::strerror(errno));
            return false;
        }
    }
    return true;
}

struct Session {
    ~Session()
    {
        // Delete only the private mkdtemp directory. A caller-supplied --work-dir belongs to the caller.
        if (!directory.empty()) {
            boost::system::error_code error;
            boost::filesystem::remove_all(directory, error);
        }
    }

    std::string directory;
    uint64_t id = 0;
    std::string workDir;
    std::string udsName;
};

struct SummaryGuard {
    const ResultSummary& summary;
    ~SummaryGuard()
    {
        LogResultSummary(summary);
        const std::string notice = ScreenNotice(summary);
        if (!notice.empty()) {
            std::cerr << notice << '\n';
        }
    }
};

int CollectApplication(
    const Options& options, OutputSink& output, SessionListener& listener, uint64_t sessionId,
    SignalBlocker& signalBlocker, UniqueFd consoleRead, pid_t child, ipc::DeadlineMs handshakeDeadline,
    ResultSummary& summary)
{
    std::string error;
    SignalForwarder signalForwarder(child, error);
    if (!signalForwarder.Good()) {
        output.Detail(error);
        KillProcessGroupAndWait(child);
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    if (!signalBlocker.Restore(error)) {
        output.Detail(error);
        KillProcessGroupAndWait(child);
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }

    const auto configure = BuildConfigureRequest(options);
    std::string toolNames;
    for (const auto toolId : options.tools) {
        toolNames += (toolNames.empty() ? "" : ",");
        toolNames += npucheck::ipc::ToolName(toolId);
    }

    ASCTOOL_DEBUG(
        "[CLI] session=%llu tools=%s app_pid=%d app_pgid=%d", static_cast<unsigned long long>(sessionId),
        toolNames.c_str(), static_cast<int>(child), static_cast<int>(child));
    std::atomic<bool> childExited{false};
    std::thread consoleReader(
        [&output, &childExited, fd = std::move(consoleRead)] { ReadConsole(output, childExited, fd); });

    SessionReports reports(output, sessionId, configure);
    reports.Collect(listener, child, handshakeDeadline, options.handshakeTimeoutMs);
    int childStatus = 0;
    const bool childStatusAvailable = WaitForChild(child, output, childStatus);
    childExited = true;
    consoleReader.join();
    return FinishApplication(options, output, reports.Emit(child), childStatus, childStatusAvailable, summary);
}

int LaunchApplication(
    const Options& options, const std::string& libraryPath, const Session& session, SessionListener& listener,
    OutputSink& output, ResultSummary& summary)
{
    ASCTOOL_DEBUG("[INJECTION] library=%s result=resolved", libraryPath.c_str());
    std::string error;
    int consolePipe[2] = {-1, -1};
    if (pipe2(consolePipe, O_CLOEXEC) != 0) {
        output.Detail(std::string("pipe2: ") + std::strerror(errno));
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    UniqueFd consoleRead(consolePipe[0]);
    UniqueFd consoleWrite(consolePipe[1]);
    SignalBlocker signalBlocker(error);
    if (!signalBlocker.Good()) {
        output.Detail(error);
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }

    // T0 必须取在 fork 之前的最后一步。
    //
    // 用户感知的是"从敲回车到应用真正开跑"这一整段，其中最不可控的恰恰是 exec 与
    // CANN 动态库加载。若把起点挪到 fork 之后、甚至 connect 成功之后，这段耗时就不
    // 占预算，用户设定的超时形同虚设。
    const npucheck::ipc::DeadlineMs handshakeDeadline = npucheck::ipc::DeadlineAfterMs(options.handshakeTimeoutMs);

    const pid_t child = fork();
    if (child < 0) {
        output.Detail(std::string("fork: ") + std::strerror(errno));
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    if (child == 0) {
        listener.Close();
        ExecApplication(
            options, libraryPath, session.udsName, session.id, session.workDir, signalBlocker, consoleRead,
            consoleWrite);
    }
    consoleWrite.Reset();
    if (setpgid(child, child) != 0 && errno != EACCES && errno != ESRCH) {
        output.Detail(std::string("setpgid: ") + std::strerror(errno));
        (void)kill(child, SIGKILL);
        (void)waitpid(child, nullptr, 0);
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    return CollectApplication(
        options, output, listener, session.id, signalBlocker, std::move(consoleRead), child, handshakeDeadline,
        summary);
}

} // namespace

int RunApplication(const Options& options, const std::string& libraryPath)
{
    ResultSummary summary;
    const SummaryGuard guard{summary};
    Session session;
    std::string error;
    if (!PrepareSession(options, session.directory, session.id, session.workDir, session.udsName, error)) {
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    OutputSink output(options.logFile);
    if (!output.Good()) {
        LogInfraDetail("cannot open '" + options.logFile + "' for writing");
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    SessionListener listener;
    if (!listener.Open(session.udsName, error)) {
        output.Detail(error);
        return summary.exit = INFRASTRUCTURE_ERROR_EXIT_CODE;
    }
    return LaunchApplication(options, libraryPath, session, listener, output, summary);
}

} // namespace npucheck

/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "report/pipe_trace_finalizer.h"
#include "common/trace_writer.h"
#include "compute/biu/biu_pipeline.h"

#include <boost/filesystem.hpp>
#include <boost/json.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/system/error_code.hpp>

#include "file_io.h"
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace npucompute::cli {
namespace {

struct TraceEvent {
    std::optional<std::string> color;
    double duration = 0.0;
    std::string name;
    std::string phase;
    std::string pid;
    std::string tid;
    double timestamp = 0.0;
    std::optional<std::string> argsJson;
    bool isMark = false;
};

struct RawBiuFragment {
    std::shared_ptr<const aclptiTraceRegionNames> traceRegionNames;
    BiuClockConfig clocks;
    std::vector<BiuRawChannelInfo> channels;
    uint64_t fileBytes = 0;
};

struct Fragment {
    std::string processName;
    std::size_t processOrdinal = 0;
    uint64_t resultSequence = 0;
    uint64_t replayId = 0;
    int32_t deviceId = -1;
    std::string file;
    uint64_t expectedEventCount = 0;
    std::optional<RawBiuFragment> rawBiu;
    std::vector<TraceEvent> events;
};

bool Fail(const std::string& message, std::string* error)
{
    if (error != nullptr) {
        *error = message;
    }
    return false;
}

bool ParseUint64(const std::string& value, uint64_t* result)
{
    if (value.empty() || result == nullptr || value.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    try {
        std::size_t consumed = 0;
        const unsigned long long parsed = std::stoull(value, &consumed, 10);
        if (consumed != value.size()) {
            return false;
        }
        *result = static_cast<uint64_t>(parsed);
        return true;
    } catch (...) {
        return false;
    }
}

bool ReadJson(const boost::filesystem::path& path, boost::property_tree::ptree* root, std::string* error)
{
    try {
        constexpr std::size_t bytesPerMiB = std::size_t{1024} * 1024U;
        constexpr std::size_t maxManifestBytes = 64U * bytesPerMiB;
        std::string content;
        if (!asctools::security::ReadTextFile(path.string(), content, maxManifestBytes)) {
            return Fail("read PipeTrace manifest failed: " + path.string(), error);
        }
        std::istringstream input(content);
        boost::property_tree::read_json(input, *root);
        return true;
    } catch (const std::exception& exception) {
        return Fail("parse JSON failed: " + path.string() + ": " + exception.what(), error);
    }
}

bool IsSafeFragmentName(const std::string& name)
{
    const boost::filesystem::path path(name);
    return !name.empty() && path == path.filename() && name != "." && name != ".." && name[0] != '.';
}

auto OpenFragment(const boost::filesystem::path& path)
{
    const auto closeFile = [](std::FILE* file) { std::fclose(file); };
    return std::unique_ptr<std::FILE, decltype(closeFile)>(
        asctools::security::OpenBinaryFile(path.string(), asctools::security::BinaryFileMode::Read), closeFile);
}

bool ReadFragmentJson(const boost::filesystem::path& path, boost::json::value& json, std::string* error)
{
    const auto input = OpenFragment(path);
    if (!input) {
        return Fail("open PipeTrace fragment failed: " + path.string(), error);
    }
    boost::json::parse_options options;
    options.numbers = boost::json::number_precision::precise;
    boost::json::stream_parser parser({}, options);
    constexpr std::size_t readChunkBytes = 4096U;
    std::array<char, readChunkBytes> buffer{};
    while (const auto count = std::fread(buffer.data(), 1, buffer.size(), input.get())) {
        parser.write(buffer.data(), count);
    }
    if (std::ferror(input.get()) != 0) {
        return Fail("read PipeTrace fragment failed: " + path.string(), error);
    }
    parser.finish();
    json = parser.release();
    return true;
}

bool ReadFragment(const boost::filesystem::path& path, Fragment* fragment, std::string* error)
{
    try {
        boost::json::value json;
        if (!ReadFragmentJson(path, json, error)) {
            return false;
        }
        const auto& root = json.as_object();
        if (root.at("displayTimeUnit").as_string() != "ns" || root.at("profilingType").as_string() != "op" ||
            root.at("schemaVersion").to_number<int>() != 1) {
            return Fail("PipeTrace fragment header is invalid: " + path.string(), error);
        }
        for (const auto& item : root.at("traceEvents").as_array()) {
            const auto& node = item.as_object();
            TraceEvent event;
            if (const auto* color = node.if_contains("cname")) {
                event.color = std::string(color->as_string());
            }
            event.duration = node.at("dur").to_number<double>();
            event.name = std::string(node.at("name").as_string());
            event.phase = std::string(node.at("ph").as_string());
            event.pid = std::string(node.at("pid").as_string());
            event.tid = std::string(node.at("tid").as_string());
            event.timestamp = node.at("ts").to_number<double>();
            event.isMark = event.name != event.tid;
            if (const auto* args = node.if_contains("args")) {
                event.isMark =
                    event.isMark || args->as_object().contains("trace_id") || args->as_object().contains("markstamp");
                event.argsJson = boost::json::serialize(args->as_object());
            }
            if (event.phase != "X" || event.pid.empty() || event.name.empty() || event.tid.empty() ||
                !ValidBiuEventTime(event.timestamp, event.duration)) {
                return Fail("PipeTrace fragment event is invalid: " + path.string(), error);
            }
            fragment->events.push_back(std::move(event));
        }
    } catch (const std::exception& exception) {
        return Fail("PipeTrace fragment is incomplete: " + path.string() + ": " + exception.what(), error);
    }
    if (fragment->events.size() != fragment->expectedEventCount) {
        return Fail("PipeTrace fragment event count mismatch: " + path.string(), error);
    }
    return true;
}

// Raw artifacts contain length-prefixed callback fragments in manifest channel order.
bool ReadGapFragments(const boost::property_tree::ptree& node, BiuRawChannelInfo& channel)
{
    const auto gaps = node.get_child_optional("gapBeforeFragments");
    if (!gaps) {
        return true;
    }
    if (!gaps->data().empty()) {
        return false;
    }
    for (const auto& entry : *gaps) {
        uint64_t index = 0;
        if (!entry.first.empty() || !ParseUint64(entry.second.get_value<std::string>(), &index) ||
            index >= channel.fragmentCount ||
            (!channel.gapBeforeFragments.empty() && index <= channel.gapBeforeFragments.back())) {
            return false;
        }
        channel.gapBeforeFragments.push_back(index);
    }
    return true;
}

bool ReadRawBiuMetadata(const boost::property_tree::ptree& node, RawBiuFragment& raw)
{
    if (const auto table = node.get_child_optional("traceRegionNames")) {
        auto names = std::make_shared<aclptiTraceRegionNames>();
        for (const auto& entry : *table) {
            const auto pipe = entry.second.get<unsigned int>("pipe");
            const auto id = entry.second.get<unsigned int>("id");
            if (pipe > static_cast<unsigned int>(BiuPipe::Fixp) || id > 0x3ffU ||
                !names
                     ->emplace(
                         std::make_pair(static_cast<BiuPipe>(pipe), static_cast<uint16_t>(id)),
                         entry.second.get<std::string>("name"))
                     .second) {
                return false;
            }
        }
        raw.traceRegionNames = std::move(names);
    }
    raw.clocks.syscntFrequencyHz = node.get<double>("syscntFrequencyHz");
    raw.clocks.aicFrequencyHz = node.get<double>("aicFrequencyHz");
    raw.clocks.aivFrequencyHz = node.get<double>("aivFrequencyHz");
    std::set<aclptiPipelineKey> keys;
    for (const auto& entry : node.get_child("channels")) {
        const auto group = entry.second.get<unsigned int>("groupId");
        const auto core = entry.second.get<unsigned int>("coreKind");
        uint64_t bytes = 0;
        uint64_t fragmentCount = 0;
        const uint64_t available = std::numeric_limits<uint64_t>::max() - raw.fileBytes;
        if (group > 5U || core > static_cast<unsigned int>(aclptiBiuCoreKind::Aiv1) ||
            !ParseUint64(entry.second.get<std::string>("bytes"), &bytes) || bytes > available ||
            !ParseUint64(entry.second.get<std::string>("fragmentCount"), &fragmentCount) || fragmentCount == 0 ||
            fragmentCount > bytes || fragmentCount > (available - bytes) / BIU_FRAGMENT_HEADER_BYTES) {
            return false;
        }
        const aclptiPipelineKey key{static_cast<uint8_t>(group), static_cast<aclptiBiuCoreKind>(core)};
        if (!keys.insert(key).second) {
            return false;
        }
        BiuRawChannelInfo channel{key, bytes, fragmentCount, {}};
        if (!ReadGapFragments(entry.second, channel)) {
            return false;
        }
        raw.channels.push_back(std::move(channel));
        raw.fileBytes += bytes + fragmentCount * BIU_FRAGMENT_HEADER_BYTES;
    }
    return !raw.channels.empty();
}

bool ReadFragmentMetadata(const boost::property_tree::ptree& node, Fragment& fragment)
{
    if (!ParseUint64(node.get<std::string>("resultSequence"), &fragment.resultSequence) ||
        !ParseUint64(node.get<std::string>("replayId"), &fragment.replayId)) {
        return false;
    }
    fragment.deviceId = node.get<int32_t>("deviceId");
    fragment.file = node.get<std::string>("file");
    if (fragment.deviceId < 0 || !IsSafeFragmentName(fragment.file)) {
        return false;
    }
    if (const auto raw = node.get_child_optional("biuRaw")) {
        if (boost::filesystem::path(fragment.file).extension() != ".bin") {
            return false;
        }
        return ReadRawBiuMetadata(*raw, fragment.rawBiu.emplace());
    }
    return ParseUint64(node.get<std::string>("eventCount"), &fragment.expectedEventCount);
}

bool ReadBiuFragments(
    std::FILE& input, const BiuRawChannelInfo& channel, uint8_t* destination, std::vector<std::size_t>& byteBreaks)
{
    uint64_t written = 0;
    std::size_t nextGap = 0;
    std::array<unsigned char, BIU_FRAGMENT_HEADER_BYTES> header{};
    for (uint64_t i = 0; i < channel.fragmentCount; ++i) {
        if (nextGap < channel.gapBeforeFragments.size() && channel.gapBeforeFragments[nextGap] == i) {
            byteBreaks.push_back(static_cast<std::size_t>(written));
            ++nextGap;
        }
        if (std::fread(header.data(), 1, header.size(), &input) != header.size()) {
            return false;
        }
        const unsigned int fragmentSize =
            static_cast<unsigned int>(header[0]) | (static_cast<unsigned int>(header[1]) << 8U);
        if (fragmentSize == 0 || fragmentSize > channel.bytes - written ||
            std::fread(destination + written, 1, fragmentSize, &input) != fragmentSize) {
            return false;
        }
        written += fragmentSize;
    }
    return written == channel.bytes;
}

void DecodeContinuousSpan(
    const uint8_t* bytes, std::size_t begin, std::size_t end, bool afterGap, std::vector<uint32_t>& words,
    std::size_t& written)
{
    if (afterGap) {
        begin += FindIndependentBiuStamp(bytes + begin, end - begin);
    }
    // Compact in place: the output never overtakes unread input, including at a changed byte phase.
    while (end - begin >= sizeof(uint32_t)) {
        const uint32_t word = static_cast<uint32_t>(bytes[begin]) | (static_cast<uint32_t>(bytes[begin + 1U]) << 8U) |
                              (static_cast<uint32_t>(bytes[begin + 2U]) << 16U) |
                              (static_cast<uint32_t>(bytes[begin + 3U]) << 24U);
        words[written++] = word;
        begin += sizeof(uint32_t);
    }
}

bool ReadBiuWords(
    std::FILE& input, const BiuRawChannelInfo& channel, std::vector<uint32_t>& words,
    std::vector<std::size_t>& wordBreaks)
{
    constexpr std::size_t wordBytes = sizeof(uint32_t);
    const auto storedWords = channel.bytes / wordBytes + (channel.bytes % wordBytes != 0U ? 1U : 0U);
    if (storedWords > words.max_size()) {
        return false;
    }
    words.resize(static_cast<std::size_t>(storedWords));
    auto* bytes = reinterpret_cast<uint8_t*>(words.data());
    std::vector<std::size_t> byteBreaks;
    if (!ReadBiuFragments(input, channel, bytes, byteBreaks)) {
        return false;
    }
    std::size_t begin = 0;
    std::size_t written = 0;
    bool afterGap = false;
    for (const auto end : byteBreaks) {
        DecodeContinuousSpan(bytes, begin, end, afterGap, words, written);
        wordBreaks.push_back(written);
        begin = end;
        afterGap = true;
    }
    DecodeContinuousSpan(bytes, begin, static_cast<std::size_t>(channel.bytes), afterGap, words, written);
    words.resize(written);
    return true;
}

void RecordTransportGaps(const Fragment& fragment, const BiuRawChannelInfo& channel, std::vector<std::string>* issues)
{
    if (channel.gapBeforeFragments.empty()) {
        return;
    }
    std::ostringstream message;
    message << "partial BIU trace: transport discontinuity: device=" << fragment.deviceId
            << " replay=" << fragment.replayId << " group=" << static_cast<unsigned int>(channel.key.groupId)
            << " core=" << static_cast<unsigned int>(channel.key.coreKind)
            << " gaps=" << channel.gapBeforeFragments.size()
            << " first_fragment=" << channel.gapBeforeFragments.front();
    if (issues != nullptr) {
        issues->push_back(message.str());
    } else {
        std::fprintf(stderr, "[WARNING] npu-compute: %s\n", message.str().c_str());
    }
}

bool ReadRawBiuChannels(
    const boost::filesystem::path& path, const Fragment& fragment, BiuPipelineReplay& replay, std::string* error,
    std::vector<std::string>* issues)
{
    const auto& raw = *fragment.rawBiu;
    const auto input = OpenFragment(path);
    if (!input) {
        return Fail("open raw BIU artifact failed: " + path.string(), error);
    }
    struct stat status {};
    if (::fstat(::fileno(input.get()), &status) != 0 || status.st_size < 0 ||
        static_cast<uint64_t>(status.st_size) != raw.fileBytes) {
        return Fail("raw BIU artifact length mismatch: " + path.string(), error);
    }
    for (const auto& channel : raw.channels) {
        constexpr size_t wordBytes = sizeof(uint32_t);
        const uint64_t remainder = channel.bytes % wordBytes;
        auto& words = replay.channels[channel.key];
        auto& breaks = replay.channelBreaks[channel.key];
        if (!ReadBiuWords(*input, channel, words, breaks)) {
            return Fail("read raw BIU channel failed: " + path.string(), error);
        }
        RecordTransportGaps(fragment, channel, issues);
        if (remainder != 0 && channel.gapBeforeFragments.empty()) {
            std::fprintf(
                stderr,
                "[WARNING] npu-compute: BIU device=%d replay=%llu group=%u core=%u total=%llu B, "
                "discarding %llu trailing bytes (stream length is not a multiple of 4 B)\n",
                fragment.deviceId, static_cast<unsigned long long>(fragment.replayId),
                static_cast<unsigned int>(channel.key.groupId), static_cast<unsigned int>(channel.key.coreKind),
                static_cast<unsigned long long>(channel.bytes), static_cast<unsigned long long>(remainder));
        }
        if (words.empty()) {
            replay.channels.erase(channel.key);
            replay.channelBreaks.erase(channel.key);
        }
    }
    return true;
}

void RecordBiuChannelFailures(const Fragment& fragment, const BiuParseStats& stats, std::vector<std::string>* issues)
{
    const auto reportIssue = [issues](const std::string& message) {
        if (issues != nullptr) {
            issues->push_back(message);
        } else {
            std::fprintf(stderr, "[WARNING] npu-compute: %s\n", message.c_str());
        }
    };
    for (const auto& failure : stats.channelFailures) {
        std::ostringstream message;
        message << "partial BIU trace: device=" << fragment.deviceId << " replay=" << fragment.replayId
                << " group=" << static_cast<unsigned int>(failure.key.groupId)
                << " core=" << static_cast<unsigned int>(failure.key.coreKind)
                << " status=" << static_cast<int>(failure.status) << " word_offset=" << failure.wordOffset
                << " retained_events=" << failure.retainedEvents;
        if (failure.resumeWordOffset) {
            message << " resume_word_offset=" << *failure.resumeWordOffset;
        }
        reportIssue(message.str());
    }
    for (const auto& [key, dropped] : stats.invalidEventTimes) {
        std::ostringstream message;
        message << "partial BIU trace: invalid event timing: device=" << fragment.deviceId
                << " replay=" << fragment.replayId << " group=" << static_cast<unsigned int>(key.groupId)
                << " core=" << static_cast<unsigned int>(key.coreKind)
                << " first_word_offset=" << dropped.firstWordOffset << " count=" << dropped.count;
        reportIssue(message.str());
    }
}

bool DecodeRawBiuFragment(
    const boost::filesystem::path& path, Fragment& fragment, std::string* error, std::vector<std::string>* issues)
{
    try {
        BiuPipelineReplay replay;
        replay.deviceId = fragment.deviceId;
        replay.traceRegionNames = fragment.rawBiu->traceRegionNames;
        replay.format = aclptiBiuFormat::Chip6;
        if (!ReadRawBiuChannels(path, fragment, replay, error, issues)) {
            return false;
        }
        BiuParseStats stats;
        const auto status = ParsePipelineReplay(
            fragment.replayId, replay, fragment.rawBiu->clocks,
            [&fragment](const BiuTraceEvent& event) {
                fragment.events.push_back(
                    {event.color.empty() ? BiuTracePipeColor(event.pipe) : event.color, event.durationUs, event.name,
                     "X", BiuTraceProcessId(event.channel), BiuTracePipeName(event.pipe), event.startUs,
                     BiuTraceArgs(event), event.isDfx});
                return ACLPTI_SUCCESS;
            },
            &stats);
        RecordBiuChannelFailures(fragment, stats, issues);
        if (stats.incompleteIntervalCount != 0) {
            std::fprintf(
                stderr, "[WARNING] npu-compute: BIU device=%d replay=%llu skipped %llu incomplete intervals\n",
                fragment.deviceId, static_cast<unsigned long long>(fragment.replayId),
                static_cast<unsigned long long>(stats.incompleteIntervalCount));
        }
        return status == ACLPTI_SUCCESS ||
               Fail("decode raw BIU artifact failed (status " + std::to_string(status) + "): " + path.string(), error);
    } catch (const std::exception& exception) {
        return Fail("decode raw BIU artifact failed: " + path.string() + ": " + exception.what(), error);
    }
}

bool ReadProcessManifest(
    const boost::filesystem::path& processDirectory, const std::string& processName, std::size_t processOrdinal,
    std::vector<Fragment>* fragments, std::string* error, std::vector<std::string>* issues)
{
    boost::property_tree::ptree root;
    if (!ReadJson(processDirectory / "manifest.json", &root, error)) {
        return false;
    }
    try {
        const auto state = root.get<std::string>("state");
        const auto status = root.get<int>("status");
        const auto version = root.get<int>("version");
        if ((version != BIU_MANIFEST_VERSION_BASE && version != BIU_MANIFEST_VERSION_WITH_GAPS) ||
            (state != "complete" && state != "failed")) {
            return Fail("BIU manifest is not complete: " + processDirectory.string(), error);
        }
        if ((state == "failed" || status != 0) && issues != nullptr) {
            issues->push_back("BIU collection failed: " + processDirectory.string());
        }
        for (const auto& item : root.get_child("fragments")) {
            Fragment fragment;
            fragment.processName = processName;
            fragment.processOrdinal = processOrdinal;
            if (!ReadFragmentMetadata(item.second, fragment)) {
                return Fail("BIU manifest contains invalid fragment metadata: " + processDirectory.string(), error);
            }
            fragments->push_back(std::move(fragment));
        }
    } catch (const std::exception& exception) {
        return Fail("BIU manifest is incomplete: " + processDirectory.string() + ": " + exception.what(), error);
    }
    return true;
}

bool ValidateProcessFiles(
    const boost::filesystem::path& processDirectory, const std::string& processName,
    const std::vector<Fragment>& fragments, std::string* error, std::vector<std::string>* issues)
{
    std::set<std::string> allowed{"manifest.json"};
    for (const Fragment& fragment : fragments) {
        if (fragment.processName == processName && !allowed.insert(fragment.file).second) {
            return Fail("BIU manifest lists a fragment more than once: " + fragment.file, error);
        }
    }
    boost::system::error_code directoryError;
    boost::filesystem::directory_iterator iterator(processDirectory, directoryError), end;
    if (directoryError) {
        return Fail("open BIU process directory failed: " + processDirectory.string(), error);
    }
    for (; iterator != end && !directoryError; iterator.increment(directoryError)) {
        boost::system::error_code itemError;
        const auto status = boost::filesystem::symlink_status(iterator->path(), itemError);
        const std::string name = iterator->path().filename().string();
        if (itemError || boost::filesystem::is_symlink(status) || !boost::filesystem::is_regular_file(status) ||
            allowed.erase(name) == 0) {
            if (issues != nullptr) {
                issues->push_back("unlisted or invalid BIU process file: " + iterator->path().string());
            }
        }
    }
    if (directoryError) {
        return Fail("iterate BIU process directory failed: " + processDirectory.string(), error);
    }
    return true; // Listed fragments are checked individually before merging.
}

std::string FinalProcessId(const Fragment& fragment, const std::string& pid, bool qualify)
{
    if (!qualify) {
        return pid;
    }
    return "process" + std::to_string(fragment.processOrdinal) + ".result" + std::to_string(fragment.resultSequence) +
           ".device" + std::to_string(fragment.deviceId) + ".replay" + std::to_string(fragment.replayId) + "." + pid;
}

struct PipeTracks {
    std::vector<const TraceEvent*> busy;
    std::vector<const TraceEvent*> marks;
};

struct TraceWindow {
    double begin = std::numeric_limits<double>::max();
    double end = 0.0;
};

std::string BubbleColor(const std::string& pipe)
{
    static const std::map<std::string, std::string> colors = {
        {"FIXP", "thread_state_running"}, {"SCALAR", "rail_idle"},         {"MTE1", "thread_state_runnable"},
        {"CUBE", "rail_animation"},       {"MTE2", "thread_state_iowait"}, {"VECTOR", "startup"},
        {"MTE3", "rail_response"}};
    const auto it = colors.find(pipe);
    return it == colors.end() ? "thread_state_unknown" : it->second;
}

struct PipeIdentity {
    const std::string& pidJson;
    const std::string& pipe;
};

void WritePipeTracks(TraceWriter& trace, const PipeIdentity& identity, PipeTracks& tracks, const TraceWindow& window)
{
    const auto& pid = identity.pidJson;
    const auto& pipe = identity.pipe;
    const auto pipeTid = TraceQuote(pipe + "_PIPE");
    const auto markTid = TraceQuote(pipe + "_MARK");
    const auto bubble = pipe + "_BUBBLE";
    const auto bubbleTid = TraceQuote(bubble);
    const auto color = BubbleColor(pipe);
    const auto writeGap = [&trace, &pid, &bubbleTid, &bubble, &color](double begin, double end) {
        if (end > begin) {
            trace.Duration({pid, bubbleTid, bubble, TraceNumber(begin), TraceNumber(end - begin), color, std::nullopt});
        }
    };
    std::stable_sort(tracks.busy.begin(), tracks.busy.end(), [](const TraceEvent* lhs, const TraceEvent* rhs) {
        return lhs->timestamp < rhs->timestamp;
    });
    // Bubbles are gaps in observed busy coverage. A missing sample does not prove hardware idle.
    double cursor = window.begin;
    for (const auto* event : tracks.busy) {
        trace.Duration(
            {pid, pipeTid, event->name, TraceNumber(event->timestamp), TraceNumber(event->duration), event->color,
             event->argsJson});
        writeGap(cursor, event->timestamp);
        cursor = std::max(cursor, event->timestamp + event->duration);
    }
    if (!tracks.busy.empty()) {
        writeGap(cursor, window.end);
    }
    for (const auto* event : tracks.marks) {
        trace.Duration(
            {pid, markTid, event->name, TraceNumber(event->timestamp), TraceNumber(event->duration), event->color,
             event->argsJson});
    }
}

void WriteFragmentEvents(TraceWriter& trace, const Fragment& fragment, bool qualifyPid)
{
    // Keep replay clocks independent, but use a common window across cores within a replay.
    TraceWindow window;
    std::map<std::string, std::map<std::string, PipeTracks>> groups;
    for (const auto& event : fragment.events) {
        auto& tracks = groups[event.pid][event.tid];
        if (event.isMark) {
            tracks.marks.push_back(&event);
            continue;
        }
        const double end = event.timestamp + event.duration;
        if (!std::isfinite(end)) {
            throw std::overflow_error("invalid PipeTrace interval end");
        }
        window.begin = std::min(window.begin, event.timestamp);
        window.end = std::max(window.end, end);
        tracks.busy.push_back(&event);
    }
    static const std::vector<std::string> cubeOrder = {"FIXP", "SCALAR", "MTE1", "CUBE", "MTE2"};
    static const std::vector<std::string> vectorOrder = {"MTE2", "SCALAR", "VECTOR", "MTE3"};
    for (auto& [group, pipes] : groups) {
        const auto pid = TraceQuote(FinalProcessId(fragment, group, qualifyPid));
        const auto& order = group.find("veccore") != std::string::npos ? vectorOrder : cubeOrder;
        size_t index = 1;
        const auto emit = [&trace, &pid, &index, &window](const std::string& pipe, PipeTracks& tracks) {
            for (const auto* suffix : {"_PIPE", "_BUBBLE", "_MARK"}) {
                trace.Metadata(
                    {pid, TraceQuote(pipe + suffix), "thread_sort_index", "sort_index", std::to_string(index++)});
            }
            WritePipeTracks(trace, {pid, pipe}, tracks, window);
        };
        for (const auto& name : order) {
            const auto it = pipes.find(name);
            if (it != pipes.end()) {
                emit(it->first, it->second);
                pipes.erase(it);
            }
        }
        for (auto& [name, tracks] : pipes) {
            emit(name, tracks);
        }
    }
}

bool WriteFinalTrace(
    const boost::filesystem::path& collectionDirectory, const std::vector<Fragment>& fragments, std::string* error)
{
    const boost::filesystem::path outputPath = collectionDirectory / "PipeTrace.json";
    boost::system::error_code existsError;
    const bool outputExists = boost::filesystem::exists(outputPath, existsError);
    if (existsError && existsError.value() != ENOENT) {
        return Fail("inspect PipeTrace.json failed: " + existsError.message(), error);
    }
    if (outputExists) {
        return Fail("PipeTrace.json already exists", error);
    }
    std::unique_ptr<TraceFileOutput> output;
    try {
        output = std::make_unique<TraceFileOutput>(outputPath, TraceFilePolicy::Replace, "PipeTrace");
    } catch (const std::exception&) {
        return Fail("open final PipeTrace temporary file failed", error);
    }
    try {
        TraceWriter trace(*output, TraceLayout::Pipeline);
        const bool qualifyPid = fragments.size() > 1U;
        for (const Fragment& fragment : fragments) {
            WriteFragmentEvents(trace, fragment, qualifyPid);
        }
        trace.Finish();
        output->Close();
    } catch (const std::exception&) {
        return Fail("write final PipeTrace failed", error);
    }
    try {
        output->Publish();
    } catch (const std::exception& exception) {
        return Fail("commit final PipeTrace failed: " + std::string(exception.what()), error);
    }
    return true;
}

bool CollectProcessDirectories(
    const boost::filesystem::path& stagingRoot, std::vector<boost::filesystem::path>* processDirectories,
    std::vector<std::string>* issues, std::string* error)
{
    boost::system::error_code statusError;
    boost::filesystem::directory_iterator iterator(stagingRoot, statusError), end;
    if (statusError) {
        return Fail("open BIU staging failed: " + statusError.message(), error);
    }
    for (; iterator != end && !statusError; iterator.increment(statusError)) {
        boost::system::error_code itemError;
        const auto status = boost::filesystem::symlink_status(iterator->path(), itemError);
        if (itemError || boost::filesystem::is_symlink(status) || !boost::filesystem::is_directory(status)) {
            if (issues != nullptr) {
                issues->push_back("invalid BIU staging item: " + iterator->path().string());
            }
            continue;
        }
        processDirectories->push_back(iterator->path());
    }
    if (statusError) {
        return Fail("iterate BIU staging failed: " + statusError.message(), error);
    }
    std::sort(processDirectories->begin(), processDirectories->end());
    return true;
}

bool ReadStagedFragments(
    const std::vector<boost::filesystem::path>& processDirectories, std::vector<Fragment>* fragments,
    std::vector<std::string>* issues, std::string* error)
{
    for (std::size_t index = 0; index < processDirectories.size(); ++index) {
        const std::size_t start = fragments->size();
        std::string processError;
        const std::string processName = processDirectories[index].filename().string();
        if (!ReadProcessManifest(processDirectories[index], processName, index, fragments, &processError, issues) ||
            !ValidateProcessFiles(processDirectories[index], processName, *fragments, &processError, issues)) {
            fragments->resize(start);
            if (issues != nullptr) {
                issues->push_back(processError);
            }
        }
    }
    std::sort(fragments->begin(), fragments->end(), [](const Fragment& left, const Fragment& right) {
        return std::tie(left.processName, left.resultSequence, left.replayId, left.deviceId) <
               std::tie(right.processName, right.resultSequence, right.replayId, right.deviceId);
    });
    return !fragments->empty() || Fail("BIU manifests contain no completed fragment", error);
}

bool ValidateStagedFragments(
    const boost::filesystem::path& stagingRoot, std::vector<Fragment>* fragments, std::vector<std::string>* issues,
    std::string* error)
{
    fragments->erase(
        std::remove_if(
            fragments->begin(), fragments->end(),
            [&](Fragment& fragment) {
                const boost::filesystem::path processDirectory = stagingRoot / fragment.processName;
                const boost::filesystem::path fragmentPath = processDirectory / fragment.file;
                boost::system::error_code itemError;
                const auto status = boost::filesystem::symlink_status(fragmentPath, itemError);
                std::string fragmentError;
                if (itemError || boost::filesystem::is_symlink(status) || !boost::filesystem::is_regular_file(status)) {
                    fragmentError = "invalid BIU fragment: " + fragmentPath.string();
                } else if (
                    fragment.rawBiu ? DecodeRawBiuFragment(fragmentPath, fragment, &fragmentError, issues) :
                                      ReadFragment(fragmentPath, &fragment, &fragmentError)) {
                    return false;
                }
                if (issues != nullptr) {
                    issues->push_back(fragmentError);
                }
                return true;
            }),
        fragments->end());
    return !fragments->empty() || Fail("BIU manifests contain no valid fragment", error);
}

} // namespace

bool FinalizePipeTrace(
    const boost::filesystem::path& collectionDirectory, bool pipelineEnabled, std::string* error,
    std::vector<std::string>* issues)
{
    if (error != nullptr) {
        error->clear();
    }
    const boost::filesystem::path stagingRoot = collectionDirectory / ".biu-staging";
    boost::system::error_code statusError;
    const bool stagingExists = boost::filesystem::exists(stagingRoot, statusError);
    if (statusError && statusError.value() != ENOENT) {
        return Fail("inspect BIU staging failed: " + statusError.message(), error);
    }
    if (!pipelineEnabled) {
        return stagingExists ? Fail("unexpected BIU staging exists while pipeline is disabled", error) : true;
    }
    const auto stagingStatus = boost::filesystem::symlink_status(stagingRoot, statusError);
    if (!stagingExists || statusError || !boost::filesystem::is_directory(stagingStatus)) {
        return Fail("BIU staging directory is missing", error);
    }
    std::vector<boost::filesystem::path> processDirectories;
    if (!CollectProcessDirectories(stagingRoot, &processDirectories, issues, error)) {
        return false;
    }
    if (processDirectories.empty()) {
        return Fail("BIU staging contains no process result", error);
    }
    std::vector<Fragment> fragments;
    if (!ReadStagedFragments(processDirectories, &fragments, issues, error) ||
        !ValidateStagedFragments(stagingRoot, &fragments, issues, error)) {
        return false;
    }
    if (!WriteFinalTrace(collectionDirectory, fragments, error)) {
        return false;
    }
    boost::system::error_code removeError;
    boost::filesystem::remove_all(stagingRoot, removeError);
    if (removeError) {
        return Fail("remove BIU staging failed: " + removeError.message(), error);
    }
    return true;
}

} // namespace npucompute::cli

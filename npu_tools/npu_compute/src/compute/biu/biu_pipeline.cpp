/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "biu_pipeline.h"

#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

#include <unistd.h>

namespace npucompute {
namespace {
constexpr double MICROSECONDS_PER_SECOND = 1000000.0;

constexpr uint32_t END_WORD = 0xefffffffU;
constexpr uint32_t PADDING_WORD = 0xddddddddU;
constexpr uint32_t CTRL_SHIFT = 28U;
constexpr uint32_t EVENTS_SHIFT = 16U;
constexpr uint32_t CTRL_MASK = 0xfU;
constexpr uint32_t EVENTS_MASK = 0xfffU;
// The upper two bits of a BIU region mark encode START or STOP.
constexpr uint32_t TRACE_REGION_FLAG = 0x400U;
constexpr uint32_t TRACE_STOP_FLAG = 0x800U;
constexpr uint32_t TRACE_STOP_MASK = TRACE_REGION_FLAG | TRACE_STOP_FLAG;
constexpr uint32_t TRACE_ID_MASK = 0x3ffU;
constexpr uint32_t TIME_MASK = 0xffffU;
constexpr std::size_t STAMP_WORD_COUNT = 4;
constexpr std::size_t PIPE_COUNT = 7;
constexpr uint32_t BUSY_SAMPLE_DELAY_CYCLES = 11U;
constexpr std::array<uint16_t, 8> END_MARK_SEQUENCE = {0xd88, 0xd99, 0xdaa, 0xdbb, 0xdcc, 0xddd, 0xdee, 0xdff};
// Chrome trace-viewer treats cname as a reserved palette key.
constexpr std::array<const char*, 12> REGION_COLORS = {
    "thread_state_running",
    "rail_load",
    "thread_state_uninterruptible",
    "startup",
    "detailed_memory_dump",
    "rail_response",
    "good",
    "background_memory_dump",
    "terrible",
    "thread_state_runnable",
    "heap_dump_object_type",
    "cq_build_attempt_passed",
};

struct PipeDescriptor {
    const char* name;
    const char* color;
    const char* traceIdPipe;
};

constexpr std::array<PipeDescriptor, PIPE_COUNT> PIPE_DESCRIPTORS = {{
    {"SCALAR", "startup", "PIPE_S"},
    {"VECTOR", "rail_idle", "PIPE_V"},
    {"CUBE", "rail_response", "PIPE_M"},
    {"MTE1", "thread_state_iowait", "PIPE_MTE1"},
    {"MTE2", "thread_state_runnable", "PIPE_MTE2"},
    {"MTE3", "rail_animation", "PIPE_MTE3"},
    {"FIXP", "thread_state_unknown", "PIPE_FIX"},
}};

enum class PipeState : uint8_t { Unknown, Idle, BusyUnknownStart, Busy };

struct EndProbe {
    std::size_t startWord = 0;
    std::size_t matched = 0;

    void Observe(BiuPipe pipe, uint16_t id, std::size_t wordIndex)
    {
        if (pipe == BiuPipe::Scalar && id == END_MARK_SEQUENCE.front()) {
            startWord = wordIndex;
            matched = 1;
        } else if (pipe == BiuPipe::Scalar && matched < END_MARK_SEQUENCE.size() && id == END_MARK_SEQUENCE[matched]) {
            ++matched;
        } else if (pipe != BiuPipe::Scalar || matched != END_MARK_SEQUENCE.size() || id != END_MARK_SEQUENCE.back()) {
            matched = 0;
        }
    }
};

// A channel can switch away from and return to a block at any timestamp anchor.
using BlockEndProbes = std::map<uint16_t, EndProbe>;
struct ParsedChannelEvents {
    std::vector<BiuTraceEvent> events;
};

using StampWords = std::array<uint32_t, STAMP_WORD_COUNT>;

uint8_t Ctrl(uint32_t word) { return static_cast<uint8_t>((word >> CTRL_SHIFT) & CTRL_MASK); }
uint16_t Events(uint32_t word) { return static_cast<uint16_t>((word >> EVENTS_SHIFT) & EVENTS_MASK); }
uint16_t TimeData(uint32_t word) { return static_cast<uint16_t>(word & TIME_MASK); }

uint64_t Timestamp(const StampWords& stamp)
{
    return static_cast<uint64_t>(TimeData(stamp[0])) | (static_cast<uint64_t>(TimeData(stamp[1])) << 16U) |
           (static_cast<uint64_t>(TimeData(stamp[2])) << 32U) | (static_cast<uint64_t>(TimeData(stamp[3])) << 48U);
}

uint16_t BlockId(const StampWords& stamp)
{
    return static_cast<uint16_t>(((stamp[0] >> 16U) & 0xffU) | ((stamp[1] >> 8U) & 0xff00U));
}

bool ValidFrequency(double frequency) { return frequency > 0.0 && std::isfinite(frequency); }

double ChannelFrequency(const BiuClockConfig& clocks, aclptiBiuCoreKind kind)
{
    return kind == aclptiBiuCoreKind::Aic ? clocks.aicFrequencyHz : clocks.aivFrequencyHz;
}

aclptiResult ValidateChannel(const aclptiPipelineKey& key, const BiuClockConfig& clocks)
{
    if (key.groupId > 5U || (key.coreKind != aclptiBiuCoreKind::Aic && key.coreKind != aclptiBiuCoreKind::Aiv0 &&
                             key.coreKind != aclptiBiuCoreKind::Aiv1)) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    return ValidFrequency(ChannelFrequency(clocks, key.coreKind)) ? ACLPTI_SUCCESS : ACLPTI_ERROR_RESULT_UNRELIABLE;
}

// Chip6 absolute timestamp words carry the ordered high-byte tags E0, E1, E2, E3.
// A lone E word cannot establish the position of a timestamp fragment after a gap.
std::size_t NextIndependentStamp(const std::vector<uint32_t>& words, std::size_t index, std::size_t end)
{
    constexpr uint32_t firstTag = 0xe0U;
    while (end - index >= STAMP_WORD_COUNT) {
        std::size_t part = 0;
        while (part < STAMP_WORD_COUNT && (words[index + part] >> 24U) == firstTag + part) {
            ++part;
        }
        if (part == STAMP_WORD_COUNT) {
            return index;
        }
        ++index;
    }
    return end;
}

enum class RecordKind { Stamp, Event, End, Padding, Gap };

struct ChannelRecord {
    RecordKind kind;
    std::size_t wordOffset;
    aclptiResult status = ACLPTI_SUCCESS;
};

// Both passes use this cursor for framing. After a gap only an independently tagged stamp can restart the clock.
class ChannelRecordReader {
public:
    ChannelRecordReader(const std::vector<uint32_t>& words, uint64_t origin, const std::vector<std::size_t>* breaks)
        : words_(words), origin_(origin), breaks_(breaks)
    {}

    std::size_t Position() const { return next_; }
    uint64_t AnchorTicksSinceOrigin() const { return anchorTicksSinceOrigin_; }
    uint64_t Cycles() const { return cycles_; }
    uint16_t Block() const { return blockId_; }

    ChannelRecord Read()
    {
        if (breaks_ != nullptr && nextBreak_ < breaks_->size() && next_ == (*breaks_)[nextBreak_]) {
            const auto offset = next_;
            ++nextBreak_;
            return Gap(offset, ACLPTI_ERROR_TRACE_INCOMPLETE);
        }
        const std::size_t offset = next_++;
        const uint32_t word = words_[offset];
        if (word == END_WORD) {
            afterEnd_ = true;
            hasAnchor_ = false;
            return {RecordKind::End, offset};
        }
        if (afterEnd_ && word == PADDING_WORD) {
            return {RecordKind::Padding, offset};
        }
        afterEnd_ = false;
        const uint8_t ctrl = Ctrl(word);
        if (ctrl == 14U) {
            return ReadStamp(offset);
        }
        if ((ctrl >= 7U && ctrl <= 9U) || (ctrl >= 11U && ctrl <= 13U)) {
            return Gap(offset, ACLPTI_ERROR_DECODE);
        }
        if (!hasAnchor_ || cycles_ > std::numeric_limits<uint64_t>::max() - TimeData(word)) {
            return Gap(offset, ACLPTI_ERROR_ASSEMBLE);
        }
        cycles_ += TimeData(word);
        return {RecordKind::Event, offset};
    }

private:
    std::size_t SegmentEnd() const
    {
        return breaks_ != nullptr && nextBreak_ < breaks_->size() ? (*breaks_)[nextBreak_] : words_.size();
    }

    ChannelRecord Gap(std::size_t offset, aclptiResult status)
    {
        hasAnchor_ = false;
        afterEnd_ = false;
        next_ = NextIndependentStamp(words_, next_, SegmentEnd());
        return {RecordKind::Gap, offset, status};
    }

    ChannelRecord ReadStamp(std::size_t offset)
    {
        StampWords stamp{};
        stamp[0] = words_[offset];
        for (std::size_t part = 1; part < stamp.size(); ++part) {
            if (next_ == SegmentEnd()) {
                return Gap(next_, ACLPTI_ERROR_TRACE_INCOMPLETE);
            }
            const auto word = words_[next_++];
            if (word == END_WORD || Ctrl(word) != 14U) {
                return Gap(next_ - 1, ACLPTI_ERROR_TRACE_INCOMPLETE);
            }
            stamp[part] = word;
        }
        const uint64_t timestamp = Timestamp(stamp);
        if (timestamp < origin_) {
            return Gap(offset, ACLPTI_ERROR_ASSEMBLE);
        }
        anchorTicksSinceOrigin_ = timestamp - origin_;
        blockId_ = BlockId(stamp);
        cycles_ = 0;
        hasAnchor_ = true;
        return {RecordKind::Stamp, offset};
    }

    const std::vector<uint32_t>& words_;
    uint64_t origin_;
    std::size_t next_ = 0;
    uint64_t anchorTicksSinceOrigin_ = 0;
    uint64_t cycles_ = 0;
    uint16_t blockId_ = 0;
    bool hasAnchor_ = false;
    bool afterEnd_ = false;
    const std::vector<std::size_t>* breaks_ = nullptr;
    std::size_t nextBreak_ = 0;
};

const std::vector<std::size_t>* ChannelBreaks(const BiuPipelineReplay& replay, const aclptiPipelineKey& key)
{
    const auto found = replay.channelBreaks.find(key);
    return found == replay.channelBreaks.end() ? nullptr : &found->second;
}

aclptiResult ReadOriginChannel(
    const std::vector<uint32_t>& words, const std::vector<std::size_t>* breaks, uint64_t* origin, bool* found,
    BiuParseStats* stats)
{
    ChannelRecordReader reader(words, 0, breaks);
    aclptiResult firstError = ACLPTI_SUCCESS;
    while (reader.Position() < words.size()) {
        const auto record = reader.Read();
        if (record.kind == RecordKind::Stamp) {
            if (!*found || reader.AnchorTicksSinceOrigin() < *origin) {
                *origin = reader.AnchorTicksSinceOrigin();
            }
            *found = true;
        } else if (record.kind == RecordKind::Padding) {
            stats->paddingBytes += sizeof(uint32_t);
        } else if (record.kind == RecordKind::Gap) {
            ++stats->invalidRecordCount;
            if (firstError == ACLPTI_SUCCESS) {
                firstError = record.status;
            }
        }
    }
    return firstError;
}

aclptiResult FindOrigin(
    const BiuPipelineReplay& replay, const BiuClockConfig& clocks, uint64_t* origin, BiuParseStats* stats)
{
    bool found = false;
    aclptiResult firstError = ACLPTI_SUCCESS;
    uint64_t invalidRecords = 0;
    for (const auto& [channel, words] : replay.channels) {
        if (words.size() > (std::numeric_limits<uint64_t>::max() - stats->payloadBytes) / sizeof(uint32_t)) {
            return ACLPTI_ERROR_OUT_OF_MEMORY;
        }
        stats->payloadBytes += static_cast<uint64_t>(words.size()) * sizeof(uint32_t);
        auto status = ValidateChannel(channel, clocks);
        if (status == ACLPTI_SUCCESS) {
            BiuParseStats channelStats;
            status = ReadOriginChannel(words, ChannelBreaks(replay, channel), origin, &found, &channelStats);
            stats->paddingBytes += channelStats.paddingBytes;
            invalidRecords += channelStats.invalidRecordCount;
        }
        if (status != ACLPTI_SUCCESS && firstError == ACLPTI_SUCCESS) {
            firstError = status;
        }
    }
    if (found) {
        return ACLPTI_SUCCESS;
    }
    stats->invalidRecordCount += invalidRecords;
    return firstError == ACLPTI_SUCCESS ? ACLPTI_ERROR_TRACE_INCOMPLETE : firstError;
}

class ChannelParser {
public:
    ChannelParser(
        uint64_t replayId, const BiuPipelineReplay& replay, const aclptiPipelineKey& pipelineKey,
        const std::vector<uint32_t>& words, uint64_t origin, const BiuClockConfig& clocks, ParsedChannelEvents& parsed,
        BiuParseStats& stats, const std::vector<std::size_t>* breaks)
        : words_(words),
          reader_(words, origin, breaks),
          clocks_(clocks),
          stats_(stats),
          channel_{replayId, replay.deviceId, pipelineKey.groupId, pipelineKey.coreKind},
          events_(parsed.events),
          regionNames_(replay.traceRegionNames.get()),
          coreFrequency_(ChannelFrequency(clocks, pipelineKey.coreKind))
    {}

    aclptiResult Run(std::size_t* failureWord)
    {
        FindEndProbes();
        while (reader_.Position() < words_.size()) {
            const auto record = reader_.Read();
            wordOffset_ = record.wordOffset;
            if (record.kind == RecordKind::Gap) {
                ++stats_.invalidRecordCount;
                *failureWord = wordOffset_;
                ResetPipes();
                if (reader_.Position() == words_.size()) {
                    return record.status;
                }
                stats_.channelFailures.push_back(
                    {{channel_.groupId, channel_.coreKind},
                     record.status,
                     wordOffset_,
                     events_.size(),
                     reader_.Position()});
                regionStarts_.clear();
                FindEndProbes();
            } else if (record.kind == RecordKind::Stamp || record.kind == RecordKind::End) {
                ResetPipes();
            } else if (record.kind == RecordKind::Event) {
                ProcessEvent(words_[wordOffset_]);
            }
        }
        *failureWord = words_.size();
        ResetPipes();
        return ACLPTI_SUCCESS;
    }

private:
    // Only a complete scalar probe at the tail of this block and transport segment is internal.
    void FindEndProbes()
    {
        probes_.clear();
        auto cursor = reader_;
        while (cursor.Position() < words_.size()) {
            const auto record = cursor.Read();
            if (record.kind == RecordKind::Gap) {
                break;
            }
            BiuPipe pipe;
            if (record.kind == RecordKind::Event && DfxPipeForControl(Ctrl(words_[record.wordOffset]), &pipe)) {
                probes_[cursor.Block()].Observe(pipe, Events(words_[record.wordOffset]), record.wordOffset);
            }
        }
    }

    void NoteInvalidTime()
    {
        auto& dropped = stats_.invalidEventTimes[{channel_.groupId, channel_.coreKind}];
        if (dropped.count == 0) {
            dropped.firstWordOffset = wordOffset_;
        }
        ++dropped.count;
    }

    void ProcessEvent(uint32_t word)
    {
        const uint8_t ctrl = Ctrl(word);
        const double now = TimeUs(reader_.Cycles());
        if (!std::isfinite(now) || now < 0.0) {
            NoteInvalidTime();
            ResetPipes();
            regionStarts_.clear();
            return;
        }
        if (ctrl == 15U) {
            ProcessPipeWord(word, now);
        } else {
            ProcessDfxWord(word, ctrl, now);
        }
    }

    double TimeUs(uint64_t cycles) const
    {
        return static_cast<double>(reader_.AnchorTicksSinceOrigin()) * MICROSECONDS_PER_SECOND /
                   clocks_.syscntFrequencyHz +
               static_cast<double>(cycles) * MICROSECONDS_PER_SECOND / coreFrequency_;
    }

    void AppendEvent(BiuTraceEvent event)
    {
        if (!ValidBiuEventTime(event.startUs, event.durationUs)) {
            NoteInvalidTime();
            return;
        }
        if (!event.isDfx) {
            ++stats_.intervalCount;
        }
        const auto probe = probes_.find(reader_.Block());
        if (probe != probes_.end() && probe->second.matched == END_MARK_SEQUENCE.size() &&
            wordOffset_ >= probe->second.startWord) {
            return;
        }
        events_.push_back(std::move(event));
    }

    void ProcessDfxWord(uint32_t word, uint8_t ctrl, double now)
    {
        BiuPipe pipe = BiuPipe::Scalar;
        if (!DfxPipeForControl(ctrl, &pipe)) {
            return;
        }
        const uint16_t regionId = Events(word);
        const auto previousSize = events_.size();
        ProcessDfxMark(pipe, regionId, now);
        if (events_.size() == previousSize) {
            return;
        }
        if ((regionId & TRACE_REGION_FLAG) == 0) {
            return;
        }
        events_.back().markStamp = regionId;
        if ((regionId & TRACE_STOP_MASK) == TRACE_REGION_FLAG) {
            regionStarts_[{reader_.Block(), pipe, static_cast<uint16_t>(regionId & TRACE_ID_MASK)}] = previousSize;
        }
        ProcessDfxStop(pipe, regionId, now);
    }

    void ProcessPipeWord(uint32_t word, double now)
    {
        const uint16_t pipeMask = Events(word);
        for (std::size_t index = 0; index < states_.size(); ++index) {
            UpdatePipe(index, (pipeMask & (1U << index)) != 0, now);
        }
    }

    void UpdatePipe(std::size_t index, bool busy, double now)
    {
        PipeState& state = states_[index];
        if (state == PipeState::Unknown) {
            state = busy ? PipeState::BusyUnknownStart : PipeState::Idle;
            if (busy) {
                ++stats_.incompleteIntervalCount;
            }
        } else if (state == PipeState::Idle && busy) {
            starts_[index] = now;
            state = PipeState::Busy;
        } else if ((state == PipeState::Busy || state == PipeState::BusyUnknownStart) && !busy) {
            if (state == PipeState::Busy) {
                // Correct the sampled Busy interval only. Preserve its width even at the replay origin.
                const double delayUs = BUSY_SAMPLE_DELAY_CYCLES * MICROSECONDS_PER_SECOND / coreFrequency_;
                const double startUs = std::max(0.0, starts_[index] - delayUs);
                AppendEvent(
                    {channel_, static_cast<BiuPipe>(index), reader_.Block(), PIPE_DESCRIPTORS[index].name,
                     PIPE_DESCRIPTORS[index].color, startUs, now - starts_[index], false});
            }
            state = PipeState::Idle;
        }
    }

    void ProcessDfxMark(BiuPipe pipe, uint16_t regionId, double now)
    {
        if (reader_.Cycles() == std::numeric_limits<uint64_t>::max()) {
            NoteInvalidTime();
        } else {
            const double end = TimeUs(reader_.Cycles() + 1U);
            AppendEvent(
                {channel_, pipe, reader_.Block(), "MarkStamp" + std::to_string(regionId), "", now, end - now, true});
        }
    }

    void ProcessDfxStop(BiuPipe pipe, uint16_t regionId, double now)
    {
        if ((regionId & TRACE_STOP_MASK) != TRACE_STOP_MASK) {
            return;
        }
        const uint16_t baseRegionId = regionId & TRACE_ID_MASK;
        const auto start = regionStarts_.find({reader_.Block(), pipe, baseRegionId});
        if (start == regionStarts_.end()) {
            return;
        }
        BiuTraceEvent& startMark = events_[start->second];
        regionStarts_.erase(start);
        const char* regionColor = REGION_COLORS[baseRegionId % REGION_COLORS.size()];
        const double duration = now - startMark.startUs;
        if (!ValidBiuEventTime(startMark.startUs, duration)) {
            NoteInvalidTime();
            return;
        }
        startMark.markStamp.reset();
        events_.back().markStamp.reset();
        if (regionNames_ != nullptr) {
            const auto name = regionNames_->find({pipe, baseRegionId});
            if (name != regionNames_->end() && !name->second.empty()) {
                startMark.name = name->second;
                startMark.color = regionColor;
                startMark.durationUs = duration;
                startMark.traceId = baseRegionId;
                events_.pop_back(); // Drop only this matching STOP, whose START now carries the interval.
                return;
            }
        }
        events_.push_back(BiuTraceEvent{
            channel_, pipe, reader_.Block(), "Region" + std::to_string(baseRegionId), regionColor, startMark.startUs,
            duration, true});
    }

    void ResetPipes()
    {
        for (PipeState& state : states_) {
            if (state == PipeState::Busy) {
                ++stats_.incompleteIntervalCount;
            }
            state = PipeState::Unknown;
        }
    }

    static bool DfxPipeForControl(uint8_t ctrl, BiuPipe* pipe)
    {
        if (pipe == nullptr) {
            return false;
        }
        if (ctrl <= 5U) {
            *pipe = static_cast<BiuPipe>(ctrl);
            return true;
        }
        if (ctrl == 10U) {
            *pipe = BiuPipe::Fixp;
            return true;
        }
        return false;
    }

    const std::vector<uint32_t>& words_;
    ChannelRecordReader reader_;
    const BiuClockConfig& clocks_;
    BiuParseStats& stats_;
    BiuChannelKey channel_;
    std::vector<BiuTraceEvent>& events_;
    const aclptiTraceRegionNames* regionNames_;
    BlockEndProbes probes_;
    double coreFrequency_;
    std::size_t wordOffset_ = 0;
    std::array<PipeState, PIPE_COUNT> states_{};
    std::array<double, PIPE_COUNT> starts_{};
    std::map<std::tuple<uint16_t, BiuPipe, uint16_t>, std::size_t> regionStarts_;
};

aclptiResult ParseChannel(
    uint64_t replayId, const BiuPipelineReplay& replay, const aclptiPipelineKey& pipelineKey,
    const std::vector<uint32_t>& words, uint64_t origin, const BiuClockConfig& clocks, ParsedChannelEvents* parsed,
    BiuParseStats* stats, std::size_t* failureWord, const std::vector<std::size_t>* breaks)
{
    if (parsed == nullptr || failureWord == nullptr) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    const auto status =
        ChannelParser(replayId, replay, pipelineKey, words, origin, clocks, *parsed, *stats, breaks).Run(failureWord);
    // Include overwritten starts and marks retained on either side of a transport gap.
    for (auto& event : parsed->events) {
        if (!event.markStamp) {
            continue;
        }
        const uint16_t id = *event.markStamp & TRACE_ID_MASK;
        event.traceId = id;
        event.name = "id:" + std::to_string(id);
        if (replay.traceRegionNames) {
            const auto it = replay.traceRegionNames->find({event.pipe, id});
            if (it != replay.traceRegionNames->end() && !it->second.empty()) {
                event.name = it->second;
            }
        }
    }
    return status;
}

const char* CoreSuffix(aclptiBiuCoreKind kind)
{
    switch (kind) {
        case aclptiBiuCoreKind::Aic:
            return "cubecore";
        case aclptiBiuCoreKind::Aiv0:
            return "veccore0";
        case aclptiBiuCoreKind::Aiv1:
            return "veccore1";
    }
    return "unknown";
}

aclptiResult AtomicWrite(const boost::filesystem::path& path, const std::string& content)
{
    try {
        TraceFileOutput output(path, TraceFilePolicy::Replace, "PipeTrace manifest");
        output.Write(content);
        output.Close();
        output.Publish();
        return ACLPTI_SUCCESS;
    } catch (const std::exception&) {
        return ACLPTI_ERROR_TRACE_WRITE;
    }
}

} // namespace

namespace {
aclptiResult PublishParsedChannels(
    std::vector<ParsedChannelEvents>& parsedChannels, const BiuTraceEventSink& sink, BiuParseStats* stats)
{
    for (ParsedChannelEvents& parsed : parsedChannels) {
        stats->dfxEventCount += static_cast<uint64_t>(
            std::count_if(parsed.events.begin(), parsed.events.end(), [](const auto& event) { return event.isDfx; }));
        for (const BiuTraceEvent& event : parsed.events) {
            aclptiResult status = ACLPTI_ERROR_INTERNAL;
            try {
                status = sink(event);
            } catch (...) {
                return ACLPTI_ERROR_INTERNAL;
            }
            if (status != ACLPTI_SUCCESS) {
                return status;
            }
        }
    }
    return (stats->intervalCount == 0 && stats->dfxEventCount == 0 && stats->incompleteIntervalCount == 0) ?
               ACLPTI_ERROR_TRACE_INCOMPLETE :
               ACLPTI_SUCCESS;
}
aclptiResult ParsePipelineChannels(
    uint64_t replayId, const BiuPipelineReplay& replay, const BiuClockConfig& clocks, uint64_t origin,
    const BiuTraceEventSink& sink, BiuParseStats* stats)
{
    std::vector<ParsedChannelEvents> parsedChannels;
    parsedChannels.reserve(replay.channels.size());
    aclptiResult firstError = ACLPTI_SUCCESS;
    bool hasSuccessfulChannel = false;
    bool hasRetainedEvents = false;
    for (const auto& [key, words] : replay.channels) {
        ParsedChannelEvents parsed;
        std::size_t failureWord = 0;
        auto status = ValidateChannel(key, clocks);
        if (status == ACLPTI_SUCCESS) {
            status = ParseChannel(
                replayId, replay, key, words, origin, clocks, &parsed, stats, &failureWord, ChannelBreaks(replay, key));
        }
        if (status == ACLPTI_SUCCESS) {
            hasSuccessfulChannel = true;
        } else {
            const std::size_t retained = parsed.events.size();
            stats->channelFailures.push_back({key, status, failureWord, retained});
            hasRetainedEvents = hasRetainedEvents || retained != 0;
            if (firstError == ACLPTI_SUCCESS) {
                firstError = status;
            }
        }
        parsedChannels.push_back(std::move(parsed));
    }
    if (!hasSuccessfulChannel && !hasRetainedEvents && firstError != ACLPTI_SUCCESS) {
        return firstError;
    }
    return PublishParsedChannels(parsedChannels, sink, stats);
}

} // namespace

std::size_t FindIndependentBiuStamp(const uint8_t* bytes, std::size_t size)
{
    constexpr std::size_t wordBytes = sizeof(uint32_t);
    constexpr std::size_t stampBytes = STAMP_WORD_COUNT * wordBytes;
    std::size_t begin = 0;
    while (size - begin >= stampBytes) {
        std::size_t part = 0;
        while (part < STAMP_WORD_COUNT && bytes[begin + part * wordBytes + wordBytes - 1U] == 0xe0U + part) {
            ++part;
        }
        if (part == STAMP_WORD_COUNT) {
            return begin;
        }
        ++begin;
    }
    return size;
}

aclptiResult ParsePipelineReplay(
    uint64_t replayId, const BiuPipelineReplay& replay, const BiuClockConfig& clocks, const BiuTraceEventSink& sink,
    BiuParseStats* stats)
{
    if (stats == nullptr || !sink) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    *stats = {};
    if (replay.status != ACLPTI_SUCCESS) {
        return replay.status;
    }
    if (replay.channels.empty()) {
        return ACLPTI_ERROR_TRACE_INCOMPLETE;
    }
    if (replay.deviceId < 0) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    if (replay.format != aclptiBiuFormat::Chip6) {
        return ACLPTI_ERROR_NOT_SUPPORTED;
    }
    if (!ValidFrequency(clocks.syscntFrequencyHz)) {
        return ACLPTI_ERROR_RESULT_UNRELIABLE;
    }
    for (const auto& [key, breaks] : replay.channelBreaks) {
        const auto channel = replay.channels.find(key);
        if (channel == replay.channels.end() || !std::is_sorted(breaks.begin(), breaks.end()) ||
            (!breaks.empty() && breaks.back() > channel->second.size())) {
            return ACLPTI_ERROR_INVALID_PARAMETER;
        }
    }
    uint64_t origin = 0;
    const aclptiResult originStatus = FindOrigin(replay, clocks, &origin, stats);
    if (originStatus != ACLPTI_SUCCESS) {
        return originStatus;
    }
    return ParsePipelineChannels(replayId, replay, clocks, origin, sink, stats);
}

bool ValidBiuEventTime(double startUs, double durationUs)
{
    return std::isfinite(startUs) && startUs >= 0.0 && std::isfinite(durationUs) && durationUs >= 0.0;
}

std::string BiuTraceProcessId(const BiuChannelKey& channel)
{
    return "group" + std::to_string(channel.groupId) + "." + CoreSuffix(channel.coreKind);
}

const char* BiuTracePipeName(BiuPipe pipe) { return PIPE_DESCRIPTORS.at(static_cast<std::size_t>(pipe)).name; }

const char* BiuTracePipeColor(BiuPipe pipe) { return PIPE_DESCRIPTORS.at(static_cast<std::size_t>(pipe)).color; }

std::optional<std::string> BiuTraceArgs(const BiuTraceEvent& event)
{
    if (!event.traceId) {
        return std::nullopt;
    }
    const auto& descriptor = PIPE_DESCRIPTORS.at(static_cast<size_t>(event.pipe));
    std::string args =
        "{\"trace_id\":" + std::to_string(*event.traceId) + ",\"pipe_type\":" + TraceQuote(descriptor.traceIdPipe);
    if (event.markStamp) {
        const char* type = (*event.markStamp & TRACE_STOP_FLAG) != 0 ? "STOP" : "START";
        args += ",\"markstamp\":" + std::to_string(*event.markStamp) + ",\"trace_type\":" + TraceQuote(type) +
                ",\"trace_name\":" + TraceQuote(event.name);
    }
    return args + "}";
}

PipeTraceWriter::~PipeTraceWriter() { Abort(); }

aclptiResult PipeTraceWriter::Begin(const boost::filesystem::path& outputPath, std::string* error)
{
    if (error != nullptr) {
        error->clear();
    }
    if (state_ != State::Created || outputPath.empty()) {
        return ACLPTI_ERROR_INVALID_STATE;
    }
    boost::system::error_code statusError;
    const bool outputExists = boost::filesystem::exists(outputPath, statusError);
    if (outputExists) {
        if (error != nullptr) {
            *error = "PipeTrace.json already exists";
        }
        state_ = State::Failed;
        return ACLPTI_ERROR_TRACE_WRITE;
    }
    try {
        output_ = std::make_unique<TraceFileOutput>(outputPath, TraceFilePolicy::Replace, "PipeTrace");
    } catch (const std::exception&) {
        if (error != nullptr) {
            *error = "open PipeTrace temporary file failed";
        }
        state_ = State::Failed;
        return ACLPTI_ERROR_TRACE_WRITE;
    }
    try {
        trace_ = std::make_unique<TraceWriter>(*output_, TraceLayout::Pipeline);
    } catch (const std::exception&) {
        state_ = State::Failed;
        return ACLPTI_ERROR_TRACE_WRITE;
    }
    state_ = State::Writing;
    return ACLPTI_SUCCESS;
}

aclptiResult PipeTraceWriter::Append(const BiuTraceEvent& event)
{
    const std::size_t pipe = static_cast<std::size_t>(event.pipe);
    if (state_ != State::Writing || pipe >= PIPE_DESCRIPTORS.size() || event.channel.groupId > 5U ||
        event.name.empty() || !ValidBiuEventTime(event.startUs, event.durationUs)) {
        return ACLPTI_ERROR_INVALID_STATE;
    }
    const PipeDescriptor& descriptor = PIPE_DESCRIPTORS[pipe];
    const std::string eventName = event.isDfx ? event.name : descriptor.name;
    try {
        trace_->Duration(
            {TraceQuote(BiuTraceProcessId(event.channel)), TraceQuote(descriptor.name), eventName,
             TraceNumber(event.startUs), TraceNumber(event.durationUs),
             event.color.empty() ? descriptor.color : event.color, BiuTraceArgs(event)});
    } catch (const std::exception&) {
        state_ = State::Failed;
        return ACLPTI_ERROR_TRACE_WRITE;
    }
    ++eventCount_;
    return ACLPTI_SUCCESS;
}

aclptiResult PipeTraceWriter::Commit()
{
    if (state_ != State::Writing) {
        return ACLPTI_ERROR_INVALID_STATE;
    }
    try {
        trace_->Finish();
        output_->Close();
        output_->Publish();
    } catch (const std::exception&) {
        state_ = State::Failed;
        return ACLPTI_ERROR_TRACE_WRITE;
    }
    state_ = State::Committed;
    trace_.reset();
    output_.reset();
    return ACLPTI_SUCCESS;
}

void PipeTraceWriter::Abort() noexcept
{
    if (state_ == State::Committed) {
        return;
    }
    trace_.reset();
    output_.reset();
    if (state_ == State::Writing) {
        state_ = State::Failed;
    }
}

uint64_t PipeTraceWriter::EventCount() const { return eventCount_; }

aclptiResult CreatePipeTraceProcessStaging(
    const boost::filesystem::path& collectionDirectory, boost::filesystem::path* processDirectory, std::string* error)
{
    if (error != nullptr) {
        error->clear();
    }
    if (collectionDirectory.empty() || processDirectory == nullptr) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    const boost::filesystem::path stagingRoot = collectionDirectory / ".biu-staging";
    boost::system::error_code directoryError;
    boost::filesystem::create_directory(stagingRoot, directoryError);
    if (directoryError && !boost::filesystem::is_directory(stagingRoot)) {
        if (error != nullptr) {
            *error = directoryError.message();
        }
        return ACLPTI_ERROR_TRACE_WRITE;
    }
    for (std::size_t attempt = 0; attempt < 128U; ++attempt) {
        const boost::filesystem::path candidate = stagingRoot / boost::filesystem::unique_path("process-%%%%-%%%%");
        directoryError.clear();
        if (boost::filesystem::create_directory(candidate, directoryError)) {
            *processDirectory = candidate;
            return ACLPTI_SUCCESS;
        }
        if (directoryError) {
            if (error != nullptr) {
                *error = directoryError.message();
            }
            return ACLPTI_ERROR_TRACE_WRITE;
        }
    }
    if (error != nullptr) {
        *error = "cannot allocate a unique BIU process staging directory";
    }
    return ACLPTI_ERROR_TRACE_WRITE;
}

namespace {
bool HasTransportGaps(const std::vector<PipeTraceFragmentInfo>& fragments)
{
    for (const auto& fragment : fragments) {
        for (const auto& channel : fragment.channels) {
            if (!channel.gapBeforeFragments.empty()) {
                return true;
            }
        }
    }
    return false;
}

void WriteRawChannelMetadata(std::ostream& json, const BiuRawChannelInfo& channel)
{
    json << "{\"groupId\":" << static_cast<unsigned int>(channel.key.groupId)
         << ",\"coreKind\":" << static_cast<unsigned int>(channel.key.coreKind) << ",\"bytes\":\"" << channel.bytes
         << "\",\"fragmentCount\":\"" << channel.fragmentCount << "\"";
    if (!channel.gapBeforeFragments.empty()) {
        json << ",\"gapBeforeFragments\":[";
        const char* separator = "";
        for (const auto index : channel.gapBeforeFragments) {
            json << separator << '"' << index << '"';
            separator = ",";
        }
        json << ']';
    }
    json << '}';
}
} // namespace

aclptiResult WritePipeTraceManifest(
    const boost::filesystem::path& processDirectory, const std::string& state, aclptiResult status,
    const std::vector<PipeTraceFragmentInfo>& fragments, const std::string& failureMessage)
{
    if (processDirectory.empty() || (state != "collecting" && state != "complete" && state != "failed") ||
        (state == "complete" && status != ACLPTI_SUCCESS) || (state == "failed" && status == ACLPTI_SUCCESS)) {
        return ACLPTI_ERROR_INVALID_PARAMETER;
    }
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(std::numeric_limits<double>::max_digits10);
    // Older readers must reject gap metadata instead of silently joining discontinuous bytes.
    const int version = HasTransportGaps(fragments) ? BIU_MANIFEST_VERSION_WITH_GAPS : BIU_MANIFEST_VERSION_BASE;
    json << "{\"version\":" << version << ",\"state\":\"" << state << "\",\"status\":" << static_cast<int>(status)
         << ",\"fragments\":[";
    for (std::size_t index = 0; index < fragments.size(); ++index) {
        const PipeTraceFragmentInfo& fragment = fragments[index];
        json << (index == 0 ? "" : ",") << "{\"resultSequence\":\"" << fragment.resultSequence << "\",\"replayId\":\""
             << fragment.replayId << "\",\"deviceId\":" << fragment.deviceId
             << ",\"file\":" << TraceQuote(fragment.file)
             << ",\"biuRaw\":{\"syscntFrequencyHz\":" << fragment.clocks.syscntFrequencyHz
             << ",\"aicFrequencyHz\":" << fragment.clocks.aicFrequencyHz
             << ",\"aivFrequencyHz\":" << fragment.clocks.aivFrequencyHz;
        if (fragment.traceRegionNames && !fragment.traceRegionNames->empty()) {
            json << ",\"traceRegionNames\":[";
            bool first = true;
            for (const auto& [key, name] : *fragment.traceRegionNames) {
                json << (first ? "" : ",") << "{\"pipe\":" << static_cast<unsigned int>(key.first)
                     << ",\"id\":" << key.second << ",\"name\":" << TraceQuote(name) << "}";
                first = false;
            }
            json << "]";
        }
        json << ",\"channels\":[";
        const char* separator = "";
        for (const auto& channel : fragment.channels) {
            json << separator;
            WriteRawChannelMetadata(json, channel);
            separator = ",";
        }
        json << "]}}";
    }
    json << "]";
    if (!failureMessage.empty()) {
        json << ",\"error\":" << TraceQuote(failureMessage);
    }
    json << "}\n";

    return AtomicWrite(processDirectory / "manifest.json", json.str());
}

} // namespace npucompute

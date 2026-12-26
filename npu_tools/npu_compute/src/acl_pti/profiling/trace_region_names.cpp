/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "kernel_instrumenter.h"
#include "device_elf_sections.h"

#define BOOST_JSON_NO_LIB
#include <boost/json/src.hpp>

#include <exception>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>

namespace aclpti::profiling {
namespace {
constexpr std::int64_t MAX_TRACE_ID = 0x3ff; // BIU region IDs are 10 bits.
constexpr std::size_t MAX_NAME_BYTES = 1024;
// Bound JSON parser input while accommodating duplicated dense tables (seven pipes, 1024 IDs per pipe).
constexpr std::size_t MAX_TABLE_BYTES = 16U * 1024U * 1024U;

std::optional<aclptiBiuPipe> TracePipe(std::string_view pipe)
{
    static constexpr std::pair<std::string_view, aclptiBiuPipe> pipes[]{
        {"PIPE_S", aclptiBiuPipe::Scalar},  {"PIPE_V", aclptiBiuPipe::Vector},  {"PIPE_M", aclptiBiuPipe::Cube},
        {"PIPE_MTE1", aclptiBiuPipe::Mte1}, {"PIPE_MTE2", aclptiBiuPipe::Mte2}, {"PIPE_MTE3", aclptiBiuPipe::Mte3},
        {"PIPE_FIX", aclptiBiuPipe::Fixp}};
    for (const auto& entry : pipes) {
        if (entry.first == pipe) {
            return entry.second;
        }
    }
    return std::nullopt;
}

void AddRow(const boost::json::value& row, aclptiTraceRegionNames& names)
{
    if (!row.is_object()) {
        return;
    }
    const auto& object = row.as_object();
    const auto* pipe = object.if_contains("pipe_type");
    const auto* id = object.if_contains("trace_id");
    const auto* name = object.if_contains("name");
    if (!pipe || !pipe->is_string() || !id || !id->is_int64() || !name || !name->is_string()) {
        return;
    }
    const auto lane = TracePipe({pipe->as_string().data(), pipe->as_string().size()});
    const auto traceId = id->as_int64();
    const std::string_view label(name->as_string().data(), name->as_string().size());
    if (!lane || traceId < 0 || traceId > MAX_TRACE_ID || label.empty() || label.size() > MAX_NAME_BYTES ||
        label.find('\0') != std::string_view::npos) {
        return;
    }

    const auto key = std::make_pair(*lane, static_cast<std::uint16_t>(traceId));
    const auto [entry, inserted] = names.try_emplace(key, label);
    if (!inserted && entry->second != label) {
        // Empty labels are invalid, so this sentinel cannot be revived by a later duplicate.
        entry->second.clear();
    }
}

void ReadArrays(std::string_view bytes, aclptiTraceRegionNames& names)
{
    while (!bytes.empty()) {
        const auto end = bytes.find('\0');
        const auto document = bytes.substr(0, end);
        if (!document.empty()) {
            const auto root = boost::json::parse({document.data(), document.size()});
            elf::Require(root.is_array(), "expected trace region name array");
            for (const auto& row : root.as_array()) {
                AddRow(row, names);
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        bytes.remove_prefix(end + 1);
    }
}
// DSL emits little-endian uint16 type and length fields. Length includes value padding.
void ReadMetaRecords(std::string_view bytes, aclptiTraceRegionNames& names)
{
    constexpr uint16_t DSL_PROFILE_TYPE = 10;
    constexpr std::size_t TYPE_BYTES = sizeof(uint16_t);
    constexpr std::size_t LENGTH_BYTES = sizeof(uint16_t);
    while (!bytes.empty()) {
        const auto type = elf::ReadValue(bytes, 0, TYPE_BYTES);
        const auto length = elf::ReadValue(bytes, TYPE_BYTES, LENGTH_BYTES);
        bytes.remove_prefix(TYPE_BYTES + LENGTH_BYTES);
        elf::Require(length <= bytes.size(), "truncated .ascend.meta record");
        if (type == DSL_PROFILE_TYPE) {
            ReadArrays(bytes.substr(0, length), names);
        }
        bytes.remove_prefix(length);
    }
}
} // namespace

std::shared_ptr<const aclptiTraceRegionNames> ReadTraceRegionNames(const void* data, std::size_t size)
{
    if (data == nullptr || size < sizeof(Elf64_Ehdr)) {
        return nullptr;
    }
    try {
        const std::string_view image(static_cast<const char*>(data), size);
        aclptiTraceRegionNames names;
        std::size_t remaining = MAX_TABLE_BYTES;
        elf::ForEachSection(image, [&image, &names, &remaining](const elf::ElfSection& section) {
            const bool meta = section.name == ".ascend.meta" && section.type == SHT_NOTE;
            if (!meta && section.name != elf::TRACE_REGION_SECTION) {
                return;
            }
            elf::Require(
                (section.type == SHT_NOTE || section.type == SHT_PROGBITS) && section.size <= remaining,
                "invalid trace region name section");
            const auto length = static_cast<std::size_t>(section.size);
            remaining -= length;
            const auto contents = image.substr(static_cast<std::size_t>(section.offset), length);
            if (meta) {
                ReadMetaRecords(contents, names);
            } else {
                ReadArrays(contents, names);
            }
        });
        for (auto entry = names.begin(); entry != names.end();) {
            entry = entry->second.empty() ? names.erase(entry) : std::next(entry);
        }
        return names.empty() ? nullptr : std::make_shared<const aclptiTraceRegionNames>(std::move(names));
    } catch (const std::exception&) {
        // Region names are optional. Embedded metadata must never fail the binary load or profiling.
        return nullptr;
    }
}
} // namespace aclpti::profiling

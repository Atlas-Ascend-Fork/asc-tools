/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_DEVICE_ELF_SECTIONS_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_DEVICE_ELF_SECTIONS_H

#include <cstddef>
#include <cstdint>
#include <elf.h>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace aclpti::profiling::elf {

inline constexpr std::string_view TRACE_REGION_SECTION = ".ascend.meta.cannbotdslprofile";
constexpr size_t BITS_PER_BYTE = std::numeric_limits<uint8_t>::digits;

inline void Require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

inline bool InRange(std::size_t size, std::uint64_t offset, std::uint64_t length)
{
    return offset <= size && length <= static_cast<std::uint64_t>(size) - offset;
}

inline std::uint64_t ReadValue(std::string_view data, std::uint64_t offset, std::size_t size)
{
    Require(size <= sizeof(std::uint64_t), "ELF value is too large");
    Require(InRange(data.size(), offset, size), "truncated ELF or parameter metadata");
    std::uint64_t value = 0;
    const auto start = static_cast<std::size_t>(offset);
    for (std::size_t index = 0; index < size; ++index) {
        value |= static_cast<std::uint64_t>(static_cast<unsigned char>(data[start + index])) << (index * BITS_PER_BYTE);
    }
    return value;
}

struct ElfSection {
    std::size_t header;
    std::uint32_t type;
    std::uint64_t offset;
    std::uint64_t size;
    std::uint64_t alignment;
    std::string_view name; // Borrows from the input ELF.
};

struct ElfSectionTable {
    std::uint64_t offset;
    std::uint64_t count;
    std::uint64_t namesOffset;
    std::uint64_t namesSize;
};

inline ElfSectionTable ReadElfSectionTable(std::string_view data)
{
    Require(data.size() >= sizeof(Elf64_Ehdr), "Device ELF header is missing");
    Require(
        data.compare(0, SELFMAG, ELFMAG) == 0 && ReadValue(data, EI_CLASS, 1) == static_cast<uint64_t>(ELFCLASS64) &&
            ReadValue(data, EI_DATA, 1) == static_cast<uint64_t>(ELFDATA2LSB) &&
            ReadValue(data, EI_VERSION, 1) == static_cast<uint64_t>(EV_CURRENT) &&
            ReadValue(data, offsetof(Elf64_Ehdr, e_version), sizeof(Elf64_Ehdr::e_version)) ==
                static_cast<uint64_t>(EV_CURRENT) &&
            ReadValue(data, offsetof(Elf64_Ehdr, e_ehsize), sizeof(Elf64_Ehdr::e_ehsize)) == sizeof(Elf64_Ehdr),
        "expected ELF64 little-endian version 1");

    const std::uint64_t sectionTable = ReadValue(data, offsetof(Elf64_Ehdr, e_shoff), sizeof(Elf64_Ehdr::e_shoff));
    const std::uint64_t sectionCount = ReadValue(data, offsetof(Elf64_Ehdr, e_shnum), sizeof(Elf64_Ehdr::e_shnum));
    const std::uint64_t sectionNamesIndex =
        ReadValue(data, offsetof(Elf64_Ehdr, e_shstrndx), sizeof(Elf64_Ehdr::e_shstrndx));
    Require(
        ReadValue(data, offsetof(Elf64_Ehdr, e_shentsize), sizeof(Elf64_Ehdr::e_shentsize)) == sizeof(Elf64_Shdr) &&
            sectionCount > 0 && sectionNamesIndex > 0 && sectionNamesIndex < sectionCount &&
            sectionTable >= sizeof(Elf64_Ehdr) && InRange(data.size(), sectionTable, sectionCount * sizeof(Elf64_Shdr)),
        "invalid or unsupported ELF section table");

    const std::uint64_t sectionNamesHeader = sectionTable + sectionNamesIndex * sizeof(Elf64_Shdr);
    const std::uint64_t sectionNamesOffset =
        ReadValue(data, sectionNamesHeader + offsetof(Elf64_Shdr, sh_offset), sizeof(Elf64_Shdr::sh_offset));
    const std::uint64_t sectionNamesSize =
        ReadValue(data, sectionNamesHeader + offsetof(Elf64_Shdr, sh_size), sizeof(Elf64_Shdr::sh_size));
    Require(
        ReadValue(data, sectionNamesHeader + offsetof(Elf64_Shdr, sh_type), sizeof(Elf64_Shdr::sh_type)) ==
                SHT_STRTAB &&
            InRange(data.size(), sectionNamesOffset, sectionNamesSize),
        "invalid ELF section names");
    return {sectionTable, sectionCount, sectionNamesOffset, sectionNamesSize};
}

inline ElfSection ReadElfSection(std::string_view data, const ElfSectionTable& table, std::uint64_t index)
{
    const std::uint64_t headerOffset = table.offset + index * sizeof(Elf64_Shdr);
    const std::uint64_t nameOffset =
        ReadValue(data, headerOffset + offsetof(Elf64_Shdr, sh_name), sizeof(Elf64_Shdr::sh_name));
    const std::uint32_t type = static_cast<std::uint32_t>(
        ReadValue(data, headerOffset + offsetof(Elf64_Shdr, sh_type), sizeof(Elf64_Shdr::sh_type)));
    ElfSection section{
        static_cast<std::size_t>(headerOffset),
        type,
        ReadValue(data, headerOffset + offsetof(Elf64_Shdr, sh_offset), sizeof(Elf64_Shdr::sh_offset)),
        ReadValue(data, headerOffset + offsetof(Elf64_Shdr, sh_size), sizeof(Elf64_Shdr::sh_size)),
        ReadValue(data, headerOffset + offsetof(Elf64_Shdr, sh_addralign), sizeof(Elf64_Shdr::sh_addralign)),
        {},
    };
    Require(
        type == static_cast<uint32_t>(SHT_NOBITS) || InRange(data.size(), section.offset, section.size),
        "ELF section exceeds file bounds");
    Require(nameOffset < table.namesSize, "invalid ELF section name offset");
    auto name = data.substr(
        static_cast<std::size_t>(table.namesOffset + nameOffset),
        static_cast<std::size_t>(table.namesSize - nameOffset));
    const auto end = name.find('\0');
    Require(end != std::string_view::npos, "unterminated ELF section name");
    section.name = name.substr(0, end);
    return section;
}

template <typename Visitor>
void ForEachSection(std::string_view data, const Visitor& visit)
{
    const auto table = ReadElfSectionTable(data);
    for (std::uint64_t index = 0; index < table.count; ++index) {
        visit(ReadElfSection(data, table, index));
    }
}

} // namespace aclpti::profiling::elf

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_ACL_PTI_PROFILING_DEVICE_ELF_SECTIONS_H

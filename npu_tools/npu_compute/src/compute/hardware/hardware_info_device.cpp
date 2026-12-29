/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "common/hardware_profile.h"
#include "hardware/hardware_info_device.h"

#include <acl/acl_rt.h>
#include <acl/acl_platform.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace npucompute {
namespace {
constexpr std::uint32_t DECIMAL_RADIX = 10;

std::uint32_t ArchFallbackFrequencyMhz(HardwareDeviceApi& api, int32_t deviceId)
{
    std::int64_t arch = 0;
    if (!api.GetDeviceAttribute(deviceId, ACL_DEV_ATTR_NPU_ARCH, &arch)) {
        return 0;
    }

    std::string soc;
    if (api.GetSocName(&soc)) {
        const auto frequency = FindSocFrequencyMhz(soc, arch);
        if (frequency != 0) {
            return frequency;
        }
    }

    const auto* profile = FindArchitecture(arch);
    return profile ? profile->fallbackMhz : 0;
}

constexpr double BYTES_PER_MB = 1024.0 * 1024.0;

void Diagnose(const DiagnosticSink* diagnostics, const std::string& message)
{
    if (diagnostics != nullptr && *diagnostics) {
        (*diagnostics)(message);
    }
}

std::string_view Trim(std::string_view value)
{
    constexpr std::string_view whitespace = " \t\r\n";
    const std::size_t first = value.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = value.find_last_not_of(whitespace);
    return value.substr(first, last - first + 1);
}

template <typename Integer>
bool ParseUnsigned(std::string_view text, Integer* value)
{
    const std::string_view trimmed = Trim(text);
    if (trimmed.empty()) {
        return false;
    }
    Integer parsedValue = 0;
    const Integer maximum = std::numeric_limits<Integer>::max();
    for (const char character : trimmed) {
        if (character < '0' || character > '9') {
            return false;
        }
        const Integer digit = static_cast<Integer>(static_cast<unsigned>(character) - static_cast<unsigned>('0'));
        if (parsedValue > (maximum - digit) / DECIMAL_RADIX) {
            return false;
        }
        parsedValue = parsedValue * DECIMAL_RADIX + digit;
    }
    *value = parsedValue;
    return true;
}

bool ReadCountAttribute(
    HardwareDeviceApi& api, int32_t deviceId, std::int32_t attribute, std::string_view fieldName, uint32_t* result,
    DiagnosticSink* diagnostics)
{
    std::int64_t value = 0;
    if (!api.GetDeviceAttribute(deviceId, attribute, &value)) {
        Diagnose(
            diagnostics,
            "GetDeviceAttribute failed for device " + std::to_string(deviceId) + ": " + std::string(fieldName));
        return false;
    }
    if (value < 0 || static_cast<uint64_t>(value) > std::numeric_limits<uint32_t>::max()) {
        Diagnose(diagnostics, "invalid " + std::string(fieldName) + " returned for device " + std::to_string(deviceId));
        return false;
    }
    *result = static_cast<uint32_t>(value);
    return true;
}

void CollectChipInfo(HardwareDeviceApi& api, int32_t deviceId, DeviceInfo* device, DiagnosticSink* diagnostics)
{
    std::string socName;
    if (!api.GetSocName(&socName) || socName.empty()) {
        Diagnose(diagnostics, "GetSocName failed or returned an empty value");
    } else {
        device->chipInfo = socName;
    }

    std::string chipVersion;
    if (!api.GetChipVersion(deviceId, &chipVersion)) {
        Diagnose(diagnostics, "GetChipVersion failed for device " + std::to_string(deviceId));
    } else if (!device->chipInfo.empty() && !chipVersion.empty()) {
        device->chipInfo += " " + chipVersion;
    }
}

void CollectArchitecture(HardwareDeviceApi& api, int32_t deviceId, DeviceInfo* device, DiagnosticSink* diagnostics)
{
    std::int64_t value = 0;
    if (!api.GetDeviceAttribute(deviceId, ACL_DEV_ATTR_NPU_ARCH, &value)) {
        Diagnose(
            diagnostics, "GetDeviceAttribute failed for device " + std::to_string(deviceId) + ": NPU architecture");
        return;
    }
    if (value < 0) {
        Diagnose(diagnostics, "invalid NPU architecture returned for device " + std::to_string(deviceId));
        return;
    }
    device->archInfo = std::to_string(value);
}

void CollectCpuInfo(HardwareDeviceApi& api, int32_t deviceId, CpuInfo* cpu, DiagnosticSink* diagnostics)
{
    if (!api.GetControlCpuCount(deviceId, &cpu->controlCpuCount)) {
        Diagnose(diagnostics, "GetControlCpuCount failed for device " + std::to_string(deviceId));
    }
    ReadCountAttribute(api, deviceId, ACL_DEV_ATTR_AICPU_CORE_NUM, "AI CPU core count", &cpu->aiCpuCount, diagnostics);
    if (!api.GetAiCpuFrequency(deviceId, &cpu->aiCpuFrequencyMhz)) {
        Diagnose(diagnostics, "GetAiCpuFrequency failed for device " + std::to_string(deviceId));
    }
}

void CollectAiCoreInfo(HardwareDeviceApi& api, int32_t deviceId, AiCoreInfo* aiCore, DiagnosticSink* diagnostics)
{
    ReadCountAttribute(api, deviceId, ACL_DEV_ATTR_AICORE_CORE_NUM, "AI Core count", &aiCore->aiCoreCount, diagnostics);
    ReadCountAttribute(api, deviceId, ACL_DEV_ATTR_CUBE_CORE_NUM, "Cube Core count", &aiCore->aiCubeCount, diagnostics);
    ReadCountAttribute(
        api, deviceId, ACL_DEV_ATTR_VECTOR_CORE_NUM, "Vector Core count", &aiCore->aiVectorCount, diagnostics);
    CollectAiCoreFrequencies(api, &aiCore->aiCubeFrequencyMhz, &aiCore->aiVectorFrequencyMhz, diagnostics, deviceId);
}

void CollectMemoryInfo(HardwareDeviceApi& api, int32_t deviceId, MemoryInfo* memory, DiagnosticSink* diagnostics)
{
    std::string totalBytesText;
    uint64_t totalBytes = 0;
    if (!api.GetPlatformValue(ACL_PLATFORM_MEMORY_SIZE, &totalBytesText)) {
        Diagnose(diagnostics, "GetPlatformValue failed: HBM total size");
    } else if (!ParseUnsigned(totalBytesText, &totalBytes)) {
        Diagnose(diagnostics, "invalid HBM total size");
    } else {
        memory->hbmTotalMb = static_cast<double>(totalBytes) / BYTES_PER_MB;
    }

    uint64_t freeBytes = 0;
    uint64_t allocatableBytes = 0;
    if (!api.GetHbmUsage(deviceId, &freeBytes, &allocatableBytes)) {
        Diagnose(diagnostics, "GetHbmUsage failed for device " + std::to_string(deviceId));
    } else if (freeBytes > allocatableBytes) {
        Diagnose(
            diagnostics, "invalid HBM usage returned for device " + std::to_string(deviceId) + ": freeBytes=" +
                             std::to_string(freeBytes) + " allocatableBytes=" + std::to_string(allocatableBytes) +
                             "; expected freeBytes in [0, " + std::to_string(allocatableBytes) + "] bytes");
    } else {
        memory->hbmUsedMb = static_cast<double>(allocatableBytes - freeBytes) / BYTES_PER_MB;
    }

    if (!api.GetHbmFrequency(deviceId, &memory->hbmFrequencyMhz)) {
        Diagnose(diagnostics, "GetHbmFrequency failed for device " + std::to_string(deviceId));
    }
}

} // namespace

bool CollectDeviceInfo(
    HardwareDeviceApi& api, DeviceInfo* device, CpuInfo* cpu, AiCoreInfo* aiCore, MemoryInfo* memory,
    DiagnosticSink* diagnostics, int32_t deviceId)
{
    if (device == nullptr || cpu == nullptr || aiCore == nullptr || memory == nullptr) {
        Diagnose(diagnostics, "HardwareInfo output is null");
        return false;
    }

    *device = {};
    *cpu = {};
    *aiCore = {};
    *memory = {};

    std::int32_t deviceCount = 0;
    if (!api.GetDeviceCount(&deviceCount)) {
        Diagnose(diagnostics, "GetDeviceCount failed");
        return true;
    }
    if (deviceCount < 0) {
        Diagnose(diagnostics, "invalid device count");
        return true;
    }
    device->npuCount = static_cast<uint32_t>(deviceCount);
    if (deviceCount == 0) {
        return true;
    }

    CollectChipInfo(api, deviceId, device, diagnostics);
    CollectArchitecture(api, deviceId, device, diagnostics);
    CollectCpuInfo(api, deviceId, cpu, diagnostics);
    CollectAiCoreInfo(api, deviceId, aiCore, diagnostics);
    CollectMemoryInfo(api, deviceId, memory, diagnostics);
    return true;
}

bool CollectDevice0Info(
    HardwareDeviceApi& api, DeviceInfo* device, CpuInfo* cpu, AiCoreInfo* aiCore, MemoryInfo* memory,
    DiagnosticSink* diagnostics)
{
    return CollectDeviceInfo(api, device, cpu, aiCore, memory, diagnostics, 0);
}

bool CollectAiCoreCounts(
    HardwareDeviceApi& api, std::uint32_t* aiCubeCount, std::uint32_t* aiVectorCount, DiagnosticSink* diagnostics,
    int32_t deviceId)
{
    if (aiCubeCount == nullptr || aiVectorCount == nullptr) {
        Diagnose(diagnostics, "AI Core count output is null");
        return false;
    }

    std::uint32_t cubeCount = 0;
    std::uint32_t vectorCount = 0;
    const bool readCube =
        ReadCountAttribute(api, deviceId, ACL_DEV_ATTR_CUBE_CORE_NUM, "Cube Core count", &cubeCount, diagnostics);
    const bool readVector =
        ReadCountAttribute(api, deviceId, ACL_DEV_ATTR_VECTOR_CORE_NUM, "Vector Core count", &vectorCount, diagnostics);
    *aiCubeCount = cubeCount;
    *aiVectorCount = vectorCount;
    return readCube && readVector;
}

bool CollectAiCoreFrequencies(
    HardwareDeviceApi& api, std::uint32_t* aiCubeFrequencyMhz, std::uint32_t* aiVectorFrequencyMhz,
    DiagnosticSink* diagnostics, int32_t deviceId)
{
    if (aiCubeFrequencyMhz == nullptr || aiVectorFrequencyMhz == nullptr) {
        Diagnose(diagnostics, "AI Core frequency output is null");
        return false;
    }

    *aiCubeFrequencyMhz = 0;
    *aiVectorFrequencyMhz = 0;
    if (api.GetAiCoreFrequencies(deviceId, aiCubeFrequencyMhz, aiVectorFrequencyMhz) && *aiCubeFrequencyMhz &&
        *aiVectorFrequencyMhz) {
        return true;
    }
    const auto fallback = ArchFallbackFrequencyMhz(api, deviceId);
    const auto fillMissing = [fallback, diagnostics, deviceId](std::uint32_t& value, const char* core) {
        if (value != 0) {
            return;
        }
        value = fallback;
        Diagnose(
            diagnostics,
            "GetAiCoreFrequencies failed for device " + std::to_string(deviceId) + " " + core +
                (fallback ? "; use " + std::to_string(fallback) + " MHz fallback" : "; frequency unavailable"));
    };
    fillMissing(*aiCubeFrequencyMhz, "AIC");
    fillMissing(*aiVectorFrequencyMhz, "AIV");
    return false;
}

SummaryHardwareInfo CollectSummaryHardwareInfo(HardwareDeviceApi& api, DiagnosticSink* diagnostics, int32_t deviceId)
{
    SummaryHardwareInfo summary;
    summary.collected = true;
    std::string soc;
    if (api.GetSocName(&soc) && !soc.empty()) {
        summary.socName = std::move(soc);
    }
    uint32_t aic = 0;
    uint32_t aiv = 0;
    CollectAiCoreCounts(api, &aic, &aiv, diagnostics, deviceId);
    if (aic > 0) {
        summary.cubeCoreCount = aic;
    }
    if (aiv > 0) {
        summary.vectorCoreCount = aiv;
    }
    aic = 0;
    aiv = 0;
    api.GetCurrentAiCoreFrequencies(deviceId, &aic, &aiv);
    if (aic > 0) {
        summary.currentAicFrequencyMhz = aic;
    }
    if (aiv > 0) {
        summary.currentAivFrequencyMhz = aiv;
    }
    aic = 0;
    aiv = 0;
    api.GetRatedAiCoreFrequencies(deviceId, &aic, &aiv);
    if (aic > 0) {
        summary.ratedAicFrequencyMhz = aic;
    }
    if (aiv > 0) {
        summary.ratedAivFrequencyMhz = aiv;
    }
    return summary;
}

} // namespace npucompute

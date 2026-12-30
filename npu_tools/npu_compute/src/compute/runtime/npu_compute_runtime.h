/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#ifndef NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_RUNTIME_NPU_COMPUTE_RUNTIME_H
#define NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_RUNTIME_NPU_COMPUTE_RUNTIME_H

#include "aclpti/aclpti.h"
#include "biu/biu_pipeline.h"
#include "hardware/hardware_info_collector.h"
#include "pmu/pmu_data_consumer.h"
#include "compute_types.h"
#include "runtime/section_config.h"
#include "runtime/kernel_metadata_collector.h"
#include "runtime/runtime_config.h"

#include <boost/filesystem/path.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace npucompute {

class ArtifactSink;

inline constexpr int kInitializeFailed = -1;

class NpuComputeRuntime {
public:
    ~NpuComputeRuntime();
    int Initialize(const RuntimeConfig& config, ArtifactSink& sink, aclptiCallbackFunc sessionCallback = nullptr);
    aclptiResult Submit(std::shared_ptr<const aclptiProfilingDataResult> snapshot);
    aclptiResult SubmitKernel(
        const aclpti::initialization::KernelLaunchInfo& launch,
        std::shared_ptr<const aclptiProfilingDataResult> snapshot);
    void ObserveRuntime(aclptiCallbackDomain domain, aclptiCallbackId cbid, const aclptiCallbackData* data) noexcept;
    void Rollback() noexcept;
    void Stop() noexcept;
    int ShutdownAfterPtiDrain();
    std::uint64_t RowCount() const { return row_count_; }
    std::uint64_t ErrorCount() const { return error_count_; }
    std::uint64_t ReplayCount() const { return replay_count_; }
    bool Degraded() const { return degraded_; }
    // Read after worker drain, together with RowCount/ErrorCount.
    bool PmSamplingComplete() const
    {
        return !pm_sampling_enabled_ || (pm_sampling_completed_ > 0 && pm_sampling_failures_ == 0);
    }

private:
    struct DeviceEnvironment {
        ReportConfig csv;
        SummaryHardwareInfo hardware;
        double syscntFrequencyHz = 0;
        int32_t logicDeviceId = -1;
    };

    struct ReportTiming {
        std::map<int32_t, double> occupancyFrequencies;
        SummaryHardwareInfo warpHardware;
        double warpSyscntFrequencyHz = 0;
    };

    struct PipelineStaging {
        ~PipelineStaging();
        boost::filesystem::path root;
        boost::filesystem::path directory;
        std::vector<PipeTraceFragmentInfo> fragments;
        uint64_t sequence = 0;
    };

    bool ConfigureReports(const RuntimeConfig& config);
    bool PreparePipelineStaging(PipelineStaging& staging);
    int StartReportCollection(bool legacyCallbacks);
    void DrainPmuConsumer();
    int InitializeHardwareCallbacks(aclptiCallbackFunc sessionCallback);
    void DisableHardwareCallbacks() noexcept;
    void CaptureReportEnvironment();
    DeviceEnvironment CaptureDeviceEnvironment(int32_t deviceId) const;
    void CaptureHardwareInfo(int32_t userDeviceId, int32_t reportDeviceId);
    void PublishHardwareInfo();
    aclptiResult ProcessPmuData(
        const aclptiProfilingDataResult& result, const DeviceEnvironment& environment, KernelMetadata metadata,
        const ReportTiming& timing);
    aclptiResult ProcessAdditionalReports(
        const aclptiProfilingDataResult& result, const std::string& prefix, const ReportTiming& timing,
        uint64_t sequence, aclptiResult firstStatus);
    void UpdateCollectionStats(const aclptiProfilingDataResult& result);
    aclptiResult ProcessWarpReport(
        const aclptiProfilingDataResult& result, const std::string& prefix, const ReportTiming& timing, bool required);
    aclptiResult ProcessPipelineReplay(
        std::uint64_t replayId, const aclptiPipelineData& replay, const BiuClockConfig& clocks,
        PipelineStaging& staging);
    aclptiResult ProcessPipelineData(
        const aclptiProfilingDataResult& result, const DeviceEnvironment& environment, PipelineStaging& staging);
    aclptiResult PublishPipelineArtifacts(const PipelineStaging& staging, const std::string& prefix);
    aclptiResult FinalizePipeline(const PipelineStaging& staging, const std::string& prefix, aclptiResult status);
    void ProcessOccupancy(
        const aclptiProfilingDataResult& result, const std::string& prefix, const ReportTiming& timing,
        uint64_t sequence) const;
    aclptiResult ProcessInstructionReports(
        const aclptiProfilingDataResult& result, const std::string& prefix, bool collectSource);

    std::mutex mutex_;
    std::mutex publication_mutex_;
    std::shared_ptr<PmuDataConsumer> pmu_consumer_;
    aclptiSubscribeHandle subscriber_ = nullptr;
    std::size_t enabled_hardware_callback_count_ = 0;
    std::int32_t csv_device_id_ = -1;
    KernelMetadata report_metadata_;
    std::optional<DeviceEnvironment> legacy_environment_;
    std::map<int32_t, DeviceEnvironment> device_environments_;
    std::optional<HostInfo> hardware_host_;
    std::string hardware_jsonl_;
    uint64_t hardware_record_count_ = 0;
    bool pm_sampling_enabled_ = false;
    std::uint64_t pm_sampling_completed_ = 0;
    std::uint64_t pm_sampling_failures_ = 0;
    bool pipeline_enabled_ = false;
    SectionConfig section_config_;
    ReportConfig csv_config_;
    std::optional<PipelineStaging> legacy_pipeline_;
    HardwareInfoCollector hardware_info_collector_{false};
    KernelMetadataCollector kernel_metadata_collector_;
    ArtifactSink* artifact_sink_ = nullptr;
    std::uint64_t row_count_ = 0;
    std::uint64_t error_count_ = 0;
    std::uint64_t replay_count_ = 0;
    std::uint64_t report_sequence_ = 0;
    bool degraded_ = false;
};

} // namespace npucompute

#endif // NPU_TOOLS_NPU_COMPUTE_SRC_COMPUTE_RUNTIME_NPU_COMPUTE_RUNTIME_H

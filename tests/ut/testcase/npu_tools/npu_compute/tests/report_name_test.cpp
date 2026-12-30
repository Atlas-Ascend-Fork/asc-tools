/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include <gtest/gtest.h>

#include "report/report_name.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include <unistd.h>

namespace {

int Check(bool condition, const char* expression, int line)
{
    if (condition) {
        return 0;
    }
    ADD_FAILURE_AT(__FILE__, line) << expression;
    return 1;
}

#define CHECK(expression)                               \
    do {                                                \
        if (Check((expression), #expression, __LINE__)) \
            return 1;                                   \
    } while (false)

using npucompute::cli::ReportNameSources;
using npucompute::cli::ReportTarget;
using npucompute::cli::ResolveReportTarget;
using npucompute::cli::ResolveReportTargetWithSources;

class TempDirectory {
public:
    TempDirectory()
    {
        std::string path_template =
            (boost::filesystem::temp_directory_path() / "npu-compute-report-name-test-XXXXXX").string();
        path_template.push_back('\0');
        char* created = ::mkdtemp(path_template.data());
        if (created != nullptr) {
            path_ = created;
        }
    }

    ~TempDirectory()
    {
        if (!path_.empty()) {
            boost::system::error_code error;
            boost::filesystem::remove_all(path_, error);
        }
    }

    const boost::filesystem::path& Path() const { return path_; }

private:
    boost::filesystem::path path_;
};

uint64_t FixedLocalEpochMilliseconds()
{
    std::tm local_time{};
    strptime("20231115061320", "%Y%m%d%H%M%S", &local_time);
    local_time.tm_isdst = -1;
    return static_cast<uint64_t>(std::mktime(&local_time)) * 1000U + 123U;
}

struct FixedSources {
    uint64_t epoch_milliseconds = FixedLocalEpochMilliseconds();
    std::vector<std::array<uint8_t, 4>> random_values;
    std::size_t random_index = 0;
    bool fail_epoch = false;
    bool fail_random = false;
};

bool FixedEpoch(uint64_t* value, void* context, std::string* error)
{
    auto* sources = static_cast<FixedSources*>(context);
    if (sources->fail_epoch) {
        if (error != nullptr) {
            *error = "injected epoch failure";
        }
        return false;
    }
    *value = sources->epoch_milliseconds;
    return true;
}

bool FixedRandom(std::array<uint8_t, 4>* value, void* context, std::string* error)
{
    auto* sources = static_cast<FixedSources*>(context);
    if (sources->fail_random || sources->random_index >= sources->random_values.size()) {
        if (error != nullptr) {
            *error = "injected random failure";
        }
        return false;
    }
    *value = sources->random_values[sources->random_index++];
    return true;
}

ReportNameSources Sources(const boost::filesystem::path& current_directory, FixedSources* fixed)
{
    ReportNameSources sources;
    sources.current_directory = current_directory;
    sources.epoch_milliseconds = &FixedEpoch;
    sources.random_bytes = &FixedRandom;
    sources.context = fixed;
    return sources;
}

bool WriteFile(const boost::filesystem::path& path)
{
    std::ofstream output(path.string(), std::ios::binary | std::ios::trunc);
    output << "existing";
    return output.good();
}

int TestDefaultAndDirectoryTargets()
{
    TempDirectory temporary;
    CHECK(!temporary.Path().empty());
    FixedSources fixed;
    fixed.random_values = {{{0x01U, 0x23U, 0xabU, 0xffU}}, {{0xdeU, 0xadU, 0xbeU, 0xefU}}};
    const ReportNameSources sources = Sources(temporary.Path(), &fixed);
    ReportTarget target;
    std::string error = "old error";

    const bool resolved_default = ResolveReportTargetWithSources(std::nullopt, sources, &target, &error);
    if (!resolved_default) {
        std::fprintf(stderr, "default target error: %s\n", error.c_str());
    }
    CHECK(resolved_default);
    CHECK(error.empty());
    CHECK(target.path == temporary.Path() / "report_20231115061320_19115007.npu-rep");

    const boost::filesystem::path output_directory = temporary.Path() / "reports";
    CHECK(boost::filesystem::create_directory(output_directory));
    CHECK(ResolveReportTargetWithSources(output_directory.string(), sources, &target, &error));
    CHECK(target.path == output_directory / "report_20231115061320_35928559.npu-rep");
    return 0;
}

int TestExplicitFileTarget()
{
    TempDirectory temporary;
    CHECK(!temporary.Path().empty());
    FixedSources fixed;
    const ReportNameSources sources = Sources(temporary.Path(), &fixed);
    ReportTarget target;
    std::string error;

    CHECK(ResolveReportTargetWithSources("custom.npu-rep", sources, &target, &error));
    CHECK(target.path == temporary.Path() / "custom.npu-rep");
    CHECK(fixed.random_index == 0U);

    CHECK(WriteFile(target.path));
    CHECK(!ResolveReportTargetWithSources("custom.npu-rep", sources, &target, &error));
    CHECK(error.find("exists") != std::string::npos);
    return 0;
}

int TestCollisionRetry()
{
    TempDirectory temporary;
    CHECK(!temporary.Path().empty());
    FixedSources fixed;
    fixed.random_values = {{{0x00U, 0x00U, 0x00U, 0x01U}}, {{0x00U, 0x00U, 0x00U, 0x02U}}};
    CHECK(WriteFile(temporary.Path() / "report_20231115061320_00000001.npu-rep"));
    const ReportNameSources sources = Sources(temporary.Path(), &fixed);
    ReportTarget target;
    std::string error;

    CHECK(ResolveReportTargetWithSources(std::nullopt, sources, &target, &error));
    CHECK(target.path == temporary.Path() / "report_20231115061320_00000002.npu-rep");
    CHECK(fixed.random_index == 2U);
    return 0;
}

int TestInvalidTargetsAndSources()
{
    TempDirectory temporary;
    CHECK(!temporary.Path().empty());
    FixedSources fixed;
    fixed.random_values = {{{0x01U, 0x02U, 0x03U, 0x04U}}};
    ReportNameSources sources = Sources(temporary.Path(), &fixed);
    ReportTarget target;
    std::string error;

    CHECK(!ResolveReportTargetWithSources("report.rep", sources, &target, &error));
    CHECK(!error.empty());
    CHECK(!ResolveReportTargetWithSources(".npu-rep", sources, &target, &error));
    CHECK(error.find("expects a new .npu-rep file") != std::string::npos);
    CHECK(!ResolveReportTargetWithSources("missing/report.npu-rep", sources, &target, &error));
    CHECK(error.find("missing") != std::string::npos);
    CHECK(!ResolveReportTargetWithSources(std::string(), sources, &target, &error));

    fixed.fail_random = true;
    CHECK(!ResolveReportTargetWithSources(std::nullopt, sources, &target, &error));
    CHECK(error == "injected random failure");

    fixed.fail_random = false;
    fixed.fail_epoch = true;
    CHECK(!ResolveReportTargetWithSources(std::nullopt, sources, &target, &error));
    CHECK(error == "injected epoch failure");
    return 0;
}

int TestProductionEntryForExplicitTarget()
{
    TempDirectory temporary;
    CHECK(!temporary.Path().empty());
    const boost::filesystem::path explicit_path = temporary.Path() / "production.npu-rep";
    ReportTarget target;
    std::string error;
    CHECK(ResolveReportTarget(explicit_path.string(), &target, &error));
    CHECK(error.empty());
    CHECK(target.path == explicit_path);
    return 0;
}

int TestProductionRandomSource()
{
    TempDirectory temporary;
    CHECK(!temporary.Path().empty());
    ReportTarget target;
    std::string error;

    CHECK(ResolveReportTarget(temporary.Path().string(), &target, &error));
    CHECK(error.empty());
    CHECK(target.path.parent_path() == temporary.Path());
    CHECK(target.path.filename().string().find("report_") == 0U);
    CHECK(target.path.extension() == ".npu-rep");
    return 0;
}

} // namespace

static int RunSuiteMain()
{
    if (TestDefaultAndDirectoryTargets() != 0 || TestExplicitFileTarget() != 0 || TestCollisionRetry() != 0 ||
        TestInvalidTargetsAndSources() != 0 || TestProductionEntryForExplicitTarget() != 0 ||
        TestProductionRandomSource() != 0) {
        return 1;
    }
    return 0;
}

TEST(NpuComputeReportName, Main) { ASSERT_EQ(RunSuiteMain(), 0) << "NpuComputeReportName reported failure"; }

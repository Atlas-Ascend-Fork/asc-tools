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

#include "config/config.h"
#include "launch/collection_session.h"
#include "launch/launcher.h"

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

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

using npucompute::cli::CliConfig;
using npucompute::cli::ParseCli;
using npucompute::cli::PrintUsage;

bool Parse(const std::vector<std::string>& arguments, CliConfig* config, std::vector<std::string>* errors)
{
    std::vector<std::string> storage = arguments;
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (std::string& argument : storage) {
        argv.push_back(argument.data());
    }
    return ParseCli(static_cast<int>(argv.size()), argv.data(), config, errors);
}

std::string ReadStream(FILE* stream)
{
    std::string content;
    std::rewind(stream);
    char buffer[256];
    while (std::fgets(buffer, sizeof(buffer), stream) != nullptr) {
        content += buffer;
    }
    return content;
}

int TestCollectionExport()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(Parse(
        {"npu-compute", "--section", "PipeUtilization", "-o", "result.npu-rep", "./app", "--app-value"}, &config,
        &errors));
    CHECK(errors.empty());
    CHECK(config.export_path == "result.npu-rep");
    CHECK(config.program == "./app");
    CHECK(config.program_arguments == std::vector<std::string>{"--app-value"});

    CHECK(Parse({"npu-compute", "--section", "Memory", "--export", "reports", "./app"}, &config, &errors));
    CHECK(config.export_path == "reports");
    CHECK(Parse({"npu-compute", "--section", "Memory", "./app"}, &config, &errors));
    CHECK(!config.export_path);
    CHECK(!config.import_path);
    CHECK(!Parse({"npu-compute", "--section", "Memory", "--export", "", "./app"}, &config, &errors));
    CHECK(errors == std::vector<std::string>({"--export requires a non-empty output path."}));
    CHECK(!config.export_path);
    return 0;
}

int TestPipelineOption()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(Parse({"npu-compute", "--section", "Pipeline", "./app"}, &config, &errors));
    CHECK(errors.empty());
    CHECK(config.collect_pipeline);
    CHECK(config.sections == std::vector<std::string>{"Pipeline"});
    CHECK(Parse({"npu-compute", "--section=Pipeline", "--section", "Memory", "./app"}, &config, &errors));
    CHECK(config.collect_pipeline);
    CHECK(Parse(
        {"npu-compute", "--section", "Pipeline", "--section", "ArithmeticUtilization", "--section",
         "ResourceConflictRatio", "./app"},
        &config, &errors));
    CHECK(config.collect_pipeline);
    CHECK(config.sections == std::vector<std::string>({"Pipeline", "ArithmeticUtilization", "ResourceConflictRatio"}));
    CHECK(!Parse({"npu-compute", "--pipeline", "--section", "Memory", "./app"}, &config, &errors));
    CHECK(errors == std::vector<std::string>({"unknown option '--pipeline'. Use --help to see supported options."}));
    return 0;
}

int TestBusinessExitCodes()
{
    CHECK(npucompute::cli::kUsageErrorExitCode == 2);
    CHECK(npucompute::cli::kCollectionErrorExitCode == 3);
    CHECK(npucompute::cli::kReportErrorExitCode == 4);
    CHECK(npucompute::cli::kInternalErrorExitCode == 5);
    return 0;
}

int TestImportExportParsing()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(Parse({"npu-compute", "--import", "old.npu-rep", "--export", "new.npu-rep"}, &config, &errors));
    CHECK(config.import_path == "old.npu-rep");
    CHECK(config.export_path == "new.npu-rep");
    CHECK(config.program.empty());

    CHECK(Parse({"npu-compute", "-i", "old.npu-rep", "-o", "new.npu-rep"}, &config, &errors));
    CHECK(config.import_path == "old.npu-rep");
    CHECK(config.export_path == "new.npu-rep");

    CHECK(Parse({"npu-compute", "-iold.npu-rep", "-onew.npu-rep"}, &config, &errors));
    CHECK(config.import_path == "old.npu-rep");
    CHECK(config.export_path == "new.npu-rep");
    CHECK(Parse({"npu-compute", "--import", "old.npu-rep"}, &config, &errors));
    CHECK(config.import_path == "old.npu-rep");
    CHECK(!config.export_path);
    CHECK(!Parse({"npu-compute", "--import", ""}, &config, &errors));
    CHECK(errors == std::vector<std::string>({"--import expects a report file, but no file was specified."}));
    CHECK(!config.import_path);
    return 0;
}

int TestInlineLongOptionValues()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(Parse(
        {"npu-compute", "--section=Memory", "--replay-mode=kernel", "--export=result.npu-rep", "./app"}, &config,
        &errors));
    CHECK(errors.empty());
    CHECK(config.sections == std::vector<std::string>({"Memory"}));
    CHECK(config.replay_mode_specified);
    CHECK(config.export_path == "result.npu-rep");
    CHECK(config.program == "./app");
    return 0;
}

int TestForceOptionsAreRejected()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(!Parse({"npu-compute", "--section", "Memory", "-f", "./app"}, &config, &errors));
    CHECK(!errors.empty());
    errors.clear();
    CHECK(!Parse(
        {"npu-compute", "--section", "Memory", "-o", "result.npu-rep", "--force-overwrite", "./app"}, &config,
        &errors));
    CHECK(!errors.empty());
    return 0;
}

int TestExistingCliBehavior()
{
    CliConfig config;
    std::vector<std::string> errors;
    const bool parsed = Parse(
        {"npu-compute",
         "--section",
         "PipeUtilization",
         "--section",
         "Memory",
         "--section",
         "MemoryL0",
         "--section",
         "MemoryUB",
         "--section",
         "L2Cache",
         "--section",
         "ArithmeticUtilization",
         "--section",
         "ResourceConflictRatio",
         "--section",
         "ArithmeticUtilization",
         "./app",
         "--export",
         "app-owned",
         "--force-overwrite"},
        &config, &errors);
    if (!parsed) {
        for (const std::string& error : errors) {
            std::fprintf(stderr, "APP argv parse error: %s\n", error.c_str());
        }
    }
    CHECK(parsed);
    CHECK(
        config.sections == std::vector<std::string>(
                               {"PipeUtilization", "Memory", "MemoryL0", "MemoryUB", "L2Cache", "ArithmeticUtilization",
                                "ResourceConflictRatio"}));
    CHECK(!config.export_path.has_value());
    CHECK(config.program_arguments == std::vector<std::string>({"--export", "app-owned", "--force-overwrite"}));
    return 0;
}

int TestHelpWithoutErrors()
{
    const std::vector<std::vector<std::string>> help_arguments = {
        {"npu-compute", "-h"},
        {"npu-compute", "--help"},
        {"npu-compute", "-h", "--help"},
        {"npu-compute", "--section", "Memory", "--help", "--export", "result.npu-rep"},
    };
    for (const auto& arguments : help_arguments) {
        CliConfig config;
        std::vector<std::string> errors;
        CHECK(Parse(arguments, &config, &errors));
        CHECK(errors.empty());
        CHECK(config.show_help);
        CHECK(config.program.empty());
        CHECK(config.program_arguments.empty());
    }
    return 0;
}

int TestHelpReportsAllOptionErrors()
{
    CliConfig config;
    std::vector<std::string> errors;

    CHECK(!Parse({"npu-compute", "--bad-option", "--help"}, &config, &errors));
    CHECK(errors == std::vector<std::string>({"unknown option '--bad-option'. Use --help to see supported options."}));
    CHECK(config.show_help);

    errors.clear();
    CHECK(!Parse({"npu-compute", "--section", "Invalid", "--help"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>({"unsupported section name 'Invalid'. Names are case-sensitive; use "
                                            "--list-sections to see supported names."}));
    CHECK(config.show_help);

    errors.clear();
    CHECK(!Parse({"npu-compute", "--section", "--help"}, &config, &errors));
    CHECK(
        errors ==
        std::vector<std::string>({"--section requires a section name. Use --list-sections to see supported names."}));
    CHECK(config.show_help);

    errors.clear();
    CHECK(!Parse({"npu-compute", "--bad-one", "--bad-two", "--help"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>(
                      {"unknown option '--bad-one'. Use --help to see supported options.",
                       "unknown option '--bad-two'. Use --help to see supported options."}));
    CHECK(config.show_help);

    errors.clear();
    CHECK(!Parse({"npu-compute", "--bad-one", "--bad-two"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>(
                      {"unknown option '--bad-one'. Use --help to see supported options.",
                       "unknown option '--bad-two'. Use --help to see supported options."}));
    CHECK(!config.show_help);

    errors.clear();
    CHECK(Parse({"npu-compute", "hh", "-h", "/path/to/run.sh"}, &config, &errors));
    CHECK(errors.empty());
    CHECK(config.sets == std::vector<std::string>({"basic"}));
    CHECK(config.program == "hh");
    CHECK(config.program_arguments == std::vector<std::string>({"-h", "/path/to/run.sh"}));

    errors.clear();
    CHECK(!Parse({"npu-compute", "--section", "Invalid", "--replay-mode", "invalid", "--help"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>(
                      {"unsupported section name 'Invalid'. Names are case-sensitive; use --list-sections to see "
                       "supported names.",
                       "unsupported replay mode 'invalid'. Supported values: kernel, application."}));
    CHECK(config.show_help);
    return 0;
}

int TestHelpAcceptsListSectionsCombination()
{
    const std::vector<std::vector<std::string>> arguments = {
        {"npu-compute", "--list-sections", "--help"},
        {"npu-compute", "--help", "--list-sections"},
    };
    for (const auto& argument : arguments) {
        CliConfig config;
        std::vector<std::string> errors;
        CHECK(Parse(argument, &config, &errors));
        CHECK(errors.empty());
        CHECK(config.show_help);
        CHECK(config.list_sections);
    }
    return 0;
}

int TestHelpMatchingAndProgramBoundary()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(!Parse({"npu-compute", "--help=value"}, &config, &errors));
    CHECK(!errors.empty());

    errors.clear();
    CHECK(!Parse({"npu-compute", "-hh"}, &config, &errors));
    CHECK(!errors.empty());

    errors.clear();
    CHECK(Parse({"npu-compute", "--section", "Memory", "./app", "--bad-option", "--help", "-h"}, &config, &errors));
    CHECK(errors.empty());
    CHECK(!config.show_help);
    CHECK(config.program == "./app");
    CHECK(config.program_arguments == std::vector<std::string>({"--bad-option", "--help", "-h"}));
    return 0;
}

int TestMissingValueAndDuplicateState()
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const std::string option : {"--import", "--export"}) {
        CHECK(!Parse({"npu-compute", option, "--help", option, "file.npu-rep"}, &config, &errors));
        CHECK(errors.size() == 2);
        CHECK(errors[1] == option + " may only be specified once");
        CHECK(!config.import_path && !config.export_path);
    }
    CHECK(!Parse({"npu-compute", "--replay-mode", "--help"}, &config, &errors));
    CHECK(config.replay_mode_specified);
    CHECK(
        errors == std::vector<std::string>({"--replay-mode requires a mode. Supported values: kernel, application."}));
    CHECK(!Parse({"npu-compute", "--replay-mode", "--help", "--replay-mode", "kernel"}, &config, &errors));
    CHECK(config.replay_mode_specified);
    CHECK(errors.size() == 2);
    CHECK(errors[1] == "--replay-mode may only be specified once");
    CHECK(!Parse({"npu-compute", "--replay-mode=", "--replay-mode", "kernel"}, &config, &errors));
    CHECK(errors.size() == 2);
    CHECK(errors[1] == "--replay-mode may only be specified once");
    return 0;
}

int TestNullArgumentsAndStateReset()
{
    CliConfig config;
    std::vector<std::string> errors;
    char name[] = "npu-compute";
    char section[] = "--section";
    char memory[] = "Memory";
    char help[] = "--help";
    char* missing_value[] = {name, section, nullptr};
    CHECK(!ParseCli(3, missing_value, &config, &errors));
    CHECK(
        errors ==
        std::vector<std::string>({"--section requires a section name. Use --list-sections to see supported names."}));
    char* empty_program[] = {name, section, memory, nullptr, help};
    CHECK(!ParseCli(5, empty_program, &config, &errors));
    CHECK(!config.show_help);
    CHECK(config.program.empty());
    CHECK(config.program_arguments == std::vector<std::string>({"--help"}));
    CHECK(Parse(
        {"npu-compute", "--section", "Memory", "--section", "L2Cache", "--section", "Memory", "app"}, &config,
        &errors));
    CHECK(config.sections == std::vector<std::string>({"Memory", "L2Cache"}));
    CHECK(Parse({"npu-compute", "--help"}, &config, &errors));
    CHECK(config.show_help && errors.empty());
    CHECK(config.sections.empty() && config.program.empty() && config.program_arguments.empty());
    CHECK(!config.import_path && !config.export_path && !config.replay_mode_specified && !config.list_sections);
    return 0;
}

int TestSets()
{
    CliConfig config;
    std::vector<std::string> errors;
    const std::vector<std::string> basic = {"Pipeline", "PipeUtilization",       "Memory",      "MemoryL0", "MemoryUB",
                                            "L2Cache",  "ArithmeticUtilization", "OverheadStat"};
    auto full = basic;
    full.push_back("ResourceConflictRatio");
    full.push_back("PmSampling");
    full.push_back("SourceCounter");
    full.push_back("Roofline");
    full.push_back("Occupancy");
    CHECK(Parse({"npu-compute", "--set", "basic", "./app"}, &config, &errors));
    CHECK(config.sections == basic && config.collect_pipeline);
    CHECK(Parse({"npu-compute", "./app"}, &config, &errors));
    CHECK(config.sets == std::vector<std::string>({"basic"}));
    CHECK(config.sections == basic && config.collect_pipeline);
    CHECK(Parse({"npu-compute", "--set=full", "--set", "basic", "--section", "Memory", "./app"}, &config, &errors));
    CHECK(config.sections == full);
    auto reordered = basic;
    reordered.erase(reordered.begin() + 2);
    reordered.insert(reordered.begin(), "Memory");
    CHECK(Parse({"npu-compute", "--section", "Memory", "--set", "basic", "./app"}, &config, &errors));
    CHECK(config.sections == reordered);
    CHECK(Parse(
        {"npu-compute", "--set", "basic", "--section", "ResourceConflictRatio", "--section", "PmSampling", "--section",
         "SourceCounter", "--section", "Roofline", "--section", "Occupancy", "--replay-mode=kernel", "-o", "x.npu-rep",
         "./app", "--set", "full"},
        &config, &errors));
    CHECK(config.sections == full);
    CHECK(config.program_arguments == std::vector<std::string>({"--set", "full"}));
    CHECK(Parse({"npu-compute", "--set", "full", "--", "--app", "--set", "basic"}, &config, &errors));
    CHECK(config.sections == full && config.program == "--app");
    CHECK(config.program_arguments == std::vector<std::string>({"--set", "basic"}));
    CHECK(Parse({"npu-compute", "--", "--app"}, &config, &errors));
    CHECK(config.sections == basic && config.program == "--app");
    CHECK(!Parse({"npu-compute", "--set", "--", "--app"}, &config, &errors));
    CHECK(errors == std::vector<std::string>{"--set requires a set name. Use --list-sets to see supported names."});
    CHECK(config.program == "--app" && config.sections.empty());
    CHECK(Parse({"npu-compute", "--list-sets", "--"}, &config, &errors));
    CHECK(config.list_sets && config.program.empty());
    CHECK(!Parse({"npu-compute", "--list-sets", "--", "--app"}, &config, &errors));
    CHECK(errors == std::vector<std::string>{"Use --list-sets by itself, without a target program or other options."});
    CHECK(Parse({"npu-compute", "--list-sets"}, &config, &errors));
    CHECK(!Parse({"npu-compute", "--list-sets", "--list-sections"}, &config, &errors));
    CHECK(errors == std::vector<std::string>{"Use either --list-sections or --list-sets by itself."});
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"--set"},
             {"--set="},
             {"--set", ""},
             {"--set", "Basic"},
             {"--set", "basic,full"},
             {"--set", "basic"},
             {"--set", "basic", "--import", "x.npu-rep"},
             {"--list-sets", "--list-sets"},
             {"--list-sets=basic"},
             {"--list-sets", "--set", "basic"},
             {"--list-sets", "--section", "Memory"},
             {"--list-sets", "--replay-mode", "kernel"},
             {"--list-sets", "-o", "x.npu-rep"},
             {"--list-sets", "--import", "x.npu-rep"},
             {"--list-sets", "./app"}}) {
        auto command = args;
        command.insert(command.begin(), "npu-compute");
        CHECK(!Parse(command, &config, &errors));
        CHECK(!errors.empty());
    }
    CHECK(Parse({"npu-compute", "-h", "--set", "basic"}, &config, &errors));
    CHECK(Parse({"npu-compute", "--list-sets", "--help"}, &config, &errors));
    CHECK(!Parse({"npu-compute", "--help", "--set", "invalid"}, &config, &errors));
    return 0;
}

TEST(NpuComputeCli, OverheadStatIsKernelOnlyAndExplicitSelectionIsDeduplicated)
{
    CliConfig config;
    std::vector<std::string> errors;
    ASSERT_TRUE(
        Parse({"npu-compute", "--section", "OverheadStat", "--section", "OverheadStat", "./app"}, &config, &errors));
    EXPECT_EQ(config.sections, std::vector<std::string>{"OverheadStat"});
    ASSERT_TRUE(Parse({"npu-compute", "--section", "Memory", "./app"}, &config, &errors));
    EXPECT_EQ(config.sections, std::vector<std::string>{"Memory"});
    EXPECT_FALSE(Parse({"npu-compute", "--section", "overheadstat", "./app"}, &config, &errors));
    EXPECT_FALSE(
        Parse({"npu-compute", "--replay-mode=application", "--section", "OverheadStat", "./app"}, &config, &errors));
}

int TestSeparatorBoundary()
{
    CliConfig config;
    std::vector<std::string> errors;
    const std::vector<std::string> app_arguments = {"--help", "-h", "--section", "Pipeline", "--export",
                                                    "x",      "--", "",          "two words"};
    for (const std::string program : {"./app", "--app", "-app", "--help", "-h", "--", "-"}) {
        std::vector<std::string> arguments = {"npu-compute", "--section", "Memory", "--", program};
        arguments.insert(arguments.end(), app_arguments.begin(), app_arguments.end());
        CHECK(Parse(arguments, &config, &errors));
        CHECK(errors.empty());
        CHECK(config.program == program);
        CHECK(config.program_arguments == app_arguments);
        CHECK(config.sections == std::vector<std::string>{"Memory"});
        CHECK(!config.show_help && !config.list_sections && !config.collect_pipeline);
        CHECK(!config.export_path && !config.import_path && !config.replay_mode_specified);
    }
    for (bool separator : {false, true}) {
        std::vector<std::string> arguments = {
            "npu-compute", "--section", "Memory", "--export=result.npu-rep", "--replay-mode=kernel"};
        if (separator) {
            arguments.push_back("--");
        }
        arguments.push_back("./app");
        arguments.insert(arguments.end(), app_arguments.begin(), app_arguments.end());
        CHECK(Parse(arguments, &config, &errors));
        CHECK(errors.empty());
        CHECK(config.program == "./app" && config.program_arguments == app_arguments);
        CHECK(config.sections == std::vector<std::string>{"Memory"});
        CHECK(config.export_path == "result.npu-rep" && !config.import_path);
        CHECK(config.replay_mode_specified && config.replay_mode == npucompute::cli::ReplayMode::Kernel);
        CHECK(!config.show_help && !config.list_sections && !config.collect_pipeline);
    }
    CHECK(Parse({"npu-compute", "--help"}, &config, &errors));
    CHECK(config.show_help && config.program.empty() && config.program_arguments.empty());
    CHECK(config.sections.empty() && !config.export_path && !config.replay_mode_specified);
    return 0;
}

int TestSeparatorMissingValues()
{
    struct MissingValueCase {
        const char* option;
        const char* error;
    };
    const MissingValueCase cases[] = {
        {"--section", "--section requires a section name. Use --list-sections to see supported names."},
        {"--replay-mode", "--replay-mode requires a mode. Supported values: kernel, application."},
        {"--import", "--import expects a report file, but no file was provided."},
        {"-i", "--import expects a report file, but no file was provided."},
        {"--export", "--export requires an output path: a report file or directory."},
        {"-o", "--export requires an output path: a report file or directory."},
    };
    for (const auto& test : cases) {
        CliConfig config;
        std::vector<std::string> errors;
        CHECK(!Parse({"npu-compute", test.option, "--", "--app", "--help"}, &config, &errors));
        CHECK(errors == std::vector<std::string>{test.error});
        CHECK(config.program == "--app");
        CHECK(config.program_arguments == std::vector<std::string>{"--help"});
        CHECK(!config.show_help && !config.import_path && !config.export_path && config.sections.empty());
        CHECK(config.replay_mode_specified == (std::string(test.option) == "--replay-mode"));
        CHECK(!Parse({"npu-compute", test.option, "--"}, &config, &errors));
        CHECK(errors == std::vector<std::string>{test.error});
        CHECK(config.program.empty() && config.program_arguments.empty());
    }
    return 0;
}

int TestSeparatorValidation()
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const std::vector<std::string> arguments :
         {std::vector<std::string>{"npu-compute", "--section", "Memory", "--"},
          std::vector<std::string>{"npu-compute", "--section", "Memory", "--", "", "--help"}}) {
        CHECK(!Parse(arguments, &config, &errors));
        CHECK(
            errors == std::vector<std::string>{"Collection requires a target program after the collection options. "
                                               "Use --import to unpack a report."});
        CHECK(!config.show_help && config.program.empty());
    }
    CHECK(config.program_arguments == std::vector<std::string>{"--help"});
    CHECK(!Parse({"npu-compute", "--import", "report.npu-rep", "--", "./app"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>{
                      "Use --import <report-file> alone or with --export <directory> as the only additional option."});
    CHECK(!Parse({"npu-compute", "--list-sections", "--", "./app"}, &config, &errors));
    CHECK(
        errors ==
        std::vector<std::string>{"Use --list-sections by itself, without a target program or other options."});
    CHECK(Parse({"npu-compute", "--list-sections", "--"}, &config, &errors));
    CHECK(config.list_sections && config.program.empty());
    CHECK(Parse({"npu-compute", "--help", "--"}, &config, &errors));
    CHECK(config.show_help && config.program.empty());
    CHECK(Parse({"npu-compute", "--import", "report.npu-rep", "--"}, &config, &errors));
    CHECK(config.import_path == "report.npu-rep" && config.program.empty());
    for (const std::string option : {"--bad", "---"}) {
        CHECK(!Parse({"npu-compute", option, "--", "./app", "--help"}, &config, &errors));
        CHECK(
            errors ==
            std::vector<std::string>{"unknown option '" + option + "'. Use --help to see supported options."});
        CHECK(config.program == "./app" && !config.show_help);
        CHECK(config.program_arguments == std::vector<std::string>{"--help"});
    }
    CHECK(!Parse({"npu-compute", "--bad", "--help", "--", "./app"}, &config, &errors));
    CHECK(config.show_help && errors.size() == 1 && config.program == "./app");
    return 0;
}

int TestSeparatorLiteralValues()
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const std::string option : {"--export=--", "-o--"}) {
        CHECK(Parse({"npu-compute", "--section", "Memory", option, "--", "./app"}, &config, &errors));
        CHECK(config.export_path == "--" && config.program == "./app");
    }
    for (const std::string option : {"--import=--", "-i--"}) {
        CHECK(Parse({"npu-compute", option, "--"}, &config, &errors));
        CHECK(config.import_path == "--" && config.program.empty());
    }
    CHECK(Parse({"npu-compute", "--section", "Memory", "--export", "./--", "--", "./app"}, &config, &errors));
    CHECK(config.export_path == "./--");
    CHECK(!Parse({"npu-compute", "--section=--", "--", "./app"}, &config, &errors));
    CHECK(
        errors ==
        std::vector<std::string>{
            "unsupported section name '--'. Names are case-sensitive; use --list-sections to see supported names."});
    CHECK(!Parse({"npu-compute", "--replay-mode=--", "--", "./app"}, &config, &errors));
    CHECK(errors == std::vector<std::string>{"unsupported replay mode '--'. Supported values: kernel, application."});
    return 0;
}

int TestCombinationValidationOrder()
{
    CliConfig config;
    std::vector<std::string> errors;
    CHECK(!Parse({"npu-compute", "--export", "result.npu-rep"}, &config, &errors));
    CHECK(errors == std::vector<std::string>{"--export requires a collection command or --import."});
    CHECK(!Parse({"npu-compute"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>{"Collection requires a target program after the collection options. "
                                           "Use --import to unpack a report."});
    CHECK(!Parse({"npu-compute", "--section", "Memory"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>{"Collection requires a target program after the collection options. "
                                           "Use --import to unpack a report."});
    CHECK(!Parse({"npu-compute", "--list-sections", "--import", "report.npu-rep", "./app"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>{
                      "Use --import <report-file> alone or with --export <directory> as the only additional option."});
    CHECK(!Parse({"npu-compute", "--import", "report.npu-rep", "./app"}, &config, &errors));
    CHECK(
        errors == std::vector<std::string>{
                      "Use --import <report-file> alone or with --export <directory> as the only additional option."});
    CHECK(Parse({"npu-compute", "--import", "report.npu-rep"}, &config, &errors));
    CHECK(errors.empty());
    CHECK(Parse({"npu-compute", "--help", "--export", "result.npu-rep"}, &config, &errors));
    CHECK(errors.empty());
    CHECK(!Parse({"npu-compute", "--bad", "--export", "result.npu-rep"}, &config, &errors));
    CHECK(errors == std::vector<std::string>{"unknown option '--bad'. Use --help to see supported options."});
    return 0;
}

int TestHelpText()
{
    FILE* stream = std::tmpfile();
    CHECK(stream != nullptr);
    PrintUsage(stream, "npu-compute");
    CHECK(std::fflush(stream) == 0);
    const std::string usage = ReadStream(stream);
    CHECK(std::fclose(stream) == 0);
    CHECK(usage.find("[options] [--] <program> [program-arguments]") != std::string::npos);
    CHECK(usage.find("Optional '--' separates") == std::string::npos);
    CHECK(usage.find("Optional separator before the target program.") != std::string::npos);
    CHECK(usage.find("Required if the program name starts with '-'.") != std::string::npos);
    CHECK(usage.find("force-overwrite") == std::string::npos);
    CHECK(usage.find("-o, --export") != std::string::npos);
    CHECK(usage.find("-i, --import") != std::string::npos);
    return 0;
}

} // namespace

static int RunSuiteMain()
{
    if (TestSets() != 0 || TestCombinationValidationOrder() != 0 || TestSeparatorBoundary() != 0 ||
        TestSeparatorMissingValues() != 0 || TestSeparatorValidation() != 0 || TestSeparatorLiteralValues() != 0 ||
        TestBusinessExitCodes() != 0 || TestCollectionExport() != 0 || TestPipelineOption() != 0 ||
        TestImportExportParsing() != 0 || TestInlineLongOptionValues() != 0 || TestForceOptionsAreRejected() != 0 ||
        TestExistingCliBehavior() != 0 || TestHelpWithoutErrors() != 0 || TestHelpReportsAllOptionErrors() != 0 ||
        TestHelpAcceptsListSectionsCombination() != 0 || TestHelpMatchingAndProgramBoundary() != 0 ||
        TestMissingValueAndDuplicateState() != 0 || TestNullArgumentsAndStateReset() != 0 || TestHelpText() != 0) {
        return 1;
    }
    return 0;
}

TEST(NpuComputeCli, Main) { ASSERT_EQ(RunSuiteMain(), 0) << "NpuComputeCli reported failure"; }

TEST(NpuComputeCli, HelpGroupsOptionsByUsage)
{
    FILE* stream = std::tmpfile();
    ASSERT_NE(stream, nullptr);
    PrintUsage(stream, "npu-compute");
    ASSERT_EQ(std::fflush(stream), 0);
    const std::string usage = ReadStream(stream);
    EXPECT_EQ(std::fclose(stream), 0);
    EXPECT_EQ(
        usage.find("npu-compute analyzes NPU application performance. It runs the target\n"
                   "program, collects selected metrics, and generates or unpacks reports.\n\n"),
        0U);
    EXPECT_EQ(usage.find("Usage:"), std::string::npos);
    const auto help = usage.find("Show help:\n  npu-compute <option>\n");
    const auto metrics = usage.find("List available metrics:\n  npu-compute <option>\n");
    const auto collect = usage.find("Collect performance data:\n");
    const auto unpack = usage.find("Unpack a report:\n");
    ASSERT_NE(unpack, std::string::npos);
    EXPECT_LT(help, metrics);
    EXPECT_LT(metrics, collect);
    EXPECT_LT(collect, unpack);
    EXPECT_NE(usage.find("-h, --help                      Display command usage and options.\n"), std::string::npos);
    EXPECT_NE(
        usage.find("--list-sections             List supported Section names accepted by --section.\n"),
        std::string::npos);
    EXPECT_NE(
        usage.find("--list-sets                 List supported Sets and the Sections in each Set.\n"),
        std::string::npos);
    EXPECT_EQ(usage.find("No section is selected by default"), std::string::npos);
    EXPECT_EQ(usage.find("Required for collection."), std::string::npos);
    EXPECT_EQ(usage.find("file path"), std::string::npos);
    EXPECT_NE(usage.find("Accepted values: basic, full. Names are case-sensitive."), std::string::npos);
    EXPECT_NE(usage.find("--set nor --section is specified.\n"), std::string::npos);
    EXPECT_NE(usage.find("-s, --launch-skip"), std::string::npos);
    EXPECT_NE(usage.find("-c, --launch-count"), std::string::npos);
    EXPECT_NE(usage.find("-k, --kernel-name"), std::string::npos);
    EXPECT_NE(
        usage.find("Accepted values: kernel, application. Default: kernel.\n"
                   "                                  In application mode, select only --section Communication.\n\n"),
        std::string::npos);
    EXPECT_NE(
        usage.find("Accepted values: all, none. Default: all.\n"
                   "                                  Kernel mode: all flushes L2 before replay, none skips it.\n"
                   "                                  Application mode accepts both values without flushing L2.\n\n"),
        std::string::npos);
    EXPECT_NE(usage.find("npu-compute --section Memory --section L2Cache ./app\n"), std::string::npos);
    EXPECT_NE(usage.find("--import <report-file> [--export <directory>]"), std::string::npos);
    EXPECT_NE(usage.find("Specify the path to an existing .npu-rep report."), std::string::npos);
    EXPECT_NE(usage.find("-o, --export <output-path>"), std::string::npos);
    EXPECT_NE(usage.find("-o, --export <directory>"), std::string::npos);

    CliConfig config;
    std::vector<std::string> errors;
    ASSERT_TRUE(Parse({"npu-compute", "./app"}, &config, &errors));
    EXPECT_EQ(config.sets, std::vector<std::string>{"basic"});
    EXPECT_FALSE(config.sections.empty());
}

TEST(NpuComputeCli, CacheControlModesAndApplicationBoundary)
{
    CliConfig config;
    std::vector<std::string> errors;
    ASSERT_TRUE(Parse({"npu-compute", "./app"}, &config, &errors));
    EXPECT_EQ(config.cache_control, npucompute::cli::CacheControl::All);
    EXPECT_FALSE(config.cache_control_specified);
    EXPECT_EQ(npucompute::cli::LoadCollectionConfig(config).cacheControlMode, npucompute::ipc::kCacheControlModeAll);
    for (const std::string mode : {"all", "none"}) {
        for (const auto& option :
             std::vector<std::vector<std::string>>{{"--cache-control", mode}, {"--cache-control=" + mode}}) {
            auto args = option;
            args.insert(args.begin(), "npu-compute");
            args.insert(args.end(), {"./app", "--cache-control=app-owned"});
            ASSERT_TRUE(Parse(args, &config, &errors));
            EXPECT_TRUE(config.cache_control_specified);
            const bool all = mode == "all";
            EXPECT_EQ(
                config.cache_control, all ? npucompute::cli::CacheControl::All : npucompute::cli::CacheControl::None);
            EXPECT_EQ(
                npucompute::cli::LoadCollectionConfig(config).cacheControlMode,
                all ? npucompute::ipc::kCacheControlModeAll : npucompute::ipc::kCacheControlModeNone);
            EXPECT_EQ(config.program_arguments, std::vector<std::string>{"--cache-control=app-owned"});
        }
    }
    ASSERT_TRUE(Parse(
        {"npu-compute", "--cache-control=none", "--replay-mode", "application", "--section", "Communication", "./app"},
        &config, &errors));
    EXPECT_TRUE(config.cache_control_specified);
    EXPECT_EQ(npucompute::cli::LoadCollectionConfig(config).cacheControlMode, npucompute::ipc::kCacheControlModeNone);
    ASSERT_TRUE(Parse({"npu-compute", "./app", "--cache-control=none"}, &config, &errors));
    EXPECT_FALSE(config.cache_control_specified);
    EXPECT_EQ(config.cache_control, npucompute::cli::CacheControl::All);
}

TEST(NpuComputeCli, CacheControlRejectsInvalidValuesAndCombinations)
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"--cache-control"},
             {"--cache-control="},
             {"--cache-control", ""},
             {"--cache-control", "ALL", "./app"},
             {"--cache-control=invalid", "./app"},
             {"--cache-control=all", "--cache-control=none", "./app"},
             {"--cache-control", "--help", "--cache-control=all"},
             {"--cache-control=all", "--import", "x.npu-rep"},
             {"--cache-control=none", "--list-sections"},
             {"--cache-control=all", "--list-sets"}}) {
        auto command = args;
        command.insert(command.begin(), "npu-compute");
        EXPECT_FALSE(Parse(command, &config, &errors));
        EXPECT_FALSE(errors.empty());
    }
    for (const auto& args :
         std::vector<std::vector<std::string>>{{"--import", "x.npu-rep"}, {"--list-sections"}, {"--list-sets"}}) {
        auto command = args;
        command.insert(command.begin(), "npu-compute");
        EXPECT_TRUE(Parse(command, &config, &errors));
        EXPECT_FALSE(config.cache_control_specified);
    }
}

TEST(NpuComputeCli, ImportCombinationsUseConsistentGuidance)
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const auto& arguments : std::vector<std::vector<std::string>>{
             {"npu-compute", "--import", "report.npu-rep", "--list-sets"},
             {"npu-compute", "--import", "report.npu-rep", "--list-sections"},
             {"npu-compute", "--import", "report.npu-rep", "--set", "basic"},
             {"npu-compute", "--import", "report.npu-rep", "--section", "Memory"},
             {"npu-compute", "--import", "report.npu-rep", "--replay-mode", "kernel"},
             {"npu-compute", "--list-sets", "--import", "report.npu-rep"},
             {"npu-compute", "--import", "report.npu-rep", "--export", "restored", "--list-sets"}}) {
        EXPECT_FALSE(Parse(arguments, &config, &errors));
        EXPECT_EQ(
            errors, std::vector<std::string>{"Use --import <report-file> alone or with --export <directory> "
                                             "as the only additional option."});
    }
    EXPECT_TRUE(Parse({"npu-compute", "--import", "report.npu-rep", "--help"}, &config, &errors));
    EXPECT_TRUE(errors.empty());
}

TEST(NpuComputeCli, ImportReportsMissingAndEmptyFile)
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const char* option : {"--import", "-i"}) {
        EXPECT_FALSE(Parse({"npu-compute", option}, &config, &errors));
        EXPECT_EQ(errors, std::vector<std::string>{"--import expects a report file, but no file was provided."});
        EXPECT_FALSE(Parse({"npu-compute", option, ""}, &config, &errors));
        EXPECT_EQ(errors, std::vector<std::string>{"--import expects a report file, but no file was specified."});
    }
    EXPECT_FALSE(Parse({"npu-compute", "--import="}, &config, &errors));
    EXPECT_EQ(errors, std::vector<std::string>{"--import expects a report file, but no file was specified."});
}

TEST(NpuComputeCli, FlagValuesReportSpecificErrors)
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const std::string option : {"--help", "--list-sets", "--list-sections"}) {
        for (const std::string suffix : {"=", "=value"}) {
            EXPECT_FALSE(Parse({"npu-compute", option + suffix, "--import"}, &config, &errors));
            EXPECT_EQ(
                errors,
                (std::vector<std::string>{
                    option + " does not take a value.", "--import expects a report file, but no file was provided."}));
            EXPECT_FALSE(config.show_help);
            EXPECT_FALSE(config.list_sets);
            EXPECT_FALSE(config.list_sections);
        }
    }
    EXPECT_FALSE(Parse({"npu-compute", "--list-sets", "--list-sets=x"}, &config, &errors));
    EXPECT_EQ(errors, std::vector<std::string>{"--list-sets does not take a value."});
    EXPECT_TRUE(Parse({"npu-compute", "app", "--help=x"}, &config, &errors));
    EXPECT_EQ(config.program_arguments, std::vector<std::string>{"--help=x"});
}

TEST(NpuComputeCli, NoPackAcceptsCollectionAndPreservesAppArgumentBoundary)
{
    CliConfig config;
    std::vector<std::string> errors;
    ASSERT_TRUE(Parse({"npu-compute", "--no-pack", "--export", "reports", "./app", "--no-pack"}, &config, &errors));
    EXPECT_EQ(config.export_path, "reports");
    EXPECT_EQ(config.program_arguments, std::vector<std::string>{"--no-pack"});
    EXPECT_EQ(config.sets, std::vector<std::string>{"basic"});
    EXPECT_TRUE(Parse({"npu-compute", "--no-pack", "--help"}, &config, &errors));
    EXPECT_TRUE(Parse({"npu-compute", "--export", "reports", "--no-pack", "./app"}, &config, &errors));
    EXPECT_EQ(config.export_path, "reports");
}

TEST(NpuComputeCli, NoPackRejectsIncompatibleModesAndValues)
{
    CliConfig config;
    std::vector<std::string> errors;
    EXPECT_FALSE(Parse({"npu-compute", "--no-pack", "--import", "old.npu-rep"}, &config, &errors));
    EXPECT_NE(errors.front().find("cannot be combined with --import"), std::string::npos);
    for (const char* option : {"--list-sections", "--list-sets"}) {
        EXPECT_FALSE(Parse({"npu-compute", "--no-pack", option}, &config, &errors));
        EXPECT_NE(errors.front().find("by itself"), std::string::npos);
    }
    EXPECT_FALSE(Parse({"npu-compute", "--no-pack", "--no-pack", "app"}, &config, &errors));
    EXPECT_NE(errors.front().find("only be specified once"), std::string::npos);
    EXPECT_FALSE(Parse({"npu-compute", "--no-pack=value", "app"}, &config, &errors));
    EXPECT_NE(errors.front().find("does not take a value"), std::string::npos);
}

TEST(NpuComputeCli, NoPackRejectsLegacyDiskOptionAndPreservesAppArguments)
{
    CliConfig config;
    std::vector<std::string> errors;
    EXPECT_FALSE(Parse({"npu-compute", "--disk", "app"}, &config, &errors));
    ASSERT_FALSE(errors.empty());
    EXPECT_NE(errors.front().find("unknown option"), std::string::npos);
    EXPECT_TRUE(Parse({"npu-compute", "app", "--disk", "--no-pack"}, &config, &errors));
    EXPECT_EQ(config.program_arguments, (std::vector<std::string>{"--disk", "--no-pack"}));
}

TEST(NpuComputeCli, ApplicationRequiresExplicitCommunication)
{
    CliConfig config;
    std::vector<std::string> errors;
    ASSERT_TRUE(Parse(
        {"npu-compute", "--replay-mode", "application", "--section", "Communication", "./app"}, &config, &errors));
    EXPECT_EQ(npucompute::cli::ReplayModeName(config.replay_mode), "application");
    EXPECT_FALSE(config.cache_control_specified);
    EXPECT_EQ(config.cache_control, npucompute::cli::CacheControl::All);
    EXPECT_EQ(npucompute::cli::LoadCollectionConfig(config).cacheControlMode, npucompute::ipc::kCacheControlModeAll);
    EXPECT_EQ(config.sections, std::vector<std::string>{"Communication"});
    for (const std::vector<std::string>& options :
         {std::vector<std::string>{"--replay-mode", "application"},
          {"--section", "Communication"},
          {"--replay-mode", "application", "--section", "Memory"},
          {"--replay-mode", "application", "--section", "Communication", "--set", "basic"},
          {"--replay-mode", "application", "--section", "Communication", "--cache-control", "invalid"}}) {
        std::vector<std::string> arguments{"npu-compute"};
        arguments.insert(arguments.end(), options.begin(), options.end());
        arguments.emplace_back("./app");
        EXPECT_FALSE(Parse(arguments, &config, &errors));
        EXPECT_FALSE(errors.empty());
    }
    ASSERT_TRUE(Parse({"npu-compute", "--set", "full", "./app"}, &config, &errors));
    EXPECT_EQ(std::count(config.sections.begin(), config.sections.end(), "Communication"), 0);
}

TEST(NpuComputeCli, RooflineUsesTheExistingSectionOption)
{
    CliConfig config;
    std::vector<std::string> errors;
    EXPECT_TRUE(Parse({"npu-compute", "--section", "Roofline", "--section", "Memory", "./app"}, &config, &errors));
    EXPECT_EQ(config.sections, (std::vector<std::string>{"Roofline", "Memory"}));
    EXPECT_FALSE(Parse({"npu-compute", "--section", "roofline", "./app"}, &config, &errors));
}

TEST(NpuComputeCli, KernelLaunchFilters)
{
    CliConfig config;
    std::vector<std::string> errors;
    ASSERT_TRUE(Parse(
        {"npu-compute", "-s", "65535", "--launch-count=0001", "--kernel-name", "regex:AddCustom_.*_2", "./app"},
        &config, &errors));
    EXPECT_EQ(config.launch_skip, 65535U);
    EXPECT_EQ(config.launch_count, 1U);
    EXPECT_EQ(config.kernel_name, "regex:AddCustom_.*_2");

    const std::string exactName(4095, 'K');
    ASSERT_TRUE(
        Parse({"npu-compute", "--launch-skip=0", "-c", "65535", "-k", exactName, "--", "./app"}, &config, &errors));
    EXPECT_EQ(config.launch_skip, 0U);
    EXPECT_EQ(config.launch_count, 65535U);
    EXPECT_EQ(config.kernel_name, exactName);

    const std::vector<std::string> appArgs{"-s", "4", "--launch-count=5", "-k", "app-filter"};
    ASSERT_TRUE(Parse({"npu-compute", "./app", "-s", "4", "--launch-count=5", "-k", "app-filter"}, &config, &errors));
    EXPECT_EQ(config.program_arguments, appArgs);
    EXPECT_EQ(config.launch_skip, 0U);
    EXPECT_EQ(config.launch_count, 0U);
    EXPECT_TRUE(config.kernel_name.empty());
}

TEST(NpuComputeCli, KernelLaunchFiltersRejectInvalidValues)
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const std::vector<std::string>& options :
         {std::vector<std::string>{"--launch-skip="},
          {"-s"},
          {"-s", "-1"},
          {"-s", "65536"},
          {"-s", "18446744073709551616"},
          {"-c", "0"},
          {"-c", "+1"},
          {"-c", " 1"},
          {"-c", "1x"},
          {"--launch-count=65536"},
          {"--kernel-name="},
          {"-k", "regex:"},
          {"-k", "regex:["},
          {"-k", std::string(4096, 'K')},
          {"-s", "0", "--launch-skip=1"},
          {"-c", "1", "--launch-count=2"},
          {"-k", "Foo", "--kernel-name=Bar"}}) {
        SCOPED_TRACE(options.front());
        std::vector<std::string> arguments{"npu-compute"};
        arguments.insert(arguments.end(), options.begin(), options.end());
        arguments.insert(arguments.end(), {"--", "./app"});
        EXPECT_FALSE(Parse(arguments, &config, &errors));
        EXPECT_FALSE(errors.empty());
    }
}

TEST(NpuComputeCli, KernelLaunchFiltersRequireACollectionInKernelMode)
{
    CliConfig config;
    std::vector<std::string> errors;
    for (const std::string filter : {"--launch-skip=0", "--launch-count=1", "--kernel-name=Foo"}) {
        SCOPED_TRACE(filter);
        EXPECT_FALSE(Parse({"npu-compute", filter}, &config, &errors));
        EXPECT_FALSE(Parse({"npu-compute", "--import=report.npu-rep", filter}, &config, &errors));
        EXPECT_FALSE(Parse({"npu-compute", "--list-sections", filter}, &config, &errors));
        EXPECT_FALSE(Parse({"npu-compute", "--list-sets", filter}, &config, &errors));
        EXPECT_FALSE(Parse(
            {"npu-compute", "--replay-mode=application", "--section=Communication", filter, "./app"}, &config,
            &errors));
        EXPECT_FALSE(Parse({"npu-compute", "--section=Communication", filter, "./app"}, &config, &errors));
    }
}

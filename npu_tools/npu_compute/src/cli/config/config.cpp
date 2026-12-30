/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include "config/config.h"
#include "common/section_names.h"
#include "config/option_registry.h"

#include <algorithm>
#include <array>
#include <boost/charconv.hpp>
#include <cctype>
#include <cstdio>
#include <limits>
#include <regex>
#include <string>
#include <string_view>
#include <utility>

namespace npucompute::cli {
namespace {

constexpr auto& kSupportedSections = npucompute::kSupportedSections;
constexpr std::size_t kMaxKernelNameBytes = 4095;
constexpr std::string_view kRegexPrefix = "regex:";

void AddError(const std::string& message, std::vector<std::string>* errors) { errors->push_back(message); }

constexpr std::array<const char*, 2> kSupportedSets = {"basic", "full"};

bool AlphabeticalSectionLess(std::string_view lhs, std::string_view rhs)
{
    return std::lexicographical_compare(
        lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
        [](unsigned char left, unsigned char right) { return std::tolower(left) < std::tolower(right); });
}

std::vector<std::string> SetSections(const std::string& name)
{
    std::vector<std::string> sections;
    // Pipeline leads each set; all other members retain registry order.
    for (const char* section : kSupportedSections) {
        if (std::string(section) == "Pipeline") {
            sections.emplace_back(section);
        }
    }
    for (const char* section : kSupportedSections) {
        const std::string_view id(section);
        if (id != "Pipeline" && id != "Communication" &&
            (name == "full" || (id != "ResourceConflictRatio" && id != "PmSampling" && id != "SourceCounter" &&
                                id != "Roofline" && id != "Occupancy"))) {
            sections.emplace_back(section);
        }
    }
    return sections;
}

bool IsSupportedSection(const std::string& section)
{
    return std::find(kSupportedSections.begin(), kSupportedSections.end(), section) != kSupportedSections.end();
}

void AddSection(
    const std::string& section, const char* missing_message, CliConfig* config, std::vector<std::string>* errors)
{
    if (section.empty()) {
        AddError(missing_message, errors);
    } else if (!IsSupportedSection(section)) {
        const char* hint = section.find(',') != std::string::npos ?
                               "Specify each group separately, for example: --section Memory --section L2Cache." :
                               "Names are case-sensitive; use --list-sections to see supported names.";
        AddError("unsupported section name '" + section + "'. " + hint, errors);
    } else if (std::find(config->sections.begin(), config->sections.end(), section) == config->sections.end()) {
        config->sections.push_back(section);
        if (section == "Pipeline") {
            config->collect_pipeline = true;
        }
    }
}

void ValidateImportOptions(const CliConfig& config, std::vector<std::string>* errors)
{
    if (config.no_pack) {
        AddError("--no-pack cannot be combined with --import.", errors);
        return;
    }
    if (config.list_sets || config.list_sections || config.replay_mode_specified || config.cache_control_specified ||
        config.kernel_launch_filter_specified || !config.sections.empty() || !config.program.empty()) {
        AddError(
            "Use --import <report-file> alone or with --export <directory> as the only additional option.", errors);
    }
}

void ValidateListingOptions(const CliConfig& config, std::vector<std::string>* errors)
{
    if (config.list_sets && config.list_sections) {
        AddError("Use either --list-sections or --list-sets by itself.", errors);
        return;
    }
    if (config.no_pack || config.replay_mode_specified || config.cache_control_specified || config.export_path ||
        config.kernel_launch_filter_specified || !config.sections.empty() || !config.program.empty()) {
        const char* option = config.list_sets ? "--list-sets" : "--list-sections";
        AddError(std::string("Use ") + option + " by itself, without a target program or other options.", errors);
    }
}

void ValidateReplayOptions(const CliConfig& config, std::vector<std::string>* errors)
{
    if (config.replay_mode == ReplayMode::Application) {
        if (config.sections != std::vector<std::string>{"Communication"}) {
            AddError("application replay requires exactly --section Communication.", errors);
        }
        if (config.kernel_launch_filter_specified) {
            AddError(
                "--launch-skip, --launch-count and --kernel-name are supported only in kernel replay mode.", errors);
        }
    } else if (std::find(config.sections.begin(), config.sections.end(), "Communication") != config.sections.end()) {
        AddError("Communication requires --replay-mode application.", errors);
    }
}

void ValidateCollectionOptions(const CliConfig& config, std::vector<std::string>* errors)
{
    if (config.export_path.has_value() && config.sections.empty() && config.program.empty()) {
        AddError("--export requires a collection command or --import.", errors);
        return;
    }
    ValidateReplayOptions(config, errors);
    if (config.program.empty()) {
        AddError(
            "Collection requires a target program after the collection options. Use --import to unpack a report.",
            errors);
    }
}

void ValidateCombinations(const CliConfig& config, std::vector<std::string>* errors)
{
    if (config.show_help || !errors->empty()) {
        return;
    }
    if (config.import_path.has_value()) {
        ValidateImportOptions(config, errors);
        return;
    }
    if (config.list_sets || config.list_sections) {
        ValidateListingOptions(config, errors);
        return;
    }
    ValidateCollectionOptions(config, errors);
}

OptionSpec FlagOption(std::string name, char alias, bool CliConfig::*field, RepeatPolicy repeat)
{
    OptionSpec option;
    option.long_name = std::move(name);
    option.short_name = alias;
    option.repeat = repeat;
    option.apply = [field](const std::string&, CliConfig& config, std::vector<std::string>&) { config.*field = true; };
    return option;
}

void RegisterSectionOptions(OptionRegistryBuilder& builder)
{
    auto help = FlagOption("--help", 'h', &CliConfig::show_help, RepeatPolicy::Allow);
    help.protect_from_value = true;
    help.help = "Display command usage and options.";
    builder.Add(std::move(help));
    OptionSpec section;
    section.long_name = "--section";
    section.arity = OptionArity::RequiredValue;
    section.value_name = "section-name";
    section.missing_message = "--section requires a section name. Use --list-sections to see supported names.";
    section.apply = [missing = section.missing_message](
                        const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
        AddSection(value, missing.c_str(), &config, &errors);
    };
    section.help = "Select a Section to collect.\n"
                   "May be combined with --set.\n"
                   "Run npu-compute --list-sections to see supported\n"
                   "Section names. Names are case-sensitive.\n"
                   "Repeat --section for each group, for example:\n"
                   "  npu-compute --section Memory --section L2Cache ./app";
    builder.Add(std::move(section));

    auto list = FlagOption("--list-sections", '\0', &CliConfig::list_sections, RepeatPolicy::Once);
    list.help = "List supported Section names accepted by --section.";
    builder.Add(std::move(list));
}

void RegisterSetOptions(OptionRegistryBuilder& builder)
{
    OptionSpec set;
    set.long_name = "--set";
    set.arity = OptionArity::RequiredValue;
    set.value_name = "set-name";
    set.missing_message = "--set requires a set name. Use --list-sets to see supported names.";
    set.apply = [missing = set.missing_message](
                    const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
        if (value.empty()) {
            AddError(missing.c_str(), &errors);
            return;
        }
        if (std::find(kSupportedSets.begin(), kSupportedSets.end(), value) == kSupportedSets.end()) {
            const std::string hint = value.find(',') != std::string::npos ?
                                         "Specify each set separately, for example: --set basic --set full." :
                                         "Names are case-sensitive; use --list-sets to see supported names.";
            AddError("unsupported set name '" + value + "'. " + hint, &errors);
            return;
        }
        auto& sets = config.sets;
        if (std::find(sets.begin(), sets.end(), value) != sets.end()) {
            return;
        }
        sets.push_back(value);
        for (const auto& section : SetSections(value)) {
            AddSection(section, missing.c_str(), &config, &errors);
        }
    };
    set.help = "Select a predefined Set of Sections to collect.\n"
               "May be repeated or combined with --section.\n"
               "Sections are deduplicated in first-occurrence order.\n"
               "Accepted values: basic, full. Names are case-sensitive.\n"
               "In kernel mode, basic is the default if neither\n"
               "--set nor --section is specified.";
    builder.Add(std::move(set));

    auto list_sets = FlagOption("--list-sets", '\0', &CliConfig::list_sets, RepeatPolicy::Once);
    list_sets.help = "List supported Sets and the Sections in each Set.";
    builder.Add(std::move(list_sets));
}

void RegisterReplayOptions(OptionRegistryBuilder& builder)
{
    auto no_pack = FlagOption("--no-pack", '\0', &CliConfig::no_pack, RepeatPolicy::Once);
    no_pack.help = "Write raw results to a unique subdirectory without\n"
                   "creating a .npu-rep report.";
    builder.Add(std::move(no_pack));

    OptionSpec replay;
    replay.long_name = "--replay-mode";
    replay.arity = OptionArity::RequiredValue;
    replay.value_name = "mode";
    replay.repeat = RepeatPolicy::Once;
    replay.missing_message = "--replay-mode requires a mode. Supported values: kernel, application.";
    replay.on_seen = [](CliConfig& config) { config.replay_mode_specified = true; };
    replay.apply = [missing = replay.missing_message](
                       const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
        if (value == "application") {
            config.replay_mode = ReplayMode::Application;
        } else if (value != "kernel") {
            errors.push_back(
                value.empty() ? missing :
                                "unsupported replay mode '" + value + "'. Supported values: kernel, application.");
        }
    };
    replay.help = "Select how the tool replays the workload.\n"
                  "Accepted values: kernel, application. Default: kernel.\n"
                  "In application mode, select only --section Communication.";
    builder.Add(std::move(replay));
}

void RegisterCacheOption(OptionRegistryBuilder& builder)
{
    OptionSpec cache;
    cache.long_name = "--cache-control";
    cache.arity = OptionArity::RequiredValue;
    cache.value_name = "mode";
    cache.repeat = RepeatPolicy::Once;
    cache.missing_message = "--cache-control requires a mode. Supported values: all, none.";
    cache.on_seen = [](CliConfig& config) { config.cache_control_specified = true; };
    cache.apply = [missing = cache.missing_message](
                      const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
        if (value == "all" || value == "none") {
            config.cache_control = value == "all" ? CacheControl::All : CacheControl::None;
        } else {
            errors.push_back(
                value.empty() ? missing :
                                "unsupported cache control mode '" + value + "'. Supported values: all, none.");
        }
    };
    cache.help = "Control L2 cache flushing during replay.\n"
                 "Accepted values: all, none. Default: all.\n"
                 "Kernel mode: all flushes L2 before replay, none skips it.\n"
                 "Application mode accepts both values without flushing L2.";
    builder.Add(std::move(cache));
}

void RegisterKernelLaunchOptions(OptionRegistryBuilder& builder)
{
    const auto filter_option = [](const char* name, char alias, const char* value_name, const char* help) {
        OptionSpec option;
        option.long_name = name;
        option.short_name = alias;
        option.arity = OptionArity::RequiredValue;
        option.repeat = RepeatPolicy::Once;
        option.value_name = value_name;
        option.missing_message = option.long_name + " requires a value.";
        option.on_seen = [](CliConfig& config) { config.kernel_launch_filter_specified = true; };
        option.help = help;
        return option;
    };
    const auto add_number = [&builder, &filter_option](
                                const char* name, char alias, const char* value_name, uint64_t minimum,
                                uint64_t CliConfig::*field, const char* help) {
        auto option = filter_option(name, alias, value_name, help);
        option.apply = [name, minimum, field](
                           const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
            constexpr auto maximum = std::numeric_limits<uint16_t>::max();
            uint64_t number = 0;
            const auto end = value.data() + value.size();
            const auto parsed = boost::charconv::from_chars(value.data(), end, number);
            if (parsed.ec != std::errc{} || parsed.ptr != end || number < minimum || number > maximum) {
                errors.push_back(
                    std::string(name) + " requires a decimal integer from " + std::to_string(minimum) + " to " +
                    std::to_string(maximum) + ".");
                return;
            }
            config.*field = number;
        };
        builder.Add(std::move(option));
    };
    add_number(
        "--launch-skip", 's', "N", 0, &CliConfig::launch_skip,
        "Skip the first N name-matched application kernel launches (0 to 65535).\n"
        "Default: 0. Kernel mode only.");
    add_number(
        "--launch-count", 'c', "M", 1, &CliConfig::launch_count,
        "Collect up to M name-matched application kernel launches after the skip (1 to 65535).\n"
        "Default: through the end of the program. Kernel mode only.");

    auto name = filter_option(
        "--kernel-name", 'k', "NAME",
        "Match the full, case-sensitive kernel registration name,\n"
        "or use regex:<pattern> for a full ECMAScript match.\n"
        "Default: all names. Kernel mode only.");
    name.apply = [](const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
        if (value.empty() || value.size() > kMaxKernelNameBytes) {
            errors.push_back("--kernel-name requires a value of 1 to 4095 bytes.");
            return;
        }
        if (value.compare(0, kRegexPrefix.size(), kRegexPrefix) == 0) {
            if (value.size() == kRegexPrefix.size()) {
                errors.push_back("--kernel-name requires a pattern after regex:.");
                return;
            }
            try {
                const std::regex pattern(value.begin() + kRegexPrefix.size(), value.end());
            } catch (const std::regex_error&) {
                errors.push_back("--kernel-name requires a valid ECMAScript regular expression after regex:.");
                return;
            }
        }
        config.kernel_name = value;
    };
    builder.Add(std::move(name));
}

void RegisterPathOptions(OptionRegistryBuilder& builder)
{
    auto add_path = [&builder](
                        const char* name, char alias, const char* value_name, const char* missing, const char* empty,
                        std::optional<std::string> CliConfig::*field, const char* help_text) {
        OptionSpec option;
        option.long_name = name;
        option.short_name = alias;
        option.arity = OptionArity::RequiredValue;
        option.value_name = value_name;
        option.repeat = RepeatPolicy::Once;
        option.missing_message = missing;
        option.help = help_text;
        option.apply = [field, empty](const std::string& value, CliConfig& config, std::vector<std::string>& errors) {
            if (value.empty()) {
                errors.push_back(empty);
            } else {
                config.*field = value;
            }
        };
        builder.Add(std::move(option));
    };
    add_path(
        "--import", 'i', "report-file", "--import expects a report file, but no file was provided.",
        "--import expects a report file, but no file was specified.", &CliConfig::import_path,
        "Unpack a report. Use alone or with --export.\n"
        "Specify the path to an existing .npu-rep report.");
    add_path(
        "--export", 'o', "output-path", "--export requires an output path: a report file or directory.",
        "--export requires a non-empty output path.", &CliConfig::export_path,
        "Set where collection results are saved.\n"
        "The default location is the current directory.\n"
        "Existing files are not overwritten.\n"
        "Use a new .npu-rep path with an existing parent\n"
        "directory, or use an existing directory.\n"
        "With --no-pack, specify an existing parent directory.");
}

OptionRegistry RegisterOptions()
{
    OptionRegistryBuilder builder;
    RegisterSectionOptions(builder);
    RegisterSetOptions(builder);
    RegisterReplayOptions(builder);
    RegisterCacheOption(builder);
    RegisterKernelLaunchOptions(builder);
    RegisterPathOptions(builder);
    return builder.Build();
}

void ApplyDefaultSet(CliConfig* config, std::vector<std::string>* errors)
{
    if (config->show_help || !errors->empty() || config->list_sets || config->list_sections || config->import_path ||
        !config->sections.empty() || config->program.empty() || config->replay_mode == ReplayMode::Application) {
        return;
    }
    config->sets.push_back("basic");
    for (const auto& section : SetSections("basic")) {
        AddSection(section, "", config, errors);
    }
}

} // namespace

bool ParseCli(int argc, char** argv, CliConfig* config, std::vector<std::string>* errors)
{
    if (errors == nullptr) {
        return false;
    }
    errors->clear();
    if (config == nullptr) {
        AddError("internal error: config is null", errors);
        return false;
    }
    const auto registry = RegisterOptions();
    registry.Parse(argc, argv, *config, *errors);

    ApplyDefaultSet(config, errors);
    ValidateCombinations(*config, errors);
    return errors->empty();
}

std::string ReplayModeName(ReplayMode mode) { return mode == ReplayMode::Application ? "application" : "kernel"; }

void PrintUsage(FILE* stream, const char* program)
{
    if (stream == nullptr) {
        return;
    }
    const char* name = program == nullptr ? "npu-compute" : program;
    const auto registry = RegisterOptions();
    const auto& options = registry.Options();
    const auto option = [&options](const char* long_name) -> const OptionSpec& {
        return *std::find_if(options.begin(), options.end(), [long_name](const OptionSpec& item) {
            return item.long_name == long_name;
        });
    };

    std::fprintf(
        stream,
        "%s analyzes NPU application performance. It runs the target\n"
        "program, collects selected metrics, and generates or unpacks reports.\n"
        "\n"
        "For each command, choose one operation: list available metrics, collect\n"
        "performance data, or unpack a report. Use -h or --help to display help.\n"
        "\n"
        "Show help:\n"
        "  %s <option>\n",
        name, name);
    std::fputs(FormatOptionHelp(option("--help")).c_str(), stream);

    std::fprintf(stream, "\nList available metrics:\n  %s <option>\n", name);
    std::fputs(FormatOptionHelp(option("--list-sections")).c_str(), stream);
    std::fputs(FormatOptionHelp(option("--list-sets")).c_str(), stream);
    std::fputs("  Use either --list-sections or --list-sets by itself.\n", stream);

    std::fprintf(
        stream,
        "\n"
        "Collect performance data:\n"
        "  Run the target program and collect NPU performance data.\n"
        "  %s [options] [--] <program> [program-arguments]\n"
        "\n",
        name);
    for (const char* long_name :
         {"--section", "--set", "--replay-mode", "--cache-control", "--launch-skip", "--launch-count", "--kernel-name",
          "--no-pack", "--export"}) {
        std::fputs(FormatOptionHelp(option(long_name)).c_str(), stream);
        std::fputc('\n', stream);
    }
    std::fputs(
        "      --                          Optional separator before the target program.\n"
        "                                  Required if the program name starts with '-'.\n"
        "\n"
        "  Tool options must precede the target program. All arguments after the\n"
        "  program are passed to it unchanged.\n"
        "\n",
        stream);

    std::fprintf(
        stream,
        "Unpack a report:\n"
        "  Extract result files from an existing .npu-rep report.\n"
        "  %s --import <report-file> [--export <directory>]\n"
        "  To unpack a report, use --import alone or with --export as the only additional option.\n"
        "\n",
        name);
    std::fputs(FormatOptionHelp(option("--import")).c_str(), stream);
    std::fputc('\n', stream);
    auto unpack_export = option("--export");
    unpack_export.value_name = "directory";
    unpack_export.help = "Set where the tool creates the unpacked result\n"
                         "subdirectory. The default is the current directory.\n"
                         "Specify an existing directory.";
    std::fputs(FormatOptionHelp(unpack_export).c_str(), stream);
}

void PrintSections(FILE* stream)
{
    if (stream == nullptr) {
        return;
    }
    auto sections = kSupportedSections;
    std::sort(sections.begin(), sections.end(), AlphabeticalSectionLess);
    for (const char* section : sections) {
        std::fprintf(stream, "%s\n", section);
    }
}

void PrintSets(FILE* stream)
{
    if (stream == nullptr) {
        return;
    }
    for (const char* name : kSupportedSets) {
        std::fprintf(stream, "%s:\n", name);
        auto sections = SetSections(name);
        std::sort(sections.begin(), sections.end(), AlphabeticalSectionLess);
        for (const auto& section : sections) {
            std::fprintf(stream, "  %s\n", section.c_str());
        }
    }
}

} // namespace npucompute::cli

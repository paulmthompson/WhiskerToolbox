/**
 * @file JsonPipelineValidator.cpp
 * @brief Zero-I/O static validation of DataManager JSON pipeline configs using reflect-cpp schemas.
 */

#include "JsonPipelineInternal.hpp"
#include "JsonPipelineRunner.hpp"

#include "Commands/CopyByTimeRange.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/Validation.hpp"
#include "Commands/Core/VariableSubstitution.hpp"
#include "Commands/CreateDerivedTimeFrame.hpp"
#include "Commands/CreateLinearTimeFrame.hpp"
#include "Commands/CreateMaxValueTimeFrame.hpp"
#include "Commands/DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "Commands/DeclareTimeFrame.hpp"
#include "Commands/IO/LoadData.hpp"
#include "Commands/IO/SaveData.hpp"
#include "Commands/MoveByTimeRange.hpp"
#include "Commands/UpsampleTimeFrame.hpp"
#include "Commands/register_core_commands.hpp"

#include "DataManager.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "transforms/TransformPipeline.hpp"
#include "transforms/TransformRegistry.hpp"
#include "utils/JsonDataLoadExpansion.hpp"

#include "nlohmann/json.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/Generic.hpp>
#include <rfl/NoExtraFields.hpp>
#include <rfl/json.hpp>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::DataManagerPipeline {

namespace {

/**
 * @brief Reflect-cpp envelope defining the exact allowed top-level keys in schema_version 2.
 */
struct PipelineEnvelopeV2 {
    std::optional<int> schema_version;
    std::optional<rfl::Generic> variables;
    std::optional<rfl::Generic> loops;
    std::optional<rfl::Generic> python;
    std::optional<rfl::Generic> clocks;
    std::optional<rfl::Generic> data;
    std::optional<rfl::Generic> transformations;
    std::optional<rfl::Generic> commands;
    std::optional<rfl::Generic> saves;
    std::optional<rfl::Generic> provenance;
    std::optional<rfl::Generic> metadata;
};

/**
 * @brief Reflect-cpp descriptor for standard fields of a data[] entry.
 */
struct DataEntryDescriptor {
    std::optional<std::string> data_type;
    std::optional<std::string> name;
    std::optional<std::string> filepath;
    std::optional<std::string> format;
    std::optional<std::string> clock;
    std::optional<std::string> source_timeframe;
    std::optional<std::string> source_series;
    std::optional<std::string> source_type;
    std::optional<std::string> interval_series;
    std::optional<std::string> event_series;
    std::optional<std::string> source_data;
};

/**
 * @brief Reflect-cpp projection for RunTransformsV2Pipeline / RunTransformsV2PipelineAtTime params.
 */
struct RunV2PipelineParamsHeader {
    std::string input_key;
    std::string output_key;
    std::optional<std::string> pipeline_path;
    std::optional<rfl::Generic> inline_pipeline;
};

/**
 * @brief Reflect-cpp projection for BuildTensorDesign params.
 */
struct BuildTensorDesignParamsHeader {
    std::string output_key;
    std::optional<std::string> design_json_path;
    std::optional<std::string> inline_design_json;
    std::optional<rfl::Generic> inline_design;
};

/**
 * @brief Reflect-cpp projection for SynthesizeData params.
 */
struct SynthesizeDataParamsHeader {
    std::string output_key;
    std::string output_type;
    std::string time_key;
};

/**
 * @brief Reflect-cpp projection for generic key-producing command params.
 */
struct GenericProducerParamsHeader {
    std::optional<std::string> output_key;
    std::optional<std::string> destination_key;
    std::optional<std::string> key;
};

TransformsV2SubPipelineValidator & transformsV2SubPipelineValidatorOverride() {
    static TransformsV2SubPipelineValidator validator;
    return validator;
}

TransformsV2InlineSubPipelineValidator & transformsV2InlineSubPipelineValidatorOverride() {
    static TransformsV2InlineSubPipelineValidator validator;
    return validator;
}

[[nodiscard]] bool dataItemFormatOptionsContainPlaceholder(nlohmann::json const & item) {
    if (!item.is_object()) {
        return false;
    }
    return std::ranges::any_of(item.items(), [](auto const & kv) {
        auto const & k = kv.key();
        if (k == "filepath" || k == "name" || k == "clock" || k == "color" || k == "data_type" || k == "format") {
            return false;
        }
        return detail::jsonContainsPlaceholder(kv.value());
    });
}

[[nodiscard]] bool isBatchLoadingDataEntry(
        nlohmann::json const & item,
        DM_DataType const data_type,
        std::string const & format,
        LoaderRegistry const & registry) {
    if (format == "dlc_csv") {
        return true;
    }
    if (data_type == DM_DataType::DigitalInterval && item.value("all_columns", false)) {
        return true;
    }
    if (data_type == DM_DataType::DigitalEvent) {
        bool const has_id = item.contains("identifier_column") &&
                            item["identifier_column"].is_number_integer() &&
                            item["identifier_column"].get<int>() >= 0;
        bool const has_lbl = item.contains("label_column") &&
                             item["label_column"].is_number_integer() &&
                             item["label_column"].get<int>() >= 0;
        return item.value("multi_file", false) || format == "csv_multi" || has_id || has_lbl;
    }
    if (data_type == DM_DataType::Analog && registry.isBatchLoadingSupported(format, data_type)) {
        bool const multi_ch = item.contains("num_channels") &&
                              item["num_channels"].is_number_integer() &&
                              item["num_channels"].get<int>() > 1;
        return item.value("multi_file", false) || multi_ch;
    }
    return false;
}

struct StaticValidationState {
    int m_schema_version = 1;
    bool m_allow_unbound_vars = false;
    bool m_has_dynamic_key_producer = false;
    std::set<std::string> m_known_clocks{"time"};
    std::set<std::string> m_declared_clocks;
    std::set<std::string> m_populated_clocks;
    std::map<std::string, std::optional<DM_DataType>> m_known_data_keys;
    std::vector<std::string> * m_errors = nullptr;
    std::vector<std::string> * m_warnings = nullptr;
};

void validateV1TransformationsSection(
        nlohmann::json const & transform_node,
        std::string const & section_label,
        TransformRegistry const & transform_registry,
        StaticValidationState & state) {
    std::vector<std::string> produced_keys;
    auto tx_errors = TransformPipeline::validateJson(
            transform_node, transform_registry, &produced_keys, state.m_allow_unbound_vars);
    for (auto const & err: tx_errors) {
        state.m_errors->push_back(section_label + ": " + err);
    }
    for (auto const & key: produced_keys) {
        state.m_known_data_keys.try_emplace(key, std::nullopt);
    }
}

void validateSaveDescriptor(
        nlohmann::json const & save_entry,
        std::string const & label,
        StaticValidationState & state) {
    if (!save_entry.is_object()) {
        state.m_errors->push_back(label + ": save entry must be a JSON object");
        return;
    }

    auto const parsed = rfl::json::read<commands::SaveDataParams, rfl::DefaultIfMissing>(save_entry.dump());
    if (!parsed) {
        state.m_errors->push_back(label + ": " + std::string(parsed.error().what()));
        return;
    }
    auto const & params = parsed.value();

    if (params.data_key.empty()) {
        state.m_errors->push_back(label + ": requires non-empty string field 'data_key'");
    }
    if (params.format.empty()) {
        state.m_errors->push_back(label + ": requires non-empty string field 'format'");
    }
    if (params.path.empty()) {
        state.m_errors->push_back(label + ": requires non-empty string field 'path'");
    }

    nlohmann::json format_options = nlohmann::json::object();
    if (save_entry.contains("format_options")) {
        if (!save_entry["format_options"].is_object()) {
            state.m_errors->push_back(label + ": 'format_options' must be a JSON object when present");
            return;
        }
        format_options = save_entry["format_options"];
    }

    std::optional<DM_DataType> inferred_type;
    if (!params.data_key.empty()) {
        if (auto const it = state.m_known_data_keys.find(params.data_key); it != state.m_known_data_keys.end()) {
            inferred_type = it->second;
        } else if (!state.m_has_dynamic_key_producer) {
            std::string const msg =
                    label + ": data_key '" + params.data_key +
                    "' is not produced by any data[], transformations, or commands[] entry";
            bool const is_strict_error =
                    state.m_schema_version >= 2 &&
                    !(state.m_allow_unbound_vars && detail::containsPlaceholder(params.data_key));
            if (is_strict_error) {
                state.m_errors->push_back(msg);
            } else {
                state.m_warnings->push_back(msg);
            }
        }
    }

    if (params.format.empty() || detail::containsPlaceholder(params.format)) {
        return;
    }

    bool const skip_options_validation =
            state.m_allow_unbound_vars && detail::jsonContainsPlaceholder(format_options);
    auto const & registry = LoaderRegistry::getInstance();
    std::string const key_suffix = params.data_key.empty() ? "" : (" ('" + params.data_key + "')");

    if (inferred_type.has_value()) {
        if (skip_options_validation) {
            auto const savers = registry.getSupportedSaveFormats(*inferred_type);
            bool const supported = std::ranges::any_of(
                    savers, [&](SaverInfo const & info) { return info.format == params.format; });
            if (!supported) {
                state.m_errors->push_back(
                        label + key_suffix + ": unsupported save format '" + params.format + "'");
            }
        } else if (auto const err = registry.validateSaveConfig(params.format, *inferred_type, format_options)) {
            state.m_errors->push_back(label + key_suffix + ": " + *err);
        }
        return;
    }

    auto const all_savers = registry.getSupportedSaveFormats();
    std::vector<DM_DataType> matching_types;
    for (auto const & info: all_savers) {
        if (info.format == params.format &&
            std::ranges::find(matching_types, info.data_type) == matching_types.end()) {
            matching_types.push_back(info.data_type);
        }
    }

    if (matching_types.empty()) {
        state.m_errors->push_back(
                label + key_suffix + ": unsupported save format '" + params.format + "'");
        return;
    }
    if (skip_options_validation) {
        return;
    }

    std::string first_error;
    for (auto const dt: matching_types) {
        auto const err = registry.validateSaveConfig(params.format, dt, format_options);
        if (!err.has_value()) {
            return;
        }
        if (first_error.empty()) {
            first_error = *err;
        }
    }
    state.m_errors->push_back(label + key_suffix + ": " + first_error);
}

void validateDataSection(
        nlohmann::json const & config,
        TransformRegistry const & transform_registry,
        StaticValidationState & state) {
    if (config.is_object() && config.contains("clocks")) {
        auto const clocks = rfl::json::read<std::vector<std::string>>(config["clocks"].dump());
        if (!clocks) {
            state.m_errors->push_back("'clocks' must be an array of clock name strings: " +
                                      std::string(clocks.error().what()));
        } else {
            for (std::size_t i = 0; i < clocks->size(); ++i) {
                if ((*clocks)[i].empty()) {
                    state.m_errors->push_back(
                            "clocks[" + std::to_string(i) + "]: clock name must be non-empty");
                } else {
                    state.m_known_clocks.insert((*clocks)[i]);
                    state.m_declared_clocks.insert((*clocks)[i]);
                }
            }
        }
    }

    nlohmann::json raw_data;
    if (config.is_array()) {
        raw_data = config;
    } else if (config.is_object() && config.contains("data")) {
        if (!config["data"].is_array()) {
            state.m_errors->emplace_back("'data' must be an array when present");
            return;
        }
        raw_data = config["data"];
    } else {
        return;
    }

    nlohmann::json data_array = raw_data;
    if (config.is_object() && config.contains("loops")) {
        if (!(state.m_allow_unbound_vars && detail::jsonContainsPlaceholder(config["loops"]))) {
            std::vector<std::string> loop_errors;
            auto expanded = expandDataArrayLoops(raw_data, config["loops"], &loop_errors);
            if (!loop_errors.empty()) {
                for (auto & err: loop_errors) {
                    state.m_errors->push_back(std::move(err));
                }
            } else {
                data_array = std::move(expanded);
            }
        }
    }

    // Pre-pass: register all "time" entries because DataManager defers clock bindings.
    for (auto const & item: data_array) {
        if (!item.is_object() || item.contains("transformations")) {
            continue;
        }
        if (auto const entry = rfl::json::read<DataEntryDescriptor, rfl::DefaultIfMissing>(item.dump());
            entry && entry->data_type == "time" && entry->name.has_value() && !entry->name->empty()) {
            state.m_known_clocks.insert(*entry->name);
            state.m_populated_clocks.insert(*entry->name);
        }
    }

    auto const & registry = LoaderRegistry::getInstance();

    for (std::size_t i = 0; i < data_array.size(); ++i) {
        auto const & item = data_array[i];
        std::string const prefix = "data[" + std::to_string(i) + "]";

        if (!item.is_object()) {
            state.m_errors->push_back(prefix + ": entry must be a JSON object");
            continue;
        }
        if (item.contains("transformations")) {
            validateV1TransformationsSection(
                    item["transformations"], prefix + ".transformations", transform_registry, state);
            continue;
        }

        auto const parsed = rfl::json::read<DataEntryDescriptor, rfl::DefaultIfMissing>(item.dump());
        if (!parsed) {
            state.m_errors->push_back(prefix + ": " + std::string(parsed.error().what()));
            continue;
        }
        auto const & entry = parsed.value();

        std::string const name = entry.name.value_or("");
        if (name.empty()) {
            state.m_errors->push_back(prefix + ": requires non-empty string field 'name'");
        }
        std::string const item_label = name.empty() ? prefix : (prefix + " ('" + name + "')");

        if (!entry.data_type.has_value() || entry.data_type->empty()) {
            state.m_errors->push_back(item_label + ": requires non-empty string field 'data_type'");
            continue;
        }

        std::string const & data_type_str = *entry.data_type;
        if (state.m_allow_unbound_vars && detail::containsPlaceholder(data_type_str)) {
            if (!name.empty()) {
                state.m_known_data_keys.try_emplace(name, std::nullopt);
            }
            continue;
        }

        DM_DataType const data_type = stringToDataType(data_type_str);
        if (data_type == DM_DataType::Unknown) {
            state.m_errors->push_back(item_label + ": unknown data_type '" + data_type_str + "'");
            continue;
        }

        if (data_type != DM_DataType::Time && !name.empty()) {
            state.m_known_data_keys[name] = data_type;
        }

        if (entry.clock.has_value() && !entry.clock->empty() &&
            !(state.m_allow_unbound_vars && detail::containsPlaceholder(*entry.clock)) &&
            !state.m_known_clocks.contains(*entry.clock)) {
            state.m_errors->push_back(
                    item_label + ": references undeclared/unloaded clock '" + *entry.clock + "'");
        }

        std::string const format = entry.format.value_or("");

        // Special synthetic TimeFrame formats that do not require a filepath.
        if (format == "derived") {
            if (data_type != DM_DataType::Time) {
                state.m_errors->push_back(item_label + ": 'derived' format is only supported for 'time' data_type");
                continue;
            }
            if (!entry.source_timeframe.has_value() || entry.source_timeframe->empty()) {
                state.m_errors->push_back(item_label + ": 'derived' format requires string field 'source_timeframe'");
            }
            bool const has_source_pair = entry.source_series.has_value() && entry.source_type.has_value();
            bool const has_legacy_series = entry.interval_series.has_value() || entry.event_series.has_value();
            if (!has_source_pair && !has_legacy_series) {
                state.m_errors->push_back(
                        item_label + ": 'derived' format requires 'source_series'+'source_type' or "
                                     "'interval_series'/'event_series'");
            } else if (entry.source_series.has_value() && entry.source_type.has_value()) {
                std::string const & st = *entry.source_type;
                if (!(state.m_allow_unbound_vars && detail::containsPlaceholder(st)) &&
                    st != "interval" && st != "interval_series" && st != "event" && st != "event_series") {
                    state.m_errors->push_back(item_label + ": invalid 'derived' source_type '" + st + "'");
                }
            }
            continue;
        }

        if (format == "max_value") {
            if (data_type != DM_DataType::Time) {
                state.m_errors->push_back(item_label + ": 'max_value' format is only supported for 'time' data_type");
                continue;
            }
            if (!entry.source_data.has_value() || entry.source_data->empty()) {
                state.m_errors->push_back(item_label + ": 'max_value' format requires string field 'source_data'");
            }
            continue;
        }

        if (!entry.filepath.has_value() || entry.filepath->empty()) {
            state.m_errors->push_back(item_label + ": requires non-empty string field 'filepath'");
        }

        if (data_type == DM_DataType::Media && format.empty()) {
            continue;
        }

        if (format.empty()) {
            state.m_errors->push_back(item_label + ": requires non-empty string field 'format'");
            continue;
        }

        if (state.m_allow_unbound_vars && detail::containsPlaceholder(format)) {
            continue;
        }

        if (isBatchLoadingDataEntry(item, data_type, format, registry)) {
            state.m_has_dynamic_key_producer = true;
        }

        if (!registry.isFormatSupported(format, data_type)) {
            state.m_errors->push_back(
                    item_label + ": unsupported format '" + format + "' for data_type '" + data_type_str + "'");
            continue;
        }

        if (!(state.m_allow_unbound_vars && dataItemFormatOptionsContainPlaceholder(item))) {
            if (auto const err = registry.validateLoadConfig(format, data_type, item)) {
                state.m_errors->push_back(item_label + ": " + *err);
            }
        }
    }

    for (auto const & clock_name: state.m_declared_clocks) {
        if (!state.m_populated_clocks.contains(clock_name)) {
            state.m_warnings->push_back(
                    "Declared clock '" + clock_name + "' is not populated by any 'time' entry in data[]");
        }
    }
}

void validateSubPipelineFallbackJson(
        std::string const & pipeline_path,
        std::string const & label,
        std::vector<std::string> & errors) {
    std::ifstream input(pipeline_path);
    if (!input.is_open()) {
        errors.push_back(label + ": failed to open sub-pipeline file '" + pipeline_path + "'");
        return;
    }
    try {
        nlohmann::json parsed;
        input >> parsed;
        if (!parsed.is_object() || !parsed.contains("steps") || !parsed["steps"].is_array()) {
            errors.push_back(
                    label + ": sub-pipeline '" + pipeline_path + "' must be a JSON object with a 'steps' array");
        }
    } catch (std::exception const & e) {
        errors.push_back(label + ": failed to parse sub-pipeline '" + pipeline_path + "': " + e.what());
    }
}

void inspectCommandsForProducersAndSubPipelines(
        nlohmann::json const & root_commands_array,
        StaticValidationState & state) {
    detail::walkCommandArray(
            root_commands_array,
            [&](std::string const & cmd_name, nlohmann::json const & params, std::string const & label) {
                std::string const params_json = params.dump();

                if (cmd_name == "ForEachKey") {
                    state.m_has_dynamic_key_producer = true;
                    return;
                }

                if (cmd_name == "RunTransformsV2Pipeline" || cmd_name == "RunTransformsV2PipelineAtTime") {
                    auto const parsed = rfl::json::read<RunV2PipelineParamsHeader, rfl::DefaultIfMissing>(params_json);
                    if (!parsed) {
                        return;
                    }
                    std::optional<DM_DataType> input_type;
                    if (auto const it = state.m_known_data_keys.find(parsed->input_key);
                        it != state.m_known_data_keys.end()) {
                        input_type = it->second;
                    }

                    bool const has_path =
                            parsed->pipeline_path.has_value() && !parsed->pipeline_path->empty();
                    bool const has_inline = parsed->inline_pipeline.has_value();
                    if (has_path == has_inline) {
                        state.m_errors->push_back(
                                label + ": specify exactly one of 'pipeline_path' or 'inline_pipeline'");
                        if (!parsed->output_key.empty()) {
                            state.m_known_data_keys[parsed->output_key] = std::nullopt;
                        }
                        return;
                    }

                    std::optional<DM_DataType> output_type;
                    auto const * cmd_sub_validator =
                            commands::findCommandSubPayloadValidator(cmd_name);
                    if (has_path && !detail::containsPlaceholder(*parsed->pipeline_path)) {
                        auto const & override_validator =
                                transformsV2SubPipelineValidatorOverride();
                        if (override_validator || cmd_sub_validator != nullptr) {
                            bool sub_valid = false;
                            std::vector<std::string> sub_errors;
                            if (override_validator) {
                                auto sub_result =
                                        override_validator(*parsed->pipeline_path, input_type);
                                sub_valid = sub_result.m_valid;
                                sub_errors = std::move(sub_result.m_errors);
                                output_type = sub_result.m_output_type;
                            } else {
                                auto sub_result = (*cmd_sub_validator)(
                                        commands::SubPayloadSourceKind::FilePath,
                                        *parsed->pipeline_path,
                                        input_type);
                                sub_valid = sub_result.valid;
                                sub_errors = std::move(sub_result.errors);
                                output_type = sub_result.output_type;
                            }
                            if (!sub_valid) {
                                std::string const prefix =
                                        label + " (pipeline '" + *parsed->pipeline_path + "'): ";
                                for (auto const & err: sub_errors) {
                                    state.m_errors->push_back(prefix + err);
                                }
                            }
                        } else {
                            validateSubPipelineFallbackJson(*parsed->pipeline_path, label, *state.m_errors);
                        }
                    } else if (has_inline && params.contains("inline_pipeline") &&
                               !(state.m_allow_unbound_vars &&
                                 detail::jsonContainsPlaceholder(params["inline_pipeline"]))) {
                        if (!params["inline_pipeline"].is_object()) {
                            state.m_errors->push_back(
                                    label + ": 'inline_pipeline' must be a JSON object with a 'steps' array");
                        } else {
                            std::string const inline_str =
                                    commands::normalizeJsonNumbers(rfl::json::write(*parsed->inline_pipeline));
                            auto const & inline_override =
                                    transformsV2InlineSubPipelineValidatorOverride();
                            if (inline_override || cmd_sub_validator != nullptr) {
                                bool sub_valid = false;
                                std::vector<std::string> sub_errors;
                                if (inline_override) {
                                    auto sub_result = inline_override(inline_str, input_type);
                                    sub_valid = sub_result.m_valid;
                                    sub_errors = std::move(sub_result.m_errors);
                                    output_type = sub_result.m_output_type;
                                } else {
                                    auto sub_result = (*cmd_sub_validator)(
                                            commands::SubPayloadSourceKind::InlineJson,
                                            inline_str,
                                            input_type);
                                    sub_valid = sub_result.valid;
                                    sub_errors = std::move(sub_result.errors);
                                    output_type = sub_result.output_type;
                                }
                                if (!sub_valid) {
                                    std::string const prefix = label + " (inline_pipeline): ";
                                    for (auto const & err: sub_errors) {
                                        state.m_errors->push_back(prefix + err);
                                    }
                                }
                            } else if (!params["inline_pipeline"].contains("steps") ||
                                       !params["inline_pipeline"]["steps"].is_array()) {
                                state.m_errors->push_back(
                                        label + ": 'inline_pipeline' must be a JSON object with a 'steps' array");
                            }
                        }
                    }

                    if (!parsed->output_key.empty()) {
                        state.m_known_data_keys[parsed->output_key] = output_type;
                    }
                    return;
                }

                if (cmd_name == "BuildTensorDesign") {
                    auto const parsed =
                            rfl::json::read<BuildTensorDesignParamsHeader, rfl::DefaultIfMissing>(params_json);
                    if (!parsed) {
                        return;
                    }
                    bool const has_path =
                            parsed->design_json_path.has_value() && !parsed->design_json_path->empty();
                    bool const has_inline_str =
                            parsed->inline_design_json.has_value() && !parsed->inline_design_json->empty();
                    bool const has_inline_obj = parsed->inline_design.has_value();
                    int const source_count =
                            static_cast<int>(has_path) + static_cast<int>(has_inline_str) +
                            static_cast<int>(has_inline_obj);
                    if (source_count != 1) {
                        state.m_errors->push_back(
                                label +
                                ": specify exactly one of 'design_json_path', 'inline_design', or 'inline_design_json'");
                    } else if (has_inline_obj && params.contains("inline_design") &&
                               !params["inline_design"].is_object()) {
                        state.m_errors->push_back(label + ": 'inline_design' must be a JSON object");
                    } else if (auto const * sub_val =
                                       commands::findCommandSubPayloadValidator(cmd_name);
                               sub_val != nullptr) {
                        auto report_sub_errors = [&](commands::SubPayloadValidationResult const & r,
                                                     std::string const & ctx_label) {
                            if (!r.valid) {
                                std::string prefix = label;
                                prefix += " (";
                                prefix += ctx_label;
                                prefix += "): ";
                                for (auto const & err: r.errors) {
                                    state.m_errors->push_back(prefix + err);
                                }
                            }
                        };
                        if (has_path && !detail::containsPlaceholder(*parsed->design_json_path)) {
                            report_sub_errors(
                                    (*sub_val)(
                                            commands::SubPayloadSourceKind::FilePath,
                                            *parsed->design_json_path,
                                            std::nullopt),
                                    "design '" + *parsed->design_json_path + "'");
                        } else if (has_inline_str &&
                                   !(state.m_allow_unbound_vars &&
                                     detail::containsPlaceholder(*parsed->inline_design_json))) {
                            report_sub_errors(
                                    (*sub_val)(
                                            commands::SubPayloadSourceKind::InlineJson,
                                            *parsed->inline_design_json,
                                            std::nullopt),
                                    "inline_design_json");
                        } else if (has_inline_obj && params.contains("inline_design") &&
                                   !(state.m_allow_unbound_vars &&
                                     detail::jsonContainsPlaceholder(params["inline_design"]))) {
                            std::string const inline_str =
                                    commands::normalizeJsonNumbers(rfl::json::write(*parsed->inline_design));
                            report_sub_errors(
                                    (*sub_val)(
                                            commands::SubPayloadSourceKind::InlineJson,
                                            inline_str,
                                            std::nullopt),
                                    "inline_design");
                        }
                    }

                    std::string resolved_out = parsed->output_key;
                    if (resolved_out.empty() && has_inline_obj && params.contains("inline_design") &&
                        params["inline_design"].is_object() &&
                        params["inline_design"].contains("tensor_key") &&
                        params["inline_design"]["tensor_key"].is_string()) {
                        resolved_out = params["inline_design"]["tensor_key"].get<std::string>();
                    }
                    if (!resolved_out.empty()) {
                        state.m_known_data_keys[resolved_out] = DM_DataType::Tensor;
                    }
                    return;
                }

                if (cmd_name == "SynthesizeData") {
                    if (auto const parsed = rfl::json::read<SynthesizeDataParamsHeader, rfl::DefaultIfMissing>(params_json)) {
                        if (!parsed->output_key.empty()) {
                            state.m_known_data_keys[parsed->output_key] = parseDataTypeName(parsed->output_type);
                        }
                        if (!parsed->time_key.empty()) {
                            state.m_known_clocks.insert(parsed->time_key);
                        }
                    }
                    return;
                }

                if (cmd_name == "DeclareTimeFrame") {
                    if (auto const parsed = rfl::json::read<commands::DeclareTimeFrameParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->time_key.empty()) {
                        state.m_known_clocks.insert(parsed->time_key);
                        state.m_declared_clocks.insert(parsed->time_key);
                    }
                    return;
                }

                if (cmd_name == "CreateLinearTimeFrame") {
                    if (auto const parsed = rfl::json::read<commands::CreateLinearTimeFrameParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->output_time_key.empty()) {
                        state.m_known_clocks.insert(parsed->output_time_key);
                        state.m_populated_clocks.insert(parsed->output_time_key);
                    }
                    return;
                }

                if (cmd_name == "CreateDerivedTimeFrame") {
                    if (auto const parsed = rfl::json::read<commands::CreateDerivedTimeFrameParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->output_time_key.empty()) {
                        state.m_known_clocks.insert(parsed->output_time_key);
                        state.m_populated_clocks.insert(parsed->output_time_key);
                    }
                    return;
                }

                if (cmd_name == "CreateMaxValueTimeFrame") {
                    if (auto const parsed = rfl::json::read<commands::CreateMaxValueTimeFrameParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->output_time_key.empty()) {
                        state.m_known_clocks.insert(parsed->output_time_key);
                        state.m_populated_clocks.insert(parsed->output_time_key);
                    }
                    return;
                }

                if (cmd_name == "UpsampleTimeFrame") {
                    if (auto const parsed = rfl::json::read<commands::UpsampleTimeFrameParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->output_time_key.empty()) {
                        state.m_known_clocks.insert(parsed->output_time_key);
                        state.m_populated_clocks.insert(parsed->output_time_key);
                    }
                    return;
                }

                if (cmd_name == "LoadData") {
                    if (auto const parsed = rfl::json::read<commands::LoadDataParams, rfl::DefaultIfMissing>(params_json)) {
                        auto const dt = parseDataTypeName(parsed->data_type);
                        if (!parsed->data_key.empty()) {
                            if (dt == DM_DataType::Time) {
                                state.m_known_clocks.insert(parsed->data_key);
                                state.m_populated_clocks.insert(parsed->data_key);
                            } else {
                                state.m_known_data_keys[parsed->data_key] = dt;
                            }
                        }
                        if (dt.has_value() && !parsed->format.empty() && !detail::containsPlaceholder(parsed->format)) {
                            nlohmann::json const fmt_opts =
                                    (params.contains("format_options") && params["format_options"].is_object())
                                            ? params["format_options"]
                                            : nlohmann::json::object();
                            if (!(state.m_allow_unbound_vars && detail::jsonContainsPlaceholder(fmt_opts))) {
                                if (auto const err = LoaderRegistry::getInstance().validateLoadConfig(
                                            parsed->format, *dt, fmt_opts)) {
                                    state.m_errors->push_back(label + ": " + *err);
                                }
                            }
                        }
                    }
                    return;
                }

                if (cmd_name == "SaveData") {
                    validateSaveDescriptor(params, label, state);
                    return;
                }

                if (cmd_name == "AddInterval") {
                    if (auto const parsed = rfl::json::read<commands::AddIntervalParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->interval_key.empty()) {
                        state.m_known_data_keys[parsed->interval_key] = DM_DataType::DigitalInterval;
                    }
                    return;
                }

                if (cmd_name == "MoveByTimeRange" || cmd_name == "CopyByTimeRange") {
                    if (auto const parsed = rfl::json::read<commands::MoveByTimeRangeParams, rfl::DefaultIfMissing>(params_json);
                        parsed && !parsed->destination_key.empty()) {
                        std::optional<DM_DataType> src_type;
                        if (auto const it = state.m_known_data_keys.find(parsed->source_key);
                            it != state.m_known_data_keys.end()) {
                            src_type = it->second;
                        }
                        state.m_known_data_keys[parsed->destination_key] = src_type;
                    }
                    return;
                }

                if (auto const parsed = rfl::json::read<GenericProducerParamsHeader, rfl::DefaultIfMissing>(params_json)) {
                    for (auto const * candidate: {&parsed->output_key, &parsed->destination_key, &parsed->key}) {
                        if (candidate->has_value() && !(*candidate)->empty()) {
                            state.m_known_data_keys.try_emplace(**candidate, std::nullopt);
                        }
                    }
                }
                if (params.is_object()) {
                    for (auto const & [field_name, field_val]: params.items()) {
                        if (field_val.is_string() &&
                            field_name != "output_time_key" &&
                            field_name.starts_with("output_") &&
                            field_name.ends_with("_key")) {
                            auto const key_str = field_val.get<std::string>();
                            if (!key_str.empty()) {
                                state.m_known_data_keys.try_emplace(key_str, std::nullopt);
                            }
                        }
                    }
                }
            });
}

void validateCommandsSection(
        nlohmann::json const & config,
        StaticValidationState & state) {
    if (!config.is_object() || !config.contains("commands")) {
        return;
    }

    if (!config["commands"].is_array()) {
        state.m_errors->emplace_back("'commands' must be an array when present");
        return;
    }

    nlohmann::json sequence_json = nlohmann::json::object();
    sequence_json["commands"] = config["commands"];

    auto sequence = rfl::json::read<commands::CommandSequenceDescriptor>(sequence_json.dump());
    if (!sequence) {
        state.m_errors->push_back(
                "Failed to parse 'commands' sequence: " + std::string(sequence.error().what()));
    } else {
        commands::CommandContext const empty_ctx;
        auto seq_validation = commands::validateSequence(*sequence, empty_ctx);
        for (auto & warn: seq_validation.warnings) {
            state.m_warnings->push_back(std::move(warn));
        }
        for (auto & err: seq_validation.errors) {
            if (state.m_allow_unbound_vars && err.find(": unresolved variable '${") != std::string::npos) {
                continue;
            }
            state.m_errors->push_back(std::move(err));
        }
    }

    inspectCommandsForProducersAndSubPipelines(config["commands"], state);
}

void validateSavesSection(
        nlohmann::json const & config,
        StaticValidationState & state) {
    if (!config.is_object() || !config.contains("saves")) {
        return;
    }

    if (!config["saves"].is_array()) {
        state.m_errors->emplace_back("'saves' must be an array when present");
        return;
    }

    for (std::size_t i = 0; i < config["saves"].size(); ++i) {
        validateSaveDescriptor(config["saves"][i], "saves[" + std::to_string(i) + "]", state);
    }
}

}// namespace

namespace detail {

void validateSchemaHeaderAndKeys(
        nlohmann::json const & config,
        int & out_schema_version,
        std::vector<std::string> & errors) {
    out_schema_version = 1;
    if (config.is_array()) {
        return;
    }
    if (!config.is_object()) {
        errors.emplace_back("Pipeline config root must be an object or array");
        return;
    }

    if (config.contains("schema_version")) {
        auto const & sv = config["schema_version"];
        if (!sv.is_number_integer()) {
            errors.emplace_back("'schema_version' must be an integer");
        } else {
            int const version = sv.get<int>();
            out_schema_version = version;
            if (version < 1 || version > kCurrentSchemaVersion) {
                errors.push_back(
                        "Unsupported schema_version " + std::to_string(version) +
                        " (supported: 1.." + std::to_string(kCurrentSchemaVersion) + ")");
            }
        }
    }

    if (out_schema_version >= 2 && out_schema_version <= kCurrentSchemaVersion) {
        auto const strict_root =
                rfl::json::read<PipelineEnvelopeV2, rfl::DefaultIfMissing, rfl::NoExtraFields>(config.dump());
        if (!strict_root) {
            errors.push_back(
                    "Invalid schema_version " + std::to_string(out_schema_version) + " pipeline root: " +
                    std::string(strict_root.error().what()));
        }

        if (config.contains("saves") && config["saves"].is_array()) {
            for (std::size_t i = 0; i < config["saves"].size(); ++i) {
                auto const & save_entry = config["saves"][i];
                if (!save_entry.is_object()) {
                    continue;
                }
                auto const strict_save =
                        rfl::json::read<commands::SaveDataParams, rfl::DefaultIfMissing, rfl::NoExtraFields>(
                                save_entry.dump());
                if (!strict_save) {
                    errors.push_back(
                            "saves[" + std::to_string(i) + "] (schema_version " +
                            std::to_string(out_schema_version) + "): " +
                            std::string(strict_save.error().what()));
                }
            }
        }
    }
}

}// namespace detail

void setTransformsV2SubPipelineValidator(TransformsV2SubPipelineValidator validator) {
    transformsV2SubPipelineValidatorOverride() = std::move(validator);
}

void setTransformsV2InlineSubPipelineValidator(TransformsV2InlineSubPipelineValidator validator) {
    transformsV2InlineSubPipelineValidatorOverride() = std::move(validator);
}

void routeDiagnosticsToStderr() {
    auto stderr_logger = spdlog::get("pipeline_runner_stderr");
    if (!stderr_logger) {
        stderr_logger = spdlog::stderr_color_mt("pipeline_runner_stderr");
    }
    spdlog::set_default_logger(stderr_logger);
}

PipelineValidationResult validateJsonPipeline(
        nlohmann::json const & config,
        ValidatePipelineOptions const & options) {
    PipelineValidationResult result;

    commands::register_core_commands();
    registerAllLoaders();

    detail::validateSchemaHeaderAndKeys(config, result.m_schema_version, result.m_errors);
    if (!config.is_object() && !config.is_array()) {
        result.m_valid = false;
        return result;
    }

    if (config.is_object() &&
        !config.contains("data") &&
        !config.contains("transformations") &&
        !config.contains("commands") &&
        !config.contains("saves")) {
        result.m_errors.emplace_back(
                "Pipeline config object must contain 'data', 'transformations', 'commands', or 'saves'");
    }

    ResolvePipelineOptions resolve_opts;
    resolve_opts.m_cli_vars = options.m_cli_vars;
    resolve_opts.m_params_file_vars = options.m_params_file_vars;
    resolve_opts.m_output_dir = options.m_output_dir;
    resolve_opts.m_base_path = options.m_base_path;
    resolve_opts.m_allow_env_fallback = options.m_allow_env_fallback;
    resolve_opts.m_fail_on_missing_vars = false;

    auto resolved = resolveJsonPipeline(config, resolve_opts);
    if (!resolved.m_success) {
        result.m_errors.push_back(std::move(resolved.m_error_message));
        result.m_missing_vars = std::move(resolved.m_missing_vars);
        result.m_valid = false;
        return result;
    }

    result.m_missing_vars = std::move(resolved.m_missing_vars);
    if (!options.m_allow_unbound_vars && !result.m_missing_vars.empty()) {
        result.m_errors.push_back(detail::formatMissingVarsMessage(result.m_missing_vars));
    }

    nlohmann::json const & resolved_config = resolved.m_resolved_config;

    StaticValidationState state;
    state.m_schema_version = result.m_schema_version;
    state.m_allow_unbound_vars = options.m_allow_unbound_vars;
    state.m_errors = &result.m_errors;
    state.m_warnings = &result.m_warnings;

    TransformRegistry const transform_registry;

    validateDataSection(resolved_config, transform_registry, state);

    if (resolved_config.is_object() && resolved_config.contains("transformations")) {
        validateV1TransformationsSection(
                resolved_config["transformations"], "transformations", transform_registry, state);
    }

    validateCommandsSection(resolved_config, state);
    validateSavesSection(resolved_config, state);

    result.m_valid = result.m_errors.empty();
    return result;
}

PipelineValidationResult validateJsonPipelineFile(
        std::string const & json_filepath,
        ValidatePipelineOptions const & options) {
    PipelineValidationResult result;

    try {
        std::ifstream input(json_filepath);
        if (!input.is_open()) {
            result.m_errors.push_back("Failed to open JSON file: " + json_filepath);
            result.m_valid = false;
            return result;
        }

        nlohmann::json config;
        input >> config;

        ValidatePipelineOptions effective_options = options;
        if (effective_options.m_base_path.empty()) {
            effective_options.m_base_path = std::filesystem::path(json_filepath).parent_path().string();
        }
        return validateJsonPipeline(config, effective_options);
    } catch (std::exception const & e) {
        result.m_errors.push_back(
                std::string("Failed to parse JSON file '") + json_filepath + "': " + e.what());
        result.m_valid = false;
        return result;
    }
}

}// namespace Neuralyzer::DataManagerPipeline

/**
 * @file JsonPipelineRunner.cpp
 * @brief Execution facade for Qt-free DataManager JSON pipelines.
 */

#include "JsonPipelineRunner.hpp"
#include "JsonPipelineInternal.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/register_core_commands.hpp"

#include "DataManager.hpp"
#include "DataManager/IO/JsonConfigLoading.hpp"

#include "nlohmann/json.hpp"

#include <rfl/json.hpp>

#include <cassert>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::DataManagerPipeline {

namespace {

/**
 * @brief Convert the supported root schemas into the legacy loader schema.
 * @param config Already-resolved pipeline configuration.
 * @return JSON value accepted by load_data_from_json_config().
 * @pre config must be an array, or an object containing a recognized pipeline section.
 * @post Returned JSON is either an array or an object with a "data" array.
 */
[[nodiscard]] nlohmann::json normalizeForLegacyLoad(nlohmann::json const & config) {
    if (config.is_array()) {
        return config;
    }

    if (!config.is_object()) {
        throw std::invalid_argument("Pipeline config root must be an object or array");
    }

    if (!config.contains("data") &&
        !config.contains("transformations") &&
        !config.contains("commands") &&
        !config.contains("saves")) {
        throw std::invalid_argument(
                "Pipeline config object must contain 'data', 'transformations', 'commands', or 'saves'");
    }

    nlohmann::json normalized = nlohmann::json::object();

    // "variables" is intentionally omitted because resolveJsonPipeline() already substituted it once.
    if (config.contains("loops")) {
        if (!config["loops"].is_object()) {
            throw std::invalid_argument("'loops' must be an object when present");
        }
        normalized["loops"] = config["loops"];
    }

    if (config.contains("python")) {
        normalized["python"] = config["python"];
    }

    if (config.contains("clocks")) {
        if (!config["clocks"].is_array()) {
            throw std::invalid_argument("'clocks' must be an array when present");
        }
        normalized["clocks"] = config["clocks"];
    }

    nlohmann::json data = nlohmann::json::array();
    if (config.contains("data")) {
        if (!config["data"].is_array()) {
            throw std::invalid_argument("'data' must be an array when present");
        }
        data = config["data"];
    }

    if (config.contains("transformations")) {
        data.push_back(nlohmann::json{{"transformations", config["transformations"]}});
    }

    normalized["data"] = std::move(data);
    return normalized;
}

[[nodiscard]] JsonPipelineResult makeFailure(JsonPipelinePhase const phase, std::string message) {
    JsonPipelineResult result;
    result.m_success = false;
    result.m_failed_phase = phase;
    result.m_error_message = std::move(message);
    return result;
}

[[nodiscard]] std::shared_ptr<DataManager> makeNonOwningDataManagerPtr(DataManager & data_manager) {
    return {&data_manager, [](DataManager *) {}};
}

[[nodiscard]] commands::CommandContext makeCommandContext(
        DataManager & data_manager,
        commands::ICommandObserver * const command_observer) {
    commands::CommandContext context;
    context.data_manager = makeNonOwningDataManagerPtr(data_manager);
    context.observer = command_observer;
    return context;
}

[[nodiscard]] JsonPipelineResult executeCommands(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & base_path,
        bool const stop_on_error,
        commands::ICommandObserver * const command_observer) {
    JsonPipelineResult result;
    result.m_success = true;

    if (!config.is_object() || !config.contains("commands")) {
        return result;
    }

    if (!config["commands"].is_array()) {
        return makeFailure(JsonPipelinePhase::Command, "'commands' must be an array when present");
    }

    nlohmann::json sequence_json = nlohmann::json::object();
    sequence_json["commands"] = config["commands"];

    auto sequence = rfl::json::read<commands::CommandSequenceDescriptor>(sequence_json.dump());
    if (!sequence) {
        return makeFailure(JsonPipelinePhase::Command, "Failed to parse root-level command sequence");
    }

    auto const resolved_sequence =
            commands::resolveSequenceRelativePaths(*sequence, std::filesystem::path(base_path));

    commands::register_core_commands();
    auto sequence_result = commands::executeSequence(
            resolved_sequence, makeCommandContext(data_manager, command_observer), stop_on_error);
    result.m_command_affected_keys = std::move(sequence_result.result.affected_keys);
    result.m_failed_command_index = sequence_result.failed_index;

    if (!sequence_result.result.success) {
        result.m_success = false;
        result.m_failed_phase = JsonPipelinePhase::Command;
        result.m_error_message = sequence_result.result.error_message;
        return result;
    }

    return result;
}

[[nodiscard]] JsonPipelineResult executeSaves(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & save_base_path,
        bool const stop_on_error,
        commands::ICommandObserver * const command_observer) {
    JsonPipelineResult result;
    result.m_success = true;

    if (!config.is_object() || !config.contains("saves")) {
        return result;
    }

    if (!config["saves"].is_array()) {
        return makeFailure(JsonPipelinePhase::Save, "'saves' must be an array when present");
    }

    commands::register_core_commands();
    auto context = makeCommandContext(data_manager, command_observer);

    for (std::size_t index = 0; index < config["saves"].size(); ++index) {
        auto const & save_descriptor = config["saves"][index];
        if (!save_descriptor.is_object()) {
            auto failure = makeFailure(
                    JsonPipelinePhase::Save,
                    "Save descriptor at index " + std::to_string(index) + " must be an object");
            if (stop_on_error) {
                return failure;
            }
            result = std::move(failure);
            continue;
        }

        nlohmann::json save_json = save_descriptor;
        if (!save_json.contains("path") || !save_json["path"].is_string()) {
            auto failure = makeFailure(
                    JsonPipelinePhase::Save,
                    "Save descriptor at index " + std::to_string(index) + " requires string field 'path'");
            if (stop_on_error) {
                return failure;
            }
            result = std::move(failure);
            continue;
        }

        auto const resolved_path =
                detail::resolveRelativePathIfConcrete(save_json["path"].get<std::string>(), save_base_path);
        save_json["path"] = resolved_path;

        auto command_result = commands::executeSingleCommand("SaveData", save_json.dump(), context);
        if (!command_result.success) {
            auto failure = makeFailure(
                    JsonPipelinePhase::Save,
                    "SaveData failed at index " + std::to_string(index) + ": " + command_result.error_message);
            if (stop_on_error) {
                return failure;
            }
            result = std::move(failure);
            continue;
        }

        result.m_saved_paths.push_back(resolved_path);
    }

    return result;
}

[[nodiscard]] JsonPipelineResult runJsonPipelineInternal(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & base_path,
        JsonPipelineOptions const & options,
        std::string const & source_template) {
    ResolvePipelineOptions resolve_opts;
    resolve_opts.m_cli_vars = options.m_cli_vars;
    resolve_opts.m_params_file_vars = options.m_params_file_vars;
    resolve_opts.m_output_dir = options.m_output_dir;
    resolve_opts.m_base_path = base_path;
    resolve_opts.m_allow_env_fallback = options.m_allow_env_fallback;
    resolve_opts.m_fail_on_missing_vars = options.m_fail_on_missing_vars;

    auto resolved = resolveJsonPipeline(config, resolve_opts);
    if (!resolved.m_success) {
        auto failure = makeFailure(JsonPipelinePhase::Resolve, std::move(resolved.m_error_message));
        failure.m_missing_vars = std::move(resolved.m_missing_vars);
        return failure;
    }

    if (options.m_emit_resolved_json_path.has_value() && !options.m_emit_resolved_json_path->empty()) {
        std::string write_error;
        if (!writeResolvedPipelineJson(
                    resolved.m_resolved_config,
                    *options.m_emit_resolved_json_path,
                    source_template,
                    &write_error)) {
            auto failure = makeFailure(JsonPipelinePhase::Resolve, std::move(write_error));
            failure.m_missing_vars = std::move(resolved.m_missing_vars);
            return failure;
        }
    }

    nlohmann::json const & resolved_config = resolved.m_resolved_config;

    {
        int schema_version = 1;
        std::vector<std::string> schema_errors;
        detail::validateSchemaHeaderAndKeys(resolved_config, schema_version, schema_errors);
        if (!schema_errors.empty()) {
            auto failure = makeFailure(JsonPipelinePhase::Normalize, schema_errors.front());
            failure.m_missing_vars = std::move(resolved.m_missing_vars);
            return failure;
        }
    }

    nlohmann::json normalized;
    try {
        normalized = normalizeForLegacyLoad(resolved_config);
    } catch (std::exception const & e) {
        auto failure = makeFailure(JsonPipelinePhase::Normalize, e.what());
        failure.m_missing_vars = std::move(resolved.m_missing_vars);
        return failure;
    }

    JsonPipelineResult result;
    result.m_missing_vars = std::move(resolved.m_missing_vars);

    if (options.m_run_load_and_transform_phase) {
        try {
            result.m_loaded_data = load_data_from_json_config(&data_manager, normalized, base_path);
        } catch (std::exception const & e) {
            auto failure = makeFailure(JsonPipelinePhase::LoadAndTransform, e.what());
            failure.m_missing_vars = std::move(result.m_missing_vars);
            return failure;
        }
    }

    if (options.m_run_command_phase) {
        auto command_result = executeCommands(
                data_manager,
                resolved_config,
                base_path,
                options.m_stop_on_command_error,
                options.m_command_observer);
        result.m_command_affected_keys = std::move(command_result.m_command_affected_keys);
        result.m_failed_command_index = command_result.m_failed_command_index;
        if (!command_result.m_success) {
            command_result.m_loaded_data = std::move(result.m_loaded_data);
            command_result.m_missing_vars = std::move(result.m_missing_vars);
            return command_result;
        }
    }

    if (options.m_run_save_phase) {
        std::string const effective_save_base =
                (options.m_output_dir.has_value() && !options.m_output_dir->empty())
                        ? *options.m_output_dir
                        : base_path;
        auto save_result = executeSaves(
                data_manager,
                resolved_config,
                effective_save_base,
                options.m_stop_on_save_error,
                options.m_command_observer);
        result.m_saved_paths = std::move(save_result.m_saved_paths);
        if (!save_result.m_success) {
            save_result.m_loaded_data = std::move(result.m_loaded_data);
            save_result.m_command_affected_keys = std::move(result.m_command_affected_keys);
            save_result.m_failed_command_index = result.m_failed_command_index;
            save_result.m_missing_vars = std::move(result.m_missing_vars);
            return save_result;
        }
    }

    result.m_success = true;
    return result;
}

}// namespace

std::string phaseToString(JsonPipelinePhase const phase) {
    switch (phase) {
        case JsonPipelinePhase::None:
            return "none";
        case JsonPipelinePhase::Parse:
            return "parse";
        case JsonPipelinePhase::Resolve:
            return "resolve";
        case JsonPipelinePhase::Normalize:
            return "normalize";
        case JsonPipelinePhase::LoadAndTransform:
            return "load_and_transform";
        case JsonPipelinePhase::Command:
            return "command";
        case JsonPipelinePhase::Save:
            return "save";
    }
    return "unknown";
}

JsonPipelineResult runJsonPipeline(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & base_path,
        JsonPipelineOptions const & options) {
    return runJsonPipelineInternal(data_manager, config, base_path, options, {});
}

JsonPipelineResult runJsonPipelineFile(
        DataManager & data_manager,
        std::string const & json_filepath,
        JsonPipelineOptions const & options) {
    try {
        std::ifstream input(json_filepath);
        if (!input.is_open()) {
            return makeFailure(JsonPipelinePhase::Parse, "Failed to open JSON file: " + json_filepath);
        }

        nlohmann::json config;
        input >> config;

        auto const base_path = std::filesystem::path(json_filepath).parent_path().string();
        return runJsonPipelineInternal(data_manager, config, base_path, options, json_filepath);
    } catch (std::exception const & e) {
        return makeFailure(JsonPipelinePhase::Parse, e.what());
    }
}

}// namespace Neuralyzer::DataManagerPipeline

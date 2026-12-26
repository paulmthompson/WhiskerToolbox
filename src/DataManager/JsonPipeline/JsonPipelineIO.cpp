/**
 * @file JsonPipelineIO.cpp
 * @brief Machine-readable static I/O introspection for DataManager JSON pipelines (--describe-io).
 */

#include "JsonPipelineInternal.hpp"
#include "JsonPipelineRunner.hpp"

#include "Commands/ForEachKey.hpp"
#include "Commands/IO/LoadData.hpp"
#include "Commands/IO/SaveData.hpp"

#include "utils/JsonDataLoadExpansion.hpp"

#include "nlohmann/json.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Neuralyzer::DataManagerPipeline {

namespace {

/**
 * @brief Reflect-cpp projection for data[] entry path and format fields.
 */
struct DataEntryPathHeader {
    std::optional<std::string> format;
    std::optional<std::string> filepath;
};

/**
 * @brief Reflect-cpp projection for RunTransformsV2Pipeline* pipeline_path field.
 */
struct V2PipelinePathHeader {
    std::optional<std::string> pipeline_path;
};

/**
 * @brief Reflect-cpp projection for BuildTensorDesign design_json_path field.
 */
struct TensorDesignPathHeader {
    std::optional<std::string> design_json_path;
};

/**
 * @brief Reflect-cpp projection for optional DeepLearning model/config path fields.
 */
struct DeepLearningPathHeader {
    std::optional<std::string> weights_path;
    std::optional<std::string> model_path;
    std::optional<std::string> model_spec_path;
    std::optional<std::string> config_path;
};

/**
 * @brief Ordered deduplicating list of normalized paths/patterns.
 */
struct OrderedPathList {
    std::vector<std::string> values;
    std::set<std::string> seen;

    void add(std::string path) {
        if (path.empty()) {
            return;
        }
        if (seen.insert(path).second) {
            values.push_back(std::move(path));
        }
    }
};

/**
 * @brief Substitute concrete ForEachKey bindings (e.g. ${item}) inside a single path string.
 */
[[nodiscard]] std::string applyBindingsToPath(
        std::string raw_path,
        std::map<std::string, std::string> const & bindings) {
    if (bindings.empty() || !detail::containsPlaceholder(raw_path)) {
        return raw_path;
    }

    std::size_t pos = 0;
    while ((pos = raw_path.find("${", pos)) != std::string::npos) {
        std::size_t const end_pos = raw_path.find('}', pos + 2);
        if (end_pos == std::string::npos) {
            break;
        }
        std::string const var_name = raw_path.substr(pos + 2, end_pos - pos - 2);
        if (auto const it = bindings.find(var_name); it != bindings.end()) {
            raw_path.replace(pos, end_pos - pos + 1, it->second);
            pos += it->second.size();
        } else {
            pos = end_pos + 1;
        }
    }
    return raw_path;
}

/**
 * @brief Record a discovered input or output path into concrete or dynamic_patterns buckets.
 */
void recordPath(
        std::string const & raw_path,
        std::string const & base_dir,
        std::map<std::string, std::string> const & loop_bindings,
        OrderedPathList & concrete_target,
        OrderedPathList & dynamic_patterns,
        bool & dynamic_io) {
    if (raw_path.empty()) {
        return;
    }

    std::string const expanded = applyBindingsToPath(raw_path, loop_bindings);
    if (detail::containsPlaceholder(expanded)) {
        dynamic_io = true;
        dynamic_patterns.add(detail::normalizeSlashes(expanded));
        return;
    }

    concrete_target.add(detail::resolveRelativePathIfConcrete(expanded, base_dir));
}

/**
 * @brief Collect input filepaths from a data[] array (expanding loops when possible).
 */
void collectDataArrayInputs(
        nlohmann::json const & resolved_config,
        std::string const & base_path,
        OrderedPathList & inputs,
        OrderedPathList & dynamic_patterns,
        bool & dynamic_io) {
    nlohmann::json data_array;
    if (resolved_config.is_array()) {
        data_array = resolved_config;
    } else if (resolved_config.is_object() && resolved_config.contains("data") && resolved_config["data"].is_array()) {
        data_array = resolved_config["data"];
        if (resolved_config.contains("loops") && !detail::jsonContainsPlaceholder(resolved_config["loops"])) {
            std::vector<std::string> loop_errors;
            auto expanded = expandDataArrayLoops(data_array, resolved_config["loops"], &loop_errors);
            if (loop_errors.empty()) {
                data_array = std::move(expanded);
            }
        }
    } else {
        return;
    }

    std::map<std::string, std::string> const no_bindings;
    for (auto const & item: data_array) {
        if (!item.is_object() || item.contains("transformations")) {
            continue;
        }
        auto const parsed = rfl::json::read<DataEntryPathHeader, rfl::DefaultIfMissing>(item.dump());
        if (!parsed) {
            continue;
        }
        std::string const fmt = parsed->format.value_or("");
        if (fmt == "derived" || fmt == "max_value") {
            continue;
        }
        if (parsed->filepath.has_value()) {
            recordPath(*parsed->filepath, base_path, no_bindings, inputs, dynamic_patterns, dynamic_io);
        }
    }
}

/**
 * @brief Collect inputs and outputs from commands[], expanding statically known ForEachKey arrays
 *        and marking dynamically generated I/O paths honestly.
 */
void collectCommandIO(
        nlohmann::json const & root_commands_array,
        std::string const & input_base_dir,
        std::string const & output_base_dir,
        OrderedPathList & inputs,
        OrderedPathList & outputs,
        OrderedPathList & dynamic_patterns,
        bool & dynamic_io) {
    struct Frame {
        nlohmann::json const * commands_array = nullptr;
        std::map<std::string, std::string> bindings;
    };

    std::vector<Frame> stack;
    stack.push_back(Frame{.commands_array = &root_commands_array, .bindings = {}});

    while (!stack.empty()) {
        Frame const frame = std::move(stack.back());
        stack.pop_back();

        if (!frame.commands_array->is_array()) {
            continue;
        }

        for (auto const & cmd: *frame.commands_array) {
            if (!cmd.is_object() ||
                !cmd.contains("command_name") ||
                !cmd["command_name"].is_string() ||
                !cmd.contains("parameters") ||
                !cmd["parameters"].is_object()) {
                continue;
            }

            std::string const cmd_name = cmd["command_name"].get<std::string>();
            auto const & params = cmd["parameters"];
            std::string const params_json = params.dump();

            if (cmd_name == "ForEachKey") {
                if (!params.contains("commands") || !params["commands"].is_array()) {
                    continue;
                }
                auto const & sub_commands = params["commands"];
                auto const parsed_fe =
                        rfl::json::read<commands::ForEachKeyParams, rfl::DefaultIfMissing>(params_json);

                bool const can_statically_expand =
                        parsed_fe &&
                        !parsed_fe->variable.empty() &&
                        !detail::containsPlaceholder(parsed_fe->variable) &&
                        !parsed_fe->items.empty() &&
                        std::ranges::none_of(parsed_fe->items, [](std::string const & item_val) {
                            return detail::containsPlaceholder(item_val);
                        });

                if (can_statically_expand) {
                    // Push in reverse so stack pops items in forward declaration order.
                    for (auto it = parsed_fe->items.rbegin(); it != parsed_fe->items.rend(); ++it) {
                        auto next_bindings = frame.bindings;
                        next_bindings[parsed_fe->variable] = *it;
                        stack.push_back(Frame{
                                .commands_array = &sub_commands,
                                .bindings = std::move(next_bindings)});
                    }
                } else {
                    // Dynamic or unbound ForEachKey: walk once without binding its loop variable
                    // so any templated I/O paths inside are recorded in dynamic_patterns + dynamic_io=true.
                    stack.push_back(Frame{
                            .commands_array = &sub_commands,
                            .bindings = frame.bindings});
                }
                continue;
            }

            if (cmd_name == "LoadData") {
                if (auto const parsed = rfl::json::read<commands::LoadDataParams, rfl::DefaultIfMissing>(params_json)) {
                    recordPath(parsed->filepath, input_base_dir, frame.bindings, inputs, dynamic_patterns, dynamic_io);
                }
                continue;
            }

            if (cmd_name == "SaveData") {
                if (auto const parsed = rfl::json::read<commands::SaveDataParams, rfl::DefaultIfMissing>(params_json)) {
                    recordPath(parsed->path, output_base_dir, frame.bindings, outputs, dynamic_patterns, dynamic_io);
                }
                continue;
            }

            if (cmd_name == "RunTransformsV2Pipeline" || cmd_name == "RunTransformsV2PipelineAtTime") {
                if (auto const parsed = rfl::json::read<V2PipelinePathHeader, rfl::DefaultIfMissing>(params_json);
                    parsed && parsed->pipeline_path.has_value()) {
                    recordPath(*parsed->pipeline_path, input_base_dir, frame.bindings, inputs, dynamic_patterns, dynamic_io);
                }
                continue;
            }

            if (cmd_name == "BuildTensorDesign") {
                if (auto const parsed = rfl::json::read<TensorDesignPathHeader, rfl::DefaultIfMissing>(params_json);
                    parsed && parsed->design_json_path.has_value()) {
                    recordPath(*parsed->design_json_path, input_base_dir, frame.bindings, inputs, dynamic_patterns, dynamic_io);
                }
                continue;
            }

            // Collect optional DeepLearning model weight / spec / config paths on any command that declares them.
            if (auto const dl_paths = rfl::json::read<DeepLearningPathHeader, rfl::DefaultIfMissing>(params_json)) {
                for (auto const * path_field:
                     {&dl_paths->weights_path, &dl_paths->model_path, &dl_paths->model_spec_path, &dl_paths->config_path}) {
                    if (path_field->has_value()) {
                        recordPath(**path_field, input_base_dir, frame.bindings, inputs, dynamic_patterns, dynamic_io);
                    }
                }
            }
        }
    }
}

/**
 * @brief Collect output filepaths from root saves[].
 */
void collectSavesOutputs(
        nlohmann::json const & resolved_config,
        std::string const & output_base_dir,
        OrderedPathList & outputs,
        OrderedPathList & dynamic_patterns,
        bool & dynamic_io) {
    if (!resolved_config.is_object() || !resolved_config.contains("saves") || !resolved_config["saves"].is_array()) {
        return;
    }

    std::map<std::string, std::string> const no_bindings;
    for (auto const & save_entry: resolved_config["saves"]) {
        if (!save_entry.is_object()) {
            continue;
        }
        if (auto const parsed = rfl::json::read<commands::SaveDataParams, rfl::DefaultIfMissing>(save_entry.dump())) {
            recordPath(parsed->path, output_base_dir, no_bindings, outputs, dynamic_patterns, dynamic_io);
        }
    }
}

}// namespace

PipelineIODescription describeJsonPipelineIO(
        nlohmann::json const & config,
        ValidatePipelineOptions const & options) {
    PipelineIODescription desc;

    auto validation = validateJsonPipeline(config, options);
    desc.m_valid = validation.m_valid;
    desc.m_schema_version = validation.m_schema_version;
    desc.m_missing_vars = std::move(validation.m_missing_vars);
    desc.m_errors = std::move(validation.m_errors);
    desc.m_warnings = std::move(validation.m_warnings);

    if (!config.is_object() && !config.is_array()) {
        return desc;
    }

    ResolvePipelineOptions resolve_opts;
    resolve_opts.m_cli_vars = options.m_cli_vars;
    resolve_opts.m_params_file_vars = options.m_params_file_vars;
    resolve_opts.m_output_dir = options.m_output_dir;
    resolve_opts.m_base_path = options.m_base_path;
    resolve_opts.m_allow_env_fallback = options.m_allow_env_fallback;
    resolve_opts.m_fail_on_missing_vars = false;

    auto const resolved = resolveJsonPipeline(config, resolve_opts);
    if (!resolved.m_success) {
        return desc;
    }

    nlohmann::json const & resolved_config = resolved.m_resolved_config;
    std::string const effective_output_base =
            (options.m_output_dir.has_value() && !options.m_output_dir->empty())
                    ? *options.m_output_dir
                    : options.m_base_path;

    OrderedPathList inputs;
    OrderedPathList outputs;
    OrderedPathList dynamic_patterns;

    collectDataArrayInputs(resolved_config, options.m_base_path, inputs, dynamic_patterns, desc.m_dynamic_io);

    if (resolved_config.is_object() && resolved_config.contains("commands") && resolved_config["commands"].is_array()) {
        collectCommandIO(
                resolved_config["commands"],
                options.m_base_path,
                effective_output_base,
                inputs,
                outputs,
                dynamic_patterns,
                desc.m_dynamic_io);
    }

    collectSavesOutputs(resolved_config, effective_output_base, outputs, dynamic_patterns, desc.m_dynamic_io);

    desc.m_inputs = std::move(inputs.values);
    desc.m_outputs = std::move(outputs.values);
    desc.m_dynamic_patterns = std::move(dynamic_patterns.values);
    return desc;
}

PipelineIODescription describeJsonPipelineIOFile(
        std::string const & json_filepath,
        ValidatePipelineOptions const & options) {
    PipelineIODescription desc;

    try {
        std::ifstream input(json_filepath);
        if (!input.is_open()) {
            desc.m_errors.push_back("Failed to open JSON file: " + json_filepath);
            desc.m_valid = false;
            return desc;
        }

        nlohmann::json config;
        input >> config;

        ValidatePipelineOptions effective_options = options;
        if (effective_options.m_base_path.empty()) {
            effective_options.m_base_path = std::filesystem::path(json_filepath).parent_path().string();
        }
        return describeJsonPipelineIO(config, effective_options);
    } catch (std::exception const & e) {
        desc.m_errors.push_back(
                std::string("Failed to parse JSON file '") + json_filepath + "': " + e.what());
        desc.m_valid = false;
        return desc;
    }
}

}// namespace Neuralyzer::DataManagerPipeline

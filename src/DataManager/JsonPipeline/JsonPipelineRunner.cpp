/**
 * @file JsonPipelineRunner.cpp
 * @brief Implementation of Qt-free DataManager JSON pipeline execution and variable resolution.
 */

#include "JsonPipelineRunner.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/register_core_commands.hpp"

#include "CoreUtilities/NeuralyzerVersion.hpp"
#include "DataManager.hpp"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Neuralyzer::DataManagerPipeline {

namespace {

/**
 * @brief Replace all backslashes with forward slashes for cross-platform JSON safety.
 */
[[nodiscard]] std::string normalizeSlashes(std::string value) {
    std::ranges::replace(value, '\\', '/');
    return value;
}

/**
 * @brief Check whether a path string is absolute on POSIX or Windows (including drive-letter paths).
 */
[[nodiscard]] bool isAbsoluteCrossPlatformPath(std::string_view const path) {
    if (path.empty()) {
        return false;
    }
    if (std::filesystem::path(path).is_absolute()) {
        return true;
    }
    return path.size() >= 3 &&
           std::isalpha(static_cast<unsigned char>(path[0])) != 0 &&
           path[1] == ':' &&
           (path[2] == '/' || path[2] == '\\');
}

/**
 * @brief Check whether @p s conforms strictly to the RFC 8259 JSON number grammar.
 *
 * Rejects leading zeros such as "0424", "007", or "-01" so digit-only identifiers remain strings.
 */
[[nodiscard]] bool isStrictRfc8259Number(std::string_view const s) {
    if (s.empty()) {
        return false;
    }
    std::size_t i = 0;
    if (s[i] == '-') {
        ++i;
    }
    if (i >= s.size() || std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
        return false;
    }
    if (s[i] == '0') {
        ++i;
        if (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            return false;
        }
    } else {
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            ++i;
        }
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        if (i >= s.size() || std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
            return false;
        }
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            ++i;
        }
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            ++i;
        }
        if (i >= s.size() || std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
            return false;
        }
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            ++i;
        }
    }
    return i == s.size();
}

/**
 * @brief Coerce a raw string variable value to a normalized typed JSON scalar (strict RFC 8259).
 */
[[nodiscard]] nlohmann::json coerceScalarFromString(std::string_view const raw) {
    std::string normalized = normalizeSlashes(std::string(raw));
    if (normalized == "true") {
        return true;
    }
    if (normalized == "false") {
        return false;
    }
    if (normalized == "null") {
        return nullptr;
    }
    if (isStrictRfc8259Number(normalized)) {
        auto parsed = nlohmann::json::parse(normalized, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_number()) {
            return parsed;
        }
    }
    return normalized;
}

/**
 * @brief Coerce a JSON variable value uniformly to a normalized typed JSON scalar.
 */
[[nodiscard]] std::optional<nlohmann::json> coerceScalarFromJson(
        nlohmann::json const & value,
        std::string const & key,
        std::string & error_message) {
    if (value.is_string()) {
        return coerceScalarFromString(value.get<std::string>());
    }
    if (value.is_number() || value.is_boolean() || value.is_null()) {
        return value;
    }
    error_message = "Variable '" + key + "' must have a scalar value (string, number, boolean, or null)";
    return std::nullopt;
}

/**
 * @brief Convert a coerced scalar variable to its string representation for interpolation inside a larger string.
 */
[[nodiscard]] std::string scalarToInterpolationString(nlohmann::json const & scalar) {
    if (scalar.is_string()) {
        return scalar.get<std::string>();
    }
    if (scalar.is_boolean()) {
        return scalar.get<bool>() ? "true" : "false";
    }
    if (scalar.is_null()) {
        return "null";
    }
    return scalar.dump();
}

struct ResolutionContext {
    std::map<std::string, nlohmann::json> const * active_vars = nullptr;
    std::set<std::string> const * scoped_runtime_vars = nullptr;
    bool allow_env_fallback = true;
    std::map<std::string, nlohmann::json> * used_env_vars = nullptr;
    std::set<std::string> * missing_vars = nullptr;
};

/**
 * @brief Look up a variable name across scoped runtime vars, explicit vars, and optional OS env.
 */
enum class LookupStatus {
    ScopedRuntime,
    Resolved,
    Missing
};

[[nodiscard]] LookupStatus lookupVariable(
        std::string const & name,
        ResolutionContext const & ctx,
        nlohmann::json & out_value) {
    if (ctx.scoped_runtime_vars != nullptr && ctx.scoped_runtime_vars->contains(name)) {
        return LookupStatus::ScopedRuntime;
    }
    if (ctx.active_vars != nullptr) {
        if (auto const it = ctx.active_vars->find(name); it != ctx.active_vars->end()) {
            out_value = it->second;
            return LookupStatus::Resolved;
        }
    }
    if (ctx.allow_env_fallback) {
        // NOLINTNEXTLINE(concurrency-mt-unsafe) -- single-threaded pipeline resolution
        if (char const * env_val = std::getenv(name.c_str()); env_val != nullptr) {
            out_value = coerceScalarFromString(env_val);
            if (ctx.used_env_vars != nullptr) {
                (*ctx.used_env_vars)[name] = out_value;
            }
            return LookupStatus::Resolved;
        }
    }
    return LookupStatus::Missing;
}

/**
 * @brief Substitute ${var} placeholders inside a single JSON string node (typed if standalone).
 */
void resolveStringNode(nlohmann::json & node, ResolutionContext const & ctx) {
    assert(node.is_string() && "resolveStringNode: node must be a JSON string");
    auto const & original = node.get_ref<std::string const &>();

    if (original.find("${") == std::string::npos) {
        return;
    }

    // Check for standalone "${var_name}" occupying the entire string value.
    if (original.size() >= 4 &&
        original.starts_with("${") &&
        original.back() == '}' &&
        original.find('}', 2) == original.size() - 1 &&
        original.find("${", 2) == std::string::npos) {
        std::string const var_name = original.substr(2, original.size() - 3);
        nlohmann::json resolved_val;
        switch (lookupVariable(var_name, ctx, resolved_val)) {
            case LookupStatus::ScopedRuntime:
                return;
            case LookupStatus::Resolved:
                node = std::move(resolved_val);
                return;
            case LookupStatus::Missing:
                ctx.missing_vars->insert(var_name);
                return;
        }
    }

    // Embedded or multi-placeholder string interpolation (always remains a JSON string).
    std::string result = original;
    std::size_t pos = 0;
    while ((pos = result.find("${", pos)) != std::string::npos) {
        std::size_t const end_pos = result.find('}', pos + 2);
        if (end_pos == std::string::npos) {
            break;
        }

        // If another "${" appears before the closing '}', treat the outer "${" as literal text.
        std::size_t const nested_open = result.find("${", pos + 2);
        if (nested_open != std::string::npos && nested_open < end_pos) {
            pos = nested_open;
            continue;
        }

        std::string const var_name = result.substr(pos + 2, end_pos - pos - 2);
        if (var_name.empty()) {
            pos = end_pos + 1;
            continue;
        }

        nlohmann::json resolved_val;
        switch (lookupVariable(var_name, ctx, resolved_val)) {
            case LookupStatus::ScopedRuntime:
                pos = end_pos + 1;
                break;
            case LookupStatus::Resolved: {
                std::string const replacement = scalarToInterpolationString(resolved_val);
                result.replace(pos, end_pos - pos + 1, replacement);
                pos += replacement.size();
                break;
            }
            case LookupStatus::Missing:
                ctx.missing_vars->insert(var_name);
                pos = end_pos + 1;
                break;
        }
    }

    node = std::move(result);
}

/**
 * @brief Iteratively resolve ${var} placeholders in all string values under @p root.
 */
void resolveJsonNode(nlohmann::json & root, ResolutionContext const & ctx) {
    std::vector<nlohmann::json *> stack;
    stack.push_back(&root);

    while (!stack.empty()) {
        nlohmann::json * current = stack.back();
        stack.pop_back();

        if (current->is_string()) {
            resolveStringNode(*current, ctx);
        } else if (current->is_array()) {
            for (auto & elem: *current) {
                stack.push_back(&elem);
            }
        } else if (current->is_object()) {
            for (auto & [key, value]: current->items()) {
                (void) key;
                stack.push_back(&value);
            }
        }
    }
}

/**
 * @brief Iteratively resolve a command descriptor tree, tracking nested ForEachKey scopes.
 */
void resolveCommandDescriptorNode(nlohmann::json & root_cmd, ResolutionContext const & root_ctx) {
    struct Frame {
        nlohmann::json * node = nullptr;
        std::set<std::string> scoped_vars;
    };

    std::set<std::string> initial_scope;
    if (root_ctx.scoped_runtime_vars != nullptr) {
        initial_scope = *root_ctx.scoped_runtime_vars;
    }

    std::vector<Frame> stack;
    stack.push_back(Frame{.node = &root_cmd, .scoped_vars = std::move(initial_scope)});

    while (!stack.empty()) {
        Frame const frame = std::move(stack.back());
        stack.pop_back();

        nlohmann::json & cmd_node = *frame.node;
        ResolutionContext ctx = root_ctx;
        ctx.scoped_runtime_vars = &frame.scoped_vars;

        if (!cmd_node.is_object()) {
            resolveJsonNode(cmd_node, ctx);
            continue;
        }

        // Resolve command_name first under the outer scope.
        if (cmd_node.contains("command_name")) {
            resolveJsonNode(cmd_node["command_name"], ctx);
        }

        bool const is_for_each =
                cmd_node.contains("command_name") &&
                cmd_node["command_name"].is_string() &&
                cmd_node["command_name"].get<std::string>() == "ForEachKey" &&
                cmd_node.contains("parameters") &&
                cmd_node["parameters"].is_object();

        if (!is_for_each) {
            for (auto & [key, value]: cmd_node.items()) {
                if (key == "command_name") {
                    continue;
                }
                resolveJsonNode(value, ctx);
            }
            continue;
        }

        // Resolve sibling fields on the ForEachKey descriptor outside "parameters".
        for (auto & [key, value]: cmd_node.items()) {
            if (key == "command_name" || key == "parameters") {
                continue;
            }
            resolveJsonNode(value, ctx);
        }

        auto & params = cmd_node["parameters"];
        // Resolve items and variable name in the outer scope.
        if (params.contains("items")) {
            resolveJsonNode(params["items"], ctx);
        }
        if (params.contains("variable")) {
            resolveJsonNode(params["variable"], ctx);
        }

        std::set<std::string> inner_scoped = frame.scoped_vars;
        if (params.contains("variable") && params["variable"].is_string()) {
            std::string const loop_var = params["variable"].get<std::string>();
            if (!loop_var.empty()) {
                inner_scoped.insert(loop_var);
            }
        }

        ResolutionContext inner_ctx = root_ctx;
        inner_ctx.scoped_runtime_vars = &inner_scoped;

        for (auto & [key, value]: params.items()) {
            if (key == "items" || key == "variable") {
                continue;
            }
            if (key == "commands" && value.is_array()) {
                for (auto & sub_cmd: value) {
                    stack.push_back(Frame{.node = &sub_cmd, .scoped_vars = inner_scoped});
                }
            } else {
                resolveJsonNode(value, inner_ctx);
            }
        }
    }
}

/**
 * @brief Resolve a V1 transformations object, respecting local metadata.variables at lower precedence.
 */
void resolveTransformationsNode(
        nlohmann::json & transform_node,
        ResolutionContext const & ctx,
        std::string & error_message) {
    if (!transform_node.is_object()) {
        resolveJsonNode(transform_node, ctx);
        return;
    }

    std::map<std::string, nlohmann::json> merged_local_vars;
    if (ctx.active_vars != nullptr) {
        merged_local_vars = *ctx.active_vars;
    }

    if (transform_node.contains("metadata") &&
        transform_node["metadata"].is_object() &&
        transform_node["metadata"].contains("variables") &&
        transform_node["metadata"]["variables"].is_object()) {
        for (auto const & [k, v]: transform_node["metadata"]["variables"].items()) {
            auto coerced = coerceScalarFromJson(v, k, error_message);
            if (!coerced.has_value()) {
                return;
            }
            // Root/params/CLI/output_dir variables take precedence over legacy metadata.variables.
            merged_local_vars.try_emplace(k, std::move(*coerced));
        }
    }

    ResolutionContext local_ctx = ctx;
    local_ctx.active_vars = &merged_local_vars;

    for (auto & [key, value]: transform_node.items()) {
        if (key == "metadata" && value.is_object()) {
            for (auto & [meta_key, meta_val]: value.items()) {
                if (meta_key == "variables") {
                    continue;
                }
                resolveJsonNode(meta_val, local_ctx);
            }
        } else {
            resolveJsonNode(value, local_ctx);
        }
    }
}

/**
 * @brief Resolve a relative path against @p base_dir if concrete (no "${" placeholder).
 */
[[nodiscard]] std::string resolveRelativePathIfConcrete(
        std::string const & raw_path,
        std::string const & base_dir) {
    if (raw_path.empty() || raw_path.find("${") != std::string::npos) {
        return raw_path;
    }
    std::string normalized_raw = normalizeSlashes(raw_path);
    if (isAbsoluteCrossPlatformPath(normalized_raw)) {
        return std::filesystem::path(normalized_raw).lexically_normal().generic_string();
    }
    if (base_dir.empty()) {
        return normalized_raw;
    }
    std::string const normalized_base = normalizeSlashes(base_dir);
    return (std::filesystem::path(normalized_base) / std::filesystem::path(normalized_raw))
            .lexically_normal()
            .generic_string();
}

/**
 * @brief Iteratively bake relative paths inside a commands array (including nested ForEachKey commands).
 */
void resolveCommandArrayPaths(
        nlohmann::json & root_commands_array,
        std::string const & input_base_dir,
        std::string const & save_base_dir) {
    std::vector<nlohmann::json *> stack;
    stack.push_back(&root_commands_array);

    while (!stack.empty()) {
        nlohmann::json * commands_array = stack.back();
        stack.pop_back();

        if (!commands_array->is_array()) {
            continue;
        }

        for (auto & cmd: *commands_array) {
            if (!cmd.is_object() ||
                !cmd.contains("command_name") ||
                !cmd["command_name"].is_string() ||
                !cmd.contains("parameters") ||
                !cmd["parameters"].is_object()) {
                continue;
            }

            std::string const name = cmd["command_name"].get<std::string>();
            auto & params = cmd["parameters"];

            if (name == "LoadData") {
                if (params.contains("filepath") && params["filepath"].is_string()) {
                    params["filepath"] = resolveRelativePathIfConcrete(
                            params["filepath"].get<std::string>(), input_base_dir);
                }
            } else if (name == "SaveData") {
                if (params.contains("path") && params["path"].is_string()) {
                    params["path"] = resolveRelativePathIfConcrete(
                            params["path"].get<std::string>(), save_base_dir);
                }
            } else if (name == "RunTransformsV2Pipeline" || name == "RunTransformsV2PipelineAtTime") {
                if (params.contains("pipeline_path") && params["pipeline_path"].is_string()) {
                    params["pipeline_path"] = resolveRelativePathIfConcrete(
                            params["pipeline_path"].get<std::string>(), input_base_dir);
                }
            } else if (name == "ForEachKey" && params.contains("commands") && params["commands"].is_array()) {
                stack.push_back(&params["commands"]);
            }
        }
    }
}

/**
 * @brief Bake relative paths across data[], commands[], and saves[] in a resolved pipeline config.
 */
void resolvePipelinePaths(
        nlohmann::json & config,
        std::string const & base_path,
        std::optional<std::string> const & output_dir) {
    std::string const effective_save_base =
            (output_dir.has_value() && !output_dir->empty()) ? *output_dir : base_path;

    auto resolve_data_array = [&](nlohmann::json & data_array) {
        if (!data_array.is_array()) {
            return;
        }
        for (auto & entry: data_array) {
            if (!entry.is_object() || entry.contains("transformations")) {
                continue;
            }
            if (entry.contains("format") && entry["format"].is_string() &&
                entry["format"].get<std::string>() == "derived") {
                continue;
            }
            if (entry.contains("filepath") && entry["filepath"].is_string()) {
                entry["filepath"] = resolveRelativePathIfConcrete(
                        entry["filepath"].get<std::string>(), base_path);
            }
        }
    };

    if (config.is_array()) {
        resolve_data_array(config);
        return;
    }

    if (!config.is_object()) {
        return;
    }

    if (config.contains("data")) {
        resolve_data_array(config["data"]);
    }
    if (config.contains("commands")) {
        resolveCommandArrayPaths(config["commands"], base_path, effective_save_base);
    }
    if (config.contains("saves") && config["saves"].is_array()) {
        for (auto & save_entry: config["saves"]) {
            if (save_entry.is_object() && save_entry.contains("path") && save_entry["path"].is_string()) {
                save_entry["path"] = resolveRelativePathIfConcrete(
                        save_entry["path"].get<std::string>(), effective_save_base);
            }
        }
    }
}

/**
 * @brief Format the current UTC wall-clock timestamp as ISO-8601 (YYYY-MM-DDTHH:MM:SSZ).
 */
[[nodiscard]] std::string currentUtcTimestampIso8601() {
    auto const now = std::chrono::system_clock::now();
    std::time_t const now_time = std::chrono::system_clock::to_time_t(now);
    std::tm utc_tm{};
#if defined(_WIN32)
    gmtime_s(&utc_tm, &now_time);
#else
    gmtime_r(&now_time, &utc_tm);
#endif
    std::array<char, 32> buffer{};
    std::size_t const written = std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ", &utc_tm);
    return {buffer.data(), written};
}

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
        throw std::invalid_argument("Pipeline config object must contain 'data', 'transformations', 'commands', or 'saves'");
    }

    nlohmann::json normalized = nlohmann::json::object();

    // Note: "variables" is intentionally NOT forwarded here because resolveJsonPipeline()
    // already performed single-pass upfront substitution across the entire config.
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

/**
 * @brief Construct a failed JsonPipelineResult.
 */
[[nodiscard]] JsonPipelineResult makeFailure(JsonPipelinePhase const phase, std::string message) {
    JsonPipelineResult result;
    result.m_success = false;
    result.m_failed_phase = phase;
    result.m_error_message = std::move(message);
    return result;
}

/**
 * @brief Resolve an output path against the pipeline config or output directory.
 */
[[nodiscard]] std::string resolveSavePath(std::string const & path, std::string const & base_path) {
    assert(!path.empty() && "resolveSavePath: path must not be empty");
    std::filesystem::path output_path(normalizeSlashes(path));
    if (!isAbsoluteCrossPlatformPath(output_path.generic_string()) && !base_path.empty()) {
        output_path = std::filesystem::path(normalizeSlashes(base_path)) / output_path;
    }
    return output_path.lexically_normal().string();
}

/**
 * @brief Create a non-owning shared pointer for command context wiring.
 */
[[nodiscard]] std::shared_ptr<DataManager> makeNonOwningDataManagerPtr(DataManager & data_manager) {
    return {&data_manager, [](DataManager *) {}};
}

/**
 * @brief Create the command runtime context for the active DataManager.
 */
[[nodiscard]] commands::CommandContext makeCommandContext(DataManager & data_manager) {
    commands::CommandContext context;
    context.data_manager = makeNonOwningDataManagerPtr(data_manager);
    return context;
}

/**
 * @brief Execute root-level command descriptors as a command sequence.
 */
[[nodiscard]] JsonPipelineResult executeCommands(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & base_path,
        bool const stop_on_error) {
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
            resolved_sequence, makeCommandContext(data_manager), stop_on_error);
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

/**
 * @brief Execute root-level SaveData descriptors.
 */
[[nodiscard]] JsonPipelineResult executeSaves(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & save_base_path,
        bool const stop_on_error) {
    JsonPipelineResult result;
    result.m_success = true;

    if (!config.is_object() || !config.contains("saves")) {
        return result;
    }

    if (!config["saves"].is_array()) {
        return makeFailure(JsonPipelinePhase::Save, "'saves' must be an array when present");
    }

    commands::register_core_commands();

    auto context = makeCommandContext(data_manager);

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

        auto const resolved_path = resolveSavePath(save_json["path"].get<std::string>(), save_base_path);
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

/**
 * @brief Internal pipeline execution entry point shared by runJsonPipeline() and runJsonPipelineFile().
 */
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
                options.m_stop_on_command_error);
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
                options.m_stop_on_save_error);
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

std::optional<nlohmann::json> loadParamsFile(
        std::string const & filepath,
        std::string * error_message) {
    assert(!filepath.empty() && "loadParamsFile: filepath must not be empty");

    std::ifstream input(filepath);
    if (!input.is_open()) {
        if (error_message != nullptr) {
            *error_message = "Failed to open params file: " + filepath;
        }
        return std::nullopt;
    }

    nlohmann::json parsed;
    try {
        input >> parsed;
    } catch (std::exception const & e) {
        if (error_message != nullptr) {
            *error_message = "Failed to parse params file '" + filepath + "': " + e.what();
        }
        return std::nullopt;
    }

    if (!parsed.is_object()) {
        if (error_message != nullptr) {
            *error_message = "Params file '" + filepath + "' must contain a top-level JSON object";
        }
        return std::nullopt;
    }

    for (auto const & [key, value]: parsed.items()) {
        if (!value.is_string() && !value.is_number() && !value.is_boolean() && !value.is_null()) {
            if (error_message != nullptr) {
                *error_message = "Params file '" + filepath + "' key '" + key +
                                 "' must have a scalar value (string, number, boolean, or null)";
            }
            return std::nullopt;
        }
    }

    return parsed;
}

ResolvedPipelineResult resolveJsonPipeline(
        nlohmann::json const & config,
        ResolvePipelineOptions const & options) {
    ResolvedPipelineResult result;

    // Non-object, non-array roots (e.g. scalar JSON) pass through unchanged so
    // normalizeForLegacyLoad() reports a Normalize-phase error consistently.
    if (!config.is_object() && !config.is_array()) {
        result.m_success = true;
        result.m_resolved_config = config;
        return result;
    }

    std::map<std::string, nlohmann::json> merged_vars;

    // Tier 2: template root "variables" (tier 1 is lazy std::getenv fallback during lookup)
    if (config.is_object() && config.contains("variables")) {
        if (!config["variables"].is_object()) {
            result.m_error_message = "'variables' must be an object when present";
            return result;
        }
        for (auto const & [key, value]: config["variables"].items()) {
            std::string err;
            auto coerced = coerceScalarFromJson(value, key, err);
            if (!coerced.has_value()) {
                result.m_error_message = std::move(err);
                return result;
            }
            merged_vars[key] = std::move(*coerced);
        }
    }

    // Tier 3: --params-file JSON object
    if (options.m_params_file_vars.has_value()) {
        auto const & pf = *options.m_params_file_vars;
        if (!pf.is_object()) {
            result.m_error_message = "'params_file' must be a JSON object";
            return result;
        }
        for (auto const & [key, value]: pf.items()) {
            std::string err;
            auto coerced = coerceScalarFromJson(value, key, err);
            if (!coerced.has_value()) {
                result.m_error_message = std::move(err);
                return result;
            }
            merged_vars[key] = std::move(*coerced);
        }
    }

    // Tier 4: CLI --var key=value overrides
    for (auto const & [key, raw_val]: options.m_cli_vars) {
        merged_vars[key] = coerceScalarFromString(raw_val);
    }

    // Tier 5: --output-dir (always string-typed path, highest precedence for ${output_dir})
    if (options.m_output_dir.has_value() && !options.m_output_dir->empty()) {
        merged_vars["output_dir"] = nlohmann::json(normalizeSlashes(*options.m_output_dir));
    }

    nlohmann::json resolved_config = config;
    std::set<std::string> const empty_scope;
    std::map<std::string, nlohmann::json> used_env_vars;
    std::set<std::string> missing_vars_set;

    ResolutionContext const root_ctx{
            .active_vars = &merged_vars,
            .scoped_runtime_vars = &empty_scope,
            .allow_env_fallback = options.m_allow_env_fallback,
            .used_env_vars = &used_env_vars,
            .missing_vars = &missing_vars_set};

    if (resolved_config.is_array()) {
        resolveJsonNode(resolved_config, root_ctx);
    } else if (resolved_config.is_object()) {
        std::string local_err;
        for (auto & [key, value]: resolved_config.items()) {
            if (key == "variables" || key == "provenance") {
                continue;
            }
            if (key == "transformations") {
                resolveTransformationsNode(value, root_ctx, local_err);
                if (!local_err.empty()) {
                    result.m_error_message = std::move(local_err);
                    return result;
                }
            } else if (key == "commands" && value.is_array()) {
                for (auto & cmd: value) {
                    resolveCommandDescriptorNode(cmd, root_ctx);
                }
            } else {
                resolveJsonNode(value, root_ctx);
            }
        }
    }

    // Merge lazily-used env vars into the final resolved variable map (lowest precedence).
    for (auto const & [k, v]: used_env_vars) {
        merged_vars.try_emplace(k, v);
    }

    // Record canonical merged variables on object-root configs for parity and inspection.
    if (resolved_config.is_object()) {
        if (!merged_vars.empty()) {
            nlohmann::json vars_obj = nlohmann::json::object();
            for (auto const & [k, v]: merged_vars) {
                vars_obj[k] = v;
            }
            resolved_config["variables"] = std::move(vars_obj);
        } else {
            resolved_config.erase("variables");
        }
    }

    // Bake relative input, sub-pipeline, and save paths into resolved_config so emitted JSON
    // is self-contained and directly re-runnable from any directory.
    resolvePipelinePaths(resolved_config, options.m_base_path, options.m_output_dir);

    result.m_resolved_config = std::move(resolved_config);
    result.m_resolved_vars = std::move(merged_vars);
    result.m_missing_vars.assign(missing_vars_set.begin(), missing_vars_set.end());

    if (options.m_fail_on_missing_vars && !result.m_missing_vars.empty()) {
        result.m_success = false;
        result.m_error_message = "Unresolved pipeline variable(s): ";
        for (std::size_t i = 0; i < result.m_missing_vars.size(); ++i) {
            if (i > 0) {
                result.m_error_message += ", ";
            }
            result.m_error_message += "${";
            result.m_error_message += result.m_missing_vars[i];
            result.m_error_message += "}";
        }
        return result;
    }

    result.m_success = true;
    return result;
}

nlohmann::json buildResolvedPipelineWithProvenance(
        nlohmann::json const & resolved_config,
        std::string const & source_template) {
    nlohmann::json with_provenance = resolved_config;
    if (!with_provenance.is_object()) {
        return with_provenance;
    }

    nlohmann::json provenance = {
            {"neuralyzer_version", std::string(Neuralyzer::version())},
            {"git_sha", std::string(Neuralyzer::gitSha())},
            {"timestamp_utc", currentUtcTimestampIso8601()}};
    if (!source_template.empty()) {
        provenance["source_template"] = normalizeSlashes(source_template);
    }

    with_provenance["provenance"] = std::move(provenance);
    return with_provenance;
}

bool writeResolvedPipelineJson(
        nlohmann::json const & resolved_config,
        std::filesystem::path const & output_path,
        std::string const & source_template,
        std::string * error_message) {
    assert(!output_path.empty() && "writeResolvedPipelineJson: output_path must not be empty");
    std::string const output_path_str = output_path.string();

    try {
        if (output_path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(output_path.parent_path(), ec);
            if (ec) {
                if (error_message != nullptr) {
                    *error_message = "Failed to create directory for resolved pipeline JSON '" +
                                     output_path_str + "': " + ec.message();
                }
                return false;
            }
        }

        auto const payload = buildResolvedPipelineWithProvenance(resolved_config, source_template);
        std::ofstream output(output_path);
        if (!output.is_open()) {
            if (error_message != nullptr) {
                *error_message = "Failed to open resolved pipeline JSON for writing: " + output_path_str;
            }
            return false;
        }
        output << payload.dump(2) << '\n';
        if (!output.good()) {
            if (error_message != nullptr) {
                *error_message = "Failed while writing resolved pipeline JSON: " + output_path_str;
            }
            return false;
        }
        return true;
    } catch (std::exception const & e) {
        if (error_message != nullptr) {
            *error_message = "Error writing resolved pipeline JSON '" + output_path_str + "': " + e.what();
        }
        return false;
    }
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

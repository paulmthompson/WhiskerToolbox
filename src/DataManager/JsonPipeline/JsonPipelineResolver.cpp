/**
 * @file JsonPipelineResolver.cpp
 * @brief Upfront variable substitution, path baking, params-file loading, and provenance attachment.
 */

#include "JsonPipelineInternal.hpp"
#include "JsonPipelineRunner.hpp"

#include "CoreUtilities/NeuralyzerVersion.hpp"
#include "CoreUtilities/json_helpers.hpp"

#include "nlohmann/json.hpp"

#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <ctime>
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
 * @brief Coerce a raw string variable value to a normalized typed JSON scalar (strict RFC 8259).
 */
[[nodiscard]] nlohmann::json coerceScalarFromString(std::string_view const raw) {
    std::string normalized = detail::normalizeSlashes(std::string(raw));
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

    if (!detail::containsPlaceholder(original)) {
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

        for (auto & [key, value]: cmd_node.items()) {
            if (key == "command_name" || key == "parameters") {
                continue;
            }
            resolveJsonNode(value, ctx);
        }

        auto & params = cmd_node["parameters"];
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
                entry["filepath"] = detail::resolveRelativePathIfConcrete(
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
        detail::walkCommandArray(
                config["commands"],
                [&](std::string const & name, nlohmann::json & params, std::string const & /*label*/) {
                    if (name == "LoadData" && params.contains("filepath") && params["filepath"].is_string()) {
                        params["filepath"] = detail::resolveRelativePathIfConcrete(
                                params["filepath"].get<std::string>(), base_path);
                    } else if (name == "SaveData" && params.contains("path") && params["path"].is_string()) {
                        params["path"] = detail::resolveRelativePathIfConcrete(
                                params["path"].get<std::string>(), effective_save_base);
                    } else if ((name == "RunTransformsV2Pipeline" || name == "RunTransformsV2PipelineAtTime") &&
                               params.contains("pipeline_path") && params["pipeline_path"].is_string()) {
                        params["pipeline_path"] = detail::resolveRelativePathIfConcrete(
                                params["pipeline_path"].get<std::string>(), base_path);
                    } else if (name == "BuildTensorDesign" &&
                               params.contains("design_json_path") && params["design_json_path"].is_string()) {
                        params["design_json_path"] = detail::resolveRelativePathIfConcrete(
                                params["design_json_path"].get<std::string>(), base_path);
                    }
                });
    }
    if (config.contains("saves") && config["saves"].is_array()) {
        for (auto & save_entry: config["saves"]) {
            if (save_entry.is_object() && save_entry.contains("path") && save_entry["path"].is_string()) {
                save_entry["path"] = detail::resolveRelativePathIfConcrete(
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

}// namespace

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
        merged_vars["output_dir"] = nlohmann::json(detail::normalizeSlashes(*options.m_output_dir));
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

    for (auto const & [k, v]: used_env_vars) {
        merged_vars.try_emplace(k, v);
    }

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

    resolvePipelinePaths(resolved_config, options.m_base_path, options.m_output_dir);

    result.m_resolved_config = std::move(resolved_config);
    result.m_resolved_vars = std::move(merged_vars);
    result.m_missing_vars.assign(missing_vars_set.begin(), missing_vars_set.end());

    if (options.m_fail_on_missing_vars && !result.m_missing_vars.empty()) {
        result.m_success = false;
        result.m_error_message = detail::formatMissingVarsMessage(result.m_missing_vars);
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
        provenance["source_template"] = detail::normalizeSlashes(source_template);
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

}// namespace Neuralyzer::DataManagerPipeline

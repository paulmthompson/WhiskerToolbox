/**
 * @file JsonPipelineInternal.hpp
 * @brief Internal shared utilities for JsonPipelineResolver, JsonPipelineValidator, and JsonPipelineRunner.
 */

#ifndef JSON_PIPELINE_INTERNAL_HPP
#define JSON_PIPELINE_INTERNAL_HPP

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Neuralyzer::DataManagerPipeline::detail {

/**
 * @brief Replace all backslashes with forward slashes for cross-platform JSON safety.
 */
[[nodiscard]] inline std::string normalizeSlashes(std::string value) {
    std::ranges::replace(value, '\\', '/');
    return value;
}

/**
 * @brief Check whether a path string is absolute on POSIX or Windows (including drive-letter paths).
 */
[[nodiscard]] inline bool isAbsoluteCrossPlatformPath(std::string_view const path) {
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
 * @brief Check whether a string contains a "${" variable placeholder.
 */
[[nodiscard]] inline bool containsPlaceholder(std::string_view const s) {
    return s.find("${") != std::string_view::npos;
}

/**
 * @brief Iteratively check whether any string value in @p root contains a "${" placeholder.
 */
[[nodiscard]] inline bool jsonContainsPlaceholder(nlohmann::json const & root) {
    std::vector<nlohmann::json const *> stack;
    stack.push_back(&root);
    while (!stack.empty()) {
        nlohmann::json const * cur = stack.back();
        stack.pop_back();
        if (cur->is_string()) {
            if (containsPlaceholder(cur->get_ref<std::string const &>())) {
                return true;
            }
        } else if (cur->is_array()) {
            for (auto const & elem: *cur) {
                stack.push_back(&elem);
            }
        } else if (cur->is_object()) {
            for (auto const & [k, v]: cur->items()) {
                (void) k;
                stack.push_back(&v);
            }
        }
    }
    return false;
}

/**
 * @brief Resolve a relative path against @p base_dir if concrete (no "${" placeholder).
 */
[[nodiscard]] inline std::string resolveRelativePathIfConcrete(
        std::string const & raw_path,
        std::string const & base_dir) {
    if (raw_path.empty() || containsPlaceholder(raw_path)) {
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
 * @brief Format a sorted list of unresolved variable names into a standard diagnostic string.
 */
[[nodiscard]] inline std::string formatMissingVarsMessage(std::vector<std::string> const & missing_vars) {
    std::string msg = "Unresolved pipeline variable(s): ";
    for (std::size_t i = 0; i < missing_vars.size(); ++i) {
        if (i > 0) {
            msg += ", ";
        }
        msg += "${";
        msg += missing_vars[i];
        msg += "}";
    }
    return msg;
}

/**
 * @brief Iteratively walk a commands[] array and nested ForEachKey.parameters.commands arrays.
 *
 * Calls @p visitor(cmd_name, params_obj, label) for each well-formed command object.
 */
template<typename JsonType, typename Visitor>
void walkCommandArray(JsonType & root_commands_array, Visitor && visitor) {
    static_assert(std::is_same_v<std::remove_const_t<JsonType>, nlohmann::json>,
                  "walkCommandArray expects nlohmann::json or nlohmann::json const");

    struct Frame {
        JsonType * commands_array = nullptr;
        std::string prefix;
    };

    std::vector<Frame> stack;
    stack.push_back(Frame{.commands_array = &root_commands_array, .prefix = "commands"});

    while (!stack.empty()) {
        Frame const frame = std::move(stack.back());
        stack.pop_back();

        if (!frame.commands_array->is_array()) {
            continue;
        }

        for (std::size_t i = 0; i < frame.commands_array->size(); ++i) {
            auto & cmd = (*frame.commands_array)[i];
            if (!cmd.is_object() ||
                !cmd.contains("command_name") ||
                !cmd["command_name"].is_string() ||
                !cmd.contains("parameters") ||
                !cmd["parameters"].is_object()) {
                continue;
            }

            std::string const cmd_name = cmd["command_name"].template get<std::string>();
            std::string const label =
                    frame.prefix + "[" + std::to_string(i) + "] ('" + cmd_name + "')";
            auto & params = cmd["parameters"];

            visitor(cmd_name, params, label);

            if (cmd_name == "ForEachKey" && params.contains("commands") && params["commands"].is_array()) {
                stack.push_back(Frame{
                        .commands_array = &params["commands"],
                        .prefix = label + ".commands"});
            }
        }
    }
}

/**
 * @brief Validate pipeline root shape, schema_version range, and schema_version >= 2 strict key sets.
 */
void validateSchemaHeaderAndKeys(
        nlohmann::json const & config,
        int & out_schema_version,
        std::vector<std::string> & errors);

}// namespace Neuralyzer::DataManagerPipeline::detail

#endif// JSON_PIPELINE_INTERNAL_HPP

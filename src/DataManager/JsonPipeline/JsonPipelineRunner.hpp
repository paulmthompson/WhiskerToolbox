/**
 * @file JsonPipelineRunner.hpp
 * @brief Qt-free entry points for running DataManager JSON pipeline configs.
 */

#ifndef JSON_PIPELINE_RUNNER_HPP
#define JSON_PIPELINE_RUNNER_HPP

#include "DataManagerTypes.hpp"

#include "nlohmann/json.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::DataManagerPipeline {

/**
 * @brief Pipeline phase identifiers used for structured failure reporting.
 */
enum class JsonPipelinePhase {
    None,
    Parse,
    Resolve,
    Normalize,
    LoadAndTransform,
    Command,
    Save
};

/**
 * @brief Options controlling upfront variable and path resolution for a JSON pipeline.
 */
struct ResolvePipelineOptions {
    std::map<std::string, std::string> m_cli_vars;   ///< CLI --var key=value overrides.
    std::optional<nlohmann::json> m_params_file_vars;///< Optional flat key->scalar JSON object from --params-file.
    std::optional<std::string> m_output_dir;         ///< Optional output directory (overrides ${output_dir} and resolves relative saves[].path).
    std::string m_base_path;                         ///< Config directory for resolving relative input and sub-pipeline paths.
    bool m_allow_env_fallback = true;                ///< Fall back to OS environment variables at lowest precedence.
    bool m_fail_on_missing_vars = true;              ///< Fail when non-scoped ${var} placeholders remain unresolved.
};

/**
 * @brief Result of upfront JSON pipeline variable and path resolution.
 */
struct ResolvedPipelineResult {
    bool m_success = false;                               ///< True when resolution succeeds (and no missing vars if strict).
    std::string m_error_message;                          ///< Human-readable failure message.
    nlohmann::json m_resolved_config;                     ///< Resolved JSON config ready for execution or emission.
    std::map<std::string, nlohmann::json> m_resolved_vars;///< Final merged variables after coercion and normalization.
    std::vector<std::string> m_missing_vars;              ///< Sorted, deduplicated unresolved non-scoped variable names.
};

/**
 * @brief Options controlling JSON pipeline execution.
 */
struct JsonPipelineOptions {
    bool m_run_load_and_transform_phase = true;          ///< Execute legacy load/transform processing.
    bool m_run_command_phase = true;                     ///< Execute root-level command sequences.
    bool m_stop_on_command_error = true;                 ///< Stop on the first failed root command.
    bool m_run_save_phase = true;                        ///< Execute root-level saves after loading/transforms.
    bool m_stop_on_save_error = true;                    ///< Stop on the first failed save command.
    std::map<std::string, std::string> m_cli_vars;       ///< CLI --var key=value overrides.
    std::optional<nlohmann::json> m_params_file_vars;    ///< Optional flat key->scalar JSON object from --params-file.
    std::optional<std::string> m_output_dir;             ///< Optional output directory (overrides ${output_dir} and resolves relative saves[].path).
    bool m_allow_env_fallback = true;                    ///< Fall back to OS environment variables at lowest precedence.
    bool m_fail_on_missing_vars = true;                  ///< Fail in Resolve phase when non-scoped ${var} placeholders remain unresolved.
    std::optional<std::string> m_emit_resolved_json_path;///< Optional destination path to emit resolved pipeline JSON with provenance.
};

/**
 * @brief Result from running a JSON DataManager pipeline.
 */
struct JsonPipelineResult {
    bool m_success = false;                                    ///< True when all enabled phases complete.
    JsonPipelinePhase m_failed_phase = JsonPipelinePhase::None;///< Phase where execution failed.
    std::string m_error_message;                               ///< Human-readable failure message.
    std::vector<DataInfo> m_loaded_data;                       ///< Data reported by the load/transform phase.
    std::vector<std::string> m_command_affected_keys;          ///< Keys reported by the command phase.
    int m_failed_command_index = -1;                           ///< Failed command index, or -1 if none.
    std::vector<std::string> m_saved_paths;                    ///< Output paths successfully saved.
    std::vector<std::string> m_missing_vars;                   ///< Unresolved non-scoped variables detected during resolution.
};

/**
 * @brief Convert a pipeline phase to a stable diagnostic string.
 * @param phase Phase enum value to stringify.
 * @return String representation suitable for logs and error messages.
 * @post Return value is never empty.
 */
[[nodiscard]] std::string phaseToString(JsonPipelinePhase phase);

/**
 * @brief Load and validate a flat key-to-scalar JSON parameters file (--params-file).
 * @param filepath Path to a readable JSON file containing a flat object of scalar values.
 * @param error_message Optional output receiving a diagnostic message on failure.
 * @return Parsed JSON object on success, or std::nullopt on I/O, parse, or schema error.
 * @pre filepath must not be empty.
 */
[[nodiscard]] std::optional<nlohmann::json> loadParamsFile(
        std::string const & filepath,
        std::string * error_message = nullptr);

/**
 * @brief Resolve variables and relative paths across an entire JSON pipeline config.
 *
 * Precedence order (lowest to highest):
 *   1. OS environment variables (when @c m_allow_env_fallback is true)
 *   2. Template root @c "variables"
 *   3. @c m_params_file_vars
 *   4. @c m_cli_vars
 *   5. @c m_output_dir (binds @c ${output_dir} and sets default base dir for relative @c saves[].path)
 *
 * Performs strict RFC 8259 typed substitution for standalone @c "${var}" string values,
 * normalizes backslashes to forward slashes in resolved string values, preserves
 * @c ForEachKey scoped loop variables, and resolves relative input/sub-pipeline/save paths.
 *
 * @param config Parsed pipeline config (object root or legacy array root).
 * @param options Resolution options.
 * @return Structured resolution result containing the resolved config, variables, and missing variables.
 */
[[nodiscard]] ResolvedPipelineResult resolveJsonPipeline(
        nlohmann::json const & config,
        ResolvePipelineOptions const & options = {});

/**
 * @brief Attach build and execution provenance metadata to a resolved pipeline config.
 * @param resolved_config Resolved pipeline JSON config.
 * @param source_template Optional source template path recorded in provenance.
 * @return Copy of @p resolved_config with a top-level @c "provenance" object when @p resolved_config is an object.
 */
[[nodiscard]] nlohmann::json buildResolvedPipelineWithProvenance(
        nlohmann::json const & resolved_config,
        std::string const & source_template = {});

/**
 * @brief Write a resolved pipeline config (with provenance metadata) to disk.
 * @param resolved_config Resolved pipeline JSON config.
 * @param output_path Destination JSON file path (parent directories created if needed).
 * @param source_template Optional source template path recorded in provenance.
 * @param error_message Optional output receiving a diagnostic message on failure.
 * @return True if the file was written successfully, false otherwise.
 * @pre output_path must not be empty.
 */
[[nodiscard]] bool writeResolvedPipelineJson(
        nlohmann::json const & resolved_config,
        std::filesystem::path const & output_path,
        std::string const & source_template = {},
        std::string * error_message = nullptr);

/**
 * @brief Run a DataManager JSON pipeline from an already parsed config.
 * @param data_manager DataManager instance to mutate.
 * @param config Parsed JSON config in legacy array form or object-root form.
 * @param base_path Directory used by existing relative-path loader semantics.
 * @param options Execution options.
 * @return Structured success/failure result.
 * @pre The DataManager object must remain valid for the duration of the call.
 * @post On success, all enabled phases have completed.
 * @note Not thread-safe — caller must synchronize if accessing DataManager from multiple threads.
 */
[[nodiscard]] JsonPipelineResult runJsonPipeline(
        DataManager & data_manager,
        nlohmann::json const & config,
        std::string const & base_path,
        JsonPipelineOptions const & options = {});

/**
 * @brief Run a DataManager JSON pipeline from a config file.
 * @param data_manager DataManager instance to mutate.
 * @param json_filepath Path to a readable JSON configuration file.
 * @param options Execution options.
 * @return Structured success/failure result.
 * @pre The DataManager object must remain valid for the duration of the call.
 * @pre json_filepath must name a readable JSON file.
 * @post On success, all enabled phases have completed.
 * @note Not thread-safe — caller must synchronize if accessing DataManager from multiple threads.
 */
[[nodiscard]] JsonPipelineResult runJsonPipelineFile(
        DataManager & data_manager,
        std::string const & json_filepath,
        JsonPipelineOptions const & options = {});

}// namespace Neuralyzer::DataManagerPipeline

#endif// JSON_PIPELINE_RUNNER_HPP

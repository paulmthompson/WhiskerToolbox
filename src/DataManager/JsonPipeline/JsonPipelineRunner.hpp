/**
 * @file JsonPipelineRunner.hpp
 * @brief Qt-free entry points for resolving, validating, describing, and running JSON pipeline configs.
 *
 * Orchestrates multi-stage JSON pipeline execution (`Resolve`, `Normalize`, `LoadAndTransform`,
 * `Command`, and `Save`) against a `DataManager` instance alongside zero-I/O static schema
 * validation and static input/output manifest introspection.
 *
 * @note Owns pipeline-level JSON resolution, validation, and phased execution facades; container
 *       residency lives in `DataManager` and format loading lives in format-plugin registries.
 */

#ifndef JSON_PIPELINE_RUNNER_HPP
#define JSON_PIPELINE_RUNNER_HPP

#include "DataManagerTypes.hpp"

#include "nlohmann/json.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class DataManager;

namespace commands {
class ICommandObserver;
}// namespace commands

namespace Neuralyzer::DataManagerPipeline {

/// @brief Latest supported JSON pipeline schema version.
inline constexpr int kCurrentSchemaVersion = 2;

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
    bool m_run_load_and_transform_phase = true;               ///< Execute legacy load/transform processing.
    bool m_run_command_phase = true;                          ///< Execute root-level command sequences.
    bool m_stop_on_command_error = true;                      ///< Stop on the first failed root command.
    bool m_run_save_phase = true;                             ///< Execute root-level saves after loading/transforms.
    bool m_stop_on_save_error = true;                         ///< Stop on the first failed save command.
    std::map<std::string, std::string> m_cli_vars;            ///< CLI --var key=value overrides.
    std::optional<nlohmann::json> m_params_file_vars;         ///< Optional flat key->scalar JSON object from --params-file.
    std::optional<std::string> m_output_dir;                  ///< Optional output directory (overrides ${output_dir} and resolves relative saves[].path).
    bool m_allow_env_fallback = true;                         ///< Fall back to OS environment variables at lowest precedence.
    bool m_fail_on_missing_vars = true;                       ///< Fail in Resolve phase when non-scoped ${var} placeholders remain unresolved.
    std::optional<std::string> m_emit_resolved_json_path;     ///< Optional destination path to emit resolved pipeline JSON with provenance.
    commands::ICommandObserver * m_command_observer = nullptr;///< Optional non-owning command lifecycle observer forwarded to command and save phases.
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
 * @brief Result of validating a sub-pipeline JSON file or inline payload.
 */
struct SubPipelineValidationResult {
    bool m_valid = false;                    ///< Fail-closed default; true when sub-pipeline loaded and passed type-chain checks.
    std::vector<std::string> m_errors;       ///< Diagnostic errors reported during sub-pipeline validation.
    std::optional<DM_DataType> m_output_type;///< Resolved output container data type when determinable.
};

/**
 * @brief Callback type for validating a sub-pipeline JSON file given an optional input type.
 */
using TransformsV2SubPipelineValidator = std::function<SubPipelineValidationResult(
        std::string const & pipeline_path,
        std::optional<DM_DataType> input_type)>;

/**
 * @brief Callback type for validating an inline sub-pipeline JSON string without file I/O.
 */
using TransformsV2InlineSubPipelineValidator = std::function<SubPipelineValidationResult(
        std::string const & pipeline_json,
        std::optional<DM_DataType> input_type)>;

/**
 * @brief Options controlling zero-I/O static validation of a JSON pipeline.
 */
struct ValidatePipelineOptions {
    std::map<std::string, std::string> m_cli_vars;   ///< CLI --var key=value overrides.
    std::optional<nlohmann::json> m_params_file_vars;///< Optional flat key->scalar JSON object from --params-file.
    std::optional<std::string> m_output_dir;         ///< Optional output directory override.
    std::string m_base_path;                         ///< Config directory for resolving relative paths.
    bool m_allow_env_fallback = true;                ///< Fall back to OS environment variables at lowest precedence.
    bool m_allow_unbound_vars = false;               ///< Collect unresolved ${var} names without failing validation.
};

/**
 * @brief Result of static zero-I/O validation of a JSON DataManager pipeline.
 */
struct PipelineValidationResult {
    bool m_valid = false;                   ///< True when no errors were found.
    int m_schema_version = 1;               ///< Effective pipeline schema version (1 if absent).
    std::vector<std::string> m_errors;      ///< Blocking validation errors.
    std::vector<std::string> m_warnings;    ///< Non-blocking validation warnings.
    std::vector<std::string> m_missing_vars;///< Sorted, deduplicated unresolved non-scoped variable names.
};

/**
 * @brief Machine-readable static I/O manifest for a DataManager JSON pipeline.
 */
struct PipelineIODescription {
    bool m_valid = false;                       ///< True when static validation passed.
    int m_schema_version = 1;                   ///< Effective pipeline schema version (1 if absent).
    std::vector<std::string> m_inputs;          ///< Deduplicated, normalized POSIX input file and sub-pipeline paths.
    std::vector<std::string> m_outputs;         ///< Deduplicated, normalized POSIX output file paths.
    std::vector<std::string> m_missing_vars;    ///< Sorted, deduplicated unresolved non-scoped variable names.
    bool m_dynamic_io = false;                  ///< True when ForEachKey or unresolved placeholders produce dynamic I/O paths.
    std::vector<std::string> m_dynamic_patterns;///< Deduplicated template path patterns that could not be statically expanded.
    std::vector<std::string> m_errors;          ///< Blocking validation errors.
    std::vector<std::string> m_warnings;        ///< Non-blocking validation warnings.
};

/**
 * @brief Register a TransformsV2 sub-pipeline validator callback for deep validation.
 * @param validator Callback invoked for RunTransformsV2Pipeline / RunTransformsV2PipelineAtTime commands,
 *        or empty function to clear.
 */
void setTransformsV2SubPipelineValidator(TransformsV2SubPipelineValidator validator);

/**
 * @brief Register an inline TransformsV2 sub-pipeline JSON validator callback for zero-I/O deep validation.
 * @param validator Callback invoked for `inline_pipeline` objects on RunTransformsV2Pipeline*,
 *        or empty function to clear.
 */
void setTransformsV2InlineSubPipelineValidator(TransformsV2InlineSubPipelineValidator validator);

/**
 * @brief Route diagnostic logging (spdlog) to stderr so stdout remains clean for machine-readable JSON output.
 */
void routeDiagnosticsToStderr();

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

/**
 * @brief Perform zero-I/O static validation of a parsed DataManager JSON pipeline config.
 *
 * Checks schema_version strictness (v2 rejects unknown top-level and saves[] keys),
 * variable resolution, clocks[], loops/data[] formats and loader configs, V1 transformations,
 * commands[] (including deep TransformsV2 sub-pipeline validation when registered), and saves[].
 *
 * @param config Parsed JSON config in legacy array form or object-root form.
 * @param options Validation options.
 * @return Structured validation result with errors, warnings, and missing variables.
 */
[[nodiscard]] PipelineValidationResult validateJsonPipeline(
        nlohmann::json const & config,
        ValidatePipelineOptions const & options = {});

/**
 * @brief Perform zero-I/O static validation of a DataManager JSON pipeline config file.
 * @param json_filepath Path to a readable JSON configuration file.
 * @param options Validation options (m_base_path defaults to parent directory of @p json_filepath if empty).
 * @return Structured validation result with errors, warnings, and missing variables.
 */
[[nodiscard]] PipelineValidationResult validateJsonPipelineFile(
        std::string const & json_filepath,
        ValidatePipelineOptions const & options = {});

/**
 * @brief Introspect all static inputs, sub-pipelines, outputs, and dynamic I/O patterns of a JSON pipeline.
 *
 * Reuses resolveJsonPipeline() and validateJsonPipeline() with zero file I/O (other than reading
 * referenced sub-pipeline JSON files during validation). Expands data[] loops and statically known
 * ForEachKey arrays; sets m_dynamic_io = true and populates m_dynamic_patterns for any I/O path
 * containing unresolved placeholders or generated from runtime-discovered keys.
 *
 * @param config Parsed JSON config in legacy array form or object-root form.
 * @param options Variable overrides, base path, output_dir, and unbound-var policy.
 * @return Structured I/O manifest alongside validation status and diagnostics.
 */
[[nodiscard]] PipelineIODescription describeJsonPipelineIO(
        nlohmann::json const & config,
        ValidatePipelineOptions const & options = {});

/**
 * @brief Introspect all static inputs, sub-pipelines, and outputs of a JSON pipeline file.
 * @param json_filepath Path to a readable JSON configuration file.
 * @param options Variable overrides, base path (defaults to parent directory of @p json_filepath),
 *        output_dir, and unbound-var policy.
 * @return Structured I/O manifest alongside validation status and diagnostics.
 */
[[nodiscard]] PipelineIODescription describeJsonPipelineIOFile(
        std::string const & json_filepath,
        ValidatePipelineOptions const & options = {});

}// namespace Neuralyzer::DataManagerPipeline

#endif// JSON_PIPELINE_RUNNER_HPP

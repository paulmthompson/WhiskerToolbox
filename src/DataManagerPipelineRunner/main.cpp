/**
 * @file main.cpp
 * @brief Headless executable for running DataManager JSON pipeline configs.
 */

#include "Commands/register_core_commands.hpp"
#include "CoreUtilities/NeuralyzerVersion.hpp"
#include "DataManager.hpp"
#include "DataManager/IO/JsonConfigLoading.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "DeepLearning/register_deeplearning_commands.hpp"
#include "Diagnostics/register_diagnostics_commands.hpp"
#include "JsonPipeline/JsonPipelineRunner.hpp"
#include "JsonPythonEnvironment.hpp"
#include "PythonEngine.hpp"
#include "TensorDesign/register_tensordesign_commands.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include "IO/core/LoaderRegistry.hpp"

#ifdef ENABLE_SPIKE2_SONPY
#include "IO/formats/Spike2/Spike2PythonFormatLoader.hpp"
#endif

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

#if defined(__linux__)
// Keep ASan compatible with CUDA Unified Virtual Memory (protect_shadow_gap=0)
// and suppress intentional process-lifetime CPython/pybind11/libcuda allocations
// (detect_leaks=0) when running DataManagerPipelineRunner under AddressSanitizer.
extern "C" __attribute__((visibility("default"), used)) char const *
__asan_default_options() {// NOLINT(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
    return "protect_shadow_gap=0:detect_leaks=0";
}
#endif

namespace {

/**
 * @brief Parsed command-line arguments for the pipeline runner.
 */
struct CliParseResult {
    bool m_valid = false;                                          ///< True when arguments are valid.
    bool m_show_help = false;                                      ///< True when usage should be printed.
    bool m_show_version = false;                                   ///< True when version metadata should be printed.
    bool m_validate_only = false;                                  ///< True when --validate zero-I/O check is requested.
    bool m_describe_io = false;                                    ///< True when --describe-io manifest is requested.
    bool m_dry_run = false;                                        ///< True when --dry-run (or --dry-run --json) is requested.
    bool m_json_output = false;                                    ///< True when structured JSON output is requested.
    bool m_emit_resolved_json = false;                             ///< True when resolved pipeline JSON should be emitted.
    std::string m_error;                                           ///< Error message when parsing fails.
    std::string m_config_path;                                     ///< Pipeline JSON config path.
    std::string m_params_file_path;                                ///< Optional --params-file JSON path.
    std::string m_emit_resolved_json_path;                         ///< Optional explicit output path for --emit-resolved-json.
    Neuralyzer::DataManagerPipeline::JsonPipelineOptions m_options;///< Runner options.
};

/**
 * @brief Print command-line usage.
 * @param executable_name Name used to invoke the executable.
 * @post Usage text is written to stdout.
 */
void printUsage(std::string_view const executable_name) {
    std::cout << "Usage: " << executable_name << " [options] [<pipeline.json> | --pipeline <pipeline.json>]\n\n"
              << "Options:\n"
              << "  --help                         Show this help text.\n"
              << "  --version                      Print Neuralyzer version and git SHA and exit.\n"
              << "  --validate                     Validate pipeline config statically without file I/O and exit.\n"
              << "  --describe-io                  Emit machine-readable JSON manifest of pipeline inputs, outputs, and validation status.\n"
              << "  --dry-run                      Validate and list resolved inputs/outputs without executing (use with --json as alias for --describe-io).\n"
              << "  --json                         Emit machine-readable JSON output (with --version, --validate, or --dry-run).\n"
              << "  --pipeline <path>              Path to pipeline JSON config (alternative to positional path).\n"
              << "  --var <key=value>              Override a pipeline variable (repeatable; split on first '=').\n"
              << "  --set <key=value>              Alias for --var <key=value>.\n"
              << "  --params-file <path.json>      Load flat key-to-scalar JSON variable overrides.\n"
              << "  --output-dir <dir>             Output directory (sets ${output_dir} and resolves relative saves).\n"
              << "  --emit-resolved-json [path]    Write resolved pipeline JSON with provenance (default: <output-dir>/resolved_pipeline.json).\n"
              << "  --allow-unbound-vars           Do not fail when non-scoped ${var} placeholders remain unresolved.\n"
              << "  --no-load-transform            Skip legacy data loading and transformation processing.\n"
              << "  --no-commands                  Skip root-level commands[].\n"
              << "  --continue-on-command-error    Continue executing commands after command failures.\n"
              << "  --no-saves                     Skip root-level saves[].\n"
              << "  --continue-on-save-error       Continue executing saves after save failures.\n";
}

/**
 * @brief Print build version and git commit SHA in plain text or JSON.
 * @param json_output If true, emit structured JSON on stdout.
 * @post Version metadata is written to stdout.
 */
void printVersion(bool const json_output) {
    if (json_output) {
        nlohmann::json const payload = {
                {"neuralyzer_version", Neuralyzer::version()},
                {"git_sha", Neuralyzer::gitSha()}};
        std::cout << payload.dump(2) << '\n';
        return;
    }

    std::cout << "DataManagerPipelineRunner " << Neuralyzer::version()
              << " (" << Neuralyzer::gitSha() << ")\n";
}

struct KeyValueParseResult {
    bool m_valid = false;
    std::string m_key;
    std::string m_value;
    std::string m_error;
};

/**
 * @brief Parse a single key=value variable assignment (splitting on the first '=').
 * @param assignment Raw CLI value string.
 * @return Parsed key/value result or diagnostic error.
 */
[[nodiscard]] KeyValueParseResult parseKeyValueAssignment(std::string_view const assignment) {
    KeyValueParseResult result;
    auto const eq_pos = assignment.find('=');
    if (eq_pos == std::string_view::npos) {
        result.m_error = "Expected key=value assignment, got: '" + std::string(assignment) + "'";
        return result;
    }
    if (eq_pos == 0) {
        result.m_error = "Variable name must not be empty in assignment: '" + std::string(assignment) + "'";
        return result;
    }
    result.m_valid = true;
    result.m_key = std::string(assignment.substr(0, eq_pos));
    result.m_value = std::string(assignment.substr(eq_pos + 1));
    return result;
}

/**
 * @brief Check whether a subsequent CLI argument supplies --pipeline or another positional path.
 */
[[nodiscard]] bool hasLaterPipelineSource(int const argc, char ** argv, int const start_index) {
    for (int j = start_index; j < argc; ++j) {
        std::string_view const tok(argv[j]);
        if (tok == "--pipeline" || tok.starts_with("--pipeline=")) {
            return true;
        }
        if (tok == "--var" || tok == "--set" || tok == "--params-file" || tok == "--output-dir") {
            ++j;// Skip option value
            continue;
        }
        if (!tok.empty() && tok.front() != '-') {
            return true;
        }
    }
    return false;
}

/**
 * @brief Parse command-line arguments.
 * @param argc Argument count from main().
 * @param argv Argument vector from main().
 * @return Parsed command-line result.
 * @pre argc must be non-negative.
 * @pre argv must contain at least argc entries.
 * @post Returned m_valid is true only when a config path, help, or version flag was supplied.
 */
CliParseResult parseArguments(int const argc, char ** argv) {
    CliParseResult parsed;
    bool saw_pipeline_flag = false;
    bool saw_positional_path = false;

    auto consumeOptionValue = [&](int & i, std::string_view const flag_name, std::string & out) -> bool {
        if (i + 1 >= argc) {
            parsed.m_error = "Missing value for option: " + std::string(flag_name);
            return false;
        }
        out = std::string(argv[++i]);
        return true;
    };

    for (int i = 1; i < argc; ++i) {
        std::string_view const arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            parsed.m_show_help = true;
            parsed.m_valid = true;
            return parsed;
        }
        if (arg == "--version") {
            parsed.m_show_version = true;
            continue;
        }
        if (arg == "--validate") {
            parsed.m_validate_only = true;
            continue;
        }
        if (arg == "--describe-io") {
            parsed.m_describe_io = true;
            continue;
        }
        if (arg == "--dry-run") {
            parsed.m_dry_run = true;
            continue;
        }
        if (arg == "--json") {
            parsed.m_json_output = true;
            continue;
        }

        if (arg == "--pipeline" || arg.starts_with("--pipeline=")) {
            if (saw_pipeline_flag) {
                parsed.m_error = "Multiple --pipeline options were provided";
                return parsed;
            }
            if (saw_positional_path) {
                parsed.m_error = "Cannot specify both --pipeline and a positional pipeline JSON path";
                return parsed;
            }
            if (arg.starts_with("--pipeline=")) {
                parsed.m_config_path = std::string(arg.substr(std::string_view("--pipeline=").size()));
                if (parsed.m_config_path.empty()) {
                    parsed.m_error = "Missing value for option: --pipeline";
                    return parsed;
                }
            } else if (!consumeOptionValue(i, "--pipeline", parsed.m_config_path)) {
                return parsed;
            }
            saw_pipeline_flag = true;
            continue;
        }

        if (arg == "--var" || arg == "--set" || arg.starts_with("--var=") || arg.starts_with("--set=")) {
            std::string raw_assignment;
            if (arg.starts_with("--var=")) {
                raw_assignment = std::string(arg.substr(std::string_view("--var=").size()));
            } else if (arg.starts_with("--set=")) {
                raw_assignment = std::string(arg.substr(std::string_view("--set=").size()));
            } else if (!consumeOptionValue(i, arg, raw_assignment)) {
                return parsed;
            }

            auto kv = parseKeyValueAssignment(raw_assignment);
            if (!kv.m_valid) {
                parsed.m_error = std::move(kv.m_error);
                return parsed;
            }
            parsed.m_options.m_cli_vars[std::move(kv.m_key)] = std::move(kv.m_value);
            continue;
        }

        if (arg == "--params-file" || arg.starts_with("--params-file=")) {
            if (arg.starts_with("--params-file=")) {
                parsed.m_params_file_path = std::string(arg.substr(std::string_view("--params-file=").size()));
                if (parsed.m_params_file_path.empty()) {
                    parsed.m_error = "Missing value for option: --params-file";
                    return parsed;
                }
            } else if (!consumeOptionValue(i, "--params-file", parsed.m_params_file_path)) {
                return parsed;
            }
            continue;
        }

        if (arg == "--output-dir" || arg.starts_with("--output-dir=")) {
            std::string out_dir;
            if (arg.starts_with("--output-dir=")) {
                out_dir = std::string(arg.substr(std::string_view("--output-dir=").size()));
                if (out_dir.empty()) {
                    parsed.m_error = "Missing value for option: --output-dir";
                    return parsed;
                }
            } else if (!consumeOptionValue(i, "--output-dir", out_dir)) {
                return parsed;
            }
            parsed.m_options.m_output_dir = std::move(out_dir);
            continue;
        }

        if (arg == "--emit-resolved-json" || arg.starts_with("--emit-resolved-json=")) {
            parsed.m_emit_resolved_json = true;
            if (arg.starts_with("--emit-resolved-json=")) {
                parsed.m_emit_resolved_json_path =
                        std::string(arg.substr(std::string_view("--emit-resolved-json=").size()));
            } else if (i + 1 < argc) {
                std::string_view const next_tok(argv[i + 1]);
                bool const next_is_value = !next_tok.empty() && next_tok.front() != '-';
                if (next_is_value &&
                    (saw_pipeline_flag || saw_positional_path || hasLaterPipelineSource(argc, argv, i + 2))) {
                    parsed.m_emit_resolved_json_path = std::string(argv[++i]);
                }
            }
            continue;
        }

        if (arg == "--allow-unbound-vars") {
            parsed.m_options.m_fail_on_missing_vars = false;
            continue;
        }
        if (arg == "--no-load-transform") {
            parsed.m_options.m_run_load_and_transform_phase = false;
            continue;
        }
        if (arg == "--no-commands") {
            parsed.m_options.m_run_command_phase = false;
            continue;
        }
        if (arg == "--continue-on-command-error") {
            parsed.m_options.m_stop_on_command_error = false;
            continue;
        }
        if (arg == "--no-saves") {
            parsed.m_options.m_run_save_phase = false;
            continue;
        }
        if (arg == "--continue-on-save-error") {
            parsed.m_options.m_stop_on_save_error = false;
            continue;
        }

        if (!arg.empty() && arg.front() == '-') {
            parsed.m_error = "Unknown option: " + std::string(arg);
            return parsed;
        }

        if (saw_pipeline_flag) {
            parsed.m_error = "Cannot specify both --pipeline and a positional pipeline JSON path";
            return parsed;
        }
        if (saw_positional_path) {
            parsed.m_error = "Multiple pipeline JSON paths were provided";
            return parsed;
        }
        parsed.m_config_path = std::string(arg);
        saw_positional_path = true;
    }

    if (parsed.m_show_version) {
        parsed.m_valid = true;
        return parsed;
    }

    if (parsed.m_config_path.empty()) {
        parsed.m_error = "Missing pipeline JSON path";
        return parsed;
    }

    parsed.m_valid = true;
    return parsed;
}

/**
 * @brief Print a successful pipeline summary.
 * @param result Successful pipeline result to summarize.
 * @post Summary text is written to stdout.
 */
void printSuccessSummary(Neuralyzer::DataManagerPipeline::JsonPipelineResult const & result) {
    std::cout << "Pipeline succeeded\n";
    std::cout << "Loaded data entries: " << result.m_loaded_data.size() << '\n';
    std::cout << "Command affected keys: " << result.m_command_affected_keys.size() << '\n';
    std::cout << "Saved outputs: " << result.m_saved_paths.size() << '\n';
    for (auto const & path: result.m_saved_paths) {
        std::cout << "  " << path << '\n';
    }
}

/**
 * @brief Print a failed pipeline summary.
 * @param result Failed pipeline result to summarize.
 * @post Summary text is written to stderr.
 */
void printFailureSummary(Neuralyzer::DataManagerPipeline::JsonPipelineResult const & result) {
    std::cerr << "Pipeline failed during phase '"
              << Neuralyzer::DataManagerPipeline::phaseToString(result.m_failed_phase)
              << "'";
    if (result.m_failed_command_index >= 0) {
        std::cerr << " at command index " << result.m_failed_command_index;
    }
    std::cerr << ": " << result.m_error_message << '\n';
}

/**
 * @brief Print a static pipeline validation result in plain text or JSON.
 * @param result Validation result to print.
 * @param json_output If true, emit strictly structured JSON to stdout.
 */
void printValidationResult(
        Neuralyzer::DataManagerPipeline::PipelineValidationResult const & result,
        bool const json_output) {
    if (json_output) {
        nlohmann::json const payload = {
                {"valid", result.m_valid},
                {"schema_version", result.m_schema_version},
                {"errors", result.m_errors},
                {"warnings", result.m_warnings},
                {"missing_vars", result.m_missing_vars}};
        std::cout << payload.dump(2) << '\n';
        return;
    }

    if (result.m_valid) {
        std::cout << "Validation passed (schema_version " << result.m_schema_version << ")\n";
    } else {
        std::cerr << "Validation failed (schema_version " << result.m_schema_version << "):\n";
        for (auto const & err: result.m_errors) {
            std::cerr << "  error: " << err << '\n';
        }
    }
    for (auto const & warn: result.m_warnings) {
        std::cerr << "  warning: " << warn << '\n';
    }
    if (!result.m_missing_vars.empty()) {
        std::cerr << "  missing_vars:";
        for (auto const & var: result.m_missing_vars) {
            std::cerr << " ${" << var << "}";
        }
        std::cerr << '\n';
    }
}

/**
 * @brief Print a static pipeline I/O manifest in JSON (--describe-io / --dry-run --json) or plain text (--dry-run).
 */
void printIODescription(
        Neuralyzer::DataManagerPipeline::PipelineIODescription const & desc,
        bool const json_output) {
    if (json_output) {
        nlohmann::json const payload = {
                {"neuralyzer_version", Neuralyzer::version()},
                {"git_sha", Neuralyzer::gitSha()},
                {"schema_version", desc.m_schema_version},
                {"valid", desc.m_valid},
                {"inputs", desc.m_inputs},
                {"outputs", desc.m_outputs},
                {"missing_vars", desc.m_missing_vars},
                {"dynamic_io", desc.m_dynamic_io},
                {"dynamic_patterns", desc.m_dynamic_patterns},
                {"errors", desc.m_errors},
                {"warnings", desc.m_warnings}};
        std::cout << payload.dump(2) << '\n';
        return;
    }

    if (desc.m_valid) {
        std::cout << "Dry-run passed (schema_version " << desc.m_schema_version << ")\n";
    } else {
        std::cerr << "Dry-run validation failed (schema_version " << desc.m_schema_version << "):\n";
        for (auto const & err: desc.m_errors) {
            std::cerr << "  error: " << err << '\n';
        }
    }
    std::cout << "Inputs (" << desc.m_inputs.size() << "):\n";
    for (auto const & in_path: desc.m_inputs) {
        std::cout << "  " << in_path << '\n';
    }
    std::cout << "Outputs (" << desc.m_outputs.size() << "):\n";
    for (auto const & out_path: desc.m_outputs) {
        std::cout << "  " << out_path << '\n';
    }
    if (desc.m_dynamic_io) {
        std::cout << "Dynamic I/O patterns (" << desc.m_dynamic_patterns.size() << "):\n";
        for (auto const & pat: desc.m_dynamic_patterns) {
            std::cout << "  " << pat << '\n';
        }
    }
    for (auto const & warn: desc.m_warnings) {
        std::cerr << "  warning: " << warn << '\n';
    }
    if (!desc.m_missing_vars.empty()) {
        std::cerr << "  missing_vars:";
        for (auto const & var: desc.m_missing_vars) {
            std::cerr << " ${" << var << "}";
        }
        std::cerr << '\n';
    }
}

/**
 * @brief Register all command and loader metadata needed for zero-I/O inspection without starting PythonEngine.
 */
void registerZeroIoInspectionRegistries() {
    commands::register_core_commands();
    Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();
    Neuralyzer::Transforms::V2::register_transformsv2_commands();
    Neuralyzer::TensorDesign::register_tensordesign_commands();
    Neuralyzer::Diagnostics::register_diagnostics_commands();
    dl::register_deeplearning_commands();
#ifdef ENABLE_SPIKE2_SONPY
    LoaderRegistry::getInstance().registerLoader(
            std::make_unique<Spike2PythonFormatLoader>());
#endif
}

/**
 * @brief Build ValidatePipelineOptions from parsed CLI options.
 */
[[nodiscard]] Neuralyzer::DataManagerPipeline::ValidatePipelineOptions buildValidateOptions(
        Neuralyzer::DataManagerPipeline::JsonPipelineOptions const & run_opts) {
    Neuralyzer::DataManagerPipeline::ValidatePipelineOptions val_opts;
    val_opts.m_cli_vars = run_opts.m_cli_vars;
    val_opts.m_params_file_vars = run_opts.m_params_file_vars;
    val_opts.m_output_dir = run_opts.m_output_dir;
    val_opts.m_allow_env_fallback = run_opts.m_allow_env_fallback;
    val_opts.m_allow_unbound_vars = !run_opts.m_fail_on_missing_vars;
    return val_opts;
}

/**
 * @brief Check whether a pipeline file or variable overrides may require the Spike2 Python loader.
 */
[[nodiscard]] bool mayRequireSpike2Loader(
        std::string const & config_path,
        Neuralyzer::DataManagerPipeline::JsonPipelineOptions const & options) {
#ifdef ENABLE_SPIKE2_SONPY
    for (auto const & [key, val]: options.m_cli_vars) {
        (void) key;
        if (val.find("spike2") != std::string::npos) {
            return true;
        }
    }
    if (options.m_params_file_vars.has_value() &&
        options.m_params_file_vars->dump().find("spike2") != std::string::npos) {
        return true;
    }
    std::ifstream input(config_path);
    if (!input.is_open()) {
        return false;
    }
    std::string const contents(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());
    return contents.find("spike2") != std::string::npos;
#else
    (void) config_path;
    (void) options;
    return false;
#endif
}

/**
 * @brief Lazily owns an embedded PythonEngine so non-Python pipelines and CLI queries avoid CPython startup cost.
 */
class LazyPythonRuntime {
public:
    LazyPythonRuntime() {
        setJsonPythonEnvironmentConfigurator(
                [this](nlohmann::json const & config, std::string & error_message) {
                    return configurePythonEnvironmentFromJson(ensureEngine(), config, error_message);
                });
    }

    ~LazyPythonRuntime() {
        setJsonPythonEnvironmentConfigurator({});
    }

    LazyPythonRuntime(LazyPythonRuntime const &) = delete;
    LazyPythonRuntime & operator=(LazyPythonRuntime const &) = delete;

    void registerSpike2LoaderIfNeeded(
            std::string const & config_path,
            Neuralyzer::DataManagerPipeline::JsonPipelineOptions const & options) {
#ifdef ENABLE_SPIKE2_SONPY
        if (!mayRequireSpike2Loader(config_path, options)) {
            return;
        }
        LoaderRegistry::getInstance().registerLoader(
                std::make_unique<Spike2PythonFormatLoader>(ensureEngine()));
#else
        (void) config_path;
        (void) options;
#endif
    }

private:
    PythonEngine & ensureEngine() {
        if (!m_engine) {
            m_engine = std::make_unique<PythonEngine>();
        }
        return *m_engine;
    }

    std::unique_ptr<PythonEngine> m_engine;
};

}// namespace

/**
 * @brief Run the headless DataManager JSON pipeline executable.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return Process exit code: 0 on success, 1 on pipeline/IO failure, 2 on invalid CLI arguments.
 */
int main(int argc, char ** argv) {
    try {
        auto args = parseArguments(argc, argv);
        std::string_view const executable_name = argc > 0 ? argv[0] : "DataManagerPipelineRunner";

        if (args.m_show_help) {
            printUsage(executable_name);
            return 0;
        }

        if (args.m_show_version) {
            printVersion(args.m_json_output);
            return 0;
        }

        if (!args.m_valid) {
            std::cerr << args.m_error << '\n';
            printUsage(executable_name);
            return 2;
        }

        if (args.m_describe_io || args.m_dry_run) {
            bool const emit_json = args.m_describe_io || args.m_json_output;
            Neuralyzer::DataManagerPipeline::routeDiagnosticsToStderr();

            if (!args.m_params_file_path.empty()) {
                std::string params_error;
                auto loaded_params =
                        Neuralyzer::DataManagerPipeline::loadParamsFile(args.m_params_file_path, &params_error);
                if (!loaded_params.has_value()) {
                    Neuralyzer::DataManagerPipeline::PipelineIODescription err_desc;
                    err_desc.m_valid = false;
                    err_desc.m_errors.push_back(std::move(params_error));
                    printIODescription(err_desc, emit_json);
                    return 1;
                }
                args.m_options.m_params_file_vars = std::move(*loaded_params);
            }

            registerZeroIoInspectionRegistries();
            auto const desc = Neuralyzer::DataManagerPipeline::describeJsonPipelineIOFile(
                    args.m_config_path, buildValidateOptions(args.m_options));
            printIODescription(desc, emit_json);
            return desc.m_valid ? 0 : 1;
        }

        if (args.m_validate_only) {
            Neuralyzer::DataManagerPipeline::routeDiagnosticsToStderr();

            if (!args.m_params_file_path.empty()) {
                std::string params_error;
                auto loaded_params =
                        Neuralyzer::DataManagerPipeline::loadParamsFile(args.m_params_file_path, &params_error);
                if (!loaded_params.has_value()) {
                    Neuralyzer::DataManagerPipeline::PipelineValidationResult err_result;
                    err_result.m_valid = false;
                    err_result.m_errors.push_back(std::move(params_error));
                    printValidationResult(err_result, args.m_json_output);
                    return 1;
                }
                args.m_options.m_params_file_vars = std::move(*loaded_params);
            }

            registerZeroIoInspectionRegistries();
            auto const val_result = Neuralyzer::DataManagerPipeline::validateJsonPipelineFile(
                    args.m_config_path, buildValidateOptions(args.m_options));
            printValidationResult(val_result, args.m_json_output);
            return val_result.m_valid ? 0 : 1;
        }

        if (!args.m_params_file_path.empty()) {
            std::string params_error;
            auto loaded_params =
                    Neuralyzer::DataManagerPipeline::loadParamsFile(args.m_params_file_path, &params_error);
            if (!loaded_params.has_value()) {
                std::cerr << params_error << '\n';
                return 1;
            }
            args.m_options.m_params_file_vars = std::move(*loaded_params);
        }

        if (args.m_options.m_output_dir.has_value() && !args.m_options.m_output_dir->empty()) {
            std::error_code ec;
            std::filesystem::create_directories(*args.m_options.m_output_dir, ec);
            if (ec) {
                std::cerr << "Failed to create output directory '" << *args.m_options.m_output_dir
                          << "': " << ec.message() << '\n';
                return 1;
            }
        }

        if (args.m_emit_resolved_json) {
            if (!args.m_emit_resolved_json_path.empty()) {
                args.m_options.m_emit_resolved_json_path = args.m_emit_resolved_json_path;
            } else if (args.m_options.m_output_dir.has_value() && !args.m_options.m_output_dir->empty()) {
                args.m_options.m_emit_resolved_json_path =
                        (std::filesystem::path(*args.m_options.m_output_dir) / "resolved_pipeline.json")
                                .lexically_normal()
                                .string();
            } else {
                auto const parent = std::filesystem::path(args.m_config_path).parent_path();
                args.m_options.m_emit_resolved_json_path =
                        (parent.empty() ? std::filesystem::path("resolved_pipeline.json")
                                        : (parent / "resolved_pipeline.json"))
                                .lexically_normal()
                                .string();
            }
        }

        commands::register_core_commands();
        Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();
        Neuralyzer::Transforms::V2::register_transformsv2_commands();
        Neuralyzer::TensorDesign::register_tensordesign_commands();
        Neuralyzer::Diagnostics::register_diagnostics_commands();
        dl::register_deeplearning_commands();

        LazyPythonRuntime python_runtime;
        python_runtime.registerSpike2LoaderIfNeeded(args.m_config_path, args.m_options);

        DataManager data_manager;
        auto const result = Neuralyzer::DataManagerPipeline::runJsonPipelineFile(
                data_manager,
                args.m_config_path,
                args.m_options);

        if (!result.m_success) {
            printFailureSummary(result);
            return 1;
        }

        printSuccessSummary(result);
        return 0;
    } catch (std::exception const & e) {
        std::cerr << "Unhandled exception: " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Unhandled unknown exception\n";
        return 1;
    }
}

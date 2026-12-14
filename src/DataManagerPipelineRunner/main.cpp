/**
 * @file main.cpp
 * @brief Headless executable for running DataManager JSON pipeline configs.
 */

#include "Commands/register_core_commands.hpp"
#include "CoreUtilities/NeuralyzerVersion.hpp"
#include "DataManager.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "DeepLearning/register_deeplearning_commands.hpp"
#include "JsonPipeline/JsonPipelineRunner.hpp"
#include "JsonPythonEnvironment.hpp"
#include "PythonEngine.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"

#include "IO/core/LoaderRegistry.hpp"

#ifdef ENABLE_SPIKE2_SONPY
#include "IO/formats/Spike2/Spike2PythonFormatLoader.hpp"
#endif

#include <exception>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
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
    bool m_json_output = false;                                    ///< True when structured JSON output is requested.
    std::string m_error;                                           ///< Error message when parsing fails.
    std::string m_config_path;                                     ///< Pipeline JSON config path.
    Neuralyzer::DataManagerPipeline::JsonPipelineOptions m_options;///< Runner options.
};

/**
 * @brief Print command-line usage.
 * @param executable_name Name used to invoke the executable.
 * @post Usage text is written to stdout.
 */
void printUsage(std::string_view const executable_name) {
    std::cout << "Usage: " << executable_name << " [options] <pipeline.json>\n\n"
              << "Options:\n"
              << "  --help                         Show this help text.\n"
              << "  --version                      Print Neuralyzer version and git SHA and exit.\n"
              << "  --json                         Emit machine-readable JSON output (e.g. with --version).\n"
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
        if (arg == "--json") {
            parsed.m_json_output = true;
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

        if (!parsed.m_config_path.empty()) {
            parsed.m_error = "Multiple pipeline JSON paths were provided";
            return parsed;
        }
        parsed.m_config_path = std::string(arg);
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

void registerPythonJsonSupport(PythonEngine & engine) {
    setJsonPythonEnvironmentConfigurator([&engine](nlohmann::json const & config, std::string & error_message) {
        return configurePythonEnvironmentFromJson(engine, config, error_message);
    });
}

void registerOptionalPythonLoaders(PythonEngine & engine) {
#ifdef ENABLE_SPIKE2_SONPY
    LoaderRegistry::getInstance().registerLoader(
            std::make_unique<Spike2PythonFormatLoader>(engine));
#else
    (void) engine;
#endif
}

}// namespace

/**
 * @brief Run the headless DataManager JSON pipeline executable.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return Process exit code: 0 on success, nonzero on failure.
 */
int main(int argc, char ** argv) {
    auto const args = parseArguments(argc, argv);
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

    try {
        commands::register_core_commands();
        Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();
        Neuralyzer::Transforms::V2::register_transformsv2_commands();
        dl::register_deeplearning_commands();

        PythonEngine python_engine;
        registerPythonJsonSupport(python_engine);
        registerOptionalPythonLoaders(python_engine);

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

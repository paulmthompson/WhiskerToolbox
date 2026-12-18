/**
 * @file JsonConfigLoading.hpp
 * @brief Workspace JSON configuration loading, Python environment setup hooks, and default `TimeFrame` fallback.
 */
#ifndef NEURALYZER_DATAMANAGER_IO_JSON_CONFIG_LOADING_HPP
#define NEURALYZER_DATAMANAGER_IO_JSON_CONFIG_LOADING_HPP

#include "DataManagerTypes.hpp"

#include "nlohmann/json_fwd.hpp"

#include <functional>
#include <string>
#include <vector>

class DataManager;

/**
 * @brief Progress callback function type for JSON config loading.
 * @param current Current item index (0-based)
 * @param total Total number of items to load
 * @param message Description of current operation (e.g., "Loading points from file.json")
 * @return true to continue loading, false to cancel
 */
using JsonLoadProgressCallback =
        std::function<bool(int current, int total, std::string const & message)>;

/**
 * @brief Optional callback used to configure embedded Python before JSON data loading.
 *
 * Applications that provide Python-backed loaders can install a configurator so a
 * top-level JSON `python` block can activate a venv/conda environment before
 * registry loaders run. Core DataManager remains independent of PythonRuntime.
 *
 * @param python_config Top-level JSON object from `python`.
 * @param error_message Filled with a user-facing error when the callback returns false.
 * @return true if loading may continue.
 */
using JsonPythonEnvironmentConfigurator =
        std::function<bool(nlohmann::json const & python_config, std::string & error_message)>;

void setJsonPythonEnvironmentConfigurator(JsonPythonEnvironmentConfigurator configurator);
void clearJsonPythonEnvironmentConfigurator();

/**
 * @brief Populate the default `time` `TimeFrame` when it is still empty after JSON loading.
 *
 * Scans all loaded `MediaData` keys with a positive frame count and builds an identity
 * `TimeFrame` `[0, N-1]` on `TimeKey("time")`. Does nothing if `time` already has samples
 * or no suitable media exists.
 *
 * @param dm DataManager to update.
 * @return `true` if a new `time` `TimeFrame` was created.
 */
bool ensureDefaultTimeFrameFallback(DataManager & dm);

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        std::string const & json_filepath);

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        std::string const & json_filepath,
        JsonLoadProgressCallback const & progress_callback);

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        nlohmann::json const & j,
        std::string const & base_path);

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        nlohmann::json const & j,
        std::string const & base_path,
        JsonLoadProgressCallback const & progress_callback);

#endif// NEURALYZER_DATAMANAGER_IO_JSON_CONFIG_LOADING_HPP

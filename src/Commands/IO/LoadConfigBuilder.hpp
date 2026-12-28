/**
 * @file LoadConfigBuilder.hpp
 * @brief Qt-free builder that extracts deduplicated, topologically ordered load configurations from a recorded session.
 *
 * Scans a `CommandRecorder` trace to recover file-backed container loads (`LoadData` + collapsed
 * `ChangeImageSize` resizes) alongside clock-creation commands (`CreateLinearTimeFrame`,
 * `UpsampleTimeFrame`, `CreateMaxValueTimeFrame`, `CreateDerivedTimeFrame`), reconciles them
 * against live `DataManager` residency, partitions clocks and data into a 4-tier dependency DAG,
 * and synthesizes forward `DeclareTimeFrame` stubs only when selected data loads bind to selected
 * downstream data-derived clocks.
 *
 * @note Owns session-trace deduplication, clock/data topological ordering, and portable path
 *       parameterization; interactive selection dialogs belong to presentation widgets.
 */

#ifndef LOAD_CONFIG_BUILDER_HPP
#define LOAD_CONFIG_BUILDER_HPP

#include "Core/CommandDescriptor.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class DataManager;

namespace commands {

class CommandRecorder;

/**
 * @brief How file paths should be formatted in an exported load configuration JSON.
 */
enum class LoadConfigPathMode {
    RelativeToOutputFile,  ///< Rewrite paths under output_json_dir as relative paths
    ParameterizeCommonRoot,///< Extract longest common parent directory into a "${session_dir}" variable
    Absolute,              ///< Preserve normalized absolute file paths verbatim
};

/**
 * @brief One logical loadable entry extracted from a recorded session.
 *
 * Represents either a `LoadData` command (optionally paired with a collapsed final
 * `ChangeImageSize` command for the same key) or a `TimeFrame` synthesis command
 * (`CreateLinearTimeFrame`, `UpsampleTimeFrame`, `CreateMaxValueTimeFrame`, `CreateDerivedTimeFrame`).
 */
struct LoadConfigItem {
    std::string data_key;                           ///< Target key (or batch base prefix / output TimeKey)
    std::string data_type;                          ///< e.g. "PointData", "AnalogTimeSeries", "TimeFrame"
    std::string format;                             ///< e.g. "csv", "binary", "linear", "upsample", "max_value", "derived"
    std::string filepath;                           ///< Source file or directory path (empty for synthesized clocks)
    std::optional<std::string> time_key;            ///< Target TimeKey (or source_time_key for Upsample/CreateDerivedTimeFrame)
    bool is_batch = false;                          ///< True when LoadData populated multiple prefixed keys in DataManager
    CommandDescriptor load_command;                 ///< The LoadData or TimeFrame synthesis CommandDescriptor
    std::optional<CommandDescriptor> resize_command;///< Optional collapsed final ChangeImageSize descriptor
    bool selected = true;                           ///< Whether to include this item in the exported sequence
};

/**
 * @brief Options controlling how a load configuration sequence is assembled from LoadConfigItems.
 */
struct LoadConfigBuildOptions {
    LoadConfigPathMode path_mode = LoadConfigPathMode::RelativeToOutputFile;
    std::optional<std::filesystem::path> output_json_dir;///< Directory containing the target JSON file (for RelativeToOutputFile)
    std::string root_variable_name = "session_dir";      ///< Variable name used in ParameterizeCommonRoot mode
    std::string sequence_name;                           ///< Optional top-level "name" field on the exported sequence
};

/**
 * @brief Extract clean, deduplicated, topologically ordered load items from a recorded session.
 *
 * Walks @p recorder's trace, keeping only load/setup commands (`LoadData`, `UpsampleTimeFrame`,
 * `ChangeImageSize`):
 * - Ignores raw `DeclareTimeFrame` stubs and non-load commands (`SaveData`, edits, triage actions, etc.).
 * - Deduplicates repeated loads/clock definitions for the same `(is_timeframe, data_key)` so only the
 *   latest definition is retained (discarding any earlier `ChangeImageSize` for that key).
 * - Collapses multiple consecutive `ChangeImageSize` commands targeting the same key into a
 *   single final resize command.
 * - When @p dm is non-null, drops items whose data/TimeFrame no longer exists in @p dm (including
 *   batch-loaded prefix keys) and synchronizes `time_key` bindings from live @p dm state.
 * - Post-dedup 4-tier topological ordering:
 *     - Tier 0: `LoadData(TimeFrame)` and `CreateLinearTimeFrame`
 *     - Tier 1: `UpsampleTimeFrame` chains depending solely on Tier-0 or pre-existing clocks
 *     - Tier 2: `LoadData(data)`
 *     - Tier 3: topologically sorted `CreateMaxValueTimeFrame`, `CreateDerivedTimeFrame`, and any
 *       `UpsampleTimeFrame` transitively depending on a Tier-3 clock.
 *
 * @param recorder CommandRecorder holding the session's executed command trace.
 * @param dm Optional non-owning pointer to the live DataManager for deletion/clock reconciliation.
 * @return Ordered list of load items ready for UI selection or direct sequence export.
 */
[[nodiscard]] std::vector<LoadConfigItem> extractLoadConfigItems(
        CommandRecorder const & recorder,
        DataManager * dm = nullptr);

/**
 * @brief Compute the longest common ancestor directory across all selected items with absolute filepaths.
 *
 * Uses each path's parent directory so both file paths and directory paths remain strictly
 * inside the returned root. Returns std::nullopt if no selected item has an absolute path
 * without template placeholders, or if the only common ancestor is the filesystem root.
 */
[[nodiscard]] std::optional<std::filesystem::path> findCommonParentDir(
        std::vector<LoadConfigItem> const & items);

/**
 * @brief Assemble a CommandSequenceDescriptor from the selected @p items using @p opts.
 *
 * Prepends `DeclareTimeFrame(clock, reject_if_populated=false)` whenever a selected Tier-2
 * `LoadData(data)` entry binds to a clock produced by a selected Tier-3 clock entry, emits
 * items with `selected == true`, appends each item's `resize_command` immediately after its
 * `load_command`, and applies the requested @ref LoadConfigPathMode.
 */
[[nodiscard]] CommandSequenceDescriptor buildLoadConfigSequence(
        std::vector<LoadConfigItem> const & items,
        LoadConfigBuildOptions const & opts = {});

/**
 * @brief Serialize a CommandSequenceDescriptor to clean, human-readable 2-space-indented JSON.
 *
 * Normalizes integral floating-point values introduced by rfl::Generic round-trips back to
 * JSON integers and omits null optional top-level fields for readability.
 */
[[nodiscard]] std::string serializeLoadConfigJson(CommandSequenceDescriptor const & seq);

}// namespace commands

#endif// LOAD_CONFIG_BUILDER_HPP

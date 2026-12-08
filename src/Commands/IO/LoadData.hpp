/**
 * @file LoadData.hpp
 * @brief Command to load data from disk into DataManager via the LoaderRegistry
 */

#ifndef LOAD_DATA_COMMAND_HPP
#define LOAD_DATA_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <rfl.hpp>
#include <rfl/json.hpp>

class TimeFrame;

namespace commands {

struct LoadDataParams {
    std::string data_key;                      ///< Key (or base prefix for batch loads) in DataManager
    std::string data_type;                     ///< e.g., "PointData", "LineData", "TimeFrame"
    std::string filepath;                      ///< Input file or directory path
    std::string format;                        ///< e.g., "csv", "binary", "filename"
    std::optional<rfl::Generic> format_options;///< Format-specific options (optional)
    std::optional<std::string> time_key;       ///< Target TimeKey (defaults to "time"; unused for TimeFrame)
    std::optional<bool> overwrite;             ///< Allow overwriting an existing TimeFrame (defaults to true)
};

class LoadData : public ICommand {
public:
    explicit LoadData(LoadDataParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    LoadDataParams _params;
    bool _data_was_loaded = false;
    std::vector<std::string> _loaded_keys;
    std::optional<std::string> _loaded_time_key;
    std::shared_ptr<TimeFrame> _previous_time_frame;
};

}// namespace commands

#endif// LOAD_DATA_COMMAND_HPP

/**
 * @file LoadData.hpp
 * @brief Undoable command that loads disk-backed containers or `TimeFrame` clocks into `DataManager`
 *
 * Dispatches format-specific loading through `LoaderRegistry`, registers resulting containers or
 * clocks with `ContainerOrigin::LoadedFromFile` and `EntityId`-keyed `FileOriginRecord` provenance
 * anchors in `EntityRegistry`, and captures any overwritten container/clock state so `undo()`
 * restores both payload residency and upstream provenance metadata.
 *
 * @note Owns command-level load execution and undo snapshots; format parsing and file I/O reside
 *       in `LoaderRegistry` plugins.
 */

#ifndef LOAD_DATA_COMMAND_HPP
#define LOAD_DATA_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <rfl/Generic.hpp>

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
    std::optional<std::string> tensor_key;     ///< Optional non-empty key override for "__tensor__" batch outputs (defaults to data_key + "_tensor")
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
    struct LoadedContainerUndoRecord {
        std::string key;
        EntityId loaded_container_id{0};
        std::optional<DataTypeVariant> previous_variant{};
        EntityId previous_clock_id{0};
        TimeKey previous_time_key{""};
        ContainerOrigin previous_origin{ContainerOrigin::ManualInMemory};
        std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> previous_file_origin{};
        std::optional<Neuralyzer::Entity::Lineage::GeneratorRecipeRecord>
                previous_generator_recipe{};
    };

    LoadDataParams _params;
    bool _data_was_loaded = false;
    std::vector<LoadedContainerUndoRecord> _loaded_containers;
    std::optional<std::string> _loaded_time_key;
    EntityId _loaded_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_time_frame;
    ContainerOrigin _previous_time_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_time_file_origin{};
};

}// namespace commands

#endif// LOAD_DATA_COMMAND_HPP

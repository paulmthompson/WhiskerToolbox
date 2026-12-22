/**
 * @file CloneData.hpp
 * @brief Undoable command to clone a hosted container into a fresh derived container
 *
 * Materializes an independent owning payload copy of `source_key` under `destination_key` with
 * `ContainerOrigin::Derived`, mints fresh `ContainerEntity` and discrete element `EntityId`s via
 * `DataManager::writeData`, and records a `16 B` `AffineBijection1To1` `OpNode` in `EntityRegistry`.
 * When `overwrite == true`, any pre-existing container at `destination_key` is saved for exact
 * non-resurrecting `undo()` restoration.
 *
 * @note Owns whole-container cloning and undo lifecycle; partial element-subset copies belong to
 *       `CopyByEntityIds` and `CopyByTimeRange`.
 */

#ifndef CLONE_DATA_COMMAND_HPP
#define CLONE_DATA_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <optional>
#include <string>

namespace commands {

struct CloneDataParams {
    std::string source_key;
    std::string destination_key;
    bool overwrite = false;
};

class CloneData : public ICommand {
public:
    explicit CloneData(CloneDataParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    CloneDataParams _params;
    EntityId _cloned_container_id{0};
    std::optional<DataTypeVariant> _replaced_variant;
    EntityId _replaced_clock_id{0};
    TimeKey _replaced_time_key{""};
    ContainerOrigin _replaced_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _replaced_file_origin;
    std::optional<Neuralyzer::Entity::Lineage::GeneratorRecipeRecord> _replaced_generator_recipe;
    bool _replaced_existing{false};
    bool _executed{false};
};

}// namespace commands

#endif// CLONE_DATA_COMMAND_HPP

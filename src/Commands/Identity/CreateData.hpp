/**
 * @file CreateData.hpp
 * @brief Undoable command to create a new empty hosted container in `DataManager`.
 *
 * Constructs an empty container of a strongly-typed `CreatableDataType`, attaches it to an
 * existing hosted `TimeFrame` clock (`time_key`), and optionally sets an initial spatial
 * `ImageSize` for `Points`, `Line`, or `Mask` containers. Callers resolve any UI-specific
 * default dimensions prior to dispatch so serialized command parameters remain deterministic
 * and replayable without implicit key lookups. Undo removes the created container and restores
 * any container that was replaced when `overwrite` was enabled.
 *
 * @note Owns empty container creation only; cloning an existing container belongs to `CloneData`
 *       and loading external payloads belongs to `LoadData`.
 */

#ifndef CREATE_DATA_COMMAND_HPP
#define CREATE_DATA_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <optional>
#include <string>

namespace commands {

/**
 * @brief Narrow enum of empty container types that can be created via `CreateData`.
 *
 * Excludes non-empty-creatable types such as media streams, clocks, and `Unknown`.
 */
enum class CreatableDataType {
    Points,
    Line,
    Mask,
    Analog,
    DigitalEvent,
    DigitalInterval,
    Tensor,
};

/**
 * @brief Parameters for the `CreateData` command.
 */
struct CreateDataParams {
    std::string data_key;                                   ///< Target `DataManager` key
    CreatableDataType data_type = CreatableDataType::Points;///< Strongly-typed container kind
    std::string time_key = "time";                          ///< Hosted `TimeFrame` clock key
    std::optional<ImageSize> image_size;                    ///< Optional initial `ImageSize` for spatial types
    bool overwrite = false;                                 ///< Replace an existing container at `data_key`
};

/**
 * @brief Undoable command creating an empty hosted container in `DataManager`.
 */
class CreateData : public ICommand {
public:
    explicit CreateData(CreateDataParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    CreateDataParams _params;
    EntityId _created_container_id{0};
    std::optional<DataTypeVariant> _previous_variant{};
    EntityId _previous_clock_id{0};
    TimeKey _previous_time_key{""};
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin{};
    std::optional<Neuralyzer::Entity::Lineage::GeneratorRecipeRecord> _previous_generator_recipe{};
    bool _replaced_existing{false};
    bool _executed{false};
};

}// namespace commands

#endif// CREATE_DATA_COMMAND_HPP

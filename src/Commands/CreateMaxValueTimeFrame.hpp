/**
 * @file CreateMaxValueTimeFrame.hpp
 * @brief Undoable command that synthesizes an identity `TimeFrame` spanning a hosted container's storage index extent.
 *
 * Queries `DataManager::getStorageTimeBounds(source_data_key)` uniformly across any frame-indexed
 * hosted container without coupling to concrete `DataObject` types, synthesizes a step-1 linear
 * `TimeFrame` covering `[start_value .. max_index]` via `createLinearTimeFrame()`, registers it
 * at `output_time_key` (`ContainerOrigin::Derived`), commits a single-input `ProvenanceDag`
 * `OpNode` (`OpInputKind::DataContainer`), and snapshots any overwritten clock state for `undo()`.
 *
 * @note Owns command-level extent lookup, provenance commit, and clock undo restoration; storage
 *       bound extraction resides in `DataManager::getStorageTimeBounds()` and tick synthesis
 *       resides in `createLinearTimeFrame()`.
 */

#ifndef CREATE_MAX_VALUE_TIME_FRAME_COMMAND_HPP
#define CREATE_MAX_VALUE_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class TimeFrame;

namespace commands {

/**
 * @brief Parameters for `CreateMaxValueTimeFrame`.
 */
struct CreateMaxValueTimeFrameParams {
    std::string output_time_key;            ///< Target TimeFrame key to create or overwrite
    std::string source_data_key;            ///< Hosted frame-indexed container key queried via getStorageTimeBounds
    std::optional<std::int64_t> start_value;///< Starting tick value <= max storage index (defaults to 0)
    std::optional<bool> overwrite;          ///< Replace an existing TimeFrame at output_time_key (defaults to true)
};

/**
 * @brief Synthesizes an identity `[start_value .. max_index]` `TimeFrame` from any frame-indexed hosted container.
 */
class CreateMaxValueTimeFrame : public ICommand {
public:
    explicit CreateMaxValueTimeFrame(CreateMaxValueTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    /**
     * @brief Query `source_data_key`'s storage extent, synthesize `[start_value .. max_index]`, and register `output_time_key`.
     * @pre `ctx.data_manager` is non-null, `output_time_key` and `source_data_key` are non-empty,
     *      and `source_data_key` is non-empty with valid storage `TimeFrameIndex` bounds `max_index >= start_value`.
     * @post On success, `output_time_key` holds the synthesized `TimeFrame` with `ContainerOrigin::Derived`.
     */
    CommandResult execute(CommandContext const & ctx) override;

    /**
     * @brief Restore any previously overwritten `TimeFrame` or remove the newly created clock.
     * @pre `execute()` succeeded and `ctx.data_manager` is non-null.
     * @post Prior clock payload and provenance metadata (or clock absence) are restored.
     */
    CommandResult undo(CommandContext const & ctx) override;

private:
    CreateMaxValueTimeFrameParams _params;
    bool _executed = false;
    EntityId _output_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_tf;
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin;
};

}// namespace commands

#endif// CREATE_MAX_VALUE_TIME_FRAME_COMMAND_HPP

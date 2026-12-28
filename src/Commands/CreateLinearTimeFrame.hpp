/**
 * @file CreateLinearTimeFrame.hpp
 * @brief Undoable command that synthesizes a uniform linear `TimeFrame` clock in `DataManager`.
 *
 * Constructs a monotonically increasing `TimeFrame` (`t_k = start_tick + k * step_ticks` for
 * `k` in `[0, count)`) with zero file or upstream container dependencies, registers it under
 * `output_time_key` with `ContainerOrigin::Derived`, and snapshots any overwritten clock state
 * (including `EntityId`-resolved aliases and `FileOriginRecord` metadata) for exact `undo()`.
 *
 * @note Owns command-level parameter dispatch and clock undo snapshots; overflow-safe tick vector
 *       synthesis resides in `createLinearTimeFrame()`.
 */

#ifndef CREATE_LINEAR_TIME_FRAME_COMMAND_HPP
#define CREATE_LINEAR_TIME_FRAME_COMMAND_HPP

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
 * @brief Parameters for `CreateLinearTimeFrame`.
 */
struct CreateLinearTimeFrameParams {
    std::string output_time_key;           ///< Target TimeFrame key in DataManager
    std::int64_t count = 0;                ///< Total number of clock samples (> 0 and <= 10'000'000)
    std::optional<std::int64_t> start_tick;///< Initial tick timestamp at index 0 (defaults to 0)
    std::optional<std::int64_t> step_ticks;///< Positive tick increment per sample (defaults to 1)
    std::optional<bool> overwrite;         ///< Replace an existing TimeFrame at output_time_key (defaults to true)
};

/**
 * @brief Synthesizes and registers a uniform linear `TimeFrame` clock in `DataManager`.
 */
class CreateLinearTimeFrame : public ICommand {
public:
    explicit CreateLinearTimeFrame(CreateLinearTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    /**
     * @brief Build and register the linear `TimeFrame` at `output_time_key`.
     * @pre `ctx.data_manager` is non-null, `output_time_key` is non-empty, `0 < count <= 10'000'000`,
     *      and `step_ticks.value_or(1) > 0` without `int64_t` overflow.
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
    CreateLinearTimeFrameParams _params;
    bool _executed = false;
    EntityId _output_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_tf;
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin;
};

}// namespace commands

#endif// CREATE_LINEAR_TIME_FRAME_COMMAND_HPP

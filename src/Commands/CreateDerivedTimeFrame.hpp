/**
 * @file CreateDerivedTimeFrame.hpp
 * @brief Undoable command that derives a `TimeFrame` clock from a source clock and digital series.
 *
 * Projects stored `DigitalIntervalSeries` edge indices (`"start"` or `"end"`) or stored
 * `DigitalEventSeries` indices through a hosted `source_time_key` `TimeFrame` into physical
 * `ClockTicks`, registers the derived clock at `output_time_key` (`ContainerOrigin::Derived`),
 * commits a two-input `ProvenanceDag` `OpNode` (`OpInputKind::TimeFrameClock` +
 * `OpInputKind::DataContainer`), and captures full clock undo state.
 *
 * @note Owns command-level lookup, provenance recording, and clock undo restoration; storage-index
 *       projection and bounds checks reside in `createDerivedTimeFrame()`.
 */

#ifndef CREATE_DERIVED_TIME_FRAME_COMMAND_HPP
#define CREATE_DERIVED_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <memory>
#include <optional>
#include <string>

class TimeFrame;

namespace commands {

/**
 * @brief Parameters for `CreateDerivedTimeFrame`.
 */
struct CreateDerivedTimeFrameParams {
    std::string output_time_key;    ///< Target TimeFrame key to create or overwrite
    std::string source_time_key;    ///< Source TimeFrame key whose ClockTicks are indexed
    std::string source_series_key;  ///< Hosted DigitalIntervalSeries or DigitalEventSeries key
    std::string source_type;        ///< "interval" | "interval_series" | "event" | "event_series"
    std::optional<std::string> edge;///< "start" (default) or "end" (intervals only)
    std::optional<bool> overwrite;  ///< Replace an existing TimeFrame at output_time_key (defaults to true)
};

/**
 * @brief Derives a `TimeFrame` clock from a hosted `TimeFrame` and `DigitalIntervalSeries` or `DigitalEventSeries`.
 */
class CreateDerivedTimeFrame : public ICommand {
public:
    explicit CreateDerivedTimeFrame(CreateDerivedTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    /**
     * @brief Derive and register the target `TimeFrame` and commit its two-input `OpNode`.
     * @pre `ctx.data_manager` is non-null; `output_time_key`, `source_time_key`, and
     *      `source_series_key` are non-empty; `source_time_key` and `source_series_key` resolve
     *      to compatible hosted objects with in-bounds storage indices.
     * @post On success, `output_time_key` holds the derived `TimeFrame` with `ContainerOrigin::Derived`.
     */
    CommandResult execute(CommandContext const & ctx) override;

    /**
     * @brief Restore any previously overwritten `TimeFrame` or remove the newly created clock.
     * @pre `execute()` succeeded and `ctx.data_manager` is non-null.
     * @post Prior clock payload and provenance metadata (or clock absence) are restored.
     */
    CommandResult undo(CommandContext const & ctx) override;

private:
    CreateDerivedTimeFrameParams _params;
    bool _executed = false;
    EntityId _output_clock_id{0};
    std::shared_ptr<TimeFrame> _previous_tf;
    ContainerOrigin _previous_origin{ContainerOrigin::ManualInMemory};
    std::optional<Neuralyzer::Entity::Lineage::FileOriginRecord> _previous_file_origin;
};

}// namespace commands

#endif// CREATE_DERIVED_TIME_FRAME_COMMAND_HPP

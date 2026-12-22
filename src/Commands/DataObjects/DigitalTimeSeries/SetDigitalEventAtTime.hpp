/**
 * @file SetDigitalEventAtTime.hpp
 * @brief Undoable command to insert or remove a single `DigitalEventSeries` event at a frame index.
 *
 * Sets or clears an event at storage `TimeFrameIndex(time)` on a hosted owning
 * `DigitalEventSeries`. Records whether the underlying series actually changed so that
 * `undo()` accurately reverses insertions via `removeEvent` and deletions via `addEvent`,
 * while leaving no-op executions as no-ops on undo. Commits `BitmaskSurvivor1To1` or
 * `PiecewiseRunMap` provenance `OpNode`s whenever the container version advances.
 *
 * @note Operates strictly on `DigitalEventSeries`; interval coverage toggles belong to
 *       `SetEventAtTime` and `FlipEventAtTime`.
 */

#ifndef SET_DIGITAL_EVENT_AT_TIME_COMMAND_HPP
#define SET_DIGITAL_EVENT_AT_TIME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"

#include <cstdint>
#include <string>

namespace commands {

/**
 * @brief Parameters for the `SetDigitalEventAtTime` command.
 */
struct SetDigitalEventAtTimeParams {
    std::string data_key; ///< DataManager key of the `DigitalEventSeries`
    std::int64_t time = 0;///< Storage `TimeFrameIndex` on `data_key`'s `TimeFrame`
    bool present = true;  ///< `true` to add event at `time`; `false` to remove event at `time`
};

/**
 * @brief Undoable single-frame insert/remove command for `DigitalEventSeries`.
 */
class SetDigitalEventAtTime : public ICommand {
public:
    explicit SetDigitalEventAtTime(SetDigitalEventAtTimeParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    SetDigitalEventAtTimeParams _params;
    EntityId _container_id{0};
    bool _changed{false};
    bool _executed{false};
};

}// namespace commands

#endif// SET_DIGITAL_EVENT_AT_TIME_COMMAND_HPP

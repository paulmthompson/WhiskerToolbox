/**
 * @file DeclareTimeFrame.hpp
 * @brief Undoable command that registers an empty placeholder `TimeFrame` stub clock in `DataManager`.
 *
 * Allows command sequences to forward-declare a named `TimeKey` before containers bound to that
 * clock are loaded and before a downstream clock-producing command populates the final `TimeFrame`
 * ticks via `DataManager::setTime(..., overwrite=true)`. When the target `TimeKey` already exists,
 * execution either rejects populated clocks (when `reject_if_populated` is `true`) or leaves the
 * existing clock untouched as an idempotent no-op so `undo()` never destroys a pre-existing clock.
 *
 * @note Owns placeholder `TimeFrame` stub creation and guarded stub removal on `undo()`; populating
 *       clock samples belongs to file-loading or derived clock commands.
 */

#ifndef DECLARE_TIME_FRAME_COMMAND_HPP
#define DECLARE_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"
#include "Entity/EntityTypes.hpp"

#include <optional>
#include <string>

namespace commands {

/**
 * @brief Parameters for `DeclareTimeFrame`.
 */
struct DeclareTimeFrameParams {
    std::string time_key;                   ///< Clock name to pre-declare in DataManager
    std::optional<bool> reject_if_populated;///< Fail when time_key already exists with > 0 frames (defaults to false)
};

/**
 * @brief Pre-declares an empty 0-frame `TimeFrame` placeholder in `DataManager` if absent.
 */
class DeclareTimeFrame : public ICommand {
public:
    explicit DeclareTimeFrame(DeclareTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override { return true; }

    /**
     * @brief Register an empty `TimeFrame` stub at `time_key` if not already present.
     * @pre `ctx.data_manager` is non-null and `time_key` is non-empty.
     * @post `ctx.data_manager->hasTime(TimeKey(time_key))` is `true`; any pre-existing clock
     *       is preserved untouched when `reject_if_populated` is false or the clock has 0 frames.
     */
    CommandResult execute(CommandContext const & ctx) override;

    /**
     * @brief Remove the declared stub clock if this command created it and no live containers bind to it.
     * @pre `execute()` succeeded on this command instance and `ctx.data_manager` is non-null.
     * @post No-op when `execute()` left a pre-existing clock untouched; otherwise removes the stub
     *       clock or fails atomically if live hosted containers still reference `_declared_clock_id`.
     */
    CommandResult undo(CommandContext const & ctx) override;

private:
    DeclareTimeFrameParams _params;
    bool _executed = false;
    bool _created_stub = false;
    EntityId _declared_clock_id{0};
};

}// namespace commands

#endif// DECLARE_TIME_FRAME_COMMAND_HPP

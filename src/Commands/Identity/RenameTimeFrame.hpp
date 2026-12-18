/**
 * @file RenameTimeFrame.hpp
 * @brief Command to rename a hosted TimeFrame clock alias in O(1) via EntityRegistry
 */

#ifndef RENAME_TIME_FRAME_COMMAND_HPP
#define RENAME_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"

#include <string>

namespace commands {

struct RenameTimeFrameParams {
    std::string old_time_key;
    std::string new_time_key;
};

class RenameTimeFrame : public ICommand {
public:
    explicit RenameTimeFrame(RenameTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    RenameTimeFrameParams _params;
    EntityId _clock_id{0};
    bool _executed{false};
    bool _was_noop{false};
};

}// namespace commands

#endif// RENAME_TIME_FRAME_COMMAND_HPP

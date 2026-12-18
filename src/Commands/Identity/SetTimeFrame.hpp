/**
 * @file SetTimeFrame.hpp
 * @brief Command to rebind a hosted container's TimeFrame clock, bumping its edit_version
 */

#ifndef SET_TIME_FRAME_COMMAND_HPP
#define SET_TIME_FRAME_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"

#include <string>

namespace commands {

struct SetTimeFrameParams {
    std::string data_key;
    std::string time_key;
};

class SetTimeFrame : public ICommand {
public:
    explicit SetTimeFrame(SetTimeFrameParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    SetTimeFrameParams _params;
    EntityId _container_id{0};
    EntityId _previous_clock_id{0};
    bool _executed{false};
};

}// namespace commands

#endif// SET_TIME_FRAME_COMMAND_HPP

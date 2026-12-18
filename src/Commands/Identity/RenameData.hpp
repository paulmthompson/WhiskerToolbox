/**
 * @file RenameData.hpp
 * @brief Command to rename a hosted container alias in O(1) via EntityRegistry
 */

#ifndef RENAME_DATA_COMMAND_HPP
#define RENAME_DATA_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"

#include <string>

namespace commands {

struct RenameDataParams {
    std::string old_key;
    std::string new_key;
};

class RenameData : public ICommand {
public:
    explicit RenameData(RenameDataParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    RenameDataParams _params;
    EntityId _container_id{0};
    bool _executed{false};
    bool _was_noop{false};
};

}// namespace commands

#endif// RENAME_DATA_COMMAND_HPP

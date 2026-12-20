/**
 * @file DeleteData.hpp
 * @brief Command to delete a hosted container from DataManager with full undo support
 */

#ifndef DELETE_DATA_COMMAND_HPP
#define DELETE_DATA_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <optional>
#include <string>

namespace commands {

struct DeleteDataParams {
    std::string data_key;
};

class DeleteData : public ICommand {
public:
    explicit DeleteData(DeleteDataParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    DeleteDataParams _params;
    std::optional<DataTypeVariant> _saved_variant;
    EntityId _saved_clock_id{0};
    TimeKey _saved_time_key{""};
    ContainerOrigin _saved_origin{ContainerOrigin::ManualInMemory};
    bool _executed{false};
};

}// namespace commands

#endif// DELETE_DATA_COMMAND_HPP
